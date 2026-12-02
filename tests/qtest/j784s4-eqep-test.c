/*
 * QTests of the J784S4 EQEP0-2 model (ti-k3-eqep): the position counter,
 * decoder, index/strobe latches, compare, unit timer, watchdog, capture
 * unit and the interrupt flags. EPWM0-5 and ECAP0-2 (ti-k3-epwm,
 * ti-k3-ecap) are tested by j784s4-epwm-ecap-test.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TRM SPRUJ52E 12.4.3 (EQEP); the register workbook sheet
 * 114_EQEP0; the appendix interrupt outputs (GIC500SS_SPI_IN_n, the GIC's
 * qdev input n - 32). The module counts at its 125 MHz VBUS clock: one
 * tick is 8 ns of virtual time, which qtest steps exactly.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define EQEP(n)         (0x03200000ULL + 0x10000ULL * (n))

/* GIC qdev input (SPI_IN_n - 32) */
#define SPI_EQEP(n)     (322 - 32 + (n))

#define TICK_NS         8

/* EQEP registers (32-bit words of 16-bit pairs) */
#define QPOSCNT         0x00
#define QPOSINIT        0x04
#define QPOSMAX         0x08
#define QPOSCMP         0x0c
#define QPOSILAT        0x10
#define QPOSSLAT        0x14
#define QPOSLAT         0x18
#define QUTMR           0x1c
#define QUPRD           0x20
#define QWD             0x24
#define QDEC_QEP        0x28
#define QCAP_QPOS       0x2c
#define QINT_EN_FLG     0x30
#define QINT_CLR_FRC    0x34
#define QEP_STS_CT      0x38
#define QC_PRD_TLAT     0x3c
#define QCPRDLAT        0x40
#define EQEP_PID        0x5c

/* QEPCTL (bits of the 0x28 word's high half) */
#define QEP(b)          ((uint32_t)(b) << 16)
#define QEP_WDE         QEP(1u << 0)
#define QEP_UTE         QEP(1u << 1)
#define QEP_QCLM        QEP(1u << 2)
#define QEP_QPEN        QEP(1u << 3)
#define QEP_SWI         QEP(1u << 7)
#define QEP_PCRM(v)     QEP((uint32_t)(v) << 12)
/* QDECCTL (low half) */
#define QDEC_XCR        (1u << 11)
#define QDEC_QSRC(v)    ((uint32_t)(v) << 14)
/* QFLG bits */
#define QF_INT          (1u << 0)
#define QF_PCE          (1u << 1)
#define QF_QDC          (1u << 3)
#define QF_WTO          (1u << 4)
#define QF_PCU          (1u << 5)
#define QF_PCO          (1u << 6)
#define QF_PCR          (1u << 7)
#define QF_PCM          (1u << 8)
#define QF_SEL          (1u << 9)
#define QF_UTO          (1u << 11)
/* QEPSTS */
#define QS_PCEF         (1u << 0)
#define QS_FIMF         (1u << 1)
#define QS_QDF          (1u << 5)
#define QS_FIDF         (1u << 6)

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static void step_ticks(QTestState *q, uint64_t ticks)
{
    qtest_clock_step(q, ticks * TICK_NS);
}

/* ------------------------------------------------------------------ */
/* EQEP                                                                */
/* ------------------------------------------------------------------ */

static void qin(QTestState *q, int n, int line, int level)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/eqep%d", n);

    qtest_set_irq_in(q, path, "in", line, level);
}

static void pulse_a(QTestState *q, int n)
{
    qin(q, n, 0, 1);
    qin(q, n, 0, 0);
}

static uint32_t qe_flags(QTestState *q, int n)
{
    return qtest_readl(q, EQEP(n) + QINT_EN_FLG) >> 16;
}

static uint32_t qe_sts(QTestState *q, int n)
{
    return qtest_readl(q, EQEP(n) + QEP_STS_CT) & 0xffff;
}

static void test_eqep_reset(void)
{
    QTestState *q = start();

    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(qtest_readl(q, EQEP(n) + EQEP_PID), ==, 0x44D31903);
        for (unsigned r = 0; r <= QCPRDLAT; r += 4) {
            g_assert_cmphex(qtest_readl(q, EQEP(n) + r), ==, 0);
        }
    }
    /* QPEN = 0: inputs do not count */
    pulse_a(q, 0);
    g_assert_cmphex(qtest_readl(q, EQEP(0) + QPOSCNT), ==, 0);
    qtest_quit(q);
}

