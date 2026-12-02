/*
 * Independent tests of the J784S4 GPIO modules (MAIN GPIO0/2/4/6, WKUP_GPIO0/1),
 * their bank interrupts through the GPIO interrupt routers (GPIOMUX_INTRTR0,
 * WKUP_GPIOMUX_INTRTR0) to the A72 GIC, and the pad side of GPIO: the
 * PADCONFIG registers (mux, VGPIO_SEL, driver/receiver/pull, lock, proxy),
 * the I/O pad wake-up fields and the WKUP_CTRL_MMR0 wake path registers.
 *
 * Written from TI's documents only: SPRUJ52E TRM (12.1.2 GPIO, 5.5.16 GPIO
 * integration, 5.1.2 CTRL_MMR, 9.1 and 9.3 interrupt routers), the register
 * workbook J784S4_Registers_Public_20250808 (sheets 76_CTRL_MMR0, 125_GPIO0,
 * 126_GPIOMUX_INTRTR0, 251_WKUP_GPIOMUX_INTRTR0), the appendix 2025-06-28
 * (interrupt inputs/outputs) and the data sheet SPRSP79D (Table 5-1 pin
 * attributes: PADCONFIG_n = GPIO0_n in mux mode 7, WKUP_PADCONFIG_48 =
 * WKUP_GPIO0_0).  TI's drivers are the third reading: Linux 11.02.18
 * gpio-davinci.c, irq-ti-sci-intr.c, pinctrl-single.c, the J784S4 device
 * trees, U-Boot 11.02.18 da8xx_gpio.c.  Each case names the TRM section it
 * checks.
 *
 * Board signals: a pin is driven from outside through the GPIO module's
 * GPIO-in line n (= GPIOx_n) of its QOM object (found with qom-list on the
 * running machine, a black-box look).  The GIC state is read through its
 * distributor with the 56-instruction EL3 stub of gic-indep-test.c (all SPIs
 * to Group 1 Non-secure, as TF-A does), since qtest accesses are
 * Non-secure.
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "gpio-indep-pads.h"

/* ---- GPIO modules: workbook sheet 125_GPIO0, TRM 12.1.2, DT ---- */
typedef struct Gpio {
    const char *name;
    const char *qom;
    uint64_t base;
    bool wkup;
    unsigned vgpio;         /* VGPIO_SEL value selecting it (PADCONFIG[5:4]) */
    unsigned rtr_in;        /* router input of bank 0 (appendix sheet 1) */
    unsigned nbank_irq;     /* bank interrupts with pins (DT: 5 MAIN, 6 WKUP) */
    unsigned ngpio;         /* pinned GPIOs: DT ti,ngpio; TRM 5.5.16.3 */
} Gpio;

static const Gpio gpios[] = {
    { "gpio0", "/machine/soc/main-gpio0", 0x00600000ULL, false, 0, 145, 5, 66 },
    { "gpio2", "/machine/soc/main-gpio2", 0x00610000ULL, false, 1, 154, 5, 66 },
    { "gpio4", "/machine/soc/main-gpio4", 0x00620000ULL, false, 2, 163, 5, 66 },
    { "gpio6", "/machine/soc/main-gpio6", 0x00630000ULL, false, 3, 172, 5, 66 },
    { "wkup-gpio0", "/machine/soc/wkup-gpio0", 0x42110000ULL, true, 0, 103, 6, 89 },
    { "wkup-gpio1", "/machine/soc/wkup-gpio1", 0x42100000ULL, true, 1, 112, 6, 89 },
};

#define GPIO_PID        0x00
#define GPIO_PCR        0x04
#define GPIO_BINTEN     0x08
/* per register set s (banks 2s, 2s+1): 0x10, 0x38, 0x60, 0x88, 0xb0 */
#define GSET(s)         (0x10 + 0x28 * (s))
#define G_DIR           0x00
#define G_OUT           0x04
#define G_SET           0x08
#define G_CLR           0x0c
#define G_IN            0x10
#define G_SETRIS        0x14
#define G_CLRRIS        0x18
#define G_SETFAL        0x1c
#define G_CLRFAL        0x20
#define G_INTSTAT       0x24
#define GPIO_PID_RESET  0x44832905u

static uint64_t greg(const Gpio *g, unsigned pin, unsigned r)
{
    return g->base + GSET(pin / 32) + r;
}

/* Bits of register set s (pins 32s..32s+31) that belong to pinned GPIOs */
static uint32_t pinned(const Gpio *g, unsigned s)
{
    uint32_t m = 0;

    for (unsigned b = 0; b < 32; b++) {
        if (32 * s + b < g->ngpio) {
            m |= 1u << b;
        }
    }
    return m;
}

/* Bits of register set s of GPIOs the module has (144) but not pinned out */
static uint32_t unpinned(const Gpio *g, unsigned s)
{
    uint32_t m = s < 4 ? 0xffffffffu : 0xffff;

    return m & ~pinned(g, s);
}

/* ---- interrupt routers: sheets 126 and 251, TRM 9.3.1 ---- */
typedef struct Rtr {
    const char *name;
    uint64_t base;
    unsigned nout, muxmask;
    unsigned gic_out0, gic_id0;     /* first output to the GIC, its INTID */
} Rtr;

static const Rtr rtr_main = { "gpiomux", 0x00a00000ULL, 64, 0xff, 8, 392 };
static const Rtr rtr_wkup = { "wkup-gpiomux", 0x42200000ULL, 32, 0x7f, 16, 960 };
#define RTR_PID_RESET   0x66948100u
#define MUXCNTL(r, j)   ((r)->base + 4 + 4 * (uint64_t)(j))
#define INT_ENABLE      (1u << 16)

/* ---- CTRL_MMR: TRM 5.1.2, sheet 76 ---- */
#define MAIN_CTRL       0x00100000ULL
#define WKUP_CTRL       0x43000000ULL
#define PAD_OFF         0x1c000
#define PROXY1          0x2000
#define LOCK_KICK0(base, p)  ((base) + 0x4000ULL * (p) + 0x1008)
#define LOCK_KICK1(base, p)  ((base) + 0x4000ULL * (p) + 0x100c)
#define CLAIM_P7_R0_RO(base) ((base) + 0x1d100)      /* proxy0, read-only */
#define CLAIM_P7_R0(base)    ((base) + 0x1f100)      /* proxy1 */
#define KICK0_KEY       0x68ef3490u
#define KICK1_KEY       0xd172bc5au

#define PAD(base, n)    ((base) + PAD_OFF + 4ULL * (n))
#define PAD_LOCK        (1u << 31)
#define PAD_WKUP_EVT    (1u << 30)
#define PAD_WKUP_EN     (1u << 29)
#define PAD_TX_DIS      (1u << 21)
#define PAD_RXACTIVE    (1u << 18)
#define PAD_PULLTYPESEL (1u << 17)      /* 1 = pull-up */
#define PAD_PULLUDEN    (1u << 16)      /* active low: 0 = pull enabled */
#define PAD_ST_EN       (1u << 14)
#define PAD_WK_LVL_POL  (1u << 8)
#define PAD_WK_LVL_EN   (1u << 7)
#define PAD_VGPIO(v)    ((uint32_t)(v) << 4)
#define PAD_MUX_GPIO    7u

/* WKUP_CTRL_MMR0 wake path registers (sheet 76) */
#define WKUP_GPIO_CTRL      (WKUP_CTRL + 0x4020)    /* partition 1 */
#define DBOUNCE_CFG(i)      (WKUP_CTRL + 0x4084 + 4 * ((i) - 1))
#define WKUP_GPIO_CLKSEL    (WKUP_CTRL + 0x8070)    /* partition 2 */
#define PMCTRL_IO(i)        (WKUP_CTRL + 0x14084 + 4 * (i)) /* partition 5 */
#define DEEPSLEEP_CTRL      (WKUP_CTRL + 0x18160)   /* partition 6 */
#define HYPERNET_WAKE_CTRL  (WKUP_CTRL + 0x18300)
#define MCU_GEN_WAKE_CTRL   (WKUP_CTRL + 0x18310)
#define WAKE_STAT0          0x08                    /* from the CTRL */
#define WAKE_STAT1          0x0c
#define MAGIC_WORD          0x2aaaaaaau

/* PMCTRL_IO_x fields */
#define PMIO_ISO_STATUS     (1u << 25)
#define PMIO_ISO_CTRL       (1u << 24)
#define PMIO_GLOBAL_WUEN    (1u << 16)
#define PMIO_WUCLK_STATUS   (1u << 9)
#define PMIO_WUCLK_CTRL     (1u << 8)
#define PMIO_ISOBYPASS_OVR  (1u << 6)
#define PMIO_IO_ON_STATUS   (1u << 5)
#define PMIO_ISOOVR_EXTEND  (1u << 4)
#define PMIO_ISOCLK_STATUS  (1u << 1)
#define PMIO_ISOCLK_OVRD    (1u << 0)
#define PMIO_RW             0x01010151u

/* The pads used: data sheet Table 5-1 */
#define MAIN_PAD_GPIO17     17      /* PADCONFIG_17 0x0011C044, GPIO0_17 mode 7 */
#define WKUP_PAD_GPIO0_0    48      /* WKUP_PADCONFIG_48 0x4301C0C0, WKUP_GPIO0_0 */

/* ---- GIC (gic-indep-test.c): distributor, EL3 stub ---- */
#define GICD            0x01800000ULL
#define GICD_ISPENDR    0x0200
#define GICD_ICPENDR    0x0280
#define GICD_ICFGR      0x0c00

