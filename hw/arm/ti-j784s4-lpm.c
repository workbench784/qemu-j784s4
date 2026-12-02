/*
 * TI J784S4: the low-power modes, SOC_OFF and IO_ONLY_PLUS_DDR
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * TISCI 11.02.15 pm/lpm.html ("Supported low power modes": the J784S4 has
 * IO_ONLY_PLUS_DDR, "complete SOC except the DDR memory and CAN IOs is
 * turned off", and SOC_OFF, "complete SOC except the DDR is turned off");
 * TI Processor SDK Linux J784S4 11.02 "Low power modes" page (SOC_OFF the
 * default, lpm_mode 5; IO_ONLY_PLUS_DDR, lpm_mode 2, woken by a level on
 * MCU_MCAN0_RX with WKUP_PADCONFIG47 WKUP_EN; resume is a cold boot
 * through the R5 SPL); TI U-Boot 11.02.18 board/ti/j784s4/evm.c
 * board_is_resuming() and clear_isolation(), arch/arm/mach-k3/j784s4/
 * j784s4_init.c (the resume side of the PMIC and DDR); register workbook
 * sheet 76 (WKUP_CTRL_MMR0 PMCTRL_IO_0/1, MCU_GEN_WAKE_CTRL, MAIN_PWR_CTRL,
 * MCU_PWR_CTRL); PSCI SYSTEM_SUSPEND (ARM DEN 0022D.b 5.20). New code.
 *
 * What it does
 * ------------
 * Entry, from the DMSC's ENTER_SLEEP (TF-A on the firmware paths) or from
 * QEMU's own PSCI SYSTEM_SUSPEND (the -kernel path, where QEMU is the
 * firmware): the machine is suspended (QEMU run state "suspended", every
 * vCPU stopped, timers and devices go on), and in the suspend notifier the
 * steps of TI's DM firmware are done, in our reading (the DM is a binary):
 * the DMSC notes the mode (ti_dmsc_lpm_entered()); for IO_ONLY_PLUS_DDR
 * both IO daisy chains are isolated (PMCTRL_IO_0/1 IO_ISO_CTRL, with their
 * status bits; GLOBAL_WUEN set: the wake-up of the pads armed) and the
 * MCU_GENERAL IOs latched (MCU_GEN_WAKE_CTRL magic, STAT1 MCU_GEN_IO_MODE
 * 1); then the board's part (the PMIC to retention, j784s4-evm.c).
 *
 * Wake: a pad with WKUP_EN (ti-k3-pad-wake, GPIO in "io-wake" n, chain 0
 * the MCU/WKUP IOs of PMCTRL_IO_0, 1 the MAIN IOs of PMCTRL_IO_1) whose
 * chain has GLOBAL_WUEN and is isolated drives PMIC_WAKE (GPIO out
 * "pmic-wake" 0 and 1, PMIC_WAKE0/1; the EVM wires 0 to the PMIC's
 * WKUP1) in IO_ONLY_PLUS_DDR; MAIN_PWR_CTRL / MCU_PWR_CTRL WAKE_EN drive
 * PMIC_WAKE0 / PMIC_WAKE1 at any time ("force PMIC_WAKE low"). The
 * PMIC, back in ACTIVE, wakes the machine (the board's soc-pwr handler,
 * or QMP system_wakeup: the EVM's push button on the PMIC). Then
 * ti_j784s4_lpm_wakeup(): with tiboot3= the SoC goes through its power-on
 * reset with DDR kept (TI's R5 SPL finds the resume: IO_ISO_STATUS, kept
 * over the reset, or the PMIC scratch pad, and restores); otherwise QEMU
 * stands in for that boot path: the board's resume part (the PMIC back to
 * ACTIVE), the isolation released as clear_isolation() does, the DMSC's
 * lost context (ti_dmsc_lpm_exit()), and with tispl= the ENTER_SLEEP core
 * starts at its resume address (CORE_RESUME), while on the -kernel path
 * QEMU's PSCI starts the suspended core at its entry point.
 *
 * Choices and limits (ours)
 * -------------------------
 * - The devices other than the DMSC keep their state over the low-power
 *   period on the paths where QEMU stands in for the boot path: the SoC is
 *   not powered off, what TI's firmware restores is never lost, and what
 *   the HLOS restores (FW_CAPS bits 14, 15: IRQ routes, clocks) is
 *   dropped by the DMSC. The R5 and C7x cores, which SOC_OFF loses and
 *   TI's Linux reloads, are paused and go on.
 * - DDR is guest RAM and is kept; the PMIC logs a suspend-to-RAM without
 *   DDR retention selected.
 * - On the paths without a stand-in (the plain machine, tiboot3=) the
 *   exit is the SoC's power-on: a machine reset in which DDR, the PMIC
 *   (tps6594_keep_over_next_reset(), the board) and, after
 *   IO_ONLY_PLUS_DDR, the isolated IO ring's state are kept: PMCTRL_IO_0/1
 *   with IO_ISO_STATUS, MCU_GEN_WAKE_STAT1, and the wake-enabled pads'
 *   PADCONFIG with WKUP_EVT for the chain that woke.
 * - A PMIC that takes the rails down by itself (NSLEEP bits, I2C
 *   triggers: SLVUCI2A 6.2.3; Linux tps6594-pfsm) suspends the machine
 *   too (ti_j784s4_lpm_pmic_off(), mode TI_J784S4_LPM_PMIC_OFF): nothing
 *   is told to the DMSC, and the wake is always the power-on reset.
 * - lpm_wake_source (QOM "lpm-wake-source"): TI U-Boot's own codes, 0x81
 *   MCU_IO, 0x80 MAIN_IO (TISCI wake sources) for a pad, 0x91 PMIC_GPIO
 *   for the PMIC, 0 none.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/arm/ti-j784s4.h"
#include "target/arm/cpu.h"
#include "target/arm/internals.h"
#include "system/runstate.h"
#include "system/system.h"
#include "qemu/timer.h"
#include "trace.h"

#define PMCTRL_IO_0             0x14084
#define PMCTRL_IO_1             0x14088
#define PMCTRL_IO_ISO_STATUS    (1u << 25)
#define PMCTRL_IO_ISO_CTRL      (1u << 24)
#define PMCTRL_GLOBAL_WUEN      (1u << 16)
#define PMCTRL_IO_ON_STATUS     (1u << 5)
#define MCU_GEN_WAKE_CTRL       0x18310
#define MCU_GEN_WAKE_STAT1      0x1831c
#define MCU_GEN_MAGIC_LOAD      0x55555555u     /* MW 0x2aaaaaaa, load */
#define MCU_GEN_MAGIC           0x55555554u
#define MAIN_PWR_CTRL           0x04004
#define MCU_PWR_CTRL            0x04008
#define PWR_CTRL_WAKE_EN        (1u << 16)

