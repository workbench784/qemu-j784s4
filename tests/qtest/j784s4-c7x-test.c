/*
 * QTest: J784S4 C71SS0-3 as the A72s see them (no C7x code runs)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * - L2 (512 KB at window + 0x800000) and L1D (48 KB at + 0xe00000) are
 *   RAM in each core's 16 MB window 0x64000000 + 16 MB k (SPRUJ52E
 *   6.4.2.3.2-3, Table 2-1; TI DT reg); past L1D the bus window reads 0;
 * - the mailbox stand-in on TI's DT queues answers RP_MBOX_SHUTDOWN with
 *   SHUTDOWN_ACK and ECHO_REQUEST with ECHO_REPLY; a vring kick with no
 *   resource table in memory gets nothing (TI Linux 11.02.18
 *   omap_remoteproc.h, ti_k3_common.c);
 * - TISCI PROC_REQUEST and SET_CONFIG of 0x30-0x33 are ACKed and
 *   GET_STATUS reports WFI (0x2);
 * - psc-power: the core is powered exactly while its PSC0 LPSC (74, 76,
 *   89, 91) is in Enable, whoever moved it: PSC0 registers alone, TISCI
 *   SET_DEVICE of the C71SS or its MMA, SET_DEVICE_RESETS module reset
 *   (SyncReset holds it, the local reset does not) (SPRUJ52E 6.4.2.8,
 *   5.2.2 Table 5-11, 5.3.2);
 * - proc-state: owner, boot vector and config flags stored and read back
 *   by GET_STATUS, access by owner (TISCI PROC_BOOT.html), reset to 0;
 * - mmr: the C71SS MMR stub (hw/misc/ti-j784s4-c7x-regs.c.inc, from the
 *   workbook sheets 30-40), a sample per group and instance: reset
 *   values, R/W bits stored, R bits kept, W bits read 0, the MSMC
 *   interrupt set/clear views (SPRUJ52E 8.1.2.8), DRU channel teardown
 *   (10.4.3.1.5), TLB_INV -> TLB_INVC COMP, a hole reads 0;
 * - cmmu: the DRU CMMU's translation debug (TDAR*, VTDAR -> TDRR) with
 *   translation off, and its TLB debug view, empty (sheets 37, 29);
 * - msmc1: MSMC1_CFGS0 every R/W field of COHCTRL, SBNDCOH0-12, SBNDDRU,
 *   SBNDRESP stored, PID and CACHE_STAT read-only 0 (workbook sheet 30);
 * - c71ss-regs: every other C71SS register with no function of its own
 *   in the model (MSMC1 cache, scrub, tag view, way select and null slave
 *   registers; DRU PRI_MASK0, SET, QUEUE; CMMU and uTLB configuration),
 *   on each instance, every array entry: workbook reset, R/W bits
 *   stored, R bits kept, W bits read 0, a system reset restores them
 *   (sheets 29-31, 37-40);
 * - dru: the C71SS DRU (DRU4-7: hw/dma/ti-k3-dru.c, DRU0's model too, TRM
 *   10.4.3): RO ID registers, configuration write-protected while the
 *   channel is enabled, non-atomic direct submission of type 8/9/10/11
 *   TRs copying memory, type 5 (cache warm), the output event EVT_NUM
 *   into the main INTA, TRIGGER0 gating by SWTRIG with STATUS_DET /
 *   STATUS_CNT and the CURR/NEXT TR views, the 4-TR FIFO, refused TRs
 *   (type, not enabled, full, atomic writes), error status with CAUSE
 *   and PAUSE_ON_ERR, teardown flush, reset;
 * - rpmsg: the stand-in for TI's ipc_echo_test firmware on Linux's vrings:
 *   waits for DRIVER_OK, announces "ti.ipc4.ping-pong" (13) and
 *   "rpmsg_chrdev" (14) to the name service (53), echoes messages to 13
 *   and 14 back to the sender, waits for an rx buffer when none is free,
 *   drops messages to other addresses, honours VRING_AVAIL_F_NO_INTERRUPT,
 *   kicks with the vring's notify id, announces again after a stop and a
 *   start; off with rpmsg=off;
 * - rpmsg-vision: an image with TI vision_apps' string gets "rpmsg_chrdev"
 *   at 13 and 21, messages to them taken and not answered;
 * - mock: the C7x mock link over a socket chardev: HELLO, STARTED on
 *   SET_DEVICE, an NS queued until the vrings exist, VDEV_READY, TO_C7X,
 *   FROM_C7X, MEM_WRITE/MEM_READ (RAM only), MBOX_TO_A72, ERROR for a core
 *   not claimed, SHUTDOWN;
 * - mock-v2: protocol version 2 (see the case);
 * - ctrl-words: the control words as TI's PDK firmware answers them, by
 *   "fw", "shutdown", "suspend", "echo-reply" (ipc_mailbox.c,
 *   ipc_testsetup.c); fw-none: a firmware without IPC reads nothing;
 * - ping-pong: "ping %d" -> "pong %d" + NUL, others echoed, 300 bytes;
 * - remote-service: vision_apps' endpoint 21 (app_remote_service.c):
 *   handshake, confirm, acks, NO_WAIT_ACK, no handler (-1), rtos_test,
 *   TI's test service, the TX endpoint;
 * - crashed: "crashed" and "crash-word", cleared by SET_DEVICE;
 *   mock-crash: STATE CRASHED and ERROR 8 for the client;
 * - mock-migrate: the blocker's text; migration with the client's core
 *   released on the destination, a client attaching there.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/cutils.h"
#include <sys/socket.h>
#include <sys/un.h>
#include "libqtest.h"
#include "qobject/qdict.h"
#include "j784s4-tisci.h"

#define MBOX0(k)        (0x31f80000ULL + (k) * 0x1000)
#define MSG(m)          (0x40 + 4 * (m))
#define MSGSTATUS(m)    (0xc0 + 4 * (m))
#define WIN(k)          (0x64000000ULL + (k) * 0x1000000ULL)
#define TISCI_ACK       (1U << 1)

#define MMR(k)          (0x68800000ULL + (k) * 0x1000000ULL)

/*
 * TISCI SET_DEVICE of C71SSk's device (TI DT ti,sci-dev-id 30, 33, 37,
 * 40): ON (2) is what TI's Linux does at start, AUTO_OFF (0) at stop. An
 * off core reads nothing of its mailbox queue.
 */
static void c7x_set_device(QTestState *qts, int k, bool on)
{
    static const uint32_t dev[4] = { 30, 33, 37, 40 };
    uint8_t req[TISCI_MSG_BYTES], resp[TISCI_MSG_BYTES];

    memset(req, 0, sizeof(req));
    stw_le_p(req, 0x0200);
    stl_le_p(&req[8], dev[k]);
    req[16] = on ? 2 : 0;
    g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
}

static void test_mmr(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int k = 0; k < 4; k++) {
        uint64_t b = MMR(k), dru = b + 0x200000;

        /* MSMC1_CFGS0: reset values (sheet 30) */
        g_assert_cmphex(qtest_readq(qts, b + 0x0), ==, 0);
        g_assert_cmphex(qtest_readq(qts, b + 0x3080), ==, 0x80000000);
        g_assert_cmphex(qtest_readq(qts, b + 0x6000), ==,
                        0x3f003f003f0040ULL);
        g_assert_cmphex(qtest_readl(qts, b + 0x6004), ==, 0x3f003f);
        g_assert_cmphex(qtest_readq(qts, b + 0x8000), ==, 0x303);
        /* R/W fields stored, reserved bits kept */
        qtest_writeq(qts, b + 0x1000, ~0ULL);
        g_assert_cmphex(qtest_readq(qts, b + 0x1000), ==, 0x50f);
        qtest_writel(qts, b + 0x6000, 0);
        g_assert_cmphex(qtest_readq(qts, b + 0x6000), ==,
                        0x3f003f00000000ULL);
        /* R register: write ignored */
        qtest_writeq(qts, b + 0x0, ~0ULL);
        g_assert_cmphex(qtest_readq(qts, b + 0x0), ==, 0);
        /* WBINV_CTRL: triggers read 0, WBINV_ACTIVE 0 (done) */
        qtest_writeq(qts, b + 0x4000, 0x11);
        g_assert_cmphex(qtest_readq(qts, b + 0x4000), ==, 0);
        /* SMIRWS/SMIRC/SMIEWS/SMIEC/SMESTAT (SPRUJ52E 8.1.2.8) */
        qtest_writeq(qts, b + 0x5008, 1);
        g_assert_cmphex(qtest_readq(qts, b + 0x5008), ==, 1);
        g_assert_cmphex(qtest_readq(qts, b + 0x5000), ==, 0);
        qtest_writeq(qts, b + 0x5018, 1);
        g_assert_cmphex(qtest_readq(qts, b + 0x5018), ==, 1);
        g_assert_cmphex(qtest_readq(qts, b + 0x5000), ==, 1);
        qtest_writeq(qts, b + 0x5010, 1);
        g_assert_cmphex(qtest_readq(qts, b + 0x5010), ==, 0);
        g_assert_cmphex(qtest_readq(qts, b + 0x5008), ==, 0);
        g_assert_cmphex(qtest_readq(qts, b + 0x5000), ==, 0);
        qtest_writeq(qts, b + 0x5020, 1);
        g_assert_cmphex(qtest_readq(qts, b + 0x5018), ==, 0);

        /* DRU (sheets 31-40) */
        g_assert_cmphex(qtest_readq(qts, dru + 0x0), ==, 0x662c0902);
        qtest_writeq(qts, dru + 0x0, 0);
        g_assert_cmphex(qtest_readq(qts, dru + 0x0), ==, 0x662c0902);
        qtest_writeq(qts, dru + 0x40, 0x8000000000000001ULL);
        g_assert_cmphex(qtest_readq(qts, dru + 0x40), ==,
                        0x8000000000000001ULL);
        qtest_writeq(qts, dru + 0x8000 + 6 * 8, ~0ULL);  /* QUEUE cfg 6 */
        g_assert_cmphex(qtest_readq(qts, dru + 0x8030), ==, 0xffff07f7);
        g_assert_cmphex(qtest_readq(qts, dru + 0x8028), ==, 0);
        qtest_writeq(qts, dru + 0xe000 + 7 * 0x40, ~0ULL); /* WR uTLB 7 */
        g_assert_cmphex(qtest_readq(qts, dru + 0xe1c0), ==,
                        0xfffff71fffffffffULL);
        /* TLB_INV (W) -> TLB_INVC COMP; COMP is R/W */
        g_assert_cmphex(qtest_readq(qts, dru + 0xa280), ==, 0);
        qtest_writeq(qts, dru + 0xa200, 1);
        g_assert_cmphex(qtest_readq(qts, dru + 0xa200), ==, 0);
        g_assert_cmphex(qtest_readq(qts, dru + 0xa280), ==, 1);
        qtest_writeq(qts, dru + 0xa280, 0);
        g_assert_cmphex(qtest_readq(qts, dru + 0xa280), ==, 0);
        /* CHRT_CTL_31: ENABLE stored, TEARDOWN completes at once */
        qtest_writel(qts, dru + 0x60000 + 31 * 0x100, 0x80000000);
        g_assert_cmphex(qtest_readq(qts, dru + 0x61f00), ==, 0x80000000);
        qtest_writel(qts, dru + 0x61f00, 0xc0000000);
        g_assert_cmphex(qtest_readq(qts, dru + 0x61f00), ==, 0);
        /* CHCORE submit word (W): reads 0 */
        qtest_writeq(qts, dru + 0xa0080 + 0x100, ~0ULL);
        g_assert_cmphex(qtest_readq(qts, dru + 0xa0180), ==, 0);
        /* no workbook register: reads 0 */
        qtest_writel(qts, dru + 0xff000, 0x1234);
        g_assert_cmphex(qtest_readl(qts, dru + 0xff000), ==, 0);
    }
    /* instances are separate */
    qtest_writeq(qts, MMR(0) + 0x200040, 0x5a);
    g_assert_cmphex(qtest_readq(qts, MMR(1) + 0x200040), ==,
                    0x8000000000000001ULL);
    /* system reset: back to the workbook values */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readq(qts, MMR(2) + 0x1000), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MMR(3) + 0x6000), ==,
                    0x3f003f003f0040ULL);
    qtest_quit(qts);
}

/*
 * The DRU CMMU's debug registers (sheets 37 and 29; the HW-VERIFY lines
 * at ti_c71ss_tdar()): TDAR, TDAR_GS, TDAR_S, VTDAR with translation off
 * answer the input address in TDRR with COMP; a stage on (SCR*, VCR
 * S2_EN) leaves TDRR alone; a high word written alone starts nothing;
 * TLB_DBG selects an entry, the empty TLB reads 0 in DATA0/1.
 */
static void test_cmmu(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const struct { uint32_t tdar, scr; } in[] = {
        { 0xa580, 0xa400 }, { 0xa980, 0xa800 }, { 0xad80, 0xac00 },
        { 0xb8c0, 0xb800 },
    };

    for (int k = 0; k < 4; k += 3) {
        uint64_t mmu = MMR(k) + 0x200000;

        for (int i = 0; i < ARRAY_SIZE(in); i++) {
            uint64_t a = 0x0000000080001230ULL + i * 0x10000;

            qtest_writeq(qts, mmu + 0xa100, 0);
            qtest_writeq(qts, mmu + in[i].tdar, a);
            g_assert_cmphex(qtest_readq(qts, mmu + in[i].tdar), ==, 0);
            g_assert_cmphex(qtest_readq(qts, mmu + 0xa100), ==,
                            0x8000000000000000ULL | (a & ~0xfffULL));
            /* bits above 39 are not in ADDR */
            qtest_writeq(qts, mmu + in[i].tdar, 0xff00012345678000ULL);
            g_assert_cmphex(qtest_readq(qts, mmu + 0xa100), ==,
                            0x8000002345678000ULL);
            /* 32-bit: the low word starts it, the high word alone not */
            qtest_writeq(qts, mmu + 0xa100, 0);
            qtest_writel(qts, mmu + in[i].tdar + 4, 0x12);
            g_assert_cmphex(qtest_readq(qts, mmu + 0xa100), ==, 0);
            qtest_writel(qts, mmu + in[i].tdar, 0x4000a000);
            g_assert_cmphex(qtest_readq(qts, mmu + 0xa100), ==,
                            0x800000004000a000ULL);
            /* its stage on: the walk is not modelled, TDRR unchanged */
            qtest_writeq(qts, mmu + 0xa100, 0);
            qtest_writeq(qts, mmu + in[i].scr, 1);
            g_assert_cmphex(qtest_readq(qts, mmu + in[i].scr), ==, 1);
            qtest_writeq(qts, mmu + in[i].tdar, a);
            g_assert_cmphex(qtest_readq(qts, mmu + 0xa100), ==, 0);
            qtest_writeq(qts, mmu + in[i].scr, 0);
        }
        /* stage 2 on stops the stage 1 debug translations too */
        qtest_writeq(qts, mmu + 0xb800, 1);
        qtest_writeq(qts, mmu + 0xa580, 0x80000000);
        g_assert_cmphex(qtest_readq(qts, mmu + 0xa100), ==, 0);
        qtest_writeq(qts, mmu + 0xb800, 0);
        /* TDRR is R/W: software clears COMP */
        qtest_writeq(qts, mmu + 0xa100, ~0ULL);
        g_assert_cmphex(qtest_readq(qts, mmu + 0xa100), ==,
                        0x81ff00ffffffffffULL);

        /* TLB_DBG (W, reads 0): every entry empty */
        qtest_writeq(qts, mmu + 0xa2c0, 0x3307f);
        g_assert_cmphex(qtest_readq(qts, mmu + 0xa2c0), ==, 0);
        g_assert_cmphex(qtest_readq(qts, mmu + 0xa300), ==, 0);
        g_assert_cmphex(qtest_readq(qts, mmu + 0xa340), ==, 0);
        qtest_writeq(qts, mmu + 0xa300, ~0ULL);     /* R: ignored */
        g_assert_cmphex(qtest_readq(qts, mmu + 0xa300), ==, 0);
    }
    /* the other instances untouched */
    g_assert_cmphex(qtest_readq(qts, MMR(1) + 0x20a100), ==, 0);
    qtest_quit(qts);
}

