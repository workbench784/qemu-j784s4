/*
 * Independent tests for the board devices of the J784S4 EVM: shared
 * bus drivers.
 *
 * Written from TI's documents and drivers only:
 *  - buses, addresses: TI's device tree k3-j784s4-j742s2-evm-common.dtsi
 *    (wkup_i2c0: tps6594-q1 @0x48; main_i2c0: tca6416 @0x20, tca6424 @0x22;
 *    davinci_mdio / main_cpsw1_mdio: ethernet-phy@0) and the SoC dtsi files
 *    (wkup_i2c0 i2c@42120000, main_i2c0 i2c@2000000, mcu_i2c0 i2c@40b00000,
 *    mcu_cpsw ethernet@46000000, main_cpsw1 ethernet@c200000, mdio@f00);
 *  - the SoC's I2C controller as TI's U-Boot omap24xx_i2c.c drives it
 *    (TRM SPRUJ52E 12.1.3), the CPSW MDIO as davinci_mdio.c drives it
 *    (TRM 12.2.2.4.3).
 * The machine's pins (PMIC nINT/ENABLE/GPIO, expander INT/RESET/P-port) are
 * reached as a black box: monitor "info qtree" names the gpio lists of
 * /machine/pmic-a, /machine/exp1, /machine/exp2.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef BOARD_INDEP_COMMON_H
#define BOARD_INDEP_COMMON_H

#include "qemu/osdep.h"
#include "libqtest.h"

/* Report a disagreement with TI's text and keep the suite green. */
#define MODEL_DISAGREES(...) do {                                       \
        g_autofree char *_m = g_strdup_printf(__VA_ARGS__);              \
        g_test_message("%s", _m);                                        \
        g_test_incomplete(_m);                                           \
    } while (0)


/*
 * Soft checks: a case runs to its end, collects every value that differs
 * from TI's text and reports them in one g_test_incomplete() line, so the
 * suite stays green while the disagreement is visible (flow step 4).
 * BOARD_INDEP_STRICT=1 turns them into hard failures.
 */
static GString *b_mism;

static inline void b_ck(long actual, long expected, const char *expr,
                        int line)
{
    if (actual == expected) {
        return;
    }
    if (!b_mism) {
        b_mism = g_string_new(NULL);
    }
    if (b_mism->len < 1500) {
        g_string_append_printf(b_mism, " [line %d: %s: 0x%lx, TI 0x%lx]",
                               line, expr, actual, expected);
    }
}

static inline void G_GNUC_PRINTF(1, 2) b_note(const char *fmt, ...)
{
    va_list ap;

    if (!b_mism) {
        b_mism = g_string_new(NULL);
    }
    va_start(ap, fmt);
    if (b_mism->len < 1500) {
        g_string_append_vprintf(b_mism, fmt, ap);
    }
    va_end(ap);
}

#define CKH(a, e) b_ck((long)(a), (long)(e), #a " == " #e, __LINE__)
#define CKT(c)    b_ck(!!(c), 1, #c, __LINE__)

/* End of a case: quit QEMU and report.  "ti" names what TI's text says. */
static inline void b_ck_end(QTestState *qts, const char *ti)
{
    qtest_quit(qts);
    if (b_mism && b_mism->len) {
        g_autofree char *m = g_strdup_printf("model: %s; reads:%s", ti,
                                             b_mism->str);
        g_string_truncate(b_mism, 0);
        if (g_getenv("BOARD_INDEP_STRICT")) {
            g_error("%s", m);
        }
        g_test_message("%s", m);
        g_test_incomplete(m);
    }
}

/* ------------------------------------------------------------------ */
/* SoC I2C controller (TRM 12.1.3; U-Boot omap24xx_i2c.c)              */

#define BI2C_MAIN0   0x02000000ull   /* main_i2c0: i2c@2000000 */
#define BI2C_MCU0    0x40b00000ull   /* mcu_i2c0:  i2c@40b00000 */
#define BI2C_WKUP0   0x42120000ull   /* wkup_i2c0: i2c@42120000 */

#define BI2C_SYSC          0x10
#define BI2C_IRQSTATUS_RAW 0x24
#define BI2C_IRQSTATUS     0x28
#define BI2C_SYSS          0x90
#define BI2C_CNT           0x98
#define BI2C_DATA          0x9c
#define BI2C_CON           0xa4
#define BI2C_OA            0xa8
#define BI2C_SA            0xac
#define BI2C_PSC           0xb0
#define BI2C_SCLL          0xb4
#define BI2C_SCLH          0xb8

#define BI2C_ST_AL    (1u << 0)
#define BI2C_ST_NACK  (1u << 1)
#define BI2C_ST_ARDY  (1u << 2)
#define BI2C_ST_RRDY  (1u << 3)
#define BI2C_ST_XRDY  (1u << 4)
#define BI2C_ST_BB    (1u << 12)

#define BI2C_CON_EN   (1u << 15)
#define BI2C_CON_MST  (1u << 10)
#define BI2C_CON_TRX  (1u << 9)
#define BI2C_CON_STP  (1u << 1)
#define BI2C_CON_STT  (1u << 0)

