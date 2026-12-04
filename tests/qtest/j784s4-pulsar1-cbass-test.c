/*
 * QTest: the J784S4 pulsar1 CBASSes (MAIN R5FSS1/R5FSS2's interconnect)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Workbook modules 228_pulsar1_mem_cbass0 and
 * 229_pulsar1_periph_switch_cbass (TRM SPRUJ52E 3.2): their ISCs
 * (3.2.3.1) acting on the R5F cores that issue through them, their
 * _ERR blocks and their QoS maps.
 *
 * /j784s4-pulsar1-cbass/regs: the _ERR blocks (0x02A92000, 0x02A95000)
 * at TI's resets (PID 6600D101h), RAW_STAT R/W1TS, ENABLED_STAT W1TC,
 * ENABLE_SET/CLR, EOI R/W; the ISC defaults of all 16 endpoints (PRIV_ID
 * = the core's default Priv-ID 0xD6-0xD9, DEF_CONTROL with DEF and
 * ENABLE Ah) and their R/W, read-only and LOCK fields; QoS MAP0 resets.
 *
 * /j784s4-pulsar1-cbass/mem-isc: MAIN R5FSS1 core 0 and R5FSS2 core 0
 * (CPUs, released over TISCI as Linux's remoteproc does) each store to
 * the hole 0x40108000 over their main memory port (CPU0_WMST, Route IDs
 * 2693 and 2697). R5FSS1's pulsar1_mem_cbass0 ISC default region set to
 * Priv-ID 0x5A with SEC = Ah, R5FSS2's region 0 over that page to
 * Priv-ID 0x66 with NOPRIV bit 0: MCU_CBASS0_ERR (0x47100000) captures
 * each store with the rewritten Priv-ID, secure and priv bits.
 *
 * /j784s4-pulsar1-cbass/periph-isc: the same two cores read and write in
 * their VBUSM peripheral port window (0x02000000-0x03FFFFFF, TRM Table
 * 6-17): the -d unimp line names the PBDG Route IDs (R5FSS1 core 0
 * PBDG_RMST0/WMST0 538/539, R5FSS2 core 0 554/555; appendix
 * 008-route-id.csv) and the Priv-ID through the pulsar1_periph_switch
 * ISC: defaults 214 and 216, R5FSS2's PBDG_WMST0 region 0 over the page
 * gives 0x77 to its write only.
 *
 * /j784s4-pulsar1-cbass/isc-target: what the ISC's outgoing Priv-ID,
 * secure and priv bits do at the targets of these cores' main-port
 * writes. MCU MSRAM's firewall 1050 region 1 allows only Priv-ID 0x5A,
 * non-secure user write; the CLEC refuses a non-secure write of an event
 * whose MRR has S = 1 (TRM 9.2.2.2.3; MRR_1001 at reset). Two runs of
 * the same programs: with R5FSS1's CPU0_WMST at its default (Priv-ID
 * 0xD6, privileged) its MSRAM write is blocked (code 3, data abort), and
 * with R5FSS2's CPU0_WMST default region NONSEC its MRR_1001 write is
 * refused (data abort, MRR unchanged); then R5FSS1's default region
 * Priv-ID 0x5A, NONSEC, NOPRIV 01b passes the firewall, and R5FSS2's
 * region 0 over the MRR's page with SEC Ah makes the write secure: it
 * lands.
 *
 * The vCPUs run (TCG) with the tispl-mini firmware path so A72 CPU 0
 * waits in WFI, as j784s4-r5cores-test. Waits are bounded, 5 s each.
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
#define P1_MEM_ERR          0x02a92000ULL
#define P1_PERIPH_ERR       0x02a95000ULL
#define MCU_ERR             0x47100000ULL
#define ERR_PID             0x00
#define ERR_DEST_ID         0x04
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

/* ISC endpoints (workbook sheets 229-228 and 230-229, 4 regions each) */
#define ISC_P1_MEM          0x458d8000ULL   /* MAIN_1 CPU0_RMST .. */
#define ISC_P1_PERIPH       0x458ca000ULL   /* MAIN_1 PBDG_RMST0 .. */
#define ISC_STRIDE          0x400
#define ISC_DEF             0x80            /* DEF_CONTROL: 4 regions */
#define ISC_START_L         0x10
#define ISC_START_H         0x14
#define ISC_END_L           0x18
#define ISC_END_H           0x1c

#define HOLE_MCU            0x40108000ULL   /* MCU_DCC0 .. MCU_DCC1 */
#define PBDG_AT             0x02070000ULL   /* in the VBUSM periph window */

