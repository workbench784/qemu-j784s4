/*
 * QTest: the R5F cores' CBASS QoS maps acting on the cores' accesses
 * (hw/arm/ti-j784s4.c j784s4_r5_gate_rw(); TRM SPRUJ52E 3.2.1, 6.3.2.3.1,
 * 6.3.2.2.3, 8.3.2, Table 5-85; workbook sheets 6 MCU_CBASS0, 21
 * CBASS_IPPHY_SAFE0, 226 pulsar0_mem_cbass0, 228 pulsar1_mem_cbass0, 229
 * pulsar1_periph_switch_cbass0; Route IDs: appendix 008-route-id).
 * Each core runs "r1 = [src]; [dst] = r1; wfi" from its ATCM:
 * - translate: a core's RMST map with ATYPE 1 sends its reads through
 *   PVU1, which maps an intermediate DDR page onto another: MCU R5FSS0
 *   core 0 (MCU_CBASS0 CPU0_RMST), R5FSS0 core 0 (pulsar0 CPU0_RMST),
 *   R5FSS1 core 0 and R5FSS2 core 1 (pulsar1 MAIN_1 CPU0, MAIN_2 CPU1)
 *   read the translated page (the MCU core through a PSECURE 1 entry, the
 *   MAIN cores through a PSECURE 0 one); R5FSS1 core 1 (its map at reset) and
 *   R5FSS0 core 1 (ATYPE 3, physical with coherence) read the page itself;
 * - write: R5FSS2 core 0's WMST map with ATYPE 1 sends its store to the
 *   translated page, the intermediate one is left as it was;
 * - pbdg: the VBUSM peripheral port's maps steer 0x02000000-0x03FFFFFF:
 *   R5FSS1 core 0 with PBDG_RMST0 ATYPE 1 reads UART0's LSR address from
 *   the translated DDR page; R5FSS0 core 0 with only its memory map at
 *   ATYPE 1 does not (it reads the UART); R5FSS0 core 1 with
 *   CBASS_IPPHY_SAFE0's PBDG_RMST1 ATYPE 1 reads the page;
 * - fault: VIRTID 5 (over PVU1's VIRTID_MAP2 MAX_CNT 0) faults with code
 *   1: PVU1 logs the address, the port's Route ID, read or write, priv
 *   and the core's Priv ID (R5FSS1 core 0 CPU0_RMST 2692 / 214, core 1
 *   CPU1_WMST 2695 / 215, R5FSS2 core 0 PBDG_WMST0 555 / 216), and the
 *   core's store does not happen (an abort);
 * - orderid: ORDERID 10-15 goes to PVU0, 0-9 to PVU1 (Table 5-85);
 * - secure: the access reaches the PVU with the secure bit the firewalls
 *   and the CLEC take (MCU R5F cores secure, MAIN ones non-secure,
 *   hw/arm/ti-j784s4-unmodelled.c ti_j784s4_who_issued_secure()) as the
 *   core's ISC leaves it (TRM 3.2.3), and a TLB entry matches only an
 *   access whose secure bit equals its PSECURE (8.3.2.13, sheet 198
 *   VIRT_TLB_ENTRY2 bit 21): MCU R5FSS0 core 0 misses a PSECURE 0 page
 *   (code 0, DATA2 SECURE set, Route ID 4077, Priv ID 96), core 1 reads a
 *   PSECURE 1 one; R5FSS0 core 0 reads the PSECURE 0 page, core 1 misses
 *   the PSECURE 1 one (SECURE clear, 2690, Priv ID 213); R5FSS1 core 0 with
 *   its CPU0_RMST ISC DEF_CONTROL at SEC Ah and Priv-ID 42h misses an
 *   unmapped page with SECURE set and Priv ID 42h, core 1 with SEC Ah in
 *   its ISC reads the PSECURE 1 page.
 *
 * The vCPUs must run: TCG, with the tispl-mini firmware path so that A72
 * CPU 0 waits in WFI (as j784s4-r5cores-test).
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define FIT                 "tests/qtest/tispl-mini.itb"
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define MSG_BYTES           60
#define REQ_THREAD          13
#define ANS_THREAD          11
#define HOST_LINUX          12

#define AOP                 (1u << 1)
#define ACK                 (1u << 1)

#define SET_DEVICE          0x0200
#define SET_DEVICE_RESETS   0x0202
#define PROC_REQUEST        0xc000
#define SET_CONFIG          0xc100
#define SET_CTRL            0xc101
#define GET_STATUS          0xc400

#define DEV_ON              2
#define R5_CTRL_HALT        0x1
#define R5_CFG              0x3800  /* ATCM_EN | BTCM_EN | TCM_RSTBASE */
#define ST_WFI              0x02
#define ST_LOCKSTEP_PERMITTED 0x100
#define R5_CFG_LOCKSTEP     0x100

