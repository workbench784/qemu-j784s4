/*
 * QTest for the J784S4 DSS_EDP0 MHDP8546 DisplayPort TX (cdns-mhdp8546):
 * the APB register reset values of TI's workbook sheet 102 (DSS_EDP0)
 * (region DSS_EDP_V2A_CORE_VP_REGS_APB), the uCPU release and KEEP_ALIVE,
 * and the firmware mailbox messages TI Linux cdns-mhdp8546-core.c sends at
 * probe, suspend and resume.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MHDP            0x0a000000ULL
#define APB_CTRL        0x000
#define MAILBOX_FULL    0x008
#define MAILBOX_EMPTY   0x00c
#define MB_WR           0x010
#define MB_RD           0x014
#define KEEP_ALIVE      0x018
#define VER_L           0x01c
#define VER_H           0x020
#define LIB_L           0x024
#define LIB_H           0x028
#define MB_INT_MASK     0x034
#define MB_INT_STATUS   0x038
#define SW_CLK_L        0x03c
#define SW_CLK_H        0x040
#define SW_EVENT0       0x044
#define XT_OCD_CTRL     0x060
#define APB_INT_MASK    0x06c
#define APB_INT_STATUS  0x070
#define CDNS_DID        0x0a0
#define CDNS_RID0       0x0a4
#define CDNS_RID1       0x0a8
#define CDNS_CFGS0      0x0ac
#define CDNS_CFGS1      0x0b0
#define BND_HSYNC2VSYNC(s) (0xb00 + 0x20 * (s))
#define PHY_SCRAMBLER   0x2008
#define HPD_EVENT_DET   0x2120
#define FRAMER_GLOBAL   0x2200
#define DPTX_LANE_EN    0x2300
#define AUX_HOST_CTRL   0x2800
#define MSA_MISC(s)     (0x3010 + 0x80 * (s))
#define DP_VB_ID(s)     (0x3068 + 0x80 * (s))
#define IRAM            0x10000
#define DRAM            0x20000

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, MHDP + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, MHDP + off, v);
}

static void mb_send(QTestState *q, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        g_assert_cmpuint(rd(q, MAILBOX_FULL), ==, 0);
        wr(q, MB_WR, b[i]);
    }
}

static void mb_expect(QTestState *q, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        g_assert_cmpuint(rd(q, MAILBOX_EMPTY), ==, 0);
        g_assert_cmpuint(rd(q, MB_RD), ==, b[i]);
    }
    g_assert_cmpuint(rd(q, MAILBOX_EMPTY), ==, 1);
}

/* cdns_mhdp_fw_activate(): release reset and stall, copy, release stall */
static void fw_load(QTestState *q)
{
    wr(q, APB_CTRL, 0x8);
    for (uint32_t a = 0; a < 0x100; a += 8) {
        qtest_writeq(q, MHDP + IRAM + a, 0x0123456789abcdefULL ^ a);
    }
    qtest_writeb(q, MHDP + IRAM + 0x100, 0x5a);
    wr(q, APB_CTRL, 0);
}

static void set_active(QTestState *q, bool on)
{
    const uint8_t msg[] = { 0x01, 0x0a, 0x00, 0x01, on ? 1 : 0 };

    mb_send(q, msg, sizeof(msg));
    mb_expect(q, msg, sizeof(msg));
}

