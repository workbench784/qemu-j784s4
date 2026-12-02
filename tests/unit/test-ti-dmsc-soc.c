/*
 * Unit tests for the TI DMSC model's per-SoC data (J784S4 tables)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/misc/ti-dmsc-soc.h"

static const TIDmscSocData *j7(void)
{
    return ti_dmsc_soc_find("j784s4");
}

static const TIDmscClock *clk(uint32_t dev, uint32_t c)
{
    int idx = ti_dmsc_soc_clock_index(j7(), dev, c);

    return idx < 0 ? NULL : &j7()->clocks[idx];
}

static void test_find(void)
{
    g_assert(ti_dmsc_soc_find(NULL) == &ti_dmsc_soc_am64x);
    g_assert(ti_dmsc_soc_find("am64x") == &ti_dmsc_soc_am64x);
    g_assert(ti_dmsc_soc_find("j784s4") == &ti_dmsc_soc_j784s4);
    g_assert_null(ti_dmsc_soc_find("j721e"));
    g_assert_null(ti_dmsc_soc_find(""));

    /* The AM64x keeps the series' behaviour: no tables, side effects. */
    g_assert_true(ti_dmsc_soc_am64x.am64x_side_effects);
    g_assert_cmpuint(ti_dmsc_soc_am64x.dev_id_limit, ==, 168);
    g_assert_null(ti_dmsc_soc_am64x.devices);
    g_assert_null(ti_dmsc_soc_am64x.clocks);
    g_assert_null(ti_dmsc_soc_am64x.procs);
    g_assert_false(ti_dmsc_soc_j784s4.am64x_side_effects);

    /* The VERSION description fits its 32-byte field with the NUL. */
    g_assert_cmpstr(ti_dmsc_soc_am64x.fw_description, ==,
                    "QEMU_TI_DMSC (Wadims DMSC)");
    g_assert_cmpstr(ti_dmsc_soc_j784s4.fw_description, ==,
                    "QEMU J784S4 DMSC");
    g_assert_cmpuint(strlen(ti_dmsc_soc_am64x.fw_description), <,
                     TI_DMSC_FW_DESC_SIZE);
    g_assert_cmpuint(strlen(ti_dmsc_soc_j784s4.fw_description), <,
                     TI_DMSC_FW_DESC_SIZE);
}

/* TI's devices.html: 413 ids from 0 to 433, sorted, all below the limit. */
static void test_devices(void)
{
    const TIDmscSocData *s = j7();

    g_assert_cmpuint(s->num_devices, ==, 413);
    g_assert_cmpuint(s->devices[0].id, ==, 0);
    g_assert_cmpuint(s->devices[s->num_devices - 1].id, ==, 433);
    g_assert_cmpuint(s->dev_id_limit, ==, 434);
    for (size_t i = 1; i < s->num_devices; i++) {
        g_assert_cmpuint(s->devices[i - 1].id, <, s->devices[i].id);
    }
    g_assert_cmpstr(ti_dmsc_soc_device(s, 395)->name, ==, "UART8");
    g_assert_cmpstr(ti_dmsc_soc_device(s, 9)->name, ==,
                    "WKUP_J7AM_WAKEUP_16FF0");
    g_assert_cmpstr(ti_dmsc_soc_device(s, 61)->name, ==, "GTC0");
    /* Gaps in TI's list and ids past the end don't exist. */
    g_assert_null(ti_dmsc_soc_device(s, 4));
    g_assert_null(ti_dmsc_soc_device(s, 12));
    g_assert_null(ti_dmsc_soc_device(s, 434));
    g_assert_null(ti_dmsc_soc_device(s, 0xffffffff));
    g_assert_null(ti_dmsc_soc_device(&ti_dmsc_soc_am64x, 1));
}