#define CPU0_ENTRY          0x70000000ULL
#define DDR_OUT             0x80001000ULL
#define R5_BTCM             0x41010000U

/* QoS maps (sheet offsets + instance bases) */
#define ATYPE(a)            ((uint32_t)(a) << 28)
#define VIRTID(v)           ((uint32_t)(v) << 16)
#define ORDERID(o)          ((uint32_t)(o) << 4)
#define EPRIO_RESET         0x7000u
#define MCU_CPU0_RMST       0x45d10100ULL
#define P0_CPU0_RMST        0x45dc8100ULL
#define P0_CPU1_RMST        0x45dc8900ULL
#define P1_M1_CPU0_RMST     0x45da8100ULL
#define P1_M1_CPU1_RMST     0x45da8900ULL
#define P1_M1_CPU1_WMST     0x45da8d00ULL
#define P1_M2_CPU0_WMST     0x45da9500ULL
#define P1_M2_CPU1_RMST     0x45da9900ULL
#define IPPHY_M0_PBDG_RMST1 0x45d78900ULL
#define PSW_M1_PBDG_RMST0   0x45dca100ULL
#define PSW_M2_PBDG_WMST0   0x45dcb500ULL

/* NAVSS0 PVU0 / PVU1 (j784s4-pvu-test's registers) */
static const uint64_t pvu_mmrs[2] = { 0x30f80000ULL, 0x30f81000ULL };
static const uint64_t pvu_tlb[2] = { 0x36000000ULL, 0x36040000ULL };
#define ENABLE              0x010
#define HEADER0             0x124
#define HEADER1             0x128
#define DATA0               0x12c
#define DATA2               0x134
#define PEND_CLEAR          0x144
#define CHAIN_EN            0x80000000u
#define D2_WRITE            (1u << 13)
#define D2_READ             (1u << 12)
#define D2_PRIV             (1u << 9)
#define D2_SECURE           (1u << 8)
#define PVU1_HEADER0        0x06001100u

#define VA                  0x90001000u     /* the intermediate page */
#define PA                  0x90002000u     /* its translation */
#define VAL_VA              0x11111111u
#define VAL_PA              0x22222222u
#define UART0_LSR           0x02800014u
#define PBDG_PA             0x90003000u
#define VAL_PBDG            0x33333333u
#define VA2                 0x90004000u     /* a PSECURE 1 page */
#define PA2                 0x90005000u
#define VAL_VA2             0x55555555u
#define VAL_SEC             0x44444444u
#define VA3                 0x90006000u     /* mapped by no entry */
#define MCU_CPU1_RMST       0x45d11100ULL
/* the cores' ISC DEF_CONTROL (ISC base + 0x80; ti-k3-cbass-isc.c.inc) */
#define ISC_P0_C1R_DEF      0x458c8880ULL   /* R5FSS0 CPU1_RMST, 0xd5 */
#define ISC_P1_M1_C0R_DEF   0x458d8080ULL   /* R5FSS1 CPU0_RMST, 0xd6 */
#define ISC_P1_M1_C1R_DEF   0x458d8880ULL   /* R5FSS1 CPU1_RMST, 0xd7 */
#define ISC_SEC             (0xau << 16)

