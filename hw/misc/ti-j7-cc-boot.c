/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 compute cluster boot and power control registers
 * (COMPUTE_CLUSTERHP0_DMSC_BOOT, 0x45A00000, 64 KB: TRM SPRUJ52E Table 2-1).
 *
 * TI's register workbook 20250808 sheet 61 (062-61-compute-cluster0-dmsc-
 * wrap-0.csv, the DMSC_BOOT rows l.30812-31910): a common page at 0x0000
 * (CC_REVISION 60000000h, MSMC_DEF 806h, GIC_CONFIG FF00h, MISC_CONFIG,
 * PM_FFI_DRU0-9_CONFIG) and a page per MSMC port n at 0x1000 (n + 1) for
 * the ports the sheet lists: 0 and 1 the two A72 clusters (CC_DEF 1FF01h,
 * from l.30983), 4-7 the C7x cores (CC_DEF 90000FFh, from l.31301). Each
 * port page: CC_DEF, CP_CONFIG (420000Fh: AARCH 4 bits, TRM 6.2.2.10),
 * RST_VEC_LO/HI_CPn0-3 (the cores' RVBARADDR, 6.2.2.10), PM_CONFIG
 * (F18h), PM_STATUS (200Fh: L2 and all four cores in WFI), MISC_CORE_
 * CONFIG, PM_FFI_CONFIG. Every register has the sheet's reset; its R/W
 * fields are stored, R fields and reserved bits keep the reset (writes
 * to them are dropped, guest error). Ports 2, 3 and 8-15 have no rows:
 * their pages read 0, like any offset the sheet does not list (LOG_UNIMP).
 *
 * What the model does beyond storing (our reading of the field names;
 * the TRM has no text on the handshakes): PM_CONFIGn L2_FLUSHREQ (bit 5)
 * is answered at once by PM_STATUSn L2_HW_FLUSH (bit 12), and CLEAR_MON
 * (bit 6) by CLEAR_MONITOR_ACK (bit 14), each as long as the request is
 * set (there is no L2 or exclusive monitor to flush).
 *
 * The A72 ports 0 and 1 (cluster n = port n), with the DMSC linked:
 * - RST_VEC_LO/HI_CPnc are core c's boot vector (TRM 6.2.2.10: latched
 *   into RVBAR when the core leaves reset): they read the DMSC model's
 *   vector of the core (what TISCI SET_CONFIG set, TF-A's k3_psci.c) and
 *   a write sets it, so the core's next start (PSC/TISCI) is there.
 * - PM_STATUSn CPUc_WFI (bit c) and CPUc_WFE (bit 4 + c) follow the
 *   vCPU: WFI while it is off (held in reset, the reset value 200Fh) or
 *   halted in WFI, WFE while halted in WFE, neither while it runs (as the
 *   DMSC's GET_STATUS, ti-dmsc-proc.c cpu_wait_flags(), with its limits:
 *   a WFE that finds the event register set does not halt in QEMU);
 *   STANDBY_WFI_L2 (bit 13) while all four read WFI.
 *
 * - CP_CONFIGn AARCH (bit c: core c boots in 64-bit mode, TRM 6.2.2.10)
 *   is the DMSC's TISCI config flag AARCH32 of the core (clear: AArch64):
 *   a read gives the flags, a write sets them. The DMSC starts the A72s
 *   in AArch64 whatever the flag says (a 32-bit boot at 0x0 is not
 *   modelled; LOG_UNIMP once).
 *
 * The C7x ports 4-7 (C71SSc, c = n - 4, TISCI processor 0x30 + c), with
 * the DMSC linked:
 * - RST_VEC_LO/HI_CPn0 are the C7x's boot vector, the one TISCI
 *   SET_CONFIG / GET_STATUS of processor 0x30 + c set and read (as the
 *   A72 ports; no C7x code runs, so nothing starts there).
 * - CP_CONFIGn L2PIPELINE_LAT (24:21) and L2ACCESS_LAT (28:25) are TISCI's
 *   C7x config flags L2_PIPELINE_LATENCY (3:0) and L2_ACCESS_LATENCY
 *   (7:4): a write sets both flags; a read gives a flag TISCI has set
 *   (not 0), else the stored field (TI's resets 1 and 2, the lowest
 *   values TISCI takes).
 * - A C71SS has one core (CC_DEFn NUM_CORES 0, TRM 6.4): RST_VEC_LO/HI
 *   CPn1-3 latch into no core; they are R/W storage only.
 *
 * FFI timeout gaskets (TRM 8.1.2.14.3.1; PM_FFI_CONFIGn for port n,
 * PM_FFI_DRUk_CONFIG for DRUk): CPU_FORCE_TIMEOUT with
 * CPU_ENABLE_TIMEOUT_DETECT set raises the gasket's sticky timed-out
 * output, GPIO "ffi-timed-out" (the SoC wires ports 0, 1, 4-7 and DRU0,
 * DRU4-7 to ESM0 as the appendix gives); clearing
 * CPU_ENABLE_TIMEOUT_DETECT clears it. The gasket's counter (TRM 8.1.2.14.3
 * table: CPU_TIMEOUT_VAL 0-7 = 1024, 4096, 16384, 65536, 262144, 1048576,
 * 2097152, 4194303 cycles) runs while detection is on and the interface's
 * "ffi-hang" input is high, from the later of the two; at its expiry the
 * same sticky output rises. The input dropping, or detection cleared, first
 * stops it; it restarts from 0 the next time both hold.
 *
 * Not modelled (stored only): CP_CONFIG ENDIAN, CP15DISABLE, CONFIGTE and
 * the A72 ports' L2 latencies (no QEMU counterpart; written: LOG_UNIMP
 * once); PM_STATUS SMPEN (QEMU's A72 CPUECTLR_EL1 is a constant 0, so
 * SMPEN reads its reset 0); GIC_CONFIG, MISC_CONFIG clock gating and
 * MISC_CORE_CONFIG allocate overrides (no bus timing, clock gating or
 * cache allocation in the model).
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bitops.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qemu/timer.h"
#include "hw/core/cpu.h"
#include "hw/core/qdev-properties.h"
#include "target/arm/arm-powerctl.h"
#include "target/arm/cpu.h"
#include "hw/misc/ti-dmsc-proc.h"
#include "hw/misc/ti-j7-cc-boot.h"

