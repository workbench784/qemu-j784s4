/*
 * J784S4 MMCSD: an SD bus power cycle resets the SD card
 * (TRM 12).
 *
 * Written from TI's documents: TRM SPRUJ52E 12.3.6.4.1.10 (error recovery:
 * a non-recoverable error is recovered by switching the SD bus power off
 * and on, after which the card has had its power-on reset and host and
 * card are initialised again), 12.3.6.4.1.6 (SD card initialisation:
 * CMD0, CMD8, ACMD41, CMD2, CMD3, the RCA the card publishes); register
 * workbook J784S4_Registers_Public_20250808 sheet 159_MMCSD1 (POWER_CONTROL
 * SD_BUS_POWER bit 0, SD_BUS_VOLTAGE bits 3:1). The card's states are the
 * SD Physical Layer spec's (idle 0, transfer 4).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define SD1             0x04fb0000ULL   /* MMCSD1 host controller */
#define SS1             0x04fb8000ULL   /* MMCSD1 SS window */
#define PHY_CTRL1       0x100

#define ARGUMENT        0x08
#define TRNMOD          0x0c
#define RSP0            0x10
#define PWRCON          0x29
#define CLKCON          0x2c
#define SWRST           0x2f
#define NORINTSTS       0x30
#define ERRINTSTS       0x32
#define NORINTSTSEN     0x34
#define ERRINTSTSEN     0x36

#define CC_INT_CLK_ENA  0x0001
#define CC_INT_CLK_STB  0x0002
#define CC_SD_CLK_ENA   0x0004

#define NI_CMD          0x0001
#define NI_ERR          0x8000
#define EI_CMD_TIMEOUT  0x0001

/* COMMAND flags: response type, CRC and index checks */
#define R1              0x1a
#define R1B             0x1b
#define R2              0x09
#define R3              0x02

#define PWR_33V_ON      0x0f            /* 3.3 V, SD Bus Power */
#define PWR_33V_OFF     0x0e            /* 3.3 V selected, power off */

#define US              1000ULL
#define MS              (1000 * US)

static char *img;

static QTestState *start_sd(void)
{
    int fd = g_file_open_tmp("j784s4-mmcsd-pwr-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 64 * 1024 * 1024) == 0);
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=1,"
                           "format=raw,file=%s", img);
    return qtest_init(args);
}

static void stop(QTestState *q)
{
    qtest_quit(q);
    unlink(img);
    g_free(img);
    img = NULL;
}

static bool wait_reg(QTestState *q, uint64_t a, int size, uint32_t mask,
                     uint32_t want, uint64_t max_ns)
{
    uint64_t t = 0;

    for (;;) {
        uint32_t v = size == 2 ? qtest_readw(q, a) : qtest_readb(q, a);

        if ((v & mask) == want) {
            return true;
        }
        if (t >= max_ns) {
            return false;
        }
        qtest_clock_step(q, 100 * US);
        t += 100 * US;
    }
}

static void clr(QTestState *q)
{
    qtest_writew(q, SD1 + NORINTSTS, 0xffff);
    qtest_writew(q, SD1 + ERRINTSTS, 0xffff);
}

/* ARGUMENT, then TRANSFER_MODE and COMMAND in one 32-bit write */
static uint16_t cmd(QTestState *q, unsigned idx, uint32_t arg, unsigned fl)
{
    clr(q);
    qtest_writel(q, SD1 + ARGUMENT, arg);
    qtest_writel(q, SD1 + TRNMOD, (idx << 8 | fl) << 16);
    return qtest_readw(q, SD1 + NORINTSTS);
}

/* a command the card answers: Command Complete, no error */
static uint32_t answered(QTestState *q, unsigned idx, uint32_t arg,
                         unsigned fl)
{
    g_assert_cmphex(cmd(q, idx, arg, fl) & (NI_CMD | NI_ERR), ==, NI_CMD);
    return qtest_readl(q, SD1 + RSP0);
}