typedef struct R5 {
    uint8_t proc;
    uint32_t dev;
    uint64_t soc;           /* ATCM in the SoC map; BTCM at + 0x10000 */
} R5;

/* MCU R5FSS0 0-1, R5FSS0 0-1, R5FSS1 0-1, R5FSS2 0-1 */
static const R5 r5s[] = {
    { 0x01, 346, 0x41000000 }, { 0x02, 347, 0x41400000 },
    { 0x06, 339, 0x05c00000 }, { 0x07, 340, 0x05d00000 },
    { 0x08, 341, 0x05e00000 }, { 0x09, 342, 0x05f00000 },
    { 0x0a, 343, 0x05900000 }, { 0x0b, 344, 0x05a00000 },
};

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_LINUX;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static bool sci_send(QTestState *qts, const Msg *req, Msg *ans)
{
    Msg r;
    int i;

    for (i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(REQ_THREAD) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff, >, 0);
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i],
                 qtest_readl(qts, SP_TARGET(ANS_THREAD) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(r.b[3], ==, req->b[3]);
    if (ans) {
        *ans = r;
    }
    return ldl_le_p(&r.b[4]) & ACK;
}

static bool proc_msg(QTestState *qts, uint16_t type, uint8_t id)
{
    Msg m = msg(type);

    m.b[8] = id;
    return sci_send(qts, &m, NULL);
}

static bool set_device(QTestState *qts, uint32_t dev, uint8_t state)
{
    Msg m = msg(SET_DEVICE);

    stl_le_p(&m.b[8], dev);
    m.b[16] = state;
    return sci_send(qts, &m, NULL);
}

static bool set_resets(QTestState *qts, uint32_t dev, uint32_t resets)
{
    Msg m = msg(SET_DEVICE_RESETS);

    stl_le_p(&m.b[8], dev);
    stl_le_p(&m.b[12], resets);
    return sci_send(qts, &m, NULL);
}

static bool set_config_flags(QTestState *qts, uint8_t id, uint32_t bv,
                             uint32_t set, uint32_t clr)
{
    Msg m = msg(SET_CONFIG);

    m.b[8] = id;
    stl_le_p(&m.b[9], bv);
    stl_le_p(&m.b[17], set);
    stl_le_p(&m.b[21], clr);
    return sci_send(qts, &m, NULL);
}

static bool set_ctrl(QTestState *qts, uint8_t id, uint32_t set, uint32_t clr)
{
    Msg m = msg(SET_CTRL);

    m.b[8] = id;
    stl_le_p(&m.b[9], set);
    stl_le_p(&m.b[13], clr);
    return sci_send(qts, &m, NULL);
}

static uint32_t get_status(QTestState *qts, uint8_t id)
{
    Msg m = msg(GET_STATUS);
    Msg r;

    m.b[8] = id;
    g_assert_true(sci_send(qts, &m, &r));
    g_assert_cmpuint(r.b[8], ==, id);
    return ldl_le_p(&r.b[25]);
}

static bool poll_word(QTestState *qts, uint64_t at, uint32_t val)
{
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, at) == val) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static bool poll_wfi(QTestState *qts, int n)
{
    for (int i = 0; i < 500; i++) {
        if (get_status(qts, r5s[n].proc) & ST_WFI) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all,tispl=" FIT
                                 " -accel tcg -S");

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    for (int i = 0; i < 16; i++) {
        qtest_writel(qts, DDR_OUT + 4 * i, 0);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    while (qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff) {
        qtest_readl(qts, SP_TARGET(ANS_THREAD) + 0x3c);
    }
    return qts;
}

/* Linux's order (j784s4-r5cores-test prepare()): halted, ATCM at 0 */
static void prepare(QTestState *qts, int n)
{
    const R5 *r = &r5s[n];
    uint32_t clr = n % 2 == 0 && (get_status(qts, r->proc) &
                                  ST_LOCKSTEP_PERMITTED) ? R5_CFG_LOCKSTEP : 0;

    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config_flags(qts, r->proc, 0, R5_CFG, clr));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(set_resets(qts, r->dev, 0));
}

