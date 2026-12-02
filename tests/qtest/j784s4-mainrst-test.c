/*
 * QTest: the J784S4's MAIN-domain reset (TRM SPRUJ52E Table 5-29, 5.3.7.4)
 *
 * A software MAIN power-on reset (CTRLMMR_WKUP_POR_RST_CTRL SW_MAIN_POR =
 * 4'b0110) resets MAIN devices (TIMER0's TLDR back to 0) and
 * keeps MCU/WKUP ones (MCU_TIMER0's TLDR, MCU_ESM0's interrupt
 * enables), sets RESET_SRC_STAT SW_MAIN_POR (write 1 to clear), and
 * POR_RST_ISO_DONE_Z holds a PORz back until it is cleared.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define WKUP_CTRL       0x43000000
#define RESET_SRC_STAT  (WKUP_CTRL + 0x50)
#define POR_RST_CTRL    (WKUP_CTRL + 0x18170)
#define MAIN_WARM_RST   (WKUP_CTRL + 0x18174)
#define RST_STAT        (WKUP_CTRL + 0x18178)
#define TIMER0_TLDR     (0x02400000 + 0x40)
#define MCU_TIMER0_TLDR (0x40400000 + 0x40)
#define MCU_ESM0_EN     (0x40800000 + 0x400 + 0x08) /* group 0 INTR_EN_SET */

static void main_por_once(QTestState *qts)
{
    qtest_writel(qts, POR_RST_CTRL, 0x60000);
    qtest_clock_step(qts, 1000);
}

/*
 * With no -kernel, tiboot3=, tispl= or mcu-r5f=on
 * a MAIN reset says in a -d unimp line that nothing restarts the A72s.
 */
static void test_no_boot_line(void)
{
    g_autofree char *log = NULL, *text = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("mainrst-n8-XXXXXX.log", &log, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off -d unimp -D %s", log);
    main_por_once(qts);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x8);
    qtest_quit(qts);
    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    g_assert_nonnull(strstr(text, "j784s4-evm: the MAIN domain was reset; "
                            "no boot software is modelled to restart the "
                            "A72s"));
}

static void test_sw_main_por(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(qts, RST_STAT), ==, 0x10001);
    g_assert_cmphex(qtest_readl(qts, POR_RST_CTRL), ==, 0xf0000);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    qtest_writel(qts, MCU_TIMER0_TLDR, 0xa5);
    qtest_writel(qts, MCU_ESM0_EN, 0x4);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    main_por_once(qts);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_TLDR), ==, 0xa5);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_EN), ==, 0x4);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x8);
    g_assert_cmphex(qtest_readl(qts, POR_RST_CTRL), ==, 0xf0000);
    qtest_writel(qts, RESET_SRC_STAT, 0x8);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    /* warm reset: SW_MAIN_WARMRST */
    qtest_writel(qts, TIMER0_TLDR, 0x11);
    qtest_writel(qts, MAIN_WARM_RST, 0x60000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x2);
    /* a machine reset clears the cause bits again */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_TLDR), ==, 0);
    qtest_quit(qts);
}

/*
 * Every SoC child the "domain-map" property lists: a resettable register
 * per type (offset from the child's lowest address in the A72's view,
 * found by write/readback),
 * written, then one MAIN reset: MAIN ones read their value from before
 * the write again, MCU/WKUP ones keep the written value.
 */
