/*
 * TI DMSC model: application cores started and stopped over TISCI
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * On a K3 SoC the system firmware powers the application cores: TF-A's
 * PSCI CPU_ON is PROC_REQUEST, SET_CONFIG (boot vector), SET_CTRL and
 * SET_DEVICE ON of the core's device; CPU_OFF is WAIT_PROC_BOOT_STATUS
 * (WFI), SET_DEVICE put, without waiting for the answers, then WFI (TF-A
 * e0c4d3903b plat/ti/k3/common/k3_psci.c l.42-200). The firmware handles
 * the put after the WFI wait, so the core is stopped only once it sits in
 * WFI; stopping it earlier would cut TF-A's own off sequence short (its
 * PSCI state of the core is written after the put).
 *
 * The cores come from the SoC data (ti_dmsc_soc_cores()):
 *  - AM64x (the series): SET_DEVICE ON starts the core at its boot vector
 *    in AArch64 EL3, AUTO_OFF stops it at once; GET_STATUS gives the boot
 *    vector only. Unchanged.
 *  - J784S4 ("firmware-like"): SET_DEVICE ON as above, or after the stop
 *    if a put is still waiting; a put waits (100 us polls of virtual time)
 *    until the vCPU is halted in WFI or off, at most 100 ms, then
 *    arm_set_cpu_off(); a put that finds the start still queued (the
 *    vCPU has run no code) stops the core right behind it. The
 *    processor's owner (PROC_REQUEST, RELEASE,
 *    HANDOVER) is kept (host + 1 in 16 bits, so host 255 is an owner
 *    too). REQUEST, RELEASE, SET_CONFIG, SET_CTRL, GET_STATUS,
 *    WAIT_PROC_BOOT_STATUS and SET_DEVICE of the core's device come only
 *    from the owner, or for a free core from a host the security board
 *    configuration's processor access list permits (TISCI security/
 *    PROC_BOOT "API access control", 3_boardcfg BOARDCFG_SEC; TI's
 *    sec-cfg.yaml has no entry: "no policing", any host of the table;
 *    TF-A sends CPU_OFF's messages without a request for the boot
 *    core); GET_STATUS and WAIT_PROC_BOOT_STATUS from any permitted
 *    host; others get a NAK and a guest-error line. HANDOVER only by the
 *    owner and only to a permitted host; the entry's master (the
 *    "recovery master") takes a core another host holds. An AArch32 boot
 *    flag and device states other than ON and AUTO_OFF are logged as not
 *    modelled. GET_STATUS gives boot vector,
 *    configuration and control flags as set, and the status flags WFE
 *    (vCPU halted in WFE), WFI (vCPU halted in WFI, or off; a put waits
 *    for this one), L2F_DONE (L2FLUSHREQ set) and STANDBYWFIL2
 *    (every core of the cluster in WFI) - the meanings are our
 *    reading: not found in the documents held (TI Linux 11.02.18
 *    ti_k3_r5_remoteproc.c tests WFI only; no TISCI proc_boot page held).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/cpu.h"
#include "hw/core/irq.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "target/arm/arm-powerctl.h"
#include "target/arm/cpu.h"
#include "target/arm/internals.h"
#include "hw/misc/ti-dmsc-proc.h"
#include "trace.h"

#define CORE_POLL_NS    (100 * SCALE_US)
/* HW-VERIFY(tisci): a put (SET_DEVICE AUTO_OFF) of an A72 core's device takes effect only once the core sits in WFI; the firmware waits at most 100 ms for that and then powers the core off anyway; TI: silent: TI's TF-A k3_psci.c sends WAIT_PROC_BOOT_STATUS (WFI) and the put without waiting for answers, then enters WFI; the 100 ms and the forced stop are chosen; check: echo 0 > /sys/devices/system/cpu/cpu7/online on an EVM works (the normal path); the timeout itself has no direct check short of a test TF-A that sends the put and never enters WFI, then GET_DEVICE of device 209 over time */
#define CORE_MAX_POLLS  1000 /* 100 ms */

static const TIDmscCore *core_of(TIDmscState *s, int core)
{
    return &s->core_table->cores[core];
}

static uint64_t core_mpidr(TIDmscState *s, int core)
{
    return s->a53_cpu_id_base + core_of(s, core)->affinity;
}

static bool firmware_like(TIDmscState *s)
{
    return s->core_table && s->core_table->firmware_like;
}

int ti_dmsc_core_by_proc(TIDmscState *s, uint32_t proc_id)
{
    for (size_t i = 0; s->core_table && i < s->core_table->num_cores; i++) {
        if (s->core_table->cores[i].proc_id == proc_id) {
            return i;
        }
    }
    return -1;
}

int ti_dmsc_core_by_mpidr(TIDmscState *s, uint64_t mpidr)
{
    for (size_t i = 0; s->core_table && i < s->core_table->num_cores; i++) {
        if (core_mpidr(s, i) == mpidr) {
            return i;
        }
    }
    return -1;
}

int ti_dmsc_core_by_dev(TIDmscState *s, uint32_t dev_id)
{
    for (size_t i = 0; s->core_table && i < s->core_table->num_cores; i++) {
        if (s->core_table->cores[i].dev_id == dev_id) {
            return i;
        }
    }
    return -1;
}

static const char *host_name(TIDmscState *s, unsigned host)
{
    const TIDmscHost *h = ti_dmsc_soc_host(s->soc_data, host);

    return h ? h->name : "not a host";
}

static void core_refused(TIDmscState *s, int core, uint8_t host,
                         const char *msg, const char *why)
{
    uint16_t owner = s->proc_owner[core];

    if (owner) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: %s for core %d (processor 0x%02x) from host "
                      "%u (%s) refused: %s; owner host %u (%s)\n",
                      msg, core, core_of(s, core)->proc_id, host,
                      host_name(s, host), why, owner - 1,
                      host_name(s, owner - 1));
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: %s for core %d (processor 0x%02x) from host "
                      "%u (%s) refused: %s; no owner\n",
                      msg, core, core_of(s, core)->proc_id, host,
                      host_name(s, host), why);
    }
    trace_dmsc_core_not_owner(core, host, (int)owner - 1);
}

/*
 * TISCI security/PROC_BOOT, "API access control": "By default, we permit
 * all processors to be controlled by any other Host (no policing). Board
 * configuration provides: per PROC_ID, a limited list of permitted host
 * IDs"; the entry's proc_access_master is the "recovery master", which
 * "can override the ownership already established" (BOARDCFG_SEC
 * "Processor access list entry").
 */
static const uint8_t *proc_acl_entry(TIDmscState *s, uint8_t proc_id)
{
    for (int i = 0; proc_id && i < ARRAY_SIZE(s->proc_acl); i++) {
        if (s->proc_acl[i][0] == proc_id) {
            return s->proc_acl[i];
        }
    }
    return NULL;
}

bool ti_dmsc_proc_permitted(TIDmscState *s, uint8_t proc_id, uint8_t host)
{
    const uint8_t *e = proc_acl_entry(s, proc_id);

    if (!ti_dmsc_soc_host(s->soc_data, host)) {
        return false;
    }
    return !e || e[1] == host || e[2] == host || e[3] == host ||
           e[4] == host;
}

bool ti_dmsc_proc_recovery(TIDmscState *s, uint8_t proc_id, uint8_t host)
{
    const uint8_t *e = proc_acl_entry(s, proc_id);

    return e && e[1] == host && ti_dmsc_soc_host(s->soc_data, host);
}

/*
 * GET_STATUS and WAIT_PROC_BOOT_STATUS ("get_processor_config: Any host
 * within the access control list") are not the owner's alone.
 */
static bool proc_msg_reads(const char *msg)
{
    return !strcmp(msg, "GET_STATUS") || !strcmp(msg, "WAIT_PROC_BOOT_STATUS");
}

/*
 * HW-VERIFY(tisci): a host the access list permits may SET_CONFIG, SET_CTRL and SET_DEVICE a processor nobody has requested; TI: security/PROC_BOOT "set_processor_config: Only the host with current control of the processor", while TI's TF-A k3_psci.c CPU_OFF sends them for the boot core without a PROC_REQUEST; check: from host 12, PROC_BOOT SET_CONFIG of a free R5F (processor 0x06) without PROC_REQUEST, see ACK or NAK
 */
bool ti_dmsc_core_access(TIDmscState *s, int core, uint8_t host,
                         const char *msg)
{
    uint16_t owner = s->proc_owner[core];
    bool permitted;

    if (!firmware_like(s) || owner == host + 1) {
        return true;
    }
    permitted = ti_dmsc_proc_permitted(s, core_of(s, core)->proc_id, host);
    if (owner && !(permitted && proc_msg_reads(msg))) {
        core_refused(s, core, host, msg, "not the owner");
        return false;
    }
    if (!permitted) {
        core_refused(s, core, host, msg,
                     "not in the processor access list");
        return false;
    }
    return true;
}

bool ti_dmsc_core_request(TIDmscState *s, int core, uint8_t host)
{
    /* the recovery master takes a core another host holds */
    if (firmware_like(s) && s->proc_owner[core] &&
        ti_dmsc_proc_recovery(s, core_of(s, core)->proc_id, host)) {
        s->proc_owner[core] = 0;
    }
    if (!ti_dmsc_core_access(s, core, host, "PROC_REQUEST")) {
        return false;
    }
    s->proc_owner[core] = host + 1;
    trace_dmsc_core_owner(core, host);
    return true;
}

bool ti_dmsc_core_release(TIDmscState *s, int core, uint8_t host)
{
    if (!ti_dmsc_core_access(s, core, host, "PROC_RELEASE")) {
        return false;
    }
    s->proc_owner[core] = 0;
    trace_dmsc_core_owner(core, -1);
    return true;
}

/* Only the owner hands a core over, and only to a host of the SoC. */
bool ti_dmsc_core_handover(TIDmscState *s, int core, uint8_t host,
                           uint8_t new_host)
{
    if (!firmware_like(s)) {
        return true;
    }
    if (s->proc_owner[core] != host + 1) {
        core_refused(s, core, host, "PROC_HANDOVER", "not the owner");
        return false;
    }
    if (!ti_dmsc_proc_permitted(s, core_of(s, core)->proc_id, new_host)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: PROC_HANDOVER for core %d (processor 0x%02x) "
                      "from host %u (%s) refused: host %u is not a host of "
                      "the SoC or not in the access list\n", core, core_of(s, core)->proc_id, host,
                      host_name(s, host), new_host);
        return false;
    }
    s->proc_owner[core] = new_host + 1;
    trace_dmsc_core_owner(core, new_host);
    return true;
}

bool ti_dmsc_core_set_config(TIDmscState *s, int core, uint8_t host,
                             uint64_t bootvector, uint32_t set, uint32_t clr)
{
    if (!ti_dmsc_core_access(s, core, host, "SET_CONFIG")) {
        return false;
    }
    s->proc_bootvector[core] = bootvector;
    s->proc_config[core] = (s->proc_config[core] & ~clr) | set;
    if ((s->proc_config[core] & TI_DMSC_ARMV8_CFG_AARCH32) &&
        !(s->core_aarch32_logged & (1U << core))) {
        s->core_aarch32_logged |= 1U << core;
        qemu_log_mask(LOG_UNIMP,
                      "ti-dmsc: SET_CONFIG for core %d asks for an AArch32 "
                      "boot (flag 0x%x): not modelled, the core starts in "
                      "AArch64 EL3\n", core, TI_DMSC_ARMV8_CFG_AARCH32);
    }
    trace_dmsc_core_config(core, bootvector, s->proc_config[core]);
    return true;
}

bool ti_dmsc_core_set_ctrl(TIDmscState *s, int core, uint8_t host,
                           uint32_t set, uint32_t clr)
{
    if (!ti_dmsc_core_access(s, core, host, "SET_CTRL")) {
        return false;
    }
    s->proc_ctrl[core] = (s->proc_ctrl[core] & ~clr) | set;
    trace_dmsc_core_ctrl(core, s->proc_ctrl[core]);
    return true;
}

uint64_t ti_dmsc_core_bootvector(TIDmscState *s, int core)
{
    return s->proc_bootvector[core];
}

void ti_dmsc_core_set_bootvector(TIDmscState *s, int core, uint64_t addr)
{
    s->proc_bootvector[core] = addr;
    trace_dmsc_core_config(core, addr, s->proc_config[core]);
}

void ti_dmsc_core_update_config(TIDmscState *s, int core, uint32_t set,
                                uint32_t clr)
{
    s->proc_config[core] = (s->proc_config[core] & ~clr) | set;
    trace_dmsc_core_config(core, s->proc_bootvector[core],
                           s->proc_config[core]);
}

uint32_t ti_dmsc_core_config(TIDmscState *s, int core)
{
    return s->proc_config[core];
}

uint32_t ti_dmsc_core_ctrl(TIDmscState *s, int core)
{
    return s->proc_ctrl[core];
}

/*
 * TISCI security/PROC_BOOT status_flags_1, ARMV8 and R5 alike: WFE (bit
 * 0) "Set if the core is in WFE state", WFI (bit 1) "Set if the core is
 * in WFI state". QEMU records why a vCPU halted (env.halt_reason: WFI,
 * WFE, or PSCI off), so a vCPU halted in WFE reads WFE and one halted in
 * WFI reads WFI; an off core (or one with no vCPU) reads WFI, as before.
 * What QEMU cannot tell (a reading of target/arm/tcg/op_helper.c
 * HELPER(wfe)): a WFE that finds the event register set, or that runs
 * with an exclusive monitor open, does not halt, so that core reads as
 * running (neither flag) where silicon would be in WFE until the event;
 * a vCPU the WFE event-stream timer is waking reads WFI for that moment
 * (halted, reason cleared); a halt that is no WFI/WFE (the model's own
 * R5 CORE_HALT) reads WFI.
 */
/* HW-VERIFY(tisci): GET_STATUS / WAIT_PROC_BOOT_STATUS status_flags_1 of an A72 or R5F core: WFE (0x1) alone while the core waits in WFE, WFI (0x2) alone while it waits in WFI or is off, neither while it runs; TI: security/PROC_BOOT status_flags_1 tables (ARMV8 and R5): "WFE ... Set if the core is in WFE state", "WFI ... Set if the core is in WFI state"; whether an off (powered down) core reads WFI, and whether both can be set at once, is not said; check: from TF-A or the R5 SPL, GET_STATUS (0xc400) of processor 0x21 (A72 core 1) while Linux has it in a spin-lock WFE loop (a test module spinning on a held spin_lock), idle in WFI, and after CPU_OFF: expect 0x1, 0x2 and 0x2 */
static uint32_t cpu_wait_flags(CPUState *cs)
{
    if (!cs || ARM_CPU(cs)->power_state == PSCI_OFF) {
        return TI_DMSC_ARMV8_STATUS_WFI;
    }
    if (!qatomic_read(&cs->halted)) {
        return 0;
    }
    return qatomic_read(&ARM_CPU(cs)->env.halt_reason) == HALT_WFE ?
           TI_DMSC_ARMV8_STATUS_WFE : TI_DMSC_ARMV8_STATUS_WFI;
}

/* The core is off or halted in WFI (not WFE). */
static bool core_in_wfi(TIDmscState *s, int core)
{
    return cpu_wait_flags(arm_get_cpu_by_id(core_mpidr(s, core))) ==
           TI_DMSC_ARMV8_STATUS_WFI;
}