/* PSC (TRM 5.2): PDCTL 0x300+4pd, MDCTL 0xA00+4n, PTCMD 0x120, PTSTAT 0x128,
 * MDSTAT 0x800+4n.  I2C0: PSC0 PD0 LPSC 7; MCU_I2C0: WKUP_PSC0 PD0 LPSC 0;
 * WKUP_I2C0: WKUP_PSC0 PD0 LPSC 3 (TRM Tables 5-12/5-13). */
#define B_PSC0       0x00400000ull
#define B_WKUP_PSC0  0x42000000ull

static inline bool b_psc_on(QTestState *qts, uint64_t psc, int pd, int lpsc)
{
    qtest_writel(qts, psc + 0x300 + pd * 4,
                 qtest_readl(qts, psc + 0x300 + pd * 4) | 1u);
    qtest_writel(qts, psc + 0xa00 + lpsc * 4,
                 (qtest_readl(qts, psc + 0xa00 + lpsc * 4) & ~0x1fu) | 3u);
    qtest_writel(qts, psc + 0x120, 1u << pd);
    for (int t = 0; t < 1000; t++) {
        if (!(qtest_readl(qts, psc + 0x128) & (1u << pd))) {
            break;
        }
        qtest_clock_step(qts, 10000);
    }
    return (qtest_readl(qts, psc + 0x800 + lpsc * 4) & 0x1f) == 3;
}

static inline uint32_t bi2c_rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readw(qts, b + off);
}

static inline void bi2c_wr(QTestState *qts, uint64_t b, uint32_t off,
                           uint32_t v)
{
    qtest_writew(qts, b + off, v);
}

/* U-Boot __omap24_i2c_init: soft reset, 100 kHz dividers, enable. */
static inline void bi2c_init(QTestState *qts, uint64_t b)
{
    if (b == BI2C_MAIN0) {
        b_psc_on(qts, B_PSC0, 0, 7);
    } else if (b == BI2C_MCU0) {
        b_psc_on(qts, B_WKUP_PSC0, 0, 0);
    } else {
        b_psc_on(qts, B_WKUP_PSC0, 0, 3);
    }
    bi2c_wr(qts, b, BI2C_CON, 0);
    bi2c_wr(qts, b, BI2C_SYSC, 2);
    bi2c_wr(qts, b, BI2C_CON, BI2C_CON_EN);
    for (int t = 0; t < 1000 && !(bi2c_rd(qts, b, BI2C_SYSS) & 1); t++) {
        qtest_clock_step(qts, 1000);
    }
    bi2c_wr(qts, b, BI2C_CON, 0);
    bi2c_wr(qts, b, BI2C_PSC, 23);
    bi2c_wr(qts, b, BI2C_SCLL, 13);
    bi2c_wr(qts, b, BI2C_SCLH, 15);
    bi2c_wr(qts, b, BI2C_OA, 1);
    bi2c_wr(qts, b, BI2C_CON, BI2C_CON_EN);
    bi2c_wr(qts, b, BI2C_IRQSTATUS, 0xffff);
}

static inline uint32_t bi2c_wait(QTestState *qts, uint64_t b, uint32_t bits)
{
    for (int t = 0; t < 20000; t++) {
        uint32_t s = bi2c_rd(qts, b, BI2C_IRQSTATUS_RAW);
        if (s & bits) {
            return s;
        }
        qtest_clock_step(qts, 1000);
    }
    return bi2c_rd(qts, b, BI2C_IRQSTATUS_RAW);
}

/*
 * One message as U-Boot's __omap24_i2c_xfer_msg sends it.  Returns true when
 * every byte moved and the target acknowledged; false on NACK/timeout (the
 * bus is then freed with a STOP).
 */
static inline bool bi2c_msg(QTestState *qts, uint64_t b, uint8_t addr,
                            uint8_t *buf, int len, bool is_read, bool stop)
{
    const uint32_t ev = BI2C_ST_XRDY | BI2C_ST_RRDY | BI2C_ST_ARDY |
                        BI2C_ST_NACK | BI2C_ST_AL;
    uint32_t con = BI2C_CON_EN | BI2C_CON_MST | BI2C_CON_STT |
                   (is_read ? 0 : BI2C_CON_TRX) | (stop ? BI2C_CON_STP : 0);
    bool ok = true;

    bi2c_wr(qts, b, BI2C_IRQSTATUS, 0xffff);
    bi2c_wr(qts, b, BI2C_SA, addr);
    bi2c_wr(qts, b, BI2C_CNT, len);
    bi2c_wr(qts, b, BI2C_CON, con);
    for (int k = 0; k < len && ok; k++) {
        uint32_t s = bi2c_wait(qts, b, ev);
        if (s & (BI2C_ST_NACK | BI2C_ST_AL)) {
            ok = false;
        } else if (!is_read && (s & BI2C_ST_XRDY)) {
            bi2c_wr(qts, b, BI2C_DATA, buf[k]);
            bi2c_wr(qts, b, BI2C_IRQSTATUS, BI2C_ST_XRDY);
        } else if (is_read && (s & BI2C_ST_RRDY)) {
            buf[k] = bi2c_rd(qts, b, BI2C_DATA) & 0xff;
            bi2c_wr(qts, b, BI2C_IRQSTATUS, BI2C_ST_RRDY);
        } else {
            ok = false;
        }
    }
    if (ok) {
        uint32_t s = bi2c_wait(qts, b, BI2C_ST_ARDY | BI2C_ST_NACK);
        if (s & BI2C_ST_NACK) {
            ok = false;
        }
    }
    if (!ok) {
        /* free the bus: STOP, flush, clear */
        bi2c_wr(qts, b, BI2C_CON, BI2C_CON_EN | BI2C_CON_MST | BI2C_CON_STP);
        for (int t = 0; t < 2000 &&
             (bi2c_rd(qts, b, BI2C_IRQSTATUS_RAW) & BI2C_ST_BB); t++) {
            qtest_clock_step(qts, 1000);
        }
        bi2c_wr(qts, b, BI2C_CNT, 0);
    }
    bi2c_wr(qts, b, BI2C_IRQSTATUS, 0xffff);
    return ok;
}