/*
 * ARM at the core's ATCM (0 in its view): r1 = [src]; [dst] = r1; wfi;
 * b .-4. The data abort vector (0x10) is the wfi: a faulted access parks
 * the core there.
 */
static void put_copy(QTestState *qts, int n, uint32_t src, uint32_t dst)
{
    static const uint32_t code[] = {
        0xe59f0010,         /* ldr r0, [pc, #16]  -> 0x18 */
        0xe5901000,         /* ldr r1, [r0] */
        0xe59f200c,         /* ldr r2, [pc, #12]  -> 0x1c */
        0xe5821000,         /* str r1, [r2] */
        0xe320f003,         /* wfi */
        0xeafffffd,         /* b 0x10 */
    };
    uint64_t at = r5s[n].soc;

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x18, src);
    qtest_writel(qts, at + 0x1c, dst);
}

static void run(QTestState *qts, int n)
{
    g_assert_true(set_ctrl(qts, r5s[n].proc, 0, R5_CTRL_HALT));
}

/* Let the released cores run a while (for what must not happen) */
static void settle(QTestState *qts)
{
    for (int i = 0; i < 50; i++) {
        g_usleep(10 * 1000);
        qtest_readl(qts, SP_RT(ANS_THREAD));
    }
}

static void pvu_on(QTestState *qts, int p)
{
    qtest_writel(qts, pvu_mmrs[p] + ENABLE, 1);
    qtest_writel(qts, pvu_tlb[p], CHAIN_EN);
}

/* PVU p on; TLB 0 entry k: 4 KB at va -> pa, all permissions, PSECURE */
static void pvu_map_entry(QTestState *qts, int p, int k, uint32_t va,
                          uint32_t pa, bool secure)
{
    uint64_t e = pvu_tlb[p] + 0x20 * (k + 1);

    pvu_on(qts, p);
    qtest_writel(qts, e + 0x00, va);
    qtest_writel(qts, e + 0x04, 0);
    qtest_writel(qts, e + 0x10, pa);
    qtest_writel(qts, e + 0x14, 0);
    /* MODE 2 (valid), PSECURE (bit 21), PSIZE 0 (4 KB), PPERM 3Fh */
    qtest_writel(qts, e + 0x08, 0x80000000u | (secure ? 1u << 21 : 0) |
                 0x3fu << 10);
}

/* entry 0, non-secure (PSECURE 0) */
static void pvu_map_page(QTestState *qts, int p, uint32_t va, uint32_t pa)
{
    pvu_map_entry(qts, p, 0, va, pa, false);
}

static uint32_t pvu_reg(QTestState *qts, int p, uint32_t off)
{
    return qtest_readl(qts, pvu_mmrs[p] + off);
}

static void pvu_clear(QTestState *qts, int p)
{
    qtest_writel(qts, pvu_mmrs[p] + PEND_CLEAR, 1);
    g_assert_cmphex(pvu_reg(qts, p, HEADER0), ==, 0);
}

