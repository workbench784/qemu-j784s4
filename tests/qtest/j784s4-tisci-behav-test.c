/*
 * QTest of DMSC/TIFS system firmware behaviours (TISCI) on j784s4-evm that
 * no other qtest asserts. Expectations from TI's documents only:
 *  - TISCI user guide 12.02.x, 2_tisci_msgs pm/clocks (SET_FREQ of a clock
 *    input of the SoC pseudo-device BOARD0, MSG_FLAG_CLOCK_INPUT_TERM),
 *    security/PROC_BOOT (ARMv8 processor flags), rm/rm_ra (RM_RING_CFG),
 *    security/firewall_api (INIT_FWL_DEVGRP, SET/GET_FWL_REGION);
 *  - TISCI 5_soc_doc j784s4: clocks (BOARD0 = device 157, clock 99
 *    BOARD_0_EXT_REFCLK1_OUT; GTC0 = device 61, clock 6 its GTC_CLK parent
 *    DEV_GTC0_GTC_CLK_PARENT_BOARD_0_EXT_REFCLK1_OUT; TIMER8 = device 105,
 *    clock 9 DEV_TIMER8_TIMER_TCLK_CLK_PARENT_BOARD_0_EXT_REFCLK1_OUT),
 *    processors (0x21 A72SS0_CORE1), soc_devgrps (MCU_WAKEUP 0x1, MAIN
 *    0x2), firewalls (2306 region 0: no owner, MAIN, background,
 *    "everyone" rwcd in all three slots);
 *  - register workbook J784S4_Registers_Public_20250808 sheet 201
 *    NAVSS0_RINGACC_0: CFG RING_ORDERID_j (0x31080050 + 0x100 j: REPLACE 4,
 *    ORDERID 3:0), RT RING_OCC_j (0x3C000018 + 0x1000 j), ISC
 *    RING_CONTROL2_j (0x45870004 + 0x20 j: VIRTID 27:16).
 * TISCI goes over the main secure proxy as Linux sends it: host 12
 * (A72_2) writes thread 13 and reads its answers on thread 11.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define SP_DATA(t)          (0x32c00000ULL + 0x1000ULL * (t))
#define SP_RT(t)            (0x32400000ULL + 0x1000ULL * (t))
#define TX                  13
#define RX                  11
#define HOST                12
#define MSG_BYTES           60

#define FLAG_AOP            (1U << 1)
#define FLAG_ACK            (1U << 1)
#define FLAG_INPUT_TERM     (1U << 10)  /* pm/clocks, SET_FREQ of BOARD0 */

#define MSG_SET_FREQ        0x010c
#define MSG_GET_FREQ        0x010e
#define MSG_RING_CFG        0x1110
#define MSG_SET_FWL_REGION  0x9000
#define MSG_GET_FWL_REGION  0x9001
#define MSG_INIT_FWL_DEVGRP 0x9046
#define MSG_PROC_REQUEST    0xc000
#define MSG_PROC_RELEASE    0xc001
#define MSG_PROC_SET_CONFIG 0xc100
#define MSG_PROC_SET_CTRL   0xc101
#define MSG_PROC_GET_STATUS 0xc400

static uint8_t seqno = 0x20;

/*
 * One request with AOP from host 12; the answer (TISCI header at 0) in
 * @resp if not NULL. Returns the ACK flag.
 */