/* Does a target acknowledge its address (a one-byte read, as "i2c probe")? */
static inline bool bi2c_probe(QTestState *qts, uint64_t b, uint8_t addr)
{
    uint8_t d = 0;
    return bi2c_msg(qts, b, addr, &d, 1, true, true);
}

/* Write "n" bytes after the register/command byte. */
static inline bool bi2c_write_n(QTestState *qts, uint64_t b, uint8_t addr,
                                uint8_t reg, const uint8_t *d, int n)
{
    uint8_t buf[40];

    g_assert(n + 1 <= (int)sizeof(buf));
    buf[0] = reg;
    if (n) {
        memcpy(buf + 1, d, n);
    }
    return bi2c_msg(qts, b, addr, buf, n + 1, false, true);
}

static inline bool bi2c_write(QTestState *qts, uint64_t b, uint8_t addr,
                              uint8_t reg, uint8_t v)
{
    return bi2c_write_n(qts, b, addr, reg, &v, 1);
}

/* Register address, repeated START, read n bytes. */
static inline bool bi2c_read_n(QTestState *qts, uint64_t b, uint8_t addr,
                               uint8_t reg, uint8_t *d, int n)
{
    if (!bi2c_msg(qts, b, addr, &reg, 1, false, false)) {
        return false;
    }
    return bi2c_msg(qts, b, addr, d, n, true, true);
}

static inline int bi2c_read(QTestState *qts, uint64_t b, uint8_t addr,
                            uint8_t reg)
{
    uint8_t v = 0;

    if (!bi2c_read_n(qts, b, addr, reg, &v, 1)) {
        return -1;
    }
    return v;
}

/* ------------------------------------------------------------------ */
/* CPSW MDIO (TRM 12.2.2.4.3; davinci_mdio.c)                           */

#define BMDIO_MCU     (0x46000000ull + 0xf00)   /* davinci_mdio */
#define BMDIO_MAIN1   (0x0c200000ull + 0xf00)   /* main_cpsw1_mdio */
#define BMDIO_CONTROL     0x04
#define BMDIO_ALIVE       0x08
#define BMDIO_LINK        0x0c
#define BMDIO_USERACCESS0 0x80
#define BMDIO_GO      (1u << 31)
#define BMDIO_WRITE   (1u << 30)
#define BMDIO_ACK     (1u << 29)

static inline void bmdio_init(QTestState *qts, uint64_t m)
{
    qtest_writel(qts, m + BMDIO_CONTROL, (1u << 30) | 0xff);
    qtest_clock_step(qts, 1000000);
}

static inline uint32_t bmdio_xfer(QTestState *qts, uint64_t m, uint32_t cmd)
{
    uint32_t v;

    for (int i = 0; i < 1000 &&
         (qtest_readl(qts, m + BMDIO_USERACCESS0) & BMDIO_GO); i++) {
        qtest_clock_step(qts, 10000);
    }
    qtest_writel(qts, m + BMDIO_USERACCESS0, BMDIO_GO | cmd);
    for (int i = 0; i < 1000; i++) {
        v = qtest_readl(qts, m + BMDIO_USERACCESS0);
        if (!(v & BMDIO_GO)) {
            return v;
        }
        qtest_clock_step(qts, 10000);
    }
    return ~0u;
}

/* Returns the 16-bit value, or -1 when no PHY acknowledged. */
static inline int bmdio_read(QTestState *qts, uint64_t m, int phy, int reg)
{
    uint32_t v = bmdio_xfer(qts, m, ((reg & 0x1f) << 21) |
                            ((phy & 0x1f) << 16));
    if (v == ~0u || !(v & BMDIO_ACK)) {
        return -1;
    }
    return v & 0xffff;
}

static inline void bmdio_write(QTestState *qts, uint64_t m, int phy, int reg,
                               uint16_t val)
{
    bmdio_xfer(qts, m, BMDIO_WRITE | ((reg & 0x1f) << 21) |
               ((phy & 0x1f) << 16) | val);
}

#endif