static const struct {
    const char *type;
    uint64_t off;
    uint32_t val;
    int width;
} regs[] = {
    { "ti-am64-uart", 0x1c, 0x5a, 4 },      /* 16550 SCR (the gap) */
    { "ti-k3-dmtimer-v2", 0x40, 0x5a, 4 },  /* TLDR */
    { "ti-k3-rti", 0x50, 0x5a, 4 },         /* RTICOMP0 */
    { "ti-k3-i2c", 0xac, 0x5a, 2 },         /* I2C_SA */
    { "ti-mcspi", 0x12c, 0x00060010, 4 },   /* CH0CONF */
    { "ti-mailbox", 0x108, 0x1, 4 },        /* IRQENABLE_SET 0 */
    { "ti-k3-gpio", 0x10, 0x0, 4 },         /* DIR01 */
    { "ti-k3-intr", 0x4, 0x5, 4 },          /* MUXCNTL 0 */
    { "ti-k3-mcrc", 0x0, 0x1, 4 },          /* CTRL0 */
    { "ti-k3-gtc", 0x08, 0x2a, 4 },         /* GTC_CFG0 PUSHEVT (lowest) */
    { "generic-sdhci", 0x4, 0x200, 4 },     /* BLKSIZE */
    { "ti-k3-esm", 0x408, 0x4, 4 },         /* INTR_EN_SET group 0 */
    { "arm-gicv3", 0x0, 0x12, 4 },          /* GICD_CTLR */
    { "arm-gicv3-its", 0x80, 0x5000, 4 },   /* GITS_CBASER */
    { "ti-k3-psc", 0xa04, 0x3, 4 },         /* MDCTL 1 */
    { "ti-mcanss", 0x1018, 0x3, 4 },        /* m_can core CCCR (nested) */
    { "ti-k3-dcc", 0x8, 0x5a, 4 },
    { "ti-k3-pbist", 0x180, 0x1, 4 },       /* PACT: gates every other */
    { "ti-k3-lbist", 0x0, 0x5a, 4 },
    { "ti-j7-serdes10g", 0x0, 0x5a, 4 },
    /*
     * lowest: DDRSS0's ss_cfg (0x02980000; the ctrl_mmr_lp4 window below
     * it is an overlay inside CTRL_MMR0, not a range of the DDRSS's in
     * the A72's view). Word 0 is the read-only SS_ID_REV_REG: the bridge's
     * V2A_R1_MAT_REG, 32 bits R/W, reset 0, stored only.
     */
    { "ti-j7-ddrss", 0x24, 0x5a, 4 },
    { "ti-k3-sdhci-phy", 0x100, 0x5a, 4 },
    { "ti-k3-cpsw", 0x4, 0x5a, 4 },
    /* lowest window: main TCHAN cfg (TCQ_0), MCU RFLOW (RFF_0) */
    { "ti-k3-udmap", 0x14, 0x5a, 4 },
    { "ti-k3-pll", 0x10, 0x68ef3490, 4 },   /* LOCKKEY0 */
    { "ti-k3-clec", 0x11000, 0x81010100, 4 }, /* MRR 1 */
    { "ti-k3-cc-cfg", 0x200, 0x3, 4 },      /* CC_CNTRL */
    { "ti-k3-stog", 0x14, 0x5a, 4 },        /* TIMEOUT */
    { "ti-j784s4-dmpac-foco", 0x4, 0x5a, 4 },   /* CH_COUNT_0 */
    { "ti-j784s4-dmpac-hts", 0x54, 0x5a, 4 },   /* HWA0_HOP */
    { "ti-k3-dss", 0x70008, 0x5a, 4 },      /* OVR1 DEFAULT_COLOR */
    /* lowest: CFG, ring 0's RING_BA_LO (both ring accelerators) */
    { "ti-k3-ringacc", 0x40, 0x5a000, 4 },
};

static uint32_t rd(QTestState *qts, uint64_t a, int w)
{
    return w == 2 ? qtest_readw(qts, a) : qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v, int w)
{
    if (w == 2) {
        qtest_writew(qts, a, v);
    } else {
        qtest_writel(qts, a, v);
    }
}

