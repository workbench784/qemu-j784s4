/*
 * QTest: behaviour cases of the J784S4's pulsar0_mem_cbass0
 * (MAIN R5FSS0's memory interconnect; register workbook 20250808 sheet
 * 226; TRM SPRUJ52E 3.2.3.1 ISC, 3.2.5 null errors)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * /j784s4-r5fss0-mem-cbass/err-regs: pulsar0_mem_cbass_ERR at
 * 0x02A90000: EXCEPTION_LOGGING_HEADER0/1 and DATA0-3 read 0 at reset,
 * ERR_EOI keeps bits 15:0 (R/W), RAW_STAT R/W1TS feeding ENABLED_STAT
 * through ENABLE_SET/CLR.
 *
 * /j784s4-r5fss0-mem-cbass/isc-pass-sec: MAIN R5FSS0 core 0 (released
 * over TISCI as Linux's remoteproc does) stores to the hole 0x40108000
 * over its main memory port (CPU0_WMST, Route ID 2689) through the
 * pulsar0_mem_cbass0 ISC endpoint 0x458C8400: its default region set to
 * PASS with PRIV_ID 0x5A and SEC Ah: MCU_CBASS0_ERR captures the store
 * with the core's own Priv-ID 0xD4 (passed through, not 0x5A) and the
 * secure bit set.
 *
 * /j784s4-r5fss0-mem-cbass/isc-region: the same store with region 0
 * over the hole's page in channel mode (CH_MODE, PRIV_ID 0x66) and
 * region 1 over it in address mode (NOPRIV 01b, PRIV_ID 0x77): the
 * channel-mode region does not match a CPU access (the model's reading,
 * HW-VERIFY at isc_match()), region 1 does: Priv-ID 0x77, priv cleared.
 * pulsar0_mem_cbass_ERR records neither: MCU_CBASS0 decodes the hole.
 *
 * /j784s4-r5fss0-mem-cbass/r5f-secure (TRM 3.2.3.1, 3.2.5, 9.2.2.2.3): an
 * R5F core's secure bit, with its ISCs at reset, is the same at the
 * null-error logger and at the CLEC (the model's reading,
 * ti_j784s4_who_issued_secure(): MCU cores secure, MAIN cores
 * non-secure). MCU R5FSS0 core 0, then MAIN R5FSS0 core 0, each store to
 * the hole (a data abort; MCU_CBASS0_ERR DATA2 SECURE set for the MCU
 * core, clear for the MAIN one) and read CLEC MRR_1 (S = 1 at reset:
 * the MCU core reads 81010000h, the MAIN core's non-secure read takes a
 * data abort).
 *
 * The vCPUs run (TCG) with the tispl-mini firmware path so A72 CPU 0
 * waits in WFI, as j784s4-pulsar1-cbass-test (whose TISCI helpers these
 * are). Waits are bounded, 5 s each. The hole store takes the core's data
 * abort, so the program's mark after it is never written (not polled).
 *
 * Copyright (c) 2026 Vectorfield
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
#define ST_LOCKSTEP_PERMITTED 0x100
#define R5_CFG_LOCKSTEP     0x100

#define CPU0_ENTRY          0x70000000ULL
#define DDR_OUT             0x80001000ULL

/* _ERR blocks (TRM Table 2-1; the workbook's ERR regions) */
#define P0_MEM_ERR          0x02a90000ULL
#define MCU_ERR             0x47100000ULL
#define HDR0                0x24
#define DATA0               0x2c
#define DATA1               0x30
#define DATA2               0x34
#define DATA3               0x38
#define RAW                 0x50
#define ENABLED             0x54
#define ENABLE_SET          0x58
#define ENABLE_CLR          0x5c
#define EOI                 0x60

/* pulsar0_mem_cbass0 ISC (sheet 226 _ISC region): CPU0_WMST, 4 regions */
#define ISC_P0_C0W          0x458c8400ULL
#define ISC_DEF             0x80
#define ISC_START_L         0x10
#define ISC_START_H         0x14
#define ISC_END_L           0x18
#define ISC_END_H           0x1c

#define HOLE_MCU            0x40108000ULL   /* MCU_DCC0 .. MCU_DCC1 */

typedef struct R5 {
    uint8_t proc;
    uint32_t dev;
    uint64_t soc;           /* ATCM in the SoC map */
} R5;

/* MAIN R5FSS0 core 0 (j784s4-r5cores-test r5s[2]) */
static const R5 r5_p0 = { 0x06, 339, 0x05c00000 };
/* MCU R5FSS0 core 0 (j784s4-r5-qos-test r5s[0]) */
static const R5 r5_mcu0 = { 0x01, 346, 0x41000000 };