typedef struct R5 {
    uint8_t proc;
    uint32_t dev;
    uint64_t soc;           /* ATCM in the SoC map */
} R5;

/* MAIN R5FSS1 core 0, MAIN R5FSS2 core 0 (j784s4-r5cores-test r5s[4, 6]) */
static const R5 r5_p1 = { 0x08, 341, 0x05e00000 };
static const R5 r5_p2 = { 0x0a, 343, 0x05900000 };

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
 * The data abort vector (0x10) branches to 0x80: [mark] = val; b .
 * (ARM, after put_prog()).
 */
static void put_abort(QTestState *qts, const R5 *r, uint32_t mark,
                      uint32_t val)
{
    static const uint32_t code[] = {
        0xe59f4008,         /* 0x80 ldr r4, [pc, #8] -> 0x90 */
        0xe59f5008,         /* 0x84 ldr r5, [pc, #8] -> 0x94 */
        0xe5845000,         /* 0x88 str r5, [r4] */
        0xeafffffe,         /* 0x8c b . */
    };

    qtest_writel(qts, r->soc + 0x10, 0xea00001a);       /* b 0x80 */
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, r->soc + 0x80 + 4 * i, code[i]);
    }
    qtest_writel(qts, r->soc + 0x90, mark);
    qtest_writel(qts, r->soc + 0x94, val);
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

/* TRM 3.2.5 / workbook ERR regions; 3.2.3.1 ISC; 3.2.1 QoS */
static void test_regs(void)
{
    static const uint64_t errs[] = { P1_MEM_ERR, P1_PERIPH_ERR };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(errs); i++) {
        uint64_t b = errs[i];

        g_assert_cmphex(qtest_readl(qts, b + ERR_PID), ==, 0x6600d101);
        g_assert_cmphex(qtest_readl(qts, b + ERR_DEST_ID), ==, 0);
        for (int o = HDR0; o <= DATA3; o += 4) {
            g_assert_cmphex(qtest_readl(qts, b + o), ==, 0);
        }
        g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 0);
        qtest_writel(qts, b + ERR_PID, 0);          /* R */
        g_assert_cmphex(qtest_readl(qts, b + ERR_PID), ==, 0x6600d101);
        qtest_writel(qts, b + ERR_DEST_ID, 0xffffffff); /* DEST_ID 7:0 */
        g_assert_cmphex(qtest_readl(qts, b + ERR_DEST_ID), ==, 0xff);
        qtest_writel(qts, b + RAW, 1);              /* R/W1TS */
        g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + ENABLED), ==, 0);
        qtest_writel(qts, b + ENABLE_SET, 1);
        g_assert_cmphex(qtest_readl(qts, b + ENABLE_SET), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + ENABLED), ==, 1);
        qtest_writel(qts, b + ENABLED, 1);          /* R/W1TC */
        g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + ENABLED), ==, 0);
        qtest_writel(qts, b + ENABLE_CLR, 1);
        g_assert_cmphex(qtest_readl(qts, b + ENABLE_SET), ==, 0);
        qtest_writel(qts, b + EOI, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + EOI), ==, 0xffff);
    }

    /*
     * 8 endpoints each, 0x400 apart (MAIN_1 core 0 R, W, core 1 R, W,
     * then MAIN_2 at + 0x1000); Priv-IDs 0xD6 + (R5FSS - 1) * 2 + core
     */
    for (int m = 0; m < 2; m++) {
        uint64_t ep = m ? ISC_P1_PERIPH : ISC_P1_MEM;

        for (int i = 0; i < 8; i++, ep += ISC_STRIDE) {
            uint32_t pid = 0xd6 + i / 2;

            for (int r = 0; r < 4; r++) {
                g_assert_cmphex(qtest_readl(qts, ep + 0x20 * r), ==,
                                pid << 8);
                g_assert_cmphex(qtest_readl(qts, ep + 0x20 * r + ISC_END_L),
                                ==, 0xfff);
            }
            g_assert_cmphex(qtest_readl(qts, ep + ISC_DEF), ==,
                            pid << 8 | 0x4a);
        }
    }
    /* R/W fields of region 0; DEF, END_L 11:0 read-only; LOCK freezes */
    qtest_writel(qts, ISC_P1_PERIPH, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, ISC_P1_PERIPH), ==, 0x0f3fff3f);
    qtest_writel(qts, ISC_P1_PERIPH, 0);
    g_assert_cmphex(qtest_readl(qts, ISC_P1_PERIPH), ==, 0x0f3fff3f);
    qtest_writel(qts, ISC_P1_PERIPH + 0x20 + ISC_START_H, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, ISC_P1_PERIPH + 0x20 + ISC_START_H),
                    ==, 0xffff);
    qtest_writel(qts, ISC_P1_PERIPH + 0x20 + ISC_END_L, 0x12345000);
    g_assert_cmphex(qtest_readl(qts, ISC_P1_PERIPH + 0x20 + ISC_END_L),
                    ==, 0x12345fff);
    qtest_writel(qts, ISC_P1_MEM + ISC_DEF, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, ISC_P1_MEM + ISC_DEF), ==, 0x0f3fff5a);

    /* QoS MAP0 of the first and last endpoint of each block */
    g_assert_cmphex(qtest_readl(qts, 0x45da8100), ==, 0x7000);
    g_assert_cmphex(qtest_readl(qts, 0x45da9d00), ==, 0x7000);
    g_assert_cmphex(qtest_readl(qts, 0x45dca100), ==, 0x7000);
    g_assert_cmphex(qtest_readl(qts, 0x45dcbd00), ==, 0x7000);
    qtest_quit(qts);
}