/* HW-VERIFY(ctrl): a MAIN-domain reset (PORz pin, SW_MAIN_POR, SW_MAIN_WARMRST, RESET_REQz) resets exactly the blocks whose addresses are outside TRM Tables 2-2 (MCU) and 2-3 (WKUP) (the warm ones all but the GTC, POR-reset only by Table 5-28, /j784s4-psc-reset/gtc-main-warm): CTRL_MMR0 returns to its reset values while WKUP_CTRL_MMR0, MCU_CTRL_MMR0, MAIN2MCU_LVL_INTRTR0 (0x00a10000) and MAIN2MCU_PLS_INTRTR0 keep theirs; TI: TRM SPRUJ52E Table 5-29 says PORz resets the MAIN domain only; no list of blocks per reset domain is given (the memory map tables are taken as that list); check: JTAG on the MCU R5 with CTRL_MMR0 partition 1 (0x00105008 = 0x68ef3490, 0x0010500c = 0xd172bc5a) and WKUP partition 6 (0x43019008, 0x4301900c, same keys) unlocked: write 0x00104200 = 1 (TIMER0_CTRL), write a mux value to 0x00a10004 and note it, write 0x43018170 = 0x00060000 (SW_MAIN_POR: the A72 side dies), read both: the model is right if 0x00104200 reads 0 and 0x00a10004 kept its value */
static void test_every_device(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off");
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': '/machine/soc', 'property': "
                         "'domain-map' } }");
    g_auto(GStrv) lines = g_strsplit(qdict_get_str(r, "return"), "\n", -1);
    GPtrArray *t = g_ptr_array_new_with_free_func(g_free);
    unsigned main_n = 0, kept_n = 0, untested = 0;

    for (char **l = lines; *l; l++) {
        g_auto(GStrv) f = g_strsplit(*l, " ", -1);
        size_t i;

        if (g_strv_length(f) != 4 || !strcmp(f[0], "soc-region") ||
            strcmp(f[2], "0x0") == 0) {
            continue;
        }
        g_assert_true(!strcmp(f[3], "main") || !strcmp(f[3], "mcu-wkup"));
        /* the names agree: mcu/wkup ones kept, the others MAIN */
        g_assert_cmpint(!strncmp(f[0], "mcu", 3) || !strncmp(f[0], "wkup", 4)
                        || !strcmp(f[0], "dmsc") || !strcmp(f[0], "sec-mgr")
                        /* COMPUTE_CLUSTERHP0_DMSC_BOOT, in the DMSC's map */
                        || !strcmp(f[0], "dmsc-boot")
                        /*
                         * sheet 61's other region, COMPUTE_CLUSTERHP0_
                         * DMSC_PRIVID and the debug config (0x45830000,
                         * 0x45900000): Table 2-1 rows in the same DMSC
                         * window as DMSC_BOOT, kept as it is
                         */
                        || !strcmp(f[0], "cc-privid")
                        || !strcmp(f[0], "ospi0") || !strcmp(f[0], "ospi1")
                        || !strncmp(f[0], "sec-proxy-", 10)
                        /* CBASS_FW registers and loggers, 0x45000000 */
                        || !strcmp(f[0], "fwl")
                        /* the CBASS QoS registers, 0x45d00000-0x45dcffff */
                        || !strncmp(f[0], "cbass-qos-", 10)
                        /* the NAVSS MODSS DMSC-side ISCs, 0x458x0000 */
                        || !strcmp(f[0], "dmsc-isc-modss")
                        /*
                         * the DMPAC SL2 ISCs, 0x45859000: listed kept by
                         * their window; the MAIN reset takes them by hand
                         * (reset source main_srst_mod_g_rst_n), see
                         * j784s4-dmpac-isc-test main-reset
                         */
                        || !strcmp(f[0], "dmpac0-sl2-isc")
                        /* the CBASS ISC registers, 0x45810000-0x458d9fff */
                        || !strcmp(f[0], "cbass-isc")
                        /* MAIN2MCU_LVL/PLS_INTRTR0: MCU domain */
                        || !strncmp(f[0], "main2mcu-", 9),
                        ==, !strcmp(f[3], "mcu-wkup"));
        for (i = 0; i < G_N_ELEMENTS(regs); i++) {
            if (!strcmp(regs[i].type, f[1])) {
                break;
            }
        }
        if (i == G_N_ELEMENTS(regs)) {
            g_test_message("no register for %s (%s)", f[0], f[1]);
            untested++;
            continue;
        }
        {
            uint64_t *e = g_new(uint64_t, 5);
            uint64_t a = g_ascii_strtoull(f[2], NULL, 16) + regs[i].off;

            e[0] = a;
            e[1] = rd(qts, a, regs[i].width);
            wr(qts, a, regs[i].val, regs[i].width);
            e[2] = rd(qts, a, regs[i].width);
            g_assert_cmphex(e[2], !=, e[1]);
            e[3] = !strcmp(f[3], "main");
            e[4] = regs[i].width;
            g_ptr_array_add(t, e);
            if (e[3]) {
                main_n++;
            } else {
                kept_n++;
            }
        }
    }
    qobject_unref(r);
    main_por_once(qts);
    for (guint i = 0; i < t->len; i++) {
        uint64_t *e = t->pdata[i];

        g_assert_cmphex(rd(qts, e[0], e[4]), ==, e[3] ? e[1] : e[2]);
    }
    g_test_message("%u MAIN reset, %u MCU/WKUP kept, %u without register",
                   main_n, kept_n, untested);
    g_assert_cmpuint(main_n, >=, 150);
    g_assert_cmpuint(kept_n, >=, 35);
    g_ptr_array_free(t, true);
    qtest_quit(qts);
}

/* The hwspinlock: a read takes a free lock (0), MAIN reset frees all */
static void test_hwspinlock(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(qts, 0x30e00800), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x30e00800), ==, 1);
    main_por_once(qts);
    g_assert_cmphex(qtest_readl(qts, 0x30e00800), ==, 0);
    qtest_quit(qts);
}

