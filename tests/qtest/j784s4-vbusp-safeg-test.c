/*
 * QTest: VBUSP source safety gasket behaviour cases
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The VBUSP source safety gaskets MCU_vdc_infra_vbusp_32b_src_safeg0
 * (0x40731000) and WKUP_vdc_infra_vbusp_32b_src_safeg0 (0x42900000)
 * (workbook sheet 246; TRM SPRUJ52E 3.2.7.3, 5.5.32.1 Table 5-197) ending
 * the MCU R5F core 0's accesses to their self-test targets (GTC0
 * 0x00A90000, PLLCTRL0 0x00410000), as TI SDL's tog test does them:
 *
 * /j784s4-vbusp-safeg/src-safeg-timeout: both gaskets
 * enabled with TIMEOUT 1 and ERR_MSK TIMEOUT set; the core reads both
 * targets: each read takes a data abort (the handler counts and skips
 * it); each gasket logs one transaction timeout: ERR_RAW/ERR TIMEOUT,
 * ERR_TM_INFO 1, ERR_VAL (VAL, read, Route ID 4077 = MCU R5FSS0 CPU0_RMST),
 * ERR_BYT 4, ERR_ADDR the target address; the ESM events MCU_ESM0 77 and
 * WKUP_ESM0 16 raised. A qtest read of the same addresses (not an MCU
 * R5F access) is not ended and logs nothing (the model's reading,
 * HW-VERIFY(bus) in hw/arm/ti-j784s4.c).
 *
 * /j784s4-vbusp-safeg/src-safeg-flush: both gaskets in flush
 * mode (FLUSH FL Fh), disabled, TIMEOUT at reset: both reads abort, no
 * timeout logged, no ESM event.
 *
 * /j784s4-vbusp-safeg/src-safeg-ext-flush: the flush input from the
 * unprotected side's reset ("ext-flush") of both gaskets high, FL 0,
 * disabled: FLUSH reads EXT_FL (bit 31), both reads abort, nothing logged,
 * no ESM event; EXT_FL is read-only, FL stays software's; the input
 * falling clears EXT_FL. The third gasket, MCU_vdc_soc_fw_vbusp_32b_
 * src_safeg1 (0x40732000, no self-test window), shows EXT_FL only.
 *
 * The MCU R5F core 0 runs (TCG) released over TISCI as Linux's
 * remoteproc does (as j784s4-pulsar1-cbass-test); A72 CPU 0 waits in
 * WFI (tispl-mini). Waits are bounded, 5 s each.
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
#define MARK                (DDR_OUT + 0x00)
#define ABORTS              (DDR_OUT + 0x04)
#define DONE                0x600dd00e

/* MCU R5FSS0 core 0 (j784s4-r5cores-test r5s[0]): processor, device, ATCM */
#define MCU_R5_PROC         0x01
#define MCU_R5_DEV          346
#define MCU_R5_ATCM         0x41000000ULL

/* gasket registers (sheet 246; hw/misc/ti-k3-stog.c) */
#define G_ENABLE            0x0c
#define G_FLUSH             0x10
#define G_TIMEOUT           0x14
#define G_ERR_RAW           0x20
#define G_ERR               0x24
#define G_ERR_MSK_SET       0x28
#define G_ERR_TM_INFO       0x30
#define G_ERR_UN_INFO       0x34
#define G_ERR_VAL           0x38
#define G_ERR_TAG           0x3c
#define G_ERR_BYT           0x40
#define G_ERR_ADDR_U        0x44
#define G_ERR_ADDR_L        0x48

#define ESM_RAW(ev)         (0x400 + 0x20 * ((ev) / 32))

/* MCU R5FSS0 CPU0_RMST (appendix Route ID sheet) */
#define RID_MCU_R5_0_READ   4077

typedef struct Gasket {
    uint64_t base;
    uint64_t target;        /* TRM Table 5-197 self-test target */
    uint64_t esm;
    int ev;
} Gasket;