static void err_clear(QTestState *qts, uint64_t b)
{
    qtest_writel(qts, b + ENABLED, 1);
    g_assert_cmphex(qtest_readl(qts, b + RAW), ==, 0);
}

/*
 * TRM 3.2.3.1 (ISC CONTROL fields, default region) and 3.2.5 (null error
 * capture, DATA2 ROUTEID/WRITE/PRIV/SECURE/PRIV_ID): an R5F core's main
 * memory port passes its pulsar1_mem_cbass0 ISC.
 */
static void test_mem_isc(void)
{
    /* R5FSS1 CPU0_WMST and R5FSS2 CPU0_WMST endpoints */
    const uint64_t p1w = ISC_P1_MEM + 0x400, p2w = ISC_P1_MEM + 0x1400;
    QTestState *qts = start("");

    prepare(qts, &r5_p1);
    prepare(qts, &r5_p2);
    put_prog(qts, &r5_p1, DDR_OUT + 0x40, HOLE_MCU, DDR_OUT + 0x44,
             DDR_OUT, 0x11);
    put_prog(qts, &r5_p2, DDR_OUT + 0x40, HOLE_MCU + 4, DDR_OUT + 0x48,
             DDR_OUT + 4, 0x22);

    /* R5FSS1: default region, SEC Ah (secure set), PRIV_ID 0x5A */
    qtest_writel(qts, p1w + ISC_DEF, 0x000a5a00);
    g_assert_cmphex(qtest_readl(qts, p1w + ISC_DEF), ==, 0x000a5a4a);
    /* R5FSS2: region 0 over the hole's page, NOPRIV 01b, PRIV_ID 0x66 */
    qtest_writel(qts, p2w + ISC_START_L, (uint32_t)HOLE_MCU);
    qtest_writel(qts, p2w + ISC_START_H, 0);
    qtest_writel(qts, p2w + ISC_END_L, (uint32_t)HOLE_MCU);
    qtest_writel(qts, p2w + ISC_END_H, 0);
    qtest_writel(qts, p2w, 0x0400660a);
    g_assert_cmphex(qtest_readl(qts, p2w), ==, 0x0400660a);
    g_assert_cmphex(qtest_readl(qts, p2w + ISC_END_L), ==,
                    (uint32_t)HOLE_MCU | 0xfff);

    err_clear(qts, MCU_ERR);
    release(qts, &r5_p1);
    g_assert_true(poll_word(qts, MCU_ERR + RAW, 1));
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA0), ==, HOLE_MCU);
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA1), ==, 0);
    /* ROUTEID 2693 (0xA85), WRITE, PRIV, SECURE (SEC Ah), PRIV_ID 0x5A */
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA2), ==, 0x0a85235a);
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA3), ==, 4);
    /* the pulsar1 _ERR blocks see nothing: MCU_CBASS0 decodes the hole */
    g_assert_cmphex(qtest_readl(qts, P1_MEM_ERR + RAW), ==, 0);

    err_clear(qts, MCU_ERR);
    release(qts, &r5_p2);
    g_assert_true(poll_word(qts, MCU_ERR + RAW, 1));
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA0), ==, HOLE_MCU + 4);
    /* ROUTEID 2697 (0xA89), WRITE, priv cleared by NOPRIV, PRIV_ID 0x66 */
    g_assert_cmphex(qtest_readl(qts, MCU_ERR + DATA2), ==, 0x0a892066);
    qtest_quit(qts);
}

