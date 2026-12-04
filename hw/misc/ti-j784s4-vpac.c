/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI J784S4 VPAC (Vision Pre-processing Accelerator) configuration space:
 * VPAC0 at 0x03800000, VPAC1 at 0x03C00000, 2 MiB each (TRM SPRUJ52E 6.7,
 * memory map Table 2-1).
 *
 * Every register of the window (VPAC top, CTSET2, INTD, HTS, LDC0, MSC,
 * NF, VISS0 with their LSEs, LUT and RAM windows) comes from TI's register
 * workbook J784S4_Registers_Public_20250808 sheet 248_VPAC0, generated
 * into ti-j784s4-vpac-regs.c.inc: reset
 * value, R/W bits stored, R/W1TC bits cleared by a 1, R/W1TS bits set by
 * a 1, W bits read as 0, R and reserved bits not writable.  Not in this
 * window: the UTC DRUs (+0x200000, +0x300000), the ECC aggregators
 * (0x02A6xxxx) and the DMSC-side firewalls and ISCs.
 *
 * Behaviour on top of the sheet (docs/j784s4/blocks/vpac/model.md):
 * - CTSET2, INTD vectors, HTS hardware pipeline enable and debug halt:
 *   ti-j784s4-vpac-top.c.inc.
 * - INTD (TRM 6.7.2.4): per output line VPAC_LEVEL_OUT_n (n 0-5) a level
 *   and a pulse register set of eight 32-bit groups; ENABLE / ENABLE_CLR
 *   and STATUS / STATUS_CLR are set and clear views of one register;
 *   an event latches into STATUS of every set and line that has it
 *   enabled; the level inputs SPARE_PEND_0/1_LEVEL (named GPIO in
 *   "hts-spare-pend", the spare schedulers' external host) set STATUS
 *   while high, whatever STATUS_CLR writes; their one-cycle PULSE twins
 *   (bits 16/18, level inputs per sheet 248) never show; line n is the OR of
 *   STATUS & ENABLE of both sets.
 * - HTS run-to-done: PIPE_EN 0 -> 1 of PIPELINE_CONTROL_p starts pipeline
 *   p; after frame-ns of simulated time its schedulers (SCH_EN, PIPELINE_NUM
 *   p) finish: TDONE_COUNT, producer COUNT preload/postload (on the
 *   pattern adapter's PA_PSCOUNT with PA_ENABLE and PA_BUF_CNTL), STATE idle,
 *   LDC BUSY / LDC_EN, the accelerators' frame-done events, PIPE_DONE_p
 *   and PIPE_EN back to 0.  No pixel is read, computed or written.
 * - HTS scheduler enabled late: SCH_EN 0 -> 1 of a scheduler whose
 *   PIPELINE_NUM names an active pipeline starts it as PIPE_EN would
 *   have (STATE running, COUNT_PRELOAD of its PROD_EN sockets); a
 *   rewrite of an enabled scheduler reloads nothing.
 * - HTS spare schedulers 0/1 (HWA12/HWA13, the external host's): while
 *   one runs in a pipeline its external channel start (named GPIO out
 *   "hts-spare-start") is high, from its start (PIPE_EN, or SCH_EN of a
 *   late joiner) to the pipeline's done; with SCHEDULER_CONTROL
 *   START_LOOP_BACK the start loops back onto done and the line stays low.
 * - HTS PROD_DEC (HWA12/HWA13 PROD0_CONTROL bit 30, write-only): a 1
 *   takes BUF_CONTROL COUNT_DEC off the socket's COUNT at once, not
 *   below 0; SET_PEND (CONS0_CONTROL bit 30) is stored nowhere.
 * - HTS block pend: an HWA scheduler's producer socket with
 *   BLOCK_PEND_EN reads BLOCK_PEND_STATUS 1 after its pipeline's end and
 *   counts no task done until software or, with BLOCK_PEND_AUTOCLR_EN, the
 *   hts event HTS_EVENT_GEN[BLOCK_PEND_CLRSELECT] selects (hwa_init,
 *   hwa_eop, pipeline_eop) clears it.
 * - While a pipeline runs, a UTC channel's LOCALOUT (TR end) is a task
 *   done of the DMA scheduler whose DMA_CHANNEL_NO names it: TDONE_COUNT
 *   and the producer COUNT (up to DEPTH) count it (vpac_utc_local_in).
 * - An accelerator of the pipeline that is gated (VPAC ENABLE bit clear,
 *   LDC_EN or MSC_ENABLE clear) or a scheduler with PAUSE holds the
 *   pipeline; its HTS watchdog (WDTIMER_EN) fires after 64K / 128K MAIN_CLK
 *   cycles (WDTIMER_STATUS, WATCHDOGTIMER_ERR event). Once software
 *   releases it (enables the block, clears PAUSE) it finishes frame-ns
 *   later, whatever else is written meanwhile.
 * - VISS GLBCE: GLBCECONFIG.GLBCE_PCLKFREE rising with VISS_CNTL.GLBCE_EN
 *   runs the GLBCE filter on the free clock: GLBCE_INT_STAT FILT_START and
 *   FILT_DONE, INTD events 0.9 and 0.10; FREEPCLK_CFG.PCLKFREE_STATE
 *   follows PCLKFREE_EN.
 * - ECC of the LUT RAMs: a VBUSP read of an LDC DUALY/DUALC LUT or a VISS
 *   RAWFE LUT window (PWL LUT1-3, WDR, DPC, LSC, H3A) reads the rows of the
 *   RAMs of appendix sheet 9 behind it; the SoC hands each read to the
 *   RAM's ECC wrapper (ti_vpac_set_ecc_read()), so an injection armed in
 *   the LDC or VISS ECC aggregator is seen there (vpac_ecc_luts[]).
 * - The rest of the VISS0 window (access widths, GLBCE bypass, the
 *   configuration-error, debug and H3A events of a VISS frame, LSE idle
 *   status): ti-j784s4-vpac-viss.c.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bitops.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j784s4-vpac.h"
#include "ti-j784s4-vpac-viss.h"
#include "trace.h"
#include "ti-j784s4-vpac-ldc.h"

typedef struct TIVpacRegDesc {
    uint32_t off;
    uint32_t reset;
    uint32_t rw;        /* R/W: stored */
    uint32_t w1c;       /* R/W1TC: a 1 clears */
    uint32_t w1s;       /* R/W1TS: a 1 sets */
    uint32_t wo;        /* W: reads 0 */
    uint32_t ro;        /* R: the model's state */
    uint32_t stride;
    uint32_t count;
    uint32_t stride2;
    uint32_t count2;
} TIVpacRegDesc;

typedef struct TIVpacHtsSched {
    uint8_t dma;        /* 0 HWAn, 1 DMAn */
    uint16_t num;
    uint32_t ctl;       /* SCHEDULER_CONTROL */
    uint32_t hop;       /* HOP, 0: none */
    uint8_t nprod;
    uint32_t prod_ctl[12];
    uint32_t prod_cnt[12];
    uint16_t pa;        /* sockets m with a pattern adapter: PAm_CONTROL at
                         * prod_ctl[m] + 0xc, PAm_PRODCOUNT at + 0x10 */
} TIVpacHtsSched;

#include "ti-j784s4-vpac-regs.c.inc"

QEMU_BUILD_BUG_ON(TI_VPAC_NWORDS != TI_VPAC_NWORDS_GEN);

/*
 * Offsets in the window and fields (sheet 248_VPAC0; the same rows are in
 * ti-j784s4-vpac-regs.c.inc).
 */
#define VPAC_TOP_ENABLE         0x000004
#define   TOP_VISS0_ENABLE      BIT(0)
#define   TOP_LDC0_ENABLE       BIT(2)
#define   TOP_MSC_ENABLE        BIT(4)
#define   TOP_NF_ENABLE         BIT(5)
#define INTD_BASE               0x004000
#define INTD_END                0x005000
#define INTD_ENABLE(set, n, k)  (0x004100 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_STATUS(set, n, k)  (0x004500 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_VIEW           0x200   /* ENABLE_CLR, STATUS_CLR */
#define HTS_PIPELINE_CONTROL(p) (0x010000 + (p) * 4)
#define   PIPE_EN               BIT(0)
#define   SCH_EN                BIT(0)
#define   SCH_PAUSE             BIT(6)
#define   SCH_START_LOOP_BACK   BIT(23) /* HWA12-21, 26, 27 */
#define   SCH_CHANNEL_LINK_EN   BIT(25) /* HWA12-21, 26, 27 */
#define   SCH_STATE_SHIFT       7
#define   SCH_STATE_MASK        (0xfu << 7)
#define   SCH_DMA_CH_SHIFT      13      /* DMA schedulers: DMA_CHANNEL_NO */
#define   SCH_DMA_CH_LEN        8
#define   HOP_HOP               BIT(0)
#define   HOP_TDONE_COUNT_EN    BIT(16)
#define   PROD_EN               BIT(0)
#define   PROD_SKIP_PEND_EN     BIT(17) /* HWA12-21, 26, 27 */
#define   PROD_BLOCK_PEND_EN    BIT(15) /* HWA schedulers */
#define   PROD_BLOCK_PEND_STATUS BIT(14)
#define   PROD_BLOCK_CLRSEL_SHIFT 11
#define   PROD_BLOCK_AUTOCLR_EN BIT(10)
#define HTS_EVENT_GEN(k)        (0x010054 + (k) * 4)
#define HTS_NUM_EVENT_GEN       8
/* the hts_event bus EVENT_GENk.EVT_SELECT indexes (sheet 248 HTS_EVENT_GEN0) */
#define HTS_EVT_HWA_INIT(n)     (n)
#define HTS_EVT_HWA_EOP(n)      (11 + (n))
#define HTS_EVT_PIPE_EOP(p)     (24 + (p))
#define HTS_SKIP_CONTROL(ctl)   ((ctl) + 0x10)  /* HWA0/1, 12-21, 26, 27 */
#define HTS_CHANNEL_COUNT_SET(ctl, k) ((ctl) + 0x20 + (k) * 4) /* HWA12-27 */
#define HTS_PA_CONTROL(pc)      ((pc) + 0xc)
#define   PA_ENABLE             BIT(0)
#define   PA_BUF_CNTL           BIT(2)
#define HTS_PA_PRODCOUNT(pc)    ((pc) + 0x10)
#define   PA_PSCOUNT_SHIFT      6
#define   PA_PSCOUNT_LEN        10
#define PROD_BUF_CONTROL(ctl)   ((ctl) + 4)     /* after PRODn_CONTROL */
#define   BUF_DEPTH_LEN         13
#define   WDT_EN                BIT(0)
#define   WDT_STATUS            BIT(1)
#define   WDT_MODE              BIT(2)
#define HTS_WDTIMER(ctl)        ((ctl) + 8)     /* HWA0-8 */
#define HTS_BW_LIMITER(ctl)     ((ctl) + 0xc)   /* HWA0-8 */
#define   BW_LIMITER_EN         BIT(0)
#define   BW_TOKEN_SHIFT        1
#define   BW_TOKEN_LEN          4
#define   BW_CYCLE_SHIFT        8
#define   BW_CYCLE_LEN          15
#define LDC_CTRL                0x020008
#define   LDC_EN                BIT(0)
#define   LDC_BUSY              BIT(2)
#define LDC_CFG                 0x02000c
#define   LDC_CNTU_MODE         BIT(2)
#define MSC_CONTROL             0x0c0004
#define   MSC_ENABLE            BIT(0)
#define VISS_CNTL               0x100010
#define   VISS_GLBCE_EN         BIT(0)
#define VISS_FREEPCLK_CFG       0x100014
#define   PCLKFREE_EN           BIT(0)
#define   PCLKFREE_STATE        BIT(1)
#define VISS_GLBCECONFIG        0x100100
#define   GLBCE_PCLKFREE        BIT(0)
#define VISS_GLBCE_INT_STAT     0x100108
#define   GLBCE_FILT_START      BIT(2)
#define   GLBCE_FILT_DONE       BIT(3)

/* INTD event groups and bits (Table 6-119 ff., sheet 248 ENABLE_REG_*) */
#define EV_VISS                 0
#define   EV_GLBCE_FILT_START   9
#define   EV_GLBCE_FILT_DONE    10
#define   EV_VISS_LSE_FR_DONE   20
#define EV_LDC                  1
#define   EV_LDC_FR_DONE        6
#define EV_MSC_NF               2
#define EV_HTS                  3
#define   EV_PIPE_DONE(p)       (p)
#define   EV_SPARE_PEND_PULSE(i) (16 + 2 * (i))
#define   EV_SPARE_PEND_LEVEL(i) (17 + 2 * (i))
#define   EV_HTS_LEVELS         (BIT(17) | BIT(19))

#define VPAC_STATE_RUNNING      1

/* The HWAs with an accelerator behind them (TRM 6.7.2.8 Table 6-128) */
typedef struct TIVpacHwa {
    uint8_t hwa;
    uint8_t done_grp;
    uint8_t done_bit;
    uint8_t tdone_bit;  /* group 3 */
    uint8_t wdt_bit;    /* group 3 */
} TIVpacHwa;

static const TIVpacHwa vpac_hwas[] = {
    { 0, EV_VISS, EV_VISS_LSE_FR_DONE, 7, 20 },    /* VISS0 */
    { 2, EV_LDC, EV_LDC_FR_DONE, 9, 22 },          /* LDC0 */
    { 4, EV_MSC_NF, 0, 11, 24 },                   /* MSC thread 0 */
    { 5, EV_MSC_NF, 1, 12, 25 },                   /* MSC thread 1 */
    { 6, EV_MSC_NF, 8, 13, 26 },                   /* NF */
};

/* Every word of the window, sorted by offset: index into vals[] */
typedef struct TIVpacWord {
    uint32_t off;
    uint32_t reg;
} TIVpacWord;

static TIVpacWord *vpac_words;

static int vpac_word_cmp(const void *a, const void *b)
{
    const TIVpacWord *x = a, *y = b;

    return x->off < y->off ? -1 : x->off > y->off;
}

static void vpac_words_init(void)
{
    unsigned n = 0;

    if (vpac_words) {
        return;
    }
    vpac_words = g_new(TIVpacWord, TI_VPAC_NWORDS);
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_regs); i++) {
        const TIVpacRegDesc *d = &ti_vpac_regs[i];

        for (unsigned j = 0; j < d->count; j++) {
            for (unsigned k = 0; k < d->count2; k++) {
                assert(n < TI_VPAC_NWORDS);
                vpac_words[n].off = d->off + j * d->stride + k * d->stride2;
                vpac_words[n].reg = i;
                n++;
            }
        }
    }
    assert(n == TI_VPAC_NWORDS);
    qsort(vpac_words, n, sizeof(*vpac_words), vpac_word_cmp);
}

static int vpac_find(hwaddr off)
{
    int lo = 0, hi = TI_VPAC_NWORDS - 1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;

        if (vpac_words[mid].off == off) {
            return mid;
        }
        if (vpac_words[mid].off < off) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

/* The value of the word at @off (a modelled offset) */
static uint32_t *vpac_reg(TIJ784S4VpacState *s, hwaddr off)
{
    int i = vpac_find(off);

    assert(i >= 0);
    return &s->vals[i];
}

uint32_t *ti_vpac_reg(TIJ784S4VpacState *s, hwaddr off)
{
    return vpac_reg(s, off);
}

#define V(off) (*vpac_reg(s, (off)))

static void vpac_link_restart(TIJ784S4VpacState *s, const TIVpacHtsSched *h);

/* ---- INTD ---------------------------------------------------------- */

static bool vpac_intd_clr_view(hwaddr off)
{
    return (off >= 0x004300 && off < 0x004480) ||
           (off >= 0x004700 && off < 0x004880);
}

/*
 * HW-VERIFY(vpac): the INTD takes the four HTS SPARE_PEND events (group 3 bits 16-19) as level inputs: the external host's pend of HTS spare scheduler n (named GPIO in "hts-spare-pend" n; nothing on the SoC drives it: no external host is modelled) holds SPARE_PEND_n_LEVEL (17 + 2n) in STATUS of every set and line that enables it while high, and SPARE_PEND_n_PULSE (16 + 2n), the HTS's one-cycle pulse on its rising edge, is never latched, so it shows in no STATUS and raises no line (a one-cycle level takes no simulated time); STATUS_CLR does nothing to bits 16-19; TI: sheet 248 gives STATUS bits 16-19 of both sets access R (the level-input form, unlike the R/W1TS pulse events) and STATUS_CLR bits 19:16 RESERVED in both sets, while TRM 6.7.2.4 says the SPARE_PEND events "can be both single pulse events and level events" and that a pulsed event's status stays pending until software clears it (which no register bit could do for bits 16/18); check: on an EVM enable 0x0380410C bits 16-19, let the external host of spare scheduler 0 signal pend, read 0x0380450C (bit 17 only, bit 16 clear, means the model is right), then write 0x0380470C = 0x30000 and read again
 */
static void vpac_intd_levels(TIJ784S4VpacState *s)
{
    uint32_t lv = 0;

    for (int i = 0; i < TI_VPAC_NUM_SPARE_PEND; i++) {
        if (s->spare_pend & BIT(i)) {
            lv |= BIT(EV_SPARE_PEND_LEVEL(i));
        }
    }
    for (int set = 0; set < 2; set++) {
        for (int n = 0; n < TI_VPAC_NUM_OUT; n++) {
            uint32_t *st = &V(INTD_STATUS(set, n, EV_HTS));

            *st = (*st & ~EV_HTS_LEVELS) |
                  (lv & V(INTD_ENABLE(set, n, EV_HTS)));
        }
    }
}

/*
 * HW-VERIFY(vpac): a 0 written to ENABLE_REG_LEVEL/PULSE_VPAC_OUT_n_k leaves the enable bit as it was (R/W1TS: only ENABLE_CLR clears it); TI: sheet 248 gives every ENABLE field R/W1TS and every ENABLE_CLR field R/W1TC, while TRM 6.7.2.4 says a 0 in that bit stops the module's event from raising the system interrupt; check: on an EVM write 0x03804104 = 0x40, then 0x03804104 = 0, read 0x03804104: 0x40 means the model is right
 * HW-VERIFY(vpac): EOI_REG EOI_VECTOR is plain storage (no event is re-sent and no line changes: the six VPAC lines are levels, VPAC_LEVEL_n_INTR) and INTR_VECTOR_REG (+0x14) reads 0; TI: sheet 248 "End of Interrupt Vector" and "Interrupt Vector Register" only, TRM 6.7.2.4 silent on both; check: on an EVM enable 0x0380410C bit 0, set 0x0380450C = 1 (line 0 high), write 0x03804010 = 0x60 and read it back (0x60), read 0x03804014 and the GIC pending state of SPI 200
 */
static void vpac_intd_update(TIJ784S4VpacState *s)
{
    vpac_intd_levels(s);
    for (int n = 0; n < TI_VPAC_NUM_OUT; n++) {
        uint32_t any = 0;

        for (int set = 0; set < 2; set++) {
            for (int k = 0; k < 8; k++) {
                any |= V(INTD_STATUS(set, n, k)) & V(INTD_ENABLE(set, n, k));
            }
        }
        qemu_set_irq(s->out[n], any != 0);
    }
}

/*
 * HW-VERIFY(vpac): an INTD event sets STATUS only in the sets and lines that have it enabled at that moment, in the level set as well as in the pulse set, and STATUS_CLR of either set clears it; TI: TRM 6.7.2.4 says STATUS captures events "that have been mapped" and that each line has separate level and pulse register sets for level and pulse inputs, with STATUS_CLR working only for pulse inputs, while TI PDK's VHWA driver enables, reads and clears the pulse events (PIPE_DONE, LDC, watchdog) through the LEVEL set (vhwa_m2mLdcIntr.c:196, 683-706); check: on an EVM run one PDK vhwa_ldc_test frame, then read STATUS_REG_LEVEL_VPAC_OUT_n_3 (0x03804500 + 0x20n + 0xC) and STATUS_REG_PULSE_VPAC_OUT_n_3 (0x038045CC + 0x20n): PIPE_DONE bit set in the level set and clearable by 0x0380470C + 0x20n means the model is right
 */
static void vpac_top_ctset_intd(TIJ784S4VpacState *s, int k, int bit);

static void vpac_intd_event(TIJ784S4VpacState *s, int k, int bit)
{
    trace_ti_vpac_event(s->instance, k, bit);
    vpac_top_ctset_intd(s, k, bit);
    for (int set = 0; set < 2; set++) {
        for (int n = 0; n < TI_VPAC_NUM_OUT; n++) {
            if (V(INTD_ENABLE(set, n, k)) & BIT(bit)) {
                V(INTD_STATUS(set, n, k)) |= BIT(bit);
            }
        }
    }
    vpac_intd_update(s);
}

static void vpac_spare_pend_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;
    bool was = s->spare_pend & BIT(n);

    s->spare_pend = deposit32(s->spare_pend, n, 1, level != 0);
    if (!was && level) {
        /* SPARE_PEND_n_PULSE: a one-cycle level input, never latched */
        trace_ti_vpac_event(s->instance, EV_HTS, EV_SPARE_PEND_PULSE(n));
    }
    vpac_intd_update(s);
}

static void vpac_intd_event_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;

    if (level) {
        vpac_intd_event(s, n / 32, n % 32);
    }
}