/* HW-VERIFY(tisci): GET_STATUS (0xc400) of an A72 processor: status flag WFE (0x1) while the core is halted in WFE, WFI (0x2) while it is halted in WFI or off, L2F_DONE (0x10) while control flag L2FLUSHREQ (0x100) is set, STANDBYWFIL2 (0x20) while every core of the cluster is in WFI (a core in WFE does not count); TI: security/PROC_BOOT ARMV8 status_flags_1 gives WFE "Set if the core is in WFE state", WFI "Set if the core is in WFI state", L2FLUSH_DONE "Set if the cluster's L2 flush done is complete", STANDBYWFIL2 "Set if the cluster's L2 WFI is achieved"; that L2FLUSH_DONE follows L2FLUSHREQ at once and the off core reads WFI are the model's reading; check: from TF-A or the R5 SPL (the core's owner) GET_STATUS of processor 0x21 (A72 core 1) while Linux has it online and busy, idle, and after CPU_OFF: compare status_flags with 0x2 / 0x10 / 0x20 as above */
uint32_t ti_dmsc_core_status(TIDmscState *s, int core)
{
    uint32_t st = 0;
    bool cluster_wfi = true;

    st |= cpu_wait_flags(arm_get_cpu_by_id(core_mpidr(s, core)));
    if (s->proc_ctrl[core] & TI_DMSC_ARMV8_CTRL_L2FLUSHREQ) {
        st |= TI_DMSC_ARMV8_STATUS_L2F_DONE;
    }
    for (size_t i = 0; i < s->core_table->num_cores; i++) {
        if ((core_of(s, i)->affinity >> 8) == (core_of(s, core)->affinity >> 8)
            && !core_in_wfi(s, i)) {
            cluster_wfi = false;
        }
    }
    if (cluster_wfi) {
        st |= TI_DMSC_ARMV8_STATUS_STANDBYWFIL2;
    }
    return st;
}

/* What arm_set_cpu_off() queues (arm-powerctl.c): the core powered off */
static void cpu_off_work(CPUState *cs, run_on_cpu_data d)
{
    ARMCPU *cpu = ARM_CPU(cs);

    arm_set_cpu_power_state(cpu, PSCI_OFF);
    cs->halted = 1;
    cs->exception_index = EXCP_HLT;
}

/*
 * Queued behind arm_set_cpu_on()'s start on the core's own work list,
 * which its vCPU thread runs in order under the BQL (cpus-common.c): the
 * start has run, whatever the core did after it is power_state's to say.
 * The core's LPSC is brought to that here (on the vCPU thread, under the
 * BQL) rather than left to the next PSC read or GET_DEVICE; in the paths
 * known it changes nothing (a queued start counts as on already, a put
 * keeps the LPSC as it is), so it only takes away the wait for a read.
 */
static void core_start_ran(CPUState *cs, run_on_cpu_data d)
{
    TIDmscState *s = d.host_ptr;

    for (size_t i = 0; i < s->core_table->num_cores; i++) {
        if (arm_get_cpu_by_id(core_mpidr(s, i)) == cs) {
            s->core_start_queued &= ~(1U << i);
            if (!resettable_is_in_reset(OBJECT(s))) {
                ti_dmsc_psc_follow_core(s, i);
            }
        }
    }
}

/*
 * TRM SPRUJ52E 6.2.2.10: the compute cluster's RST_VEC (RVBARADDR) is
 * latched into the core's RVBAR while reset is applied; once out of
 * reset RVBAR is read-only and holds that latched vector, which is the
 * boot vector. Only RVBARADDR[39:2] is real (Table 6-13 note 1: a 40-bit
 * reset base vector per SoC restriction). arm_set_cpu_on()'s reset
 * samples RVBAR from the machine's "rvbar" property; queued right behind
 * the start, on the core's own work list, before it runs any code, this
 * puts the latched boot vector there instead. A machine reset samples the
 * property again (RST_VEC is back at its reset value then too).
 */
#define RVBARADDR_MASK  0x000000fffffffffcULL

static void core_rvbar_latch(CPUState *cs, run_on_cpu_data d)
{
    ARM_CPU(cs)->env.cp15.rvbar = d.target_ptr & RVBARADDR_MASK;
}

/* HW-VERIFY(tisci): a SET_DEVICE ON (or LPM CORE_RESUME) of an A72 core that comes while the core's previous start is still queued in QEMU (its vCPU thread has run no code since) starts it again at the boot vector set now (a SET_CONFIG in between), so the core runs from the vector GET_STATUS reports; an ON of a core that runs changes nothing (GET_STATUS then reports the new vector while the core runs from the old one); TI: security/PROC_BOOT gives set_processor_config (boot vector) before the PM call that releases the core from reset, silent on a SET_CONFIG or a second ON after that release; on silicon a released core runs at once, so the queued window is QEMU's alone and has no board check (in QEMU, requests that each wait for their answer may land on either side of it, so the core then runs from A or B by timing); check: the running-core part: from a host that owns processor 0x21 (A72 core 1, offline in Linux), with code at A and at B that each write their own marker to MSRAM, send PROC_REQUEST, SET_CONFIG bv A, SET_DEVICE ON of device 203, then SET_CONFIG bv B and SET_DEVICE ON: only A's marker and GET_STATUS bv B mean a second ON leaves a running core alone, as the model has it; B's marker means silicon restarts a running core on ON, which the model does not */
static void core_start(TIDmscState *s, int core)
{
    uint32_t bit = 1U << core;
    int ret;

    /*
     * A start already queued (the vCPU has not run it): this one goes in
     * behind it, at the boot vector set now, and runs right after it,
     * before the core has run any code, so the core starts where
     * GET_STATUS says. The first start's core_start_ran() clears the bit
     * between the two, unseen: both run in one pass of the work list
     * under the BQL (cpus-common.c process_queued_cpu_work(); only an
     * exclusive item another thread queued in between would drop the
     * BQL there, and then the core reads as running at the first vector
     * until the second start runs).
     */
    /*
     * TRM SPRUJ52E 6.2.2.10, Table 6-13 note 1: RST_VEC_LO/HI hold up to
     * 49 bits, but the SoC supports a 40-bit reset base vector; the core
     * starts at the latched RVBAR (RVBARADDR[39:2]), so bits above 39 of
     * the vector do not move it. The registers and GET_STATUS still read
     * back the vector as written.
     */
    uint64_t entry = firmware_like(s) ?
                     s->proc_bootvector[core] & RVBARADDR_MASK :
                     s->proc_bootvector[core];

    ret = arm_set_cpu_on(core_mpidr(s, core), entry,
                         0, /* target_el */ 3, /* target_aa64 */ true);
    /*
     * arm_set_cpu_on() only queues the start: power_state stays PSCI_OFF
     * until the vCPU thread runs it. The core counts as on from here
     * until the start has run (core_start_ran(), queued right behind it).
     */
    if (ret == QEMU_ARM_POWERCTL_RET_SUCCESS) {
        CPUState *cs = arm_get_cpu_by_id(core_mpidr(s, core));

        s->core_start_queued |= bit;
        if (firmware_like(s)) {
            async_run_on_cpu(cs, core_rvbar_latch,
                             RUN_ON_CPU_TARGET_PTR(s->proc_bootvector[core]));
        }
        async_run_on_cpu(cs, core_start_ran, RUN_ON_CPU_HOST_PTR(s));
    }
    trace_dmsc_core_start(core, s->proc_bootvector[core], ret);
}

/*
 * The put's stop of a core: arm_set_cpu_off(), or, while the core's start
 * is still queued (power_state still PSCI_OFF, which arm_set_cpu_off()
 * refuses), the same work queued behind the start on the core's list, so
 * that the start runs and the stop follows it at once, in order.
 */
static void core_stop(TIDmscState *s, int core)
{
    CPUState *cs = arm_get_cpu_by_id(core_mpidr(s, core));

    if (cs && (s->core_start_queued & (1U << core))) {
        async_run_on_cpu(cs, cpu_off_work, RUN_ON_CPU_NULL);
        return;
    }
    arm_set_cpu_off(core_mpidr(s, core));
}

/* The core's vCPU exists and is not powered off (PSCI) */
bool ti_dmsc_core_running(TIDmscState *s, int core)
{
    CPUState *cs = arm_get_cpu_by_id(core_mpidr(s, core));

    return cs && ARM_CPU(cs)->power_state != PSCI_OFF;
}

/*
 * What the core's LPSC follows (ti-dmsc.c): 1 on (the core runs, its
 * start is queued, or a SET_DEVICE ON waits for its stop to end), 0 off,
 * -1 as it is (a put waits for the core's WFI: the LPSC goes off once
 * the core has stopped, as the firmware handles the put after the WFI
 * wait).
 */
int ti_dmsc_core_lpsc_want(TIDmscState *s, int core)
{
    uint32_t bit = 1U << core;

    if (s->core_on_wait & bit) {
        return 1;
    }
    if (s->core_off_wait & bit) {
        return -1;
    }
    if (s->core_start_queued & bit) {
        return 1;
    }
    return ti_dmsc_core_running(s, core);
}

/* A processor's device: an A72 core, an R5F core (MCU or MAIN), a C7x */
bool ti_dmsc_dev_is_proc(TIDmscState *s, uint32_t dev_id)
{
    /* TI DT k3-j784s4-main.dtsi: C71SS0-3 (ti_dmsc_c7x_dev_state()) */
    static const uint32_t c7x_dev[TI_DMSC_NUM_C7X] = { 30, 33, 37, 40 };

    if (ti_dmsc_core_by_dev(s, dev_id) >= 0 ||
        ti_dmsc_r5_by_dev(s, dev_id) >= 0) {
        return true;
    }
    for (int c = 0; s->soc_data->procs && c < TI_DMSC_NUM_C7X; c++) {
        if (c7x_dev[c] == dev_id) {
            return true;
        }
    }
    return false;
}

void ti_dmsc_core_resume(TIDmscState *s, int core, uint64_t addr)
{
    s->proc_bootvector[core] = addr;
    if (s->core_off_wait & (1U << core)) {
        /* a put still going off: the start follows its stop, as an ON's */
        s->core_on_wait |= 1U << core;
        if (!timer_pending(s->core_timer)) {
            timer_mod(s->core_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + CORE_POLL_NS);
        }
    } else {
        core_start(s, core);
    }
    ti_dmsc_psc_follow_core(s, core);
}

static void core_timer_cb(void *opaque)
{
    TIDmscState *s = opaque;

    for (size_t i = 0; i < s->core_table->num_cores; i++) {
        uint32_t bit = 1U << i;

        if (s->core_off_wait & bit) {
            CPUState *cs = arm_get_cpu_by_id(core_mpidr(s, i));

            /* off, and no start queued that would run it again */
            if (!cs || (ARM_CPU(cs)->power_state == PSCI_OFF &&
                        !(s->core_start_queued & bit))) {
                s->core_off_wait &= ~bit;
                s->core_off_sent &= ~bit;
                trace_dmsc_core_off(i, s->core_polls[i]);
            } else if (!(s->core_off_sent & bit)) {
                /* WFI only: a core waiting in WFE (a lock) runs on. */
                bool wfi = core_in_wfi(s, i);

                if (!wfi && ++s->core_polls[i] < CORE_MAX_POLLS) {
                    continue;
                }
                if (!wfi) {
                    qemu_log_mask(LOG_GUEST_ERROR,
                                  "ti-dmsc: core %zu not in WFI 100 ms after "
                                  "its SET_DEVICE put: stopped anyway\n", i);
                }
                core_stop(s, i);
                s->core_off_sent |= bit;
            }
        }
        if ((s->core_on_wait & bit) && !(s->core_off_wait & bit)) {
            s->core_on_wait &= ~bit;
            core_start(s, i);
        }
    }
    /* a core stopped or restarted: its LPSC follows (ti-dmsc.c) */
    for (size_t i = 0; i < s->core_table->num_cores; i++) {
        ti_dmsc_psc_follow_core(s, i);
    }
    if (s->core_off_wait | s->core_on_wait) {
        timer_mod(s->core_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + CORE_POLL_NS);
    }
}

void ti_dmsc_core_set_device(TIDmscState *s, int core, uint8_t state)
{
    uint32_t bit = 1U << core;

    if (state != TISCI_MSG_VALUE_DEVICE_SW_STATE_ON &&
        state != TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF &&
        !(s->core_state_logged & bit)) {
        s->core_state_logged |= bit;
        qemu_log_mask(LOG_UNIMP,
                      "ti-dmsc: SET_DEVICE of core %d's device %u to state "
                      "%u: only ON and AUTO_OFF act on the core, answered "
                      "without effect\n", core, core_of(s, core)->dev_id,
                      state);
    }
    if (!firmware_like(s)) {
        /* AM64x, as the series had it. */
        if (state == TISCI_MSG_VALUE_DEVICE_SW_STATE_ON) {
            core_start(s, core);
        } else if (state == TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF) {
            trace_dmsc_core_stop(core);
            arm_set_cpu_off(core_mpidr(s, core));
        }
        return;
    }
    if (state == TISCI_MSG_VALUE_DEVICE_SW_STATE_ON) {
        if (s->core_off_wait & bit) {
            s->core_on_wait |= bit;
            trace_dmsc_core_on_wait(core);
        } else {
            core_start(s, core);
        }
    } else if (state == TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF) {
        trace_dmsc_core_stop(core);
        s->core_on_wait &= ~bit;
        if (!(s->core_off_wait & bit)) {
            s->core_off_wait |= bit;
            s->core_off_sent &= ~bit;
            s->core_polls[core] = 0;
        }
        /*
         * A start the vCPU has not run yet (an ON just before): the core
         * has run no code, so no WFI to wait for; the stop goes behind the
         * start on its work list now and the timer sees the core off.
         */
        if ((s->core_start_queued & bit) && !(s->core_off_sent & bit)) {
            core_stop(s, core);
            s->core_off_sent |= bit;
        }
    }
    if ((s->core_off_wait | s->core_on_wait) &&
        !timer_pending(s->core_timer)) {
        timer_mod(s->core_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + CORE_POLL_NS);
    }
    ti_dmsc_psc_follow_core(s, core);
}

static int proc_msg_slot(uint16_t msg_type)
{
    switch (msg_type) {
    case TISCI_MSG_PROC_REQUEST:
        return 0;
    case TISCI_MSG_PROC_RELEASE:
        return 1;
    case TISCI_MSG_PROC_HANDOVER:
        return 2;
    case TISCI_MSG_SET_CONFIG:
        return 3;
    case TISCI_MSG_SET_CTRL:
        return 4;
    case TISCI_MSG_GET_STATUS:
        return 5;
    case TISCI_MSG_WAIT_PROC_BOOT_STATUS:
        return 6;
    default:
        return 7;
    }
}

void ti_dmsc_proc_log_unimp(TIDmscState *s, uint16_t msg_type,
                            const char *msg_name, uint8_t proc_id,
                            const char *proc_name)
{
    unsigned long bit = proc_id * 8 + proc_msg_slot(msg_type);

    trace_dmsc_proc_unimp(msg_name, proc_id, proc_name);
    if (!test_and_set_bit(bit, s->proc_unimp_logged)) {
        qemu_log_mask(LOG_UNIMP,
                      "ti-dmsc: %s for processor 0x%02x (%s): no such core "
                      "is modelled, answered without effect\n",
                      msg_name, proc_id, proc_name);
    }
}

void ti_dmsc_cores_realize(TIDmscState *s)
{
    s->core_table = ti_dmsc_soc_cores(s->soc_data);
    assert(!s->core_table || s->core_table->num_cores <= TI_DMSC_MAX_CORES);
    s->core_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, core_timer_cb, s);
}

void ti_dmsc_cores_reset(TIDmscState *s)
{
    memset(s->proc_bootvector, 0, sizeof(s->proc_bootvector));
    memset(s->proc_config, 0, sizeof(s->proc_config));
    memset(s->proc_ctrl, 0, sizeof(s->proc_ctrl));
    memset(s->proc_owner, 0, sizeof(s->proc_owner));
    s->core_aarch32_logged = s->core_state_logged = 0;
    memset(s->core_polls, 0, sizeof(s->core_polls));
    s->core_off_wait = s->core_off_sent = s->core_on_wait = 0;
    s->core_start_queued = 0;
    if (s->core_timer) {
        timer_del(s->core_timer);
    }
    if (s->wait_timer) {
        timer_del(s->wait_timer);
    }
    s->wait_active = false;
    s->wait_result = -1;
}

void ti_dmsc_cores_finalize(TIDmscState *s)
{
    if (s->core_timer) {
        timer_free(s->core_timer);
        s->core_timer = NULL;
    }
    if (s->wait_timer) {
        timer_free(s->wait_timer);
        s->wait_timer = NULL;
    }
}

