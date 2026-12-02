/*
 * QTests for the TI DMSC model with the J784S4 SoC data
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * These tests run the DMSC of the am64-virt machine with
 * "-global ti-dmsc.soc=j784s4" and talk TISCI over the AM64x secure proxy,
 * on the non-secure A53_2 threads (the host writes thread 13 and reads
 * thread 12). The transport is the AM64x one; what is tested is the J784S4
 * answers: the SoC data alone, on a machine with a small, fixed set of
 * devices. They were written before the j784s4-evm machine; the tests over
 * that machine's own secure proxy, with Linux's host and threads, are in
 * j784s4-evm-test.c (tisci-version, tisci-fw-caps), j784s4-clk-test.c and
 * the j784s4-dmsc-*-test.c files.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SP_TARGET(thread) (0x4D000000ULL + (thread) * 0x1000)
#define SP_RT(thread)     (0x4A600000ULL + (thread) * 0x1000)
#define TX_THREAD 13
#define RX_THREAD 12
#define MSG_BYTES 60

#define AOP (1U << 1)
#define ACK (1U << 1)
#define DEVICE_EXCLUSIVE (1U << 10)

#define VERSION          0x0002
#define SET_CLOCK        0x0100
#define GET_CLOCK        0x0101
#define SET_CLOCK_PARENT 0x0102
#define GET_CLOCK_PARENT 0x0103
#define GET_NUM_PARENTS  0x0104
#define SET_FREQ         0x010c
#define QUERY_FREQ       0x010d
#define GET_FREQ         0x010e
#define SET_DEVICE       0x0200
#define GET_DEVICE       0x0201
#define RM_GET_RANGE     0x1500
#define RM_IRQ_SET       0x1000
#define PROC_REQUEST     0xc000

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static QTestState *start(void)
{
    return qtest_init("-machine am64-virt -global ti-dmsc.soc=j784s4");
}

static Msg msg(uint16_t type, uint32_t flags)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = 12; /* host A72_2 */
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], flags | AOP);
    return m;
}

/* Read the response to @req; the last word pops. */
static Msg xfer_read(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(RX_THREAD)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(RX_THREAD)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(RX_THREAD) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return resp;
}

/* Send a request and return the response; the last word commits. */
static Msg xfer(QTestState *qts, const Msg *req)
{
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TX_THREAD) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    return xfer_read(qts, req);
}

static bool acked(const Msg *resp)
{
    return ldl_le_p(&resp->b[4]) & ACK;
}

static Msg dev_req(uint16_t type, uint32_t flags, uint32_t id)
{
    Msg m = msg(type, flags);

    stl_le_p(&m.b[8], id);
    return m;
}

/* GET_CLOCK, GET_NUM_CLOCK_PARENTS, GET_CLOCK_PARENT, GET_FREQ */
static Msg clk_req(uint16_t type, uint32_t dev, uint32_t clk)
{
    Msg m = dev_req(type, 0, dev);

    m.b[12] = clk < 255 ? clk : 255;
    stl_le_p(&m.b[13], clk);
    return m;
}

static Msg freq_req(uint16_t type, uint32_t dev, uint32_t clk, uint64_t min,
                    uint64_t target, uint64_t max)
{
    Msg m = dev_req(type, 0, dev);

    stq_le_p(&m.b[12], min);
    stq_le_p(&m.b[20], target);
    stq_le_p(&m.b[28], max);
    m.b[36] = clk;
    return m;
}

static Msg set_parent_req(uint32_t dev, uint32_t clk, uint32_t parent)
{
    Msg m = dev_req(SET_CLOCK_PARENT, 0, dev);

    m.b[12] = clk;
    m.b[13] = parent;
    return m;
}

static void get_device(QTestState *qts, uint32_t id, uint8_t *prog,
                       uint8_t *cur)
{
    Msg req = dev_req(GET_DEVICE, 0, id);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    *prog = r.b[16];
    *cur = r.b[17];
}

static bool set_device(QTestState *qts, uint32_t id, uint8_t state,
                       uint32_t flags)
{
    Msg req = dev_req(SET_DEVICE, flags, id);
    Msg r;

    req.b[16] = state;
    r = xfer(qts, &req);
    return acked(&r);
}

static uint64_t get_freq(QTestState *qts, uint32_t dev, uint32_t clk)
{
    Msg req = clk_req(GET_FREQ, dev, clk);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    return ldq_le_p(&r.b[8]);
}

static bool clk_acks(QTestState *qts, uint16_t type, uint32_t dev,
                     uint32_t clk)
{
    Msg req = clk_req(type, dev, clk);
    Msg r = xfer(qts, &req);

    return acked(&r);
}

static void test_version(void)
{
    QTestState *qts = start();
    Msg req = msg(VERSION, 0);
    Msg r = xfer(qts, &req);
    char desc[33] = { 0 };

    g_assert_true(acked(&r));
    /* Description at 8 (32 bytes with its NUL), revision, ABI 4.0. */
    memcpy(desc, &r.b[8], 32);
    g_assert_cmpstr(desc, ==, "QEMU J784S4 DMSC");
    g_assert_nonnull(memchr(&r.b[8], 0, 32));
    g_assert_cmphex(lduw_le_p(&r.b[40]), ==, 0x000b);   /* SYSFW 11.x */
    g_assert_cmpuint(r.b[42], ==, 4);
    g_assert_cmpuint(r.b[43], ==, 0);
    qtest_quit(qts);
}

