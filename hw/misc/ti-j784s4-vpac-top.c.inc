/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 VPAC: behaviour of the subsystem-level blocks outside the
 * accelerators (VISS, LDC, MSC, NF), on top of ti-j784s4-vpac.c's register
 * file.  Included by ti-j784s4-vpac.c after its INTD functions; the hooks
 * vpac_top_*() are called from there.  Workbook J784S4_Registers_Public_
 * 20250808 sheet 248_VPAC0, TRM SPRUJ52E 6.7.2.4 and 6.7.2.10.
 *
 * - CTSET2 (+0x2000, 8 KB): TI's CTSET2 block, the one of DMPAC0_CTSET_0
 *   (sheet 85, same offsets, resets and R/W bits as sheet 248's
 *   VPAC_CTSET2_WRAP rows): a ti-k3-ctset2 child mapped over the window
 *   (CTOWNn ownership commands, CTCRn MODESEL debug-only, CTIRQ* set /
 *   clear / enable views, self-clearing SOFTRESET / CTGRSTn / FORCEFLUSH;
 *   its limits are in hw/misc/ti-k3-ctset2.c).  Its interrupt is INTD
 *   event CTM_PULSE_INTR, group 7 bit 4 (TRM Table 6-127), a pulse on each
 *   rising edge of CTIRQSTAT != 0.  A VPAC module reset resets it.
 * - CTSET event counting (TRM 6.7.2.10: 8 counters, 4 of them timers;
 *   Table 6-129 event list): the VPAC events the model raises are fed to
 *   the CTSET2's "event" inputs (input and CTCRn INPSEL = table index + 1,
 *   one pulse per event, counted in occurrence mode; the counter model
 *   and its limits are in ti-k3-ctset2.c): viss_err (0, any VISS error
 *   INTD event of footnote 1), rawfe_h3a_pulse_intr (1), glbce_filt_start
 *   / done
 *   (16 / 17), lse_fr_done / lse_out_fr_start (36 / 37), ldc_err (39, any
 *   LDC error of footnote 2), LDC frame done (49), msc_err (51), MSC
 *   thread 0 / 1 frame done (52 / 53), nf_err (55), NF frame done (56),
 *   the HTS start / done / init / eop of HWA0, 2, 4, 5, 6 (60-63, 70-73,
 *   78-85, 96-99) and pipe_done 0-6 (100-106).  Not fed (nothing in the
 *   model raises them): the VISS line, stall and pixel-position debug
 *   events (2-15, 18-35), cal_vp_stall (58), the HWA output channel done
 *   events (64-69, 74-77, 86-95: UTC), the spare scheduler events
 *   (107-110: sheet 248 has no spare scheduler) and the UTC events
 *   (111-254).
 * - INTD INTR_VECTOR_REG_LEVEL/PULSE_VPAC_OUT_n: the vector of the lowest
 *   enabled pending event of that line and set.
 * - HTS hardware pipeline enable: PIPELINE_CONTROL_p HW_EN with
 *   HW_EN_EVTSELECT k starts pipeline p (PIPE_EN 1) when hts_event_gen k
 *   fires; HTS_EVENT_GENk.EVT_SELECT picks it from the internal bus
 *   {3'b0, pipeline_eop[6:0], 1'b0, start_frame_evt, 2'b0, hwa_eop[8:0],
 *   2'b0, hwa_init[8:0]} (sheet 248 HTS_EVENT_GEN0).  hwa_init fires when
 *   a pipeline with that HWA's scheduler starts, hwa_eop and pipeline_eop
 *   when it is done; start_frame_evt (the VISS on-the-fly input) never
 *   fires: no camera input is modelled.
 * - HTS debug halt: DBG_CNTL.DBG_HALT holds every active pipeline whose
 *   PIPE_DBG_CNTL.PIPE_DBG_DIS_p is 0; DBG_HALT_USER and DBG_EXE_STAT read
 *   1 while halted; leaving the halt sets the sticky DBG_RESTART (write 1
 *   clears it; a write never sets it) and lets held pipelines finish.
 *   The halt stops such a pipeline where it is (TRM 6.7.2.10: no thread
 *   start is granted, the HWAs stop at their next line / block boundary;
 *   the model has no lines or blocks, so at once): its frame time stops,
 *   it stays active (PIPE_EN 1, schedulers running, no done event) and
 *   on the resume it runs the rest of its frame; one started while
 *   halted runs none of it until the resume.
 * - HTS debug triggers (TRM 6.7.2.10, sheet 248 DBG_CNTL): named GPIO in
 *   "hts-dbg-in" 0 is the EMU0 trigger input: with DBG_EMU0_EN its falling
 *   edge halts as DBG_HALT does, with DBG_HALT_EMU0 instead of
 *   DBG_HALT_USER; line 1 is the external sync trigger: its rising edge
 *   resumes a halted HTS as writing DBG_HALT 0 does.  A resume with
 *   DBG_SINGLE_STEP_EN halts again at once (DBG_HALT_STEP).  Named GPIO
 *   out "hts-dbg-out": 0 dbg_attn (high while halted), 1 the CTI halted
 *   trigger (high while halted by EMU0), 2 EMU0 out as
 *   DBG_EMU0_CNTL says (1 a pulse on each halt, 4 high, 5 low, else low).
 *   Nothing on the SoC drives or takes them: no debug cross-trigger is
 *   modelled.
 * - HTS debug abort: PIPE_DBG_CNTL.ABORT_DEBUG written 1 while halted ends
 *   the halt without a resume (no DBG_RESTART, no single step): held
 *   pipelines finish; DEBUG_STATE reads 1 while halted, else 0.
 * Not modelled (stored only): DBG_RESET_OCC (nothing sets it: DBG_CAP
 * DBQ_RESET_SUP 0), INTD INTR_VECTOR_REG and EOI_REG, VPAC_REGS CG_ENABLE_OVERRIDE /
 * VPAC_CTRL / VPAC_TEST_CTRL (clock gating, the CTSET UTC event muxes
 * CTSET_RT_UTC_IN / _OUT, which pick among UTC events the model never
 * raises, PBIST clocks: nothing software sees in the model).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "hw/misc/ti-k3-ctset2.h"

#define VPAC_CTSET2_BASE        0x002000
#define EV_CTSET                7
#define   EV_CTM_PULSE          4
#define INTD_VEC_LEVEL(n)       (0x004a80 + (n) * 4)
#define INTD_VEC_PULSE(n)       (0x004a98 + (n) * 4)
#define HTS_PIPE_DBG_CNTL       0x010048
#define   PIPE_ABORT_DEBUG      BIT(16)
#define HTS_DBG_CNTL            0x010050
#define   DBG_HALT              BIT(0)
#define   DBG_RESTART           BIT(1)
#define   DBG_EXE_STAT          BIT(7)
#define   DBG_SINGLE_STEP_EN    BIT(2)
#define   DBG_EMU0_EN           BIT(5)
#define   DBG_HALT_STEP         BIT(10)
#define   DBG_HALT_USER         BIT(11)
#define   DBG_HALT_EMU0         BIT(12)
#define   DBG_HALT_WHY  (DBG_HALT_STEP | DBG_HALT_USER | DBG_HALT_EMU0)
#define DBG_EMU0_CNTL(c)        extract32((c), 16, 4)
#define DBG_IN_EMU0             0
#define DBG_IN_SYNC             1
#define DBG_OUT_ATTN            0
#define DBG_OUT_HALTED          1
#define DBG_OUT_EMU0            2
#define HTS_EVENT_GEN(k)        (0x010054 + (k) * 4)
#define   PIPE_HW_EN            BIT(1)
/* the internal hts_event bus (sheet 248 HTS_EVENT_GEN0) */
#define HTS_EV_HWA_INIT(h)      (h)
#define HTS_EV_HWA_EOP(h)       (11 + (h))
#define HTS_EV_PIPE_EOP(p)      (24 + (p))
#define HTS_NUM_EVENT_GEN       8
#define HTS_NUM_EV_HWA          9

static void vpac_pipe_start(TIJ784S4VpacState *s, int p);
static void vpac_pipes_recheck(TIJ784S4VpacState *s);
static void vpac_top_dbg_in(void *opaque, int n, int level);
static void vpac_top_freeze(TIJ784S4VpacState *s, int p);
static int64_t vpac_top_resume_ns(TIJ784S4VpacState *s, int p);
static bool vpac_sched_in(TIJ784S4VpacState *s, const TIVpacHtsSched *h,
                          int p);

/* ---- CTSET2 --------------------------------------------------------- */

typedef struct TIVpacCtsetIrq {
    TIJ784S4VpacState *s;
    bool level;
} TIVpacCtsetIrq;

/*
 * HW-VERIFY(vpac): the INTD's CTM_PULSE_INTR (group 7 bit 4) pulses once when the CTSET's interrupt (CTIRQSTAT & enable) goes from none to some; TI: TRM 6.7.2.4 Table 6-127 calls it a single pulse event, what makes the CTM pulse is silent; check: on an EVM enable 0x038041DC bit 4 (pulse set, line 0, group 7), write 1 to CTIRQENABLE_SET 0x03802C0C and to CTIRQSTAT_RAW 0x03802C04, read STATUS_REG_PULSE_VPAC_OUT_0_7 (0x038045DC) bit 4: 1, clear it (0x038047DC), write CTIRQSTAT_RAW again: 0 means the model is right
 */
static void vpac_top_ctset_irq(void *opaque, int n, int level)
{
    TIVpacCtsetIrq *e = opaque;

    if (level && !e->level) {
        vpac_intd_event(e->s, EV_CTSET, EV_CTM_PULSE);
    }
    e->level = level;
}

/*
 * TRM Table 6-129 index @ev, @times times, to the CTSET2's counters: one
 * pulse each on its "event" input @ev + 1 (CTCRn INPSEL @ev + 1)
 */
static void vpac_top_ctset_event(TIJ784S4VpacState *s, unsigned ev,
                                 uint32_t times)
{
    Object *ct = object_resolve_path_component(OBJECT(s), "ctset2");
    qemu_irq in;

    if (!ct || ev + 1 >= TI_K3_CTSET2_NEVT) {
        return;
    }
    in = qdev_get_gpio_in_named(DEVICE(ct), "event", ev + 1);
    for (uint32_t i = 0; i < times; i++) {
        qemu_irq_pulse(in);
    }
}

/* VISS INTD bits ORed into viss_err (Table 6-129 note 1), LDC into ldc_err */
#define VPAC_VISS_ERR_BITS      0x00eff9f1u
#define VPAC_LDC_ERR_BITS       0x000001bfu

/*
 * HW-VERIFY(vpac): each INTD event the model raises for VISS (group 0), LDC (1), MSC / NF (2) and the HTS PIPE_DONE (3) is also the CTSET event of TRM Table 6-129 with the same name, and the ORed error events (viss_err, ldc_err, msc_err, nf_err) pulse once per error event, also when the INTD event is not enabled; TI: Table 6-129 and its notes 1 and 2 name the signals ORed, silent on whether two errors at once give one pulse; check: on an EVM count Event(56) (NF frame done, CTCR0 = 0x00390001, CTGNBL0 = 1) with every INTD ENABLE_REG of VPAC0 0 and run one PDK vhwa_nf_test frame: CTCNTR0 = 1
 */
static void vpac_top_ctset_intd(TIJ784S4VpacState *s, int k, int bit)
{
    static const int8_t viss[32] = {
        [3] = 1, [9] = 16, [10] = 17, [20] = 36, [24] = 37,
    };
    int ev = -1;

    switch (k) {
    case 0:
        ev = (VPAC_VISS_ERR_BITS & BIT(bit)) ? 0 : viss[bit] ? viss[bit] : -1;
        break;
    case 1:
        ev = (VPAC_LDC_ERR_BITS & BIT(bit)) ? 39 : bit == 6 ? 49 : -1;
        break;
    case 2:
        ev = bit == 0 ? 52 : bit == 1 ? 53 : bit == 2 || bit == 3 ? 51 :
             bit == 8 ? 56 : bit == 9 || bit == 10 ? 55 : -1;
        break;
    case 3:
        ev = bit < TI_VPAC_NUM_PIPES ? 100 + bit : -1;
        break;
    }
    if (ev >= 0) {
        vpac_top_ctset_event(s, ev, 1);
    }
}

static bool vpac_top_realize(TIJ784S4VpacState *s, Error **errp)
{
    DeviceState *ct = qdev_new(TYPE_TI_K3_CTSET2);
    TIVpacCtsetIrq *e = g_new0(TIVpacCtsetIrq, 1);

    object_property_add_child(OBJECT(s), "ctset2", OBJECT(ct));
    qdev_prop_set_uint32(ct, "num-counters", 8);
    qdev_prop_set_uint32(ct, "num-match-timers", 4);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ct), errp)) {
        g_free(e);
        return false;
    }
    memory_region_add_subregion_overlap(&s->iomem, VPAC_CTSET2_BASE,
                                        sysbus_mmio_get_region(
                                            SYS_BUS_DEVICE(ct), 0), 1);
    e->s = s;
    sysbus_connect_irq(SYS_BUS_DEVICE(ct), 0,
                       qemu_allocate_irq(vpac_top_ctset_irq, e, 0));
    qdev_init_gpio_in_named(DEVICE(s), vpac_top_dbg_in, TI_VPAC_DBG_IN, 2);
    qdev_init_gpio_out_named(DEVICE(s), s->dbg_out, TI_VPAC_DBG_OUT,
                             TI_VPAC_NUM_DBG_OUT);
    return true;
}