/*
 * The C71SS registers whose function the model does not have (no MSMC1
 * cache, scrubber, tag RAM or null slave behind the C71SS; DRU queue
 * arbitration; no CMMU table walk or uTLB): each is still the workbook's
 * register, sheets 29-31 and 37-40 (TI reset, R/W bits stored, R bits
 * fixed, W bits read 0), on every instance and array entry.
 */
static void test_c71ss_regs(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const struct {
        uint32_t off;
        uint8_t cnt;
        uint8_t stride;
        uint64_t reset, rw;
    } r[] = {
        { 0x001000, 1, 0, 0x0, 0x50f },                 /* CACHE_CTRL */
        { 0x003080, 1, 0, 0x80000000, 0x800000ff },     /* SMEDCC */
        { 0x007000, 1, 0, 0x0, 0x10f3fff001fULL },      /* DBGTAGCTL */
        { 0x007080, 1, 0, 0x0, 0x0 },                   /* DBGTAGVIEW */
        { 0x008000, 1, 0, 0x303, 0xf0f3333 },           /* RT_WAY_SELECT */
        { 0x008008, 1, 0, 0x303, 0xf0f3333 },           /* NRT_WAY_SELECT */
        { 0x00a000, 1, 0, 0x0, 0x0 },                   /* NULL_SLV_STAT0 */
        { 0x00a008, 1, 0, 0x0, 0x0 },                   /* NULL_SLV_STAT1 */
        { 0x00a018, 1, 0, 0x0, 0xff },                  /* NULL_SLV_CNT */
        { 0x200040, 1, 0, 0x0, ~0ULL },                 /* DRU_PRI_MASK0 */
        { 0x204000, 1, 0, 0x0, 0x0 },                   /* SHARED_EVT_SET */
        { 0x204040, 1, 0, 0x0, 0x0 },                   /* COMP_EVT_SET0 */
        { 0x204080, 1, 0, 0x0, 0x0 },                   /* ERR_EVT_SET0 */
        { 0x2040c0, 1, 0, 0x0, 0x0 },                   /* LOCAL_EVT_SET0 */
        { 0x208000, 7, 8, 0x0, 0xffff07f7 },            /* QUEUE_CFG_j */
        { 0x208040, 7, 8, 0x0, 0x0 },                   /* QUEUE_STATUS_j */
        { 0x20a100, 1, 0, 0x0, 0x81ff00ffffffffffULL }, /* TDRR */
        { 0x20a140, 1, 0, 0x0, ~0ULL },                 /* TDFAR */
        { 0x20a2c0, 1, 0, 0x0, 0x0 },                   /* TLB_DBG (W) */
        { 0x20a300, 1, 0, 0x0, 0x0 },                   /* TLB_DBG_DATA0 */
        { 0x20a340, 1, 0, 0x0, 0x0 },                   /* TLB_DBG_DATA1 */
        { 0x20a400, 1, 0, 0x0, 0x80000000000000ffULL }, /* SCR */
        { 0x20a440, 1, 0, 0x0, 0x1ffff },               /* TCR0 */
        { 0x20a480, 1, 0, 0x0, 0x1ffff },               /* TCR1 */
        { 0x20a4c0, 1, 0, 0x0, 0xff00ffffffffffULL },   /* TBR0 */
        { 0x20a500, 1, 0, 0x0, 0xff00ffffffffffULL },   /* TBR1 */
        { 0x20a540, 1, 0, 0x0, ~0ULL },                 /* MAR */
        { 0x20a800, 1, 0, 0x0, 0x80000000000000ffULL }, /* SCR_GS */
        { 0x20a840, 1, 0, 0x0, 0x1ffff },               /* TCR0_GS */
        { 0x20a880, 1, 0, 0x0, 0x1ffff },               /* TCR1_GS */
        { 0x20a8c0, 1, 0, 0x0, 0xff00ffffffffffULL },   /* TBR0_GS */
        { 0x20a900, 1, 0, 0x0, 0xff00ffffffffffULL },   /* TBR1_GS */
        { 0x20a940, 1, 0, 0x0, ~0ULL },                 /* MAR_GS */
        { 0x20ac00, 1, 0, 0x0, 0x80000000000000ffULL }, /* SCR_S */
        { 0x20ac40, 1, 0, 0x0, 0x1ffff },               /* TCR0_S */
        { 0x20ac80, 1, 0, 0x0, 0x1ffff },               /* TCR1_S */
        { 0x20acc0, 1, 0, 0x0, 0xff00ffffffffffULL },   /* TBR0_S */
        { 0x20ad00, 1, 0, 0x0, 0xff00ffffffffffULL },   /* TBR1_S */
        { 0x20ad40, 1, 0, 0x0, ~0ULL },                 /* MAR_S */
        { 0x20b800, 1, 0, 0x0, 0x3f },                  /* VCR */
        { 0x20b840, 1, 0, 0x0, 0x7fffe },               /* VTCR */
        { 0x20b880, 1, 0, 0x0, 0xff00ffffffffffULL },   /* VTBR */
        { 0x20c000, 8, 0x40, 0x0, 0xfffff71fffffffffULL }, /* RD uTLB MATCH */
        { 0x20d000, 8, 0x40, 0x0, 0xffffffff0fffffffULL }, /* RD uTLB ATTR */
        { 0x20e000, 8, 0x40, 0x0, 0xfffff71fffffffffULL }, /* WR uTLB MATCH */
        { 0x20f000, 8, 0x40, 0x0, 0xffffffff0fffffffULL }, /* WR uTLB ATTR */
    };

    for (int k = 0; k < 4; k++) {
        for (int i = 0; i < ARRAY_SIZE(r); i++) {
            for (int j = 0; j < r[i].cnt; j++) {
                uint64_t a = MMR(k) + r[i].off + j * r[i].stride;
                uint64_t fixed = r[i].reset & ~r[i].rw;

                g_assert_cmphex(qtest_readq(qts, a), ==, r[i].reset);
                qtest_writeq(qts, a, ~0ULL);
                g_assert_cmphex(qtest_readq(qts, a), ==, fixed | r[i].rw);
                qtest_writeq(qts, a, 0x5aa55aa55aa55aa5ULL);
                g_assert_cmphex(qtest_readq(qts, a), ==,
                                fixed | (0x5aa55aa55aa55aa5ULL & r[i].rw));
                qtest_writel(qts, a + 4, 0);    /* 32-bit: high word */
                g_assert_cmphex(qtest_readq(qts, a), ==,
                                fixed | (0x5aa55aa5ULL & r[i].rw));
                qtest_writeq(qts, a, 0);
                g_assert_cmphex(qtest_readq(qts, a), ==, fixed);
                qtest_writeq(qts, a, r[i].reset);
            }
        }
        /* a translation stage on stays stored, TDRR untouched by it */
        qtest_writeq(qts, MMR(k) + 0x20a400, 1);
    }
    /* a system reset gives the workbook values back */
    qtest_system_reset(qts);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(qtest_readq(qts, MMR(k) + 0x20a400), ==, 0);
        g_assert_cmphex(qtest_readq(qts, MMR(k) + 0x3080), ==, 0x80000000);
        g_assert_cmphex(qtest_readq(qts, MMR(k) + 0x8008), ==, 0x303);
    }
    qtest_quit(qts);
}

/* MSMC1_CFGS0 (sheet 30): every stored field, the read-only registers */
static void test_msmc1(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    static const struct { uint32_t off; uint64_t rw; } st[] = {
        { 0x2048, 0x1 },                          /* COHCTRL BCM */
        { 0x6100, 0x00ff00ff00ff00ffULL },        /* SBNDDRU */
        { 0x6200, 0x00ff00ff00ff00ffULL },        /* SBNDRESP */
    };

    for (int k = 0; k < 4; k++) {
        uint64_t b = MMR(k);

        for (int i = 0; i < 13 + ARRAY_SIZE(st); i++) {
            uint64_t a = b + (i < 13 ? 0x6000 + 8 * i : st[i - 13].off);
            uint64_t rw = i < 13 ? 0x00ff00ff00ff00ffULL : st[i - 13].rw;

            qtest_writeq(qts, a, ~0ULL);
            g_assert_cmphex(qtest_readq(qts, a), ==, rw);
            qtest_writeq(qts, a, 0x5aa55aa55aa55aa5ULL);
            g_assert_cmphex(qtest_readq(qts, a), ==,
                            0x5aa55aa55aa55aa5ULL & rw);
            qtest_writel(qts, a + 4, 0);
            g_assert_cmphex(qtest_readq(qts, a), ==, 0x5aa55aa5ULL & rw);
            qtest_writeq(qts, a, 0);
            g_assert_cmphex(qtest_readq(qts, a), ==, 0);
        }
        for (int i = 0; i < 2; i++) {           /* PID, CACHE_STAT */
            uint64_t a = b + (i ? 0x1008 : 0);

            qtest_writeq(qts, a, ~0ULL);
            g_assert_cmphex(qtest_readq(qts, a), ==, 0);
        }
    }
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readq(qts, MMR(1) + 0x6060), ==,
                    0x3f003f003f0040ULL);
    g_assert_cmphex(qtest_readq(qts, MMR(1) + 0x2048), ==, 0);
    qtest_quit(qts);
}

#define DRU(k)              (MMR(k) + 0x200000)
#define DRU_CFG(k, j)       (DRU(k) + 0x40000 + (j) * 0x100)
#define DRU_CHOES0(k, j)    (DRU_CFG(k, j) + 0x20)
#define DRU_SCHED(k, j)     (DRU_CFG(k, j) + 0x60)
#define DRU_CTL(k, j)       (DRU(k) + 0x60000 + (j) * 0x100)
#define DRU_SWTRIG(k, j)    (DRU_CTL(k, j) + 8)
#define DRU_DET(k, j)       (DRU_CTL(k, j) + 0x10)
#define DRU_CNT(k, j)       (DRU_CTL(k, j) + 0x18)
#define DRU_CURR(k, j, i)   (DRU(k) + 0x80000 + (j) * 0x100 + (i) * 0x40)
#define DRU_SUBMIT(k, j, n) (DRU(k) + 0xa0000 + (j) * 0x100 + (n) * 0x40)
#define DRU_CAUSE(k)        (DRU(k) + 0xe0000)
#define DRU_EN              0x80000000ULL
#define DRU_PAUSE           0x20000000ULL
#define DRU_TD              0x40000000ULL
#define SRC                 0x88000000ULL
#define DST                 0x88100000ULL
#define INTA_STATUS(v)      (0x33d00000ULL + (v) * 0x1000 + 0x10)
#define INTA_STATUS_CLR(v)  (0x33d00000ULL + (v) * 0x1000 + 0x18)

typedef struct DruTr {
    uint32_t flags;
    uint16_t icnt[4];
    uint64_t addr;
    int32_t dim[4];
    uint32_t fmt;
    int32_t ddim[4];
    uint64_t daddr;
    uint16_t dicnt[4];
} DruTr;

static void dru_words(const DruTr *t, uint64_t *w)
{
    w[0] = t->flags | (uint64_t)t->icnt[0] << 32 | (uint64_t)t->icnt[1] << 48;
    w[1] = t->addr;
    w[2] = (uint32_t)t->dim[1] | (uint64_t)t->icnt[2] << 32 |
           (uint64_t)t->icnt[3] << 48;
    w[3] = (uint32_t)t->dim[2] | (uint64_t)(uint32_t)t->dim[3] << 32;
    w[4] = t->fmt | (uint64_t)(uint32_t)t->ddim[1] << 32;
    w[5] = t->daddr;
    w[6] = (uint32_t)t->ddim[2] | (uint64_t)(uint32_t)t->ddim[3] << 32;
    w[7] = t->dicnt[0] | (uint64_t)t->dicnt[1] << 16 |
           (uint64_t)t->dicnt[2] << 32 | (uint64_t)t->dicnt[3] << 48;
}

/* Latch words 1-7 of @t in submit set @n of channel @j, then WORD0_1 */
static void dru_submit(QTestState *qts, int k, int j, int n, const DruTr *t)
{
    uint64_t w[8];

    dru_words(t, w);
    for (int i = 1; i < 8; i++) {
        qtest_writeq(qts, DRU_SUBMIT(k, j, n) + 8 * i, w[i]);
    }
    qtest_writeq(qts, DRU_SUBMIT(k, j, n), w[0]);
}

static void fill(QTestState *qts, uint64_t a, int n, uint8_t seed)
{
    for (int i = 0; i < n; i++) {
        qtest_writeb(qts, a + i, (uint8_t)(seed + i));
    }
}

static void dru_irq_set(QTestState *qts, uint16_t gevt)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(req, 0x1000);              /* RM_IRQ_SET */
    stl_le_p(&req[8], 0x3c);            /* ia, vint, gevt, status bit */
    stw_le_p(&req[12], 315);            /* an empty ring as the source */
    stw_le_p(&req[14], 878);
    stw_le_p(&req[20], 321);            /* main NAVSS INTA */
    stw_le_p(&req[22], gevt);
    stw_le_p(&req[24], gevt);
    req[27] = 0xff;
    g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
}

