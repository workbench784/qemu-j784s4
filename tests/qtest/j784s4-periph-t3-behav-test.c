/*
 * QTest: J784S4 behaviours of TRM SPRUJ52E 12.1.2 (GPIO), 12.3.6 (MMCSD
 * error recovery), 12.10.1 (DCC), 12.10.4 (LBIST) and 12.10.5 (PBIST)
 * listed in TRM 12 that no other case shows as TI writes them.
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 12.1.2, 12.3.6.4.1.10,
 * 12.10.1, 12.10.4, 12.10.5; register workbook
 * J784S4_Registers_Public_20250808 (sheet 125 GPIO, 159 MMCSD1, 76
 * CTRL_MMR0 LBIST, 77 DCC, 216 PBIST); appendix
 * J784S4_Appendix_Public_20250628 (GPIO0 bank b = GPIOMUX_INTRTR0 input
 * 145 + b; GPIOMUX_INTRTR0 outputs 16-31 = NAVSS0_UDMASS_INTA_0 LEVI
 * 116-131, TRM Table 10-138).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qobject/qdict.h"

/* ---- GPIO (sheet 125: register set k holds banks 2k, 2k + 1) ---- */
#define SET(k)              (0x10 + 0x28 * (k))
#define DIR(k)              (SET(k) + 0x00)
#define IN_DATA(k)          (SET(k) + 0x10)
#define SET_RIS_TRIG(k)     (SET(k) + 0x14)
#define SET_FAL_TRIG(k)     (SET(k) + 0x1c)
#define INTSTAT(k)          (SET(k) + 0x24)
#define BINTEN              0x08

#define GPIO0               0x00600000ULL
#define GPIO0_PATH          "/machine/soc/main-gpio0"
#define GPIO0_DEV           "dev 163"           /* TISCI device id */
#define GPIOMUX_MUXCNTL(j)  (0x00a00004ULL + 4 * (j))
#define MUX_INT_ENABLE      (1u << 16)

/* every pad drives, no pad pulls: the pins are as the qtest drives them */
#define MACHINE             "-machine j784s4-evm,pad-electrical=off"

static void drive(QTestState *qts, const char *path, int pin, int level)
{
    qtest_set_irq_in(qts, path, NULL, pin, level);
}

static int count_in(const char *logpath, const char *what)
{
    g_autofree char *text = NULL;
    int n = 0;

    g_assert_true(g_file_get_contents(logpath, &text, NULL, NULL));
    for (const char *p = text; (p = strstr(p, what)); p++) {
        n++;
    }
    return n;
}

/* QEMU with the GPIO, router and INTA traces in a log file */
static QTestState *start_traced(char **logpath)
{
    int fd = g_file_open_tmp("j784s4-periph-t3-XXXXXX.log", logpath, NULL);

    g_assert(fd >= 0);
    close(fd);
    return qtest_initf(MACHINE " -D %s -trace ti_k3_gpio_irq "
                       "-trace ti_k3_gpio_pin_irq -trace ti_k3_inta_levi",
                       *logpath);
}

static void stop_traced(QTestState *qts, char *logpath)
{
    qtest_quit(qts);
    unlink(logpath);
    g_free(logpath);
}

/*
 * T3-G1 (TRM 12.1.2.1, 12.1.2.3.3): the two event modes of one pin: an
 * enabled edge of GPIO0_17 makes both its own event GPINTj (one per-pin
 * pulse) and its bank 1 interrupt (one bank pulse).
 */
static void test_gpio_pin_and_bank(void)
{
    char *log;
    QTestState *qts = start_traced(&log);

    qtest_writel(qts, GPIO0 + SET_RIS_TRIG(0), BIT(17));
    qtest_writel(qts, GPIO0 + BINTEN, BIT(1));
    drive(qts, GPIO0_PATH, 17, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + INTSTAT(0)), ==, BIT(17));
    g_assert_cmpint(count_in(log, GPIO0_DEV " pin 17 irq pulse"), ==, 1);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 1 irq pulse"), ==, 1);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 0 irq pulse"), ==, 0);
    stop_traced(qts, log);
}

/*
 * T3-G2 (TRM 12.1.2.3.3): an interrupt on both edges: with RIS_TRIG and
 * FAL_TRIG set, a high pulse on GPIO0_17 makes two per-pin events, one
 * for the rise and one for the fall; an edge not selected makes none.
 */