/* 12.4.3.3.2.1: quadrature 4x count, QDF, direction change flag. */
static void test_eqep_quadrature(void)
{
    QTestState *q = start();

    qtest_writel(q, EQEP(0) + QPOSMAX, 0xffffffff);
    qtest_writel(q, EQEP(0) + QDEC_QEP, QEP_QPEN | QDEC_QSRC(0));
    /* A leads B: 00 -> 10 -> 11 -> 01 -> 00, twice */
    for (int i = 0; i < 2; i++) {
        qin(q, 0, 0, 1);
        qin(q, 0, 1, 1);
        qin(q, 0, 0, 0);
        qin(q, 0, 1, 0);
    }
    g_assert_cmpuint(qtest_readl(q, EQEP(0) + QPOSCNT), ==, 8);
    g_assert_cmphex(qe_sts(q, 0) & QS_QDF, ==, QS_QDF);
    g_assert_cmphex(qe_flags(q, 0), ==, QF_QDC);
    qtest_writel(q, EQEP(0) + QINT_CLR_FRC, 0xfff);
    /* B leads A: reverse */
    qin(q, 0, 1, 1);
    qin(q, 0, 0, 1);
    qin(q, 0, 1, 0);
    g_assert_cmpuint(qtest_readl(q, EQEP(0) + QPOSCNT), ==, 5);
    g_assert_cmphex(qe_sts(q, 0) & QS_QDF, ==, 0);
    g_assert_cmphex(qe_flags(q, 0), ==, QF_QDC);
    qtest_quit(q);
}

/* Up-count (1x), wrap at QPOSMAX, direction-count underflow. */
static void test_eqep_wrap(void)
{
    QTestState *q = start();

    qtest_writel(q, EQEP(1) + QPOSMAX, 3);
    qtest_writel(q, EQEP(1) + QINT_EN_FLG, QF_PCO);
    qtest_writel(q, EQEP(1) + QDEC_QEP, QEP_QPEN | QDEC_QSRC(2) | QDEC_XCR);
    for (int i = 0; i < 3; i++) {
        pulse_a(q, 1);
    }
    g_assert_cmpuint(qtest_readl(q, EQEP(1) + QPOSCNT), ==, 3);
    g_assert_cmpuint(qtest_get_irq_raises(q, SPI_EQEP(1)), ==, 0);
    pulse_a(q, 1);
    g_assert_cmpuint(qtest_readl(q, EQEP(1) + QPOSCNT), ==, 0);
    /* QDC: the first count turned the direction (QDF resets to 0) */
    g_assert_cmphex(qe_flags(q, 1), ==, QF_PCO | QF_QDC | QF_INT);
    g_assert_cmpuint(qtest_get_irq_raises(q, SPI_EQEP(1)), ==, 1);
    qtest_writel(q, EQEP(1) + QINT_CLR_FRC, 0xfff);

    /* direction-count, B low: down; 2x (both edges of A) */
    qtest_writel(q, EQEP(1) + QDEC_QEP, QEP_QPEN | QDEC_QSRC(1));
    pulse_a(q, 1);
    g_assert_cmpuint(qtest_readl(q, EQEP(1) + QPOSCNT), ==, 2);
    g_assert_cmphex(qe_flags(q, 1) & QF_PCU, ==, QF_PCU);
    qtest_quit(q);
}

