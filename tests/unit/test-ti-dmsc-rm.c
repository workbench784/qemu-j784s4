/*
 * Unit tests for the TI DMSC model's resource-management lookup
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The expected J784S4 ranges are host 12's rows of TI's rm-cfg.yaml
 * (ti-u-boot 11.02.18).
 */
#include "qemu/osdep.h"
#include "hw/misc/ti-dmsc-soc.h"

#define A72_2 12

static void check(uint16_t dev, uint8_t sub, uint8_t host, uint16_t start,
                  uint16_t num, uint16_t start_sec, uint16_t num_sec)
{
    TIDmscRmAnswer a;

    g_assert_true(ti_dmsc_soc_rm_range(&ti_dmsc_soc_j784s4, dev, sub, host,
                                       &a));
    g_assert_cmpuint(a.start, ==, start);
    g_assert_cmpuint(a.num, ==, num);
    g_assert_cmpuint(a.start_sec, ==, start_sec);
    g_assert_cmpuint(a.num_sec, ==, num_sec);
}

static bool found(const TIDmscSocData *soc, uint16_t dev, uint8_t sub,
                  uint8_t host)
{
    TIDmscRmAnswer a;

    return ti_dmsc_soc_rm_range(soc, dev, sub, host, &a);
}

static void test_routers(void)
{
    check(10, 0, A72_2, 32, 12, 0, 0);
    check(177, 0, A72_2, 16, 6, 0, 0);
    check(283, 0, A72_2, 16, 78, 0, 0);
    /* The main INTA and ring accelerator, modelled, are answered. */
    check(321, 10, A72_2, 56, 54, 0, 0);
    check(321, 13, A72_2, 56, 1024, 0, 0);
    check(315, 1, A72_2, 878, 128, 0, 0);
    /* Only bits 9:0 of the device and 5:0 of the subtype count. */
    check(10 | 0x400, 0x40, A72_2, 32, 12, 0, 0);
    /* HOST_ID_ALL rows answer for host 128 only. */
    check(11, 0, TI_DMSC_RM_HOST_ID_ALL, 0, 16, 0, 0);
    g_assert_false(found(&ti_dmsc_soc_j784s4, 11, 0, A72_2));
    /* Hosts that are not in the table, and subtypes without rows. */
    g_assert_false(found(&ti_dmsc_soc_j784s4, 10, 0, 13));
    g_assert_false(found(&ti_dmsc_soc_j784s4, 10, 1, A72_2));
}

static void test_held_back(void)
{
    /* Rows exist (rm-cfg.yaml), the model NAKs them. */
    static const struct { uint16_t dev; uint8_t sub; } held[] = {
        { 312, 0 }, { 327, 0 }, { 331, 10 }, { 331, 13 },
    };

    for (int i = 0; i < ARRAY_SIZE(held); i++) {
        g_assert_false(found(&ti_dmsc_soc_j784s4, held[i].dev, held[i].sub,
                             A72_2));
    }
    /* The BCDMA CSI (281) is answered (a register stub): rchans 0-31. */
    check(281, 33, A72_2, 0, 32, 0, 0);
    /* main_udmap (319) is modelled: its ranges are answered. */
    check(319, 13, A72_2, 4, 6, 27, 25);
    check(319, 0, A72_2, 82, 16, 0, 0);
    /*
     * The MCU NAVSS's ring accelerator (328) and UDMAP (329) are modelled:
     * GP rings, TX rings, TX and RX channels, RX flows;
     * TX_HCHAN (15) and RX_HCHAN (11) have no host-12 row.
     */
    check(328, 1, A72_2, 96, 20, 0, 0);
    check(328, 3, A72_2, 2, 3, 17, 8);
    check(329, 13, A72_2, 2, 3, 17, 8);
    check(329, 10, A72_2, 2, 3, 17, 8);
    check(329, 0, A72_2, 48, 8, 0, 0);
    g_assert_false(found(&ti_dmsc_soc_j784s4, 329, 15, A72_2));
    g_assert_false(found(&ti_dmsc_soc_j784s4, 329, 11, A72_2));
    /* The MCU INTA stays held back, its rows still own. */
    g_assert_true(ti_dmsc_soc_rm_owns(&ti_dmsc_soc_j784s4, 331, 13, A72_2,
                                      16406));
    /* Ownership ignores the NAK list: ring 878 is host 12's (315/1). */
    g_assert_true(ti_dmsc_soc_rm_owns(&ti_dmsc_soc_j784s4, 315, 1, A72_2,
                                      878));
    g_assert_true(ti_dmsc_soc_rm_owns(&ti_dmsc_soc_j784s4, 319, 13, A72_2,
                                      51));
    g_assert_false(ti_dmsc_soc_rm_owns(&ti_dmsc_soc_j784s4, 319, 13, A72_2,
                                       52));
    g_assert_false(ti_dmsc_soc_rm_owns(&ti_dmsc_soc_j784s4, 315, 1, A72_2,
                                       877));
}