/* CLEC MRR_1 (TI U-Boot CLEC_MRR_REG(1)), S = 1 at reset */
#define CLEC_MRR_1          0x78011000ULL
#define MRR_RESET           0x81010000u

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

static bool set_config(QTestState *qts, uint8_t id, uint32_t clr)
{
    Msg m = msg(SET_CONFIG);

    m.b[8] = id;
    stl_le_p(&m.b[9], 0);           /* boot vector 0: the ATCM */
    stl_le_p(&m.b[17], R5_CFG);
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

/* Linux's order (k3_r5_rproc_configure): request, halt, configure, on */
static void prepare(QTestState *qts, const R5 *r)
{
    uint32_t clr = get_status(qts, r->proc) & ST_LOCKSTEP_PERMITTED ?
                   R5_CFG_LOCKSTEP : 0;

    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config(qts, r->proc, clr));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(set_resets(qts, r->dev, 0));
}

static void release(QTestState *qts, const R5 *r)
{
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
}

/*
 * ARM, at the core's ATCM (0 in its view): vectors (reset to 0x40, the
 * others spin), then r1 = [rd]; [wr1] = r1; [wr2] = r1; [mark] = val;
 * wfi; b .-4.
 */
static void put_prog(QTestState *qts, const R5 *r, uint32_t rd, uint32_t wr1,
                     uint32_t wr2, uint32_t mark, uint32_t val)
{
    static const uint32_t code[] = {
        0xe59f0024,         /* 0x40 ldr r0, [pc, #0x24] -> 0x6c */
        0xe5901000,         /* 0x44 ldr r1, [r0] */
        0xe59f2020,         /* 0x48 ldr r2, [pc, #0x20] -> 0x70 */
        0xe5821000,         /* 0x4c str r1, [r2] */
        0xe59f301c,         /* 0x50 ldr r3, [pc, #0x1c] -> 0x74 */
        0xe5831000,         /* 0x54 str r1, [r3] */
        0xe59f4018,         /* 0x58 ldr r4, [pc, #0x18] -> 0x78 */
        0xe59f5018,         /* 0x5c ldr r5, [pc, #0x18] -> 0x7c */
        0xe5845000,         /* 0x60 str r5, [r4] */
        0xe320f003,         /* 0x64 wfi */
        0xeafffffd,         /* 0x68 b 0x64 */
    };
    const uint32_t lit[] = { rd, wr1, wr2, mark, val };

    qtest_writel(qts, r->soc, 0xea00000e);              /* b 0x40 */
    for (int i = 1; i < 8; i++) {
        qtest_writel(qts, r->soc + 4 * i, 0xeafffffe);  /* b . */
    }
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, r->soc + 0x40 + 4 * i, code[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(lit); i++) {
        qtest_writel(qts, r->soc + 0x6c + 4 * i, lit[i]);
    }
}

/*
 * ARM, at the core's ATCM: vectors (reset to 0x40, data abort to 0x100,
 * the others spin); SCTLR TE and V cleared; a store to HOLE_MCU, its
 * abort flag (r11) to [out]; r1 = 0, r1 = [CLEC_MRR_1], r1 to [out + 4],
 * its abort flag to [out + 8]; 0x600d to [out + 12]; wfi. The abort
 * handler sets r11 and returns past the access.
 */
static void put_agree(QTestState *qts, const R5 *r, uint32_t out)
{
    static const uint32_t code[] = {
        0xee110f10,         /* 0x40 mrc p15, 0, r0, c1, c0, 0: SCTLR */
        0xe3c00101,         /* 0x44 bic r0, r0, #0x40000000: TE 0 */
        0xe3c00a02,         /* 0x48 bic r0, r0, #0x2000: V 0 */
        0xee010f10,         /* 0x4c mcr p15, 0, r0, c1, c0, 0 */
        0xf57ff06f,         /* 0x50 isb */
        0xe3a0b000,         /* 0x54 mov r11, #0 */
        0xe59f2060,         /* 0x58 ldr r2, [pc, #0x60] -> 0xc0: out */
        0xe59f3060,         /* 0x5c ldr r3, [pc, #0x60] -> 0xc4: hole */
        0xe59f0060,         /* 0x60 ldr r0, [pc, #0x60] -> 0xc8: MRR_1 */
        0xe583b000,         /* 0x64 str r11, [r3]: the hole store */
        0xf57ff04f,         /* 0x68 dsb */
        0xe582b000,         /* 0x6c str r11, [r2]: its abort flag */
        0xe3a0b000,         /* 0x70 mov r11, #0 */
        0xe3a01000,         /* 0x74 mov r1, #0 */
        0xe5901000,         /* 0x78 ldr r1, [r0]: the CLEC read */
        0xf57ff04f,         /* 0x7c dsb */
        0xe5821004,         /* 0x80 str r1, [r2, #4] */
        0xe582b008,         /* 0x84 str r11, [r2, #8]: its abort flag */
        0xe306500d,         /* 0x88 movw r5, #0x600d */
        0xe582500c,         /* 0x8c str r5, [r2, #12]: done */
        0xe320f003,         /* 0x90 wfi */
        0xeafffffd,         /* 0x94 b 0x90 */
    };
    const uint32_t lit[] = { out, (uint32_t)HOLE_MCU, (uint32_t)CLEC_MRR_1 };

    qtest_writel(qts, r->soc, 0xea00000e);              /* b 0x40 */
    for (int i = 1; i < 8; i++) {
        qtest_writel(qts, r->soc + 4 * i, 0xeafffffe);  /* b . */
    }
    qtest_writel(qts, r->soc + 0x10, 0xea00003a);       /* b 0x100 */
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, r->soc + 0x40 + 4 * i, code[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(lit); i++) {
        qtest_writel(qts, r->soc + 0xc0 + 4 * i, lit[i]);
    }
    qtest_writel(qts, r->soc + 0x100, 0xe3a0b001);      /* mov r11, #1 */
    qtest_writel(qts, r->soc + 0x104, 0xe25ef004);      /* subs pc, lr, #4 */
}

