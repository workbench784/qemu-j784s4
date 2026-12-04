/*
 * TI J784S4 C71x DSP as seen from the A72s (no C7x code runs)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What the A72 side of TI's Linux 11.02.18 does with a C7x
 * (drivers/remoteproc/ti_k3_dsp_remoteproc.c, ti_k3_common.c, compatible
 * "ti,j721s2-c71-dsp"), and what this model gives it:
 *  - probe: TISCI PROC_REQUEST of the processor (0x30-0x33), ioremap of
 *    "l2sram" and "l1dram", the two DDR carveouts, IS_ON of the device
 *    (30, 33, 37, 40): the DMSC model answers (ti-dmsc*.c); the device
 *    starts off, so Linux picks remoteproc mode, not IPC-only;
 *  - load: the ELF segments go to the core's L2/L1D (here: RAM, 512 KB at
 *    window + 0x800000, 48 KB at + 0xe00000, SPRUJ52E 6.4.2.3.2-3) or to
 *    the DDR carveouts (machine RAM); the resource table is parsed by
 *    Linux from the loaded image, the vrings are Linux's own;
 *  - start: SET_CONFIG (boot vector, 2 MB aligned) and SET_DEVICE ON of
 *    the device. Linux waits for nothing after that: the core reads
 *    "running". No C7x code runs here, ever.
 *  - stop: RP_MBOX_SHUTDOWN on the mailbox, then a 3 s wait for
 *    RP_MBOX_SHUTDOWN_ACK, then GET_STATUS polled for the WFI flag, then
 *    SET_DEVICE off. The stand-in answers the control words as TI's PDK
 *    IPC firmware does (src/ipc_mailbox.c Ipc_mailboxInternalCallback():
 *    only SHUTDOWN and SUSPEND_SYSTEM go to the application's
 *    rpMboxMsgFxn, every other word is a vring poll, ipc_virtio.c
 *    Virtio_isr()), chosen by properties (ti_c7x_ctrl_reply()):
 *    "shutdown" auto | ack | none (auto: ipc_echo_test acknowledges and
 *    stops reading its mailbox, vision_apps has no rpMboxMsgFxn and
 *    answers nothing: Linux times out after 3 s, -EBUSY), "suspend"
 *    auto | ack | cancel | none (auto: ipc_echo_test SUSPEND_SYSTEM ->
 *    SUSPEND_ACK and goes on, SUSPEND_AUTO a vring poll; vision_apps
 *    nothing), "echo-reply" (off: TI's firmware never answers
 *    ECHO_REQUEST; on: ECHO_REPLY). The DMSC model reports WFI for the
 *    C7x processors, unless "crashed".
 *  - "fw" auto | echo-test | vision-apps | none: which firmware the
 *    stand-in plays (auto: by a string of the loaded image; none: a
 *    firmware without IPC, which reads no mailbox word and touches no
 *    vring).
 *  - "crashed" (run time, qom-set): the core's firmware is dead: it reads
 *    no mailbox word (the queue fills at 4), answers nothing, GET_STATUS
 *    no longer reports WFI; with "crash-word" RP_MBOX_CRASH is posted
 *    once (TI's firmware never sends it). The next start (SET_DEVICE)
 *    clears it. TI's Linux has no recovery (recovery_disabled) and no
 *    watchdog for a C7x.
 *  - rpmsg (property "rpmsg", on by default): on a vring kick the
 *    stand-in does on Linux's vrings what TI's ipc_echo_test firmware
 *    does: once the vdev reads DRIVER_OK it announces "ti.ipc4.ping-pong"
 *    (13) and "rpmsg_chrdev" (14) to the name service, and echoes what
 *    Linux sends to 13 or 14, "ping %d" answered "pong %d" as TI's
 *    ipc_testsetup.c (see ti_c7x_rpmsg_kick()); TI vision_apps' remote
 *    service at 21 answers the handshake and acks (ti_c7x_rs_handle()).
 *  - the mock link (property "mock", a chardev): a program outside QEMU
 *    plays the C7x side of the cores it claims (ti_c7x_mock_*; the
 *    protocol: the mock-link comment below, docs/j784s4/blocks/c7x/model.md);
 *    migration blocked unless "mock-migrate" (QEMU's side migrates, the
 *    destination's cores as after the client left).
 *  - the CLEC's events (GPIO in "clec-evt", MSMC_C7X_EVT_IN_0..5): each
 *    event the CLEC sends the core is counted per event number
 *    (read-only "clec-events", "clec-last-event", "clec-event-count[k]");
 *    no C7x code runs to service it.
 *  - C71SS MMRs (MSMC1_CFGS0 at 0x68800000 + 16 MB k, the C71SS DRU at
 *    + 0x200000; workbook sheets 30-40). Every register of the workbook
 *    with its reset value; R/W bits stored, R and reserved bits keep
 *    their reset value, W (write-only trigger) bits read 0, R/W1TS and
 *    R/W1TC as named. Answered as the hardware would, from SPRUJ52E: the
 *    MSMC SMIRSTAT/SMIESTAT set and clear registers and SMESTAT
 *    (8.1.2.8), WBINV_CTRL WBINV_ACTIVE reads 0 (8.1.2.3.3: nothing to
 *    write back here, done at once), DRU_MMU_TLB_INV sets TLB_INVC COMP
 *    (our reading of "Invalidation Completed"), the DRU CMMU's
 *    translation debug (TDAR, TDAR_GS, TDAR_S, VTDAR -> TDRR) with
 *    translation off answers the input address, its TLB debug view
 *    (TLB_DBG -> TLB_DBG_DATA0/1) an empty entry (ti_c71ss_tdar()). The
 *    DRU itself (DRU4-7: configuration, TR submission, block copies,
 *    triggers, events, errors, pause, teardown, status: 10.4.3) is the
 *    child "dru", the hw/dma/ti-k3-dru.c model of DRU0 too, mapped over
 *    the DRU's regions but its MMU/uTLB window, which stays here. Not
 *    modelled, logged with -d unimp once per register: the CMMU's table
 *    walk and uTLBs (SPRUJ52E 6.4.2.5; their registers stored), the
 *    MSMC1 cache, scrub engine, tag view and null slave (their
 *    registers stored or reading 0), the null-target interrupt line.
 *    The other addresses of the 3 MB read 0, writes dropped, logged.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "qemu/cutils.h"
#include "qemu/host-utils.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "chardev/char-fe.h"
#include "migration/blocker.h"
#include "system/runstate.h"
#include "qemu/bswap.h"
#include "hw/misc/ti-j784s4-c7x.h"
#include "trace.h"

typedef struct TIC71ssReg {
    uint32_t off;       /* from TI_J784S4_C71SS_MMR_BASE + 16 MB k */
    uint16_t cnt;       /* array length (j), 1 for a single register */
    uint16_t stride;
    uint64_t reset;
    uint64_t rw;        /* R/W bits: stored */
    uint64_t wo;        /* W bits: an action, read 0 */
    uint64_t w1ts;      /* R/W1TS bits */
    uint64_t w1tc;      /* R/W1TC bits */
    const char *name;
} TIC71ssReg;

static const TIC71ssReg ti_c71ss_regs[] = {
#include "ti-j784s4-c7x-regs.c.inc"
};
QEMU_BUILD_BUG_ON(ARRAY_SIZE(ti_c71ss_regs) != TI_J784S4_C71SS_NROWS);

/* Offsets with behaviour beyond the stored bits (SPRUJ52E, see above). */
#define C71SS_MSMC_WBINV_CTRL   0x004000
#define C71SS_MSMC_SMESTAT      0x005000
#define C71SS_MSMC_SMIRSTAT     0x005008    /* write: SMIRWS */
#define C71SS_MSMC_SMIRC        0x005010
#define C71SS_MSMC_SMIESTAT     0x005018    /* write: SMIEWS */
#define C71SS_MSMC_SMIEC        0x005020
#define C71SS_DRU_TLB_INV       0x20a200
#define C71SS_DRU_TLB_INVC      0x20a280
#define C71SS_DRU_TDRR          0x20a100
#define C71SS_DRU_TLB_DBG       0x20a2c0
#define C71SS_DRU_TLB_DBG_DATA0 0x20a300
#define C71SS_DRU_TLB_DBG_DATA1 0x20a340
#define C71SS_DRU_SCR           0x20a400
#define C71SS_DRU_TDAR          0x20a580
#define C71SS_DRU_SCR_GS        0x20a800
#define C71SS_DRU_TDAR_GS       0x20a980
#define C71SS_DRU_SCR_S         0x20ac00
#define C71SS_DRU_TDAR_S        0x20ad80
#define C71SS_DRU_VCR           0x20b800
#define C71SS_DRU_VTDAR         0x20b8c0
#define C71SS_SCR_S1_EN         1ULL        /* SCR, SCR_GS, SCR_S bit 0 */
#define C71SS_VCR_S2_EN         1ULL
#define C71SS_TDRR_COMP         (1ULL << 63)
#define C71SS_TDRR_ADDR         0x000000fffffff000ULL   /* 39:12 */

/* Row and slot of a register offset (8-byte aligned); false: none. */
static bool ti_c71ss_find(hwaddr off, int *row, int *slot)
{
    int base = 0;

    for (int i = 0; i < ARRAY_SIZE(ti_c71ss_regs); i++) {
        const TIC71ssReg *r = &ti_c71ss_regs[i];

        if (off >= r->off) {
            hwaddr d = off - r->off;

            if (r->cnt == 1 ? d == 0 :
                (d % r->stride == 0 && d / r->stride < r->cnt)) {
                *row = i;
                *slot = base + (r->cnt == 1 ? 0 : d / r->stride);
                return true;
            }
        }
        base += r->cnt;
    }
    return false;
}

static int ti_c71ss_slot(hwaddr off)
{
    int row, slot;

    return ti_c71ss_find(off, &row, &slot) ? slot : -1;
}

static void ti_c71ss_log_row(TIJ784S4C7xState *s, int row, const char *what)
{
    if (!s->row_logged[row]) {
        s->row_logged[row] = true;
        qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: %s written: %s (logged "
                      "once per register; no C7x code runs)\n",
                      TYPE_TI_J784S4_C7X, s->core,
                      ti_c71ss_regs[row].name, what);
    }
}

/*
 * The CMMU's translation debug (workbook sheet 37: TDAR, TDAR_GS, TDAR_S,
 * VTDAR in, TDRR out). The model's DRU takes no virtual channel and no
 * C7x code runs, so the CMMU never walks a table: with its stage(s) off
 * the answer is the input address itself; with a stage on, the walk is
 * not modelled and TDRR is left alone.
 * HW-VERIFY(c7x): a C71SS DRU CMMU translation debug write (DRU_MMU_TDAR 0x68A0A580, TDAR_GS +0x980, TDAR_S +0xD80 for C71SS0; their stage 1 enable is S1_EN bit 0 of SCR +0x400, SCR_GS +0x800, SCR_S +0xC00 in that order; VTDAR +0x18C0 is stage 2 only, VCR +0x1800 S2_EN) with stage 1 and stage 2 off answers within the write in DRU_MMU_TDRR (+0x100): COMP (bit 63) set, ADDR[39:12] the input address's bits 39:12, STATUS[11:0] 0 (no fault), PREF/OUTER/INNER/MEMTYPE/SHARE 0; a 32-bit write of the low word starts it (high word 0), one of the high word alone does nothing; TI: workbook sheet 37 gives the field names only ("Translation Completion Bit", "Output Address", "Translation Response Status"), TRM 6.4.2.5 and 10.4.3.2 no debug-translation text; check: on C71SS0 powered (TISCI device 30 on) with SCR, SCR_GS, SCR_S and VCR at 0, write 0 to 0x68A0A100, write 0x0000000080001230 to 0x68A0A580 (64-bit) and read 0x68A0A100: 8000000080001000h means the model is right; another STATUS or attributes, or COMP clear, means the answer is another
 */
static void ti_c71ss_tdar(TIJ784S4C7xState *s, int row, hwaddr scr,
                          uint64_t v, uint64_t m)
{
    bool s1 = scr && (s->regs[ti_c71ss_slot(scr)] & C71SS_SCR_S1_EN);
    bool s2 = s->regs[ti_c71ss_slot(C71SS_DRU_VCR)] & C71SS_VCR_S2_EN;

    if (!(m & 1)) {
        ti_c71ss_log_row(s, row, "high word alone: no translation started");
        return;
    }
    if (s1 || s2) {
        ti_c71ss_log_row(s, row, "a translation stage is enabled: the "
                         "table walk is not modelled, TDRR unchanged");
        return;
    }
    s->regs[ti_c71ss_slot(C71SS_DRU_TDRR)] =
        C71SS_TDRR_COMP | (v & C71SS_TDRR_ADDR);
}

static MemTxResult ti_c71ss_mmr_read(void *opaque, hwaddr addr,
                                     uint64_t *data, unsigned size,
                                     MemTxAttrs attrs)
{
    TIJ784S4C7xState *s = opaque;
    hwaddr off = addr & ~7ULL;
    unsigned shift = (addr & 4) * 8;
    int row, slot;
    uint64_t v;

    if (!ti_c71ss_find(off, &row, &slot)) {
        qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: read of MMR +0x%06" HWADDR_PRIx
                      ": no register in TI's workbook, reads 0\n",
                      TYPE_TI_J784S4_C7X, s->core, addr);
        *data = 0;
        return MEMTX_OK;
    }
    if (off == C71SS_MSMC_SMESTAT) {
        v = s->regs[ti_c71ss_slot(C71SS_MSMC_SMIRSTAT)] &
            s->regs[ti_c71ss_slot(C71SS_MSMC_SMIESTAT)] & 1;
    } else if (off == C71SS_MSMC_SMIRSTAT || off == C71SS_MSMC_SMIESTAT) {
        v = s->regs[slot];  /* the status; its W bit is the set view */
    } else {
        v = s->regs[slot] & ~ti_c71ss_regs[row].wo;
    }
    v = size == 8 ? v : (uint32_t)(v >> shift);
    trace_ti_j784s4_c7x_mmr_read(s->core, addr, size, v);
    *data = v;
    return MEMTX_OK;
}