/* fw-revision, abi-major, abi-minor and fw-description set the reply. */
static void test_version_props(void)
{
    QTestState *qts = qtest_init("-machine am64-virt "
                                 "-global ti-dmsc.soc=j784s4 "
                                 "-global ti-dmsc.fw-revision=0x0c "
                                 "-global ti-dmsc.abi-major=3 "
                                 "-global ti-dmsc.abi-minor=1 "
                                 "-global 'ti-dmsc.fw-description="
                                 "11.2.15--v11.02.15 (Fancy Rat)'");
    Msg req = msg(VERSION, 0);
    Msg r = xfer(qts, &req);
    char desc[33] = { 0 };

    g_assert_true(acked(&r));
    memcpy(desc, &r.b[8], 32);
    g_assert_cmpstr(desc, ==, "11.2.15--v11.02.15 (Fancy Rat)");
    g_assert_cmphex(lduw_le_p(&r.b[40]), ==, 0x000c);
    g_assert_cmpuint(r.b[42], ==, 3);
    g_assert_cmpuint(r.b[43], ==, 1);
    qtest_quit(qts);
}

/* Send a request without waiting for its answer. */
static void send_req(QTestState *qts, const Msg *req)
{
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TX_THREAD) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
}

/* Whether an answer waits on the response thread (after the BH ran). */
static bool reply_waiting(QTestState *qts)
{
    for (int i = 0; i < 10; i++) {
        if (qtest_readl(qts, SP_RT(RX_THREAD)) & 0xff) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static void set_override(QTestState *qts, const char *spec, bool ok)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-set', 'arguments': "
                         "{'path': 'dmsc', 'property': 'tisci-override', "
                         "'value': %s}}", spec);

    g_assert_true(qdict_haskey(r, ok ? "return" : "error"));
    qobject_unref(r);
}

static char *get_override(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                         "{'path': 'dmsc', 'property': 'tisci-override'}}");
    char *v = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return v;
}

/*
 * tisci-override on the command line: ack and nak replace the answer
 * (also of a type with no handler), drop sends none, and the model goes
 * on answering; delay answers after the time on the virtual clock.
 */
static void test_override_kinds(void)
{
    QTestState *qts = qtest_init("-machine am64-virt "
                                 "-global ti-dmsc.soc=j784s4 "
                                 "-global 'ti-dmsc.tisci-override="
                                 "VERSION:nak;0x7777:ack, get_freq:drop "
                                 "0x0201:delay=5000'");
    Msg req, r;
    g_autofree char *spec = get_override(qts);

    g_assert_cmpstr(spec, ==, "0x0002:nak,0x7777:ack,0x010e:drop,"
                    "0x0201:delay=5000");

    req = msg(VERSION, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 0);    /* header only: no description */

    req = msg(0x7777, 0);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));

    /* Dropped: no answer, the secure proxy's credit comes back. */
    req = clk_req(GET_FREQ, 395, 0);
    send_req(qts, &req);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_false(reply_waiting(qts));
    g_assert_true(clk_acks(qts, GET_CLOCK, 395, 0));

    /* Delayed 5 ms of virtual time; then the handler's full answer. */
    req = dev_req(GET_DEVICE, 0, 395);
    send_req(qts, &req);
    qtest_clock_step(qts, 4 * 1000 * 1000);
    g_assert_false(reply_waiting(qts));
    qtest_clock_step(qts, 2 * 1000 * 1000);
    g_assert_true(reply_waiting(qts));
    r = xfer_read(qts, &req);
    g_assert_true(acked(&r));

    /* The dropped type stays dropped; other types answer as before. */
    req = clk_req(GET_FREQ, 395, 0);
    send_req(qts, &req);
    g_assert_false(reply_waiting(qts));
    g_assert_true(clk_acks(qts, GET_NUM_PARENTS, 395, 0));
    qtest_quit(qts);
}