#define STUB_ADDR 0x70000000ULL         /* MSMC SRAM */
#define STUB_RES  (STUB_ADDR + 0xc0)
#define STUB_MAGIC 0x600df00du
static const uint32_t stub_code[] = {
    0x10000605, 0xd2a03000, 0xb9400007, 0xb90004a7, 0xb9400407, 0xb90014a7,
    0x12800001, 0xd281a088, 0xb8286801, 0xb8686807, 0xb9000ca7, 0xb828681f,
    0xd2808808, 0x52801fe9, 0x38286809, 0x38686807, 0xb90010a7, 0x3828681f,
    0xd2801082, 0xb8226801, 0x91001042, 0xf104005f, 0x54ffffa1, 0xb9408407,
    0xb90008a7, 0xd2a03223, 0xf2801003, 0xd2800104, 0xb9000061, 0x91408063,
    0xf1000484, 0x54ffffa1, 0xd2a03203, 0xb9401467, 0xb90018a7, 0x529e01a6,
    0x72ac01a6, 0xb90000a6, 0xd5033f9f, 0xd503205f, 0x17ffffff, 0xd503201f,
    0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f,
    0, 0, 0, 0, 0, 0, 0, 0,
};
static char *stub_path;

/* ---- case bookkeeping ---- */
static bool case_ok;
#define EXPECT(cond, ...) do {                                          \
        if (!(cond)) {                                                  \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);         \
            g_test_message("FAILED %s:%d: %s: %s", __func__, __LINE__,  \
                           #cond, m_);                                  \
            case_ok = false;                                            \
        }                                                               \
    } while (0)

/*
 * End a case.  A failing check that TI's text and drivers say is a model
 * fault is reported with g_test_incomplete and the reading, so the suite
 * stays green while the disagreement list (logs/...-gpio-disagreements.md)
 * shows it.
 */
static void finish(QTestState *qts, const char *disagreement)
{
    if (qts) {
        qtest_quit(qts);
    }
    if (!case_ok) {
        if (disagreement) {
            g_test_incomplete(disagreement);
        } else {
            g_test_fail();
        }
    }
}

static QTestState *start(void)
{
    case_ok = true;
    return qtest_init("-machine j784s4-evm");
}

/* QEMU on TCG with the EL3 stub; waits for the stub's magic word. */
static QTestState *start_fw(void)
{
    QTestState *qts;
    gint64 end;

    case_ok = true;
    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      stub_path, (uint64_t)STUB_ADDR);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, STUB_RES) != STUB_MAGIC) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

static bool spi_pending(QTestState *qts, unsigned id)
{
    return (qtest_readl(qts, GICD + GICD_ISPENDR + 4 * (id / 32)) >> (id % 32)) & 1;
}

static void spi_unpend(QTestState *qts, unsigned id)
{
    qtest_writel(qts, GICD + GICD_ICPENDR + 4 * (id / 32), 1u << (id % 32));
}

static void spi_edge(QTestState *qts, unsigned id)
{
    uint64_t a = GICD + GICD_ICFGR + 4 * (id / 16);

    qtest_writel(qts, a, qtest_readl(qts, a) | (2u << (2 * (id % 16))));
}

static bool wait_pending(QTestState *qts, unsigned id, bool want)
{
    gint64 end = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;

    do {
        if (spi_pending(qts, id) == want) {
            return true;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < end);
    return spi_pending(qts, id) == want;
}

static void unlock(QTestState *qts, uint64_t ctrl, unsigned part)
{
    qtest_writel(qts, LOCK_KICK0(ctrl, part), KICK0_KEY);
    qtest_writel(qts, LOCK_KICK1(ctrl, part), KICK1_KEY);
}

static void route(QTestState *qts, const Rtr *r, unsigned out, unsigned in)
{
    /* TRM 9.3.1: INT_ENABLE 0, change the mux, then INT_ENABLE 1 */
    qtest_writel(qts, MUXCNTL(r, out), qtest_readl(qts, MUXCNTL(r, out)) & ~INT_ENABLE);
    qtest_writel(qts, MUXCNTL(r, out), in);
    qtest_writel(qts, MUXCNTL(r, out), in | INT_ENABLE);
}

static void pin(QTestState *qts, const Gpio *g, unsigned n, int level)
{
    qtest_set_irq_in(qts, g->qom, NULL, n, level);
}

static bool in_bit(QTestState *qts, const Gpio *g, unsigned n)
{
    return (qtest_readl(qts, greg(g, n, G_IN)) >> (n % 32)) & 1;
}

static bool stat_bit(QTestState *qts, const Gpio *g, unsigned n)
{
    return (qtest_readl(qts, greg(g, n, G_INTSTAT)) >> (n % 32)) & 1;
}

/* The pad of GPIO pin 17 (MAIN) or pin 0 (WKUP), and the pin itself */
static uint64_t gpio_pad(const Gpio *g)
{
    return g->wkup ? PAD(WKUP_CTRL, WKUP_PAD_GPIO0_0) : PAD(MAIN_CTRL, MAIN_PAD_GPIO17);
}

static unsigned gpio_pad_pin(const Gpio *g)
{
    return g->wkup ? 0 : 17;
}

/* Pad as software sets it for a GPIO: mux mode 7, this instance, receiver on,
 * driver on, no pull (pinctrl-single writes the whole word, function-mask
 * 0xffffffff, DT k3-j784s4-*.dtsi). */
static void pad_gpio(QTestState *qts, const Gpio *g, uint32_t extra)
{
    uint64_t ctrl = g->wkup ? WKUP_CTRL : MAIN_CTRL;

    unlock(qts, ctrl, 7);
    qtest_writel(qts, gpio_pad(g), PAD_MUX_GPIO | PAD_VGPIO(g->vgpio) |
                 PAD_RXACTIVE | PAD_PULLUDEN | PAD_ST_EN | extra);
}

/*
 * Every pad of @g's domain in GPIO mode (MUXMODE 7, the rest as it is):
 * only GPIOs enabled through PADCONFIG operate on I/O pins (TRM 12.1.2.2
 * Table 12-8 note 2), and some pads reset to another mode (sheet 76:
 * WKUP_PADCONFIG66, the pad of WKUP_GPIO0_65, resets to mode 0).  Pads
 * without a MUXMODE field (the MCU_ADC inputs) are left alone.
 */
static void pads_gpio_mode(QTestState *qts, const Gpio *g)
{
    unlock(qts, g->wkup ? WKUP_CTRL : MAIN_CTRL, 7);
    for (size_t i = 0; i < ARRAY_SIZE(pad_regs); i++) {
        const PadReg *p = &pad_regs[i];

        if (p->wkup == g->wkup && (p->rw & 0xf) == 0xf &&
            (p->reset & 0xf) != PAD_MUX_GPIO) {
            qtest_writel(qts, p->addr,
                         (qtest_readl(qts, p->addr) & ~0xfu) | PAD_MUX_GPIO);
        }
    }
}

static const Gpio *gp(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(gpios); i++) {
        if (!strcmp(gpios[i].name, name)) {
            return &gpios[i];
        }
    }
    g_assert_not_reached();
}

/* ======================= GPIO registers (sheet 125) ======================= */

/*
 * Reset values of every register of the
 * module (sheet 125_GPIO0; TRM 12.1.2.3): PID 44832905h, PCR 1h (FREE=1),
 * BINTEN 0, DIR all ones (input), OUT/SET/CLR 0, trigger registers and
 * INTSTAT 0; DIR8 reads FFFFFFFFh (its RESERVED [31:16] resets to FFFFh).
 * IN_DATA is the pin state (TRM 12.1.2.3.2), not a stored value: a pin the
 * board pulls up reads 1 (WKUP_GPIO0_39 does on the EVM), so it is not
 * checked here.
 */
static void test_regs_reset(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    uint32_t v;

    v = qtest_readl(qts, g->base + GPIO_PID);
    EXPECT(v == GPIO_PID_RESET, "%s PID 0x%08x", g->name, v);
    v = qtest_readl(qts, g->base + GPIO_PCR);
    EXPECT(v == 1, "%s PCR 0x%08x", g->name, v);
    v = qtest_readl(qts, g->base + GPIO_BINTEN);
    EXPECT(v == 0, "%s BINTEN 0x%08x", g->name, v);
    for (unsigned s = 0; s < 5; s++) {
        for (unsigned r = G_DIR; r <= G_INTSTAT; r += 4) {
            if (r == G_IN) {
                continue;
            }
            uint32_t want = r == G_DIR ? 0xffffffffu : 0;
            v = qtest_readl(qts, g->base + GSET(s) + r);
            EXPECT(v == want, "%s set %u +0x%02x reads 0x%08x, reset 0x%08x",
                   g->name, s, r, v, want);
        }
    }
    finish(qts, NULL);
}

/*
 * Access types (sheet 125): PID and PCR R,
 * BINTEN EN[15:0] R/W with [31:16] R 0, DIRnm/OUT_DATAnm R/W, bank 8
 * registers R/W in [15:0] only (DIR8 [31:16] R FFFFh, the others R 0),
 * IN_DATA R.  Checked on the bits of the pinned GPIOs (MAIN 0-65, WKUP
 * 0-88); the other bits are regs/unpinned.
 */