static void dru_one(QTestState *qts, int k, int j, uint64_t dst)
{
    DruTr t;

    /* ID registers: read-only (sheet 31, 37) */
    qtest_writeq(qts, DRU(k) + 8, 0);
    g_assert_cmphex(qtest_readq(qts, DRU(k) + 8), ==, 0x188D9000D0F20ULL);
    qtest_writeq(qts, DRU(k) + 0xa000, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, DRU(k) + 0xa000), ==, 0x60F00000);
    /* PRI_MASK0 and QUEUE cfg: every field stored */
    qtest_writeq(qts, DRU(k) + 0x40, 0x0123456789abcdefULL);
    g_assert_cmphex(qtest_readq(qts, DRU(k) + 0x40), ==,
                    0x0123456789abcdefULL);
    qtest_writeq(qts, DRU(k) + 0x8000, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, DRU(k) + 0x8000), ==, 0xffff07f7);
    g_assert_cmphex(qtest_readq(qts, DRU(k) + 0x8040), ==, 0);

    /* Non-realtime configuration (10.4.3.1.2.1): stored while disabled */
    qtest_writeq(qts, DRU_CFG(k, j), ~0ULL);
    g_assert_cmphex(qtest_readq(qts, DRU_CFG(k, j)), ==, 0x82080000);
    qtest_writeq(qts, DRU_CFG(k, j), 0);
    qtest_writeq(qts, DRU_CHOES0(k, j), 0x12345);
    g_assert_cmphex(qtest_readq(qts, DRU_CHOES0(k, j)), ==, 0x2345);
    qtest_writeq(qts, DRU_CHOES0(k, j), 59);
    qtest_writeq(qts, DRU_SCHED(k, j), ~0ULL);
    g_assert_cmphex(qtest_readq(qts, DRU_SCHED(k, j)), ==, 7);
    qtest_writeq(qts, DRU_SCHED(k, j), 2);

    /* A TR to a disabled channel is refused */
    fill(qts, SRC, 256, 0x10);
    memset(&t, 0, sizeof(t));
    t.flags = 8 | (0x42 << 16);         /* type 8, CMD_ID 42h */
    t.icnt[0] = 16; t.icnt[1] = 4; t.icnt[2] = 1; t.icnt[3] = 1;
    t.addr = SRC; t.dim[1] = 32;        /* every other 16 bytes */
    t.daddr = dst; t.ddim[1] = 16;      /* packed */
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readb(qts, dst), ==, 0);

    /* Enabled (10.4.3.1.2.2): configuration write-protected */
    qtest_writeq(qts, DRU_CTL(k, j), DRU_EN);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, DRU_EN);
    qtest_writeq(qts, DRU_CHOES0(k, j), 7);
    qtest_writeq(qts, DRU_SCHED(k, j), 1);
    qtest_writeq(qts, DRU_CFG(k, j), 0x80000000);
    g_assert_cmphex(qtest_readq(qts, DRU_CHOES0(k, j)), ==, 59);
    g_assert_cmphex(qtest_readq(qts, DRU_SCHED(k, j)), ==, 2);
    g_assert_cmphex(qtest_readq(qts, DRU_CFG(k, j)), ==, 0);

    /* Type 8: a 4D block copy, its output event (EVT_NUM 59) */
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(59)), ==, 0);
    dru_submit(qts, k, j, 1, &t);
    for (int r = 0; r < 4; r++) {
        for (int i = 0; i < 16; i++) {
            g_assert_cmphex(qtest_readb(qts, dst + 16 * r + i), ==,
                            (uint8_t)(0x10 + 32 * r + i));
        }
    }
    g_assert_cmphex(qtest_readb(qts, dst + 64), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x4200);
    /* the counts of the last part given to the write side: row 3 */
    g_assert_cmphex(qtest_readq(qts, DRU_CNT(k, j)), ==,
                    0x0001000100010010ULL);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(59)), ==, 1);
    qtest_writeq(qts, INTA_STATUS_CLR(59), 1);
    /* the submit words are write-only */
    g_assert_cmphex(qtest_readq(qts, DRU_SUBMIT(k, j, 1) + 8), ==, 0);

    /* Type 9: repacking, 64 bytes as 4 rows of 16 at a 32-byte pitch */
    memset(&t, 0, sizeof(t));
    t.flags = 9 | (0x43 << 16);
    t.icnt[0] = 64; t.icnt[1] = 1; t.icnt[2] = 1; t.icnt[3] = 1;
    t.addr = SRC;
    t.daddr = dst + 0x1000; t.ddim[1] = 32;
    t.dicnt[0] = 16; t.dicnt[1] = 4; t.dicnt[2] = 1; t.dicnt[3] = 1;
    dru_submit(qts, k, j, 2, &t);
    g_assert_cmphex(qtest_readb(qts, dst + 0x1000 + 32 + 0), ==, 0x20);
    g_assert_cmphex(qtest_readb(qts, dst + 0x1000 + 96 + 15), ==, 0x4f);
    g_assert_cmphex(qtest_readb(qts, dst + 0x1000 + 16), ==, 0);
    /* Type 10 (2D) and 11 (2D, repacking) */
    t.flags = 10;
    t.icnt[0] = 8; t.icnt[1] = 2; t.dim[1] = 100;
    t.icnt[2] = 0x77; t.icnt[3] = 0x77; /* not used by a 2D TR */
    t.daddr = dst + 0x2000; t.ddim[1] = 8;
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readb(qts, dst + 0x2000 + 8), ==, 0x10 + 100);
    g_assert_cmphex(qtest_readb(qts, dst + 0x2000 + 16), ==, 0);
    t.flags = 11;
    t.icnt[0] = 16; t.icnt[1] = 1;
    t.daddr = dst + 0x3000; t.ddim[1] = 64;
    t.dicnt[0] = 4; t.dicnt[1] = 4;
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readb(qts, dst + 0x3000 + 64 * 3 + 3), ==, 0x1f);
    g_assert_cmphex(qtest_readb(qts, dst + 0x3000 + 4), ==, 0);
    /* Type 5 (cache warm): nothing moves, it completes */
    t.flags = 5 | (0x45 << 16);
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x4500);
    /* Types the DRU does not have (CAPABILITIES): refused */
    t.flags = 15 | (0x46 << 16);
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x4500);
    /* Atomic submission: no single 64-byte write here, refused */
    qtest_writeq(qts, DRU_CURR(k, j, 0), 8);
    g_assert_cmphex(qtest_readq(qts, DRU_CURR(k, j, 0)), ==, 0);

    /*
     * TRIGGER0 = global trigger 0, type 0 (an ICNT1 step), EVENT_SIZE 1
     * (an event per row): one row per SWTRIG write
     */
    qtest_writeq(qts, INTA_STATUS_CLR(59), 1);
    memset(&t, 0, sizeof(t));
    t.flags = 8 | (1 << 6) | (1 << 8) | (0x47 << 16);
    t.icnt[0] = 8; t.icnt[1] = 3; t.icnt[2] = 1; t.icnt[3] = 1;
    t.addr = SRC; t.dim[1] = 8;
    t.daddr = dst + 0x4000; t.ddim[1] = 8;
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readb(qts, dst + 0x4000), ==, 0);
    /* waiting: CH_ACTIVE, TR_IN_QUEUE_CNT 1, TR_CNT 1 (sheet 36) */
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==,
                    0x8000000001014500ULL);
    g_assert_cmphex(qtest_readq(qts, DRU_CURR(k, j, 0)), ==,
                    0x0003000800000000ULL | t.flags);
    g_assert_cmphex(qtest_readq(qts, DRU_CURR(k, j, 0) + 8), ==, SRC);
    g_assert_cmphex(qtest_readq(qts, DRU_CNT(k, j)), ==,
                    0x0001000100030008ULL);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(59)), ==, 0);
    qtest_writeq(qts, DRU_SWTRIG(k, j), 1);
    g_assert_cmphex(qtest_readq(qts, DRU_SWTRIG(k, j)), ==, 0);
    g_assert_cmphex(qtest_readb(qts, dst + 0x4000 + 7), ==, 0x17);
    g_assert_cmphex(qtest_readb(qts, dst + 0x4000 + 8), ==, 0);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(59)), ==, 1);
    qtest_writeq(qts, INTA_STATUS_CLR(59), 1);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==,
                    0xe000000001014700ULL);
    g_assert_cmphex(qtest_readq(qts, DRU_CNT(k, j)), ==,
                    0x0001000100030008ULL);
    /* GLOBAL_TRIGGER1 is not this TR's trigger */
    qtest_writeq(qts, DRU_SWTRIG(k, j), 2);
    g_assert_cmphex(qtest_readb(qts, dst + 0x4000 + 8), ==, 0);
    qtest_writeq(qts, DRU_SWTRIG(k, j), 1);
    qtest_writeq(qts, DRU_SWTRIG(k, j), 1);
    g_assert_cmphex(qtest_readb(qts, dst + 0x4000 + 23), ==, 0x27);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x4700);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(59)), ==, 1);
    qtest_writeq(qts, INTA_STATUS_CLR(59), 1);

    /*
     * The channel's FIFO (4 TRs): four whole-TR triggered TRs wait, a
     * fifth is refused; NEXT_TR shows those behind the top one
     */
    t.flags = 8 | (1 << 8) | (3 << 10);
    for (int i = 0; i < 5; i++) {
        t.flags = (t.flags & 0xffff) | (0x50 + i) << 16;
        dru_submit(qts, k, j, i % 3, &t);
    }
    /* TR_CNT (23:16) counts the FIFO, TR_IN_QUEUE_CNT the head TR */
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 16 & 0xff, ==, 4);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 24 & 0xff, ==, 1);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readq(qts, DRU_CURR(k, j, i)) >> 16 & 0xff,
                        ==, 0x50 + i);
    }
    /* the global trigger 1 kept earlier is for no TR here: one TR runs */
    qtest_writeq(qts, DRU_SWTRIG(k, j), 1);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==,
                    0x8000000001035000ULL);
    /*
     * TEARDOWN (10.4.3.1.5.1): no new TR, the three waiting run as their
     * triggers come; CHRT_CTL clears once the FIFO is empty
     */
    qtest_writeq(qts, DRU_CTL(k, j), DRU_EN | DRU_TD);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, DRU_EN | DRU_TD);
    dru_submit(qts, k, j, 0, &t);       /* refused */
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 16 & 0xff, ==, 3);
    qtest_memset(qts, dst + 0x4000, 0, 24);
    for (int i = 0; i < 3; i++) {
        qtest_writeq(qts, DRU_SWTRIG(k, j), 1);
        g_assert_cmphex(qtest_readb(qts, dst + 0x4000 + 23), ==, 0x27);
        qtest_memset(qts, dst + 0x4000, 0, 24);
    }
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x5300);
    g_assert_cmphex(qtest_readq(qts, DRU_CURR(k, j, 0)), ==, 0);
    qtest_writeq(qts, INTA_STATUS_CLR(59), 1);

    /*
     * Errors (10.4.3.7): ICNT0 0 is a submission error (STATUS_TYPE 3),
     * CAUSE T_ERR5; with PAUSE_ON_ERR the channel pauses until PAUSE is
     * written 0
     */
    qtest_writeq(qts, DRU_CFG(k, j), 0x80000000);
    qtest_writeq(qts, DRU_CTL(k, j), DRU_EN);
    memset(&t, 0, sizeof(t));
    t.flags = 8 | (0x60 << 16);
    t.icnt[1] = 1; t.icnt[2] = 1; t.icnt[3] = 1;
    t.addr = SRC; t.daddr = dst + 0x5000;
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x6003);
    g_assert_cmphex(qtest_readq(qts, DRU_CAUSE(k)), ==, 1ULL << (4 * j + 1));
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, DRU_EN | DRU_PAUSE);
    t.flags = 8 | (0x61 << 16);
    t.icnt[0] = 4;
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readb(qts, dst + 0x5000), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 16 & 0xffff, ==,
                    0x0101);
    /* PAUSE 0 (CFG PAUSE_ON_ERR: "SW ... un-pause"): the next TR runs */
    qtest_writeq(qts, DRU_CTL(k, j), DRU_EN);
    g_assert_cmphex(qtest_readb(qts, dst + 0x5000 + 3), ==, 0x13);
    /* the error stays logged until a teardown (TYPE/INFO, T_ERR) */
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x6103);
    g_assert_cmphex(qtest_readq(qts, DRU_CAUSE(k)), ==, 1ULL << (4 * j + 1));
    /* FMTFLAGS AMODE 2 (reserved; CAPABILITIES: up to 1): INFO 4 */
    t.fmt = 2;
    t.flags = 8 | (0x62 << 16);
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0x6244);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, DRU_EN | DRU_PAUSE);
    qtest_writeq(qts, DRU_CTL(k, j), DRU_TD);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) & 0xff, ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_CAUSE(k)), ==, 0);
    qtest_writeq(qts, DRU_CFG(k, j), 0);
    qtest_writeq(qts, INTA_STATUS_CLR(59), 1);

    /* PSI-L owned channel: direct submission refused */
    qtest_writeq(qts, DRU_CFG(k, 6), 0x80000);
    qtest_writeq(qts, DRU_CTL(k, 6), DRU_EN);
    t.fmt = 0;
    dru_submit(qts, k, 6, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, 6)), ==, 0);
}

static void test_dru(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    const int j = 5;
    DruTr t;
    int k;

    dru_irq_set(qts, 59);
    for (k = 0; k < 4; k++) {
        dru_one(qts, k, j, DST + k * 0x10000);
    }
    /*
     * STATIC (10.1.2.3.4.2): the TR stays and each whole-TR trigger runs
     * it again; a teardown clears STATIC (its views read 0), the TR runs
     * once more and goes
     */
    k = 2;
    fill(qts, SRC, 16, 0x40);
    qtest_writeq(qts, DRU_CTL(k, 11), DRU_EN);
    memset(&t, 0, sizeof(t));
    t.flags = 8 | (1 << 4) | (1 << 8) | (3 << 10) | (0x71 << 16);
    t.icnt[0] = 16; t.icnt[1] = 1; t.icnt[2] = 1; t.icnt[3] = 1;
    t.addr = SRC; t.daddr = DST + 0x8000;
    dru_submit(qts, k, 11, 0, &t);
    g_assert_cmphex(qtest_readb(qts, DST + 0x8000 + 15), ==, 0);
    qtest_writeq(qts, DRU_SWTRIG(k, 11), 1);
    g_assert_cmphex(qtest_readb(qts, DST + 0x8000 + 15), ==, 0x4f);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, 11)) >> 16 & 0xff, ==, 1);
    fill(qts, SRC, 16, 0x60);
    g_assert_cmphex(qtest_readb(qts, DST + 0x8000 + 15), ==, 0x4f);
    qtest_writeq(qts, DRU_SWTRIG(k, 11), 1);
    g_assert_cmphex(qtest_readb(qts, DST + 0x8000 + 15), ==, 0x6f);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, 11)) >> 16 & 0xff, ==, 1);
    qtest_writeq(qts, DRU_CTL(k, 11), DRU_EN | DRU_TD);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, 11)), ==, DRU_EN | DRU_TD);
    g_assert_cmphex(qtest_readq(qts, DRU_CURR(k, 11, 0)) & 0x10, ==, 0);
    fill(qts, SRC, 16, 0x80);
    qtest_writeq(qts, DRU_SWTRIG(k, 11), 1);
    g_assert_cmphex(qtest_readb(qts, DST + 0x8000 + 15), ==, 0x8f);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, 11)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, 11)) >> 16 & 0xff, ==, 0);

    k = 1;
    /* Reset: channels idle and empty */
    qtest_writeq(qts, DRU_CTL(k, j), DRU_EN);
    memset(&t, 0, sizeof(t));
    t.flags = 8 | (1 << 8) | (3 << 10);
    t.icnt[0] = 4; t.icnt[1] = 1; t.icnt[2] = 1; t.icnt[3] = 1;
    t.addr = SRC; t.daddr = DST;
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 24 & 0xff, ==, 1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readq(qts, DRU_CURR(k, j, 0)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)), ==, 0);
    qtest_quit(qts);
}

/*
 * A TR of 65535 x 65535 bytes (4 GiB: one 64 KiB row again and again)
 * does not run inside the write that submits it: the write returns, the
 * TR moves 1 MiB at once and 1 MiB per 100 us of virtual time after
 * that (STATUS_CNT ICNT1 falls with each clock step); FORCED_TEARDOWN
 * ends it.
 */