typedef struct TIJ7CcBootReg {
    const char *name;
    uint32_t reset;
    uint32_t rw;
} TIJ7CcBootReg;

/*
 * The registers below that only store (each with the sheet's reset and its
 * R/W fields; qtest /j784s4-evm/cc-boot/sheet61) drive hardware the model
 * does not have:
 * HW-VERIFY(a72): GIC_CONFIG CP0/CP1_CPU_ACTIVE (11:8, 15:12) and GIC_SECURE (0) change nothing a core or the GIC-500 can see (QEMU's GICv3 keeps every redistributor awake and its security from the machine); TI: sheet 61 names the fields only ("cp0 active", "gic secure"), TRM 6.2 is silent; check: from the MCU R5 (CCS) with Linux up, write 0x45A00008 = 0xF000 (CP0_CPU_ACTIVE 0) and see whether cluster 0's cores still take interrupts (cat /proc/interrupts on the A72 console)
 * HW-VERIFY(a72): MISC_CONFIG NOGATE_MSMC_DMSC/NOGATE_MSMC_CFG (0, 1), DIS_NRT_ESCALATION (2) and DIS_EN_RDDATA_FWD (3) only tune MSMC clock gating, priority escalation and read forwarding, which no software can observe apart from timing; RESERVED_BIT1-4 (19:16) are "present but unused"; TI: sheet 61 field names only; check: none in function, only bus timing (CCS trace)
 * HW-VERIFY(a72): PM_FFI_DRU0-9_CONFIG and PM_FFI_CONFIGn (CPU_ENABLE_TIMEOUT_DETECT 0, CPU_FORCE_TIMEOUT 1, CPU_TIMEOUT_VAL 4:2) arm the MSMC snoop timeout counter of a DRU / CPU port: QEMU has no snoops that can hang, and TI names no destination for the "timeout interrupt" CPU_FORCE_TIMEOUT forces; TI: sheet 61 field text only ("mmr control to force timeout interrupt"), TRM 6.1 and the interrupt maps are silent; check: from the MCU R5 (CCS) write 0x45A01034 = 0x3 and look for a newly pending event in the MAIN ESM0 raw status and the GIC distributor's pending registers
 * HW-VERIFY(a72): CP_CONFIGn (AARCH 3:0, CONFIGTE 7:4, CP15DISABLE 11:8, L2PIPELINE_LAT 24:21, L2ACCESS_LAT 28:25, ENDIAN 31) take effect at the cores' next reset; the A72 ports' cores always start in AArch64, little endian, from the DMSC model (a QEMU CPU's AArch32/AArch64 state is fixed at realize), the C7x ports have no core; TI: TRM 6.2.2.10 (AARCH selects the boot state, Table 6-13), sheet 61 field text; check: from the MCU R5 (CCS) with A72 core 1 off, write 0x45A01004 = 0x0420000D, start the core (TISCI PROC_BOOT) and read its CurrentEL/state in CCS: AArch32 at the 32-bit vector 0 per 6.2.2.10
 * HW-VERIFY(a72): MISC_CORE_CONFIG0/1 ARMn_ALLOCATE_OVERRIDE (0) and ARMn_ALLOCATE_VALUE (2:1) override the MSMC cache allocation of the A72 cluster's requests, a timing-only effect (QEMU has no MSMC cache); the C7x ports' MISC_CORE_CONFIG4-7 are all reserved R 0 (fully modelled); TI: sheet 61 field names only; check: none in function (MSMC cache hit counters, if TI documents them)
 * HW-VERIFY(a72): RST_VEC_LO/HI_CPnc of the C7x ports 4-7 (n 4-7) would be each C7x core's boot vector (latched at its reset, as 6.2.2.10 says for the A72s); no C7x core runs in the model, so they only store; TI: TRM 6.2.2.10 (A72 only), sheet 61 RVBARADDR text; check: with a C7x firmware loaded by Linux remoteproc (k3_c7x), read 0x45A05008/0x45A0500C from the MCU R5: expect the firmware's boot address that TISCI SET_CONFIG gave
 */