static void test_hosts_procs(void)
{
    const TIDmscSocData *s = j7();

    g_assert_cmpuint(s->num_hosts, ==, 38);
    g_assert_cmpstr(ti_dmsc_soc_host(s, 12)->name, ==, "A72_2");
    g_assert_null(ti_dmsc_soc_host(s, 1));
    g_assert_cmpuint(s->num_procs, ==, 21);
    g_assert_cmpstr(ti_dmsc_soc_proc(s, 0x01)->name, ==, "MCU_R5FSS0_CORE0");
    g_assert_cmpstr(ti_dmsc_soc_proc(s, 0x0b)->name, ==, "R5FSS2_CORE1");
    g_assert_cmpstr(ti_dmsc_soc_proc(s, 0x33)->name, ==,
                    "COMPUTE_CLUSTER0_C71SS3_CORE0");
    /* AM64x processor ids that the J784S4 doesn't have. */
    g_assert_null(ti_dmsc_soc_proc(s, 0x18));
    g_assert_null(ti_dmsc_soc_proc(s, 0x03));
}

/* Table shape: sorted, unique, every device known, muxes well formed. */
static void test_clock_table(void)
{
    const TIDmscSocData *s = j7();
    size_t muxes = 0, parents = 0;

    g_assert_cmpuint(s->num_clocks, ==, 2869);
    for (size_t i = 0; i < s->num_clocks; i++) {
        const TIDmscClock *c = &s->clocks[i];

        g_assert_nonnull(ti_dmsc_soc_device(s, c->dev));
        if (i) {
            const TIDmscClock *p = &s->clocks[i - 1];

            g_assert_true(p->dev < c->dev ||
                          (p->dev == c->dev && p->clk < c->clk));
        }
        g_assert_cmpint(ti_dmsc_soc_clock_index(s, c->dev, c->clk), ==, i);
        if (c->flags & TI_DMSC_CLK_MUX) {
            size_t real = 0;

            muxes++;
            g_assert_cmpuint(c->num_parents, >=, 2);
            g_assert_true(ti_dmsc_soc_clock_has_parent(s, i,
                                                       c->default_parent));
            for (uint32_t p = c->clk + 1; p <= c->clk + c->num_parents; p++) {
                real += ti_dmsc_soc_clock_has_parent(s, i, p);
            }
            /* The last id of the span is a parent, not a hole. */
            g_assert_true(ti_dmsc_soc_clock_has_parent(
                              s, i, c->clk + c->num_parents));
            g_assert_cmpuint(real, >=, 2);
            g_assert_false(ti_dmsc_soc_clock_has_parent(s, i, c->clk));
            g_assert_false(ti_dmsc_soc_clock_has_parent(
                               s, i, c->clk + c->num_parents + 1));
            g_assert_false(c->flags & TI_DMSC_CLK_FIXED);
        } else {
            g_assert_cmpuint(c->num_parents, ==, 1);
            g_assert_cmpuint(c->default_parent, ==, c->clk);
        }
        if (c->flags & TI_DMSC_CLK_PARENT) {
            parents++;
        }
        g_assert_cmpuint(c->rate_src, <=, TI_DMSC_RATE_EXTERNAL);
        if (c->rate_src == TI_DMSC_RATE_EXTERNAL) {
            g_assert_cmpuint(c->rate_hz, ==, 0);
        }
    }
    g_assert_cmpuint(muxes, ==, 174);
    g_assert_cmpuint(parents, ==, 1218);
}