static void test_dru_budget(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    const int k = 0, j = 9;
    uint64_t cnt, prev;
    DruTr t;

    fill(qts, SRC, 16, 0x31);
    qtest_writeq(qts, DRU_CTL(k, j), DRU_EN);
    memset(&t, 0, sizeof(t));
    t.flags = 8 | (0x70 << 16);
    t.icnt[0] = 0xffff; t.icnt[1] = 0xffff; t.icnt[2] = 1; t.icnt[3] = 1;
    t.addr = SRC; t.daddr = DST;        /* DIM1 = DDIM1 = 0 */
    t.dicnt[0] = 0xffff; t.dicnt[1] = 0xffff; t.dicnt[2] = 1;
    t.dicnt[3] = 1;
    dru_submit(qts, k, j, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 63, ==, 1);
    g_assert_cmphex(qtest_readb(qts, DST + 15), ==, 0x31 + 15);
    prev = qtest_readq(qts, DRU_CNT(k, j));
    g_assert_cmphex(prev >> 32, ==, 0x00010001);
    g_assert_cmphex((prev >> 16) & 0xffff, <, 0xffff);
    g_assert_cmphex((prev >> 16) & 0xffff, >, 0xff00);
    for (int i = 0; i < 3; i++) {
        qtest_clock_step(qts, 100000);
        cnt = qtest_readq(qts, DRU_CNT(k, j));
        g_assert_cmphex((cnt >> 16) & 0xffff, <, (prev >> 16) & 0xffff);
        g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 63, ==, 1);
        prev = cnt;
    }
    /* FORCED_TEARDOWN (10.4.3.1.5): the TR goes, the channel is idle */
    qtest_writeq(qts, DRU_CTL(k, j), DRU_EN | 0x10000000);
    g_assert_cmphex(qtest_readq(qts, DRU_CTL(k, j)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 16, ==, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readq(qts, DRU_DET(k, j)) >> 16, ==, 0);
    qtest_quit(qts);
}

static void test_memories(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int k = 0; k < 4; k++) {
        uint64_t l2 = WIN(k) + 0x800000, l1d = WIN(k) + 0xe00000;

        qtest_writel(qts, l2, 0xc7000000 + k);
        qtest_writel(qts, l2 + 0x80000 - 4, 0xc7100000 + k);
        qtest_writel(qts, l1d, 0xc7200000 + k);
        qtest_writel(qts, l1d + 0xc000 - 4, 0xc7300000 + k);
        qtest_writel(qts, l1d + 0xc000, 0xdeadbeef);
        g_assert_cmphex(qtest_readl(qts, l2), ==, 0xc7000000 + k);
        g_assert_cmphex(qtest_readl(qts, l2 + 0x80000 - 4), ==,
                        0xc7100000 + k);
        g_assert_cmphex(qtest_readl(qts, l1d), ==, 0xc7200000 + k);
        g_assert_cmphex(qtest_readl(qts, l1d + 0xc000 - 4), ==,
                        0xc7300000 + k);
        g_assert_cmphex(qtest_readl(qts, l1d + 0xc000), ==, 0);
    }
    qtest_quit(qts);
}

static void test_mailbox(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-global ti-j784s4-c7x.echo-reply=on");

    for (int k = 0; k < 4; k++) {
        uint64_t mb = MBOX0(4 + k / 2);
        int tx = (k % 2) * 2 + 1, rx = (k % 2) * 2;

        /* off: the words stay in the queue, RAW shows them */
        qtest_writel(qts, mb + MSG(tx), 0xffffff03); /* ECHO_REQUEST */
        qtest_writel(qts, mb + MSG(tx), 0xffffff03);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, 2);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
        for (int u = 0; u < 4; u++) {
            g_assert_cmphex(qtest_readl(qts, mb + 0x100 + 0x10 * u) &
                            (1u << (2 * tx)), ==, 1u << (2 * tx));
        }
        g_assert_cmphex(qtest_readl(qts, mb + 0x108 + 0x10 * (1 + k % 2)),
                        ==, 0);
        /*
         * on: the core takes both and answers; TI IPC's user of the core
         * (c7x_1/3 user 1, c7x_2/4 user 2) has NEWMSG of its queue on
         */
        c7x_set_device(qts, k, true);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, 0);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 2);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0xffffff04);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0xffffff04);
        g_assert_cmphex(qtest_readl(qts, mb + 0x108 + 0x10 * (1 + k % 2)),
                        ==, 1u << (2 * tx));
        /* the same registers through ALIAS64K and VIRT_ALIAS_n */
        g_assert_cmphex(qtest_readl(qts, 0x4a00000000ULL +
                                    16 * (mb - 0x30000000)), ==, 0x66fca100);
        g_assert_cmphex(qtest_readl(qts, 0x4b00000000ULL + 0xf0000000ULL +
                                    (mb - 0x30000000)), ==, 0x66fca100);
        qtest_writel(qts, mb + MSG(10), 0xa11a5);
        g_assert_cmpuint(qtest_readl(qts, 0x4a00000000ULL +
                                     16 * (mb - 0x30000000) + MSGSTATUS(10)),
                         ==, 1);
        g_assert_cmphex(qtest_readl(qts, 0x4b00000000ULL +
                                    (mb - 0x30000000) + MSG(10)), ==, 0xa11a5);

        qtest_writel(qts, mb + MSG(tx), 0);          /* vring 0 kick */
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, 0);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
        /*
         * SHUTDOWN: ACK, then TI's ipc_echo_test turns its NEWMSG
         * interrupt off and idles: later words stay in the queue
         */
        qtest_writel(qts, mb + MSG(tx), 0xffffff14); /* SHUTDOWN */
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, 0);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 1);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0xffffff15);
        g_assert_cmphex(qtest_readl(qts, mb + 0x108 + 0x10 * (1 + k % 2)),
                        ==, 0);
        qtest_writel(qts, mb + MSG(tx), 0xffffff03); /* ECHO_REQUEST */
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, 1);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
        /* off: NEWMSG enable off, words stay */
        c7x_set_device(qts, k, false);
        g_assert_cmphex(qtest_readl(qts, mb + 0x108 + 0x10 * (1 + k % 2)),
                        ==, 0);
        qtest_writel(qts, mb + MSG(tx), 0xffffff03);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, 2);
    }
    qtest_quit(qts);
}

/*
 * TRM 6.4.2.8 (power-up/down: the Power chapter), 5.2.2 Table 5-11
 * (PD_C71x_n 12/13/22/23, LPSC_C71x_n 74/76/89/91 for C71SS0-3), 5.3.2
 * (the C7x module reset from MAIN_PSC_0): the core is powered exactly
 * while its LPSC is in Enable, whoever moved it. With echo-reply on, a
 * powered core takes the ECHO_REQUESTs queued for it and answers each.
 */
#define PSC0_PTCMD      0x00400120ULL
#define PSC0_PDCTL(p)   (0x00400300ULL + 4 * (p))
#define PSC0_MDSTAT(m)  (0x00400800ULL + 4 * (m))
#define PSC0_MDCTL(m)   (0x00400a00ULL + 4 * (m))

static void psc_go(QTestState *qts, int pd, int lpsc, uint32_t next)
{
    qtest_writel(qts, PSC0_PDCTL(pd),
                 (qtest_readl(qts, PSC0_PDCTL(pd)) & ~1u) | 1);
    qtest_writel(qts, PSC0_MDCTL(lpsc),
                 (qtest_readl(qts, PSC0_MDCTL(lpsc)) & ~0x1fu) | next);
    qtest_writel(qts, PSC0_PTCMD, 1u << pd);
    g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(lpsc)) & 0x1f, ==, next);
}

static void c7x_dev_set(QTestState *qts, uint32_t dev, uint8_t state)
{
    uint8_t req[TISCI_MSG_BYTES], resp[TISCI_MSG_BYTES];

    memset(req, 0, sizeof(req));
    stw_le_p(req, 0x0200);                      /* SET_DEVICE */
    stl_le_p(&req[8], dev);
    req[16] = state;
    g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
}

static void c7x_dev_resets(QTestState *qts, uint32_t dev, uint32_t resets)
{
    uint8_t req[TISCI_MSG_BYTES], resp[TISCI_MSG_BYTES];

    memset(req, 0, sizeof(req));
    stw_le_p(req, 0x0202);                      /* SET_DEVICE_RESETS */
    stl_le_p(&req[8], dev);
    stl_le_p(&req[12], resets);
    g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
}

/* @n ECHO_REQUESTs queued for core @k: off, they stay */
static void echo_stays(QTestState *qts, int k, uint32_t n)
{
    uint64_t mb = MBOX0(4 + k / 2);
    int tx = (k % 2) * 2 + 1, rx = (k % 2) * 2;

    qtest_writel(qts, mb + MSG(tx), 0xffffff03);
    g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, n);
    g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
}

/* core @k powered: the @n queued words taken, @n replies */
static void echo_taken(QTestState *qts, int k, uint32_t n)
{
    uint64_t mb = MBOX0(4 + k / 2);
    int tx = (k % 2) * 2 + 1, rx = (k % 2) * 2;

    g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(tx)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, n);
    for (uint32_t i = 0; i < n; i++) {
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0xffffff04);
    }
}

static void test_psc_power(void)
{
    static const uint32_t dev[4] = { 30, 33, 37, 40 };
    static const uint32_t mma[4] = { 32, 36, 39, 42 };
    static const int pd[4] = { 12, 13, 22, 23 };
    static const int lpsc[4] = { 74, 76, 89, 91 };
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-global ti-j784s4-c7x.echo-reply=on");

    for (int k = 0; k < 4; k++) {
        /* off at reset: LPSC SwRstDisable, nothing taken */
        g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(lpsc[k])) & 0x1f, ==, 0);
        echo_stays(qts, k, 1);
        /* PSC0 registers alone (no TISCI): Enable powers the core */
        psc_go(qts, pd[k], lpsc[k], 3);
        echo_taken(qts, k, 1);
        /* Disable, SyncReset, SwRstDisable: off; Enable again: on */
        psc_go(qts, pd[k], lpsc[k], 2);
        echo_stays(qts, k, 1);
        psc_go(qts, pd[k], lpsc[k], 3);
        echo_taken(qts, k, 1);
        psc_go(qts, pd[k], lpsc[k], 1);
        echo_stays(qts, k, 1);
        psc_go(qts, pd[k], lpsc[k], 0);
        echo_stays(qts, k, 2);
        /* TISCI ON with the module reset asserted: SyncReset, held */
        c7x_dev_resets(qts, dev[k], 2);
        c7x_dev_set(qts, dev[k], 2);
        g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(lpsc[k])) & 0x1f, ==, 1);
        echo_stays(qts, k, 3);
        /* the module reset released: Enable, the core runs */
        c7x_dev_resets(qts, dev[k], 0);
        g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(lpsc[k])) & 0x1f, ==, 3);
        echo_taken(qts, k, 3);
        /* the local reset (bit 0) does not hold it (HW-VERIFY(c7x)) */
        c7x_dev_resets(qts, dev[k], 1);
        g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(lpsc[k])) & 0x1ff, ==, 3);
        qtest_writel(qts, MBOX0(4 + k / 2) + MSG((k % 2) * 2 + 1),
                     0xffffff03);
        echo_taken(qts, k, 1);
        c7x_dev_resets(qts, dev[k], 0);
        c7x_dev_set(qts, dev[k], 0);
        echo_stays(qts, k, 1);
        /* the MMA device alone: its shared LPSC powers the core */
        c7x_dev_set(qts, mma[k], 2);
        echo_taken(qts, k, 1);
        c7x_dev_set(qts, mma[k], 0);
        echo_stays(qts, k, 1);
        /* a PSC write turns off a core TISCI turned on */
        c7x_dev_set(qts, dev[k], 2);
        echo_taken(qts, k, 1);
        psc_go(qts, pd[k], lpsc[k], 0);
        echo_stays(qts, k, 1);
        c7x_dev_set(qts, dev[k], 0);
        psc_go(qts, pd[k], lpsc[k], 3);
        echo_taken(qts, k, 1);
        psc_go(qts, pd[k], lpsc[k], 0);
    }
    qtest_quit(qts);
}

static void test_tisci(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint8_t req[TISCI_MSG_BYTES], resp[TISCI_MSG_BYTES];

    for (uint8_t p = 0x30; p <= 0x33; p++) {
        memset(req, 0, sizeof(req));
        stw_le_p(req, 0xc000); /* PROC_REQUEST */
        req[8] = p;
        g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
        memset(req, 0, sizeof(req));
        stw_le_p(req, 0xc100); /* SET_CONFIG, boot vector 0xa8e00000 */
        req[8] = p;
        stl_le_p(&req[9], 0xa8e00000 + (p - 0x30) * 0x1000000);
        g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
        memset(req, 0, sizeof(req));
        stw_le_p(req, 0xc400); /* GET_STATUS */
        req[8] = p;
        g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
        g_assert_cmphex(resp[8], ==, p);
        g_assert_cmphex(ldl_le_p(&resp[25]) & 0x2, ==, 0x2);
    }
    qtest_quit(qts);
}

/* A request from host @host on main proxy thread @tx, answered on @rx. */
static uint32_t xfer_on(QTestState *qts, uint8_t host, int tx, int rx,
                        uint8_t *req, uint8_t *resp)
{
    static uint8_t seq = 0x80;

    req[2] = host;
    req[3] = ++seq;
    stl_le_p(&req[4], 1U << 1); /* AOP */
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        qtest_writel(qts, TISCI_SP_TARGET(tx) + 4 + 4 * i,
                     ldl_le_p(&req[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, TISCI_SP_RT(rx)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, TISCI_SP_RT(rx)) & 0xff, >, 0);
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        stl_le_p(&resp[4 * i],
                 qtest_readl(qts, TISCI_SP_TARGET(rx) + 4 + 4 * i));
    }
    g_assert_cmpuint(resp[3], ==, req[3]);
    return ldl_le_p(&resp[4]);
}

/* Host 12 (A72_2, Linux) on 13/11 or host 35 (MAIN_0_R5_0) on 87/86. */
static bool proc_msg(QTestState *qts, bool r5host, uint16_t type,
                     uint8_t id, const uint32_t *w, int nw, uint8_t *resp)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, r[TISCI_MSG_BYTES];

    stw_le_p(req, type);
    req[8] = id;
    for (int i = 0; i < nw; i++) {
        stl_le_p(&req[9 + 4 * i], w[i]);
    }
    return (r5host ? xfer_on(qts, 35, 87, 86, req, resp ? resp : r)
                   : tisci_xfer(qts, req, resp ? resp : r)) & TISCI_ACK;
}

static bool set_config(QTestState *qts, bool r5host, uint8_t id,
                       uint32_t bv, uint32_t set, uint32_t clr)
{
    uint32_t w[4] = { bv, 0, set, clr };

    return proc_msg(qts, r5host, 0xc100, id, w, 4, NULL);
}

static void get_status(QTestState *qts, uint8_t id, uint32_t *bv,
                       uint32_t *cfg, uint32_t *ctrl, uint32_t *sts)
{
    uint8_t resp[TISCI_MSG_BYTES];

    g_assert_true(proc_msg(qts, false, 0xc400, id, NULL, 0, resp));
    g_assert_cmphex(resp[8], ==, id);
    g_assert_cmphex(ldl_le_p(&resp[13]), ==, 0); /* bootvector_hi */
    *bv = ldl_le_p(&resp[9]);
    *cfg = ldl_le_p(&resp[17]);
    *ctrl = ldl_le_p(&resp[21]);
    *sts = ldl_le_p(&resp[25]);
}

/*
 * The stored processor state (TISCI PROC_BOOT.html, ti-dmsc-proc.c):
 * owner from REQUEST/RELEASE/HANDOVER, boot vector and config_flags_1
 * from SET_CONFIG (bits 6:0 of the boot vector set: NAK), no control
 * flags (SET_CTRL ACKed, nothing stored), status WFI; a power-on reset
 * clears it.
 */