#define LPM_WAKE_MAIN_IO        0x80
#define LPM_WAKE_MCU_IO         0x81
#define LPM_WAKE_PMIC_GPIO      0x91

static TIK3CtrlMmrState *wkup(TIJ784S4State *s)
{
    return &s->wkup_ctrlmmr;
}

static uint32_t wkup_get(TIJ784S4State *s, hwaddr off)
{
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(wkup(s), off, &v);
    return v;
}

static hwaddr chain_reg(int chain)
{
    return chain ? PMCTRL_IO_1 : PMCTRL_IO_0;
}

/*
 * PMIC_WAKE0/1 (the SoC's named GPIO out "pmic-wake" 0 and 1): the pads'
 * wake in IO_ONLY_PLUS_DDR drives both, MAIN_PWR_CTRL WAKE_EN forces
 * PMIC_WAKE0 and MCU_PWR_CTRL WAKE_EN PMIC_WAKE1 at any time (sheet 76
 * l.52404-52413: 1 drives PMIC_WAKE0 / PMIC_WAKE1 low; 0 leaves the pin
 * tri-stated, under the IO daisy-chain wake). A level of
 * 1 here is the pin driven (active).
 */
/* HW-VERIFY(sleep): the IO daisy-chain wake drives both PMIC_WAKE0 and PMIC_WAKE1, and MAIN_PWR_CTRL WAKE_EN (bit 16) forces only PMIC_WAKE0, MCU_PWR_CTRL WAKE_EN only PMIC_WAKE1; TI: workbook sheet 76 l.52404-52413 ties WAKE_EN of each register to one pin and says of both pins "tri-stated (controlled by IO daisy-chain wakeup)" without naming which chain drives which pin; the TRM text names neither pin; check: U-Boot on the EVM with WKUP partition 1 unlocked (mw.l 0x43005008 0x68ef3490; mw.l 0x4300500c 0xd172bc5a): mw.l 0x43004008 0x10000 (MCU_PWR_CTRL WAKE_EN) and scope both PMIC_WAKE balls: the model is right if only PMIC_WAKE1 goes low; mw.l 0x43004008 0 releases it (a PMIC in ACTIVE ignores the edge) */
/* HW-VERIFY(sleep): a pad drives PMIC_WAKE only in IO_ONLY_PLUS_DDR while its chain's PMCTRL_IO register has GLOBAL_WUEN and IO_ISO_CTRL set, and the wake is reported as source 0x81 (MCU_IO) for a pad of the PMCTRL_IO_0 chain (MCU/WKUP pads), 0x80 (MAIN_IO) for the PMCTRL_IO_1 chain, 0x91 (PMIC_GPIO) for a wake by the PMIC; TI: not established in this pass (the codes are TI U-Boot 11.02.18's wake source values; which chain gives which code and the GLOBAL_WUEN gating are the model's reading of the workbook's PMCTRL_IO text); check: after the MCU_MCAN0_RX wake from IO_ONLY_PLUS_DDR on the EVM send TISCI_MSG_LPM_WAKE_REASON (0x0306) and read its wake source: the model is right at 0x81; a wake by the PMIC's button gives 0x91 */
void ti_j784s4_lpm_pmic_wake_update(TIJ784S4State *s)
{
    bool io = false, wake0, wake1;

    for (int c = 0; c < 2; c++) {
        uint32_t v = wkup_get(s, chain_reg(c));

        if (s->lpm_suspended &&
            s->lpm_mode == TISCI_MSG_VALUE_SLEEP_MODE_IO_ONLY_PLUS_DDR &&
            (s->lpm_io_wake[c] || ti_j784s4_pad_chain_evt(s, c)) &&
            (v & PMCTRL_GLOBAL_WUEN) &&
            (v & PMCTRL_IO_ISO_CTRL)) {
            io = true;
            s->lpm_io_wake_seen[c] = true;
            if (!s->lpm_wake_source) {
                s->lpm_wake_source = c ? LPM_WAKE_MAIN_IO : LPM_WAKE_MCU_IO;
            }
        }
    }
    wake0 = io || (wkup_get(s, MAIN_PWR_CTRL) & PWR_CTRL_WAKE_EN);
    wake1 = io || (wkup_get(s, MCU_PWR_CTRL) & PWR_CTRL_WAKE_EN);
    if (wake0 != s->lpm_pmic_wake_level) {
        s->lpm_pmic_wake_level = wake0;
        trace_ti_j784s4_lpm("PMIC_WAKE0", wake0);
        qemu_set_irq(s->lpm_pmic_wake[0], wake0);
    }
    if (wake1 != s->lpm_pmic_wake1_level) {
        s->lpm_pmic_wake1_level = wake1;
        trace_ti_j784s4_lpm("PMIC_WAKE1", wake1);
        qemu_set_irq(s->lpm_pmic_wake[1], wake1);
    }
}

