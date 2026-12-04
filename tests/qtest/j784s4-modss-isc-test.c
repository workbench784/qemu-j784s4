/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QTest: J784S4 NAVSS MODSS DMSC-side ISCs (hw/misc/ti-j784s4-modss-isc.c).
 *
 * TI's register workbook 20250808 sheets 184_MCU_NAVSS0_MODSS,
 * 185_NAVSS0_MODSS_CFG_0 and 163_NAVSS0, the _DMSC_ISC regions: per
 * endpoint REGION_0 CONTROL 0x0, START_ADDRESS_L/H 0x10/0x14,
 * END_ADDRESS_L/H 0x18/0x1C, DEF_CONTROL 0x20; TRM SPRUJ52E 3.2.3.1
 * Figure 3-3 (LOCK).
 *
 * rewrite: the MCU ring accelerator's ring memory writes (Route ID 3624,
 * default Priv-ID 0x52, appendix sheets 003/008) leave through
 * RINGACC0.DST's ISC: a ring in MCU MSRAM behind firewall 1050 (Priv-ID
 * 0x55 only) takes a push only once the ISC gives the port Priv-ID 0x55
 * (DEF_CONTROL, then REGION_0 by address), and secure only with SEC Ah.
 *
 * ch-mode: REGION_0 in channel mode (CONTROL CH_MODE 5) matches a ring
 * access by its ring number in START_ADDRESS_L 11:0, whatever the address
 * (the model's reading: TI does not say which channel a ring access
 * carries).
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CTL     0x00
#define START_L 0x10
#define START_H 0x14
#define END_L   0x18
#define END_H   0x1c
#define DEF     0x20
#define LOCK    0x10

static const struct {
    uint64_t base;
    uint32_t privid;
} eps[] = {
    { 0x45818000, 0x50 },   /* MCU_NAVSS0 PROXY0.DST */
    { 0x45818400, 0x51 },   /* MCU_NAVSS0 SEC_PROXY0.DST */
    { 0x45818800, 0x52 },   /* MCU_NAVSS0 RINGACC0.DST */
    { 0x45840000, 0x40 },   /* NAVSS0 PROXY0.DST */
    { 0x45840400, 0x41 },   /* NAVSS0 SEC_PROXY0.DST */
    { 0x458d0000, 0x4a },   /* NAVSS0 RINGACC0.DST (UDMASS_DMSC_ISC) */
};

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void check_resets(QTestState *qts)
{
    for (int e = 0; e < G_N_ELEMENTS(eps); e++) {
        uint64_t b = eps[e].base;

        g_assert_cmphex(rd(qts, b + CTL), ==, eps[e].privid << 8);
        g_assert_cmphex(rd(qts, b + START_L), ==, 0);
        g_assert_cmphex(rd(qts, b + START_H), ==, 0);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0xfff);
        g_assert_cmphex(rd(qts, b + END_H), ==, 0);
        g_assert_cmphex(rd(qts, b + DEF), ==, (eps[e].privid << 8) | 0x4a);
    }
}

/* All 36 workbook registers read TI's reset. */
static void test_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    check_resets(qts);
    qtest_quit(qts);
}