static bool tisci(QTestState *qts, uint16_t type, uint32_t flags,
                  const uint8_t *pl, int plen, uint8_t *resp)
{
    uint8_t m[MSG_BYTES] = { 0 }, r[MSG_BYTES];
    uint8_t seq = seqno++;
    int i;

    g_assert(plen <= MSG_BYTES - 8);
    stw_le_p(&m[0], type);
    m[2] = HOST;
    m[3] = seq;
    stl_le_p(&m[4], FLAG_AOP | flags);
    if (plen) {
        memcpy(&m[8], pl, plen);
    }
    for (i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_DATA(TX) + 4 + 4 * i, ldl_le_p(&m[4 * i]));
    }
    for (i = 0; i < 200 && !(qtest_readl(qts, SP_RT(RX)) & 0xff); i++) {
        qtest_clock_step(qts, 100000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(RX)) & 0xff, >, 0);
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r[4 * i], qtest_readl(qts, SP_DATA(RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r[0]), ==, type);
    g_assert_cmpuint(r[3], ==, seq);
    if (resp) {
        memcpy(resp, r, MSG_BYTES);
    }
    return ldl_le_p(&r[4]) & FLAG_ACK;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* anything queued for host 12 at start (none expected) */
    while (qtest_readl(qts, SP_RT(RX)) & 0xff) {
        qtest_readl(qts, SP_DATA(RX) + 0x3c);
    }
    return qts;
}

/* ===================================================================== */
/* Clock inputs of the SoC pseudo-device BOARD0 (pm/clocks)              */
/* ===================================================================== */

#define DEV_BOARD0          157
#define BOARD0_EXT_REFCLK1  99      /* BOARD_0_EXT_REFCLK1_OUT */
#define DEV_GTC0            61
#define GTC0_PAR_EXT_REFCLK1 6      /* GTC_CLK parent BOARD_0_EXT_REFCLK1_OUT */
#define DEV_TIMER8          105
#define TIMER8_PAR_EXT_REFCLK1 9    /* TIMER_TCLK_CLK parent, the same */

static bool set_freq(QTestState *qts, uint32_t flags, uint32_t dev,
                     uint8_t clk, uint64_t min, uint64_t target,
                     uint64_t max)
{
    uint8_t pl[33] = { 0 };

    stl_le_p(&pl[0], dev);
    stq_le_p(&pl[4], min);
    stq_le_p(&pl[12], target);
    stq_le_p(&pl[20], max);
    pl[28] = clk;
    stl_le_p(&pl[29], clk);
    return tisci(qts, MSG_SET_FREQ, flags, pl, sizeof(pl), NULL);
}

static uint64_t get_freq(QTestState *qts, uint32_t dev, uint8_t clk)
{
    uint8_t pl[9] = { 0 }, r[MSG_BYTES];

    stl_le_p(&pl[0], dev);
    pl[4] = clk;
    stl_le_p(&pl[5], clk);
    g_assert_true(tisci(qts, MSG_GET_FREQ, 0, pl, sizeof(pl), r));
    return ldq_le_p(&r[8]);
}

/*
 * pm/clocks SET_FREQ: "Calling set frequency on a clock input to the SoC
 * psuedo-device will inform the PMMC of that clock's frequency";
 * TISCI_MSG_FLAG_CLOCK_INPUT_TERM (bit 10): "Enable input termination,
 * this is only applicable to clock inputs on the SoC pseudo-device,
 * BOARD0". The rate told is the one GET_FREQ of that input gives, and the
 * one of the GTC0 parent option the J784S4 clocks page names after it.
 * HW-VERIFY(clk): GET_FREQ of a mux parent option named after a BOARD0
 * clock input (61/6 DEV_GTC0_GTC_CLK_PARENT_BOARD_0_EXT_REFCLK1_OUT) gives
 * the rate a SET_FREQ of that input (157/99) told the firmware; TI:
 * pm/clocks says SET_FREQ informs the PMMC, silent on what GET_FREQ of the
 * consumers then reads; check: on an EVM, TISCI SET_FREQ 157/99 25 MHz,
 * then GET_FREQ 61/6 (k3conf or a U-Boot ti_sci call): 25000000 means the
 * model is right.
 */
