/*
 * TI K3 safety blocks: PBIST, LBIST, DCC, MCRC64, ECC aggregator
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What this is
 * ------------
 * Every register of TI's register workbook with its reset value and
 * per-field access (hw/misc/ti-k3-safety-regs.c.inc, generated from
 * J784S4_Registers_Public_20250808: sheet 216 PBIST, 77 DCC, 182 MCRC, 76
 * MCU0_LBIST_*, every ECC aggregator sheet), and the functions TI's TRM
 * SPRUJ52E documents for each block, in simulated time:
 *
 * - DCC (12.10.1): the two counters on their selected clocks (the rates
 *   come from the SoC, TIK3DccClkFn: TRM Table 5-35), the VALID0 window,
 *   the error conditions (Clock1 early, late, a clock not present),
 *   single-shot (both kinds) and continuous mode, continue on error, the
 *   error count, the three 4-deep FIFOs (on error, or every window),
 *   FIFO_READ, the count read registers, DONE and ERR outputs. Event
 *   driven: a timer at the end of the running window; a read brings the
 *   counters up to date. Not modelled: the synchroniser delays (two source
 *   clocks at the start, 3 FICLK + 2 source clocks at an error; 12.10.1.2.1
 *   and .6), jitter.
 * - MCRC (12.10.3): the CRC64 PSA (x^64 + x^4 + x^3 + x + 1), data
 *   capture, Full-CPU, Semi-CPU and AUTO modes: pattern and sector
 *   counters, PSA_SECSIGREG, the compare with CRC_REG, CURSEC and its
 *   freeze, the compression complete, CRC fail, overrun, underrun and
 *   timeout flags (the timeout counter at FICLK / 64 with the watchdog and
 *   block pre-loads), INT_OFFSET with its clear on read, BUSY, the
 *   interrupt (flag and enable) and a DMA request pulse per channel in
 *   AUTO mode. Not modelled: data trace (not supported, 12.10.3.1.2),
 *   power down beyond its bit.
 * - PBIST (12.10.5): the access gate of PACT, the three documented runs
 *   (positive, started by DLR ROM | CAM; negative and ROM test, started by
 *   STR) with their results and the done interrupt. No memory is tested:
 *   the positive test passes, the negative test gives TI's expected
 *   failure, the ROM test compares D/E with TI's MISR for the programmed
 *   vector (hw/misc/ti-k3-pbist-rom.c.inc, TRM 5.5.27.1.1.3). The
 *   positive test runs the algorithms and RAM groups that ROM, OVER, ALGO
 *   and RINFO select; it fails only on a RAM group given a fault through
 *   the "test-fault-groups" test input.
 * - LBIST (12.10.4, in a CTRL_MMR): BIST_DONE once BIST_RUN is Fh with
 *   BIST_RESET 1 (the macro out of reset) and RUNBIST_MODE Fh,
 *   the expected MISR of the instance (TRM 5.5.21.1.1, the "misr"
 *   property), the test completion output. No logic is tested.
 * - ECC aggregator (12.10.6): the serial access to the endpoints by
 *   VECTOR, each endpoint as TI's appendix sheet 9 gives it
 *   (hw/misc/ti-k3-ecc-endpoints.c.inc): ECC (RAM) wrappers, inject only
 *   or with error capture, and EDC interconnect endpoints with their
 *   checker groups; their registers (12.10.6.3), error injection
 *   (FORCE_SEC / FORCE_DED with ECC_ROW, FORCE_N_ROW, ERROR_ONCE on the
 *   next access of the RAM where the SoC gives the RAM,
 *   ti_k3_ecc_aggr_set_ram(); FORCE_SE / FORCE_DE with FORCE_N_BIT on a
 *   checker group), the saturating pending counts with their set and
 *   clear fields, the SEC/DED status and enable registers, EOI, and the
 *   corrected / uncorrected level and pulse outputs. Inject-only wrappers
 *   hand their injected errors to the IP's own ECC logic (error_fn);
 *   ECC_ENABLE 0 leaves written rows without ECC (seen by a checked read);
 *   in write-through mode ("write-through") the force bits act on writes.
 *
 * Provenance
 * ----------
 * - Registers: the workbook sheets above (the .inc gives each row's sheet
 *   line); unknown offsets are reserved: read 0, LOG_GUEST_ERROR.
 * - Behaviour: the TRM sections named above and at the code; drivers read
 *   for what software does: TI SDL (dcc, mcrc, pbist, lbist, ecc), U-Boot
 *   k3_bist.c.
 * - Readings that TI's documents do not state outright carry a
 *   HW-VERIFY(safety) comment where they live.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "qemu/bswap.h"
#include "qemu/host-utils.h"
#include "qemu/bitmap.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-safety.h"

#include "ti-k3-safety-regs.c.inc"
#include "ti-k3-ecc-endpoints.c.inc"
#include "ti-k3-pbist-rom.c.inc"

const unsigned ti_k3_ecc_aggr_info_num = ARRAY_SIZE(ti_k3_ecc_aggr_info);

#define R(off) ((off) / 4)

/* PBIST */
#define PBIST_RF0L          0x000   /* RFnL at 4n, RFnU at 0x40 + 4n */
#define PBIST_RF0U          0x040
#define PBIST_D             0x120
#define PBIST_E             0x124
#define PBIST_CA0           0x130
#define PBIST_CL0           0x140
#define PBIST_I0            0x150
#define PBIST_RAMT          0x160
#define PBIST_CMS           0x168
#define PBIST_CSR           0x178
#define PBIST_DLR           0x164
#define PBIST_STR           0x16c
#define PBIST_PACT          0x180
#define PBIST_FSRF          0x190
#define PBIST_FSRC          0x198
#define PBIST_FSRA          0x1a0
#define PBIST_FSRDL0        0x1a8
#define PBIST_FSRDL1        0x1b0
#define PBIST_MARGIN_MODE   0x1b4
#define PBIST_SCR           0x170   /* 64 bits */
#define PBIST_SCR_RESET     0xfedcba9876543210ULL   /* sheet 216 */
#define PBIST_OVER          0x188
#define PBIST_OVER_RINFO    0x1u    /* RINFO override */
#define PBIST_OVER_ALGO     0x8u    /* ALGO override */
#define PBIST_ROM           0x1c0
#define PBIST_ROM_RAM       0x1u    /* RAM group information from the ROM */
#define PBIST_ROM_ALGO      0x2u    /* algorithm information from the ROM */
#define PBIST_ALGO          0x1c4
#define PBIST_RINFOL        0x1c8   /* RINFOU at 0x1cc */

/* LBIST (MCU0_LBIST_* layout, sheet 76) */
#define LBIST_CTRL          0x00
#define LBIST_STAT          0x18
#define LBIST_MISR          0x1c
#define LBIST_CTRL_BIST_RUN 0x0f000000u
#define LBIST_CTRL_BIST_RESET 0x80000000u
#define LBIST_CTRL_RUNBIST_MODE 0x0000f000u
#define LBIST_STAT_DONE     0x80000000u
#define LBIST_STAT_RUNNING  0x00008000u
#define LBIST_SIZE          0x20

/* DCC */
#define DCC_GCTRL           0x00
#define DCC_CNTSEED0        0x08
#define DCC_VALIDSEED0      0x0c
#define DCC_CNTSEED1        0x10
#define DCC_CNT0            0x18
#define DCC_VALID0          0x1c
#define DCC_CNT1            0x20
#define DCC_CLKSRC1         0x24
#define DCC_CLKSRC0         0x28
#define DCC_GCTRL2          0x2c
#define DCC_STATUS2         0x30
#define DCC_ERRCNT          0x34
#define DCC_STATUS          0x14
#define DCC_STATUS_ERR      0x1
#define DCC_STATUS_DONE     0x2
#define DCC_ENA_OFF         0x5

/* MCRC64 */
#define MCRC_CTRL0          0x00
#define MCRC_CTRL1          0x08           /* PWDN: bit 0 */
#define MCRC_CTRL2          0x10
#define MCRC_INTS           0x18
#define MCRC_INTR           0x20
#define MCRC_STATUS         0x28
#define MCRC_CH(n)          (0x40 * (n))   /* n = 1..4 */
#define MCRC_PSA_SIGREG     0x20           /* within a channel, L/H */
#define MCRC_PSA_SECSIGREG  0x30
#define MCRC_RAW_DATAREG    0x38
#define MCRC_CPY            0x200          /* 4 x 128-byte PSA_SIGREG copies */
#define MCRC_POLY           0x1bull        /* x^4 + x^3 + x + 1 */

/* ECC aggregator */
#define ECC_REV             0x00
#define ECC_VECTOR          0x08
#define ECC_STAT            0x0c
#define ECC_WRAP            0x10
#define ECC_WRAP_END        0x3c
#define ECC_WRAP_CTRL       0x14    /* ECC RAM wrapper ECC_CTRL */
#define ECC_WRAP_ERR_CTRL1  0x18    /* ECC_ERR_CTRL1: ECC_ROW */
#define ECC_WRAP_ERR_STAT1  0x20
#define ECC_WRAP_ERR_STAT3  0x28
#define ECC_CTRL_FORCE_SEC  0x08
#define ECC_CTRL_FORCE_DED  0x10
#define ECC_SEC_EOI         0x3c
#define ECC_SEC_STATUS      0x40
#define ECC_SEC_EN_SET      0x80
#define ECC_SEC_EN_CLR      0xc0
#define ECC_DED             0x100   /* DED registers: SEC's + 0x100 */
#define ECC_AGGR_EN_SET     0x200
#define ECC_AGGR_EN_CLR     0x204
#define ECC_AGGR_ST_SET     0x208
#define ECC_AGGR_ST_CLR     0x20c
#define ECC_VECTOR_RD_SVBUS 0x00008000u
#define ECC_VECTOR_DONE     0x01000000u
#define ECC_VECTOR_MASK     0x00ff87ffu
#define ECC_SIZE            0x210

static TIK3SafetyKind safety_kind(TIK3SafetyState *s)
{
    return TI_K3_SAFETY_GET_CLASS(s)->kind;
}

static void safety_unimp(TIK3SafetyState *s, const char *what)
{
    if (!s->unimp_logged) {
        s->unimp_logged = true;
        qemu_log_mask(LOG_UNIMP, "%s: %s not modelled (ends at once)\n",
                      object_get_canonical_path_component(OBJECT(s)), what);
    }
}

/* ---- ECC aggregator ---- */

#define EW(off)             (((off) - ECC_WRAP) / 4)
#define ECC_WRAP_REV_VAL    0x66a49a02u     /* TRM 12.10.6.3.1 */
#define ECC_CTRL_ECC_ENABLE 0x01
#define ECC_CTRL_ECC_CHECK  0x02
#define ECC_CTRL_RMW        0x04
#define ECC_CTRL_N_ROW      0x20
#define ECC_CTRL_ONCE       0x40
#define EDC_CTRL_FORCE_SE   0x08
#define EDC_CTRL_FORCE_DE   0x10
#define EDC_CTRL_N_BIT      0x20
/* ecc_cnt[] index: wrapper SEC, DED, parity; EDC COR, UNC, INJ_COR, INJ_UNC */
enum { W_SEC, W_DED, W_PAR };
enum { E_COR, E_UNC, E_INJ_COR, E_INJ_UNC };

static const TIK3EccEndpoint ecc_default_ep;    /* a full ECC wrapper */

static const TIK3EccEndpoint *ecc_ep(TIK3SafetyState *s, uint32_t ram)
{
    return s->ep && ram < s->ep_num ? &s->ep[ram] : &ecc_default_ep;
}

static uint32_t *ecc_wrap_reg(TIK3SafetyState *s, hwaddr a)
{
    uint32_t ram = s->regs[R(ECC_VECTOR)] & 0x7ff;

    if (ram >= s->num_rams || ram >= TI_K3_ECC_MAX_RAMS) {
        return NULL;
    }
    return &s->wrap[ram][(a - ECC_WRAP) / 4];
}

/*
 * The aggregator's own errors (TRM 12.10.6.1.1: parity on its FIFOs and
 * serial transactions, serial timeout) are non-correctable: an
 * ECC_AGGR_STATUS count (PARITY_ERR bits 1:0, SVBUS_TIMEOUT 3:2) whose
 * ECC_AGGR_ENABLE bit (parity 0, timeout 1) is set raises ECC_DED_INT
 * (12.10.6.2.5, 12.10.6.2.7.4.2 step 1 enables them for that).
 * HW-VERIFY(eccaggr): a non-zero ECC_AGGR_STATUS count, also one software set through ECC_AGGR_STATUS_SET, raises ECC_DED_INT while its ECC_AGGR_ENABLE bit is set and drops it when the count is decremented to 0 or the enable cleared; the aggregator's SEC/DED status registers show no bit for it; TI: TRM 12.10.6.1.1 and 12.10.6.2.5 (parity and timeout are non-correctable interrupts), 12.10.6.2.7.4.2 (enable them in ECC_AGGR_ENABLE_SET), silent on whether a software set raises the level and on any status bit for it; check: on NAVSS0_VIRTSS_ECC_AGGR_0 (0x31002000) write 1h to ECC_AGGR_ENABLE_SET (0x200) and 1h to ECC_AGGR_STATUS_SET (0x208), read ESM0 RAW for event 167 (set expected), then 1h to ECC_AGGR_STATUS_CLR (0x20C): clear expected
 */
static bool ecc_aggr_err(TIK3SafetyState *s)
{
    uint32_t st = s->regs[R(ECC_AGGR_ST_SET)];
    uint32_t en = s->regs[R(ECC_AGGR_EN_SET)];

    return ((en & 1) && (st & 3)) || ((en & 2) && (st & 0xc));
}

/* SEC (ded false) or DED status word i, enable word i */
static bool ecc_pending(TIK3SafetyState *s, bool ded)
{
    hwaddr d = ded ? ECC_DED : 0;

    for (uint32_t i = 0; i < s->nwords; i++) {
        if (s->regs[R(d + ECC_SEC_STATUS) + i] &
            s->regs[R(d + ECC_SEC_EN_SET) + i]) {
            return true;
        }
    }
    if (ded) {
        /*
         * The aggregator's own parity / serial bus timeout errors
         * (AGGR_STATUS 1:0 / 3:2) while enabled (AGGR_ENABLE bit 0 / 1).
         * HW-VERIFY(safety): an enabled non-zero AGGR_STATUS PARITY or TIMEOUT count drives the aggregator's uncorrected (DED) output, as the DDRSS aggregators do (hw/misc/ti-j7-ddrss.c); TI: TRM SPRUJ52E 12.10.6.2.5 "Non-correctable interrupt (ECC_DED_INT) ... parity check, redundancy check or timeout occurrence", 12.10.6.2.7.4.2 step 1 (ECC_AGGR_ENABLE_SET bit 1 timeout, bit 0 parity), the line itself silent; check: on the EVM write MMCSD0's RXMEM aggregator 0x02A24200 = 1 (AGGR_ENABLE_SET PARITY), 0x02A24208 = 1 (AGGR_STATUS_SET), read ESM0 RAW 0x007004A0 bit 17 (event 177): set means the model is right
         */
        return ecc_aggr_err(s);
    }
    return false;
}

static void ecc_update(TIK3SafetyState *s, bool pulse_sec, bool pulse_ded)
{
    bool sec = ecc_pending(s, false), ded = ecc_pending(s, true);

    qemu_set_irq(s->irq[0], sec);
    qemu_set_irq(s->irq[1], ded);
    if (pulse_sec && sec) {
        qemu_irq_pulse(s->irq[2]);
    }
    if (pulse_ded && ded) {
        qemu_irq_pulse(s->irq[3]);
    }
}

static void ecc_set_pend(TIK3SafetyState *s, uint32_t ram, bool ded, bool on)
{
    uint32_t *st = &s->regs[R((ded ? ECC_DED : 0) + ECC_SEC_STATUS) + ram / 32];
    uint32_t bit = 1u << (ram % 32);

    if (ram / 32 >= s->nwords) {
        return;
    }
    if (on) {
        *st |= bit & (ded ? s->ded_valid : s->sec_valid)[ram / 32];
    } else {
        *st &= ~bit;
    }
}

/*
 * Software's clear of an endpoint's pending count (a CLR field of its
 * ECC_ERR_STAT1 / ECC_CBASS_ERR_STAT1 written non-zero) also drops a
 * pending bit that software set in the aggregator's status register.
 */
static void ecc_sw_clear(TIK3SafetyState *s, uint32_t ram, bool sec, bool ded)
{
    if (ram / 32 < TI_K3_ECC_MAX_STATUS) {
        if (sec) {
            s->ecc_sw_pend[0][ram / 32] &= ~(1u << (ram % 32));
        }
        if (ded) {
            s->ecc_sw_pend[1][ram / 32] &= ~(1u << (ram % 32));
        }
    }
}

/*
 * The endpoint's pending counts, and the bits software set (W1TS), make its
 * bits of the status registers
 */
static void ecc_refresh(TIK3SafetyState *s, uint32_t ram)
{
    const uint8_t *c = s->ecc_cnt[ram];
    bool sec, ded;

    if (ecc_ep(s, ram)->edc) {
        sec = c[E_COR] || c[E_INJ_COR];
        ded = c[E_UNC] || c[E_INJ_UNC];
    } else {
        /*
         * CTR_REG_ERR (ECC_ERR_STAT1 bit 4) and SVBUS_TIMEOUT_ERR
         * (ECC_ERR_STAT3 bit 1) are non-correctable as parity is (TRM
         * 12.10.6.1.1, 12.10.6.2.5): the RAM's DED status while set.
         * HW-VERIFY(eccaggr): a wrapper's CTR_REG_ERR or SVBUS_TIMEOUT_ERR, also when software set it (W1S), sets the endpoint's DED status bit (and ECC_DED_INT when enabled) until CLR_CTRL_REG_ERR / CLR_SVBUS_TIMEOUT_ERR; TI: TRM 12.10.6.1.1 (a control-bit flip generates an interrupt, a serial timeout is non-correctable), 12.10.6.2.5 (non-correctable: DED, parity, redundancy, timeout), 12.10.6.3.5 / 12.10.6.3.7 (W1S fields), silent on which status bit a software set reaches; check: on MCU_MSRAM_1MB0's aggregator, ECC_VECTOR = 0, write ECC_ERR_STAT1 = 10h (CTR_REG_ERR), read DED_STATUS_REG0 bit 0 (set expected), write ECC_ERR_STAT1 = 1000h (CLR_CTRL_REG_ERR), read it again (clear expected); the same with ECC_ERR_STAT3 = 2h / 200h
         */
        sec = c[W_SEC];
        ded = c[W_DED] || c[W_PAR] ||
              (s->wrap[ram][EW(ECC_WRAP_ERR_STAT1)] & 0x10) ||
              (s->wrap[ram][EW(ECC_WRAP_ERR_STAT3)] & 0x2);
    }
    if (ram / 32 < TI_K3_ECC_MAX_STATUS) {
        sec |= s->ecc_sw_pend[0][ram / 32] & (1u << (ram % 32));
        ded |= s->ecc_sw_pend[1][ram / 32] & (1u << (ram % 32));
    }
    ecc_set_pend(s, ram, false, sec);
    ecc_set_pend(s, ram, true, ded);
}