static void test_proc_state(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint32_t bv, cfg, ctrl, sts;
    uint32_t w[5];

    /* Free at power-on: zero, WFI. */
    get_status(qts, 0x31, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(bv, ==, 0);
    g_assert_cmphex(cfg, ==, 0);
    g_assert_cmphex(ctrl, ==, 0);
    g_assert_cmphex(sts, ==, 0x2);
    /* SET_CONFIG of a free core: "not requested". */
    g_assert_false(set_config(qts, false, 0x31, 0xa9e00000, 0, 0));

    g_assert_true(proc_msg(qts, false, 0xc000, 0x31, NULL, 0, NULL));
    g_assert_true(set_config(qts, false, 0x31, 0xa9e00000, 0x23, 0));
    get_status(qts, 0x31, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(bv, ==, 0xa9e00000);
    g_assert_cmphex(cfg, ==, 0x23);
    g_assert_cmphex(ctrl, ==, 0);
    g_assert_cmphex(sts, ==, 0x2);
    /* Set and clear: bits 1:0 cleared, bit 6 set. */
    g_assert_true(set_config(qts, false, 0x31, 0xa9e00000, 0x44, 0x23));
    get_status(qts, 0x31, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(cfg, ==, 0x44);
    /* A latency outside the valid values (pipeline 1-5, access 2-5): NAK */
    g_assert_false(set_config(qts, false, 0x31, 0xa9e00000, 0x03, 0));
    g_assert_false(set_config(qts, false, 0x31, 0xa9e00000, 0, 0x40));
    /* GEN_IGN_BOOTVECTOR (clear bit 28): the vector stays */
    g_assert_true(set_config(qts, false, 0x31, 0xdead0000, 0, 1u << 28));
    get_status(qts, 0x31, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(bv, ==, 0xa9e00000);
    g_assert_cmphex(cfg, ==, 0x44);
    /* Bits 6:0 of the boot vector: NAK, nothing stored. */
    g_assert_false(set_config(qts, false, 0x31, 0xa9e00040, 0x1, 0x4));
    get_status(qts, 0x31, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(bv, ==, 0xa9e00000);
    g_assert_cmphex(cfg, ==, 0x44);
    /* SET_CTRL: ACKed, the C7x has no control flags. */
    w[0] = 0x1;
    w[1] = 0;
    g_assert_true(proc_msg(qts, false, 0xc101, 0x31, w, 2, NULL));
    get_status(qts, 0x31, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(ctrl, ==, 0);
    /* WAIT_PROC_BOOT_STATUS for WFI set: met at once. */
    w[0] = 0x00000101;  /* one iteration, one match, no delays */
    w[1] = 0x2;
    w[2] = 0;
    w[3] = 0;
    w[4] = 0;
    g_assert_true(proc_msg(qts, false, 0xc401, 0x31, w, 5, NULL));
    w[3] = 0x2; /* clr_all WFI: not met */
    g_assert_false(proc_msg(qts, false, 0xc401, 0x31, w, 5, NULL));

    /* Another host: refused while host 12 owns it. */
    g_assert_false(proc_msg(qts, true, 0xc000, 0x31, NULL, 0, NULL));
    g_assert_false(set_config(qts, true, 0x31, 0xaae00000, 0, 0));
    g_assert_false(proc_msg(qts, true, 0xc001, 0x31, NULL, 0, NULL));

    /* RELEASE by the owner; a second one is refused. */
    g_assert_true(proc_msg(qts, false, 0xc001, 0x31, NULL, 0, NULL));
    g_assert_false(proc_msg(qts, false, 0xc001, 0x31, NULL, 0, NULL));
    get_status(qts, 0x31, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(bv, ==, 0xa9e00000); /* kept across the release */

    /* HANDOVER 0x32 to host 35: host 12 loses it, host 35 has it. */
    g_assert_true(proc_msg(qts, false, 0xc000, 0x32, NULL, 0, NULL));
    w[0] = 35;
    g_assert_false(proc_msg(qts, true, 0xc005, 0x32, w, 1, NULL));
    g_assert_true(proc_msg(qts, false, 0xc005, 0x32, w, 1, NULL));
    g_assert_false(set_config(qts, false, 0x32, 0xaae00000, 0, 0));
    g_assert_true(set_config(qts, true, 0x32, 0xaae00000, 0x25, 0));
    get_status(qts, 0x32, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(bv, ==, 0xaae00000);
    g_assert_cmphex(cfg, ==, 0x25);

    /* A power-on reset: free and zero again. */
    qtest_system_reset(qts);
    get_status(qts, 0x32, &bv, &cfg, &ctrl, &sts);
    g_assert_cmphex(bv, ==, 0);
    g_assert_cmphex(cfg, ==, 0);
    g_assert_true(proc_msg(qts, false, 0xc000, 0x32, NULL, 0, NULL));
    qtest_quit(qts);
}

/*
 * rpmsg: the qtest plays TI's Linux 11.02.18 (remoteproc_virtio.c,
 * virtio_rpmsg_bus.c) against the stand-in: a loaded resource table at the
 * start of the image carveout (0xa8100000 + 16 MB k, as TI links
 * ipc_echo_test_c7x_{k+1}), vrings of 256 buffers, align 4 KB, in the
 * DMA pool (0xa8000000 + 16 MB k), 512-byte buffers.
 */
#define RSC(k)          (0xa8100000ULL + (k) * 0x1000000ULL)
#define POOL(k)         (0xa8000000ULL + (k) * 0x1000000ULL)
#define VR_NUM          256
#define RXV(k)          POOL(k)
#define TXV(k)          (POOL(k) + 0x4000)
#define AVAIL(v)        ((v) + 16 * VR_NUM)
#define USED(v)         ((v) + 0x2000)
#define RXBUF(k, i)     (POOL(k) + 0x10000 + 512 * (i))
#define TXBUF(k, i)     (POOL(k) + 0x30000 + 512 * (i))

static void rsc_write_at(QTestState *qts, uint64_t t, uint64_t rxv,
                         uint64_t txv, uint8_t status)
{
    uint64_t v = t + 0x18;
    static const uint32_t rx_id = 0, tx_id = 1;

    qtest_writel(qts, t, 1);            /* ver */
    qtest_writel(qts, t + 4, 1);        /* num */
    qtest_writel(qts, t + 8, 0);
    qtest_writel(qts, t + 12, 0);
    qtest_writel(qts, t + 16, 0x18);    /* offset[0] */
    qtest_writel(qts, v, 3);            /* RSC_VDEV */
    qtest_writel(qts, v + 4, 7);        /* VIRTIO_ID_RPMSG */
    qtest_writel(qts, v + 12, 1);       /* dfeatures VIRTIO_RPMSG_F_NS */
    qtest_writeb(qts, v + 24, status);
    qtest_writeb(qts, v + 25, 2);       /* num_of_vrings */
    for (int j = 0; j < 2; j++) {
        uint64_t r = v + 28 + 20 * j;

        qtest_writel(qts, r, status ? (j ? txv : rxv) : 0xffffffff);
        qtest_writel(qts, r + 4, 0x1000);
        qtest_writel(qts, r + 8, VR_NUM);
        qtest_writel(qts, r + 12, j ? tx_id : rx_id);
    }
}

static void rsc_write(QTestState *qts, int k, uint8_t status)
{
    rsc_write_at(qts, RSC(k), RXV(k), TXV(k), status);
}

/* Linux adds buffer @i of @bufs at avail position @pos of vring @v */
static void vr_add(QTestState *qts, uint64_t v, int pos, uint64_t buf,
                   uint32_t len)
{
    qtest_writeq(qts, v + 16 * pos, buf);
    qtest_writel(qts, v + 16 * pos + 8, len);
    qtest_writew(qts, v + 16 * pos + 12, 0);
    qtest_writew(qts, AVAIL(v) + 4 + 2 * pos, pos);
    qtest_writew(qts, AVAIL(v) + 2, pos + 1);
}

static void check_msg(QTestState *qts, uint64_t buf, uint32_t src,
                      uint32_t dst, const void *data, uint16_t len)
{
    uint8_t got[512];

    g_assert_cmpuint(len, <=, sizeof(got));
    g_assert_cmpuint(qtest_readl(qts, buf), ==, src);
    g_assert_cmpuint(qtest_readl(qts, buf + 4), ==, dst);
    g_assert_cmpuint(qtest_readw(qts, buf + 12), ==, len);
    g_assert_cmpuint(qtest_readw(qts, buf + 14), ==, 0);
    qtest_memread(qts, buf + 16, got, len);
    g_assert(memcmp(got, data, len) == 0);
}

static void check_ns(QTestState *qts, uint64_t buf, const char *name,
                     uint32_t ept)
{
    uint8_t m[40] = { 0 };

    strcpy((char *)m, name);
    m[32] = ept;
    check_msg(qts, buf, 53, 53, m, sizeof(m));
}

static void test_rpmsg(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    static const char hello[] = "hello there 1!";

    for (int k = 0; k < 4; k++) {
        uint64_t mb = MBOX0(4 + k / 2);
        int tx = (k % 2) * 2 + 1, rx = (k % 2) * 2;

        c7x_set_device(qts, k, true);
        /* loaded, not yet DRIVER_OK: the firmware waits */
        rsc_write(qts, k, 0);
        qtest_writel(qts, mb + MSG(tx), 0);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);

        /* rpmsg_probe(): rx buffers, DRIVER_OK, kick of vring 0 */
        rsc_write(qts, k, 7);
        vr_add(qts, RXV(k), 0, RXBUF(k, 0), 512);
        vr_add(qts, RXV(k), 1, RXBUF(k, 1), 512);
        qtest_writel(qts, mb + MSG(tx), 0);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 1);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0);
        g_assert_cmpuint(qtest_readw(qts, USED(RXV(k)) + 2), ==, 2);
        g_assert_cmpuint(qtest_readl(qts, USED(RXV(k)) + 4), ==, 0);
        g_assert_cmpuint(qtest_readl(qts, USED(RXV(k)) + 8), ==, 56);
        g_assert_cmpuint(qtest_readl(qts, USED(RXV(k)) + 12), ==, 1);
        check_ns(qts, RXBUF(k, 0), "ti.ipc4.ping-pong", 13);
        check_ns(qts, RXBUF(k, 1), "rpmsg_chrdev", 14);

        /* a message to rpmsg_chrdev; no rx buffer left: it waits */
        qtest_writel(qts, TXBUF(k, 0), 1024);
        qtest_writel(qts, TXBUF(k, 0) + 4, 14);
        qtest_writel(qts, TXBUF(k, 0) + 8, 0);
        qtest_writel(qts, TXBUF(k, 0) + 12, sizeof(hello));
        qtest_memwrite(qts, TXBUF(k, 0) + 16, hello, sizeof(hello));
        vr_add(qts, TXV(k), 0, TXBUF(k, 0), 16 + sizeof(hello));
        qtest_writel(qts, mb + MSG(tx), 1);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
        g_assert_cmpuint(qtest_readw(qts, USED(TXV(k)) + 2), ==, 0);

        /* Linux gives a buffer back and kicks: the echo, both kicks */
        vr_add(qts, RXV(k), 2, RXBUF(k, 2), 512);
        qtest_writel(qts, mb + MSG(tx), 0);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 2);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 1);
        g_assert_cmpuint(qtest_readw(qts, USED(RXV(k)) + 2), ==, 3);
        g_assert_cmpuint(qtest_readl(qts, USED(RXV(k)) + 24), ==,
                         16 + sizeof(hello));
        g_assert_cmpuint(qtest_readw(qts, USED(TXV(k)) + 2), ==, 1);
        check_msg(qts, RXBUF(k, 2), 14, 1024, hello, sizeof(hello));

        /* to the ping-pong endpoint, tx interrupts off: one kick only */
        qtest_writew(qts, AVAIL(TXV(k)), 1);    /* NO_INTERRUPT */
        qtest_writel(qts, TXBUF(k, 1), 1025);
        qtest_writel(qts, TXBUF(k, 1) + 4, 13);
        qtest_writel(qts, TXBUF(k, 1) + 12, 4);
        qtest_memwrite(qts, TXBUF(k, 1) + 16, "ping", 4);
        vr_add(qts, TXV(k), 1, TXBUF(k, 1), 512);
        vr_add(qts, RXV(k), 3, RXBUF(k, 3), 512);
        qtest_writel(qts, mb + MSG(tx), 1);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 1);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0);
        check_msg(qts, RXBUF(k, 3), 13, 1025, "ping", 4);

        /* to no endpoint: taken, dropped, nothing back */
        qtest_writel(qts, TXBUF(k, 2), 1026);
        qtest_writel(qts, TXBUF(k, 2) + 4, 99);
        qtest_writel(qts, TXBUF(k, 2) + 12, 4);
        vr_add(qts, TXV(k), 2, TXBUF(k, 2), 512);
        vr_add(qts, RXV(k), 4, RXBUF(k, 4), 512);
        qtest_writel(qts, mb + MSG(tx), 1);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
        g_assert_cmpuint(qtest_readw(qts, USED(TXV(k)) + 2), ==, 3);
        g_assert_cmpuint(qtest_readw(qts, USED(RXV(k)) + 2), ==, 4);

        /* stop (SHUTDOWN_ACK, off), new vrings, start: announced again */
        qtest_writel(qts, mb + MSG(tx), 0xffffff14);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0xffffff15);
        c7x_set_device(qts, k, false);
        c7x_set_device(qts, k, true);
        qtest_memset(qts, POOL(k), 0, 0x8000);
        rsc_write(qts, k, 7);
        vr_add(qts, RXV(k), 0, RXBUF(k, 5), 512);
        vr_add(qts, RXV(k), 1, RXBUF(k, 6), 512);
        qtest_writel(qts, mb + MSG(tx), 0);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0);
        g_assert_cmpuint(qtest_readw(qts, USED(RXV(k)) + 2), ==, 2);
        check_ns(qts, RXBUF(k, 6), "rpmsg_chrdev", 14);
    }
    qtest_quit(qts);

    /* the stand-in off: a kick gets nothing */
    qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                     "-global ti-j784s4-c7x.rpmsg=off");
    c7x_set_device(qts, 0, true);
    rsc_write(qts, 0, 7);
    vr_add(qts, RXV(0), 0, RXBUF(0, 0), 512);
    qtest_writel(qts, MBOX0(4) + MSG(1), 0);
    g_assert_cmpuint(qtest_readl(qts, MBOX0(4) + MSGSTATUS(0)), ==, 0);
    g_assert_cmpuint(qtest_readw(qts, USED(RXV(0)) + 2), ==, 0);
    qtest_quit(qts);
}

/*
 * rpmsg-vision: an image that holds TI vision_apps' "IPC: HLOS is ready"
 * string, its resource table where TI links it for the vision-apps dtbo
 * (0xb2100000 + 32 MB k), vrings in that DT's DMA pool (0xb2000000 + 32 MB
 * k): "rpmsg_chrdev" at 13 and 21 announced, a message to 13 taken and
 * not answered.
 */
#define VRSC(k)         (0xb2100000ULL + (k) * 0x2000000ULL)
#define VPOOL(k)        (0xb2000000ULL + (k) * 0x2000000ULL)

