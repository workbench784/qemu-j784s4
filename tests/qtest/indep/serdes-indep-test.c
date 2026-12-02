/*
 * Independent tests of the J784S4 SERDES instances (SERDES0/1/2/4: WIZ
 * wrapper WIZ16B8M4CT3 with its Cadence Torrent PHY) and of the lane
 * function / reference clock selection in CTRL_MMR0.
 *
 * Written from TI's documents only (never from the model's code):
 *   - SPRUJ52E (J784S4 TRM) section 12.2.5 "Serializer/Deserializer (SerDes)",
 *     Tables 12-194..12-201; section 5.2 (LPSC_SERDES_n)
 *   - SPRUJ52E register workbook, sheets 250_wiz16b8m4ct3_0 (bases
 *     0x05060000, 0x05070000, 0x05020000, 0x05050000) and 76_CTRL_MMR0
 *   - SPRUJ52E interrupt appendix: WIZ16B8M4CT3_n_PHY_PWR_TIMEOUT_LVL ->
 *     ESM0 level events 156..159 (no GIC line)
 *   - third reading, TI Linux 11.02.18: drivers/phy/ti/phy-j721e-wiz.c,
 *     drivers/phy/cadence/phy-cadence-torrent.c,
 *     arch/arm64/boot/dts/ti/k3-j784s4-j742s2-main-common.dtsi
 *
 * The register table serdes-indep-regs.h is generated from the workbook by
 * gen-serdes-indep-regs.py.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "serdes-indep-regs.h"

#define NWIZ 4
static const uint64_t wiz_base[NWIZ] = {
    0x05060000, 0x05070000, 0x05020000, 0x05050000
};
static const int wiz_id[NWIZ] = { 0, 1, 2, 4 };
/* CTRL_MMR0 SERDESn_LN0_CTRL (sheet 76_CTRL_MMR0), lane x at + 4 * x */
static const uint64_t ln_ctrl[NWIZ] = {
    0x00104080, 0x00104090, 0x001040a0, 0x001040c0
};
/* CTRL_MMR0 SERDESn_CLKSEL */
static const uint64_t clksel[NWIZ] = {
    0x00108400, 0x00108410, 0x00108420, 0x00108440
};
/* CTRL_MMR0 SERDESn_CTRL (RET_EN) */
static const uint64_t ser_ctrl[NWIZ] = {
    0x001040e0, 0x001040e4, 0x001040e8, 0x001040f0
};

#define CTRL_MMR0       0x00100000ull
#define KICK0(part)     (CTRL_MMR0 + (part) * 0x4000 + 0x1008)
#define KICK1(part)     (CTRL_MMR0 + (part) * 0x4000 + 0x100c)
#define KICK0_KEY       0x68ef3490u
#define KICK1_KEY       0xd172bc5au

/* WIZ_CONFIG (workbook 400h..5FCh) */
#define MOD_VER         0x400
#define SERDES_CTRL     0x404
#define  POR_EN         (1u << 31)
#define SERDES_TOP_CTRL 0x408
#define SERDES_RST      0x40c
#define  PHY_RESET_N    (1u << 31)
#define  PHY_EN_REFCLK  (1u << 30)
#define  RST_PROTECTED  0x3bc00000u /* 29:28, 27, 25:24, 23:22 */
#define SERDES_TYPEC    0x410
#define IRQ_RAW         0x440
#define IRQ_STS         0x444
#define IRQ_EN_SET      0x448
#define IRQ_EN_CLR      0x44c
#define LANECTL(n)      (0x480 + 0x40 * (n))
#define  P_ENABLE       (1u << 31)
#define  P_ALIGN        (1u << 29)
#define  P_RAW_AUTO     (1u << 28)
#define LANEDIV(n)      (0x484 + 0x40 * (n))
#define LANALIGN(n)     (0x488 + 0x40 * (n))
#define LANESTS(n)      (0x48c + 0x40 * (n))
#define DTB_MUX_SEL     0x5f8
#define DIAG_TEST       0x5fc

/* Torrent, 16-bit registers at (reg << 1) (phy-cadence-torrent.c l.485-497,
 * reg_offset_shift 1 for TI); the workbook shows them in 32-bit pairs. */
#define PHY_STATE_CHG_TIMEOUT 0xc014
#define PHY_REFCLK_DET_THRES  0xc020
#define PHY_PCS_LANE(n)       (0xd000 + 0x200 * (n)) /* torrent l.52-54 */
#define  ISO_LINK_CTRL16      0x16    /* PHY_PCS_ISO_LINK_CTRL, reg 0x0B */
#define  INTERRUPT_STS        0x24
#define PHY_PMA_CMN_CTRL1     0xe000  /* [0] cmn_ready */
#define PHY_PMA_CMN_CTRL2     0xe002  /* [0]/[1] pllN_ready [2]/[3] disabled */
#define PHY_PMA_PLL_RAW_CTRL  0xe006

/* ESM0_CFG: raw status of event group j at 0x400 + j * 0x20 (W1C) */
#define ESM0            0x00700000ull
#define ESM_RAW(ev)     (ESM0 + 0x400 + ((ev) / 32) * 0x20)
#define ESM_BIT(ev)     (1u << ((ev) % 32))
#define ESM_EV_WIZ(i)   (156 + (i))

/* PSC0 (TRM 5.2): LPSC_SERDES_0 = 64 in PD_SERDES_0 = 5 */
#define PSC0            0x00400000ull
#define PSC_PTCMD       0x120
#define PSC_PTSTAT      0x128
#define PSC_PDSTAT(n)   (0x200 + 4 * (n))
#define PSC_PDCTL(n)    (0x300 + 4 * (n))
#define PSC_MDSTAT(n)   (0x800 + 4 * (n))
#define PSC_MDCTL(n)    (0xa00 + 4 * (n))

static int fails;

#define EXPECT(cond, ...)                                   \
    do {                                                    \
        if (!(cond)) {                                      \
            if (fails++ < 25) {                             \
                g_test_message("FAIL " __VA_ARGS__);        \
            }                                               \
        }                                                   \
    } while (0)

static void finish(QTestState *qts)
{
    qtest_quit(qts);
    if (fails) {
        g_test_message("%d check(s) failed", fails);
        g_test_fail();
    }
    fails = 0;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    fails = 0;
    /* CTRL_MMR0 partitions 1 (4000h) and 2 (8000h) unlocked (TRM 5.1) */
    for (int p = 1; p <= 2; p++) {
        qtest_writel(qts, KICK0(p), KICK0_KEY);
        qtest_writel(qts, KICK1(p), KICK1_KEY);
    }
    return qts;
}

static uint32_t rd(QTestState *qts, int i, uint32_t off)
{
    return qtest_readl(qts, wiz_base[i] + off);
}

static void wr(QTestState *qts, int i, uint32_t off, uint32_t v)
{
    qtest_writel(qts, wiz_base[i] + off, v);
}

static uint16_t rd16(QTestState *qts, int i, uint32_t off)
{
    return qtest_readw(qts, wiz_base[i] + off);
}

static void wr16(QTestState *qts, int i, uint32_t off, uint16_t v)
{
    qtest_writew(qts, wiz_base[i] + off, v);
}