static const Gasket safeg[] = {
    { 0x40731000, 0x00a90000, 0x40800000, 77 },  /* MCU_ESM0 */
    { 0x42900000, 0x00410000, 0x42080000, 16 },  /* WKUP_ESM0 */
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
static void prepare(QTestState *qts)
{
    uint32_t clr = get_status(qts, MCU_R5_PROC) & ST_LOCKSTEP_PERMITTED ?
                   R5_CFG_LOCKSTEP : 0;

    g_assert_true(proc_msg(qts, PROC_REQUEST, MCU_R5_PROC));
    g_assert_true(set_ctrl(qts, MCU_R5_PROC, R5_CTRL_HALT, 0));
    g_assert_true(set_config(qts, MCU_R5_PROC, clr));
    g_assert_true(set_device(qts, MCU_R5_DEV, DEV_ON));
    g_assert_true(set_resets(qts, MCU_R5_DEV, 0));
}

/*
 * ARM, at the core's ATCM (0 in its view): reset vector to 0x40, data
 * abort vector to 0x80, the others spin. 0x40: r1 = [A]; r1 = [B];
 * [MARK] = DONE; wfi; b .-4. 0x80 (abort mode): [ABORTS] += 1; return
 * past the aborted load (subs pc, lr, #4). Literals at 0xa0.
 */
static void put_prog(QTestState *qts, uint32_t a, uint32_t b)
{
    static const uint32_t code[] = {
        0xe59f0058,         /* 0x40 ldr r0, [pc, #0x58] -> 0xa0 */
        0xe5901000,         /* 0x44 ldr r1, [r0] */
        0xe59f0054,         /* 0x48 ldr r0, [pc, #0x54] -> 0xa4 */
        0xe5901000,         /* 0x4c ldr r1, [r0] */
        0xe59f4050,         /* 0x50 ldr r4, [pc, #0x50] -> 0xa8 */
        0xe59f5050,         /* 0x54 ldr r5, [pc, #0x50] -> 0xac */
        0xe5845000,         /* 0x58 str r5, [r4] */
        0xe320f003,         /* 0x5c wfi */
        0xeafffffd,         /* 0x60 b 0x5c */
    };
    static const uint32_t handler[] = {
        0xe59f6028,         /* 0x80 ldr r6, [pc, #0x28] -> 0xb0 */
        0xe5967000,         /* 0x84 ldr r7, [r6] */
        0xe2877001,         /* 0x88 add r7, r7, #1 */
        0xe5867000,         /* 0x8c str r7, [r6] */
        0xe25ef004,         /* 0x90 subs pc, lr, #4 */
    };
    const uint32_t lit[] = { a, b, (uint32_t)MARK, DONE, (uint32_t)ABORTS };
    const uint64_t at = MCU_R5_ATCM;

    for (int i = 0; i < 8; i++) {
        qtest_writel(qts, at + 4 * i, 0xeafffffe);      /* b . */
    }
    qtest_writel(qts, at, 0xea00000e);                  /* b 0x40 */
    qtest_writel(qts, at + 0x10, 0xea00001a);           /* b 0x80 */
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 0x40 + 4 * i, code[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(handler); i++) {
        qtest_writel(qts, at + 0x80 + 4 * i, handler[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(lit); i++) {
        qtest_writel(qts, at + 0xa0 + 4 * i, lit[i]);
    }
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all,tispl=" FIT
                                 " -accel tcg -S");

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);          /* wfi */
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);      /* b .-4 */
    for (int i = 0; i < 8; i++) {
        qtest_writel(qts, DDR_OUT + 4 * i, 0);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    while (qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff) {
        qtest_readl(qts, SP_TARGET(ANS_THREAD) + 0x3c);
    }
    return qts;
}

static void run_core(QTestState *qts)
{
    put_prog(qts, (uint32_t)safeg[0].target, (uint32_t)safeg[1].target);
    g_assert_true(set_ctrl(qts, MCU_R5_PROC, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, MARK, DONE));
}

/* TRM 3.2.7.3.2.1, 3.2.7.3.3.1; sheet 246 */
static void test_src_safeg_timeout(void)
{
    QTestState *qts = start();

    prepare(qts);
    for (int i = 0; i < ARRAY_SIZE(safeg); i++) {
        uint64_t b = safeg[i].base;

        qtest_writel(qts, b + G_TIMEOUT, 1);
        qtest_writel(qts, b + G_ERR_MSK_SET, 1);        /* TIMEOUT */
        qtest_writel(qts, b + G_ENABLE, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_RAW), ==, 0);
    }
    run_core(qts);
    g_assert_cmphex(qtest_readl(qts, ABORTS), ==, 2);

    for (int i = 0; i < ARRAY_SIZE(safeg); i++) {
        uint64_t b = safeg[i].base;
        uint64_t raw = safeg[i].esm + ESM_RAW(safeg[i].ev);
        uint32_t bit = 1u << (safeg[i].ev % 32);

        g_test_message("gasket 0x%" PRIx64 ", target 0x%" PRIx64,
                       b, safeg[i].target);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_RAW), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_TM_INFO), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_UN_INFO), ==, 0);
        /* VAL, TYP 0 (timeout), DIR 0 (read), RID */
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_VAL), ==,
                        (RID_MCU_R5_0_READ << 16) | 1);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_TAG), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_BYT), ==, 4);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_ADDR_U), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_ADDR_L), ==,
                        (uint32_t)safeg[i].target);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, bit);

        /* not an MCU R5F access: the gasket lets it pass, logs nothing */
        qtest_readl(qts, safeg[i].target);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_TM_INFO), ==, 1);

        /* service (3.2.7.3.3.1): count serviced, clear ERR, the ESM */
        qtest_writel(qts, b + G_ERR_TM_INFO, 1);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_TM_INFO), ==, 0);
        qtest_writel(qts, b + G_ERR, 1);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_RAW), ==, 0);
        qtest_writel(qts, raw + 4, bit);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
    }
    qtest_quit(qts);
}