static bool cores_needed(void *opaque)
{
    return firmware_like(opaque);
}

static int cores_post_load(void *opaque, int version_id)
{
    TIDmscState *s = opaque;
    uint32_t valid = s->core_table ? (1U << s->core_table->num_cores) - 1 : 0;

    if ((s->core_off_wait | s->core_off_sent | s->core_on_wait) & ~valid) {
        return -EINVAL;
    }
    return 0;
}

/* Entries 0-1 of proc_bootvector are in the main section (the AM64x's). */
const VMStateDescription vmstate_ti_dmsc_cores = {
    .name = "ti-dmsc/cores",
    .version_id = 2,  /* 2: proc_owner 16 bits wide */
    .minimum_version_id = 2,
    .needed = cores_needed,
    .post_load = cores_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64_SUB_ARRAY(proc_bootvector, TIDmscState, 2,
                                 TI_DMSC_MAX_CORES - 2),
        VMSTATE_UINT32_ARRAY(proc_config, TIDmscState, TI_DMSC_MAX_CORES),
        VMSTATE_UINT32_ARRAY(proc_ctrl, TIDmscState, TI_DMSC_MAX_CORES),
        VMSTATE_UINT16_ARRAY(proc_owner, TIDmscState, TI_DMSC_MAX_CORES),
        VMSTATE_UINT32(core_off_wait, TIDmscState),
        VMSTATE_UINT32(core_off_sent, TIDmscState),
        VMSTATE_UINT32(core_on_wait, TIDmscState),
        VMSTATE_UINT32_ARRAY(core_polls, TIDmscState, TI_DMSC_MAX_CORES),
        VMSTATE_TIMER_PTR(core_timer, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

/*
 * R5F processors without a CPU (J784S4, the SoC's R5 table): no core
 * runs, the DMSC keeps what the hosts set so the PROC_* messages read it
 * back. Each starts free, boot vector 0, configuration 0 (split mode, the
 * TCMs off) and control CORE_HALT, its device AUTO_OFF/OFF (all devices
 * start so), which Linux's k3_r5_remoteproc takes as remoteproc mode,
 * offline. PROC_REQUEST: a free core goes to any host of the SoC's host
 * table, another host's core is refused. RELEASE, HANDOVER, SET_CONFIG
 * and SET_CTRL only by the owner; GET_STATUS and WAIT_PROC_BOOT_STATUS by
 * the owner or, for a free core, any host of the table (a choice: TI's
 * firmware checks its security board configuration's access list,
 * closed). Unlike the A72s, a free R5 is not reserved to secure hosts:
 * Linux, host 12 (non-secure), requests the R5s itself.
 *
 * The processor's state is the SEC_MMR registers' (register workbook
 * sheets 238 MCU_SEC_MMR0, 239 SEC_MMR0; TISCI PROC_BOOT "The System
 * Firmware does not modify the silicon defaults unless the specific
 * message ... is received"): at reset the boot vector is BOOTVECT_LO's
 * 0x41800000 (MCU) or 0x200 (MAIN), the configuration CORE_CFG's 0x880
 * (TCM_RSTBASE and BTCM_EN set, ATCM_EN clear) with both debug enables
 * (DBG_CFG 0xAA00), and the core halted (TRM SPRUJ52E Table 6-16:
 * "CPUn_HALT ... Defaults to halted state"; the workbook's PMCTRL reset
 * 0h says otherwise, the TRM is followed). TEINIT and MEM_INIT_DIS are
 * the cluster's (CLSTR_CFG bits 1 and 4): either core's SET_CONFIG
 * changes them for both. SINGLE_CORE has no named CLSTR_CFG bit on this
 * SoC: accepted on a core 0, kept and read back, without effect (both
 * cores stay usable); SINGLECORE_ONLY reads 0.
 * HW-VERIFY(r5f): an R5F core is halted at reset (GET_STATUS control_flags_1 CORE_HALT 1, PMCTRL 1); TI: TRM Table 6-16 "CPUn_HALT ... Defaults to halted state", workbook 238/239 COREm_PMCTRL reset 0h (they disagree); check: after power-on GET_STATUS of 0x06 before any SET_CTRL, read control_flags_1 bit 0
 * HW-VERIFY(r5f): TEINIT and MEM_INIT_DIS set through either core's SET_CONFIG change the cluster's CLSTR_CFG and read back on both cores; TI: workbook CLSTRn_CFG has one bit per cluster, TISCI PROC_BOOT lists the flags per processor, silent on core 1; check: SET_CONFIG 0x07 set 0x4000, GET_STATUS 0x06 and 0x07, expect bit 14 on both
 * HW-VERIFY(r5f): clearing DBG_EN / DBG_NIDEN writes 0 to DBG_CFG's 4-bit field, setting writes 0xA; TI: workbook 239 gives 4'hA as the enable value and every other value as disabled, silent on the value TIFS writes to disable; check: SET_CONFIG 0x06 clear 0x1, then read 0x45944000 (TIFS-only register: needs a TIFS debug build or JTAG)
 * HW-VERIFY(r5f): SET_CONFIG SINGLE_CORE on a core 0 is ACKed, read back in GET_STATUS and has no effect; TI: TISCI PROC_BOOT "Not available on all devices", J784S4 CLSTR_CFG has no such bit, silent on the answer; check: SET_CONFIG 0x06 set 0x8000, expect ACK/NAK and GET_STATUS bit 15
 */
int ti_dmsc_r5_by_proc(TIDmscState *s, uint32_t proc_id)
{
    for (size_t i = 0; s->r5_table && i < s->r5_table->num_r5s; i++) {
        if (s->r5_table->r5s[i].proc_id == proc_id) {
            return (int)i;
        }
    }
    return -1;
}

/*
 * R5 entries that are CPUs ("r5-cpu-first", "r5-cpus"). A
 * core runs while its device is ON (programmed state), its local reset
 * (SET_DEVICE_RESETS bit 0, TI Linux dts "resets = <&k3_reset 339 1>",
 * reset-ti-sci.c: the cell is the mask) is deasserted and CORE_HALT is
 * clear. Each start resets the vCPU, which then fetches its reset vector
 * at 0 (r5_on_work()); a put, a local reset or CORE_HALT stops it at once (not
 * at the next WFI as for the A72s; a choice: Linux's k3_r5_remoteproc
 * halts the core and then asserts its resets, and doesn't wait). Whether
 * a halted R5 on silicon resumes where it stopped on release, rather than
 * restart, is not in the TRM: here it restarts (each start is the
 * remoteproc's start after loading). The local reset's start value is
 * deasserted (Linux: "POR value has local reset deasserted"), the device
 * starts off and the core halted, so no R5 runs until a host releases it.
 * GET_STATUS sets WFI when the vCPU is halted (WFI) or off, as for the A72s.
 */
/* HW-VERIFY(tisci): an R5F's local reset is SET_DEVICE_RESETS bit 0 of its device and starts deasserted (GET_DEVICE resets reads 0 before any host wrote it), the device off and CORE_HALT set; TI: pm/devices SET_DEVICE_RESETS (device-specific bits); the start value is from TI Linux ti_k3_r5_remoteproc.c's comment "POR value has local reset deasserted" and the dts "resets = <&k3_reset 339 1>"; check: before any remoteproc driver loads (U-Boot prompt, or Linux without ti_k3_r5_remoteproc) GET_DEVICE (0x0201) of device 339 (R5FSS0_CORE0): resets 0 means the model is right; and MDCTL_93 0x00400B74 bit 8 for the hardware side */
#define TI_DMSC_R5_LRST     0x1U

static CPUState *r5_cpu(TIDmscState *s, int r5)
{
    if (r5 < 0 || r5 >= s->r5_cpus) {
        return NULL;
    }
    return qemu_get_cpu(s->r5_cpu_first + r5);
}

int ti_dmsc_r5_by_dev(TIDmscState *s, uint32_t dev_id)
{
    for (size_t i = 0; s->r5_table && i < s->r5_table->num_r5s; i++) {
        if (s->r5_table->r5s[i].dev_id == dev_id) {
            return (int)i;
        }
    }
    return -1;
}

/* HW-VERIFY(tisci): an R5F core stops at once on a put, an asserted local reset or CORE_HALT (no wait for WFI), and a later release starts it again with a fresh reset (PC 0, the vectors in a TCM or at the boot vector): a halted core does not resume where it stopped; TI: not in the TRM (searched 6.3) nor the TISCI pages held; TI Linux ti_k3_r5_remoteproc.c halts, then asserts the resets, and reloads before each start, so it does not tell; check: with a small R5F test firmware that increments a counter in DDR: from Linux remoteproc's owner context send SET_CTRL (0xc101) CORE_HALT set, wait, clear it: a counter that continues means silicon resumes (the model would restart at the vector) */
/*
 * A core leaves reset: PC 0 (VINITHI low; the exception vectors are "always
 * 32 bytes at address 0x00000000 as seen by the R5F", TRM SPRUJ52E 6.3.2.9,
 * a TCM there or the bytes at the boot vector, remapped by the SoC), ARM or
 * Thumb state and SCTLR.TE from TEINIT, SCTLR.NMFI from NMFI_EN (ARM DDI
 * 0460D 4.3.16: TE "The primary input TEINIT defines the reset value",
 * NMFI "read-only. The configuration input CFGNMFIm defines its value";
 * 3.x reset: "Reverts to ARM state or Thumb state depending on the state
 * of the TEINIT pin").
 */
#define R5_ON_TEINIT    1
#define R5_ON_NMFI      2

static void r5_on_work(CPUState *cs, run_on_cpu_data d)
{
    ARMCPU *cpu = ARM_CPU(cs);
    CPUARMState *env = &cpu->env;

    cpu_reset(cs);
    env->regs[15] = 0;
    env->thumb = d.host_int & R5_ON_TEINIT;
    env->cp15.sctlr_ns &= ~(SCTLR_TE | SCTLR_NMFI);
    if (d.host_int & R5_ON_TEINIT) {
        env->cp15.sctlr_ns |= SCTLR_TE;
    }
    if (d.host_int & R5_ON_NMFI) {
        env->cp15.sctlr_ns |= SCTLR_NMFI;
    }
    arm_rebuild_hflags(env);
    arm_set_cpu_power_state(cpu, PSCI_ON);
    cs->halted = 0;
}

/*
 * The registers behind the TISCI flags. CORE_CFG keeps NMFI_EN,
 * TCM_RSTBASE, BTCM_EN and ATCM_EN (r5_config[], in TISCI's bit
 * positions); CLSTR_CFG TEINIT, DBG_NO_CLKSTOP and MEM_INIT_DIS
 * (r5_clstr_cfg[]); DBG_CFG the debug enables (r5_dbg_cfg[]; sheet 239:
 * a fault-tolerant 4-bit field, enabled only by 4'hA, any other value
 * disabled).
 */
#define R5_CFG_CORE_BITS        (TI_DMSC_R5_CFG_NMFI_EN | \
                                 TI_DMSC_R5_CFG_TCM_RSTBASE | \
                                 TI_DMSC_R5_CFG_BTCM_EN | \
                                 TI_DMSC_R5_CFG_ATCM_EN)
#define R5_CFG_RESET            (TI_DMSC_R5_CFG_TCM_RSTBASE | \
                                 TI_DMSC_R5_CFG_BTCM_EN)
#define R5_CLSTR_TEINIT         0x02U
#define R5_CLSTR_DBG_NO_CLKSTOP 0x04U
#define R5_CLSTR_MEM_INIT_DIS   0x10U
#define R5_DBG_CFG_RESET        0x0000aa00U
#define R5_DBG_CFG_MASK         0x0000ff00U
#define R5_DBG_CFG_DBGEN(v)     (((v) >> 12) & 0xf)
#define R5_DBG_CFG_NIDEN(v)     (((v) >> 8) & 0xf)
#define R5_BOOTVEC_MASK         0x0000ffffffffff80ULL

/*
 * DBG_CFG drives the core's debug authentication inputs DBGENm and NIDENm
 * (DBGEN 15:12, NIDEN 11:8: "fault tolerant", enabled only at 4'hA, any
 * other value disabled; sheets 238/239). The core then does what ARM DDI
 * 0460D gives for these inputs: DBGEN LOW ignores debug events (as if
 * DBGDSCR[15:14] were 0, Table 12-41 note a), DBGDSCRint reads
 * MDBGen/HDBGen 0 and SPIDdis 1; DBGEN and NIDEN both LOW (non-invasive
 * debug disabled) stop the PMU event counters (chapter 6, p. 6-6: the
 * PMU counts events only with non-invasive debug enabled; PMCCNTR runs
 * on unless PMCR.DP) and set SPNIDdis.
 * HW-VERIFY(r5f): a DBG_CFG write reaches the core's DBGENm/NIDENm at once (the next instruction sees it); TI: sheet 239 DBG_CFG gives the 4'hA encoding only, silent on the path to the core and its delay; ARM DDI 0460D 12.10.3 says software must poll DBGDSCR for the change; check: TIFS debug build or JTAG writes 0x45944000 = 0, then the R5F core reads DBGDSCRint (MRC p14,0,Rd,c0,c1,0) and expects bits 17:16 = 11
 */
static void r5_dbg_apply(TIDmscState *s, int r5)
{
    CPUState *cs = r5_cpu(s, r5);

    if (cs) {
        arm_cpu_set_debug_auth(ARM_CPU(cs),
                               R5_DBG_CFG_DBGEN(s->r5_dbg_cfg[r5]) == 0xa,
                               R5_DBG_CFG_NIDEN(s->r5_dbg_cfg[r5]) == 0xa);
    }
}
#define R5_BOOTVEC_RESET_MCU    0x41800000ULL
#define R5_BOOTVEC_RESET_MAIN   0x00000200ULL

static uint32_t r5_cfg_flags(TIDmscState *s, int r5)
{
    uint32_t v = s->r5_config[r5] &
                 (R5_CFG_CORE_BITS | TI_DMSC_R5_CFG_SINGLE_CORE);
    uint32_t cl = s->r5_clstr_cfg[r5 / 2];

    if (R5_DBG_CFG_DBGEN(s->r5_dbg_cfg[r5]) == 0xa) {
        v |= TI_DMSC_R5_CFG_DBG_EN;
    }
    if (R5_DBG_CFG_NIDEN(s->r5_dbg_cfg[r5]) == 0xa) {
        v |= TI_DMSC_R5_CFG_DBG_NIDEN;
    }
    if (cl & R5_CLSTR_TEINIT) {
        v |= TI_DMSC_R5_CFG_TEINIT;
    }
    if (cl & R5_CLSTR_MEM_INIT_DIS) {
        v |= TI_DMSC_R5_CFG_MEM_INIT_DIS;
    }
    return v;
}

static void r5_set_bootvector(TIDmscState *s, int r5, uint64_t bv)
{
    s->r5_bootvector[r5] = bv & R5_BOOTVEC_MASK;
    if (s->r5_bootvec_hook) {
        s->r5_bootvec_hook(s->r5_bootvec_opaque, r5, s->r5_bootvector[r5]);
    }
}

void ti_dmsc_set_r5_bootvec_hook(TIDmscState *s,
                                 void (*fn)(void *opaque, int r5,
                                            uint64_t bootvector),
                                 void *opaque)
{
    s->r5_bootvec_hook = fn;
    s->r5_bootvec_opaque = opaque;
}