/* qom-set at run time replaces the list; "" clears it; bad specs fail. */
static void test_override_runtime(void)
{
    QTestState *qts = start();
    Msg req = msg(VERSION, 0), r;
    g_autofree char *spec = NULL;

    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    set_override(qts, "VERSION:nak", true);
    spec = get_override(qts);
    g_assert_cmpstr(spec, ==, "0x0002:nak");
    req = msg(VERSION, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    set_override(qts, "VERSION:bounce", false);
    set_override(qts, "NO_SUCH_MESSAGE:nak", false);
    set_override(qts, "VERSION:nak;VERSION:none", true);
    req = msg(VERSION, 0);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    set_override(qts, "0x7777:ack", true);
    req = msg(0x7777, 0);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    set_override(qts, "", true);
    req = msg(0x7777, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

/* Devices start off; ON gives programmed 2, current 1; unknown ids NAK. */
static void test_device_state(void)
{
    QTestState *qts = start();
    Msg req, r;
    uint8_t prog, cur;

    get_device(qts, 395, &prog, &cur);
    g_assert_cmpuint(prog, ==, 0);
    g_assert_cmpuint(cur, ==, 0);

    g_assert_true(set_device(qts, 395, 2, DEVICE_EXCLUSIVE));
    get_device(qts, 395, &prog, &cur);
    g_assert_cmpuint(prog, ==, 2);
    g_assert_cmpuint(cur, ==, 1);

    g_assert_true(set_device(qts, 395, 1, 0));
    get_device(qts, 395, &prog, &cur);
    g_assert_cmpuint(prog, ==, 1);
    g_assert_cmpuint(cur, ==, 1);

    g_assert_true(set_device(qts, 395, 0, 0));
    get_device(qts, 395, &prog, &cur);
    g_assert_cmpuint(prog, ==, 0);
    g_assert_cmpuint(cur, ==, 0);

    /* Device 9 is a J784S4 wakeup block, no CPU: plain state. */
    g_assert_true(set_device(qts, 9, 2, 0));
    get_device(qts, 9, &prog, &cur);
    g_assert_cmpuint(cur, ==, 1);

    /* Not in TI's list, past the end, a bad state. */
    req = dev_req(GET_DEVICE, 0, 4);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    g_assert_false(set_device(qts, 434, 2, 0));
    g_assert_false(set_device(qts, 395, 3, 0));
    qtest_quit(qts);
}

static void test_uart8_clock(void)
{
    QTestState *qts = start();
    Msg req = clk_req(GET_NUM_PARENTS, 395, 0);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 1);
    g_assert_cmpuint(get_freq(qts, 395, 0), ==, 48000000);
    g_assert_true(clk_acks(qts, GET_CLOCK, 395, 0));
    /* No phantom clocks: 395 has clocks 0 and 3 only. */
    g_assert_false(clk_acks(qts, GET_CLOCK, 395, 1));
    g_assert_false(clk_acks(qts, GET_FREQ, 395, 2));
    g_assert_false(clk_acks(qts, GET_NUM_PARENTS, 395, 4));
    /* A single-parent clock has no parent to get. */
    g_assert_false(clk_acks(qts, GET_CLOCK_PARENT, 395, 0));
    qtest_quit(qts);
}

/*
 * Rates from TRM SPRUJ52E Table 5-35 (rate class TRM): Source at the
 * model's rate / Divider; the TRM line of each row in the comment. Before,
 * these read 200 MHz (generic) or 500 MHz / 1 GHz (chip_div1, divider 1).
 */
static void test_trm_rates(void)
{
    QTestState *qts = start();

    /* l.2964 MAIN_UART_8 VBUS_CLK = MAIN_SYSCLK0 / 4, 125 MHz */
    g_assert_cmpuint(get_freq(qts, 395, 3), ==, 125000000);
    /* l.2627 MAIN_TIMER_0 TIMER_ICLK = MAIN_SYSCLK0 / 4, 125 MHz */
    g_assert_cmpuint(get_freq(qts, 97, 0), ==, 125000000);
    /* l.1709 MAIN_GTC_0 VBUSP_CLK = MAIN_SYSCLK0 / 4 (61/0 stays 200 MHz) */
    g_assert_cmpuint(get_freq(qts, 61, 17), ==, 125000000);
    /* l.293 WKUP_UART_0 VBUS_CLK = MCU_SYSCLK0 / 6, 167 MHz */
    g_assert_cmpuint(get_freq(qts, 397, 7), ==, 166666666);
    /* l.536 MCU_I2C_0 OCP_CLK = MCU_SYSCLK0 / 6, 167 MHz */
    g_assert_cmpuint(get_freq(qts, 277, 0), ==, 166666666);
    /* l.346, l.347 MCU_ADC_0 SYS_CLK = MCU_SYSCLK0 / 2, VBUS_CLK / 3 */
    g_assert_cmpuint(get_freq(qts, 0, 5), ==, 500000000);
    g_assert_cmpuint(get_freq(qts, 0, 6), ==, 333333333);
    /* l.637 MCU_SPI_0 FCLK = MCU_PLL_2.HSDIVOUT0_CLK / 5, 50 MHz */
    g_assert_cmpuint(get_freq(qts, 384, 0), ==, 50000000);
    /* l.2040 MAIN_PCIE_0 PCIE_PM_CLK = CLK_12M_RC (12.5 MHz), "12 MHz" */
    g_assert_cmpuint(get_freq(qts, 332, 43), ==, 12500000);
    qtest_quit(qts);
}

/* What sci-clk does with a mux: count, probe clk + 1 .. clk + n, parent. */
static void test_mux_probe(void)
{
    QTestState *qts = start();
    Msg req = clk_req(GET_NUM_PARENTS, 61, 0);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 16);
    for (uint32_t p = 1; p <= 16; p++) {
        g_assert_true(clk_acks(qts, GET_CLOCK, 61, p));
    }
    g_assert_cmpuint(get_freq(qts, 61, 0), ==, 200000000);
    req = clk_req(GET_CLOCK_PARENT, 61, 0);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 1);

    /* Device 2 clock 0: 7 parent ids, 3 and 4 are holes. */
    req = clk_req(GET_NUM_PARENTS, 2, 0);
    r = xfer(qts, &req);
    g_assert_cmpuint(r.b[8], ==, 7);
    g_assert_true(clk_acks(qts, GET_CLOCK, 2, 2));
    g_assert_false(clk_acks(qts, GET_CLOCK, 2, 3));
    g_assert_false(clk_acks(qts, GET_CLOCK, 2, 4));
    g_assert_true(clk_acks(qts, GET_CLOCK, 2, 5));

    /* Clock ids past 254 go in the 32-bit field. */
    g_assert_true(clk_acks(qts, GET_CLOCK, 157, 312));
    g_assert_false(clk_acks(qts, GET_CLOCK, 157, 313 + 100));
    req = clk_req(GET_NUM_PARENTS, 157, 280);
    r = xfer(qts, &req);
    g_assert_cmpuint(r.b[8], ==, 32);
    qtest_quit(qts);
}