static void test_gpio_both_edges(void)
{
    char *log;
    QTestState *qts = start_traced(&log);

    qtest_writel(qts, GPIO0 + BINTEN, BIT(1));
    qtest_writel(qts, GPIO0 + SET_FAL_TRIG(0), BIT(17));
    drive(qts, GPIO0_PATH, 17, 1);
    g_assert_cmpint(count_in(log, GPIO0_DEV " pin 17 irq pulse"), ==, 0);
    drive(qts, GPIO0_PATH, 17, 0);
    g_assert_cmpint(count_in(log, GPIO0_DEV " pin 17 irq pulse"), ==, 1);

    qtest_writel(qts, GPIO0 + SET_RIS_TRIG(0), BIT(17));
    drive(qts, GPIO0_PATH, 17, 1);
    g_assert_cmpint(count_in(log, GPIO0_DEV " pin 17 irq pulse"), ==, 2);
    drive(qts, GPIO0_PATH, 17, 0);
    g_assert_cmpint(count_in(log, GPIO0_DEV " pin 17 irq pulse"), ==, 3);
    stop_traced(qts, log);
}

/*
 * T3-G3 (TRM 12.1.2.3.3, 12.1.2.3.1): the per-pin event is also a DMA
 * synchronization event: GPIOMUX_INTRTR0 output 16 routed to GPIO0_17
 * (input 17) brings its edge to NAVSS0_UDMASS_INTA_0 LEVI 116, the DMA's
 * event path; unrouted, or with the bank disabled, nothing arrives.
 */
static void test_gpio_dma_event(void)
{
    char *log;
    QTestState *qts = start_traced(&log);

    qtest_writel(qts, GPIO0 + SET_RIS_TRIG(0), BIT(17));
    qtest_writel(qts, GPIO0 + BINTEN, BIT(1));
    drive(qts, GPIO0_PATH, 17, 1);
    drive(qts, GPIO0_PATH, 17, 0);
    g_assert_cmpint(count_in(log, "levi 116 level 1"), ==, 0);

    qtest_writel(qts, GPIOMUX_MUXCNTL(16), MUX_INT_ENABLE | 17);
    drive(qts, GPIO0_PATH, 17, 1);
    drive(qts, GPIO0_PATH, 17, 0);
    g_assert_cmpint(count_in(log, "levi 116 level 1"), ==, 1);

    qtest_writel(qts, GPIO0 + BINTEN, 0);
    drive(qts, GPIO0_PATH, 17, 1);
    drive(qts, GPIO0_PATH, 17, 0);
    g_assert_cmpint(count_in(log, "levi 116 level 1"), ==, 1);
    stop_traced(qts, log);
}

/*
 * T3-G4 (TRM 12.1.2.1.2, 12.1.2.1): every GPIO instance TI lists works
 * alike: GPIO2, GPIO4, GPIO6 and WKUP_GPIO1 at their addresses reset
 * their pins to inputs, read an input pin in IN_DATA and latch its rising
 * edge (not its falling one) in INTSTAT, cleared by writing 1. (Their
 * outputs reach a pad only where PADCONFIG VGPIO_SEL selects the
 * instance, 5.5.16.3: not shown here.)
 */