static void ecc_cnt_add(uint8_t *c, uint32_t n)
{
    *c = MIN(*c + n, 3);
}

static void ecc_cnt_sub(uint8_t *c, uint32_t n)
{
    *c = *c > n ? *c - n : 0;
}

/*
 * The RAM's accesses go through the wrapper model while an injection is
 * armed, while ECC generation is off (rows written then get no ECC) and
 * while rows hold data without their ECC (a read with ECC_CHECK reports),
 * and while ENABLE_RMW is 0 (partial-word writes get no full-row ECC).
 * An inject-only wrapper generates no ECC whatever ECC_ENABLE says
 * (TRM 12.10.6.2.7.1.3).
 */
static void ecc_trap_update(TIK3SafetyState *s, uint32_t ram)
{
    if (s->ecc_trap[ram]) {
        uint32_t ctrl = s->wrap[ram][EW(ECC_WRAP_CTRL)];
        bool on = (ctrl & (ECC_CTRL_FORCE_SEC | ECC_CTRL_FORCE_DED)) ||
                  (!ecc_ep(s, ram)->inject_only &&
                   (!(ctrl & ECC_CTRL_ECC_ENABLE) ||
                    !(ctrl & ECC_CTRL_RMW) || s->ecc_stale_rows[ram]));

        if (memory_region_is_mapped(s->ecc_trap[ram]) &&
            s->ecc_trap[ram]->enabled != on) {
            memory_region_set_enabled(s->ecc_trap[ram], on);
        }
    }
}

/* ECC wrapper @ram detects an error on @row: counted and captured */
/* @bit: the corrected bit for ERR_STAT1, or -1 for ERR_CTRL2's (forced) */
static void ecc_wrap_log(TIK3SafetyState *s, uint32_t ram, uint32_t row,
                         int bit, bool ded)
{
    uint32_t *w = s->wrap[ram];

    if (ded) {
        ecc_cnt_add(&s->ecc_cnt[ram][W_DED], 1);
    } else {
        ecc_cnt_add(&s->ecc_cnt[ram][W_SEC], 1);
        w[EW(ECC_WRAP_ERR_STAT1)] = (w[EW(ECC_WRAP_ERR_STAT1)] & 0xffff) |
                                    (bit >= 0 ? (uint32_t)bit :
                                     w[EW(0x1c)] & 0xffff)
                                    << 16;
    }
    w[EW(0x24)] = row;
}

/*
 * A forced error of ECC wrapper @ram seen on an access of @row (TRM
 * 12.10.6.3.2-6): logged when the wrapper checks (ECC_CHECK) and is not
 * inject only; ERROR_ONCE clears the force bit and FORCE_N_ROW ("In
 * either case force_n_row will be cleared as well", TRM 12.10.6.2.7.4.3
 * field table; 12.10.6.3.2 names the force bits only).
 */
static void ecc_wrap_error_bit(TIK3SafetyState *s, uint32_t ram, uint32_t row,
                               int bit, bool log)
{
    uint32_t *w = s->wrap[ram];
    uint32_t ctrl = w[EW(ECC_WRAP_CTRL)];
    bool ded = ctrl & ECC_CTRL_FORCE_DED;
    bool logged = log && (ctrl & ECC_CTRL_ECC_CHECK) &&
                  !ecc_ep(s, ram)->inject_only;

    if (logged) {
        ecc_wrap_log(s, ram, row, bit, ded);
    }
    if (ctrl & ECC_CTRL_ONCE) {
        w[EW(ECC_WRAP_CTRL)] &= ~((ded ? ECC_CTRL_FORCE_DED :
                                         ECC_CTRL_FORCE_SEC) |
                                  ECC_CTRL_N_ROW);
    }
    if (!log) {
        return;
    }
    ecc_refresh(s, ram);
    ecc_update(s, !ded, ded);
    /*
     * logged: the wrapper's side band error signals to the RAM's user.
     * Inject only (TRM 12.10.6.2.6, 12.10.6.2.7.1.3, 12.10.6.2.7.4.3 step
     * 5): the wrapper neither checks nor logs; the IP's own ECC logic sees
     * the injected error and handles it in the IP's way (its error_fn,
     * which may raise an ESM event of the IP's, not the aggregator's).
     */
    if ((logged || ecc_ep(s, ram)->inject_only) && s->error_fn) {
        s->error_fn(s->error_opaque, ram, row, ded);
    }
}

static void ecc_wrap_error(TIK3SafetyState *s, uint32_t ram, uint32_t row)
{
    ecc_wrap_error_bit(s, ram, row, -1, true);
}

void ti_k3_ecc_aggr_wrap_error(TIK3SafetyState *s, unsigned ram, uint32_t row,
                               int bit, bool log)
{
    if (ram < s->num_rams && ram < TI_K3_ECC_MAX_RAMS) {
        ecc_wrap_error_bit(s, ram, row, bit, log);
    }
}

uint32_t ti_k3_ecc_aggr_wrap_reg(TIK3SafetyState *s, unsigned ram,
                                 unsigned off)
{
    if (ram >= s->num_rams || ram >= TI_K3_ECC_MAX_RAMS ||
        off < ECC_WRAP || EW(off) >= TI_K3_ECC_WRAP_WORDS) {
        return 0;
    }
    return s->wrap[ram][EW(off)];
}

static uint32_t ecc_row_bytes(TIK3SafetyState *s, uint32_t ram)
{
    uint32_t w = ecc_ep(s, ram)->row_width;

    return w ? MAX(DIV_ROUND_UP(w, 8), 1) : 8;
}

/* RAM @ram is read by its IP's model (ti_k3_ecc_aggr_set_ram_user()) */
static bool ecc_ram_user(TIK3SafetyState *s, uint32_t ram)
{
    return ram < TI_K3_ECC_MAX_RAMS &&
           (s->ecc_ram_user[ram / 32] & (1u << (ram % 32)));
}

/* an injection armed for @row of wrapper @ram (FORCE_N_ROW: any row) */
static bool ecc_forced(TIK3SafetyState *s, uint32_t ram, uint32_t row)
{
    uint32_t *w = s->wrap[ram];
    uint32_t ctrl = w[EW(ECC_WRAP_CTRL)];

    return (ctrl & (ECC_CTRL_FORCE_SEC | ECC_CTRL_FORCE_DED)) &&
           ((ctrl & ECC_CTRL_N_ROW) || row == w[EW(ECC_WRAP_ERR_CTRL1)]);
}

/*
 * A RAM whose read enable is tied on (TIK3EccRowFn; the ADC FIFO RAMs,
 * TRM 12.1.1.3.4.1: "read is continuously in progress") reads its read row
 * all the time: a forced error is seen when that row is ECC_ROW, or on
 * any row with FORCE_N_ROW; with ERROR_ONCE "the ECC error occurs
 * immediately after setting" the force bit. @at_write: ECC_CTRL was just
 * written, else the read row has just changed. False: the RAM has no
 * reader.
 * HW-VERIFY(adc): with FORCE_SEC / FORCE_DED, ERROR_ONCE and FORCE_N_ROW clear, an ADC FIFO RAM error is logged when the FIFO's read pointer is at ECC_ROW (at the ECC_CTRL write if it already is, else when FIFO reads bring it there), once per arrival, with ERR_STAT2 the row; ECC RAM 0 is FIFO0 and RAM 1 FIFO1, a row one 16-bit FIFO word; TI: TRM 12.1.1.3.4.1 says REN is tied to 1 so "read is continuously in progress", ECC_ROW must point to the required row, ERROR_ONCE gives the error at once; which address the RAM reads, how often a held force repeats, and which RAM is which FIFO it does not say; check: MCU_ADC0, ECC_VECTOR (0x40707008) 0, ECC_ERR_CTRL1 (0x40707018) 2, ECC_CTRL (0x40707014) 18Fh with the FIFO empty: SEC_STATUS (0x40707040) bit 0 stays 0; convert three words to FIFO0 and read two from 0x40200100: bit 0 rises at the second read
 */
static bool ecc_wrap_row_read(TIK3SafetyState *s, uint32_t ram, bool at_write)
{
    uint32_t *w = s->wrap[ram];
    uint32_t ctrl = w[EW(ECC_WRAP_CTRL)];
    uint32_t row;

    if (ecc_ep(s, ram)->edc || !s->row_fn ||
        !s->row_fn(s->row_opaque, ram, &row)) {
        return false;
    }
    if ((ctrl & (ECC_CTRL_FORCE_SEC | ECC_CTRL_FORCE_DED)) &&
        ((ctrl & ECC_CTRL_N_ROW) || (at_write && (ctrl & ECC_CTRL_ONCE)) ||
         row == w[EW(ECC_WRAP_ERR_CTRL1)])) {
        ecc_wrap_error(s, ram, row);
    }
    return true;
}

void ti_k3_ecc_aggr_set_row_fn(TIK3SafetyState *s, TIK3EccRowFn *fn,
                               void *opaque)
{
    s->row_fn = fn;
    s->row_opaque = opaque;
}

void ti_k3_ecc_aggr_row_changed(TIK3SafetyState *s, unsigned ram)
{
    if (ram < s->num_rams) {
        ecc_wrap_row_read(s, ram, false);
    }
}

typedef struct TIK3EccTrap {
    TIK3SafetyState *s;
    uint32_t ram;
} TIK3EccTrap;

static uint64_t ecc_trap_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3EccTrap *t = opaque;
    TIK3SafetyState *s = t->s;
    uint32_t *w = s->wrap[t->ram];
    uint32_t ctrl = w[EW(ECC_WRAP_CTRL)];
    uint32_t rb = ecc_row_bytes(s, t->ram);
    uint64_t v = ldn_le_p((uint8_t *)memory_region_get_ram_ptr(
                              s->ecc_ram[t->ram]) + addr, size);
    uint32_t row = addr / rb;

    if (ecc_forced(s, t->ram, row)) {
        bool ded = ctrl & ECC_CTRL_FORCE_DED;

        /*
         * a single-bit error is corrected unless the check is off; an
         * inject-only wrapper's IP corrects it itself (12.10.6.2.7.1.3)
         */
        if (ded || (!(ctrl & ECC_CTRL_ECC_CHECK) &&
                    !ecc_ep(s, t->ram)->inject_only)) {
            for (int i = 0; i < (ded ? 2 : 1); i++) {
                int64_t bit = ((w[EW(0x1c)] >> (16 * i)) & 0xffff) -
                              (int64_t)(addr % rb) * 8;

                if (bit >= 0 && bit < size * 8) {
                    v ^= 1ull << bit;
                }
            }
        }
        ecc_wrap_error(s, t->ram, row);
        ecc_trap_update(s, t->ram);
    } else if ((ctrl & ECC_CTRL_ECC_CHECK) && (ctrl & ECC_CTRL_RMW) &&
               s->ecc_stale[t->ram]) {
        /*
         * TRM 12.10.6.2.7.4.3 field table, 12.10.6.3.2 ENABLE_RMW note:
         * with read-modify-write disabled "ECC detection and correction
         * will no longer work": a row without the ECC of its data is
         * reported only once ENABLE_RMW is 1 again.
         * HW-VERIFY(eccaggr): while ENABLE_RMW is 0 a read of a row holding data without its ECC reports nothing, and a 8-, 16- or 32-bit write (narrower than the row) with ECC_ENABLE 1 leaves the row without the ECC of its data (whether or not the data changed), a full-row write giving it its ECC; once ENABLE_RMW is 1 again such a row reads as with ECC_ENABLE 0 (DED, ECC_ERR_STAT2 the row) until it is written; injected errors (FORCE_SEC/FORCE_DED) are taken whatever ENABLE_RMW; TI: TRM 12.10.6.2.7.4.3 field table and the 12.10.6.3.2 note say only that detection and correction no longer work and that the RAM must be rewritten after re-enabling, silent on which accesses break the codes and what a read then reports (on hardware the syndrome decides); check: on the MCU MSRAM (aggregator 0x4070B000, endpoint 0, 64-bit rows), ECC_VECTOR (0x08) = 0, ECC_CTRL (0x14) = 183h, 32-bit write 0x41C00100 = 22222222h, read it (DED_STATUS_REG0 0x140 bit 0 stays 0), ECC_CTRL = 187h, DED_ENABLE_SET_REG0 (0x180) = 1, read 0x41C00100: bit 0 of 0x140 set expected by the model
         */
        uint32_t last = (addr + size - 1) / rb;

        /*
         * TRM 12.10.6.3.2 ECC_ENABLE "Enable ECC generation": a row written
         * while it was 0 holds its data without the ECC of that data, and
         * a read with the check on finds the mismatch.
         * HW-VERIFY(eccaggr): a read, with ECC_CHECK 1, of a row whose data was changed while ECC_ENABLE was 0 is reported as an uncorrected (DED) error of that row (ECC_DED count, ECC_ERR_STAT2 the row, DED status and level), the data returned as stored, and it keeps reporting on every such read until the row is written with ECC_ENABLE 1; a write that leaves the data as it was keeps the row good; TI: TRM 12.10.6.3.2 gives ECC_ENABLE as "Enable ECC generation" only and 12.10.6.2.7.4.3 says the RAM must be rewritten to correct the ECC codes after ENABLE_RMW was off, silent on what a stale row reads as (on hardware the syndrome of the data decides: SEC, DED or none); check: on the MCU MSRAM (aggregator 0x4070B000, endpoint 0, 64-bit rows), write 0x41C00100 = 11111111h, ECC_VECTOR (0x08) = 0, ECC_CTRL (0x14) = 186h, write 0x41C00100 = 22222222h, ECC_CTRL = 187h, DED_ENABLE_SET_REG0 (0x180) = 1, read 0x41C00100 and DED_STATUS_REG0 (0x140): 22222222h and bit 0 set expected by the model
         */
        for (uint32_t r = row; r <= last; r++) {
            if (test_bit(r, s->ecc_stale[t->ram])) {
                ecc_wrap_log(s, t->ram, r, -1, true);
                ecc_refresh(s, t->ram);
                ecc_update(s, false, true);
                if (s->error_fn) {
                    s->error_fn(s->error_opaque, t->ram, r, true);
                }
                break;
            }
        }
    }
    return v;
}

static void ecc_trap_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    TIK3EccTrap *t = opaque;
    TIK3SafetyState *s = t->s;
    MemoryRegion *mr = s->ecc_ram[t->ram];
    uint8_t *p = (uint8_t *)memory_region_get_ram_ptr(mr) + addr;
    uint32_t ctrl = s->wrap[t->ram][EW(ECC_WRAP_CTRL)];
    uint32_t rb = ecc_row_bytes(s, t->ram);
    uint32_t row = addr / rb, last = (addr + size - 1) / rb;

    /*
     * TRM 12.10.6.3.2 FORCE_SEC / FORCE_DED / FORCE_N_ROW: "For write
     * through mode this applies to writes as well as reads": the write is
     * an access of the row that takes the armed error (logged as on a
     * read, ERROR_ONCE clears the force bit).
     * HW-VERIFY(eccaggr): which ECC wrappers run in write-through mode is the "write-through" property of the aggregator (default off for every instance), and in that mode a write to the armed row (any row with FORCE_N_ROW) is reported like a read (SEC: ECC_SEC count and ECC_BIT1; DED: ECC_DED count; ECC_ERR_STAT2 the row; ERROR_ONCE clears the force bit) and stores the data as written; TI: TRM 12.10.6.3.2 and the 12.10.6.2.7.4.3 field table say only that the force bits apply to writes as well as reads in write-through mode, silent on which wrappers run that mode and on what the write stores; check: on the MCU MSRAM (aggregator 0x4070B000, endpoint 0), ECC_ERR_CTRL1 (0x18) = 20h, ECC_CTRL (0x14) = 1CFh (FORCE_SEC, ERROR_ONCE), SEC_ENABLE_SET_REG0 (0x80) = 1, write 0x41C00100 (row 20h) without reading it, then read SEC_STATUS_REG0 (0x40): bit 0 set means the wrapper is write-through, clear that it is not
     */
    if (s->ecc_write_through && ecc_forced(s, t->ram, row)) {
        ecc_wrap_error(s, t->ram, row);
    }
    if (s->ecc_stale[t->ram]) {
        bool io = ecc_ep(s, t->ram)->inject_only;
        bool gen = (ctrl & ECC_CTRL_ECC_ENABLE) || io;
        bool rmw = (ctrl & ECC_CTRL_RMW) || io;
        uint64_t old = ldn_le_p(p, size);

        for (uint32_t r = row; r <= last; r++) {
            bool was = test_bit(r, s->ecc_stale[t->ram]);
            /* the write covers the whole row: no read-modify-write needed */
            bool full = addr <= (hwaddr)r * rb &&
                        addr + size >= (hwaddr)(r + 1) * rb;

            /*
             * no ECC generated for new data: the row's old ECC stays;
             * no read-modify-write: a partial write's ECC is not the row's
             */
            if (gen && !rmw && !full) {
                if (!was) {
                    set_bit(r, s->ecc_stale[t->ram]);
                    s->ecc_stale_rows[t->ram]++;
                }
            } else if (!gen && !was &&
                       old != (val & MAKE_64BIT_MASK(0, size * 8))) {
                set_bit(r, s->ecc_stale[t->ram]);
                s->ecc_stale_rows[t->ram]++;
            } else if (gen && was) {
                clear_bit(r, s->ecc_stale[t->ram]);
                s->ecc_stale_rows[t->ram]--;
            }
        }
    }
    stn_le_p(p, size, val);
    memory_region_set_dirty(mr, addr, size);
    ecc_trap_update(s, t->ram);
}