/* the common page, 0x00 + 4 i (sheet 61 l.30812-30980) */
static const TIJ7CcBootReg ti_j7_cc_boot_common[TI_J7_CC_BOOT_NCOMMON] = {
    { "CC_REVISION",        0x60000000, 0 },
    { "MSMC_DEF",           0x00000806, 0 },
    { "GIC_CONFIG",         0x0000ff00, 0x0000ff01 },
    { "MISC_CONFIG",        0,          0x000f000f },
    { "PM_FFI_DRU0_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU1_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU2_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU3_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU4_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU5_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU6_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU7_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU8_CONFIG", 0,          0x1f },
    { "PM_FFI_DRU9_CONFIG", 0,          0x1f },
};

enum {
    CCB_CC_DEF = 0, CCB_CP_CONFIG = 1, CCB_PM_CONFIG = 10, CCB_PM_STATUS = 11,
    CCB_MISC_CORE_CONFIG = 12, CCB_PM_FFI_CONFIG = 13,
};
#define CCB_COMMON_FFI_DRU0      4      /* PM_FFI_DRU0_CONFIG, common page */

/* a port's page, 0x00 + 4 i (port 0: l.30983-31139) */
static const TIJ7CcBootReg ti_j7_cc_boot_port[TI_J7_CC_BOOT_NPORT] = {
    { "CC_DEF",           0x0001ff01, 0 },
    { "CP_CONFIG",        0x0420000f, 0x9fe00fff },
    { "RST_VEC_LO_CP0",   0,          0xffffffff },
    { "RST_VEC_HI_CP0",   0,          0x0001ffff },
    { "RST_VEC_LO_CP1",   0,          0xffffffff },
    { "RST_VEC_HI_CP1",   0,          0x0001ffff },
    { "RST_VEC_LO_CP2",   0,          0xffffffff },
    { "RST_VEC_HI_CP2",   0,          0x0001ffff },
    { "RST_VEC_LO_CP3",   0,          0xffffffff },
    { "RST_VEC_HI_CP3",   0,          0x0001ffff },
    { "PM_CONFIG",        0x00000f18, 0x00000fff },
    { "PM_STATUS",        0x0000200f, 0 },
    { "MISC_CORE_CONFIG", 0,          0x7 },
    { "PM_FFI_CONFIG",    0,          0x1f },
};

/* the ports the sheet lists; the C7x ones differ in CC_DEF, MISC_CORE */
#define CCB_PORTS_ARM   0x03u
#define CCB_PORTS_DSP   0xf0u
#define CCB_DSP_CC_DEF  0x090000ffu  /* sheet 61 l.31301 */

#define PM_CONFIG_L2_FLUSHREQ    (1u << 5)
#define PM_CONFIG_CLEAR_MON      (1u << 6)
#define PM_STATUS_L2_HW_FLUSH    (1u << 12)
#define PM_STATUS_CLEAR_MON_ACK  (1u << 14)
#define PM_STATUS_STANDBY_WFI_L2 (1u << 13)
#define PM_STATUS_CORES          0x000000ffu  /* CPU0-3 WFI 3:0, WFE 7:4 */
#define CCB_RST_VEC_LO0          2           /* LO/HI pairs, 2..9 */
#define CCB_RST_VEC_HI_MASK      0x0001ffffu
#define CP_CONFIG_AARCH          0x0000000fu /* core c's bit c */
#define CP_CONFIG_L2PIPE_SHIFT   21
#define CP_CONFIG_L2ACC_SHIFT    25
#define FFI_ENABLE_DETECT        (1u << 0)
#define FFI_FORCE_TIMEOUT        (1u << 1)
#define FFI_TIMEOUT_VAL_SHIFT    2
/*
 * HW-VERIFY(a72): the FFI timeout gaskets count at 1 GHz (1 ns per cycle of TI's timeout_val table), from the write that enables detection or the start of the hang, whichever is later, and a CPU_TIMEOUT_VAL change while counting keeps the running count; TI: TRM SPRUJ52E 8.1.2.14.3 gives the cycle counts per timeout_val but not the gasket's clock nor when the count starts or restarts; check: on the EVM from the MCU R5 hold an A72 port in a state that never answers snoops (TI's SDL FFI test), write 0x45A01034 = 0x1 and time ESM0 event 253 against the MCU timer (1024 cycles expected)
 */
#define FFI_CLOCK_HZ             1000000000ull

static const uint32_t ffi_timeout_cycles[8] = {
    1024, 4096, 16384, 65536, 262144, 1048576, 2097152, 4194303,
};

/* the DMSC core index of core @c of A72 port @n, -1 if none */
static int ti_j7_cc_boot_core(TIJ7CcBootState *s, unsigned n, unsigned c)
{
    if (!s->dmsc || !(CCB_PORTS_ARM & (1u << n))) {
        return -1;
    }
    return ti_dmsc_core_by_mpidr(s->dmsc, (n << ARM_AFF1_SHIFT) | c);
}