static MemTxResult ti_c71ss_mmr_write(void *opaque, hwaddr addr,
                                      uint64_t val, unsigned size,
                                      MemTxAttrs attrs)
{
    TIJ784S4C7xState *s = opaque;
    hwaddr off = addr & ~7ULL;
    unsigned shift = (addr & 4) * 8;
    uint64_t m = size == 8 ? ~0ULL : 0xffffffffULL << shift;
    uint64_t v = (size == 8 ? val : val << shift) & m;
    const TIC71ssReg *r;
    int row, slot;
    uint64_t *p;

    trace_ti_j784s4_c7x_mmr_write(s->core, addr, size, val);
    if (!ti_c71ss_find(off, &row, &slot)) {
        qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: write 0x%" PRIx64 " to MMR +0x%06"
                      HWADDR_PRIx ": no register in TI's workbook, "
                      "dropped\n", TYPE_TI_J784S4_C7X, s->core, val, addr);
        return MEMTX_OK;
    }
    r = &ti_c71ss_regs[row];
    p = &s->regs[slot];
    *p = (*p & ~(r->rw & m)) | (v & r->rw);
    *p |= v & r->w1ts;
    *p &= ~(v & r->w1tc);

    switch (off) {
    case C71SS_MSMC_SMIRSTAT:   /* SMIRWS */
    case C71SS_MSMC_SMIESTAT:   /* SMIEWS */
        *p |= v & r->wo;
        break;
    case C71SS_MSMC_SMIRC:
        s->regs[ti_c71ss_slot(C71SS_MSMC_SMIRSTAT)] &= ~(v & r->wo);
        break;
    case C71SS_MSMC_SMIEC:
        s->regs[ti_c71ss_slot(C71SS_MSMC_SMIESTAT)] &= ~(v & r->wo);
        break;
    /* HW-VERIFY(c7x): an MSMC snoop filter writeback-invalidate (WBINV_CTRL SRAM_SF_WBINV bit 4 or EMIF_SF_WBINV bit 0 written 1) is finished within the write: WBINV_ACTIVE (bit 8) reads 0 in the very next access, in each C71SS MSMC1_CFGS0 (0x68804000 + n*0x1000000; MSMC_CFGS0 and MSMC2_CFGS0 show a busy window, hw/misc/ti-j7-msmc.c); TI: TRM 8.1.2.3.3 and workbook sheet 59 WBINV_ACTIVE "Writeback Invalidate in Progress"; how long the operation runs is not said; check: with C71SS0 powered, from U-Boot or by JTAG, write 11h to 0x68804000 and read it back at once and in a loop: bit 8 clear at the first read means the model is right; bit 8 set for some reads means software must poll and the model never shows the busy state */
    case C71SS_MSMC_WBINV_CTRL:
        if (v & r->wo) {
            ti_c71ss_log_row(s, row, "snoop filter writeback-invalidate "
                             "not modelled (nothing cached), done at once: "
                             "WBINV_ACTIVE reads 0");
        }
        return MEMTX_OK;
    /* HW-VERIFY(c7x): a write to the C71SS DRU's DRU_MMU_TLB_INV (0x68A0A200 for C71SS0) sets DRU_MMU_TLB_INVC COMP (bit 0 of 0x68A0A280) within the write, and COMP stays set until software writes it 0; TI: workbook sheet 37 TLB_INVC COMP "Invalidation Completed" (R/W, reset 0) and the TLB_INV fields; who sets and who clears COMP, and after how long, is not said; check: with C71SS0 powered (TISCI device 30 on) and the DRU's firewall open to the reader (JTAG on the C7x or an A72), write 0 to 0x68A0A280, write an invalidate-all command to 0x68A0A200 and read 0x68A0A280: bit 0 set at the first read means the model is right; a bit that never sets or clears itself on read means the handshake is another */
    case C71SS_DRU_TLB_INV:
        s->regs[ti_c71ss_slot(C71SS_DRU_TLB_INVC)] |= 1;
        ti_c71ss_log_row(s, row, "no uTLB/MMU modelled, invalidation done "
                         "at once: TLB_INVC COMP set");
        return MEMTX_OK;
    case C71SS_DRU_TDAR:
        ti_c71ss_tdar(s, row, C71SS_DRU_SCR, v, m);
        return MEMTX_OK;
    case C71SS_DRU_TDAR_GS:
        ti_c71ss_tdar(s, row, C71SS_DRU_SCR_GS, v, m);
        return MEMTX_OK;
    case C71SS_DRU_TDAR_S:
        ti_c71ss_tdar(s, row, C71SS_DRU_SCR_S, v, m);
        return MEMTX_OK;
    case C71SS_DRU_VTDAR:
        ti_c71ss_tdar(s, row, 0, v, m);
        return MEMTX_OK;
    /* HW-VERIFY(c7x): a C71SS DRU CMMU TLB debug read (a write of TLB, WAY, INDEX to DRU_MMU_TLB_DBG 0x68A0A2C0 for C71SS0) loads the selected entry into TLB_DBG_DATA0/1 (0x68A0A300/A340) within the write, and an entry never filled reads 0 in both (DATA0 VALID bit 0 clear); the model's CMMU never fills an entry (no virtual DRU channel, no C7x code), so they always read 0; TI: workbook sheet 37 field names only; check: on C71SS0 powered, right after reset and with no virtual DRU channel used, write 0 then 0x10000 to 0x68A0A2C0 and read 0x68A0A300 and 0x68A0A340: both 0 means the model is right */
    case C71SS_DRU_TLB_DBG:
        s->regs[ti_c71ss_slot(C71SS_DRU_TLB_DBG_DATA0)] = 0;
        s->regs[ti_c71ss_slot(C71SS_DRU_TLB_DBG_DATA1)] = 0;
        return MEMTX_OK;
    default:
        break;
    }
    if (s->regs[ti_c71ss_slot(C71SS_MSMC_SMIRSTAT)] &
        s->regs[ti_c71ss_slot(C71SS_MSMC_SMIESTAT)] & 1 &&
        !s->msmc_irq_logged) {
        s->msmc_irq_logged = true;
        qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: MSMC null-target error "
                      "interrupt pending; its line is not wired (logged "
                      "once)\n", TYPE_TI_J784S4_C7X, s->core);
    }
    ti_c71ss_log_row(s, row, r->wo ? "value stored, its action not modelled"
                     : "value stored, its function not modelled");
    return MEMTX_OK;
}

static const MemoryRegionOps ti_c71ss_mmr_ops = {
    .read_with_attrs = ti_c71ss_mmr_read,
    .write_with_attrs = ti_c71ss_mmr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 8,
    .valid.unaligned = false,
    .impl.min_access_size = 4,
    .impl.max_access_size = 8,
};

static void ti_j784s4_c7x_post(TIJ784S4C7xState *s, uint32_t val)
{
    if (!ti_mailbox_post(s->mbox, s->to_a72, val)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: C71SS%u: word 0x%x to the A72 "
                      "lost, queue %d full\n", TYPE_TI_J784S4_C7X, s->core,
                      val, s->to_a72);
    }
}

/*
 * The rpmsg stand-in: what TI's ipc_echo_test firmware does on the
 * vrings, done here on its behalf (no C7x code runs). TI's Linux 11.02.18
 * (remoteproc_core.c, remoteproc_virtio.c, virtio_rpmsg_bus.c): after
 * loading the image Linux copies the resource table into the loaded
 * ".resource_table" section, allocates both vrings and writes their
 * device address and notify id into the table's rpmsg vdev entry
 * (rproc_alloc_vring(), rp_find_vq()), sets the vdev status DRIVER_OK,
 * fills vring 0 (its rx ring) with 512-byte buffers and kicks it
 * (rpmsg_probe()). The firmware then announces its endpoints to the
 * name service (address 53; TI PDK src_ipc_api.c RPMessage_announce():
 * name[32], endPt, type 0 = Linux's struct rpmsg_ns_msg, RPMSG_NS_CREATE)
 * and answers what Linux sends on vring 1 (its tx ring).
 *
 * The firmware knows where its resource table is linked; this stand-in
 * looks for it: at 4 KB steps in the core's image carveouts of TI's DTs
 * (TI links .resource_table at the start of that carveout, 4 KB aligned:
 * ipc_echo_test_c7x_1 at 0xa8100000, vx_app_rtos_linux_c7x_1 at
 * 0xb2100000, readelf of the SDK 11.02.02.05 images), the first table
 * with an rpmsg vdev (RSC_VDEV, id 7, two vrings) whose status has
 * DRIVER_OK and whose vrings have addresses. Split vrings, legacy layout,
 * little-endian, no event index (the vdev offers only VIRTIO_RPMSG_F_NS).
 * Each buffer is taken and given back at once, so the used index of a
 * ring is also its next avail position. Interrupts are suppressed as the
 * driver asks (VRING_AVAIL_F_NO_INTERRUPT); the kick is the vring's
 * notify id on the A72's queue (k3_rproc_mbox_callback()).
 */
#define RSC_VDEV                3
#define VIRTIO_ID_RPMSG         7
#define VIRTIO_S_DRIVER_OK      4
#define VRING_AVAIL_F_NO_INT    1
#define FW_RSC_ADDR_ANY         0xffffffffU
#define RPMSG_NS_ADDR           53
#define RPMSG_HDR_LEN           16
#define RPMSG_NS_LEN            40
#define RPMSG_MAX_PAYLOAD       496     /* 512-byte buffers less the header */

static const struct {
    uint64_t base, stride, size;
    const char *dt;
} ti_c7x_rsc_windows[] = {
    { 0xa8100000ULL, 0x1000000ULL, 0xf00000,
      "k3-j784s4-evm.dts c71_k-memory" },
    { 0xb2100000ULL, 0x2000000ULL, 0x1f00000,
      "k3-j784s4-vision-apps.dtbo vision-apps-c71_k-memory" },
};

/*
 * What the firmware announces, by image. The stand-in tells the images
 * apart by a string of the loaded image (searched once per boot from the
 * resource table to the end of its carveout); the first entry whose
 * string is found wins, the first (no string) is the default.
 *  - TI vision_apps (SDK 11.02.02.05 vx_app_rtos_linux_c7x_{1..4}.out;
 *    app_utils IPC, its "IPC: HLOS is ready !!!" in .const), as TI's
 *    RTOS SDK 11.02.02.04 sources announce with RPMESSAGE_ALL:
 *    "rpmsg_chrdev" at 13 (APP_IPC_TIOVX_RPMSG_PORT_ID, app_ipc_rtos.c
 *    l.1403), at 21 (the remote service's rx endpoint,
 *    APP_IPC_REMOTE_SERVICE_RPMSG_PORT_ID, app_remote_service.c l.789)
 *    and at its TX endpoint (l.798, property "remote-service-tx-ept"),
 *    then "ti.ipc4.ping-pong" at 14 (APP_IPC_ECHO_TEST_RPMSG_PORT_ID; the
 *    echo test RecvTask, app_ipc_rtos_echo_test.c l.388, started by
 *    appRun() after appInit(), ENABLE_IPC_ECHO_TEST in J784S4's
 *    app_cfg.h), which echoes as ipc_echo_test does (l.415-460). TI's A72
 *    side (vx_app_arm_ipc.out, libtivision_apps) opens 13 and 21. What
 *    travels on 13 (TIOVX object descriptors in shared memory) is the
 *    firmware's own work: taken from the vring, logged (-d unimp), not
 *    answered; 21 is the remote service (ti_c7x_rs_handle()).
 *  - TI ipc_echo_test (default): "ti.ipc4.ping-pong" at 13 and
 *    "rpmsg_chrdev" at 14, both echo.
 * Property "fw" forces the entry (echo-test 0, vision-apps 1) or none.
 */
enum { C7X_FW_AUTO, C7X_FW_ECHO, C7X_FW_VISION, C7X_FW_NONE };
enum { C7X_CTL_AUTO, C7X_CTL_ACK, C7X_CTL_CANCEL, C7X_CTL_NONE };
#define C7X_FWI_ECHO    0       /* ti_c7x_fws indices */
#define C7X_FWI_VISION  1
typedef struct TIC7xEpt {
    const char *name;
    uint32_t addr;      /* 0: the remote service's TX endpoint (property) */
    bool echo;
} TIC7xEpt;
#define C7X_FW_EPTS     4