static int64_t vpac_frame_span_ns(TIJ784S4VpacState *s, int p);

#include "ti-j784s4-vpac-top.c.inc"

/* ---- HTS ------------------------------------------------------------ */

static bool vpac_sched_in(TIJ784S4VpacState *s, const TIVpacHtsSched *h,
                          int p)
{
    uint32_t c = V(h->ctl);

    return (c & SCH_EN) && extract32(c, 1, 3) == p;
}

/*
 * The tasks of scheduler @h in a frame of pipeline @p: its own
 * HOP_THREAD_COUNT as a head of pipe, else the largest of the pipeline's
 * heads (as vpac_pipe_finish stores TDONE_COUNT).
 */
static uint32_t vpac_sched_tasks(TIJ784S4VpacState *s,
                                 const TIVpacHtsSched *h, int p)
{
    uint32_t n = 0;

    if (h->hop && (V(h->hop) & HOP_HOP)) {
        return extract32(V(h->hop), 1, 13);
    }
    for (unsigned j = 0; j < ARRAY_SIZE(ti_vpac_hts_sched); j++) {
        const TIVpacHtsSched *g = &ti_vpac_hts_sched[j];

        if (g->hop && vpac_sched_in(s, g, p) && (V(g->hop) & HOP_HOP)) {
            n = MAX(n, extract32(V(g->hop), 1, 13));
        }
    }
    return n;
}

