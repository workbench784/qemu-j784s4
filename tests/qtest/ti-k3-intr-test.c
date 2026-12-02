/*
 * QTests for the J784S4 interrupt routers (ti-k3-intr) and the DMSC's
 * resource management, on the j784s4-evm machine
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's rm-cfg.yaml (ti-u-boot 11.02.18) for host 12's
 * ranges, TISCI 12.02.03 interrupt_cfg.html for the router sizes and their
 * GIC INTIDs, the TRM SPRUJ52E register spreadsheet for PID and MUXCNTL.
 * TISCI messages go over the secure proxy as Linux sends them: host 12
 * (A72_2) writes thread 13 and reads thread 11.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60

#define AOP                 (1U << 1)
#define ACK                 (1U << 1)
#define RM_IRQ_SET          0x1000
#define RM_IRQ_RELEASE      0x1001
#define RM_GET_RANGE        0x1500

#define MAIN_GPIO_INTR      0x00a00000ULL
#define WKUP_GPIO_INTR      0x42200000ULL
#define NAVSS_INTR          0x310e0000ULL
#define MUXCNTL(j)          (0x4 + 4 * (j))
#define INT_ENABLE          (1U << 16)
#define PID                 0x66948100

#define GIC_PATH            "/machine/soc/gic"
#define WKUP_PATH           "/machine/soc/wkup-gpio-intr"
#define MAIN_PATH           "/machine/soc/main-gpio-intr"
#define NAVSS_PATH          "/machine/soc/main-navss-intr"

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static Msg xfer(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return resp;
}

static bool acked(const Msg *r)
{
    return ldl_le_p(&r->b[4]) & ACK;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* Drain anything queued at reset on the reply thread. */
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static Msg range_req(uint16_t dev, uint8_t subtype, uint8_t shost)
{
    Msg m = msg(RM_GET_RANGE);

    stw_le_p(&m.b[8], dev);
    m.b[10] = subtype;
    m.b[11] = shost;
    return m;
}

static void check_range(QTestState *qts, uint16_t dev, uint8_t subtype,
                        uint8_t shost, uint16_t start, uint16_t num)
{
    Msg req = range_req(dev, subtype, shost);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, start);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, num);
    g_assert_cmpuint(lduw_le_p(&r.b[12]), ==, 0);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, 0);
}

static bool irq_msg(QTestState *qts, uint16_t type, uint32_t valid,
                    uint16_t src_id, uint16_t src_index, uint16_t dst_id,
                    uint16_t dst_irq, uint8_t shost)
{
    Msg m = msg(type), r;

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], src_id);
    stw_le_p(&m.b[14], src_index);
    stw_le_p(&m.b[16], dst_id);
    stw_le_p(&m.b[18], dst_irq);
    m.b[27] = shost;
    r = xfer(qts, &m);
    return acked(&r);
}

static bool irq_set(QTestState *qts, uint16_t dev, uint16_t in, uint16_t out)
{
    return irq_msg(qts, RM_IRQ_SET, 0x3, dev, in, dev, out, 0xff);
}

static bool irq_release(QTestState *qts, uint16_t dev, uint16_t in,
                        uint16_t out)
{
    return irq_msg(qts, RM_IRQ_RELEASE, 0x3, dev, in, dev, out, 0xff);
}

static void test_registers(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, MAIN_GPIO_INTR), ==, PID);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR), ==, PID);
    g_assert_cmphex(qtest_readl(qts, NAVSS_INTR), ==, PID);
    /* PID is read-only. */
    qtest_writel(qts, NAVSS_INTR, 0);
    g_assert_cmphex(qtest_readl(qts, NAVSS_INTR), ==, PID);
    /* Reset 0; the MUX_CNTL field is 8, 7 and 9 bits wide. */
    g_assert_cmphex(qtest_readl(qts, MAIN_GPIO_INTR + MUXCNTL(63)), ==, 0);
    qtest_writel(qts, MAIN_GPIO_INTR + MUXCNTL(63), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN_GPIO_INTR + MUXCNTL(63)), ==,
                    INT_ENABLE | 0xff);
    qtest_writel(qts, WKUP_GPIO_INTR + MUXCNTL(31), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + MUXCNTL(31)), ==,
                    INT_ENABLE | 0x7f);
    qtest_writel(qts, NAVSS_INTR + MUXCNTL(511), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, NAVSS_INTR + MUXCNTL(511)), ==,
                    INT_ENABLE | 0x1ff);
    /* Past the last MUXCNTL: reads 0, writes ignored. */
    qtest_writel(qts, MAIN_GPIO_INTR + MUXCNTL(64), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN_GPIO_INTR + MUXCNTL(64)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + 0x3fc), ==, 0);
    qtest_quit(qts);
}

/*
 * The five routers added in wave 1 (register workbook sheets 149
 * MAIN2MCU_LVL_INTRTR0, 150 MAIN2MCU_PLS_INTRTR0, 25 CMPEVENT_INTRTR0, 242
 * TIMESYNC_INTRTR0, 169 MCU_NAVSS0_INTR_ROUTER_0): PID 66948100h read-only,
 * MUXCNTL_j reset 0h, INT_ENABLE bit 16 and MUX_CNTL 8:0, 6:0, 3:0, 5:0,
 * 8:0 R/W, the rest reserved; past the last j reads 0.
 */
static void test_registers_wave1(void)
{
    static const struct {
        uint64_t base;
        unsigned outputs;
        uint32_t mux;
    } r[] = {
        { 0x00a10000, 64, 0x1ff }, { 0x00a20000, 48, 0x7f },
        { 0x00a30000, 16, 0xf }, { 0x00a40000, 48, 0x3f },
        { 0x28540000, 64, 0x1ff },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(r); i++) {
        uint64_t last = r[i].base + MUXCNTL(r[i].outputs - 1);

        g_assert_cmphex(qtest_readl(qts, r[i].base), ==, PID);
        qtest_writel(qts, r[i].base, 0);
        g_assert_cmphex(qtest_readl(qts, r[i].base), ==, PID);
        g_assert_cmphex(qtest_readl(qts, last), ==, 0);
        qtest_writel(qts, last, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, last), ==, INT_ENABLE | r[i].mux);
        qtest_writel(qts, last, 0);
        g_assert_cmphex(qtest_readl(qts, last), ==, 0);
    }
    /* TI Linux's timesync_router state: MUXCNTL_25 <- 0x10011 (in 17). */
    qtest_writel(qts, 0x00a40000 + MUXCNTL(25), 0x0001ffff & 0x10011);
    g_assert_cmphex(qtest_readl(qts, 0x00a40068), ==, 0x10011);
    qtest_quit(qts);
}

/*
 * CMPEVENT_INTRTR0 outputs 0-3 reach GIC500SS_SPI_IN_544-547 (appendix
 * sheet 2), QEMU GIC input 512-515: input 5 routed by MMIO to output 2.
 */
static void test_cmpevent_to_gic(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, GIC_PATH);
    qtest_writel(qts, 0x00a30000 + MUXCNTL(2), INT_ENABLE | 5);
    g_assert_false(qtest_get_irq(qts, 544 - 32 + 2));
    qtest_set_irq_in(qts, "/machine/soc/cmpevent-intr", NULL, 5, 1);
    g_assert_true(qtest_get_irq(qts, 544 - 32 + 2));
    qtest_writel(qts, 0x00a30000 + MUXCNTL(2), 5);
    g_assert_false(qtest_get_irq(qts, 544 - 32 + 2));
    qtest_quit(qts);
}

/*
 * Inputs of the MAIN2MCU routers (appendix sheet 1): MAIN2MCU_LVL IN_96
 * is UART0 (l.2947), PLS IN_63 + j GPIOMUX_INTRTR0_OUTP_OUT_j (l.3167).
 * The router outputs go to the MCU R5 VIMs; the test takes them over.
 */