/* firewall 1050 (MCU_MSRAM_1MB0) region 1's slots, its logger */
#define FWREG(id, r, w)     (0x45000000ULL + (id) * 0x400ULL + (r) * 0x20 + \
                             (w) * 4)
#define GLB_MCU             0x45b06000ULL
#define GLB_HDR1            0x28
#define MSRAM_BUF           0x41c10000ULL
/* CLEC MRR_1001 (event 1001: no input wired), S = 1 at reset */
#define CLEC_MRR_1001       (0x78001000ULL + 1001 * 0x10000ULL)
#define MRR_RESET           0x81010000u
#define MRR_VAL             0x81000500u /* S, IS_LVL, EXT 5, RTMAP 0 */

/*
 * One run: R5FSS1 core 0 writes the word at DDR_OUT + 0x40 to MCU MSRAM,
 * R5FSS2 core 0 to CLEC MRR_1001; a data abort marks 0xA1 / 0xA2, a
 * finished program 0x11 / 0x22. @isc: the ISC settings that let both
 * pass; else the ones the targets refuse.
 */
static QTestState *target_run(bool isc)
{
    const uint64_t p1w = ISC_P1_MEM + 0x400, p2w = ISC_P1_MEM + 0x1400;
    QTestState *qts = start("");

    prepare(qts, &r5_p1);
    prepare(qts, &r5_p2);
    put_prog(qts, &r5_p1, DDR_OUT + 0x40, MSRAM_BUF + 4, DDR_OUT + 0x44,
             DDR_OUT, 0x11);
    put_abort(qts, &r5_p1, DDR_OUT, 0xa1);
    put_prog(qts, &r5_p2, DDR_OUT + 0x40, CLEC_MRR_1001, DDR_OUT + 0x48,
             DDR_OUT + 4, 0x22);
    put_abort(qts, &r5_p2, DDR_OUT + 4, 0xa2);
    qtest_writel(qts, DDR_OUT + 0x40, MRR_VAL);
    qtest_writel(qts, MSRAM_BUF + 4, 0);

    /* 1050 region 1: Priv-ID 0x5A, non-secure user write only */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x5a1000);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR_1001), ==, MRR_RESET);

    /* R5FSS2 CPU0_WMST default region: NONSEC (Priv-ID 0xD8 kept) */
    qtest_writel(qts, p2w + ISC_DEF, 0x0010d800);
    g_assert_cmphex(qtest_readl(qts, p2w + ISC_DEF), ==, 0x0010d84a);
    if (isc) {
        /* R5FSS1 default region: Priv-ID 0x5A, NONSEC, NOPRIV 01b */
        qtest_writel(qts, p1w + ISC_DEF, 0x04105a00);
        g_assert_cmphex(qtest_readl(qts, p1w + ISC_DEF), ==, 0x04105a4a);
        /* R5FSS2 region 0 over the MRR's page: SEC Ah */
        qtest_writel(qts, p2w + ISC_START_L, (uint32_t)CLEC_MRR_1001);
        qtest_writel(qts, p2w + ISC_START_H, 0);
        qtest_writel(qts, p2w + ISC_END_L, (uint32_t)CLEC_MRR_1001);
        qtest_writel(qts, p2w + ISC_END_H, 0);
        qtest_writel(qts, p2w, 0x000ad80a);
        g_assert_cmphex(qtest_readl(qts, p2w), ==, 0x000ad80a);
    }
    release(qts, &r5_p1);
    release(qts, &r5_p2);
    return qts;
}

/*
 * TRM 3.2.3.1 (Figure 3-3: PRIV_ID, SEC, NONSEC, NOPRIV of the outgoing
 * transfer), 3.2.4.2.1 (firewall slots: Priv-ID, secure/non-secure,
 * supervisor/user), 9.2.2.2.3 (CLEC: a non-secure access to an S = 1
 * event's registers is a privilege error): the pulsar1_mem ISC's result
 * reaches the target.
 */