/*
 * How long a frame of pipeline @p runs: frame-ns, or longer where an HWA
 * scheduler of it (HWA0-8) has BW_LIMITER_EN: its tasks after the first
 * BW_TOKEN_COUNT start BW_CYCLE_COUNT VPAC cycles apart on average.
 * HW-VERIFY(vpac): with HWAn_BW_LIMITER BW_LIMITER_EN set, a frame of n tasks lasts at least (n - BW_TOKEN_COUNT) x BW_CYCLE_COUNT cycles of the VPAC MAIN_CLK (720 MHz): the token bucket starts full, holds BW_TOKEN_COUNT tokens and gains one every BW_CYCLE_COUNT cycles, a task start takes one; BW_CYCLE_COUNT 0 or n <= BW_TOKEN_COUNT limit nothing; TI: sheet 248 HWAn_BW_LIMITER "Processing unit level BW control", BW_CYCLE_COUNT "Average Cycle count between successive Task Start", BW_TOKEN_COUNT "Max Token count to create average BW", the bucket's start and refill are silent; check: on an EVM run a PDK vhwa_nf_test frame of 1080 lines with HWA6_BW_LIMITER (0x03810F4C) = 0x1C2001 (BW_CYCLE_COUNT 7200, no tokens) and time the pipeline done: about 10.8 ms means the model is right
 */
static int64_t vpac_frame_span_ns(TIJ784S4VpacState *s, int p)
{
    int64_t span = s->frame_ns;

    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];
        uint32_t bw, n, tok, cyc;

        if (h->dma || h->num > 8 || !vpac_sched_in(s, h, p)) {
            continue;
        }
        bw = V(HTS_BW_LIMITER(h->ctl));
        if (!(bw & BW_LIMITER_EN)) {
            continue;
        }
        n = vpac_sched_tasks(s, h, p);
        tok = extract32(bw, BW_TOKEN_SHIFT, BW_TOKEN_LEN);
        cyc = extract32(bw, BW_CYCLE_SHIFT, BW_CYCLE_LEN);
        if (n > tok) {
            span = MAX(span, (int64_t)muldiv64((uint64_t)(n - tok) * cyc,
                                               NANOSECONDS_PER_SECOND,
                                               s->clk_hz));
        }
    }
    return span;
}

static const TIVpacHtsSched *vpac_hwa_sched(int hwa)
{
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        if (!ti_vpac_hts_sched[i].dma && ti_vpac_hts_sched[i].num == hwa) {
            return &ti_vpac_hts_sched[i];
        }
    }
    return NULL;
}

static void vpac_set_state(TIJ784S4VpacState *s, const TIVpacHtsSched *h,
                           uint32_t state)
{
    V(h->ctl) = deposit32(V(h->ctl), SCH_STATE_SHIFT, 4, state);
}

/*
 * The external channel start of spare scheduler 0/1 (HWA12/HWA13, TRM
 * 6.7.2.8.5: "inserting external host") when @h starts (@run) or its
 * pipeline is done.
 *
 * HW-VERIFY(vpac): spare scheduler n's external channel start is a level held from its task start to the pipeline's done (no external host is modelled, so its task done is the pipeline's), and with START_LOOP_BACK (SCHEDULER_CONTROL bit 23) set at the start it is never asserted while the scheduler still starts, finishes and loads its counts as without; TI: sheet 248 HWA12/HWA13_SCHEDULER_CONTROL START_LOOP_BACK "loop back start onto done in same cycle w/o asserting external channel start", whether the start is a pulse or a level and how long the host holds its task are silent; check: on an EVM wire the spare scheduler 0 external start to a GPIO or the HTS debug events, set HWA12_SCHEDULER_CONTROL (0x03811D80) = 0x1001 on pipeline 0, PIPELINE_CONTROL_0 (0x03810000) = 1, see the start; repeat with 0x801001 and see none
 */
static void vpac_spare_start(TIJ784S4VpacState *s, const TIVpacHtsSched *h,
                             bool run)
{
    int n;

    if (h->dma || h->num < 12 || h->num > 13) {
        return;
    }
    n = h->num - 12;
    if (run && (V(h->ctl) & SCH_START_LOOP_BACK)) {
        trace_ti_vpac_pipe(s->instance, extract32(V(h->ctl), 1, 3),
                           "spare scheduler start looped back");
        return;
    }
    qemu_set_irq(s->spare_start[n], run);
}

/*
 * Producer socket @m of @h at a pipeline's start (@post false: COUNT_PRELOAD)
 * or end (@post true: COUNT_POSTLOAD). Without a pattern adapter, or with
 * PAm_CONTROL PA_ENABLE or PA_BUF_CNTL clear, the value goes to the socket's
 * PRODm_COUNT COUNT; with PA_ENABLE and PA_BUF_CNTL it goes to PAm_PRODCOUNT
 * PA_PSCOUNT instead (TRM sheet 248 PA_BUF_CNTL: "Apply threshold,
 * count_preload and count_postload on pattern adapter count").
 *
 * HW-VERIFY(vpac): with PA_ENABLE and PA_BUF_CNTL set, a producer socket's PRODm_COUNT COUNT keeps its value at the start and end of the pipeline and PAm_PRODCOUNT PA_PSCOUNT takes COUNT_PRELOAD at the start and COUNT_POSTLOAD at the end; with PA_BUF_CNTL clear PA_PSCOUNT keeps its value; TI: sheet 248 PAm_CONTROL PA_BUF_CNTL: 1 applies the threshold, count preload and count postload to the pattern adapter's count, 0 to the producer count, what the other count does is silent; check: on an EVM program HWA2 as TRM 6.7.2.13.4.2 (PROD4 COUNT_PRELOAD 2, COUNT_POSTLOAD 2, PA4 PA_BUF_CNTL 1, PA_ENABLE 1), run one PDK vhwa_ldc_test frame and read HWA2_PROD4_COUNT (0x038106A8) bits 31:19 and HWA2_PA4_PRODCOUNT (0x038106B0) bits 15:6
 */
static void vpac_prod_load(TIJ784S4VpacState *s, const TIVpacHtsSched *h,
                           int m, bool post)
{
    uint32_t c = V(h->prod_cnt[m]);
    uint32_t v = extract32(c, post ? 10 : 0, 9);

    if ((h->pa & BIT(m)) &&
        (V(HTS_PA_CONTROL(h->prod_ctl[m])) & (PA_ENABLE | PA_BUF_CNTL)) ==
        (PA_ENABLE | PA_BUF_CNTL)) {
        uint32_t *pp = vpac_reg(s, HTS_PA_PRODCOUNT(h->prod_ctl[m]));

        *pp = deposit32(*pp, PA_PSCOUNT_SHIFT, PA_PSCOUNT_LEN, v);
        return;
    }
    V(h->prod_cnt[m]) = deposit32(c, 19, 13, v);
}

#include "ti-j784s4-vpac-msc.c.inc"

/*
 * HW-VERIFY(vpac): the accelerator behind HWA0/2/4/5/6 runs only with its VPAC_REGS ENABLE bit set (VISS0 0, LDC0 2, MSC 4, NF 5) and, for LDC, CTRL.LDC_EN, for MSC, CONTROL.MSC_ENABLE; otherwise its tasks never end and the pipeline stays active (PIPE_EN 1) until software clears PIPE_EN or enables the block; TI: workbook sheet 248 ENABLE "disabled accelerator is clock-gated", LDC CTRL LDC_EN "starts LDC", MSC CONTROL MSC_ENABLE, what the HTS does with a gated accelerator is silent; check: on an EVM after a PDK vhwa_ldc_test frame clear LDC0_ENABLE (0x03800004 bit 2), submit one more frame and read PIPELINE_CONTROL_n (0x03810000 + 4n) after 1 ms: PIPE_EN still 1 means the model is right
 */