static bool esm_event(QTestState *qts, int ev)
{
    /*
     * ESM_CFG_ERR_GRP_STS_j (404h + j * 20h) is W1C, ERR_GRP_RAW_j (400h +
     * j * 20h) the raw status (sheet 115_ESM0).
     * HW-VERIFY(serdes): after the W1C of an ESM0 group status bit the raw bit reads 1 again while the level event input is still high and 0 when it is low; TI: sheet 115_ESM0 ERR_GRP_RAW_j "raw status/set", ERR_GRP_STS_j "masked status/clear", re-latching of a level input silent; check: raise WIZ IRQSTATUS_RAW_SYS bit 0 with its enable (0x05060440h, 0x05060448h), write 10000000h to 0x00700484h, read 0x00700480h bit 28 = 1; clear 0x05060444h, write 0x00700484h again, read bit 28 = 0
     */
    qtest_writel(qts, ESM_RAW(ev) + 4, ESM_BIT(ev));
    return qtest_readl(qts, ESM_RAW(ev)) & ESM_BIT(ev);
}

static bool is_lane_reg(const SdReg *r)
{
    return g_str_has_suffix(r->name, "_j");
}

/* registers with their own cases, left out of the generic write sweeps */
static bool special(const SdReg *r)
{
    switch (r->off) {
    case SERDES_CTRL:   /* POR_EN: accesses ignored, B5 */
    case SERDES_RST:    /* PHY reset and write protection */
    case IRQ_RAW:
    case IRQ_STS:
    case IRQ_EN_SET:
    case IRQ_EN_CLR:
    case 0xd024:        /* PHY_INTERRUPT_STS: cleared on read, B17 */
    case 0xe01c:        /* PHY_PMA_ISOLATION_CTRL: switches who drives the PHY */
        return true;
    }
    return false;
}

/*
 * reset values of every register of sheet 250_wiz16b8m4ct3_0, all four
 * instances (lane registers "_j": lane 0, at the workbook's offset).
 */
static void test_reset_values(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        for (size_t k = 0; k < G_N_ELEMENTS(wiz_regs); k++) {
            const SdReg *r = &wiz_regs[k];
            uint32_t v = rd(qts, i, r->off);

            EXPECT((v & ~r->x) == (r->reset & ~r->x),
                   "SERDES%d %s (0x%x) resets to 0x%08x, read 0x%08x",
                   wiz_id[i], r->name, r->off, r->reset, v);
        }
    }
    finish(qts);
}

/* WIZ_CONFIG_MOD_VER fields (sheet 250, 400h) */
static void test_mod_ver(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        uint32_t v = rd(qts, i, MOD_VER);

        g_assert_cmphex(v >> 30, ==, 1);                /* SCHEME */
        g_assert_cmphex((v >> 28) & 3, ==, 2);          /* BU */
        g_assert_cmphex((v >> 16) & 0xfff, ==, 0x98a);  /* MODULE_ID */
        g_assert_cmphex((v >> 11) & 0x1f, ==, 7);       /* RTL_VERSION */
        g_assert_cmphex(v & 0x3f, ==, 3);               /* MINOR_REVISION */
        wr(qts, i, MOD_VER, ~v);
        g_assert_cmphex(rd(qts, i, MOD_VER), ==, v);
    }
    finish(qts);
}

/*
 * every R/W field of the sheet stores what is written, every R field is
 * unchanged by a write (PHY held in reset: SERDES_RST.PHY_RESET_N = 0, the
 * APB registers stay accessible per the PHY_RESET_N description).
 */
static void test_rw_sweep(void)
{
    static const uint32_t pat[] = { 0xaaaaaaaa, 0x55555555 };
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        for (size_t k = 0; k < G_N_ELEMENTS(wiz_regs); k++) {
            const SdReg *r = &wiz_regs[k];
            uint32_t before, v;

            if (special(r) || !r->rw) {
                continue;
            }
            before = rd(qts, i, r->off);
            for (int p = 0; p < 2; p++) {
                uint32_t w = (before & ~r->rw) | (pat[p] & r->rw);

                wr(qts, i, r->off, w);
                v = rd(qts, i, r->off);
                EXPECT((v & r->rw) == (pat[p] & r->rw),
                       "SERDES%d %s (0x%x) R/W bits 0x%08x: wrote 0x%08x, "
                       "read 0x%08x", wiz_id[i], r->name, r->off, r->rw, w, v);
                /*
                 * 80h/8Ch: the R bits are the power island acknowledges,
                 * which follow the override bits written here ("as a
                 * function of the power island controller input override
                 * enable bit in this register").
                 */
                EXPECT(r->off == 0x80 || r->off == 0x8c ||
                       (v & r->ro) == (before & r->ro),
                       "SERDES%d %s (0x%x) R bits 0x%08x changed by a write: "
                       "0x%08x -> 0x%08x", wiz_id[i], r->name, r->off, r->ro,
                       before, v);
            }
            wr(qts, i, r->off, before);
            v = rd(qts, i, r->off);
            EXPECT(v == before, "SERDES%d %s (0x%x) restore: 0x%08x != 0x%08x",
                   wiz_id[i], r->name, r->off, v, before);
        }
    }
    finish(qts);
}

/* registers with only R fields (and reserved bits) ignore writes */
static void test_ro_registers(void)
{
    QTestState *qts = start();
    int n = 0;

    for (int i = 0; i < NWIZ; i++) {
        for (size_t k = 0; k < G_N_ELEMENTS(wiz_regs); k++) {
            const SdReg *r = &wiz_regs[k];
            uint32_t before, v;

            if (r->rw || r->w1c || r->w1s || r->wo || !r->ro) {
                continue;
            }
            n++;
            before = rd(qts, i, r->off);
            wr(qts, i, r->off, ~before);
            v = rd(qts, i, r->off);
            EXPECT((v & r->ro) == (before & r->ro),
                   "SERDES%d %s (0x%x) read-only, 0x%08x -> 0x%08x",
                   wiz_id[i], r->name, r->off, before, v);
        }
    }
    g_assert_cmpint(n, >, 0);
    finish(qts);
}

/* WIZ_CONFIG_DIAG_TEST: every data bit can be written and read back */
static void test_diag_test(void)
{
    static const uint32_t pat[] = {
        0xffffffff, 0x00000000, 0xa5a5a5a5, 0x5a5a5a5a, 0x00000001, 0x80000000
    };
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        for (size_t p = 0; p < G_N_ELEMENTS(pat); p++) {
            wr(qts, i, DIAG_TEST, pat[p]);
            g_assert_cmphex(rd(qts, i, DIAG_TEST), ==, pat[p]);
        }
        /* each instance has its own register */
        wr(qts, i, DIAG_TEST, 0x1000 + i);
    }
    for (int i = 0; i < NWIZ; i++) {
        g_assert_cmphex(rd(qts, i, DIAG_TEST), ==, 0x1000 + i);
    }
    finish(qts);
}

/*
 * SERDES_CTRL.POR_EN holds the SERDES in reset, and accesses to its
 * registers have no effect while it does.  phy-j721e-wiz.c
 * wiz_reset() (l.399-413) pulses it for 1 ms before every configuration.
 * HW-VERIFY(serdes): while POR_EN = 1 a write to a Torrent register is dropped and after POR_EN = 0 the Torrent registers hold their reset values; TI: sheet 250 404h, POR_EN holds the SERDES in reset and its register accesses have no effect; it does not say which registers reset; check: write 0x0506C014h (16 bit) = 1234h, 0x05060404h = 80000000h, write 0x0506C014h = 5678h, 0x05060404h = 0, read 0x0506C014h = 30D4h
 */