/* A VPAC module reset (LPSC) resets its CTSET2 as well */
static void vpac_top_reset(TIJ784S4VpacState *s)
{
    Object *ct = object_resolve_path_component(OBJECT(s), "ctset2");

    if (ct) {
        device_cold_reset(DEVICE(ct));
    }
    s->dbg_in = BIT(DBG_IN_EMU0);       /* EMU0 idles high */
    s->pipe_frozen = 0;
    for (int i = 0; i < TI_VPAC_NUM_DBG_OUT; i++) {
        qemu_set_irq(s->dbg_out[i], 0);
    }
}

/* ---- INTD vectors --------------------------------------------------- */

/*
 * HW-VERIFY(vpac): INTR_VECTOR_REG_LEVEL/PULSE_VPAC_OUT_n reads group * 32 + bit of the lowest event that is both enabled and pending in that line's level or pulse set, 0 when none is; TI: sheet 248 "Interrupt Vector" only, TRM 6.7.2.4 silent (the CPSW INTD reading, ti-k3-cpsw.c, is the same); check: on an EVM enable 0x0380410C bit 9 and 0x03804104 bit 6 (level set, line 0, groups 3 and 1), set both in STATUS (0x0380450C = 0x200, 0x03804504 = 0x40) and read 0x03804A80: 0x26 means the model is right
 */