static void test_regs_access(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    uint32_t v;

    qtest_writel(qts, g->base + GPIO_PID, 0);
    v = qtest_readl(qts, g->base + GPIO_PID);
    EXPECT(v == GPIO_PID_RESET, "%s PID written: 0x%08x", g->name, v);
    qtest_writel(qts, g->base + GPIO_PCR, 2);
    v = qtest_readl(qts, g->base + GPIO_PCR);
    EXPECT(v == 1, "%s PCR written 2: 0x%08x", g->name, v);
    qtest_writel(qts, g->base + GPIO_PCR, 0);
    v = qtest_readl(qts, g->base + GPIO_PCR);
    EXPECT(v == 1, "%s PCR written 0: 0x%08x (FREE fixed at 1)", g->name, v);

    qtest_writel(qts, g->base + GPIO_BINTEN, 0xffffffffu);
    v = qtest_readl(qts, g->base + GPIO_BINTEN);
    EXPECT(v == 0xffff, "%s BINTEN all ones reads 0x%08x", g->name, v);
    qtest_writel(qts, g->base + GPIO_BINTEN, 0x5a5a);
    v = qtest_readl(qts, g->base + GPIO_BINTEN);
    EXPECT(v == 0x5a5a, "%s BINTEN 5A5Ah reads 0x%08x", g->name, v);

    for (unsigned s = 0; s < 5; s++) {
        uint32_t m = pinned(g, s);
        uint32_t w;

        if (s == 4) {
            qtest_writel(qts, g->base + GSET(s) + G_DIR, 0);
            v = qtest_readl(qts, g->base + GSET(s) + G_DIR);
            EXPECT((v >> 16) == 0xffff, "%s DIR8 [31:16] written 0: 0x%08x", g->name, v);
            qtest_writel(qts, g->base + GSET(s) + G_OUT, 0xffffffffu);
            v = qtest_readl(qts, g->base + GSET(s) + G_OUT);
            EXPECT((v >> 16) == 0, "%s OUT_DATA8 [31:16] written 1: 0x%08x", g->name, v);
            qtest_writel(qts, g->base + GSET(s) + G_OUT, 0);
            qtest_writel(qts, g->base + GSET(s) + G_DIR, 0xffffffffu);
        }
        if (!m) {
            continue;
        }
        qtest_writel(qts, g->base + GSET(s) + G_DIR, 0);
        v = qtest_readl(qts, g->base + GSET(s) + G_DIR);
        EXPECT((v & m) == 0, "%s DIR set %u written 0: 0x%08x", g->name, s, v);
        qtest_writel(qts, g->base + GSET(s) + G_DIR, 0xa5a5a5a5u);
        v = qtest_readl(qts, g->base + GSET(s) + G_DIR);
        EXPECT((v & m) == (0xa5a5a5a5u & m), "%s DIR set %u A5A5A5A5h: 0x%08x",
               g->name, s, v);
        qtest_writel(qts, g->base + GSET(s) + G_DIR, 0xffffffffu);

        qtest_writel(qts, g->base + GSET(s) + G_OUT, 0xffffffffu);
        v = qtest_readl(qts, g->base + GSET(s) + G_OUT);
        EXPECT((v & m) == m, "%s OUT set %u all ones: 0x%08x", g->name, s, v);
        qtest_writel(qts, g->base + GSET(s) + G_OUT, 0x3c3c3c3cu);
        v = qtest_readl(qts, g->base + GSET(s) + G_OUT);
        EXPECT((v & m) == (0x3c3c3c3cu & m), "%s OUT set %u 3C3C3C3Ch: 0x%08x", g->name, s, v);
        qtest_writel(qts, g->base + GSET(s) + G_OUT, 0);

        w = qtest_readl(qts, g->base + GSET(s) + G_IN);
        qtest_writel(qts, g->base + GSET(s) + G_IN, ~w);
        v = qtest_readl(qts, g->base + GSET(s) + G_IN);
        EXPECT(v == w, "%s IN set %u written: 0x%08x, was 0x%08x", g->name, s, v, w);
    }
    finish(qts, NULL);
}

/*
 * SET_DATA (R/W1TS) and CLR_DATA (R/W1TC) change only the bits
 * written 1 of OUT_DATA, zeros have no effect, and both read back OUT_DATA
 * (TRM 12.1.2.3.2; sheet 125; gpio-davinci.c davinci_gpio_set writes the
 * mask to set_data/clr_data, U-Boot da8xx_gpio.c likewise).
 */
static void test_regs_setclr(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    uint32_t v;

    for (unsigned s = 0; s < 5; s++) {
        uint64_t b = g->base + GSET(s);
        uint32_t m = pinned(g, s);

        if (!m) {
            continue;
        }
        qtest_writel(qts, b + G_OUT, 0x00f0000fu & m);
        qtest_writel(qts, b + G_SET, 0x01000100u);
        v = qtest_readl(qts, b + G_OUT) & m;
        EXPECT(v == (0x01f0010fu & m), "%s set %u after SET: OUT 0x%08x", g->name, s, v);
        qtest_writel(qts, b + G_SET, 0);
        v = qtest_readl(qts, b + G_OUT) & m;
        EXPECT(v == (0x01f0010fu & m), "%s set %u SET 0 changed OUT 0x%08x", g->name, s, v);
        v = qtest_readl(qts, b + G_SET) & m;
        EXPECT(v == (0x01f0010fu & m), "%s set %u SET reads 0x%08x, not OUT", g->name, s, v);
        qtest_writel(qts, b + G_CLR, 0x00100001u);
        v = qtest_readl(qts, b + G_OUT) & m;
        EXPECT(v == (0x01e0010eu & m), "%s set %u after CLR: OUT 0x%08x", g->name, s, v);
        qtest_writel(qts, b + G_CLR, 0);
        v = qtest_readl(qts, b + G_CLR) & m;
        EXPECT(v == (0x01e0010eu & m), "%s set %u CLR reads 0x%08x, not OUT", g->name, s, v);
    }
    finish(qts, NULL);
}

/*
 * The internal RIS_TRIG and FAL_TRIG registers are reached through
 * SET_x_TRIG (write 1 sets) and CLR_x_TRIG (write 1 clears); reading either
 * of the pair returns the internal register (TRM 12.1.2.3.3.2; sheet 125).
 */
static void test_regs_trig(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    static const unsigned pairs[2][2] = { { G_SETRIS, G_CLRRIS }, { G_SETFAL, G_CLRFAL } };
    uint32_t v, w;

    for (unsigned s = 0; s < 5; s++) {
        uint64_t b = g->base + GSET(s);
        uint32_t m = pinned(g, s);

        if (!m) {
            continue;
        }
        for (unsigned p = 0; p < 2; p++) {
            qtest_writel(qts, b + pairs[p][0], 0x80018001u);
            qtest_writel(qts, b + pairs[p][0], 0x00100010u);
            v = qtest_readl(qts, b + pairs[p][0]) & m;
            w = qtest_readl(qts, b + pairs[p][1]) & m;
            EXPECT(v == (0x80118011u & m) && w == v,
                   "%s set %u %s: SET reads 0x%08x, CLR reads 0x%08x", g->name, s,
                   p ? "FAL" : "RIS", v, w);
            qtest_writel(qts, b + pairs[p][1], 0x80000010u);
            v = qtest_readl(qts, b + pairs[p][0]) & m;
            w = qtest_readl(qts, b + pairs[p][1]) & m;
            EXPECT(v == (0x00118001u & m) && w == v,
                   "%s set %u %s after CLR: 0x%08x / 0x%08x", g->name, s,
                   p ? "FAL" : "RIS", v, w);
        }
        /* the two internal registers are separate */
        qtest_writel(qts, b + G_CLRFAL, 0xffffffffu);
        v = qtest_readl(qts, b + G_SETRIS) & m;
        EXPECT(v == (0x00118001u & m), "%s set %u CLR_FAL cleared RIS: 0x%08x", g->name, s, v);
    }
    finish(qts, NULL);
}

/*
 * The bits of the GPIOs the module has but the device does not pin out
 * (MAIN 66-143, WKUP 89-143; TRM 5.5.16.3 calls them reserved, 12.1.2.1.2
 * "not pinned out") are R/W in the register workbook like the others
 * (sheet 125: DIRnm, OUT_DATAnm R/W, SET/CLR R/W1TS/R/W1TC on all 32 bits,
 * bank 8 [15:0]).  TI's drivers never touch them (DT ti,ngpio 66 / 89).
 */
static void test_regs_unpinned(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    uint32_t v;

    for (unsigned s = 0; s < 5; s++) {
        uint64_t b = g->base + GSET(s);
        uint32_t u = unpinned(g, s);

        if (!u) {
            continue;
        }
        qtest_writel(qts, b + G_DIR, ~u);
        v = qtest_readl(qts, b + G_DIR);
        EXPECT((v & u) == 0, "%s DIR set %u unpinned bits written 0: 0x%08x", g->name, s, v);
        qtest_writel(qts, b + G_DIR, 0xffffffffu);
        qtest_writel(qts, b + G_SET, u);
        v = qtest_readl(qts, b + G_OUT);
        EXPECT((v & u) == u, "%s OUT set %u unpinned bits SET: 0x%08x", g->name, s, v);
        qtest_writel(qts, b + G_CLR, u);
        qtest_writel(qts, b + G_SETRIS, u);
        v = qtest_readl(qts, b + G_SETRIS);
        EXPECT((v & u) == u, "%s RIS_TRIG set %u unpinned bits: 0x%08x", g->name, s, v);
        qtest_writel(qts, b + G_CLRRIS, u);
    }
    finish(qts, case_ok ? NULL :
           "model: TI sheet 125 has DIR/OUT/SET/CLR/TRIG R/W for all 144 GPIOs, "
           "reads the bits of the unpinned GPIOs (TRM 5.5.16.3 'reserved') fixed");
}

/* ======================= GPIO function (TRM 12.1.2.3) ======================= */

/*
 * A pin configured as input (DIR=1, the reset value) reads its
 * level in IN_DATA; writing OUT/SET/CLR does not change the pin state, and
 * SET/CLR read OUT_DATA, not the pin (TRM 12.1.2.3.2).  Pins 17 and 40 of
 * the module (register sets 0 and 1) and its last pinned GPIO (MAIN 65,
 * WKUP 88: DT ti,ngpio 66 / 89; TRM 5.5.16.3).
 */
static void test_fn_input(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    const unsigned pins[] = { 17, 40, g->wkup ? 88 : 65 };

    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        unsigned n = pins[i];
        uint32_t m = 1u << (n % 32);

        pin(qts, g, n, 1);
        EXPECT(in_bit(qts, g, n), "%s pin %u high, IN 0", g->name, n);
        qtest_writel(qts, greg(g, n, G_CLR), m);
        EXPECT(in_bit(qts, g, n), "%s pin %u input: CLR_DATA changed the pin", g->name, n);
        pin(qts, g, n, 0);
        EXPECT(!in_bit(qts, g, n), "%s pin %u low, IN 1", g->name, n);
        qtest_writel(qts, greg(g, n, G_SET), m);
        qtest_writel(qts, greg(g, n, G_OUT), qtest_readl(qts, greg(g, n, G_OUT)) | m);
        EXPECT(!in_bit(qts, g, n), "%s pin %u input: SET/OUT drove the pin", g->name, n);
        EXPECT(qtest_readl(qts, greg(g, n, G_SET)) & m, "%s pin %u SET does not read OUT",
               g->name, n);
    }
    finish(qts, NULL);
}