static bool vpac_hwa_runs(TIJ784S4VpacState *s, int hwa)
{
    uint32_t top = V(VPAC_TOP_ENABLE);

    switch (hwa) {
    case 0:
        return top & TOP_VISS0_ENABLE;
    case 2:
        return (top & TOP_LDC0_ENABLE) && (V(LDC_CTRL) & LDC_EN);
    case 4:
    case 5:
        return (top & TOP_MSC_ENABLE) && vpac_msc_thread_runs(s, hwa - 4);
    case 6:
        /* NF_CLK stopped once the NF acknowledged its clock stop request */
        return (top & TOP_NF_ENABLE) && !s->nf_cs_ack;
    }
    return true;
}

/* Why pipeline @p cannot finish: a gated HWA or a paused scheduler */
static bool vpac_pipe_held(TIJ784S4VpacState *s, int p)
{
    if (vpac_top_pipe_halted(s, p)) {
        return true;
    }
    if (vpac_sched_in(s, vpac_hwa_sched(0), p) && ti_vpac_viss_held(s)) {
        return true;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

        if (!vpac_sched_in(s, h, p)) {
            continue;
        }
        if (V(h->ctl) & SCH_PAUSE) {
            return true;
        }
        if (!h->dma && !vpac_hwa_runs(s, h->num)) {
            return true;
        }
    }
    return false;
}

#include "ti-j784s4-vpac-nf.c.inc"

/*
 * Block pend (sheet 248 HWAn_PRODm_CONTROL): a producer socket of an HWA
 * scheduler with PROD_EN and BLOCK_PEND_EN blocks its pend at the end of
 * the HWA's frame (eop): BLOCK_PEND_STATUS 1.  While it is 1 the socket's
 * COUNT takes no task done (vpac_utc_local_in).  Software clears it by
 * writing 0; with BLOCK_PEND_AUTOCLR_EN the internal HTS event that
 * HTS_EVENT_GEN[BLOCK_PEND_CLRSELECT] selects clears it: of the event bus
 * the model raises hwa_init[n] (index n) at a pipeline start and
 * hwa_eop[n] (11 + n) and pipeline_eop[p] (24 + p) at its end, for HWA0-8.
 * HW-VERIFY(vpac): BLOCK_PEND_STATUS is set at the end of the frame of the pipeline the HWA scheduler runs in, after that frame's own hwa_eop / pipeline_eop events were taken (so only another pipeline's event, the super pipeline's, or software clears it), and a blocked producer's COUNT does not rise on its task dones; TI: sheet 248 PRODm_CONTROL BLOCK_PEND_EN "block pend at the end of hwa eop", BLOCK_PEND_STATUS "block pend status", BLOCK_PEND_AUTOCLR_EN and BLOCK_PEND_CLRSELECT "hts_event_gen[block_pend_clrselect] will be used to clear blocked pend in super pipeline", HTS_EVENT_GEN0 the event bus "3'b0,pipeline_eop[6:0],1'b0,start_frame_evt,2'b0,hwa_eop[8:0],2'b0,hwa_init[8:0]"; the order of set and clear at one eop, what a blocked pend does to COUNT and start_frame_evt are silent; check: on an EVM set HWA14_PROD0_CONTROL (0x03812360) = 0x9401 (CLRSELECT 2), HTS_EVENT_GEN2 (0x0381005C) = 26 (pipeline_eop[2]), run pipeline 1 with HWA14 and read 0x03812360 bit 14 (1), then run pipeline 2 and read it again (0)
 */
static void vpac_hts_event(TIJ784S4VpacState *s, unsigned idx)
{
    for (int k = 0; k < HTS_NUM_EVENT_GEN; k++) {
        if (extract32(V(HTS_EVENT_GEN(k)), 0, 6) != idx) {
            continue;
        }
        for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
            const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

            for (int m = 0; !h->dma && m < h->nprod; m++) {
                uint32_t c = V(h->prod_ctl[m]);

                if ((c & PROD_BLOCK_AUTOCLR_EN) &&
                    extract32(c, PROD_BLOCK_CLRSEL_SHIFT, 3) == k) {
                    V(h->prod_ctl[m]) = c & ~PROD_BLOCK_PEND_STATUS;
                }
            }
        }
    }
}

/* the hwa_init or hwa_eop events of pipeline p's HWA0-8 schedulers */
static void vpac_hts_hwa_events(TIJ784S4VpacState *s, int p, bool eop)
{
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

        if (!h->dma && h->num <= 8 && vpac_sched_in(s, h, p)) {
            vpac_hts_event(s, eop ? HTS_EVT_HWA_EOP(h->num)
                                  : HTS_EVT_HWA_INIT(h->num));
        }
    }
}

static void vpac_pipe_start(TIJ784S4VpacState *s, int p)
{
    const TIVpacHtsSched *ldc = vpac_hwa_sched(2);

    s->pipe_active |= BIT(p);
    s->pipe_stalled &= ~BIT(p);
    trace_ti_vpac_pipe(s->instance, p, "start");
    vpac_nf_pipe_start(s, p);
    vpac_msc_pipe_start(s, p);
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

        if (!vpac_sched_in(s, h, p)) {
            continue;
        }
        /* HW-VERIFY(vpac): a scheduler of a running pipeline reads SCHEDULER_CONTROL.STATE 1 and 0 when idle again; TI: sheet 248 STATE "Current state of ... Scheduler", the encoding is silent (PDK checks only STATE == 0 after a frame, vhwa_m2mNfApi.c:4060); check: on an EVM read 0x03810F40 (HWA6 SCHEDULER_CONTROL) while a PDK vhwa_nf_test frame runs: bits 10:7 */
        vpac_set_state(s, h, VPAC_STATE_RUNNING);
        vpac_link_restart(s, h);
        for (int m = 0; m < h->nprod; m++) {
            if (V(h->prod_ctl[m]) & PROD_EN) {
                vpac_prod_load(s, h, m, false);
            }
        }
        vpac_spare_start(s, h, true);
    }
    vpac_hts_hwa_events(s, p, false);
    if (ldc && vpac_sched_in(s, ldc, p) && (V(LDC_CTRL) & LDC_EN)) {
        V(LDC_CTRL) |= LDC_BUSY;
        ti_vpac_ldc_start(s);
    }
    if (vpac_sched_in(s, vpac_hwa_sched(0), p) && vpac_hwa_runs(s, 0)) {
        ti_vpac_viss_frame(s, true);
    }
    timer_mod_ns(&s->pipe_timer[p],
                 qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                 vpac_frame_span_ns(s, p));
    vpac_top_pipe_started(s, p);
}

static void vpac_pipe_finish(TIJ784S4VpacState *s, int p)
{
    uint32_t hop_max = 0;

    /* the tasks of a pipeline: the head-of-pipe schedulers' thread count */
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

        if (h->hop && vpac_sched_in(s, h, p) && (V(h->hop) & HOP_HOP)) {
            hop_max = MAX(hop_max, extract32(V(h->hop), 1, 13));
        }
    }
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

        if (!vpac_sched_in(s, h, p)) {
            continue;
        }
        vpac_set_state(s, h, 0);
        for (int m = 0; m < h->nprod; m++) {
            if (V(h->prod_ctl[m]) & PROD_EN) {
                vpac_prod_load(s, h, m, true);
            }
        }
        vpac_spare_start(s, h, false);
        if (h->hop && (V(h->hop) & HOP_TDONE_COUNT_EN)) {
            uint32_t hop = V(h->hop);
            uint32_t n = (hop & HOP_HOP) ? extract32(hop, 1, 13) : hop_max;

            /* HW-VERIFY(vpac): at the end of a frame a scheduler's TDONE_COUNT is its own HOP_THREAD_COUNT if it is a head of pipe, else the largest HOP_THREAD_COUNT of the pipeline's head-of-pipe schedulers (one task per input line or block, no pattern-adapter M:N scaling); TI: sheet 248 HOP "TDONE_COUNT ... count of tdone", PDK expects HWA6 TDONE_COUNT = NF input height = DMA48 HOP_THREAD_COUNT (vhwa_m2mNfApi.c:3855-3910), silent for MSC outputs with scaling; check: after a PDK vhwa_msc_test frame with 2:1 downscale read HWA4_HOP (0x03810A84) TDONE_COUNT (bits 29:17) against the input and output heights */
            V(h->hop) = deposit32(hop, 17, 13, n);
        }
    }
    vpac_hts_hwa_events(s, p, true);
    vpac_hts_event(s, HTS_EVT_PIPE_EOP(p));
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

        for (int m = 0; !h->dma && vpac_sched_in(s, h, p) && m < h->nprod;
             m++) {
            uint32_t c = V(h->prod_ctl[m]);

            if ((c & PROD_EN) && (c & PROD_BLOCK_PEND_EN)) {
                V(h->prod_ctl[m]) = c | PROD_BLOCK_PEND_STATUS;
            }
        }
    }
    for (unsigned i = 0; i < ARRAY_SIZE(vpac_hwas); i++) {
        const TIVpacHwa *a = &vpac_hwas[i];
        const TIVpacHtsSched *h = vpac_hwa_sched(a->hwa);
        uint32_t hop;

        if (!h || !vpac_sched_in(s, h, p)) {
            continue;
        }
        if (a->hwa == 0) {
            ti_vpac_viss_frame(s, false);
        }
        if (a->hwa == 2) {
            uint32_t ev = ti_vpac_ldc_frame(s);

            for (int b = 0; ev; b++, ev >>= 1) {
                if (ev & 1) {
                    vpac_intd_event(s, EV_LDC, b);
                }
            }
            V(LDC_CTRL) &= ~LDC_BUSY;
            if (!(V(LDC_CFG) & LDC_CNTU_MODE)) {
                V(LDC_CTRL) &= ~LDC_EN;   /* one-shot mode */
            }
        }
        vpac_intd_event(s, a->done_grp, a->done_bit);
        hop = V(h->hop);
        if ((hop & HOP_TDONE_COUNT_EN) && extract32(hop, 1, 13) &&
            extract32(hop, 17, 13) == extract32(hop, 1, 13)) {
            vpac_intd_event(s, EV_HTS, a->tdone_bit);
        }
    }
    V(HTS_PIPELINE_CONTROL(p)) &= ~PIPE_EN;
    s->pipe_active &= ~BIT(p);
    s->pipe_stalled &= ~BIT(p);
    timer_del(&s->wdt_timer[p]);
    trace_ti_vpac_pipe(s->instance, p, "done");
    vpac_intd_event(s, EV_HTS, EV_PIPE_DONE(p));
    vpac_top_pipe_done(s, p);
}