/* TRM 3.2.7.3.1: flush mode ends the access, no timeout, no event */
static void test_src_safeg_flush(void)
{
    QTestState *qts = start();

    prepare(qts);
    for (int i = 0; i < ARRAY_SIZE(safeg); i++) {
        uint64_t b = safeg[i].base;

        qtest_writel(qts, b + G_ERR_MSK_SET, 7);
        qtest_writel(qts, b + G_FLUSH, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + G_FLUSH) & 0xf, ==, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + G_ENABLE), ==, 0);
    }
    run_core(qts);
    g_assert_cmphex(qtest_readl(qts, ABORTS), ==, 2);

    for (int i = 0; i < ARRAY_SIZE(safeg); i++) {
        uint64_t b = safeg[i].base;
        uint64_t raw = safeg[i].esm + ESM_RAW(safeg[i].ev);
        uint32_t bit = 1u << (safeg[i].ev % 32);

        g_test_message("gasket 0x%" PRIx64 ", target 0x%" PRIx64,
                       b, safeg[i].target);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_RAW), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_TM_INFO), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_VAL), ==, 0);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
    }
    qtest_quit(qts);
}

/* TRM 3.2.7.3, 3.2.7.3.1 (EXT_FL), 3.2.7.3.4.2: the hardware flush */
static void test_src_safeg_ext_flush(void)
{
    static const char *const name[] = {
        "/machine/soc/mcu-infra-src-safeg0",
        "/machine/soc/wkup-infra-src-safeg0",
    };
    const uint64_t fw1 = 0x40732000;    /* MCU_vdc_soc_fw src_safeg1 */
    QTestState *qts = start();

    prepare(qts);
    for (int i = 0; i < ARRAY_SIZE(safeg); i++) {
        uint64_t b = safeg[i].base;

        qtest_writel(qts, b + G_ERR_MSK_SET, 7);
        g_assert_cmphex(qtest_readl(qts, b + G_FLUSH), ==, 0);
        qtest_set_irq_in(qts, name[i], "ext-flush", 0, 1);
        g_assert_cmphex(qtest_readl(qts, b + G_FLUSH), ==, 0x80000000);
        /* EXT_FL read-only: a write of 0 leaves it, FL is software's */
        qtest_writel(qts, b + G_FLUSH, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_FLUSH), ==, 0x80000000);
        g_assert_cmphex(qtest_readl(qts, b + G_ENABLE), ==, 0);
    }
    run_core(qts);
    g_assert_cmphex(qtest_readl(qts, ABORTS), ==, 2);

    for (int i = 0; i < ARRAY_SIZE(safeg); i++) {
        uint64_t b = safeg[i].base;
        uint64_t raw = safeg[i].esm + ESM_RAW(safeg[i].ev);
        uint32_t bit = 1u << (safeg[i].ev % 32);

        g_test_message("gasket 0x%" PRIx64 ", target 0x%" PRIx64,
                       b, safeg[i].target);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_RAW), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_TM_INFO), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_ERR_VAL), ==, 0);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
        qtest_writel(qts, b + G_FLUSH, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + G_FLUSH), ==, 0x8000000f);
        qtest_writel(qts, b + G_FLUSH, 0);
        qtest_set_irq_in(qts, name[i], "ext-flush", 0, 0);
        g_assert_cmphex(qtest_readl(qts, b + G_FLUSH), ==, 0);
    }

    g_assert_cmphex(qtest_readl(qts, fw1 + G_FLUSH), ==, 0);
    qtest_set_irq_in(qts, "/machine/soc/mcu-soc-fw-src-safeg1",
                     "ext-flush", 0, 1);
    g_assert_cmphex(qtest_readl(qts, fw1 + G_FLUSH), ==, 0x80000000);
    qtest_set_irq_in(qts, "/machine/soc/mcu-soc-fw-src-safeg1",
                     "ext-flush", 0, 0);
    g_assert_cmphex(qtest_readl(qts, fw1 + G_FLUSH), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vbusp-safeg/src-safeg-timeout",
                   test_src_safeg_timeout);
    qtest_add_func("/j784s4-vbusp-safeg/src-safeg-flush",
                   test_src_safeg_flush);
    qtest_add_func("/j784s4-vbusp-safeg/src-safeg-ext-flush",
                   test_src_safeg_ext_flush);
    return g_test_run();
}