/* the C7x (TISCI 0x30 + c) of port @n, -1 if @n is no C7x port */
static int ti_j7_cc_boot_c7x(TIJ7CcBootState *s, unsigned n)
{
    if (!s->dmsc || !(CCB_PORTS_DSP & (1u << n))) {
        return -1;
    }
    return n - 4;
}

/* the 64-bit boot vector behind RST_VEC_LO/HI_CPnc; false: stored only */
static bool ti_j7_cc_boot_vec(TIJ7CcBootState *s, unsigned n, unsigned c,
                              uint64_t *vec)
{
    int core = ti_j7_cc_boot_core(s, n, c);
    int dsp = ti_j7_cc_boot_c7x(s, n);

    if (core >= 0) {
        *vec = ti_dmsc_core_bootvector(s->dmsc, core);
        return true;
    }
    if (dsp >= 0 && c == 0) {
        *vec = ti_dmsc_c7x_bootvector(s->dmsc, dsp);
        return true;
    }
    return false;
}

/*
 * HW-VERIFY(c7x): DMSC_BOOT RST_VEC_LO/HI_CPn0 of the C7x ports 4-7 hold the boot vector of C71SS(n-4), the one TISCI SET_CONFIG of processor 0x30 + (n - 4) sets and GET_STATUS reads, and a register write is what the C7x's next start uses; TI: TRM SPRUJ52E 6.4.2.7 says only that the C71x boots from system memory with its boot vectors in PSRAM1KECC, the workbook (sheet 61) gives RST_VEC_LO 31:0 / RST_VEC_HI 16:0 R/W for every port, TISCI PROC_BOOT gives the C7x boot vector; the link is the A72 ports' reading (TRM 6.2.2.10); check: from the MCU R5 (CCS) after Linux's remoteproc has loaded C71SS0, read 0x45A05008/0x45A0500C: expect the C7x firmware entry Linux passed in SET_CONFIG (the ELF entry of the firmware in /lib/firmware/j784s4-c71_0-fw)
 */
static void ti_j7_cc_boot_set_vec(TIJ7CcBootState *s, unsigned n, unsigned c,
                                  uint64_t vec)
{
    int core = ti_j7_cc_boot_core(s, n, c);
    int dsp = ti_j7_cc_boot_c7x(s, n);

    if (core >= 0) {
        ti_dmsc_core_set_bootvector(s->dmsc, core, vec);
    } else if (dsp >= 0 && c == 0) {
        ti_dmsc_c7x_set_bootvector(s->dmsc, dsp, vec);
    }
}

/*
 * CP_CONFIGn as read: the A72 ports' AARCH bits are the cores' TISCI
 * AARCH32 flags (clear: 1, AArch64); the C7x ports' L2 latencies are
 * TISCI's C7x flags where TISCI has set them.
 * HW-VERIFY(c7x): CP_CONFIGn (n 4-7) L2PIPELINE_LAT 24:21 and L2ACCESS_LAT 28:25 are what TISCI SET_CONFIG's C7x config flags L2_PIPELINE_LATENCY 3:0 and L2_ACCESS_LATENCY 7:4 program, and a register write is what GET_STATUS then reports; TI: workbook sheet 61 gives the fields (R/W, resets 1h and 2h), TISCI PROC_BOOT gives the flags with valid values 1-5 and 2-5, the link between them is not stated (the names and the resets as lowest valid values match); check: from Linux on the EVM load C71SS0 with remoteproc, then from the MCU R5 (CCS) read 0x45A05004: bits 24:21 and 28:25 against the config_flags GET_STATUS of processor 0x30 returns
 */
static uint32_t ti_j7_cc_boot_cp_config(TIJ7CcBootState *s, unsigned n,
                                        uint32_t v)
{
    int dsp = ti_j7_cc_boot_c7x(s, n);

    for (unsigned c = 0; c < 4; c++) {
        int core = ti_j7_cc_boot_core(s, n, c);

        if (core < 0) {
            continue;
        }
        if (ti_dmsc_core_config(s->dmsc, core) & TI_DMSC_ARMV8_CFG_AARCH32) {
            v &= ~(1u << c);
        } else {
            v |= 1u << c;
        }
    }
    if (dsp >= 0) {
        uint32_t cfg = ti_dmsc_c7x_config(s->dmsc, dsp);
        uint32_t pipe = cfg & TI_DMSC_C7X_CFG_L2_PIPELINE_LAT;
        uint32_t acc = (cfg & TI_DMSC_C7X_CFG_L2_ACCESS_LAT) >> 4;

        if (pipe) {
            v = deposit32(v, CP_CONFIG_L2PIPE_SHIFT, 4, pipe);
        }
        if (acc) {
            v = deposit32(v, CP_CONFIG_L2ACC_SHIFT, 4, acc);
        }
    }
    return v;
}