static void test_main2mcu_inputs(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_out(qts, "/machine/soc/main2mcu-lvl-intr");
    qtest_writel(qts, 0x00a10000 + MUXCNTL(1), INT_ENABLE | 96);
    g_assert_false(qtest_get_irq(qts, 1));
    /* UART0 IER.ETBEI (offset 4 at regshift 2): THR empty raises it. */
    qtest_writeb(qts, 0x02800004, 0x02);
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_writeb(qts, 0x02800004, 0);
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_quit(qts);

    /*
     * MMCSD0 (EMMCSS_INTR_OUT_0) is LVL IN_28: a forced command-timeout
     * error (SDHCI FEERINTSTS, 0x52) with its status and signal enabled.
     */
    qts = start();
    qtest_irq_intercept_out(qts, "/machine/soc/main2mcu-lvl-intr");
    qtest_writel(qts, 0x00a10000 + MUXCNTL(3), INT_ENABLE | 28);
    qtest_writel(qts, 0x04f80034, 0xffff0000);
    qtest_writel(qts, 0x04f80038, 0xffff0000);
    g_assert_false(qtest_get_irq(qts, 3));
    qtest_writel(qts, 0x04f80050, 0x00010000);
    g_assert_true(qtest_get_irq(qts, 3));
    qtest_writel(qts, 0x04f80030, 0xffff0000);
    g_assert_false(qtest_get_irq(qts, 3));
    qtest_quit(qts);

    qts = start();
    qtest_irq_intercept_out(qts, "/machine/soc/main2mcu-pls-intr");
    qtest_writel(qts, 0x00a00000 + MUXCNTL(5), INT_ENABLE | 3);
    qtest_writel(qts, 0x00a20000 + MUXCNTL(2), INT_ENABLE | (63 + 5));
    qtest_set_irq_in(qts, "/machine/soc/main-gpio-intr", NULL, 3, 1);
    g_assert_true(qtest_get_irq(qts, 2));
    qtest_set_irq_in(qts, "/machine/soc/main-gpio-intr", NULL, 3, 0);
    g_assert_false(qtest_get_irq(qts, 2));
    qtest_quit(qts);
}

/*
 * The GIC-500 r1p1 identity and IMPDEF registers (register workbook
 * sheet 124, COMPUTE_CLUSTER0_GIC500SS): GICD_TYPER l.14
 * 007B04FEh, GICD/GITS/GICR_IIDR l.26, 8559, 8671 0001143Bh; GICD_ESTATUSR
 * bit 31 and ERRTESTR 1:0 R/W (l.8452, 8455), reset 0. GICR_MISCSTATUSR
 * (SGI frame C000h, l.8779) reads 0 with the core asleep and is read-only,
 * GITS_TRKCTLR (l.8611) is write-only (Arm DDI 0516E tables 3-20, 3-23;
 * their function: /j784s4-evm/gic500-lpi-track, /j784s4-evm/gic/
 * miscstatusr).
 */
static void test_gic500_identity(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, 0x01800004), ==, 0x007b04fe);
    g_assert_cmphex(qtest_readl(qts, 0x01800008), ==, 0x0001143b);
    g_assert_cmphex(qtest_readl(qts, 0x01820004), ==, 0x0001143b);
    g_assert_cmphex(qtest_readl(qts, 0x01900004), ==, 0x0001143b);
    g_assert_cmphex(qtest_readl(qts, 0x0180c000), ==, 0);
    qtest_writel(qts, 0x0180c000, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x0180c000), ==, 0x80000000);
    qtest_writel(qts, 0x0180c004, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x0180c004), ==, 3);
    g_assert_cmphex(qtest_readl(qts, 0x0191c000), ==, 0);
    qtest_writel(qts, 0x0191c000, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x0191c000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x0182c000), ==, 0);
    qtest_writel(qts, 0x0182c000, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x0182c000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x0182c004), ==, 0);   /* GITS_TRKR */
    /* SPISR0 (C084h): SPI 32-63 input levels; CMPEVENT out 0 is INTID 544 */
    g_assert_cmphex(qtest_readl(qts, 0x0180c084 + 4 * (544 / 32 - 1)), ==, 0);
    qtest_writel(qts, 0x00a30000 + MUXCNTL(0), INT_ENABLE | 1);
    qtest_set_irq_in(qts, "/machine/soc/cmpevent-intr", NULL, 1, 1);
    g_assert_cmphex(qtest_readl(qts, 0x0180c084 + 4 * (544 / 32 - 1)), ==, 1);
    /* a reset brings the IMPDEF registers back to 0 */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x0180c000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x0191c000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x0182c000), ==, 0);
    qtest_quit(qts);
}

/*
 * Message-based SPIs (gic500-impdef; sheet 124 l.8541-8552, Arm's
 * GICD_SETSPI_NSR/CLRSPI_NSR/SETSPI_SR/CLRSPI_SR): in the GICD frame and
 * the GIC_MESSAGE_BASED_SPIS frame at 0x01810000. SPI 544 is level
 * (ICFGR reset), SPI 545 made edge. qtest accesses are Non-secure.
 */
#define GICD_ISPENDR(n)     (0x01800200 + 4 * (n))
#define GICD_ICFGR(n)       (0x01800c00 + 4 * (n))

static uint32_t spi_pend(QTestState *qts, int intid)
{
    return (qtest_readl(qts, GICD_ISPENDR(intid / 32)) >> (intid % 32)) & 1;
}

static void test_gic500_msg_spi(void)
{
    /* With security (TF-A's set-up): SPIs are Group 0, NS writes do nothing */
    QTestState *qts = start();

    qtest_writel(qts, 0x01800040, 544);
    qtest_writel(qts, 0x01810040, 544);
    qtest_writel(qts, 0x01810050, 544);
    g_assert_cmphex(qtest_readl(qts, GICD_ISPENDR(17)), ==, 0);
    qtest_quit(qts);

    /* No security (DS 1): _NSR reach every SPI, _SR are WI */
    qts = qtest_init("-machine j784s4-evm -global ti-j784s4.a72-has-el3=off");
    qtest_irq_intercept_in(qts, GIC_PATH);
    g_assert_cmpuint(spi_pend(qts, 544), ==, 0);
    qtest_writel(qts, 0x01800040, 544);             /* SETSPI_NSR, level */
    g_assert_cmpuint(spi_pend(qts, 544), ==, 1);
    qtest_writel(qts, 0x01800048, 544);             /* CLRSPI_NSR */
    g_assert_cmpuint(spi_pend(qts, 544), ==, 0);
    qtest_writew(qts, 0x01810040, 544);             /* 16 bits, frame 2 */
    g_assert_cmpuint(spi_pend(qts, 544), ==, 1);
    qtest_writel(qts, 0x01810058, 544);             /* CLRSPI_SR: WI */
    g_assert_cmpuint(spi_pend(qts, 544), ==, 1);
    /* ICPENDR clears the latch only; the message level holds */
    qtest_writel(qts, 0x01800280 + 4 * 17, 1);
    g_assert_cmpuint(spi_pend(qts, 544), ==, 1);
    qtest_writel(qts, 0x01810048, 544);
    g_assert_cmpuint(spi_pend(qts, 544), ==, 0);
    qtest_writel(qts, 0x01810050, 544);             /* SETSPI_SR: WI */
    g_assert_cmpuint(spi_pend(qts, 544), ==, 0);
    /* edge SPI 545: SET latches pending, CLR removes it */
    qtest_writel(qts, GICD_ICFGR(34), 2u << 2);
    qtest_writel(qts, 0x01810040, 545);
    g_assert_cmpuint(spi_pend(qts, 545), ==, 1);
    qtest_writel(qts, 0x01800048, 545);
    g_assert_cmpuint(spi_pend(qts, 545), ==, 0);
    /* INTID not an SPI, reserved offsets, reads: no effect, 0 */
    qtest_writel(qts, 0x01810040, 20);
    qtest_writel(qts, 0x01810044, 544);
    g_assert_cmpuint(spi_pend(qts, 544), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x01810040), ==, 0);
    /* reset deasserts a message level */
    qtest_writel(qts, 0x01800040, 544);
    qtest_system_reset(qts);
    g_assert_cmpuint(spi_pend(qts, 544), ==, 0);
    qtest_quit(qts);
}

