/*
 * QTest: behaviour cases of TRM SPRUJ52E 6.1 Compute Cluster
 * (TRM 6.1).
 *
 * TRM 6.1.2 Table 6-2 and 9.2.2.2.6.1 Table 9-2 give the CLEC's ESM event
 * outputs; appendix J784S4_Appendix_Public_20250628 sheet 2
 * (COMPUTE_CLUSTER0_CLEC rows) gives each output's ESM0 level input:
 *   - out 4/5 (MSMC_ECCAGGR2 uncorrected/corrected) -> ESM0 52/53,
 *       out 47-52 (MSMC_DDR1-3 uncorrected/corrected) -> ESM0 81-86,
 *       out 57-60 (MSMC2_ECCAGGR0/1 uncorrected/corrected) -> ESM0 100,
 *       101, 102, 87.
 *   - out 9/10, 19/20, 21/22, 23/24 (AW4-7 MSMC_ECCAGGR0/1
 *       uncorrected/corrected, both aggregators of a wrap on one output)
 *       -> ESM0 57/58, 67/68, 134/135, 136/137.
 * The sources (MSMC_ECCAGGR2, the MSMC DDR interfaces, the MSMC2 and AW4-7
 * MSMC1 aggregators) are not in the machine: TI's register workbook
 * J784S4_Registers_Public_20250808 has no sheet for them. So these cases
 * drive the CLEC's ESM source inputs (QOM GPIO "esm-src", line out * 4 +
 * source) and show the CLEC -> ESM0 half of the route: each output raises
 * its ESM0 level input and no other ESM0 input; a level input stays set
 * while high and clears by W1C (ESM_STS, TRM 12.10.2.3.1.2.1) once low.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CLEC_PATH           "/machine/soc/clec"
#define CLEC_ESM_SRC        "esm-src"
#define CLEC_ESM_SRCS       4           /* GPIO line = out * 4 + source */

#define ESM0                0x00700000ULL
#define ESM_RAW(g)          (ESM0 + 0x400 + 0x20 * (g))
#define ESM_STS(g)          (ESM0 + 0x404 + 0x20 * (g))     /* W1C */
#define ESM0_GROUPS         22          /* ESM0 inputs 0-703 */

typedef struct ClecEsmRoute {
    unsigned out;           /* CLEC ESM_EVENTS_OUT_LEVEL_out */
    unsigned esm;           /* ESM0_ESM_LVL_EVENT_IN_esm */
} ClecEsmRoute;

/* MSMC_ECCAGGR2, MSMC_DDR1-3, MSMC2: appendix sheet 2, COMPUTE_CLUSTER0_CLEC */
static const ClecEsmRoute e4_routes[] = {
    { 4, 52 }, { 5, 53 },                           /* MSMC_ECCAGGR2 */
    { 47, 81 }, { 48, 82 }, { 49, 83 },             /* MSMC_DDR1-3 */
    { 50, 84 }, { 51, 85 }, { 52, 86 },
    { 57, 100 }, { 58, 101 }, { 59, 102 }, { 60, 87 },  /* MSMC2 aggr 0/1 */
};

/* AW4-7 MSMC_ECCAGGR0/1: appendix sheet 2, COMPUTE_CLUSTER0_CLEC */
static const ClecEsmRoute e5_routes[] = {
    { 9, 57 }, { 10, 58 },                          /* AW4 */
    { 19, 67 }, { 20, 68 },                         /* AW5 */
    { 21, 134 }, { 22, 135 },                       /* AW6 */
    { 23, 136 }, { 24, 137 },                       /* AW7 */
};

static void esm_snapshot(QTestState *q, uint32_t raw[ESM0_GROUPS])
{
    for (int g = 0; g < ESM0_GROUPS; g++) {
        raw[g] = qtest_readl(q, ESM_RAW(g));
    }
}

static void clec_esm_src(QTestState *q, unsigned out, unsigned src,
                         int level)
{
    qtest_set_irq_in(q, CLEC_PATH, CLEC_ESM_SRC,
                     out * CLEC_ESM_SRCS + src, level);
}

/* ESM0 raw now differs from base by exactly input esm (set) */
static void esm_only_set(QTestState *q, const uint32_t base[ESM0_GROUPS],
                         unsigned esm)
{
    for (int g = 0; g < ESM0_GROUPS; g++) {
        uint32_t want = base[g];

        if ((unsigned)g == esm / 32) {
            want |= 1u << (esm % 32);
        }
        g_assert_cmphex(qtest_readl(q, ESM_RAW(g)), ==, want);
    }
}

static void esm_clear(QTestState *q, unsigned esm)
{
    qtest_writel(q, ESM_STS(esm / 32), 1u << (esm % 32));
}

static bool esm_raw(QTestState *q, unsigned esm)
{
    return (qtest_readl(q, ESM_RAW(esm / 32)) >> (esm % 32)) & 1;
}

static void route_one(QTestState *q, const ClecEsmRoute *r)
{
    uint32_t base[ESM0_GROUPS];

    esm_snapshot(q, base);
    g_assert_false(base[r->esm / 32] & (1u << (r->esm % 32)));

    clec_esm_src(q, r->out, 0, 1);
    esm_only_set(q, base, r->esm);

    /* a level input still high: W1C does not clear it */
    esm_clear(q, r->esm);
    g_assert_true(esm_raw(q, r->esm));

    clec_esm_src(q, r->out, 0, 0);
    g_assert_true(esm_raw(q, r->esm));     /* latched until cleared */
    esm_clear(q, r->esm);
    g_assert_false(esm_raw(q, r->esm));
}

static void test_routes(const ClecEsmRoute *routes, size_t n)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (size_t i = 0; i < n; i++) {
        route_one(q, &routes[i]);
    }
    qtest_quit(q);
}

/* MSMC_ECCAGGR2, MSMC_DDR1-3, MSMC2_ECCAGGR0/1 outputs to ESM0 */
static void test_e4_route(void)
{
    test_routes(e4_routes, G_N_ELEMENTS(e4_routes));
}

/* AW4-7 MSMC_ECCAGGR0/1 outputs to ESM0 */
static void test_e5_route(void)
{
    test_routes(e5_routes, G_N_ELEMENTS(e5_routes));
}

/*
 * Table 6-2 / 9-2 put both MSMC1 aggregators of a wrap (ECCAGGR0/1)
 * on one output: the output is high while either is.
 */
static void test_e5_or(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (size_t i = 0; i < G_N_ELEMENTS(e5_routes); i++) {
        const ClecEsmRoute *r = &e5_routes[i];

        clec_esm_src(q, r->out, 0, 1);
        clec_esm_src(q, r->out, 1, 1);
        clec_esm_src(q, r->out, 0, 0);
        esm_clear(q, r->esm);
        g_assert_true(esm_raw(q, r->esm));  /* ECCAGGR1 still high */
        clec_esm_src(q, r->out, 1, 0);
        esm_clear(q, r->esm);
        g_assert_false(esm_raw(q, r->esm));
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-6.1-compute-cluster/e4-route", test_e4_route);
    qtest_add_func("/j784s4-trm-6.1-compute-cluster/e5-route", test_e5_route);
    qtest_add_func("/j784s4-trm-6.1-compute-cluster/e5-or", test_e5_or);
    return g_test_run();
}