static bool poll_fault(QTestState *qts, int p)
{
    for (int i = 0; i < 500; i++) {
        if (pvu_reg(qts, p, HEADER0)) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static void test_translate(void)
{
    static const struct {
        int core;
        uint64_t map;       /* 0: left at reset */
        uint32_t qos;
        uint32_t want;
    } c[] = {
        { 0, MCU_CPU0_RMST, ATYPE(1), VAL_PA },
        { 2, P0_CPU0_RMST, ATYPE(1), VAL_PA },
        { 4, P1_M1_CPU0_RMST, ATYPE(1), VAL_PA },
        { 7, P1_M2_CPU1_RMST, ATYPE(1), VAL_PA },
        { 5, 0, 0, VAL_VA },
        { 3, P0_CPU1_RMST, ATYPE(3), VAL_VA },
    };
    QTestState *qts = start();

    qtest_writel(qts, VA, VAL_VA);
    qtest_writel(qts, PA, VAL_PA);
    pvu_map_page(qts, 1, VA, PA);
    /* the MCU core's access is secure: a PSECURE 1 entry for it */
    pvu_map_entry(qts, 1, 1, VA, PA, true);
    for (int n = 0; n < 8; n++) {
        prepare(qts, n);
    }
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        if (c[i].map) {
            g_assert_cmphex(qtest_readl(qts, c[i].map), ==, EPRIO_RESET);
            qtest_writel(qts, c[i].map, EPRIO_RESET | c[i].qos);
        }
        put_copy(qts, c[i].core, VA, DDR_OUT + 4 * i);
        run(qts, c[i].core);
    }
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        if (!poll_word(qts, DDR_OUT + 4 * i, c[i].want)) {
            g_printerr("core %d: 0x%08x\n", c[i].core,
                       qtest_readl(qts, DDR_OUT + 4 * i));
        }
        g_assert_cmphex(qtest_readl(qts, DDR_OUT + 4 * i), ==, c[i].want);
    }
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, 0);
    g_assert_cmphex(pvu_reg(qts, 0, HEADER0), ==, 0);
    qtest_quit(qts);
}

static void test_write(void)
{
    QTestState *qts = start();

    qtest_writel(qts, VA, VAL_VA);
    qtest_writel(qts, PA, VAL_PA);
    pvu_map_page(qts, 1, VA, PA);
    prepare(qts, 6);
    qtest_writel(qts, P1_M2_CPU0_WMST, EPRIO_RESET | ATYPE(1));
    qtest_writel(qts, r5s[6].soc + 0x10000, 0x5a5a1234);
    put_copy(qts, 6, R5_BTCM, VA);
    run(qts, 6);
    g_assert_true(poll_word(qts, PA, 0x5a5a1234));
    g_assert_cmphex(qtest_readl(qts, VA), ==, VAL_VA);
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, 0);
    qtest_quit(qts);
}

static void test_pbdg(void)
{
    QTestState *qts = start();

    qtest_writel(qts, PBDG_PA + 0x14, VAL_PBDG);
    pvu_map_page(qts, 1, UART0_LSR & ~0xfffu, PBDG_PA);
    for (int n = 2; n < 6; n++) {
        prepare(qts, n);
    }
    /* R5FSS1 core 0: PBDG_RMST0 ATYPE 1 */
    qtest_writel(qts, PSW_M1_PBDG_RMST0, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 4, UART0_LSR, DDR_OUT);
    run(qts, 4);
    /* R5FSS0 core 1: CBASS_IPPHY_SAFE0 PBDG_RMST1 ATYPE 1 */
    qtest_writel(qts, IPPHY_M0_PBDG_RMST1, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 3, UART0_LSR, DDR_OUT + 4);
    run(qts, 3);
    /* R5FSS0 core 0: its memory map ATYPE 1, its PBDG map at reset */
    qtest_writel(qts, P0_CPU0_RMST, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 2, UART0_LSR, DDR_OUT + 8);
    run(qts, 2);
    g_assert_true(poll_word(qts, DDR_OUT, VAL_PBDG));
    g_assert_true(poll_word(qts, DDR_OUT + 4, VAL_PBDG));
    /* core 0 of R5FSS0 done (its wfi): UART0 read, not the DDR page */
    g_assert_true(poll_wfi(qts, 2));
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 8), !=, VAL_PBDG);
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, 0);
    qtest_quit(qts);
}