/*
 * The main NAVSS ring accelerator (TISCI 315, TRM Table 2-1 NAVSS0) is a
 * SoC child the domain scan lists as "main", the MCU one (328, Table 2-2)
 * "mcu-wkup", the MCU TRNG (MCU_SA3_SS0_EIP_76) too. A MAIN reset clears
 * main ring 880's configuration, occupancy and index and its ISC
 * RING_CONTROL2 (NAVSS0_UDMASS_RINGACC0_ISC, 0x20 per ring), MCU ring 96
 * keeps all of it.
 */
#define RA_CFG(r)       (0x31080000ULL + 0x100ULL * (r))
#define RA_RT(r)        (0x3c000000ULL + 0x1000ULL * (r))
#define RA_ISC(r)       (0x45870000ULL + 0x20ULL * (r))
#define MCU_RA_CFG(r)   (0x28440000ULL + 0x100ULL * (r))
#define MCU_RA_RT(r)    (0x2b800000ULL + 0x1000ULL * (r))
#define RING_SIZE       0x48    /* ring mode, 8-byte elements, 4 */
#define RING_SIZE_VAL   ((1U << 24) | 4)
#define RT_DB           0x10
#define RT_OCC          0x18
#define RT_INDX         0x1c

static const char *domain_of(char **lines, const char *name,
                             const char *type)
{
    for (char **l = lines; *l; l++) {
        g_auto(GStrv) f = g_strsplit(*l, " ", -1);

        if (g_strv_length(f) == 4 && !strcmp(f[0], name)) {
            g_assert_cmpstr(f[1], ==, type);
            g_assert_cmpstr(f[2], !=, "0x0");
            return strrchr(*l, ' ') + 1;
        }
    }
    g_assert_not_reached();
}

static void test_ringacc(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off");
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': '/machine/soc', 'property': "
                         "'domain-map' } }");
    g_auto(GStrv) lines = g_strsplit(qdict_get_str(r, "return"), "\n", -1);

    g_assert_cmpstr(domain_of(lines, "navss-ringacc", "ti-k3-ringacc"), ==,
                    "main");
    g_assert_cmpstr(domain_of(lines, "mcu-ringacc", "ti-k3-ringacc"), ==,
                    "mcu-wkup");
    g_assert_cmpstr(domain_of(lines, "mcu-sa2ul-trng", "ti-sa2ul-trng"), ==,
                    "mcu-wkup");
    qobject_unref(r);

    qtest_writel(qts, RA_CFG(880) + 0x40, 0x80000000);
    qtest_writel(qts, RA_CFG(880) + RING_SIZE, RING_SIZE_VAL);
    qtest_writel(qts, RA_RT(880) + RT_DB, 3);
    qtest_writel(qts, RA_ISC(880) + 0x4, 0x00010000);
    qtest_writel(qts, MCU_RA_CFG(96) + 0x40, 0x80001000);
    qtest_writel(qts, MCU_RA_CFG(96) + RING_SIZE, RING_SIZE_VAL);
    qtest_writel(qts, MCU_RA_RT(96) + RT_DB, 3);
    g_assert_cmphex(qtest_readl(qts, RA_RT(880) + RT_OCC), ==, 3);
    g_assert_cmphex(qtest_readl(qts, RA_RT(880) + RT_INDX), ==, 3);
    g_assert_cmphex(qtest_readl(qts, RA_ISC(880) + 0x4), ==, 0x00010000);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_RT(96) + RT_OCC), ==, 3);

    main_por_once(qts);
    g_assert_cmphex(qtest_readl(qts, RA_RT(880) + RT_OCC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_RT(880) + RT_INDX), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(880) + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(880) + RING_SIZE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_ISC(880) + 0x4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_RT(96) + RT_OCC), ==, 3);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_RT(96) + RT_INDX), ==, 3);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_CFG(96) + 0x40), ==, 0x80001000);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_CFG(96) + RING_SIZE), ==,
                    RING_SIZE_VAL);
    qtest_quit(qts);
}

/*
 * The PDMAs have no range in the A72's view: the SoC places each by its
 * PSI-L threads (TRM Table 5-71: NAVSS0's MAIN, MCU_NAVSS0's MCU), so
 * domain-map lists every ti-k3-pdma as "main" or, for the mcu-pdma-*
 * ones, "mcu-wkup". A MAIN warm reset then clears PDMA_USART_G0 thread
 * 0x4700's pairing (PEER_THREAD_ID 0x0, ENABLE 0x2: the PDMA's own
 * registers, TRM 10.3.1.3.1), static TR (0x400) and RT_ENABLE (0x408),
 * and the static TR of its thread 0x4701, never enabled (the reset of
 * the PDMA itself: an ENABLE falling would clear the TR as well), and
 * MCU_PDMA_MISC_G2 thread 0x7300 keeps all four. Both are paired by
 * register with rchans of the MAIN UDMAP, as the model has them. The
 * registers through the MAIN PSILCFG proxy (CMDB 0x104: byte enables
 * 31:28 and word; WDATA 0x108; CMDA 0x100: GO 31, READ 30, TIMEOUT 29
 * and thread; RDATA 0x140).
 */
