/*
 * TI J784S4 VPAC Multi-Scaler (MSC): behaviour of its core (MSC_CFG_VP_CFG_VP,
 * window offset 0x0c0000) and LSE (MSC_CFG_VP_LSE_CFG_VP, 0x0c0800)
 * registers on top of the register file.  Included by ti-j784s4-vpac.c;
 * uses its V(), vpac_hwa_sched() and vpac_sched_in().
 *
 * TRM SPRUJ52E 6.7.5, workbook sheet 248_VPAC0:
 * - A thread t (HTS HWA4 = thread 0, HWA5 = thread 1, 6.7.5.4.2.1.1) runs
 *   only with CONTROL.MSC_ENABLE set, at least one of its input buffers
 *   enabled (SRC_BUF_BA_t_k.ENABLE) and at least one enabled output channel
 *   (DST_BUF_BA_j.ENABLE) mapped to it by DST_BUF_CFG_j.THREAD_MAP
 *   (6.7.5.4.3.3, 6.7.5.8.1.4).  Otherwise its frame never ends and the
 *   HTS pipeline holds (vpac_hwa_runs()).
 * - STATUS_IDLE_MODE reads ACTIVE for the input channel of each thread
 *   whose frame runs, for the output channels mapped to it and for the
 *   VBUSM read and write ports; IDLE otherwise.
 * - LSE_FR_DONE_EVT_0/1 (INTD group 2 bits 0/1, 6.7.5.3.2.1) at the end of
 *   a thread's frame: the HTS model in ti-j784s4-vpac.c (vpac_hwas[]).
 * - VPAC_MSC_LSE_SL2_RD_ERR / SL2_WR_ERR (6.7.5.3.2.2-3, Tables 6-170 /
 *   6-171): a non-zero VBUSM status on the named GPIO input "msc-sl2-err"
 *   (line bit 7 set: a write; bits 6:3 the channel, input 0-3 or output
 *   0-9; bits 2:0 the status; the SL2 side connects it) is kept with its
 *   channel as the last error in STATUS_ERROR VM_RD_ERR / VM_WR_ERR (R/W1TC,
 *   6.7.5.8.1.6) and pulses INTD event 2.2 / 2.3.
 * - Frame start with a mode the model has no data path for (LSE CFG_LSE
 *   PSA_EN, LOOPBACK_EN): logged as unimplemented, the frame still runs.
 *
 * Not modelled: the scaler data path (no SL2 memory in the model: no pixel
 * is read, filtered or written, so FILT_*, COEF_*, the formats, ROI,
 * loopback and PSA_SIGNATURE_j stay stored values; TRM 6.7.5.8.1.1: the
 * MSC checks none of its configuration), DBG_j (TI internal FSM state,
 * reads 0).  Nothing in the model drives "msc-sl2-err" (no SL2 memory).
 *
 * HW-VERIFY(vpac-msc): the MSC LSE PSA_SIGNATURE_0..9 words are at 0x038C0940-0x038C0964 and DBG_0..DBG_4 at 0x038C09E0-0x038C09F0 (the instance addresses of sheet 248, as in the LDC and NF LSEs); TI: the same rows give "Offset 190h + (j * 4h)" (0x038C0990, which is SRC1_CFG1) and "Offset 230h + (j * 4h)" (0x038C0A30) from the region base 0x038C0800; check: on an EVM read 0x038C0940 after a PDK vhwa_msc_test frame with CFG_LSE.PSA_EN (0x038C080C bit 8) set: a non-zero signature there means the model is right
 *
 * HW-VERIFY(vpac-msc): DST_BUF_CFG_j CH_DISABLED reads 0 on every MSC output channel whatever YUV422_OUT_EN holds (no MSC output is a YUV422 capable luma channel: TRM 6.7.5.4.2.1.1 lists single-plane pixel outputs only); TI: sheet 248 CH_DISABLED 1: the channel's logic serves inside the block to interleave YUV data; YUV422_OUT_EN applies only to an output that is a luma channel able to give YUV422; which MSC channels are is silent; check: on an EVM write 0x10000000 to 0x038C0850 and read 0x038C0860 bit 31
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define MSC_NUM_THREADS             2
#define MSC_NUM_OUT                 10
#define MSC_LSE_STATUS_IDLE_MODE    0x0c0808
#define   MSC_IDLE_VM_RD_PORT       BIT(0)
#define   MSC_IDLE_VM_WR_PORT       BIT(1)
#define   MSC_IDLE_IN_CHAN(t)       BIT(4 + (t))
#define   MSC_IDLE_OUT_CHAN(j)      BIT(12 + (j))
#define MSC_LSE_SRC_BUF_BA(t, k)    (0x0c0820 + (t) * 0x20 + (k) * 4)
#define MSC_LSE_NUM_SRC_BUF         4
#define MSC_LSE_DST_BUF_CFG(j)      (0x0c0850 + (j) * 0x10)
#define   MSC_DST_THREAD_MAP_SHIFT  7
#define MSC_LSE_DST_BUF_BA(j)       (0x0c085c + (j) * 0x10)
#define   MSC_BUF_ENABLE            BIT(31)
#define MSC_LSE_STATUS_ERROR        0x0c0804
#define MSC_LSE_CFG_LSE             0x0c080c
#define   MSC_CFG_LSE_LOOPBACK_EN   BIT(0)
#define   MSC_CFG_LSE_PSA_EN        BIT(8)
#define MSC_NUM_IN                  4
#define EV_MSC_SL2_RD_ERR           2       /* group EV_MSC_NF */
#define EV_MSC_SL2_WR_ERR           3
#define TI_VPAC_MSC_SL2_ERR         "msc-sl2-err"