static void test_board0_input(void)
{
    QTestState *qts = start();

    g_assert_true(set_freq(qts, FLAG_INPUT_TERM, DEV_BOARD0,
                           BOARD0_EXT_REFCLK1, 24000000, 25000000,
                           26000000));
    g_assert_cmpuint(get_freq(qts, DEV_BOARD0, BOARD0_EXT_REFCLK1), ==,
                     25000000);
    g_assert_cmpuint(get_freq(qts, DEV_GTC0, GTC0_PAR_EXT_REFCLK1), ==,
                     25000000);
    g_assert_cmpuint(get_freq(qts, DEV_TIMER8, TIMER8_PAR_EXT_REFCLK1), ==,
                     25000000);
    /* a second rate, without the termination flag */
    g_assert_true(set_freq(qts, 0, DEV_BOARD0, BOARD0_EXT_REFCLK1,
                           12000000, 12288000, 13000000));
    g_assert_cmpuint(get_freq(qts, DEV_BOARD0, BOARD0_EXT_REFCLK1), ==,
                     12288000);
    g_assert_cmpuint(get_freq(qts, DEV_GTC0, GTC0_PAR_EXT_REFCLK1), ==,
                     12288000);
    qtest_quit(qts);
}

/* ===================================================================== */
/* ARMv8 processor flags (security/PROC_BOOT)                             */
/* ===================================================================== */

#define PROC_A72SS0_CORE1   0x21
#define ARMV8_DBG_EN        (1U << 0)
#define ARMV8_DBG_NIDEN     (1U << 1)
#define ARMV8_DBG_SPIDEN    (1U << 2)
#define ARMV8_DBG_SPNIDEN   (1U << 3)
#define ARMV8_ARCH32        (1U << 8)
#define GEN_IGN_BOOTVECTOR  (1U << 28)
#define ARMV8_ACINACTM      (1U << 0)
#define ARMV8_AINACTS       (1U << 1)
#define ARMV8_L2FLUSHREQ    (1U << 8)
#define ARMV8_L2FLUSH_DONE  (1U << 4)

typedef struct ProcStatus {
    uint64_t bv;
    uint32_t cfg, ctrl, status;
} ProcStatus;

static bool proc1(QTestState *qts, uint16_t type, uint8_t id)
{
    return tisci(qts, type, 0, &id, 1, NULL);
}

static bool set_config(QTestState *qts, uint8_t id, uint64_t bv,
                       uint32_t set, uint32_t clr)
{
    uint8_t pl[17];

    pl[0] = id;
    stl_le_p(&pl[1], (uint32_t)bv);
    stl_le_p(&pl[5], bv >> 32);
    stl_le_p(&pl[9], set);
    stl_le_p(&pl[13], clr);
    return tisci(qts, MSG_PROC_SET_CONFIG, 0, pl, sizeof(pl), NULL);
}

static bool set_ctrl(QTestState *qts, uint8_t id, uint32_t set, uint32_t clr)
{
    uint8_t pl[9];

    pl[0] = id;
    stl_le_p(&pl[1], set);
    stl_le_p(&pl[5], clr);
    return tisci(qts, MSG_PROC_SET_CTRL, 0, pl, sizeof(pl), NULL);
}

static ProcStatus get_status(QTestState *qts, uint8_t id)
{
    uint8_t r[MSG_BYTES];
    ProcStatus st;

    g_assert_true(tisci(qts, MSG_PROC_GET_STATUS, 0, &id, 1, r));
    g_assert_cmpuint(r[8], ==, id);
    st.bv = (uint32_t)ldl_le_p(&r[9]) |
            (uint64_t)(uint32_t)ldl_le_p(&r[13]) << 32;
    st.cfg = ldl_le_p(&r[17]);
    st.ctrl = ldl_le_p(&r[21]);
    st.status = ldl_le_p(&r[25]);
    return st;
}