static void test_ranges(void)
{
    QTestState *qts = start();
    Msg req, r;

    check_range(qts, 10, 0, 0xff, 32, 12);
    check_range(qts, 177, 0, 0xff, 16, 6);
    check_range(qts, 283, 0, 0xff, 16, 78);
    /* Secondary host: host 12 itself, and HOST_ID_ALL's row of dev 11. */
    check_range(qts, 283, 0, HOST_A72_2, 16, 78);
    check_range(qts, 11, 0, 128, 0, 16);

    /* The main INTA and ring accelerator are modelled: answered. */
    check_range(qts, 321, 10, 0xff, 56, 54);
    check_range(qts, 321, 13, 0xff, 56, 1024);
    check_range(qts, 315, 1, 0xff, 878, 128);

    /* The BCDMA CSI is answered: rchans 0-31. */
    check_range(qts, 281, 33, 0xff, 0, 32);
    /* The MCU aggregator is held back; no row: NAK. */
    req = range_req(331, 10, 0xff);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    req = range_req(11, 0, 0xff);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    req = range_req(10, 0, 13);
    r = xfer(qts, &req);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

static void test_irq_set_release(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, GIC_PATH);

    /* wkup_gpio0 bank 0 (input 103) to host 12's first output, 16. */
    g_assert_true(irq_set(qts, 177, 103, 16));
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + MUXCNTL(16)), ==,
                    INT_ENABLE | 103);
    /* Output 16 is INTID 960: QEMU SPI 928. */
    qtest_set_irq_in(qts, WKUP_PATH, NULL, 103, 1);
    g_assert_true(qtest_get_irq(qts, 928));
    qtest_set_irq_in(qts, WKUP_PATH, NULL, 103, 0);
    g_assert_false(qtest_get_irq(qts, 928));
    qtest_set_irq_in(qts, WKUP_PATH, NULL, 103, 1);
    g_assert_true(qtest_get_irq(qts, 928));

    /*
     * Release: the register goes to 0 (PDK's Sciclient reads the mux back
     * to find free inputs), the line drops though the input is high.
     */
    g_assert_true(irq_release(qts, 177, 103, 16));
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + MUXCNTL(16)), ==, 0);
    g_assert_false(qtest_get_irq(qts, 928));
    /* Twice, or for another input: NAK. */
    g_assert_false(irq_release(qts, 177, 103, 16));
    g_assert_true(irq_set(qts, 177, 104, 21));
    g_assert_false(irq_release(qts, 177, 103, 21));
    g_assert_true(irq_release(qts, 177, 104, 21));

    /* main_gpio0 bank 0 (145) to output 32: INTID 416, SPI 384. */
    g_assert_true(irq_set(qts, 10, 145, 32));
    qtest_set_irq_in(qts, MAIN_PATH, NULL, 145, 1);
    g_assert_true(qtest_get_irq(qts, 384));
    /* A route set while the input is high raises the line at once. */
    g_assert_true(irq_set(qts, 10, 145, 43));
    g_assert_true(qtest_get_irq(qts, 427 - 32));

    /* NAVSS: mailbox0 cluster 0 user 0 (436) to 16 (INTID 80) and 93. */
    g_assert_true(irq_set(qts, 283, 436, 16));
    g_assert_true(irq_set(qts, 283, 436, 93));
    qtest_set_irq_in(qts, NAVSS_PATH, NULL, 436, 1);
    g_assert_true(qtest_get_irq(qts, 80 - 32));
    g_assert_true(qtest_get_irq(qts, 477 - 32));
    qtest_set_irq_in(qts, NAVSS_PATH, NULL, 436, 0);
    g_assert_false(qtest_get_irq(qts, 80 - 32));
    g_assert_false(qtest_get_irq(qts, 477 - 32));
    qtest_quit(qts);
}

/*
 * RM_IRQ_SET/RELEASE of the wave-1 routers, with rm-cfg.yaml's ranges
 * (ti-u-boot 11.02.18, l.311-356, 1919-1928): MAIN2MCU_LVL (173) outputs
 * 0-31 host 3, 32-55 host 5, 56-63 HOST_ID_ALL; MAIN2MCU_PLS (174) 0-23
 * host 3, 24-39 host 5, 40-47 ALL; CMPEVENT (11) 0-15 ALL; TIMESYNC (176)
 * 0-47 ALL; MCU_NAVSS0_INTR_0 (324) 12-23 host 3, 36-55 host 5. A
 * HOST_ID_ALL range is "for use by all host IDs" (TISCI BOARDCFG_RM.html).
 */
static void test_irq_set_wave1(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, GIC_PATH);
    /* MAIN2MCU_LVL: UART0 (96) to the shared output 56; 0 is host 3's. */
    g_assert_true(irq_set(qts, 173, 96, 56));
    g_assert_cmphex(qtest_readl(qts, 0x00a10000 + MUXCNTL(56)), ==,
                    INT_ENABLE | 96);
    g_assert_false(irq_set(qts, 173, 96, 0));
    g_assert_true(irq_msg(qts, RM_IRQ_SET, 0x80000003, 173, 97, 173, 0, 3));
    g_assert_cmphex(qtest_readl(qts, 0x00a10000 + MUXCNTL(0)), ==,
                    INT_ENABLE | 97);
    g_assert_true(irq_release(qts, 173, 96, 56));
    g_assert_cmphex(qtest_readl(qts, 0x00a10000 + MUXCNTL(56)), ==, 0);
    /* MAIN2MCU_PLS: 40 shared, 39 host 5's. */
    g_assert_true(irq_set(qts, 174, 63, 40));
    g_assert_false(irq_set(qts, 174, 63, 39));
    g_assert_cmphex(qtest_readl(qts, 0x00a20000 + MUXCNTL(40)), ==,
                    INT_ENABLE | 63);
    g_assert_true(irq_release(qts, 174, 63, 40));
    /* CMPEVENT: input 5 to output 2, GIC SPI 544 + 2 (QEMU 512 + 2). */
    g_assert_true(irq_set(qts, 11, 5, 2));
    qtest_set_irq_in(qts, "/machine/soc/cmpevent-intr", NULL, 5, 1);
    g_assert_true(qtest_get_irq(qts, 544 - 32 + 2));
    g_assert_true(irq_release(qts, 11, 5, 2));
    g_assert_false(qtest_get_irq(qts, 544 - 32 + 2));
    g_assert_false(irq_set(qts, 11, 5, 16));
    /* TIMESYNC: Linux's timesync_router state, input 17 to output 25. */
    g_assert_true(irq_set(qts, 176, 17, 25));
    g_assert_cmphex(qtest_readl(qts, 0x00a40000 + MUXCNTL(25)), ==,
                    INT_ENABLE | 17);
    g_assert_false(irq_set(qts, 176, 17, 48));
    /* MCU NAVSS router: host 12 holds none, host 3 holds 12-23. */
    g_assert_false(irq_set(qts, 324, 0, 12));
    g_assert_true(irq_msg(qts, RM_IRQ_SET, 0x80000003, 324, 1, 324, 12, 3));
    g_assert_cmphex(qtest_readl(qts, 0x28540000 + MUXCNTL(12)), ==,
                    INT_ENABLE | 1);
    g_assert_false(irq_msg(qts, RM_IRQ_SET, 0x80000003, 324, 1, 324, 24, 3));
    g_assert_true(irq_msg(qts, RM_IRQ_RELEASE, 0x80000003, 324, 1, 324, 12,
                          3));
    g_assert_cmphex(qtest_readl(qts, 0x28540000 + MUXCNTL(12)), ==, 0);
    qtest_quit(qts);
}