#define PSILCFG     0x31f78000ULL
#define MCU_PSILCFG 0x2a268000ULL

static void psil_wr_at(QTestState *qts, uint64_t px, uint32_t thread,
                       uint32_t word, uint32_t v)
{
    qtest_writel(qts, px + 0x104, (0xfU << 28) | word);
    qtest_writel(qts, px + 0x108, v);
    qtest_writel(qts, px + 0x100, (1U << 31) | thread);
    g_assert_cmphex(qtest_readl(qts, px + 0x100), ==, thread);
}

static uint32_t psil_rd_at(QTestState *qts, uint64_t px, uint32_t thread,
                           uint32_t word)
{
    qtest_writel(qts, px + 0x104, (0xfU << 28) | word);
    qtest_writel(qts, px + 0x100, (3U << 30) | thread);
    g_assert_cmphex(qtest_readl(qts, px + 0x100), ==,
                    (1U << 30) | thread);
    return qtest_readl(qts, px + 0x140);
}

static void psil_wr(QTestState *qts, uint32_t thread, uint32_t word,
                    uint32_t v)
{
    psil_wr_at(qts, PSILCFG, thread, word, v);
}

static uint32_t psil_rd(QTestState *qts, uint32_t thread, uint32_t word)
{
    return psil_rd_at(qts, PSILCFG, thread, word);
}

static void test_pdma(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': '/machine/soc', 'property': "
                         "'domain-map' } }");
    g_auto(GStrv) lines = g_strsplit(qdict_get_str(r, "return"), "\n", -1);
    static const uint32_t th[2] = { 0x4700, 0x7300 };
    static const uint32_t peer[2] = { 0x9005, 0x9007 };
    static const uint32_t word[4] = { 0x0, 0x2, 0x400, 0x408 };
    uint32_t val[2][4];
    unsigned main_n = 0, mcu_n = 0;

    for (char **l = lines; *l; l++) {
        g_auto(GStrv) f = g_strsplit(*l, " ", -1);

        if (g_strv_length(f) != 4 || strcmp(f[1], "ti-k3-pdma")) {
            continue;
        }
        g_assert_cmpstr(f[3], ==, g_str_has_prefix(f[0], "mcu-") ?
                        "mcu-wkup" : "main");
        if (!strcmp(f[3], "main")) {
            main_n++;
        } else {
            mcu_n++;
        }
    }
    qobject_unref(r);
    /* debug0/1, mcasp-g0, spi-g0/g1, usart-g0-g2, mcan; misc-g0-g2, adc */
    g_assert_cmpuint(main_n, ==, 9);
    g_assert_cmpuint(mcu_n, ==, 4);

    for (int i = 0; i < 2; i++) {
        val[i][0] = peer[i];
        val[i][1] = 1U << 31;
        val[i][2] = 0x01000001;         /* STATIC_TR X 1, Y 1 */
        val[i][3] = 1U << 31;           /* RT_ENABLE ENABLE */
        for (int w = 0; w < 4; w++) {
            psil_wr(qts, th[i], word[w], val[i][w]);
        }
        for (int w = 0; w < 4; w++) {
            g_assert_cmphex(psil_rd(qts, th[i], word[w]), ==, val[i][w]);
        }
    }
    psil_wr(qts, 0x4701, 0x400, 0x01000001);
    g_assert_cmphex(psil_rd(qts, 0x4701, 0x400), ==, 0x01000001);
    qtest_writel(qts, MAIN_WARM_RST, 0x60000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x2);
    g_assert_cmphex(psil_rd(qts, 0x4701, 0x400), ==, 0);
    for (int w = 0; w < 4; w++) {
        g_assert_cmphex(psil_rd(qts, th[0], word[w]), ==, 0);
        g_assert_cmphex(psil_rd(qts, th[1], word[w]), ==, val[1][w]);
    }
    qtest_quit(qts);
}