static const MemoryRegionOps ecc_trap_ops = {
    .read = ecc_trap_read,
    .write = ecc_trap_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

void ti_k3_ecc_aggr_set_ram(TIK3SafetyState *s, unsigned ram,
                            MemoryRegion *mr)
{
    TIK3EccTrap *t = g_new0(TIK3EccTrap, 1);    /* lives as the device */
    g_autofree char *name = g_strdup_printf("ecc-inject-ram%u", ram);

    assert(ram < TI_K3_ECC_MAX_RAMS && !s->ecc_ram[ram]);
    t->s = s;
    t->ram = ram;
    s->ecc_ram[ram] = mr;
    s->ecc_stale[ram] = bitmap_new(DIV_ROUND_UP(memory_region_size(mr),
                                                ecc_row_bytes(s, ram)));
    s->ecc_stale_rows[ram] = 0;
    s->ecc_trap[ram] = g_new0(MemoryRegion, 1);
    memory_region_init_io(s->ecc_trap[ram], OBJECT(s), &ecc_trap_ops, t,
                          name, memory_region_size(mr));
    memory_region_add_subregion_overlap(mr, 0, s->ecc_trap[ram], 1);
    memory_region_set_enabled(s->ecc_trap[ram], false);
}

void ti_k3_ecc_aggr_set_ram_user(TIK3SafetyState *s, unsigned ram)
{
    assert(ram < TI_K3_ECC_MAX_RAMS && !s->ecc_ram[ram]);
    s->ecc_ram_user[ram / 32] |= 1u << (ram % 32);
}

/*
 * The IP's read of @row of a RAM it owns: as ecc_trap_read() for memory
 * the CPU reaches (TRM 12.10.6.2.7.4.3: the forced error is seen on the
 * next access of the armed row, any row with FORCE_N_ROW).
 */
uint64_t ti_k3_ecc_aggr_ram_read(TIK3SafetyState *s, unsigned ram,
                                 uint32_t row, uint64_t v)
{
    uint32_t *w;
    uint32_t ctrl;
    bool ded;

    if (ram >= s->num_rams || ram >= TI_K3_ECC_MAX_RAMS ||
        !ecc_ram_user(s, ram) || !ecc_forced(s, ram, row)) {
        return v;
    }
    w = s->wrap[ram];
    ctrl = w[EW(ECC_WRAP_CTRL)];
    ded = ctrl & ECC_CTRL_FORCE_DED;
    if (ded || (!(ctrl & ECC_CTRL_ECC_CHECK) &&
                !ecc_ep(s, ram)->inject_only)) {
        for (int i = 0; i < (ded ? 2 : 1); i++) {
            uint32_t bit = (w[EW(0x1c)] >> (16 * i)) & 0xffff;

            if (bit < 64) {
                v ^= 1ull << bit;
            }
        }
    }
    ecc_wrap_error(s, ram, row);
    return v;
}

bool ti_k3_ecc_aggr_has_endpoints(const char *name)
{
    for (unsigned i = 0; i < ARRAY_SIZE(ti_k3_ecc_ep_tables); i++) {
        if (!strcmp(name, ti_k3_ecc_ep_tables[i].name)) {
            return true;
        }
    }
    return false;
}

void ti_k3_ecc_aggr_set_inject(TIK3SafetyState *s, TIK3EccInjectFn *fn,
                               void *opaque)
{
    s->inject = fn;
    s->inject_opaque = opaque;
}

void ti_k3_ecc_aggr_set_error_fn(TIK3SafetyState *s, TIK3EccErrorFn *fn,
                                 void *opaque)
{
    s->error_fn = fn;
    s->error_opaque = opaque;
}

/* An injection of interconnect endpoint @ram (TRM 12.10.6.2.6) */
static void ecc_edc_inject(TIK3SafetyState *s, uint32_t ram)
{
    const TIK3EccEndpoint *e = ecc_ep(s, ram);
    uint32_t *w = s->wrap[ram];
    uint32_t ctrl = w[EW(ECC_WRAP_CTRL)];
    uint32_t grp = w[EW(ECC_WRAP_ERR_CTRL1)] & 0xffff;
    uint32_t bit = (w[EW(ECC_WRAP_ERR_CTRL1)] >> 16) & 0x1ff;
    bool se = ctrl & EDC_CTRL_FORCE_SE, de = ctrl & EDC_CTRL_FORCE_DE;
    uint16_t chk;
    bool cor, cap;

    /* both force bits, checkers off or no such checker: never completes */
    if (se == de || !(ctrl & ECC_CTRL_ECC_CHECK) || grp >= e->chk_num) {
        return;
    }
    chk = ti_k3_ecc_checkers[e->chk_first + grp];
    /*
     * parity and redundant checkers only detect: TRM 12.10.6.2.7.1
     * A FORCE_DE on a parity checker group flips two bits, which parity
     * does not see: TRM 12.10.6.2.7.3 (parity catches an odd number of
     * flipped bits, so two flipped bits raise no error).
     * The injection completes (FORCE_DE clears, FORCE_N_BIT steps on) with
     * no count, capture, status or output.
     * HW-VERIFY(safety): FORCE_DE on a redundant checker group is taken as an uncorrected injection (INJ_UNC_PEND counts one, the DED status and its ESM level follow) and leaves ERR_BIT as it was; TI: TRM 12.10.6.2.7.1 "Parity and Redundant checker types do not support double bit ECC error injection", 12.10.6.2.7.3 says only parity misses a 2-bit injection ("these protect odd number of injections" names both kinds), silent on what the redundant checker does; check: on redundant group 3 of MSMC0's aggregator endpoint 49 (j784s4-safety-test ecc-endpoints), serial writes ECC_CBASS_CTRL (0x14) = 2h, ECC_CBASS_ERR_CTRL1 (0x18) = 3h, ECC_CBASS_CTRL = 12h, then a serial read of ECC_CBASS_ERR_STAT1 (0x20): INJ_UNC_PEND (bits 7-6) 1 expected by the model, 0 means the redundant checker misses it as parity does
     */
    if (de && (chk >> 12) == 0) {
        ctrl &= ~EDC_CTRL_FORCE_DE;
        w[EW(ECC_WRAP_CTRL)] = ctrl;
        if (ctrl & EDC_CTRL_N_BIT) {
            if (++bit >= (chk & 0xfff)) {
                bit = 0;
                grp = (grp + 1) % e->chk_num;
            }
            w[EW(ECC_WRAP_ERR_CTRL1)] = bit << 16 | grp;
        }
        return;
    }
    cor = (chk >> 12) == 2 && se;
    /*
     * TRM 12.10.6.2.5: no further capture into ECC_CBASS_ERR_STAT1 until
     * all its fields are 0 (software read and wrote back the counts).
     * HW-VERIFY(eccaggr): while any pending count of ECC_CBASS_ERR_STAT1 is non-zero a new error still counts (2-bit, saturating) but ERR_GRP and ECC_CBASS_ERR_STAT2 ERR_BIT keep the first error's values; "all its fields" is read as the pending counts (ERR_GRP is the capture itself); TI: TRM 12.10.6.2.5 ("A further error capture into the ECC_CBASS_ERR_STAT1 register does not occur unless all its fields are 0x0"), silent on whether the counts still count and on ERR_BIT; check: on NAVSS0_VIRTSS_ECC_AGGR_0 (0x31002000) endpoint 0, inject FORCE_SE on group 1 bit 5 (ECC_CBASS_CTRL 0x14 = 2h, ERR_CTRL1 0x18 = 00050001h, CTRL = Ah), then on group 0 bit 0 (ERR_CTRL1 = 0, CTRL = Ah), serial-read 0x20 and 0x24: ERR_GRP 1, ERR_BIT 5 and INJ_COR_PEND 1, INJ_UNC_PEND 1 expected by the model
     */
    cap = !(s->ecc_cnt[ram][E_COR] | s->ecc_cnt[ram][E_UNC] |
            s->ecc_cnt[ram][E_INJ_COR] | s->ecc_cnt[ram][E_INJ_UNC]);
    ecc_cnt_add(&s->ecc_cnt[ram][cor ? E_INJ_COR : E_INJ_UNC], 1);
    if (cap) {
        w[EW(ECC_WRAP_ERR_STAT1)] = grp << 16;
    }
    /*
     * ECC_CBASS_ERR_STAT2 ERR_BIT (TRM 12.10.6.3.13): the bit that caused
     * the error, "always valid for EDC single bit corrected errors or
     * redundant errors", the parity segment for a parity error, "not
     * valid for EDC double bit errors".
     * HW-VERIFY(safety): an injected error captures ECC_CBASS_ERR_STAT2 ERR_BIT = ECC_BIT1 on an EDC or a redundant checker's FORCE_SE, 0 on a parity checker's FORCE_SE (one parity bit over the whole signal, 12.10.6.2.7.2.1, taken as one segment), and a FORCE_DE (any checker type) leaves ERR_BIT as it was; TI: TRM 12.10.6.3.13 gives the field's meaning only ("always valid for EDC single bit corrected errors or redundant errors", "parity segment number", "not valid for EDC double bit errors"), silent on the segment size and on what a double-bit error leaves; check: on an EDC checker group of an interconnect endpoint (appendix sheet 9), serial writes ECC_CBASS_CTRL (0x14) = 2h, ECC_CBASS_ERR_CTRL1 (0x18) = 00050000h | group, ECC_CBASS_CTRL = 0Ah, then a serial read of 0x24 (5 expected); repeat on a parity group (0 expected by the model) and with FORCE_DE (CTRL 12h; ERR_BIT unchanged expected by the model)
     */
    if (se && cap) {
        w[EW(0x24)] = (chk >> 12) ? bit : 0;
    }
    ctrl &= ~(EDC_CTRL_FORCE_SE | EDC_CTRL_FORCE_DE);
    w[EW(ECC_WRAP_CTRL)] = ctrl;
    if (ctrl & EDC_CTRL_N_BIT) {
        if (++bit >= (chk & 0xfff)) {
            bit = 0;
            grp = (grp + 1) % e->chk_num;
        }
        w[EW(ECC_WRAP_ERR_CTRL1)] = bit << 16 | grp;
    }
    ecc_refresh(s, ram);
    ecc_update(s, cor, !cor);
}

static uint32_t ecc_wrap_read(TIK3SafetyState *s, uint32_t ram, hwaddr a)
{
    const TIK3EccEndpoint *e = ecc_ep(s, ram);
    const uint32_t *w = s->wrap[ram];
    const uint8_t *c = s->ecc_cnt[ram];

    if (e->edc) {
        switch (a) {
        case ECC_WRAP_CTRL: case ECC_WRAP_ERR_CTRL1: case 0x1c:
            return w[EW(a)];
        case ECC_WRAP_ERR_STAT1:
            return (w[EW(a)] & 0xffff0000) | c[E_COR] | c[E_UNC] << 2 |
                   c[E_INJ_COR] << 4 | c[E_INJ_UNC] << 6 | c[E_COR] << 8 |
                   c[E_UNC] << 10 | c[E_INJ_COR] << 12 | c[E_INJ_UNC] << 14;
        case 0x24:  /* ECC_CBASS_ERR_STAT2: ERR_BIT; ERR_TYPE unsupported */
            return w[EW(a)] & 0xffff;
        default:    /* ECC_CBASS_REV: "X" in the TRM */
            return 0;
        }
    }
    switch (a) {
    case ECC_WRAP:
        return ECC_WRAP_REV_VAL;
    case ECC_WRAP_CTRL: case ECC_WRAP_ERR_CTRL1: case 0x1c:
        return w[EW(a)];
    case ECC_WRAP_ERR_STAT1:
        if (e->inject_only) {   /* SEC, DED, OTHER, BIT1 "always read as 0" */
            return (w[EW(a)] & 0x80) | c[W_PAR] << 5 | c[W_PAR] << 13;
        }
        return (w[EW(a)] & 0xffff0090) | c[W_SEC] | c[W_DED] << 2 |
               c[W_PAR] << 5 | c[W_SEC] << 8 | c[W_DED] << 10 | c[W_PAR] << 13;
    case 0x24:
        return e->inject_only ? 0 : w[EW(a)];
    case ECC_WRAP_ERR_STAT3:
        return w[EW(a)] & 0x2;
    default:
        return 0;
    }
}

static void ecc_wrap_write(TIK3SafetyState *s, uint32_t ram, hwaddr a,
                           uint32_t v)
{
    const TIK3EccEndpoint *e = ecc_ep(s, ram);
    uint32_t *w = s->wrap[ram];
    uint8_t *c = s->ecc_cnt[ram];

    if (e->edc) {
        switch (a) {
        case ECC_WRAP_CTRL:
            /*
             * ECC_PATTERN (11:8, TRM 12.10.6.3.9; 12.10.6.2.6 "what data
             * pattern to be used for injection") is kept and read back.
             * HW-VERIFY(eccaggr): ECC_CBASS_CTRL ECC_PATTERN changes nothing software can see: an injection gives the same counts, ERR_GRP, ERR_BIT and outputs for every pattern (0h-3h and the values TI does not list, 4h-Fh, kept as written); TI: TRM 12.10.6.3.9 lists 0h = 0s, 1h = Fs, 2h = As, 3h = 5s as the injection's data pattern and 12.10.6.2.6 says the injection logic uses it, silent on any status that depends on it (a flipped bit of any pattern is an error to every checker type of 12.10.6.2.7.2); check: on dom0_ecc_aggr20 (0x02AE0000) endpoint 14 group 1 (EDC), inject FORCE_SE with ECC_CBASS_CTRL = 00Ah, 10Ah, 20Ah and 30Ah in turn (ERR_CTRL1 0x18 = 00050001h, clearing ECC_CBASS_ERR_STAT1 0x20 with 3300h between), serial-read 0x20 and 0x24 each time: the same INJ_COR_PEND 1 and ERR_BIT 5 expected by the model
             */
            w[EW(a)] = v & 0xf3a;
            ecc_edc_inject(s, ram);
            return;
        case ECC_WRAP_ERR_CTRL1:
            w[EW(a)] = v & 0x01ffffff;
            return;
        case 0x1c:
            w[EW(a)] = v & 0x1ff;
            return;
        case ECC_WRAP_ERR_STAT1:    /* R/WI counts, R/WD clears */
            for (int i = 0; i < 4; i++) {
                ecc_cnt_add(&c[i], (v >> (2 * i)) & 3);
                ecc_cnt_sub(&c[i], (v >> (8 + 2 * i)) & 3);
            }
            ecc_sw_clear(s, ram, v & 0x3300, v & 0xcc00);
            ecc_refresh(s, ram);
            ecc_update(s, v & 0x33, v & 0xcc);
            return;
        }
        return;
    }
    switch (a) {
    case ECC_WRAP_CTRL:
        /*
         * Inject only (TRM 12.10.6.2.7.4.3 field table): ecc_check and
         * enable_rmw "Reset to 0 ... and not writable"; ecc_enable
         * "Reset to 1 ..., but any write to this register byte clears
         * this bit to 0" (the aggregator takes 32/64-bit writes only,
         * so every write reaches byte 0).
         * HW-VERIFY(safety): on an inject-only ECC wrapper a write to ECC_CTRL clears ECC_ENABLE whatever bit 0 of the value written, ECC_CHECK and ENABLE_RMW stay 0; TI: TRM 12.10.6.2.7.4.3 field table ("any write to this register byte clears this bit to 0", taken literally: a write of 1 clears it too), which the model follows where 12.10.6.3.2 (ECC_CTRL Register) gives ECC_CHECK, ENABLE_RMW and ECC_ENABLE as R/W (its notes: ECC_CHECK and ENABLE_RMW reset 0h in inject only mode), a conflict; check: on an inject-only endpoint (appendix sheet 9, e.g. CSI_RX_IF0 aggregator 0x02A30000 endpoint 2), ECC_VECTOR (0x08) = 2, write 0x14 = 1C7h, then a serial read of 0x14 (VECTOR = 00148002h, wait for bit 24): 1C0h expected by the model
         */
        w[EW(a)] = v & (e->inject_only ? 0x1f8 : 0x1ff);
        if (s->inject) {
            /* ECC_CTRL of the selected RAM: hand an injection to its owner */
            s->inject(s->inject_opaque, ram, v, w[EW(ECC_WRAP_ERR_CTRL1)]);
        } else if (s->ecc_ram[ram]) {
            ecc_trap_update(s, ram);    /* the next access of the RAM */
        } else if (ecc_wrap_row_read(s, ram, true)) {
            /* a RAM read all the time: checked against the row it reads */
        } else if (ecc_ram_user(s, ram)) {
            /* the IP's next read of the row: ti_k3_ecc_aggr_ram_read() */
        } else if (v & (ECC_CTRL_FORCE_SEC | ECC_CTRL_FORCE_DED)) {
            /* a RAM the model has no accesses of: the error at once */
            ecc_wrap_error(s, ram, w[EW(ECC_WRAP_ERR_CTRL1)]);
        }
        return;
    case ECC_WRAP_ERR_CTRL1: case 0x1c:
        w[EW(a)] = v;
        return;
    case ECC_WRAP_ERR_STAT1:
        /*
         * Inject only: ECC_SEC, ECC_DED, ECC_OTHER and their clear fields
         * "Not used in inject only mode. Always read as 0h" (TRM 12.10.6.3.5),
         * and such endpoints "notify errors through IP-specific mechanisms",
         * not the aggregator (12.10.6.2.7.1): their writes count nothing and
         * set no status. PARITY_ERR and CTR_REG_ERR carry no such note.
         * HW-VERIFY(safety): a write of ECC_SEC / ECC_DED / ECC_OTHER (or their CLR fields) to an inject-only wrapper's ECC_ERR_STAT1 is dropped and sets no SEC/DED bit of the aggregator, while PARITY_ERR and CTR_REG_ERR act as on a full wrapper (PARITY_ERR sets the DED status), and a CLR_ECC_SEC / CLR_ECC_DED write still drops an aggregator status bit that software set by W1TS (the W1TS mark's clearing path); TI: TRM 12.10.6.3.5 "Not used in inject only mode. Always read as 0h" on ECC_SEC/ECC_DED/ECC_OTHER/CLR_ECC_SEC/CLR_ECC_DED/ECC_BIT1 only, 12.10.6.2.7.1 "Inject-Only endpoints notify errors through IP-specific mechanisms" (and the ESM serves "endpoints which are not Inject-Only", read as the ECC_SEC/DED paths only: PARITY_ERR keeps its DED status and ESM level), silent on what such a write does to the aggregator status; check: on an inject-only endpoint (e.g. CSI_RX_IF0 aggregator 0x02A30000 endpoint 2), SEC/DED_ENABLE_SET_REG0 (0x80/0x180) = 4h, ECC_VECTOR (0x08) = 2, write 0x20 = 5h, read SEC_STATUS_REG0 (0x40) and DED_STATUS_REG0 (0x140): bit 2 clear in both expected by the model; then write 0x20 = 20h: DED bit 2 set expected by the model; then SEC_STATUS_REG0 = 4h (W1TS), ECC_VECTOR = 2, write 0x20 = 100h: SEC bit 2 clear expected by the model
         */
        /* a status bit software set (W1TS) still goes with the CLR field */
        ecc_sw_clear(s, ram, v & 0x300, v & 0x6c00);
        if (e->inject_only) {
            v &= ~0x1f1fu;
        }
        ecc_cnt_add(&c[W_SEC], v & 3);
        ecc_cnt_add(&c[W_DED], (v >> 2) & 3);
        ecc_cnt_add(&c[W_PAR], (v >> 5) & 3);
        w[EW(a)] |= v & 0x90;               /* ECC_OTHER, CTR_REG_ERR */
        ecc_cnt_sub(&c[W_SEC], (v >> 8) & 3);
        ecc_cnt_sub(&c[W_DED], (v >> 10) & 3);
        ecc_cnt_sub(&c[W_PAR], (v >> 13) & 3);
        if (v & 0x1000) {
            w[EW(a)] &= ~0x10u;
        }
        if (v & 0x8000) {
            w[EW(a)] &= ~0x80u;
        }
        ecc_refresh(s, ram);
        ecc_update(s, v & 3, v & 0x7c);
        return;
    case ECC_WRAP_ERR_STAT3:
        w[EW(a)] |= v & 0x2;
        if (v & 0x200) {
            w[EW(a)] &= ~0x2u;
        }
        ecc_refresh(s, ram);
        ecc_update(s, false, v & 0x2);
        return;
    }
}

/* status/enable word of an ECC register offset, or -1 */
static int ecc_word(TIK3SafetyState *s, hwaddr a, hwaddr base)
{
    if (a >= base && a < base + 4 * s->nwords) {
        return (a - base) / 4;
    }
    return -1;
}

static bool ecc_read(TIK3SafetyState *s, hwaddr a, uint64_t *v)
{
    if (a >= ECC_WRAP && a < ECC_WRAP_END) {
        /*
         * The serial read's data (TRM 12.10.6.2.3): the register that the
         * last RD_SVBUS read fetched, at its offset.
         * HW-VERIFY(safety): the window reads 0 at an offset no serial
         * read has fetched (and all of it after reset or a VECTOR write
         * without RD_SVBUS); TI: 12.10.6.2.3 gives the read sequence
         * (VECTOR with RD_SVBUS and RD_SVBUS_ADDRESS, wait for
         * RD_SVBUS_DONE, read the offset), sheet 104 RESERVED_SVBUS reset
         * 0, a read without the sequence not said; check: MCU_MSRAM_1MB0
         * aggregator 0x4070B000: read 0x14 after reset (0 or 187h), then
         * VECTOR (0x08) = 00148000h and read 0x14 (187h) and 0x10
         */
        *v = (s->regs[R(ECC_VECTOR)] & ECC_VECTOR_DONE) &&
             a == ((s->regs[R(ECC_VECTOR)] >> 16) & 0xfc) ? s->svbus_data : 0;
        return true;
    }
    for (int d = 0; d < 2; d++) {
        hwaddr o = d ? ECC_DED : 0;
        int i;

        if ((i = ecc_word(s, a, o + ECC_SEC_STATUS)) >= 0) {
            *v = s->regs[R(o + ECC_SEC_STATUS) + i];
            return true;
        }
        if ((i = ecc_word(s, a, o + ECC_SEC_EN_SET)) >= 0 ||
            (i = ecc_word(s, a, o + ECC_SEC_EN_CLR)) >= 0) {
            *v = s->regs[R(o + ECC_SEC_EN_SET) + i];
            return true;
        }
        if (a == o + ECC_SEC_EOI) {
            *v = 0;
            return true;
        }
    }
    switch (a) {
    case ECC_REV: *v = s->rev; return true;
    case ECC_VECTOR: *v = s->regs[R(a)]; return true;
    case ECC_STAT: *v = s->num_rams & 0x7ff; return true;
    case ECC_AGGR_EN_SET: case ECC_AGGR_EN_CLR:
        *v = s->regs[R(ECC_AGGR_EN_SET)];
        return true;
    case ECC_AGGR_ST_SET: case ECC_AGGR_ST_CLR:
        *v = s->regs[R(ECC_AGGR_ST_SET)];
        return true;
    }
    return false;
}

static bool ecc_write(TIK3SafetyState *s, hwaddr a, uint32_t v)
{
    if (a == ECC_VECTOR) {
        v &= ECC_VECTOR_MASK;
        s->regs[R(a)] = v;
        if (v & ECC_VECTOR_RD_SVBUS) {
            hwaddr ra = (v >> 16) & 0xfc;

            /* the serial read completes at once */
            s->regs[R(a)] |= ECC_VECTOR_DONE;
            s->svbus_data = ra >= ECC_WRAP && ra < ECC_WRAP_END &&
                            ecc_wrap_reg(s, ra) ?
                            ecc_wrap_read(s, v & 0x7ff, ra) : 0;
        }
        return true;
    }
    if (a >= ECC_WRAP && a < ECC_WRAP_END) {
        if (ecc_wrap_reg(s, a)) {
            ecc_wrap_write(s, s->regs[R(ECC_VECTOR)] & 0x7ff, a, v);
        }
        return true;
    }
    for (int d = 0; d < 2; d++) {
        hwaddr o = d ? ECC_DED : 0;
        const uint32_t *valid = d ? s->ded_valid : s->sec_valid;
        int i;

        if ((i = ecc_word(s, a, o + ECC_SEC_STATUS)) >= 0) {
            /*
             * W1TS: the aggregator's pending bit, set by software; the
             * endpoint's ECC_ERR_STAT1 is not written (its counts stay).
             * HW-VERIFY(safety): a W1TS of ECC_SEC_STATUS_REGn / ECC_DED_STATUS_REGn sets only the aggregator's pending bit (and its level/pulse to the ESM when enabled) and does not reach the endpoint: its ECC_ERR_STAT1 counts stay as they are; the bit is dropped when software writes a CLR field of the endpoint's ECC_ERR_STAT1 (the TRM's clearing path); TI: silent (workbook ecc_aggr SEC/DED_STATUS_REGn "Interrupt Pending Status" R/W1TS; TRM SPRUJ52E 12.10.6.2.5 has software read the status, then ECC_ERR_STAT1 serially, then clear ECC_ERR_STAT1; no sentence on a status write reaching the endpoint); check: MCU_MCAN0 aggregator 0x40700000: write 0x40700040 = 0x1 and 0x40700140 = 0x2, ECC_VECTOR 0x40700008 = 0x00208000, poll bit 24, read 0x40700020: 0x0 means the model is right (0x101 means the write reaches the endpoint); then write ECC_VECTOR = 0 and 0x40700020 = 0x100 and read 0x40700040 bit 0 (0 expected by the model)
             */
            s->ecc_sw_pend[d][i] |= v & valid[i];
            s->regs[R(o + ECC_SEC_STATUS) + i] |= v & valid[i];
            ecc_update(s, !d, d);
            return true;
        }
        if ((i = ecc_word(s, a, o + ECC_SEC_EN_SET)) >= 0) {
            s->regs[R(o + ECC_SEC_EN_SET) + i] |= v & valid[i];
            ecc_update(s, false, false);
            return true;
        }
        if ((i = ecc_word(s, a, o + ECC_SEC_EN_CLR)) >= 0) {
            s->regs[R(o + ECC_SEC_EN_SET) + i] &= ~v;
            ecc_update(s, false, false);
            return true;
        }
        if (a == o + ECC_SEC_EOI) {
            ecc_update(s, !d && (v & 1), d && (v & 1));    /* re-pulse */
            return true;
        }
    }
    switch (a) {
    case ECC_REV: case ECC_STAT:
        return true;
    case ECC_AGGR_EN_SET:
        s->regs[R(ECC_AGGR_EN_SET)] |= v & 3;
        ecc_update(s, false, false);
        return true;
    case ECC_AGGR_EN_CLR:
        s->regs[R(ECC_AGGR_EN_SET)] &= ~v;
        ecc_update(s, false, false);
        return true;
    case ECC_AGGR_ST_SET: case ECC_AGGR_ST_CLR:
        for (int sh = 0; sh < 4; sh += 2) {
            uint32_t f = (s->regs[R(ECC_AGGR_ST_SET)] >> sh) & 3;

            if ((v >> sh) & 3) {
                f = a == ECC_AGGR_ST_SET ? MIN(f + 1, 3) : (f ? f - 1 : 0);
            }
            s->regs[R(ECC_AGGR_ST_SET)] =
                (s->regs[R(ECC_AGGR_ST_SET)] & ~(3u << sh)) | f << sh;
        }
        /* a new error counted is a new uncorrected event (pulse) */
        ecc_update(s, false, a == ECC_AGGR_ST_SET && (v & 0xf));
        return true;
    }
    return false;
}

/* ---- DCC ---- */

static bool dcc_field_on(uint32_t v, unsigned shift)
{
    return ((v >> shift) & 0xf) != DCC_ENA_OFF;
}

static void dcc_irq(TIK3SafetyState *s)
{
    uint32_t st = s->regs[R(DCC_STATUS)], g = s->regs[R(DCC_GCTRL)];

    qemu_set_irq(s->irq[0], (st & DCC_STATUS_DONE) && dcc_field_on(g, 12));
    qemu_set_irq(s->irq[1], (st & DCC_STATUS_ERR) && dcc_field_on(g, 4));
}

void ti_k3_dcc_set_clk(TIK3SafetyState *s, TIK3DccClkFn *fn, void *opaque)
{
    s->dcc_clk = fn;
    s->dcc_clk_opaque = opaque;
}

void ti_k3_dcc_set_clk_dev(TIK3SafetyState *s, TIK3DccDevFn *fn)
{
    s->dcc_dev = fn;
}

/* The selected source of clock input @in (sheet 77 DCCCLKSRC0/1) */
static unsigned dcc_clk_src(TIK3SafetyState *s, unsigned in)
{
    uint32_t r = s->regs[R(in ? DCC_CLKSRC1 : DCC_CLKSRC0)];
    unsigned src = 0;

    /*
     * HW-VERIFY(safety): with KEY not 1010b counter 0 and counter 1 take
     * their source 0; TI: sheet 77 DCCCLKSRC0 KEY "the external oscillator
     * (XTAL) is selected", DCCCLKSRC1 KEY "the secondary oscillator (clock
     * source 1) is selected", no source number for this SoC; check: MCU_DCC0
     * 0x40100000, CLKSRC1 (0x24) = 0 and = A000h, same seeds, single shot:
     * the same DONE/ERR result both times
     */
    if (((r >> 12) & 0xf) == 0xa) {
        src = in ? MIN(r & 0x1f, 9) : MIN(r & 0xf, 3);
    }
    return src;
}

static uint64_t dcc_clk_hz(TIK3SafetyState *s, unsigned in)
{
    return s->dcc_clk ? s->dcc_clk(s->dcc_clk_opaque, in,
                                   dcc_clk_src(s, in)) : 0;
}

/*
 * Clock input @in's edges in the @e ns after the load: its rate at the
 * load x @e, plus, with @live (a count read while the window runs), the
 * source's modulation over that time (a spread-spectrum PLL's triangle,
 * TRM 5.4.8.4.2; ti_k3_pll_ss_dev_cycles()).
 */
/* HW-VERIFY(safety): the window's end (COUNT1 or COUNT0 + VALID0 reaching 0) is taken at the mean rate's time, without the few cycles a spread-spectrum source's triangle moves it; TI: 12.10.1.2 counts edges, so the real end moves with the modulation; check: MCU_DCC0 single shot on a spread MCU PLL output, COUNT1 seed at the edge of VALID0: DONE or ERR changing with the start phase means the end moves */
static uint64_t dcc_edges(TIK3SafetyState *s, unsigned in, int64_t e,
                          bool live)
{
    uint64_t n = muldiv64(e, s->dcc_hz[in], NANOSECONDS_PER_SECOND);
    double dev;

    if (!live || !s->dcc_dev || !s->dcc_hz[in] || e <= 0) {
        return n;
    }
    dev = s->dcc_dev(s->dcc_clk_opaque, in, dcc_clk_src(s, in), s->dcc_t0,
                     s->dcc_t0 + e);
    dev = n + dev + 0.5;
    return dev > 0 ? (uint64_t)dev : 0;
}

static int64_t dcc_ns(uint64_t count, uint64_t hz)
{
    uint64_t ns;

    if (!hz) {
        return INT64_MAX;       /* the clock is not present */
    }
    ns = muldiv64_round_up(count, NANOSECONDS_PER_SECOND, hz);
    return MIN(ns, (uint64_t)INT64_MAX / 4);
}

/* COUNT0, VALID0, COUNT1 @e ns after the load (@live: dcc_edges()) */
static void dcc_counts_at(TIK3SafetyState *s, int64_t e, uint32_t c[3],
                          bool live)
{
    uint64_t n0 = dcc_edges(s, 0, e, live);
    uint64_t n1 = dcc_edges(s, 1, e, live);
    uint64_t over = n0 > s->dcc_seed[0] ? n0 - s->dcc_seed[0] : 0;

    c[0] = n0 < s->dcc_seed[0] ? s->dcc_seed[0] - n0 : 0;
    c[1] = over < s->dcc_seed[1] ? s->dcc_seed[1] - over : 0;
    c[2] = n1 < s->dcc_seed[2] ? s->dcc_seed[2] - n1 : 0;
}

static void dcc_counts(TIK3SafetyState *s, int64_t e, uint32_t c[3])
{
    dcc_counts_at(s, e, c, false);
}

static void dcc_load(TIK3SafetyState *s, int64_t t)
{
    s->dcc_seed[0] = s->regs[R(DCC_CNTSEED0)];
    s->dcc_seed[1] = s->regs[R(DCC_VALIDSEED0)];
    s->dcc_seed[2] = s->regs[R(DCC_CNTSEED1)];
    s->dcc_hz[0] = dcc_clk_hz(s, 0);
    s->dcc_hz[1] = dcc_clk_hz(s, 1);
    s->dcc_t0 = t;
    s->dcc_run = true;
}

/*
 * The running window's end (TRM 12.10.1.2.1): @end ns after the load,
 * @err an error, @t1 when counter 1 reaches 0. False: it never ends.
 */
static bool dcc_window(TIK3SafetyState *s, int64_t *end, bool *err,
                       int64_t *t1)
{
    uint32_t shot = (s->regs[R(DCC_GCTRL)] >> 8) & 0xf;
    int64_t t0 = dcc_ns(s->dcc_seed[0], s->dcc_hz[0]);
    int64_t tv = dcc_ns((uint64_t)s->dcc_seed[0] + s->dcc_seed[1],
                        s->dcc_hz[0]);

    *t1 = dcc_ns(s->dcc_seed[2], s->dcc_hz[1]);
    if (*t1 == INT64_MAX && tv == INT64_MAX) {
        return false;           /* neither clock is present */
    }
    if (*t1 < t0) {             /* Clock1 expires before COUNT0 reaches 0 */
        *err = true;
        *end = *t1;
    } else if (*t1 <= tv) {     /* inside the VALID0 window */
        *err = false;
        *end = shot == 0xb ? *t1 : tv;
    } else {                    /* after COUNT0 and VALID0 reached 0 */
        *err = true;
        *end = tv;
    }
    *end = MAX(*end, 1);
    return true;
}

static void dcc_fifo_push(TIK3SafetyState *s, const uint32_t c[3],
                          uint64_t times)
{
    for (int f = 0; f < 3; f++) {
        for (uint64_t k = 0; k < times &&
             s->dcc_fifo_num[f] < TI_K3_DCC_FIFO_DEPTH; k++) {
            s->dcc_fifo[f][(s->dcc_fifo_rd[f] + s->dcc_fifo_num[f]++) %
                           TI_K3_DCC_FIFO_DEPTH] = c[f];
        }
    }
}

/* Bring the counters to @now: every window that ended, and its effects */
static void dcc_sync(TIK3SafetyState *s, int64_t now)
{
    while (s->dcc_run) {
        uint32_t g = s->regs[R(DCC_GCTRL)], g2 = s->regs[R(DCC_GCTRL2)];
        uint32_t shot = (g >> 8) & 0xf, c[3];
        bool single = shot == 0xa || shot == 0xb, err, go_on;
        int64_t end, t1;
        uint64_t n = 1;

        if (!dcc_window(s, &end, &err, &t1) || now - s->dcc_t0 < end) {
            break;
        }
        /*
         * HW-VERIFY(safety): in continuous mode with FIFO_NONERR the FIFOs
         * take the counts at the moment counter 1 reaches 0 (COUNT0 0,
         * VALID0 part run, COUNT1 0); TI: 12.10.1.2.7.2 "capture the count
         * for each compare window ... to track the VALID0 counter values",
         * the moment not given; check: MCU_DCC0, CLK_12M_RC against
         * MCU_SYSCLK0/6, COUNT0 12000 VALID0 1200 COUNT1 175000, GCTRL2
         * A55h, GCTRL A5AAh, then GCTRL2 AA5h and read VALID0 (0x1c): near
         * 600, not 0
         */
        dcc_counts(s, err ? end : MIN(t1, end), c);
        go_on = !single && (!err || dcc_field_on(g2, 0));
        if (go_on && s->dcc_seed[0] == s->regs[R(DCC_CNTSEED0)] &&
            s->dcc_seed[1] == s->regs[R(DCC_VALIDSEED0)] &&
            s->dcc_seed[2] == s->regs[R(DCC_CNTSEED1)] &&
            s->dcc_hz[0] == dcc_clk_hz(s, 0) &&
            s->dcc_hz[1] == dcc_clk_hz(s, 1)) {
            n = (now - s->dcc_t0) / end;    /* identical windows, at once */
        }
        if (err || (!single && dcc_field_on(g2, 8))) {
            dcc_fifo_push(s, c, n);
        }
        if (err) {
            s->regs[R(DCC_STATUS)] |= DCC_STATUS_ERR;
            s->regs[R(DCC_ERRCNT)] = MIN(s->regs[R(DCC_ERRCNT)] + n, 0x3ff);
        }
        if (go_on) {
            dcc_load(s, s->dcc_t0 + n * end);
            s->dcc_t0 = MIN(s->dcc_t0, now);
            continue;
        }
        s->dcc_run = false;
        if (single) {
            /*
             * HW-VERIFY(safety): a single shot that ends in an error also
             * sets DCCENA to disabled (and no DONEFLG); TI: 12.10.1.2.4: a
             * single-shot sequence that finishes turns DCCENA to disabled,
             * the error case not said; check:
             * MCU_DCC0 single shot with COUNT1 100000 (too early): read
             * GCTRL (0x00) bits 3:0 after the error: 5
             */
            s->regs[R(DCC_GCTRL)] = (g & ~0xfu) | DCC_ENA_OFF;
            if (!err) {
                s->regs[R(DCC_STATUS)] |= DCC_STATUS_DONE;
                dcc_counts(s, end, c);
            }
        }
        memcpy(s->dcc_cnt, c, sizeof(c));
    }
}

static void dcc_timer_arm(TIK3SafetyState *s, int64_t now)
{
    int64_t end, t1;
    bool err;

    if (s->dcc_run && dcc_window(s, &end, &err, &t1)) {
        int64_t next = s->dcc_t0 + end;

        /* windows under a microsecond are worked off in batches */
        if (end < SCALE_US || next <= now) {
            next = MAX(next, now + 10 * SCALE_US);
        }
        timer_mod(s->timer, next);
    } else {
        timer_del(s->timer);
    }
}

static void dcc_timer_cb(void *opaque)
{
    TIK3SafetyState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    dcc_sync(s, now);
    dcc_irq(s);
    dcc_timer_arm(s, now);
}

/*
 * A read of DCCCNT0 (0), DCCVALID0 (1) or DCCCNT1 (2): 12.10.1.2.8; dbg: a
 * debugger's read (MemTxAttrs.debug), which leaves the FIFO pointers
 * (12.10.1.2.7.4 "Upon debug access, the FIFO pointers should not
 * advance").
 *
 * HW-VERIFY(safety): a read of an empty FIFO returns the entry at the read
 * pointer (the slot the next capture fills: 0 until the FIFO has wrapped)
 * and leaves the pointer; TI: 12.10.1.2.8: an empty FIFO read returns
 * what the last pointed-to slot holds, which slot not said; check: MCU_DCC0 0x40100000 after reset, CLKSRC0 (0x28) A002h,
 * CLKSRC1 (0x24) A009h, CNTSEED0 12000, VALIDSEED0 1200, CNTSEED1 100000
 * (an early error), GCTRL A5AAh, wait 2 ms, GCTRL2 (0x2C) 5A5h, read CNT0
 * (0x18) twice: the second read 0 means the model is right, the first
 * value again means the last read entry is returned
 */
static uint32_t dcc_count_read(TIK3SafetyState *s, int f, bool dbg)
{
    uint32_t c[3], v;

    if (dcc_field_on(s->regs[R(DCC_GCTRL2)], 4)) {     /* FIFO_READ */
        v = s->dcc_fifo[f][s->dcc_fifo_rd[f]];
        if (s->dcc_fifo_num[f] && !dbg) {
            s->dcc_fifo_num[f]--;
            s->dcc_fifo_rd[f] = (s->dcc_fifo_rd[f] + 1) % TI_K3_DCC_FIFO_DEPTH;
        }
        return v;
    }
    if (!s->dcc_run) {
        return s->dcc_cnt[f];
    }
    dcc_counts_at(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->dcc_t0, c,
                  true);
    return c[f];
}

static uint32_t dcc_status2(TIK3SafetyState *s)
{
    uint32_t v = 0;

    for (int f = 0; f < 3; f++) {
        v |= (s->dcc_fifo_num[f] == 0) << f;
        v |= (s->dcc_fifo_num[f] == TI_K3_DCC_FIFO_DEPTH) << (3 + f);
    }
    return v;
}

/* After a register write (already stored) */
static void dcc_written(TIK3SafetyState *s, hwaddr a, uint32_t v)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (a == DCC_GCTRL) {
        /*
         * HW-VERIFY(safety): a start (DCCENA written to anything but 5)
         * leaves DONEFLG and ERRFLG as they are; TI: 12.10.1.2.4 "Software
         * must clear the done bit before restarting the counting", what a
         * restart does to the bit not said; check: MCU_DCC0 0x40100000,
         * CLKSRC0 A002h, CLKSRC1 A009h, CNTSEED0 12000, VALIDSEED0 1200,
         * CNTSEED1 175000, GCTRL AAAAh, wait 2 ms (STATUS 0x14 = 2), write
         * GCTRL AAAAh again and read STATUS at once: 2 means the model is
         * right
         */
        if (dcc_field_on(v, 0)) {
            /* the counters take their seeds and start counting */
            dcc_load(s, now);
        } else if (s->dcc_run) {
            dcc_counts_at(s, now - s->dcc_t0, s->dcc_cnt, true);
            s->dcc_run = false;
        }
    }
    dcc_irq(s);
    dcc_timer_arm(s, now);
}