/*
 * Main INTA (321) CFG, IMAP and the stored map regions, sheet 213
 * (NAVSS0_UDMASS_INTA_0): REVISION l.2 66961101h, INTCAP l.9
 * 01001200h, AUXCAP fields l.14-17 (UNMAP 1020h MEVI 200h LEVI 84h GEVI
 * 200h); IMAP_j REGNUM 16:8 BITNUM 5:0 l.137-141; UENTRY0_MAP_j l.18,
 * GEVI_MAP_j l.48, LEVI_MAP_j l.53 reset FFFFh, GEVI_MCMAP_j l.58
 * FFFF0000FFFFh; GEVI_COUNT_j l.65 0h. Addresses: TRM memory map.
 */
static void test_inta_cfg(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readq(qts, 0x30802000), ==, 0x66961101);
    g_assert_cmphex(qtest_readq(qts, 0x30802008), ==, 0x01001200);
    g_assert_cmphex(qtest_readq(qts, 0x30802010), ==, 0x1020020000840200ULL);
    g_assert_cmphex(qtest_readl(qts, 0x30802014), ==, 0x10200200);
    qtest_writeq(qts, 0x30802000, 0);
    g_assert_cmphex(qtest_readq(qts, 0x30802000), ==, 0x66961101);
    /* IMAP: Table 10-104's example, event 10 to VINT 3 bit 8. */
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 10), ==, 0);
    qtest_writeq(qts, 0x30940000 + 8 * 10, (3 << 8) | 8);
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 10), ==, 0x308);
    qtest_writeq(qts, 0x30940000 + 8 * 4607, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 4607), ==, 0x1ff3f);
    /* Stored map registers: reset, writable bits. */
    g_assert_cmphex(qtest_readq(qts, 0x30883000), ==, 0xffff);
    qtest_writeq(qts, 0x30883000, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, 0x30883000), ==, 0x8000ffff);
    /* GEVI_MAP/LEVI_MAP/GEVI_MCMAP 32 B apart (TRM region sizes) */
    g_assert_cmphex(qtest_readq(qts, 0x31040000 + 32 * 511), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, 0x31040008), ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x31100000 + 32 * 131), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, 0x31110000 + 32 * 511), ==,
                    0xffff0000ffffULL);
    qtest_writeq(qts, 0x31100000, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, 0x31100000), ==, 0x8000ffff);
    g_assert_cmphex(qtest_readq(qts, 0x31110000), ==, 0xffff0000ffffULL);
    qtest_writeq(qts, 0x31110000, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, 0x31110000), ==, 0x8000ffff8000ffffULL);
    /* GEVI_COUNT: 0 at reset, an ack above the count leaves 0. */
    g_assert_cmphex(qtest_readq(qts, 0x33800000 + 0x1000 * 511), ==, 0);
    qtest_writeq(qts, 0x33800000, 5);
    g_assert_cmphex(qtest_readq(qts, 0x33800000), ==, 0);
    /* System reset: maps back to TI's resets. */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 10), ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x30883000), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, 0x31110000), ==, 0xffff0000ffffULL);
    qtest_quit(qts);
}

/*
 * Main INTA (321) unmapped events, sheet 213 UENTRY0-5_MAP_j (l.18-47:
 * IRQMODE 31, UMAPIDX 15:0 reset FFFFh, "egress global event index for
 * this unmapped event"; IRQMODE: bitnum 5:0, regnum 14:6). TI's CSL
 * cslr_intaggr_v0.h: UNMAP register i at region + 8 i, so UENTRY0_MAP_0
 * (0x30883000) is unmapped event 0x600 and unmapped event i is at
 * 0x30880000 + 8 i. The source here is the INTA's "unmapped-event" input
 * i; RM_IRQ_SET with src_id 321 (Linux's unmapped-source form) writes
 * UNMAP[src_index] as SYSFW does.
 */
#define INTA_PATH       "/machine/soc/navss-inta"
#define UNMAP(i)        (0x30880000ULL + 8ULL * (i))
#define VSTAT(v)        (0x33d00000ULL + 0x1000ULL * (v) + 0x10)

static bool unmapped_map(QTestState *qts, bool set, uint16_t index,
                         uint16_t vint, uint16_t gevt)
{
    Msg m = msg(set ? RM_IRQ_SET : RM_IRQ_RELEASE), r;

    stl_le_p(&m.b[8], 0x3c);
    stw_le_p(&m.b[12], 321);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[20], 321);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[26] = 0;
    m.b[27] = 0xff;
    r = xfer(qts, &m);
    return acked(&r);
}

static void test_inta_unmapped(void)
{
    QTestState *qts = start();

    /* Resets: first and last of each UENTRY block, and in VIRT_ALIAS_n */
    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(qtest_readq(qts, 0x30883000 + 0x1000 * n), ==,
                        0xffff);
        g_assert_cmphex(qtest_readq(qts, 0x30883ff8 + 0x1000 * n), ==,
                        0xffff);
        g_assert_cmphex(qtest_readq(qts, 0x4b00883000ULL +
                                    0x10000000ULL * (15 - n * 3) +
                                    0x1000 * n), ==, 0xffff);
    }
    /* UMAPIDX: unmapped event 0x800 -> global event 100 -> VINT 5 bit 3 */
    qtest_writeq(qts, 0x30940000 + 8 * 100, (5 << 8) | 3);
    qtest_writeq(qts, UNMAP(0x800), 100);
    g_assert_cmphex(qtest_readq(qts, 0x30884000), ==, 100);
    qtest_set_irq_in(qts, INTA_PATH, "unmapped-event", 0x800, 1);
    g_assert_cmphex(qtest_readq(qts, VSTAT(5)), ==, 1ULL << 3);
    qtest_set_irq_in(qts, INTA_PATH, "unmapped-event", 0x800, 0);
    g_assert_cmphex(qtest_readq(qts, VSTAT(5)), ==, 0);
    /* UMAPIDX FFFFh (reset): disabled, nothing sent */
    qtest_set_irq_in(qts, INTA_PATH, "unmapped-event", 0x801, 1);
    g_assert_cmphex(qtest_readq(qts, VSTAT(5)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, VSTAT(0)), ==, 0);
    qtest_set_irq_in(qts, INTA_PATH, "unmapped-event", 0x801, 0);
    /* IRQMODE, written through VIRT_ALIAS_3: VINT 9 bit 4 directly */
    qtest_writeq(qts, 0x4b30880000ULL + 8 * 0x11ff,
                 (1u << 31) | (9 << 6) | 4);
    g_assert_cmphex(qtest_readq(qts, UNMAP(0x11ff)), ==,
                    (1u << 31) | (9 << 6) | 4);
    qtest_writeq(qts, 0x33d00000 + 0x1000 * 9, 1ULL << 4);  /* ENABLE_SET */
    qtest_set_irq_in(qts, INTA_PATH, "unmapped-event", 0x11ff, 1);
    g_assert_cmphex(qtest_readq(qts, VSTAT(9)), ==, 1ULL << 4);
    g_assert_cmphex(qtest_readq(qts, VSTAT(9) + 0x10), ==, 1ULL << 4);
    qtest_set_irq_in(qts, INTA_PATH, "unmapped-event", 0x11ff, 0);
    g_assert_cmphex(qtest_readq(qts, VSTAT(9)), ==, 0);
    /* An index below UENTRY0 has no register: ignored */
    qtest_set_irq_in(qts, INTA_PATH, "unmapped-event", 0x5ff, 1);
    g_assert_cmphex(qtest_readq(qts, VSTAT(9)), ==, 0);
    /* RM_IRQ_SET/RELEASE of BCDMA CSI rchan 3's ring event (0x1003) */
    g_assert_cmphex(qtest_readq(qts, UNMAP(0x1003)), ==, 0xffff);
    g_assert_true(unmapped_map(qts, true, 0x1003, 56, 120));
    g_assert_cmphex(qtest_readq(qts, UNMAP(0x1003)), ==, 120);
    g_assert_true(unmapped_map(qts, false, 0x1003, 56, 120));
    g_assert_cmphex(qtest_readq(qts, UNMAP(0x1003)), ==, 0xffff);
    /* System reset: UNMAP back to FFFFh */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readq(qts, UNMAP(0x800)), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, UNMAP(0x11ff)), ==, 0xffff);
    qtest_quit(qts);
}