static void test_reset_values(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    g_assert_cmphex(rd(q, APB_CTRL), ==, 0xf);
    g_assert_cmphex(rd(q, MAILBOX_FULL), ==, 0);
    g_assert_cmphex(rd(q, MAILBOX_EMPTY), ==, 1);
    g_assert_cmphex(rd(q, KEEP_ALIVE), ==, 0);
    g_assert_cmphex(rd(q, VER_L), ==, 0);
    g_assert_cmphex(rd(q, SW_CLK_L), ==, 0);
    g_assert_cmphex(rd(q, SW_CLK_H), ==, 0x64);
    g_assert_cmphex(rd(q, XT_OCD_CTRL), ==, 0x3);
    g_assert_cmphex(rd(q, APB_INT_MASK), ==, 0xf);
    g_assert_cmphex(rd(q, APB_INT_STATUS), ==, 0);
    g_assert_cmphex(rd(q, CDNS_DID), ==, 0x8546);
    g_assert_cmphex(rd(q, CDNS_RID0), ==, 0x2000);
    g_assert_cmphex(rd(q, CDNS_RID1), ==, 0x10001100);
    g_assert_cmphex(rd(q, CDNS_CFGS0), ==, 0x1450002);
    g_assert_cmphex(rd(q, CDNS_CFGS1), ==, 0x8100801);
    g_assert_cmphex(rd(q, PHY_SCRAMBLER), ==, 0xffff);
    g_assert_cmphex(rd(q, HPD_EVENT_DET), ==, 0x4);
    g_assert_cmphex(rd(q, FRAMER_GLOBAL), ==, 0x63);
    g_assert_cmphex(rd(q, AUX_HOST_CTRL), ==, 0x4);
    for (int s = 0; s < 4; s++) {
        g_assert_cmphex(rd(q, BND_HSYNC2VSYNC(s)), ==, 0x2000);
        g_assert_cmphex(rd(q, MSA_MISC(s)), ==, 0x20000);
        g_assert_cmphex(rd(q, DP_VB_ID(s)), ==, 0x9);
    }

    /* R/W fields store, R fields and reserved bits do not */
    wr(q, SW_CLK_L, 0xffffff12);
    g_assert_cmphex(rd(q, SW_CLK_L), ==, 0x12);
    wr(q, SW_CLK_H, 0x1f4);         /* the driver's rate / 1000000 */
    g_assert_cmphex(rd(q, SW_CLK_H), ==, 0xf4);
    wr(q, CDNS_DID, 0);
    g_assert_cmphex(rd(q, CDNS_DID), ==, 0x8546);
    wr(q, APB_INT_MASK, 0xffffffff);
    g_assert_cmphex(rd(q, APB_INT_MASK), ==, 0xf);
    wr(q, FRAMER_GLOBAL, 0xffffffff);
    g_assert_cmphex(rd(q, FRAMER_GLOBAL), ==, 0xef);
    wr(q, HPD_EVENT_DET, 0);
    g_assert_cmphex(rd(q, HPD_EVENT_DET), ==, 0x4);

    /* without firmware, a release does not bring the uCPU to life */
    wr(q, APB_CTRL, 0);
    qtest_clock_step(q, 10 * 1000 * 1000);
    g_assert_cmphex(rd(q, KEEP_ALIVE), ==, 0);
    qtest_quit(q);
}

static void test_fw_boot(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    const uint8_t hpd[] = { 0x11, 0x01, 0x00, 0x00 };

    wr(q, APB_CTRL, 0x8);
    qtest_writeq(q, MHDP + IRAM, 0x1122334455667788ULL);
    qtest_writel(q, MHDP + DRAM + 0x10, 0xcafef00d);
    g_assert_cmphex(qtest_readq(q, MHDP + IRAM), ==, 0x1122334455667788ULL);
    g_assert_cmphex(qtest_readl(q, MHDP + DRAM + 0x10), ==, 0xcafef00d);

    /* held: KEEP_ALIVE stays 0 and the mailbox is not served */
    qtest_clock_step(q, 5 * 1000 * 1000);
    g_assert_cmphex(rd(q, KEEP_ALIVE), ==, 0);
    mb_send(q, hpd, sizeof(hpd));
    g_assert_cmphex(rd(q, MAILBOX_EMPTY), ==, 1);

    /* release: the firmware's loop runs within the driver's 2 ms */
    wr(q, APB_CTRL, 0);
    g_assert_cmphex(rd(q, KEEP_ALIVE), ==, 0);
    qtest_clock_step(q, 500 * 1000);
    g_assert_cmphex(rd(q, KEEP_ALIVE) & 0xff, !=, 0);
    {
        uint32_t ka = rd(q, KEEP_ALIVE);

        qtest_clock_step(q, 20 * 1000 * 1000);
        g_assert_cmphex(rd(q, KEEP_ALIVE), >, ka);
    }
    /* the queued HPD_STATE was answered: unplugged */
    {
        const uint8_t rsp[] = { 0x11, 0x01, 0x00, 0x01, 0x00 };

        mb_expect(q, rsp, sizeof(rsp));
    }
    /* the version the driver accepts as v1.2.17 */
    g_assert_cmphex(rd(q, VER_L) | rd(q, VER_H) | rd(q, LIB_L) |
                    rd(q, LIB_H), ==, 0);
    /* stall freezes KEEP_ALIVE */
    wr(q, APB_CTRL, 0x8);
    {
        uint32_t ka = rd(q, KEEP_ALIVE);

        qtest_clock_step(q, 20 * 1000 * 1000);
        g_assert_cmphex(rd(q, KEEP_ALIVE), ==, ka);
        /* released without a new IRAM copy it counts on */
        wr(q, APB_CTRL, 0);
        qtest_clock_step(q, 3 * 1000 * 1000);
        g_assert_cmphex(rd(q, KEEP_ALIVE), >, ka);
    }
    qtest_quit(q);
}