/* The OSPI assignment of Linux's EVM DT: parent 9, 166666666 Hz. */
static void test_parent_and_rate(void)
{
    QTestState *qts = start();
    Msg req, r;

    req = set_parent_req(161, 7, 9);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    req = clk_req(GET_CLOCK_PARENT, 161, 7);
    r = xfer(qts, &req);
    g_assert_cmpuint(r.b[8], ==, 9);
    g_assert_cmpuint(get_freq(qts, 161, 7), ==, 166666666);

    /* Not a parent of 161/7, and 161/0 is no mux. */
    req = set_parent_req(161, 7, 10);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    req = set_parent_req(161, 0, 1);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    req = freq_req(QUERY_FREQ, 161, 7, 90000000, 100000000, 110000000);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(ldq_le_p(&r.b[8]), ==, 100000000);
    g_assert_cmpuint(get_freq(qts, 161, 7), ==, 166666666);

    req = freq_req(SET_FREQ, 161, 7, 90000000, 100000000, 110000000);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(get_freq(qts, 161, 7), ==, 100000000);

    /* Target outside the request's own window. */
    req = freq_req(SET_FREQ, 161, 7, 90000000, 120000000, 110000000);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    /* A fixed clock (HFOSC0 parent of 402/3) keeps its own rate. */
    req = freq_req(SET_FREQ, 402, 4, 17280000, 19200000, 21120000);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    req = freq_req(SET_FREQ, 402, 4, 22000000, 24000000, 26000000);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    /* SET_CLOCK: states 0-2 on a real clock only. */
    req = clk_req(SET_CLOCK, 395, 0);
    req.b[13] = 2;
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    req = clk_req(GET_CLOCK, 395, 0);
    r = xfer(qts, &req);
    g_assert_cmpuint(r.b[8], ==, 2);
    g_assert_cmpuint(r.b[9], ==, 1);
    req = clk_req(SET_CLOCK, 395, 1);
    req.b[13] = 2;
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

/*
 * Muxes whose reset parent is not index 0: TRM SPRUJ52E Table 5-35's
 * Default Mux Value (MMCSD1 EMMCSDSS_XIN_CLK 1, MCU_CPSW0 CPTS_RFT_CLK 15;
 * sheet 76 EMMC1_CLKSEL 1h, MCU_ENET_CLKSEL CPTS_CLKSEL Fh). TI's Linux
 * (k3-j784s4-j742s2-*-common.dtsi assigned-clock-parents) reads the parent
 * at clock registration, then moves both to parent 5.
 */
static void test_mux_trm_default(void)
{
    QTestState *qts = start();
    Msg req, r;

    req = clk_req(GET_CLOCK_PARENT, 141, 4);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 6);
    g_assert_cmpuint(get_freq(qts, 141, 4), ==, get_freq(qts, 141, 6));
    req = clk_req(GET_CLOCK_PARENT, 63, 3);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 19);

    req = set_parent_req(141, 4, 5);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    req = clk_req(GET_CLOCK_PARENT, 141, 4);
    r = xfer(qts, &req);
    g_assert_cmpuint(r.b[8], ==, 5);
    g_assert_cmpuint(get_freq(qts, 141, 4), ==, get_freq(qts, 141, 5));
    req = set_parent_req(63, 3, 5);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    req = clk_req(GET_CLOCK_PARENT, 63, 3);
    r = xfer(qts, &req);
    g_assert_cmpuint(r.b[8], ==, 5);

    /* Index 0 stays the reset parent where Table 5-35 says 0 (EMMC0). */
    req = clk_req(GET_CLOCK_PARENT, 140, 2);
    r = xfer(qts, &req);
    g_assert_cmpuint(r.b[8], ==, 3);
    qtest_quit(qts);
}

static void test_naks(void)
{
    QTestState *qts = start();
    Msg req, r;

    req = msg(RM_GET_RANGE, 0);
    stw_le_p(&req.b[8], 331);           /* MCU INTA: still held back */
    req.b[10] = 0x0d;
    req.b[11] = 0xff;
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    req = msg(RM_IRQ_SET, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    req = msg(0x7777, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    /* TI's processor ids ACK, the AM64x M4 id 0x18 doesn't exist here. */
    req = msg(PROC_REQUEST, 0);
    req.b[8] = 0x06;
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    req = msg(PROC_REQUEST, 0);
    req.b[8] = 0x18;
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

#define QUERY_MSMC   0x0020
#define BOARD_CONFIG 0x000b
#define BCFG_ADDR    0x80100000ULL /* am64-virt DDR */

static uint64_t msmc_end(QTestState *qts)
{
    Msg req = msg(QUERY_MSMC, 0), r = xfer(qts, &req);

    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[8]), ==, 0x70000000);
    g_assert_cmphex(ldl_le_p(&r.b[12]), ==, 0);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0);
    return ldl_le_p(&r.b[16]);
}

/*
 * TI's J784S4 board-cfg.yaml l.10-31 laid out as the packed blob: rev,
 * control, secproxy, then the msmc subheader 0xA5C3/5 and msmc_cache_size.
 */
static bool board_config(QTestState *qts, uint16_t magic, uint8_t cache)
{
    /* rev, control, secproxy, msmc, debug (3_boardcfg/BOARDCFG.html) */
    uint8_t blob[29] = {
        0x00, 0x01, 0xd3, 0xc1, 7, 0, 0x5a, 0x02, 0x00,
        0x07, 0x12, 7, 0, 0x01, 0x01, 0x00,
        [21] = 0x0c, 0x02, 8, 0,
    };
    Msg req = msg(BOARD_CONFIG, 0), r;

    stw_le_p(&blob[16], magic);
    stw_le_p(&blob[18], 5);
    blob[20] = cache;
    qtest_memwrite(qts, BCFG_ADDR, blob, sizeof(blob));
    stl_le_p(&req.b[8], (uint32_t)BCFG_ADDR);
    stl_le_p(&req.b[12], BCFG_ADDR >> 32);
    stw_le_p(&req.b[16], sizeof(blob));
    r = xfer(qts, &req);
    return acked(&r);
}

/*
 * QUERY_MSMC (TISCI 12.02.03 general/core.html): 8 MB less the cache
 * (128 KB a count on the J784S4) less 64 KB of communication memory.
 */