/* ---- MCRC counters, compare and interrupts (TRM 12.10.3.2.5-11) ---- */

#define MCRC_INT_OFFSET     0x30
#define MCRC_BUSY           0x38
#define MCRC_PCOUNT         0x00            /* within a channel */
#define MCRC_SCOUNT         0x04
#define MCRC_CURSEC         0x08
#define MCRC_WDTOPLD        0x0c
#define MCRC_BCTOPLD        0x10
#define MCRC_CRC_REG        0x28
#define MCRC_ST_CCIT        0x01
#define MCRC_ST_FAIL        0x02
#define MCRC_ST_OVER        0x04
#define MCRC_ST_UNDER       0x08
#define MCRC_ST_TIMEOUT     0x10
#define MCRC_MODE_AUTO      1
#define MCRC_MODE_SEMI      2

static void mcrc_update(TIK3SafetyState *s)
{
    qemu_set_irq(s->irq[4], !!(s->regs[R(MCRC_STATUS)] &
                               s->regs[R(MCRC_INTS)]));
}

static void mcrc_flag(TIK3SafetyState *s, int n, uint32_t f)
{
    s->regs[R(MCRC_STATUS)] |= f << (8 * (n - 1));
}

static bool mcrc_pwdn(TIK3SafetyState *s)
{
    return s->regs[R(MCRC_CTRL1)] & 1;
}