/*
 * PROC_BOOT, "ARMV8 Processor Configuration Flags": DBG_EN 0x1,
 * DBG_NIDEN 0x2, DBG_SPIDEN 0x4, DBG_SPNIDEN 0x8, ARCH32 0x100 (set for
 * 32-bit mode); "ARMV8 Processor Control Flags": ACINACTM 0x1, AINACTS
 * 0x2, L2FLUSHREQ 0x100; status L2FLUSH_DONE 0x10 "Set if the cluster's
 * L2 flush done is complete". set_processor_config's config_flags_1_set
 * and _clear and set_processor_control's control_flags_1_set and _clear
 * are masks; get_processor_status gives the flags back. GEN_IGN_BOOTVECTOR
 * (bit 28, config_flags_1_clear only): "SYSFW should not use the
 * bootvector_lo and bootvector_hi fields".
 * HW-VERIFY(tisci): with control flag L2FLUSHREQ set GET_STATUS of an A72
 * core reads status L2FLUSH_DONE, and not once it is cleared; TI:
 * PROC_BOOT gives the flags, silent on how soon the flush completes;
 * check: from TF-A (host 10) on an EVM, SET_CTRL L2FLUSHREQ of processor
 * 0x21 with core 1 offline, then GET_STATUS (0xc400): status bit 4 set.
 */
static void test_armv8_flags(void)
{
    QTestState *qts = start();
    const uint32_t dbg = ARMV8_DBG_EN | ARMV8_DBG_NIDEN | ARMV8_DBG_SPIDEN |
                         ARMV8_DBG_SPNIDEN;
    ProcStatus st;

    g_assert_true(proc1(qts, MSG_PROC_REQUEST, PROC_A72SS0_CORE1));
    g_assert_true(set_config(qts, PROC_A72SS0_CORE1, 0x80000000ULL,
                             dbg | ARMV8_ARCH32, 0));
    st = get_status(qts, PROC_A72SS0_CORE1);
    g_assert_cmphex(st.bv, ==, 0x80000000ULL);
    g_assert_cmphex(st.cfg & (dbg | ARMV8_ARCH32), ==, dbg | ARMV8_ARCH32);
    /* clear is a mask; the ignored boot vector stays */
    g_assert_true(set_config(qts, PROC_A72SS0_CORE1, 0x12340000ULL, 0,
                             ARMV8_DBG_EN | ARMV8_DBG_SPIDEN | ARMV8_ARCH32 |
                             GEN_IGN_BOOTVECTOR));
    st = get_status(qts, PROC_A72SS0_CORE1);
    g_assert_cmphex(st.bv, ==, 0x80000000ULL);
    g_assert_cmphex(st.cfg & (dbg | ARMV8_ARCH32), ==,
                    ARMV8_DBG_NIDEN | ARMV8_DBG_SPNIDEN);

    /* control flags: set and clear masks, read back */
    g_assert_true(set_ctrl(qts, PROC_A72SS0_CORE1,
                           ARMV8_ACINACTM | ARMV8_AINACTS | ARMV8_L2FLUSHREQ,
                           0));
    st = get_status(qts, PROC_A72SS0_CORE1);
    g_assert_cmphex(st.ctrl, ==,
                    ARMV8_ACINACTM | ARMV8_AINACTS | ARMV8_L2FLUSHREQ);
    g_assert_cmphex(st.status & ARMV8_L2FLUSH_DONE, ==, ARMV8_L2FLUSH_DONE);
    g_assert_true(set_ctrl(qts, PROC_A72SS0_CORE1, 0,
                           ARMV8_L2FLUSHREQ | ARMV8_ACINACTM));
    st = get_status(qts, PROC_A72SS0_CORE1);
    g_assert_cmphex(st.ctrl, ==, ARMV8_AINACTS);
    g_assert_cmphex(st.status & ARMV8_L2FLUSH_DONE, ==, 0);
    g_assert_true(proc1(qts, MSG_PROC_RELEASE, PROC_A72SS0_CORE1));
    qtest_quit(qts);
}