static void vpac_pipe_timer(void *opaque)
{
    TIVpacPipeTimer *t = opaque;
    TIJ784S4VpacState *s = t->s;
    int p = t->p;

    if (!(s->pipe_active & BIT(p))) {
        return;
    }
    if (vpac_pipe_held(s, p)) {
        uint64_t cycles = 65536;

        if (!(s->pipe_stalled & BIT(p))) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: pipeline %d "
                          "holds: an accelerator of it is not enabled or a "
                          "scheduler is paused\n", s->instance, p);
            trace_ti_vpac_pipe(s->instance, p, "held");
        }
        s->pipe_stalled |= BIT(p);
        for (unsigned i = 0; i < ARRAY_SIZE(vpac_hwas); i++) {
            const TIVpacHtsSched *h = vpac_hwa_sched(vpac_hwas[i].hwa);

            if (h && vpac_sched_in(s, h, p) &&
                (V(HTS_WDTIMER(h->ctl)) & WDT_MODE)) {
                cycles = 131072;
            }
        }
        if (!timer_pending(&s->wdt_timer[p])) {
            timer_mod_ns(&s->wdt_timer[p],
                         qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                         muldiv64(cycles, NANOSECONDS_PER_SECOND, s->clk_hz));
        }
        return;
    }
    vpac_pipe_finish(s, p);
    vpac_nf_cs_eval(s);
}

/*
 * HW-VERIFY(vpac): the HTS watchdog of an HWA whose task does not end fires once, WDTIMER_MODE 0 after 65536 and 1 after 131072 cycles of the VPAC MAIN_CLK (720 MHz, TISCI device 399/400 clock 1), and sets WDTIMER_STATUS and the INTD event WATCHDOGTIMER_ERR of that HWA (group 3 bits 20/22/24/25/26); TI: sheet 248 HWA0_WDTIMER "64K/128K VPAC cycles" and the INTD map, the clock that counts and whether it repeats are silent; check: on an EVM arm HWA2_WDTIMER (0x038105C8 = 1) with LDC0_ENABLE clear, start the LDC pipeline and time STATUS_REG_LEVEL_VPAC_OUT_n_3 bit 22: about 91 us means the model is right
 */
static void vpac_wdt_timer(void *opaque)
{
    TIVpacPipeTimer *t = opaque;
    TIJ784S4VpacState *s = t->s;
    int p = t->p;

    if (!(s->pipe_stalled & BIT(p))) {
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(vpac_hwas); i++) {
        const TIVpacHwa *a = &vpac_hwas[i];
        const TIVpacHtsSched *h = vpac_hwa_sched(a->hwa);

        if (!h || !vpac_sched_in(s, h, p) || vpac_hwa_runs(s, a->hwa) ||
            !(V(HTS_WDTIMER(h->ctl)) & WDT_EN)) {
            continue;
        }
        V(HTS_WDTIMER(h->ctl)) |= WDT_STATUS;
        vpac_intd_event(s, EV_HTS, a->wdt_bit);
    }
}

/*
 * Software released what held a pipeline: it finishes frame-ns after the
 * release. It is no longer held, so later writes do not push its done
 * back; if it is held again before then, vpac_pipe_timer holds it anew.
 */
static void vpac_pipes_recheck(TIJ784S4VpacState *s)
{
    for (int p = 0; p < TI_VPAC_NUM_PIPES; p++) {
        if ((s->pipe_stalled & BIT(p)) && !vpac_pipe_held(s, p)) {
            s->pipe_stalled &= ~BIT(p);
            timer_del(&s->wdt_timer[p]);
            timer_mod_ns(&s->pipe_timer[p],
                         qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                         vpac_top_resume_ns(s, p));
            trace_ti_vpac_pipe(s->instance, p, "released");
        }
    }
}

/* ---- ECC of the LUT RAMs -------------------------------------------- */

/*
 * The LUT windows of sheet 248 and the RAMs of appendix sheet 9 behind
 * them: word j of a window is row j of its RAM(s); a window of two RAMs
 * holds RAM lo in bits [w-1:0] and RAM hi in bits [16+w-1:16] (sheet 248:
 * DUALY/DUALC_LUT_j LUT_0 "Bank-0", LUT_1 "Bank-1"; the RAWFE LUTs'
 * DATA_L / DATA_U). Row counts and widths match sheet 9's RAM sizes:
 * DUALY/DUALC 257 x 12 bits = 386 B, PWL/WDR 320 x 16 = 640 B, H3A
 * 320 x 10 = 400 B, DPC 256 x 29 = 928 B, LSC 4864 x 32 = 19 KB.
 * HW-VERIFY(vpac-ecc): RAMn_RAM0 of a two-RAM RAWFE LUT (sheet 9 VISS RAM IDs 0/1 PWL LUT1, 2/3 LUT2, 4/5 LUT3, 6/7 WDR, 10/11 H3A) holds DATA_L of each word of its window and RAM1 holds DATA_U, row = word index; for LDC, DUALY_LUT_B0 and DUALY_LUT_B1 (RAM IDs 0/1) and DUALC_LUT_B0 and DUALC_LUT_B1 (2/3) hold LUT_0 / LUT_1; a VBUSP read of a word reads the row of both RAMs; TI: sheet 248 names the halves "Bank-0"/"Bank-1" (LDC) or DATA_L/DATA_U (RAWFE, "reserved"), sheet 9 gives each RAM's row width and size only, the pairing is the model's reading by size; check: on an EVM, VISS aggregator 0x02A61000: ECC_VECTOR (0x08) = 1, ECC_ERR_CTRL1 (0x18) = 5, ECC_CTRL (0x14) = 0x10F (FORCE_SEC), SEC_ENABLE_SET_REG0 (0x80) = 2, read PWL LUT1 word 5 (0x03921814) and SEC_STATUS_REG0 (0x40): bit 1 set means RAM1 sits behind that word (repeat with ECC_VECTOR = 0)
 * HW-VERIFY(vpac-ecc): only the VBUSP reads of a LUT window read the RAM rows in the model (the RAWFE / LDC pipeline's own LUT reads during a frame are not modelled), so an injected error is seen on the next software read of the armed row and never by a frame; TI: TRM 12.10.6.2.7.4.3 (the forced error on the next access of the row), 6.7.3.1.13 / 6.7.3.2.2.4 (SEC/DED wrappers on these LUTs), silent on the VBUSP read path; check: on an EVM arm FORCE_SEC on VISS RAM 0 row 5 as above and run one PDK vhwa_viss_test frame with PWL LUT1 enabled, no software read of the LUT: SEC_STATUS_REG0 bit 0 set means the frame's reads count too
 */
typedef struct VpacEccLut {
    uint32_t base;      /* offset in the VPAC window */
    uint16_t words;
    uint8_t aggr;       /* TI_VPAC_ECC_* */
    uint8_t width;      /* bits per row */
    int16_t lo, hi;     /* RAM IDs, -1: none */
} VpacEccLut;

static const VpacEccLut vpac_ecc_luts[] = {
    { 0x020800, 257, TI_VPAC_ECC_LDC, 12, 0, 1 },       /* DUALY_LUT */
    { 0x021000, 257, TI_VPAC_ECC_LDC, 12, 2, 3 },       /* DUALC_LUT */
    { 0x121800, 320, TI_VPAC_ECC_VISS, 16, 0, 1 },      /* PWL LUT1 */
    { 0x121000, 320, TI_VPAC_ECC_VISS, 16, 2, 3 },      /* PWL LUT2 */
    { 0x120800, 320, TI_VPAC_ECC_VISS, 16, 4, 5 },      /* PWL LUT3 */
    { 0x122000, 320, TI_VPAC_ECC_VISS, 16, 6, 7 },      /* WDR LUT */
    { 0x123000, 256, TI_VPAC_ECC_VISS, 29, 8, -1 },     /* DPC LUT */
    { 0x128000, 4864, TI_VPAC_ECC_VISS, 32, 9, -1 },    /* LSC table */
    { 0x122800, 320, TI_VPAC_ECC_VISS, 10, 10, 11 },    /* H3A LUT */
};

bool ti_vpac_ecc_ram_has_window(int aggr, unsigned ram)
{
    for (unsigned i = 0; i < ARRAY_SIZE(vpac_ecc_luts); i++) {
        const VpacEccLut *l = &vpac_ecc_luts[i];

        if (l->aggr == aggr && (l->lo == (int)ram || l->hi == (int)ram)) {
            return true;
        }
    }
    return false;
}

void ti_vpac_set_ecc_read(TIJ784S4VpacState *s, TIVpacEccReadFn *fn,
                          void *opaque)
{
    s->ecc_read = fn;
    s->ecc_opaque = opaque;
}

/* A VBUSP read of @off: the rows of the LUT RAMs behind it, @v as stored */
static uint32_t vpac_ecc_read(TIJ784S4VpacState *s, hwaddr off, uint32_t v)
{
    if (!s->ecc_read) {
        return v;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(vpac_ecc_luts); i++) {
        const VpacEccLut *l = &vpac_ecc_luts[i];
        uint32_t row;

        if (off < l->base || off >= l->base + l->words * 4u) {
            continue;
        }
        row = (off - l->base) / 4;
        for (int h = 0; h < 2; h++) {
            int ram = h ? l->hi : l->lo;
            int sh = h ? 16 : 0;
            uint32_t d;

            if (ram < 0) {
                continue;
            }
            d = extract32(v, sh, l->width);
            d = s->ecc_read(s->ecc_opaque, l->aggr, ram, row, d) &
                MAKE_64BIT_MASK(0, l->width);
            v = deposit32(v, sh, l->width, d);
        }
        break;
    }
    return v;
}