static void mcrc_timer_arm(TIK3SafetyState *s)
{
    int64_t next = INT64_MAX;

    if (mcrc_pwdn(s)) {
        timer_del(s->timer);    /* powered down: the counters stand still */
        return;
    }
    for (int n = 0; n < TI_K3_MCRC_CHANNELS; n++) {
        if (s->mcrc[n].tmo_phase) {
            next = MIN(next, s->mcrc[n].tmo_deadline);
        }
    }
    if (next == INT64_MAX) {
        timer_del(s->timer);
    } else {
        timer_mod(s->timer, next);
    }
}

/* Pre-load channel n's timeout counter: phase 1 WDTOPLD, 2 BCTOPLD, 0 off */
static void mcrc_tmo_load(TIK3SafetyState *s, int n, int phase)
{
    TIK3McrcChan *c = &s->mcrc[n - 1];
    uint32_t pre = !phase ? 0 :
        s->regs[R(MCRC_CH(n) + (phase == 1 ? MCRC_WDTOPLD : MCRC_BCTOPLD))];

    /* a pre-load of 0 disables the counter; it counts FICLK / 64 */
    c->tmo_phase = pre && s->mcrc_hz ? phase : 0;
    if (c->tmo_phase) {
        /* a load while powered down counts from the wake-up (mcrc_pwdn_set) */
        c->tmo_deadline = (mcrc_pwdn(s) ? s->mcrc_pwdn_t0 :
                           qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) +
            muldiv64_round_up((uint64_t)pre * 64, NANOSECONDS_PER_SECOND,
                              s->mcrc_hz);
    }
    mcrc_timer_arm(s);
}

static void mcrc_timer_cb(void *opaque)
{
    TIK3SafetyState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int n = 1; n <= TI_K3_MCRC_CHANNELS; n++) {
        TIK3McrcChan *c = &s->mcrc[n - 1];

        if (c->tmo_phase && now >= c->tmo_deadline) {
            /*
             * HW-VERIFY(safety): after a timeout the counter stays stopped
             * until the next pattern or block end pre-loads it again; TI:
             * 12.10.3.2.11.5 gives the pre-loads, not what follows an
             * expiry; check: NAVSS0_MCRC 0x31F70000 ch 1 AUTO, WDTOPLD
             * (0x4C) 100, no data: clear TIME_OUT in STATUS (0x28) and see
             * whether it sets again without a write
             */
            c->tmo_phase = 0;
            mcrc_flag(s, n, MCRC_ST_TIMEOUT);
        }
    }
    mcrc_update(s);
    mcrc_timer_arm(s);
}

/*
 * MCRC_CTRL1 PWDN changed from @was (TRM 12.10.3.2.12: set puts the module
 * in power down, clearing it wakes the module up).
 * HW-VERIFY(safety): while PWDN is 1 the MCRC does nothing: a PSA_SIGREG
 * write is dropped (no compression, no pattern or sector count, no
 * RAW_DATAREG capture, no compare) and the timeout counters stand still,
 * keeping their counts, to run on from there once PWDN is cleared; the
 * registers stay readable and writable; TI: TRM 12.10.3.2.12 and sheet 182
 * MCRC_CTRL1 PWDN say only that the module is put in power down and wakes
 * when the bit is cleared, silent on what a powered-down MCRC does with a
 * write or a running counter; check: NAVSS0_MCRC (0x31F70000), 0x31F70010
 * = 3 (ch 1 Full-CPU), pulse PSA_SWRE1 (0x31F70000 = 1, then 0), write 1
 * to 0x31F70008, write 1 to PSA_SIGREGL1 (0x31F70060) and read it and
 * RAW_DATAREGL1 (0x31F70078): 0 and 0 mean the model is right; write 0
 * to 0x31F70008 and the same pattern again: 1Bh and 1
 */
static void mcrc_pwdn_set(TIK3SafetyState *s, bool was)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (was == mcrc_pwdn(s)) {
        return;
    }
    if (!was) {
        s->mcrc_pwdn_t0 = now;
    } else {
        for (int n = 0; n < TI_K3_MCRC_CHANNELS; n++) {
            if (s->mcrc[n].tmo_phase) {
                s->mcrc[n].tmo_deadline += now - s->mcrc_pwdn_t0;
            }
        }
    }
    mcrc_timer_arm(s);
}

/* Channel n's counters back to the start of a block */
static void mcrc_chan_restart(TIK3SafetyState *s, int n)
{
    TIK3McrcChan *c = &s->mcrc[n - 1];

    c->pat_left = 0;
    c->sec_cnt = 0;
    c->busy = false;
    c->secsig_unread = false;
}

/* CTRL2 written: a channel whose mode changed starts anew */
static void mcrc_modes(TIK3SafetyState *s)
{
    for (int n = 1; n <= TI_K3_MCRC_CHANNELS; n++) {
        TIK3McrcChan *c = &s->mcrc[n - 1];
        uint8_t mode = (s->regs[R(MCRC_CTRL2)] >> (8 * (n - 1))) & 3;

        if (mode == c->mode) {
            continue;
        }
        c->mode = mode;
        mcrc_chan_restart(s, n);
        /*
         * HW-VERIFY(safety): the "CRC_REG holds the most current value"
         * flag is kept over a mode change: a CRC_REG write sets it and
         * only a compare clears it, so a value written before AUTO is
         * selected serves the first sector; TI: 12.10.3.2.6 names those
         * two events only (set when CRC_REG is updated, cleared when the
         * comparison is performed); check: NAVSS0_MCRC 0x31F70000 ch 1,
         * PCOUNT1 (0x40) 1, SCOUNT1 (0x44) 1, CRC_REGL1/H1 (0x68/0x6C) 0
         * in mode 0, CTRL2 (0x10) 1, then 0 to PSA_SIGREGL1/H1 (0x60/
         * 0x64): STATUS (0x28) 0 means the model is right, 0Ah (underrun
         * and CRC fail) means the mode change clears the flag
         */
        if (mode == MCRC_MODE_AUTO || mode == MCRC_MODE_SEMI) {
            /* the watchdog pre-load "after either AUTO or Semi-CPU mode
             * is selected" */
            mcrc_tmo_load(s, n, 1);
        } else {
            mcrc_tmo_load(s, n, 0);
        }
        if (mode == MCRC_MODE_AUTO) {
            qemu_irq_pulse(s->irq[n - 1]);  /* DMA request: the first CRC */
        }
    }
}

/* One data pattern was compressed into channel n's PSA (AUTO, Semi-CPU) */
static void mcrc_pattern(TIK3SafetyState *s, int n)
{
    TIK3McrcChan *c = &s->mcrc[n - 1];
    hwaddr ch = MCRC_CH(n);
    uint32_t pcount = s->regs[R(ch + MCRC_PCOUNT)];
    uint32_t scount = s->regs[R(ch + MCRC_SCOUNT)];
    uint32_t sh = 8 * (n - 1);

    if (!pcount || !scount) {
        return;     /* "the associated counters are inactive" */
    }
    if (!c->busy) {
        c->busy = true;             /* the first pattern of the block */
        mcrc_tmo_load(s, n, 2);
    }
    if (!c->pat_left) {
        c->pat_left = pcount;
    }
    if (--c->pat_left) {
        return;
    }
    /* one sector compressed: signature to SECSIG, PSA cleared */
    s->regs[R(ch + MCRC_PSA_SECSIGREG)] = s->regs[R(ch + MCRC_PSA_SIGREG)];
    s->regs[R(ch + MCRC_PSA_SECSIGREG) + 1] =
        s->regs[R(ch + MCRC_PSA_SIGREG) + 1];
    s->regs[R(ch + MCRC_PSA_SIGREG)] = 0;
    s->regs[R(ch + MCRC_PSA_SIGREG) + 1] = 0;
    /*
     * HW-VERIFY(safety): the sector counter counts from 1 (the first
     * sector of a block reads CURSEC 1) and starts again at each block;
     * TI: 12.10.3.2.10: a free-running counter that adds one per sector
     * compressed, no start value or wrap; check: NAVSS0_MCRC ch 1 AUTO, PCOUNT 4, SCOUNT 4, wrong
     * CRC_REG for the first sector: CURSEC (0x48) after the CRC fail
     */
    c->sec_cnt++;
    if (c->mode == MCRC_MODE_SEMI) {
        if (c->secsig_unread) {
            mcrc_flag(s, n, MCRC_ST_OVER);
        }
        c->secsig_unread = true;
        s->regs[R(ch + MCRC_CURSEC)] = c->sec_cnt & 0xffff;
        mcrc_flag(s, n, MCRC_ST_CCIT);
    } else {
        bool under = !c->crc_fresh;
        bool fail = under ||
            s->regs[R(ch + MCRC_PSA_SECSIGREG)] !=
                s->regs[R(ch + MCRC_CRC_REG)] ||
            s->regs[R(ch + MCRC_PSA_SECSIGREG) + 1] !=
                s->regs[R(ch + MCRC_CRC_REG) + 1];

        if (under) {
            /*
             * 12.10.3.2.11.4: CRC fail is raised together with the
             * underrun interrupt.
             * HW-VERIFY(safety): an underrun raises CRC fail whatever the
             * compare would give (also when the stale CRC_REG equals the
             * signature); TI: 12.10.3.2.6 skips the signature check on an
             * underrun, while
             * 12.10.3.2.11.4 says verification is also performed and CRC
             * fail comes with the underrun; check: NAVSS0_MCRC 0x31F70000
             * ch 1 AUTO, PCOUNT1 (0x40) 1, SCOUNT1 (0x44) 4, CRC_REGL1/H1
             * (0x68/0x6C) 0, then 0 to PSA_SIGREGL1/H1 (0x60/0x64) twice:
             * STATUS (0x28) 0Ah after the second means the model is right,
             * 08h that the stale value was compared (and matched)
             */
            mcrc_flag(s, n, MCRC_ST_UNDER);
        }
        if (fail) {
            /*
             * HW-VERIFY(safety): CURSEC is released, and the next fail
             * records its sector without an overrun, only once software
             * has both read CURSEC and cleared CHi_CRC_FAIL; a fail with
             * only one of the two done is an overrun; TI: 12.10.3.2.10
             * "frozen from being updated until both the current sector
             * register is read and CRC fail (CHi_CRC_FAIL) status bit is
             * cleared", while 12.10.3.2.11.3 names the overrun for a fail
             * whose bit "is not cleared and current sector register is not
             * read" (both undone); check: NAVSS0_MCRC 0x31F70000 ch 1
             * AUTO, PCOUNT1 (0x40) 1, SCOUNT1 (0x44) 4, CRC_REGL1 (0x68) 1
             * before each pattern 0 to PSA_SIGREGL1 (0x60): after the
             * first fail read CURSEC1 (0x48), leave CRC_FAIL, write the
             * next pattern: STATUS (0x28) bit 2 set means the model is
             * right
             */
            if (c->fail_latched &&
                !(c->cursec_read &&
                  !(s->regs[R(MCRC_STATUS)] & (MCRC_ST_FAIL << sh)))) {
                mcrc_flag(s, n, MCRC_ST_OVER);  /* CURSEC stays frozen */
            } else {
                s->regs[R(ch + MCRC_CURSEC)] = c->sec_cnt & 0xffff;
                c->fail_latched = true;
                c->cursec_read = false;
            }
            mcrc_flag(s, n, MCRC_ST_FAIL);
        }
        c->crc_fresh = false;
        qemu_irq_pulse(s->irq[n - 1]);  /* DMA request: the next CRC */
    }
    if (c->sec_cnt >= scount) {         /* the block is done */
        c->sec_cnt = 0;
        c->busy = false;
        mcrc_tmo_load(s, n, 1);
    }
    mcrc_update(s);
}

