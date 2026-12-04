/*
 * QTest: the J784S4's interrupt router outputs to the A72 GIC, checked
 * against TI's appendix (J784S4_Appendix_Public_20250628, sheet 001
 * "Interrupts (inputs)", instance COMPUTE_CLUSTER0_GIC500SS; TRM SPRUJ52E
 * 9.4 points there for the interrupt inputs, 9.3.1 for the routers).
 *
 * Of the sheet's 698 GIC500SS_SPI_IN_n rows, 268 take a router output:
 * NAVSS0_INTR_0 OUTL_INTR_OUT 0-191, GPIOMUX_INTRTR0 OUTP_OUT 8-63,
 * WKUP_GPIOMUX_INTRTR0 OUTP_OUT 16-31, CMPEVENT_INTRTR0 OUTP_OUT 0-3
 * (j784s4-gic-rtr-map.h, generated from the sheet).  For every output of
 * the four routers (624), the output is routed to an input raised at the
 * router (MUXCNTL_j: MUX_CNTL = the input, INT_ENABLE bit 16; TRM 9.3.1):
 * with INT_ENABLE 0 no GIC SPI input moves; with INT_ENABLE 1 exactly the
 * sheet's SPI_IN_n goes high (n = Interrupt Id = INTID, QEMU GIC input
 * n - 32), and none for an output the sheet sends elsewhere; the input
 * dropped, it goes low again.  The GIC's inputs are observed with
 * irq_intercept_in.
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

enum { RTR_NAVSS, RTR_GPIOMUX, RTR_WKUP_GPIOMUX, RTR_CMPEVENT, RTR_NUM };

typedef struct GicRtrSpi {
    uint8_t rtr;
    uint16_t out;
    uint16_t intid;
} GicRtrSpi;

#include "j784s4-gic-rtr-map.h"

/*
 * Router bases: TRM Tables 2-1/2-3 (NAVSS0_INTR_ROUTER_0_INTR_ROUTER_CFG,
 * GPIOMUX_INTRTR0_CFG, CMPEVENT_INTRTR0_CFG, WKUP_GPIOMUX_INTRTR0_CFG);
 * outputs: the MUXCNTL_j range of workbook sheets 251, 149, 25, 242.
 */
static const struct {
    const char *name;
    const char *qom;
    uint64_t base;
    unsigned nout;
} rtrs[RTR_NUM] = {
    [RTR_NAVSS]        = { "navss",        "/machine/soc/main-navss-intr",
                           0x310e0000ULL, 512 },
    [RTR_GPIOMUX]      = { "gpiomux",      "/machine/soc/main-gpio-intr",
                           0x00a00000ULL, 64 },
    [RTR_WKUP_GPIOMUX] = { "wkup-gpiomux", "/machine/soc/wkup-gpio-intr",
                           0x42200000ULL, 32 },
    [RTR_CMPEVENT]     = { "cmpevent",     "/machine/soc/cmpevent-intr",
                           0x00a30000ULL, 16 },
};

#define MUXCNTL(r, j)   (rtrs[r].base + 4 + 4 * (uint64_t)(j))
#define INT_ENABLE      (1u << 16)
#define RTR_IN          0       /* the input raised: every router has it */
#define GIC_SPIS        960     /* INTID 32-991 (GICD_TYPER.ITLinesNumber) */
#define GIC_IN(intid)   ((intid) - 32)

/* The sheet's INTID for router r output j, or -1: the sheet sends it elsewhere */
static int sheet_intid(unsigned r, unsigned j)
{
    for (size_t i = 0; i < ARRAY_SIZE(gic_rtr_spi); i++) {
        if (gic_rtr_spi[i].rtr == r && gic_rtr_spi[i].out == j) {
            return gic_rtr_spi[i].intid;
        }
    }
    return -1;
}

/* The GIC SPI inputs that differ from base[]; the first one in *first */
static unsigned spi_changes(QTestState *qts, const bool *base, int *first)
{
    unsigned n = 0;

    *first = -1;
    for (int i = 0; i < GIC_SPIS; i++) {
        if (qtest_get_irq(qts, i) != base[i]) {
            if (!n++) {
                *first = i + 32;
            }
        }
    }
    return n;
}