static uint32_t vpac_intd_vector(TIJ784S4VpacState *s, int set, int n)
{
    for (int k = 0; k < 8; k++) {
        uint32_t pend = V(INTD_STATUS(set, n, k)) & V(INTD_ENABLE(set, n, k));

        if (pend) {
            return k * 32 + ctz32(pend);
        }
    }
    return 0;
}

/* The value a read of @off returns, @v the register file's */
static uint32_t vpac_top_read(TIJ784S4VpacState *s, hwaddr off, uint32_t v)
{
    if (off == HTS_PIPE_DBG_CNTL) {
        /* HW-VERIFY(vpac): PIPE_DBG_CNTL.DEBUG_STATE reads 1 while the HTS is halted (DBG_CNTL.DBG_EXE_STAT) and 0 otherwise; TI: sheet 248 PIPE_DBG_CNTL DEBUG_STATE "current state of debug activity", the 3-bit encoding is silent; check: on an EVM write 0x03810050 = 1 and read 0x03810048 bits 19:17, then write 0x03810050 = 0 and read them again */
        return deposit32(v, 17, 3,
                         (V(HTS_DBG_CNTL) & DBG_EXE_STAT) ? 1 : 0);
    }
    if (off >= INTD_VEC_LEVEL(0) && off < INTD_VEC_PULSE(TI_VPAC_NUM_OUT)) {
        int i = (off - INTD_VEC_LEVEL(0)) / 4;

        return vpac_intd_vector(s, i / TI_VPAC_NUM_OUT, i % TI_VPAC_NUM_OUT);
    }
    return v;
}