static void test_por_en(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        wr16(qts, i, PHY_STATE_CHG_TIMEOUT, 0x1234);
        g_assert_cmphex(rd16(qts, i, PHY_STATE_CHG_TIMEOUT), ==, 0x1234);

        wr(qts, i, SERDES_CTRL, POR_EN);
        g_assert_cmphex(rd(qts, i, SERDES_CTRL), ==, POR_EN);
        /* a write to a SERDES (Torrent) register is ignored now */
        wr16(qts, i, PHY_STATE_CHG_TIMEOUT, 0x5678);
        qtest_clock_step(qts, 1000000);
        /* the wrapper's own registers stay usable (POR_EN is one of them) */
        wr(qts, i, DIAG_TEST, 0xcafe0000 + i);
        g_assert_cmphex(rd(qts, i, DIAG_TEST), ==, 0xcafe0000 + i);

        wr(qts, i, SERDES_CTRL, 0);
        g_assert_cmphex(rd(qts, i, SERDES_CTRL), ==, 0);
        EXPECT(rd16(qts, i, PHY_STATE_CHG_TIMEOUT) != 0x5678,
               "SERDES%d: write under POR_EN was not ignored", wiz_id[i]);
        /* the SERDES was in its reset state: reset value again (30D4h) */
        EXPECT(rd16(qts, i, PHY_STATE_CHG_TIMEOUT) == 0x30d4,
               "SERDES%d: PHY_STATE_CHG_TIMEOUT 0x%04x after POR_EN pulse, "
               "reset value is 0x30d4", wiz_id[i],
               rd16(qts, i, PHY_STATE_CHG_TIMEOUT));
        /* and it is writable again */
        wr16(qts, i, PHY_STATE_CHG_TIMEOUT, 0x4321);
        EXPECT(rd16(qts, i, PHY_STATE_CHG_TIMEOUT) == 0x4321,
               "SERDES%d: not writable after POR_EN cleared", wiz_id[i]);
    }
    finish(qts);
}

/*
 * SERDES_RST PLL0_REFCLK_SEL, REFCLK_TERM_DIS, REFCLK_DIG_SEL and
 * PLL1_REFCLK_SEL cannot be written while phy_reset_n is 1; PHY_EN_REFCLK
 * can.
 */
static void test_rst_write_protect(void)
{
    QTestState *qts;

    qts = start();

    for (int i = 0; i < NWIZ; i++) {
        uint32_t v;

        /* PHY in reset: the fields take any value */
        wr(qts, i, SERDES_RST, RST_PROTECTED);
        g_assert_cmphex(rd(qts, i, SERDES_RST), ==, RST_PROTECTED);
        wr(qts, i, SERDES_RST, 0x22800000); /* PLL0 = PLL1 = DIG = core_ref_clk */
        g_assert_cmphex(rd(qts, i, SERDES_RST), ==, 0x22800000);

        /* release the PHY, same field values */
        wr(qts, i, SERDES_RST, PHY_RESET_N | 0x22800000);
        g_assert_cmphex(rd(qts, i, SERDES_RST), ==, PHY_RESET_N | 0x22800000);

        /* now the four fields are write protected */
        wr(qts, i, SERDES_RST, PHY_RESET_N | RST_PROTECTED);
        v = rd(qts, i, SERDES_RST);
        EXPECT(v == (PHY_RESET_N | 0x22800000),
               "SERDES%d SERDES_RST 0x%08x: protected fields changed while "
               "PHY_RESET_N = 1", wiz_id[i], v);
        wr(qts, i, SERDES_RST, PHY_RESET_N);
        v = rd(qts, i, SERDES_RST);
        EXPECT(v == (PHY_RESET_N | 0x22800000),
               "SERDES%d SERDES_RST 0x%08x: protected fields cleared while "
               "PHY_RESET_N = 1", wiz_id[i], v);

        /* PHY_EN_REFCLK is not protected (used in L1.x entry/exit) */
        wr(qts, i, SERDES_RST, PHY_RESET_N | PHY_EN_REFCLK | 0x22800000);
        v = rd(qts, i, SERDES_RST);
        EXPECT(v == (PHY_RESET_N | PHY_EN_REFCLK | 0x22800000),
               "SERDES%d SERDES_RST 0x%08x: PHY_EN_REFCLK not set", wiz_id[i], v);

        /* back in reset: writable again */
        wr(qts, i, SERDES_RST, 0x22800000);
        wr(qts, i, SERDES_RST, 0);
        EXPECT(rd(qts, i, SERDES_RST) == 0,
               "SERDES%d SERDES_RST 0x%08x after reset asserted and fields "
               "cleared", wiz_id[i], rd(qts, i, SERDES_RST));
    }
    finish(qts);
}

/* the bring-up of phy-j721e-wiz.c wiz_init() + wiz_phy_reset_deassert() */
static void bringup(QTestState *qts, int i, int lanes)
{
    /* wiz_reset(), l.399-413 */
    wr(qts, i, SERDES_CTRL, POR_EN);
    qtest_clock_step(qts, 1000000);
    wr(qts, i, SERDES_CTRL, 0);
    /* wiz_clock_init(): 100 MHz core_ref_clk, digital divider /4 (reset) */
    wr(qts, i, SERDES_TOP_CTRL, 0x08000000 | (1u << 28) | (1u << 20));
    /* refclk muxes: PLL0, PLL1 and REFCLK_DIG from core_ref_clk */
    wr(qts, i, SERDES_RST, 0x22800000);
    for (int l = 0; l < lanes; l++) {
        /* wiz_init_raw_interface(): p_align, p_raw_auto_start (l.468-485) */
        wr(qts, i, LANECTL(l), P_ALIGN | P_RAW_AUTO);
    }
    /* link reset deassert: p_enable = P_ENABLE (l.1307), then the PHY reset */
    for (int l = 0; l < lanes; l++) {
        wr(qts, i, LANECTL(l), P_ENABLE | P_ALIGN | P_RAW_AUTO);
    }
    wr(qts, i, SERDES_RST, PHY_RESET_N | 0x22800000);
}

/*
 * cmn_ready (PHY_PMA_CMN_CTRL1[0], the cmn_ready pin as it is now)
 * is 0 while the PHY is in reset and 1 after the start-up that follows the
 * release of PHY_RESET_N; phy-cadence-torrent.c cdns_torrent_phy_on()
 * (l.1663-1673) waits at most PLL_LOCK_TIMEOUT (100 ms) for it.  Driving
 * PHY_RESET_N low again resets the PHY's logic, but not its APB registers.
 * HW-VERIFY(serdes): cmn_ready (0x0506E000h bit 0) rises within 100 ms of PHY_RESET_N = 1 with the lanes enabled and a core_ref_clk selected, and falls when PHY_RESET_N = 0; TI: sheet 250 E000h, the bit shows cmn_ready as it is now; timing from Linux PLL_LOCK_TIMEOUT; check: the bringup() writes on SERDES0, poll 0x0506E000h bit 0; then 0x0506040Ch = 22800000h and read it 0
 */