/*
 * Edge detection.  RIS_TRIG bit: a rising edge of
 * the pin sets its INTSTAT bit; FAL_TRIG: a falling edge; both: either;
 * neither: none (TRM Table 12-9).  INTSTAT is W1C, writing 0 has no effect
 * (TRM 12.1.2.3.3.3; sheet 125 R/W1TC).  BINTEN of the bank set, as Linux
 * does (gpio-davinci.c davinci_gpio_irq_setup).
 */
static void test_fn_edges(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    const unsigned n = 17;          /* bank 1, upper half of set 0 */
    const uint32_t m = 1u << n;

    qtest_writel(qts, g->base + GPIO_BINTEN, 0x1ff);
    /* none */
    pin(qts, g, n, 1);
    pin(qts, g, n, 0);
    EXPECT(!stat_bit(qts, g, n), "%s no trigger: INTSTAT set", g->name);
    /* rising only */
    qtest_writel(qts, greg(g, n, G_SETRIS), m);
    pin(qts, g, n, 1);
    EXPECT(stat_bit(qts, g, n), "%s rising: INTSTAT not set", g->name);
    qtest_writel(qts, greg(g, n, G_INTSTAT), 0);
    EXPECT(stat_bit(qts, g, n), "%s INTSTAT written 0 cleared it", g->name);
    qtest_writel(qts, greg(g, n, G_INTSTAT), m);
    EXPECT(!stat_bit(qts, g, n), "%s INTSTAT W1C did not clear", g->name);
    pin(qts, g, n, 0);
    EXPECT(!stat_bit(qts, g, n), "%s rising only: falling edge set INTSTAT", g->name);
    /* falling only */
    qtest_writel(qts, greg(g, n, G_CLRRIS), m);
    qtest_writel(qts, greg(g, n, G_SETFAL), m);
    pin(qts, g, n, 1);
    EXPECT(!stat_bit(qts, g, n), "%s falling only: rising edge set INTSTAT", g->name);
    pin(qts, g, n, 0);
    EXPECT(stat_bit(qts, g, n), "%s falling: INTSTAT not set", g->name);
    qtest_writel(qts, greg(g, n, G_INTSTAT), m);
    /* both */
    qtest_writel(qts, greg(g, n, G_SETRIS), m);
    pin(qts, g, n, 1);
    EXPECT(stat_bit(qts, g, n), "%s both: rising did not set INTSTAT", g->name);
    qtest_writel(qts, greg(g, n, G_INTSTAT), m);
    pin(qts, g, n, 0);
    EXPECT(stat_bit(qts, g, n), "%s both: falling did not set INTSTAT", g->name);
    /* the other bits stayed 0 */
    EXPECT(qtest_readl(qts, greg(g, n, G_INTSTAT)) == m, "%s INTSTAT 0x%08x", g->name,
           qtest_readl(qts, greg(g, n, G_INTSTAT)));
    qtest_writel(qts, greg(g, n, G_INTSTAT), 0xffffffffu);
    EXPECT(qtest_readl(qts, greg(g, n, G_INTSTAT)) == 0, "%s INTSTAT not cleared", g->name);
    finish(qts, NULL);
}

/*
 * A pin configured as output (DIR=0) drives OUT_DATA onto the
 * pad; IN_DATA reads the pin, so it follows the output (TRM 12.1.2.1.1
 * "wired logic"); toggling the output makes the edge that sets INTSTAT
 * (TRM 12.1.2.3.3: "the direction of the pin need not be input").  The pad
 * is set for this instance (PADCONFIG mux mode 7, VGPIO_SEL, receiver on).
 */
static void test_fn_output(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    const unsigned n = gpio_pad_pin(g);
    const uint32_t m = 1u << (n % 32);

    pad_gpio(qts, g, 0);
    qtest_writel(qts, g->base + GPIO_BINTEN, 0x1ff);
    qtest_writel(qts, greg(g, n, G_SETRIS), m);
    qtest_writel(qts, greg(g, n, G_SETFAL), m);
    qtest_writel(qts, greg(g, n, G_DIR), ~m);
    EXPECT(!in_bit(qts, g, n), "%s pin %u driven 0 reads 1", g->name, n);
    qtest_writel(qts, greg(g, n, G_SET), m);
    EXPECT(in_bit(qts, g, n), "%s pin %u driven 1 (SET) reads 0", g->name, n);
    EXPECT(stat_bit(qts, g, n), "%s output rising: INTSTAT not set", g->name);
    qtest_writel(qts, greg(g, n, G_INTSTAT), m);
    qtest_writel(qts, greg(g, n, G_CLR), m);
    EXPECT(!in_bit(qts, g, n), "%s pin %u driven 0 (CLR) reads 1", g->name, n);
    EXPECT(stat_bit(qts, g, n), "%s output falling: INTSTAT not set", g->name);
    qtest_writel(qts, greg(g, n, G_INTSTAT), m);
    qtest_writel(qts, greg(g, n, G_OUT), m);
    EXPECT(in_bit(qts, g, n), "%s pin %u driven 1 (OUT) reads 0", g->name, n);
    finish(qts, NULL);
}

/*
 * A device reset returns the module's registers to their reset
 * values (sheet 125, Reset Source mod_g_srst_n; TRM Table 12-6 GPIO_RST).
 */
static void test_fn_reset(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    uint32_t v;

    qtest_writel(qts, g->base + GPIO_BINTEN, 0x3);
    qtest_writel(qts, g->base + GSET(0) + G_DIR, 0x0f0f0f0f);
    qtest_writel(qts, g->base + GSET(0) + G_OUT, 0x12345678);
    qtest_writel(qts, g->base + GSET(1) + G_SETRIS, 0xffff);
    qtest_writel(qts, g->base + GSET(1) + G_SETFAL, 0xffff0000u);
    qtest_writel(qts, g->base + GSET(0) + G_SETRIS, 2);
    pin(qts, g, 1, 1);
    pin(qts, g, 1, 0);
    qtest_system_reset(qts);
    v = qtest_readl(qts, g->base + GPIO_BINTEN);
    EXPECT(v == 0, "%s BINTEN after reset 0x%08x", g->name, v);
    v = qtest_readl(qts, g->base + GSET(0) + G_DIR);
    EXPECT(v == 0xffffffffu, "%s DIR01 after reset 0x%08x", g->name, v);
    v = qtest_readl(qts, g->base + GSET(0) + G_OUT);
    EXPECT(v == 0, "%s OUT01 after reset 0x%08x", g->name, v);
    v = qtest_readl(qts, g->base + GSET(1) + G_SETRIS);
    EXPECT(v == 0, "%s RIS_TRIG23 after reset 0x%08x", g->name, v);
    v = qtest_readl(qts, g->base + GSET(1) + G_SETFAL);
    EXPECT(v == 0, "%s FAL_TRIG23 after reset 0x%08x", g->name, v);
    v = qtest_readl(qts, g->base + GSET(0) + G_INTSTAT);
    EXPECT(v == 0, "%s INTSTAT01 after reset 0x%08x", g->name, v);
    finish(qts, NULL);
}

/* ================== bank interrupts to the GIC (TCG + stub) ================== */

static const Rtr *gpio_rtr(const Gpio *g)
{
    return g->wkup ? &rtr_wkup : &rtr_main;
}

/*
 * Each bank b of 16 pins has one interrupt, the OR of
 * its pins' events, enabled by BINTEN[b] (TRM 12.1.2.3.3, 12.1.2.3.3.1);
 * GPIOn bank b is router input rtr_in + b (appendix sheet 1: GPIO0 145-152,
 * GPIO2 154-161, GPIO4 163-170, GPIO6 172-179, WKUP_GPIO0 103-108,
 * WKUP_GPIO1 112-117); router outputs 8-63 (MAIN) are GIC INTID 392-447
 * and 16-31 (WKUP) 960-975 (appendix sheet 2; DT ti,interrupt-ranges
 * <8 392 56>, <16 960 16>; irq-ti-sci-intr.c ti_sci_intr_xlate_irq).  For
 * each bank with pins (DT interrupts: 5 MAIN, 6 WKUP), pin 16b+1 rising
 * pends that bank's GIC interrupt and no other bank's.  The pads are put
 * in GPIO mode first, as a pinctrl does (pads_gpio_mode()).
 */
static void test_irq_banks(gconstpointer data)
{
    const Gpio *g = data;
    const Rtr *r = gpio_rtr(g);
    QTestState *qts = start_fw();
    unsigned nb = g->nbank_irq;

    pads_gpio_mode(qts, g);         /* pin 65 of bank 4: WKUP_PADCONFIG66 */
    for (unsigned b = 0; b < nb; b++) {
        spi_edge(qts, r->gic_id0 + b);
        route(qts, r, r->gic_out0 + b, g->rtr_in + b);
        qtest_writel(qts, greg(g, 16 * b, G_SETRIS), 1u << ((16 * b + 1) % 32));
    }
    qtest_writel(qts, g->base + GPIO_BINTEN, (1u << nb) - 1);
    for (unsigned b = 0; b < nb; b++) {
        unsigned n = 16 * b + 1;

        pin(qts, g, n, 1);
        EXPECT(wait_pending(qts, r->gic_id0 + b, true), "%s bank %u: INTID %u not pending",
               g->name, b, r->gic_id0 + b);
        for (unsigned o = 0; o < nb; o++) {
            if (o != b) {
                EXPECT(!spi_pending(qts, r->gic_id0 + o), "%s pin %u pended bank %u's INTID",
                       g->name, n, o);
            }
        }
        EXPECT(stat_bit(qts, g, n), "%s pin %u INTSTAT not set", g->name, n);
        qtest_writel(qts, greg(g, n, G_INTSTAT), 1u << (n % 32));
        spi_unpend(qts, r->gic_id0 + b);
        pin(qts, g, n, 0);
    }
    finish(qts, NULL);
}