/*
 * The MCU INTA (331) and the MODSS INTAs (310, 311): CFG from sheets 212,
 * 186, 187; the MODSS IMAP maps an event to a VINT whose output reaches
 * NAVSS router input 320 + v (INTA0) / 256 + v (INTA1); the MCU INTA's
 * VINT v is MCU NAVSS router input v. No IMAP region on the MCU INTA.
 */
static void test_inta_others(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readq(qts, 0x283c0000), ==, 0x66969900);
    g_assert_cmphex(qtest_readq(qts, 0x283c0008), ==, 0x01000600);
    g_assert_cmphex(qtest_readq(qts, 0x283c0010), ==, 0x80000c0100ULL);
    g_assert_cmphex(qtest_readq(qts, 0x28480000), ==, 0xffff);
    qtest_writeq(qts, 0x28480000, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, 0x28480000), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, 0x28570000), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, 0x28580000), ==, 0xffff0000ffffULL);
    qtest_writeq(qts, 0x28580000, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, 0x28580000), ==, 0xffff0000ffffULL);
    g_assert_cmphex(qtest_readq(qts, 0x2a600000), ==, 0);
    for (int i = 0; i < 2; i++) {
        uint64_t cfg = 0x30800000 + 0x1000 * i;
        uint64_t imap = 0x30900000 + 0x8000 * i;
        uint64_t intr = 0x33c00000 + 0x40000 * i;

        g_assert_cmphex(qtest_readq(qts, cfg), ==, 0x66961101);
        g_assert_cmphex(qtest_readq(qts, cfg + 8), ==, 0x400400);
        g_assert_cmphex(qtest_readq(qts, cfg + 0x10), ==, 0);
        /* IMAP_5 -> VINT 3 bit 7, R/W mask 1FF3Fh */
        qtest_writeq(qts, imap + 8 * 5, ~0ULL);
        g_assert_cmphex(qtest_readq(qts, imap + 8 * 5), ==, 0x1ff3f);
        qtest_writeq(qts, imap + 8 * 5, (3 << 8) | 7);
        g_assert_cmphex(qtest_readq(qts, imap + 8 * 5), ==, 0x307);
        qtest_writeq(qts, intr + 0x1000 * 3 + 0x10, 1ULL << 7);
        qtest_writeq(qts, intr + 0x1000 * 3, 1ULL << 7);
        g_assert_cmphex(qtest_readq(qts, intr + 0x1000 * 3 + 0x20), ==,
                        1ULL << 7);
    }
    /* MCU INTA IMAP at 0x28560000 (TRM map l.3464, TI PDK), 1536 entries */
    qtest_writeq(qts, 0x28560000 + 8 * 1535, (255 << 8) | 63);
    g_assert_cmphex(qtest_readq(qts, 0x28560000 + 8 * 1535), ==, 0xff3f);
    qtest_writeq(qts, 0x28560000 + 8 * 1535, 0);
    /* MCU INTA VINT 2 -> MCU NAVSS router input 2 -> output 12 enabled */
    qtest_writeq(qts, 0x2a700000 + 0x1000 * 2 + 0x10, 1);
    qtest_writeq(qts, 0x2a700000 + 0x1000 * 2, 1);
    g_assert_cmphex(qtest_readq(qts, 0x2a700000 + 0x1000 * 2 + 0x20), ==, 1);
    /* ALIAS64K: VINT v at + 64 KiB v; main INTA, MODSS 0 and 1 */
    qtest_writeq(qts, 0x4a3d000000ULL + 0x10000 * 7, 0x30);
    g_assert_cmphex(qtest_readq(qts, 0x33d00000 + 0x1000 * 7), ==, 0x30);
    g_assert_cmphex(qtest_readq(qts, 0x4a3d000000ULL + 0x10000 * 7 + 0x1000),
                    ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x4a3c000000ULL + 0x10000 * 3 + 0x20),
                    ==, 1ULL << 7);
    g_assert_cmphex(qtest_readq(qts, 0x4a3c400000ULL + 0x10000 * 3 + 0x20),
                    ==, 1ULL << 7);
    qtest_writeq(qts, 0x4a38000000ULL + 0x10000 * 2, 0);
    g_assert_cmphex(qtest_readq(qts, 0x4a38000000ULL + 0x10000 * 2), ==, 0);
    /* VIRT_ALIAS_n: 0x4B00000000 + 0x10000000 n + (address - 0x30000000) */
    g_assert_cmphex(qtest_readq(qts, 0x4b00800000ULL), ==, 0x66961101);
    g_assert_cmphex(qtest_readq(qts, 0x4bf0801008ULL), ==, 0x400400);
    g_assert_cmphex(qtest_readq(qts, 0x4b50900000ULL + 8 * 5), ==, 0x307);
    g_assert_cmphex(qtest_readq(qts, 0x4b20802008ULL), ==, 0x01001200);
    qtest_writeq(qts, 0x4b70940000ULL + 8 * 9, 0x105);
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 9), ==, 0x105);
    qtest_writeq(qts, 0x30940000 + 8 * 9, 0);
    g_assert_cmphex(qtest_readq(qts, 0x4bf3d00000ULL + 0x1000 * 7), ==, 0x30);
    g_assert_cmphex(qtest_readl(qts, 0x4bf10e0000ULL), ==, 0x66948100);
    qtest_writel(qts, 0x4b310e0004ULL + 4 * 3, 0x10000 | 4);
    g_assert_cmphex(qtest_readl(qts, 0x310e0004 + 4 * 3), ==, 0x10004);
    qtest_writel(qts, 0x310e0004 + 4 * 3, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readq(qts, 0x30900000 + 8 * 5), ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x2a700000 + 0x1000 * 2 + 0x20), ==, 0);
    qtest_quit(qts);
}

/*
 * The main CPSWs' lines into MAIN2MCU_LVL (appendix l.2927-2929,
 * 3040-3042): EVNT_PEND (the model's CPTS line, IRQ 2) of CPSW1 is IN_72,
 * of CPSW9G IN_223; a CPTS TS_PUSH with TS_PEND enabled raises it.
 * STAT_PEND and MDIO_PEND (IN_70/71, 221/222) are wired too; the model
 * never raises them (no statistics or MDIO interrupt modelled).
 */
static void test_cpsw_to_router(void)
{
    static const struct {
        uint64_t base;
        int in;
    } c[] = { { 0x0c200000, 72 }, { 0x0c000000, 223 } };
    QTestState *qts = start();

    qtest_irq_intercept_out(qts, "/machine/soc/main2mcu-lvl-intr");
    for (int i = 0; i < 2; i++) {
        uint64_t cpts = c[i].base + 0x3d000;

        qtest_writel(qts, 0x00a10000 + MUXCNTL(4 + i), INT_ENABLE | c[i].in);
        g_assert_false(qtest_get_irq(qts, 4 + i));
        qtest_writel(qts, cpts + 0x04, 1);          /* CONTROL.CPTS_EN */
        qtest_writel(qts, cpts + 0x28, 1);          /* INT_ENABLE.TS_PEND */
        qtest_writel(qts, cpts + 0x0c, 1);          /* TS_PUSH */
        g_assert_true(qtest_get_irq(qts, 4 + i));
        qtest_writel(qts, cpts + 0x28, 0);
        g_assert_false(qtest_get_irq(qts, 4 + i));
    }
    qtest_quit(qts);
}