static void test_cmn_ready(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        uint16_t c1;

        g_assert_cmphex(rd16(qts, i, PHY_PMA_CMN_CTRL1) & 1, ==, 0);
        /* configuring without releasing the reset does not start the PHY */
        wr(qts, i, SERDES_RST, 0x22800000);
        wr(qts, i, LANECTL(0), P_ENABLE | P_ALIGN | P_RAW_AUTO);
        qtest_clock_step(qts, 100 * 1000000ll);
        EXPECT((rd16(qts, i, PHY_PMA_CMN_CTRL1) & 1) == 0,
               "SERDES%d cmn_ready set with PHY_RESET_N = 0", wiz_id[i]);

        bringup(qts, i, 4);
        wr16(qts, i, PHY_STATE_CHG_TIMEOUT, 0x2222); /* an APB register */
        qtest_clock_step(qts, 100 * 1000000ll);
        c1 = rd16(qts, i, PHY_PMA_CMN_CTRL1);
        EXPECT(c1 & 1, "SERDES%d cmn_ready not set 100 ms after the reset "
               "release (PHY_PMA_CMN_CTRL1 0x%04x)", wiz_id[i], c1);
        /* the same bit in the workbook's 32-bit view of E000h */
        EXPECT(rd(qts, i, PHY_PMA_CMN_CTRL1) & 1,
               "SERDES%d cmn_ready not in the 32-bit read", wiz_id[i]);
        /* cmn_ready is a status: a write does not clear it */
        wr16(qts, i, PHY_PMA_CMN_CTRL1, 0);
        EXPECT(rd16(qts, i, PHY_PMA_CMN_CTRL1) & 1,
               "SERDES%d cmn_ready cleared by a write", wiz_id[i]);

        /* PHY reset asserted: status back to reset, APB registers kept */
        wr(qts, i, SERDES_RST, 0x22800000);
        qtest_clock_step(qts, 1000000);
        EXPECT((rd16(qts, i, PHY_PMA_CMN_CTRL1) & 1) == 0,
               "SERDES%d cmn_ready still set with PHY_RESET_N = 0", wiz_id[i]);
        EXPECT(rd16(qts, i, PHY_STATE_CHG_TIMEOUT) == 0x2222,
               "SERDES%d APB register lost by PHY_RESET_N (0x%04x)", wiz_id[i],
               rd16(qts, i, PHY_STATE_CHG_TIMEOUT));
        EXPECT(rd(qts, i, LANECTL(0)) == (P_ENABLE | P_ALIGN | P_RAW_AUTO),
               "SERDES%d LANECTL0 lost by PHY_RESET_N", wiz_id[i]);

        /* and up again */
        wr(qts, i, SERDES_RST, PHY_RESET_N | 0x22800000);
        qtest_clock_step(qts, 100 * 1000000ll);
        EXPECT(rd16(qts, i, PHY_PMA_CMN_CTRL1) & 1,
               "SERDES%d cmn_ready not set after the second release",
               wiz_id[i]);
    }
    finish(qts);
}

/*
 * LANECTLn.Pn_FORCE_ENABLE "is OR'd with the IPx_LNy_reset_n to force
 * enable the lane" (phy-j721e-wiz.c l.1309 uses it for DisplayPort lanes):
 * the PHY starts with forced lanes as with enabled ones.
 */
static void test_force_enable(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        wr(qts, i, SERDES_CTRL, POR_EN);
        qtest_clock_step(qts, 1000000);
        wr(qts, i, SERDES_CTRL, 0);
        wr(qts, i, SERDES_TOP_CTRL, 0x08000000 | (1u << 28) | (1u << 20));
        wr(qts, i, SERDES_RST, 0x22800000);
        for (int l = 0; l < 4; l++) {
            wr(qts, i, LANECTL(l), (1u << 30) | P_ALIGN | P_RAW_AUTO);
            g_assert_cmphex(rd(qts, i, LANECTL(l)), ==,
                            (1u << 30) | P_ALIGN | P_RAW_AUTO);
        }
        wr(qts, i, SERDES_RST, PHY_RESET_N | 0x22800000);
        qtest_clock_step(qts, 100 * 1000000ll);
        EXPECT(rd16(qts, i, PHY_PMA_CMN_CTRL1) & 1, "SERDES%d cmn_ready not "
               "set with the lanes force enabled", wiz_id[i]);
    }
    finish(qts);
}

/*
 * PLL status in PHY_PMA_CMN_CTRL2 follows PHY_PMA_PLL_RAW_CTRL
 * (workbook E004h bits 17:16: "When set to 0, cmn_pllN_en PMA input is
 * forced low"); phy-cadence-torrent.c l.1290-1311 clears the bit and waits
 * for CTRL2[2] (cmn_pll0_disabled), l.1334-1352 sets it and waits for
 * CTRL2[0] (cmn_pll0_ready).  Reset: both PLLs disabled (E000h = C0000h).
 * HW-VERIFY(serdes): PHY_PMA_CMN_CTRL2 bit 0 (pll0 ready) is 1 and bit 2 (pll0 disabled) 0 after start-up with PLL_RAW_CTRL[0] = 1, and the reverse within 10 ms of PLL_RAW_CTRL[0] = 0; TI: sheet 250 E000h/E004h field texts, sequence from Linux cdns_torrent_dp_set_pll_en path; check: after bringup() write 0x0506E006h (16 bit) = 2, read 0x0506E002h = xxx4h; write 3, read bit 0 = 1
 */
static void test_pll_raw_ctrl(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        uint16_t c2;

        c2 = rd16(qts, i, PHY_PMA_CMN_CTRL2);
        g_assert_cmphex(c2 & 0xff, ==, 0x0c);  /* disabled, not ready/locked */
        g_assert_cmphex(rd16(qts, i, PHY_PMA_PLL_RAW_CTRL) & 3, ==, 3);

        bringup(qts, i, 4);
        qtest_clock_step(qts, 100 * 1000000ll);
        c2 = rd16(qts, i, PHY_PMA_CMN_CTRL2);
        EXPECT((c2 & 0x01) && !(c2 & 0x04),
               "SERDES%d PLL0 not ready after start-up (CTRL2 0x%04x)",
               wiz_id[i], c2);

        wr16(qts, i, PHY_PMA_PLL_RAW_CTRL, 0x2);    /* cmn_pll0_en forced low */
        qtest_clock_step(qts, 10 * 1000000ll);
        c2 = rd16(qts, i, PHY_PMA_CMN_CTRL2);
        EXPECT((c2 & 0x04) && !(c2 & 0x01),
               "SERDES%d PLL0 not disabled with PLL_RAW_CTRL[0] = 0 "
               "(CTRL2 0x%04x)", wiz_id[i], c2);

        wr16(qts, i, PHY_PMA_PLL_RAW_CTRL, 0x3);
        qtest_clock_step(qts, 10 * 1000000ll);
        c2 = rd16(qts, i, PHY_PMA_CMN_CTRL2);
        EXPECT((c2 & 0x01) && !(c2 & 0x04),
               "SERDES%d PLL0 not ready again with PLL_RAW_CTRL[0] = 1 "
               "(CTRL2 0x%04x)", wiz_id[i], c2);
    }
    finish(qts);
}

/*
 * PIPE lanes: PHY_PCS_ISO_LINK_CTRL[1] "captures pipe_l*_phy_status",
 * 1 at reset (D014h = 230000h); cdns_torrent_phy_on() l.1675-1683 waits (PCIe
 * and USB lanes, master lane) until it reads 0 after cmn_ready.  SERDES0
 * lanes 0/1 as PCIe1 (IP2, LANE_FUNC_SEL = 1), the EVM's device tree use.
 * HW-VERIFY(serdes): a PCIe lane's phy_status (0x0506D016h bit 1) reads 0 within 100 ms of the PHY reset release with no link partner; TI: sheet 250 D014h bit 17 "captures pipe_l*_phy_status ... cleared upon read if pipe_phy_status is low", timing from Linux; check: SERDES0 lanes 0/1 LANE_FUNC_SEL = 1 (0x00104080h/84h), bringup(), poll 0x0506D016h bit 1 = 0
 */