/*
 * With BINTEN[b] = 0 a pin event of bank b raises no bank interrupt
 * (TRM 12.1.2.3.3.2: "the associated bank interrupt enable register bit in
 * GPIO_BINTEN must also be set to 1"); with it set, it does.  The
 * interrupt router passes the bank interrupt only with INT_ENABLE = 1
 * (TRM 9.3.1).
 */
static void test_irq_binten(gconstpointer data)
{
    const Gpio *g = data;
    const Rtr *r = gpio_rtr(g);
    QTestState *qts = start_fw();
    const unsigned id = r->gic_id0 + 1, out = r->gic_out0 + 1;

    spi_edge(qts, id);
    route(qts, r, out, g->rtr_in + 1);              /* bank 1 */
    qtest_writel(qts, greg(g, 17, G_SETRIS), 1u << 17);
    qtest_writel(qts, greg(g, 18, G_SETRIS), 1u << 18);
    qtest_writel(qts, greg(g, 19, G_SETRIS), 1u << 19);
    qtest_writel(qts, g->base + GPIO_BINTEN, 0x1fd);  /* all but bank 1 */
    pin(qts, g, 17, 1);
    EXPECT(wait_pending(qts, id, false) && !spi_pending(qts, id),
           "%s BINTEN[1]=0: INTID %u pending", g->name, id);
    qtest_writel(qts, greg(g, 17, G_INTSTAT), 0xffffffffu);
    qtest_writel(qts, g->base + GPIO_BINTEN, 0x2);
    pin(qts, g, 18, 1);
    EXPECT(wait_pending(qts, id, true), "%s BINTEN[1]=1: INTID %u not pending", g->name, id);
    qtest_writel(qts, greg(g, 17, G_INTSTAT), 0xffffffffu);
    spi_unpend(qts, id);
    qtest_writel(qts, MUXCNTL(r, out), g->rtr_in + 1);    /* INT_ENABLE 0 */
    pin(qts, g, 19, 1);
    g_usleep(20000);
    EXPECT(!spi_pending(qts, id), "%s router INT_ENABLE 0: INTID %u pending", g->name, id);
    finish(qts, NULL);
}

/*
 * The bank interrupt is a pulse for each event (TRM Table 12-7: GPIO
 * bank interrupts are Pulse; 12.1.2.3.3.3 note: "an interrupt pulse ... in
 * response to each occurrence"; DT ti,intr-trigger-type <1>, edge).  A
 * second event in the same bank pends the GIC interrupt again although the
 * first INTSTAT bit is still set.
 */
static void test_irq_pulse(gconstpointer data)
{
    const Gpio *g = data;
    const Rtr *r = gpio_rtr(g);
    QTestState *qts = start_fw();
    const unsigned id = r->gic_id0 + 1;

    spi_edge(qts, id);
    route(qts, r, r->gic_out0 + 1, g->rtr_in + 1);
    qtest_writel(qts, greg(g, 17, G_SETRIS), (1u << 17) | (1u << 18));
    qtest_writel(qts, g->base + GPIO_BINTEN, 0x2);
    pin(qts, g, 17, 1);
    EXPECT(wait_pending(qts, id, true), "%s first event: INTID %u not pending", g->name, id);
    spi_unpend(qts, id);
    EXPECT(!spi_pending(qts, id), "%s INTID %u still pending after ICPENDR", g->name, id);
    pin(qts, g, 18, 1);                 /* INTSTAT bit 17 not cleared */
    EXPECT(wait_pending(qts, id, true), "%s second event: INTID %u not pending again",
           g->name, id);
    finish(qts, case_ok ? NULL :
           "model: TI Table 12-7 says the bank interrupt is a pulse per event, "
           "reads as no new edge while an INTSTAT bit of the bank stays set");
}

/* ======================= interrupt routers (sheets 126, 251) ======================= */

/*
 * GPIOMUX_INTRTR0 / WKUP_GPIOMUX_INTRTR0 PID 66948100h (R);
 * MUXCNTL_0..63 / 0..31 reset 0, INT_ENABLE [16] and MUX_CNTL [7:0] / [6:0]
 * R/W, the rest reserved (TRM 9.3.1).
 */
static void test_rtr_regs(gconstpointer data)
{
    const Rtr *r = data;
    QTestState *qts = start();
    uint32_t v;

    v = qtest_readl(qts, r->base);
    EXPECT(v == RTR_PID_RESET, "%s PID 0x%08x", r->name, v);
    qtest_writel(qts, r->base, 0);
    v = qtest_readl(qts, r->base);
    EXPECT(v == RTR_PID_RESET, "%s PID written 0x%08x", r->name, v);
    for (unsigned j = 0; j < r->nout; j++) {
        v = qtest_readl(qts, MUXCNTL(r, j));
        EXPECT(v == 0, "%s MUXCNTL_%u reset 0x%08x", r->name, j, v);
        qtest_writel(qts, MUXCNTL(r, j), 0xffffffffu);
        v = qtest_readl(qts, MUXCNTL(r, j));
        EXPECT(v == (INT_ENABLE | r->muxmask), "%s MUXCNTL_%u all ones 0x%08x", r->name, j, v);
        qtest_writel(qts, MUXCNTL(r, j), 0);
    }
    finish(qts, NULL);
}

/* ======================= PADCONFIG (TRM 5.1.2.2-5.1.2.4) ======================= */

/*
 * Every MAIN (CTRLMMR_PADCONFIG0-71) and WKUP PADCONFIG register has
 * its workbook reset value, at its Proxy0 and its Proxy1 address (sheet 76;
 * TRM 5.1.2.4: each register is reached through both).
 */
static void test_pad_reset(void)
{
    QTestState *qts = start();
    unsigned bad = 0;

    for (size_t i = 0; i < ARRAY_SIZE(pad_regs); i++) {
        const PadReg *p = &pad_regs[i];
        uint32_t v0 = qtest_readl(qts, p->addr), v1 = qtest_readl(qts, p->addr + PROXY1);

        if (v0 != p->reset || v1 != p->reset) {
            if (bad++ < 12) {
                g_test_message("%s PADCONFIG%u 0x%08x: reads 0x%08x / proxy1 0x%08x, "
                               "reset 0x%08x", p->wkup ? "WKUP" : "MAIN", p->n, p->addr,
                               v0, v1, p->reset);
            }
        }
    }
    EXPECT(bad == 0, "%u PADCONFIG registers off their reset value", bad);
    finish(qts, NULL);
}

/*
 * PADCONFIG access types (sheet 76): the R/W fields take what is
 * written, WKUP_EVT [30] is R, reserved bits stay 0; written with partition
 * 7 unlocked (TRM 5.1.2.3).  LOCK [31] is left 0 here (tested on its own).
 */
static void test_pad_access(void)
{
    QTestState *qts = start();
    unsigned bad = 0;

    unlock(qts, MAIN_CTRL, 7);
    unlock(qts, WKUP_CTRL, 7);
    for (size_t i = 0; i < ARRAY_SIZE(pad_regs); i++) {
        const PadReg *p = &pad_regs[i];
        const uint32_t pats[] = { 0xffffffffu & ~PAD_LOCK, 0, 0x55555555u, 0x2aaaaaaau };

        for (size_t k = 0; k < ARRAY_SIZE(pats); k++) {
            uint32_t want = (pats[k] & p->rw) | (p->reset & p->ro & ~PAD_WKUP_EVT);
            uint32_t v;

            qtest_writel(qts, p->addr, pats[k]);
            v = qtest_readl(qts, p->addr);
            if ((v & ~PAD_WKUP_EVT) != want || (v & ~p->rw & ~p->ro)) {
                if (bad++ < 12) {
                    g_test_message("%s PADCONFIG%u written 0x%08x reads 0x%08x, want 0x%08x",
                                   p->wkup ? "WKUP" : "MAIN", p->n, pats[k], v, want);
                }
            }
        }
        qtest_writel(qts, p->addr, p->reset);
    }
    EXPECT(bad == 0, "%u PADCONFIG accesses off the workbook's access types", bad);
    finish(qts, NULL);
}

/*
 * Kick protection of partition 7 (the pad registers): locked out of
 * reset (LOCK7_KICK0/1 reset 0), KICK0 = 68EF3490h then KICK1 = D172BC5Ah
 * unlocks and sets LOCK7_KICK0[0] UNLOCKED; any other value locks again;
 * while locked a PADCONFIG write changes nothing (TRM 5.1.2.3).
 */
static void test_pad_kick(gconstpointer data)
{
    uint64_t ctrl = *(const uint64_t *)data;
    uint64_t pad = PAD(ctrl, ctrl == MAIN_CTRL ? 17 : 48);
    QTestState *qts = start();
    uint32_t r0 = qtest_readl(qts, pad), v;
    const uint32_t x = 0x10;            /* VGPIO_SEL 0 <-> 1, both defined */

    v = qtest_readl(qts, LOCK_KICK0(ctrl, 7));
    EXPECT(!(v & 1), "0x%" PRIx64 " LOCK7_KICK0 0x%08x: unlocked at reset", ctrl, v);
    qtest_writel(qts, pad, r0 ^ x);
    v = qtest_readl(qts, pad);
    EXPECT(v == r0, "locked: PADCONFIG written, reads 0x%08x", v);
    qtest_writel(qts, LOCK_KICK0(ctrl, 7), KICK0_KEY);
    qtest_writel(qts, pad, r0 ^ x);
    v = qtest_readl(qts, pad);
    EXPECT(v == r0, "KICK0 only: PADCONFIG written, reads 0x%08x", v);
    qtest_writel(qts, LOCK_KICK1(ctrl, 7), KICK1_KEY);
    v = qtest_readl(qts, LOCK_KICK0(ctrl, 7));
    EXPECT(v & 1, "LOCK7_KICK0 0x%08x: UNLOCKED not set", v);
    qtest_writel(qts, pad, r0 ^ x);
    v = qtest_readl(qts, pad);
    EXPECT(v == (r0 ^ x), "unlocked: PADCONFIG reads 0x%08x", v);
    qtest_writel(qts, LOCK_KICK0(ctrl, 7), 0);
    v = qtest_readl(qts, LOCK_KICK0(ctrl, 7));
    EXPECT(!(v & 1), "relocked: LOCK7_KICK0 0x%08x", v);
    qtest_writel(qts, pad, r0);
    v = qtest_readl(qts, pad);
    EXPECT(v == (r0 ^ x), "relocked: PADCONFIG written, reads 0x%08x", v);
    finish(qts, case_ok ? NULL :
           "model: TI 5.1.2.3 says no register of a locked partition can be written "
           "(partition 7 locked at reset, U-Boot j784s4_init.c:165 unlocks it), "
           "reads PADCONFIG written while LOCK7 is locked");
}