static void ti_j784s4_lpm_io_wake(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    s->lpm_io_wake[n] = level;
    ti_j784s4_lpm_pmic_wake_update(s);
}

/* The status bits follow the controls (the PMCTRL write hook). */
static void ti_j784s4_lpm_chain_write(TIJ784S4State *s, int c, uint32_t set,
                                      uint32_t clr)
{
    uint32_t v = (wkup_get(s, chain_reg(c)) | set) & ~clr;

    ti_k3_ctrlmmr_rw_set(wkup(s), chain_reg(c), v, set | clr);
    ti_j784s4_wkup_pm_write(s, chain_reg(c), v);
}

/* HW-VERIFY(sleep): at ENTER_SLEEP for IO_ONLY_PLUS_DDR TI's DM firmware sets IO_ISO_CTRL (bit 24) and GLOBAL_WUEN (bit 16) in both PMCTRL_IO_0 and PMCTRL_IO_1 and loads the MCU_GEN_WAKE_CTRL magic word; for SOC_OFF it sets none of them; IO_ISO_STATUS and MCU_GEN_WAKE_STAT1 stay set over the SoC's power-off until the resume boot releases them; TI: silent on the sequence (the DM is a binary; TISCI 11.02.15 pm/lpm.html only names the modes); TI U-Boot 11.02.18 board/ti/j784s4/evm.c board_is_resuming() reads PMCTRL_IO_0 IO_ISO_STATUS to tell an IO_ONLY_PLUS_DDR resume; check: EVM with TI SDK 11.02 Linux: choose IO_ONLY_PLUS_DDR as the SDK's Low power modes page says, arm the pad (devmem2 0x4301C0BC w 0x20050180), echo mem > /sys/power/state, wake by a level on MCU_MCAN0_RX; with JTAG halt the MCU R5 at the first instruction of the R5 SPL and read 0x43014084, 0x43014088 and 0x4301831c: the model is right if bits 25, 24 and 16 are set in both PMCTRL words and bit 0 of 0x4301831c is 1; repeat with SOC_OFF (wake by the PMIC button): bits 25 and 24 clear */
static void ti_j784s4_lpm_isolate(TIJ784S4State *s, bool on)
{
    for (int c = 0; c < 2; c++) {
        if (on) {
            ti_j784s4_lpm_chain_write(s, c, PMCTRL_IO_ISO_CTRL |
                                      PMCTRL_GLOBAL_WUEN, 0);
        } else {
            ti_j784s4_lpm_chain_write(s, c, 0, PMCTRL_IO_ISO_CTRL |
                                      PMCTRL_GLOBAL_WUEN);
        }
    }
    if (on) {
        ti_k3_ctrlmmr_rw_set(wkup(s), MCU_GEN_WAKE_CTRL, MCU_GEN_MAGIC_LOAD,
                             0xffffffffu);
        ti_j784s4_wkup_pm_write(s, MCU_GEN_WAKE_CTRL, MCU_GEN_MAGIC_LOAD);
    } else {
        /* TI U-Boot 11.02.18 board/ti/j784s4/evm.c clear_isolation() */
        static const uint32_t seq[] = {
            MCU_GEN_MAGIC, MCU_GEN_MAGIC_LOAD, MCU_GEN_MAGIC,
        };

        for (int i = 0; i < ARRAY_SIZE(seq); i++) {
            ti_k3_ctrlmmr_rw_set(wkup(s), MCU_GEN_WAKE_CTRL, seq[i],
                                 0xffffffffu);
            ti_j784s4_wkup_pm_write(s, MCU_GEN_WAKE_CTRL, seq[i]);
        }
    }
}