/*
 * HW-VERIFY(a72): CP_CONFIGn (n 0, 1) AARCH bit c is core c's TISCI config flag AARCH32 inverted (TISCI SET_CONFIG of the core sets the bit, a register write sets the flag GET_STATUS reports); TI: TRM SPRUJ52E 6.2.2.10 says CC_CP_CONFIG AARCH selects the 32-bit or 64-bit boot before the core leaves reset, TISCI PROC_BOOT ARMv8 config flag AARCH32 asks for a 32-bit boot; that system firmware programs the one from the other is a reading (TIFS is closed); check: from the MCU R5 (CCS) after Linux has booted read 0x45A01004: bits 3:0 read Fh (all four A72SS0 cores booted AArch64)
 */
static void ti_j7_cc_boot_cp_config_write(TIJ7CcBootState *s, unsigned n,
                                          uint32_t v)
{
    int dsp = ti_j7_cc_boot_c7x(s, n);

    for (unsigned c = 0; c < 4; c++) {
        int core = ti_j7_cc_boot_core(s, n, c);

        if (core < 0) {
            continue;
        }
        if (v & (1u << c)) {
            ti_dmsc_core_update_config(s->dmsc, core, 0,
                                       TI_DMSC_ARMV8_CFG_AARCH32);
        } else {
            ti_dmsc_core_update_config(s->dmsc, core,
                                       TI_DMSC_ARMV8_CFG_AARCH32, 0);
            qemu_log_mask(LOG_UNIMP, "ti-j7-cc-boot: CP_CONFIG%u AARCH "
                          "bit %u clear (32-bit boot at 0x0): stored as the "
                          "core's AARCH32 flag, the core still starts in "
                          "AArch64\n", n, c);
        }
    }
    if (dsp >= 0) {
        uint32_t pipe = extract32(v, CP_CONFIG_L2PIPE_SHIFT, 4);
        uint32_t acc = extract32(v, CP_CONFIG_L2ACC_SHIFT, 4);

        ti_dmsc_c7x_update_config(s->dmsc, dsp, pipe | acc << 4,
                                  TI_DMSC_C7X_CFG_L2_PIPELINE_LAT |
                                  TI_DMSC_C7X_CFG_L2_ACCESS_LAT);
    }
}

/*
 * The FFI timeout gasket on @line after its config @cfg was written.
 * HW-VERIFY(a72): PM_FFI_CONFIGn / PM_FFI_DRUk_CONFIG CPU_FORCE_TIMEOUT (bit 1) written 1 while CPU_ENABLE_TIMEOUT_DETECT (bit 0) is 1 raises the gasket's timed-out output (ESM0 level event 253/254/257-260 for ports 0/1/4-7, 261 for DRU0, 360-363 for DRU4-7) at once, it stays up when FORCE is cleared (sticky) and drops when ENABLE_TIMEOUT_DETECT is cleared; TI: TRM SPRUJ52E 8.1.2.14.3.1 says the gasket's timed-out interrupt needs enable_timeout_detect and a timeout value, "is sticky and needs to be cleared during recovery", and that SoC registers drive these tie-offs; the workbook gives the field names only (what FORCE does, the clearing step, the delay are not stated); check: on the EVM from the MCU R5 (CCS) write 0x45A01034 = 0x3, read ESM0 raw status 0x007004E0 bit 29 (event 253); write 0x45A01034 = 0x1: bit 29 still 1 if sticky; write 0x45A01034 = 0 and clear the ESM raw bit: it stays 0
 */
static void ti_j7_cc_boot_ffi_rearm(TIJ7CcBootState *s)
{
    int64_t next = -1;

    for (unsigned i = 0; i < TI_J7_CC_BOOT_NFFI; i++) {
        if (s->ffi_deadline[i] >= 0 &&
            (next < 0 || s->ffi_deadline[i] < next)) {
            next = s->ffi_deadline[i];
        }
    }
    if (next < 0) {
        timer_del(s->ffi_timer);
    } else {
        timer_mod(s->ffi_timer, next);
    }
}

static uint32_t ti_j7_cc_boot_ffi_cfg(TIJ7CcBootState *s, unsigned line)
{
    if (line >= TI_J7_CC_BOOT_FFI_DRU0) {
        return s->common[CCB_COMMON_FFI_DRU0 + line - TI_J7_CC_BOOT_FFI_DRU0];
    }
    return s->port[line][CCB_PM_FFI_CONFIG];
}

static void ti_j7_cc_boot_ffi(TIJ7CcBootState *s, unsigned line,
                              uint32_t cfg)
{
    uint32_t bit = 1u << line;
    int64_t dl = -1;

    if (!(cfg & FFI_ENABLE_DETECT)) {
        s->ffi_timed_out &= ~bit;
    } else if (cfg & FFI_FORCE_TIMEOUT) {
        s->ffi_timed_out |= bit;
    }
    if ((cfg & FFI_ENABLE_DETECT) && (s->ffi_hang & bit) &&
        !(s->ffi_timed_out & bit)) {
        dl = s->ffi_deadline[line];
        if (dl < 0) {
            uint32_t cyc = ffi_timeout_cycles[extract32(cfg,
                                              FFI_TIMEOUT_VAL_SHIFT, 3)];

            dl = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                 muldiv64(cyc, NANOSECONDS_PER_SECOND, FFI_CLOCK_HZ);
        }
    }
    if (dl != s->ffi_deadline[line]) {
        s->ffi_deadline[line] = dl;
        ti_j7_cc_boot_ffi_rearm(s);
    }
    qemu_set_irq(s->ffi_out[line], !!(s->ffi_timed_out & bit));
}