/* The header: 268 rows, each router output at most once, INTID in range */
static void test_sheet_rows(void)
{
    unsigned per[RTR_NUM] = { 0 };
    bool seen[GIC_SPIS] = { false };

    g_assert_cmpuint(GIC_SHEET_SPI_ROWS, ==, 698);
    g_assert_cmpuint(ARRAY_SIZE(gic_rtr_spi), ==, 268);
    for (size_t i = 0; i < ARRAY_SIZE(gic_rtr_spi); i++) {
        const GicRtrSpi *e = &gic_rtr_spi[i];

        g_assert_cmpuint(e->rtr, <, RTR_NUM);
        g_assert_cmpuint(e->out, <, rtrs[e->rtr].nout);
        g_assert_cmpuint(e->intid, >=, 32);
        g_assert_cmpuint(e->intid, <, 32 + GIC_SPIS);
        g_assert_false(seen[GIC_IN(e->intid)]);
        seen[GIC_IN(e->intid)] = true;
        per[e->rtr]++;
    }
    g_assert_cmpuint(per[RTR_NAVSS], ==, 192);
    g_assert_cmpuint(per[RTR_GPIOMUX], ==, 56);
    g_assert_cmpuint(per[RTR_WKUP_GPIOMUX], ==, 16);
    g_assert_cmpuint(per[RTR_CMPEVENT], ==, 4);
}

static void test_router(gconstpointer data)
{
    unsigned r = GPOINTER_TO_UINT(data);
    QTestState *qts = qtest_init("-machine j784s4-evm");
    bool base[GIC_SPIS];
    unsigned hits = 0;

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int i = 0; i < GIC_SPIS; i++) {
        base[i] = qtest_get_irq(qts, i);
    }

    for (unsigned j = 0; j < rtrs[r].nout; j++) {
        int want = sheet_intid(r, j);
        int got;
        unsigned n;

        /* TRM 9.3.1: INT_ENABLE 0, the mux, then INT_ENABLE 1 */
        qtest_writel(qts, MUXCNTL(r, j), RTR_IN);
        qtest_set_irq_in(qts, rtrs[r].qom, NULL, RTR_IN, 1);
        n = spi_changes(qts, base, &got);
        g_assert_cmpuint(n, ==, 0);

        qtest_writel(qts, MUXCNTL(r, j), RTR_IN | INT_ENABLE);
        n = spi_changes(qts, base, &got);
        if (want < 0) {
            if (n) {
                g_test_message("%s out %u: INTID %d moved, the sheet has no "
                               "GIC row for it", rtrs[r].name, j, got);
            }
            g_assert_cmpuint(n, ==, 0);
        } else {
            if (n != 1 || got != want) {
                g_test_message("%s out %u: %u SPI inputs moved, first INTID "
                               "%d; the sheet gives INTID %d",
                               rtrs[r].name, j, n, got, want);
            }
            g_assert_cmpuint(n, ==, 1);
            g_assert_cmpint(got, ==, want);
            g_assert_true(qtest_get_irq(qts, GIC_IN(want)));
            hits++;
        }

        qtest_set_irq_in(qts, rtrs[r].qom, NULL, RTR_IN, 0);
        n = spi_changes(qts, base, &got);
        g_assert_cmpuint(n, ==, 0);
        qtest_writel(qts, MUXCNTL(r, j), 0);
    }

    for (size_t i = 0; i < ARRAY_SIZE(gic_rtr_spi); i++) {
        hits -= gic_rtr_spi[i].rtr == r;
    }
    g_assert_cmpuint(hits, ==, 0);      /* every sheet row of r was seen */
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gic-rtr-map/sheet-rows", test_sheet_rows);
    for (unsigned r = 0; r < RTR_NUM; r++) {
        g_autofree char *p = g_strdup_printf("/j784s4-gic-rtr-map/%s",
                                             rtrs[r].name);
        qtest_add_data_func(p, GUINT_TO_POINTER(r), test_router);
    }
    return g_test_run();
}