/* The clocks the console and the timer need. */
static void test_clock_musts(void)
{
    const TIDmscSocData *s = j7();
    const TIDmscClock *c;

    /* DEV_UART8_FCLK_CLK: an input clock, 48 MHz. */
    c = clk(395, 0);
    g_assert_nonnull(c);
    g_assert_cmpuint(c->num_parents, ==, 1);
    g_assert_false(c->flags & TI_DMSC_CLK_MUX);
    g_assert_cmpuint(c->rate_hz, ==, 48000000);
    g_assert_nonnull(clk(395, 3));
    g_assert_null(clk(395, 1));
    g_assert_null(clk(395, 2));
    g_assert_null(clk(395, 4));

    /* DEV_GTC0_GTC_CLK: a mux of 16 at 200 MHz, parents 11, 12, 14 real. */
    c = clk(61, 0);
    g_assert_nonnull(c);
    g_assert_true(c->flags & TI_DMSC_CLK_MUX);
    g_assert_cmpuint(c->num_parents, ==, 16);
    g_assert_cmpuint(c->default_parent, ==, 1);
    g_assert_cmpuint(c->rate_hz, ==, 200000000);
    for (uint32_t p = 1; p <= 16; p++) {
        g_assert_true(ti_dmsc_soc_clock_has_parent(s, clk(61, 0) - s->clocks,
                                                   p));
    }
    g_assert_nonnull(clk(61, 17));
    g_assert_null(clk(61, 18));

    /* Device 2 clock 0: parents 1, 2, 5, 6, 7; ids 3 and 4 are holes. */
    c = clk(2, 0);
    g_assert_cmpuint(c->num_parents, ==, 7);
    g_assert_true(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 2));
    g_assert_false(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 3));
    g_assert_false(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 4));
    g_assert_true(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 5));
    g_assert_null(clk(2, 3));

    /* MCU_UART0: a mux of 2, at its 96 MHz parent 1. */
    c = clk(149, 0);
    g_assert_cmpuint(c->num_parents, ==, 2);
    g_assert_cmpuint(c->default_parent, ==, 1);
    g_assert_cmpuint(c->rate_hz, ==, 96000000);

    /* Clock ids past 255 (BOARD0) are in the table. */
    g_assert_nonnull(clk(157, 312));
    g_assert_cmpuint(clk(157, 280)->num_parents, ==, 32);

    /* Devices without clocks and unknown devices have none. */
    g_assert_null(clk(4, 0));
    g_assert_null(clk(434, 0));
    g_assert_cmpint(ti_dmsc_soc_clock_index(&ti_dmsc_soc_am64x, 395, 0), ==,
                    -1);
}

/*
 * The rates that Linux's EVM device tree assigns are reachable: each
 * assigned parent runs at the assigned rate (the rates come from TI's PLL
 * defaults page, not from the device tree).
 */
static void test_clock_dt_rates(void)
{
    g_assert_cmpuint(clk(0, 2)->rate_hz, ==, 60000000);
    g_assert_cmpuint(clk(1, 2)->rate_hz, ==, 60000000);
    g_assert_cmpuint(clk(161, 9)->rate_hz, ==, 166666666);
    g_assert_cmpuint(clk(402, 4)->rate_hz, ==, 19200000);
    g_assert_cmpuint(clk(402, 3)->default_parent, ==, 4);
    g_assert_true(ti_dmsc_soc_clock_has_parent(j7(), clk(161, 7) - j7()->clocks,
                                               9));
}

static void test_pick_rate(void)
{
    const TIDmscClock *c = clk(161, 7);
    const TIDmscClock *fixed = clk(402, 4);
    uint64_t r = 0;

    g_assert_false(c->flags & TI_DMSC_CLK_FIXED);
    g_assert_true(ti_dmsc_soc_pick_rate(c, 133333333, 150000000, 166666666,
                                        183333332, &r));
    g_assert_cmpuint(r, ==, 166666666);
    g_assert_false(ti_dmsc_soc_pick_rate(c, 1, 10, 9, 20, &r));
    g_assert_false(ti_dmsc_soc_pick_rate(c, 1, 20, 15, 10, &r));

    g_assert_true(fixed->flags & TI_DMSC_CLK_FIXED);
    g_assert_true(ti_dmsc_soc_pick_rate(fixed, 19200000, 17280000, 19200000,
                                        21120000, &r));
    g_assert_cmpuint(r, ==, 19200000);
    g_assert_false(ti_dmsc_soc_pick_rate(fixed, 19200000, 22000000,
                                         24000000, 26000000, &r));
}

/*
 * Every (device, clock) pair in a clocks, assigned-clocks or
 * assigned-clock-parents property of Linux v7.3's k3-j784s4-evm.dts and the
 * J784S4 and J784S4/J742S2 .dtsi files it includes, enabled or not.
 */
