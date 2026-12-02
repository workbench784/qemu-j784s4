/*
 * QTest: J784S4 module integration behaviours of TRM SPRUJ52E 5.5.26
 * (NAVSS) and 5.5.33 (UART) that no other test showed: the
 * global event map, the Route IDs of the NAVSS masters, the NAVSS
 * interrupt routers without INTD, the ring counts, monitors and proxy of
 * both ring accelerators, the MCU/WKUP UART interrupt lines and the UART
 * modes this device does not have.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values from TI's documents only:
 *  - TRM 5.5.26.2.1 Table 5-70 (global events: NAVSS0 UDMASS_INTA0 SEVI
 *    from 0, 4608 used; MCU UDMASS INTA from 16384, 1536; NAVSS0 INTA0
 *    (MODSS) 20480 and INTA1 22528, 1024 each; MEVI 32768 / 34816, GEVI
 *    36864 / 39936 for main / MCU), 5.5.26.3.5 (MCU INTA: 1536 SEVI,
 *    256 GEVI, 128 MEVI), TRM 10.2.7.2.2.1, .6, .7, .8 (IMAP bit steering,
 *    GEVI counting, LEVI to global event, multicast); the NAVSS0 mailbox 0
 *    user 0 interrupt is the main INTA's LEVI 52 (appendix sheet 1).
 *  - TRM 5.5.26.2.3 Table 5-72 and 5.5.26.3.3 Table 5-75 (Route IDs:
 *    RINGACC0.DST 200 / 3624, UDMA0.UMEMW 170 / 3586, UMEMR 171 / 3587).
 *  - TRM 5.5.26.2.4 and 5.5.26.3.4 (the NAVSS0 and MCU NAVSS0 interrupt
 *    routers have no INTD: muxing only); workbook sheets 169 / 150
 *    MUXCNTL_j (ENABLE bit 16, MUX_CNTL the input).
 *  - TRM 5.5.26.2.5 (MAIN RINGACC: 1024 rings, 32 monitors, target
 *    38000000h), 5.5.26.3.7 (MCU RINGACC: 286 rings, 32 monitors, target
 *    2B000000h), 5.5.26.3.8 (MCU PROXY0: 64 threads, 256-byte buffers,
 *    target RINGACC0, 286 channels); TRM 10.2.4.2.5 (MON_CONTROL reset
 *    FFFF0000h); workbook sheet 192 PROXY0 CONFIG reset 40h.
 *  - TRM 5.5.33 (MCU_UART0 to GIC SPI 846, WKUP_UART0 897: appendix
 *    sheet 1 MCU_UART0_USART_IRQ_0 / WKUP_UART0_USART_IRQ_0 at
 *    GIC500SS_SPI_IN 878 / 929), 5.5.33.1 and 12.1.6.1.4 (no synchronous,
 *    ISO7816 modes on this device); sheet 243 MDR4 (reset 0, 7Fh), SCCR
 *    (reset 07h, C7h).
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

static QTestState *start(const char *extra)
{
    QTestState *q = qtest_initf("-machine j784s4-evm %s", extra);

    /* the NAVSS config regions are the DMSC's: write them as TIFS */
    qobject_unref(qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'qtest-host-fwls', 'value': '' } }"));
    return q;
}

/* ---- global event map (TRM 5.5.26.2.1 Table 5-70) ---- */

#define MBOX0               0x31f80000ULL
#define MAIN_L2G(l)         (0x31100000ULL + 0x20 * (l))
#define MAIN_IMAP(e)        (0x30940000ULL + 8 * (e))
#define MAIN_VINT(v)        (0x33d00000ULL + 0x1000 * (v) + 0x10)
#define MCU_IMAP(e)         (0x28560000ULL + 8 * (e))
#define MCU_VINT(v)         (0x2a700000ULL + 0x1000 * (v) + 0x10)
#define MCU_GEVI_MAP(j)     (0x28480000ULL + 0x20 * (j))
#define MCU_MCMAP(j)        (0x28580000ULL + 0x20 * (j))
#define MCU_GEVI_COUNT(j)   (0x2a600000ULL + 0x1000 * (j))
#define MODSS0_IMAP(e)      (0x30900000ULL + 8 * (e))
#define MODSS0_VINT(v)      (0x33c00000ULL + 0x1000 * (v) + 0x10)
#define MODSS1_IMAP(e)      (0x30908000ULL + 8 * (e))
#define MODSS1_VINT(v)      (0x33c40000ULL + 0x1000 * (v) + 0x10)