static void test_rpmsg_vision(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    static const char sig[] = "IPC: HLOS is ready !!!";

    for (int k = 0; k < 4; k++) {
        uint64_t mb = MBOX0(4 + k / 2), rxv = VPOOL(k), txv = rxv + 0x4000;
        uint64_t rb = rxv + 0x10000, tb = rxv + 0x30000;
        int tx = (k % 2) * 2 + 1, rx = (k % 2) * 2;

        c7x_set_device(qts, k, true);
        qtest_memwrite(qts, VRSC(k) + 0x11a7335, sig, sizeof(sig));
        rsc_write_at(qts, VRSC(k), rxv, txv, 7);
        for (int i = 0; i < 6; i++) {
            vr_add(qts, rxv, i, rb + 512 * i, 512);
        }
        qtest_writel(qts, mb + MSG(tx), 0);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0);
        g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 4);
        check_ns(qts, rb, "rpmsg_chrdev", 13);
        check_ns(qts, rb + 512, "rpmsg_chrdev", 21);
        check_ns(qts, rb + 1024, "rpmsg_chrdev", 112);
        check_ns(qts, rb + 1536, "ti.ipc4.ping-pong", 14);

        /* a TIOVX notify to 13: taken, not answered */
        qtest_writel(qts, tb, 1024);
        qtest_writel(qts, tb + 4, 13);
        qtest_writel(qts, tb + 12, 4);
        vr_add(qts, txv, 0, tb, 512);
        qtest_writel(qts, mb + MSG(tx), 1);
        g_assert_cmpuint(qtest_readw(qts, USED(txv) + 2), ==, 1);
        g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 4);
        g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 1);
        g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 1);

        /* the echo test's RecvTask at 14: "ping 3" -> "pong 3" + NUL */
        qtest_writel(qts, tb + 512, 1025);
        qtest_writel(qts, tb + 512 + 4, 14);
        qtest_writel(qts, tb + 512 + 12, 6);
        qtest_memwrite(qts, tb + 512 + 16, "ping 3", 6);
        vr_add(qts, txv, 1, tb + 512, 512);
        qtest_writel(qts, mb + MSG(tx), 1);
        g_assert_cmpuint(qtest_readw(qts, USED(txv) + 2), ==, 2);
        g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 5);
        check_msg(qts, rb + 2048, 14, 1025, "pong 3", 7);
    }
    qtest_quit(qts);
}

/*
 * mock: the C7x mock link (the mock protocol, see
 * docs/j784s4/blocks/c7x/model.md) over a
 * socket chardev; the test plays both TI's Linux (vrings, mailbox, TISCI)
 * and the Python side (frames), on C71SS1, which the client claims.
 */
static int mock_fd;
static uint8_t mock_core = 1;   /* the core MEM_READ goes out on */
#define C7XM_BIG        (8 + 65536)

static void mock_send(uint16_t type, uint8_t core, const void *p,
                      uint32_t n)
{
    uint8_t h[8];

    stl_le_p(h, 4 + n);
    stw_le_p(h + 4, type);
    h[6] = core;
    h[7] = 0;
    g_assert_cmpint(write(mock_fd, h, 8), ==, 8);
    if (n) {
        g_assert_cmpint(write(mock_fd, p, n), ==, n);
    }
}

static void mock_read_all(void *buf, size_t n)
{
    size_t got = 0;

    while (got < n) {
        ssize_t r = read(mock_fd, (uint8_t *)buf + got, n - got);

        g_assert_cmpint(r, >, 0);
        got += r;
    }
}

/* the next frame: its type, core in *core, payload in p (length back) */
static uint16_t mock_recv(uint8_t *core, uint8_t *p, uint32_t *n)
{
    uint8_t h[8];

    mock_read_all(h, 8);
    *n = ldl_le_p(h) - 4;
    g_assert_cmpuint(*n, <=, 4096);
    mock_read_all(p, *n);
    *core = h[6];
    return lduw_le_p(h + 4);
}

/* MEM_READ as a barrier: everything sent before it has been handled */
static uint32_t mock_mem_read(uint64_t addr, uint32_t len, uint8_t *out)
{
    static uint32_t tag;
    uint8_t q[16], p[4096], core;
    uint32_t n;

    stl_le_p(q, ++tag);
    stq_le_p(q + 4, addr);
    stl_le_p(q + 12, len);
    mock_send(6, mock_core, q, 16);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 7);   /* MEM_DATA */
    g_assert_cmpuint(ldl_le_p(p), ==, tag);
    if (out && !ldl_le_p(p + 4)) {
        memcpy(out, p + 8, len);
    }
    return ldl_le_p(p + 4);
}

static void test_mock(void)
{
    g_autofree char *dir = g_dir_make_tmp("c7xmock-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/c7x.sock", dir);
    g_autofree char *args = g_strdup_printf(
        "-machine j784s4-evm,offscope-alarm=off "
        "-chardev socket,id=c7xm,path=%s,server=on,"
        "wait=off -global ti-j784s4-c7x.mock=c7xm", path);
    QTestState *qts = qtest_init(args);
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    uint8_t p[4096], q[64], core, req[TISCI_MSG_BYTES], resp[TISCI_MSG_BYTES];
    uint32_t n;
    const int k = 1, tx = 3, rx = 2;
    uint64_t mb = MBOX0(4), rxv = RXV(k), txv = TXV(k);

    pstrcpy(sa.sun_path, sizeof(sa.sun_path), path);
    mock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    g_assert_cmpint(connect(mock_fd, (struct sockaddr *)&sa, sizeof(sa)),
                    ==, 0);
    /*
     * QEMU's HELLO: version 2 (down to 1), 4 cores, caps KICKS|CTRL; ours
     * is a version-1 client (version 1's frames only), claims C71SS1
     */
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 1);
    g_assert_cmpuint(lduw_le_p(p), ==, 2);
    g_assert_cmpuint(lduw_le_p(p + 2), ==, 4);
    g_assert_cmpuint(lduw_le_p(p + 4), ==, 1);
    g_assert_cmpuint(lduw_le_p(p + 6), ==, 3);
    memset(q, 0, 8);
    stw_le_p(q, 1);
    stl_le_p(q + 4, 1u << k);
    mock_send(1, 0xff, q, 8);
    g_assert_cmpuint(mock_mem_read(RSC(k), 4, NULL), ==, 0);

    /* TISCI SET_DEVICE ON of device 33 (C71SS1): STARTED, boot vector */
    memset(req, 0, sizeof(req));
    stw_le_p(req, 0xc000);
    req[8] = 0x31;
    g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
    memset(req, 0, sizeof(req));
    stw_le_p(req, 0xc100);
    req[8] = 0x31;
    stl_le_p(&req[9], 0xa9e00000);
    g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
    memset(req, 0, sizeof(req));
    stw_le_p(req, 0x0200);
    stl_le_p(&req[8], 33);
    req[16] = 2;                        /* ON */
    g_assert_true(tisci_xfer(qts, req, resp) & TISCI_ACK);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);   /* STATE */
    g_assert_cmpuint(core, ==, k);
    g_assert_cmpuint(n, ==, 48);                        /* version 1 */
    g_assert_cmpuint(ldl_le_p(p), ==, 1);               /* STARTED */
    g_assert_cmphex(ldq_le_p(p + 40), ==, 0xa9e00000);

    /* an announcement before the vrings exist waits for them */
    memset(q, 0, sizeof(q));
    stl_le_p(q, 14);
    strcpy((char *)q + 8, "rpmsg_chrdev");
    mock_send(3, k, q, 8 + 12);
    g_assert_cmpuint(mock_mem_read(RSC(k), 4, NULL), ==, 0);

    /* rpmsg_probe(): VDEV_READY to the client, the NS into vring 0 */
    rsc_write(qts, k, 7);
    vr_add(qts, rxv, 0, RXBUF(k, 0), 512);
    vr_add(qts, rxv, 1, RXBUF(k, 1), 512);
    qtest_writel(qts, mb + MSG(tx), 0);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);
    g_assert_cmpuint(ldl_le_p(p), ==, 4);               /* VDEV_READY */
    g_assert_cmpuint(ldl_le_p(p + 4), ==, VR_NUM);
    g_assert_cmphex(ldq_le_p(p + 8), ==, RSC(k));
    g_assert_cmphex(ldq_le_p(p + 16), ==, rxv);
    g_assert_cmphex(ldq_le_p(p + 24), ==, txv);
    g_assert_cmpuint(ldl_le_p(p + 36), ==, 1);          /* tx notify id */
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 1);
    check_ns(qts, RXBUF(k, 0), "rpmsg_chrdev", 14);
    g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0);

    /* Linux -> C7x: a TO_C7X frame, the buffer given back */
    qtest_writel(qts, TXBUF(k, 0), 1024);
    qtest_writel(qts, TXBUF(k, 0) + 4, 14);
    qtest_writel(qts, TXBUF(k, 0) + 12, 5);
    qtest_memwrite(qts, TXBUF(k, 0) + 16, "hello", 5);
    vr_add(qts, txv, 0, TXBUF(k, 0), 512);
    qtest_writel(qts, mb + MSG(tx), 1);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 4);   /* TO_C7X */
    g_assert_cmpuint(core, ==, k);
    g_assert_cmpuint(ldl_le_p(p), ==, 1024);
    g_assert_cmpuint(ldl_le_p(p + 4), ==, 14);
    g_assert_cmpuint(lduw_le_p(p + 8), ==, 5);
    g_assert_cmpuint(n, ==, 12 + 5);
    g_assert(memcmp(p + 12, "hello", 5) == 0);
    g_assert_cmpuint(qtest_readw(qts, USED(txv) + 2), ==, 1);
    g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 1);

    /* C7x -> Linux: FROM_C7X into vring 0, kicked */
    stl_le_p(q, 14);
    stl_le_p(q + 4, 1024);
    memcpy(q + 8, "olleh", 5);
    mock_send(5, k, q, 13);
    g_assert_cmpuint(mock_mem_read(RSC(k), 4, NULL), ==, 0);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 2);
    check_msg(qts, RXBUF(k, 1), 14, 1024, "olleh", 5);
    g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0);

    /* shared memory: write, read back; MMIO refused (status 2) */
    stl_le_p(q, 99);
    stq_le_p(q + 4, POOL(k) + 0x80000);
    stl_le_p(q + 12, 0xc7c7c7c7);
    mock_send(8, k, q, 16);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 7);
    g_assert_cmpuint(ldl_le_p(p), ==, 99);
    g_assert_cmpuint(ldl_le_p(p + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, POOL(k) + 0x80000), ==, 0xc7c7c7c7);
    g_assert_cmpuint(mock_mem_read(RSC(k), 4, q), ==, 0);
    g_assert_cmpuint(ldl_le_p(q), ==, 1);               /* table ver */
    g_assert_cmpuint(mock_mem_read(0x31f84000, 4, NULL), ==, 2);

    /* a raw mailbox word to the A72 */
    stl_le_p(q, 0xffffff02);
    mock_send(10, k, q, 4);
    g_assert_cmpuint(mock_mem_read(RSC(k), 4, NULL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0xffffff02);

    /* a core not claimed: ERROR 2; it still answers by itself */
    mock_send(5, 0, q, 13);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 11);
    g_assert_cmpuint(ldl_le_p(p), ==, 2);

    /* SHUTDOWN: still acked by QEMU; SHUTDOWN state and the word told */
    qtest_writel(qts, mb + MSG(tx), 0xffffff14);
    g_assert_cmphex(qtest_readl(qts, mb + MSG(rx)), ==, 0xffffff15);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);
    g_assert_cmpuint(ldl_le_p(p), ==, 3);               /* SHUTDOWN */
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 9);   /* MBOX_TO_C7X */
    g_assert_cmphex((uint32_t)ldl_le_p(p), ==, 0xffffff14);
    g_assert_cmphex((uint32_t)ldl_le_p(p + 4), ==, 0xffffff15);

    close(mock_fd);
    qtest_quit(qts);
    unlink(path);
    rmdir(dir);
}

/*
 * mock-v2: version 2 of the mock protocol (see
 * docs/j784s4/blocks/c7x/model.md) on C71SS2
 * (mailbox0_cluster5, A72 writes queue 1, reads queue 0): a client that
 * attaches to a running core learns its state and the endpoints the
 * stand-in announced (ATTACHED, EPT); KICKS reports vring kicks; CTRL
 * leaves the control words to the client; a client that leaves after
 * announcing leaves the core silent until its next boot, and a control
 * word it still had to answer is answered by QEMU; a client that does not
 * read never blocks QEMU (frames dropped, DROPPED); migration is refused
 * while a client may attach; all four cores report STARTED.
 */
static uint8_t big[C7XM_BIG];

static uint16_t mock_recv_big(uint8_t *core, uint32_t *n)
{
    uint8_t h[8];

    mock_read_all(h, 8);
    *n = ldl_le_p(h) - 4;
    g_assert_cmpuint(*n, <=, sizeof(big));
    mock_read_all(big, *n);
    *core = h[6];
    return lduw_le_p(h + 4);
}

static void mock_connect(const char *path, uint16_t version, uint16_t caps,
                         uint32_t mask)
{
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    uint8_t p[64], q[8], core;
    uint32_t n;

    pstrcpy(sa.sun_path, sizeof(sa.sun_path), path);
    mock_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    g_assert_cmpint(connect(mock_fd, (struct sockaddr *)&sa, sizeof(sa)),
                    ==, 0);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 1);
    g_assert_cmpuint(lduw_le_p(p), ==, 2);
    stw_le_p(q, version);
    stw_le_p(q + 2, caps);
    stl_le_p(q + 4, mask);
    mock_send(1, 0xff, q, 8);
}

/* the A72's queue @rx of @mb: the next word, or -1 if none comes */
static int64_t a72_word(QTestState *qts, uint64_t mb, int rx)
{
    for (int i = 0; i < 2000; i++) {
        if (qtest_readl(qts, mb + MSGSTATUS(rx))) {
            return qtest_readl(qts, mb + MSG(rx));
        }
        g_usleep(1000);
    }
    return -1;
}

static void linux_send(QTestState *qts, uint64_t txv, int pos, uint64_t buf,
                       uint32_t src, uint32_t dst, const char *text)
{
    qtest_writel(qts, buf, src);
    qtest_writel(qts, buf + 4, dst);
    qtest_writel(qts, buf + 8, 0);
    qtest_writel(qts, buf + 12, strlen(text));
    qtest_memwrite(qts, buf + 16, text, strlen(text));
    vr_add(qts, txv, pos, buf, 512);
}