static void test_gpio_instances(void)
{
    static const struct {
        uint64_t base;
        const char *path;
    } inst[] = {
        { 0x00610000ULL, "/machine/soc/main-gpio2" },
        { 0x00620000ULL, "/machine/soc/main-gpio4" },
        { 0x00630000ULL, "/machine/soc/main-gpio6" },
        { 0x42100000ULL, "/machine/soc/wkup-gpio1" },
    };
    QTestState *qts = qtest_init(MACHINE);

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        uint64_t b = inst[i].base;

        g_assert_cmphex(qtest_readl(qts, b + DIR(0)), ==, 0xffffffff);
        qtest_writel(qts, b + SET_RIS_TRIG(0), BIT(5));
        drive(qts, inst[i].path, 5, 1);
        g_assert_cmphex(qtest_readl(qts, b + IN_DATA(0)) & BIT(5), ==,
                        BIT(5));
        g_assert_cmphex(qtest_readl(qts, b + INTSTAT(0)), ==, BIT(5));
        qtest_writel(qts, b + INTSTAT(0), BIT(5));
        g_assert_cmphex(qtest_readl(qts, b + INTSTAT(0)), ==, 0);
        drive(qts, inst[i].path, 5, 0);
        g_assert_cmphex(qtest_readl(qts, b + IN_DATA(0)) & BIT(5), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + INTSTAT(0)), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * T3-G6 (TRM 12.1.2.3.3.3): the ISR clears the status it serviced: with
 * GPIO0_17's INTSTAT bit left set a second rising edge makes no new bank
 * pulse; once the ISR has cleared it, the next edge pulses the bank again.
 */
static void test_gpio_isr_clear(void)
{
    char *log;
    QTestState *qts = start_traced(&log);

    qtest_writel(qts, GPIO0 + SET_RIS_TRIG(0), BIT(17));
    qtest_writel(qts, GPIO0 + BINTEN, BIT(1));
    drive(qts, GPIO0_PATH, 17, 1);
    drive(qts, GPIO0_PATH, 17, 0);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 1 irq pulse"), ==, 1);
    drive(qts, GPIO0_PATH, 17, 1);
    drive(qts, GPIO0_PATH, 17, 0);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 1 irq pulse"), ==, 1);
    qtest_writel(qts, GPIO0 + INTSTAT(0), BIT(17));
    drive(qts, GPIO0_PATH, 17, 1);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 1 irq pulse"), ==, 2);
    stop_traced(qts, log);
}

/* ---- MMCSD1 host controller (sheet 159), slot without a card ---- */
#define SD1                 0x04fb0000ULL
#define IRQ_SD1             4               /* GIC SPI of MMCSD1 */
#define ARGUMENT            0x08
#define TRNMOD              0x0c
#define PRNSTS              0x24
#define HOSTCTL1            0x28
#define PWRCON              0x29
#define CLKCON              0x2c
#define SWRST               0x2f
#define NORINTSTS           0x30
#define ERRINTSTS           0x32
#define NORINTSTSEN         0x34
#define ERRINTSTSEN         0x36
#define NORINTSIGEN         0x38
#define ERRINTSIGEN         0x3a
#define NI_CMD              0x0001
#define NI_ERR              0x8000
#define EI_CMD_TIMEOUT      0x0001
#define PS_INH_CMD          (1u << 0)
#define R1                  0x1a
#define SWRST_CMD           0x02

/*
 * MMCSD1 with its card detect test level saying "inserted" (HOST_CONTROL1
 * CD_SIG_SEL, CD_TEST_LEVEL) and no card: bus power on, internal and SD
 * clocks on; a command with a response ends in Command Timeout Error.
 */
static QTestState *mmc_start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    qtest_writeb(q, SD1 + HOSTCTL1, 0xc0);
    qtest_clock_step(q, 2000 * 1000 * 1000ULL);
    qtest_writeb(q, SD1 + PWRCON, 0x0f);            /* 3.3 V, bus power */
    qtest_writew(q, SD1 + CLKCON, 0x0001);         /* internal clock */
    qtest_writew(q, SD1 + CLKCON, 0x0005);         /* SD clock */
    qtest_writew(q, SD1 + NORINTSTSEN, 0x7fff);
    qtest_writew(q, SD1 + NORINTSIGEN, 0);
    qtest_writew(q, SD1 + NORINTSTS, 0xffff);
    qtest_writew(q, SD1 + ERRINTSTS, 0xffff);
    return q;
}

/* CMD8 with an R1 response to the empty slot */
static void mmc_cmd8(QTestState *q)
{
    qtest_writel(q, SD1 + ARGUMENT, 0x1aa);
    qtest_writel(q, SD1 + TRNMOD, (8 << 8 | R1) << 16);
    qtest_clock_step(q, 1000 * 1000);
}

/*
 * T3-M1, T3-M2 (TRM 12.3.6.4.1.10.1 step 1 and its last steps): with the
 * Error Interrupt Signal disabled (ERROR_INTR_SIG_ENA 0) for the recovery,
 * a new error still sets its status and ERROR_INTR but the line stays
 * low; enabling the signal again with that error still set raises the
 * line at once, and clearing the status drops it.
 */