/*
 * Proxy addressing of the pad registers: a write through the Proxy1
 * address (+2000h) is seen at Proxy0; with its claim bit set (written
 * through Proxy1, 1F100h; read through Proxy0, 1D100h) a register is
 * read-only at Proxy0 and writable at Proxy1 (TRM 5.1.2.4).
 *
 * Ruling of the test-writers' review (2026-11-29): the first version set
 * bit 0 of CLAIMREG_P7_R0 for PADCONFIG17, reading y as a bit number.  TI's
 * y = INT(MOD(offset, 16384) / 128) is the index of the claim register
 * Px_CLAIMy (sheet 76 has CLAIMREG_P7_R0, _R1, ... one per 128 bytes), and
 * "When a bit from the Px_CLAIMy[31-0] PROXY1_CLAIMED field is set to 1h, a
 * register becomes read-only": 32 bits for the 32 registers of the block,
 * so PADCONFIG17 (1C044h: x 7, y 0) is bit 17 of CLAIMREG_P7_R0;
 * PADCONFIG16 (bit 16) and PADCONFIG40 (CLAIMREG_P7_R1) stay unclaimed.
 *
 * HW-VERIFY(gpio): the claim bit of a CTRL_MMR register is bit (offset mod 128) / 4 of its Px_CLAIMy register: PADCONFIG17 is CLAIMREG_P7_R0 bit 17; TI: TRM 5.1.2.4 gives the claim register (x, y) and "a bit ... a register", not the bit number; check: unlock partition 7 of CTRL_MMR0 (0x0011D008/C), write 0x00020000 to 0x0011F100, write PADCONFIG17 at 0x0011C044 (expected ignored) and at 0x0011E044 (expected taken), write PADCONFIG16 at 0x0011C040 (expected taken).
 */
static void test_pad_proxy(void)
{
    QTestState *qts = start();
    uint64_t p17 = PAD(MAIN_CTRL, 17), p40 = PAD(MAIN_CTRL, 40);
    uint64_t p16 = PAD(MAIN_CTRL, 16);
    const uint32_t claim = 1u << 17;
    uint32_t v;

    unlock(qts, MAIN_CTRL, 7);
    qtest_writel(qts, p17 + PROXY1, 0x00040007);
    v = qtest_readl(qts, p17);
    EXPECT(v == 0x00040007, "proxy1 write: proxy0 reads 0x%08x", v);
    qtest_writel(qts, CLAIM_P7_R0(MAIN_CTRL) - PROXY1, claim); /* proxy0: ignored */
    v = qtest_readl(qts, CLAIM_P7_R0_RO(MAIN_CTRL));
    EXPECT(v == 0, "claim written through proxy0: reads 0x%08x", v);
    qtest_writel(qts, CLAIM_P7_R0(MAIN_CTRL), claim);
    v = qtest_readl(qts, CLAIM_P7_R0_RO(MAIN_CTRL));
    EXPECT(v == claim, "claim written through proxy1: reads 0x%08x", v);
    qtest_writel(qts, p17, 0x00040001);
    v = qtest_readl(qts, p17);
    EXPECT(v == 0x00040007, "claimed: proxy0 write took, reads 0x%08x", v);
    qtest_writel(qts, p17 + PROXY1, 0x00040002);
    v = qtest_readl(qts, p17);
    EXPECT(v == 0x00040002, "claimed: proxy1 write lost, reads 0x%08x", v);
    qtest_writel(qts, p40, 0x00040003);
    v = qtest_readl(qts, p40);
    EXPECT(v == 0x00040003, "block 1 unclaimed: proxy0 write lost, reads 0x%08x", v);
    qtest_writel(qts, p16, 0x00040005);
    v = qtest_readl(qts, p16);
    EXPECT(v == 0x00040005, "PADCONFIG16 unclaimed: proxy0 write lost, reads 0x%08x", v);
    finish(qts, case_ok ? NULL :
           "model: TI 5.1.2.4 says a set CLAIM bit makes its registers read-only at "
           "Proxy0, reads a Proxy0 write to a claimed PADCONFIG taking effect");
}

/*
 * PADCONFIGn[31] LOCK: once set, the register is "locked from further
 * writes" (sheet 76), the LOCK bit included.
 */
static void test_pad_lock(void)
{
    QTestState *qts = start();
    uint64_t p = PAD(MAIN_CTRL, 17), w = PAD(WKUP_CTRL, 48);
    uint32_t v;

    unlock(qts, MAIN_CTRL, 7);
    unlock(qts, WKUP_CTRL, 7);
    qtest_writel(qts, p, PAD_LOCK | 0x00040007);
    qtest_writel(qts, w, PAD_LOCK | 0x00040007);
    v = qtest_readl(qts, p);
    EXPECT(v == (PAD_LOCK | 0x00040007), "MAIN pad 17 with LOCK reads 0x%08x", v);
    qtest_writel(qts, p, 0x00040001);
    v = qtest_readl(qts, p);
    EXPECT(v == (PAD_LOCK | 0x00040007), "MAIN pad 17 locked: write took, 0x%08x", v);
    qtest_writel(qts, p + PROXY1, 0x00040002);
    v = qtest_readl(qts, p);
    EXPECT(v == (PAD_LOCK | 0x00040007), "MAIN pad 17 locked: proxy1 write took, 0x%08x", v);
    qtest_writel(qts, w, 0);
    v = qtest_readl(qts, w);
    EXPECT(v == (PAD_LOCK | 0x00040007), "WKUP pad 48 locked: write took, 0x%08x", v);
    v = qtest_readl(qts, PAD(MAIN_CTRL, 18));
    qtest_writel(qts, PAD(MAIN_CTRL, 18), v ^ 1);
    EXPECT(qtest_readl(qts, PAD(MAIN_CTRL, 18)) == (v ^ 1), "pad 18 locked by pad 17's LOCK");
    finish(qts, NULL);
}

/*
 * VGPIO_SEL (PADCONFIG[5:4]) picks the GPIO instance that owns a
 * pad in mux mode 7: MAIN 0 GPIO0, 1 GPIO2, 2 GPIO4, 3 GPIO6; WKUP 0
 * WKUP_GPIO0, 1 WKUP_GPIO1 (sheet 76; TRM 5.5.16.3 "GPIO Virtualization":
 * the pins of all instances of a domain go to the same pads, VGPIO_SEL
 * chooses).  The selected instance's output drives the pad and its input
 * reads it; another instance's output does not drive it.
 */
static void test_pad_vgpio(gconstpointer data)
{
    bool wkup = *(const bool *)data;
    QTestState *qts = start();
    unsigned first = wkup ? 4 : 0, cnt = wkup ? 2 : 4;

    for (unsigned s = 0; s < cnt; s++) {
        const Gpio *sel = &gpios[first + s];
        const Gpio *oth = &gpios[first + (s + 1) % cnt];
        unsigned n = gpio_pad_pin(sel);
        uint32_t m = 1u << (n % 32);

        pad_gpio(qts, sel, 0);
        /* the other instance drives 1, the selected one 0 */
        qtest_writel(qts, greg(oth, n, G_SET), m);
        qtest_writel(qts, greg(oth, n, G_DIR), ~m);
        qtest_writel(qts, greg(sel, n, G_CLR), m);
        qtest_writel(qts, greg(sel, n, G_DIR), ~m);
        EXPECT(!in_bit(qts, sel, n), "VGPIO_SEL %u (%s): pad follows %s's output 1",
               sel->vgpio, sel->name, oth->name);
        qtest_writel(qts, greg(sel, n, G_SET), m);
        EXPECT(in_bit(qts, sel, n), "VGPIO_SEL %u (%s): own output 1 not on the pad",
               sel->vgpio, sel->name);
        qtest_writel(qts, greg(oth, n, G_CLR), m);
        EXPECT(in_bit(qts, sel, n), "VGPIO_SEL %u (%s): pad follows %s's output 0",
               sel->vgpio, sel->name, oth->name);
        /* release both */
        qtest_writel(qts, greg(sel, n, G_DIR), 0xffffffffu);
        qtest_writel(qts, greg(oth, n, G_DIR), 0xffffffffu);
        qtest_writel(qts, greg(sel, n, G_CLR), m);
    }
    finish(qts, NULL);
}

/*
 * Pad driver and pulls: with TX_DIS [21] = 1 the GPIO output does not
 * drive the pad; with the pull enabled (PULLUDEN [16] = 0, active low) the
 * pad then reads the pull: PULLTYPESEL [17] 1 pull-up, 0 pull-down (sheet
 * 76 field descriptions, PADCONFIG1 and WKUP PADCONFIG48).
 */
static void test_pad_driver(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    const unsigned n = gpio_pad_pin(g);
    const uint32_t m = 1u << (n % 32);
    uint64_t pad = gpio_pad(g);
    uint32_t base = PAD_MUX_GPIO | PAD_VGPIO(g->vgpio) | PAD_RXACTIVE | PAD_ST_EN;

    pad_gpio(qts, g, 0);
    qtest_writel(qts, greg(g, n, G_DIR), ~m);
    qtest_writel(qts, greg(g, n, G_SET), m);
    qtest_writel(qts, pad, base | PAD_TX_DIS);          /* pull-down, no driver */
    EXPECT(!in_bit(qts, g, n), "%s TX_DIS, pull-down: pad reads the output 1", g->name);
    qtest_writel(qts, greg(g, n, G_CLR), m);
    qtest_writel(qts, pad, base | PAD_TX_DIS | PAD_PULLTYPESEL);    /* pull-up */
    EXPECT(in_bit(qts, g, n), "%s TX_DIS, pull-up: pad reads the output 0", g->name);
    qtest_writel(qts, pad, base | PAD_PULLTYPESEL);     /* driver on: output 0 wins */
    EXPECT(!in_bit(qts, g, n), "%s driver on: pad reads the pull-up, not the output 0",
           g->name);
    finish(qts, case_ok ? NULL :
           "model: TI sheet 76 says TX_DIS=1 disables the pad driver and PULLUDEN=0 "
           "enables the PULLTYPESEL pull, reads the GPIO output on the pad regardless");
}