static void test_mailbox(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    /* cdns_mhdp_probe(): clock, interrupts masked, then the firmware */
    wr(q, SW_CLK_L, 0);
    wr(q, SW_CLK_H, 0x1f4);
    wr(q, APB_INT_MASK, ~0u);
    fw_load(q);
    qtest_clock_step(q, 1000 * 1000);
    g_assert_cmphex(rd(q, KEEP_ALIVE) & 0xff, !=, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(q, SW_EVENT0 + 4 * i), ==, 0);
    }

    /* the not-empty interrupt: unmask it at APB level and see it */
    wr(q, APB_INT_MASK, 0xe);
    set_active(q, true);
    g_assert_cmphex(rd(q, MB_INT_STATUS) & 1, ==, 1);
    g_assert_cmphex(rd(q, MB_INT_STATUS), ==, 0);    /* cleared on read */
    g_assert_cmphex(rd(q, APB_INT_STATUS), ==, 0);
    wr(q, MB_INT_MASK, 0x3);
    {
        const uint8_t ev[] = { 0x0a, 0x01, 0x00, 0x00 };
        const uint8_t rsp[] = { 0x0a, 0x01, 0x00, 0x01, 0x00 };

        mb_send(q, ev, sizeof(ev));                 /* DPTX_READ_EVENT */
        g_assert_cmphex(rd(q, APB_INT_STATUS), ==, 0);
        mb_expect(q, rsp, sizeof(rsp));
    }
    wr(q, APB_INT_MASK, ~0u);

    /* GENERAL_REGISTER_READ of DP_FRAMER_GLOBAL_CONFIG */
    {
        const uint8_t msg[] = { 0x07, 0x0a, 0x00, 0x04, 0, 0, 0x22, 0x00 };
        const uint8_t rsp[] = { 0x07, 0x0a, 0x00, 0x08, 0, 0, 0x22, 0x00,
                                0, 0, 0, 0x63 };

        mb_send(q, msg, sizeof(msg));
        mb_expect(q, rsp, sizeof(rsp));
    }
    /* DPTX_WRITE_REGISTER: DPTX_LANE_EN = 0xf, no reply */
    {
        const uint8_t msg[] = { 0x06, 0x01, 0x00, 0x06, 0x23, 0x00,
                                0, 0, 0, 0xff };

        mb_send(q, msg, sizeof(msg));
        g_assert_cmphex(rd(q, MAILBOX_EMPTY), ==, 1);
        g_assert_cmphex(rd(q, DPTX_LANE_EN), ==, 0xf);
    }
    /* DPTX_WRITE_FIELD as cdns_mhdp_sst_enable() sets VB_ID interlace */
    {
        const uint8_t msg[] = { 0x08, 0x01, 0x00, 0x08, 0x30, 0x68, 2, 1,
                                0, 0, 0, 0x04 };

        mb_send(q, msg, sizeof(msg));
        g_assert_cmphex(rd(q, DP_VB_ID(0)), ==, 0xd);
    }
    /* DPCD read with no sink: a failed AUX (size 0), the driver -EINVAL */
    {
        const uint8_t msg[] = { 0x03, 0x01, 0x00, 0x05, 0x00, 0x01,
                                0x00, 0x00, 0x00 };
        const uint8_t rsp[] = { 0x03, 0x01, 0x00, 0x00 };

        mb_send(q, msg, sizeof(msg));
        mb_expect(q, rsp, sizeof(rsp));
    }
    /* an unknown opcode gets no reply and does not upset the next one */
    {
        const uint8_t msg[] = { 0x7e, 0x01, 0x00, 0x02, 0xaa, 0xbb };
        const uint8_t hpd[] = { 0x11, 0x01, 0x00, 0x00 };
        const uint8_t rsp[] = { 0x11, 0x01, 0x00, 0x01, 0x00 };

        mb_send(q, msg, sizeof(msg));
        g_assert_cmphex(rd(q, MAILBOX_EMPTY), ==, 1);
        mb_send(q, hpd, sizeof(hpd));
        mb_expect(q, rsp, sizeof(rsp));
    }
    qtest_quit(q);
}