/* One rising edge of LEVI 52 (mailbox 0 user 0) to global event @gevt */
static void send_gevt(QTestState *q, uint32_t gevt)
{
    qtest_writeq(q, MAIN_L2G(52), (1u << 31) | gevt);
    qtest_writel(q, MBOX0 + 0x40, 0x1234);      /* MESSAGE_0: line up */
    qtest_readl(q, MBOX0 + 0x40);               /* queue empty: down */
}

static void test_event_map(void)
{
    QTestState *q = start("");
    static const struct {
        uint32_t gevt;
        uint64_t imap, vint;
        uint32_t v, bit;
    } sevt[] = {
        /* main NAVSS0 UDMASS_INTA0: SEVI 0-4607 */
        { 0, MAIN_IMAP(0), MAIN_VINT(20), 20, 1 },
        { 4607, MAIN_IMAP(4607), MAIN_VINT(20), 20, 2 },
        /* MCU UDMASS INTA: 16384-17919 */
        { 16384, MCU_IMAP(0), MCU_VINT(30), 30, 3 },
        { 17919, MCU_IMAP(1535), MCU_VINT(30), 30, 4 },
        /* NAVSS0 INTA0 / INTA1 (MODSS): 20480-21503, 22528-23551 */
        { 20480, MODSS0_IMAP(0), MODSS0_VINT(5), 5, 5 },
        { 21503, MODSS0_IMAP(1023), MODSS0_VINT(5), 5, 6 },
        { 22528, MODSS1_IMAP(0), MODSS1_VINT(6), 6, 7 },
        { 23551, MODSS1_IMAP(1023), MODSS1_VINT(6), 6, 8 },
    };

    qtest_writel(q, MBOX0 + 0x108, 1);          /* IRQ_ENABLE_SET_0 */
    for (int i = 0; i < ARRAY_SIZE(sevt); i++) {
        uint64_t before;

        g_test_message("global event %u", sevt[i].gevt);
        qtest_writeq(q, sevt[i].imap, (sevt[i].v << 8) | sevt[i].bit);
        before = qtest_readq(q, sevt[i].vint);
        g_assert_cmphex(before & (1ULL << sevt[i].bit), ==, 0);
        send_gevt(q, sevt[i].gevt);
        g_assert_cmphex(qtest_readq(q, sevt[i].vint), ==,
                        before | (1ULL << sevt[i].bit));
    }
    /* one past the main SEVT range is not the main INTA's event 4608 */
    qtest_writeq(q, MAIN_IMAP(4607), (21 << 8) | 0);
    send_gevt(q, 4608);
    g_assert_cmphex(qtest_readq(q, MAIN_VINT(21)), ==, 0);

    /* MCU GEVI counter 3 = global event 39936 + 3: counted, its map sends */
    qtest_writeq(q, MCU_IMAP(12), (31 << 8) | 0);
    qtest_writeq(q, MCU_GEVI_MAP(3), 16384 + 12);
    send_gevt(q, 39936 + 3);
    g_assert_cmphex(qtest_readl(q, MCU_GEVI_COUNT(3)), ==, 1);
    g_assert_cmphex(qtest_readq(q, MCU_VINT(31)), ==, 1);

    /* MCU multicast 5 = global event 34816 + 5: both indices fire */
    qtest_writeq(q, MCU_IMAP(13), (32 << 8) | 1);
    qtest_writeq(q, MCU_IMAP(14), (32 << 8) | 2);
    qtest_writeq(q, MCU_MCMAP(5), ((uint64_t)(16384 + 14) << 32) |
                 (16384 + 13));
    send_gevt(q, 34816 + 5);
    g_assert_cmphex(qtest_readq(q, MCU_VINT(32)), ==, 0x6);
    qtest_quit(q);
}

/* ---- ring accelerators (TRM 5.5.26.2.5, 5.5.26.3.7) ---- */