static QTestState *start(const char *args)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,r5f=all,tispl=" FIT
                                  " -accel tcg -S %s", args);

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    for (int i = 0; i < 32; i++) {
        qtest_writel(qts, DDR_OUT + 4 * i, 0);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    while (qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff) {
        qtest_readl(qts, SP_TARGET(ANS_THREAD) + 0x3c);
    }
    return qts;
}

/* TRM 3.2.5, workbook sheet 226 _ERR region */
static void test_err_regs(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint64_t b = P0_MEM_ERR;

    for (int o = HDR0; o <= DATA3; o += 4) {
        g_assert_cmphex(qtest_readl(qts, b + o), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, b + EOI), ==, 0);
    qtest_writel(qts, b + EOI, 0xffffffff);         /* 15:0 R/W */
    g_assert_cmphex(qtest_readl(qts, b + EOI), ==, 0xffff);
    qtest_writel(qts, b + EOI, 0);
    g_assert_cmphex(qtest_readl(qts, b + EOI), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 0);
    qtest_writel(qts, b + RAW, 1);                  /* R/W1TS */
    g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, b + ENABLED), ==, 0);
    qtest_writel(qts, b + ENABLE_SET, 1);
    g_assert_cmphex(qtest_readl(qts, b + ENABLED), ==, 1);
    qtest_writel(qts, b + ENABLE_CLR, 1);
    g_assert_cmphex(qtest_readl(qts, b + ENABLED), ==, 0);
    qtest_writel(qts, b + ENABLED, 1);              /* R/W1TC */
    g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 0);
    qtest_quit(qts);
}

static void err_clear(QTestState *qts, uint64_t b)
{
    qtest_writel(qts, b + ENABLED, 1);
    g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 0);
}

/* Run R5FSS0 core 0's store to the hole; return MCU_CBASS0_ERR DATA2. */
static uint32_t store_to_hole(QTestState *qts)
{
    err_clear(qts, MCU_ERR);
    err_clear(qts, P0_MEM_ERR);
    release(qts, &r5_p0);
    g_assert_true(poll_word(qts, MCU_ERR + RAW, 1));
    /*
     * The null error answers the store with an error response: the core
     * takes its data abort (vector 0x10 spins) and never writes the mark
     * at DDR_OUT, as in j784s4-pulsar1-cbass-test's mem-isc case.
     */
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA0), ==, HOLE_MCU);
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA3), ==, 4);
    /* MCU_CBASS0 decodes the hole, not pulsar0_mem_cbass0 */
    g_assert_cmphex(qtest_readl(qts, P0_MEM_ERR + RAW), ==, 0);
    return qtest_readl(qts, MCU_ERR + DATA2);
}

/* TRM 3.2.3.1 / Figure 3-3: PASS keeps the master's Priv-ID; SEC Ah */
static void test_isc_pass_sec(void)
{
    QTestState *qts = start("");

    prepare(qts, &r5_p0);
    put_prog(qts, &r5_p0, DDR_OUT + 0x40, HOLE_MCU, DDR_OUT + 0x44,
             DDR_OUT, 0x11);
    /* default region: PASS, SEC Ah, PRIV_ID 0x5A (not used: PASS) */
    qtest_writel(qts, ISC_P0_C0W + ISC_DEF, 0x002a5a00);
    g_assert_cmphex(qtest_readl(qts, ISC_P0_C0W + ISC_DEF), ==, 0x002a5a4a);
    /* ROUTEID 2689 (0xA81), WRITE, PRIV, SECURE, PRIV_ID 0xD4 (passed) */
    g_assert_cmphex(store_to_hole(qts), ==, 0x0a8123d4);
    qtest_quit(qts);
}