static void test_pipe_phy_status(void)
{
    QTestState *qts = start();
    uint16_t v = 0;

    g_assert_cmphex(rd16(qts, 0, PHY_PCS_LANE(0) + ISO_LINK_CTRL16) & 2, ==, 2);
    qtest_writel(qts, ln_ctrl[0] + 0, 1);
    qtest_writel(qts, ln_ctrl[0] + 4, 1);
    bringup(qts, 0, 2);
    for (int t = 0; t < 100; t++) {
        qtest_clock_step(qts, 1000000);
        v = rd16(qts, 0, PHY_PCS_LANE(0) + ISO_LINK_CTRL16);
        if (!(v & 2)) {
            break;
        }
    }
    EXPECT(rd16(qts, 0, PHY_PMA_CMN_CTRL1) & 1, "cmn_ready not set");
    EXPECT(!(v & 2), "PCIe lane 0: phy_status still 1 after 100 ms "
           "(PHY_PCS_ISO_LINK_CTRL 0x%04x)", v);
    finish(qts);
}

/*
 * the lane power timeout interrupt.  IRQSTATUS_RAW_SYS (440h,
 * W1S), IRQSTATUS_SYS (444h, enabled status, W1C), IRQENABLE_SET_SYS (448h),
 * IRQENABLE_CLR_SYS (44Ch); TRM Table 12-195 PHY_PWR_TIMEOUT_LVL_0, level;
 * appendix: ESM0 level event 156 + n.
 */
static void test_irq(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        int ev = ESM_EV_WIZ(i);

        g_assert_cmphex(rd(qts, i, IRQ_RAW), ==, 0);
        g_assert_cmphex(rd(qts, i, IRQ_STS), ==, 0);
        g_assert_cmphex(rd(qts, i, IRQ_EN_SET), ==, 0);
        g_assert_cmphex(rd(qts, i, IRQ_EN_CLR), ==, 0);
        EXPECT(!esm_event(qts, ev), "SERDES%d ESM event %d at reset",
               wiz_id[i], ev);

        /* enable set / clear show the same enable bits */
        wr(qts, i, IRQ_EN_SET, 0xffffffff);
        EXPECT(rd(qts, i, IRQ_EN_SET) == 0xf, "SERDES%d EN_SET 0x%x",
               wiz_id[i], rd(qts, i, IRQ_EN_SET));
        EXPECT(rd(qts, i, IRQ_EN_CLR) == 0xf, "SERDES%d EN_CLR 0x%x",
               wiz_id[i], rd(qts, i, IRQ_EN_CLR));
        wr(qts, i, IRQ_EN_SET, 0);           /* writing 0: no effect */
        EXPECT(rd(qts, i, IRQ_EN_SET) == 0xf, "SERDES%d EN_SET after 0",
               wiz_id[i]);
        wr(qts, i, IRQ_EN_CLR, 0x5);
        EXPECT(rd(qts, i, IRQ_EN_SET) == 0xa, "SERDES%d EN_SET 0x%x after "
               "clearing 0x5", wiz_id[i], rd(qts, i, IRQ_EN_SET));
        EXPECT(rd(qts, i, IRQ_EN_CLR) == 0xa, "SERDES%d EN_CLR 0x%x after "
               "clearing 0x5", wiz_id[i], rd(qts, i, IRQ_EN_CLR));
        wr(qts, i, IRQ_EN_CLR, 0xf);
        EXPECT(rd(qts, i, IRQ_EN_SET) == 0, "SERDES%d EN_SET not cleared",
               wiz_id[i]);

        for (int l = 0; l < 4; l++) {
            uint32_t b = 1u << l;

            /* raw status set by software, interrupt disabled */
            wr(qts, i, IRQ_RAW, b);
            EXPECT(rd(qts, i, IRQ_RAW) == b, "SERDES%d lane %d RAW 0x%x",
                   wiz_id[i], l, rd(qts, i, IRQ_RAW));
            EXPECT(rd(qts, i, IRQ_STS) == 0, "SERDES%d lane %d STS 0x%x "
                   "while disabled", wiz_id[i], l, rd(qts, i, IRQ_STS));
            EXPECT(!esm_event(qts, ev), "SERDES%d lane %d: event while "
                   "disabled", wiz_id[i], l);
            wr(qts, i, IRQ_RAW, 0);          /* writing 0: no effect */
            EXPECT(rd(qts, i, IRQ_RAW) == b, "SERDES%d RAW cleared by 0",
                   wiz_id[i]);

            /* enabled: status and the level line */
            wr(qts, i, IRQ_EN_SET, b);
            EXPECT(rd(qts, i, IRQ_STS) == b, "SERDES%d lane %d STS 0x%x "
                   "enabled", wiz_id[i], l, rd(qts, i, IRQ_STS));
            EXPECT(esm_event(qts, ev), "SERDES%d lane %d: ESM0 event %d not "
                   "raised", wiz_id[i], l, ev);
            /* other instances' events stay low */
            for (int j = 0; j < NWIZ; j++) {
                if (j != i) {
                    EXPECT(!esm_event(qts, ESM_EV_WIZ(j)),
                           "SERDES%d event raised by SERDES%d", wiz_id[j],
                           wiz_id[i]);
                }
            }
            /* disabling drops the line, raw stays */
            wr(qts, i, IRQ_EN_CLR, b);
            EXPECT(!esm_event(qts, ev), "SERDES%d lane %d: event with the "
                   "enable cleared", wiz_id[i], l);
            EXPECT(rd(qts, i, IRQ_RAW) == b, "SERDES%d RAW lost by EN_CLR",
                   wiz_id[i]);
            wr(qts, i, IRQ_EN_SET, b);
            EXPECT(esm_event(qts, ev), "SERDES%d lane %d: event not raised "
                   "again", wiz_id[i], l);

            /* write 1 to the status clears it */
            wr(qts, i, IRQ_STS, 0);
            EXPECT(rd(qts, i, IRQ_STS) == b, "SERDES%d STS cleared by 0",
                   wiz_id[i]);
            wr(qts, i, IRQ_STS, b);
            EXPECT(rd(qts, i, IRQ_STS) == 0, "SERDES%d lane %d STS 0x%x "
                   "after W1C", wiz_id[i], l, rd(qts, i, IRQ_STS));
            EXPECT(rd(qts, i, IRQ_RAW) == 0, "SERDES%d lane %d RAW 0x%x "
                   "after W1C", wiz_id[i], l, rd(qts, i, IRQ_RAW));
            EXPECT(!esm_event(qts, ev), "SERDES%d lane %d: event after W1C",
                   wiz_id[i], l);
            wr(qts, i, IRQ_EN_CLR, b);
        }
    }
    finish(qts);
}

/*
 * LANESTSn.Pn_IP_SEL shows which IP the lane is selected for now: the
 * LANE_FUNC_SEL of CTRL_MMR0 SERDESn_LNx_CTRL (TRM 12.2.5.1.4.1.1,
 * Table 12-196).
 */
static void test_lane_func_sel(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        for (int l = 0; l < 4; l++) {
            g_assert_cmphex(qtest_readl(qts, ln_ctrl[i] + 4 * l), ==, 0);
            for (uint32_t s = 0; s < 4; s++) {
                uint32_t v;

                qtest_writel(qts, ln_ctrl[i] + 4 * l, s);
                g_assert_cmphex(qtest_readl(qts, ln_ctrl[i] + 4 * l), ==, s);
                v = rd(qts, i, LANESTS(l));
                EXPECT(((v >> 4) & 3) == s, "SERDES%d lane %d: LANE_FUNC_SEL "
                       "%u, LANESTS 0x%x", wiz_id[i], l, s, v);
                /* only this lane's selection changed */
                for (int m = 0; m < 4; m++) {
                    if (m != l) {
                        EXPECT(((rd(qts, i, LANESTS(m)) >> 4) & 3) == 0,
                               "SERDES%d lane %d IP_SEL changed with lane %d",
                               wiz_id[i], m, l);
                    }
                }
            }
            qtest_writel(qts, ln_ctrl[i] + 4 * l, 0);
        }
    }
    finish(qts);
}