static bool vpac_msc_out_on(TIJ784S4VpacState *s, int j, int t)
{
    int map = extract32(V(MSC_LSE_DST_BUF_CFG(j)),
                        MSC_DST_THREAD_MAP_SHIFT, 1);

    return (V(MSC_LSE_DST_BUF_BA(j)) & MSC_BUF_ENABLE) && map == t;
}

/*
 * HW-VERIFY(vpac-msc): an MSC thread whose input buffers (SRC_BUF_BA_t_0-3
 * ENABLE) are all disabled, or to which no enabled output channel is mapped
 * (DST_BUF_BA_j ENABLE with DST_BUF_CFG_j THREAD_MAP = t), never ends its
 * frame, so FR_DONE_EVT_t does not pulse and its HTS pipeline holds (watchdog
 * as for a gated HWA); TI: 6.7.5.8.1.4 and sheet SRC_BUF_BA "at least one
 * input buffer must be enabled" / "at least one input and output channel ...
 * for each HTS thread" state the rule for software, 6.7.5.3.2.1 FR_DONE needs
 * input and output EOF, what the hardware does when the rule is broken is
 * silent; check: on an EVM run a PDK vhwa_msc_test frame on MSC0 with every
 * DST_BUF_BA_j ENABLE (0x038C085C + 0x10j bit 31) cleared and read HWA4
 * PIPELINE_CONTROL (0x03810000 + 4n) PIPE_EN after 1 ms: still 1 means the
 * model is right
 */
static bool vpac_msc_thread_runs(TIJ784S4VpacState *s, int t)
{
    bool in = false;

    if (!(V(MSC_CONTROL) & MSC_ENABLE)) {
        return false;
    }
    for (int k = 0; k < MSC_LSE_NUM_SRC_BUF; k++) {
        if (V(MSC_LSE_SRC_BUF_BA(t, k)) & MSC_BUF_ENABLE) {
            in = true;
        }
    }
    if (!in) {
        return false;
    }
    for (int j = 0; j < MSC_NUM_OUT; j++) {
        if (vpac_msc_out_on(s, j, t)) {
            return true;
        }
    }
    return false;
}

/* Thread @t is inside a frame: its pipeline started and nothing gates it */
static bool vpac_msc_thread_busy(TIJ784S4VpacState *s, int t)
{
    const TIVpacHtsSched *h = vpac_hwa_sched(4 + t);

    if (!h || !(V(VPAC_TOP_ENABLE) & TOP_MSC_ENABLE) ||
        !vpac_msc_thread_runs(s, t)) {
        return false;
    }
    for (int p = 0; p < TI_VPAC_NUM_PIPES; p++) {
        if ((s->pipe_active & BIT(p)) && vpac_sched_in(s, h, p)) {
            return true;
        }
    }
    return false;
}