/* ---- HTS hardware events -------------------------------------------- */

/*
 * HW-VERIFY(vpac): an hts_event starts every pipeline with HW_EN 1 whose HW_EN_EVTSELECT names an HTS_EVENT_GEN that selects it and whose PIPE_EN is 0 (a running one ignores it); HW_EN stays set, so the pipeline starts again on the next event; TI: sheet 248 PIPELINE_CONTROL_p HW_EN / HW_EN_EVTSELECT and HTS_EVENT_GENk only, TRM 6.7.2.8 silent; check: on an EVM set HTS_EVENT_GEN0 (0x03810054) = 24 (pipeline_eop[0]) and PIPELINE_CONTROL_1 (0x03810004) = 0x2, run one PDK vhwa_ldc_test frame on pipeline 0 and read PIPELINE_CONTROL_1 bit 0 and the INTD PIPE_DONE_1 status
 */
static void vpac_top_hts_event(TIJ784S4VpacState *s, unsigned ev)
{
    for (int k = 0; k < HTS_NUM_EVENT_GEN; k++) {
        if (extract32(V(HTS_EVENT_GEN(k)), 0, 6) != ev) {
            continue;
        }
        for (int q = 0; q < TI_VPAC_NUM_PIPES; q++) {
            uint32_t c = V(HTS_PIPELINE_CONTROL(q));

            if ((c & PIPE_HW_EN) && extract32(c, 2, 3) == k &&
                !(c & PIPE_EN)) {
                V(HTS_PIPELINE_CONTROL(q)) = c | PIPE_EN;
                vpac_pipe_start(s, q);
            }
        }
    }
}