/*
 * Lockstep. TRM SPRUJ52E 6.3.1.1, Tables 6-16/6-17: split
 * or lock mode is "boot-time configurable", "Controlled via MCU_SEC_MMR
 * (MAIN_SEC_MMR) register setting. Defaults to a value defined by eFuse";
 * register CLSTR0_CFG bit 0 LOCKSTEP (R/W, changeable only with
 * LOCKSTEP_EN), bit 3 LOCKSTEP_EN (RO, "lockstep supported on the
 * device"). Here "r5-lockstep-en" is the eFuse, bit per cluster; it is
 * also LOCKSTEP's start value. TISCI shows the cluster's LOCKSTEP in
 * both cores' config flags (U-Boot's shutdown_mcu_r5_core1 reads it on
 * core 1) and LOCKSTEP_PERMITTED (0x100) in their status flags.
 * SET_CONFIG sets or clears LOCKSTEP on core 0 only (TI Linux 11.02.18
 * ti_k3_r5_remoteproc.c: "LockStep and TEINIT config is only allowed
 * with Core0"; a NAK on core 1 is a choice: the firmware's
 * answer is not found in the documents held), and NAKs it on
 * a cluster without LOCKSTEP_EN ("LockStep configuration bit is
 * Read-only on Split-mode _only_ devices and system firmware will NACK
 * any requests with the bit configured").
 *
 * The mode takes effect when the cluster powers up (our reading of the TRM's
 * "Boot-time configurable to be in split or lock mode", SPRUJ52E 6.3.1.1
 * l.21 of the md; grep boot-time|boot time|lockstep with reset, power,
 * change or switch over 6.3 finds no more, 2026-11-29; 6.3.2.4.2.1 asks a
 * power down and up for a clock ratio change, "a static configuration
 * change"): at the machine's reset, and when a core's device goes ON
 * while the other core's is off, so that Linux, which configures at probe
 * and powers both cores up before loading, loads into 64 KiB TCMs. MCU
 * R5FSS0 while its core 0 is a CPU of the machine (it boots itself) keeps
 * the mode of the reset. In effect: core 1 never runs (held, whatever its
 * device, reset and halt say) and core 0's ATCM and BTCM are 64 KiB each
 * (CPU1's stacked on CPU0's, TRM 6.3.2.2): GPIO "r5-lockstep" @cluster,
 * the SoC resizes the TCM windows. Split-mode power order is not checked
 * for a lockstep cluster (Linux's k3_r5_lockstep_release powers core 1
 * first).
 */
static void r5_lockstep_apply(TIDmscState *s, int c)
{
    uint32_t bit = 1U << c;
    bool on = s->r5_lockstep & bit;

    s->r5_lockstep_eff = (s->r5_lockstep_eff & ~bit) | (on ? bit : 0);
    trace_dmsc_r5_lockstep(c, on, on);
    qemu_set_irq(s->r5_lockstep_out[c], on);
}

/* HW-VERIFY(tisci): an R5F cluster's lockstep/split mode (SET_CONFIG LOCKSTEP, SEC_MMR CLSTR0_CFG bit 0) takes effect only when the cluster powers up: at reset, or when a core's device goes ON while the other core's device is off; TI: TRM SPRUJ52E 6.3.1.1 "Boot-time configurable to be in split or lock mode", nothing more on when a change applies (reading); check: on a lockstep-capable cluster with both cores off: SET_CONFIG core 0 clearing LOCKSTEP, power both cores on and start different code on core 1: it runs (split). Then with the cores on, set LOCKSTEP again and GET_STATUS / observe core 1: still running means the change waits for a power cycle, as the model has it */
/*
 * HW-VERIFY(r5f): the lockstep latch and ti_dmsc_r5_order_ok() count a MAIN R5F core 1 as on whenever its PSC0 LPSC (94, 97, 123) is in Enable, also when RTI29/31/33, which share that LPSC, hold it; TI: TRM 6.3.2.4.1 "CPU0 must be in a higher power/reset state than CPU1", the latch with an RTI-held LPSC not said; check: on the EVM with both cores of MAIN R5FSS0 off, put only RTI29's device on (MDCTL_94 Enable), then SET_CONFIG LOCKSTEP and power-on of core 0, then load core 1 with its own code that writes a marker word to MSRAM and start it: the marker written (core 1 running independent code, its PROC_GET_STATUS answered as a separate core) means lockstep did not latch, as the model has it; no marker means it latched
 */
static void r5_lockstep_latch(TIDmscState *s, int r5)
{
    int c = r5 / 2;
    uint32_t bit = 1U << c;
    int other = r5 ^ 1;

    if ((c == 0 && s->r5_mcu0_cpu) ||
        !!(s->r5_lockstep_eff & bit) == !!(s->r5_lockstep & bit) ||
        (other < (int)s->r5_table->num_r5s && ti_dmsc_r5_dev_on(s, other))) {
        return;
    }
    r5_lockstep_apply(s, c);
    ti_dmsc_r5_update(s, 2 * c + 1);
}

static bool r5_lockstep_config(TIDmscState *s, int r5, uint32_t set,
                               uint32_t clr)
{
    uint32_t bit = 1U << (r5 / 2);
    uint8_t id = s->r5_table->r5s[r5].proc_id;

    if (!((set | clr) & TI_DMSC_R5_CFG_LOCKSTEP)) {
        return true;
    }
    /* HW-VERIFY(tisci): on a cluster whose eFuse does not permit lockstep (LOCKSTEP_PERMITTED clear) SET_CONFIG with LOCKSTEP in config_flags_1_set or in config_flags_1_clear is NAKed and changes nothing (boot vector and flags kept), also when it only clears a bit that is already clear; TI: TI Linux 11.02.18 ti_k3_r5_remoteproc.c l.1268-1275 "LockStep configuration bit is Read-only on Split-mode _only_ devices and system firmware will NACK any requests with the bit configured" (so Linux puts it in neither mask there); TISCI security/PROC_BOOT silent; whether a NAKed request still stores the boot vector is not said; check: on an EVM whose MAIN R5FSS0 reports LOCKSTEP_PERMITTED (0x100) clear in GET_STATUS (0xc400) of processor 0x06, PROC_REQUEST 0x06 from host 12, SET_CONFIG bv 0x1000 flags 0, then SET_CONFIG bv 0x2000 clear 0x100: NAK, and GET_STATUS still bv 0x1000, means the model is right */
    if (!(s->r5_lockstep_en & bit)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CONFIG of R5 processor 0x%02x %s "
                      "LOCKSTEP, read-only on a split-only cluster "
                      "(LOCKSTEP_PERMITTED clear; set 0x%08x clear "
                      "0x%08x): NAK\n", id,
                      (set & TI_DMSC_R5_CFG_LOCKSTEP) ? "sets" : "clears",
                      set, clr);
        return false;
    }
    /* HW-VERIFY(tisci): SET_CONFIG (0xc100) that sets or clears LOCKSTEP on core 1 of an R5F cluster is NAKed; TI: not found in the documents held; TI Linux ti_k3_r5_remoteproc.c says "LockStep and TEINIT config is only allowed with Core0" and never sends it for core 1, so the firmware's answer is a choice; check: on a lockstep-capable cluster PROC_REQUEST processor 0x07 (R5FSS0 core 1) from host 12 and send SET_CONFIG with config_flags_1_clear = 0x100: NAK means the model is right */
    if (r5 & 1) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CONFIG of R5 processor 0x%02x %s "
                      "LOCKSTEP, configurable on core 0 only: NAK\n", id,
                      (set & TI_DMSC_R5_CFG_LOCKSTEP) ? "sets" : "clears");
        return false;
    }
    if (set & TI_DMSC_R5_CFG_LOCKSTEP) {
        s->r5_lockstep |= bit;
    } else {
        s->r5_lockstep &= ~bit;
    }
    trace_dmsc_r5_lockstep(r5 / 2, !!(s->r5_lockstep & bit),
                           !!(s->r5_lockstep_eff & bit));
    return true;
}

void ti_dmsc_r5_proc_flags(TIDmscState *s, uint8_t proc_id,
                           uint32_t *config, uint32_t *status)
{
    for (size_t i = 0; s->r5_table && i < s->r5_table->num_r5s; i++) {
        uint32_t bit = 1U << (i / 2);

        if (s->r5_table->r5s[i].proc_id != proc_id) {
            continue;
        }
        *config &= ~TI_DMSC_R5_CFG_LOCKSTEP;
        if (s->r5_lockstep & bit) {
            *config |= TI_DMSC_R5_CFG_LOCKSTEP;
        }
        if (s->r5_lockstep_en & bit) {
            *status |= TI_DMSC_R5_STATUS_LOCKSTEP_PERMITTED;
        }
    }
}

/*
 * SEC_MMR (TIFS-side registers, register workbook sheets 238 MCU_SEC_MMR0
 * and 239 SEC_MMR0). A block per cluster: MAIN R5FSS0-2 at 0x45a40000,
 * 0x45a41000, 0x45a42000 (SEC_MMR0_BOOT_CTRL), MCU R5FSS0 at 0x45a50000
 * (MCU_SEC_MMR0_CFG0):
 *  0x000 PID (R): 61800213h MCU, 61800214h MAIN (the sheet has it once,
 *        at 0x45a40000; clusters 1 and 2 read 0 there).
 *  0x020 CLSTRn_DEF (R) 2FF10h: two cores, not a DSP, R5.
 *  0x040 CLSTRn_CFG: bit 0 LOCKSTEP (R/W with LOCKSTEP_EN, else read-only
 *        0, a write logged), 1 TEINIT, 2 DBG_NO_CLKSTOP, 3 LOCKSTEP_EN (R,
 *        the eFuse), 4 MEM_INIT_DIS, 31:5 "Reserved for future use" R/W.
 *  0x080 CLSTRn_PMCTRL, 0x090 CLSTRn_PMSTAT (R) 0, "Not used for Pulsar".
 *  0x100 + 0x80 x core: COREm_CFG (NMFI_EN 15, TCM_RSTBASE 11, BTCM_EN 7,
 *        ATCM_EN 3; reset 880h); +0x10 BOOTVECT_LO (31:7), +0x14
 *        BOOTVECT_HI (15:0); +0x20 PMCTRL (bit 0 CORE_HALT); +0x30 PMSTAT
 *        (R: 0 WFI and 1 WFE, each 0 while the core is in that state
 *        as sheet 239 gives it, 3 CLK_GATE 1 while the clock is stopped;
 *        a core off, held in reset or with no vCPU reads the reset 0).
 * These are the same state TISCI's SET_CONFIG, SET_CTRL and GET_STATUS
 * work on. The bootstraps are sampled when the core leaves reset; a
 * CORE_HALT write acts at once. SEC_MMR0_DBG_CTRL (0x45944000 + 0x1000 x
 * cluster) and MCU_SEC_MMR0_DBG_CTRL (0x45950000): COREm_DBG_CFG at 0x40 x
 * core, DBGEN 15:12 and NIDEN 11:8, reset AA00h, driving the core's
 * DBGENm/NIDENm (r5_dbg_apply()). On the SoC only TIFS reaches these registers
 * (firewalled); here any master does. The rest reads 0, writes are
 * ignored, logged as guest errors.
 */
#define R5_SECMMR_PID           0x000
#define R5_SECMMR_CLSTR_DEF     0x020
#define R5_CLSTR0_CFG           0x040
#define R5_SECMMR_CLSTR_PMCTRL  0x080
#define R5_SECMMR_CLSTR_PMSTAT  0x090
#define R5_SECMMR_CORE0         0x100
#define R5_SECMMR_CORE_CFG      0x00
#define R5_SECMMR_BOOTVECT_LO   0x10
#define R5_SECMMR_BOOTVECT_HI   0x14
#define R5_SECMMR_PMCTRL        0x20
#define R5_SECMMR_PMSTAT        0x30
#define R5_CLSTR_LOCKSTEP       0x01U
#define R5_CLSTR_STORED         0xfffffff6U
#define R5_CLSTR_LOCKSTEP_EN    0x08U
#define R5_CORE_CFG_NMFI_EN     0x8000U
#define R5_CORE_CFG_TCM_RSTBASE 0x0800U
#define R5_CORE_CFG_BTCM_EN     0x0080U
#define R5_CORE_CFG_ATCM_EN     0x0008U

/* The cluster of a SEC_MMR block: MCU 0, MAIN 1-3; -1: none. */
static int r5_secmmr_cluster(hwaddr addr)
{
    switch (addr >> 12) {
    case 0x10:
        return 0;
    case 0x0: case 0x1: case 0x2:
        return 1 + (addr >> 12);
    default:
        return -1;
    }
}

static uint32_t r5_core_cfg_reg(TIDmscState *s, int r5)
{
    uint32_t f = s->r5_config[r5];

    return (f & TI_DMSC_R5_CFG_NMFI_EN ? R5_CORE_CFG_NMFI_EN : 0) |
           (f & TI_DMSC_R5_CFG_TCM_RSTBASE ? R5_CORE_CFG_TCM_RSTBASE : 0) |
           (f & TI_DMSC_R5_CFG_BTCM_EN ? R5_CORE_CFG_BTCM_EN : 0) |
           (f & TI_DMSC_R5_CFG_ATCM_EN ? R5_CORE_CFG_ATCM_EN : 0);
}

/*
 * COREm_PMSTAT. Sheet 239 (SEC_MMR0): WFI reads 0 while Core0 is in WFI,
 * WFE likewise; CLK_GATE means the clock is stopped by WFI or WFE;
 * reset 0h. So a running core reads 3h, one halted in
 * WFI 2h, in WFE 1h (with CLK_GATE 8h unless DBG_NO_CLKSTOP), and a core
 * that is off, held or absent the reset value 0h (both standby lines
 * asserted, the clock not counted as gated). The TISCI status flags stay
 * active-high (ti_dmsc_r5_status()).
 * HW-VERIFY(r5f): PMSTAT WFI/WFE are active-low (0 = in WFI/WFE), and a core held in reset or powered off reads 0h; TI: sheet 239 (SEC_MMR0) gives WFI as 0 while Core0 is in WFI (WFE alike), reset 0h; sheet 238 (MCU_SEC_MMR0) names the bit Core0 WFI with no polarity, so the MCU cluster follows sheet 239 (same R5FSS wrapper); TISCI's status_flags (active-high "Set if") come from TIFS, not from this register directly; check: TIFS debug build or JTAG reads 0x45A40130 with MAIN R5FSS0 core 0 off (expect 0h), running a loop (3h) and idle in WFI (Ah)
 */
static uint32_t r5_pmstat(TIDmscState *s, int r5)
{
    CPUState *cs = r5_cpu(s, r5);
    uint32_t st;

    if (!cs || ARM_CPU(cs)->power_state == PSCI_OFF) {
        return 0;
    }
    st = ti_dmsc_r5_status(s, r5);
    return (st & TI_DMSC_R5_STATUS_WFI ? 0 : 1) |
           (st & TI_DMSC_R5_STATUS_WFE ? 0 : 2) |
           (st & TI_DMSC_R5_STATUS_CLK_GATED ? 8 : 0);
}

static uint64_t r5_secmmr_read(void *opaque, hwaddr addr, unsigned size)
{
    TIDmscState *s = opaque;
    int c = r5_secmmr_cluster(addr);
    hwaddr off = addr & 0xfff;
    uint32_t v = 0;
    bool known = c >= 0;

    if (c < 0) {
        /* nothing */
    } else if (off == R5_SECMMR_PID) {
        v = c == 0 ? 0x61800213 : c == 1 ? 0x61800214 : 0;
        known = c < 2;
    } else if (off == R5_SECMMR_CLSTR_DEF) {
        v = 0x0002ff10;
    } else if (off == R5_CLSTR0_CFG) {
        v = s->r5_clstr_cfg[c] |
            ((s->r5_lockstep >> c) & 1 ? R5_CLSTR_LOCKSTEP : 0) |
            ((s->r5_lockstep_en >> c) & 1 ? R5_CLSTR_LOCKSTEP_EN : 0);
    } else if (off == R5_SECMMR_CLSTR_PMCTRL ||
               off == R5_SECMMR_CLSTR_PMSTAT) {
        v = 0;
    } else if (off >= R5_SECMMR_CORE0 && off < R5_SECMMR_CORE0 + 0x100) {
        int r5 = 2 * c + ((off - R5_SECMMR_CORE0) >> 7);

        switch (off & 0x7f) {
        case R5_SECMMR_CORE_CFG:
            v = r5_core_cfg_reg(s, r5);
            break;
        case R5_SECMMR_BOOTVECT_LO:
            v = (uint32_t)s->r5_bootvector[r5];
            break;
        case R5_SECMMR_BOOTVECT_HI:
            v = (uint32_t)(s->r5_bootvector[r5] >> 32);
            break;
        case R5_SECMMR_PMCTRL:
            v = s->r5_ctrl[r5] & TI_DMSC_R5_CTRL_CORE_HALT;
            break;
        case R5_SECMMR_PMSTAT:
            v = r5_pmstat(s, r5);
            break;
        default:
            known = false;
        }
    } else {
        known = false;
    }
    if (!known) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: SEC_MMR read at 0x%08" PRIx64
                      ": no register (sheets MCU_SEC_MMR0, SEC_MMR0)\n",
                      TI_DMSC_R5_SECMMR_BASE + addr);
    }
    trace_dmsc_r5_secmmr_read(TI_DMSC_R5_SECMMR_BASE + addr, v);
    return v;
}