static const struct {
    const char *what, *sig;
    uint8_t n;
    TIC7xEpt ept[C7X_FW_EPTS];
} ti_c7x_fws[] = {
    { "TI ipc_echo_test", NULL, 2,
      { { "ti.ipc4.ping-pong", TI_C7X_EPT_PING, true },
        { "rpmsg_chrdev", TI_C7X_EPT_CHRDEV, true } } },
    /* HW-VERIFY(c7x): TI's vision_apps C7x firmware (SDK 11.02 vx_app_rtos_linux_c7x_1..4.out) announces to Linux's rpmsg name service four endpoints per C7x: rpmsg_chrdev at 13 (TIOVX), 21 (remote service rx) and the remote service's TX endpoint (112), and ti.ipc4.ping-pong at 14 (echo test), in that order; TI: silent in the documents; read from TI RTOS SDK 11.02.02.04 sources (app_ipc_rtos.c l.1403, app_remote_service.c l.789/798, app_ipc_rtos_echo_test.c l.388, J784S4 app_cfg.h ENABLE_IPC_ECHO_TEST, c7x_1/main.c appInit then appRun); the SDK's prebuilt image may be built with other flags; check: boot TI's SDK 11.02 Linux on the EVM with the default C7x firmware and run ls /sys/bus/rpmsg/devices/ (or dmesg | grep 'creating channel'): the model is right if each C7x shows rpmsg_chrdev at 13, 21 and 112 and ti.ipc4.ping-pong at 14 */
    { "TI vision_apps", "IPC: HLOS is ready", 4,
      { { "rpmsg_chrdev", 13, false }, { "rpmsg_chrdev", 21, false },
        { "rpmsg_chrdev", 0, false },
        { "ti.ipc4.ping-pong", TI_C7X_EPT_CHRDEV, true } } },
};

/* Endpoint @i of the firmware the stand-in plays, and how many it has. */
static uint32_t ti_c7x_fw_ept(TIJ784S4C7xState *s, int i)
{
    uint32_t a = ti_c7x_fws[s->fw].ept[i].addr;

    return a ? a : s->rs_tx_ept;
}

static uint8_t ti_c7x_fw_neps(TIJ784S4C7xState *s)
{
    return ti_c7x_fws[s->fw < ARRAY_SIZE(ti_c7x_fws) ? s->fw : 0].n;
}

typedef struct TIC7xVring {
    uint64_t da;
    uint32_t num, align, notifyid;
    uint64_t avail, used;
} TIC7xVring;

static bool c7x_rd(uint64_t a, void *buf, unsigned len)
{
    return address_space_read(&address_space_memory, a,
                              MEMTXATTRS_UNSPECIFIED, buf, len) == MEMTX_OK;
}

static bool c7x_wr(uint64_t a, const void *buf, unsigned len)
{
    return address_space_write(&address_space_memory, a,
                               MEMTXATTRS_UNSPECIFIED, buf, len) == MEMTX_OK;
}

static uint32_t c7x_ld32(uint64_t a)
{
    uint32_t v;

    return c7x_rd(a, &v, 4) ? le32_to_cpu(v) : 0;
}

static uint16_t c7x_ld16(uint64_t a)
{
    uint16_t v;

    return c7x_rd(a, &v, 2) ? le16_to_cpu(v) : 0;
}

static void c7x_st32(uint64_t a, uint32_t v)
{
    v = cpu_to_le32(v);
    c7x_wr(a, &v, 4);
}

static void c7x_st16(uint64_t a, uint16_t v)
{
    v = cpu_to_le16(v);
    c7x_wr(a, &v, 2);
}

/*
 * The rpmsg vdev of the resource table at @t (Linux remoteproc.h struct
 * resource_table, fw_rsc_vdev, fw_rsc_vdev_vring): true if there is one
 * and it is ready (DRIVER_OK, both vrings placed).
 */
static bool ti_c7x_rsc_parse(uint64_t t, TIC7xVring vr[2])
{
    uint32_t hdr[4], num;

    if (!c7x_rd(t, hdr, sizeof(hdr)) || le32_to_cpu(hdr[0]) != 1 ||
        hdr[2] || hdr[3]) {
        return false;
    }
    num = le32_to_cpu(hdr[1]);
    if (num == 0 || num > 32) {
        return false;
    }
    for (uint32_t i = 0; i < num; i++) {
        uint32_t off = c7x_ld32(t + 16 + 4 * i), e[6];
        uint8_t st[2];

        if (off < 16 + 4 * num || off > 0x10000 ||
            !c7x_rd(t + off, e, sizeof(e)) ||
            le32_to_cpu(e[0]) != RSC_VDEV ||
            le32_to_cpu(e[1]) != VIRTIO_ID_RPMSG ||
            !c7x_rd(t + off + 24, st, 2) || st[1] < 2) {
            continue;
        }
        if (!(st[0] & VIRTIO_S_DRIVER_OK)) {
            return false;
        }
        for (int j = 0; j < 2; j++) {
            uint64_t r = t + off + 28 + 20 * j;
            TIC7xVring *v = &vr[j];

            v->da = c7x_ld32(r);
            v->align = c7x_ld32(r + 4);
            v->num = c7x_ld32(r + 8);
            v->notifyid = c7x_ld32(r + 12);
            if (v->da == FW_RSC_ADDR_ANY || !v->num || v->num > 0x8000 ||
                !is_power_of_2(v->num) || !is_power_of_2(v->align)) {
                return false;
            }
            v->avail = v->da + 16ULL * v->num;
            v->used = ROUND_UP(v->avail + 6 + 2ULL * v->num, v->align);
        }
        return true;
    }
    return false;
}

static bool ti_c7x_rsc_find(TIJ784S4C7xState *s, TIC7xVring vr[2])
{
    if (s->rsc && ti_c7x_rsc_parse(s->rsc, vr)) {
        return true;
    }
    s->rsc = 0;
    for (int w = 0; w < ARRAY_SIZE(ti_c7x_rsc_windows); w++) {
        uint64_t b = ti_c7x_rsc_windows[w].base +
                     s->core * ti_c7x_rsc_windows[w].stride;

        for (uint64_t o = 0; o < ti_c7x_rsc_windows[w].size; o += 0x1000) {
            if (ti_c7x_rsc_parse(b + o, vr)) {
                s->rsc = b + o;
                s->rsc_end = b + ti_c7x_rsc_windows[w].size;
                trace_ti_j784s4_c7x_rsc(s->core, s->rsc, vr[0].da,
                                        vr[0].notifyid, vr[1].da,
                                        vr[1].notifyid, vr[0].num);
                return true;
            }
        }
    }
    return false;
}

/* The next buffer Linux made available on @v: descriptor head, or -1. */
static int ti_c7x_vring_peek(const TIC7xVring *v, uint64_t *addr,
                             uint32_t *len)
{
    uint16_t used = c7x_ld16(v->used + 2);
    uint16_t head;
    uint64_t d;

    if (c7x_ld16(v->avail + 2) == used) {
        return -1;
    }
    smp_rmb();
    head = c7x_ld16(v->avail + 4 + 2 * (used % v->num));
    if (head >= v->num || !c7x_rd(v->da + 16ULL * head, &d, 8)) {
        return -1;
    }
    *addr = le64_to_cpu(d);
    *len = c7x_ld32(v->da + 16ULL * head + 8);
    return head;
}

/* Give buffer @head back on @v with @len bytes written; the new index. */
static uint16_t ti_c7x_vring_push(const TIC7xVring *v, int head,
                                  uint32_t len)
{
    uint16_t used = c7x_ld16(v->used + 2);

    c7x_st32(v->used + 4 + 8ULL * (used % v->num), head);
    c7x_st32(v->used + 8 + 8ULL * (used % v->num), len);
    smp_wmb();
    c7x_st16(v->used + 2, used + 1);
    return used + 1;
}

/* Send one message to Linux on its rx ring; false if it has no buffer. */
static bool ti_c7x_rpmsg_send(TIJ784S4C7xState *s, const TIC7xVring *rx,
                              uint32_t src, uint32_t dst, const void *data,
                              uint16_t len)
{
    uint64_t addr;
    uint32_t blen;
    int head = ti_c7x_vring_peek(rx, &addr, &blen);
    uint32_t hdr[4];

    if (head < 0) {
        return false;
    }
    if (blen < RPMSG_HDR_LEN) {
        len = 0;
    } else if (len > blen - RPMSG_HDR_LEN) {
        len = blen - RPMSG_HDR_LEN;
    }
    hdr[0] = cpu_to_le32(src);
    hdr[1] = cpu_to_le32(dst);
    hdr[2] = 0;
    hdr[3] = cpu_to_le32(len);          /* len 15:0, flags 31:16 = 0 */
    if (blen >= RPMSG_HDR_LEN) {
        c7x_wr(addr, hdr, sizeof(hdr));
        c7x_wr(addr + RPMSG_HDR_LEN, data, len);
    }
    s->rx_used = ti_c7x_vring_push(rx, head, RPMSG_HDR_LEN + len);
    trace_ti_j784s4_c7x_rpmsg(s->core, "to Linux", src, dst, len);
    return true;
}

/* Which firmware is loaded (ti_c7x_fws): its string in the image. */
static uint8_t ti_c7x_fw_pick(TIJ784S4C7xState *s)
{
    if (s->fw_mode == C7X_FW_ECHO || s->fw_mode == C7X_FW_VISION) {
        uint8_t f = s->fw_mode == C7X_FW_VISION ? C7X_FWI_VISION
                                                 : C7X_FWI_ECHO;

        trace_ti_j784s4_c7x_fw(s->core, ti_c7x_fws[f].what);
        return f;
    }

    hwaddr len = s->rsc_end > s->rsc ? s->rsc_end - s->rsc : 0;
    void *p = len ? address_space_map(&address_space_memory, s->rsc, &len,
                                      false, MEMTXATTRS_UNSPECIFIED) : NULL;
    int i, found = 0;

    for (i = 1; p && !found && i < ARRAY_SIZE(ti_c7x_fws); i++) {
        if (memmem(p, len, ti_c7x_fws[i].sig, strlen(ti_c7x_fws[i].sig))) {
            found = i;
        }
    }
    if (p) {
        address_space_unmap(&address_space_memory, p, len, false, 0);
    }
    trace_ti_j784s4_c7x_fw(s->core, ti_c7x_fws[found].what);
    return found;
}

/*
 * Endpoints announced to Linux in this boot (stand-in or mock), so that a
 * mock attaching to a running core learns them (EPT frames).
 */
static void ti_c7x_ep_clear(TIJ784S4C7xState *s)
{
    s->neps = 0;
    s->silent = false;
    s->silent_logged = false;
}

static void ti_c7x_ep_note(TIJ784S4C7xState *s, const uint8_t *ns,
                           uint8_t owner)
{
    uint32_t addr = ldl_le_p(ns + 32), flags = ldl_le_p(ns + 36);
    int i;

    for (i = 0; i < s->neps && s->ep_addr[i] != addr; i++) {
        ;
    }
    if (flags & 1) {                    /* RPMSG_NS_DESTROY */
        if (i < s->neps) {
            s->neps--;
            s->ep_addr[i] = s->ep_addr[s->neps];
            s->ep_owner[i] = s->ep_owner[s->neps];
            memcpy(&s->ep_name[32 * i], &s->ep_name[32 * s->neps], 32);
        }
        return;
    }
    if (i == s->neps) {
        if (s->neps == TI_C7X_MAX_EPTS) {
            qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: over %d endpoints "
                          "announced; 0x%x not remembered for a mock that "
                          "attaches later\n", TYPE_TI_J784S4_C7X, s->core,
                          TI_C7X_MAX_EPTS, addr);
            return;
        }
        s->neps++;
    }
    s->ep_addr[i] = addr;
    s->ep_owner[i] = owner;
    memcpy(&s->ep_name[32 * i], ns, 32);
    s->ep_name[32 * i + 31] = 0;
}

/*
 * TI ipc_echo_test's RecvTask (TI PDK examples/common/src/ipc_testsetup.c
 * l.255-300): the message is made a string (str[len] = 0), a match of
 * sscanf "ping %d" is answered "pong %d" with its NUL (len counts the
 * NUL), anything else goes back as it came (len bytes).
 * HW-VERIFY(c7x): a message of 256 bytes or more to an ipc_echo_test endpoint is echoed whole (up to 496 bytes); TI: ipc_testsetup.c receives into char str[MSGSIZE] (MSGSIZE 256, l.71) and writes str[len] = 0, so 256 bytes and more overflow that buffer: what the firmware then does is undefined; check: on an EVM with TI's ipc_echo_test on c71_0, write 300 bytes to /dev/rpmsgN of rpmsg_chrdev (address 14) and compare what comes back, and whether the core still answers "ping 1" afterwards
 */
static uint16_t ti_c7x_echo_reply(const uint8_t *in, uint16_t n,
                                  uint8_t *out)
{
    char str[RPMSG_MAX_PAYLOAD + 1];
    int v;

    memcpy(str, in, n);
    str[n] = 0;
    if (sscanf(str, "ping %d", &v) == 1) {
        return snprintf((char *)out, 256, "pong %d", v) + 1;
    }
    memcpy(out, in, n);
    return n;
}

/*
 * TI vision_apps' remote service on the C7x (TI RTOS SDK 11.02 app_utils
 * utils/remote_service/src/app_remote_service.c l.215-420, _priv.h): the
 * message starts with app_service_msg_header_t {u8 service_name[64]; u32
 * cmd; u32 flags; u32 prm_size; s32 status} (80 bytes), the parameters
 * follow. HANDSHAKE_REQUEST: a RESPONSE header (name "rpmsg_chrdev",
 * status = the firmware's TX endpoint, flags NO_WAIT_ACK, prm_size 0)
 * from 21 to the sender; HANDSHAKE_CONFIRM: its status (Linux's RX
 * endpoint) stored; any other command: the handler registered for the
 * service name, status = its return or -1 ("Unable to find handler");
 * then, unless the request has NO_WAIT_ACK, the received message (status
 * updated, parameters as the handler left them) back to the sender.
 * Handlers here (no C7x code runs): "rtos_test" (TI vision_apps
 * app_run_rtos_test.c, registered on the J784S4 C7x by app_init.c
 * l.839: returns 0; its count x delay ms wait is not modelled, the ack
 * comes at once) and, with "remote-service-test", TI's
 * "com.ti.remote_service_test" (app_remote_service_test.c l.532-616,
 * not registered on a J784S4 C7x by TI's app_init.c: cmd 0x1234
 * increments the u32 parameter, 0x5678 (a shared-memory counter) is
 * logged and not done, others return 0). Every other service (TI's perf
 * stats, application services) is C7x code: status -1.
 * The bytes of the buffer past the message are zeros here (TI's static
 * rx buffer would hold the previous message's).
 */