static void test_irq_naks(void)
{
    QTestState *qts = start();

    /* Outside host 12's outputs 16..21 of the wkup router. */
    g_assert_false(irq_set(qts, 177, 103, 15));
    g_assert_false(irq_set(qts, 177, 103, 22));
    /* Input past the router's 120. */
    g_assert_false(irq_set(qts, 177, 120, 16));
    g_assert_true(irq_set(qts, 177, 119, 16));
    /* src_id and dst_id differ; not a modelled router; INTA params. */
    g_assert_false(irq_msg(qts, RM_IRQ_SET, 0x3, 10, 103, 177, 17, 0xff));
    g_assert_false(irq_set(qts, 999, 0, 0));
    g_assert_false(irq_msg(qts, RM_IRQ_SET, 0x3c, 321, 0, 0, 0, 0xff));
    g_assert_false(irq_msg(qts, RM_IRQ_SET, 0x1, 177, 103, 177, 17, 0xff));
    /* Secondary host: host 12 itself ACKs, host 13 has no range here. */
    g_assert_true(irq_msg(qts, RM_IRQ_SET, 0x80000003, 177, 105, 177, 18,
                          HOST_A72_2));
    g_assert_false(irq_msg(qts, RM_IRQ_SET, 0x80000003, 177, 105, 177, 19,
                           13));
    /* None of the NAKs touched a register. */
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + MUXCNTL(15)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + MUXCNTL(17)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + MUXCNTL(19)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_INTR + MUXCNTL(18)), ==,
                    INT_ENABLE | 105);
    qtest_quit(qts);
}

/*
 * End to end: a mailbox message reaches the GIC once Linux's RM_IRQ_SET
 * routes the cluster's user to an A72 output. mailbox0 cluster 0 user 0
 * is NAVSS input 436, mailbox1 cluster 11 user 3 is 484 - 44 + 3 = 443.
 */
#define MBOX0(k)            (0x31f80000ULL + (k) * 0x1000)
#define MBOX1(k)            (0x31f90000ULL + (k) * 0x1000)
#define MB_MESSAGE(m)       (0x040 + 4 * (m))
#define MB_IRQ_EN_SET(u)    (0x108 + 0x10 * (u))
#define MB_NEWMSG(m)        (1u << (2 * (m)))

static void test_mailbox_to_gic(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, GIC_PATH);

    /* Unrouted: a pending, enabled message raises nothing. */
    qtest_writel(qts, MBOX0(0) + MB_IRQ_EN_SET(0), MB_NEWMSG(0));
    qtest_writel(qts, MBOX0(0) + MB_MESSAGE(0), 0x1234);
    g_assert_false(qtest_get_irq(qts, 80 - 32));

    /* Routing it while pending raises output 16, INTID 80, SPI 48. */
    g_assert_true(irq_set(qts, 283, 436, 16));
    g_assert_true(qtest_get_irq(qts, 80 - 32));
    /* Reading the message drops it; a new one raises it again. */
    g_assert_cmphex(qtest_readl(qts, MBOX0(0) + MB_MESSAGE(0)), ==, 0x1234);
    g_assert_false(qtest_get_irq(qts, 80 - 32));
    qtest_writel(qts, MBOX0(0) + MB_MESSAGE(0), 0x5678);
    g_assert_true(qtest_get_irq(qts, 80 - 32));

    /* mailbox1 cluster 11 user 3 (443) to output 93: INTID 477. */
    g_assert_true(irq_set(qts, 283, 443, 93));
    g_assert_false(qtest_get_irq(qts, 477 - 32));
    qtest_writel(qts, MBOX1(11) + MB_IRQ_EN_SET(3), MB_NEWMSG(2));
    qtest_writel(qts, MBOX1(11) + MB_MESSAGE(2), 0x9);
    g_assert_true(qtest_get_irq(qts, 477 - 32));
    g_assert_true(qtest_get_irq(qts, 80 - 32));
    qtest_quit(qts);
}

/*
 * INTA local events (appendix sheet 1 l.3826-3957): NAVSS0_MAILBOX_0
 * user 0 = main INTA LEVI 52. LEVI_MAP_52 (L2G 0x31100000 + 0x20 j) to
 * global event 60, IMAP_60 (0x30940000 + 8 e) to VINT 7 bit 9: a new
 * message sets the bit (TRM 10.2.7.2.2.7, 10.2.7.2.2.1). Then the
 * counter path: LEVI_MAP_52 to GEVT 36864 + 3, GEVI_MAP_3 (0x31040000 +
 * 0x20 j) IRQMODE to VINT 8 bit 5: the count goes 0 -> 1, the bit is
 * set; GEVI_COUNT_3 (0x33800000 + 0x1000 j) acked to 0 clears it.
 */
static void test_inta_levi(void)
{
    QTestState *qts = start();

    qtest_writeq(qts, 0x30940000 + 8 * 60, (7 << 8) | 9);
    qtest_writeq(qts, 0x31100000 + 0x20 * 52, (1u << 31) | 60);
    qtest_writel(qts, MBOX0(0) + MB_IRQ_EN_SET(0), MB_NEWMSG(0));
    qtest_writel(qts, MBOX0(0) + MB_MESSAGE(0), 0x1234);
    g_assert_cmphex(qtest_readq(qts, 0x33d00000 + 0x1000 * 7 + 0x10), ==,
                    1ULL << 9);
    qtest_readl(qts, MBOX0(0) + MB_MESSAGE(0));     /* line low again */
    qtest_writeq(qts, 0x31100000 + 0x20 * 52, (1u << 31) | (36864 + 3));
    qtest_writeq(qts, 0x31040000 + 0x20 * 3, (1u << 31) | (8 << 6) | 5);
    qtest_writel(qts, MBOX0(0) + MB_MESSAGE(0), 0x5678);
    g_assert_cmphex(qtest_readl(qts, 0x33800000 + 0x1000 * 3), ==, 1);
    g_assert_cmphex(qtest_readq(qts, 0x33d00000 + 0x1000 * 8 + 0x10), ==,
                    1ULL << 5);
    qtest_writeq(qts, 0x33800000 + 0x1000 * 3, 1);
    g_assert_cmphex(qtest_readl(qts, 0x33800000 + 0x1000 * 3), ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x33d00000 + 0x1000 * 8 + 0x10), ==, 0);
    qtest_quit(qts);
}

/*
 * TIMESYNC_INTRTR0 out 26 = CPSW9G (main_cpsw0, 0x0c000000) CPTS HW1
 * push (appendix sheet 2). CPTS at +0x3d000: CONTROL 0x04 (CPTS_EN 0,
 * HW1_TS_PUSH_EN 8), EVENT_1 0x38 (EVENT_TYPE 23:20 = 3 HW push,
 * PORT_NUMBER 28:24 = 1), EVENT_POP 0x30.
 */
static void test_timesync_cpts_push(void)
{
    QTestState *qts = start();
    const uint64_t cpts = 0x0c000000 + 0x3d000;

    qtest_writel(qts, 0x00a40000 + MUXCNTL(26), INT_ENABLE | 4);
    qtest_set_irq_in(qts, "/machine/soc/timesync-intr", NULL, 4, 1);
    qtest_set_irq_in(qts, "/machine/soc/timesync-intr", NULL, 4, 0);
    g_assert_cmphex(qtest_readl(qts, cpts + 0x20) & 1, ==, 0);  /* off */
    qtest_writel(qts, cpts + 0x04, 1 | (1 << 8));
    qtest_set_irq_in(qts, "/machine/soc/timesync-intr", NULL, 4, 1);
    g_assert_cmphex(qtest_readl(qts, cpts + 0x20) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, cpts + 0x38) & 0x1ff00000, ==,
                    (3 << 20) | (1 << 24));
    qtest_quit(qts);
}

/*
 * Router outputs that go nowhere in this machine are logged under
 * -d unimp (review F2): MAIN2MCU_LVL_INTRTR0 out 5 (MCU R5FSS0 VIM
 * 165, no R5 core without r5f=) and TIMESYNC_INTRTR0 out 34 (the SYNC0_OUT
 * pin, appendix sheet 2).
 */