/*
 * CHANNEL_LINK_EN (SCHEDULER_CONTROL bit 25, HWA12-21, 26, 27): the
 * scheduler's task triggers walk DMA_CHANNEL_NO + 0 .. + 11, channel
 * DMA_CHANNEL_NO + 2k for CHANNEL_COUNT_SETk.COUNT0 triggers, then + 2k + 1
 * for COUNT1, set 5 wrapping to set 0, until the triggers reach the HOP
 * thread count. No UTC channel start is modelled (UTC TRs come over
 * PSI-L), so the walk shows in which channel's LOCALOUT the scheduler
 * takes as its next task done (vpac_utc_local_in).
 * HW-VERIFY(vpac): with CHANNEL_LINK_EN the n-th task done (n from 0 at the pipeline's start or the scheduler's join) is taken only from channel DMA_CHANNEL_NO + j, j the slot of n modulo the sum of the twelve counts in the order set0.COUNT0, set0.COUNT1, set1.COUNT0 ..., set5.COUNT1, zero counts skipped; all counts 0 behaves as DMA_CHANNEL_NO alone; once n reaches a non-zero HOP thread count (HOP bits 13:1) no further done is taken; LOCALOUTs of other channels change nothing; TI: sheet 248 HWA12_SCHEDULER_CONTROL CHANNEL_LINK_EN "Trigger dma_channel_no for chanel_count_set0.count0 times --> Trigger dma_channel_no+1 for chanel_count_set0.count1 times ... repeat till either total count reaches HOP or dma_channel_no+11 wraps to dma_channel_no", CHANNEL_COUNT_SETk COUNT0/COUNT1 "trigger dma_channel_no+2k(+1) ... times before linking"; silent on where the done returns, on zero counts and on the channel number passing the UTC's last channel; check: on an EVM set HWA14_SCHEDULER_CONTROL (0x038122C0) = 0x2000000 | (4 << 13) | (1 << 1) | 1 with HWA14_CHANNEL_COUNT_SET0 (0x038122E0) = 0x00010002, HWA14_HOP (0x038122C4) TDONE_COUNT_EN and thread count 8, start pipeline 1 and read HWA14_HOP bits 29:17 after TRs on UTC1 channels 4, 5, 4, 4, 5: 1, 1, 2, 3, 3 means the model is right
 */
static void vpac_link_restart(TIJ784S4VpacState *s, const TIVpacHtsSched *h)
{
    if (!h->dma && h->num >= 12 && h->num - 12 < ARRAY_SIZE(s->link_n)) {
        s->link_n[h->num - 12] = 0;
    }
}

/* The channel offset (0-11) a linked scheduler takes its next done from;
 * -1 once its triggers reached the HOP thread count. */
static int vpac_link_slot(TIJ784S4VpacState *s, const TIVpacHtsSched *h)
{
    uint32_t cnt[12], total = 0, pos = s->link_n[h->num - 12];
    uint32_t threads = h->hop ? extract32(V(h->hop), 1, 13) : 0;

    if (threads && pos >= threads) {
        return -1;
    }
    for (int k = 0; k < 12; k++) {
        cnt[k] = extract32(V(HTS_CHANNEL_COUNT_SET(h->ctl, k / 2)),
                           (k & 1) * 16, 13);
        total += cnt[k];
    }
    if (!total) {
        return 0;
    }
    pos %= total;
    for (int k = 0; k < 12; k++) {
        if (pos < cnt[k]) {
            return k;
        }
        pos -= cnt[k];
    }
    return 0;
}

/*
 * A UTC channel's LOCALOUT event (the end of its TR; channel_number
 * 64-95 UTC0 channel 0-31, 0-63 UTC1 channel 0-63, TRM 6.7.2.6) is a
 * task done of the DMA schedulers whose DMA_CHANNEL_NO names it, while
 * the scheduler is enabled and its pipeline runs: TDONE_COUNT counts it
 * (TDONE_COUNT_EN), each enabled producer socket's COUNT rises by one up
 * to its DEPTH (6.7.2.13.2.1: "For each UTC trigger, single line of data
 * is either loaded from DDR or stored into DDR"). The frame's end
 * (vpac_pipe_finish) still loads COUNT_POSTLOAD and the frame's
 * TDONE_COUNT.
 * The HWA12-21, HWA26 and HWA27 schedulers carry DMA_CHANNEL_NO too (sheet
 * 248 SCHEDULER_CONTROL bits 20:13) and take the same task done. Their
 * SKIP_CONTROL (ctl + 0x10) drops a task done from pend generation in
 * each producer socket with SKIP_PEND_EN (PRODn_CONTROL bit 17): the done
 * still counts in TDONE_COUNT but the socket's COUNT does not rise.
 * HW-VERIFY(vpac): with TDONE_COUNT_EN set, a task done of an HWA12-21/26/27 scheduler whose new TDONE_COUNT t (1 for the first done) satisfies t <= SKIP_TOP, or SKIP_BOT != 0 and t >= SKIP_BOT, leaves COUNT of each SKIP_PEND_EN producer socket unchanged while TDONE_COUNT still rises; without TDONE_COUNT_EN nothing is skipped; SKIP_TASK_EN (SCHEDULER_CONTROL bit 24) is not needed; TI: sheet 248 HWA14_SKIP_CONTROL SKIP_TOP "skip/ignore tdone from tdone_count=0 till tdone_count=skip_top value in HWA14 scheduler skip-enabled prod socket", SKIP_BOT "skip/ignore tdone from tdone_count=skip_bot till eop", PRODn_CONTROL SKIP_PEND_EN "Producer socket skip enable", SKIP_TASK_EN "task skip enable"; whether tdone_count is taken before or after the done, what SKIP_BOT 0 (the reset) means and what SKIP_TASK_EN adds are silent; check: on an EVM set HWA14_SCHEDULER_CONTROL (0x038122C0) DMA_CHANNEL_NO to a UTC1 channel, HWA14_HOP (0x038122C4) TDONE_COUNT_EN, HWA14_PROD0_CONTROL (0x03812360) = 0x20001, HWA14_SKIP_CONTROL (0x038122D0) = 2, PROD0_BUF_CONTROL DEPTH 8, run the pipeline and three TRs on that channel, then read 0x038122C4 bits 29:17 (3) and HWA14_PROD0_COUNT (0x03812368) bits 31:19 (1)
 * HW-VERIFY(vpac): a UTC channel's LOCALOUT is the task done of the HTS DMA scheduler with that DMA_CHANNEL_NO (UTC0 channel n = 64 + n, UTC1 channel n = n) while it is enabled and its pipeline is active: TDONE_COUNT + 1 if TDONE_COUNT_EN, each PROD_EN producer's COUNT + 1, never above DEPTH; outside a running pipeline it changes nothing; TI: 6.7.2.6 gives the channel numbering, 6.7.2.13.2.1 "The HTS module manages start of UTC channels", sheet 248 DMA_CHANNEL_NO "DMA channel number for thread scheduler", HOP TDONE_COUNT "current tdone count value", PRODn_BUF_CONTROL DEPTH "Maximum number of producer buffer count"; which UTC output returns the done and when the producer count rises is silent; check: on an EVM run a PDK vhwa_nf_test frame with DMA48 HOP_THREAD_COUNT set above the frame height so the pipeline stays active, then read DMA48_HOP (0x03816344) TDONE_COUNT (bits 29:17) and DMA48_PROD0_COUNT (0x03816368) COUNT (bits 31:19): TDONE_COUNT equal to the lines fetched and COUNT at most DEPTH means the model is right
 */
static void vpac_utc_local_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;

    if (!level) {
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];
        uint32_t c = V(h->ctl);
        int p = extract32(c, 1, 3);

        bool skip = false;
        bool link = !h->dma && (c & SCH_CHANNEL_LINK_EN) &&
                    h->num - 12 < ARRAY_SIZE(s->link_n);
        int ch = extract32(c, SCH_DMA_CH_SHIFT, SCH_DMA_CH_LEN);

        if (!(h->dma || h->num >= 12) || !(c & SCH_EN) ||
            p >= TI_VPAC_NUM_PIPES || !(s->pipe_active & BIT(p))) {
            continue;
        }
        if (link) {
            int k = vpac_link_slot(s, h);

            if (k < 0) {
                continue;
            }
            ch += k;
        }
        if (ch != n) {
            continue;
        }
        if (link) {
            s->link_n[h->num - 12]++;
        }
        trace_ti_vpac_pipe(s->instance, p, "utc task done");
        if (h->hop && (V(h->hop) & HOP_TDONE_COUNT_EN)) {
            uint32_t hop = V(h->hop);
            uint32_t t = extract32(hop, 17, 13);

            if (t < 0x1fff) {
                t++;
                V(h->hop) = deposit32(hop, 17, 13, t);
            }
            if (!h->dma) {
                uint32_t sk = V(HTS_SKIP_CONTROL(h->ctl));
                uint32_t bot = extract32(sk, 16, 13);

                skip = t <= extract32(sk, 0, 13) || (bot && t >= bot);
            }
        }
        for (int m = 0; m < h->nprod; m++) {
            uint32_t cnt, depth;

            if (!(V(h->prod_ctl[m]) & PROD_EN) ||
                (!h->dma && (V(h->prod_ctl[m]) & PROD_BLOCK_PEND_STATUS)) ||
                (skip && (V(h->prod_ctl[m]) & PROD_SKIP_PEND_EN))) {
                continue;
            }
            cnt = V(h->prod_cnt[m]);
            depth = extract32(V(PROD_BUF_CONTROL(h->prod_ctl[m])), 0,
                              BUF_DEPTH_LEN);
            if (extract32(cnt, 19, 13) < depth) {
                V(h->prod_cnt[m]) = deposit32(cnt, 19, 13,
                                              extract32(cnt, 19, 13) + 1);
            }
        }
    }
}

/* ---- HTS register writes ------------------------------------------ */

#define PROD_DEC                BIT(30)

