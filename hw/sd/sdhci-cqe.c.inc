/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * eMMC command queueing engine (CQE) of an SD host controller: the CQHCI
 * registers and the engine behind them. Included by sdhci.c; property
 * "cqe", memory region "sdhci-cqhci" (sysbus mmio 1, 0x64 bytes: the
 * machine maps it at the host's offset 0x200).
 *
 * Sources: TI J784S4 register workbook 2025-08-08 sheets 160/159
 * (MMC_CTLCFG_CQ_* at 200h-260h: every field text quoted below is the
 * sheet's), TRM SPRUJ52E 12.3.6.4.2.4 (Command Queuing Driver Flow
 * Sequence: initialization, task issuance, execution and completion,
 * discard and clear, error detect and recovery), and as the second reading
 * TI's Linux 11.02.18 drivers/mmc/host/cqhci-core.c, cqhci.h, sdhci.c
 * (sdhci_cqe_enable(), sdhci_cqe_irq()) and sdhci_am654.c
 * (sdhci_am654_cqe_add_host(): CQE at 200h, 128-bit task descriptors,
 * CQHCI_QUIRK_SHORT_TXFR_DESC_SZ).
 *
 * Modelled
 * - CQ_CONFIG: CQ_ENABLE, TASK_DESC_SIZE (64/128-bit task descriptors),
 *   DCMD_ENA (slot 31 is a direct
 *   command). Clearing CQ_ENABLE clears the doorbell and the engine's
 *   context.
 * - The task descriptor list at CQ_TDL_BASE_ADDR(_UPBITS) (low 10 bits
 *   ignored): slot n = one task descriptor and one transfer descriptor.
 *   The transfer descriptor has the host's ADMA2 format, chosen by Host
 *   Control 1 DMA Select as Linux sets it (sdhci_cqe_enable()): 64-bit
 *   ADMA2 a 16-byte slot entry and 96-bit descriptors in a linked table,
 *   otherwise 8-byte descriptors. TRAN (Act 100b) names the task's one
 *   buffer, LINK (110b) a scatter list.
 * - CQ_TASK_DOOR_BELL (W1S): tasks are taken in the order of the doorbell
 *   writes, lowest index first within one write. A data task: CMD44
 *   QUEUED_TASK_PARAMS and CMD45 QUEUED_TASK_ADDRESS from the task
 *   descriptor, then CQ_DEV_PENDING_TASKS bit n; CMD13 SEND_QUEUE_STATUS
 *   (RCA from CQ_SEND_STS_CONFIG2) into CQ_DEV_QUEUE_STATUS; for a ready
 *   task CMD46/CMD47 and the data by DMA; then doorbell and pending bit n
 *   clear and CQ_TASK_COMP_NOTIF bit n sets. A direct command (slot 31
 *   with DCMD_ENA) runs when every task submitted before it has completed
 *   (it is built with QBR by Linux); its response is CQ_DCMD_RESPONSE.
 *   One step of the engine (all issues, or one execution) per
 *   SDHC_CQ_STEP_NS of virtual time, so software sees the queue fill.
 *   With no task ready the status poll repeats after CQ_SEND_STS_CONFIG1
 *   CMD_IDLE_TIMER periods of the CQ_CAPABILITIES timer clock.
 * - CQ_INTR_STS / _STS_ENA / _SIG_ENA: HALT_COMPLETE, TASK_COMPLETE,
 *   RESP_ERR_DET, TASK_CLEARED, TASK_ERROR, set only with their status
 *   enable; the line through Normal Interrupt Status bit 14.
 * - Interrupt coalescing (CQ_INTR_COALESCING): tasks with INT 0 count up
 *   to CTR_THRESHOLD and raise TASK_COMPLETE there; the timer starts with
 *   the first such completion and raises it after TIMEOUT_VAL x 1024
 *   timer-clock periods; IC_STATUS; counter and timer reset by a write of
 *   bit 16 or by disabling. CTR_THRESHOLD and TIMEOUT_VAL take a write
 *   only with their write enable (ICCTHWEN bit 15, ICTOVALWEN bit 7).
 * - CQ_CONTROL HALT_BIT: the engine stops between tasks (a task is never
 *   in flight between two steps here), the bit reads 1 and HALT_COMPLETE
 *   sets; software then owns the bus (the host's Command register), a 0
 *   resumes. CLEAR_ALL_TASKS and CQ_TASK_CLEAR (in halt state only) clear
 *   the doorbell and pending bits and raise TASK_CLEARED; both read back
 *   0 at once.
 * - Response checks: every R1/R1b response (not CMD13's queue status) is
 *   stored in CQ_CMD_RESP_INDEX/_ARG and masked with CQ_RESP_ERR_MASK:
 *   RESP_ERR_DET.
 * - Errors: no response, a bad transfer descriptor, a refused DMA access,
 *   the PHY's failing receive tap ("data-crc-error") or "inject-error"
 *   set the host's Error Interrupt Status bit and CQ_TASK_ERR_INFO (task
 *   and command index of the CMD line or DAT line side); an invalid task
 *   descriptor sets TASK_ERROR and CQ_ERROR_TASK_ID. The engine then
 *   rests until software halts and resumes it (TRM 12.3.6.4.2.4.5).
 *
 * Readings TI's text leaves open are marked HW-VERIFY where they live.
 *
 * Not modelled: CMD13 during the last data blocks (CQ_SEND_STS_CONFIG1
 * CMD_BLK_CNTR is stored: a task's data moves in one step), the crypto
 * registers (not in TI's sheet).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define CQ_VER              0x00
#define CQ_CAP              0x04
#define CQ_CFG              0x08
#define CQ_CTL              0x0c
#define CQ_IS               0x10
#define CQ_ISTE             0x14
#define CQ_ISGE             0x18
#define CQ_IC               0x1c
#define CQ_TDLBA            0x20
#define CQ_TDLBAU           0x24
#define CQ_TDBR             0x28
#define CQ_TCN              0x2c
#define CQ_DQS              0x30
#define CQ_DPT              0x34
#define CQ_TCLR             0x38
#define CQ_SSC1             0x40
#define CQ_SSC2             0x44
#define CQ_CRDCT            0x48
#define CQ_RMEM             0x50
#define CQ_TERRI            0x54
#define CQ_CRI              0x58
#define CQ_CRA              0x5c
#define CQ_TERR_ID          0x60
#define CQ_REGS_SIZE        0x64

#define CQ_VER_VALUE        0x510       /* eMMC 5.1 (sheet reset) */
#define CQ_CAP_MASK         0xf3ff
#define CQ_CAP_RESET        0x30c8
#define CQ_CFG_ENABLE       (1u << 0)
#define CQ_CFG_TASK_SZ      (1u << 8)
#define CQ_CFG_DCMD         (1u << 12)
#define CQ_CFG_MASK         0x1101
#define CQ_CTL_HALT         (1u << 0)
#define CQ_CTL_CLEAR_ALL    (1u << 8)
#define CQ_IS_HAC           (1u << 0)
#define CQ_IS_TCC           (1u << 1)
#define CQ_IS_RED           (1u << 2)
#define CQ_IS_TCL           (1u << 3)
#define CQ_IS_TERR          (1u << 4)
#define CQ_IS_MASK          0x1f
#define CQ_IC_ENABLE        (1u << 31)
#define CQ_IC_STATUS        (1u << 20)
#define CQ_IC_RESET         (1u << 16)
#define CQ_IC_MASK          0x80001f7f
#define CQ_IC_THWEN         (1u << 15)  /* ICCTHWEN */
#define CQ_IC_TOWEN         (1u << 7)   /* ICTOVALWEN */
#define CQ_IC_TH_MASK       0x00001f00
#define CQ_IC_TO_MASK       0x0000007f
#define CQ_SSC1_RESET       0x11000
#define CQ_RMEM_RESET       0xfdf9a080
#define CQ_TERRI_RESP_VALID (1u << 15)
#define CQ_TERRI_DATA_VALID (1u << 31)
#define CQ_DCMD_SLOT        31
#define CQ_IC_FIRED         0x80        /* in cq_ic_count: timer expired */

/* task descriptor (TRM Table 12-293; Linux cqhci.h) */
#define CQ_TD_VALID         (1u << 0)
#define CQ_TD_INT           (1u << 2)
#define CQ_TD_ACT(d)        (((d) >> 3) & 7)
#define CQ_TD_ACT_TASK      5

#define SDHC_CQ_STEP_NS     1000

static bool sdhci_cq_enabled(SDHCIState *s)
{
    return s->cqe && (s->cq_cfg & CQ_CFG_ENABLE);
}

/* the engine may put commands on the bus: software must not */
static bool sdhci_cq_owns_bus(SDHCIState *s)
{
    return sdhci_cq_enabled(s) && !(s->cq_ctl & CQ_CTL_HALT);
}

static void sdhci_cq_irq_update(SDHCIState *s)
{
    s->cq_irq = (s->cq_is & s->cq_isge) != 0;
    sdhci_update_irq(s);
}

/* a status bit is set only where its CQISTE bit is 1 */
static void sdhci_cq_raise(SDHCIState *s, uint32_t bits)
{
    s->cq_is |= bits & s->cq_iste;
    sdhci_cq_irq_update(s);
}

/* CQ_CAPABILITIES: clock frequency = ITCFVAL * ITCFMUL */
static uint64_t sdhci_cq_clk_period_ns(SDHCIState *s)
{
    static const uint32_t khz[16] = { 1, 10, 100, 1000, 10000 };
    uint64_t hz = (uint64_t)(s->cq_cap & 0x3ff) *
                  khz[(s->cq_cap >> 12) & 0xf] * 1000;

    return hz ? MAX(NANOSECONDS_PER_SECOND / hz, 1) : 0;
}

void sdhci_set_cq_capabilities(SDHCIState *s, uint32_t cap)
{
    s->cq_cap = cap & CQ_CAP_MASK;
}

static void sdhci_cq_kick(SDHCIState *s)
{
    if (sdhci_cq_owns_bus(s) && !s->cq_stopped && s->cq_order_n) {
        timer_mod(s->cq_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + SDHC_CQ_STEP_NS);
    }
}

static void sdhci_cq_ic_reset(SDHCIState *s)
{
    s->cq_ic_count = 0;
    timer_del(s->cq_ic_timer);
}

static void sdhci_cq_forget_tasks(SDHCIState *s, uint32_t tags)
{
    unsigned n = 0;

    for (unsigned i = 0; i < s->cq_order_n; i++) {
        if (!(tags & (1u << s->cq_order[i]))) {
            s->cq_order[n++] = s->cq_order[i];
        }
    }
    s->cq_order_n = n;
    s->cq_tdbr &= ~tags;
    s->cq_dpt &= ~tags;
    if (!n) {
        timer_del(s->cq_timer);
    }
}

static void sdhci_cq_reset(SDHCIState *s)
{
    uint32_t cap = s->cq_cap;

    timer_del(s->cq_timer);
    timer_del(s->cq_ic_timer);
    s->cq_cfg = s->cq_ctl = s->cq_is = s->cq_iste = s->cq_isge = 0;
    s->cq_ic = s->cq_tdlba = s->cq_tdlbau = s->cq_tdbr = s->cq_tcn = 0;
    s->cq_dqs = s->cq_dpt = s->cq_tclr = s->cq_ssc2 = s->cq_crdct = 0;
    s->cq_terri = s->cq_cri = s->cq_cra = s->cq_terr_id = 0;
    s->cq_ssc1 = CQ_SSC1_RESET;
    s->cq_rmem = CQ_RMEM_RESET;
    s->cq_order_n = 0;
    s->cq_ic_count = 0;
    s->cq_stopped = false;
    s->cq_irq = false;
    /* the SS (ti-k3-sdhci-phy CTL_CFG_1) holds the capabilities */
    s->cq_cap = cap ? cap : CQ_CAP_RESET;
}

static hwaddr sdhci_cq_slot(SDHCIState *s, unsigned tag, unsigned *task_sz)
{
    bool a64 = sdhci_get_dma_type(s) == SDHC_CTRL_ADMA2_64;
    unsigned tsz = (s->cq_cfg & CQ_CFG_TASK_SZ) ? 16 : 8;
    hwaddr base = s->cq_tdlba;

    if (a64) {
        /* the upper half is unused in 32-bit addressing */
        base |= (hwaddr)s->cq_tdlbau << 32;
    }
    /* "The lower 10 bits ... shall be ignored by CQE" */
    base &= ~(hwaddr)0x3ff;
    *task_sz = tsz;
    return base + tag * (tsz + (a64 ? 16 : 8));
}

static bool sdhci_cq_task_desc(SDHCIState *s, unsigned tag, uint64_t *d)
{
    unsigned tsz;
    hwaddr a = sdhci_cq_slot(s, tag, &tsz);
    uint64_t v = 0;

    if (dma_memory_read(s->dma_as, a, &v, 8,
                        sdhci_dma_attrs(s, false, false)) != MEMTX_OK) {
        v = 0;
    }
    *d = le64_to_cpu(v);
    if (!(*d & CQ_TD_VALID) || CQ_TD_ACT(*d) != CQ_TD_ACT_TASK) {
        /* set on a task error caused by an invalid task descriptor */
        trace_sdhci_error("CQE: invalid task descriptor");
        s->cq_terr_id = tag;
        s->cq_stopped = true;
        sdhci_cq_raise(s, CQ_IS_TERR);
        return false;
    }
    return true;
}

/*
 * A command of the engine. False: no (good) response; the error is in
 * the host's Error Interrupt Status and CQ_TASK_ERR_INFO, the engine rests.
 */
static bool sdhci_cq_cmd(SDHCIState *s, unsigned tag, uint8_t cmd,
                         uint32_t arg, bool check, uint32_t *resp)
{
    SDRequest req = { .cmd = cmd, .arg = arg };
    uint8_t r[16];
    uint16_t inj = s->inject_now & SDHC_EIS_CMD_LINE;
    size_t rlen;

    s->inject_now &= ~SDHC_EIS_CMD_LINE;
    trace_sdhci_send_command(cmd, arg);
    rlen = (inj & SDHC_EIS_CMDTIMEOUT) ? 0 :
           sdhci_bus_command(s, &req, r, sizeof(r));
    if (rlen != 4 || (inj & ~SDHC_EIS_CMDTIMEOUT)) {
        trace_sdhci_error("CQE: no good response to a queue command");
        s->cq_terri = (s->cq_terri & 0xffff0000) | CQ_TERRI_RESP_VALID |
                      (tag << 8) | cmd;
        s->cq_stopped = true;
        sdhci_set_error(s, rlen != 4 ? SDHC_EIS_CMDTIMEOUT :
                        inj & ~SDHC_EIS_CMDTIMEOUT);
        sdhci_update_irq(s);
        return false;
    }
    *resp = ldl_be_p(r);
    /* "CQE shall update the value every time a command response is
     * received" */
    s->cq_cri = cmd;
    s->cq_cra = *resp;
    if (check && (*resp & s->cq_rmem)) {
        /*
         * HW-VERIFY(mmc): after a response with a CQ_RESP_ERR_MASK bit
         * set (RESP_ERR_DET) the CQE goes on with the task; TI: sheet 160
         * CQ_INTR_STS RESP_ERR_DET and CQ_RESP_ERR_MASK say when the
         * interrupt is generated, silent on whether the CQE stops; Linux
         * cqhci_irq() starts its error recovery (halt) on RED either way;
         * check: Linux on the EVM with a CQ eMMC, write-protect a region
         * and write to it through the queue: note whether CQTDBR's bit
         * clears and CQTCN's sets for the task (the model: yes)
         */
        sdhci_cq_raise(s, CQ_IS_RED);
    }
    return true;
}

static void sdhci_cq_data_error(SDHCIState *s, unsigned tag, uint8_t cmd,
                                uint16_t err)
{
    trace_sdhci_error("CQE: data error in a task");
    s->cq_terri = (s->cq_terri & 0x0000ffff) | CQ_TERRI_DATA_VALID |
                  (tag << 24) | (cmd << 16);
    s->cq_stopped = true;
    if (err & SDHC_EIS_ADMAERR) {
        s->admaerr &= ~SDHC_ADMAERR_STATE_MASK;
        s->admaerr |= SDHC_ADMAERR_STATE_ST_FDS;
    }
    sdhci_set_error(s, err);
    sdhci_update_irq(s);
}

/* a task's data through its transfer descriptor; 0 or the error bit */
static uint16_t sdhci_cq_data(SDHCIState *s, unsigned tag, bool read,
                              uint32_t blocks)
{
    unsigned tsz, pos = 0;
    hwaddr desc = sdhci_cq_slot(s, tag, &tsz) + tsz;
    uint32_t blk = s->blksize & BLOCK_SIZE_MASK;
    uint16_t inj = s->inject_now & SDHC_EIS_DAT_LINE;
    uint64_t left;

    s->inject_now &= ~SDHC_EIS_DAT_LINE;
    if (!blk || blk > s->buf_maxsz) {
        blk = MIN(512, s->buf_maxsz);
    }
    left = (uint64_t)blocks * blk;
    if (inj) {
        return inj;
    }
    if ((read && s->data_crc_error) || sdhci_ti_hs400_narrow(s)) {
        return SDHC_EIS_DATACRC;   /* HS400 off 8 bits: sdhci.c */
    }
    for (unsigned n = 0; left && n < SDHC_ADMA_UNPACED_DESCS; n++) {
        ADMADescr d = {};
        uint32_t len;

        get_adma_description_at(s, desc, &d);
        if (!(d.attr & SDHC_ADMA_ATTR_VALID)) {
            return SDHC_EIS_ADMAERR;
        }
        switch (d.attr & SDHC_ADMA_ATTR_ACT_MASK) {
        case SDHC_ADMA_ATTR_ACT_LINK:
            desc = d.addr;
            continue;
        case SDHC_ADMA_ATTR_ACT_TRAN:
            len = d.length ? d.length : 64 * KiB;
            while (len && left) {
                uint32_t n_ = MIN(len, blk - pos);
                MemTxResult res;

                if (read) {
                    if (!pos) {
                        sdbus_read_data(&s->sdbus, s->fifo_buffer, blk);
                    }
                    res = dma_memory_write(s->dma_as, d.addr,
                                           &s->fifo_buffer[pos], n_,
                                           sdhci_dma_attrs(s, true, true));
                } else {
                    res = dma_memory_read(s->dma_as, d.addr,
                                          &s->fifo_buffer[pos], n_,
                                          sdhci_dma_attrs(s, false, true));
                    if (res == MEMTX_OK && pos + n_ == blk) {
                        sdbus_write_data(&s->sdbus, s->fifo_buffer, blk);
                    }
                }
                if (res != MEMTX_OK) {
                    return SDHC_EIS_ADMAERR;
                }
                pos = (pos + n_) % blk;
                d.addr += n_;
                len -= n_;
                left -= n_;
            }
            break;
        default:
            break;
        }
        if (d.attr & SDHC_ADMA_ATTR_END) {
            break;
        }
        desc += d.incr;
    }
    return left ? SDHC_EIS_ADMAERR : 0;
}

static void sdhci_cq_ic_expire(void *opaque)
{
    SDHCIState *s = opaque;

    s->cq_ic_count |= CQ_IC_FIRED;
    sdhci_cq_raise(s, CQ_IS_TCC);
}

static void sdhci_cq_complete(SDHCIState *s, unsigned tag, uint64_t d)
{
    uint32_t bit = 1u << tag;

    /* a finished task sets its CQTCN bit as its CQTDBR bit clears */
    sdhci_cq_forget_tasks(s, bit);
    s->cq_tcn |= bit;
    if (d & CQ_TD_INT) {
        sdhci_cq_raise(s, CQ_IS_TCC);
    } else if (s->cq_ic & CQ_IC_ENABLE) {
        unsigned th = (s->cq_ic >> 8) & 0x1f;
        unsigned to = s->cq_ic & 0x7f;
        unsigned cnt = s->cq_ic_count & 0x1f;

        /* the counter halts once it reaches ICCTH; with ICCTH 0 nothing
         * is counted */
        if (th && cnt < th) {
            s->cq_ic_count = (s->cq_ic_count & CQ_IC_FIRED) | (cnt + 1);
            if (cnt + 1 == th) {
                sdhci_cq_raise(s, CQ_IS_TCC);
            }
        }
        /* the timer starts on the first INT=0 data task completed since
         * its reset, and at expiry raises the interrupt and stops */
        if (to && !(s->cq_ic_count & CQ_IC_FIRED) &&
            !timer_pending(s->cq_ic_timer)) {
            timer_mod(s->cq_ic_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      to * 1024 * sdhci_cq_clk_period_ns(s));
        }
    }
}

/* CMD44 and CMD45 for a task: it is queued in the device */
static bool sdhci_cq_issue(SDHCIState *s, unsigned tag)
{
    uint64_t d;
    uint32_t resp, arg;

    if (!sdhci_cq_task_desc(s, tag, &d)) {
        return false;
    }
    /* QUEUED_TASK_PARAMS: reliable write 31, direction 30, tag request
     * 29, context 28:25, forced programming 24, priority 23, task 20:16,
     * block count 15:0 (Linux mmc.h MMC_QUE_TASK_PARAMS users) */
    arg = (extract64(d, 15, 1) << 31) | (extract64(d, 12, 1) << 30) |
          (extract64(d, 11, 1) << 29) | (extract64(d, 7, 4) << 25) |
          (extract64(d, 6, 1) << 24) | (extract64(d, 13, 1) << 23) |
          (tag << 16) | extract64(d, 16, 16);
    if (!sdhci_cq_cmd(s, tag, 44, arg, true, &resp) ||
        !sdhci_cq_cmd(s, tag, 45, d >> 32, true, &resp)) {
        return false;
    }
    /* set once CMD45 has a good response */
    s->cq_dpt |= 1u << tag;
    return true;
}

static void sdhci_cq_execute(SDHCIState *s, unsigned tag)
{
    uint64_t d;
    uint32_t resp;
    bool read;
    uint8_t cmd;
    uint16_t err;

    if (!sdhci_cq_task_desc(s, tag, &d)) {
        return;
    }
    read = extract64(d, 12, 1);
    cmd = read ? 46 : 47;
    if (!sdhci_cq_cmd(s, tag, cmd, tag << 16, true, &resp)) {
        return;
    }
    err = sdhci_cq_data(s, tag, read, extract64(d, 16, 16));
    if (err) {
        /*
         * HW-VERIFY(mmc): a task that ends in an error keeps its
         * CQ_TASK_DOOR_BELL bit and gets no CQ_TASK_COMP_NOTIF bit; the
         * CQE issues nothing more until software halts and resumes it;
         * TI: sheet 160 CQ_TASK_DOOR_BELL "cleared ... [a] When a task
         * execution is completed [with success or error]" against TRM
         * 12.3.6.4.2.4.5 (halt, read CQTERRI, recover) and 12.3.6.4.2.4.4
         * (discard a task whose doorbell bit is still 1): which errors
         * count as completed is not said; Linux clears all tasks in its
         * recovery either way (cqhci_recovery_finish()); check: Linux on
         * the EVM with a CQ eMMC and a forced data CRC error (a bad
         * ITAPDLYSEL tap written to 0x04F8810C during I/O): in
         * cqhci_error_irq() print CQTDBR and CQTCN for the TERRI task
         */
        sdhci_cq_data_error(s, tag, cmd, err);
        return;
    }
    sdhci_cq_complete(s, tag, d);
}

/* the direct command of slot 31 (Linux cqhci_prep_dcmd_desc()) */
static void sdhci_cq_dcmd(SDHCIState *s)
{
    uint64_t d;
    uint32_t resp = 0;
    unsigned rtype;
    uint8_t cmd;

    if (!sdhci_cq_task_desc(s, CQ_DCMD_SLOT, &d)) {
        return;
    }
    cmd = extract64(d, 16, 6);
    rtype = extract64(d, 23, 2);    /* 0 none, 2 R1/R4/R5, 3 R1b */
    if (rtype) {
        if (!sdhci_cq_cmd(s, CQ_DCMD_SLOT, cmd, d >> 32, rtype >= 2,
                          &resp)) {
            return;
        }
        /* loaded from the response of a DCMD task */
        s->cq_crdct = resp;
    } else {
        SDRequest req = { .cmd = cmd, .arg = d >> 32 };
        uint8_t r[16];

        sdhci_bus_command(s, &req, r, sizeof(r));
    }
    sdhci_cq_complete(s, CQ_DCMD_SLOT, d);
}

static void sdhci_cq_run(void *opaque)
{
    SDHCIState *s = opaque;
    bool issued = false;
    uint32_t qsr;

    if (!sdhci_cq_owns_bus(s) || s->cq_stopped) {
        return;
    }
    if (s->inject_error) {
        s->inject_now = s->inject_error;
        s->inject_error = 0;
    }
    /* issue: every task not yet in the device, in the submitted order */
    for (unsigned i = 0; i < s->cq_order_n; i++) {
        unsigned tag = s->cq_order[i];

        if (s->cq_dpt & (1u << tag)) {
            continue;
        }
        if (tag == CQ_DCMD_SLOT && (s->cq_cfg & CQ_CFG_DCMD)) {
            if (i == 0) {
                sdhci_cq_dcmd(s);
                goto out;
            }
            /* the direct command waits for the tasks before it */
            break;
        }
        if (!sdhci_cq_issue(s, tag)) {
            return;
        }
        issued = true;
    }
    if (issued) {
        goto out;       /* the queue status and an execution: next step */
    }
    if (s->cq_dpt) {
        /* SEND_QUEUE_STATUS: this field goes into argument bits 31:16;
         * bit 15 asks for the queue status */
        if (!sdhci_cq_cmd(s, s->cq_order[0], 13,
                          (s->cq_ssc2 << 16) | (1u << 15), false, &qsr)) {
            return;
        }
        s->cq_dqs = qsr;
        for (unsigned i = 0; i < s->cq_order_n; i++) {
            unsigned tag = s->cq_order[i];

            if (s->cq_dpt & qsr & (1u << tag)) {
                sdhci_cq_execute(s, tag);
                goto out;
            }
        }
        /* nothing ready: poll again after the idle timer */
        timer_mod(s->cq_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  MAX((s->cq_ssc1 & 0xffff) * sdhci_cq_clk_period_ns(s),
                      SDHC_CQ_STEP_NS));
        return;
    }
out:
    sdhci_cq_kick(s);
}

static uint32_t sdhci_cq_reg_read(SDHCIState *s, hwaddr off)
{
    switch (off) {
    case CQ_VER:
        return CQ_VER_VALUE;
    case CQ_CAP:
        return s->cq_cap;
    case CQ_CFG:
        return s->cq_cfg;
    case CQ_CTL:
        return s->cq_ctl;
    case CQ_IS:
        return s->cq_is;
    case CQ_ISTE:
        return s->cq_iste;
    case CQ_ISGE:
        return s->cq_isge;
    case CQ_IC:
        return s->cq_ic | ((s->cq_ic_count & 0x1f) ? CQ_IC_STATUS : 0);
    case CQ_TDLBA:
        return s->cq_tdlba;
    case CQ_TDLBAU:
        return s->cq_tdlbau;
    case CQ_TDBR:
        return s->cq_tdbr;
    case CQ_TCN:
        return s->cq_tcn;
    case CQ_DQS:
        return s->cq_dqs;
    case CQ_DPT:
        return s->cq_dpt;
    case CQ_TCLR:
        return s->cq_tclr;
    case CQ_SSC1:
        return s->cq_ssc1;
    case CQ_SSC2:
        return s->cq_ssc2;
    case CQ_CRDCT:
        return s->cq_crdct;
    case CQ_RMEM:
        return s->cq_rmem;
    case CQ_TERRI:
        return s->cq_terri;
    case CQ_CRI:
        return s->cq_cri;
    case CQ_CRA:
        return s->cq_cra;
    case CQ_TERR_ID:
        return s->cq_terr_id;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "sdhci: CQ register 0x%03x does not "
                      "exist\n", (unsigned)off + 0x200);
        return 0;
    }
}

static uint64_t sdhci_cq_read(void *opaque, hwaddr addr, unsigned size)
{
    SDHCIState *s = opaque;
    uint32_t v = sdhci_cq_reg_read(s, addr & ~3);

    v >>= (addr & 3) * 8;
    return size == 4 ? v : v & ((1u << (size * 8)) - 1);
}

static void sdhci_cq_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    SDHCIState *s = opaque;
    hwaddr off = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    uint32_t bmask = (size == 4 ? 0xffffffffu : ((1u << (size * 8)) - 1))
                     << shift;
    uint32_t old, v;

    /* set/clear-by-one registers: bytes not written count as 0 */
    old = (off == CQ_IS || off == CQ_TDBR || off == CQ_TCN ||
           off == CQ_TCLR) ? 0 : sdhci_cq_reg_read(s, off);
    v = (old & ~bmask) | (((uint32_t)val << shift) & bmask);

    switch (off) {
    case CQ_CFG:
        v &= CQ_CFG_MASK;
        /*
         * HW-VERIFY(mmc): CQ_CONFIG TASK_DESC_SIZE takes a write also
         * while CQ_ENABLE is 1; TI: sheet 160 "This bit can only be
         * configured when Command Queueing Enable bit is 0", read here as
         * a rule for software (the field is R/W; Linux __cqhci_enable()
         * clears CQ_ENABLE before it changes the size); check: U-Boot on
         * the EVM: `mw.l 0x04f80208 1; mw.l 0x04f80208 0x101; md.l
         * 0x04f80208 1`: 00000101 if the model is right
         */
        if ((s->cq_cfg & ~v) & CQ_CFG_ENABLE) {
            /* doorbell: cleared when CQCFG disables the CQE */
            sdhci_cq_forget_tasks(s, ~0u);
            s->cq_dqs = 0;
            s->cq_stopped = false;
            sdhci_cq_ic_reset(s);
        }
        s->cq_cfg = v;
        break;
    case CQ_CTL:
        if ((v & ~s->cq_ctl) & CQ_CTL_HALT) {
            /*
             * No task is in flight between two steps of the engine: the
             * halt is complete at once.
             * HW-VERIFY(mmc): HALT_BIT reads 1 and HALT_COMPLETE sets in
             * the access after the write when no task is on the bus, and
             * also when CQ_ENABLE is 0; TI: sheet 160 CQ_CONTROL HALT_BIT
             * (the CQE first finishes the task under way and, once idle,
             * reads the bit as 1), no time given, nothing on a disabled CQE;
             * check:
             * U-Boot on the EVM: `mw.l 0x04f80214 1; mw.l 0x04f80208 1;
             * mw.l 0x04f8020c 1; md.l 0x04f8020c 2`: 00000001 00000001
             */
            timer_del(s->cq_timer);
            s->cq_ctl |= CQ_CTL_HALT;
            sdhci_cq_raise(s, CQ_IS_HAC);
        } else if ((s->cq_ctl & ~v) & CQ_CTL_HALT) {
            s->cq_ctl &= ~CQ_CTL_HALT;
            s->cq_stopped = false;
            sdhci_cq_kick(s);
        }
        if ((v & CQ_CTL_CLEAR_ALL) && (s->cq_ctl & CQ_CTL_HALT)) {
            /* CQTDBR and the context of every unfinished task are reset,
             * then the bit clears: at once here */
            sdhci_cq_forget_tasks(s, ~0u);
            s->cq_dqs = 0;
            sdhci_cq_raise(s, CQ_IS_TCL);
        }
        break;
    case CQ_IS:
        s->cq_is &= ~v;
        sdhci_cq_irq_update(s);
        break;
    case CQ_ISTE:
        s->cq_iste = v & CQ_IS_MASK;
        break;
    case CQ_ISGE:
        s->cq_isge = v & CQ_IS_MASK;
        sdhci_cq_irq_update(s);
        break;
    case CQ_IC:
        /*
         * CTR_THRESHOLD (12:8) is written only with ICCTHWEN (bit 15) set
         * in the same write, TIMEOUT_VAL (6:0) only with ICTOVALWEN (bit
         * 7); both enables read 0; CQINTCOALESC_ENABLE (31) takes every
         * write; a 1 in bit 16 resets the counter and the timer.
         * HW-VERIFY(mmc): CQ_INTR_COALESCING CTR_THRESHOLD and TIMEOUT_VAL
         * change only with bit 15 (ICCTHWEN) / bit 7 (ICTOVALWEN) set in
         * the same write, and bit 16 resets the counter and the timer;
         * TI: sheet 160 21Ch field texts "In order to write to this
         * field, the ICCTHWEN bit must be set at the same write
         * operation" (ICTOVALWEN likewise), while its field table lists
         * bits 15 and 7 as reserved and names no counter-reset bit
         * ("reset by software during the interrupt service routine");
         * Linux cqhci.h: ICCTHWEN bit 15, ICTOVALWEN bit 7, IC_RESET bit
         * 16; check: U-Boot on the EVM: `mw.l 0x04f8021c 0x00001f7f; md.l
         * 0x04f8021c 1` reads 0 if gated, then `mw.l 0x04f8021c
         * 0x00009fff; md.l 0x04f8021c 1` reads 00001f7f
         */
        if (v & CQ_IC_RESET) {
            sdhci_cq_ic_reset(s);
        }
        {
            uint32_t keep = 0;

            if (!(v & CQ_IC_THWEN)) {
                keep |= CQ_IC_TH_MASK;
            }
            if (!(v & CQ_IC_TOWEN)) {
                keep |= CQ_IC_TO_MASK;
            }
            s->cq_ic = ((s->cq_ic & keep) | (v & ~keep)) & CQ_IC_MASK;
        }
        if (!(s->cq_ic & CQ_IC_ENABLE)) {
            sdhci_cq_ic_reset(s);
        }
        break;
    case CQ_TDLBA:
        s->cq_tdlba = v;
        break;
    case CQ_TDLBAU:
        s->cq_tdlbau = v;
        break;
    case CQ_TDBR:
        if (!sdhci_cq_enabled(s)) {
            /* usable only after software enables the CQE in CQCFG */
            break;
        }
        v &= ~s->cq_tdbr;
        /* batch: by task index, lowest first */
        for (unsigned tag = 0; tag < 32; tag++) {
            if (v & (1u << tag)) {
                s->cq_order[s->cq_order_n++] = tag;
            }
        }
        s->cq_tdbr |= v;
        sdhci_cq_kick(s);
        break;
    case CQ_TCN:
        s->cq_tcn &= ~v;
        break;
    case CQ_TCLR:
        /* writable only while the CQE is halted */
        if ((s->cq_ctl & CQ_CTL_HALT) && (v & s->cq_tdbr)) {
            sdhci_cq_forget_tasks(s, v);
            sdhci_cq_raise(s, CQ_IS_TCL);
        }
        break;
    case CQ_SSC1:
        s->cq_ssc1 = v & 0xfffff;
        break;
    case CQ_SSC2:
        s->cq_ssc2 = v & 0xffff;
        break;
    case CQ_RMEM:
        s->cq_rmem = v;
        break;
    case CQ_VER:
    case CQ_CAP:
    case CQ_DQS:
    case CQ_DPT:
    case CQ_CRDCT:
    case CQ_TERRI:
    case CQ_CRI:
    case CQ_CRA:
    case CQ_TERR_ID:
        break;      /* access R */
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "sdhci: CQ register 0x%03x does not "
                      "exist\n", (unsigned)off + 0x200);
        break;
    }
}

static const MemoryRegionOps sdhci_cq_ops = {
    .read = sdhci_cq_read,
    .write = sdhci_cq_write,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static bool sdhci_cqe_vmstate_needed(void *opaque)
{
    return ((SDHCIState *)opaque)->cqe;
}

static const VMStateDescription sdhci_cqe_vmstate = {
    .name = "sdhci/cqe",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_cqe_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(cq_cap, SDHCIState),
        VMSTATE_UINT32(cq_cfg, SDHCIState),
        VMSTATE_UINT32(cq_ctl, SDHCIState),
        VMSTATE_UINT32(cq_is, SDHCIState),
        VMSTATE_UINT32(cq_iste, SDHCIState),
        VMSTATE_UINT32(cq_isge, SDHCIState),
        VMSTATE_UINT32(cq_ic, SDHCIState),
        VMSTATE_UINT32(cq_tdlba, SDHCIState),
        VMSTATE_UINT32(cq_tdlbau, SDHCIState),
        VMSTATE_UINT32(cq_tdbr, SDHCIState),
        VMSTATE_UINT32(cq_tcn, SDHCIState),
        VMSTATE_UINT32(cq_dqs, SDHCIState),
        VMSTATE_UINT32(cq_dpt, SDHCIState),
        VMSTATE_UINT32(cq_tclr, SDHCIState),
        VMSTATE_UINT32(cq_ssc1, SDHCIState),
        VMSTATE_UINT32(cq_ssc2, SDHCIState),
        VMSTATE_UINT32(cq_crdct, SDHCIState),
        VMSTATE_UINT32(cq_rmem, SDHCIState),
        VMSTATE_UINT32(cq_terri, SDHCIState),
        VMSTATE_UINT32(cq_cri, SDHCIState),
        VMSTATE_UINT32(cq_cra, SDHCIState),
        VMSTATE_UINT32(cq_terr_id, SDHCIState),
        VMSTATE_UINT8_ARRAY(cq_order, SDHCIState, 32),
        VMSTATE_UINT8(cq_order_n, SDHCIState),
        VMSTATE_UINT8(cq_ic_count, SDHCIState),
        VMSTATE_BOOL(cq_stopped, SDHCIState),
        VMSTATE_BOOL(cq_irq, SDHCIState),
        VMSTATE_TIMER_PTR(cq_timer, SDHCIState),
        VMSTATE_TIMER_PTR(cq_ic_timer, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};