/* a gasket's counter expired: its sticky timed-out output rises */
static void ti_j7_cc_boot_ffi_expire(void *opaque)
{
    TIJ7CcBootState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (unsigned i = 0; i < TI_J7_CC_BOOT_NFFI; i++) {
        if (s->ffi_deadline[i] >= 0 && s->ffi_deadline[i] <= now) {
            s->ffi_deadline[i] = -1;
            s->ffi_timed_out |= 1u << i;
            qemu_set_irq(s->ffi_out[i], 1);
        }
    }
    ti_j7_cc_boot_ffi_rearm(s);
}

/* "ffi-hang" @n: the far side of gasket @n's interface stops answering */
static void ti_j7_cc_boot_ffi_hang(void *opaque, int n, int level)
{
    TIJ7CcBootState *s = opaque;

    s->ffi_hang = deposit32(s->ffi_hang, n, 1, level != 0);
    ti_j7_cc_boot_ffi(s, n, ti_j7_cc_boot_ffi_cfg(s, n));
}

/*
 * PM_STATUS of A72 port @n from its vCPUs: off or halted in WFI is WFI,
 * halted in WFE is WFE, running neither (ti-dmsc-proc.c cpu_wait_flags()).
 * HW-VERIFY(a72): DMSC_BOOT PM_STATUSn CPUc_WFI reads 1 for a core that is powered off or held in reset, as at reset (200Fh with every core off), and STANDBY_WFI_L2 reads 1 while all four cores read WFI; TI: workbook sheet 61 l.30983-31139 gives the reset 200Fh and the field names only (TRM 6.2 has no text on PM_STATUS); check: from the MCU R5 (CCS, DMSC-privileged view) read 0x45A0102C with A72 cores 1-3 off under Linux (echo 0 > /sys/devices/system/cpu/cpu1/online etc.) and core 0 busy: expect 0x0000000e; all four in WFI (cpuidle, idle system) expect 0x0000200f
 */
static uint32_t ti_j7_cc_boot_pm_status(TIJ7CcBootState *s, unsigned n,
                                        uint32_t stored)
{
    uint32_t st = stored & ~(PM_STATUS_CORES | PM_STATUS_STANDBY_WFI_L2);
    bool found = false;

    for (unsigned c = 0; c < 4; c++) {
        int core = ti_j7_cc_boot_core(s, n, c);
        CPUState *cs;

        if (core < 0) {
            continue;
        }
        found = true;
        cs = arm_get_cpu_by_id((n << ARM_AFF1_SHIFT) | c);
        if (!cs || ARM_CPU(cs)->power_state == PSCI_OFF) {
            st |= 1u << c;
        } else if (qatomic_read(&cs->halted)) {
            st |= qatomic_read(&ARM_CPU(cs)->env.halt_reason) == HALT_WFE ?
                  1u << (4 + c) : 1u << c;
        }
    }
    if (!found) {
        return stored;
    }
    if ((st & 0xf) == 0xf) {
        st |= PM_STATUS_STANDBY_WFI_L2;
    }
    return st;
}

static bool ti_j7_cc_boot_port_present(unsigned n)
{
    return n < TI_J7_CC_BOOT_NPORTS &&
           ((CCB_PORTS_ARM | CCB_PORTS_DSP) & (1u << n));
}

static uint32_t ti_j7_cc_boot_port_reset(unsigned n, unsigned i)
{
    if ((CCB_PORTS_DSP & (1u << n)) && i == CCB_CC_DEF) {
        return CCB_DSP_CC_DEF;
    }
    return ti_j7_cc_boot_port[i].reset;
}

static uint32_t ti_j7_cc_boot_port_rw(unsigned n, unsigned i)
{
    if ((CCB_PORTS_DSP & (1u << n)) && i == CCB_MISC_CORE_CONFIG) {
        return 0;   /* the C7x pages: MISC_CORE_CONFIG all reserved */
    }
    return ti_j7_cc_boot_port[i].rw;
}

/* the register at @addr: its storage, R/W mask and name; NULL if none */
static uint32_t *ti_j7_cc_boot_reg(TIJ7CcBootState *s, hwaddr addr,
                                   uint32_t *rw, const char **name,
                                   unsigned *port, unsigned *idx)
{
    unsigned page = addr >> 12, i = (addr & 0xfff) / 4;

    if (page == 0 && i < TI_J7_CC_BOOT_NCOMMON) {
        *rw = ti_j7_cc_boot_common[i].rw;
        *name = ti_j7_cc_boot_common[i].name;
        *port = UINT_MAX;
        *idx = i;
        return &s->common[i];
    }
    if (page >= 1 && ti_j7_cc_boot_port_present(page - 1) &&
        i < TI_J7_CC_BOOT_NPORT) {
        *rw = ti_j7_cc_boot_port_rw(page - 1, i);
        *name = ti_j7_cc_boot_port[i].name;
        *port = page - 1;
        *idx = i;
        return &s->port[page - 1][i];
    }
    return NULL;
}