/*
 * HW-VERIFY(vpac): a scheduler enabled (SCH_EN 0 -> 1) while the pipeline its PIPELINE_NUM names is active joins it at once: STATE 1 and COUNT_PRELOAD into each PROD_EN socket (or PA_PSCOUNT with PA_ENABLE and PA_BUF_CNTL), as at PIPE_EN, and it finishes with the pipeline; enabling it for an idle pipeline, or rewriting an enabled one, loads nothing; TI: sheet 248 COUNT_PRELOAD "count preload after scheduler start/init" and SCH_EN "write '1' to enable scheduler", PIPE_EN "activates the connected schedulers", which write order software must use is silent; check: on an EVM write PIPELINE_CONTROL_3 (0x0381000C) = 1 with no scheduler on pipeline 3, HWA12_PROD0_CONTROL (0x03811E20) = 1, HWA12_PROD0_COUNT (0x03811E28) = 4, then HWA12_SCHEDULER_CONTROL (0x03811D80) = 0x1007 and read 0x03811E28 bits 31:19 (4) and 0x03811D80 bits 10:7 (nonzero)
 *
 * HW-VERIFY(vpac): writing 1 to PROD_DEC of HWA12/HWA13_PROD0_CONTROL takes COUNT_DEC (PROD0_BUF_CONTROL 30:23) off PROD0_COUNT COUNT at once, whether or not the scheduler runs, and stops at 0 (no wrap); the bit reads 0; TI: sheet 248 PROD_DEC "Writing '1' decrement prod count value" (access W), COUNT_DEC "Count decrement value for prod count", silent on the running state and underflow; check: on an EVM with HWA12_PROD0_COUNT (0x03811E28) at 3, write HWA12_PROD0_CONTROL (0x03811E20) = 0x40000001, read bits 31:19 (2), set 0x03811E24 = 0x01802000 (COUNT_DEC 3), write 0x03811E20 = 0x40000001 again and read 0 (not 0x1fff)
 */
static void vpac_hts_write(TIJ784S4VpacState *s, hwaddr off, uint32_t old,
                           uint32_t nv, uint32_t v, uint32_t wo)
{
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];

        if (off == h->ctl) {
            int p = extract32(nv, 1, 3);

            if ((nv & SCH_EN) && !(old & SCH_EN) &&
                (s->pipe_active & BIT(p))) {
                trace_ti_vpac_pipe(s->instance, p, "scheduler joins");
                vpac_set_state(s, h, VPAC_STATE_RUNNING);
                vpac_link_restart(s, h);
                for (int m = 0; m < h->nprod; m++) {
                    if (V(h->prod_ctl[m]) & PROD_EN) {
                        vpac_prod_load(s, h, m, false);
                    }
                }
                vpac_spare_start(s, h, true);
            }
            return;
        }
        if (!(v & wo & PROD_DEC)) {
            continue;
        }
        for (int m = 0; m < h->nprod; m++) {
            if (off == h->prod_ctl[m]) {
                uint32_t c = V(h->prod_cnt[m]);
                uint32_t dec = extract32(V(PROD_BUF_CONTROL(off)), 23, 8);
                uint32_t cnt = extract32(c, 19, 13);

                V(h->prod_cnt[m]) = deposit32(c, 19, 13,
                                              cnt > dec ? cnt - dec : 0);
                return;
            }
        }
    }
}

/*
 * An HWA scheduler's HOP TDONE_COUNT while its pipeline runs: the tasks
 * done so far, in proportion to the part of the frame that has run (the
 * model has no lines or blocks: a frame is one span of frame-ns); at the
 * frame end vpac_pipe_finish stores the whole count. HWA12-21, 26 and 27
 * (DMA_CHANNEL_NO schedulers) read what vpac_utc_local_in counted.
 * HW-VERIFY(vpac): an HWA0-8 scheduler with TDONE_COUNT_EN reads TDONE_COUNT rising task by task over a frame, from 0 at the start to its task count (own HOP_THREAD_COUNT as head of pipe, else the largest of the pipeline's heads) at the end, evenly in time; held (a gated block or PAUSE) it reads 0 and the release runs the whole frame, halted by debug it keeps what it had and the resume runs the rest; TI: TRM 6.7.1.1 "HTS: schedules the threads and tasks", sheet 248 HOP TDONE_COUNT "current tdone count value", how fast it rises inside a frame is silent; check: on an EVM read HWA6_HOP (0x03810F44) bits 29:17 several times during a long PDK vhwa_nf_test frame: values between 0 and the input height, rising, mean the model is right
 */
static uint32_t vpac_hwa_tdone_read(TIJ784S4VpacState *s, hwaddr off,
                                    uint32_t v)
{
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];
        uint32_t n = 0;
        int64_t left, span;
        int p;

        /* HWA12-21/26/27 count their UTC channel's task dones */
        if (h->dma || h->num >= 12 || !h->hop || h->hop != off ||
            !(v & HOP_TDONE_COUNT_EN) || !(V(h->ctl) & SCH_EN)) {
            continue;
        }
        p = extract32(V(h->ctl), 1, 3);
        if (p >= TI_VPAC_NUM_PIPES || !(s->pipe_active & BIT(p)) ||
            !s->frame_ns) {
            return v;
        }
        if (v & HOP_HOP) {
            n = extract32(v, 1, 13);
        } else {
            for (unsigned j = 0; j < ARRAY_SIZE(ti_vpac_hts_sched); j++) {
                const TIVpacHtsSched *g = &ti_vpac_hts_sched[j];

                if (g->hop && vpac_sched_in(s, g, p) &&
                    (V(g->hop) & HOP_HOP)) {
                    n = MAX(n, extract32(V(g->hop), 1, 13));
                }
            }
        }
        span = vpac_frame_span_ns(s, p);
        if (s->pipe_frozen & BIT(p)) {
            left = s->pipe_left_ns[p];
        } else if ((s->pipe_stalled & BIT(p)) || vpac_pipe_held(s, p) ||
                   !timer_pending(&s->pipe_timer[p])) {
            left = span;
        } else {
            left = timer_expire_time_ns(&s->pipe_timer[p]) -
                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        }
        left = MIN(MAX(left, 0), span);
        n = muldiv64(n, span - left, span);
        return deposit32(v, 17, 13, n);
    }
    return v;
}

/* ---- MMIO ----------------------------------------------------------- */

/*
 * HW-VERIFY(vpac): an access in the VPAC0/1 window at an offset with no register of sheet 248 reads 0 and drops a write (a guest error in the log), and no CBASS null error is captured, inside a firewall region (VPAC_REGS 0x03800014-0x038003FF) as well as between the regions (0x03800400-0x03801FFF); TI: TRM Table 2-1 gives VPAC0 the whole 2 MiB window, appendix sheet 5 lists firewall 2719's regions in it with gaps between them, TRM 3.2.5 says a transaction that "does not address any slaves based on the address map" returns error status and is captured, how the VPAC's own decode answers its gaps is silent; check: Linux on the EVM with VPAC0 powered (TISCI device 399): devmem2 0x03800400, then devmem2 0x00b00050 (MAIN_CBASS0_ERR ERR_INTR_RAW_STAT): the model is right if the first reads 0 without a bus error and the second reads 0; repeat at 0x03800100
 */
static uint64_t vpac_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4VpacState *s = opaque;
    hwaddr store = vpac_intd_clr_view(off) ? off - INTD_CLR_VIEW : off;
    int i = vpac_find(off);
    uint32_t v;

    if (i < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: read of reserved "
                      "offset 0x%" HWADDR_PRIx "\n", s->instance, off);
        return 0;
    }
    v = V(store) & ~ti_vpac_regs[vpac_words[i].reg].wo;
    v = vpac_ecc_read(s, off, v);
    v = vpac_msc_read(s, off, v);
    v = vpac_nf_read(s, off, v);
    if (off >= TI_LDC_BASE && off < TI_LDC_END) {
        v = ti_vpac_ldc_read(s, off, v);
    }
    v = vpac_top_read(s, off, v);
    v = vpac_hwa_tdone_read(s, off, v);
    trace_ti_vpac_read(s->instance, off, v);
    return v;
}

static void vpac_write_word(TIJ784S4VpacState *s, hwaddr off, uint32_t val)
{
    int i = vpac_find(off);
    const TIVpacRegDesc *d;
    uint32_t v = val, old, nv;
    hwaddr store;

    trace_ti_vpac_write(s->instance, off, v);
    if (i < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: write of reserved "
                      "offset 0x%" HWADDR_PRIx " value 0x%x\n", s->instance,
                      off, v);
        return;
    }
    d = &ti_vpac_regs[vpac_words[i].reg];
    store = vpac_intd_clr_view(off) ? off - INTD_CLR_VIEW : off;
    old = V(store);
    nv = (old & ~d->rw) | (v & d->rw);
    nv &= ~(v & d->w1c);
    nv |= v & d->w1s;
    V(store) = nv;

    if (off >= INTD_BASE && off < INTD_END) {
        vpac_intd_update(s);
        return;
    }
    if (off >= HTS_PIPELINE_CONTROL(0) &&
        off <= HTS_PIPELINE_CONTROL(TI_VPAC_NUM_PIPES - 1)) {
        int p = (off - HTS_PIPELINE_CONTROL(0)) / 4;

        if ((nv & PIPE_EN) && !(old & PIPE_EN)) {
            vpac_pipe_start(s, p);
        } else if (!(nv & PIPE_EN) && (s->pipe_active & BIT(p))) {
            /* TI: sheet 248 PIPE_EN "writing 0 while active: undefined" */
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: pipeline %d "
                          "stopped while active\n", s->instance, p);
            timer_del(&s->pipe_timer[p]);
            timer_del(&s->wdt_timer[p]);
            s->pipe_active &= ~BIT(p);
            s->pipe_stalled &= ~BIT(p);
            for (unsigned j = 0; j < ARRAY_SIZE(ti_vpac_hts_sched); j++) {
                if (vpac_sched_in(s, &ti_vpac_hts_sched[j], p)) {
                    vpac_set_state(s, &ti_vpac_hts_sched[j], 0);
                    vpac_spare_start(s, &ti_vpac_hts_sched[j], false);
                }
            }
        }
        return;
    }
    if (off >= HTS_PIPELINE_CONTROL(0) && off < TI_LDC_BASE) {
        vpac_hts_write(s, off, old, nv, v, d->wo);
    }
    if (off >= TI_LDC_BASE && off < TI_LDC_END) {
        ti_vpac_ldc_write(s, off, old, nv);
    }
    vpac_top_write(s, off, old, v);
    switch (off) {
    case VISS_FREEPCLK_CFG:
        /* HW-VERIFY(vpac): FREEPCLK_CFG.PCLKFREE_STATE reads PCLKFREE_EN back at once (the free-running clocks run while enabled); TI: sheet 248 FREEPCLK_CFG "PCLKFREE_STATE: free running clock state", whether CNTVAL clocks end it by themselves is silent (PDK expects 0 after it cleared the enable, vhwa_m2mVissApi.c:6158); check: on an EVM write 0x03900014 = 0x00100001, read it back at once and after 1 ms */
        V(off) = deposit32(V(off), 1, 1, V(off) & PCLKFREE_EN);
        break;
    case VISS_GLBCECONFIG:
        /* HW-VERIFY(vpac): the GLBCE filter warm-up finishes as soon as GLBCE_PCLKFREE goes to 1 with VISS_CNTL.GLBCE_EN set: GLBCE_INT_STAT FILT_START and FILT_DONE and INTD events 0.9 and 0.10; TI: TRM 6.7.3.5 and sheet 248 GLBCE_INT_STAT give the events, how many free clocks the filter needs is silent; PDK polls FILT_DONE after setting GLBCE_PCLKFREE (vhwa_m2mVissCsl.c:3838-3870); check: on an EVM with GLBCE_EN set write 0x03900100 = 1 and read 0x03900108 at once: bit 3 set means the model is right */
        if ((nv & GLBCE_PCLKFREE) && !(old & GLBCE_PCLKFREE) &&
            (V(VISS_CNTL) & VISS_GLBCE_EN)) {
            V(VISS_GLBCE_INT_STAT) |= GLBCE_FILT_START | GLBCE_FILT_DONE;
            vpac_intd_event(s, EV_VISS, EV_GLBCE_FILT_START);
            vpac_intd_event(s, EV_VISS, EV_GLBCE_FILT_DONE);
        }
        break;
    }
    if (s->pipe_stalled) {
        vpac_pipes_recheck(s);
    }
}