static void test_unrouted_logged(void)
{
    g_autofree char *log = NULL;
    g_autofree char *text = NULL;
    int fd = g_file_open_tmp("intr-unimp-XXXXXX.log", &log, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm -d unimp -D %s", log);
    qtest_writel(qts, 0x00a10000 + MUXCNTL(5), INT_ENABLE | 7);
    qtest_set_irq_in(qts, "/machine/soc/main2mcu-lvl-intr", NULL, 7, 1);
    qtest_writel(qts, 0x00a40000 + MUXCNTL(34), INT_ENABLE | 4);
    qtest_set_irq_in(qts, "/machine/soc/timesync-intr", NULL, 4, 1);
    qtest_quit(qts);
    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    g_assert_nonnull(strstr(text, "MAIN2MCU_LVL_INTRTR0 out 5 raised"));
    g_assert_nonnull(strstr(text, "TIMESYNC_INTRTR0 out 34 -> SYNC0_OUT"));
}

/*
 * GTC0's push event is TIMESYNC_INTRTR0 IN_1 (appendix sheet 1): bit
 * PUSHEVT (GTC_CFG0 PUSHEVT 5:0, workbook sheet 129) of the count, as a
 * level (TRM 12.9.1.2.4; Table 11-3: TIMESYNC inputs are level). GTC_CFG1
 * 0x00a90000: CNTCR 0x00 (EN bit 0), CNTCV_LO/HI 0x08/0x0c. The machine
 * starts with the GTC off (no boot code); its rate is measured.
 */
#define GTC_PUSHEVT         0x00a80008ULL
#define GTC_CNTCR           0x00a90000ULL
#define GTC_CNTCV_LO        0x00a90008ULL
#define GTC_CNTCV_HI        0x00a9000cULL
#define TIMESYNC_INTR       0x00a40000ULL
#define CPTS9G              (0x0c000000ULL + 0x3d000)
#define CPTS_MCU            (0x46000000ULL + 0x3d000)
#define CPTS_CONTROL        0x04
#define CPTS_INTSTAT_RAW    0x20
#define CPTS_EVENT_POP      0x30
#define CPTS_EVENT_0        0x34
#define CPTS_EVENT_1        0x38
#define CPTS_EVENT_3        0x40
#define CPTS_EN_MODE64      (1 | (1 << 5))  /* CONTROL CPTS_EN, MODE64 */
#define PUSH_BIT            19

static uint64_t gtc_count(QTestState *qts)
{
    uint32_t hi, lo;

    do {
        hi = qtest_readl(qts, GTC_CNTCV_HI);
        lo = qtest_readl(qts, GTC_CNTCV_LO);
    } while (hi != qtest_readl(qts, GTC_CNTCV_HI));
    return ((uint64_t)hi << 32) | lo;
}

/* GTC_CLK in Hz over 1 ms; leaves the GTC stopped at count 0 */
static uint64_t gtc_hz(QTestState *qts)
{
    uint64_t ticks;

    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR) & 1, ==, 0);
    qtest_writel(qts, GTC_CNTCV_HI, 0);
    qtest_writel(qts, GTC_CNTCV_LO, 0);
    qtest_writel(qts, GTC_CNTCR, 1);
    qtest_clock_step(qts, 1000000);
    ticks = gtc_count(qts);
    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_writel(qts, GTC_CNTCV_LO, 0);
    g_assert_cmpuint(ticks, >, 0);
    return ticks * 1000;
}

/* the ns that @counts GTC_CLK edges take, rounded up (the first ns there) */
static int64_t gtc_ns(uint64_t hz, uint64_t counts)
{
    return (counts * 1000000000ULL + hz - 1) / hz;
}

/* pop one HW push event of @cpts: its port and time stamp (RCLK ticks) */
static uint64_t cpts_pop(QTestState *qts, uint64_t cpts, unsigned port)
{
    uint64_t ts;

    g_assert_cmphex(qtest_readl(qts, cpts + CPTS_INTSTAT_RAW) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, cpts + CPTS_EVENT_1) & 0x1ff00000, ==,
                    (3 << 20) | (port << 24));
    ts = qtest_readl(qts, cpts + CPTS_EVENT_0) |
         (uint64_t)qtest_readl(qts, cpts + CPTS_EVENT_3) << 32;
    qtest_writel(qts, cpts + CPTS_EVENT_POP, 1);
    return ts;
}

static void cpts_none(QTestState *qts, uint64_t cpts)
{
    g_assert_cmphex(qtest_readl(qts, cpts + CPTS_INTSTAT_RAW) & 1, ==, 0);
}

/*
 * The push event into CPSW9G CPTS HW1 (TIMESYNC out 26, routed by MMIO):
 * PUSHEVT 19, the count from 0: rising edges at 2^19 + k 2^20 counts,
 * one HW push event each (TRM 11.1.2.9.4: on the rising edge); none on
 * the falling edges at k 2^20.
 */
static void test_gtc_push_cpts(void)
{
    QTestState *qts = start();
    uint64_t hz = gtc_hz(qts);
    uint64_t half = 1ULL << PUSH_BIT, t1, t2;
    int64_t t0;

    qtest_writel(qts, TIMESYNC_INTR + MUXCNTL(26), INT_ENABLE | 1);
    qtest_writel(qts, CPTS9G + CPTS_CONTROL, CPTS_EN_MODE64 | (1 << 8));
    qtest_writel(qts, GTC_PUSHEVT, PUSH_BIT);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, PUSH_BIT);
    t0 = qtest_clock_step(qts, 1);    /* a step of 0 fails: now + 1 */
    qtest_writel(qts, GTC_CNTCR, 1);
    /* the first rising edge, at count 2^19, and not a ns before */
    qtest_clock_step(qts, gtc_ns(hz, half) - 1);
    cpts_none(qts, CPTS9G);
    qtest_clock_step(qts, 1);
    g_assert_cmpuint(gtc_count(qts), >=, half);
    t1 = cpts_pop(qts, CPTS9G, 1);
    cpts_none(qts, CPTS9G);
    /* the falling edge at 2^20: no event; the next rise at 3 * 2^19 */
    qtest_clock_set(qts, t0 + gtc_ns(hz, 3 * half) - 1);
    cpts_none(qts, CPTS9G);
    qtest_clock_step(qts, 1);
    t2 = cpts_pop(qts, CPTS9G, 1);
    g_assert_cmpuint(t2, >, t1);
    /*
     * Four more periods, four more events, each one period (2^20 counts)
     * after the one before: the same CPTS interval, +-1 RCLK tick.
     */
    qtest_clock_step(qts, gtc_ns(hz, 8 * half));
    for (int k = 0; k < 4; k++) {
        uint64_t t = cpts_pop(qts, CPTS9G, 1);

        g_assert_cmpuint(t - t2, >=, t2 - t1 - 1);
        g_assert_cmpuint(t - t2, <=, t2 - t1 + 1);
        t1 = t2;
        t2 = t;
    }
    cpts_none(qts, CPTS9G);
    /* the route off (INT_ENABLE clear): the GTC goes on, the CPTS sees none */
    qtest_writel(qts, TIMESYNC_INTR + MUXCNTL(26), 1);
    qtest_clock_step(qts, gtc_ns(hz, 4 * half));
    cpts_none(qts, CPTS9G);
    qtest_quit(qts);
}

/*
 * The output follows the count only: CNTCR.EN clear holds it (no edges
 * while stopped), a CNTCV load or a PUSHEVT write while stopped sets it
 * at once (a rise is an event). A bit that holds each level for under
 * 1 us of virtual time (PUSHEVT 0 = 2 counts a period) is not driven.
 */