static uint64_t ti_j7_cc_boot_read(void *opaque, hwaddr addr, unsigned size)
{
    TIJ7CcBootState *s = opaque;
    const char *name;
    unsigned port, idx;
    uint32_t rw, *r = ti_j7_cc_boot_reg(s, addr & ~3, &rw, &name, &port,
                                        &idx);

    if (!r) {
        qemu_log_mask(LOG_UNIMP, "ti-j7-cc-boot: read of 0x%" HWADDR_PRIx
                      ", not in TI's sheet 61\n", addr);
        return 0;
    }
    if (port != UINT_MAX && idx == CCB_PM_STATUS) {
        return ti_j7_cc_boot_pm_status(s, port, *r);
    }
    if (port != UINT_MAX && idx == CCB_CP_CONFIG) {
        return ti_j7_cc_boot_cp_config(s, port, *r);
    }
    if (port != UINT_MAX && idx >= CCB_RST_VEC_LO0 && idx < CCB_PM_CONFIG) {
        uint64_t vec = 0;

        if (ti_j7_cc_boot_vec(s, port, (idx - CCB_RST_VEC_LO0) / 2, &vec)) {
            return (idx - CCB_RST_VEC_LO0) & 1 ?
                   (uint32_t)(vec >> 32) & CCB_RST_VEC_HI_MASK :
                   (uint32_t)vec;
        }
    }
    return *r;
}

static void ti_j7_cc_boot_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    TIJ7CcBootState *s = opaque;
    const char *name;
    unsigned port, idx;
    uint32_t rw, v = val, *r = ti_j7_cc_boot_reg(s, addr & ~3, &rw, &name,
                                                 &port, &idx);
    uint64_t vec = 0;

    if (!r) {
        qemu_log_mask(LOG_UNIMP, "ti-j7-cc-boot: write of 0x%" HWADDR_PRIx
                      ", not in TI's sheet 61\n", addr);
        return;
    }
    if ((v ^ *r) & ~rw) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-cc-boot: 0x%" HWADDR_PRIx
                      " %s 0x%x: read-only bits ignored\n", addr, name, v);
    }
    if (port != UINT_MAX && idx == CCB_CP_CONFIG) {
        /* the fields that live in the DMSC model are merged in first */
        *r = ti_j7_cc_boot_cp_config(s, port, *r);
    }
    *r = (*r & ~rw) | (v & rw);
    if (port == UINT_MAX) {
        if (idx >= CCB_COMMON_FFI_DRU0 && idx < CCB_COMMON_FFI_DRU0 + 10) {
            ti_j7_cc_boot_ffi(s, TI_J7_CC_BOOT_FFI_DRU0 + idx -
                              CCB_COMMON_FFI_DRU0, *r);
        }
        return;
    }
    if (idx == CCB_PM_FFI_CONFIG) {
        ti_j7_cc_boot_ffi(s, port, *r);
        return;
    }
    if (idx == CCB_CP_CONFIG) {
        ti_j7_cc_boot_cp_config_write(s, port, *r);
    }
    if (idx == CCB_PM_CONFIG) {
        uint32_t *st = &s->port[port][CCB_PM_STATUS];

        /* the handshakes: no L2 to flush, no monitor to clear */
        *st &= ~(PM_STATUS_L2_HW_FLUSH | PM_STATUS_CLEAR_MON_ACK);
        if (*r & PM_CONFIG_L2_FLUSHREQ) {
            *st |= PM_STATUS_L2_HW_FLUSH;
        }
        if (*r & PM_CONFIG_CLEAR_MON) {
            *st |= PM_STATUS_CLEAR_MON_ACK;
        }
    } else if (idx >= CCB_RST_VEC_LO0 && idx < CCB_PM_CONFIG &&
               ti_j7_cc_boot_vec(s, port, (idx - CCB_RST_VEC_LO0) / 2,
                                 &vec)) {

        /*
         * HW-VERIFY(a72): a write of RST_VEC_LO/HI_CPnc sets the vector core c of A72 cluster n starts at when it next leaves reset, and the register reads back the vector TISCI SET_CONFIG last gave; TI: TRM SPRUJ52E 6.2.2.10 (the 64-bit boot vector from CC_RST_VEC_LO/HI latched into RVBAR at reset), sheet 61 RST_VEC_LO 31:0, RST_VEC_HI 16:0; that system firmware's SET_CONFIG writes these registers is a reading (TI's TIFS source is closed); check: from the MCU R5 (CCS) after Linux has booted, read 0x45A01010/0x45A01014 (A72 core 1): expect the TF-A entry (0x70000000, bl31 base) TF-A passed in SET_CONFIG
         */
        if ((idx - CCB_RST_VEC_LO0) & 1) {
            vec = (uint32_t)vec | (uint64_t)(*r & CCB_RST_VEC_HI_MASK) << 32;
        } else {
            vec = (vec & ~0xffffffffull) | *r;
        }
        ti_j7_cc_boot_set_vec(s, port, (idx - CCB_RST_VEC_LO0) / 2, vec);
    } else if (idx == CCB_CP_CONFIG && !s->warned) {
        s->warned = true;
        qemu_log_mask(LOG_UNIMP, "ti-j7-cc-boot: CP_CONFIG%u written: "
                      "ENDIAN, CP15DISABLE, CONFIGTE (and the A72 ports' L2 "
                      "latencies) stored only (logged once)\n", port);
    }
}