static void test_query_msmc(void)
{
    QTestState *qts = start();
    Msg req, r;

    /* TI's board config value 0x8 (1 MB) before any board config */
    g_assert_cmphex(msmc_end(qts), ==, 0x706effff);
    g_assert_true(board_config(qts, 0xa5c3, 0x00));
    g_assert_cmphex(msmc_end(qts), ==, 0x707effff);
    g_assert_true(board_config(qts, 0xa5c3, 0x20));
    g_assert_cmphex(msmc_end(qts), ==, 0x703effff);
    /* above the J784S4's 0x40, or no msmc subheader: value kept */
    g_assert_true(board_config(qts, 0xa5c3, 0x41));
    g_assert_cmphex(msmc_end(qts), ==, 0x703effff);
    /* a wrong substructure magic: the blob is rejected ("or the boardcfg
     * data will be rejected", BOARDCFG.html), nothing taken */
    g_assert_false(board_config(qts, 0x1234, 0x00));
    g_assert_cmphex(msmc_end(qts), ==, 0x703effff);
    g_assert_true(board_config(qts, 0xa5c3, 0x38));
    g_assert_cmphex(msmc_end(qts), ==, 0x700effff);
    /* 0x40, all 8 MB cache: no SRAM left, the model NAKs (its choice) */
    g_assert_true(board_config(qts, 0xa5c3, 0x40));
    req = msg(QUERY_MSMC, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    /* a system reset brings back the default */
    qtest_system_reset(qts);
    g_assert_cmphex(msmc_end(qts), ==, 0x706effff);
    qtest_quit(qts);

    /* the AM64x has no MSMC: NAK */
    qts = qtest_init("-machine am64-virt");
    req = msg(QUERY_MSMC, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

#define SYS_RESET 0x0005

/* The response thread's queued count (RT CUR_CNT 7:0). */
static uint32_t rx_count(QTestState *qts)
{
    return qtest_readl(qts, SP_RT(RX_THREAD)) & 0xff;
}

/*
 * A system reset empties the response thread: what was queued before it
 * is not read as an answer after it. U-Boot's "reset" (sysreset ti-sci)
 * sends SYS_RESET with AOP and the reset comes before it reads the ACK;
 * the ACK stayed queued, the next SPL's VERSION read it (seq and type of
 * SYS_RESET, "SYSFW ABI: 0.0") and every answer after was one behind.
 * U-Boot's ti_sci_get_response() takes a wrong seq as success.
 */
static void test_reset_clears_responses(void)
{
    QTestState *qts = start();
    Msg req, r;

    /* SYS_RESET with AOP: its ACK is queued, then the machine resets */
    req = msg(SYS_RESET, 0);
    send_req(qts, &req);
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmpuint(rx_count(qts), ==, 0);
    req = msg(VERSION, 0);
    r = xfer(qts, &req);             /* type and seq checked: VERSION's */
    g_assert_true(acked(&r));
    g_assert_cmpuint(rx_count(qts), ==, 0);

    /* two answers left unread across a QMP system_reset */
    req = msg(VERSION, 0);
    send_req(qts, &req);
    req = msg(GET_FREQ, 0);
    send_req(qts, &req);
    g_assert_true(reply_waiting(qts));
    qtest_system_reset(qts);
    g_assert_cmpuint(rx_count(qts), ==, 0);
    req = msg(VERSION, 0);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    /* VERSION's own payload: a revision and a description */
    g_assert_cmphex(lduw_le_p(&r.b[40]), !=, 0);
    g_assert_cmpuint(r.b[8], !=, 0);
    g_assert_cmpuint(rx_count(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * GET_TRACE_CONFIG 0x0021 (TISCI 12.02.03 general/core.html): the
 * BOARD_CONFIG debug_cfg trace enables (magic 0x020C at offset 21).
 */
static void trace_cfg(QTestState *qts, uint16_t *dst, uint16_t *src)
{
    Msg req = msg(0x0021, 0), r = xfer(qts, &req);

    g_assert_true(acked(&r));
    *dst = lduw_le_p(&r.b[8]);
    *src = lduw_le_p(&r.b[10]);
}

static void test_trace_config(void)
{
    QTestState *qts = start();
    uint8_t blob[29] = {
        0x00, 0x01, 0xd3, 0xc1, 7, 0, 0x5a, 0x02, 0x00,
        0x07, 0x12, 7, 0, 0x01, 0x01, 0x00, 0xc3, 0xa5, 5, 0, 0x08,
        0x0c, 0x02, 8, 0, 0x05, 0x00, 0x34, 0x12,
    };
    Msg req = msg(BOARD_CONFIG, 0), r;
    uint16_t dst, src;

    trace_cfg(qts, &dst, &src);
    g_assert_cmphex(dst, ==, 0);
    g_assert_cmphex(src, ==, 0);
    qtest_memwrite(qts, BCFG_ADDR, blob, sizeof(blob));
    stl_le_p(&req.b[8], (uint32_t)BCFG_ADDR);
    stl_le_p(&req.b[12], BCFG_ADDR >> 32);
    stw_le_p(&req.b[16], sizeof(blob));
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    trace_cfg(qts, &dst, &src);
    g_assert_cmphex(dst, ==, 0x0005);
    g_assert_cmphex(src, ==, 0x1234);
    /* No debug_cfg magic: kept. */
    blob[21] = 0;
    qtest_memwrite(qts, BCFG_ADDR, blob, sizeof(blob));
    r = xfer(qts, &req);
    trace_cfg(qts, &dst, &src);
    g_assert_cmphex(src, ==, 0x1234);
    qtest_system_reset(qts);
    trace_cfg(qts, &dst, &src);
    g_assert_cmphex(dst | src, ==, 0);
    qtest_quit(qts);
}

/*
 * DM_VERSION 0x000f (TISCI 12.02.03 general/core.html l.869-960) as TI's
 * SDK 11.02.02.05 DM firmware answers it: ABI 3.0, version 0x000b,
 * sub 2, patch 15, "v11.02.15", "PSDK.11.02.02.02". The AM64x (no DM
 * split): NAK.
 */
static void test_dm_version(void)
{
    QTestState *qts = start();
    Msg req = msg(0x000f, 0), r = xfer(qts, &req);

    g_assert_true(acked(&r));
    g_assert_cmphex(lduw_le_p(&r.b[8]), ==, 0x000b);
    g_assert_cmpuint(r.b[10], ==, 2);
    g_assert_cmpuint(r.b[11], ==, 15);
    g_assert_cmpuint(r.b[12], ==, 3);
    g_assert_cmpuint(r.b[13], ==, 0);
    g_assert_cmpstr((char *)&r.b[14], ==, "v11.02.15");
    g_assert_cmpstr((char *)&r.b[26], ==, "PSDK.11.02.02.02");
    qtest_quit(qts);

    qts = qtest_init("-machine am64-virt");
    req = msg(0x000f, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

/* RM_GET_RESOURCE_RANGE for host 12 (secondary host 0xff). */
static void check_range(QTestState *qts, uint16_t dev, uint8_t subtype,
                        uint16_t start, uint16_t num, uint16_t start_sec,
                        uint16_t num_sec)
{
    Msg req = msg(RM_GET_RANGE, 0), r;

    stw_le_p(&req.b[8], dev);
    req.b[10] = subtype;
    req.b[11] = 0xff;
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, start);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, num);
    g_assert_cmpuint(lduw_le_p(&r.b[12]), ==, start_sec);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, num_sec);
}

/*
 * The MCU NAVSS's ring accelerator (328) and UDMAP (329) are answered
 * from host 12's rows of ti-u-boot 11.02.18 rm-cfg.yaml:
 * GP rings, TX channels, RX channels, RX flows. TX_HCHAN (15) has no row.
 */
/* Ranges of the secondary host @host; acked() false: a NAK. */
static Msg host_range(QTestState *qts, uint8_t host, uint16_t dev,
                      uint8_t subtype)
{
    Msg req = msg(RM_GET_RANGE, 0);

    stw_le_p(&req.b[8], dev);
    req.b[10] = subtype;
    req.b[11] = host;
    return xfer(qts, &req);
}

/*
 * rm-host-alias gives host 13 host 12's rows; an rm-ranges row replaces
 * one (type, host) group; host 12 and hosts without rows are unchanged.
 */
static void test_rm_host_rows(void)
{
    QTestState *qts = qtest_init("-machine am64-virt "
                                 "-global ti-dmsc.soc=j784s4 "
                                 "-global ti-dmsc.rm-host-alias=13=12 "
                                 "-global 'ti-dmsc.rm-ranges="
                                 "13:328:1:100:5;13:329:0:0:0;"
                                 "14:328:1:120:4;14:328:1:130:2'");
    Msg r;

    r = host_range(qts, 13, 329, 13);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 2);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 3);
    g_assert_cmpuint(lduw_le_p(&r.b[12]), ==, 17);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, 8);
    r = host_range(qts, 13, 328, 1);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 100);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 5);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, 0);
    r = host_range(qts, 13, 329, 0);    /* removed by NUM 0 */
    g_assert_false(acked(&r));
    r = host_range(qts, 14, 328, 1);    /* two rows, lower start first */
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 120);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 4);
    g_assert_cmpuint(lduw_le_p(&r.b[12]), ==, 130);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, 2);
    r = host_range(qts, 15, 328, 1);
    g_assert_false(acked(&r));
    check_range(qts, 328, 1, 96, 20, 0, 0);
    check_range(qts, 329, 0, 48, 8, 0, 0);
    qtest_quit(qts);
}