#define RS_EPT              21      /* APP_IPC_REMOTE_SERVICE_RPMSG_PORT_ID */
#define RS_HDR              80
#define RS_CMD_REQUEST      0xDEAD0001U
#define RS_CMD_RESPONSE     0xDEAD0002U
#define RS_CMD_CONFIRM      0xDEAD0003U
#define RS_F_NO_WAIT_ACK    1U

/* rx buffers the answer to message @m needs */
static unsigned ti_c7x_rs_need(const uint8_t *m)
{
    return (ldl_le_p(m + 64) == RS_CMD_REQUEST) +
           !(ldl_le_p(m + 68) & RS_F_NO_WAIT_ACK);
}

static int32_t ti_c7x_rs_run(TIJ784S4C7xState *s, uint8_t *m)
{
    char name[65];
    uint32_t cmd = ldl_le_p(m + 64);

    memcpy(name, m, 64);
    name[64] = 0;
    if (!strcmp(name, "rtos_test")) {
        return 0;
    }
    if (s->rs_test && !strcmp(name, "com.ti.remote_service_test")) {
        if (cmd == 0x1234) {
            stl_le_p(m + RS_HDR, ldl_le_p(m + RS_HDR) + 1);
        } else if (cmd == 0x5678) {
            qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: remote service %s cmd "
                          "0x5678 (a counter in shared memory): not "
                          "modelled, status 0, memory not touched\n",
                          TYPE_TI_J784S4_C7X, s->core, name);
        }
        return 0;
    }
    qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: remote service [%s] cmd 0x%x: "
                  "no handler (the service is C7x code, none runs): "
                  "status -1\n", TYPE_TI_J784S4_C7X, s->core, name, cmd);
    return -1;
}

static void ti_c7x_rs_handle(TIJ784S4C7xState *s, const TIC7xVring *rx,
                             uint32_t src, uint8_t *m, uint16_t n)
{
    uint32_t cmd = ldl_le_p(m + 64), flags = ldl_le_p(m + 68);

    if (cmd == RS_CMD_REQUEST) {
        uint8_t r[RS_HDR] = { 0 };

        pstrcpy((char *)r, 64, "rpmsg_chrdev");
        stl_le_p(r + 64, RS_CMD_RESPONSE);
        stl_le_p(r + 68, RS_F_NO_WAIT_ACK);
        stl_le_p(r + 76, s->rs_tx_ept);
        ti_c7x_rpmsg_send(s, rx, RS_EPT, src, r, sizeof(r));
    } else if (cmd == RS_CMD_CONFIRM) {
        s->rs_linux_ept = ldl_le_p(m + 76);
    } else {
        stl_le_p(m + 76, ti_c7x_rs_run(s, m));
    }
    if (!(flags & RS_F_NO_WAIT_ACK)) {
        ti_c7x_rpmsg_send(s, rx, RS_EPT, src, m, n);
    }
}

static void ti_c7x_rpmsg_kick(TIJ784S4C7xState *s)
{
    TIC7xVring vr[2], *rx = &vr[0], *tx = &vr[1];
    const TIC7xEpt *ns;
    bool to_rx = false, to_tx = false;
    uint64_t addr;
    uint32_t len;
    int head;

    if (s->fw_mode == C7X_FW_NONE) {
        return;                 /* a firmware without IPC: never here */
    }
    if (!ti_c7x_rsc_find(s, vr)) {
        if (!s->rsc_logged) {
            s->rsc_logged = true;
            qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: vring kick, but no "
                          "resource table with a ready rpmsg vdev in the "
                          "core's carveouts: no rpmsg answer (logged "
                          "once)\n", TYPE_TI_J784S4_C7X, s->core);
        }
        return;
    }
    /* Linux's vrings are new (zeroed) after a restart: a new boot */
    if (c7x_ld16(rx->used + 2) != s->rx_used) {
        s->announced = 0;
        s->rx_used = c7x_ld16(rx->used + 2);
        ti_c7x_ep_clear(s);
    }
    if (s->silent) {
        /*
         * A mock announced this boot's endpoints and left: nothing on the
         * C7x answers them now (as with a C7x whose IPC task stopped);
         * Linux's messages are taken and dropped until the next boot.
         */
        while ((head = ti_c7x_vring_peek(tx, &addr, &len)) >= 0) {
            if (!s->silent_logged) {
                s->silent_logged = true;
                qemu_log_mask(LOG_GUEST_ERROR, "%s: C71SS%u: the C7x mock "
                              "left during this boot: Linux's messages are "
                              "dropped, unanswered, until the core's next "
                              "start (logged once)\n", TYPE_TI_J784S4_C7X,
                              s->core);
            }
            ti_c7x_vring_push(tx, head, 0);
            to_tx = true;
        }
        if (to_tx && !(c7x_ld16(tx->avail) & VRING_AVAIL_F_NO_INT)) {
            ti_j784s4_c7x_post(s, tx->notifyid);
        }
        return;
    }
    if (s->announced == 0 && c7x_ld16(rx->used + 2) == 0) {
        s->fw = ti_c7x_fw_pick(s);
        s->unimp_logged = 0;
    }
    if (s->fw >= ARRAY_SIZE(ti_c7x_fws)) {
        s->fw = 0;
    }
    ns = ti_c7x_fws[s->fw].ept;
    while (s->announced < ti_c7x_fw_neps(s)) {
        uint8_t m[RPMSG_NS_LEN] = { 0 };
        uint32_t a = cpu_to_le32(ti_c7x_fw_ept(s, s->announced));

        pstrcpy((char *)m, 32, ns[s->announced].name);
        memcpy(m + 32, &a, 4);          /* flags 0: RPMSG_NS_CREATE */
        if (!ti_c7x_rpmsg_send(s, rx, RPMSG_NS_ADDR, RPMSG_NS_ADDR, m,
                               sizeof(m))) {
            break;
        }
        ti_c7x_ep_note(s, m, 1);
        s->announced++;
        to_rx = true;
    }
    while (s->announced == ti_c7x_fw_neps(s) &&
           (head = ti_c7x_vring_peek(tx, &addr, &len)) >= 0) {
        uint32_t hdr[4], src = 0, dst = 0;
        uint16_t n = 0;
        uint8_t data[RPMSG_MAX_PAYLOAD + 32] = { 0 };

        if (len >= RPMSG_HDR_LEN && c7x_rd(addr, hdr, sizeof(hdr))) {
            src = le32_to_cpu(hdr[0]);
            dst = le32_to_cpu(hdr[1]);
            n = MIN(le32_to_cpu(hdr[3]) & 0xffff,
                    MIN(len - RPMSG_HDR_LEN, RPMSG_MAX_PAYLOAD));
            c7x_rd(addr + RPMSG_HDR_LEN, data, n);
        }
        trace_ti_j784s4_c7x_rpmsg(s->core, "from Linux", src, dst, n);
        int e = -1;

        for (int j = 0; j < ti_c7x_fw_neps(s); j++) {
            if (dst == ti_c7x_fw_ept(s, j)) {
                e = j;
            }
        }
        if (e >= 0 && ns[e].echo) {
            /* the echo (ping-pong) back to the sender's address */
            uint8_t out[RPMSG_MAX_PAYLOAD];
            uint16_t olen = ti_c7x_echo_reply(data, n, out);

            if (!ti_c7x_rpmsg_send(s, rx, dst, src, out, olen)) {
                break;                  /* no rx buffer: next kick */
            }
            s->echoes++;
            to_rx = true;
        } else if (e >= 0 && s->fw == C7X_FWI_VISION && dst == RS_EPT) {
            unsigned need = ti_c7x_rs_need(data);

            if ((uint16_t)(c7x_ld16(rx->avail + 2) -
                           c7x_ld16(rx->used + 2)) < need) {
                break;                  /* no rx buffers: next kick */
            }
            ti_c7x_rs_handle(s, rx, src, data, n);
            to_rx |= need > 0;
        } else if (s->fw == C7X_FWI_VISION && dst == s->rs_tx_ept) {
            /* the remote service's TX endpoint: queued there, unread */
            trace_ti_j784s4_c7x_rpmsg(s->core, "to the TX endpoint, taken",
                                      src, dst, n);
        } else if (e >= 0) {
            if (!(s->unimp_logged & (1u << e))) {
                s->unimp_logged |= 1u << e;
                qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: rpmsg from 0x%x to "
                              "%s at %u (%s), %u bytes: what the firmware "
                              "does with it is not modelled, no C7x code "
                              "runs; taken, not answered (logged once per "
                              "endpoint and start)\n", TYPE_TI_J784S4_C7X,
                              s->core, src, ns[e].name, dst,
                              ti_c7x_fws[s->fw].what, n);
            }
        } else if (dst != RPMSG_NS_ADDR) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: C71SS%u: rpmsg from 0x%x "
                          "to 0x%x: no such endpoint (%s has %u of its "
                          "own), dropped\n", TYPE_TI_J784S4_C7X, s->core, src,
                          dst, ti_c7x_fws[s->fw].what, ti_c7x_fw_neps(s));
        }
        ti_c7x_vring_push(tx, head, 0);
        to_tx = true;
    }
    if (to_rx && !(c7x_ld16(rx->avail) & VRING_AVAIL_F_NO_INT)) {
        ti_j784s4_c7x_post(s, rx->notifyid);
    }
    if (to_tx && !(c7x_ld16(tx->avail) & VRING_AVAIL_F_NO_INT)) {
        ti_j784s4_c7x_post(s, tx->notifyid);
    }
}

/*
 * The mock link (the mock protocol, see docs/j784s4/blocks/c7x/model.md):
 * with property "mock" naming a chardev (the
 * same for all four cores), a program outside QEMU plays the C7x side of
 * the cores it claims in its HELLO. For those cores the stand-in no
 * longer answers by itself: each message Linux puts on vring 1 goes to
 * the chardev (TO_C7X), each FROM_C7X and NS frame goes into Linux's
 * vring 0 (queued until Linux has a buffer), with the kicks of TI's path.
 * The control words (SHUTDOWN, ECHO_REQUEST, SUSPEND) are answered here
 * and reported (MBOX_TO_C7X), unless the client asked for them (CTRL).
 * Frames: u32 length of what follows, u16 type, u8 core, u8 0, payload;
 * little-endian. Version 2; a version-1 client gets version 1's frames.
 *
 * QEMU never waits for the client: frames go through a 1 MB queue,
 * written as the socket takes them; a frame that does not fit is dropped
 * and counted (DROPPED once there is room again). When the client goes
 * away its cores fall back to the stand-in: at once if nothing was
 * announced in the current boot, else silent until the core's next boot
 * (Linux's messages taken and dropped, control words answered, a control
 * word the client still had to answer answered now).
 */
enum {
    C7XM_HELLO = 1, C7XM_STATE, C7XM_NS, C7XM_TO_C7X, C7XM_FROM_C7X,
    C7XM_MEM_READ, C7XM_MEM_DATA, C7XM_MEM_WRITE, C7XM_MBOX_TO_C7X,
    C7XM_MBOX_TO_A72, C7XM_ERROR, C7XM_EPT, C7XM_DROPPED,
};
enum {
    C7XM_EV_STARTED = 1, C7XM_EV_STOPPED, C7XM_EV_SHUTDOWN, C7XM_EV_VDEV_READY,
    C7XM_EV_ATTACHED, C7XM_EV_CRASHED,
};
#define C7XM_VERSION        2
#define C7XM_MIN_VERSION    1
#define C7XM_CAP_KICKS      0x1     /* every mailbox word, kicks included */
#define C7XM_CAP_CTRL       0x2     /* the client answers control words */
#define C7XM_CAPS           (C7XM_CAP_KICKS | C7XM_CAP_CTRL)
#define C7XM_F_RUNNING      0x1     /* STATE flags (version 2) */
#define C7XM_F_VDEV         0x2
#define C7XM_F_SILENT       0x4
#define C7XM_F_CRASHED      0x8
#define C7XM_HDR            8
#define C7XM_MAX_FRAME      (C7XM_HDR + 16 + 65536)
#define C7XM_MAX_MEM        65536
#define C7XM_MAX_PENDING    1024
#define C7XM_TXQ_SIZE       (1024 * 1024)

typedef struct TIC7xMsg {
    uint32_t src, dst;
    uint16_t len;
    uint8_t data[RPMSG_MAX_PAYLOAD];
} TIC7xMsg;

typedef struct TIC7xHub {
    CharFrontend be;
    char *id;
    bool connected;
    uint16_t version;                   /* the client's (HELLO) */
    uint16_t caps;
    uint32_t mask;                      /* cores the client claimed */
    TIJ784S4C7xState *core[4];
    uint8_t buf[C7XM_MAX_FRAME];
    uint32_t have;
    uint8_t *txq;                       /* ring, C7XM_TXQ_SIZE */
    uint32_t txq_head, txq_len;
    guint watch;
    uint32_t dropped;                   /* frames dropped, not yet told */
    uint64_t dropped_total;
    Error *blocker;
} TIC7xHub;