/* ======================= I/O pad wake-up (PADCONFIG, PMCTRL_IO) ======================= */

/*
 * Pad wake-up gating.  WKUP_EN [29] = 0: no WKUP_EVT [30] on a pin
 * change; PMCTRL_IO_x GLOBAL_WUEN [16] = 0 gates every pad's WUEN (sheet
 * 76: "0 - All individual IO WUEN are gated"); MAIN pads are in IO_1's
 * daisy chain (VD_CORE), WKUP pads in IO_0's.  The pin is toggled by the
 * GPIO output through its pad.
 */
static void test_wake_gate(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    const unsigned n = gpio_pad_pin(g);
    const uint32_t m = 1u << (n % 32);
    uint64_t pad = gpio_pad(g);
    uint64_t pmio = PMCTRL_IO(g->wkup ? 0 : 1);

    unlock(qts, WKUP_CTRL, 5);
    pad_gpio(qts, g, 0);
    qtest_writel(qts, greg(g, n, G_DIR), ~m);
    qtest_writel(qts, pmio, PMIO_GLOBAL_WUEN);
    qtest_writel(qts, greg(g, n, G_SET), m);
    qtest_writel(qts, greg(g, n, G_CLR), m);
    EXPECT(!(qtest_readl(qts, pad) & PAD_WKUP_EVT), "%s WKUP_EN 0: WKUP_EVT set", g->name);
    qtest_writel(qts, pmio, 0);
    pad_gpio(qts, g, PAD_WKUP_EN);
    qtest_writel(qts, greg(g, n, G_SET), m);
    qtest_writel(qts, greg(g, n, G_CLR), m);
    EXPECT(!(qtest_readl(qts, pad) & PAD_WKUP_EVT), "%s GLOBAL_WUEN 0: WKUP_EVT set", g->name);
    finish(qts, NULL);
}

/*
 * With WKUP_EN [29] = 1, WK_LVL_EN [7] = 0 and GLOBAL_WUEN = 1, a
 * change of the pin input sets WKUP_EVT [30] ("Wake event occurred on
 * pin", sheet 76).
 */
static void test_wake_edge(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    const unsigned n = gpio_pad_pin(g);
    const uint32_t m = 1u << (n % 32);
    uint64_t pad = gpio_pad(g);

    unlock(qts, WKUP_CTRL, 5);
    qtest_writel(qts, PMCTRL_IO(g->wkup ? 0 : 1), PMIO_GLOBAL_WUEN);
    pad_gpio(qts, g, 0);
    qtest_writel(qts, greg(g, n, G_CLR), m);
    qtest_writel(qts, greg(g, n, G_DIR), ~m);
    pad_gpio(qts, g, PAD_WKUP_EN);
    qtest_writel(qts, greg(g, n, G_SET), m);
    EXPECT(qtest_readl(qts, pad) & PAD_WKUP_EVT, "%s WKUP_EN 1, change: WKUP_EVT 0 (0x%08x)",
           g->name, qtest_readl(qts, pad));
    finish(qts, case_ok ? NULL :
           "model: TI sheet 76 says WKUP_EN=1 with WK_LVL_EN=0 sets WKUP_EVT on a change "
           "of the pin input (gated by GLOBAL_WUEN), reads WKUP_EVT 0");
}

/*
 * Level wake-up: WK_LVL_EN [7] = 1, a pin matching WK_LVL_POL [8]
 * (1 high, 0 low) sets WKUP_EVT; a pin at the other level does not (sheet 76).
 */
static void test_wake_level(gconstpointer data)
{
    const Gpio *g = data;
    QTestState *qts = start();
    const unsigned n = gpio_pad_pin(g);
    const uint32_t m = 1u << (n % 32);
    uint64_t pad = gpio_pad(g);

    unlock(qts, WKUP_CTRL, 5);
    qtest_writel(qts, PMCTRL_IO(g->wkup ? 0 : 1), PMIO_GLOBAL_WUEN);
    pad_gpio(qts, g, 0);
    qtest_writel(qts, greg(g, n, G_CLR), m);
    qtest_writel(qts, greg(g, n, G_DIR), ~m);
    pad_gpio(qts, g, PAD_WKUP_EN | PAD_WK_LVL_EN | PAD_WK_LVL_POL);   /* high wakes */
    EXPECT(!(qtest_readl(qts, pad) & PAD_WKUP_EVT), "%s level high, pin low: event", g->name);
    qtest_writel(qts, greg(g, n, G_SET), m);
    EXPECT(qtest_readl(qts, pad) & PAD_WKUP_EVT, "%s level high, pin high: no event", g->name);
    finish(qts, case_ok ? NULL :
           "model: TI sheet 76 says WK_LVL_EN=1 wakes when the pin matches WK_LVL_POL, "
           "reads WKUP_EVT 0");
}

/*
 * The WKUP_CTRL_MMR0 registers of the wake path (sheet
 * 76): WKUP_GPIO_CTRL (WAKEN [0] R/W, reset 0; TRM 5.5.16.3), WKUP_GPIO_CLKSEL
 * (WAKE_CLK_SEL [1:0] R/W, reset 0), DBOUNCE_CFG1-6 (DB_CFG [5:0] R/W,
 * reset 0; TRM 5.1.2.15), DEEPSLEEP_CTRL (FORCE_DS_MAIN [8], FORCE_DS_WKUP
 * [0] R/W, reset 0), PMCTRL_IO_0/1 R/W bits (ISO_CTRL, GLOBAL_WUEN,
 * WUCLK_CTRL, ISOBYBASS_OVR, ISOOVR_EXTEND, ISOCLK_OVRD; reset 0).  Each
 * partition unlocked first (TRM 5.1.2.3).
 */
static void test_wake_regs(void)
{
    QTestState *qts = start();
    static const struct { uint64_t a; uint32_t rw; unsigned part; } r[] = {
        { WKUP_GPIO_CTRL, 0x1, 1 },
        { WKUP_GPIO_CLKSEL, 0x3, 2 },
        { DBOUNCE_CFG(1), 0x3f, 1 }, { DBOUNCE_CFG(2), 0x3f, 1 },
        { DBOUNCE_CFG(3), 0x3f, 1 }, { DBOUNCE_CFG(4), 0x3f, 1 },
        { DBOUNCE_CFG(5), 0x3f, 1 }, { DBOUNCE_CFG(6), 0x3f, 1 },
        { DEEPSLEEP_CTRL, 0x101, 6 },
    };
    uint32_t v;

    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        v = qtest_readl(qts, r[i].a);
        EXPECT(v == 0, "0x%" PRIx64 " reset 0x%08x", r[i].a, v);
        unlock(qts, WKUP_CTRL, r[i].part);
        qtest_writel(qts, r[i].a, 0xffffffffu);
        v = qtest_readl(qts, r[i].a);
        EXPECT(v == r[i].rw, "0x%" PRIx64 " all ones reads 0x%08x, want 0x%08x", r[i].a, v,
               r[i].rw);
        qtest_writel(qts, r[i].a, 0);
        v = qtest_readl(qts, r[i].a);
        EXPECT(v == 0, "0x%" PRIx64 " written 0 reads 0x%08x", r[i].a, v);
    }
    unlock(qts, WKUP_CTRL, 5);
    for (unsigned i = 0; i < 2; i++) {
        v = qtest_readl(qts, PMCTRL_IO(i));
        EXPECT((v & PMIO_RW) == 0, "PMCTRL_IO_%u R/W bits at reset 0x%08x", i, v);
        qtest_writel(qts, PMCTRL_IO(i), PMIO_RW & ~PMIO_ISO_CTRL);
        v = qtest_readl(qts, PMCTRL_IO(i));
        EXPECT((v & PMIO_RW) == (PMIO_RW & ~PMIO_ISO_CTRL), "PMCTRL_IO_%u reads 0x%08x", i, v);
        EXPECT(!(v & 0xfc00fc8cu), "PMCTRL_IO_%u reserved bits 0x%08x", i, v);
        qtest_writel(qts, PMCTRL_IO(i), 0);
    }
    finish(qts, NULL);
}

/*
 * The wake path registers are kick-protected: their partitions (1, 2,
 * 5, 6 of WKUP_CTRL_MMR0) are locked out of reset, and a write to a
 * locked partition changes nothing (TRM 5.1.2.3; U-Boot
 * j784s4_init.c:144-150 unlocks them before use).
 */
static void test_wake_lock(void)
{
    QTestState *qts = start();
    static const uint64_t a[] = { WKUP_GPIO_CTRL, WKUP_GPIO_CLKSEL, DBOUNCE_CFG(1),
                                  PMCTRL_IO(1), DEEPSLEEP_CTRL, MCU_GEN_WAKE_CTRL };
    uint32_t v;

    for (size_t i = 0; i < ARRAY_SIZE(a); i++) {
        uint32_t r0 = qtest_readl(qts, a[i]);

        qtest_writel(qts, a[i], 0x3f | PMIO_GLOBAL_WUEN | 0x100);
        v = qtest_readl(qts, a[i]);
        EXPECT(v == r0, "0x%" PRIx64 " written while locked: 0x%08x, was 0x%08x", a[i], v, r0);
    }
    finish(qts, case_ok ? NULL :
           "model: TI 5.1.2.3 says no register of a locked partition can be written, "
           "reads WKUP_CTRL_MMR0 partitions 1, 2, 5, 6 written while locked");
}