static void test_gtc_push_hold(void)
{
    QTestState *qts = start();
    uint64_t hz = gtc_hz(qts);
    uint64_t half = 1ULL << PUSH_BIT;

    qtest_writel(qts, TIMESYNC_INTR + MUXCNTL(26), INT_ENABLE | 1);
    qtest_writel(qts, CPTS9G + CPTS_CONTROL, CPTS_EN_MODE64 | (1 << 8));
    qtest_writel(qts, GTC_PUSHEVT, PUSH_BIT);
    qtest_writel(qts, GTC_CNTCR, 1);
    qtest_clock_step(qts, gtc_ns(hz, half));
    cpts_pop(qts, CPTS9G, 1);
    /* stopped high: no edges for ten periods */
    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_clock_step(qts, gtc_ns(hz, 20 * half));
    cpts_none(qts, CPTS9G);
    /* a load while stopped: 0 drops the bit, 2^19 raises it (an event) */
    qtest_writel(qts, GTC_CNTCV_LO, 0);
    cpts_none(qts, CPTS9G);
    qtest_writel(qts, GTC_CNTCV_LO, half);
    cpts_pop(qts, CPTS9G, 1);
    /* a new select while stopped at 2^19: bit 20 is 0, bit 19 1 again */
    qtest_writel(qts, GTC_PUSHEVT, PUSH_BIT + 1);
    cpts_none(qts, CPTS9G);
    qtest_writel(qts, GTC_PUSHEVT, PUSH_BIT);
    cpts_pop(qts, CPTS9G, 1);
    /* counting on from 2^19: the next rise at 3 * 2^19 */
    qtest_writel(qts, GTC_CNTCR, 1);
    qtest_clock_step(qts, gtc_ns(hz, 2 * half) - 1);
    cpts_none(qts, CPTS9G);
    qtest_clock_step(qts, 1);
    cpts_pop(qts, CPTS9G, 1);
    /* PUSHEVT 0 (its reset value): too fast to drive, held low */
    qtest_writel(qts, GTC_PUSHEVT, 0);
    qtest_clock_step(qts, 1000000);
    cpts_none(qts, CPTS9G);
    /*
     * The lowest bit driven, 1 us or more per level: the one below it
     * stays low; selected while its bit of the count is 1, it rises at
     * once (the output was held low); two periods on, two more rises.
     */
    for (unsigned n = 1; n < 64; n++) {
        if ((1ULL << n) * 1000000000ULL / hz >= 1000) {
            unsigned rises;

            qtest_writel(qts, GTC_PUSHEVT, n - 1);
            qtest_clock_step(qts, gtc_ns(hz, 8ULL << n));
            cpts_none(qts, CPTS9G);
            rises = 2 + ((gtc_count(qts) >> n) & 1);
            qtest_writel(qts, GTC_PUSHEVT, n);
            qtest_clock_step(qts, gtc_ns(hz, 4ULL << n));
            while (rises--) {
                cpts_pop(qts, CPTS9G, 1);
            }
            break;
        }
    }
    cpts_none(qts, CPTS9G);
    /*
     * A system reset: PUSHEVT 0, the count 0 and stopped, the output
     * low: routed again, PUSHEVT 19 gives no event until 2^19 counts.
     */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0);
    qtest_writel(qts, TIMESYNC_INTR + MUXCNTL(26), INT_ENABLE | 1);
    qtest_writel(qts, CPTS9G + CPTS_CONTROL, CPTS_EN_MODE64 | (1 << 8));
    qtest_writel(qts, GTC_PUSHEVT, PUSH_BIT);
    qtest_clock_step(qts, gtc_ns(hz, 4 * half));
    cpts_none(qts, CPTS9G);
    qtest_writel(qts, GTC_CNTCR, 1);
    qtest_clock_step(qts, gtc_ns(hz, half) - 1);
    cpts_none(qts, CPTS9G);
    qtest_clock_step(qts, 1);
    cpts_pop(qts, CPTS9G, 1);
    qtest_quit(qts);
}

/*
 * A route set over TISCI (RM_IRQ_SET on TIMESYNC_INTRTR0, device 176,
 * outputs 0-47 HOST_ID_ALL): IN_1 to out 24, MCU_CPSW0 CPTS HW3
 * (hw-ts-push 2, CONTROL HW3_TS_PUSH_EN bit 10); and to out 40,
 * NAVSS0_UDMASS_INTA_0 LEVI 100 (appendix sheets 1 and 2), its LEVI_MAP
 * (L2G 0x31100000 + 0x20 j, MODE bit 31) to counted global event 36864 +
 * 7, which GEVI_COUNT_7 (0x33800000 + 0x1000 j) counts: one per rising
 * edge (TRM 10.2.7.2.2.7).
 */
static void test_gtc_push_tisci(void)
{
    QTestState *qts = start();
    uint64_t hz = gtc_hz(qts);
    uint64_t half = 1ULL << PUSH_BIT;

    g_assert_true(irq_set(qts, 176, 1, 24));
    g_assert_cmphex(qtest_readl(qts, TIMESYNC_INTR + MUXCNTL(24)), ==,
                    INT_ENABLE | 1);
    g_assert_true(irq_set(qts, 176, 1, 40));
    qtest_writeq(qts, 0x31100000 + 0x20 * 100, (1u << 31) | (36864 + 7));
    qtest_writel(qts, CPTS_MCU + CPTS_CONTROL, CPTS_EN_MODE64 | (1 << 10));
    qtest_writel(qts, GTC_PUSHEVT, PUSH_BIT);
    qtest_writel(qts, GTC_CNTCR, 1);
    /* three rising edges: 2^19, 3 * 2^19, 5 * 2^19 */
    qtest_clock_step(qts, gtc_ns(hz, 5 * half));
    g_assert_cmphex(qtest_readl(qts, 0x33800000 + 0x1000 * 7), ==, 3);
    for (int k = 0; k < 3; k++) {
        cpts_pop(qts, CPTS_MCU, 3);
    }
    cpts_none(qts, CPTS_MCU);
    g_assert_true(irq_release(qts, 176, 1, 24));
    g_assert_cmphex(qtest_readl(qts, TIMESYNC_INTR + MUXCNTL(24)), ==, 0);
    qtest_clock_step(qts, gtc_ns(hz, 4 * half));
    cpts_none(qts, CPTS_MCU);
    g_assert_cmphex(qtest_readl(qts, 0x33800000 + 0x1000 * 7), ==, 5);
    qtest_quit(qts);
}

static void test_reset(void)
{
    QTestState *qts = start();

    g_assert_true(irq_set(qts, 283, 391, 20));
    g_assert_cmphex(qtest_readl(qts, NAVSS_INTR + MUXCNTL(20)), ==,
                    INT_ENABLE | 391);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, NAVSS_INTR + MUXCNTL(20)), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-intr/registers", test_registers);
    qtest_add_func("/ti-k3-intr/registers-wave1", test_registers_wave1);
    qtest_add_func("/ti-k3-intr/cmpevent-to-gic", test_cmpevent_to_gic);
    qtest_add_func("/ti-k3-intr/main2mcu-inputs", test_main2mcu_inputs);
    qtest_add_func("/ti-k3-intr/gic500-identity", test_gic500_identity);
    qtest_add_func("/ti-k3-intr/gic500-msg-spi", test_gic500_msg_spi);
    qtest_add_func("/ti-k3-intr/rm-ranges", test_ranges);
    qtest_add_func("/ti-k3-intr/irq-set-release", test_irq_set_release);
    qtest_add_func("/ti-k3-intr/irq-naks", test_irq_naks);
    qtest_add_func("/ti-k3-intr/irq-set-wave1", test_irq_set_wave1);
    qtest_add_func("/ti-k3-intr/inta-cfg", test_inta_cfg);
    qtest_add_func("/ti-k3-intr/inta-others", test_inta_others);
    qtest_add_func("/ti-k3-intr/inta-unmapped", test_inta_unmapped);
    qtest_add_func("/ti-k3-intr/cpsw-to-router", test_cpsw_to_router);
    qtest_add_func("/ti-k3-intr/mailbox-to-gic", test_mailbox_to_gic);
    qtest_add_func("/ti-k3-intr/inta-levi", test_inta_levi);
    qtest_add_func("/ti-k3-intr/timesync-cpts-push", test_timesync_cpts_push);
    qtest_add_func("/ti-k3-intr/unrouted-logged", test_unrouted_logged);
    qtest_add_func("/ti-k3-intr/gtc-push-cpts", test_gtc_push_cpts);
    qtest_add_func("/ti-k3-intr/gtc-push-hold", test_gtc_push_hold);
    qtest_add_func("/ti-k3-intr/gtc-push-tisci", test_gtc_push_tisci);
    qtest_add_func("/ti-k3-intr/reset", test_reset);
    return g_test_run();
}