#define RING_MEM            0x80600000ULL
#define MAIN_RA_CFG(r)      (0x31080000ULL + 0x100ULL * (r))
#define MAIN_RA_RT(r)       (0x3c000000ULL + 0x1000ULL * (r))
#define MAIN_RA_FIFO(r)     (0x38000000ULL + 0x1000ULL * (r))
#define MAIN_RA_MON(m)      (0x32000000ULL + 0x1000ULL * (m))
#define MCU_RA_CFG(r)       (0x28440000ULL + 0x100ULL * (r))
#define MCU_RA_RT(r)        (0x2b800000ULL + 0x1000ULL * (r))
#define MCU_RA_FIFO(r)      (0x2b000000ULL + 0x1000ULL * (r))
#define MCU_RA_MON(m)       (0x2a280000ULL + 0x1000ULL * (m))
#define MCU_PROXY_GCFG      0x28590000ULL
#define MCU_PROXY(p)        (0x2a500000ULL + 0x1000ULL * (p))
#define PX_DATA(p, off)     (MCU_PROXY(p) + 0x200 + (off))
#define PX_STATUS(p)        (MCU_PROXY(p) + 0x4)
#define RT_OCC              0x18
#define FIFO_TAIL           0x200

/* message mode, element 4 << @elsize bytes, @count elements */
static void ring_setup(QTestState *q, uint64_t cfg, uint64_t base,
                       uint32_t elsize, uint32_t count)
{
    qtest_writel(q, cfg + 0x40, (uint32_t)base);
    qtest_writel(q, cfg + 0x44, base >> 32);
    qtest_writel(q, cfg + 0x48, (1U << 30) | (elsize << 24) | count);
}

/*
 * The last ring of the range takes a push through its target window and
 * holds it; the 32 monitors each have MON_CONTROL (reset FFFF0000h).
 */