/* cdns_mhdp_suspend() then cdns_mhdp_resume() */
static void test_suspend_resume(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint32_t ka;

    wr(q, APB_INT_MASK, ~0u);
    fw_load(q);
    qtest_clock_step(q, 1000 * 1000);
    set_active(q, true);

    set_active(q, false);                           /* FW_STANDBY */
    qtest_clock_step(q, 100 * 1000 * 1000);
    ka = rd(q, KEEP_ALIVE);
    g_assert_cmphex(ka, !=, 0);

    /* resume: clock, interrupts masked, the firmware loaded again */
    wr(q, SW_CLK_L, 0);
    wr(q, SW_CLK_H, 0x1f4);
    wr(q, APB_INT_MASK, ~0u);
    fw_load(q);
    g_assert_cmphex(rd(q, KEEP_ALIVE), ==, 0);      /* restarted */
    qtest_clock_step(q, 500 * 1000);
    g_assert_cmphex(rd(q, KEEP_ALIVE) & 0xff, !=, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(q, SW_EVENT0 + 4 * i), ==, 0);
    }
    set_active(q, true);
    {
        const uint8_t hpd[] = { 0x11, 0x01, 0x00, 0x00 };
        const uint8_t rsp[] = { 0x11, 0x01, 0x00, 0x01, 0x00 };

        mb_send(q, hpd, sizeof(hpd));
        mb_expect(q, rsp, sizeof(rsp));
    }
    qtest_quit(q);
}

static void test_device_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, SW_CLK_H, 0x1f4);
    fw_load(q);
    qtest_clock_step(q, 1000 * 1000);
    g_assert_cmphex(rd(q, KEEP_ALIVE), !=, 0);
    {
        const uint8_t hpd[] = { 0x11, 0x01, 0x00, 0x00 };

        mb_send(q, hpd, sizeof(hpd));
        g_assert_cmphex(rd(q, MAILBOX_EMPTY), ==, 0);
    }
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, APB_CTRL), ==, 0xf);
    g_assert_cmphex(rd(q, SW_CLK_H), ==, 0x64);
    g_assert_cmphex(rd(q, KEEP_ALIVE), ==, 0);
    g_assert_cmphex(rd(q, MAILBOX_EMPTY), ==, 1);
    g_assert_cmphex(qtest_readl(q, MHDP + IRAM), ==, 0);
    /* IRAM is empty again: a release alone starts nothing */
    wr(q, APB_CTRL, 0);
    qtest_clock_step(q, 10 * 1000 * 1000);
    g_assert_cmphex(rd(q, KEEP_ALIVE), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mhdp/reset-values", test_reset_values);
    qtest_add_func("/j784s4-mhdp/fw-boot", test_fw_boot);
    qtest_add_func("/j784s4-mhdp/mailbox", test_mailbox);
    qtest_add_func("/j784s4-mhdp/suspend-resume", test_suspend_resume);
    qtest_add_func("/j784s4-mhdp/device-reset", test_device_reset);
    return g_test_run();
}