static void test_fault(void)
{
    QTestState *qts = start();

    qtest_writel(qts, VA, VAL_VA);
    qtest_writel(qts, r5s[6].soc + 0x10000, 0x5a5a5678);
    pvu_on(qts, 1);
    for (int n = 4; n < 7; n++) {
        prepare(qts, n);
    }
    /* R5FSS1 core 0 read: CPU0_RMST, Route ID 2692, Priv ID 214 */
    qtest_writel(qts, P1_M1_CPU0_RMST, ATYPE(1) | VIRTID(5));
    put_copy(qts, 4, VA, DDR_OUT);
    run(qts, 4);
    g_assert_true(poll_fault(qts, 1));
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, PVU1_HEADER0);
    g_assert_cmphex(pvu_reg(qts, 1, HEADER1), ==, 1u << 16);
    g_assert_cmphex(pvu_reg(qts, 1, DATA0), ==, VA);
    g_assert_cmphex(pvu_reg(qts, 1, DATA2), ==,
                    2692u << 16 | D2_READ | D2_PRIV | 214);
    settle(qts);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT), ==, 0);
    pvu_clear(qts, 1);
    /* R5FSS1 core 1 write: CPU1_WMST, Route ID 2695, Priv ID 215 */
    qtest_writel(qts, P1_M1_CPU1_WMST, ATYPE(1) | VIRTID(5));
    qtest_writel(qts, r5s[5].soc + 0x10000, 0x5a5a4321);
    put_copy(qts, 5, R5_BTCM, VA);
    run(qts, 5);
    g_assert_true(poll_fault(qts, 1));
    g_assert_cmphex(pvu_reg(qts, 1, DATA0), ==, VA);
    g_assert_cmphex(pvu_reg(qts, 1, DATA2), ==,
                    2695u << 16 | D2_WRITE | D2_PRIV | 215);
    g_assert_cmphex(qtest_readl(qts, VA), ==, VAL_VA);
    pvu_clear(qts, 1);
    /* R5FSS2 core 0 peripheral-port write: PBDG_WMST0, 555, Priv ID 216 */
    qtest_writel(qts, PSW_M2_PBDG_WMST0, ATYPE(1) | VIRTID(5));
    put_copy(qts, 6, R5_BTCM, UART0_LSR - 0x14 + 0x1c);
    run(qts, 6);
    g_assert_true(poll_fault(qts, 1));
    g_assert_cmphex(pvu_reg(qts, 1, DATA0), ==, UART0_LSR - 0x14 + 0x1c);
    g_assert_cmphex(pvu_reg(qts, 1, DATA2), ==,
                    555u << 16 | D2_WRITE | D2_PRIV | 216);
    qtest_quit(qts);
}

static void test_orderid(void)
{
    QTestState *qts = start();

    qtest_writel(qts, VA, VAL_VA);
    qtest_writel(qts, PA, VAL_PA);
    pvu_map_page(qts, 0, VA, PA);
    pvu_on(qts, 1);
    for (int n = 4; n < 6; n++) {
        prepare(qts, n);
    }
    /* ORDERID 10: PVU0 (10-15), which maps the page */
    qtest_writel(qts, P1_M1_CPU0_RMST, ATYPE(1) | ORDERID(10));
    put_copy(qts, 4, VA, DDR_OUT);
    run(qts, 4);
    g_assert_true(poll_word(qts, DDR_OUT, VAL_PA));
    g_assert_cmphex(pvu_reg(qts, 0, HEADER0), ==, 0);
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, 0);
    /* ORDERID 9: PVU1 (0-9), empty: a miss logged there, none in PVU0 */
    qtest_writel(qts, P1_M1_CPU1_RMST, ATYPE(1) | ORDERID(9));
    put_copy(qts, 5, VA, DDR_OUT + 4);
    run(qts, 5);
    g_assert_true(poll_fault(qts, 1));
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, PVU1_HEADER0);
    g_assert_cmphex(pvu_reg(qts, 1, HEADER1), ==, 0);
    g_assert_cmphex(pvu_reg(qts, 1, DATA2) >> 16, ==, 2694);
    g_assert_cmphex(pvu_reg(qts, 0, HEADER0), ==, 0);
    settle(qts);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 4), ==, 0);
    qtest_quit(qts);
}