/* Field access: R/W masks, read-only DEF/CH_MODE/ENABLE, END 11:0. */
static void test_fields(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int e = 0; e < G_N_ELEMENTS(eps); e++) {
        uint64_t b = eps[e].base;

        /* everything but LOCK: the R/W fields; DEF (bit 6) reads 0 */
        qtest_writel(qts, b + CTL, 0xffffffef);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x0f3fff2f);
        qtest_writel(qts, b + CTL, 0x0a0a5a0a);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x0a0a5a0a);
        qtest_writel(qts, b + START_L, 0xffffffff);
        g_assert_cmphex(rd(qts, b + START_L), ==, 0xffffffff);
        qtest_writel(qts, b + START_H, 0xffffffff);
        g_assert_cmphex(rd(qts, b + START_H), ==, 0xffff);
        qtest_writel(qts, b + END_L, 0);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0xfff);
        qtest_writel(qts, b + END_L, 0x12345678);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0x12345fff);
        qtest_writel(qts, b + END_H, 0xffffffff);
        g_assert_cmphex(rd(qts, b + END_H), ==, 0xffff);
        /* DEF_CONTROL: DEF 1, CH_MODE 0, ENABLE Ah whatever is written */
        qtest_writel(qts, b + DEF, 0xffffffef);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x0f3fff4a);
        qtest_writel(qts, b + DEF, 0);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x4a);
        /* reserved words inside the endpoint */
        qtest_writel(qts, b + 0x4, 0xffffffff);
        g_assert_cmphex(rd(qts, b + 0x4), ==, 0);
        g_assert_cmphex(rd(qts, b + 0x24), ==, 0);
    }
    /* endpoints are separate */
    g_assert_cmphex(rd(qts, 0x45818000 + START_H), ==, 0xffff);
    qtest_writel(qts, 0x45818400 + START_H, 0x1);
    g_assert_cmphex(rd(qts, 0x45818000 + START_H), ==, 0xffff);
    /* reset (vd2gclk_mod_g_rst_n) */
    qtest_system_reset(qts);
    check_resets(qts);
    qtest_quit(qts);
}

/* LOCK: R/W1TS, freezes its region until reset. */
static void test_lock(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int e = 0; e < G_N_ELEMENTS(eps); e++) {
        uint64_t b = eps[e].base;
        uint32_t id = eps[e].privid << 8;

        /* REGION_0: configure, then lock with the same write */
        qtest_writel(qts, b + START_L, 0x80000000);
        qtest_writel(qts, b + END_L, 0x8000f000);
        qtest_writel(qts, b + CTL, 0x000a3c00 | LOCK | 0xa);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x000a3c1a);
        /* writing 0 does not clear LOCK, nor any other field */
        qtest_writel(qts, b + CTL, 0);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x000a3c1a);
        /* the region's addresses are frozen too */
        qtest_writel(qts, b + START_L, 0x1000);
        qtest_writel(qts, b + START_H, 0x1);
        qtest_writel(qts, b + END_L, 0x2000);
        qtest_writel(qts, b + END_H, 0x1);
        g_assert_cmphex(rd(qts, b + START_L), ==, 0x80000000);
        g_assert_cmphex(rd(qts, b + START_H), ==, 0);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0x8000ffff);
        g_assert_cmphex(rd(qts, b + END_H), ==, 0);
        /* the default region is not locked by REGION_0's LOCK */
        qtest_writel(qts, b + DEF, 0x00201100);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x0020114a);
        /* DEF_CONTROL's own LOCK */
        qtest_writel(qts, b + DEF, LOCK);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x5a);
        qtest_writel(qts, b + DEF, id);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x5a);
    }
    /* only a reset unlocks */
    qtest_system_reset(qts);
    check_resets(qts);
    qtest_writel(qts, 0x45818800 + START_L, 0x1000);
    g_assert_cmphex(rd(qts, 0x45818800 + START_L), ==, 0x1000);
    qtest_quit(qts);
}

/* firewall 1050 (MCU_MSRAM_1MB0, 0x41C00000-0x41CFFFFF) and its logger */
#define FWREG(id, r, w) (0x45000000ULL + (id) * 0x400ULL + (r) * 0x20 + (w) * 4)
#define GLB_MCU         0x45b06000ULL
#define HEADER1         0x28
#define DATA2           0x34
#define DATA3           0x38
#define D2_WRITE        (1u << 13)
#define D2_PRIV         (1u << 9)
#define MSRAM_BUF       0x41c10000ULL
/* MCU ring 100 (MCU_NAVSS0_RINGACC0: CFG 0x28440000, FIFO 0x2B000000) */
#define RING            100
#define RA_CFG          (0x28440000ULL + 0x100ULL * RING)
#define RA_FIFO         (0x2b000000ULL + 0x1000ULL * RING)
#define ISC_RA          0x45818800ULL
#define ELEM            0x1122334455667788ULL

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/*
 * Empty the ring (a write of its base resets it; message mode, 8-byte
 * elements, 4 of them) and MSRAM_BUF, push one element: true if it
 * reached ring memory.
 */