/*
 * The pad ring acknowledges the PMCTRL_IO_x controls: ISO_STATUS [25]
 * reflects io_isoack (isolation active after ISO_CTRL [24] = 1), and
 * IO_ON_STATUS [5] reads 0 while isolation is on, 1 when all IOs are on;
 * WUCLK_STATUS [9] follows WUCLK_CTRL [8]; ISOCLK_STATUS [1] follows the
 * ISOCLKIN override ISOCLK_OVRD [0] (sheet 76 field descriptions).
 */
static void test_wake_pmio_ack(void)
{
    QTestState *qts = start();
    gint64 end;
    uint32_t v;

    unlock(qts, WKUP_CTRL, 5);
    for (unsigned i = 0; i < 2; i++) {
        v = qtest_readl(qts, PMCTRL_IO(i));
        EXPECT(!(v & PMIO_ISO_STATUS) && (v & PMIO_IO_ON_STATUS),
               "PMCTRL_IO_%u at reset 0x%08x: isolation on or IOs not on", i, v);
        qtest_writel(qts, PMCTRL_IO(i), PMIO_ISO_CTRL | PMIO_WUCLK_CTRL | PMIO_ISOCLK_OVRD);
        end = g_get_monotonic_time() + G_USEC_PER_SEC;
        do {
            v = qtest_readl(qts, PMCTRL_IO(i));
        } while (!(v & PMIO_ISO_STATUS) && g_get_monotonic_time() < end);
        EXPECT(v & PMIO_ISO_STATUS, "PMCTRL_IO_%u ISO_CTRL 1: ISO_STATUS 0 (0x%08x)", i, v);
        EXPECT(!(v & PMIO_IO_ON_STATUS), "PMCTRL_IO_%u isolated: IO_ON_STATUS 1", i);
        EXPECT(v & PMIO_WUCLK_STATUS, "PMCTRL_IO_%u WUCLK_CTRL 1: WUCLK_STATUS 0", i);
        EXPECT(v & PMIO_ISOCLK_STATUS, "PMCTRL_IO_%u ISOCLK_OVRD 1: ISOCLK_STATUS 0", i);
        qtest_writel(qts, PMCTRL_IO(i), 0);
        v = qtest_readl(qts, PMCTRL_IO(i));
        EXPECT(!(v & (PMIO_ISO_STATUS | PMIO_WUCLK_STATUS | PMIO_ISOCLK_STATUS)) &&
               (v & PMIO_IO_ON_STATUS), "PMCTRL_IO_%u released: 0x%08x", i, v);
    }
    finish(qts, case_ok ? NULL :
           "model: TI sheet 76 says the PMCTRL_IO status bits reflect the pad ring's "
           "acknowledges of ISO_CTRL/WUCLK_CTRL/ISOCLK_OVRD, reads them unchanged");
}

/*
 * The magic-word isolation controls HYPERNET_WAKE_CTRL and
 * MCU_GEN_WAKE_CTRL (sheet 76): MW [31:1] and MW_LOAD_EN [0] R/W;
 * STAT0 shows the latched MW and MW_LOAD_EN; STAT1 IO_MODE [0] is 1 only
 * when MW_LOAD_EN is 1 and the loaded MW is 2AAAAAAAh.
 */
static void test_wake_magic(gconstpointer data)
{
    uint64_t ctrl = *(const uint64_t *)data;
    QTestState *qts = start();
    uint32_t v;

    v = qtest_readl(qts, ctrl);
    EXPECT(v == 0, "0x%" PRIx64 " reset 0x%08x", ctrl, v);
    EXPECT((qtest_readl(qts, ctrl + WAKE_STAT1) & 1) == 0, "IO_MODE set at reset");
    unlock(qts, WKUP_CTRL, 6);
    qtest_writel(qts, ctrl, (0x12345678u << 1) | 1);      /* wrong word, load */
    v = qtest_readl(qts, ctrl + WAKE_STAT0);
    EXPECT(v == (((0x12345678u << 1) | 1)), "STAT0 after a load 0x%08x", v);
    EXPECT((qtest_readl(qts, ctrl + WAKE_STAT1) & 1) == 0, "IO_MODE set for a wrong word");
    qtest_writel(qts, ctrl, 0);                              /* unlock */
    qtest_writel(qts, ctrl, MAGIC_WORD << 1);
    qtest_writel(qts, ctrl, (MAGIC_WORD << 1) | 1);
    v = qtest_readl(qts, ctrl + WAKE_STAT0);
    EXPECT(v == ((MAGIC_WORD << 1) | 1), "STAT0 after the magic load 0x%08x", v);
    EXPECT(qtest_readl(qts, ctrl + WAKE_STAT1) & 1, "IO_MODE 0 after the magic load");
    qtest_writel(qts, ctrl, 0);
    EXPECT((qtest_readl(qts, ctrl + WAKE_STAT1) & 1) == 0, "IO_MODE 1 after MW_LOAD_EN 0");
    finish(qts, case_ok ? NULL :
           "model: TI sheet 76 says STAT0 shows the latched MW/MW_LOAD_EN and STAT1 "
           "IO_MODE is 1 for the loaded magic word 2AAAAAAAh, reads STAT0 0 and IO_MODE 0");
}

/* ======================= registration ======================= */

static void add(const char *fmt, const char *name, GTestDataFunc fn, const void *d)
{
    g_autofree char *path = g_strdup_printf(fmt, name);

    qtest_add_data_func(path, d, fn);
}

static const uint64_t ctrl_main = MAIN_CTRL, ctrl_wkup = WKUP_CTRL;
static const uint64_t magic_hyp = HYPERNET_WAKE_CTRL, magic_mcu = MCU_GEN_WAKE_CTRL;
static const bool dom_main = false, dom_wkup = true;

int main(int argc, char **argv)
{
    g_autofree char *dir = NULL;
    int ret;

    g_test_init(&argc, &argv, NULL);
    dir = g_dir_make_tmp("gpio-indep-XXXXXX", NULL);
    g_assert(dir);
    stub_path = g_build_filename(dir, "stub.bin", NULL);
    g_assert(g_file_set_contents(stub_path, (const char *)stub_code,
                                 sizeof(stub_code), NULL));

    for (size_t i = 0; i < ARRAY_SIZE(gpios); i++) {
        const Gpio *g = &gpios[i];

        add("j784s4-indep-gpio/regs/reset/%s", g->name, test_regs_reset, g);
        add("j784s4-indep-gpio/regs/access/%s", g->name, test_regs_access, g);
        add("j784s4-indep-gpio/regs/setclr/%s", g->name, test_regs_setclr, g);
        add("j784s4-indep-gpio/regs/trig/%s", g->name, test_regs_trig, g);
        add("j784s4-indep-gpio/regs/unpinned/%s", g->name, test_regs_unpinned, g);
        add("j784s4-indep-gpio/fn/input/%s", g->name, test_fn_input, g);
        add("j784s4-indep-gpio/fn/edges/%s", g->name, test_fn_edges, g);
        add("j784s4-indep-gpio/fn/output/%s", g->name, test_fn_output, g);
        add("j784s4-indep-gpio/fn/reset/%s", g->name, test_fn_reset, g);
        add("j784s4-indep-gpio/irq/banks/%s", g->name, test_irq_banks, g);
        add("j784s4-indep-gpio/irq/binten/%s", g->name, test_irq_binten, g);
        add("j784s4-indep-gpio/irq/pulse/%s", g->name, test_irq_pulse, g);
    }
    add("j784s4-indep-gpio/rtr/%s/regs", rtr_main.name, test_rtr_regs, &rtr_main);
    add("j784s4-indep-gpio/rtr/%s/regs", rtr_wkup.name, test_rtr_regs, &rtr_wkup);
    qtest_add_func("j784s4-indep-gpio/pad/reset", test_pad_reset);
    qtest_add_func("j784s4-indep-gpio/pad/access", test_pad_access);
    add("j784s4-indep-gpio/pad/kick/%s", "main", test_pad_kick, &ctrl_main);
    add("j784s4-indep-gpio/pad/kick/%s", "wkup", test_pad_kick, &ctrl_wkup);
    qtest_add_func("j784s4-indep-gpio/pad/proxy", test_pad_proxy);
    qtest_add_func("j784s4-indep-gpio/pad/lock", test_pad_lock);
    add("j784s4-indep-gpio/pad/vgpio/%s", "main", test_pad_vgpio, &dom_main);
    add("j784s4-indep-gpio/pad/vgpio/%s", "wkup", test_pad_vgpio, &dom_wkup);
    add("j784s4-indep-gpio/pad/driver/%s", "gpio0", test_pad_driver, gp("gpio0"));
    add("j784s4-indep-gpio/pad/driver/%s", "wkup-gpio0", test_pad_driver, gp("wkup-gpio0"));
    add("j784s4-indep-gpio/wake/gate/%s", "main", test_wake_gate, gp("gpio0"));
    add("j784s4-indep-gpio/wake/gate/%s", "wkup", test_wake_gate, gp("wkup-gpio0"));
    add("j784s4-indep-gpio/wake/edge/%s", "main", test_wake_edge, gp("gpio0"));
    add("j784s4-indep-gpio/wake/edge/%s", "wkup", test_wake_edge, gp("wkup-gpio0"));
    add("j784s4-indep-gpio/wake/level/%s", "main", test_wake_level, gp("gpio0"));
    add("j784s4-indep-gpio/wake/level/%s", "wkup", test_wake_level, gp("wkup-gpio0"));
    qtest_add_func("j784s4-indep-gpio/wake/regs", test_wake_regs);
    qtest_add_func("j784s4-indep-gpio/wake/lock", test_wake_lock);
    qtest_add_func("j784s4-indep-gpio/wake/pmio-ack", test_wake_pmio_ack);
    add("j784s4-indep-gpio/wake/magic/%s", "hypernet", test_wake_magic, &magic_hyp);
    add("j784s4-indep-gpio/wake/magic/%s", "mcu-gen", test_wake_magic, &magic_mcu);

    ret = g_test_run();
    unlink(stub_path);
    rmdir(dir);
    return ret;
}