static void test_mmc_err_signal(void)
{
    QTestState *q = mmc_start();

    qtest_writew(q, SD1 + ERRINTSTSEN, 0x7fff);
    qtest_writew(q, SD1 + ERRINTSIGEN, 0);
    mmc_cmd8(q);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS) & EI_CMD_TIMEOUT, ==,
                    EI_CMD_TIMEOUT);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & NI_ERR, ==, NI_ERR);
    g_assert_false(qtest_get_irq(q, IRQ_SD1));

    qtest_writew(q, SD1 + ERRINTSIGEN, 0x7fff);
    g_assert_true(qtest_get_irq(q, IRQ_SD1));
    qtest_writew(q, SD1 + ERRINTSTS, EI_CMD_TIMEOUT);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & NI_ERR, ==, 0);
    g_assert_false(qtest_get_irq(q, IRQ_SD1));
    qtest_quit(q);
}

/*
 * T3-M3 (TRM 12.3.6.4.1.10.1 steps 2-4; sheet 159 SOFTWARE_RESET[1]):
 * Software Reset For CMD Line after a CMD line error (D03-00) frees the
 * CMD line (Command Inhibit (CMD) 0). The controller is Version 4.10
 * (HOST_CONTROLLER_VER SPEC_VER_NUM 4h), so the same reset clears the
 * response error statuses of Command Inhibit (CMD): Command Timeout reads
 * 0 after it, and ERROR_INTR with it as no other error is set. The
 * sequence's step 8 (save the error status) is from Version 3.00 flows:
 * a driver saves D03-00 before step 3 (HW-VERIFY in hw/sd/sdhci.c).
 */
static void test_mmc_cmd_reset_clears(void)
{
    QTestState *q = mmc_start();

    qtest_writew(q, SD1 + ERRINTSTSEN, 0x7fff);
    mmc_cmd8(q);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS) & EI_CMD_TIMEOUT, ==,
                    EI_CMD_TIMEOUT);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & NI_ERR, ==, NI_ERR);
    qtest_writeb(q, SD1 + SWRST, SWRST_CMD);
    g_assert_cmphex(qtest_readb(q, SD1 + SWRST), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD1 + PRNSTS) & PS_INH_CMD, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS) & EI_CMD_TIMEOUT, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & NI_ERR, ==, 0);
    qtest_quit(q);
}

/*
 * T3-M4 (TRM 12.3.6.4.1.10): an SD bus error sets its ERROR_INTR_STS bit
 * only where ERROR_INTR_STS_ENA enables it: with the Command Timeout
 * status enable 0 the timeout leaves ERROR_INTR_STS and ERROR_INTR at 0.
 */
static void test_mmc_err_status_enable(void)
{
    QTestState *q = mmc_start();

    qtest_writew(q, SD1 + ERRINTSTSEN, 0x7fff & ~EI_CMD_TIMEOUT);
    qtest_writew(q, SD1 + ERRINTSIGEN, 0x7fff);
    mmc_cmd8(q);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & NI_ERR, ==, 0);
    g_assert_false(qtest_get_irq(q, IRQ_SD1));
    qtest_quit(q);
}

/* ---- DCC0 (sheet 77) ---- */
#define DCC0                0x00800000ULL
#define DCC_GCTRL           0x00
#define DCC_CNTSEED0        0x08
#define DCC_VALIDSEED0      0x0c
#define DCC_CNTSEED1        0x10
#define DCC_STATUS          0x14
#define DCC_CLKSRC1         0x24
#define DCC_CLKSRC0         0x28
#define DCC_ERRFLG          (1u << 0)
#define DCC_DONEFLG         (1u << 1)
/* DONEENA A, SINGLESHOT A (single shot), ERRENA A, DCCENA A */
#define DCC_SHOT            0xaaaa
/* DONEENA A, SINGLESHOT 5 (continuous), ERRENA A, DCCENA A */
#define DCC_GO              0xa5aa
#define MS_NS               (1000 * 1000ULL)

/*
 * Counter0 on CLK_12M_RC (CLKSRC0 KEY Ah, source 2): COUNT0 12000 (1 ms)
 * then VALID0 1200 (0.1 ms); Counter1 seed 20160 = 1.05 ms of HFOSC_0
 * (19.2 MHz, the EVM's; DCC0 Clock1 source 5, Table 5-35).
 */
static void dcc_seed(QTestState *q, uint32_t clksrc1)
{
    qtest_writel(q, DCC0 + DCC_CLKSRC0, 0xa002);
    qtest_writel(q, DCC0 + DCC_CLKSRC1, clksrc1);
    qtest_writel(q, DCC0 + DCC_CNTSEED0, 12000);
    qtest_writel(q, DCC0 + DCC_VALIDSEED0, 1200);
    qtest_writel(q, DCC0 + DCC_CNTSEED1, 20160);
}