/* TRM 3.2.3.1: regions by address; CH_MODE selects channel matching */
static void test_isc_region(void)
{
    QTestState *qts = start("");

    prepare(qts, &r5_p0);
    put_prog(qts, &r5_p0, DDR_OUT + 0x40, HOLE_MCU, DDR_OUT + 0x44,
             DDR_OUT, 0x11);
    for (int r = 0; r < 2; r++) {
        uint64_t rg = ISC_P0_C0W + 0x20 * r;

        qtest_writel(qts, rg + ISC_START_L, (uint32_t)HOLE_MCU);
        qtest_writel(qts, rg + ISC_START_H, 0);
        qtest_writel(qts, rg + ISC_END_L, (uint32_t)HOLE_MCU);
        qtest_writel(qts, rg + ISC_END_H, 0);
    }
    /* region 0: CH_MODE, ENABLE Ah, PRIV_ID 0x66 */
    qtest_writel(qts, ISC_P0_C0W, 0x0000662a);
    g_assert_cmphex(qtest_readl(qts, ISC_P0_C0W), ==, 0x0000662a);
    /* region 1: address mode, NOPRIV 01b, ENABLE Ah, PRIV_ID 0x77 */
    qtest_writel(qts, ISC_P0_C0W + 0x20, 0x0400770a);
    g_assert_cmphex(qtest_readl(qts, ISC_P0_C0W + 0x20), ==, 0x0400770a);
    /* ROUTEID 2689 (0xA81), WRITE, priv cleared, non-secure, 0x77 */
    g_assert_cmphex(store_to_hole(qts), ==, 0x0a812077);
    qtest_quit(qts);
}

/*
 * Run @r's put_agree() program with its results at @out; return
 * MCU_CBASS0_ERR DATA2 of its hole store.
 */
static uint32_t run_agree(QTestState *qts, const R5 *r, uint64_t out)
{
    uint32_t d2;

    err_clear(qts, MCU_ERR);
    release(qts, r);
    g_assert_true(poll_word(qts, out + 12, 0x600d));
    g_assert_cmphex(qtest_readl(qts, out), ==, 1);     /* the hole: abort */
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA0), ==, HOLE_MCU);
    d2 = qtest_readl(qts, MCU_ERR + DATA2);
    err_clear(qts, MCU_ERR);
    return d2;
}

/*
 * TRM 3.2.3.1 (the ISC passes the secure bit at reset), 3.2.5 (DATA2
 * SECURE), 9.2.2.2.3 (a non-secure access to an S = 1 event's MRR is a
 * privilege error): one secure bit per core on both paths.
 */
static void test_r5f_secure(void)
{
    QTestState *qts = start("");
    const uint64_t out_m = DDR_OUT + 0x20, out_p = DDR_OUT + 0x40;
    uint32_t d2;

    prepare(qts, &r5_mcu0);
    prepare(qts, &r5_p0);
    put_agree(qts, &r5_mcu0, out_m);
    put_agree(qts, &r5_p0, out_p);

    /* MCU R5FSS0 core 0: ROUTEID 4076 (0xFEC), WRITE, PRIV, SECURE, 96 */
    d2 = run_agree(qts, &r5_mcu0, out_m);
    g_assert_cmphex(d2, ==, 0x0fec2360);
    /* secure at the CLEC too: MRR_1 read, no abort */
    g_assert_cmphex(qtest_readl(qts, out_m + 4), ==, MRR_RESET);
    g_assert_cmphex(qtest_readl(qts, out_m + 8), ==, 0);

    /* MAIN R5FSS0 core 0: ROUTEID 2689 (0xA81), WRITE, PRIV, 0xD4 */
    d2 = run_agree(qts, &r5_p0, out_p);
    g_assert_cmphex(d2, ==, 0x0a8122d4);
    /* non-secure at the CLEC too: MRR_1 read refused (data abort) */
    g_assert_cmphex(qtest_readl(qts, out_p + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, out_p + 8), ==, 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-r5fss0-mem-cbass/err-regs", test_err_regs);
    qtest_add_func("/j784s4-r5fss0-mem-cbass/isc-pass-sec", test_isc_pass_sec);
    qtest_add_func("/j784s4-r5fss0-mem-cbass/isc-region", test_isc_region);
    qtest_add_func("/j784s4-r5fss0-mem-cbass/r5f-secure", test_r5f_secure);
    return g_test_run();
}