static void test_table_shape(void)
{
    const TIDmscRmTable *rm = ti_dmsc_soc_j784s4.rm;

    /*
     * scripts/ti-dmsc-gen-rm.py HOSTS: the MCU R5 hosts 3 and 5 (a4471491b7),
     * A72_2, the MAIN R5 hosts (bfd9e16d64) and HOST_ID_ALL, with their
     * rows of rm-cfg.yaml.
     */
    static const struct { uint8_t host; size_t rows; } hosts[] = {
        { 3, 32 }, { 5, 24 }, { A72_2, 45 }, { 35, 44 }, { 37, 32 },
        { 40, 27 }, { 42, 27 }, { 45, 29 }, { 47, 27 },
        { TI_DMSC_RM_HOST_ID_ALL, 32 },
    };
    size_t count[ARRAY_SIZE(hosts)] = { 0 };

    g_assert_nonnull(rm);
    g_assert_cmpuint(rm->num_ranges, ==, 319);
    for (size_t i = 0; i < rm->num_ranges; i++) {
        const TIDmscRmRange *r = &rm->ranges[i];
        size_t h;

        for (h = 0; h < ARRAY_SIZE(hosts) && hosts[h].host != r->host; h++) {
        }
        g_assert_cmpuint(h, <, ARRAY_SIZE(hosts));
        count[h]++;
        g_assert_cmpuint(r->num, >, 0);
        if (i) {
            const TIDmscRmRange *p = &rm->ranges[i - 1];

            g_assert_true(p->type < r->type ||
                          (p->type == r->type && p->host < r->host) ||
                          (p->type == r->type && p->host == r->host &&
                           p->start + p->num <= r->start));
        }
        if (i >= 2) {
            const TIDmscRmRange *q = &rm->ranges[i - 2];

            g_assert_false(q->type == r->type && q->host == r->host);
        }
    }
    for (size_t h = 0; h < ARRAY_SIZE(hosts); h++) {
        g_assert_cmpuint(count[h], ==, hosts[h].rows);
    }
}

static void test_second_range(void)
{
    static const TIDmscRmRange ranges[] = {
        { (5 << 6) | 1, A72_2, 4, 6 },
        { (5 << 6) | 1, A72_2, 27, 25 },
        { (5 << 6) | 1, TI_DMSC_RM_HOST_ID_ALL, 100, 2 },
        { (6 << 6) | 0, A72_2, 0, 1 },
    };
    static const uint16_t nak[] = { 6 };
    static const TIDmscRmTable rm = {
        .ranges = ranges, .num_ranges = ARRAY_SIZE(ranges),
        .nak_devs = nak, .num_nak_devs = ARRAY_SIZE(nak),
    };
    TIDmscSocData soc = { .name = "test", .rm = &rm };
    TIDmscRmAnswer a;

    g_assert_true(ti_dmsc_soc_rm_range(&soc, 5, 1, A72_2, &a));
    g_assert_cmpuint(a.start, ==, 4);
    g_assert_cmpuint(a.num, ==, 6);
    g_assert_cmpuint(a.start_sec, ==, 27);
    g_assert_cmpuint(a.num_sec, ==, 25);
    g_assert_true(ti_dmsc_soc_rm_range(&soc, 5, 1, TI_DMSC_RM_HOST_ID_ALL,
                                       &a));
    g_assert_cmpuint(a.start, ==, 100);
    g_assert_cmpuint(a.num_sec, ==, 0);
    g_assert_false(ti_dmsc_soc_rm_range(&soc, 6, 0, A72_2, &a));
    g_assert_false(ti_dmsc_soc_rm_range(&soc, 5, 0, A72_2, &a));
}

static void test_am64x(void)
{
    g_assert_null(ti_dmsc_soc_am64x.rm);
    g_assert_false(found(&ti_dmsc_soc_am64x, 10, 0, A72_2));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ti-dmsc-rm/routers", test_routers);
    g_test_add_func("/ti-dmsc-rm/held-back", test_held_back);
    g_test_add_func("/ti-dmsc-rm/table-shape", test_table_shape);
    g_test_add_func("/ti-dmsc-rm/second-range", test_second_range);
    g_test_add_func("/ti-dmsc-rm/am64x", test_am64x);
    return g_test_run();
}
