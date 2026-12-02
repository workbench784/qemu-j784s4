/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 VPAC Noise Filter (NF) sub-block: behaviour on top of the
 * register file of ti-j784s4-vpac.c (included there; uses its V(),
 * vpac_intd_event() and HTS helpers).
 *
 * Registers: workbook J784S4_Registers_Public_20250808 sheet 248_VPAC0,
 * regions VPAC_NF_S_VBUSP_MMR_VBUSP_NF_CFG (+0x0C2000) and
 * VPAC_NF_LSE_CFG_VP (+0x0C3000); TRM SPRUJ52E 6.7.6.
 *
 * Modelled here:
 * - NF LSE STATUS_IDLE_MODE (TRM 6.7.6.4.2): 1 (ACTIVE) per port and
 *   channel while the NF runs a frame: the read port and input channel
 *   when SRC_BUF_BA.ENABLE, the write port and output channel when
 *   DST_BUF_BA.ENABLE; 0 (IDLE) otherwise.
 * - NF_SL2_READ_ERROR / NF_SL2_WRITE_ERROR (TRM 6.7.6.3.2.2-3): a non-zero
 *   VBUSM status on the named GPIO input "nf-sl2-err" (line status 1-7 a
 *   read, 8 + status a write; the SL2 side connects it) is kept as the
 *   last error in STATUS_ERROR VM_RD_ERR / VM_WR_ERR (channel 0, the NF's
 *   only channel) and pulses INTD event 2.10 / 2.9.
 * - Frame start (PIPE_EN of a pipeline with HWA6): the NF and NF LSE
 *   settings TI marks invalid or reserved are logged as guest errors.
 * - Frame start with a mode the model has no data path for (LSE CFG_LSE
 *   PSA_EN, LOOPBACK_EN, DEBUG.BYPASS): logged as unimplemented, the frame
 *   still runs (TI's PDK reads PSA_SIGNATURE after a frame with PSA_EN).
 * - Clock stop (TRM 6.7.6.6.5): the request "clkstop-req" (the SoC wires
 *   the VPAC's MAIN PSC0 LPSC, 106 / 112) is acknowledged on "clkstop-ack"
 *   at once while the NF is idle; requested during a frame (software has
 *   not idled the NF first, a guest error) the acknowledge waits for the
 *   frame's end. Once acknowledged NF_CLK is off: HWA6 does not run, so a
 *   frame with the NF started while the request is up (no new work allowed,
 *   a guest error) holds until the request drops, the acknowledge with it.
 * The NF frame itself (HWA6 tasks, NF_FRAME_DONE INTD 2.8, gating by VPAC
 * ENABLE.NF) is the HTS run-to-done of ti-j784s4-vpac.c.
 *
 * Not modelled (no SL2 memory, no pixels): the filter (CONTROL, CENTER_
 * WEIGHT, WEIGHT_LUT, DEBUG.BYPASS are stored only), DEBUG IN_COUNT /
 * OUT_COUNT / T_STATE (read 0, idle), LSE loopback, PSA_SIGNATURE (reads 0),
 * LSE DBG_j (read 0).
 *
 * HW-VERIFY(vpac-nf): the NF LSE debug words DBG_0..DBG_4 are at 0x038C31E0-0x038C31F0 (VPAC1 0x03CC31E0), 0xA0 after PSA_SIGNATURE as in the LDC, MSC and VISS LSEs, and 0x038C3230 is no register; TI: sheet 248 DBG_j gives "Offset 230h + (j * 4h)" (0x038C3230 from the region base 0x038C3000 its other rows use, past the 0x200 bytes TRM Table 2-1 gives NF_LSE_CFG_VP) but instance address 038C 31E0h; check: on an EVM read 0x038C31E0-0x038C31F0 and 0x038C3230-0x038C3240 while a PDK vhwa_nf_test frame runs: changing debug status at the first and 0 (or a bus error) at the second means the model is right
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define NF_CONTROL              0x0c2004
#define NF_DEBUG                0x0c2080
#define   NF_DEBUG_BYPASS       BIT(31)
#define NF_LSE_STATUS_ERROR     0x0c3004
#define NF_LSE_STATUS_IDLE_MODE 0x0c3008
#define   NF_IDLE_VM_RD_PORT    BIT(0)
#define   NF_IDLE_VM_WR_PORT    BIT(1)
#define   NF_IDLE_LSE_IN_CHAN   BIT(4)
#define   NF_IDLE_LSE_OUT_CHAN  BIT(12)
#define NF_LSE_CFG_LSE          0x0c300c
#define   NF_CFG_LSE_PSA_EN     BIT(8)
#define   NF_CFG_LSE_LOOPBACK_EN BIT(0)
#define NF_LSE_SRC_CFG          0x0c3010
#define NF_LSE_SRC_BUF_BA       0x0c3020
#define NF_LSE_DST_BUF_CFG      0x0c3050
#define NF_LSE_DST_BUF_BA       0x0c305c
#define   NF_BUF_ENABLE         BIT(31)
#define NF_HWA                  6
#define EV_NF_FRAME_DONE        8       /* group EV_MSC_NF */
#define EV_NF_SL2_WR_ERR        9
#define EV_NF_SL2_RD_ERR        10
#define TI_VPAC_NF_SL2_ERR      "nf-sl2-err"

/* Is the NF processing a frame: HWA6 in an active pipeline, not gated */
static bool vpac_nf_busy(TIJ784S4VpacState *s)
{
    const TIVpacHtsSched *h = vpac_hwa_sched(NF_HWA);

    if (!h || !vpac_hwa_runs(s, NF_HWA)) {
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
 * HW-VERIFY(vpac-nf): NF LSE STATUS_IDLE_MODE reads ACTIVE for the read port and input channel (SRC_BUF_BA.ENABLE) and the write port and output channel (DST_BUF_BA.ENABLE) from PIPE_EN of the NF's pipeline until its end of frame, and IDLE while the NF is gated (VPAC ENABLE.NF clear) or the frame is over; TI: sheet 248 STATUS_IDLE_MODE "0: IDLE 1: ACTIVE", whether the ports drop to idle between line tasks is silent (TI PDK vhwa_m2mNfApi.c expects 0 after a frame); check: on an EVM read 0x038C3008 while a PDK vhwa_nf_test frame of 1920x1080 runs and after it: 0x1013 during, 0 after means the model is right
 */
static uint32_t vpac_nf_read(TIJ784S4VpacState *s, hwaddr off, uint32_t v)
{
    if (off == NF_LSE_STATUS_IDLE_MODE) {
        v = 0;
        if (vpac_nf_busy(s)) {
            if (V(NF_LSE_SRC_BUF_BA) & NF_BUF_ENABLE) {
                v |= NF_IDLE_VM_RD_PORT | NF_IDLE_LSE_IN_CHAN;
            }
            if (V(NF_LSE_DST_BUF_BA) & NF_BUF_ENABLE) {
                v |= NF_IDLE_VM_WR_PORT | NF_IDLE_LSE_OUT_CHAN;
            }
        }
    }
    return v;
}

/*
 * HW-VERIFY(vpac-nf): an SL2 error response neither stops nor ends the NF frame (the frame still completes through the HTS); a later error overwrites the kept status of the same direction and a status of 0 changes nothing; TI: TRM 6.7.6.3.2.2-3 "stores the last non-zero rstatus/sstatus value", what the LSE does with the failed transfer is silent; check: on an EVM point NF LSE SRC_BUF_BA (0x038C3020) outside the SL2 size, run a PDK vhwa_nf_test frame and read 0x038C3004, STATUS_REG_LEVEL_VPAC_OUT_2_2 (0x03804548, bits 10 and 9 with them enabled) and PIPELINE_CONTROL of the pipeline
 */
static void vpac_nf_sl2_err_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;
    uint32_t status = n & 7;

    if (!level || !status) {
        return;
    }
    if (n & 8) {
        /* VM_WR_ERR 14:8: channel 14:11 (0), status 10:8 */
        V(NF_LSE_STATUS_ERROR) = deposit32(V(NF_LSE_STATUS_ERROR), 8, 7,
                                           status);
        vpac_intd_event(s, EV_MSC_NF, EV_NF_SL2_WR_ERR);
    } else {
        /* VM_RD_ERR 4:0: channel 4:3 (0), status 2:0 */
        V(NF_LSE_STATUS_ERROR) = deposit32(V(NF_LSE_STATUS_ERROR), 0, 5,
                                           status);
        vpac_intd_event(s, EV_MSC_NF, EV_NF_SL2_RD_ERR);
    }
}

/*
 * The NF clock stop acknowledge (TRM 6.7.6.6.5): up while the request is up
 * and the NF idle, held once given until the request drops.
 * HW-VERIFY(vpac-nf): the NF's clock stop request is the one of the VPAC's MAIN PSC0 LPSC (106 VPAC0, 112 VPAC1), raised by a GO that turns the LPSC's clock off, and an LPSC GO to Disable while an NF frame runs stays pending (PTSTAT GOSTAT 1, MDSTAT Enable) until the frame ends; the acknowledge then holds HWA6 (a pipeline with the NF started meanwhile holds until the LPSC is enabled again); TI: 6.7.6.6.5 names nf_clkstop_req / nf_clkstop_ack, says software must idle the NF before the request and that no new work may come until request and acknowledge drop, and that the acknowledge comes within 10 cycles of the request; where the request comes from and what the NF does when it is not idle are silent; check: on an EVM start a PDK vhwa_nf_test frame of 1920x1080, at once write MDCTL_106 0x00400BA8 = 2 and PTCMD 0x00400120 = BIT(29), read PTSTAT 0x00400128 (model: bit 29 set until the frame's NF_FRAME_DONE) and MDSTAT_106 0x004009A8
 */
static void vpac_nf_cs_eval(TIJ784S4VpacState *s)
{
    bool ack = s->nf_cs_req && (s->nf_cs_ack || !vpac_nf_busy(s));

    if (ack == s->nf_cs_ack) {
        return;
    }
    s->nf_cs_ack = ack;
    qemu_set_irq(s->nf_cs_ack_out, ack);
    if (!ack && s->pipe_stalled) {
        vpac_pipes_recheck(s);      /* NF_CLK on again: held frames go on */
    }
}

/* The VPAC LPSC's clock stop request, a level */
static void vpac_nf_cs_req_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;

    if (level && !s->nf_cs_req && vpac_nf_busy(s)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: NF clock stop "
                      "requested during a frame: acknowledged at its end "
                      "(TRM 6.7.6.6.5: idle the NF first)\n", s->instance);
    }
    s->nf_cs_req = level;
    vpac_nf_cs_eval(s);
}

/* Device reset: the request is an input, kept; acknowledged again */
static void vpac_nf_cs_reset(TIJ784S4VpacState *s)
{
    if (s->nf_cs_ack) {
        s->nf_cs_ack = false;
        qemu_set_irq(s->nf_cs_ack_out, 0);
    }
    vpac_nf_cs_eval(s);
}

static bool vpac_nf_cs_needed(void *opaque)
{
    TIJ784S4VpacState *s = opaque;

    return s->nf_cs_req || s->nf_cs_ack;
}

static const VMStateDescription vmstate_vpac_nf_clkstop = {
    .name = "ti-j784s4-vpac/nf-clkstop",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = vpac_nf_cs_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(nf_cs_req, TIJ784S4VpacState),
        VMSTATE_BOOL(nf_cs_ack, TIJ784S4VpacState),
        VMSTATE_END_OF_LIST()
    }
};