static TIC7xHub *ti_c7x_hub;

static bool ti_c7x_mocked(TIJ784S4C7xState *s)
{
    return ti_c7x_hub && ti_c7x_hub->core[s->core] == s &&
           (ti_c7x_hub->mask & (1u << s->core));
}

static bool ti_c7x_mock_cap(TIJ784S4C7xState *s, uint16_t cap)
{
    return ti_c7x_mocked(s) && (ti_c7x_hub->caps & cap);
}

static void ti_c7x_mock_flush(TIC7xHub *h);

static gboolean ti_c7x_mock_watch_cb(void *do_not_use, GIOCondition cond,
                                     void *opaque)
{
    TIC7xHub *h = opaque;

    h->watch = 0;
    ti_c7x_mock_flush(h);
    return G_SOURCE_REMOVE;
}

static bool ti_c7x_mock_put(TIC7xHub *h, const uint8_t *hdr,
                            const void *a, uint32_t alen,
                            const void *b, uint32_t blen)
{
    const void *part[3] = { hdr, a, b };
    uint32_t plen[3] = { C7XM_HDR, alen, blen };

    if (C7XM_TXQ_SIZE - h->txq_len < C7XM_HDR + alen + blen) {
        return false;
    }
    for (int k = 0; k < 3; k++) {
        for (uint32_t i = 0; i < plen[k]; i++) {
            h->txq[(h->txq_head + h->txq_len++) % C7XM_TXQ_SIZE] =
                ((const uint8_t *)part[k])[i];
        }
    }
    return true;
}

static void ti_c7x_mock_flush(TIC7xHub *h)
{
    while (h->connected && h->txq_len) {
        uint32_t chunk = MIN(h->txq_len, C7XM_TXQ_SIZE - h->txq_head);
        int n = qemu_chr_fe_write(&h->be, h->txq + h->txq_head, chunk);

        if (n <= 0) {
            break;
        }
        h->txq_head = (h->txq_head + n) % C7XM_TXQ_SIZE;
        h->txq_len -= n;
    }
    if (h->connected && h->dropped && h->version >= 2) {
        uint8_t hd[C7XM_HDR], c[4];

        stl_le_p(hd, 4 + 4);
        stw_le_p(hd + 4, C7XM_DROPPED);
        hd[6] = 0xff;
        hd[7] = 0;
        stl_le_p(c, h->dropped);
        if (ti_c7x_mock_put(h, hd, c, 4, NULL, 0)) {
            h->dropped = 0;
            ti_c7x_mock_flush(h);
            return;
        }
    }
    if (h->connected && h->txq_len && !h->watch) {
        h->watch = qemu_chr_fe_add_watch(&h->be, G_IO_OUT | G_IO_HUP,
                                         ti_c7x_mock_watch_cb, h);
    }
}

static void ti_c7x_mock_frame(int core, uint16_t type, const void *a,
                              uint32_t alen, const void *b, uint32_t blen)
{
    TIC7xHub *h = ti_c7x_hub;
    uint8_t hd[C7XM_HDR];

    if (!h || !h->connected) {
        return;
    }
    stl_le_p(hd, 4 + alen + blen);
    stw_le_p(hd + 4, type);
    hd[6] = core;
    hd[7] = 0;
    if (!ti_c7x_mock_put(h, hd, a, alen, b, blen)) {
        if (!h->dropped_total) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: C7x mock: the client does "
                          "not read; frames dropped (1 MB queued; logged "
                          "once per connection)\n", TYPE_TI_J784S4_C7X);
        }
        h->dropped++;
        h->dropped_total++;
        return;
    }
    trace_ti_j784s4_c7x_mock(core, "to client", type, alen + blen);
    ti_c7x_mock_flush(h);
}

static void ti_c7x_mock_error(int core, uint32_t code, const char *text)
{
    uint8_t c[4];

    stl_le_p(c, code);
    ti_c7x_mock_frame(core, C7XM_ERROR, c, 4, text, strlen(text));
    qemu_log_mask(LOG_GUEST_ERROR, "%s: C7x mock: %s\n",
                  TYPE_TI_J784S4_C7X, text);
}

/*
 * STATE: event, num, rsc, rx da, tx da, rx id, tx id, boot vector; from
 * version 2 also flags (running, vdev ready, silent), endpoints known.
 */
static void ti_c7x_mock_state(TIJ784S4C7xState *s, uint32_t ev,
                              const TIC7xVring *vr, uint64_t bootvector)
{
    uint8_t p[56] = { 0 };
    uint32_t flags = (s->running ? C7XM_F_RUNNING : 0) |
                     (vr ? C7XM_F_VDEV : 0) | (s->silent ? C7XM_F_SILENT : 0) |
                     (s->crashed ? C7XM_F_CRASHED : 0);

    if (!ti_c7x_mocked(s) ||
        (ev == C7XM_EV_CRASHED && ti_c7x_hub->version < 2)) {
        return;
    }
    stl_le_p(p, ev);
    if (vr) {
        stl_le_p(p + 4, vr[0].num);
        stq_le_p(p + 8, s->rsc);
        stq_le_p(p + 16, vr[0].da);
        stq_le_p(p + 24, vr[1].da);
        stl_le_p(p + 32, vr[0].notifyid);
        stl_le_p(p + 36, vr[1].notifyid);
    }
    stq_le_p(p + 40, bootvector);
    stl_le_p(p + 48, flags);
    stl_le_p(p + 52, s->neps);
    ti_c7x_mock_frame(s->core, C7XM_STATE, p,
                      ti_c7x_hub->version >= 2 ? 56 : 48, NULL, 0);
}

static void ti_c7x_mock_drop_pending(TIJ784S4C7xState *s)
{
    if (s->pending) {
        g_queue_free_full(s->pending, g_free);
        s->pending = NULL;
    }
}

/* Linux's vrings for a mocked core: forward, deliver, kick. */
static void ti_c7x_mock_kick(TIJ784S4C7xState *s)
{
    TIC7xVring vr[2], *rx = &vr[0], *tx = &vr[1];
    bool to_rx = false, to_tx = false;
    uint64_t addr;
    uint32_t len;
    int head;

    if (!ti_c7x_rsc_find(s, vr)) {
        return;
    }
    if (c7x_ld16(rx->used + 2) != s->rx_used) {
        /* new (zeroed) vrings: a new boot */
        s->rx_used = c7x_ld16(rx->used + 2);
        s->mock_ready = false;
        ti_c7x_ep_clear(s);
    }
    if (!s->mock_ready) {
        s->mock_ready = true;
        ti_c7x_mock_state(s, C7XM_EV_VDEV_READY, vr, s->bootvector);
    }
    while ((head = ti_c7x_vring_peek(tx, &addr, &len)) >= 0) {
        uint32_t hdr[4];
        uint8_t p[12], data[RPMSG_MAX_PAYLOAD];
        uint16_t n = 0;

        if (len >= RPMSG_HDR_LEN && c7x_rd(addr, hdr, sizeof(hdr))) {
            n = MIN(le32_to_cpu(hdr[3]) & 0xffff,
                    MIN(len - RPMSG_HDR_LEN, RPMSG_MAX_PAYLOAD));
            c7x_rd(addr + RPMSG_HDR_LEN, data, n);
            memcpy(p, hdr, 8);                  /* src, dst */
            stw_le_p(p + 8, n);
            stw_le_p(p + 10, le32_to_cpu(hdr[3]) >> 16);    /* flags */
            trace_ti_j784s4_c7x_rpmsg(s->core, "from Linux to the mock",
                                      le32_to_cpu(hdr[0]),
                                      le32_to_cpu(hdr[1]), n);
            ti_c7x_mock_frame(s->core, C7XM_TO_C7X, p, sizeof(p), data, n);
        }
        ti_c7x_vring_push(tx, head, 0);
        to_tx = true;
    }
    while (s->pending && !g_queue_is_empty(s->pending)) {
        TIC7xMsg *m = g_queue_peek_head(s->pending);

        if (!ti_c7x_rpmsg_send(s, rx, m->src, m->dst, m->data, m->len)) {
            break;                      /* no rx buffer: next kick */
        }
        if (m->src == RPMSG_NS_ADDR && m->dst == RPMSG_NS_ADDR &&
            m->len == RPMSG_NS_LEN) {
            ti_c7x_ep_note(s, m->data, 2);
        }
        g_free(g_queue_pop_head(s->pending));
        to_rx = true;
    }
    if (to_rx && !(c7x_ld16(rx->avail) & VRING_AVAIL_F_NO_INT)) {
        ti_j784s4_c7x_post(s, rx->notifyid);
    }
    if (to_tx && !(c7x_ld16(tx->avail) & VRING_AVAIL_F_NO_INT)) {
        ti_j784s4_c7x_post(s, tx->notifyid);
    }
}

static void ti_c7x_mock_queue(TIJ784S4C7xState *s, uint32_t src,
                              uint32_t dst, const uint8_t *data, uint32_t n)
{
    TIC7xMsg *m;

    if (n > RPMSG_MAX_PAYLOAD) {
        ti_c7x_mock_error(s->core, 3, "message longer than 496 bytes, "
                          "dropped");
        return;
    }
    if (!s->pending) {
        s->pending = g_queue_new();
    }
    if (g_queue_get_length(s->pending) >= C7XM_MAX_PENDING) {
        ti_c7x_mock_error(s->core, 4, "1024 messages wait for Linux's "
                          "buffers already, dropped");
        return;
    }
    m = g_new0(TIC7xMsg, 1);
    m->src = src;
    m->dst = dst;
    m->len = n;
    memcpy(m->data, data, n);
    g_queue_push_tail(s->pending, m);
    ti_c7x_mock_kick(s);
}

/* MEM_READ / MEM_WRITE: RAM only (the carveouts and shared memory). */
static uint32_t ti_c7x_mock_mem(uint64_t addr, uint32_t len, void *buf,
                                bool write)
{
    MemoryRegionSection sec;
    uint32_t st = 0;

    if (!len || len > C7XM_MAX_MEM || addr + len < addr) {
        return 1;
    }
    sec = memory_region_find(get_system_memory(), addr, len);
    if (!sec.mr || !memory_region_is_ram(sec.mr) ||
        int128_get64(sec.size) < len) {
        st = 2;
    } else if ((write ? address_space_write(&address_space_memory, addr,
                                            MEMTXATTRS_UNSPECIFIED, buf, len)
                      : address_space_read(&address_space_memory, addr,
                                           MEMTXATTRS_UNSPECIFIED, buf, len))
               != MEMTX_OK) {
        st = 2;
    }
    if (sec.mr) {
        memory_region_unref(sec.mr);
    }
    return st;
}

static uint32_t ti_c7x_ctrl_reply(TIJ784S4C7xState *s, uint32_t w);
static void ti_c7x_standin_shutdown(TIJ784S4C7xState *s);
static void ti_c7x_mock_released(TIJ784S4C7xState *s);
static void ti_c7x_update_mbox(TIJ784S4C7xState *s);

/* A core the client claims now: tell it where the core is (version 2). */
static void ti_c7x_mock_claimed(TIJ784S4C7xState *s)
{
    TIC7xVring vr[2];
    bool vdev;

    if (s->mock_rel_pending) {
        /* migrated while claimed: the source's client is gone first */
        s->mock_rel_pending = false;
        ti_c7x_mock_released(s);
    }
    vdev = s->running && ti_c7x_rsc_find(s, vr);

    if (ti_c7x_hub->version >= 2) {
        ti_c7x_mock_state(s, C7XM_EV_ATTACHED, vdev ? vr : NULL,
                          s->bootvector);
        for (int i = 0; i < s->neps; i++) {
            uint8_t e[8];

            stl_le_p(e, s->ep_addr[i]);
            stl_le_p(e + 4, s->ep_owner[i]);
            ti_c7x_mock_frame(s->core, C7XM_EPT, e, 8, &s->ep_name[32 * i],
                              32);
        }
    }
    s->mock_ready = false;
    if (s->running && !s->crashed && !s->halted) {
        ti_c7x_mock_kick(s);
    }
}

/*
 * The client lets go of core @s (it disconnected or dropped the core from
 * its mask, or a migration moved the core away from it): the stand-in
 * again, silent until the next boot if the client had announced in this
 * one; a control word the client still had to answer answered now, as
 * the stand-in would (ti_c7x_ctrl_reply(): the same policy).
 */
static void ti_c7x_mock_released(TIJ784S4C7xState *s)
{
    bool mock_eps = false;

    for (int i = 0; i < s->neps; i++) {
        mock_eps |= s->ep_owner[i] == 2;
    }
    if (s->pending && !g_queue_is_empty(s->pending)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: C71SS%u: the C7x mock left with "
                      "%u messages for Linux not yet delivered: dropped\n",
                      TYPE_TI_J784S4_C7X, s->core,
                      g_queue_get_length(s->pending));
    }
    ti_c7x_mock_drop_pending(s);
    s->mock_ready = false;
    if (mock_eps && s->running) {
        s->silent = true;
        s->announced = ti_c7x_fw_neps(s);
    } else if (!s->neps) {
        s->announced = 0;       /* nothing announced yet: the stand-in boots */
    }                           /* else the stand-in's own endpoints again */
    if (s->ctrl_wait) {
        uint32_t w = s->ctrl_wait, r = ti_c7x_ctrl_reply(s, w);

        s->ctrl_wait = 0;
        if (r) {
            ti_j784s4_c7x_post(s, r);
        }
        if (r && w == TI_C7X_RP_MBOX_SHUTDOWN) {
            s->shutdowns++;
            ti_c7x_standin_shutdown(s);
        }
    }
}