static void r5_secmmr_clstr_cfg_write(TIDmscState *s, int c, uint32_t val)
{
    uint32_t bit = 1U << c;

    s->r5_clstr_cfg[c] = val & R5_CLSTR_STORED;
    if (!!(val & R5_CLSTR_LOCKSTEP) == !!(s->r5_lockstep & bit)) {
        return;
    }
    if (!(s->r5_lockstep_en & bit)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: CLSTR0_CFG of R5 cluster "
                      "%d: LOCKSTEP read-only without LOCKSTEP_EN, "
                      "ignored\n", c);
        return;
    }
    s->r5_lockstep ^= bit;
    trace_dmsc_r5_lockstep(c, !!(s->r5_lockstep & bit),
                           !!(s->r5_lockstep_eff & bit));
}

static void r5_secmmr_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    TIDmscState *s = opaque;
    int c = r5_secmmr_cluster(addr);
    hwaddr off = addr & 0xfff;
    bool known = c >= 0;

    trace_dmsc_r5_secmmr_write(TI_DMSC_R5_SECMMR_BASE + addr, val);
    if (c < 0) {
        /* nothing */
    } else if (off == R5_CLSTR0_CFG) {
        r5_secmmr_clstr_cfg_write(s, c, val);
    } else if (off == R5_SECMMR_PID || off == R5_SECMMR_CLSTR_DEF ||
               off == R5_SECMMR_CLSTR_PMCTRL ||
               off == R5_SECMMR_CLSTR_PMSTAT) {
        /* read-only */
    } else if (off >= R5_SECMMR_CORE0 && off < R5_SECMMR_CORE0 + 0x100) {
        int r5 = 2 * c + ((off - R5_SECMMR_CORE0) >> 7);

        switch (off & 0x7f) {
        case R5_SECMMR_CORE_CFG:
            s->r5_config[r5] =
                (s->r5_config[r5] & TI_DMSC_R5_CFG_SINGLE_CORE) |
                (val & R5_CORE_CFG_NMFI_EN ? TI_DMSC_R5_CFG_NMFI_EN : 0) |
                (val & R5_CORE_CFG_TCM_RSTBASE ?
                 TI_DMSC_R5_CFG_TCM_RSTBASE : 0) |
                (val & R5_CORE_CFG_BTCM_EN ? TI_DMSC_R5_CFG_BTCM_EN : 0) |
                (val & R5_CORE_CFG_ATCM_EN ? TI_DMSC_R5_CFG_ATCM_EN : 0);
            break;
        case R5_SECMMR_BOOTVECT_LO:
            r5_set_bootvector(s, r5, (s->r5_bootvector[r5] & ~0xffffffffULL) |
                                     (uint32_t)val);
            break;
        case R5_SECMMR_BOOTVECT_HI:
            r5_set_bootvector(s, r5, (uint32_t)s->r5_bootvector[r5] |
                                     ((val & 0xffff) << 32));
            break;
        case R5_SECMMR_PMCTRL:
            s->r5_ctrl[r5] = (s->r5_ctrl[r5] & ~TI_DMSC_R5_CTRL_CORE_HALT) |
                             (val & TI_DMSC_R5_CTRL_CORE_HALT);
            trace_dmsc_r5_ctrl(s->r5_table->r5s[r5].proc_id, s->r5_ctrl[r5]);
            ti_dmsc_r5_update(s, r5);
            break;
        case R5_SECMMR_PMSTAT:
            break;
        default:
            known = false;
        }
    } else {
        known = false;
    }
    if (!known) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: SEC_MMR write 0x%08" PRIx64
                      " at 0x%08" PRIx64 ": no register (sheets "
                      "MCU_SEC_MMR0, SEC_MMR0)\n", val,
                      TI_DMSC_R5_SECMMR_BASE + addr);
    }
}

static const MemoryRegionOps r5_secmmr_ops = {
    .read = r5_secmmr_read,
    .write = r5_secmmr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/* DBG_CTRL: the R5 entry of an offset from 0x45944000, -1 if none. */
static int r5_secmmr_dbg_entry(hwaddr addr)
{
    hwaddr blk = addr >> 12, off = addr & 0xfff;
    int c = blk < 3 ? 1 + (int)blk : blk == 0xc ? 0 : -1;

    if (c < 0 || (off != 0x00 && off != 0x40)) {
        return -1;
    }
    return 2 * c + (off >> 6);
}

static uint64_t r5_secmmr_dbg_read(void *opaque, hwaddr addr, unsigned size)
{
    TIDmscState *s = opaque;
    int r5 = r5_secmmr_dbg_entry(addr);
    uint32_t v = 0;

    if (r5 < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: SEC_MMR read at 0x%08" PRIx64
                      ": no register (DBG_CTRL)\n",
                      TI_DMSC_R5_SECMMR_DBG_BASE + addr);
    } else {
        v = s->r5_dbg_cfg[r5];
    }
    trace_dmsc_r5_secmmr_read(TI_DMSC_R5_SECMMR_DBG_BASE + addr, v);
    return v;
}

static void r5_secmmr_dbg_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    TIDmscState *s = opaque;
    int r5 = r5_secmmr_dbg_entry(addr);

    trace_dmsc_r5_secmmr_write(TI_DMSC_R5_SECMMR_DBG_BASE + addr, val);
    if (r5 < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: SEC_MMR write 0x%08" PRIx64
                      " at 0x%08" PRIx64 ": no register (DBG_CTRL)\n", val,
                      TI_DMSC_R5_SECMMR_DBG_BASE + addr);
        return;
    }
    s->r5_dbg_cfg[r5] = val & R5_DBG_CFG_MASK;
    r5_dbg_apply(s, r5);
}

static const MemoryRegionOps r5_secmmr_dbg_ops = {
    .read = r5_secmmr_dbg_read,
    .write = r5_secmmr_dbg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

void ti_dmsc_r5_init_secmmr(TIDmscState *s)
{
    memory_region_init_io(&s->r5_secmmr, OBJECT(s), &r5_secmmr_ops, s,
                          "ti-dmsc.sec-mmr", TI_DMSC_R5_SECMMR_SIZE);
    memory_region_init_io(&s->r5_secmmr_dbg, OBJECT(s), &r5_secmmr_dbg_ops,
                          s, "ti-dmsc.sec-mmr-dbg",
                          TI_DMSC_R5_SECMMR_DBG_SIZE);
    qdev_init_gpio_out_named(DEVICE(s), s->r5_lockstep_out, "r5-lockstep",
                             TI_DMSC_R5_CLUSTERS);
}

/*
 * The TCM auto-initialisation: on power-up the hardware zeroes both TCMs
 * (ECC init) unless MEM_INIT_DIS is set; TI Linux relies on it for the
 * J721S2 family and J784S4 (ti_k3_r5_remoteproc.c, tcm_ecc_autoinit, skips
 * its own memzero). Here at each off-to-ON change of the device, before
 * the core can run.
 */
/* HW-VERIFY(tisci): when an R5F core's device goes from off to ON its ATCM and BTCM are zeroed by the hardware (ECC auto-initialisation) unless config flag MEM_INIT_DIS (0x4000) is set; TI: from TI Linux ti_k3_r5_remoteproc.c l.794 (tcm_ecc_autoinit, true for ti,j721s2-r5fss, so the driver skips its own memset); TRM text not established in this pass; check: from Linux write a pattern into a stopped MAIN R5F's ATCM (devmem2 0x05C00000 w 0xA5A5A5A5 while its device is ON and the core halted), put the device (AUTO_OFF) and get it (ON) again with TISCI, read 0x05C00000: 0 means the hardware cleared it */
void ti_dmsc_r5_power_on(TIDmscState *s, int r5)
{
    r5_lockstep_latch(s, r5);
    if (!r5_cpu(s, r5)) {
        return;
    }
    trace_dmsc_r5_tcm_init(s->r5_table->r5s[r5].proc_id,
                           !(s->r5_clstr_cfg[r5 / 2] & R5_CLSTR_MEM_INIT_DIS));
    if (!(s->r5_clstr_cfg[r5 / 2] & R5_CLSTR_MEM_INIT_DIS)) {
        qemu_irq_pulse(s->r5_tcm_init[r5]);
    }
}

/*
 * The R5's TCM bootstraps from the SET_CONFIG flags, latched at the core's
 * reset (r5_on_work()): ATCM_EN -> CPUn_INITRAMA, BTCM_EN -> CPUn_INITRAMB,
 * TCM_RSTBASE -> CPUn_LOCZRAMA (TRM SPRUJ52E 6.3.2.3, 6.3 l.421-427; TI
 * Linux 11.02.18 ti_k3_r5_remoteproc.c sets them from ti,atcm-enable,
 * ti,btcm-enable, ti,loczrama; TI U-Boot ti_k3_r5f_rproc.c the same). The
 * CPU's TCM region registers reset from them (ARM DDI 0460D 4.3.23/24).
 */
static void r5_tcm_bootstraps(TIDmscState *s, int r5, CPUState *cs)
{
    ARMCPU *cpu = ARM_CPU(cs);
    uint32_t cfg = s->r5_config[r5];

    cpu->tcm_initrama = cfg & TI_DMSC_R5_CFG_ATCM_EN;
    cpu->tcm_initramb = cfg & TI_DMSC_R5_CFG_BTCM_EN;
    cpu->tcm_loczrama = cfg & TI_DMSC_R5_CFG_TCM_RSTBASE;
}

/*
 * A MAIN R5F's power is its LPSC's: TISCI PROC_BOOT says TIFS handles the
 * LPSC "only for MCU R5F core 0 and core 1" (the DM runs on the MCU R5F),
 * so a MAIN R5F's LPSC is the DM's to drive, through PSC0's registers.
 * TI's PDK SBL carries the DM's PM code (rm_pm_hal: device_set_state,
 * dev_list_LPSC_*, in sbl_mmcsd_img_combined 11.02.02.10) and powers the
 * MAIN R5Fs that way: no TISCI SET_DEVICE of 339-344 reaches TIFS. The
 * model's own SET_DEVICE drives the same LPSC (ti-dmsc.c), so both paths
 * meet in the PSC. The MCU R5Fs keep their TISCI state (TIFS's LPSC
 * function, SET_CTRL R5_LPSC; their PSC is WKUP_PSC0's).
 * HW-VERIFY(r5f): a MAIN R5F core is powered (runs once out of local reset and CORE_HALT) exactly while its PSC0 LPSC (93, 94, 96, 97, 122, 123) is in Enable (the domain's PDSTAT is not looked at), also when the DM wrote PSC0 itself; module reset (SyncReset) or Disable stops it; TI: TISCI PROC_BOOT (LPSC control in TIFS only for the MCU R5F), TRM 5.2.2 Table 5-11 (LPSCs), the core's dependence on MDSTAT is not said; check: TI's SBL with the multicore appimage on the EVM prints MCU2_0 ... MCU4_1 running; with a MAIN R5F running WFI-free code, PSC0 MDCTL_93 (0x00400B74) NEXT = 2 and PTCMD (0x00400120) GO of its domain: the core stops
 */
static int r5_psc_power(TIDmscState *s, int r5)
{
    return r5 >= 2 ? ti_dmsc_dev_psc_enabled(s, s->r5_table->r5s[r5].dev_id)
                   : -1;
}

bool ti_dmsc_r5_dev_on(TIDmscState *s, int r5)
{
    int psc = r5_psc_power(s, r5);

    return psc >= 0 ? psc :
           s->dev_prog_state[s->r5_table->r5s[r5].dev_id] ==
           TISCI_MSG_VALUE_DEVICE_SW_STATE_ON;
}

/*
 * The PSC's "lpsc-on" edge is a MAIN R5F's only power-on, whoever moved
 * the LPSC: a register write, or the DMSC's own SET_DEVICE or
 * SET_DEVICE_RESETS of the core or of a device sharing its LPSC (RTI28-33,
 * ti-dmsc-j784s4-psc.c). In a machine reset the DMSC resets the cores
 * itself.
 */
void ti_dmsc_r5_lpsc(TIDmscState *s, uint32_t dev_id, bool on)
{
    int r5 = ti_dmsc_r5_by_dev(s, dev_id);

    if (r5 < 2 || resettable_is_in_reset(OBJECT(s))) {
        return;
    }
    if (on) {
        ti_dmsc_r5_power_on(s, r5);
    }
    ti_dmsc_r5_update(s, r5);
}

void ti_dmsc_r5_tisci_power(TIDmscState *s, int r5, bool was_on)
{
    if (r5 < 0) {
        return;
    }
    /* an MCU R5F, or an R5F whose LPSC the DMSC does not drive */
    if (r5_psc_power(s, r5) < 0 && !was_on && ti_dmsc_r5_dev_on(s, r5)) {
        ti_dmsc_r5_power_on(s, r5);
    }
    ti_dmsc_r5_update(s, r5);
}

void ti_dmsc_r5_update(TIDmscState *s, int r5)
{
    CPUState *cs = r5_cpu(s, r5);
    uint32_t bit;
    uint16_t dev;
    bool run;

    if (!cs) {
        return;
    }
    bit = 1U << r5;
    dev = s->r5_table->r5s[r5].dev_id;
    /* HW-VERIFY(r5f): a MAIN R5F's local reset is the TISCI one only (SET_DEVICE_RESETS bit 0): an MDCTL.LRSTZ written straight into PSC0 (not through TISCI) does not hold the core, CORE_HALT does; TI: TRM 6.3.2.4.3 gives the R5FSS a CPUn_RST input per core besides CPUn_HALT without naming what drives it, and 6.3.2.11's boot sequence releases reset as well as HALT; TI's DM does a local reset as an LRSTZ write (lpsc_module_set_local_reset, in the mcu1_0 image; TI's SBL asks for it with Sciclient_pmSetModuleRst, a TISCI SET_DEVICE_RESETS), so LRSTZ likely drives CPUn_RST and this reading is the weaker one; check: with a MAIN R5F running and HALT clear, PSC0 MDCTL_93 (0x00400B74) LRSTZ (bit 8) 0: the core stops if LRSTZ gates it (the model's reading then wrong), keeps running if not */
    run = ti_dmsc_r5_dev_on(s, r5) &&
          !(s->dev_resets[dev] & TI_DMSC_R5_LRST) &&
          !(s->r5_ctrl[r5] & (TI_DMSC_R5_CTRL_CORE_HALT |
                              TI_DMSC_R5_CTRL_R5_RESET)) &&
          !(s->r5_lpsc_off & bit);
    if (run && (r5 & 1) && (s->r5_lockstep_eff & (1U << (r5 / 2)))) {
        /* Lockstep: CPU1 is CPU0's checker, never started (TRM 6.3.2.2). */
        trace_dmsc_r5_held(s->r5_table->r5s[r5].proc_id);
        run = false;
    }
    if (run == !!(s->r5_running & bit)) {
        return;
    }
    trace_dmsc_r5_run(s->r5_table->r5s[r5].proc_id, run,
                      s->r5_bootvector[r5]);
    if (run) {
        s->r5_running |= bit;
        r5_tcm_bootstraps(s, r5, cs);
        async_run_on_cpu(cs, r5_on_work, RUN_ON_CPU_HOST_INT(
            (s->r5_clstr_cfg[r5 / 2] & R5_CLSTR_TEINIT ? R5_ON_TEINIT : 0) |
            (s->r5_config[r5] & TI_DMSC_R5_CFG_NMFI_EN ? R5_ON_NMFI : 0)));
    } else {
        s->r5_running &= ~bit;
        async_run_on_cpu(cs, cpu_off_work, RUN_ON_CPU_NULL);
    }
}

/* HW-VERIFY(tisci): GET_STATUS of an R5F processor sets WFE (0x1) while the core is halted in WFE, WFI (0x2) while it is halted in WFI or off, and no other status flag except LOCKSTEP_PERMITTED (0x100) on a cluster the eFuse allows lockstep for; CLK_GATED (0x4) with WFE or WFI while the cluster's CLSTR_CFG DBG_NO_CLKSTOP is 0 (marks inside the function), SINGLECORE_ONLY never set; TI: security/PROC_BOOT R5 status_flags_1 gives WFE "Set if the core is in WFE state", WFI "Set if the core is in WFI state", CLK_GATED "Core Clock Stopped due to WFI or WFE state" (when the clock stops is not said; the model sets it at once); TI Linux ti_k3_r5_remoteproc.c tests WFI and LOCKSTEP_PERMITTED only; check: from Linux (host 12 owns the R5Fs after probe) read the status with a debug print in k3_r5_rproc_configure_mode() or TISCI GET_STATUS (0xc400) of processor 0x06 with the core off, running, and idle in WFI */
uint32_t ti_dmsc_r5_status(TIDmscState *s, int r5)
{
    CPUState *cs = r5_cpu(s, r5);

    if (!cs) {
        return 0;
    }
    /*
     * WFI: the vCPU is halted in WFI, or off (held in reset or halted; a
     * choice kept from the A72s). CLK_GATED ("Core Clock Stopped due to
     * WFI or WFE state", PMSTAT CLK_GATE) with it while the core runs and
     * CLSTR_CFG DBG_NO_CLKSTOP is 0 ("0 - CPU clocks stopped and
     * nCLOCKSTOPPED asserted in standby mode", reset 0). WFE or WFI as
     * the vCPU halted (cpu_wait_flags(), env.halt_reason).
     * HW-VERIFY(r5f): a core held in reset, halted or powered off reads status WFI without CLK_GATED; TI: TISCI PROC_BOOT "Set if the core is in WFI state", silent for a core that does not run; check: GET_STATUS of 0x06 before its device is turned on, read status_flags_1 bits 1 and 2
     * HW-VERIFY(r5f): a core in WFI with DBG_NO_CLKSTOP 0 reads CLK_GATED together with WFI at once; TI: Table 6-16 "0: CPU clocks stopped in standby", PMSTAT CLK_GATE "Clocked stopped due to WFI or WFE state", silent on timing; check: firmware executes WFI with interrupts masked, GET_STATUS from the A72, expect status 0x6
     */
    if (ARM_CPU(cs)->power_state == PSCI_OFF) {
        return TI_DMSC_R5_STATUS_WFI;
    }
    if (!qatomic_read(&cs->halted)) {
        return 0;
    }
    return cpu_wait_flags(cs) |
           (s->r5_clstr_cfg[r5 / 2] & R5_CLSTR_DBG_NO_CLKSTOP ? 0 :
            TI_DMSC_R5_STATUS_CLK_GATED);
}

static void r5_log_once(TIDmscState *s, int r5)
{
    uint8_t id = s->r5_table->r5s[r5].proc_id;
    const TIDmscProc *p = ti_dmsc_soc_proc(s->soc_data, id);

    if (!(s->r5_logged & (1U << r5)) && !r5_cpu(s, r5)) {
        s->r5_logged |= 1U << r5;
        qemu_log_mask(LOG_UNIMP,
                      "ti-dmsc: processor 0x%02x (%s): no R5 core runs; "
                      "owner, boot vector, config and control flags are "
                      "stored and read back\n", id, p ? p->name : "?");
    }
}

static bool r5_access(TIDmscState *s, int r5, uint8_t host, const char *msg,
                      bool free_ok)
{
    uint16_t owner = s->r5_owner[r5];
    uint8_t id = s->r5_table->r5s[r5].proc_id;
    const char *why;

    r5_log_once(s, r5);
    if (owner == host + 1) {
        return true;
    }
    if (!ti_dmsc_proc_permitted(s, id, host)) {
        why = "not a host of the SoC or not in the processor access list";
    } else if (owner && proc_msg_reads(msg)) {
        return true;
    } else if (owner) {
        why = "not the owner";
    } else if (!free_ok) {
        why = "not requested";
    } else {
        return true;
    }
    if (owner) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: %s for R5 processor 0x%02x from host %u (%s) "
                      "refused: %s; owner host %u (%s)\n", msg, id, host,
                      host_name(s, host), why, owner - 1,
                      host_name(s, owner - 1));
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: %s for R5 processor 0x%02x from host %u (%s) "
                      "refused: %s; no owner\n", msg, id, host,
                      host_name(s, host), why);
    }
    trace_dmsc_r5_refused(id, host, (int)owner - 1);
    return false;
}