/*
 * CTRL_MMR0 SERDESn_LNx_CTRL [1:0], SERDESn_CLKSEL [1:0] (core_refclk
 * source, TRM Table 12-201), SERDESn_CTRL [8] RET_EN: reset 0, R/W, the
 * other bits reserved.
 */
static void test_ctrl_mmr_regs(void)
{
    QTestState *qts = start();
    uint32_t v;

    /* partition 6 (ACSPCIEn_CTRL at 18090h) */
    qtest_writel(qts, KICK0(6), KICK0_KEY);
    qtest_writel(qts, KICK1(6), KICK1_KEY);
    /* USB0_CTRL.SERDES_SEL [27] (TRM Table 12-197) */
    v = qtest_readl(qts, CTRL_MMR0 + 0x4000);
    g_assert_cmphex(v & (1u << 27), ==, 0);
    qtest_writel(qts, CTRL_MMR0 + 0x4000, v | (1u << 27));
    EXPECT(qtest_readl(qts, CTRL_MMR0 + 0x4000) == (v | (1u << 27)),
           "USB0_CTRL 0x%x", qtest_readl(qts, CTRL_MMR0 + 0x4000));
    qtest_writel(qts, CTRL_MMR0 + 0x4000, v);
    /* VUSR_CTRL (TRM Table 12-198): reset 101h, LNn_SERDES_SEL [27:24],
     * DUAL_VUSR_EN [16], Vn_K3_MODE [8], [0] */
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x4520), ==, 0x101);
    qtest_writel(qts, CTRL_MMR0 + 0x4520, 0xffffffff);
    EXPECT(qtest_readl(qts, CTRL_MMR0 + 0x4520) == 0x0f010101, "VUSR_CTRL "
           "0x%x", qtest_readl(qts, CTRL_MMR0 + 0x4520));
    qtest_writel(qts, CTRL_MMR0 + 0x4520, 0);
    EXPECT(qtest_readl(qts, CTRL_MMR0 + 0x4520) == 0, "VUSR_CTRL not 0");
    /* PCIE_REFCLKn_CLKSEL (TRM Table 12-200): OUT_CLK_EN [8], CLKSEL [1:0] */
    for (int n = 0; n < 4; n++) {
        uint64_t a = CTRL_MMR0 + 0x8070 + 4 * n;

        g_assert_cmphex(qtest_readl(qts, a), ==, 0);
        qtest_writel(qts, a, 0xffffffff);
        EXPECT(qtest_readl(qts, a) == 0x103, "PCIE_REFCLK%d_CLKSEL 0x%x", n,
               qtest_readl(qts, a));
        qtest_writel(qts, a, 0);
    }
    /* ACSPCIEn_CTRL: PWRDN1/0 reset 1 (pads tristated), AIPOFF [8] */
    for (int n = 0; n < 2; n++) {
        uint64_t a = CTRL_MMR0 + 0x18090 + 4 * n;

        EXPECT((qtest_readl(qts, a) & 0x103) == 0x3, "ACSPCIE%d_CTRL resets "
               "to 0x%x", n, qtest_readl(qts, a));
        qtest_writel(qts, a, 0);
        EXPECT((qtest_readl(qts, a) & 0x103) == 0, "ACSPCIE%d_CTRL 0x%x "
               "after writing 0", n, qtest_readl(qts, a));
        qtest_writel(qts, a, 0x3);
    }

    for (int i = 0; i < NWIZ; i++) {
        g_assert_cmphex(qtest_readl(qts, clksel[i]), ==, 0);
        qtest_writel(qts, clksel[i], 0xffffffff);
        EXPECT(qtest_readl(qts, clksel[i]) == 3, "SERDES%d_CLKSEL 0x%x",
               wiz_id[i], qtest_readl(qts, clksel[i]));
        for (uint32_t s = 0; s < 4; s++) {
            qtest_writel(qts, clksel[i], s);
            g_assert_cmphex(qtest_readl(qts, clksel[i]), ==, s);
        }
        g_assert_cmphex(qtest_readl(qts, ser_ctrl[i]), ==, 0);
        qtest_writel(qts, ser_ctrl[i], 0xffffffff);
        EXPECT(qtest_readl(qts, ser_ctrl[i]) == 0x100, "SERDES%d_CTRL 0x%x",
               wiz_id[i], qtest_readl(qts, ser_ctrl[i]));
        qtest_writel(qts, ser_ctrl[i], 0);
        for (int l = 0; l < 4; l++) {
            qtest_writel(qts, ln_ctrl[i] + 4 * l, 0xffffffff);
            EXPECT(qtest_readl(qts, ln_ctrl[i] + 4 * l) == 3,
                   "SERDES%d_LN%d_CTRL 0x%x", wiz_id[i], l,
                   qtest_readl(qts, ln_ctrl[i] + 4 * l));
        }
    }
    finish(qts);
}

/*
 * the lane register blocks.  The workbook gives the lane registers
 * ("_j") as "offset + formula"; the lane stride is TI's driver's:
 * TX lane n at 4000h + n * 400h, RX lane n at 8000h + n * 400h, PCS lane n
 * at D000h + n * 200h (phy-cadence-torrent.c l.41-54 with TI's
 * reg_offset_shift 1, block_offset_shift 0, l.5359-5360).  Every lane has
 * the reset values of lane 0 and its own storage.
 * HW-VERIFY(serdes): lane n of the TX, RX and PCS lane register blocks is at 4000h/8000h + n * 400h and D000h + n * 200h; TI: sheet 250 gives "offset + formula" without the formula, strides from Linux phy-cadence-torrent.c; check: write distinct values to 0x0506D024h, 0x0506D224h, 0x0506D424h, 0x0506D624h bit 15 and read each back
 */
static void test_lane_blocks(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        for (size_t k = 0; k < G_N_ELEMENTS(wiz_regs); k++) {
            const SdReg *r = &wiz_regs[k];
            uint32_t stride, m;

            if (!is_lane_reg(r) || r->off >= 0xf000 || special(r)) {
                continue;
            }
            stride = r->off >= 0xd000 ? 0x200 : 0x400;
            for (int l = 1; l < 4; l++) {
                uint32_t v = rd(qts, i, r->off + l * stride);

                EXPECT((v & ~r->x) == (r->reset & ~r->x),
                       "SERDES%d %s lane %d (0x%x) resets to 0x%08x, read "
                       "0x%08x", wiz_id[i], r->name, l, r->off + l * stride,
                       r->reset, v);
            }
            if (!r->rw) {
                continue;
            }
            /* a different value in every lane */
            m = r->rw & -r->rw;      /* lowest R/W bit */
            for (int l = 0; l < 4; l++) {
                wr(qts, i, r->off + l * stride,
                   (r->reset & ~r->rw) | ((l & 1) ? (r->rw & ~m) : m));
            }
            for (int l = 0; l < 4; l++) {
                uint32_t v = rd(qts, i, r->off + l * stride);
                uint32_t e = (l & 1) ? (r->rw & ~m) : m;

                EXPECT((v & r->rw) == e, "SERDES%d %s lane %d (0x%x): 0x%08x, "
                       "wrote 0x%08x", wiz_id[i], r->name, l,
                       r->off + l * stride, v & r->rw, e);
                wr(qts, i, r->off + l * stride, r->reset);
            }
        }
    }
    finish(qts);
}

/*
 * PHY_INTERRUPT_STS (D024h): bits 0/1 clear when read, and software
 * may write them to raise the interrupt by hand for testing;
 * bit 15 (state change monitor enable) is plain R/W.
 */