/*
 * The same pairings made from the MCU UDMAP (MCU_NAVSS0_PSILCFG_0, rchan
 * 2's destination thread 0xe002): every PDMA also registers there (one
 * PSI-L thread space, Table 5-71), and the MCU UDMAP keeps its own view
 * of the PDMA threads' PEER_THREAD_ID and ENABLE. A MAIN warm reset
 * leaves the MCU UDMAP but resets PDMA_USART_G0, so its thread 0x4700
 * reads 0 there afterwards too; MCU_PDMA_MISC_G2's 0x7300 keeps both.
 */
static void test_pdma_mcu_udmap(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    static const uint32_t th[2] = { 0x4700, 0x7300 };
    static const uint32_t peer[2] = { 0xe002, 0xe003 };

    for (int i = 0; i < 2; i++) {
        psil_wr_at(qts, MCU_PSILCFG, th[i], 0x0, peer[i]);
        psil_wr_at(qts, MCU_PSILCFG, th[i], 0x2, 1U << 31);
        g_assert_cmphex(psil_rd_at(qts, MCU_PSILCFG, th[i], 0x0), ==,
                        peer[i]);
        g_assert_cmphex(psil_rd_at(qts, MCU_PSILCFG, th[i], 0x2), ==,
                        1U << 31);
    }
    qtest_writel(qts, MAIN_WARM_RST, 0x60000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x2);
    g_assert_cmphex(psil_rd_at(qts, MCU_PSILCFG, th[0], 0x0), ==, 0);
    g_assert_cmphex(psil_rd_at(qts, MCU_PSILCFG, th[0], 0x2), ==, 0);
    g_assert_cmphex(psil_rd_at(qts, MCU_PSILCFG, th[1], 0x0), ==, peer[1]);
    g_assert_cmphex(psil_rd_at(qts, MCU_PSILCFG, th[1], 0x2), ==, 1U << 31);
    qtest_quit(qts);
}

#define MAIN_POR_TO_CTRL (WKUP_CTRL + 0x18104)
#define WKUP_ESM    0x42080000
#define MCU_ESM     0x40800000
#define MAIN_ESM    0x00700000
#define EN          0x08
#define RAW         0x00
#define PIN_EN_SET  0x14
#define INTR_EN_SET 0x08
#define INT_PRIO    0x10
#define GRP(g, r)   (0x400 + (g) * 0x20 + (r))
#define WKUP_I2C0   0x42120000ULL

/* TPS6594 register write over WKUP_I2C0, as j784s4-esm-test does */
static void pmic_write(QTestState *qts, uint8_t reg, uint8_t v)
{
    qtest_writew(qts, WKUP_I2C0 + 0xac, 0x48);
    qtest_writew(qts, WKUP_I2C0 + 0x98, 2);
    qtest_writew(qts, WKUP_I2C0 + 0xa4, 0x8603);
    qtest_writew(qts, WKUP_I2C0 + 0x9c, reg);
    qtest_writew(qts, WKUP_I2C0 + 0x9c, v);
    g_assert_false(qtest_readw(qts, WKUP_I2C0 + 0x24) & 2);
}

/*
 * ESM0 event 690 -> ESM0 pin -> MCU_ESM0 95 -> WKUP_ESM0 63 -> its pin,
 * MCU_SAFETY_ERRORn, and ESM0's pin, SOC_SAFETY_ERRORn -> PMIC-A
 * nERR_SoC; the PMIC's ESM_SOC started, as /j784s4-esm/rti-pmic-reset
 * starts ESM_MCU (whose ESM_MCU_RST pulls nRSTOUT too: a whole reset).
 */
static QTestState *pmic_chain(const char *extra)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off%s", extra);

    qtest_writew(qts, WKUP_I2C0 + 0x10, 2);
    (void)qtest_readw(qts, WKUP_I2C0 + 0x90);
    qtest_writel(qts, MAIN_ESM + GRP(21, PIN_EN_SET), 1u << 18);
    qtest_writel(qts, MAIN_ESM + GRP(21, INTR_EN_SET), 1u << 18);
    qtest_writel(qts, MAIN_ESM + GRP(21, INT_PRIO), 1u << 18);
    qtest_writel(qts, MCU_ESM + GRP(2, PIN_EN_SET), 1u << 31);
    qtest_writel(qts, WKUP_ESM + GRP(1, PIN_EN_SET), 1u << 31);
    qtest_writel(qts, MAIN_ESM + EN, 0xf);
    qtest_writel(qts, MCU_ESM + EN, 0xf);
    qtest_writel(qts, WKUP_ESM + EN, 0xf);
    pmic_write(qts, 0x6c, 0x3f);
    pmic_write(qts, 0x9b, 0x60);    /* ESM_SOC_MODE_CFG, as ESM_MCU's */
    pmic_write(qts, 0x59, 0x07);
    pmic_write(qts, 0x98, 0x01);    /* ESM_SOC_START; ESM_MCU not started */
    return qts;
}