static void test_isc_target(void)
{
    QTestState *qts = target_run(false);

    /* Priv-ID 0xD6 (no slot): blocked, code 3, logged, data abort */
    g_assert_true(poll_word(qts, DDR_OUT, 0xa1));
    g_assert_cmphex(qtest_readl(qts, MSRAM_BUF + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 0x44), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU + GLB_HDR1), ==, 3u << 16);
    /* ROUTEID 2693 (0xA85), WRITE, PRIV, non-secure, PRIV_ID 0xD6 */
    g_assert_cmphex(qtest_readl(qts, GLB_MCU + DATA2), ==, 0x0a8522d6);
    /* NONSEC: the CLEC refuses the write, MRR_1001 unchanged */
    g_assert_true(poll_word(qts, DDR_OUT + 4, 0xa2));
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR_1001), ==, MRR_RESET);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 0x48), ==, 0);
    qtest_quit(qts);

    qts = target_run(true);
    /* Priv-ID 0x5A, non-secure, user: the slot passes it */
    g_assert_true(poll_word(qts, DDR_OUT, 0x11));
    g_assert_cmphex(qtest_readl(qts, MSRAM_BUF + 4), ==, MRR_VAL);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 0x44), ==, MRR_VAL);
    /* SEC Ah over the page: a secure write, MRR_1001 takes it */
    g_assert_true(poll_word(qts, DDR_OUT + 4, 0x22));
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR_1001), ==, MRR_VAL);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 0x48), ==, MRR_VAL);
    qtest_quit(qts);
}

/* The line of the -d unimp log naming @at ends with @ids. */
static void check_line(const char *text, uint64_t at, const char *who,
                       const char *ids)
{
    g_autofree char *key = g_strdup_printf("at 0x%" PRIx64 " ", at);
    const char *l = strstr(text, key);
    const char *eol = l ? strchr(l, '\n') : NULL;
    g_autofree char *line = l ? g_strndup(l, eol ? eol - l : strlen(l))
                              : NULL;

    if (!line || !strstr(line, who) || !g_str_has_suffix(line, ids)) {
        g_printerr("want \"%s ... %s\" for 0x%" PRIx64 " in log:\n%s\n",
                   who, ids, at, text);
    }
    g_assert_nonnull(line);
    g_assert_nonnull(strstr(line, who));
    g_assert_true(g_str_has_suffix(line, ids));
}

/*
 * TRM 6.3.2.3.1, 6.3.2.9, Table 6-17 (the VBUSM peripheral port window)
 * and 3.2.3.1: an R5F core's access to 0x02000000-0x03FFFFFF leaves on
 * its PBDG port through the pulsar1_periph_switch_cbass0 ISC.
 */
static void test_periph_isc(void)
{
    /* R5FSS2 PBDG_WMST0 (MAIN_2, 0x458cb400) */
    const uint64_t p2w = ISC_P1_PERIPH + 0x1400;
    g_autofree char *log = NULL, *text = NULL, *args = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("pulsar1-cbass-XXXXXX.log", &log, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    args = g_strdup_printf("-d unimp -D %s", log);
    qts = start(args);
    prepare(qts, &r5_p1);
    prepare(qts, &r5_p2);
    put_prog(qts, &r5_p1, PBDG_AT + 0x100, PBDG_AT + 0x104, DDR_OUT + 0x44,
             DDR_OUT, 0x11);
    put_prog(qts, &r5_p2, PBDG_AT + 0x200, PBDG_AT + 0x204, DDR_OUT + 0x48,
             DDR_OUT + 4, 0x22);
    /* region 0 over the page, PRIV_ID 0x77: the write only */
    qtest_writel(qts, p2w + ISC_START_L, (uint32_t)PBDG_AT);
    qtest_writel(qts, p2w + ISC_END_L, (uint32_t)PBDG_AT);
    qtest_writel(qts, p2w, 0x0000770a);
    release(qts, &r5_p1);
    release(qts, &r5_p2);
    g_assert_true(poll_word(qts, DDR_OUT, 0x11));
    g_assert_true(poll_word(qts, DDR_OUT + 4, 0x22));
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    check_line(text, PBDG_AT + 0x100, "by main-r5f1-0 (",
               "route 538 priv-id 214");
    check_line(text, PBDG_AT + 0x104, "by main-r5f1-0 (",
               "route 539 priv-id 214");
    check_line(text, PBDG_AT + 0x200, "by main-r5f2-0 (",
               "route 554 priv-id 216");
    check_line(text, PBDG_AT + 0x204, "by main-r5f2-0 (",
               "route 555 priv-id 119");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pulsar1-cbass/regs", test_regs);
    qtest_add_func("/j784s4-pulsar1-cbass/mem-isc", test_mem_isc);
    qtest_add_func("/j784s4-pulsar1-cbass/periph-isc", test_periph_isc);
    qtest_add_func("/j784s4-pulsar1-cbass/isc-target", test_isc_target);
    return g_test_run();
}