/* Without the properties another A72 host has no rows (the default). */
static void test_rm_default_hosts(void)
{
    QTestState *qts = start();
    Msg r = host_range(qts, 13, 328, 1);

    g_assert_false(acked(&r));
    qtest_quit(qts);
}

/*
 * The ring proxies (NAVSS0_PROXY_0 312, MCU_NAVSS0_PROXY0 327) are held
 * back from the A72 hosts only: an R5F host gets its rows of rm-cfg.yaml
 * (TI's PDK UDMA driver on the MAIN R5Fs asks them at Udma_init), host 12
 * (Linux's) a NAK, as before.
 */
static void test_rm_proxy_hosts(void)
{
    QTestState *qts = start();
    Msg r;

    r = host_range(qts, 35, 312, 0);    /* MAIN_0_R5_0 */
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 24);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 12);
    r = host_range(qts, 47, 327, 0);    /* MAIN_2_R5_2 */
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 54);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 2);
    r = host_range(qts, 3, 312, 0);     /* MCU_0_R5_0 */
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 56);
    r = host_range(qts, 12, 312, 0);    /* A72_2: held back */
    g_assert_false(acked(&r));
    r = host_range(qts, 12, 327, 0);
    g_assert_false(acked(&r));
    /*
     * 310 subtype 0 is no resource type of the SoC: "will not be NACK'd",
     * start and number zeroed (TI PDK tisci_rm_core.h l.62-68)
     */
    r = host_range(qts, 35, 310, 0);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 0);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 0);
    qtest_quit(qts);
}