static void ti_c7x_mock_set_mask(TIC7xHub *h, uint32_t mask)
{
    uint32_t old = h->mask;

    h->mask = mask;
    for (int k = 0; k < 4; k++) {
        if (!h->core[k]) {
            continue;
        }
        if (mask & ~old & (1u << k)) {
            ti_c7x_update_mbox(h->core[k]);
            ti_c7x_mock_claimed(h->core[k]);
        } else if (old & ~mask & (1u << k)) {
            ti_c7x_mock_released(h->core[k]);
            ti_c7x_update_mbox(h->core[k]);
        }
    }
}

static void ti_c7x_mock_handle(TIC7xHub *h, uint16_t type, int core,
                               uint8_t *p, uint32_t n)
{
    TIJ784S4C7xState *s = core < 4 ? h->core[core] : NULL;

    trace_ti_j784s4_c7x_mock(core, "from client", type, n);
    if (type == C7XM_HELLO) {
        uint16_t v = n >= 8 ? lduw_le_p(p) : 0;

        if (v < C7XM_MIN_VERSION || v > C7XM_VERSION) {
            ti_c7x_mock_error(core, 1, "HELLO: version 1 or 2 expected");
            return;
        }
        h->version = v;
        h->caps = v >= 2 ? lduw_le_p(p + 2) & C7XM_CAPS : 0;
        ti_c7x_mock_set_mask(h, ldl_le_p(p + 4) & 0xf);
        return;
    }
    if (!s || !(h->mask & (1u << core))) {
        ti_c7x_mock_error(core, 2, "frame for a core not claimed in HELLO");
        return;
    }
    if (s->crashed && (type == C7XM_NS || type == C7XM_FROM_C7X ||
                       type == C7XM_MBOX_TO_A72)) {
        ti_c7x_mock_error(core, 8, "the core's firmware is crashed "
                          "(\"crashed\"): frame dropped");
        return;
    }
    switch (type) {
    case C7XM_NS: {                     /* addr, flags, name[32] */
        uint8_t m[RPMSG_NS_LEN] = { 0 };

        if (n < 8 + 1) {
            break;
        }
        memcpy(m, p + 8, MIN(n - 8, 31));
        memcpy(m + 32, p, 8);
        ti_c7x_mock_queue(s, RPMSG_NS_ADDR, RPMSG_NS_ADDR, m, sizeof(m));
        return;
    }
    case C7XM_FROM_C7X:                 /* src, dst, payload */
        if (n < 8) {
            break;
        }
        ti_c7x_mock_queue(s, ldl_le_p(p), ldl_le_p(p + 4), p + 8, n - 8);
        return;
    case C7XM_MEM_READ: {               /* tag, addr, len */
        uint8_t r[8];
        g_autofree uint8_t *d = NULL;
        uint32_t len, st;

        if (n < 16) {
            break;
        }
        len = ldl_le_p(p + 12);
        d = g_malloc0(MIN(len, C7XM_MAX_MEM) + 1);
        st = ti_c7x_mock_mem(ldq_le_p(p + 4), len, d, false);
        memcpy(r, p, 4);
        stl_le_p(r + 4, st);
        ti_c7x_mock_frame(core, C7XM_MEM_DATA, r, 8, d, st ? 0 : len);
        return;
    }
    case C7XM_MEM_WRITE: {              /* tag, addr, data */
        uint8_t r[8];

        if (n < 12) {
            break;
        }
        memcpy(r, p, 4);
        stl_le_p(r + 4, ti_c7x_mock_mem(ldq_le_p(p + 4), n - 12, p + 12,
                                        true));
        ti_c7x_mock_frame(core, C7XM_MEM_DATA, r, 8, NULL, 0);
        return;
    }
    case C7XM_MBOX_TO_A72: {            /* word */
        uint32_t w;

        if (n < 4) {
            break;
        }
        w = ldl_le_p(p);
        if ((s->ctrl_wait == TI_C7X_RP_MBOX_SHUTDOWN &&
             w == TI_C7X_RP_MBOX_SHUTDOWN_ACK) ||
            (s->ctrl_wait == TI_C7X_RP_MBOX_ECHO_REQUEST &&
             w == TI_C7X_RP_MBOX_ECHO_REPLY) ||
            ((s->ctrl_wait == TI_C7X_RP_MBOX_SUSPEND_AUTO ||
              s->ctrl_wait == TI_C7X_RP_MBOX_SUSPEND_SYSTEM) &&
             w >= TI_C7X_RP_MBOX_SUSPEND_AUTO &&
             w <= TI_C7X_RP_MBOX_SUSPEND_CANCEL)) {
            s->ctrl_wait = 0;
        }
        ti_j784s4_c7x_post(s, w);
        return;
    }
    default:
        ti_c7x_mock_error(core, 5, "unknown frame type");
        return;
    }
    ti_c7x_mock_error(core, 6, "frame too short");
}

static int ti_c7x_mock_can_read(void *opaque)
{
    TIC7xHub *h = opaque;

    return sizeof(h->buf) - h->have;
}

static void ti_c7x_mock_read(void *opaque, const uint8_t *buf, int size)
{
    TIC7xHub *h = opaque;

    memcpy(h->buf + h->have, buf, size);
    h->have += size;
    while (h->have >= 4) {
        uint32_t len = ldl_le_p(h->buf);

        if (len < 4 || len > sizeof(h->buf) - 4) {
            ti_c7x_mock_error(0, 7, "bad frame length: link reset");
            h->have = 0;
            return;
        }
        if (h->have < 4 + len) {
            return;
        }
        ti_c7x_mock_handle(h, lduw_le_p(h->buf + 4), h->buf[6],
                           h->buf + C7XM_HDR, len - 4);
        memmove(h->buf, h->buf + 4 + len, h->have - 4 - len);
        h->have -= 4 + len;
    }
}

static void ti_c7x_mock_event(void *opaque, QEMUChrEvent ev)
{
    TIC7xHub *h = opaque;
    uint8_t p[8] = { 0 };

    if (ev == CHR_EVENT_OPENED) {
        h->connected = true;
        h->have = 0;
        h->txq_head = h->txq_len = 0;
        h->dropped = 0;
        h->dropped_total = 0;
        h->version = C7XM_MIN_VERSION;
        h->caps = 0;
        ti_c7x_mock_set_mask(h, 0);
        stw_le_p(p, C7XM_VERSION);
        stw_le_p(p + 2, 4);
        stw_le_p(p + 4, C7XM_MIN_VERSION);
        stw_le_p(p + 6, C7XM_CAPS);
        ti_c7x_mock_frame(0xff, C7XM_HELLO, p, sizeof(p), NULL, 0);
    } else if (ev == CHR_EVENT_CLOSED) {
        h->connected = false;
        if (h->watch) {
            g_source_remove(h->watch);
            h->watch = 0;
        }
        h->txq_head = h->txq_len = 0;
        h->have = 0;
        ti_c7x_mock_set_mask(h, 0);     /* the stand-in answers again */
        h->caps = 0;
    }
}

static bool ti_c7x_mock_attach(TIJ784S4C7xState *s, Error **errp)
{
    TIC7xHub *h = ti_c7x_hub;

    if (!h) {
        Chardev *chr = qemu_chr_find(s->mock);

        if (!chr) {
            error_setg(errp, "%s: no chardev '%s' for \"mock\"",
                       TYPE_TI_J784S4_C7X, s->mock);
            return false;
        }
        h = g_new0(TIC7xHub, 1);
        if (!qemu_chr_fe_init(&h->be, chr, errp)) {
            g_free(h);
            return false;
        }
        h->id = g_strdup(s->mock);
        /*
         * Why: the program on the chardev's other end plays the C7x and
         * holds the C7x side's state (its endpoints, what it was asked
         * and has not answered, the TIOVX objects it works on); QEMU
         * cannot save or restore it, and a destination QEMU would have
         * no client. Detach the mock (or run without "mock") to migrate.
         */
        error_setg(&h->blocker, "%s: a C7x mock is attached over chardev "
                   "'%s'; the program on its other end holds the C7x "
                   "side's state, which QEMU cannot save; with "
                   "-global ti-j784s4-c7x.mock-migrate=on QEMU's side "
                   "migrates and the client reconnects at the destination",
                   TYPE_TI_J784S4_C7X, s->mock);
        if (s->mock_migrate) {
            error_free(h->blocker);
            h->blocker = NULL;
        } else if (migrate_add_blocker(&h->blocker, errp) < 0) {
            qemu_chr_fe_deinit(&h->be, false);
            g_free(h->id);
            g_free(h);
            return false;
        }
        h->txq = g_malloc(C7XM_TXQ_SIZE);
        h->version = C7XM_MIN_VERSION;
        ti_c7x_hub = h;
        qemu_chr_fe_set_handlers(&h->be, ti_c7x_mock_can_read,
                                 ti_c7x_mock_read, ti_c7x_mock_event, NULL,
                                 h, NULL, true);
    } else if (strcmp(h->id, s->mock)) {
        error_setg(errp, "%s: all four cores share one mock chardev ('%s', "
                   "not '%s')", TYPE_TI_J784S4_C7X, h->id, s->mock);
        return false;
    }
    h->core[s->core] = s;
    return true;
}

/*
 * TI IPC on a running C7x reads the queue the A72 writes and enables its
 * own mailbox user's new-message interrupt for it (TI PDK
 * src_ipc_mailbox.c Mailbox_enableNewMsgInt(); users of soc_V4_ipc_soc.c:
 * c7x_1 and c7x_3 user 1, c7x_2 and c7x_4 user 2): done here while the
 * core is on. An off core reads nothing: the words stay in the queue.
 * Nor does a firmware without IPC ("fw" none, unless a mock client plays
 * the core), one that stopped after acknowledging SHUTDOWN (TI's
 * ipc_echo_test disables its NEWMSG interrupts, ipc_testsetup.c l.318-
 * 321, and idles) or a crashed one (its enable stays as it was).
 * HW-VERIFY(c7x): a firmware without TI IPC ("fw" none) neither enables its mailbox user's NEWMSG interrupt nor reads its queue, so the A72's words stay (MSGSTATUS counts them, the queue fills at 4); TI: silent (what a firmware without IPC does with the mailbox is its own); check: load a C7x image without IPC (e.g. a PDK example without ipc in its makefile) on c71_0 with TI's Linux, write a word to mailbox0_cluster4 queue 1 (0x31F84044) from the A72 and read MSGSTATUS_1 (0x31F840C4): 1 and rising means the model is right
 */
static void ti_c7x_update_mbox(TIJ784S4C7xState *s)
{
    bool fw = s->running && !s->halted &&
              (s->fw_mode != C7X_FW_NONE || ti_c7x_mocked(s));

    if (s->mbox) {
        if (!s->crashed) {
            ti_mailbox_user_irq_enable(s->mbox, 1 + s->core % 2,
                                       1u << (2 * s->to_c7x), fw);
        }
        ti_mailbox_set_msg_hold(s->mbox, s->to_c7x, !fw || s->crashed);
    }
}

/* TISCI SET_DEVICE of the core's device (ti-dmsc-proc.c hook). */
void ti_j784s4_c7x_dev_state(void *opaque, bool on, uint64_t bootvector)
{
    TIJ784S4C7xState *s = opaque;

    if (on) {
        s->bootvector = bootvector;
    }
    if (on != s->running) {
        ti_c7x_ep_clear(s);             /* a start or stop: a new boot */
        s->mock_ready = false;
        s->ctrl_wait = 0;
        s->halted = false;
        s->crashed = false;             /* a new boot clears a crash */
    }
    s->running = on;
    ti_c7x_mock_state(s, on ? C7XM_EV_STARTED : C7XM_EV_STOPPED, NULL,
                      bootvector);
    ti_c7x_update_mbox(s);
}

/*
 * TISCI GET_STATUS status_flags_1 (ti-dmsc-proc.c hook): WFI (bit 1),
 * except while the running core's firmware is crashed.
 * HW-VERIFY(c7x): a C7x whose firmware crashed (an exception, a dead loop) does not report WFI in TISCI GET_STATUS status_flags_1; TI: silent (TISCI PROC_BOOT names the WFI flag only; TI Linux k3_rproc_stop() polls it for 2 ms); check: on an EVM load a C7x image that spins in a loop with interrupts off on c71_0, then TISCI GET_STATUS (0xc400) of processor 0x30 from the A72: status_flags_1 bit 1 clear means the model is right
 */
uint32_t ti_j784s4_c7x_status(void *opaque)
{
    TIJ784S4C7xState *s = opaque;

    return s->running && s->crashed ? 0 : 0x2;
}

static bool ti_c7x_is_ctrl(uint32_t w)
{
    return w == TI_C7X_RP_MBOX_SHUTDOWN || w == TI_C7X_RP_MBOX_ECHO_REQUEST ||
           w == TI_C7X_RP_MBOX_SUSPEND_AUTO ||
           w == TI_C7X_RP_MBOX_SUSPEND_SYSTEM;
}