static void inject690(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc/esm0', 'property': "
                         "'inject-event', 'value': 690 } }");

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/* The whole path: an ESM0 error reaches the PMIC, nRSTOUT_SOC, MAIN only */
static void test_pmic_path(void)
{
    QTestState *qts = pmic_chain("");

    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    qtest_writel(qts, MCU_TIMER0_TLDR, 0xa5);
    inject690(qts);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_TLDR), ==, 0xa5);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x800);
    /* the MCU side saw the fault: MCU_ESM0 95, WKUP_ESM0 63 kept */
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(2, RAW)), ==, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(1, RAW)), ==, 1u << 31);
    /* the MAIN ESM0 itself was reset */
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(21, RAW)), ==, 0);
    qtest_quit(qts);
}

/*
 * pmic-esm-pins=off (a TDA4VP88 board where MCU_SAFETY_ERRORn and
 * SOC_SAFETY_ERRORn have no consumer): the same ESM0 error
 * with PMIC-A's ESM_SOC started drives both error pins low (PIN_STS VAL 0
 * on ESM0 and WKUP_ESM0) and resets nothing: no nRSTOUT_SOC, no MAIN reset.
 */
#define PIN_STS     0x44
static void test_pmic_esm_pins_off(void)
{
    QTestState *qts = pmic_chain(",pmic-esm-pins=off");
    uint32_t src = qtest_readl(qts, RESET_SRC_STAT);

    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS) & 1, ==, 1);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    qtest_writel(qts, MCU_TIMER0_TLDR, 0xa5);
    inject690(qts);
    qtest_clock_step(qts, 1000 * 1000);
    /* both pins low: the SoC still signals the error */
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS) & 1, ==, 0);
    /* nothing reset: MAIN devices and ESM0 keep their state */
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_TLDR), ==, 0xa5);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, src);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(21, RAW)), ==, 1u << 18);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(1, RAW)), ==, 1u << 31);
    qtest_quit(qts);
}

/*
 * POR_RST_ISO_DONE_Z set: the PORz waits until software clears it, or
 * MAIN_POR_TO_CTRL's timeout (n * 100 us) raises PORZ_TIMEOUT (WKUP_ESM0
 * event 17) and propagates it.
 */
/* HW-VERIFY(ctrl): MAIN_PORZ_LATCHED (MCU_R5FSS0 VIM input 120) is a level that rises at the PORz pin event and falls by itself when the reset reaches the MAIN domain; PORZ_TIMEOUT (WKUP_ESM0 level event 17) rises when MAIN_POR_TO_CTRL's timeout runs out and falls at that same moment; TI: TRM SPRUJ52E 5.3.7.4 step 1 says the reset hardware latches the PORz low level and interrupts WKUP_DMSC0 and the MCU, and the appendix names the two lines; no clear register or release rule is given (sheet 76 searched for PORZ and LATCH); check: JTAG on MCU R5FSS0 core 0 with 0x43018170 = 0x000f0001 (POR_RST_ISO_DONE_Z) and 0x43018104 = 5: pulse PORz low; after the MAIN reset is over write 0x01000000 to 0x40f80464 (the core's VIM status of inputs 96-127, write 1 to clear bit 24) and 0x00020000 to 0x42080404 (WKUP_ESM0 status of events 0-31), then read the raw status words 0x40f80460 and 0x42080400: the model is right if bit 24 and bit 17 stay 0 (a line still high sets them again) */
static void test_iso_hold(void)
{
    QTestState *qts = pmic_chain("");

    qtest_writel(qts, POR_RST_CTRL, 0xf0001);
    qtest_writel(qts, MAIN_POR_TO_CTRL, 5);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    inject690(qts);
    qtest_clock_step(qts, 100 * 1000);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    qtest_writel(qts, POR_RST_CTRL, 0xf0000);   /* isolation done */
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x800);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) & (1u << 17),
                    ==, 0);
    qtest_quit(qts);

    /* not cleared: the timeout, 2 x 100 us */
    qts = pmic_chain("");
    qtest_writel(qts, POR_RST_CTRL, 0xf0001);
    qtest_writel(qts, MAIN_POR_TO_CTRL, 2);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    inject690(qts);
    qtest_clock_step(qts, 150 * 1000);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    qtest_clock_step(qts, 100 * 1000);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) & (1u << 17),
                    ==, 1u << 17);
    qtest_quit(qts);
}