/*
 * T3-D1 (TRM 12.10.1.2): the clock source of a counter is selectable, the
 * selection taking effect with DCC_CLKSRC1 KEY 1010b: HFOSC_0 selected
 * with KEY Ah makes the single shot end without error; the same source
 * number with KEY 0 leaves Counter1 on its source 0 (MAIN_SYSCLK0 / 2,
 * not 19.2 MHz): the shot ends in an error.
 */
static void test_dcc_clksrc_key(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    dcc_seed(q, 0xa005);
    qtest_writel(q, DCC0 + DCC_GCTRL, DCC_SHOT);
    qtest_clock_step(q, 3 * MS_NS);
    g_assert_cmphex(qtest_readl(q, DCC0 + DCC_STATUS) & 3, ==, DCC_DONEFLG);
    qtest_writel(q, DCC0 + DCC_STATUS, 3);

    dcc_seed(q, 0x0005);
    qtest_writel(q, DCC0 + DCC_GCTRL, DCC_SHOT);
    qtest_clock_step(q, 3 * MS_NS);
    g_assert_cmphex(qtest_readl(q, DCC0 + DCC_STATUS) & 3, ==, DCC_ERRFLG);
    qtest_quit(q);
}

static void set_hfosc0_stopped(QTestState *qts, bool stopped)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', "
                         "'property': 'hfosc0-stopped', 'value': %i } }",
                         stopped);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * T3-D2 (TRM 12.10.1.1.2): software has to disable the DCC before it
 * changes the clocks it watches: a DCC0 running in continuous mode with
 * seeds that match its clocks passes window after window; the measured
 * clock (HFOSC_0) stopping under it ends in an error.
 */
static void test_dcc_clock_change(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    dcc_seed(q, 0xa005);
    qtest_writel(q, DCC0 + DCC_GCTRL, DCC_GO);
    qtest_clock_step(q, 5 * MS_NS);
    g_assert_cmphex(qtest_readl(q, DCC0 + DCC_STATUS) & DCC_ERRFLG, ==, 0);
    set_hfosc0_stopped(q, true);
    qtest_clock_step(q, 5 * MS_NS);
    g_assert_cmphex(qtest_readl(q, DCC0 + DCC_STATUS) & DCC_ERRFLG, ==,
                    DCC_ERRFLG);
    qtest_quit(q);
}

/* ---- LBIST in CTRL_MMR0 (sheet 76) ---- */
#define DMPAC_LBIST         0x0010c040ULL
#define MAIN_R5F2_LBIST     0x0010c1a0ULL
#define LBIST_CTRL          0x00
#define LBIST_STAT          0x18
#define LBIST_DONE          0x80000000u
#define LBIST_BIST_RESET    0x80000000u
#define LBIST_BIST_RUN      0x0f000000u
#define LBIST_RUNBIST_MODE  0x0000f000u

static void lbist_run(QTestState *q, uint64_t b)
{
    qtest_writel(q, b + LBIST_CTRL, LBIST_RUNBIST_MODE);
    qtest_writel(q, b + LBIST_CTRL, LBIST_RUNBIST_MODE | LBIST_BIST_RESET);
    qtest_writel(q, b + LBIST_CTRL, LBIST_RUNBIST_MODE | LBIST_BIST_RESET |
                 LBIST_BIST_RUN);
    qtest_clock_step(q, 100 * 1000);    /* the run (10 us) is over */
}

/*
 * T3-L1 (TRM 12.10.4.2): each LBIST has its own interface into the
 * central LBIST MMRs: TI's run sequence on DMPAC's LBIST sets only its
 * BIST_DONE; MAIN R5F2's LBIST stays idle, and the other way round.
 */
static void test_lbist_independent(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    lbist_run(q, DMPAC_LBIST);
    g_assert_cmphex(qtest_readl(q, DMPAC_LBIST + LBIST_STAT) & LBIST_DONE,
                    ==, LBIST_DONE);
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + LBIST_STAT) &
                    LBIST_DONE, ==, 0);
    qtest_writel(q, DMPAC_LBIST + LBIST_CTRL, 0);
    lbist_run(q, MAIN_R5F2_LBIST);
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + LBIST_STAT) &
                    LBIST_DONE, ==, LBIST_DONE);
    g_assert_cmphex(qtest_readl(q, DMPAC_LBIST + LBIST_STAT) & LBIST_DONE,
                    ==, 0);
    qtest_quit(q);
}