/* PCRM = 0 index reset and latch, first index marker, strobe, SWI. */
static void test_eqep_index_strobe(void)
{
    QTestState *q = start();

    qtest_writel(q, EQEP(0) + QPOSMAX, 1000);
    qtest_writel(q, EQEP(0) + QPOSINIT, 0x1234);
    qtest_writel(q, EQEP(0) + QDEC_QEP, QEP_QPEN | QEP_PCRM(0) |
                 QDEC_QSRC(2) | QDEC_XCR);
    for (int i = 0; i < 5; i++) {
        pulse_a(q, 0);
    }
    qin(q, 0, 2, 1);                    /* index */
    g_assert_cmpuint(qtest_readl(q, EQEP(0) + QPOSILAT), ==, 5);
    g_assert_cmpuint(qtest_readl(q, EQEP(0) + QPOSCNT), ==, 0);
    g_assert_cmphex(qe_sts(q, 0) & (QS_FIMF | QS_FIDF | QS_PCEF), ==,
                    QS_FIMF | QS_FIDF | QS_PCEF);
    g_assert_cmphex(qe_flags(q, 0), ==, QF_PCE | QF_QDC);
    qtest_writew(q, EQEP(0) + QEP_STS_CT, QS_FIMF);     /* W1TC */
    g_assert_cmphex(qe_sts(q, 0) & QS_FIMF, ==, 0);
    qin(q, 0, 2, 0);
    pulse_a(q, 0);
    pulse_a(q, 0);
    qin(q, 0, 3, 1);                    /* strobe: latch (SEL = 0) */
    g_assert_cmpuint(qtest_readl(q, EQEP(0) + QPOSSLAT), ==, 2);
    g_assert_cmphex(qe_flags(q, 0) & QF_SEL, ==, QF_SEL);
    /* SWI initialises from QPOSINIT */
    qtest_writel(q, EQEP(0) + QDEC_QEP, QEP_QPEN | QEP_SWI | QDEC_QSRC(2) |
                 QDEC_XCR);
    g_assert_cmphex(qtest_readl(q, EQEP(0) + QPOSCNT), ==, 0x1234);
    /* QPEN = 0: latches and status to reset */
    qtest_writel(q, EQEP(0) + QDEC_QEP, QDEC_QSRC(2));
    g_assert_cmphex(qtest_readl(q, EQEP(0) + QPOSILAT), ==, 0);
    g_assert_cmphex(qtest_readl(q, EQEP(0) + QPOSSLAT), ==, 0);
    g_assert_cmphex(qe_sts(q, 0), ==, 0);
    g_assert_cmphex(qtest_readl(q, EQEP(0) + QPOSCNT), ==, 0x1234);
    qtest_quit(q);
}

/* 12.4.3.3.3.4: position compare, its shadow and PCR. */
static void test_eqep_compare(void)
{
    QTestState *q = start();

    qtest_writel(q, EQEP(2) + QPOSMAX, 4);
    qtest_writel(q, EQEP(2) + QPOSCMP, 2);
    qtest_writel(q, EQEP(2) + QCAP_QPOS, (1u << 12) << 16);    /* PCE */
    qtest_writel(q, EQEP(2) + QINT_EN_FLG, QF_PCM);
    qtest_writel(q, EQEP(2) + QDEC_QEP, QEP_QPEN | QDEC_QSRC(2) | QDEC_XCR);
    pulse_a(q, 2);
    g_assert_cmphex(qe_flags(q, 2), ==, QF_QDC);
    qtest_writel(q, EQEP(2) + QINT_CLR_FRC, 0xfff);
    pulse_a(q, 2);
    g_assert_cmphex(qe_flags(q, 2), ==, QF_PCM | QF_INT);
    g_assert_cmpuint(qtest_get_irq_raises(q, SPI_EQEP(2)), ==, 1);
    qtest_writel(q, EQEP(2) + QINT_CLR_FRC, 0xfff);
    /* shadow (PCSHDW), load at zero (PCLOAD = 0) */
    qtest_writel(q, EQEP(2) + QCAP_QPOS, ((1u << 12) | (1u << 15)) << 16);
    qtest_writel(q, EQEP(2) + QPOSCMP, 4);
    g_assert_cmpuint(qtest_readl(q, EQEP(2) + QPOSCMP), ==, 4);
    pulse_a(q, 2);                      /* 3 */
    pulse_a(q, 2);                      /* 4: active is still 2 */
    g_assert_cmphex(qe_flags(q, 2), ==, 0);
    pulse_a(q, 2);                      /* 0: load */
    g_assert_cmphex(qe_flags(q, 2) & (QF_PCR | QF_PCO), ==, QF_PCR | QF_PCO);
    for (int i = 0; i < 4; i++) {
        pulse_a(q, 2);
    }
    g_assert_cmphex(qe_flags(q, 2) & QF_PCM, ==, QF_PCM);
    qtest_quit(q);
}