/*
 * CRC_INT_OFFSET_REG: the pending (flag and enable) interrupt of highest
 * priority, Table 12-514; the read clears its flag.
 * HW-VERIFY(safety): the lowest offset value is the highest priority (CRC
 * fail first, channel 1 first), and only enabled flags count; TI:
 * 12.10.3.2.11.6 "in an ascending order of priority" without naming the
 * high end; check: NAVSS0_MCRC ch 1 AUTO with WDTOPLD 100 and a failing
 * sector so that CRC_FAIL and TIME_OUT are both set and enabled: read
 * INT_OFFSET (0x30): 1h (then 21h) or 21h first
 */
static uint32_t mcrc_int_offset(TIK3SafetyState *s, bool dbg)
{
    static const uint8_t order[] = { 1, 0, 2, 3, 4 };  /* status bit by type */
    uint32_t pend = s->regs[R(MCRC_STATUS)] & s->regs[R(MCRC_INTS)];

    for (int t = 0; t < 5; t++) {
        for (int n = 1; n <= TI_K3_MCRC_CHANNELS; n++) {
            uint32_t bit = 1u << (8 * (n - 1) + order[t]);

            if (pend & bit) {
                if (!dbg) {     /* 12.10.3.2.13: no clear under emulation */
                    s->regs[R(MCRC_STATUS)] &= ~bit;
                    mcrc_update(s);
                }
                return 8 * t + n;
            }
        }
    }
    return 0;
}

/* ---- MCRC ---- */

/* HW-VERIFY(safety): the MCRC PSA compresses each 64-bit data pattern most significant bit first: 64 steps of sig = (sig << 1) xor (1Bh if sig[63] xor data[i]) for i = 63 down to 0, which is (sig xor data) x^64 mod (x^64 + x^4 + x^3 + x + 1); a 32-, 16- or 8-bit write is one pattern with the other byte lanes zero (TRM 12.10.3.2.4); TI: TRM 12.10.3.2.4 gives the polynomial (equation 29) but no bit order and no test vector; the order is taken from TI's Hercules CRC application report (crc_update_word) by the test-writer and from the model's own reading; check: NAVSS0_MCRC_0 (0x31F70000) channel 1 in Full-CPU mode from U-Boot or Linux devmem2: write 3 to MCRC_CTRL2 (0x31F70010), pulse PSA_SWRE1 (write 1 then 0 to 0x31F70000), write 00000001 to PSA_SIGREGL1 (0x31F70060): reading back 0x31F70060 = 0000001B and 0x31F70064 = 00000000 means the model is right */
/* One 64-bit data pattern into the CRC64 PSA, data bit 63 first */
static uint64_t mcrc_compress(uint64_t sig, uint64_t data)
{
    for (int i = 63; i >= 0; i--) {
        bool fb = ((sig >> 63) ^ (data >> i)) & 1;

        sig = (sig << 1) ^ (fb ? MCRC_POLY : 0);
    }
    return sig;
}

/*
 * A write of channel n's PSA_SIGREG: @data in its byte lanes @lanes (all
 * eight for a doubleword write). TRM 12.10.3.2.4: byte, halfword, word and
 * doubleword writes; a narrower write is one pattern with the unwritten
 * byte lanes zero.
 */
static void mcrc_psa_write(TIK3SafetyState *s, int n, uint64_t data,
                           uint64_t lanes)
{
    hwaddr sg = MCRC_CH(n) + MCRC_PSA_SIGREG;
    uint32_t mode = (s->regs[R(MCRC_CTRL2)] >> (8 * (n - 1))) & 3;
    uint64_t sig;

    if (mcrc_pwdn(s)) {
        return;     /* powered down: the write is dropped (mcrc_pwdn_set) */
    }
    data &= lanes;
    /*
     * TRM 12.10.3.2.7: the raw data written to PSA_SIGREG is also saved
     * in RAW_DATAREG; TI names no mode, so a data capture (seed) write
     * is saved too.
     * HW-VERIFY(safety): RAW_DATAREG takes every PSA_SIGREG write, a seed
     * in data capture mode and a write while PSA_SWREn holds the PSA
     * included, as the zero-padded pattern of the written lanes; TI: TRM
     * 12.10.3.2.7: data written to the PSA Signature Register is kept
     * uncompressed as well, no mode named; check:
     * NAVSS0_MCRC ch 1 mode 0 (0x31F70010 = 0), write 0x1234 to
     * 0x31F70060, read 0x31F70078: 1234h means the model is right
     */
    s->regs[R(MCRC_CH(n) + MCRC_RAW_DATAREG)] = data;
    s->regs[R(MCRC_CH(n) + MCRC_RAW_DATAREG) + 1] = data >> 32;
    if (s->regs[R(MCRC_CTRL0)] & (1u << (8 * (n - 1)))) {
        /*
         * PSA_SWREn set: the PSA is held in reset. TRM 12.10.3.2.4: while
         * set, the PSA Signature Register is cleared to zero; TRM
         * 12.10.3.2.11.7 step 4 releases the software reset (the reset lasts
         * until the bit is written 0).
         * HW-VERIFY(safety): while PSA_SWREn stays 1 a PSA_SIGREG write
         * neither compresses nor plants a seed nor counts a pattern: the
         * signature stays 0; TI: TRM 12.10.3.2.4 "when set" and
         * 12.10.3.2.11.7 (set, change mode, release) describe a level, no
         * write under it; check: NAVSS0_MCRC ch 1, 0x31F70010 = 3, write
         * 1 to 0x31F70000 and leave it, write 1 to 0x31F70060, read
         * 0x31F70060: 0 means the model is right, 1Bh means a one-shot
         */
        return;
    }
    sig = s->regs[R(sg)] | (uint64_t)s->regs[R(sg) + 1] << 32;
    if (mode == 0) {
        /*
         * data capture: plant a seed.
         * HW-VERIFY(safety): a narrow write in data capture mode plants
         * only the written byte lanes (the others keep the seed); TI:
         * 12.10.3.2.4 states the zero padding for compression only;
         * check: NAVSS0_MCRC ch 1 mode 0, write 0x11223344 to 0x31F70060,
         * then byte AAh to 0x31F70061: reading 0x31F70060 = 1122AA44h
         * means the model is right, 0000AA00h means the lanes are padded
         */
        sig = (sig & ~lanes) | data;
        s->regs[R(sg)] = sig;
        s->regs[R(sg) + 1] = sig >> 32;
        return;
    }
    sig = mcrc_compress(sig, data);
    s->regs[R(sg)] = sig;
    s->regs[R(sg) + 1] = sig >> 32;
    if (mode == 3) {
        /*
         * HW-VERIFY(safety): in Full-CPU mode PSA_SECSIGREG follows the
         * signature after every pattern; TI: 12.10.3.2.3.3 "All counters
         * are also disabled", so no sector ever ends; TI SDL
         * SDL_MCRC_getPSASectorSig() reads it in Full-CPU mode; check:
         * NAVSS0_MCRC ch 1 mode 3, write 0x60/0x64, read 0x70/0x74: equal
         * to 0x60/0x64 or 0
         */
        s->regs[R(MCRC_CH(n) + MCRC_PSA_SECSIGREG)] = sig;
        s->regs[R(MCRC_CH(n) + MCRC_PSA_SECSIGREG) + 1] = sig >> 32;
    } else {
        mcrc_pattern(s, n);
    }
}

/* channel of a PSA_SIGREG offset or its CPY block (hi: the H word), or 0 */
static int mcrc_psa_channel(hwaddr a, bool *hi)
{
    *hi = a & 4;
    if (a >= MCRC_CPY && a < MCRC_CPY + 0x200) {
        return (a - MCRC_CPY) / 0x80 + 1;
    }
    if (a >= MCRC_CH(1) && a < MCRC_CH(5) &&
        (a & 0x3f) >= MCRC_PSA_SIGREG && (a & 0x3f) < MCRC_PSA_SIGREG + 8) {
        return a / 0x40;
    }
    return 0;
}

/* ---- LBIST ---- */

/* the test completion interrupt (TRM Table 5-67) */
static void lbist_irq(TIK3SafetyState *s)
{
    qemu_set_irq(s->irq[0], !!(s->regs[R(LBIST_STAT)] & LBIST_STAT_DONE));
}

static void lbist_timer_cb(void *opaque)
{
    TIK3SafetyState *s = opaque;

    s->regs[R(LBIST_STAT)] &= ~LBIST_STAT_RUNNING;
    s->regs[R(LBIST_STAT)] |= LBIST_STAT_DONE;
    lbist_irq(s);
}

/*
 * TRM 12.10.4.2.4.2 steps 3d-5: bist_run Fh (with the macro out of reset,
 * bist_reset 1) starts the run; "Optional check status by reading
 * LBIST_STAT[15] bist_running", then "Wait for LBIST_STAT[31] bist done".
 * A run lasts "lbist-run-ns" of virtual time, BIST_RUNNING 1 meanwhile,
 * then BIST_RUNNING 0 and BIST_DONE 1 with the done interrupt.
 * HW-VERIFY(safety): an LBIST run takes 10 us ("lbist-run-ns", 0: over at
 * once) whatever the instance, PATCOUNT and divide ratio, and bist_reset
 * 0 or a bist_run other than Fh during the run stops it with neither
 * BIST_RUNNING nor BIST_DONE; TI: 12.10.4.2.4.2 and sheet 76 LBIST_STAT
 * BIST_RUNNING "LBIST is running", no run time and nothing on a run
 * stopped half-way; check: on the MCU R5F, CTRL_MMR0 partition 3 unlocked,
 * TI's sequence on DMPAC's LBIST (CTRL 0x0010C040, STAT 0x0010C058): read
 * STAT right after the bist_run Fh write (bit 15 = 1, bit 31 = 0), then
 * poll it with the R5F's PMU cycle counter running: the time until bit 31
 * sets is the run time to put in "lbist-run-ns"
 */
static void lbist_ctrl_written(TIK3SafetyState *s)
{
    uint32_t ctrl = s->regs[R(LBIST_CTRL)];
    uint32_t *st = &s->regs[R(LBIST_STAT)];

    if ((ctrl & LBIST_CTRL_BIST_RUN) != LBIST_CTRL_BIST_RUN) {
        /* sheet 76: no run unless all four bits are 1; exit step 1a */
        *st &= ~(LBIST_STAT_DONE | LBIST_STAT_RUNNING);
        timer_del(s->timer);
    } else if (!(ctrl & LBIST_CTRL_BIST_RESET) ||
               (ctrl & LBIST_CTRL_RUNBIST_MODE) != LBIST_CTRL_RUNBIST_MODE) {
        /*
         * The macro held in reset, or runbist mode not enabled: no run
         * starts, a run under way stops, DONE stays.
         * Sheet 76 *_LBIST_CTRL RUNBIST_MODE "Runbist mode enable if all
         * bits are 1" (TRM 12.10.4.2.4.2 step 3b writes Fh before step 3d's
         * bist_run Fh). HW-VERIFY(safety): bist_run Fh with runbist_mode
         * other than Fh starts no run (no BIST_RUNNING, no BIST_DONE, no
         * done interrupt), writing runbist_mode Fh with bist_run Fh and
         * bist_reset 1 starts one, and runbist_mode leaving Fh during a run
         * stops it as bist_reset 0 does; TI: only "Runbist mode enable if
         * all bits are 1" and the step order, nothing on bist_run without
         * runbist mode; check: on the MCU R5F, CTRL_MMR0 partition 3
         * unlocked, TI's steps 1-2 on DMPAC's LBIST (CTRL 0x0010C040),
         * then write CTRL 0x8F000000 | DC_DEF/LOAD_DIV/ratio (mode 0h) and
         * read STAT (0x0010C058): bits 31 and 15 0 means the model is
         * right; then add mode Fh (0x8F00F000 | ...): bit 15 or 31 sets
         */
        *st &= ~LBIST_STAT_RUNNING;
        timer_del(s->timer);
    } else if (!(*st & (LBIST_STAT_DONE | LBIST_STAT_RUNNING))) {
        safety_unimp(s, "LBIST logic test");
        if (s->lbist_run_ns) {
            *st |= LBIST_STAT_RUNNING;
            s->lbist_end = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                           s->lbist_run_ns;
            timer_mod(s->timer, s->lbist_end);
        } else {
            *st |= LBIST_STAT_DONE;
        }
    }
}

/* ---- PBIST ---- */

/*
 * PBIST_SCR: stored only, as TI gives it: "The PBIST_SCR0 [and SCR4]
 * programmed value is not used on TDA4VH device" (TRM 12.10.5.5.2.1 steps
 * 9-10); no run reads it.
 *
 * HW-VERIFY(safety): PBIST_WRENZ and PBIST_PAGE_PGS show the RAM interface
 * lines pbist_ram_wrenz / pbist_ram_pgs, idle (0) whenever software can
 * read them, since a run ends at once; they take no write; TI: sheet 216
 * (read-only, reset 0), 12.10.5 silent; check: PBIST14 0x033C0000, read
 * 0x1B8 and 0x1BC after TI's positive test and after writing FFFFFFFFh to
 * them: 0 each time.
 *
 * The PBIST CPU's program registers RF11L-RF15U, A0-A3, L0-L3, FDLY, PID
 * and MARGIN_MODE are stored with sheet 216's resets and R/W fields behind
 * the PACT gate; no run reads them, as the model executes no PBIST
 * instruction (12.10.5.2: algorithms are loaded into the instruction
 * registers; 12.10.5.3 leaves them to the register workbook). TI's
 * sequences write L0 0, MARGIN_MODE 7h/Fh/0 and PID 0 (12.10.5.5.2.1-3,
 * 12.10.5.5.3) and state no effect.
 * HW-VERIFY(safety): MARGIN_MODE (sheet 216: bits 2:0 "111b for safety
 * enable", bit 3 software/hardware algorithm subset) changes no result of
 * TI's three tests; TI: 12.10.5.5.2.1-3 give only the value to program;
 * check: PBIST14 0x033C0000, TI's positive and ROM tests with MARGIN_MODE
 * (0x1B4) 0 instead of 7h: same FSRF0 (0x190) and FSRDL0 (0x1A8).
 */

/* RFnL/RFnU, in the order of TI's tables (RF0L, RF0U, RF1L, ...) */
static uint32_t pbist_rf(TIK3SafetyState *s, unsigned k)
{
    return s->regs[R((k & 1 ? PBIST_RF0U : PBIST_RF0L) + 4 * (k / 2))];
}

static bool pbist_rf_is(TIK3SafetyState *s, const uint32_t *p, unsigned n)
{
    for (unsigned k = 0; k < n; k++) {
        if (pbist_rf(s, k) != p[k]) {
            return false;
        }
    }
    return true;
}

/* The per-memory programming of a ROM vector: RAMT, CSR, CMS, CA, CL, I */
static bool pbist_rom_vector_is(TIK3SafetyState *s, const TIK3PbistRom *v)
{
    if (v->ramt != s->regs[R(PBIST_RAMT)] || v->csr != s->regs[R(PBIST_CSR)] ||
        (v->cms >= 0 && v->cms != s->regs[R(PBIST_CMS)])) {
        return false;
    }
    for (unsigned i = 0; i < 4; i++) {
        if (v->ca[i] != s->regs[R(PBIST_CA0 + 4 * i)] ||
            v->cl[i] != s->regs[R(PBIST_CL0 + 4 * i)] ||
            v->inc[i] != s->regs[R(PBIST_I0 + 4 * i)]) {
            return false;
        }
    }
    return true;
}

/*
 * The ROM-based run (positive test, TRM 12.10.5.5.2.1): which ROM
 * algorithms run on which RAM groups, and whether one of those groups has
 * a fault (the "test-fault-groups" input; the model's memories are
 * fault-free otherwise).
 *
 * HW-VERIFY(safety): PBIST_ROM bit 1 takes the algorithms and bit 0 the
 * RAM groups from the ROM; with a bit 0 that part is empty and the run
 * tests nothing (it ends with the done interrupt and no fail); TI: sheet
 * 216 names the field "ROM Mask" only, 12.10.5 is silent (the reading is
 * the ROM mask of TI's earlier PBIST controllers); check: PBIST14 0x033C0000
 * with one RAM group that fails its positive test (or TI's positive test
 * timed): ROM (0x1C0) 0 gives FSRF0 0 and the done interrupt at once.
 *
 * HW-VERIFY(safety): OVER bit 3 (ALGO) and bit 0 (RINFO) set make the
 * PBIST ignore the ALGO and RINFOL/U masks and run every algorithm / RAM
 * group of the ROM (their reset 9h); cleared, ALGO bit n selects algorithm
 * n and RINFO bit n RAM group n; an empty mask runs nothing; OVER bits 2
 * (MM) and 1 (READ) change nothing here; TI: 12.10.5.5.2.1 steps 5-8 (clear
 * bits 3 and 0 "to run this subset" of ALGO/RINFO), 12.10.5.5.3 (the soft
 * reset writes OVER Fh); silent on MM and READ; check: PBIST14 positive test
 * with ALGO 0: with OVER 0 the done interrupt comes at once, with OVER 8
 * after as long as with ALGO FFFFFFFFh and OVER 0.
 *
 * HW-VERIFY(safety): a ROM-based run that meets a faulty RAM group reports
 * it on port 0 (FSRF0 1, FSRF1 0, FSRDL0/1 0: the fail data of a model
 * without memory contents); TI: 12.10.5.4 (FSRF0 for port 0 failures), no
 * port per RAM group; check: not without a faulty part.
 */
static bool pbist_rom_run_fails(TIK3SafetyState *s)
{
    uint32_t rom = s->regs[R(PBIST_ROM)], over = s->regs[R(PBIST_OVER)];
    uint32_t algo = 0;
    uint64_t groups = 0;

    if (rom & PBIST_ROM_ALGO) {
        algo = over & PBIST_OVER_ALGO ? UINT32_MAX : s->regs[R(PBIST_ALGO)];
    }
    if (rom & PBIST_ROM_RAM) {
        groups = over & PBIST_OVER_RINFO ? UINT64_MAX :
                 ((uint64_t)s->regs[R(PBIST_RINFOL) + 1] << 32 |
                  s->regs[R(PBIST_RINFOL)]);
    }
    return algo && (groups & s->pbist_faults);
}

/*
 * A test run, at once. @str: started by STR with software-loaded
 * instructions (the negative and the ROM test), else the ROM-based
 * positive test.
 */