static void test_phy_interrupt_sts(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        for (int l = 0; l < 4; l++) {
            uint32_t a = PHY_PCS_LANE(l) + INTERRUPT_STS;
            uint16_t v;

            g_assert_cmphex(rd16(qts, i, a), ==, 0);
            wr16(qts, i, a, 0x8000);
            g_assert_cmphex(rd16(qts, i, a), ==, 0x8000);
            g_assert_cmphex(rd16(qts, i, a), ==, 0x8000);
            for (uint16_t b = 1; b <= 2; b++) {
                wr16(qts, i, a, 0x8000 | b);
                v = rd16(qts, i, a);
                EXPECT((v & 3) == b, "SERDES%d lane %d PHY_INTERRUPT_STS "
                       "0x%04x after setting bit 0x%x", wiz_id[i], l, v, b);
                v = rd16(qts, i, a);
                EXPECT((v & 3) == 0, "SERDES%d lane %d PHY_INTERRUPT_STS "
                       "0x%04x: bit 0x%x not cleared by the read", wiz_id[i],
                       l, v, b);
                EXPECT(v & 0x8000, "SERDES%d lane %d: monitor enable lost",
                       wiz_id[i], l);
            }
            wr16(qts, i, a, 0);
            g_assert_cmphex(rd16(qts, i, a), ==, 0);
        }
    }
    finish(qts);
}

/*
 * the Torrent registers are 16 bits wide at (reg << 1); TI's driver
 * reads and writes them with readw/writew (phy-cadence-torrent.c l.480-498).
 * The workbook's 32-bit register is the pair {reg n+1, reg n}.
 * HW-VERIFY(serdes): 16-bit accesses to the halves of a Torrent register pair work and do not touch the other half; TI: sheet 250 shows 32-bit pairs only, Linux uses readw/writew; check: writew 0x0506C022h = BEEFh, readl 0x0506C020h = BEEF01C2h
 */
static void test_16bit_access(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        uint32_t v;

        /* C020h = PHY_REFCLK_DET_THRES_HIGH (2742h) : _LOW (01C2h) */
        g_assert_cmphex(rd16(qts, i, PHY_REFCLK_DET_THRES), ==, 0x01c2);
        g_assert_cmphex(rd16(qts, i, PHY_REFCLK_DET_THRES + 2), ==, 0x2742);
        wr16(qts, i, PHY_REFCLK_DET_THRES + 2, 0xbeef);
        v = rd(qts, i, PHY_REFCLK_DET_THRES);
        EXPECT(v == 0xbeef01c2, "SERDES%d C020h 0x%08x after writew of the "
               "high half", wiz_id[i], v);
        wr16(qts, i, PHY_REFCLK_DET_THRES, 0x1234);
        v = rd(qts, i, PHY_REFCLK_DET_THRES);
        EXPECT(v == 0xbeef1234, "SERDES%d C020h 0x%08x after writew of the "
               "low half", wiz_id[i], v);
        wr(qts, i, PHY_REFCLK_DET_THRES, 0x55aa33cc);
        EXPECT(rd16(qts, i, PHY_REFCLK_DET_THRES) == 0x33cc &&
               rd16(qts, i, PHY_REFCLK_DET_THRES + 2) == 0x55aa,
               "SERDES%d C020h halves 0x%04x 0x%04x after writel", wiz_id[i],
               rd16(qts, i, PHY_REFCLK_DET_THRES),
               rd16(qts, i, PHY_REFCLK_DET_THRES + 2));
        /* E000h: CTRL2 (000Ch) : CTRL1 (0000h) at reset */
        g_assert_cmphex(rd16(qts, i, PHY_PMA_CMN_CTRL1), ==, 0x0000);
        g_assert_cmphex(rd16(qts, i, PHY_PMA_CMN_CTRL2), ==, 0x000c);
        /* the wrapper's 32-bit registers read the same in halves */
        g_assert_cmphex(rd16(qts, i, MOD_VER), ==, 0x3803);
        g_assert_cmphex(rd16(qts, i, MOD_VER + 2), ==, 0x698a);
    }
    finish(qts);
}

/*
 * SERDES_TYPEC LN10_SWAP / LN23_SWAP are R/W (the swap itself is in
 * the pins and not visible to software); phy-j721e-wiz.c l.1262-1300 writes
 * them before the PHY reset is released.
 */
static void test_typec(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        g_assert_cmphex(rd(qts, i, SERDES_TYPEC), ==, 0);
        wr(qts, i, SERDES_TYPEC, 0xffffffff);
        EXPECT(rd(qts, i, SERDES_TYPEC) == 0xc0000000, "SERDES%d TYPEC 0x%08x",
               wiz_id[i], rd(qts, i, SERDES_TYPEC));
        wr(qts, i, SERDES_TYPEC, 1u << 30);
        g_assert_cmphex(rd(qts, i, SERDES_TYPEC), ==, 1u << 30);
        wr(qts, i, SERDES_TYPEC, 1u << 31);
        g_assert_cmphex(rd(qts, i, SERDES_TYPEC), ==, 1u << 31);
        wr(qts, i, SERDES_TYPEC, 0);
    }
    finish(qts);
}

/*
 * the instances are independent: bringing one up leaves the others in
 * reset, and SERDES 3 does not exist (TRM 12.2.5.1.4.1.1 note).
 */
static void test_independent_instances(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NWIZ; i++) {
        bringup(qts, i, 4);
        qtest_clock_step(qts, 100 * 1000000ll);
        for (int j = 0; j < NWIZ; j++) {
            bool up = rd16(qts, j, PHY_PMA_CMN_CTRL1) & 1;

            EXPECT(up == (j <= i), "SERDES%d cmn_ready %d after bringing up "
                   "SERDES%d", wiz_id[j], up, wiz_id[i]);
        }
    }
    finish(qts);
}

/*
 * "SERDES_RST: Serdes LPSC reset" (TRM Table 12-194): taking
 * LPSC_SERDES_0 (PSC0 module 64, PD_SERDES_0 = 5; TRM 5.2) through
 * SwRstDisable resets the wrapper and the PHY registers.
 * HW-VERIFY(serdes): LPSC_SERDES_0 in SwRstDisable resets the WIZ_CONFIG and Torrent registers of SERDES0 to their reset values; TI: TRM Table 12-194 "SERDES_RST: Serdes LPSC reset", which registers it reaches silent; check: write 0x050605FCh = 12345678h, PSC0 MDCTL64 (0x00400B00h) NEXT = 0 then 3 with PTCMD (0x00400120h) = 20h, read 0x050605FCh = 0
 */