/*
 * HW-VERIFY(vpac-msc): MSC STATUS_IDLE_MODE reads 1 (ACTIVE) in LSE_IN_CHAN
 * bit t for each thread t inside a frame, in LSE_OUT_CHAN bit j for each
 * enabled output channel mapped to such a thread, and in VM_RD_PORT and
 * VM_WR_PORT while any thread is; all 0 between frames (no transfer is in
 * flight once the frame is done); TI: sheet 248 STATUS_IDLE_MODE gives the
 * bits (0 IDLE, 1 ACTIVE) and 6.7.5.4.2.1.1 one input channel per thread, how
 * long a channel stays ACTIVE inside a frame is silent; check: on an EVM read
 * 0x038C0808 while a long PDK vhwa_msc_test frame on MSC0 runs (expect 0x1013
 * for one output) and after it ends (expect 0)
 */
static uint32_t vpac_msc_idle_mode(TIJ784S4VpacState *s)
{
    uint32_t v = 0;

    for (int t = 0; t < MSC_NUM_THREADS; t++) {
        if (!vpac_msc_thread_busy(s, t)) {
            continue;
        }
        v |= MSC_IDLE_IN_CHAN(t) | MSC_IDLE_VM_RD_PORT | MSC_IDLE_VM_WR_PORT;
        for (int j = 0; j < MSC_NUM_OUT; j++) {
            if (vpac_msc_out_on(s, j, t)) {
                v |= MSC_IDLE_OUT_CHAN(j);
            }
        }
    }
    return v;
}

/* Read hook: the MSC registers whose value is the block's state */
static uint32_t vpac_msc_read(TIJ784S4VpacState *s, hwaddr off, uint32_t v)
{
    if (off == MSC_LSE_STATUS_IDLE_MODE) {
        return vpac_msc_idle_mode(s);
    }
    return v;
}

/*
 * HW-VERIFY(vpac-msc): an SL2 error response neither stops nor ends the MSC frame (the frame still completes through the HTS); a later error overwrites the kept status and channel of the same direction, and a status of 0 changes nothing; TI: TRM 6.7.5.3.2.2-3 "stores the last non-zero RSTATUS/WSTATUS value and the input/output channel number", what the LSE does with the failed transfer is silent; check: on an EVM point MSC LSE DST_BUF_BA_0 (0x038C085C) outside the SL2 size, run a PDK vhwa_msc_test frame and read 0x038C0804, STATUS_REG_LEVEL_VPAC_OUT_0_2 (0x03804508, bit 3 with it enabled) and PIPELINE_CONTROL of the pipeline
 */
static void vpac_msc_sl2_err_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;
    uint32_t status = n & 7, ch = extract32(n, 3, 4);

    if (!level || !status) {
        return;
    }
    if (n & 0x80) {
        if (ch >= MSC_NUM_OUT) {
            return;
        }
        /* VM_WR_ERR 14:8: channel 14:11, status 10:8 */
        V(MSC_LSE_STATUS_ERROR) = deposit32(V(MSC_LSE_STATUS_ERROR), 8, 7,
                                            (ch << 3) | status);
        vpac_intd_event(s, EV_MSC_NF, EV_MSC_SL2_WR_ERR);
    } else {
        if (ch >= MSC_NUM_IN) {
            return;
        }
        /* VM_RD_ERR 4:0: channel 4:3, status 2:0 */
        V(MSC_LSE_STATUS_ERROR) = deposit32(V(MSC_LSE_STATUS_ERROR), 0, 5,
                                            (ch << 3) | status);
        vpac_intd_event(s, EV_MSC_NF, EV_MSC_SL2_RD_ERR);
    }
}

static void vpac_msc_realize(TIJ784S4VpacState *s)
{
    qdev_init_gpio_in_named(DEVICE(s), vpac_msc_sl2_err_in,
                            TI_VPAC_MSC_SL2_ERR, 256);
}

/* Pipeline @p starts: modes of a running MSC thread with no data path here */
static void vpac_msc_pipe_start(TIJ784S4VpacState *s, int p)
{
    bool runs = false;

    for (int t = 0; t < MSC_NUM_THREADS; t++) {
        const TIVpacHtsSched *h = vpac_hwa_sched(4 + t);

        if (h && vpac_sched_in(s, h, p)) {
            runs = true;
        }
    }
    if (!runs) {
        return;
    }
    if (V(MSC_LSE_CFG_LSE) & MSC_CFG_LSE_PSA_EN) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-vpac%u: MSC LSE PSA_EN: no "
                      "signature, PSA_SIGNATURE_j stay 0\n", s->instance);
    }
    if (V(MSC_LSE_CFG_LSE) & MSC_CFG_LSE_LOOPBACK_EN) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-vpac%u: MSC LSE loopback not "
                      "modelled\n", s->instance);
    }
}