/* ===================================================================== */
/* RM_RING_CFG register effects (rm/rm_ra)                                */
/* ===================================================================== */

#define DEV_RINGACC         315     /* NAVSS0_RINGACC_0 */
#define RING                878     /* host 12's GP ring (TI's rm-cfg) */
#define RA_CFG(r)           (0x31080000ULL + 0x100ULL * (r))
#define RA_RT(r)            (0x3c000000ULL + 0x1000ULL * (r))
#define RA_FIFO(r)          (0x38000000ULL + 0x1000ULL * (r))
#define RA_ISC(r)           (0x45870000ULL + 0x20ULL * (r))
#define CFG_BA_LO           0x40
#define CFG_SIZE            0x48
#define CFG_ORDERID         0x50
#define RT_OCC              0x18
#define FIFO_TAIL           0x200
#define ISC_CONTROL2        0x4
#define V_ADDR_LO           (1U << 0)
#define V_ADDR_HI           (1U << 1)
#define V_COUNT             (1U << 2)
#define V_MODE              (1U << 3)
#define V_SIZE              (1U << 4)
#define V_ORDER_ID          (1U << 5)
#define V_VIRTID            (1U << 6)
#define RING_MODE_MESSAGE   1
#define DDR                 0x80000000ULL

static bool ring_cfg(QTestState *qts, uint32_t valid, uint64_t base,
                     uint32_t count, uint8_t order_id, uint16_t virtid)
{
    uint8_t pl[26] = { 0 };

    stl_le_p(&pl[0], valid);
    stw_le_p(&pl[4], DEV_RINGACC);
    stw_le_p(&pl[6], RING);
    stl_le_p(&pl[8], (uint32_t)base);
    stl_le_p(&pl[12], base >> 32);
    stl_le_p(&pl[16], count);
    pl[20] = RING_MODE_MESSAGE;
    pl[21] = 1;                         /* 8-byte elements */
    pl[22] = order_id;
    stw_le_p(&pl[23], virtid);
    return tisci(qts, MSG_RING_CFG, 0, pl, sizeof(pl), NULL);
}

static uint32_t occ(QTestState *qts)
{
    return qtest_readl(qts, RA_RT(RING) + RT_OCC) & 0x1fffff;
}

static void push(QTestState *qts, uint64_t v)
{
    qtest_writeq(qts, RA_FIFO(RING) + FIFO_TAIL + 0x1f8, v);
}

/*
 * rm_ra RM_RING_CFG: "The register field for a parameter is not
 * programmed if the corresponding valid_params bit is not set"; "The ring
 * cfg TISCI message API resets the ring if any of the RING_BA_HI,
 * RING_BA_LO, or RING_SIZE registers are written"; "Resetting a ring
 * resets the ring's occupancies and pointers"; order_id: "Ring bus order
 * ID value to be programmed into the orderid field of the ring's
 * RING_ORDERID register. When valid, the replace field of the ring's
 * RING_ORDERID register will be set to 1"; virtid: "Ring virt ID value to
 * be programmed into the virtid field of the ring's RING_CONTROL2 ISC
 * region register".
 * HW-VERIFY(dma): RM_RING_CFG with virtid valid from host 12 for its own
 * ring is ACKed and lands in RING_CONTROL2.VIRTID; TI: rm_ra "Host access
 * permissions to program the ring Virt IDs are granted through the RM
 * board configuration" (TI's rm-cfg.yaml for J784S4 not checked for such
 * a grant); check: on an EVM from Linux's host 12, RM_RING_CFG (0x1110)
 * of ring 878 with valid_params 0x40, virtid 0x123: an ACK and
 * 0x45876DC4 bits 27:16 = 0x123 (read from TIFS or JTAG) mean the model
 * is right.
 */