static void pbist_run(TIK3SafetyState *s, bool str)
{
    uint32_t dlr = s->regs[R(PBIST_DLR)], d = s->regs[R(PBIST_D)];
    uint32_t fsrdl = 0;
    bool fail = false, neg = false;

    safety_unimp(s, "PBIST memory test");
    if (str && (dlr & 0x100)) {
        /* the ROM test, MISR mode: TRM 12.10.5.5.2.3 */
        bool known = false, match = false, prog = false;
        uint32_t first = 0;

        /*
         * HW-VERIFY(safety): the ROM test's instructions are RF0L-RF4U of
         * TRM Table 5-148 or of TI's SDL or U-Boot (three programs: the
         * TRM's equals the negative test's, SDL's and U-Boot's differ from
         * it and in RF4U); any of the three gives the table's MISR, another
         * program has no known MISR; TI: 12.10.5.5.2.3 step 5 lists
         * RF0-RF10, Table 5-148 gives RF0-RF4, SDL_PBIST_startROMTest()
         * writes other RF1-RF4; check: PBIST14 0x033C0000, Table 5-150 with
         * D = E = F412605Eh once with the TRM's and once with SDL's RF:
         * FSRF0 (0x190) 0 and FSRDL0 (0x1A8) F412605Eh for the program
         * that is right
         */
        for (unsigned i = 0; i < ARRAY_SIZE(ti_k3_pbist_rom_rf); i++) {
            prog |= pbist_rf_is(s, ti_k3_pbist_rom_rf[i], 10);
        }
        for (unsigned i = 0; prog && i < ARRAY_SIZE(ti_k3_pbist_rom); i++) {
            const TIK3PbistRom *v = &ti_k3_pbist_rom[i];

            if (pbist_rom_vector_is(s, v)) {
                first = known ? first : v->misr;
                known = true;
                match |= v->misr == d;
            }
        }
        /*
         * HW-VERIFY(safety): the ROM's MISR is TI's table value for TI's
         * program with the programmed RAMT/CSR/CMS/CA0-3/CL0-3/I0-3 (any
         * instance's table with that programming; a table without CMS
         * takes any CMS); any other program passes with the MISR of D (the
         * model has no ROM contents); TI: 12.10.5.5.2.3 step 8 "the MISR
         * value, in FSRDL0 ... compared to the value entered into
         * registers PBIST_D / PBIST_E" by the hardware, Tables 5-149 to
         * 5-190; check: PBIST14 0x033C0000, Table 5-150's programming with
         * D = E = F412605Eh: FSRF0 (0x190) 0, FSRDL0 (0x1A8) F412605Eh;
         * with another D: FSRF0 not 0; with CL1 1Eh instead of 1Fh and D =
         * E = 0: FSRF0 not 0 means another program has its own MISR
         */
        fail = (known && !match) || d != s->regs[R(PBIST_E)];
        fsrdl = match || !known ? d : first;
    } else if (str && !(dlr & 0x4)) {
        /*
         * HW-VERIFY(safety): a run started by STR with neither ROM-based
         * mode (DLR bit 2) nor MISR mode (DLR bit 8) is the
         * failure-insertion test and fails when RF0L-RF10U and D/E hold
         * TI's failure-insertion program (Table 5-87); any other program
         * runs on fault-free memory and passes (FSRF 0, FSRDL 0); TI:
         * 12.10.5.5.2.2 (DLR 0x10, Table 5-87's program, expected FSRF0/1
         * 1, FSRA 0, FSRDL FFFFFFFFh) against 12.10.5.5.2.3 step 4 (DLR
         * bits 4, 8, 9 for the ROM test; its Table 5-148 says DLR 0x10);
         * U-Boot k3_bist.c writes 0x10 and 0x310; nothing on another
         * program; check: PBIST14, TI's negative test with RF5L 0 instead
         * of 0006A006h: FSRF0 (0x190) 0 means the reading is right
         */
        neg = pbist_rf_is(s, ti_k3_pbist_neg_rf, 22) &&
              d == TI_K3_PBIST_NEG_D && s->regs[R(PBIST_E)] == TI_K3_PBIST_NEG_D;
        fail = neg;
        fsrdl = neg ? 0xffffffff : 0;
    } else if (!str) {
        fail = pbist_rom_run_fails(s);
    }
    s->regs[R(PBIST_FSRF)] = fail;
    s->regs[R(PBIST_FSRF) + 1] = neg;
    s->regs[R(PBIST_FSRC)] = neg;
    s->regs[R(PBIST_FSRC) + 1] = 0;
    s->regs[R(PBIST_FSRA)] = 0;
    s->regs[R(PBIST_FSRA) + 1] = 0;
    s->regs[R(PBIST_FSRDL0)] = fsrdl;
    s->regs[R(PBIST_FSRDL1)] = neg ? 0xffffffff : 0;
    /*
     * HW-VERIFY(safety): the run ends at once (no test time); TI:
     * 12.10.5.5.2.1 step 12: an interrupt is raised once the test is
     * done, no duration; U-Boot waits 1 ms; check: PBIST14
     * positive test (ALGO 3, RINFOL CCCCCh), time from the DLR write to
     * MCU R5F VIM interrupt 311
     */
    qemu_irq_lower(s->irq[0]);  /* a new start is an edge */
    qemu_irq_raise(s->irq[0]);
}

/* ---- generic register file ---- */

/* a read of the 32-bit register at a; dbg: a debugger's (MemTxAttrs.debug) */
static uint64_t safety_read32(TIK3SafetyState *s, hwaddr a, bool dbg)
{
    const TIK3SafetyReg *r;
    uint64_t v;

    if (safety_kind(s) == TI_K3_SAFETY_ECC) {
        if (a < ECC_SIZE && ecc_read(s, a, &v)) {
            return v;
        }
        goto bad;
    }
    r = a < sizeof(s->map) / sizeof(s->map[0]) * 4 ? s->map[R(a)] : NULL;
    if (!r) {
        goto bad;
    }
    switch (safety_kind(s)) {
    case TI_K3_SAFETY_PBIST:
        /*
         * TRM 12.10.5.5.2.1 step 1: with this bit 0 no access reaches
         * PBIST.
         * HW-VERIFY(safety): only PACT gates access, PBIST_CMS does not;
         * TI: 12.10.5.5.2.1 step 2 says the same of CMS[1:0] = 0, but TI's
         * negative and ROM sequences (12.10.5.5.2.2/.3) write RF, D/E, CA,
         * CL, I, RAMT and CSR before CMS, and the exit sequence
         * (12.10.5.5.3) writes MARGIN_MODE and RAMT after CMS = 0; check:
         * PBIST14 0x033C0000 with its module on: PACT (0x180) 1, CMS
         * (0x168) 0, write 5 to PBIST_L0 (0x110) and read it: 5 means the
         * model is right
         */
        if (a != PBIST_PACT && !(s->regs[R(PBIST_PACT)] & 1)) {
            return 0;
        }
        break;
    case TI_K3_SAFETY_LBIST:
        if (a == LBIST_MISR) {
            uint32_t st = s->regs[R(LBIST_STAT)];

            /*
             * Sheet 76 *_LBIST_STAT OUT_MUX_CTL (9:8): 00 the LBIST IP's
             * PID, 01 the LBIST CTRL ID, 1x the MISR; MISR_MUX_CTL (7:0):
             * 0 the compacted 32-bit MISR, 1-32 a 32-bit segment of the
             * full MISR. TRM 12.10.4.2.4.2 step 6 (and TI U-Boot
             * k3_bist_static_data.h lbist_get_misr(), OUT_MUX_CTL 2,
             * MISR_MUX_CTL 0) selects the compacted MISR.
             * HW-VERIFY(safety): LBIST_MISR follows the select at the
             * read: the compacted MISR only for OUT_MUX_CTL 1x with
             * MISR_MUX_CTL 0, every other select reads 0; TI: 12.10.4.2.4.2
             * step 6c says a read of LBIST_STAT updates LBIST_MISR, but TI
             * U-Boot's lbist_get_misr() writes LBIST_STAT and reads
             * LBIST_MISR with no LBIST_STAT read between; TI gives neither
             * the PID nor the CTRL ID value nor the full MISR's segments;
             * check: after TI's DMPAC run (CTRL_MMR0 0x0010C040, partition
             * 3 unlocked) write STAT (0x0010C058) 0x200 and read MISR
             * (0x0010C05C) at once: 53E1EF7B means the select acts without
             * a STAT read; then STAT 0x000, 0x100, 0x201, 0x220 and a
             * MISR read after each give the PID, CTRL ID and segments 1
             * and 32
             */
            if ((st & 0x200) && !(st & 0xff)) {
                return s->misr;
            }
            return 0;
        }
        break;
    case TI_K3_SAFETY_DCC:
        dcc_sync(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        dcc_irq(s);
        switch (a) {
        case DCC_CNT0: case DCC_VALID0: case DCC_CNT1:
            return dcc_count_read(s, (a - DCC_CNT0) / 4, dbg);
        case DCC_STATUS2:
            return dcc_status2(s);
        }
        break;
    case TI_K3_SAFETY_MCRC:
        if (a == MCRC_INTR) {
            return s->regs[R(MCRC_INTS)];   /* one enable mask */
        }
        if (a == MCRC_INT_OFFSET) {
            return mcrc_int_offset(s, dbg);
        }
        if (a == MCRC_BUSY) {
            uint32_t busy = 0;

            for (int n = 0; n < TI_K3_MCRC_CHANNELS; n++) {
                busy |= (uint32_t)s->mcrc[n].busy << (8 * n);
            }
            return busy;
        }
        /*
         * TRM 12.10.3.2.13: a read under emulation (SUSPEND) returns the
         * contents only: INT_OFFSET keeps its flag, a CURSEC read does not
         * unfreeze CURSEC (12.10.3.2.10).
         * HW-VERIFY(safety): a QEMU debugger access (gdbstub, monitor "x",
         * MemTxAttrs.debug) stands for the CEMUDBG suspend read; the
         * timeout counters keep running while the guest is stopped only
         * as virtual time does; TI: 12.10.3.2.13; check: on an EVM halt
         * the MCU R5F in CCS with an MCRC CRC-fail flag set, refresh a
         * memory view of NAVSS0_MCRC 0x31F70030 twice: the same offset
         * both times and STATUS (0x31F70028) unchanged
         */
        if (a >= MCRC_CH(1) && a < MCRC_CH(5) && !dbg) {
            TIK3McrcChan *c = &s->mcrc[a / 0x40 - 1];

            if ((a & 0x3f) == MCRC_CURSEC) {
                c->cursec_read = true;
            } else if ((a & 0x38) == MCRC_PSA_SECSIGREG) {
                c->secsig_unread = false;
            }
        }
        break;
    default:
        break;
    }
    return s->regs[R(a)] & ~r->wo;
bad:
    qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                  HWADDR_PRIx "\n",
                  object_get_canonical_path_component(OBJECT(s)), a);
    return 0;
}

/* a write of the 32-bit register at a; be: the written bits (byte lanes) */
static void safety_write32(TIK3SafetyState *s, hwaddr a, uint32_t v,
                           uint32_t be)
{
    const TIK3SafetyReg *r;
    uint32_t *reg;
    int n;
    bool was_pwdn = false;

    if (safety_kind(s) == TI_K3_SAFETY_ECC) {
        if (a < ECC_SIZE && ecc_write(s, a, v)) {
            return;
        }
        goto bad;
    }
    r = a < sizeof(s->map) / sizeof(s->map[0]) * 4 ? s->map[R(a)] : NULL;
    if (!r) {
        goto bad;
    }
    reg = &s->regs[R(a)];
    if (safety_kind(s) == TI_K3_SAFETY_PBIST && a != PBIST_PACT &&
        !(s->regs[R(PBIST_PACT)] & 1)) {
        return;     /* PACT 0: no access goes through */
    }
    if (safety_kind(s) == TI_K3_SAFETY_DCC) {
        dcc_sync(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    }
    if (safety_kind(s) == TI_K3_SAFETY_MCRC) {
        was_pwdn = mcrc_pwdn(s);
        if (a == MCRC_INTR) {
            s->regs[R(MCRC_INTS)] &= ~v;
            mcrc_update(s);
            return;
        }
    }
    v &= be;
    *reg = (*reg & ~(r->rw & be)) | (v & r->rw);
    *reg |= v & r->w1ts;
    *reg &= ~(v & r->w1tc);

    switch (safety_kind(s)) {
    case TI_K3_SAFETY_PBIST:
        if (a == PBIST_STR && (v & 1)) {
            pbist_run(s, true);
        } else if (a == PBIST_DLR && (v & 0x14) == 0x14) {
            /* DLR0_ROM | DLR_CAM0 starts the ROM-based test: TRM
             * 12.10.5.5.2.1 step 11, SDL_PBIST_start() */
            pbist_run(s, false);
        } else if (a == PBIST_PACT && !(v & 1)) {
            qemu_irq_lower(s->irq[0]);
        }
        break;
    case TI_K3_SAFETY_LBIST:
        /*
         * HW-VERIFY(safety): BIST_DONE and the done interrupt drop when
         * software clears bist_run (exit sequence step 1a); TI: TRM
         * 12.10.4.2.4.3 gives the exit writes, sheet 76 LBIST_STAT
         * BIST_DONE "LBIST is done" with no clear condition; check: on the
         * MCU R5F after TI's run sequence on MAIN R5F0's LBIST (CTRL_MMR0
         * 0x0010C000, partition 3 unlocked) with BIST_DONE set, write
         * LBIST_CTRL with bist_run (27:24) 0 and read LBIST_STAT (0x18):
         * bit 31 = 0 means the model is right
         */
        if (a == LBIST_CTRL) {
            lbist_ctrl_written(s);
        }
        /*
         * Sheet 76 *_LBIST_CTRL BIST_RESET "Reset LBIST macro" (MCU_LBIST:
         * "active low"); TRM 12.10.4.2.4.2 steps 3a-3c hold the macro in
         * reset (bist_reset 0) and release it (1) before step 3d's
         * bist_run Fh: a run starts only with bist_reset 1, so bist_run Fh
         * with bist_reset 0 leaves BIST_DONE 0 (no done interrupt), and
         * releasing bist_reset with bist_run still Fh starts it.
         * HW-VERIFY(safety): bist_run Fh written while bist_reset is 0
         * starts no run, the release of bist_reset with bist_run Fh starts
         * one, and bist_reset 0 after a run leaves BIST_DONE (exit step 1b
         * comes after 1a's bist_run 0); TI: only the step order and
         * "Reset LBIST macro", nothing on a run with the macro in reset;
         * check: on the MCU R5F, CTRL_MMR0 partition 3 unlocked, write
         * MAIN R5F2's LBIST_CTRL (0x0010C1A0) 0x0F00F000 after TI's steps
         * 1-2 and read LBIST_STAT (0x0010C1B8): bit 31 = 0 (and bit 15 = 0)
         * means the model is right; then write 0x8F00F000: bit 31 = 1
         */
        /*
         * Sheet 76 *_LBIST_CTRL BIST_RUN: "Starts LBIST if all bits are 1"
         * (TRM 12.10.4.2.4.2 step 3d writes Fh): a BIST_RUN of 1h-Eh
         * starts no run, so BIST_DONE stays 0.
         */
        lbist_irq(s);
        break;
    case TI_K3_SAFETY_DCC:
        dcc_written(s, a, v);
        break;
    case TI_K3_SAFETY_MCRC:
        if (a == MCRC_CTRL0) {
            for (n = 1; n <= 4; n++) {
                if (v & (1u << (8 * (n - 1)))) {    /* PSA_SWREn */
                    s->regs[R(MCRC_CH(n) + MCRC_PSA_SIGREG)] = 0;
                    s->regs[R(MCRC_CH(n) + MCRC_PSA_SIGREG) + 1] = 0;
                    /* 12.10.3.2.10: the PSA software reset also clears
                     * the current sector register */
                    s->regs[R(MCRC_CH(n) + MCRC_CURSEC)] = 0;
                    mcrc_chan_restart(s, n);
                    s->mcrc[n - 1].fail_latched = false;
                }
            }
        } else if (a == MCRC_CTRL1) {
            mcrc_pwdn_set(s, was_pwdn);
        } else if (a == MCRC_CTRL2) {
            mcrc_modes(s);
        } else if (a >= MCRC_CH(1) && a < MCRC_CH(5) &&
                   (a & 0x38) == MCRC_CRC_REG) {
            s->mcrc[a / 0x40 - 1].crc_fresh = true;
        }
        mcrc_update(s);
        break;
    default:
        break;
    }
    return;
bad:
    qemu_log_mask(LOG_GUEST_ERROR, "%s: write of reserved offset 0x%"
                  HWADDR_PRIx " value 0x%" PRIx32 "\n",
                  object_get_canonical_path_component(OBJECT(s)), a, v);
}

static MemTxResult safety_read(void *opaque, hwaddr addr, uint64_t *data,
                               unsigned size, MemTxAttrs attrs)
{
    TIK3SafetyState *s = opaque;
    bool dbg = attrs.debug;

    if (size == 8) {
        *data = safety_read32(s, addr, dbg) |
                (uint64_t)safety_read32(s, addr + 4, dbg) << 32;
    } else {
        /*
         * an 8- or 16-bit read (safety_accepts): those byte lanes of the
         * 32-bit register; the core masks them. CRC_INT_OFFSET_REG's
         * offset is bits 7:0 (sheet 182: "Reading the offset register
         * automatically clears the respective interrupt flag"): a read
         * of lanes 1-3 does not see it and clears nothing.
         * HW-VERIFY(safety): a byte or halfword read of CRC_INT_OFFSET_REG that leaves out bits 7:0 (offset 0x31-0x33) reads 0 and clears no flag; only a read that returns the offset clears its flag; TI: sheet 182 CRC_INT_OFFSET_REG (field CRC 7:0, the rest reserved) and TRM 12.10.3.2.11.6 say a read clears the flag, sub-word reads are not described; check: NAVSS0_MCRC 0x31F70000 with channel 1's CRC fail flag set and enabled (STATUS 0x28 bit 1, INTS 0x18 bit 1): read the byte at 0x31F70031, then STATUS: bit 1 still set means the model is right
         */
        bool keep = dbg || (safety_kind(s) == TI_K3_SAFETY_MCRC &&
                            (addr & ~3ull) == MCRC_INT_OFFSET && (addr & 3));

        *data = safety_read32(s, addr & ~3ull, keep) >> (addr & 3) * 8;
    }
    return MEMTX_OK;
}

static MemTxResult safety_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size, MemTxAttrs attrs)
{
    TIK3SafetyState *s = opaque;
    unsigned sh;
    bool hi;
    int n = safety_kind(s) == TI_K3_SAFETY_MCRC ?
            mcrc_psa_channel(addr, &hi) : 0;

    if (n) {
        /* one data pattern of 1, 2, 4 or 8 bytes (SDL's 64-bit write) */
        sh = (addr & 7) * 8;
        mcrc_psa_write(s, n, val << sh, MAKE_64BIT_MASK(sh, size * 8));
        return MEMTX_OK;
    }
    if (size == 8) {
        safety_write32(s, addr, val, UINT32_MAX);
        safety_write32(s, addr + 4, val >> 32, UINT32_MAX);
    } else {
        /* a byte or halfword write (MCRC only) changes its lanes only */
        sh = (addr & 3) * 8;
        safety_write32(s, addr & ~3ull, val << sh,
                       MAKE_64BIT_MASK(sh, size * 8));
    }
    return MEMTX_OK;
}