/* GET_STATUS, WAIT_PROC_BOOT_STATUS: r5_access() lets a permitted host read */
bool ti_dmsc_r5_access(TIDmscState *s, int r5, uint8_t host, const char *msg)
{
    return r5_access(s, r5, host, msg, true);
}

bool ti_dmsc_r5_request(TIDmscState *s, int r5, uint8_t host)
{
    if (s->r5_owner[r5] &&
        ti_dmsc_proc_recovery(s, s->r5_table->r5s[r5].proc_id, host)) {
        s->r5_owner[r5] = 0;
    }
    if (!r5_access(s, r5, host, "PROC_REQUEST", true)) {
        return false;
    }
    s->r5_owner[r5] = host + 1;
    trace_dmsc_r5_owner(s->r5_table->r5s[r5].proc_id, host);
    return true;
}

bool ti_dmsc_r5_release(TIDmscState *s, int r5, uint8_t host)
{
    if (!r5_access(s, r5, host, "PROC_RELEASE", false)) {
        return false;
    }
    s->r5_owner[r5] = 0;
    trace_dmsc_r5_owner(s->r5_table->r5s[r5].proc_id, -1);
    return true;
}

bool ti_dmsc_r5_handover(TIDmscState *s, int r5, uint8_t host,
                         uint8_t new_host)
{
    if (!r5_access(s, r5, host, "PROC_HANDOVER", false)) {
        return false;
    }
    if (!ti_dmsc_proc_permitted(s, s->r5_table->r5s[r5].proc_id, new_host)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: PROC_HANDOVER for R5 processor 0x%02x from "
                      "host %u (%s) refused: host %u is not a host of the "
                      "SoC\n", s->r5_table->r5s[r5].proc_id, host,
                      host_name(s, host), new_host);
        return false;
    }
    s->r5_owner[r5] = new_host + 1;
    trace_dmsc_r5_owner(s->r5_table->r5s[r5].proc_id, new_host);
    return true;
}

/*
 * Configuration bits the firmware refuses (TI Linux 11.02.18
 * ti_k3_r5_remoteproc.c k3_r5_rproc_configure(), U-Boot 445b45042c63):
 * "LockStep configuration bit is Read-only on Split-mode _only_ devices
 * and system firmware will NACK any requests with the bit configured";
 * "Single-CPU configuration bit can only be configured on Core0 and
 * system firmware will NACK any requests with the bit configured". The
 * LOCKSTEP is the cluster's (r5_lockstep_config() above: NAKed without
 * LOCKSTEP_EN or on a core 1); SINGLE_CORE on a core 1 is NAKed; a NAK
 * stores nothing.
 */

bool ti_dmsc_r5_set_config(TIDmscState *s, int r5, uint8_t host,
                           uint64_t bootvector, uint32_t set, uint32_t clr)
{
    if (!r5_access(s, r5, host, "SET_CONFIG", false)) {
        return false;
    }
    if ((set & TI_DMSC_R5_CFG_SINGLE_CORE) && (r5 & 1)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CONFIG of R5 processor 0x%02x sets "
                      "SINGLE_CORE, configurable on core 0 only: NAK\n",
                      s->r5_table->r5s[r5].proc_id);
        return false;
    }
    if (!r5_lockstep_config(s, r5, set, clr)) {
        return false;
    }
    r5_set_bootvector(s, r5, bootvector);
    s->r5_config[r5] = ((s->r5_config[r5] & ~clr) | set) &
                       (R5_CFG_CORE_BITS | TI_DMSC_R5_CFG_SINGLE_CORE);
    /* the debug enables: DBG_CFG's 4-bit fields, 0xA enabled, 0 disabled */
    if ((set | clr) & TI_DMSC_R5_CFG_DBG_EN) {
        s->r5_dbg_cfg[r5] = (s->r5_dbg_cfg[r5] & ~0xf000U) |
                            (set & TI_DMSC_R5_CFG_DBG_EN ? 0xa000 : 0);
    }
    if ((set | clr) & TI_DMSC_R5_CFG_DBG_NIDEN) {
        s->r5_dbg_cfg[r5] = (s->r5_dbg_cfg[r5] & ~0x0f00U) |
                            (set & TI_DMSC_R5_CFG_DBG_NIDEN ? 0x0a00 : 0);
    }
    r5_dbg_apply(s, r5);
    /* the cluster's bits */
    if ((set | clr) & TI_DMSC_R5_CFG_TEINIT) {
        s->r5_clstr_cfg[r5 / 2] = (s->r5_clstr_cfg[r5 / 2] &
                                   ~R5_CLSTR_TEINIT) |
            (set & TI_DMSC_R5_CFG_TEINIT ? R5_CLSTR_TEINIT : 0);
    }
    if ((set | clr) & TI_DMSC_R5_CFG_MEM_INIT_DIS) {
        s->r5_clstr_cfg[r5 / 2] = (s->r5_clstr_cfg[r5 / 2] &
                                   ~R5_CLSTR_MEM_INIT_DIS) |
            (set & TI_DMSC_R5_CFG_MEM_INIT_DIS ? R5_CLSTR_MEM_INIT_DIS : 0);
    }
    trace_dmsc_r5_config(s->r5_table->r5s[r5].proc_id,
                         s->r5_bootvector[r5], r5_cfg_flags(s, r5));
    return true;
}

bool ti_dmsc_r5_set_ctrl(TIDmscState *s, int r5, uint8_t host,
                         uint32_t set, uint32_t clr)
{
    uint32_t tifs = TI_DMSC_R5_CTRL_R5_LPSC | TI_DMSC_R5_CTRL_R5_RESET;
    uint32_t stored = TI_DMSC_R5_CTRL_CORE_HALT;
    uint32_t bit = 1U << r5;
    uint16_t dev = s->r5_table->r5s[r5].dev_id;

    if (!r5_access(s, r5, host, "SET_CTRL", false)) {
        return false;
    }
    /*
     * R5_LPSC and R5_RESET (TISCI PROC_BOOT, "ARM R5" control_flags_1):
     * "The usage of R5_LPSC and R5_RESET is only for ... MCU R5F on the
     * J721E, J7200, J721S2 and J784S2 family of devices where the RM and
     * PM functions run on the MCU R5F" ("J784S2" read as J784S4: no part
     * of that name, and the J784S4's DM runs on the MCU R5F); "TIFS
     * provides a special function for handling the LPSC control only for
     * MCU R5F core 0 and core 1". On a MAIN R5F they are ignored and
     * logged (what the firmware answers there is not said). R5_RESET is
     * kept and read back; R5_LPSC "Reads will always return 0", its
     * effect shows in GET_DEVICE.
     * HW-VERIFY(r5f): SET_CTRL R5_LPSC and R5_RESET act on the J784S4's MCU R5F cores (0x01, 0x02); TI: TISCI PROC_BOOT names "J721E, J7200, J721S2 and J784S2 family" (no J784S4, no part J784S2); check: from the A72 with mcu_r5fss0_core1 in WFI, SET_CTRL 0x02 clear 0x2, GET_DEVICE 347 expect current_state OFF, then set 0x2 expect ON
     * HW-VERIFY(r5f): R5_LPSC / R5_RESET on a MAIN R5F are ACKed and ignored; TI: silent; check: SET_CTRL 0x06 set 0x4 with the core running, expect ACK or NAK and whether the core stops
     * HW-VERIFY(r5f): R5_RESET reads back in GET_STATUS control_flags_1 bit 2; TI: only R5_LPSC is said to read 0; check: SET_CTRL 0x02 set 0x4, GET_STATUS control_flags_1
     */
    if (((set | clr) & tifs) && r5 >= 2) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CTRL of R5 processor 0x%02x: R5_LPSC and "
                      "R5_RESET are for the MCU R5F only, ignored\n",
                      s->r5_table->r5s[r5].proc_id);
    } else if ((set | clr) & tifs) {
        stored |= TI_DMSC_R5_CTRL_R5_RESET;
        if (set & TI_DMSC_R5_CTRL_R5_LPSC) {
            if (s->r5_lpsc_off & bit) {
                s->r5_lpsc_off &= ~bit;
                ti_dmsc_dev_refresh(s, dev);
                if (s->dev_prog_state[dev] ==
                    TISCI_MSG_VALUE_DEVICE_SW_STATE_ON) {
                    ti_dmsc_r5_power_on(s, r5);
                }
            }
        } else if ((clr & TI_DMSC_R5_CTRL_R5_LPSC) &&
                   !(s->r5_lpsc_off & bit)) {
            s->r5_lpsc_off |= bit;
            ti_dmsc_dev_refresh(s, dev);
        }
    }
    s->r5_ctrl[r5] = (s->r5_ctrl[r5] & ~(clr & stored)) | (set & stored);
    trace_dmsc_r5_ctrl(s->r5_table->r5s[r5].proc_id, s->r5_ctrl[r5]);
    ti_dmsc_r5_update(s, r5);
    return true;
}

bool ti_dmsc_r5_lpsc_off(TIDmscState *s, uint32_t dev_id)
{
    for (size_t i = 0; s->r5_lpsc_off && i < s->r5_table->num_r5s; i++) {
        if (s->r5_table->r5s[i].dev_id == dev_id) {
            return s->r5_lpsc_off & (1U << i);
        }
    }
    return false;
}

uint64_t ti_dmsc_r5_bootvector(TIDmscState *s, int r5)
{
    return s->r5_bootvector[r5];
}

uint32_t ti_dmsc_r5_config(TIDmscState *s, int r5)
{
    return r5_cfg_flags(s, r5);
}

uint32_t ti_dmsc_r5_ctrl(TIDmscState *s, int r5)
{
    return s->r5_ctrl[r5];
}

void ti_dmsc_r5_realize(TIDmscState *s)
{
    s->r5_table = ti_dmsc_soc_r5s(s->soc_data);
    assert(!s->r5_table || s->r5_table->num_r5s <= TI_DMSC_MAX_R5);
}

void ti_dmsc_set_r5_rom_split(TIDmscState *s, uint32_t mask)
{
    s->r5_rom_split = mask;
}