/*
 * The answer of the firmware the stand-in plays to a control word, 0 for
 * none (TI PDK 11.02.02.17 src/ipc_mailbox.c l.453-530: SHUTDOWN and
 * SUSPEND_SYSTEM go to the application's rpMboxMsgFxn if it set one,
 * every other word to Virtio_isr(), a vring poll, ipc_virtio.c l.715):
 *  - ipc_echo_test (IpcRpMboxCallback(), ipc_testsetup.c l.532-575):
 *    SHUTDOWN -> SHUTDOWN_ACK, then it stops; SUSPEND_SYSTEM ->
 *    SUSPEND_ACK, and it goes on running; SUSPEND_AUTO a vring poll;
 *  - vision_apps (app_ipc_rtos.c l.934 Ipc_init(NULL): no rpMboxMsgFxn on
 *    J784S4): nothing to either;
 *  - ECHO_REQUEST: a vring poll in both; "echo-reply" on: ECHO_REPLY.
 * "shutdown" ack/none and "suspend" ack/cancel/none choose for every
 * firmware; "suspend" ack and cancel answer SUSPEND_AUTO too.
 * HW-VERIFY(c7x): TI's ipc_echo_test C7x firmware answers RP_MBOX_SHUTDOWN with one RP_MBOX_SHUTDOWN_ACK, then reads no further mailbox word until its next boot, and answers RP_MBOX_SUSPEND_SYSTEM with RP_MBOX_SUSPEND_ACK and goes on serving rpmsg; TI's vision_apps C7x firmware answers neither (no rpMboxMsgFxn); neither answers ECHO_REQUEST; TI: silent in the TRM and TISCI documents (firmware behaviour); read from TI PDK 11.02.02.17 ipc_mailbox.c l.453-530, ipc_testsetup.c l.300-345 and 532-575 (two RecvTasks may reach the ACK at l.337; the first disables interrupts and idles), RTOS SDK 11.02 app_ipc_rtos.c l.934; check: on an EVM with ipc_echo_test on c71_0: echo stop > /sys/class/remoteproc/remoteprocN/state, dmesg shows no "timedout waiting for rproc completion event"; with vision_apps' C7x image the same stop shows that timeout after 3 s; with devmem2 write 0xFFFFFF03 to the A72's tx queue of the core and read the rx queue's MSGSTATUS: 0 (no ECHO_REPLY) means the model is right
 */
static uint32_t ti_c7x_ctrl_reply(TIJ784S4C7xState *s, uint32_t w)
{
    bool vision = s->fw == C7X_FWI_VISION;

    switch (w) {
    case TI_C7X_RP_MBOX_SHUTDOWN:
        return s->shutdown_mode == C7X_CTL_ACK ||
               (s->shutdown_mode == C7X_CTL_AUTO && !vision) ?
               TI_C7X_RP_MBOX_SHUTDOWN_ACK : 0;
    case TI_C7X_RP_MBOX_ECHO_REQUEST:
        return s->echo_reply ? TI_C7X_RP_MBOX_ECHO_REPLY : 0;
    case TI_C7X_RP_MBOX_SUSPEND_AUTO:
    case TI_C7X_RP_MBOX_SUSPEND_SYSTEM:
        switch (s->suspend_mode) {
        case C7X_CTL_ACK:
            return TI_C7X_RP_MBOX_SUSPEND_ACK;
        case C7X_CTL_CANCEL:
            return TI_C7X_RP_MBOX_SUSPEND_CANCEL;
        case C7X_CTL_AUTO:
            return w == TI_C7X_RP_MBOX_SUSPEND_SYSTEM && !vision ?
                   TI_C7X_RP_MBOX_SUSPEND_ACK : 0;
        }
        return 0;
    }
    return 0;
}

/*
 * The stand-in's firmware acknowledged SHUTDOWN: it stops (ipc_echo_test:
 * mailbox NEWMSG interrupts off, C7x "idle"); the next start boots anew.
 */
static void ti_c7x_standin_shutdown(TIJ784S4C7xState *s)
{
    s->announced = 0;
    s->rx_used = 0;
    s->rsc = 0;
    s->rsc_end = 0;
    ti_c7x_ep_clear(s);
    s->halted = true;
    ti_c7x_update_mbox(s);
}

static void ti_j784s4_c7x_msg(void *opaque, int fifo, uint32_t val)
{
    TIJ784S4C7xState *s = opaque;
    bool mocked = ti_c7x_mocked(s), poll = false;
    uint32_t reply = 0;
    const char *what;

    if (ti_c7x_mock_cap(s, C7XM_CAP_KICKS) && val < TI_C7X_RP_MBOX_READY) {
        uint8_t w[8] = { 0 };

        stl_le_p(w, val);
        ti_c7x_mock_frame(s->core, C7XM_MBOX_TO_C7X, w, sizeof(w), NULL, 0);
    }
    if (ti_c7x_is_ctrl(val)) {
        what = val == TI_C7X_RP_MBOX_SHUTDOWN ? "SHUTDOWN" :
               val == TI_C7X_RP_MBOX_ECHO_REQUEST ? "ECHO_REQUEST" :
               "SUSPEND";
        if (val == TI_C7X_RP_MBOX_SHUTDOWN && mocked) {
            ti_c7x_mock_state(s, C7XM_EV_SHUTDOWN, NULL, s->bootvector);
            ti_c7x_mock_drop_pending(s);
            s->mock_ready = false;
            s->announced = 0;   /* the firmware stops; a start boots anew */
            s->rx_used = 0;
            s->rsc = 0;
            s->rsc_end = 0;
            ti_c7x_ep_clear(s);
        }
        if (mocked && ti_c7x_mock_cap(s, C7XM_CAP_CTRL)) {
            s->ctrl_wait = val;     /* the client answers (MBOX_TO_A72) */
            what = "control word, for the mock to answer";
        } else {
            reply = ti_c7x_ctrl_reply(s, val);
            if (val == TI_C7X_RP_MBOX_SHUTDOWN && reply) {
                s->shutdowns++;
            }
            /* unanswered, ECHO_REQUEST and SUSPEND_AUTO: Virtio_isr() */
            poll = !reply && val != TI_C7X_RP_MBOX_SHUTDOWN &&
                   val != TI_C7X_RP_MBOX_SUSPEND_SYSTEM;
        }
    } else {
        if (val < TI_C7X_RP_MBOX_READY) {
            s->kicks++;
        }
        what = val < TI_C7X_RP_MBOX_READY ? "vring kick"
                                           : "other word, a vring poll";
        poll = true;
    }
    if (poll && mocked) {
        ti_c7x_mock_kick(s);
    } else if (poll && s->rpmsg) {
        if (s->silent) {
            what = "vring poll, the mock left: dropped";
        }
        ti_c7x_rpmsg_kick(s);
    } else if (poll && !s->kick_logged) {
        s->kick_logged = true;
        qemu_log_mask(LOG_UNIMP, "%s: C71SS%u: mailbox word 0x%x (vring "
                      "poll): rpmsg off, no C7x code runs (logged once)\n",
                      TYPE_TI_J784S4_C7X, s->core, val);
    }
    trace_ti_j784s4_c7x_msg(s->core, fifo, val, what, reply);
    if (val >= TI_C7X_RP_MBOX_READY && mocked) {
        uint8_t w[8];

        stl_le_p(w, val);
        stl_le_p(w + 4, reply);
        ti_c7x_mock_frame(s->core, C7XM_MBOX_TO_C7X, w, sizeof(w), NULL, 0);
    }
    if (reply) {
        ti_j784s4_c7x_post(s, reply);
    }
    if (reply == TI_C7X_RP_MBOX_SHUTDOWN_ACK && !mocked) {
        ti_c7x_standin_shutdown(s);
    }
}

/*
 * "crashed" (run time: qom-set /machine/soc/c7x[k] crashed on): the
 * core's firmware is dead. It reads no mailbox word (they stay in the
 * queue, which fills at 4), answers nothing, the stand-in and a mock
 * client get nothing (a client's frames for the core are refused, ERROR
 * 8), GET_STATUS no longer reports WFI, so TI's Linux stop times out
 * (no SHUTDOWN_ACK: -EBUSY). A mock client is told (STATE CRASHED,
 * version 2). With "crash-word" RP_MBOX_CRASH is posted once to the A72
 * (TI's firmware never sends it: PDK ipc_rsctypes.h only defines it;
 * TI Linux k3_rproc_mbox_callback() logs "K3 rproc %s crashed", and has
 * no recovery for a C7x: recovery_disabled). The next start or stop
 * (SET_DEVICE) clears it; qom-set off lets the firmware go on.
 */
static bool ti_c7x_get_crashed(Object *obj, Error **errp)
{
    return TI_J784S4_C7X(obj)->crashed;
}

static void ti_c7x_set_crashed(Object *obj, bool v, Error **errp)
{
    TIJ784S4C7xState *s = TI_J784S4_C7X(obj);

    if (v == s->crashed) {
        return;
    }
    if (v && !s->running) {
        error_setg(errp, "%s: C71SS%u is off: no firmware runs to crash",
                   TYPE_TI_J784S4_C7X, s->core);
        return;
    }
    s->crashed = v;
    trace_ti_j784s4_c7x_msg(s->core, s->to_c7x, 0, v ? "crashed" :
                            "crash cleared", v && s->crash_word ?
                            TI_C7X_RP_MBOX_CRASH : 0);
    if (v) {
        s->ctrl_wait = 0;
        ti_c7x_mock_drop_pending(s);
        ti_c7x_mock_state(s, C7XM_EV_CRASHED, NULL, s->bootvector);
        if (s->crash_word) {
            ti_j784s4_c7x_post(s, TI_C7X_RP_MBOX_CRASH);
        }
    }
    ti_c7x_update_mbox(s);
}

void ti_j784s4_c7x_connect(TIJ784S4C7xState *s, TIMailboxState *mbox,
                           int to_c7x, int to_a72)
{
    s->mbox = mbox;
    s->to_c7x = to_c7x;
    s->to_a72 = to_a72;
    ti_mailbox_set_msg_hook(mbox, to_c7x, ti_j784s4_c7x_msg, s);
}

/* Values of "fw", "shutdown", "suspend" (NULL: not allowed there). */
static const char *const ti_c7x_fw_names[] = {
    [C7X_FW_AUTO] = "auto", [C7X_FW_ECHO] = "echo-test",
    [C7X_FW_VISION] = "vision-apps", [C7X_FW_NONE] = "none",
};
static const char *const ti_c7x_sd_names[] = {
    [C7X_CTL_AUTO] = "auto", [C7X_CTL_ACK] = "ack", [C7X_CTL_CANCEL] = NULL,
    [C7X_CTL_NONE] = "none",
};
static const char *const ti_c7x_sus_names[] = {
    [C7X_CTL_AUTO] = "auto", [C7X_CTL_ACK] = "ack",
    [C7X_CTL_CANCEL] = "cancel", [C7X_CTL_NONE] = "none",
};

static bool ti_c7x_parse_mode(const char *v, const char *prop,
                              const char *const names[4], uint8_t *out,
                              Error **errp)
{
    for (int i = 0; i < 4; i++) {
        if (names[i] && !g_strcmp0(v ? v : "auto", names[i])) {
            *out = i;
            return true;
        }
    }
    error_setg(errp, "%s: \"%s\" is '%s': %s|%s%s%s|%s expected",
               TYPE_TI_J784S4_C7X, prop, v, names[0], names[1],
               names[2] ? "|" : "", names[2] ? names[2] : "", names[3]);
    return false;
}

/*
 * The destination of a migration with "mock-migrate": a core the
 * source's client had claimed goes the released path once the VM runs
 * (the mailbox and RAM are loaded by then), unless a client claims it
 * first (ti_c7x_mock_claimed() runs it before).
 */
static void ti_c7x_vm_state(void *opaque, bool running, RunState state)
{
    TIJ784S4C7xState *s = opaque;

    if (running && s->mock_rel_pending) {
        s->mock_rel_pending = false;
        if (!ti_c7x_mocked(s)) {
            ti_c7x_mock_released(s);
            ti_c7x_update_mbox(s);
        }
    }
}

/*
 * The C71SS DRU (DRU4-7, TRM 10.4; workbook sheets 064-067, the C71SS
 * sheets 32-40): the ti-k3-dru model of DRU0 too, 32 channels, over the
 * MMRs at +0x200000 except its MMU/uTLB window (+0xA000 to +0x3FFFF),
 * which stays in the register file here (resets, TLB_INV/TLB_INVC).
 */
static bool ti_c7x_dru_realize(TIJ784S4C7xState *s, Error **errp)
{
    SysBusDevice *sbd = SYS_BUS_DEVICE(&s->dru);
    g_autofree char *name = g_strdup_printf("dru%u", 4 + s->core);
    MemoryRegion *mr;

    qdev_prop_set_uint32(DEVICE(&s->dru), "num-chans", TI_C7X_DRU_NCH);
    qdev_prop_set_string(DEVICE(&s->dru), "name", name);
    if (!sysbus_realize(sbd, errp)) {
        return false;
    }
    mr = sysbus_mmio_get_region(sbd, 0);
    memory_region_init_alias(&s->dru_regs, OBJECT(s), "c71ss-dru-regs", mr,
                             0, TI_C7X_DRU_MMU_OFF);
    memory_region_add_subregion_overlap(&s->mmr, TI_C7X_DRU_OFF,
                                        &s->dru_regs, 1);
    memory_region_init_alias(&s->dru_chan, OBJECT(s), "c71ss-dru-chan", mr,
                             TI_C7X_DRU_CHAN_OFF,
                             TI_K3_DRU_MMIO_SIZE - TI_C7X_DRU_CHAN_OFF);
    memory_region_add_subregion_overlap(&s->mmr,
                                        TI_C7X_DRU_OFF + TI_C7X_DRU_CHAN_OFF,
                                        &s->dru_chan, 1);
    return true;
}