/*
 * T3-L2 (TRM 12.10.4.2.4.3 step 1): the exit takes bist_run to 0 before
 * bist_reset: bist_reset 0 alone, bist_run still Fh, leaves the run's
 * BIST_DONE; bist_run 0 ends it.
 */
static void test_lbist_exit_order(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    lbist_run(q, DMPAC_LBIST);
    qtest_writel(q, DMPAC_LBIST + LBIST_CTRL,
                 LBIST_RUNBIST_MODE | LBIST_BIST_RUN);
    g_assert_cmphex(qtest_readl(q, DMPAC_LBIST + LBIST_STAT) & LBIST_DONE,
                    ==, LBIST_DONE);
    qtest_writel(q, DMPAC_LBIST + LBIST_CTRL, LBIST_RUNBIST_MODE);
    g_assert_cmphex(qtest_readl(q, DMPAC_LBIST + LBIST_STAT) & LBIST_DONE,
                    ==, 0);
    qtest_quit(q);
}

/* ---- PBIST (sheet 216) ---- */
#define PBIST14             0x033c0000ULL
#define PBIST_OVER          0x188
#define PBIST_PACT          0x180
#define PBIST_ALGO          0x1c4

/*
 * T3-P1 (TRM 12.10.5.5.3 step 1): the soft reset starts with PACT = 1,
 * as only then its writes reach the controller: OVER = Fh written with
 * PACT 0 is dropped (OVER keeps 9h), written after PACT = 1 it lands.
 */
static void test_pbist_exit_pact_first(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writel(q, PBIST14 + PBIST_PACT, 0);
    qtest_writel(q, PBIST14 + PBIST_OVER, 0xf);
    qtest_writel(q, PBIST14 + PBIST_PACT, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PBIST_OVER), ==, 0x9);
    qtest_writel(q, PBIST14 + PBIST_OVER, 0xf);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PBIST_OVER), ==, 0xf);
    qtest_quit(q);
}

/*
 * T3-P2 (TRM 12.10.5.5.3, default state, last step): PACT = 0 turns the
 * PBIST clocks off: the registers then read 0 and take no writes; with
 * PACT = 1 again they read what they held (ALGO 3).
 */
static void test_pbist_default_pact_off(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writel(q, PBIST14 + PBIST_PACT, 1);
    qtest_writel(q, PBIST14 + PBIST_ALGO, 3);
    qtest_writel(q, PBIST14 + PBIST_PACT, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PBIST_ALGO), ==, 0);
    qtest_writel(q, PBIST14 + PBIST_ALGO, 5);
    qtest_writel(q, PBIST14 + PBIST_PACT, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PBIST_ALGO), ==, 3);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-periph-t3/gpio/pin-and-bank",
                   test_gpio_pin_and_bank);
    qtest_add_func("/j784s4-periph-t3/gpio/both-edges", test_gpio_both_edges);
    qtest_add_func("/j784s4-periph-t3/gpio/dma-event", test_gpio_dma_event);
    qtest_add_func("/j784s4-periph-t3/gpio/instances", test_gpio_instances);
    qtest_add_func("/j784s4-periph-t3/gpio/isr-clear", test_gpio_isr_clear);
    qtest_add_func("/j784s4-periph-t3/mmc/err-signal", test_mmc_err_signal);
    qtest_add_func("/j784s4-periph-t3/mmc/cmd-reset-clears",
                   test_mmc_cmd_reset_clears);
    qtest_add_func("/j784s4-periph-t3/mmc/err-status-enable",
                   test_mmc_err_status_enable);
    qtest_add_func("/j784s4-periph-t3/dcc/clksrc-key", test_dcc_clksrc_key);
    qtest_add_func("/j784s4-periph-t3/dcc/clock-change",
                   test_dcc_clock_change);
    qtest_add_func("/j784s4-periph-t3/lbist/independent",
                   test_lbist_independent);
    qtest_add_func("/j784s4-periph-t3/lbist/exit-order",
                   test_lbist_exit_order);
    qtest_add_func("/j784s4-periph-t3/pbist/exit-pact-first",
                   test_pbist_exit_pact_first);
    qtest_add_func("/j784s4-periph-t3/pbist/default-pact-off",
                   test_pbist_default_pact_off);
    return g_test_run();
}