static void test_mock_v2(void)
{
    g_autofree char *dir = g_dir_make_tmp("c7xmock-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/c7x.sock", dir);
    g_autofree char *args = g_strdup_printf(
        "-machine j784s4-evm,offscope-alarm=off "
        "-chardev socket,id=c7xm,path=%s,server=on,"
        "wait=off -global ti-j784s4-c7x.mock=c7xm "
        "-global ti-j784s4-c7x.echo-reply=on", path);
    QTestState *qts = qtest_init(args);
    uint8_t p[4096], q[64], core;
    uint32_t n, got, dropped;
    const int k = 2, tx = 1, rx = 0;
    uint64_t mb = MBOX0(5), rxv = RXV(k), txv = TXV(k);
    QDict *rsp;

    /* no client yet: the stand-in boots the core (two announcements) */
    mock_core = k;
    c7x_set_device(qts, k, true);
    rsc_write(qts, k, 7);
    for (int i = 0; i < 4; i++) {
        vr_add(qts, rxv, i, RXBUF(k, i), 512);
    }
    qtest_writel(qts, mb + MSG(tx), 0);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 2);

    /* a version-2 client with KICKS and CTRL attaches to the running core */
    mock_connect(path, 2, 3, 1u << k);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);
    g_assert_cmpuint(core, ==, k);
    g_assert_cmpuint(n, ==, 56);
    g_assert_cmpuint(ldl_le_p(p), ==, 5);               /* ATTACHED */
    g_assert_cmphex(ldq_le_p(p + 16), ==, rxv);
    g_assert_cmpuint(ldl_le_p(p + 48), ==, 3);          /* RUNNING|VDEV */
    g_assert_cmpuint(ldl_le_p(p + 52), ==, 2);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 12);  /* EPT */
    g_assert_cmpuint(ldl_le_p(p), ==, 13);
    g_assert_cmpuint(ldl_le_p(p + 4), ==, 1);           /* the stand-in's */
    g_assert_cmpstr((char *)p + 8, ==, "ti.ipc4.ping-pong");
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 12);
    g_assert_cmpuint(ldl_le_p(p), ==, 14);
    g_assert_cmpstr((char *)p + 8, ==, "rpmsg_chrdev");
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);
    g_assert_cmpuint(ldl_le_p(p), ==, 4);               /* VDEV_READY */

    /* KICKS: the kick, then the message */
    linux_send(qts, txv, 0, TXBUF(k, 0), 1024, 14, "hi");
    qtest_writel(qts, mb + MSG(tx), 1);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 9);   /* MBOX_TO_C7X */
    g_assert_cmphex((uint32_t)ldl_le_p(p), ==, 1);
    g_assert_cmphex((uint32_t)ldl_le_p(p + 4), ==, 0);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 4);   /* TO_C7X */
    g_assert_cmpuint(ldl_le_p(p + 4), ==, 14);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 1);      /* tx buffer back */

    /* the client's own endpoint and a message from it */
    memset(q, 0, sizeof(q));
    stl_le_p(q, 30);
    strcpy((char *)q + 8, "my-ept");
    mock_send(3, k, q, 8 + 6);
    stl_le_p(q, 30);
    stl_le_p(q + 4, 1024);
    memcpy(q + 8, "yo", 2);
    mock_send(5, k, q, 10);
    g_assert_cmpuint(mock_mem_read(RSC(k), 4, NULL), ==, 0);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 4);
    check_msg(qts, RXBUF(k, 3), 30, 1024, "yo", 2);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0);

    /* CTRL: ECHO_REQUEST is the client's to answer */
    qtest_writel(qts, mb + MSG(tx), 0xffffff03);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 9);
    g_assert_cmphex((uint32_t)ldl_le_p(p), ==, 0xffffff03);
    g_assert_cmphex((uint32_t)ldl_le_p(p + 4), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
    stl_le_p(q, 0xffffff04);
    mock_send(10, k, q, 4);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0xffffff04);

    /*
     * the client leaves: control words are QEMU's again (an ECHO_REQUEST
     * sent before QEMU saw the close is answered when it does), the core
     * is silent until its next boot: a message is taken, nothing answers
     */
    close(mock_fd);
    qtest_writel(qts, mb + MSG(tx), 0xffffff03);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0xffffff04);
    linux_send(qts, txv, 1, TXBUF(k, 1), 1024, 30, "anyone?");
    qtest_writel(qts, mb + MSG(tx), 1);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 1);
    g_assert_cmpuint(qtest_readw(qts, USED(txv) + 2), ==, 2);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 4);

    /* stop, new vrings, start: the stand-in boots it again */
    qtest_writel(qts, mb + MSG(tx), 0xffffff14);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0xffffff15);
    c7x_set_device(qts, k, false);
    c7x_set_device(qts, k, true);
    qtest_memset(qts, POOL(k), 0, 0x8000);
    rsc_write(qts, k, 7);
    vr_add(qts, rxv, 0, RXBUF(k, 0), 512);
    vr_add(qts, rxv, 1, RXBUF(k, 1), 512);
    qtest_writel(qts, mb + MSG(tx), 0);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0);
    check_ns(qts, RXBUF(k, 0), "ti.ipc4.ping-pong", 13);

    /* CTRL: a SHUTDOWN the client does not answer is QEMU's when it goes */
    mock_connect(path, 2, 2, 1u << k);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);   /* ATTACHED */
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 12);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 12);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);   /* VDEV_READY */
    qtest_writel(qts, mb + MSG(tx), 0xffffff14);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);   /* SHUTDOWN */
    g_assert_cmpuint(ldl_le_p(p), ==, 3);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 9);
    g_assert_cmphex((uint32_t)ldl_le_p(p + 4), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, mb + MSGSTATUS(rx)), ==, 0);
    close(mock_fd);
    g_assert_cmpint(a72_word(qts, mb, rx), ==, 0xffffff15);

    /* a client that does not read: QEMU goes on, drops, says so */
    mock_connect(path, 2, 0, 0xf);
    for (int i = 0; i < 40; i++) {
        stl_le_p(q, 1000 + i);
        stq_le_p(q + 4, POOL(k));
        stl_le_p(q + 12, 65536);
        mock_send(6, k, q, 16);
    }
    for (int i = 0; i < 4; i++) {
        c7x_set_device(qts, i, true);   /* QEMU still answers the guest */
    }
    got = dropped = 0;
    while (got + dropped < 40) {
        uint16_t t = mock_recv_big(&core, &n);

        if (t == 7) {
            g_assert_cmpuint(ldl_le_p(big), >=, 1000 + got);
            g_assert_cmpuint(n, ==, 8 + 65536);
            got++;
        } else if (t == 13) {
            dropped += ldl_le_p(big);
        }
    }
    g_assert_cmpuint(got, >, 0);
    g_assert_cmpuint(dropped, >, 0);

    /* migration refused while the mock chardev is there */
    rsp = qtest_qmp(qts, "{ 'execute': 'migrate', 'arguments': "
                    "{ 'uri': 'exec:cat >/dev/null' } }");
    g_assert_true(qdict_haskey(rsp, "error"));
    g_assert_nonnull(strstr(qdict_get_str(qdict_get_qdict(rsp, "error"),
                                          "desc"), "C7x mock"));
    qobject_unref(rsp);

    close(mock_fd);
    mock_core = 1;
    qtest_quit(qts);
    unlink(path);
    rmdir(dir);
}

/*
 * The firmware's behaviours (properties fw, shutdown, suspend,
 * echo-reply; TI PDK 11.02.02.17 ipc_mailbox.c, ipc_testsetup.c), on
 * C71SS0 (mailbox0_cluster4, the A72 writes queue 1, reads queue 0).
 */
#define C0_MB           MBOX0(4)
#define C0_TX           1
#define C0_RX           0

static void drain(QTestState *qts, uint64_t mb, int rx)
{
    while (qtest_readl(qts, mb + MSGSTATUS(rx))) {
        qtest_readl(qts, mb + MSG(rx));
    }
}

/* the word the core answers @w with at once, -1 for none */
static int64_t ctrl(QTestState *qts, uint32_t w)
{
    qtest_writel(qts, C0_MB + MSG(C0_TX), w);
    if (!qtest_readl(qts, C0_MB + MSGSTATUS(C0_RX))) {
        return -1;
    }
    return qtest_readl(qts, C0_MB + MSG(C0_RX));
}

/*
 * TI's Linux starts C71SS0 and probes rpmsg: 16 rx buffers, kick 0; the
 * firmware announces 2 endpoints (ipc_echo_test) or 4 (vision_apps)
 */
static void boot0(QTestState *qts, int neps)
{
    c7x_set_device(qts, 0, true);
    rsc_write(qts, 0, 7);
    for (int i = 0; i < 16; i++) {
        vr_add(qts, RXV(0), i, RXBUF(0, i), 512);
    }
    qtest_writel(qts, C0_MB + MSG(C0_TX), 0);
    g_assert_cmpuint(qtest_readw(qts, USED(RXV(0)) + 2), ==, neps);
    drain(qts, C0_MB, C0_RX);
}

static void linux_msg(QTestState *qts, uint64_t txv, int pos, uint64_t buf,
                      uint32_t src, uint32_t dst, const void *d, uint16_t n)
{
    qtest_writel(qts, buf, src);
    qtest_writel(qts, buf + 4, dst);
    qtest_writel(qts, buf + 8, 0);
    qtest_writel(qts, buf + 12, n);
    qtest_memwrite(qts, buf + 16, d, n);
    vr_add(qts, txv, pos, buf, 512);
}

static QTestState *ctrl_init(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,offscope-alarm=off "
                                  "%s", extra);

    boot0(qts, strstr(extra, "vision-apps") ? 4 : 2);
    return qts;
}

static void test_ctrl_words(void)
{
    QTestState *qts = ctrl_init("");

    /*
     * ipc_echo_test (auto): SUSPEND_SYSTEM -> SUSPEND_ACK and it goes on;
     * SUSPEND_AUTO and ECHO_REQUEST are vring polls: taken, no answer
     */
    g_assert_cmphex(ctrl(qts, 0xffffff11), ==, 0xffffff12);
    g_assert_cmpint(ctrl(qts, 0xffffff10), ==, -1);
    g_assert_cmpint(ctrl(qts, 0xffffff03), ==, -1);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_TX)), ==, 0);
    linux_msg(qts, TXV(0), 0, TXBUF(0, 0), 1024, 14, "hi", 2);
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    check_msg(qts, RXBUF(0, 2), 14, 1024, "hi", 2);
    drain(qts, C0_MB, C0_RX);
    /* SHUTDOWN -> SHUTDOWN_ACK, then it reads nothing until a new boot */
    g_assert_cmphex(ctrl(qts, 0xffffff14), ==, 0xffffff15);
    g_assert_cmpint(ctrl(qts, 0xffffff11), ==, -1);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_TX)), ==, 1);
    c7x_set_device(qts, 0, false);
    c7x_set_device(qts, 0, true);       /* the held word read: an ACK */
    g_assert_cmphex(qtest_readl(qts, C0_MB + MSG(C0_RX)), ==, 0xffffff12);
    qtest_quit(qts);

    qts = ctrl_init("-global ti-j784s4-c7x.suspend=cancel "
                    "-global ti-j784s4-c7x.shutdown=none "
                    "-global ti-j784s4-c7x.echo-reply=on");
    g_assert_cmphex(ctrl(qts, 0xffffff11), ==, 0xffffff13);
    g_assert_cmphex(ctrl(qts, 0xffffff10), ==, 0xffffff13);
    g_assert_cmphex(ctrl(qts, 0xffffff03), ==, 0xffffff04);
    g_assert_cmpint(ctrl(qts, 0xffffff14), ==, -1);
    g_assert_cmphex(ctrl(qts, 0xffffff03), ==, 0xffffff04);  /* still on */
    qtest_quit(qts);

    qts = ctrl_init("-global ti-j784s4-c7x.suspend=ack");
    g_assert_cmphex(ctrl(qts, 0xffffff10), ==, 0xffffff12);
    g_assert_cmphex(ctrl(qts, 0xffffff11), ==, 0xffffff12);
    qtest_quit(qts);

    qts = ctrl_init("-global ti-j784s4-c7x.suspend=none");
    g_assert_cmpint(ctrl(qts, 0xffffff11), ==, -1);
    g_assert_cmphex(ctrl(qts, 0xffffff14), ==, 0xffffff15);
    qtest_quit(qts);

    /* vision_apps (forced): no rpMboxMsgFxn, nothing answered */
    qts = ctrl_init("-global ti-j784s4-c7x.fw=vision-apps");
    check_ns(qts, RXBUF(0, 1), "rpmsg_chrdev", 21);
    check_ns(qts, RXBUF(0, 2), "rpmsg_chrdev", 112);
    check_ns(qts, RXBUF(0, 3), "ti.ipc4.ping-pong", 14);
    g_assert_cmpint(ctrl(qts, 0xffffff14), ==, -1);
    g_assert_cmpint(ctrl(qts, 0xffffff11), ==, -1);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_TX)), ==, 0);
    qtest_quit(qts);
    qts = ctrl_init("-global ti-j784s4-c7x.fw=vision-apps "
                    "-global ti-j784s4-c7x.shutdown=ack");
    g_assert_cmphex(ctrl(qts, 0xffffff14), ==, 0xffffff15);
    qtest_quit(qts);
}

/* fw=none: a firmware without IPC reads no word, touches no vring */
static void test_fw_none(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-global ti-j784s4-c7x.fw=none");

    c7x_set_device(qts, 0, true);
    rsc_write(qts, 0, 7);
    vr_add(qts, RXV(0), 0, RXBUF(0, 0), 512);
    qtest_writel(qts, C0_MB + MSG(C0_TX), 0);
    qtest_writel(qts, C0_MB + MSG(C0_TX), 0xffffff14);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_TX)), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_RX)), ==, 0);
    g_assert_cmpuint(qtest_readw(qts, USED(RXV(0)) + 2), ==, 0);
    g_assert_cmphex(qtest_readl(qts, C0_MB + 0x108 + 0x10), ==, 0);
    qtest_quit(qts);
}

/* ipc_echo_test's RecvTask: "ping %d" -> "pong %d" + NUL, else echo */
static void test_ping_pong(void)
{
    QTestState *qts = ctrl_init("");
    uint8_t big[300], got[300];

    linux_msg(qts, TXV(0), 0, TXBUF(0, 0), 1024, 13, "ping 42", 7);
    linux_msg(qts, TXV(0), 1, TXBUF(0, 1), 1025, 14, "ping  -7", 8);
    linux_msg(qts, TXV(0), 2, TXBUF(0, 2), 1024, 13, "pingx", 5);
    for (int i = 0; i < sizeof(big); i++) {
        big[i] = 'a' + i % 26;
    }
    linux_msg(qts, TXV(0), 3, TXBUF(0, 3), 1024, 14, big, sizeof(big));
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(RXV(0)) + 2), ==, 6);
    check_msg(qts, RXBUF(0, 2), 13, 1024, "pong 42", 8);
    check_msg(qts, RXBUF(0, 3), 14, 1025, "pong -7", 8);
    check_msg(qts, RXBUF(0, 4), 13, 1024, "pingx", 5);
    g_assert_cmpuint(qtest_readw(qts, RXBUF(0, 5) + 12), ==, sizeof(big));
    qtest_memread(qts, RXBUF(0, 5) + 16, got, sizeof(got));
    g_assert(memcmp(got, big, sizeof(big)) == 0);
    qtest_quit(qts);
}

/*
 * vision_apps' remote service at 21 (TI app_remote_service.c l.215-420):
 * handshake, confirm, acks, NO_WAIT_ACK, a service without handler (-1),
 * rtos_test and TI's test service (remote-service-test).
 */
static void rs_msg(uint8_t *m, const char *name, uint32_t cmd,
                   uint32_t flags, uint32_t prm_size, int32_t status)
{
    memset(m, 0, 96);
    strcpy((char *)m, name);
    stl_le_p(m + 64, cmd);
    stl_le_p(m + 68, flags);
    stl_le_p(m + 72, prm_size);
    stl_le_p(m + 76, status);
}