/*
 * The power-on out of IO_ONLY_PLUS_DDR: the IO ring was powered and
 * isolated all along, so a wake-enabled WKUP pad reads its configuration
 * and, if its chain woke the SoC, WKUP_EVT ("Wake event occurred on pin",
 * sheet 76) until software releases it. The chain's "io-wake" input does
 * not say which pad it was: every wake-enabled pad of the chain shows it.
 * The MAIN pads (another CTRL_MMR) keep theirs only as wake-pads= devices
 * (the board sets their "retain-next-reset").
 */
/* HW-VERIFY(sleep): after the power-on out of IO_ONLY_PLUS_DDR a WKUP PADCONFIG that had WKUP_EN (bit 29) set reads the value it had before the suspend, with WKUP_EVT (bit 30) set if a pad of its chain woke the SoC, and WKUP_EVT clears when WKUP_EN is written 0; the other PADCONFIGs read their reset values; TI: silent (sheet 76 gives WKUP_EVT read-only "Wake event occurred on pin"; the SDK's low power page arms WKUP_PADCONFIG_47 = 0x20050180 and says nothing of the register after the wake; whether the register or only the pad cell keeps the state is the model's reading); check: on an EVM in IO_ONLY_PLUS_DDR woken by MCU_MCAN0_RX, halt the MCU R5 at the R5 SPL's first instruction and read 0x4301C0BC: 0x60050180 if the model is right (0x08214007 would mean the register is reset and the latch lost) */
#define WKUP_PADCONFIG0         0x1c000
#define WKUP_PADCONFIG_NUM      101
#define PAD_WKUP_EVT            (1u << 30)
#define PAD_WKUP_EN             (1u << 29)

static void ti_j784s4_lpm_pads_retain(TIJ784S4State *s)
{
    for (int n = 0; n < WKUP_PADCONFIG_NUM; n++) {
        uint32_t v = 0;

        if (ti_k3_ctrlmmr_rw_get(wkup(s), WKUP_PADCONFIG0 + 4 * n, &v) &&
            (v & PAD_WKUP_EN)) {
            ti_k3_ctrlmmr_rw_next_reset(wkup(s), WKUP_PADCONFIG0 + 4 * n,
                v | (s->lpm_io_wake_seen[0] ? PAD_WKUP_EVT : 0));
        }
    }
}