static const uint16_t dt_clocks[][2] = {
    { 0, 0 }, { 0, 2 }, { 1, 0 }, { 1, 2 }, { 35, 2 }, { 35, 3 }, { 62, 0 },
    { 62, 3 }, { 62, 5 }, { 63, 0 }, { 63, 3 }, { 63, 5 }, { 64, 0 },
    { 64, 3 }, { 72, 0 }, { 72, 2 }, { 72, 3 }, { 73, 0 }, { 73, 2 },
    { 73, 3 }, { 74, 0 }, { 74, 2 }, { 74, 3 }, { 97, 2 }, { 97, 3 },
    { 98, 2 }, { 98, 3 }, { 99, 2 }, { 99, 3 }, { 100, 2 }, { 100, 3 },
    { 101, 2 }, { 101, 3 }, { 102, 2 }, { 102, 3 }, { 103, 2 }, { 103, 3 },
    { 104, 2 }, { 104, 3 }, { 105, 2 }, { 105, 3 }, { 106, 2 }, { 106, 3 },
    { 107, 2 }, { 107, 3 }, { 108, 2 }, { 108, 3 }, { 109, 2 }, { 109, 3 },
    { 110, 2 }, { 110, 3 }, { 111, 2 }, { 111, 3 }, { 112, 2 }, { 112, 3 },
    { 113, 2 }, { 113, 3 }, { 114, 2 }, { 114, 3 }, { 115, 2 }, { 115, 3 },
    { 116, 2 }, { 116, 3 }, { 117, 2 }, { 117, 3 }, { 118, 2 }, { 118, 3 },
    { 119, 2 }, { 119, 3 }, { 120, 2 }, { 120, 3 }, { 121, 2 }, { 121, 3 },
    { 122, 2 }, { 122, 3 }, { 123, 2 }, { 123, 3 }, { 124, 2 }, { 124, 3 },
    { 125, 2 }, { 125, 3 }, { 140, 1 }, { 140, 2 }, { 140, 3 }, { 141, 3 },
    { 141, 4 }, { 141, 5 }, { 146, 0 }, { 149, 0 }, { 157, 34 }, { 157, 63 },
    { 161, 7 }, { 161, 9 }, { 162, 7 }, { 163, 0 }, { 164, 0 }, { 165, 0 },
    { 166, 0 }, { 167, 0 }, { 168, 0 }, { 215, 2 }, { 215, 5 }, { 217, 11 },
    { 218, 0 }, { 218, 2 }, { 218, 3 }, { 218, 5 }, { 218, 7 }, { 218, 14 },
    { 218, 16 }, { 218, 18 }, { 218, 22 }, { 219, 0 }, { 220, 0 }, { 221, 0 },
    { 222, 0 }, { 223, 0 }, { 224, 0 }, { 237, 7 }, { 241, 2 }, { 242, 2 },
    { 245, 1 }, { 245, 6 }, { 246, 1 }, { 246, 6 }, { 247, 1 }, { 247, 6 },
    { 248, 1 }, { 248, 6 }, { 249, 1 }, { 249, 6 }, { 250, 1 }, { 250, 6 },
    { 251, 1 }, { 251, 6 }, { 252, 1 }, { 252, 6 }, { 253, 1 }, { 253, 6 },
    { 254, 1 }, { 254, 6 }, { 255, 1 }, { 255, 6 }, { 256, 1 }, { 256, 6 },
    { 257, 1 }, { 257, 6 }, { 258, 1 }, { 258, 6 }, { 259, 1 }, { 259, 6 },
    { 260, 1 }, { 260, 6 }, { 261, 1 }, { 261, 6 }, { 262, 1 }, { 262, 6 },
    { 263, 1 }, { 263, 6 }, { 264, 1 }, { 264, 6 }, { 265, 0 }, { 265, 1 },
    { 266, 0 }, { 266, 1 }, { 267, 0 }, { 267, 1 }, { 268, 0 }, { 268, 1 },
    { 269, 0 }, { 269, 1 }, { 270, 2 }, { 271, 2 }, { 272, 2 }, { 273, 2 },
    { 274, 2 }, { 275, 2 }, { 276, 2 }, { 277, 2 }, { 278, 2 }, { 279, 2 },
    { 282, 0 }, { 332, 0 }, { 333, 0 }, { 334, 0 }, { 335, 0 }, { 348, 0 },
    { 348, 4 }, { 349, 0 }, { 349, 4 }, { 350, 0 }, { 350, 4 }, { 351, 0 },
    { 351, 4 }, { 352, 0 }, { 352, 4 }, { 353, 0 }, { 353, 4 }, { 354, 0 },
    { 354, 4 }, { 355, 0 }, { 355, 4 }, { 356, 0 }, { 356, 4 }, { 357, 0 },
    { 357, 4 }, { 358, 0 }, { 358, 4 }, { 359, 0 }, { 359, 4 }, { 360, 0 },
    { 360, 4 }, { 361, 0 }, { 361, 4 }, { 362, 0 }, { 362, 4 }, { 363, 0 },
    { 363, 4 }, { 364, 0 }, { 364, 4 }, { 365, 0 }, { 366, 0 }, { 366, 4 },
    { 367, 0 }, { 367, 1 }, { 367, 4 }, { 368, 0 }, { 368, 1 }, { 368, 4 },
    { 376, 0 }, { 377, 0 }, { 378, 0 }, { 379, 0 }, { 380, 0 }, { 381, 0 },
    { 382, 0 }, { 383, 0 }, { 384, 0 }, { 385, 0 }, { 386, 0 }, { 387, 1 },
    { 387, 3 }, { 387, 6 }, { 388, 0 }, { 389, 0 }, { 390, 0 }, { 391, 0 },
    { 392, 0 }, { 393, 0 }, { 394, 0 }, { 395, 0 }, { 396, 0 }, { 397, 0 },
    { 398, 2 }, { 398, 21 }, { 398, 22 }, { 402, 3 }, { 402, 4 }, { 402, 20 },
    { 404, 2 }, { 404, 5 }, { 404, 6 }, { 404, 10 }, { 405, 2 }, { 405, 5 },
    { 405, 6 }, { 405, 10 }, { 406, 2 }, { 406, 5 }, { 406, 6 }, { 406, 10 },
    { 407, 2 }, { 407, 5 }, { 407, 6 }, { 407, 10 },
};