/* The tasks of scheduler @h in pipeline @p (as vpac_pipe_finish counts) */
static uint32_t vpac_top_tasks(TIJ784S4VpacState *s, int p,
                               const TIVpacHtsSched *h)
{
    uint32_t n = 0;

    if (h->hop && (V(h->hop) & HOP_HOP)) {
        n = extract32(V(h->hop), 1, 13);
    } else {
        for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
            const TIVpacHtsSched *g = &ti_vpac_hts_sched[i];

            if (g->hop && vpac_sched_in(s, g, p) && (V(g->hop) & HOP_HOP)) {
                n = MAX(n, extract32(V(g->hop), 1, 13));
            }
        }
    }
    return MAX(n, 1);
}

/* CTSET HTS events of HWA0, 2, 4, 5, 6: start (task start) at base */
static int vpac_top_ctset_hwa_base(unsigned hwa)
{
    static const int8_t base[HTS_NUM_EV_HWA] = {
        60, -1, 70, -1, 78, 82, 96, -1, -1,
    };

    return hwa < HTS_NUM_EV_HWA ? base[hwa] : -1;
}

/*
 * The HWA schedulers (HWA0-8) of pipeline @p raise @ev(hwa); the CTSET
 * sees init at the start, and start, done (once per task) and eop at the
 * end.
 * HW-VERIFY(vpac): the CTSET HTS events of an HWA are init when its pipeline starts and, when it is done, start and done once per task (the head-of-pipe HOP_THREAD_COUNT, at least 1) and eop; TI: Table 6-129 "HWA-n (task start)", "(task done)", "(init)", "(eop)", the timing and the task count are silent (the model has no time inside a frame); check: on an EVM count Event(98) (HWA6 task done, CTCR0 = 0x00620001, CTGNBL0 = 1) over one PDK vhwa_nf_test frame of height H: CTCNTR0 = H means the model is right
 */
static void vpac_top_hwa_events(TIJ784S4VpacState *s, int p, bool eop)
{
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        const TIVpacHtsSched *h = &ti_vpac_hts_sched[i];
        int b;

        if (h->dma || h->num >= HTS_NUM_EV_HWA || !vpac_sched_in(s, h, p)) {
            continue;
        }
        b = vpac_top_ctset_hwa_base(h->num);
        if (b >= 0 && eop) {
            uint32_t n = vpac_top_tasks(s, p, h);

            vpac_top_ctset_event(s, b, n);          /* start */
            vpac_top_ctset_event(s, b + 1, n);      /* done */
            vpac_top_ctset_event(s, b + 3, 1);      /* eop */
        } else if (b >= 0) {
            vpac_top_ctset_event(s, b + 2, 1);      /* init */
        }
        vpac_top_hts_event(s, eop ? HTS_EV_HWA_EOP(h->num)
                                  : HTS_EV_HWA_INIT(h->num));
    }
}