void ti_j784s4_lpm_pmic_off(TIJ784S4State *s)
{
    if (s->lpm_suspended || s->lpm_pmic_off_request) {
        return;
    }
    s->lpm_pmic_off_request = true;
    qemu_system_suspend_request();
}

/* ENTER_SLEEP (the DMSC's bottom half): suspend the machine in @mode. */
static void ti_j784s4_lpm_enter(void *opaque, uint8_t mode)
{
    TIJ784S4State *s = opaque;

    s->lpm_request = mode;
    trace_ti_j784s4_lpm("ENTER_SLEEP", mode);
    qemu_system_suspend_request();
}

/*
 * ENTER_SLEEP: the SoC's power goes, the A72s with it. TF-A's caller
 * (k3_pwr_domain_suspend_to_mode, then PSCI's power-down WFI) is still "on"
 * in QEMU's terms when the machine stops; the exit's CORE_RESUME starts it
 * again (ti_dmsc_core_resume(), arm_set_cpu_on), which refuses a core that
 * is on ("CPU 0 is already on", seen in a deep-sleep run), so the cores
 are put in the off state here, as
 * arm_set_cpu_off does, with every vCPU stopped (the suspend paused them).
 * Not on QEMU's own PSCI SYSTEM_SUSPEND (-kernel), which resumes its core.
 * The power state goes through arm_set_cpu_power_state(), which sets the
 * halt reason with it (HALT_PSCI): arm_cpu_has_work() asserts that an off
 * core halted for PSCI, and the vCPU thread looks as soon as the wake's
 * resume_all_vcpus() kicks it: before the cold resume's system reset on the
 * plain and tiboot3= machines; on the -kernel path no reset comes and the
 * core stays off. A core halted in WFE may still have its event-stream
 * timer armed; it is stopped as leaving a halt does (arm_cpu_leaving_halt).
 */
static void ti_j784s4_lpm_a72_off(TIJ784S4State *s)
{
    for (int i = 0; i < TI_J784S4_A72_NUM; i++) {
        ARMCPU *cpu = &s->a72[i];
        CPUState *cs = CPU(cpu);

        if (!DEVICE(cpu)->realized || cpu->power_state == PSCI_OFF) {
            continue;
        }
        if (cpu->wfxt_timer) {
            timer_del(cpu->wfxt_timer);
        }
        arm_set_cpu_power_state(cpu, PSCI_OFF);
        cs->halted = 1;
        cs->exception_index = EXCP_HLT;
    }
}

/* The machine is suspended (ENTER_SLEEP, or QEMU's PSCI SYSTEM_SUSPEND). */
static void ti_j784s4_lpm_suspend(Notifier *n, void *data)
{
    TIJ784S4State *s = container_of(n, TIJ784S4State, lpm_suspend);
    uint8_t mode = s->lpm_request ? s->lpm_request :
                   ti_dmsc_lpm_select(&s->dmsc);
    bool by_tisci = s->lpm_request != 0;

    s->lpm_request = 0;
    if (by_tisci) {
        ti_j784s4_lpm_a72_off(s);
    }
    s->lpm_wake_source = 0;
    if (rtc_clock == QEMU_CLOCK_VIRTUAL) {
        /*
         * -rtc clock=vm: the RTCs count the machine's virtual time, which
         * QEMU stops with the vCPUs of a suspended machine; the PMIC's
         * RTC is powered in every low-power state and is a wake source
         * (SLVUCI2A 6.2.3), so with this option the virtual clock goes on
         * (and with it the timers of the SoC that is off: ours, a limit
         * of the option). With the default host clock it stays stopped.
         */
        qemu_clock_enable(QEMU_CLOCK_VIRTUAL, true);
    }
    s->lpm_io_wake_seen[0] = s->lpm_io_wake_seen[1] = false;
    if (s->lpm_pmic_off_request) {
        s->lpm_pmic_off_request = false;
        s->lpm_mode = TI_J784S4_LPM_PMIC_OFF;
        s->lpm_suspended = true;
        trace_ti_j784s4_lpm("off by the PMIC", s->lpm_mode);
        return;
    }
    s->lpm_mode = mode;
    s->lpm_suspended = true;
    ti_dmsc_lpm_entered(&s->dmsc, mode);
    if (mode == TISCI_MSG_VALUE_SLEEP_MODE_IO_ONLY_PLUS_DDR) {
        ti_j784s4_lpm_isolate(s, true);
    }
    trace_ti_j784s4_lpm("entered", mode);
    if (s->lpm_board) {
        s->lpm_board(s->lpm_board_opaque, mode, true);
    }
    ti_j784s4_lpm_pmic_wake_update(s);
}