static void psc_module(QTestState *qts, int pd, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(qts, PSC0 + PSC_MDCTL(lpsc));

    qtest_writel(qts, PSC0 + PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(qts, PSC0 + PSC_PTCMD, 1u << pd);
    for (int t = 0; t < 100; t++) {
        if (!(qtest_readl(qts, PSC0 + PSC_PTSTAT) & (1u << pd))) {
            break;
        }
        qtest_clock_step(qts, 1000000);
    }
}

static void test_lpsc_reset(void)
{
    QTestState *qts;
    uint32_t v;

    qts = start();

    /* domain on, module enabled */
    v = qtest_readl(qts, PSC0 + PSC_PDCTL(5));
    qtest_writel(qts, PSC0 + PSC_PDCTL(5), v | 1);
    psc_module(qts, 5, 64, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(64)) & 0x3f, ==, 3);

    bringup(qts, 0, 4);
    wr(qts, 0, DIAG_TEST, 0x12345678);
    wr16(qts, 0, PHY_STATE_CHG_TIMEOUT, 0x1111);
    qtest_clock_step(qts, 100 * 1000000ll);
    EXPECT(rd16(qts, 0, PHY_PMA_CMN_CTRL1) & 1, "cmn_ready not set");
    wr(qts, 1, DIAG_TEST, 0x87654321);

    psc_module(qts, 5, 64, 0);          /* SwRstDisable */
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(64)) & 0x3f, ==, 0);
    psc_module(qts, 5, 64, 3);          /* Enable */
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(64)) & 0x3f, ==, 3);

    EXPECT(rd(qts, 0, DIAG_TEST) == 0, "DIAG_TEST 0x%08x after the LPSC "
           "reset", rd(qts, 0, DIAG_TEST));
    EXPECT(rd(qts, 0, SERDES_RST) == 0, "SERDES_RST 0x%08x after the LPSC "
           "reset", rd(qts, 0, SERDES_RST));
    EXPECT(rd(qts, 0, LANECTL(0)) == 0, "LANECTL0 0x%08x after the LPSC "
           "reset", rd(qts, 0, LANECTL(0)));
    EXPECT(rd16(qts, 0, PHY_STATE_CHG_TIMEOUT) == 0x30d4,
           "PHY_STATE_CHG_TIMEOUT 0x%04x after the LPSC reset",
           rd16(qts, 0, PHY_STATE_CHG_TIMEOUT));
    EXPECT((rd16(qts, 0, PHY_PMA_CMN_CTRL1) & 1) == 0,
           "cmn_ready set after the LPSC reset");
    /* SERDES1 has its own LPSC (65) */
    EXPECT(rd(qts, 1, DIAG_TEST) == 0x87654321, "SERDES1 reset by "
           "LPSC_SERDES_0");
    finish(qts);
}

/*
 * TRM 12.2.5.1.4, Table 12-194: SERDES_ICLK, the SerDes' VBUS interface
 * clock, and SERDES_RST come from its LPSC (LPSC_SERDES_0 = PSC0 module
 * 64 in PD_SERDES_0 = 5; LPSC_SERDES_1 = 65 in PD 6; TRM 5.2.2 Table
 * 5-11). With the machine's psc-gate=on (the HW-VERIFY(psc) mark in
 * hw/arm/ti-j784s4-psc-gate.c: a module without its clock reads 0 and
 * drops writes) SERDES0's window answers only while LPSC 64 is in Enable
 * and its PD on. Disable gates the clock without the module reset: the
 * registers keep their contents (SwRstDisable resets them: lpsc-reset).
 */
static void test_psc_gate(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,psc-gate=on");
    uint32_t v;

    fails = 0;
    /* from reset LPSC_SERDES_0 is not in Enable: no clock, no answer */
    EXPECT((qtest_readl(qts, PSC0 + PSC_MDSTAT(64)) & 0x1f) != 3,
           "LPSC 64 in Enable from reset");
    EXPECT(rd(qts, 0, MOD_VER) == 0, "MOD_VER 0x%08x without the clock",
           rd(qts, 0, MOD_VER));
    EXPECT(rd16(qts, 0, PHY_STATE_CHG_TIMEOUT) == 0,
           "Torrent PHY_STATE_CHG_TIMEOUT 0x%04x without the clock",
           rd16(qts, 0, PHY_STATE_CHG_TIMEOUT));
    wr(qts, 0, DIAG_TEST, 0x12345678);          /* dropped */

    /* PD_SERDES_0 on, LPSC_SERDES_0 Enable: the window answers */
    v = qtest_readl(qts, PSC0 + PSC_PDCTL(5));
    qtest_writel(qts, PSC0 + PSC_PDCTL(5), v | 1);
    psc_module(qts, 5, 64, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(64)) & 0x1f, ==, 3);
    v = rd(qts, 0, MOD_VER);
    EXPECT(v >> 30 == 1 && ((v >> 16) & 0xfff) == 0x98a,
           "MOD_VER 0x%08x with the clock", v);
    EXPECT(rd16(qts, 0, PHY_STATE_CHG_TIMEOUT) == 0x30d4,
           "Torrent PHY_STATE_CHG_TIMEOUT 0x%04x with the clock",
           rd16(qts, 0, PHY_STATE_CHG_TIMEOUT));
    EXPECT(rd(qts, 0, DIAG_TEST) == 0, "DIAG_TEST 0x%08x: the write "
           "without the clock was taken", rd(qts, 0, DIAG_TEST));
    /* SERDES1 is in its own LPSC 65, still off */
    EXPECT(rd(qts, 1, MOD_VER) == 0, "SERDES1 MOD_VER 0x%08x with only "
           "LPSC 64 on", rd(qts, 1, MOD_VER));

    wr(qts, 0, DIAG_TEST, 0x0badcafe);
    EXPECT(rd(qts, 0, DIAG_TEST) == 0x0badcafe, "DIAG_TEST 0x%08x",
           rd(qts, 0, DIAG_TEST));

    /* Disable: clock gated, no module reset */
    psc_module(qts, 5, 64, 2);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(64)) & 0x1f, ==, 2);
    EXPECT(rd(qts, 0, DIAG_TEST) == 0, "DIAG_TEST 0x%08x in Disable",
           rd(qts, 0, DIAG_TEST));
    EXPECT(rd(qts, 0, MOD_VER) == 0, "MOD_VER 0x%08x in Disable",
           rd(qts, 0, MOD_VER));
    wr(qts, 0, DIAG_TEST, 0x11111111);          /* dropped */
    psc_module(qts, 5, 64, 3);
    EXPECT(rd(qts, 0, DIAG_TEST) == 0x0badcafe, "DIAG_TEST 0x%08x after "
           "Disable and Enable (want kept)", rd(qts, 0, DIAG_TEST));

    /* a system reset takes the LPSC back out of Enable */
    qtest_system_reset(qts);
    EXPECT(rd(qts, 0, MOD_VER) == 0, "MOD_VER 0x%08x after a system reset",
           rd(qts, 0, MOD_VER));
    finish(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/serdes-indep/reset-values", test_reset_values);
    qtest_add_func("/serdes-indep/mod-ver", test_mod_ver);
    qtest_add_func("/serdes-indep/rw-sweep", test_rw_sweep);
    qtest_add_func("/serdes-indep/ro-registers", test_ro_registers);
    qtest_add_func("/serdes-indep/diag-test", test_diag_test);
    qtest_add_func("/serdes-indep/por-en", test_por_en);
    qtest_add_func("/serdes-indep/rst-write-protect", test_rst_write_protect);
    qtest_add_func("/serdes-indep/cmn-ready", test_cmn_ready);
    qtest_add_func("/serdes-indep/force-enable", test_force_enable);
    qtest_add_func("/serdes-indep/pll-raw-ctrl", test_pll_raw_ctrl);
    qtest_add_func("/serdes-indep/pipe-phy-status", test_pipe_phy_status);
    qtest_add_func("/serdes-indep/irq", test_irq);
    qtest_add_func("/serdes-indep/lane-func-sel", test_lane_func_sel);
    qtest_add_func("/serdes-indep/ctrl-mmr-regs", test_ctrl_mmr_regs);
    qtest_add_func("/serdes-indep/lane-blocks", test_lane_blocks);
    qtest_add_func("/serdes-indep/phy-interrupt-sts", test_phy_interrupt_sts);
    qtest_add_func("/serdes-indep/16bit-access", test_16bit_access);
    qtest_add_func("/serdes-indep/typec", test_typec);
    qtest_add_func("/serdes-indep/independent-instances",
                   test_independent_instances);
    qtest_add_func("/serdes-indep/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/serdes-indep/psc-gate", test_psc_gate);
    return g_test_run();
}