/* Unit timer (QCLM = 1 latches), watchdog, the capture unit. */
static void test_eqep_timers(void)
{
    QTestState *q = start();

    /* unit time-out every QUPRD + 1 = 1250 ticks (10 us) */
    qtest_writel(q, EQEP(0) + QPOSCNT, 0x42);
    qtest_writel(q, EQEP(0) + QUPRD, 1249);
    qtest_writel(q, EQEP(0) + QINT_EN_FLG, QF_UTO);
    qtest_writel(q, EQEP(0) + QDEC_QEP, QEP_QPEN | QEP_UTE | QEP_QCLM);
    step_ticks(q, 1248);
    g_assert_cmpuint(qtest_get_irq_raises(q, SPI_EQEP(0)), ==, 0);
    step_ticks(q, 2);
    g_assert_cmpuint(qtest_get_irq_raises(q, SPI_EQEP(0)), ==, 1);
    g_assert_cmphex(qe_flags(q, 0), ==, QF_UTO | QF_INT);
    g_assert_cmphex(qtest_readl(q, EQEP(0) + QPOSLAT), ==, 0x42);
    g_assert_cmpuint(qtest_readl(q, EQEP(0) + QUTMR), ==, 0);

    /* watchdog: QWDPRD = 10 at SYSCLKOUT/64 */
    qtest_writel(q, EQEP(1) + QWD, 10u << 16);
    qtest_writel(q, EQEP(1) + QDEC_QEP, QEP_QPEN | QEP_WDE);
    step_ticks(q, 64 * 10 - 1);
    g_assert_cmphex(qe_flags(q, 1), ==, 0);
    g_assert_cmpuint(qtest_readl(q, EQEP(1) + QWD) & 0xffff, ==, 9);
    step_ticks(q, 1);
    g_assert_cmphex(qe_flags(q, 1), ==, QF_WTO);

    /* capture unit: CEN, CCPS = 0, UPPS = 0 (every QCLK) */
    qtest_writel(q, EQEP(2) + QPOSMAX, 0xffff);
    qtest_writel(q, EQEP(2) + QCAP_QPOS, 0x8000);
    qtest_writel(q, EQEP(2) + QDEC_QEP, QEP_QPEN | QDEC_QSRC(2) | QDEC_XCR);
    pulse_a(q, 2);
    step_ticks(q, 125);
    pulse_a(q, 2);
    g_assert_cmpuint(qtest_readl(q, EQEP(2) + QC_PRD_TLAT) & 0xffff, ==, 125);
    step_ticks(q, 10);
    /* QCLM = 0: the QPOSCNT read latches QCTMR and QCPRD */
    g_assert_cmpuint(qtest_readl(q, EQEP(2) + QPOSCNT), ==, 2);
    g_assert_cmpuint(qtest_readl(q, EQEP(2) + QC_PRD_TLAT) >> 16, ==, 10);
    g_assert_cmpuint(qtest_readl(q, EQEP(2) + QCPRDLAT), ==, 125);
    g_assert_cmpuint(qtest_readl(q, EQEP(2) + QEP_STS_CT) >> 16, ==, 10);
    qtest_quit(q);
}

/* QFRC (W1TS) / QCLR (W1TC) in 16-bit halves, INT_FLG gating. */
static void test_eqep_force(void)
{
    QTestState *q = start();

    qtest_writew(q, EQEP(0) + QINT_EN_FLG, QF_WTO);
    qtest_writew(q, EQEP(0) + QINT_CLR_FRC + 2, QF_UTO | QF_WTO);
    g_assert_cmphex(qtest_readw(q, EQEP(0) + QINT_EN_FLG + 2), ==,
                    QF_UTO | QF_WTO | QF_INT);
    g_assert_cmpuint(qtest_get_irq_raises(q, SPI_EQEP(0)), ==, 1);
    g_assert_cmphex(qtest_readl(q, EQEP(0) + QINT_CLR_FRC), ==, 0);
    qtest_writew(q, EQEP(0) + QINT_CLR_FRC, QF_INT);
    g_assert_cmpuint(qtest_get_irq_raises(q, SPI_EQEP(0)), ==, 2);
    qtest_writew(q, EQEP(0) + QINT_CLR_FRC, 0xfff);
    g_assert_cmphex(qe_flags(q, 0), ==, 0);
    g_assert_cmphex(qtest_readw(q, EQEP(0) + QINT_EN_FLG), ==, QF_WTO);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-eqep/reset", test_eqep_reset);
    qtest_add_func("/j784s4-eqep/quadrature", test_eqep_quadrature);
    qtest_add_func("/j784s4-eqep/wrap", test_eqep_wrap);
    qtest_add_func("/j784s4-eqep/index-strobe",
                   test_eqep_index_strobe);
    qtest_add_func("/j784s4-eqep/compare", test_eqep_compare);
    qtest_add_func("/j784s4-eqep/timers", test_eqep_timers);
    qtest_add_func("/j784s4-eqep/force", test_eqep_force);
    return g_test_run();
}