static bool safety_accepts(void *opaque, hwaddr addr, unsigned size,
                           bool is_write, MemTxAttrs attrs)
{
    TIK3SafetyState *s = opaque;

    /*
     * The MCRC takes byte, halfword, word and doubleword accesses: TI:
     * 12.10.3.2.4 (PSA_SIGREG), 12.10.3.2.6 (CRC_REG), 12.10.3.2.11.7
     * (a channel is restarted by byte writes of CTRL0 / CTRL2).
     * HW-VERIFY(safety): every other MCRC register also takes byte and
     * halfword accesses as its byte lanes (a narrow write changes and acts
     * on its lanes only); TI: silent beyond those three sections; check:
     * NAVSS0_MCRC 0x31F70000, write 00020304h to PCOUNT1 (0x40), a byte
     * AAh to 0x41: reading 0x40 = 0002AA04h means the model is right
     */
    if (safety_kind(s) == TI_K3_SAFETY_MCRC) {
        return true;
    }
    /*
     * HW-VERIFY(safety): an ECC aggregator answers an 8- or 16-bit read with those byte lanes of the 32-bit register (no side effect beyond a 32-bit read's) and drops a sub-word write (logged as an invalid access); PBIST/LBIST/DCC take 32/64-bit accesses only; TI: silent (TRM 12.10.6.3 ECC Aggregator Registers and the workbook's ECC_AGGR sheets give 32-bit registers, no access-width rule, TI's CSL uses 32-bit accesses); check: on an EVM read MCU_MCAN0's aggregator ECC_REV at 0x40700000 with 32-, 16- (0x40700002) and 8-bit (0x40700001) loads: the slices of the 32-bit value mean the model is right, 0 or a bus error means sub-word reads are not supported
     */
    if (size < 4) {
        return !is_write && safety_kind(s) == TI_K3_SAFETY_ECC;
    }
    return true;
}

static const MemoryRegionOps safety_ops = {
    .read_with_attrs = safety_read,
    .write_with_attrs = safety_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.accepts = safety_accepts,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

static void safety_table(TIK3SafetyState *s, const TIK3SafetyReg **t,
                         unsigned *n)
{
    switch (safety_kind(s)) {
    case TI_K3_SAFETY_PBIST:
        *t = ti_k3_pbist_regs, *n = ARRAY_SIZE(ti_k3_pbist_regs);
        break;
    case TI_K3_SAFETY_LBIST:
        *t = ti_k3_lbist_regs, *n = ARRAY_SIZE(ti_k3_lbist_regs);
        break;
    case TI_K3_SAFETY_DCC:
        *t = ti_k3_dcc_regs, *n = ARRAY_SIZE(ti_k3_dcc_regs);
        break;
    case TI_K3_SAFETY_MCRC:
        *t = ti_k3_mcrc_regs, *n = ARRAY_SIZE(ti_k3_mcrc_regs);
        break;
    default:
        *t = NULL, *n = 0;
        break;
    }
}

static void safety_reset_hold(Object *obj, ResetType type)
{
    TIK3SafetyState *s = TI_K3_SAFETY(obj);
    const TIK3SafetyReg *t;
    unsigned n;

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->wrap, 0, sizeof(s->wrap));
    safety_table(s, &t, &n);
    for (unsigned i = 0; i < n; i++) {
        s->regs[R(t[i].off)] = t[i].reset;
    }
    if (safety_kind(s) == TI_K3_SAFETY_PBIST) {
        /* the instance's sheet: "scr-reset" (see pbist_init) */
        s->regs[R(PBIST_SCR)] = (uint32_t)s->pbist_scr_reset;
        s->regs[R(PBIST_SCR + 4)] = (uint32_t)(s->pbist_scr_reset >> 32);
    }
    s->unimp_logged = false;
    for (int i = 0; i < TI_K3_SAFETY_IRQS; i++) {
        qemu_irq_lower(s->irq[i]);
    }
    if (s->timer) {
        timer_del(s->timer);
    }
    s->dcc_run = false;
    s->dcc_t0 = 0;
    memset(s->dcc_hz, 0, sizeof(s->dcc_hz));
    memset(s->dcc_seed, 0, sizeof(s->dcc_seed));
    memset(s->dcc_cnt, 0, sizeof(s->dcc_cnt));
    memset(s->dcc_fifo, 0, sizeof(s->dcc_fifo));
    memset(s->dcc_fifo_rd, 0, sizeof(s->dcc_fifo_rd));
    memset(s->dcc_fifo_num, 0, sizeof(s->dcc_fifo_num));
    memset(s->mcrc, 0, sizeof(s->mcrc));
    memset(s->ecc_cnt, 0, sizeof(s->ecc_cnt));
    memset(s->ecc_sw_pend, 0, sizeof(s->ecc_sw_pend));
    s->svbus_data = 0;
    s->lbist_end = 0;
    if (safety_kind(s) == TI_K3_SAFETY_ECC) {
        for (uint32_t r = 0; r < MIN(s->num_rams, TI_K3_ECC_MAX_RAMS); r++) {
            const TIK3EccEndpoint *e = ecc_ep(s, r);

            /* TRM 12.10.6.3.2 (187h, inject only 181h), 12.10.6.3.9 (2h) */
            s->wrap[r][EW(ECC_WRAP_CTRL)] = e->edc ? 0x2 :
                                            e->inject_only ? 0x181 : 0x187;
            if (s->ecc_stale[r]) {
                bitmap_zero(s->ecc_stale[r],
                            DIV_ROUND_UP(memory_region_size(s->ecc_ram[r]),
                                         ecc_row_bytes(s, r)));
                s->ecc_stale_rows[r] = 0;
            }
            ecc_trap_update(s, r);
        }
    }
}

static void safety_realize(DeviceState *dev, Error **errp)
{
    TIK3SafetyState *s = TI_K3_SAFETY(dev);
    const TIK3SafetyReg *t;
    unsigned n;

    safety_table(s, &t, &n);
    for (unsigned i = 0; i < n; i++) {
        s->map[R(t[i].off)] = &t[i];
    }
    if (safety_kind(s) == TI_K3_SAFETY_DCC) {
        s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dcc_timer_cb, s);
    } else if (safety_kind(s) == TI_K3_SAFETY_MCRC) {
        s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mcrc_timer_cb, s);
    } else if (safety_kind(s) == TI_K3_SAFETY_LBIST) {
        s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, lbist_timer_cb, s);
    }
    if (safety_kind(s) != TI_K3_SAFETY_ECC) {
        return;
    }
    for (unsigned i = 0; s->ep_table && i < ARRAY_SIZE(ti_k3_ecc_ep_tables);
         i++) {
        if (!strcmp(s->ep_table, ti_k3_ecc_ep_tables[i].name)) {
            s->ep = ti_k3_ecc_ep_tables[i].ep;
            s->ep_num = ti_k3_ecc_ep_tables[i].num;
        }
    }
    if (s->ep_table && !s->ep) {
        error_setg(errp, "ti-k3-ecc-aggr: no endpoint table '%s'",
                   s->ep_table);
        return;
    }
    if (s->ecc_info >= 0 && s->ecc_info < (int)ti_k3_ecc_aggr_info_num) {
        const TIK3EccAggrInfo *e = &ti_k3_ecc_aggr_info[s->ecc_info];

        s->num_rams = e->num_rams;
        s->rev = e->rev;
        s->nwords = e->nwords;
        memcpy(s->sec_valid, e->sec, sizeof(s->sec_valid));
        memcpy(s->ded_valid, e->ded, sizeof(s->ded_valid));
        if (s->ep && s->ep_num != s->num_rams) {
            error_setg(errp, "ti-k3-ecc-aggr: endpoint table '%s' has %u "
                       "endpoints, NUM_RAMS is %u", s->ep_table, s->ep_num,
                       s->num_rams);
        }
        return;
    }
    if (s->ep && s->ep_num != s->num_rams) {
        error_setg(errp, "ti-k3-ecc-aggr: endpoint table '%s' has %u "
                   "endpoints, NUM_RAMS is %u", s->ep_table, s->ep_num,
                   s->num_rams);
        return;
    }
    /* no sheet row: one status bit per RAM (the R5F cores' instances) */
    s->nwords = MIN(DIV_ROUND_UP(s->num_rams, 32), TI_K3_ECC_MAX_STATUS);
    for (uint32_t i = 0; i < s->nwords; i++) {
        uint32_t left = s->num_rams - 32 * i;

        s->sec_valid[i] = s->ded_valid[i] =
            left >= 32 ? 0xffffffff : (1u << left) - 1;
    }
}

static void safety_init(Object *obj)
{
    TIK3SafetyState *s = TI_K3_SAFETY(obj);
    uint32_t size = TI_K3_SAFETY_GET_CLASS(obj)->size;

    memory_region_init_io(&s->mmio, obj, &safety_ops, s,
                          object_get_typename(obj), size);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    for (int i = 0; i < TI_K3_SAFETY_IRQS; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq[i]);
    }
}

static void pbist_init(Object *obj)
{
    TIK3SafetyState *s = TI_K3_SAFETY(obj);

    /*
     * Test input (no register of TI's injects a memory fault): bit n set,
     * RAM group n (RINFO bit n) has a permanent fault that a ROM-based run
     * selecting it detects. Kept over a reset.
     */
    object_property_add_uint64_ptr(obj, "test-fault-groups", &s->pbist_faults,
                                   OBJ_PROP_FLAG_READWRITE);
    /*
     * SCR's reset (64 bits, 0x170 low word): sheet 216 (PBIST0-15, MCU
     * PBIST0-2) gives SCR7..SCR0 FEh DCh BAh 98h 76h 54h 32h 10h, sheet 57
     * (the compute cluster's 13 PBISTs) 76h 54h 32h 10h FEh DCh BAh 98h;
     * the SoC sets the compute cluster's.
     */
    s->pbist_scr_reset = PBIST_SCR_RESET;
    object_property_add_uint64_ptr(obj, "scr-reset", &s->pbist_scr_reset,
                                   OBJ_PROP_FLAG_READWRITE);
}

static const Property safety_props[] = {
    DEFINE_PROP_UINT32("misr", TIK3SafetyState, misr, 0),
    /* LBIST: virtual ns from bist_run Fh to BIST_DONE (HW-VERIFY above) */
    DEFINE_PROP_UINT32("lbist-run-ns", TIK3SafetyState, lbist_run_ns, 10000),
    DEFINE_PROP_UINT32("num-rams", TIK3SafetyState, num_rams, 0),
    DEFINE_PROP_UINT32("rev", TIK3SafetyState, rev, 0x66a02a01),
    DEFINE_PROP_INT32("ecc-info", TIK3SafetyState, ecc_info, -1),
    DEFINE_PROP_STRING("ecc-endpoints", TIK3SafetyState, ep_table),
    /* ECC aggregator: its RAM wrappers run in write-through mode */
    DEFINE_PROP_BOOL("write-through", TIK3SafetyState, ecc_write_through,
                     false),
    /* MCRC FICLK; the timeout counters count FICLK / 64 */
    DEFINE_PROP_UINT32("clock-hz", TIK3SafetyState, mcrc_hz, 125000000),
};

static int safety_post_load(void *opaque, int version_id)
{
    TIK3SafetyState *s = opaque;

    if (safety_kind(s) == TI_K3_SAFETY_ECC) {
        for (uint32_t r = 0; r < MIN(s->num_rams, TI_K3_ECC_MAX_RAMS); r++) {
            ecc_trap_update(s, r);
        }
    } else if (safety_kind(s) == TI_K3_SAFETY_DCC) {
        dcc_timer_arm(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    } else if (safety_kind(s) == TI_K3_SAFETY_MCRC) {
        mcrc_timer_arm(s);
    } else if (safety_kind(s) == TI_K3_SAFETY_LBIST &&
               (s->regs[R(LBIST_STAT)] & LBIST_STAT_RUNNING)) {
        timer_mod(s->timer, s->lbist_end);
    }
    return 0;
}

static const VMStateDescription vmstate_ti_k3_mcrc_chan = {
    .name = "ti-k3-mcrc-chan",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pat_left, TIK3McrcChan),
        VMSTATE_UINT32(sec_cnt, TIK3McrcChan),
        VMSTATE_UINT8(mode, TIK3McrcChan),
        VMSTATE_BOOL(busy, TIK3McrcChan),
        VMSTATE_BOOL(crc_fresh, TIK3McrcChan),
        VMSTATE_BOOL(cursec_read, TIK3McrcChan),
        VMSTATE_BOOL(fail_latched, TIK3McrcChan),
        VMSTATE_BOOL(secsig_unread, TIK3McrcChan),
        VMSTATE_UINT8(tmo_phase, TIK3McrcChan),
        VMSTATE_INT64(tmo_deadline, TIK3McrcChan),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_safety = {
    .name = TYPE_TI_K3_SAFETY,
    .version_id = 6,
    .minimum_version_id = 3,
    .post_load = safety_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIK3SafetyState, TI_K3_SAFETY_WORDS),
        VMSTATE_UINT32_2DARRAY(wrap, TIK3SafetyState, TI_K3_ECC_MAX_RAMS,
                               TI_K3_ECC_WRAP_WORDS),
        VMSTATE_BOOL(unimp_logged, TIK3SafetyState),
        VMSTATE_UINT8_2DARRAY(ecc_cnt, TIK3SafetyState, TI_K3_ECC_MAX_RAMS, 4),
        VMSTATE_UINT32(svbus_data, TIK3SafetyState),
        VMSTATE_UINT32_2DARRAY_V(ecc_sw_pend, TIK3SafetyState, 2,
                                 TI_K3_ECC_MAX_STATUS, 4),
        VMSTATE_BOOL(dcc_run, TIK3SafetyState),
        VMSTATE_INT64(dcc_t0, TIK3SafetyState),
        VMSTATE_UINT64_ARRAY(dcc_hz, TIK3SafetyState, 2),
        VMSTATE_UINT32_ARRAY(dcc_seed, TIK3SafetyState, 3),
        VMSTATE_UINT32_ARRAY(dcc_cnt, TIK3SafetyState, 3),
        VMSTATE_UINT32_2DARRAY(dcc_fifo, TIK3SafetyState, 3,
                               TI_K3_DCC_FIFO_DEPTH),
        VMSTATE_UINT8_ARRAY(dcc_fifo_rd, TIK3SafetyState, 3),
        VMSTATE_UINT8_ARRAY(dcc_fifo_num, TIK3SafetyState, 3),
        VMSTATE_STRUCT_ARRAY(mcrc, TIK3SafetyState, TI_K3_MCRC_CHANNELS, 1,
                             vmstate_ti_k3_mcrc_chan, TIK3McrcChan),
        VMSTATE_INT64_V(lbist_end, TIK3SafetyState, 5),
        VMSTATE_INT64_V(mcrc_pwdn_t0, TIK3SafetyState, 6),
        VMSTATE_END_OF_LIST()
    },
};

static void safety_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = safety_realize;
    dc->vmsd = &vmstate_ti_k3_safety;
    dc->desc = "TI K3 safety block (PBIST, LBIST, DCC, MCRC, ECC aggregator)";
    device_class_set_props(dc, safety_props);
    rc->phases.hold = safety_reset_hold;
}
typedef struct {
    TIK3SafetyKind kind;
    uint32_t size;
} SafetyKindInfo;

static void safety_kind_class_init(ObjectClass *oc, const void *data)
{
    TIK3SafetyClass *sc = TI_K3_SAFETY_CLASS(oc);
    const SafetyKindInfo *k = data;

    sc->kind = k->kind;
    sc->size = k->size;
}

static const SafetyKindInfo safety_kinds[] = {
    { TI_K3_SAFETY_PBIST, 0x400 },
    { TI_K3_SAFETY_LBIST, LBIST_SIZE },
    { TI_K3_SAFETY_DCC, 0x400 },
    { TI_K3_SAFETY_MCRC, 0x400 },
    { TI_K3_SAFETY_ECC, 0x400 },
};

static const TypeInfo safety_types[] = {
    {
        .name = TYPE_TI_K3_SAFETY,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3SafetyState),
        .instance_init = safety_init,
        .class_size = sizeof(TIK3SafetyClass),
        .class_init = safety_class_init,
        .abstract = true,
    },
    {
        .name = TYPE_TI_K3_PBIST, .parent = TYPE_TI_K3_SAFETY,
        .instance_init = pbist_init,
        .class_init = safety_kind_class_init, .class_data = &safety_kinds[0],
    },
    {
        .name = TYPE_TI_K3_LBIST, .parent = TYPE_TI_K3_SAFETY,
        .class_init = safety_kind_class_init, .class_data = &safety_kinds[1],
    },
    {
        .name = TYPE_TI_K3_DCC, .parent = TYPE_TI_K3_SAFETY,
        .class_init = safety_kind_class_init, .class_data = &safety_kinds[2],
    },
    {
        .name = TYPE_TI_K3_MCRC, .parent = TYPE_TI_K3_SAFETY,
        .class_init = safety_kind_class_init, .class_data = &safety_kinds[3],
    },
    {
        .name = TYPE_TI_K3_ECC_AGGR, .parent = TYPE_TI_K3_SAFETY,
        .class_init = safety_kind_class_init, .class_data = &safety_kinds[4],
    },
};

DEFINE_TYPES(safety_types)