static bool push(QTestState *qts)
{
    qtest_writeq(qts, MSRAM_BUF, 0);
    qtest_writel(qts, RA_CFG + 0x40, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, RA_CFG + 0x44, 0);
    qtest_writel(qts, RA_CFG + 0x48, (1u << 30) | (1u << 24) | 4);
    qtest_writeq(qts, RA_FIFO + 0x200 + 0x1f8, ELEM);
    return qtest_readq(qts, MSRAM_BUF) == ELEM;
}

static void test_rewrite(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t blocked;

    /* control: with 1050 at its boot setting the push lands */
    g_assert_true(push(qts));

    /* 1050 region 1 (all of MCU MSRAM): Priv-ID 0x55 all, nobody else */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x55ffff);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);

    /* the ISC at reset: Priv-ID 0x52, no slot: blocked, code 3 */
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    g_assert_false(push(qts));
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 3u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    3624u << 16 | D2_WRITE | D2_PRIV | 0x52);
    rd(qts, GLB_MCU + DATA3);

    /* DEF_CONTROL PRIV_ID 0x55: the port's writes pass */
    qtest_writel(qts, ISC_RA + DEF, 0x5500);
    g_assert_true(push(qts));

    /* PASS: the Priv-ID the access came with (0x52) is kept */
    qtest_writel(qts, ISC_RA + DEF, 0x205500);
    g_assert_false(push(qts));
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2) & 0xff, ==, 0x52);
    rd(qts, GLB_MCU + DATA3);

    /* REGION_0 over MSRAM_BUF's page wins over DEF_CONTROL (0x52) */
    qtest_writel(qts, ISC_RA + DEF, 0x5200);
    qtest_writel(qts, ISC_RA + START_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, ISC_RA + END_L, (uint32_t)MSRAM_BUF + 0xfff);
    qtest_writel(qts, ISC_RA + CTL, 0x550a);
    g_assert_true(push(qts));
    /* ... only while enabled (ENABLE Ah) and holding the address */
    qtest_writel(qts, ISC_RA + CTL, 0x5505);
    g_assert_false(push(qts));
    rd(qts, GLB_MCU + DATA3);
    qtest_writel(qts, ISC_RA + START_L, (uint32_t)MSRAM_BUF + 0x1000);
    qtest_writel(qts, ISC_RA + END_L, (uint32_t)MSRAM_BUF + 0x1fff);
    qtest_writel(qts, ISC_RA + CTL, 0x550a);
    g_assert_false(push(qts));
    rd(qts, GLB_MCU + DATA3);

    /* slot 0x55 secure supervisor write only: SEC Ah makes it secure */
    qtest_writel(qts, ISC_RA + START_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, ISC_RA + END_L, (uint32_t)MSRAM_BUF + 0xfff);
    qtest_writel(qts, FWREG(1050, 1, 1), 0x550001);
    g_assert_false(push(qts));
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 7u << 16);
    rd(qts, GLB_MCU + DATA3);
    qtest_writel(qts, ISC_RA + CTL, 0x0a550a);
    g_assert_true(push(qts));
    /* NOPRIV 3 clears the priv bit: a supervisor slot no longer fits */
    qtest_writel(qts, ISC_RA + CTL, 0x0c0a550a);
    g_assert_false(push(qts));
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2) & D2_PRIV, ==, 0);
    rd(qts, GLB_MCU + DATA3);
    qtest_quit(qts);
}

/*
 * NONSEC and PRIV (TRM 3.2.3.1): a ring write arrives non-secure and
 * supervisor; NONSEC keeps it non-secure, NOPRIV 1 makes it user and
 * PRIV 2 with NOPRIV 1 keeps a priv bit set (supervisor).
 */