/*
 * HW-VERIFY(vpac): hwa_init[n] fires when a pipeline holding HWAn's scheduler starts (the scheduler's init), hwa_eop[n] and then pipeline_eop[p] when it is done; TI: sheet 248 HTS_EVENT_GEN0 names the signals only, TRM Table 6-129 lists HWA "init" and "eop" as CTSET events without timing; check: on an EVM set HTS_EVENT_GEN0 (0x03810054) = 2 (hwa_init[2]) and PIPELINE_CONTROL_1 = 0x2, start an LDC frame on pipeline 0: pipeline 1 starting at once means the model is right
 */
static void vpac_top_pipe_started(TIJ784S4VpacState *s, int p)
{
    s->pipe_frozen &= ~BIT(p);
    vpac_top_hwa_events(s, p, false);
    vpac_top_freeze(s, p);
}

static void vpac_top_pipe_done(TIJ784S4VpacState *s, int p)
{
    vpac_top_hwa_events(s, p, true);
    vpac_top_hts_event(s, HTS_EV_PIPE_EOP(p));
}

/* ---- HTS debug ------------------------------------------------------ */

/*
 * HW-VERIFY(vpac): DBG_HALT holds every active pipeline that has PIPE_DBG_DIS_p 0 at its next frame end (the halt "completes" at once: DBG_HALT_USER and DBG_EXE_STAT read 1 right after the write), no HTS watchdog fires for a halted pipeline, and clearing DBG_HALT lets them finish; TI: sheet 248 DBG_CNTL / PIPE_DBG_CNTL field text, what a halt stops inside the HTS is silent; check: on an EVM write 0x03810050 = 1, read it (0x881 expected), start a PDK vhwa_ldc_test frame, PIPELINE_CONTROL_0 stays 1; write 0x03810050 = 0: the frame completes and 0x03810050 reads 2
 */
static bool vpac_top_pipe_halted(TIJ784S4VpacState *s, int p)
{
    return (V(HTS_DBG_CNTL) & DBG_HALT) &&
           !(V(HTS_PIPE_DBG_CNTL) & BIT(p));
}

/*
 * HW-VERIFY(vpac): a debug halt stops a debug-enabled pipeline's frame where it is, and the resume lets it run the rest of its frame (the time left at the halt; a pipeline started while halted runs its whole frame after the resume); TI: TRM 6.7.2.10 "halting a pipeline is achieved by not granting thread start to HWA", "VISS, MSC and NF modules halt at line boundary, and LDC halts at block boundary", the model has no lines or blocks (a frame is one span of frame-ns), so its halt boundary is the instant of the halt; check: on an EVM start a long PDK vhwa_msc_test frame, halt (0x03810050 = 1) after about half of its time, wait, resume (write 0) and time PIPE_DONE from the resume: about half a frame means the model is right
 */
static void vpac_top_freeze(TIJ784S4VpacState *s, int p)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!(s->pipe_active & BIT(p)) || (s->pipe_stalled & BIT(p)) ||
        !vpac_top_pipe_halted(s, p) || !timer_pending(&s->pipe_timer[p])) {
        return;
    }
    s->pipe_left_ns[p] = MAX(timer_expire_time_ns(&s->pipe_timer[p]) - now,
                             0);
    timer_del(&s->pipe_timer[p]);
    s->pipe_frozen |= BIT(p);
    s->pipe_stalled |= BIT(p);
    trace_ti_vpac_pipe(s->instance, p, "halted");
}

/* The time pipeline @p still runs once nothing holds it */
static int64_t vpac_top_resume_ns(TIJ784S4VpacState *s, int p)
{
    if (s->pipe_frozen & BIT(p)) {
        s->pipe_frozen &= ~BIT(p);
        return s->pipe_left_ns[p];
    }
    return vpac_frame_span_ns(s, p);
}