/*
 * A machine reset (QMP system_reset: MCU_PORz) takes a MAIN reset that
 * POR_RST_ISO_DONE_Z still holds (TRM SPRUJ52E 5.3.7.2 step 1, 5.3.7.3:
 * the MAIN domain is reset with the device at once): no second MAIN
 * reset when the hold's timeout would have run out. TIMER0's TLDR
 * written after the machine reset stays, RESET_SRC_STAT gets no
 * SW_MAIN_POR (bit 3), WKUP_ESM0 event 17 (PORZ_TIMEOUT) stays 0.
 */
static void test_held_machine_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, POR_RST_CTRL, 0xf0001);
    qtest_writel(qts, MAIN_POR_TO_CTRL, 5);
    qtest_writel(qts, POR_RST_CTRL, 0x60001);
    qtest_clock_step(qts, 100 * 1000);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT) & 0x8, ==, 0);
    qtest_system_reset(qts);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT) & 0x8, ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) & (1u << 17),
                    ==, 0);
    qtest_quit(qts);
}

/*
 * The -kernel path after a MAIN reset: with the default
 * main-reset-kernel=halt the kernel's image in DDR is left as the guest
 * changed it (the A72s stay off, a warn_report on stderr); with restart
 * QEMU writes the kernel loader's images again before restarting them.
 * A raw image without the arm64 header loads at DDR + 0x80000.
 * A -device loader blob in DDR (no cpu-num) is not the kernel loader's
 * and is never written again: the MCU R5 may be
 * using it.
 */
static void kernel_reset_one(const char *mode, bool reloaded)
{
    g_autofree char *path = NULL;
    uint32_t img[64];
    int fd = g_file_open_tmp("j784s4-mainrst-XXXXXX", &path, NULL);
    QTestState *qts;
    const uint64_t at = 0x80080000ULL;
    const uint64_t blob = 0x90000000ULL;

    g_assert(fd >= 0);
    for (int i = 0; i < ARRAY_SIZE(img); i++) {
        img[i] = cpu_to_le32(0x5a000000u | i);
    }
    g_assert(write(fd, img, sizeof(img)) == sizeof(img));
    close(fd);
    qts = qtest_initf("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off,bare-kernel=on,"
                      "main-reset-kernel=%s -kernel %s "
                      "-device loader,file=%s,addr=0x%" PRIx64
                      ",force-raw=on", mode, path, path, blob);
    g_assert_cmphex(qtest_readl(qts, at + 4), ==, 0x5a000001);
    g_assert_cmphex(qtest_readl(qts, blob + 4), ==, 0x5a000001);
    qtest_writel(qts, at + 4, 0xdead);
    qtest_writel(qts, blob + 4, 0xbeef);
    main_por_once(qts);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0x8);
    g_assert_cmphex(qtest_readl(qts, at + 4), ==,
                    reloaded ? 0x5a000001 : 0xdead);
    g_assert_cmphex(qtest_readl(qts, at + 8), ==, 0x5a000002);
    g_assert_cmphex(qtest_readl(qts, blob + 4), ==, 0xbeef);
    g_assert_cmphex(qtest_readl(qts, blob + 8), ==, 0x5a000002);
    qtest_quit(qts);
    unlink(path);
}

static void test_kernel_halt(void)
{
    kernel_reset_one("halt", false);
}

static void test_kernel_restart(void)
{
    kernel_reset_one("restart", true);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mainrst/sw-main-por", test_sw_main_por);
    qtest_add_func("/j784s4-mainrst/no-boot-line", test_no_boot_line);
    qtest_add_func("/j784s4-mainrst/every-device", test_every_device);
    qtest_add_func("/j784s4-mainrst/hwspinlock", test_hwspinlock);
    qtest_add_func("/j784s4-mainrst/ringacc", test_ringacc);
    qtest_add_func("/j784s4-mainrst/pdma", test_pdma);
    qtest_add_func("/j784s4-mainrst/pdma-mcu-udmap", test_pdma_mcu_udmap);
    qtest_add_func("/j784s4-mainrst/pmic-path", test_pmic_path);
    qtest_add_func("/j784s4-mainrst/pmic-esm-pins-off",
                   test_pmic_esm_pins_off);
    qtest_add_func("/j784s4-mainrst/iso-hold", test_iso_hold);
    qtest_add_func("/j784s4-mainrst/held-machine-reset",
                   test_held_machine_reset);
    qtest_add_func("/j784s4-mainrst/kernel-halt", test_kernel_halt);
    qtest_add_func("/j784s4-mainrst/kernel-restart", test_kernel_restart);
    return g_test_run();
}