static void vpac_nf_realize(TIJ784S4VpacState *s)
{
    qdev_init_gpio_in_named(DEVICE(s), vpac_nf_sl2_err_in,
                            TI_VPAC_NF_SL2_ERR, 16);
    qdev_init_gpio_in_named(DEVICE(s), vpac_nf_cs_req_in, "clkstop-req", 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->nf_cs_ack_out, "clkstop-ack", 1);
}

/* bits of a pixel container (CNTRSZ) and a pixel width (PW), 0: reserved */
static const uint8_t nf_cntr_bits[4] = { 8, 12, 16, 0 };

static void vpac_nf_bad(TIJ784S4VpacState *s, const char *what)
{
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: NF frame: %s\n",
                  s->instance, what);
}

/* Pipeline @p starts: check what TI's sheet calls invalid for the NF */
static void vpac_nf_pipe_start(TIJ784S4VpacState *s, int p)
{
    static const uint8_t src_pw_bits[4] = { 8, 12, 14, 16 };
    static const uint8_t dst_pw_bits[4] = { 8, 12, 0, 16 };
    const TIVpacHtsSched *h = vpac_hwa_sched(NF_HWA);
    uint32_t src = V(NF_LSE_SRC_CFG), dst = V(NF_LSE_DST_BUF_CFG);
    uint32_t ctl = V(NF_CONTROL);
    unsigned c, w;

    if (!h || !vpac_sched_in(s, h, p)) {
        return;
    }
    /* TRM 6.7.6.6.5: no new work until request and acknowledge drop */
    if (s->nf_cs_req) {
        vpac_nf_bad(s, "started while the NF clock stop request is up: "
                    "held until it drops");
    }
    /* sheet 248 SRC_BUF_BA.ENABLE: at least one input buffer enabled */
    if (!(V(NF_LSE_SRC_BUF_BA) & NF_BUF_ENABLE)) {
        vpac_nf_bad(s, "LSE SRC_BUF_BA.ENABLE is 0");
    }
    /* sheet 248 SRC_CFG: "valid=1..5 / 0..4 / 0..2 for nf" */
    if (extract32(src, 8, 4) < 1 || extract32(src, 8, 4) > 5) {
        vpac_nf_bad(s, "LSE SRC_CFG.KERN_SZ_HEIGHT not 1..5");
    }
    if (extract32(src, 12, 4) > 4) {
        vpac_nf_bad(s, "LSE SRC_CFG.KERN_LN_OFFSET not 0..4");
    }
    if (extract32(src, 16, 3) > 2 || extract32(src, 19, 3) > 2) {
        vpac_nf_bad(s, "LSE SRC_CFG.KERN_BPAD_SZ/KERN_TPAD_SZ not 0..2");
    }
    /* sheet 248 SRC_CFG / DST_BUF_CFG: container reserved or narrower */
    c = nf_cntr_bits[extract32(src, 2, 2)];
    w = src_pw_bits[extract32(src, 0, 2)];
    if (!c || c < w) {
        vpac_nf_bad(s, "LSE SRC_CFG pixel container reserved or narrower "
                    "than the pixel width");
    }
    c = nf_cntr_bits[extract32(dst, 2, 2)];
    w = dst_pw_bits[extract32(dst, 0, 2)];
    if (!c || !w || c < w) {
        vpac_nf_bad(s, "LSE DST_BUF_CFG pixel container or width reserved, "
                    "or container narrower than the width");
    }
    /*
     * sheet 248 CONTROL: SUB_TABLE_SELECT picks one of the 1 << NUM_SUB_
     * TABLES sub-tables when ADAPTIVE_MODE is 0
     */
    if (!extract32(ctl, 2, 1) &&
        extract32(ctl, 29, 3) >= (1u << extract32(ctl, 27, 2))) {
        vpac_nf_bad(s, "CONTROL.SUB_TABLE_SELECT beyond NUM_SUB_TABLES");
    }
    /* modes with no data path in the model: the frame runs without them */
    if (V(NF_LSE_CFG_LSE) & NF_CFG_LSE_PSA_EN) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-vpac%u: NF LSE PSA_EN: no "
                      "signature, PSA_SIGNATURE stays 0\n", s->instance);
    }
    if (V(NF_LSE_CFG_LSE) & NF_CFG_LSE_LOOPBACK_EN) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-vpac%u: NF LSE loopback not "
                      "modelled\n", s->instance);
    }
    if (V(NF_DEBUG) & NF_DEBUG_BYPASS) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-vpac%u: NF DEBUG.BYPASS: no "
                      "pixels copied\n", s->instance);
    }
}