void ti_dmsc_r5_reset(TIDmscState *s)
{
    memset(s->r5_owner, 0, sizeof(s->r5_owner));
    for (size_t i = 0; i < TI_DMSC_MAX_R5; i++) {
        s->r5_ctrl[i] = TI_DMSC_R5_CTRL_CORE_HALT;
        s->r5_config[i] = R5_CFG_RESET;
        s->r5_dbg_cfg[i] = R5_DBG_CFG_RESET;
        r5_dbg_apply(s, i);
        r5_set_bootvector(s, i, i < 2 ? R5_BOOTVEC_RESET_MCU :
                                        R5_BOOTVEC_RESET_MAIN);
    }
    s->r5_lpsc_off = 0;
    s->r5_logged = 0;
    memset(s->r5_clstr_cfg, 0, sizeof(s->r5_clstr_cfg));
    /* lockstep where the fuse permits it and the ROM did not ask split */
    s->r5_lockstep = s->r5_lockstep_en & ~s->r5_rom_split;
    for (int c = 0; c < TI_DMSC_R5_CLUSTERS; c++) {
        r5_lockstep_apply(s, c);
    }
    /*
     * The CPUs themselves go off again with the machine's reset: the
     * board's reset handlers reset every R5 CPU (start-powered-off) on
     * each boot path (hw/arm/j784s4-evm.c).
     */
    s->r5_running = 0;
    /* HW-VERIFY(tisci): with MCU R5FSS0 core 0 booted by the ROM, TIFS reports processor 0x01 free, released (control flags 0, no CORE_HALT), configured with the TCM bootstraps it runs with, and its device 346 ON for the boot host (GET_DEVICE programmed ON; current_state follows WKUP_PSC0 LPSC 19, which the PSC model starts in SwRstDisable, so it reads OFF although the core runs), and serves PROC_REQUEST/SET_CONFIG/SET_DEVICE_RESETS/PROC_RELEASE for it like any R5F (PDK SBL reboots MCU1_0 into its app this way); TI: silent on the boot-time state; TRM 4.2.3 Figure 4-3 only says SMS releases reset to MCU CPU0 and CPU1; check: from the R5 SPL (host 4) send GET_STATUS (0xc400) of processor 0x01 and GET_DEVICE (0x0201) of device 346 before any other message: compare control_flags_1 (model 0), config_flags_1 (model ATCM_EN|BTCM_EN|TCM_RSTBASE as booted) and the device states (model programmed ON, current OFF; on the board current must read ON, as the core runs) */
    if (s->r5_mcu0_cpu && s->r5_table && s->r5_cpus) {
        ARMCPU *cpu = ARM_CPU(qemu_get_cpu(s->r5_cpu_first));

        /*
         * MCU R5FSS0 core 0 is a CPU the machine starts (TRM SPRUJ52E
         * 4.2.3 Figure 4-3: "SMS Releases Reset to MCU CPU0 and CPU1",
         * then MCU ROM boots): its entry starts released and running,
         * with the TCM bootstraps the machine gave the CPU, its device ON
         * (ti_dmsc_r5_mcu0_boot_state() in ti-dmsc.c). From then on it
         * is a processor as the others: PROC_* and its device's resets
         * and state stop and restart it (TI PDK SBL's own handoff, TI
         * U-Boot's R5 SPL shutdown).
         */
        s->r5_ctrl[0] = 0;
        s->r5_config[0] =
            (cpu->tcm_initrama ? TI_DMSC_R5_CFG_ATCM_EN : 0) |
            (cpu->tcm_initramb ? TI_DMSC_R5_CFG_BTCM_EN : 0) |
            (cpu->tcm_loczrama ? TI_DMSC_R5_CFG_TCM_RSTBASE : 0);
        s->r5_running = 1;
    }
}

/*
 * A MAIN-domain reset: the MAIN R5 clusters (R5FSS0-2, table entries 2-7)
 * back to their reset state and stopped; MCU R5FSS0 (entries 0 and 1)
 * keeps owner, boot vector, config, control flags and run state. So does
 * a MAIN R5F core whose LPSC a MAIN warm reset left alone (MDCTL.RESETISO,
 * TRM SPRUJ52E 5.3.7.5 step 3 and its Note: "resets and clocks are not
 * affected"), and its cluster's configuration with it: the core runs on.
 */
void ti_dmsc_r5_main_reset(TIDmscState *s)
{
    uint32_t iso_clusters = 0;

    if (!s->r5_table) {
        return;
    }
    for (size_t r5 = 2; r5 < s->r5_table->num_r5s; r5++) {
        if (ti_dmsc_dev_reset_isolated(s, s->r5_table->r5s[r5].dev_id)) {
            iso_clusters |= 1U << (r5 / 2);
            continue;
        }
        r5_set_bootvector(s, r5, R5_BOOTVEC_RESET_MAIN);
        s->r5_config[r5] = R5_CFG_RESET;
        s->r5_dbg_cfg[r5] = R5_DBG_CFG_RESET;
        r5_dbg_apply(s, r5);
        s->r5_owner[r5] = 0;
        s->r5_ctrl[r5] = TI_DMSC_R5_CTRL_CORE_HALT;
        ti_dmsc_r5_update(s, r5);
    }
    for (int c = 1; c < TI_DMSC_R5_CLUSTERS; c++) {
        if (iso_clusters & (1U << c)) {
            continue;
        }
        s->r5_clstr_cfg[c] = 0;
        s->r5_lockstep = (s->r5_lockstep & ~(1U << c)) |
                         (s->r5_lockstep_en & (1U << c));
        r5_lockstep_apply(s, c);
    }
}

/*
 * C7x processors: J784S4 C71SS0-3, TISCI processor ids 0x30-0x33 (TI's
 * TISCI J784S4 processors page, also docs/j784s4/blocks/c7x/model.md).
 * No C7x code
 * runs; the firmware's processor state is kept so that GET_STATUS reads
 * back what was set (TISCI PROC_BOOT.html, 12.02.03, read 2026-11-29):
 *  - REQUEST: "Only one host can get control from access list"; ACK if
 *    the processor is unclaimed. RELEASE, HANDOVER, SET_CONFIG, SET_CTRL:
 *    "Only the host with current control of the processor". GET_STATUS
 *    and WAIT_PROC_BOOT_STATUS: "Any host within the access control
 *    list", owner or not. The access list is the security board
 *    configuration's (not in the documents held); here any host of the
 *    SoC's host table may request a free C7x and read its status (Linux,
 *    host 12, requests them itself at probe; TI Linux 11.02.18
 *    ti_k3_dsp_remoteproc.c l.153-163, released by k3_release_tsp()).
 *  - SET_CONFIG: "will return failure if the bits 6:0 of the
 *    bootvector_lo are non-zero" (NAK, nothing stored); config_flags_1
 *    set/clear stored. The page's C7x config flags: L2_PIPELINE_LATENCY
 *    bits 3:0 ("valid values: 1 to 5"), L2_ACCESS_LATENCY bits 7:4 ("2 to
 *    5"); a value outside these is stored and logged as a guest error
 *    (whether the firmware NAKs it is not said). Start value 0: the
 *    silicon defaults are not in the documents held (searched: SPRUJ52E
 *    6.4, the workbook sheets for "latency", the PDK sciclient).
 *  - SET_CTRL: the page's C7x control_flags_1: "Not supported." ACKed for
 *    the owner, nothing stored, a set or clear bit logged as a guest
 *    error; GET_STATUS reads control_flags_1 0.
 *  - status_flags_1: WFE bit 0, WFI bit 1. WFI: the core never runs
 *    code (TI Linux k3_rproc_stop() waits for WFI); the C7x model's
 *    status hook clears it while the core's firmware is modelled as
 *    crashed (ti-j784s4-c7x property "crashed").
 * Owner, boot vector and config go back to 0 on a power-on or MAIN
 * reset (C71SS0-3 are MAIN domain).
 */
int ti_dmsc_c7x_by_proc(TIDmscState *s, uint32_t proc_id)
{
    if (!s->soc_data->procs || proc_id < 0x30 ||
        proc_id >= 0x30 + TI_DMSC_NUM_C7X ||
        !ti_dmsc_soc_proc(s->soc_data, proc_id)) {
        return -1;
    }
    return proc_id - 0x30;
}

void ti_dmsc_set_c7x_hook(TIDmscState *s, int c,
                          void (*fn)(void *opaque, bool on,
                                     uint64_t bootvector),
                          void *opaque)
{
    s->c7x_hook[c] = fn;
    s->c7x_hook_opaque[c] = opaque;
}

/* TI DT k3-j784s4-main.dtsi, k3-j784s4-j742s2-main-common.dtsi */
static const uint32_t c7x_dev_ids[TI_DMSC_NUM_C7X] = { 30, 33, 37, 40 };

/* Core @c is wired to a model: a hook and the processor id 0x30 + c */
static bool c7x_wired(TIDmscState *s, int c)
{
    return s->soc_data->procs && s->c7x_hook[c] &&
           ti_dmsc_c7x_by_proc(s, 0x30 + c) == c;
}

static void c7x_tell(TIDmscState *s, int c, bool on)
{
    if (on) {
        s->c7x_psc_on |= 1U << c;
    } else {
        s->c7x_psc_on &= ~(1U << c);
    }
    s->c7x_hook[c](s->c7x_hook_opaque[c], on, s->c7x_bootvector[c]);
}

/*
 * HW-VERIFY(c7x): a C71x core is powered (runs its code, takes its mailbox words) exactly while its PSC0 LPSC (74, 76, 89, 91 for C71SS0-3) is in Enable, whoever moved the LPSC: TISCI SET_DEVICE of the C71SS, CORE0 or MMA device, SET_DEVICE_RESETS (module reset: SyncReset, the core held), or a PSC0 MDCTL write and PTCMD GO by any master; Disable, SyncReset and SwRstDisable stop it, and MDCTL.LRSTZ does not gate it (as the model's MAIN R5F cores, ti_dmsc_r5_update()); TI: TRM 6.4.2.8 sends the power sequences to the Power chapter, 5.2.2 Table 5-11 gives LPSC_C71x_n for COMPUTE_CLUSTER0_C71SS0_n, 5.3.2 the C7x module reset (rst_mod_g) and local reset (rst_mod_l) from MAIN_PSC_0; whether the local reset gates the core is not said (TI Linux's c71 data uses none, U-Boot clears it); check: on an EVM with C71SS0 off, from U-Boot: mw.l 0x00400330 1 (PDCTL_12), mw.l 0x00400A28 3 (MDCTL_74), mw.l 0x00400120 0x1000 (PTCMD GO domain 12), md.l 0x00400928 1 (MDSTAT_74, low 5 bits 3), then a C7x image whose boot vector was set first runs (its mailbox answers); MDCTL_74 = 0 and GO stops it
 */
void ti_dmsc_c7x_dev_state(TIDmscState *s, uint32_t dev_id, uint8_t state)
{
    for (int c = 0; c < TI_DMSC_NUM_C7X; c++) {
        int psc;

        if (!c7x_wired(s, c)) {
            continue;
        }
        psc = ti_dmsc_dev_psc_enabled(s, c7x_dev_ids[c]);
        if (c7x_dev_ids[c] == dev_id) {
            c7x_tell(s, c, psc >= 0 ? psc :
                     state == TISCI_MSG_VALUE_DEVICE_SW_STATE_ON);
        } else if (psc >= 0 && psc != !!(s->c7x_psc_on & (1U << c))) {
            c7x_tell(s, c, psc);        /* CORE0, MMA or RTI on its LPSC */
        }
    }
}

/* Every PSC change (ti_dmsc_psc_changed()): each core to its LPSC */
void ti_dmsc_c7x_psc_sync(TIDmscState *s)
{
    if (s->c7x_psc_defer) {
        return;                         /* SET_DEVICE tells it once done */
    }
    for (int c = 0; c < TI_DMSC_NUM_C7X; c++) {
        int psc;

        if (!c7x_wired(s, c)) {
            continue;
        }
        psc = ti_dmsc_dev_psc_enabled(s, c7x_dev_ids[c]);
        if (psc >= 0 && psc != !!(s->c7x_psc_on & (1U << c))) {
            c7x_tell(s, c, psc);
        }
    }
}

void ti_dmsc_set_c7x_status_hook(TIDmscState *s, int c,
                                 uint32_t (*fn)(void *opaque), void *opaque)
{
    s->c7x_status_hook[c] = fn;
    s->c7x_hook_opaque[c] = opaque;
}

static bool c7x_access(TIDmscState *s, int c, uint8_t host, const char *msg,
                       bool free_ok)
{
    uint16_t owner = s->c7x_owner[c];
    const char *why;

    if (!(s->c7x_logged & (1U << c))) {
        s->c7x_logged |= 1U << c;
        qemu_log_mask(LOG_UNIMP,
                      "ti-dmsc: processor 0x%02x (C71SS%d): no C7x code "
                      "runs; owner, boot vector and config flags are "
                      "stored and read back, status WFI\n", 0x30 + c, c);
    }
    if (owner == host + 1) {
        return true;
    }
    if (owner) {
        why = "not the owner";
    } else if (!free_ok) {
        why = "not requested";
    } else if (!ti_dmsc_soc_host(s->soc_data, host)) {
        why = "not a host of the SoC";
    } else {
        return true;
    }
    qemu_log_mask(LOG_GUEST_ERROR,
                  "ti-dmsc: %s for C7x processor 0x%02x from host %u (%s) "
                  "refused: %s; owner %d\n", msg, 0x30 + c, host,
                  host_name(s, host), why, (int)owner - 1);
    trace_dmsc_c7x_refused(0x30 + c, host, (int)owner - 1);
    return false;
}

/* GET_STATUS, WAIT_PROC_BOOT_STATUS: any host of the SoC, owner or not. */
bool ti_dmsc_c7x_access(TIDmscState *s, int c, uint8_t host, const char *msg)
{
    if (s->c7x_owner[c] && ti_dmsc_soc_host(s->soc_data, host)) {
        return true;
    }
    return c7x_access(s, c, host, msg, true);
}

bool ti_dmsc_c7x_request(TIDmscState *s, int c, uint8_t host)
{
    if (!c7x_access(s, c, host, "PROC_REQUEST", true)) {
        return false;
    }
    s->c7x_owner[c] = host + 1;
    trace_dmsc_c7x_owner(0x30 + c, host);
    return true;
}

bool ti_dmsc_c7x_release(TIDmscState *s, int c, uint8_t host)
{
    if (!c7x_access(s, c, host, "PROC_RELEASE", false)) {
        return false;
    }
    s->c7x_owner[c] = 0;
    trace_dmsc_c7x_owner(0x30 + c, -1);
    return true;
}

bool ti_dmsc_c7x_handover(TIDmscState *s, int c, uint8_t host,
                          uint8_t new_host)
{
    if (!c7x_access(s, c, host, "PROC_HANDOVER", false)) {
        return false;
    }
    if (!ti_dmsc_soc_host(s->soc_data, new_host)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: PROC_HANDOVER for C7x processor 0x%02x from "
                      "host %u (%s) refused: host %u is not a host of the "
                      "SoC\n", 0x30 + c, host, host_name(s, host), new_host);
        return false;
    }
    s->c7x_owner[c] = new_host + 1;
    trace_dmsc_c7x_owner(0x30 + c, new_host);
    return true;
}

bool ti_dmsc_c7x_set_config(TIDmscState *s, int c, uint8_t host,
                            uint64_t bootvector, uint32_t set, uint32_t clr)
{
    uint32_t cfg, pipe, acc;

    if (!c7x_access(s, c, host, "SET_CONFIG", false)) {
        return false;
    }
    if (bootvector & 0x7f) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CONFIG of C7x processor 0x%02x: boot "
                      "vector 0x%" PRIx64 " has bits 6:0 set: NAK\n",
                      0x30 + c, bootvector);
        return false;
    }
    cfg = (s->c7x_config[c] & ~clr) | set;
    pipe = cfg & TI_DMSC_C7X_CFG_L2_PIPELINE_LAT;
    acc = (cfg & TI_DMSC_C7X_CFG_L2_ACCESS_LAT) >> 4;
    /*
     * A request that changes a latency field to a value outside "valid
     * values: 1 to 5" / "2 to 5" fails and leaves the flags (0, the start
     * value here, stays while the request does not touch the field).
     * HW-VERIFY(c7x): SET_CONFIG leaving L2_PIPELINE_LATENCY outside 1-5 or L2_ACCESS_LATENCY outside 2-5 is NAKed, flags unchanged; TI: TISCI PROC_BOOT "C7x DSP" config_flags_1 gives only "valid values", silent on the answer; check: PROC_REQUEST 0x30, SET_CONFIG set 0x07 clear 0x08|bit 28, expect NAK and GET_STATUS config unchanged
     */
    if ((((set | clr) & TI_DMSC_C7X_CFG_L2_PIPELINE_LAT) &&
         (pipe < 1 || pipe > 5)) ||
        (((set | clr) & TI_DMSC_C7X_CFG_L2_ACCESS_LAT) &&
         (acc < 2 || acc > 5))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CONFIG of C7x processor 0x%02x: config "
                      "0x%08x outside the valid values (L2 pipeline "
                      "latency 1-5, access latency 2-5): NAK\n",
                      0x30 + c, cfg);
        return false;
    }
    if (cfg & ~(TI_DMSC_C7X_CFG_L2_PIPELINE_LAT |
                TI_DMSC_C7X_CFG_L2_ACCESS_LAT)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CONFIG of C7x processor 0x%02x: config "
                      "0x%08x has bits outside the documented flags; "
                      "stored\n", 0x30 + c, cfg);
    }
    s->c7x_bootvector[c] = bootvector;
    s->c7x_config[c] = cfg;
    trace_dmsc_c7x_config(0x30 + c, bootvector, cfg);
    return true;
}