static void test_mcu_navss_ranges(void)
{
    QTestState *qts = start();
    Msg req, r;

    check_range(qts, 328, 1, 96, 20, 0, 0);
    check_range(qts, 328, 3, 2, 3, 17, 8);
    check_range(qts, 329, 13, 2, 3, 17, 8);
    check_range(qts, 329, 10, 2, 3, 17, 8);
    check_range(qts, 329, 0, 48, 8, 0, 0);
    req = msg(RM_GET_RANGE, 0);
    stw_le_p(&req.b[8], 329);
    req.b[10] = 0x0f;
    req.b[11] = 0xff;
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

static const char *run_status(QTestState *qts)
{
    QDict *resp = qtest_qmp(qts, "{ 'execute': 'query-status' }");
    static char status[32];

    g_assert(qdict_haskey(resp, "return"));
    g_strlcpy(status, qdict_get_str(qdict_get_qdict(resp, "return"),
                                    "status"), sizeof(status));
    qobject_unref(resp);
    return status;
}

/*
 * TF-A's K3 PSCI SYSTEM_OFF puts device 157 (BOARD0), which its BL31
 * setup got at boot (plat/ti/k3/common/k3_psci.c, k3_bl31_setup.c): the
 * model shuts QEMU down on that ON to off change only.  -no-shutdown
 * keeps QEMU alive to read the run state.
 */
static void test_board_off(void)
{
    QTestState *qts = qtest_init("-machine am64-virt "
                                 "-global ti-dmsc.soc=j784s4 -no-shutdown");

    /* A put without a get (BOARD0 starts off), and a retention: running. */
    g_assert_true(set_device(qts, 157, 0, 0));
    g_assert_cmpstr(run_status(qts), ==, "running");
    g_assert_true(set_device(qts, 157, 2, 0));
    g_assert_true(set_device(qts, 157, 1, 0));
    g_assert_cmpstr(run_status(qts), ==, "running");

    /* Another device's put: still running. */
    g_assert_true(set_device(qts, 395, 2, 0));
    g_assert_true(set_device(qts, 395, 0, 0));
    g_assert_cmpstr(run_status(qts), ==, "running");

    /* TF-A's get then put: a guest shutdown. */
    g_assert_true(set_device(qts, 157, 2, 0));
    g_assert_cmpstr(run_status(qts), ==, "running");
    g_assert_true(set_device(qts, 157, 0, 0));
    qtest_qmp_eventwait(qts, "SHUTDOWN");
    g_assert_cmpstr(run_status(qts), ==, "shutdown");
    qtest_quit(qts);
}

/*
 * The J7 LPM messages (TISCI 11.02.15 pm/lpm.html): PREPARE_SLEEP ACKs
 * the J784S4's modes (IO_ONLY_PLUS_DDR 2, SOC_OFF 5) and NAKs others;
 * ENTER_SLEEP, MIN_CONTEXT_RESTORE (cold boot), LPM_ENCRYPT/DECRYPT NAK;
 * GET_SUSPEND_INITIATOR answers 0xa (A72_0, TI's pm-cfg.yaml); the
 * AM62-only LPM_ABORT (0x0311) NAKs. The AM64x: PREPARE_SLEEP NAK.
 */
static void test_lpm(void)
{
    QTestState *qts = start();
    static const uint16_t nak[] = { 0x0301, 0x0308, 0x030f, 0x0310, 0x0311,
                                    0x0306, 0x0307 };
    Msg req, r;

    for (uint8_t mode = 0; mode < 8; mode++) {
        req = msg(0x0300, 0);
        req.b[8] = mode;
        r = xfer(qts, &req);
        g_assert_cmpint(acked(&r), ==, mode == 2 || mode == 5);
    }
    for (size_t i = 0; i < ARRAY_SIZE(nak); i++) {
        req = msg(nak[i], 0);
        r = xfer(qts, &req);
        g_assert_false(acked(&r));
    }
    req = msg(0x0312, 0);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[8]), ==, 0xa);
    qtest_quit(qts);

    qts = qtest_init("-machine am64-virt");
    req = msg(0x0300, 0);
    req.b[8] = 5;
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

/*
 * Firewalls: FWL_SET/GET/CHANGE_OWNER over the IDs and region counts of
 * TI's appendix sheets 004-006, the register workbook's resets and field
 * masks (END_ADDRESS_LSB reads FFFh, LOCK holds), the TISCI page's 44-bit
 * limit and n_permission_regs answer. Firewall 5140 region 3 is what TI's
 * U-Boot 11.02.18 j784s4_init.c l.190-211 programs for the CLEC.
 */
#define FWL_SET          0x9000
#define FWL_GET          0x9001
#define FWL_CHANGE_OWNER 0x9002

static Msg fwl_set(QTestState *qts, uint16_t id, uint16_t region,
                   uint32_t control, uint32_t perm0, uint64_t start,
                   uint64_t end)
{
    Msg req = msg(FWL_SET, 0);

    stw_le_p(&req.b[8], id);
    stw_le_p(&req.b[10], region);
    stl_le_p(&req.b[12], 3);
    stl_le_p(&req.b[16], control);
    stl_le_p(&req.b[20], perm0);
    stl_le_p(&req.b[24], 0xffffffff);
    stq_le_p(&req.b[32], start);
    stq_le_p(&req.b[40], end);
    return xfer(qts, &req);
}

static Msg fwl_get(QTestState *qts, uint16_t id, uint16_t region)
{
    Msg req = msg(FWL_GET, 0);

    stw_le_p(&req.b[8], id);
    stw_le_p(&req.b[10], region);
    stl_le_p(&req.b[12], 3);
    return xfer(qts, &req);
}

static void test_firewall(void)
{
    QTestState *qts = start();
    Msg r, req;

    /* reset values: all 0, END_ADDRESS_LSB FFFh */
    r = fwl_get(qts, 5140, 3);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 5140);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 3);
    g_assert_cmpuint(ldl_le_p(&r.b[12]), ==, 3);
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0xfff);

    /* U-Boot's CLEC region; reserved bits dropped, 4 KB resolution */
    r = fwl_set(qts, 5140, 3, 0xffffffea, 0xffc3ffff, 0x78000123,
                0x7f000000);
    g_assert_true(acked(&r));
    r = fwl_get(qts, 5140, 3);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0x30a);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0xc3ffff);
    g_assert_cmphex(ldl_le_p(&r.b[24]), ==, 0xffffff);
    g_assert_cmphex(ldl_le_p(&r.b[28]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0x78000000);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0x7f000fff);

    /* NAKs: no such ID, region past the count, address above 44 bits */
    r = fwl_set(qts, 2, 0, 0, 0, 0, 0);
    g_assert_false(acked(&r));
    r = fwl_get(qts, 2, 0);
    g_assert_false(acked(&r));
    r = fwl_set(qts, 5140, 24, 0, 0, 0, 0);
    g_assert_false(acked(&r));
    r = fwl_set(qts, 5140, 23, 0, 0, 0, 1ULL << 44);
    g_assert_false(acked(&r));

    /* LOCK: later sets NAK, the region keeps its values */
    r = fwl_set(qts, 1, 0, 0x1a, 0xc3ffff, 0, 0x7ff);
    g_assert_true(acked(&r));
    r = fwl_set(qts, 1, 0, 0, 0, 0, 0);
    g_assert_false(acked(&r));
    r = fwl_get(qts, 1, 0);
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0x1a);

    /* channelized: no addresses */
    r = fwl_set(qts, 4224, 1023, 0xa, 0x1234, 0x1000, 0x2000);
    g_assert_true(acked(&r));
    r = fwl_get(qts, 4224, 1023);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0x1234);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0);

    /* CHANGE_OWNER: echo, owner_privid/permission_bits 0; unknown host */
    req = msg(FWL_CHANGE_OWNER, 0);
    stw_le_p(&req.b[8], 1);
    stw_le_p(&req.b[10], 0);
    req.b[12] = 12;
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 1);
    g_assert_cmpuint(r.b[12], ==, 12);
    g_assert_cmpuint(r.b[13], ==, 0);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, 0);
    req = msg(FWL_CHANGE_OWNER, 0);
    stw_le_p(&req.b[8], 1);
    req.b[12] = 249;
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    /* a system reset returns every region to its reset values */
    qtest_system_reset(qts);
    r = fwl_get(qts, 1, 0);
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0);
    r = fwl_set(qts, 1, 0, 0, 0, 0, 0);
    g_assert_true(acked(&r));
    qtest_quit(qts);
}