static void test_secure(void)
{
    QTestState *qts = start();

    qtest_writel(qts, VA, VAL_VA);
    qtest_writel(qts, PA, VAL_PA);
    qtest_writel(qts, VA2, VAL_VA2);
    qtest_writel(qts, PA2, VAL_SEC);
    pvu_map_entry(qts, 1, 0, VA, PA, false);
    pvu_map_entry(qts, 1, 1, VA2, PA2, true);
    for (int n = 0; n < 6; n++) {
        prepare(qts, n);
    }
    /* MCU R5FSS0 core 0 (secure) misses the PSECURE 0 page */
    qtest_writel(qts, MCU_CPU0_RMST, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 0, VA, DDR_OUT);
    run(qts, 0);
    g_assert_true(poll_fault(qts, 1));
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, PVU1_HEADER0);
    g_assert_cmphex(pvu_reg(qts, 1, HEADER1), ==, 0);
    g_assert_cmphex(pvu_reg(qts, 1, DATA0), ==, VA);
    g_assert_cmphex(pvu_reg(qts, 1, DATA2), ==,
                    4077u << 16 | D2_READ | D2_PRIV | D2_SECURE | 96);
    settle(qts);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT), ==, 0);
    pvu_clear(qts, 1);
    /* MCU core 1 reads the PSECURE 1 page; R5FSS0 core 0 the PSECURE 0 one */
    qtest_writel(qts, MCU_CPU1_RMST, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 1, VA2, DDR_OUT + 4);
    run(qts, 1);
    qtest_writel(qts, P0_CPU0_RMST, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 2, VA, DDR_OUT + 8);
    run(qts, 2);
    g_assert_true(poll_word(qts, DDR_OUT + 4, VAL_SEC));
    g_assert_true(poll_word(qts, DDR_OUT + 8, VAL_PA));
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, 0);
    /* R5FSS0 core 1 (non-secure) misses the PSECURE 1 page */
    g_assert_cmphex(qtest_readl(qts, ISC_P0_C1R_DEF), ==, 0xd54a);
    qtest_writel(qts, P0_CPU1_RMST, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 3, VA2, DDR_OUT + 12);
    run(qts, 3);
    g_assert_true(poll_fault(qts, 1));
    g_assert_cmphex(pvu_reg(qts, 1, DATA0), ==, VA2);
    g_assert_cmphex(pvu_reg(qts, 1, DATA2), ==,
                    2690u << 16 | D2_READ | D2_PRIV | 213);
    settle(qts);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 12), ==, 0);
    pvu_clear(qts, 1);
    /* R5FSS1 core 0: its ISC gives SEC Ah and Priv-ID 42h */
    qtest_writel(qts, ISC_P1_M1_C0R_DEF, ISC_SEC | 0x42u << 8 | 0x4a);
    qtest_writel(qts, P1_M1_CPU0_RMST, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 4, VA3, DDR_OUT + 16);
    run(qts, 4);
    g_assert_true(poll_fault(qts, 1));
    g_assert_cmphex(pvu_reg(qts, 1, DATA0), ==, VA3);
    g_assert_cmphex(pvu_reg(qts, 1, DATA2), ==,
                    2692u << 16 | D2_READ | D2_PRIV | D2_SECURE | 0x42);
    pvu_clear(qts, 1);
    /* R5FSS1 core 1: SEC Ah in its ISC, reads the PSECURE 1 page */
    qtest_writel(qts, ISC_P1_M1_C1R_DEF, ISC_SEC | 0xd7u << 8 | 0x4a);
    qtest_writel(qts, P1_M1_CPU1_RMST, EPRIO_RESET | ATYPE(1));
    put_copy(qts, 5, VA2, DDR_OUT + 20);
    run(qts, 5);
    g_assert_true(poll_word(qts, DDR_OUT + 20, VAL_SEC));
    g_assert_cmphex(pvu_reg(qts, 1, HEADER0), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return g_test_run();
    }
    qtest_add_func("/j784s4-r5-qos/translate", test_translate);
    qtest_add_func("/j784s4-r5-qos/write", test_write);
    qtest_add_func("/j784s4-r5-qos/pbdg", test_pbdg);
    qtest_add_func("/j784s4-r5-qos/fault", test_fault);
    qtest_add_func("/j784s4-r5-qos/orderid", test_orderid);
    qtest_add_func("/j784s4-r5-qos/secure", test_secure);
    return g_test_run();
}