/* a command the card does not answer: Command Timeout, CMD line reset */
static void not_answered(QTestState *q, unsigned idx, uint32_t arg,
                         unsigned fl)
{
    cmd(q, idx, arg, fl);
    g_assert_true(wait_reg(q, SD1 + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_writeb(q, SD1 + SWRST, 0x02);
    g_assert_true(wait_reg(q, SD1 + SWRST, 1, 0x02, 0, 10 * MS));
    clr(q);
}

/* pads to MMCSD1, bus power at 3.3 V, internal and SD clock (base / 256) */
static void host_up(QTestState *q)
{
    qtest_writel(q, SS1 + PHY_CTRL1, 0);
    qtest_writeb(q, SD1 + PWRCON, PWR_33V_ON);
    g_assert_cmphex(qtest_readb(q, SD1 + PWRCON), ==, PWR_33V_ON);
    qtest_writew(q, SD1 + CLKCON, 0x8000 | CC_INT_CLK_ENA);
    g_assert_true(wait_reg(q, SD1 + CLKCON, 2, CC_INT_CLK_STB,
                           CC_INT_CLK_STB, 150 * MS));
    qtest_writew(q, SD1 + CLKCON, 0x8000 | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    qtest_writew(q, SD1 + NORINTSTSEN, 0x7fff);
    qtest_writew(q, SD1 + ERRINTSTSEN, 0x7fff);
}

/* ACMD41 with HCS until the card leaves busy, then CMD2 and CMD3 */
static uint32_t identify(QTestState *q)
{
    uint32_t rca;
    int i;

    for (i = 0; i < 100; i++) {
        answered(q, 55, 0, R1);
        if (answered(q, 41, 0x40300000, R3) & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, 10 * MS);
    }
    g_assert_cmpint(i, <, 100);
    answered(q, 2, 0, R2);
    rca = answered(q, 3, 0, R1) & 0xffff0000u;
    g_assert_cmphex(rca, !=, 0);
    return rca;
}

/* the card in transfer state; returns its RCA (bits 31:16) */
static uint32_t sd_up(QTestState *q)
{
    uint32_t rca;

    host_up(q);
    cmd(q, 0, 0, 0);
    g_assert_cmphex(answered(q, 8, 0x1aa, R1) & 0xfff, ==, 0x1aa);
    rca = identify(q);
    answered(q, 7, rca, R1B);
    return rca;
}

static unsigned card_state(QTestState *q, uint32_t rca)
{
    return (answered(q, 13, rca, R1) >> 9) & 0xf;
}

/*
 * T3-M5 (12.3.6.4.1.10): SD Bus Power 0 then 1 is the card's power-on
 * reset. Before it the card is in transfer state and takes no CMD8 (CMD8
 * is for the idle state only); after it CMD13 to the old RCA is not
 * answered (no RCA, idle state), CMD8 is answered without a CMD0, and the
 * card goes through ACMD41/CMD2/CMD3 again to publish an RCA and reach
 * transfer state.
 */
static void test_power_cycle(void)
{
    QTestState *q = start_sd();
    uint32_t rca = sd_up(q);

    g_assert_cmpuint(card_state(q, rca), ==, 4);
    not_answered(q, 8, 0x1aa, R1);

    qtest_writeb(q, SD1 + PWRCON, PWR_33V_OFF);
    g_assert_cmphex(qtest_readb(q, SD1 + PWRCON), ==, PWR_33V_OFF);
    qtest_clock_step(q, MS);
    qtest_writeb(q, SD1 + PWRCON, PWR_33V_ON);
    g_assert_cmphex(qtest_readb(q, SD1 + PWRCON), ==, PWR_33V_ON);

    not_answered(q, 13, rca, R1);
    g_assert_cmphex(answered(q, 8, 0x1aa, R1) & 0xfff, ==, 0x1aa);
    rca = identify(q);
    answered(q, 7, rca, R1B);
    g_assert_cmpuint(card_state(q, rca), ==, 4);
    stop(q);
}

/*
 * A Power Control write that keeps SD Bus Power at 1 is no power cycle:
 * the card stays in transfer state at its RCA.
 */
static void test_power_kept(void)
{
    QTestState *q = start_sd();
    uint32_t rca = sd_up(q);

    qtest_writeb(q, SD1 + PWRCON, PWR_33V_ON);
    g_assert_cmpuint(card_state(q, rca), ==, 4);
    not_answered(q, 8, 0x1aa, R1);
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mmcsd-powercycle/sd/power-cycle",
                   test_power_cycle);
    qtest_add_func("/j784s4-mmcsd-powercycle/sd/power-kept",
                   test_power_kept);
    return g_test_run();
}