/*
 * System firmware's boot configuration and its owners (TISCI 12.02.03
 * J784S4 Firewall Descriptions: "If a firewall is owned by TIFS/DMSC, it
 * means that only TIFS/DMSC can configure it", "owned by none, it means
 * any host can configure it"; firewall_api "Only a owner of a firewall
 * can Configure ... Query ... Transfer"); INIT_FWL_DEVGRP (MAIN only);
 * ALLOW_FWL_CTRL_READ ("Available in GP: NO*").
 */
#define INIT_FWL_DEVGRP     0x9046
#define ALLOW_FWL_CTRL_READ 0x902c

static void test_firewall_owners(void)
{
    QTestState *qts = start();
    Msg r, req;

    /* TIFS's own: no query from a host */
    r = fwl_get(qts, 639, 0);
    g_assert_false(acked(&r));
    r = fwl_get(qts, 5140, 23);
    g_assert_false(acked(&r));
    /*
     * owner "none": the boot values (5140 region 0, background; CONTROL
     * CACHE_MODE 0 as TI PDK's after-boot dump safety_checkers_regcfg.h
     * reads it)
     */
    r = fwl_get(qts, 5140, 0);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0x10a);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0xc3ffff);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0x70000000);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0x707effff);
    /* TIFS-owned: no set either */
    r = fwl_set(qts, 5140, 16, 0, 0, 0, 0);
    g_assert_false(acked(&r));

    /* ownership moves to host 13: host 12 then may not set or query */
    req = msg(FWL_CHANGE_OWNER, 0);
    stw_le_p(&req.b[8], 1196);
    stw_le_p(&req.b[10], 0);
    req.b[12] = 13;
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    r = fwl_set(qts, 1196, 0, 0x30a, 0xc3ffff, 0, 0xffffffff);
    g_assert_false(acked(&r));
    r = fwl_get(qts, 1196, 0);
    g_assert_false(acked(&r));
    req.b[12] = 12;
    r = xfer(qts, &req);
    g_assert_false(acked(&r));

    /* INIT_FWL_DEVGRP: MAIN firewalls back to boot; MCU_WAKEUP NAKs */
    r = fwl_set(qts, 5140, 3, 0x20a, 0xc3ffff, 0x78000000, 0x7f000000);
    g_assert_true(acked(&r));
    req = msg(INIT_FWL_DEVGRP, 0);
    stl_le_p(&req.b[8], 1);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    stl_le_p(&req.b[8], 2);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    r = fwl_get(qts, 5140, 3);
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0);
    r = fwl_get(qts, 5140, 0);
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0x10a);
    /* 1196 is MCU: its owner stays 13 */
    r = fwl_get(qts, 1196, 0);
    g_assert_false(acked(&r));

    /* GP: no ALLOW_FWL_CTRL_READ */
    req = msg(ALLOW_FWL_CTRL_READ, 0);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);

    qts = qtest_init("-machine am64-virt -global ti-dmsc.soc=j784s4 "
                     "-global ti-dmsc.device-type=1");
    req = msg(ALLOW_FWL_CTRL_READ, 0);
    r = xfer(qts, &req);
    g_assert_true(acked(&r));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-dmsc-j784s4/version", test_version);
    qtest_add_func("/ti-dmsc-j784s4/lpm", test_lpm);
    qtest_add_func("/ti-dmsc-j784s4/version-props", test_version_props);
    qtest_add_func("/ti-dmsc-j784s4/override-kinds", test_override_kinds);
    qtest_add_func("/ti-dmsc-j784s4/override-runtime",
                   test_override_runtime);
    qtest_add_func("/ti-dmsc-j784s4/rm-host-rows", test_rm_host_rows);
    qtest_add_func("/ti-dmsc-j784s4/rm-default-hosts", test_rm_default_hosts);
    qtest_add_func("/ti-dmsc-j784s4/rm-proxy-hosts", test_rm_proxy_hosts);
    qtest_add_func("/ti-dmsc-j784s4/device-state", test_device_state);
    qtest_add_func("/ti-dmsc-j784s4/board-off", test_board_off);
    qtest_add_func("/ti-dmsc-j784s4/uart8-clock", test_uart8_clock);
    qtest_add_func("/ti-dmsc-j784s4/mux-probe", test_mux_probe);
    qtest_add_func("/ti-dmsc-j784s4/parent-and-rate", test_parent_and_rate);
    qtest_add_func("/ti-dmsc-j784s4/mux-trm-default", test_mux_trm_default);
    qtest_add_func("/ti-dmsc-j784s4/naks", test_naks);
    qtest_add_func("/ti-dmsc-j784s4/firewall", test_firewall);
    qtest_add_func("/ti-dmsc-j784s4/firewall-owners", test_firewall_owners);
    qtest_add_func("/ti-dmsc-j784s4/query-msmc", test_query_msmc);
    qtest_add_func("/ti-dmsc-j784s4/trace-config", test_trace_config);
    qtest_add_func("/ti-dmsc-j784s4/dm-version", test_dm_version);
    qtest_add_func("/ti-dmsc-j784s4/reset-clears-responses",
                   test_reset_clears_responses);
    qtest_add_func("/ti-dmsc-j784s4/trm-rates", test_trm_rates);
    qtest_add_func("/ti-dmsc-j784s4/mcu-navss-ranges",
                   test_mcu_navss_ranges);
    return g_test_run();
}