static void test_nonsec_priv(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* 1050 region 1: Priv-ID 0x55 non-secure supervisor write only */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x550100);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);
    qtest_writel(qts, ISC_RA + START_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, ISC_RA + END_L, (uint32_t)MSRAM_BUF + 0xfff);

    /* NONSEC: stays non-secure, the slot fits */
    qtest_writel(qts, ISC_RA + CTL, 0x10550a);
    g_assert_true(push(qts));
    /* NONSEC, secure-only slot: still non-secure, write not allowed */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x550001);
    g_assert_false(push(qts));
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 7u << 16);
    rd(qts, GLB_MCU + DATA3);
    qtest_writel(qts, FWREG(1050, 1, 1), 0x550100);

    /* NOPRIV 1: priv bit 0 cleared, a user write: blocked, PRIV 0 */
    qtest_writel(qts, ISC_RA + CTL, 0x0400550a);
    g_assert_false(push(qts));
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 7u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2) & D2_PRIV, ==, 0);
    rd(qts, GLB_MCU + DATA3);
    /* PRIV 2 sets priv bit 1: supervisor again, the write lands */
    qtest_writel(qts, ISC_RA + CTL, 0x0600550a);
    g_assert_true(push(qts));
    /* the user slot (bit 12) takes the NOPRIV 1 write */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x551000);
    qtest_writel(qts, ISC_RA + CTL, 0x0400550a);
    g_assert_true(push(qts));
    qtest_quit(qts);
}

/*
 * CH_MODE (TRM 3.2.3.1, sheet 184 CONTROL bit 5): REGION_0 matches the
 * channel ID in START_ADDRESS_L 11:0 instead of an address range; a ring
 * memory access carries its ring number.
 */
static void test_ch_mode(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* 1050 region 1 (all of MCU MSRAM): Priv-ID 0x55 all, nobody else */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x55ffff);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);

    /* channel RING, CH_MODE, PRIV_ID 0x55: the ring's write passes */
    qtest_writel(qts, ISC_RA + START_L, RING);
    qtest_writel(qts, ISC_RA + END_L, 0);
    qtest_writel(qts, ISC_RA + CTL, 0x552a);
    g_assert_cmphex(rd(qts, ISC_RA + CTL), ==, 0x552a);
    g_assert_true(push(qts));

    /* another channel: DEF_CONTROL (0x52) applies, blocked */
    qtest_writel(qts, ISC_RA + START_L, RING + 1);
    g_assert_false(push(qts));
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2) & 0xff, ==, 0x52);
    rd(qts, GLB_MCU + DATA3);

    /* the address of the page does not match in channel mode */
    qtest_writel(qts, ISC_RA + START_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, ISC_RA + END_L, (uint32_t)MSRAM_BUF + 0xfff);
    g_assert_false(push(qts));
    rd(qts, GLB_MCU + DATA3);
    /* ... the same range in address mode does */
    qtest_writel(qts, ISC_RA + CTL, 0x550a);
    g_assert_true(push(qts));

    /* channel mode, ENABLE not Ah: no match */
    qtest_writel(qts, ISC_RA + START_L, (uint32_t)MSRAM_BUF | RING);
    qtest_writel(qts, ISC_RA + CTL, 0x5525);
    g_assert_false(push(qts));
    rd(qts, GLB_MCU + DATA3);
    /* enabled: the channel in 11:0 matches, the address bits ignored */
    qtest_writel(qts, ISC_RA + CTL, 0x552a);
    g_assert_true(push(qts));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/modss-isc/resets", test_resets);
    qtest_add_func("/j784s4/modss-isc/fields", test_fields);
    qtest_add_func("/j784s4/modss-isc/lock", test_lock);
    qtest_add_func("/j784s4/modss-isc/rewrite", test_rewrite);
    qtest_add_func("/j784s4/modss-isc/nonsec-priv", test_nonsec_priv);
    qtest_add_func("/j784s4/modss-isc/ch-mode", test_ch_mode);
    return g_test_run();
}