/*
 * HW-VERIFY(vpac): the HTS enters the halted state at once on a halt request (every point is a halt boundary in the model): DBG_HALT, DBG_EXE_STAT and the cause (DBG_HALT_USER for a DBG_HALT write 0 -> 1, DBG_HALT_EMU0 for an EMU0 trigger, DBG_HALT_STEP after a single step) read 1; on entry dbg_attn goes high until the resume, EMU0 out pulses when DBG_EMU0_CNTL is 1 (Stopping) and is driven high / low for 4 / 5 (a DBG_EMU0_CNTL written while halted takes effect at the next entry, or at once for 4 / 5 when not halted), and the CTI halted trigger is high from an EMU0 halt to its resume (a level, not the CoreSight request/acknowledge handshake); TI: TRM 6.7.2.10 "dbg_attn output after processing external halt request and when VPAC halts debug enabled pipelines", "CTI compliant out halted trigger after processing external halt request and reaching halted state", sheet 248 DBG_CNTL DBG_EMU0_CNTL table and NOTE, which of EMU0 and the CTI ports carries the halted trigger is silent; check: on an EVM with a CCS debug session on the VPAC0 HTS, set DBG_EMU0_CNTL (0x03810050 bits 19:16) = 1 and DBG_HALT = 1, watch the debug cross-trigger (EMU0 pin) and the dbg_attn status in the DebugSS
 */
static void vpac_top_dbg_halt(TIJ784S4VpacState *s, uint32_t why)
{
    uint32_t c = V(HTS_DBG_CNTL);

    if (c & DBG_EXE_STAT) {
        V(HTS_DBG_CNTL) = c | DBG_HALT;     /* already halted */
        return;
    }
    V(HTS_DBG_CNTL) = c | DBG_HALT | DBG_EXE_STAT | why;
    for (int p = 0; p < TI_VPAC_NUM_PIPES; p++) {
        vpac_top_freeze(s, p);
    }
    qemu_set_irq(s->dbg_out[DBG_OUT_ATTN], 1);
    if (why == DBG_HALT_EMU0) {
        qemu_set_irq(s->dbg_out[DBG_OUT_HALTED], 1);
    }
    switch (DBG_EMU0_CNTL(c)) {
    case 1:
        qemu_irq_pulse(s->dbg_out[DBG_OUT_EMU0]);
        break;
    case 4:
    case 5:
        qemu_set_irq(s->dbg_out[DBG_OUT_EMU0], DBG_EMU0_CNTL(c) == 4);
        break;
    }
}

/*
 * HW-VERIFY(vpac): a resume (DBG_HALT written 0, or a rising edge of the external sync trigger while halted) clears DBG_HALT, the halt causes and DBG_EXE_STAT, sets the sticky DBG_RESTART and lowers dbg_attn and the halted trigger; with DBG_SINGLE_STEP_EN set the HTS halts again at once with DBG_HALT_STEP (it starts no task: the HTS has no instruction to step, and TI allows a step that executes none); TI: sheet 248 DBG_CNTL DBG_HALT: a synchronous run request from hardware acts the same; DBG_RESTART can also be set when a synchronous run takes the accelerator out of halt; DBG_SINGLE_STEP_EN note 1: a step may execute one instruction or none before halting again; TRM 6.7.2.10: a halted HTS waits for an external sync trigger or a resume by configuration; check: on an EVM write 0x03810050 = 5, then 4 and read it: 0x487 means the model is right
 */
static void vpac_top_dbg_resume(TIJ784S4VpacState *s)
{
    uint32_t c = V(HTS_DBG_CNTL);

    c &= ~(DBG_HALT | DBG_HALT_WHY | DBG_EXE_STAT);
    V(HTS_DBG_CNTL) = c | DBG_RESTART;
    qemu_set_irq(s->dbg_out[DBG_OUT_ATTN], 0);
    qemu_set_irq(s->dbg_out[DBG_OUT_HALTED], 0);
    if (c & DBG_SINGLE_STEP_EN) {
        vpac_top_dbg_halt(s, DBG_HALT_STEP);
    }
}