static void test_ring_cfg_reset(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, V_ADDR_LO | V_ADDR_HI | V_COUNT | V_MODE |
                           V_SIZE, DDR, 16, 0, 0));
    g_assert_cmphex(qtest_readl(qts, RA_CFG(RING) + CFG_BA_LO), ==,
                    (uint32_t)DDR);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(RING) + CFG_ORDERID), ==, 0);
    push(qts, 0x1111);
    push(qts, 0x2222);
    g_assert_cmpuint(occ(qts), ==, 2);

    /* order_id alone: RING_ORDERID REPLACE 1 and the ID; no reset */
    g_assert_true(ring_cfg(qts, V_ORDER_ID, 0, 0, 5, 0));
    g_assert_cmphex(qtest_readl(qts, RA_CFG(RING) + CFG_ORDERID), ==,
                    0x10 | 5);
    g_assert_cmpuint(occ(qts), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(RING) + CFG_BA_LO), ==,
                    (uint32_t)DDR);

    /* virtid alone: RING_CONTROL2 VIRTID; no reset */
    g_assert_true(ring_cfg(qts, V_VIRTID, 0, 0, 0, 0x123));
    g_assert_cmphex((qtest_readl(qts, RA_ISC(RING) + ISC_CONTROL2) >> 16) &
                    0xfff, ==, 0x123);
    g_assert_cmpuint(occ(qts), ==, 2);

    /* a base address written: the ring resets */
    g_assert_true(ring_cfg(qts, V_ADDR_LO, DDR + 0x1000, 0, 0, 0));
    g_assert_cmphex(qtest_readl(qts, RA_CFG(RING) + CFG_BA_LO), ==,
                    (uint32_t)(DDR + 0x1000));
    g_assert_cmpuint(occ(qts), ==, 0);
    push(qts, 0x3333);
    g_assert_cmpuint(occ(qts), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DDR + 0x1000), ==, 0x3333);

    /* the size (count) written: the ring resets */
    g_assert_true(ring_cfg(qts, V_COUNT, 0, 32, 0, 0));
    g_assert_cmpuint(qtest_readl(qts, RA_CFG(RING) + CFG_SIZE) & 0xffff, ==,
                     32);
    g_assert_cmpuint(occ(qts), ==, 0);
    qtest_quit(qts);
}

/* ===================================================================== */
/* INIT_FWL_DEVGRP (security/firewall_api)                                */
/* ===================================================================== */

#define FWL_2306            2306
#define DEVGRP_MCU_WAKEUP   0x1
#define DEVGRP_MAIN         0x2

typedef struct FwlRegion {
    uint32_t control;
    uint32_t perm[3];
    uint64_t start, end;
} FwlRegion;

static bool fwl_get(QTestState *qts, uint16_t id, uint16_t region,
                    FwlRegion *f)
{
    uint8_t pl[8], r[MSG_BYTES];
    bool ack;

    stw_le_p(&pl[0], id);
    stw_le_p(&pl[2], region);
    stl_le_p(&pl[4], 3);
    ack = tisci(qts, MSG_GET_FWL_REGION, 0, pl, sizeof(pl), r);
    if (ack) {
        g_assert_cmpuint(lduw_le_p(&r[8]), ==, id);
        g_assert_cmpuint(lduw_le_p(&r[10]), ==, region);
        f->control = ldl_le_p(&r[16]);
        for (int i = 0; i < 3; i++) {
            f->perm[i] = ldl_le_p(&r[20 + 4 * i]);
        }
        f->start = ldq_le_p(&r[32]);
        f->end = ldq_le_p(&r[40]);
    }
    return ack;
}

static bool fwl_set(QTestState *qts, uint16_t id, uint16_t region,
                    const FwlRegion *f)
{
    uint8_t pl[40];

    stw_le_p(&pl[0], id);
    stw_le_p(&pl[2], region);
    stl_le_p(&pl[4], 3);
    stl_le_p(&pl[8], f->control);
    for (int i = 0; i < 3; i++) {
        stl_le_p(&pl[12 + 4 * i], f->perm[i]);
    }
    stq_le_p(&pl[24], f->start);
    stq_le_p(&pl[32], f->end);
    return tisci(qts, MSG_SET_FWL_REGION, 0, pl, sizeof(pl), NULL);
}