void ti_j784s4_c7x_set_dru_event(TIJ784S4C7xState *s,
                                 void (*fn)(void *opaque, uint32_t gevt),
                                 void *opaque)
{
    ti_k3_dru_set_event_route(&s->dru, fn, opaque);
}

/*
 * An event from the CLEC (TRM SPRUJ52E 9.1: the C71x DSPs take their
 * events from the CLEC; 9.2.2.2.1: the event is queued to each C7x port
 * set in its bitmap, with its C7X_EVTNUM). No C7x code runs to take it:
 * the core counts each event per number, as its interrupt controller's
 * input would see it (a rising edge is one event).
 */
static void ti_c7x_clec_evt(void *opaque, int n, int level)
{
    TIJ784S4C7xState *s = opaque;

    if (!level || n < 0 || n >= TI_J784S4_C7X_CLEC_EVTS) {
        return;
    }
    s->clec_events++;
    s->clec_last_evt = n;
    s->clec_evt_count[n]++;
}

static void ti_j784s4_c7x_init(Object *obj)
{
    TIJ784S4C7xState *s = TI_J784S4_C7X(obj);

    object_initialize_child(obj, "dru", &s->dru, TYPE_TI_K3_DRU);
    qdev_init_gpio_in_named(DEVICE(obj), ti_c7x_clec_evt,
                            TI_J784S4_C7X_CLEC_EVT,
                            TI_J784S4_C7X_CLEC_EVTS);
    object_property_add_uint32_ptr(obj, "clec-events", &s->clec_events,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "clec-last-event",
                                   &s->clec_last_evt, OBJ_PROP_FLAG_READ);
    for (int k = 0; k < TI_J784S4_C7X_CLEC_EVTS; k++) {
        g_autofree char *name = g_strdup_printf("clec-event-count[%d]", k);

        object_property_add_uint32_ptr(obj, name, &s->clec_evt_count[k],
                                       OBJ_PROP_FLAG_READ);
    }
}

static void ti_j784s4_c7x_realize(DeviceState *dev, Error **errp)
{
    TIJ784S4C7xState *s = TI_J784S4_C7X(dev);
    g_autofree char *l2 = g_strdup_printf("c71ss%u.l2sram", s->core);
    g_autofree char *l1d = g_strdup_printf("c71ss%u.l1dram", s->core);

    if (!memory_region_init_ram(&s->l2, OBJECT(dev), l2,
                                TI_J784S4_C7X_L2_SIZE, errp) ||
        !memory_region_init_ram(&s->l1d, OBJECT(dev), l1d,
                                TI_J784S4_C7X_L1D_SIZE, errp)) {
        return;
    }
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->l2);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->l1d);
    memory_region_init_io(&s->mmr, OBJECT(dev), &ti_c71ss_mmr_ops, s,
                          "c71ss-mmr", TI_J784S4_C71SS_MMR_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->mmr);
    if (!ti_c7x_dru_realize(s, errp)) {
        return;
    }
    if (!ti_c7x_parse_mode(s->fw_prop, "fw", ti_c7x_fw_names,
                           &s->fw_mode, errp) ||
        !ti_c7x_parse_mode(s->shutdown_prop, "shutdown", ti_c7x_sd_names,
                           &s->shutdown_mode, errp) ||
        !ti_c7x_parse_mode(s->suspend_prop, "suspend", ti_c7x_sus_names,
                           &s->suspend_mode, errp)) {
        return;
    }
    if (s->mock && !ti_c7x_mock_attach(s, errp)) {
        return;
    }
    s->vmse = qemu_add_vm_change_state_handler(ti_c7x_vm_state, s);
}

static void ti_j784s4_c7x_reset(DeviceState *dev)
{
    TIJ784S4C7xState *s = TI_J784S4_C7X(dev);

    s->kicks = 0;
    s->shutdowns = 0;
    s->kick_logged = false;
    s->rsc = 0;
    s->announced = 0;
    s->rx_used = 0;
    s->echoes = 0;
    s->rsc_logged = false;
    s->rsc_end = 0;
    s->fw = 0;
    s->unimp_logged = 0;
    s->mock_ready = false;
    ti_c7x_mock_drop_pending(s);
    ti_c7x_ep_clear(s);
    s->ctrl_wait = 0;
    s->bootvector = 0;
    s->fw = s->fw_mode == C7X_FW_VISION ? C7X_FWI_VISION : C7X_FWI_ECHO;
    s->halted = false;
    s->crashed = false;
    s->rs_linux_ept = 0;
    s->mock_claimed = false;
    s->mock_rel_pending = false;
    s->running = false;                 /* off at power-on */
    ti_c7x_update_mbox(s);
    for (int i = 0, n = 0; i < ARRAY_SIZE(ti_c71ss_regs); i++) {
        for (int j = 0; j < ti_c71ss_regs[i].cnt; j++) {
            s->regs[n++] = ti_c71ss_regs[i].reset;
        }
        s->row_logged[i] = false;
    }
    s->msmc_irq_logged = false;
    s->clec_events = 0;
    s->clec_last_evt = 0;
    memset(s->clec_evt_count, 0, sizeof(s->clec_evt_count));
}

static int ti_j784s4_c7x_post_load(void *opaque, int version_id)
{
    TIJ784S4C7xState *s = opaque;

    if (s->neps > TI_C7X_MAX_EPTS || s->fw >= ARRAY_SIZE(ti_c7x_fws)) {
        return -EINVAL;
    }
    /*
     * The queue hold follows the core; the enable is the mailbox's state.
     * A stream before version 5 has no core state: its queue is read, as
     * that QEMU did. A core the source's mock client claimed is the
     * stand-in's here once the VM runs (ti_c7x_vm_state()).
     */
    s->mock_rel_pending = version_id >= 6 && s->mock_claimed;
    s->mock_claimed = false;
    if (s->mbox) {
        ti_mailbox_set_msg_hold(s->mbox, s->to_c7x, version_id >= 5 &&
                                (!s->running || s->halted || s->crashed ||
                                 s->fw_mode == C7X_FW_NONE));
    }
    return 0;
}

static int ti_j784s4_c7x_pre_save(void *opaque)
{
    TIJ784S4C7xState *s = opaque;

    s->mock_claimed = ti_c7x_mocked(s);
    return 0;
}

/*
 * Version 7 carried the C71SS DRU engine of ti-j784s4-c7x.c: 32 TR
 * FIFOs of 4 x 64 bytes, 32 counts, 32 + 64 64-bit and 96 32-bit words.
 * Version 8 has the DRU as its ti-k3-dru child, with its own state; a
 * version 7 stream's DRU work is dropped.
 */
#define C7X_V7_DRU_BYTES    (32 * 4 * 64 + 32 + 32 * 8 + 64 * 8 + 96 * 4)

static bool ti_c7x_v7_dru(void *opaque, int version_id)
{
    return version_id == 7;
}

static const VMStateDescription vmstate_ti_j784s4_c7x = {
    .name = TYPE_TI_J784S4_C7X,
    .version_id = 9,
    .minimum_version_id = 1,
    .pre_save = ti_j784s4_c7x_pre_save,
    .post_load = ti_j784s4_c7x_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(kicks, TIJ784S4C7xState),
        VMSTATE_UINT32(shutdowns, TIJ784S4C7xState),
        VMSTATE_BOOL(kick_logged, TIJ784S4C7xState),
        VMSTATE_UINT64_ARRAY_V(regs, TIJ784S4C7xState,
                               TI_J784S4_C71SS_NSLOTS, 2),
        VMSTATE_UINT64_V(rsc, TIJ784S4C7xState, 3),
        VMSTATE_UINT8_V(announced, TIJ784S4C7xState, 3),
        VMSTATE_UINT16_V(rx_used, TIJ784S4C7xState, 3),
        VMSTATE_UINT32_V(echoes, TIJ784S4C7xState, 3),
        VMSTATE_UINT8_V(fw, TIJ784S4C7xState, 4),
        VMSTATE_UINT64_V(rsc_end, TIJ784S4C7xState, 4),
        VMSTATE_BOOL_V(running, TIJ784S4C7xState, 5),
        VMSTATE_UINT64_V(bootvector, TIJ784S4C7xState, 5),
        VMSTATE_UINT8_V(neps, TIJ784S4C7xState, 5),
        VMSTATE_UINT32_ARRAY_V(ep_addr, TIJ784S4C7xState, TI_C7X_MAX_EPTS, 5),
        VMSTATE_UINT8_ARRAY_V(ep_owner, TIJ784S4C7xState, TI_C7X_MAX_EPTS, 5),
        VMSTATE_UINT8_ARRAY_V(ep_name, TIJ784S4C7xState,
                              TI_C7X_MAX_EPTS * 32, 5),
        VMSTATE_BOOL_V(silent, TIJ784S4C7xState, 5),
        VMSTATE_UINT32_V(ctrl_wait, TIJ784S4C7xState, 6),
        VMSTATE_BOOL_V(halted, TIJ784S4C7xState, 6),
        VMSTATE_BOOL_V(crashed, TIJ784S4C7xState, 6),
        VMSTATE_BOOL_V(mock_claimed, TIJ784S4C7xState, 6),
        VMSTATE_UINT32_V(rs_linux_ept, TIJ784S4C7xState, 6),
        /* version 7's own DRU engine state: skipped (ti-k3-dru has it) */
        VMSTATE_UNUSED_BUFFER(ti_c7x_v7_dru, 0, C7X_V7_DRU_BYTES),
        VMSTATE_UINT32_V(clec_events, TIJ784S4C7xState, 9),
        VMSTATE_UINT32_V(clec_last_evt, TIJ784S4C7xState, 9),
        VMSTATE_UINT32_ARRAY_V(clec_evt_count, TIJ784S4C7xState,
                               TI_J784S4_C7X_CLEC_EVTS, 9),
        VMSTATE_END_OF_LIST()
    }
};

static const Property ti_j784s4_c7x_props[] = {
    DEFINE_PROP_UINT8("core", TIJ784S4C7xState, core, 0),
    DEFINE_PROP_BOOL("rpmsg", TIJ784S4C7xState, rpmsg, true),
    DEFINE_PROP_STRING("mock", TIJ784S4C7xState, mock),
    DEFINE_PROP_BOOL("mock-migrate", TIJ784S4C7xState, mock_migrate, false),
    DEFINE_PROP_STRING("fw", TIJ784S4C7xState, fw_prop),
    DEFINE_PROP_STRING("shutdown", TIJ784S4C7xState, shutdown_prop),
    DEFINE_PROP_STRING("suspend", TIJ784S4C7xState, suspend_prop),
    DEFINE_PROP_BOOL("echo-reply", TIJ784S4C7xState, echo_reply, false),
    DEFINE_PROP_BOOL("crash-word", TIJ784S4C7xState, crash_word, false),
    /* HW-VERIFY(c7x): TI vision_apps' C7x remote service tells Linux TX endpoint 112 in its HANDSHAKE_RESPONSE (RPMessage_create with RPMESSAGE_ANY takes the first free endpoint above 100, PDK ipc_api.c l.1164-1176, ipc_priv.h RPMessage_MAX_RESERVED_ENDPOINT 100; appIpcInit() creates one RPMESSAGE_ANY endpoint per enabled CPU before it, app_ipc_rtos.c l.1064-1076, taken as the 11 of TI's J784S4 Linux build: MPU1, MCU2_0/2_1/3_0/3_1/4_0/4_1, C7x_1-4); TI: silent (which ENABLE_IPC_* the SDK's C7x image is built with is not in the sources held); check: on an EVM with TI's SDK 11.02 vision_apps firmware, run TI's app_remote_service_test or add a print of the HANDSHAKE_RESPONSE status in TI's Linux app_remote_service_linux.c and compare with 112 */
    DEFINE_PROP_UINT32("remote-service-tx-ept", TIJ784S4C7xState, rs_tx_ept,
                       112),
    DEFINE_PROP_BOOL("remote-service-test", TIJ784S4C7xState, rs_test, false),
};

static void ti_j784s4_c7x_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    int n = 0;

    for (int i = 0; i < ARRAY_SIZE(ti_c71ss_regs); i++) {
        n += ti_c71ss_regs[i].cnt;
    }
    g_assert(n == TI_J784S4_C71SS_NSLOTS);
    dc->realize = ti_j784s4_c7x_realize;
    device_class_set_legacy_reset(dc, ti_j784s4_c7x_reset);
    dc->vmsd = &vmstate_ti_j784s4_c7x;
    device_class_set_props(dc, ti_j784s4_c7x_props);
    object_class_property_add_bool(klass, "crashed", ti_c7x_get_crashed,
                                   ti_c7x_set_crashed);
    object_class_property_set_description(klass, "crashed",
        "the core's firmware is dead (run time): no mailbox word read, "
        "nothing answered, GET_STATUS without WFI; cleared by SET_DEVICE");
    dc->user_creatable = false;
}

static const TypeInfo ti_j784s4_c7x_info = {
    .name = TYPE_TI_J784S4_C7X,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4C7xState),
    .instance_init = ti_j784s4_c7x_init,
    .class_init = ti_j784s4_c7x_class_init,
};

static void ti_j784s4_c7x_register(void)
{
    type_register_static(&ti_j784s4_c7x_info);
}

type_init(ti_j784s4_c7x_register)