void ti_j784s4_lpm_wakeup(TIJ784S4State *s, bool pmic)
{
    bool iso = s->lpm_mode == TISCI_MSG_VALUE_SLEEP_MODE_IO_ONLY_PLUS_DDR;

    if (!s->lpm_suspended) {
        return;
    }
    s->lpm_suspended = false;
    if (!s->lpm_wake_source && pmic) {
        s->lpm_wake_source = LPM_WAKE_PMIC_GPIO;
    }
    trace_ti_j784s4_lpm("wake, source", s->lpm_wake_source);
    if (s->lpm_mode == TI_J784S4_LPM_PMIC_OFF) {
        /* the rails are back: the SoC's power-on, whoever boots it */
        ti_j784s4_next_reset_cold(s);
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        return;
    }
    if (s->lpm_cold_resume) {
        /*
         * Power-on through the R5 SPL with DDR in self-refresh. The IO
         * ring stayed isolated over the SoC's power-off: TI's SPL reads
         * IO_ISO_STATUS to find an IO_ONLY_PLUS_DDR resume. A power-on:
         * no warm flag set before the suspend survives it.
         */
        ti_j784s4_next_reset_cold(s);
        ti_dmsc_lpm_exit(&s->dmsc, true);
        if (iso) {
            for (int c = 0; c < 2; c++) {
                ti_k3_ctrlmmr_rw_next_reset(wkup(s), chain_reg(c),
                    wkup_get(s, chain_reg(c)) & ~PMCTRL_IO_ON_STATUS);
            }
            ti_k3_ctrlmmr_rw_next_reset(wkup(s), MCU_GEN_WAKE_STAT1, 1);
            ti_j784s4_lpm_pads_retain(s);
        }
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        ti_j784s4_lpm_pmic_wake_update(s);
        return;
    }
    if (s->lpm_board) {
        s->lpm_board(s->lpm_board_opaque, s->lpm_mode, false);
    }
    if (iso) {
        ti_j784s4_lpm_isolate(s, false);
    }
    ti_dmsc_lpm_exit(&s->dmsc, false);
    if (s->lpm_core_resume) {
        /* tispl=: TF-A resumes at ENTER_SLEEP's address (CORE_RESUME) */
        ti_dmsc_lpm_core_resume(&s->dmsc);
    }
    ti_j784s4_lpm_pmic_wake_update(s);
}

void ti_j784s4_set_lpm_board(TIJ784S4State *s,
                             void (*fn)(void *opaque, uint8_t mode,
                                        bool enter),
                             void *opaque)
{
    s->lpm_board = fn;
    s->lpm_board_opaque = opaque;
}

static void ti_j784s4_lpm_get_wake(Object *obj, Visitor *v, const char *name,
                                   void *opaque, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    uint8_t val = s->lpm_wake_source;

    visit_type_uint8(v, name, &val, errp);
}

static void ti_j784s4_lpm_get_suspended(Object *obj, Visitor *v,
                                        const char *name, void *opaque,
                                        Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    bool val = s->lpm_suspended;

    visit_type_bool(v, name, &val, errp);
}

void ti_j784s4_lpm_realize(TIJ784S4State *s)
{
    s->lpm_suspend.notify = ti_j784s4_lpm_suspend;
    qemu_register_suspend_notifier(&s->lpm_suspend);
    ti_dmsc_set_lpm_enter(&s->dmsc, ti_j784s4_lpm_enter, s);
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_lpm_io_wake, "io-wake", 2);
    qdev_init_gpio_out_named(DEVICE(s), s->lpm_pmic_wake, "pmic-wake", 2);
    object_property_add(OBJECT(s), "lpm-wake-source", "uint8", NULL,
                        ti_j784s4_lpm_get_wake, NULL, NULL, NULL);
    object_property_add(OBJECT(s), "lpm-suspended", "bool", NULL,
                        ti_j784s4_lpm_get_suspended, NULL, NULL, NULL);
}