static void check_ringacc(QTestState *q, uint64_t cfg, uint64_t fifo,
                          uint64_t rt, uint64_t mon0, uint64_t mem)
{
    ring_setup(q, cfg, mem, 1, 4);
    g_assert_cmpuint(qtest_readl(q, rt + RT_OCC), ==, 0);
    qtest_writeq(q, fifo + FIFO_TAIL + 0x1f8, 0x1234567890abcdefULL);
    g_assert_cmpuint(qtest_readl(q, rt + RT_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(q, mem), ==, 0x1234567890abcdefULL);
    for (int m = 0; m < 32; m++) {
        g_assert_cmphex(qtest_readl(q, mon0 + 0x1000 * m), ==, 0xffff0000);
    }
    qtest_writel(q, mon0 + 0x1000 * 31, 0x12340000);
    g_assert_cmphex(qtest_readl(q, mon0 + 0x1000 * 31), ==, 0x12340000);
    g_assert_cmphex(qtest_readl(q, mon0), ==, 0xffff0000);
}

static void test_main_ringacc(void)
{
    QTestState *q = start("");

    check_ringacc(q, MAIN_RA_CFG(1023), MAIN_RA_FIFO(1023), MAIN_RA_RT(1023),
                  MAIN_RA_MON(0), RING_MEM);
    qtest_quit(q);
}

static void test_mcu_ringacc(void)
{
    QTestState *q = start("");

    check_ringacc(q, MCU_RA_CFG(285), MCU_RA_FIFO(285), MCU_RA_RT(285),
                  MCU_RA_MON(0), RING_MEM);
    qtest_quit(q);
}

/*
 * MCU PROXY0: 64 threads (0-63, CONFIG 40h), a 256-byte element pushed
 * whole through thread 63 into MCU ring 285; a 512-byte element (ELSIZE
 * 7) and a queue past the 286 are errors.
 */
static void test_mcu_proxy(void)
{
    QTestState *q = start("");

    g_assert_cmphex(qtest_readl(q, MCU_PROXY_GCFG + 4), ==, 0x40);
    ring_setup(q, MCU_RA_CFG(285), RING_MEM, 6, 2);
    qtest_writel(q, MCU_PROXY(63), (6 << 24) | (1 << 16) | 285);
    for (int i = 0; i < 32; i++) {
        qtest_writeq(q, PX_DATA(63, 0x100 + 8 * i), 0x6300000000ULL + i);
        g_assert_cmpuint(qtest_readl(q, MCU_RA_RT(285) + RT_OCC), ==,
                         i < 31 ? 0 : 1);
    }
    for (int i = 0; i < 32; i++) {
        g_assert_cmphex(qtest_readq(q, RING_MEM + 8 * i), ==,
                        0x6300000000ULL + i);
    }
    g_assert_cmphex(qtest_readl(q, PX_STATUS(63)), ==, 0);

    /* thread 0 to queue 286: there is none */
    qtest_writel(q, MCU_PROXY(0), (1 << 24) | (1 << 16) | 286);
    qtest_writeq(q, PX_DATA(0, 0x1f8), 1);
    g_assert_cmphex(qtest_readl(q, PX_STATUS(0)) & 0x80000000, ==,
                    0x80000000);
    /* thread 1, ELSIZE 7 (512 bytes): beyond the buffer */
    qtest_writel(q, MCU_PROXY(1), (7 << 24) | (1 << 16) | 285);
    qtest_writeq(q, PX_DATA(1, 0x1f8), 1);
    g_assert_cmphex(qtest_readl(q, PX_STATUS(1)) & 0x80000000, ==,
                    0x80000000);
    g_assert_cmpuint(qtest_readl(q, MCU_RA_RT(285) + RT_OCC), ==, 1);
    qtest_quit(q);
}

/* ---- Route IDs (TRM Tables 5-72, 5-75) ---- */

static uint64_t qom_uint(QTestState *q, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v;

    g_assert(qdict_haskey(r, "return"));
    v = qdict_get_int(r, "return");
    qobject_unref(r);
    return v;
}

/*
 * The ring accelerators' ring memory accesses carry RINGACC0.DST (200,
 * MCU 3624): a ring whose memory is a hole names it in the bus error.
 * The UDMAPs' UMEMW / UMEMR ports: 170 / 171, MCU 3586 / 3587.
 */
static void test_route_ids(void)
{
    g_autofree char *log = NULL;
    g_autofree char *text = NULL;
    int fd = g_file_open_tmp("integ-navss-XXXXXX.log", &log, NULL);
    g_autofree char *args = NULL;
    QTestState *q;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    args = g_strdup_printf("-d guest_errors -D %s", log);
    q = start(args);
    ring_setup(q, MAIN_RA_CFG(1000), 0x40108000ULL, 1, 4);
    qtest_writeq(q, MAIN_RA_FIFO(1000) + FIFO_TAIL + 0x1f8, 1);
    ring_setup(q, MCU_RA_CFG(200), 0x40108000ULL, 1, 4);
    qtest_writeq(q, MCU_RA_FIFO(200) + FIFO_TAIL + 0x1f8, 1);
    g_assert_cmpuint(qom_uint(q, "/machine/soc/main-udmap", "route-id-wr"),
                     ==, 170);
    g_assert_cmpuint(qom_uint(q, "/machine/soc/main-udmap", "route-id-rd"),
                     ==, 171);
    g_assert_cmpuint(qom_uint(q, "/machine/soc/mcu-udmap", "route-id-wr"),
                     ==, 3586);
    g_assert_cmpuint(qom_uint(q, "/machine/soc/mcu-udmap", "route-id-rd"),
                     ==, 3587);
    qtest_quit(q);
    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    g_assert_nonnull(strstr(text, "ring 1000: bus error writing"));
    g_assert_nonnull(strstr(text, "(route 200)"));
    g_assert_nonnull(strstr(text, "ring 200: bus error writing"));
    g_assert_nonnull(strstr(text, "(route 3624)"));
    unlink(log);
}

/* ---- NAVSS interrupt routers: muxing only (5.5.26.2.4, 5.5.26.3.4) ---- */

#define INT_ENABLE          (1U << 16)
#define MUXCNTL(j)          (0x4 + 4 * (j))

/*
 * Output 5 follows input 7 level for level, with nothing to acknowledge
 * (no INTD status or EOI); output 6 on the same input follows it too;
 * ENABLE clear keeps the output low.
 */
static void check_router(const char *path, uint64_t base)
{
    QTestState *q = start("");

    qtest_irq_intercept_out(q, path);
    qtest_writel(q, base + MUXCNTL(5), INT_ENABLE | 7);
    qtest_writel(q, base + MUXCNTL(6), INT_ENABLE | 7);
    g_assert_cmphex(qtest_readl(q, base + MUXCNTL(5)), ==, INT_ENABLE | 7);
    g_assert_false(qtest_get_irq(q, 5));
    for (int i = 0; i < 2; i++) {
        qtest_set_irq_in(q, path, NULL, 7, 1);
        g_assert_true(qtest_get_irq(q, 5));
        g_assert_true(qtest_get_irq(q, 6));
        qtest_set_irq_in(q, path, NULL, 7, 0);
        g_assert_false(qtest_get_irq(q, 5));
        g_assert_false(qtest_get_irq(q, 6));
    }
    qtest_writel(q, base + MUXCNTL(5), 7);
    qtest_set_irq_in(q, path, NULL, 7, 1);
    g_assert_false(qtest_get_irq(q, 5));
    g_assert_true(qtest_get_irq(q, 6));
    qtest_quit(q);
}

static void test_navss_intr_mux(void)
{
    check_router("/machine/soc/main-navss-intr", 0x310e0000ULL);
    check_router("/machine/soc/mcu-navss-intr", 0x28540000ULL);
}

/* ---- UART integration (TRM 5.5.33) ---- */

#define MCU_UART0           0x40a00000ULL
#define WKUP_UART0          0x42300000ULL
#define UART_IER            0x04
#define UART_LSR            0x14
#define UART_MDR1           0x20
#define UART_MDR4           0x88
#define UART_SCCR           0xa0

/* THR empty with ETBEI set raises the instance's GIC SPI, cleared lowers */
static void test_uart_irq_lines(void)
{
    static const struct { uint64_t base; int spi; } u[] = {
        { MCU_UART0, 846 }, { WKUP_UART0, 897 },
    };
    QTestState *q = start("");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    for (int i = 0; i < ARRAY_SIZE(u); i++) {
        qtest_writel(q, u[i].base + UART_MDR1, 0);      /* UART 16x */
        g_assert_false(qtest_get_irq(q, u[i].spi));
        qtest_writel(q, u[i].base + UART_IER, 0x02);
        g_assert_true(qtest_get_irq(q, u[i].spi));
        g_assert_false(qtest_get_irq(q, u[1 - i].spi));
        qtest_writel(q, u[i].base + UART_IER, 0);
        g_assert_false(qtest_get_irq(q, u[i].spi));
    }
    qtest_quit(q);
}

/*
 * No synchronous or ISO7816 mode: MDR4 and SCCR keep what the sheet
 * gives, the modes are logged as not on this device, the UART goes on as
 * a UART (THR and TX shift register empty).
 */
static void test_uart_no_sync_iso(void)
{
    g_autofree char *log = NULL;
    g_autofree char *text = NULL;
    g_autofree char *args = NULL;
    int fd = g_file_open_tmp("integ-uart-XXXXXX.log", &log, NULL);
    QTestState *q;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    args = g_strdup_printf("-d unimp -D %s", log);
    q = start(args);
    qtest_writel(q, MCU_UART0 + UART_MDR1, 0);
    g_assert_cmphex(qtest_readl(q, MCU_UART0 + UART_MDR4), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_UART0 + UART_SCCR), ==, 0x07);
    qtest_writel(q, MCU_UART0 + UART_MDR4, 0x01);
    qtest_writel(q, MCU_UART0 + UART_SCCR, 0x00);
    g_assert_cmphex(qtest_readl(q, MCU_UART0 + UART_MDR4), ==, 0x01);
    g_assert_cmphex(qtest_readl(q, MCU_UART0 + UART_SCCR), ==, 0x00);
    g_assert_cmphex(qtest_readl(q, MCU_UART0 + UART_LSR) & 0x60, ==, 0x60);
    qtest_quit(q);
    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    g_assert_nonnull(strstr(text, "MDR4 synchronous, ISO7816 and 9-bit "
                            "modes (not supported on this device"));
    g_assert_nonnull(strstr(text, "SCCR ISO7816 (not supported on this "
                            "device"));
    unlink(log);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-integ-navss/event-map", test_event_map);
    qtest_add_func("/j784s4-integ-navss/main-ringacc", test_main_ringacc);
    qtest_add_func("/j784s4-integ-navss/mcu-ringacc", test_mcu_ringacc);
    qtest_add_func("/j784s4-integ-navss/mcu-proxy", test_mcu_proxy);
    qtest_add_func("/j784s4-integ-navss/route-ids", test_route_ids);
    qtest_add_func("/j784s4-integ-navss/navss-intr-mux",
                   test_navss_intr_mux);
    qtest_add_func("/j784s4-integ-navss/uart-irq-lines",
                   test_uart_irq_lines);
    qtest_add_func("/j784s4-integ-navss/uart-no-sync-iso",
                   test_uart_no_sync_iso);
    return g_test_run();
}