bool ti_dmsc_c7x_set_ctrl(TIDmscState *s, int c, uint8_t host,
                          uint32_t set, uint32_t clr)
{
    if (!c7x_access(s, c, host, "SET_CTRL", false)) {
        return false;
    }
    if (set | clr) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: SET_CTRL of C7x processor 0x%02x: set 0x%08x "
                      "clear 0x%08x; the C7x has no control flags (\"Not "
                      "supported\"), nothing stored\n", 0x30 + c, set, clr);
    }
    return true;
}

uint64_t ti_dmsc_c7x_bootvector(TIDmscState *s, int c)
{
    return s->c7x_bootvector[c];
}

void ti_dmsc_c7x_set_bootvector(TIDmscState *s, int c, uint64_t vec)
{
    s->c7x_bootvector[c] = vec;
    trace_dmsc_c7x_config(0x30 + c, vec, s->c7x_config[c]);
}

void ti_dmsc_c7x_update_config(TIDmscState *s, int c, uint32_t set,
                               uint32_t clr)
{
    s->c7x_config[c] = (s->c7x_config[c] & ~clr) | set;
    trace_dmsc_c7x_config(0x30 + c, s->c7x_bootvector[c], s->c7x_config[c]);
}

uint32_t ti_dmsc_c7x_config(TIDmscState *s, int c)
{
    return s->c7x_config[c];
}

uint32_t ti_dmsc_c7x_status(TIDmscState *s, int c)
{
    if (s->c7x_status_hook[c]) {
        return s->c7x_status_hook[c](s->c7x_hook_opaque[c]);
    }
    return TI_DMSC_C7X_STATUS_WFI;
}

void ti_dmsc_c7x_reset(TIDmscState *s)
{
    memset(s->c7x_bootvector, 0, sizeof(s->c7x_bootvector));
    memset(s->c7x_config, 0, sizeof(s->c7x_config));
    memset(s->c7x_owner, 0, sizeof(s->c7x_owner));
    s->c7x_logged = 0;
    s->c7x_psc_on = 0;                  /* the models are off at reset */
    s->c7x_psc_defer = false;
}

/*
 * PROC_AUTH_BOOT's Processor Boot extension (.33), TISCI sec_cert_format:
 * configFlags_set/clr "passed to set_processor_config API as is", resetVec
 * "the reset vector that needs to be programmed" (TI U-Boot
 * drivers/firmware/ti_sci.c: "authenticate and load the image and then
 * set the processor configuration flags"): a SET_CONFIG of the
 * certificate's processor by the requesting host, with SET_CONFIG's
 * checks (false: refused, the caller NAKs). A processor id the model has
 * no entry for is left alone.
 */
bool ti_dmsc_proc_cert_boot(TIDmscState *s, uint8_t host, uint32_t proc_id,
                            uint64_t vec, uint32_t set, uint32_t clr)
{
    int core = ti_dmsc_core_by_proc(s, proc_id);
    int r5 = core < 0 ? ti_dmsc_r5_by_proc(s, proc_id) : -1;
    int c7x = proc_id < 0x100 ? ti_dmsc_c7x_by_proc(s, proc_id) : -1;

    if (clr & TI_DMSC_CFG_GEN_IGN_BOOTVECTOR) {
        clr &= ~TI_DMSC_CFG_GEN_IGN_BOOTVECTOR;
        vec = core >= 0 ? ti_dmsc_core_bootvector(s, core) :
              r5 >= 0 ? ti_dmsc_r5_bootvector(s, r5) :
              c7x >= 0 ? ti_dmsc_c7x_bootvector(s, c7x) : vec;
    }
    if (core >= 0) {
        return ti_dmsc_core_set_config(s, core, host, vec, set, clr);
    }
    if (r5 >= 0) {
        return !(vec & 0x7f) &&
               ti_dmsc_r5_set_config(s, r5, host, vec, set, clr);
    }
    if (c7x >= 0) {
        return ti_dmsc_c7x_set_config(s, c7x, host, vec, set, clr);
    }
    return true;
}

static bool c7x_needed(void *opaque)
{
    TIDmscState *s = opaque;

    for (int c = 0; c < TI_DMSC_NUM_C7X; c++) {
        if (s->c7x_owner[c] || s->c7x_bootvector[c] || s->c7x_config[c]) {
            return true;
        }
    }
    return s->c7x_psc_on != 0;
}

static bool c7x_psc_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->c7x_psc_on != 0;
}

static const VMStateDescription vmstate_ti_dmsc_c7x_psc = {
    .name = "ti-dmsc/r5/c7x/psc", /* a subsection of ti-dmsc/r5/c7x */
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = c7x_psc_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(c7x_psc_on, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_dmsc_c7x = {
    .name = "ti-dmsc/r5/c7x", /* a subsection of ti-dmsc/r5 */
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = c7x_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64_ARRAY(c7x_bootvector, TIDmscState, TI_DMSC_NUM_C7X),
        VMSTATE_UINT32_ARRAY(c7x_config, TIDmscState, TI_DMSC_NUM_C7X),
        VMSTATE_UINT16_ARRAY(c7x_owner, TIDmscState, TI_DMSC_NUM_C7X),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_dmsc_c7x_psc,
        NULL
    },
};

static bool r5_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->r5_table != NULL;
}

static bool r5_run_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->r5_table != NULL && s->r5_cpus > 0;
}

static int r5_lockstep_post_load(void *opaque, int version_id)
{
    TIDmscState *s = opaque;

    for (int c = 0; c < TI_DMSC_R5_CLUSTERS; c++) {
        qemu_set_irq(s->r5_lockstep_out[c], (s->r5_lockstep_eff >> c) & 1);
    }
    return 0;
}

/* Lockstep: programmed, in effect, the other CLSTR0_CFG bits. */
static const VMStateDescription vmstate_ti_dmsc_r5_lockstep = {
    .name = "ti-dmsc/r5/lockstep",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = r5_needed,
    .post_load = r5_lockstep_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(r5_lockstep, TIDmscState),
        VMSTATE_UINT32(r5_lockstep_eff, TIDmscState),
        VMSTATE_UINT32_ARRAY(r5_clstr_cfg, TIDmscState, 4),
        VMSTATE_END_OF_LIST()
    },
};

/* The run state; the vCPUs' own state migrates with them. */
static const VMStateDescription vmstate_ti_dmsc_r5_run = {
    .name = "ti-dmsc/r5/run",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = r5_run_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(r5_running, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

/*
 * Version 2: the debug enables in r5_dbg_cfg[] (DBG_CFG), TEINIT and
 * MEM_INIT_DIS in the cluster's CLSTR_CFG bits (r5_clstr_cfg[], the
 * lockstep subsection, loaded before this post_load), r5_lpsc_off. A
 * version 1 stream had them as flags in r5_config[].
 */
static int r5_post_load(void *opaque, int version_id)
{
    TIDmscState *s = opaque;

    for (int i = 0; i < TI_DMSC_MAX_R5; i++) {
        if (version_id < 2) {
            uint32_t f = s->r5_config[i];

            s->r5_dbg_cfg[i] =
                (f & TI_DMSC_R5_CFG_DBG_EN ? 0xa000 : 0) |
                (f & TI_DMSC_R5_CFG_DBG_NIDEN ? 0x0a00 : 0);
            if (f & TI_DMSC_R5_CFG_TEINIT) {
                s->r5_clstr_cfg[i / 2] |= R5_CLSTR_TEINIT;
            }
            if (f & TI_DMSC_R5_CFG_MEM_INIT_DIS) {
                s->r5_clstr_cfg[i / 2] |= R5_CLSTR_MEM_INIT_DIS;
            }
        }
        s->r5_config[i] &= R5_CFG_CORE_BITS | TI_DMSC_R5_CFG_SINGLE_CORE;
        r5_set_bootvector(s, i, s->r5_bootvector[i]);
        r5_dbg_apply(s, i);
    }
    return 0;
}

const VMStateDescription vmstate_ti_dmsc_r5 = {
    .name = "ti-dmsc/r5",
    .version_id = 2,
    .minimum_version_id = 1,
    .needed = r5_needed,
    .post_load = r5_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64_ARRAY(r5_bootvector, TIDmscState, TI_DMSC_MAX_R5),
        VMSTATE_UINT32_ARRAY(r5_config, TIDmscState, TI_DMSC_MAX_R5),
        VMSTATE_UINT32_ARRAY(r5_ctrl, TIDmscState, TI_DMSC_MAX_R5),
        VMSTATE_UINT16_ARRAY(r5_owner, TIDmscState, TI_DMSC_MAX_R5),
        VMSTATE_UINT32_ARRAY_V(r5_dbg_cfg, TIDmscState, TI_DMSC_MAX_R5, 2),
        VMSTATE_UINT32_V(r5_lpsc_off, TIDmscState, 2),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_dmsc_r5_run,
        &vmstate_ti_dmsc_r5_lockstep,
        &vmstate_ti_dmsc_c7x,
        NULL
    },
};

/*
 * Core @i of the R5 table out of its local reset: its device on and
 * SET_DEVICE_RESETS bit 0 clear. MCU R5FSS0 core 0, the boot core, always.
 */
static bool r5_out_of_reset(TIDmscState *s, size_t i)
{
    return i == 0 ||
           (ti_dmsc_r5_dev_on(s, i) &&
            !(s->dev_resets[s->r5_table->r5s[i].dev_id] & TI_DMSC_R5_LRST));
}

/*
 * Split mode core order (PSC limitation: TI Linux 61f6f68447ab "Wait for
 * core0 power-up before powering up core1": "the PSC controller has a
 * limitation that it can only power-up the second core when the first
 * core is in ON state"; Padhi's follow-up keeps core0 from powering down
 * before core1). Silicon hangs; the model refuses the SET_DEVICE instead
 * (NAK and a guest-error line), so the order is enforced without a hang.
 * Core 0 of MCU R5FSS0 is the boot core the ROM powers: always on. In the
 * SoC's R5 table core 0 and core 1 of a cluster are entries 2n and 2n+1.
 * False: refused.
 */
bool ti_dmsc_r5_order_ok(TIDmscState *s, uint32_t dev_id, uint8_t state)
{
    const TIDmscR5Table *t = s->r5_table;
    bool on = state == TISCI_MSG_VALUE_DEVICE_SW_STATE_ON;

    for (size_t i = 0; t && i < t->num_r5s; i++) {
        uint16_t other = t->r5s[i ^ 1].dev_id;
        bool other_on;

        if (t->r5s[i].dev_id != dev_id || (i ^ 1) >= t->num_r5s) {
            continue;
        }
        if ((s->r5_lockstep | s->r5_lockstep_eff) & (1U << (i / 2))) {
            return true;
        }
        other_on = ti_dmsc_r5_dev_on(s, i ^ 1) || (i ^ 1) == 0;
        if ((i & 1) && on && other_on && !ti_dmsc_r5_dev_on(s, i) &&
            !(s->dev_resets[dev_id] & TI_DMSC_R5_LRST) &&
            !r5_out_of_reset(s, i ^ 1)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-dmsc: SET_DEVICE ON of R5 core 1 (device %u, "
                          "local reset released) while its core 0 (device "
                          "%u) is in local reset: split mode, core 1 cannot "
                          "be out of reset if core 0 is not: NAK\n",
                          dev_id, other);
            return false;
        }
        if ((i & 1) && on && !other_on) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-dmsc: SET_DEVICE ON of R5 core 1 (device %u) "
                          "while its core 0 (device %u) is off: split mode "
                          "powers core 0 first (silicon hangs): NAK\n",
                          dev_id, other);
            return false;
        }
        if (!(i & 1) && !on && i != 0 && other_on &&
            ti_dmsc_r5_dev_on(s, i)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-dmsc: SET_DEVICE put of R5 core 0 (device %u) "
                          "while its core 1 (device %u) is on: split mode "
                          "powers core 1 down first: NAK\n", dev_id, other);
            return false;
        }
        return true;
    }
    return true;
}

/*
 * Split mode, local resets (TRM SPRUJ52E 6.3.2.2: "CPU0 must be in a higher
 * power/reset state than CPU1. For instance, CPU1 cannot be out of reset if
 * CPU0 is not"; 6.3.2.4.1 the same). A TISCI SET_DEVICE_RESETS that would
 * break it is refused (NAK and a guest-error line), as the power order is
 * (ti_dmsc_r5_order_ok()): releasing core 1's local reset (bit 0 from 1 to
 * 0) while core 1 is powered and core 0 is in local reset or off, and
 * asserting core 0's local reset while core 1 is out of reset and released
 * to run (CORE_HALT clear). A core 1 that is held halted may stay out of
 * reset under a core 0 reset: TI's SBL boots each core from a halted state
 * after powering all LPSCs, and TI Linux (k3_r5_rproc_unprepare: "do not
 * allow core 0 to be reset before core 1") stops core 1 first. MCU R5FSS0
 * core 0 is the boot core: not checked (ROM- and SBL-driven resets).
 * False: refused.
 */
/* HW-VERIFY(r5f): a TISCI SET_DEVICE_RESETS that releases core 1's local reset while core 0 of the same split-mode MAIN R5F cluster is in local reset, or asserts core 0's local reset while core 1 is out of reset with CORE_HALT clear, is NAKed by the firmware; TI: TRM 6.3.2.2 and 6.3.2.4.1 give the rule ("CPU1 cannot be out of reset if CPU0 is not"), not what the firmware or silicon does when software breaks it, nor whether a halted core counts as out of reset; check: EVM, MAIN R5FSS0 both devices ON (339, 340), SET_DEVICE_RESETS (0x0202) 339 resets 1, then 340 resets 1 then 0: a NAK of the last means the model is right; an ACK, then GET_DEVICE 340 resets 0, means the firmware allows it and the rule is the software's */
bool ti_dmsc_r5_lrst_order_ok(TIDmscState *s, uint32_t dev_id,
                              uint32_t resets)
{
    const TIDmscR5Table *t = s->r5_table;
    bool was = s->dev_resets[dev_id] & TI_DMSC_R5_LRST;
    bool now = resets & TI_DMSC_R5_LRST;

    for (size_t i = 0; t && i < t->num_r5s; i++) {
        size_t o = i ^ 1;

        if (t->r5s[i].dev_id != dev_id || o >= t->num_r5s) {
            continue;
        }
        if ((s->r5_lockstep | s->r5_lockstep_eff) & (1U << (i / 2))) {
            return true;
        }
        if ((i & 1) && was && !now && ti_dmsc_r5_dev_on(s, i) &&
            !r5_out_of_reset(s, o)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-dmsc: SET_DEVICE_RESETS releases R5 core 1 "
                          "(device %u) while its core 0 (device %u) is not "
                          "out of reset: split mode, core 1 cannot be out of "
                          "reset if core 0 is not: NAK\n",
                          dev_id, t->r5s[o].dev_id);
            return false;
        }
        if (!(i & 1) && i != 0 && !was && now && r5_out_of_reset(s, o) &&
            !(s->r5_ctrl[o] & TI_DMSC_R5_CTRL_CORE_HALT)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-dmsc: SET_DEVICE_RESETS puts R5 core 0 "
                          "(device %u) in local reset while its core 1 "
                          "(device %u) is out of reset and released: split "
                          "mode, core 1 goes into reset first: NAK\n",
                          dev_id, t->r5s[o].dev_id);
            return false;
        }
        return true;
    }
    return true;
}