/*
 * HW-VERIFY(vpac): EMU0 (line 0) halts on its falling edge only while DBG_EMU0_EN is 1 and the HTS is not halted, and idles high (out of reset a single drive low halts); the external sync trigger (line 1) resumes on its rising edge and does nothing when the HTS is not halted; TI: sheet 248 DBG_CNTL DBG_EMU0_EN "enables halting on the falling edge of the EMU0 input", TRM 6.7.2.10 names ext_halt, ext_sync, hwa_halted as CTI async triggers (ARM CoreSight request/acknowledge protocol, modelled as levels); check: on an EVM set DBG_EMU0_EN (0x03810050 = 0x20), fire the DebugSS cross trigger mapped to the VPAC0 EMU0 input and read 0x03810050: 0x10A1 means the model is right
 */
static void vpac_top_dbg_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;
    bool was = s->dbg_in & BIT(n);

    s->dbg_in = deposit32(s->dbg_in, n, 1, level != 0);
    if (n == DBG_IN_EMU0 && was && !level &&
        (V(HTS_DBG_CNTL) & DBG_EMU0_EN) && !(V(HTS_DBG_CNTL) & DBG_HALT)) {
        vpac_top_dbg_halt(s, DBG_HALT_EMU0);
    } else if (n == DBG_IN_SYNC && !was && level &&
               (V(HTS_DBG_CNTL) & DBG_HALT)) {
        vpac_top_dbg_resume(s);
        if (s->pipe_stalled) {
            vpac_pipes_recheck(s);
        }
    }
}

/*
 * HW-VERIFY(vpac): ABORT_DEBUG written 1 while the HTS is halted ends the debug activity: DBG_HALT, the halt causes and DBG_EXE_STAT clear, dbg_attn and the CTI halted trigger go low, but unlike a resume DBG_RESTART is not set and DBG_SINGLE_STEP_EN does not halt again; the pipelines the halt held finish as after a resume; written while not halted it does nothing; TI: sheet 248 PIPE_DBG_CNTL ABORT_DEBUG "abort debug activity on debug enabled pipelines", what the abort does to DBG_CNTL and to the held pipelines is silent; check: on an EVM write 0x03810050 = 1 (halt), start a PDK vhwa_ldc_test frame, write 0x03810048 = 0x10000 and read 0x03810050 (0 expected) and PIPELINE_CONTROL_0 after 1 ms (0 expected)
 */
static void vpac_top_dbg_abort(TIJ784S4VpacState *s)
{
    V(HTS_DBG_CNTL) &= ~(DBG_HALT | DBG_HALT_WHY | DBG_EXE_STAT);
    qemu_set_irq(s->dbg_out[DBG_OUT_ATTN], 0);
    qemu_set_irq(s->dbg_out[DBG_OUT_HALTED], 0);
}

/* After the register file took the write of @v to @off (@old before) */
static void vpac_top_write(TIJ784S4VpacState *s, hwaddr off, uint32_t old,
                           uint32_t v)
{
    uint32_t nv;

    switch (off) {
    case HTS_DBG_CNTL:
        nv = V(off) & ~DBG_RESTART;
        nv |= old & DBG_RESTART & ~(v & DBG_RESTART);
        V(off) = nv;
        if ((nv & DBG_HALT) && !(old & DBG_HALT)) {
            vpac_top_dbg_halt(s, DBG_HALT_USER);
        } else if (!(nv & DBG_HALT) && (old & DBG_HALT)) {
            vpac_top_dbg_resume(s);
        }
        /* not halted: EMU0 out follows a new DBG_EMU0_CNTL at once */
        if (!(V(off) & DBG_EXE_STAT) &&
            DBG_EMU0_CNTL(nv) != DBG_EMU0_CNTL(old)) {
            qemu_set_irq(s->dbg_out[DBG_OUT_EMU0], DBG_EMU0_CNTL(nv) == 4);
        }
        break;
    case HTS_PIPE_DBG_CNTL:
        if ((v & PIPE_ABORT_DEBUG) && (V(HTS_DBG_CNTL) & DBG_EXE_STAT)) {
            vpac_top_dbg_abort(s);
        }
        break;
    }
}