static bool init_devgrp(QTestState *qts, uint32_t dgrp)
{
    uint8_t pl[4];

    stl_le_p(&pl[0], dgrp);
    return tisci(qts, MSG_INIT_FWL_DEVGRP, 0, pl, sizeof(pl), NULL);
}

static void assert_region(const FwlRegion *a, const FwlRegion *b)
{
    g_assert_cmphex(a->control, ==, b->control);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(a->perm[i], ==, b->perm[i]);
    }
    g_assert_cmphex(a->start, ==, b->start);
    g_assert_cmphex(a->end, ==, b->end);
}

/*
 * firewall_api INIT_FWL_DEVGRP (0x9046, "Secure Queue Only? No", GP and
 * HS-FS "Yes"): "This message allows to initialize/reinitialize the
 * firewalls for a specific dev group (power domain). Currently this
 * service only supports initializing the main domain firewalls
 * (SOC_DEVGRP_MAIN)." dgrp is the J784S4 devgrp flag (soc_devgrps: MAIN
 * 0x1U << 1U). Firewall 2306 region 0 (J784S4 firewalls page: no owner,
 * MAIN) is changed by host 12 with SET_FWL_REGION; the reinitialisation
 * gives it back system firmware's boot configuration.
 * HW-VERIFY(tisci): INIT_FWL_DEVGRP with the MCU_WAKEUP devgrp (0x1) is
 * NAKed and changes nothing; TI: firewall_api "only supports initializing
 * the main domain firewalls", silent on the answer to another devgrp;
 * check: on an EVM send 0x9046 with dgrp 1 from host 12: NAK means the
 * model is right.
 * HW-VERIFY(tisci): "reinitialize" puts a MAIN firewall region a host
 * changed with SET_FWL_REGION back to the boot configuration; TI:
 * firewall_api, silent on what the reinitialised state is; check: on an
 * EVM, GET_FWL_REGION 2306/0, SET_FWL_REGION it with PERMISSION_2 0,
 * INIT_FWL_DEVGRP 2, GET_FWL_REGION again: the first GET's values.
 */
static void test_init_fwl_devgrp(void)
{
    QTestState *qts = start();
    FwlRegion boot, f;

    g_assert_true(fwl_get(qts, FWL_2306, 0, &boot));
    g_assert_cmphex(boot.control & 0xf, ==, 0xa);       /* enabled */
    f = boot;
    f.perm[2] = 0;
    g_assert_true(fwl_set(qts, FWL_2306, 0, &f));
    g_assert_true(fwl_get(qts, FWL_2306, 0, &f));
    g_assert_cmphex(f.perm[2], ==, 0);

    /* another devgrp: refused, the change stays */
    g_assert_false(init_devgrp(qts, DEVGRP_MCU_WAKEUP));
    g_assert_true(fwl_get(qts, FWL_2306, 0, &f));
    g_assert_cmphex(f.perm[2], ==, 0);

    /* MAIN: the region is back at its boot configuration */
    g_assert_true(init_devgrp(qts, DEVGRP_MAIN));
    g_assert_true(fwl_get(qts, FWL_2306, 0, &f));
    assert_region(&f, &boot);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-tisci-behav/clk/board0-input", test_board0_input);
    qtest_add_func("/j784s4-tisci-behav/proc/armv8-flags", test_armv8_flags);
    qtest_add_func("/j784s4-tisci-behav/rm/ring-cfg-reset",
                   test_ring_cfg_reset);
    qtest_add_func("/j784s4-tisci-behav/sec/init-fwl-devgrp",
                   test_init_fwl_devgrp);
    return g_test_run();
}