static void vpac_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIJ784S4VpacState *s = opaque;

    vpac_write_word(s, off, val);
    vpac_nf_cs_eval(s);     /* a frame stopped or the NF gated: now idle */
}

static const MemoryRegionOps vpac_ops = {
    .read = vpac_read,
    .write = vpac_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

/* For the VISS sub-block (ti-j784s4-vpac-viss.c) */
uint64_t ti_vpac_mmio_read(TIJ784S4VpacState *s, hwaddr off)
{
    return vpac_read(s, off, 4);
}

void ti_vpac_mmio_write(TIJ784S4VpacState *s, hwaddr off, uint32_t val)
{
    vpac_write(s, off, val, 4);
}

uint32_t *ti_vpac_word(TIJ784S4VpacState *s, hwaddr off)
{
    int i = vpac_find(off);

    return i < 0 ? NULL : &s->vals[i];
}

uint32_t ti_vpac_w1x_mask(hwaddr off)
{
    int i = vpac_find(off);

    return i < 0 ? 0 : ti_vpac_regs[vpac_words[i].reg].w1c |
                       ti_vpac_regs[vpac_words[i].reg].w1s;
}

void ti_vpac_event(TIJ784S4VpacState *s, int k, int bit)
{
    vpac_intd_event(s, k, bit);
}

bool ti_vpac_hwa_busy(TIJ784S4VpacState *s, int hwa)
{
    const TIVpacHtsSched *h = vpac_hwa_sched(hwa);

    for (int p = 0; h && p < TI_VPAC_NUM_PIPES; p++) {
        if ((s->pipe_active & BIT(p)) && vpac_sched_in(s, h, p) &&
            vpac_hwa_runs(s, hwa)) {
            return true;
        }
    }
    return false;
}

/* ---- device --------------------------------------------------------- */

static void vpac_reset(DeviceState *dev)
{
    TIJ784S4VpacState *s = TI_J784S4_VPAC(dev);

    for (unsigned i = 0; i < TI_VPAC_NWORDS; i++) {
        s->vals[i] = ti_vpac_regs[vpac_words[i].reg].reset;
    }
    for (int p = 0; p < TI_VPAC_NUM_PIPES; p++) {
        timer_del(&s->pipe_timer[p]);
        timer_del(&s->wdt_timer[p]);
    }
    s->pipe_active = 0;
    for (int n = 0; n < TI_VPAC_NUM_SPARE_PEND; n++) {
        qemu_set_irq(s->spare_start[n], 0);
    }
    s->pipe_stalled = 0;
    memset(s->link_n, 0, sizeof(s->link_n));
    ti_vpac_ldc_reset(s);
    ti_vpac_viss_reset(s);
    vpac_intd_update(s);
    vpac_top_reset(s);
    vpac_nf_cs_reset(s);
}

static void vpac_realize(DeviceState *dev, Error **errp)
{
    TIJ784S4VpacState *s = TI_J784S4_VPAC(dev);
    g_autofree char *name = g_strdup_printf("ti-j784s4-vpac%u", s->instance);

    if (!s->clk_hz || !s->frame_ns) {
        error_setg(errp, "ti-j784s4-vpac: clk-hz and frame-ns must be set");
        return;
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &vpac_ops, s, name,
                          TI_VPAC_WINDOW_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    ti_vpac_viss_realize(s);
    for (int n = 0; n < TI_VPAC_NUM_OUT; n++) {
        sysbus_init_irq(SYS_BUS_DEVICE(s), &s->out[n]);
    }
    vpac_msc_realize(s);
    qdev_init_gpio_in_named(dev, vpac_intd_event_in, TI_VPAC_INTD_EVENT,
                            TI_VPAC_NUM_EVENTS);
    qdev_init_gpio_in_named(dev, vpac_spare_pend_in, TI_VPAC_SPARE_PEND,
                            TI_VPAC_NUM_SPARE_PEND);
    qdev_init_gpio_out_named(dev, s->spare_start, TI_VPAC_SPARE_START,
                             TI_VPAC_NUM_SPARE_PEND);
    qdev_init_gpio_in_named(dev, vpac_utc_local_in, TI_VPAC_UTC_LOCAL,
                            TI_VPAC_NUM_UTC_CHANS);
    vpac_nf_realize(s);
    ti_vpac_ldc_realize(s);
    for (int p = 0; p < TI_VPAC_NUM_PIPES; p++) {
        s->ptimer[p] = (TIVpacPipeTimer){ s, p };
        timer_init_ns(&s->pipe_timer[p], QEMU_CLOCK_VIRTUAL, vpac_pipe_timer,
                      &s->ptimer[p]);
        timer_init_ns(&s->wdt_timer[p], QEMU_CLOCK_VIRTUAL, vpac_wdt_timer,
                      &s->ptimer[p]);
    }
    vpac_top_realize(s, errp);
}

static const Property vpac_properties[] = {
    DEFINE_PROP_UINT32("instance", TIJ784S4VpacState, instance, 0),
    /* the model's choice: no pixel timing, a frame takes this long */
    DEFINE_PROP_UINT32("frame-ns", TIJ784S4VpacState, frame_ns, 100000),
    /* TISCI device 399/400 clock 1 MAIN_CLK (ti-dmsc-j784s4.c) */
    DEFINE_PROP_UINT64("clk-hz", TIJ784S4VpacState, clk_hz, 720000000),
    /*
     * The requester id of the LDC's VBUSM reads (LDC0_M_MST); 0 (the
     * default) keeps QEMU's unspecified attributes. The J784S4 machine
     * gives it the TI Route ID (hw/misc/ti-k3-routeid.h).
     */
    DEFINE_PROP_UINT16("ldc-requester-id", TIJ784S4VpacState,
                       ldc_requester_id, 0),
    /*
     * The SoC's firewalls (ti-j784s4-fwl): an LDC read one of them
     * blocks gets RSTATUS 2, protection error (TRM Table 6-170). Unset,
     * a refused read that is no decode error is a data error (4).
     */
    DEFINE_PROP_LINK("ldc-fwl", TIJ784S4VpacState, ldc_fwl, TYPE_OBJECT,
                     Object *),
};

static const VMStateDescription vmstate_vpac = {
    .name = TYPE_TI_J784S4_VPAC,
    .version_id = 4,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(vals, TIJ784S4VpacState, TI_VPAC_NWORDS),
        VMSTATE_UINT32(pipe_active, TIJ784S4VpacState),
        VMSTATE_UINT32(pipe_stalled, TIJ784S4VpacState),
        VMSTATE_TIMER_ARRAY(pipe_timer, TIJ784S4VpacState,
                            TI_VPAC_NUM_PIPES),
        VMSTATE_TIMER_ARRAY(wdt_timer, TIJ784S4VpacState, TI_VPAC_NUM_PIPES),
        VMSTATE_UINT32_V(dbg_in, TIJ784S4VpacState, 2),
        VMSTATE_UINT32_V(spare_pend, TIJ784S4VpacState, 3),
        VMSTATE_UINT32_V(pipe_frozen, TIJ784S4VpacState, 3),
        VMSTATE_UINT32_ARRAY_V(link_n, TIJ784S4VpacState, 16, 4),
        VMSTATE_INT64_ARRAY_V(pipe_left_ns, TIJ784S4VpacState,
                              TI_VPAC_NUM_PIPES, 3),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_vpac_nf_clkstop,
        &vmstate_ti_vpac_ldc,
        &vmstate_ti_vpac_viss,
        NULL
    },
};

static void vpac_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    vpac_words_init();
    dc->desc = "TI J784S4 VPAC configuration space (registers, INTD, HTS "
               "run-to-done; no pixel processing)";
    dc->realize = vpac_realize;
    dc->vmsd = &vmstate_vpac;
    device_class_set_legacy_reset(dc, vpac_reset);
    device_class_set_props(dc, vpac_properties);
}

static const TypeInfo vpac_types[] = {
    {
        .name = TYPE_TI_J784S4_VPAC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4VpacState),
        .class_init = vpac_class_init,
    },
};

DEFINE_TYPES(vpac_types)