static const MemoryRegionOps ti_j7_cc_boot_ops = {
    .read = ti_j7_cc_boot_read,
    .write = ti_j7_cc_boot_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void ti_j7_cc_boot_reset(DeviceState *dev)
{
    TIJ7CcBootState *s = TI_J7_CC_BOOT(dev);

    for (unsigned i = 0; i < TI_J7_CC_BOOT_NCOMMON; i++) {
        s->common[i] = ti_j7_cc_boot_common[i].reset;
    }
    for (unsigned n = 0; n < TI_J7_CC_BOOT_NPORTS; n++) {
        for (unsigned i = 0; i < TI_J7_CC_BOOT_NPORT; i++) {
            s->port[n][i] = ti_j7_cc_boot_port_present(n) ?
                            ti_j7_cc_boot_port_reset(n, i) : 0;
        }
    }
    for (unsigned i = 0; i < TI_J7_CC_BOOT_NFFI; i++) {
        if (s->ffi_timed_out & (1u << i)) {
            qemu_irq_lower(s->ffi_out[i]);
        }
    }
    s->ffi_timed_out = 0;
    for (unsigned i = 0; i < TI_J7_CC_BOOT_NFFI; i++) {
        s->ffi_deadline[i] = -1;
    }
    timer_del(s->ffi_timer);
}

static void ti_j7_cc_boot_init(Object *obj)
{
    TIJ7CcBootState *s = TI_J7_CC_BOOT(obj);

    memory_region_init_io(&s->iomem, obj, &ti_j7_cc_boot_ops, s,
                          TYPE_TI_J7_CC_BOOT, TI_J7_CC_BOOT_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_out_named(DEVICE(obj), s->ffi_out, "ffi-timed-out",
                             TI_J7_CC_BOOT_NFFI);
    qdev_init_gpio_in_named(DEVICE(obj), ti_j7_cc_boot_ffi_hang, "ffi-hang",
                            TI_J7_CC_BOOT_NFFI);
    s->ffi_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_j7_cc_boot_ffi_expire,
                                s);
    for (unsigned i = 0; i < TI_J7_CC_BOOT_NFFI; i++) {
        s->ffi_deadline[i] = -1;
    }
}

static bool ti_j7_cc_boot_ffi_needed(void *opaque)
{
    TIJ7CcBootState *s = opaque;

    return s->ffi_hang || timer_pending(s->ffi_timer);
}

static const VMStateDescription vmstate_ti_j7_cc_boot_ffi = {
    .name = TYPE_TI_J7_CC_BOOT "/ffi-counter",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j7_cc_boot_ffi_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ffi_hang, TIJ7CcBootState),
        VMSTATE_INT64_ARRAY(ffi_deadline, TIJ7CcBootState,
                            TI_J7_CC_BOOT_NFFI),
        VMSTATE_TIMER_PTR(ffi_timer, TIJ7CcBootState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_j7_cc_boot = {
    .name = TYPE_TI_J7_CC_BOOT,
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(common, TIJ7CcBootState, TI_J7_CC_BOOT_NCOMMON),
        VMSTATE_UINT32_2DARRAY(port, TIJ7CcBootState, TI_J7_CC_BOOT_NPORTS,
                               TI_J7_CC_BOOT_NPORT),
        VMSTATE_UINT32_V(ffi_timed_out, TIJ7CcBootState, 2),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_j7_cc_boot_ffi,
        NULL
    },
};

static const Property ti_j7_cc_boot_props[] = {
    DEFINE_PROP_LINK("dmsc", TIJ7CcBootState, dmsc, TYPE_TI_DMSC,
                     TIDmscState *),
};

static void ti_j7_cc_boot_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_ti_j7_cc_boot;
    device_class_set_props(dc, ti_j7_cc_boot_props);
    device_class_set_legacy_reset(dc, ti_j7_cc_boot_reset);
}

static const TypeInfo ti_j7_cc_boot_info = {
    .name = TYPE_TI_J7_CC_BOOT,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ7CcBootState),
    .instance_init = ti_j7_cc_boot_init,
    .class_init = ti_j7_cc_boot_class_init,
};

static void ti_j7_cc_boot_register_types(void)
{
    type_register_static(&ti_j7_cc_boot_info);
}

type_init(ti_j7_cc_boot_register_types)