/* Every device id in a power-domains property of the same files. */
static const uint16_t dt_power_domains[] = {
    0, 1, 35, 62, 63, 64, 72, 73, 74, 97, 98, 99, 100, 101, 102, 103, 104, 105,
    106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120,
    121, 122, 123, 124, 125, 140, 141, 146, 149, 161, 162, 163, 164, 165, 166,
    167, 168, 212, 213, 214, 215, 217, 218, 219, 220, 221, 222, 223, 224, 237,
    241, 242, 243, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255, 256,
    257, 258, 259, 260, 261, 262, 263, 264, 265, 266, 267, 268, 269, 270, 271,
    272, 273, 274, 275, 276, 277, 278, 279, 332, 333, 334, 335, 336, 337, 338,
    345, 348, 349, 350, 351, 352, 353, 354, 355, 356, 357, 358, 359, 360, 361,
    362, 363, 364, 365, 366, 367, 368, 369, 376, 377, 378, 379, 380, 381, 382,
    383, 384, 385, 386, 387, 388, 389, 390, 391, 392, 393, 394, 395, 396, 397,
    398, 402, 404, 405, 406, 407,
};

static void test_dt_ids(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(dt_clocks); i++) {
        g_assert_nonnull(clk(dt_clocks[i][0], dt_clocks[i][1]));
    }
    for (size_t i = 0; i < ARRAY_SIZE(dt_power_domains); i++) {
        g_assert_nonnull(ti_dmsc_soc_device(j7(), dt_power_domains[i]));
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ti-dmsc-soc/find", test_find);
    g_test_add_func("/ti-dmsc-soc/j784s4/devices", test_devices);
    g_test_add_func("/ti-dmsc-soc/j784s4/hosts-procs", test_hosts_procs);
    g_test_add_func("/ti-dmsc-soc/j784s4/clock-table", test_clock_table);
    g_test_add_func("/ti-dmsc-soc/j784s4/clock-musts", test_clock_musts);
    g_test_add_func("/ti-dmsc-soc/j784s4/clock-dt-rates", test_clock_dt_rates);
    g_test_add_func("/ti-dmsc-soc/j784s4/pick-rate", test_pick_rate);
    g_test_add_func("/ti-dmsc-soc/j784s4/dt-ids", test_dt_ids);
    return g_test_run();
}