static void test_remote_service(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-global ti-j784s4-c7x.remote-service-test=on");
    static const char sig[] = "IPC: HLOS is ready !!!";
    uint64_t rxv = VPOOL(0), txv = rxv + 0x4000;
    uint64_t rb = rxv + 0x10000, tb = rxv + 0x30000;
    uint8_t m[96], r[96];
    int t = 0;

    c7x_set_device(qts, 0, true);
    qtest_memwrite(qts, VRSC(0) + 0x2000, sig, sizeof(sig));
    rsc_write_at(qts, VRSC(0), rxv, txv, 7);
    for (int i = 0; i < 16; i++) {
        vr_add(qts, rxv, i, rb + 512 * i, 512);
    }
    qtest_writel(qts, C0_MB + MSG(C0_TX), 0);
    check_ns(qts, rb + 512, "rpmsg_chrdev", 21);
    check_ns(qts, rb + 1024, "rpmsg_chrdev", 112);
    check_ns(qts, rb + 1536, "ti.ipc4.ping-pong", 14);

    /* HANDSHAKE_REQUEST: the response (TX endpoint 112), then the ack */
    rs_msg(m, "rpmsg_chrdev", 0xDEAD0001, 0, 0, 0);
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 21, m, 80);
    t++;
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 6);
    rs_msg(r, "rpmsg_chrdev", 0xDEAD0002, 1, 0, 112);
    check_msg(qts, rb + 512 * 4, 21, 1030, r, 80);
    check_msg(qts, rb + 512 * 5, 21, 1030, m, 80);

    /* with NO_WAIT_ACK: the response only */
    rs_msg(m, "rpmsg_chrdev", 0xDEAD0001, 1, 0, 0);
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 21, m, 80);
    t++;
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 7);
    check_msg(qts, rb + 512 * 6, 21, 1030, r, 80);

    /* HANDSHAKE_CONFIRM: stored, acked */
    rs_msg(m, "rpmsg_chrdev", 0xDEAD0003, 0, 0, 1031);
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 21, m, 80);
    t++;
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 8);
    check_msg(qts, rb + 512 * 7, 21, 1030, m, 80);

    /* a service without a handler: status -1 in the ack */
    rs_msg(m, "com.ti.no_such_service", 7, 0, 4, 0);
    stl_le_p(m + 80, 41);
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 21, m, 84);
    t++;
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 9);
    stl_le_p(m + 76, -1);
    check_msg(qts, rb + 512 * 8, 21, 1030, m, 84);

    /* the same with NO_WAIT_ACK: taken, nothing back */
    rs_msg(m, "com.ti.no_such_service", 7, 1, 0, 0);
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 21, m, 80);
    t++;
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(txv) + 2), ==, t);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 9);

    /* TI's test service: cmd 0x1234 increments its u32; rtos_test 0 */
    rs_msg(m, "com.ti.remote_service_test", 0x1234, 0, 4, 5);
    stl_le_p(m + 80, 41);
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 21, m, 84);
    t++;
    rs_msg(r, "rtos_test", 0, 0, 8, 5);
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 21, r, 88);
    t++;
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 11);
    stl_le_p(m + 76, 0);
    stl_le_p(m + 80, 42);
    check_msg(qts, rb + 512 * 9, 21, 1030, m, 84);
    stl_le_p(r + 76, 0);
    check_msg(qts, rb + 512 * 10, 21, 1030, r, 88);

    /* to the TX endpoint: taken, unanswered */
    linux_msg(qts, txv, t, tb + 512 * t, 1030, 112, "x", 1);
    t++;
    qtest_writel(qts, C0_MB + MSG(C0_TX), 1);
    g_assert_cmpuint(qtest_readw(qts, USED(txv) + 2), ==, t);
    g_assert_cmpuint(qtest_readw(qts, USED(rxv) + 2), ==, 11);

    /* found by its string (auto): SHUTDOWN unanswered */
    drain(qts, C0_MB, C0_RX);
    g_assert_cmpint(ctrl(qts, 0xffffff14), ==, -1);
    qtest_quit(qts);
}

/*
 * crashed (run time) and crash-word: no word read (the queue fills at
 * 4), nothing answered, GET_STATUS without WFI, cleared by SET_DEVICE.
 */
static void set_crashed(QTestState *qts, int k, bool on, bool ok)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/c7x[%d]", k);
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                           "{ 'path': %s, 'property': 'crashed', "
                           "'value': %i } }", path, on);

    g_assert_cmpint(qdict_haskey(rsp, "error"), ==, !ok);
    qobject_unref(rsp);
}

static bool get_crashed(QTestState *qts, int k)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/c7x[%d]", k);
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': %s, 'property': 'crashed' } }", path);
    bool v = qdict_get_bool(rsp, "return");

    qobject_unref(rsp);
    return v;
}

static void test_crashed(void)
{
    QTestState *qts = ctrl_init("");
    uint32_t bv, cfg, ctl, sts;

    get_status(qts, 0x30, &bv, &cfg, &ctl, &sts);
    g_assert_cmphex(sts, ==, 2);
    set_crashed(qts, 0, true, true);
    g_assert_true(get_crashed(qts, 0));
    get_status(qts, 0x30, &bv, &cfg, &ctl, &sts);
    g_assert_cmphex(sts, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_RX)), ==, 0);
    for (int i = 0; i < 5; i++) {
        qtest_writel(qts, C0_MB + MSG(C0_TX), 0xffffff11);
    }
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_TX)), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_RX)), ==, 0);
    /* stop: off clears it; an off core cannot crash; on: a new boot */
    c7x_set_device(qts, 0, false);
    g_assert_false(get_crashed(qts, 0));
    get_status(qts, 0x30, &bv, &cfg, &ctl, &sts);
    g_assert_cmphex(sts, ==, 2);
    set_crashed(qts, 0, true, false);
    c7x_set_device(qts, 0, true);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_TX)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_RX)), ==, 4);
    qtest_quit(qts);

    /* crash-word: RP_MBOX_CRASH once per crash */
    qts = ctrl_init("-global ti-j784s4-c7x.crash-word=on");
    set_crashed(qts, 0, true, true);
    set_crashed(qts, 0, true, true);
    g_assert_cmpuint(qtest_readl(qts, C0_MB + MSGSTATUS(C0_RX)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, C0_MB + MSG(C0_RX)), ==, 0xffffff02);
    /* qom-set off: the firmware goes on, the held word is read */
    qtest_writel(qts, C0_MB + MSG(C0_TX), 0xffffff11);
    set_crashed(qts, 0, false, true);
    g_assert_cmphex(qtest_readl(qts, C0_MB + MSG(C0_RX)), ==, 0xffffff12);
    qtest_quit(qts);
}

/*
 * mock-crash: a client's core crashed: STATE CRASHED (event 6, flag 8),
 * the client's frames for it refused (ERROR 8).
 */
static void test_mock_crash(void)
{
    g_autofree char *dir = g_dir_make_tmp("c7xmock-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/c7x.sock", dir);
    QTestState *qts = qtest_initf("-machine j784s4-evm,offscope-alarm=off "
                                  "-chardev socket,"
                                  "id=c7xm,path=%s,server=on,wait=off "
                                  "-global ti-j784s4-c7x.mock=c7xm", path);
    uint8_t p[4096], q[16], core;
    uint32_t n;

    mock_core = 0;
    c7x_set_device(qts, 0, true);
    mock_connect(path, 2, 0, 1);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);   /* ATTACHED */
    set_crashed(qts, 0, true, true);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);
    g_assert_cmpuint(core, ==, 0);
    g_assert_cmpuint(ldl_le_p(p), ==, 6);               /* CRASHED */
    g_assert_cmphex(ldl_le_p(p + 48), ==, 0x9);         /* RUNNING|CRASHED */
    stl_le_p(q, 30);
    stl_le_p(q + 4, 1024);
    mock_send(5, 0, q, 10);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 11);  /* ERROR */
    g_assert_cmpuint(ldl_le_p(p), ==, 8);
    g_assert_cmpuint(mock_mem_read(RSC(0), 4, NULL), ==, 0);
    close(mock_fd);
    mock_core = 1;
    qtest_quit(qts);
    unlink(path);
    rmdir(dir);
}

/*
 * mock-migrate: off, the blocker names why and the way out; on, QEMU's
 * side migrates: on the destination the client's core is the stand-in's
 * as after the client left (silent, the owed control word answered by
 * the same policy), and a client there gets ATTACHED and the endpoints.
 */
static const char *mig_status(QTestState *qts)
{
    static char buf[32];
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
    QDict *ret = qdict_get_qdict(rsp, "return");

    g_strlcpy(buf, qdict_haskey(ret, "status") ?
              qdict_get_str(ret, "status") : "none", sizeof(buf));
    qobject_unref(rsp);
    return buf;
}

static void mig_wait(QTestState *qts)
{
    for (int i = 0; i < 30000; i++) {
        const char *st = mig_status(qts);

        g_assert_cmpstr(st, !=, "failed");
        if (!strcmp(st, "completed")) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_not_reached();
}

static void test_mock_migrate(void)
{
    g_autofree char *dir = g_dir_make_tmp("c7xmock-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/c7x.sock", dir);
    g_autofree char *path2 = g_strdup_printf("%s/c7x2.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s/mig.sock", dir);
    const char *fmt = "-machine j784s4-evm,offscope-alarm=off "
                      "-chardev socket,id=c7xm,path=%s,"
                      "server=on,wait=off -global ti-j784s4-c7x.mock=c7xm "
                      "-global ti-j784s4-c7x.mock-migrate=%s%s";
    QTestState *src, *dst;
    uint8_t p[4096], q[64], core;
    uint32_t n;
    const int k = 2, tx = 1, rx = 0;
    uint64_t mb = MBOX0(5), rxv = RXV(k), txv = TXV(k);
    QDict *rsp;
    const char *desc;

    /* off: refused, the text names why and mock-migrate=on */
    src = qtest_initf(fmt, path, "off", "");
    rsp = qtest_qmp(src, "{ 'execute': 'migrate', 'arguments': "
                    "{ 'uri': 'exec:cat >/dev/null' } }");
    g_assert_true(qdict_haskey(rsp, "error"));
    desc = qdict_get_str(qdict_get_qdict(rsp, "error"), "desc");
    g_assert_nonnull(strstr(desc, "holds the C7x side's state"));
    g_assert_nonnull(strstr(desc, "mock-migrate=on"));
    qobject_unref(rsp);
    g_assert_cmpstr(mig_status(src), ==, "none");
    qtest_quit(src);
    unlink(path);

    /* on: the stand-in boots core 2, a CTRL client claims and announces */
    src = qtest_initf(fmt, path, "on", "");
    dst = qtest_initf(fmt, path2, "on", " -incoming defer");
    mock_core = k;
    c7x_set_device(src, k, true);
    rsc_write(src, k, 7);
    for (int i = 0; i < 8; i++) {
        vr_add(src, rxv, i, RXBUF(k, i), 512);
    }
    qtest_writel(src, mb + MSG(tx), 0);
    g_assert_cmpint(a72_word(src, mb, rx), ==, 0);
    mock_connect(path, 2, 2, 1u << k);
    for (int i = 0; i < 4; i++) {       /* ATTACHED, EPT, EPT, VDEV_READY */
        mock_recv(&core, p, &n);
    }
    memset(q, 0, sizeof(q));
    stl_le_p(q, 30);
    strcpy((char *)q + 8, "my-ept");
    mock_send(3, k, q, 8 + 6);
    g_assert_cmpuint(mock_mem_read(RSC(k), 4, NULL), ==, 0);
    g_assert_cmpuint(qtest_readw(src, USED(rxv) + 2), ==, 3);
    drain(src, mb, rx);
    /* a SUSPEND_SYSTEM the client owes when the migration starts */
    qtest_writel(src, mb + MSG(tx), 0xffffff11);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 9);
    g_assert_cmpuint(qtest_readl(src, mb + MSGSTATUS(rx)), ==, 0);

    qtest_qmp_assert_success(src, "{ 'execute': 'stop' }");
    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    mig_wait(src);
    mig_wait(dst);
    close(mock_fd);
    qtest_quit(src);

    /* the destination: the owed word answered once it runs (echo test) */
    g_assert_cmpuint(qtest_readl(dst, mb + MSGSTATUS(rx)), ==, 0);
    qtest_qmp_assert_success(dst, "{ 'execute': 'cont' }");
    g_assert_cmphex(a72_word(dst, mb, rx), ==, 0xffffff12);
    /* silent: a message to the client's endpoint taken, unanswered */
    linux_send(dst, txv, 0, TXBUF(k, 0), 1024, 30, "anyone?");
    qtest_writel(dst, mb + MSG(tx), 1);
    g_assert_cmpint(a72_word(dst, mb, rx), ==, 1);
    g_assert_cmpuint(qtest_readw(dst, USED(txv) + 2), ==, 1);
    g_assert_cmpuint(qtest_readw(dst, USED(rxv) + 2), ==, 3);
    /* a client connecting here: ATTACHED (RUNNING|VDEV|SILENT), 3 EPT */
    mock_connect(path2, 2, 0, 1u << k);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 2);
    g_assert_cmpuint(ldl_le_p(p), ==, 5);
    g_assert_cmpuint(ldl_le_p(p + 48), ==, 7);
    g_assert_cmpuint(ldl_le_p(p + 52), ==, 3);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 12);
    g_assert_cmpuint(ldl_le_p(p), ==, 13);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 12);
    g_assert_cmpuint(ldl_le_p(p), ==, 14);
    g_assert_cmpuint(mock_recv(&core, p, &n), ==, 12);
    g_assert_cmpuint(ldl_le_p(p), ==, 30);
    g_assert_cmpuint(ldl_le_p(p + 4), ==, 2);           /* the client's */
    close(mock_fd);
    mock_core = 1;
    qtest_quit(dst);
    unlink(path);
    unlink(path2);
    rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-evm/c7x/memories", test_memories);
    qtest_add_func("/j784s4-evm/c7x/mailbox", test_mailbox);
    qtest_add_func("/j784s4-evm/c7x/tisci", test_tisci);
    qtest_add_func("/j784s4-evm/c7x/psc-power", test_psc_power);
    qtest_add_func("/j784s4-evm/c7x/proc-state", test_proc_state);
    qtest_add_func("/j784s4-evm/c7x/mmr", test_mmr);
    qtest_add_func("/j784s4-evm/c7x/msmc1", test_msmc1);
    qtest_add_func("/j784s4-evm/c7x/cmmu", test_cmmu);
    qtest_add_func("/j784s4-evm/c7x/c71ss-regs", test_c71ss_regs);
    qtest_add_func("/j784s4-evm/c7x/dru", test_dru);
    qtest_add_func("/j784s4-evm/c7x/dru-budget", test_dru_budget);
    qtest_add_func("/j784s4-evm/c7x/rpmsg", test_rpmsg);
    qtest_add_func("/j784s4-evm/c7x/rpmsg-vision", test_rpmsg_vision);
    qtest_add_func("/j784s4-evm/c7x/mock", test_mock);
    qtest_add_func("/j784s4-evm/c7x/mock-v2", test_mock_v2);
    qtest_add_func("/j784s4-evm/c7x/ctrl-words", test_ctrl_words);
    qtest_add_func("/j784s4-evm/c7x/fw-none", test_fw_none);
    qtest_add_func("/j784s4-evm/c7x/ping-pong", test_ping_pong);
    qtest_add_func("/j784s4-evm/c7x/remote-service", test_remote_service);
    qtest_add_func("/j784s4-evm/c7x/crashed", test_crashed);
    qtest_add_func("/j784s4-evm/c7x/mock-crash", test_mock_crash);
    qtest_add_func("/j784s4-evm/c7x/mock-migrate", test_mock_migrate);
    return g_test_run();
}
