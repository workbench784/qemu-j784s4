/*
 * QTest for the TRM SPRUJ52E
 * 12.10.3 MCRC behaviours that the safety and diagnostics
 * cases do not show. Each case names its
 * TRM section. Where TI leaves a reading open the case follows the
 * model's HW-VERIFY(safety) notes in hw/misc/ti-k3-safety.c and says so.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"
#define STEP_US(q, us)  qtest_clock_step((q), (int64_t)(us) * 1000)

#define MCU_MCRC        0x2a264000u     /* MCU_NAVSS0_MCRC (sheet 182) */
#define NAVSS_MCRC      0x31f70000u     /* NAVSS0_MCRC */
#define MCU_MCRC_QOM    "/machine/soc/mcu_navss0_mcrc0"
#define MCRC_CTRL0      0x00
#define MCRC_CTRL1      0x08
#define MCRC_CTRL2      0x10
#define MCRC_INTS       0x18
#define MCRC_STATUS     0x28
#define MCRC_INT_OFFSET 0x30
#define MCRC_BUSY       0x38
#define CH(n)           (0x40u * (n))
#define PCOUNT          0x00
#define SCOUNT          0x04
#define CURSEC          0x08
#define WDTOPLD         0x0c
#define BCTOPLD         0x10
#define PSA             0x20
#define CRCREG          0x28
#define SECSIG          0x30
#define RAW             0x38
#define CPY(n)          (0x200u + 0x80u * ((n) - 1))
#define ST(n, f)        ((uint32_t)(f) << (8 * ((n) - 1)))
#define CCIT            0x01
#define FAIL            0x02
#define OVER            0x04
#define UNDER           0x08
#define TMO             0x10
#define M_CAPTURE       0
#define M_AUTO          1
#define M_SEMI          2
#define M_FULL          3
#define IRQ_INT         4               /* INT_MCRC_INTR: sysbus output 4 */

/*
 * The timeout counters count FICLK / 64; the SoC model's MCRC FICLK is
 * 125 MHz, so one pre-load unit is 0.512 us: 100 -> 51.2 us, 1000 ->
 * 512 us.
 */

static QTestState *start(void)
{
    return qtest_init(MACHINE);
}

static uint32_t mr(QTestState *q, uint32_t off)
{
    return qtest_readl(q, MCU_MCRC + off);
}

static void mw(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, MCU_MCRC + off, v);
}

static uint64_t mrq(QTestState *q, uint32_t off)
{
    return qtest_readq(q, MCU_MCRC + off);
}

static void mode(QTestState *q, int n, int m)
{
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL2 + n - 1, m);
}

static void pattern(QTestState *q, int n, uint64_t d)
{
    qtest_writeq(q, MCU_MCRC + CH(n) + PSA, d);
}

static void crc(QTestState *q, int n, uint64_t v)
{
    qtest_writeq(q, MCU_MCRC + CH(n) + CRCREG, v);
}

static void counts(QTestState *q, int n, uint32_t pc, uint32_t sc)
{
    mw(q, CH(n) + PCOUNT, pc);
    mw(q, CH(n) + SCOUNT, sc);
}

/* channel n's restart by byte writes (TRM 12.10.3.2.11.7) */
static void restart(QTestState *q, int n, int m)
{
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0 + n - 1, 1);   /* PSA_SWREn */
    mode(q, n, M_CAPTURE);
    mode(q, n, m);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0 + n - 1, 0);
}

/*
 * The CRC64 PSA step for one 64-bit pattern (x^64 + x^4 + x^3 + x + 1,
 * TRM 12.10.3.2.4 eq. 29), data bit 63 first: the bit order is the model's
 * HW-VERIFY reading at mcrc_compress().
 */
static uint64_t psa_ref(uint64_t sig, uint64_t data)
{
    for (int i = 63; i >= 0; i--) {
        bool fb = ((sig >> 63) ^ (data >> i)) & 1;

        sig = (sig << 1) ^ (fb ? 0x1bull : 0);
    }
    return sig;
}

static void watch(QTestState *q)
{
    qtest_irq_intercept_out_named(q, MCU_MCRC_QOM, "sysbus-irq");
}

/*
 * 12.10.3.1: the two MCRC instances (NAVSS0_MCRC, MCU_NAVSS0_MCRC)
 * are separate controllers: a sector on one leaves the other's PSA,
 * signature and flags alone.
 */
static void test_two_instances(void)
{
    QTestState *q = start();

    counts(q, 1, 1, 4);
    qtest_writel(q, NAVSS_MCRC + CH(1) + PCOUNT, 1);
    qtest_writel(q, NAVSS_MCRC + CH(1) + SCOUNT, 4);
    mode(q, 1, M_SEMI);
    qtest_writeb(q, NAVSS_MCRC + MCRC_CTRL2, M_SEMI);
    pattern(q, 1, 0x1234);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, psa_ref(0, 0x1234));
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + MCRC_STATUS), ==, 0);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + CH(1) + SECSIG), ==, 0);
    qtest_writeq(q, NAVSS_MCRC + CH(1) + PSA, 0x5678);
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + MCRC_STATUS), ==,
                    ST(1, CCIT));
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + CH(1) + SECSIG), ==,
                    psa_ref(0, 0x5678));
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, psa_ref(0, 0x1234));
    qtest_quit(q);
}

/*
 * 12.10.3.1.3 (MCRC_RST) and 12.10.3.2.4 (the PSA is reset to
 * zero on a system reset): a system reset returns the registers to their
 * resets and stops the channel: no timeout comes after it.
 */
static void test_system_reset(void)
{
    QTestState *q = start();

    counts(q, 1, 2, 4);
    mw(q, CH(1) + WDTOPLD, 1000);
    mw(q, MCRC_INTS, 0x1f);
    pattern(q, 1, 0xabcd);                        /* a seed */
    mode(q, 1, M_SEMI);
    pattern(q, 1, 1);
    pattern(q, 1, 2);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);
    pattern(q, 1, 3);                             /* mid-sector */
    g_assert_cmphex(mrq(q, CH(1) + PSA), !=, 0);
    qtest_system_reset(q);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, 0);
    g_assert_cmphex(mrq(q, CH(1) + RAW), ==, 0);
    g_assert_cmphex(mr(q, MCRC_CTRL2), ==, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmphex(mr(q, MCRC_INTS), ==, 0);
    g_assert_cmphex(mr(q, MCRC_BUSY), ==, 0);
    g_assert_cmphex(mr(q, CH(1) + PCOUNT), ==, 0);
    g_assert_cmphex(mr(q, CH(1) + WDTOPLD), ==, 0);
    STEP_US(q, 2000);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.4: PSA_SIGREG can be read at any time and gives the
 * signature calculated so far: in the middle of a Semi-CPU sector it is
 * the signature of the patterns written up to then.
 */
static void test_psa_read_mid_sector(void)
{
    QTestState *q = start();

    counts(q, 1, 3, 1);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 0x11);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, psa_ref(0, 0x11));
    pattern(q, 1, 0x22);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==,
                    psa_ref(psa_ref(0, 0x11), 0x22));
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.4: a seed planted in data capture mode is where the first
 * sector's compression starts; the end of a sector clears the PSA, so the
 * next sector starts from zero, not from the seed.
 */
static void test_seed_first_sector(void)
{
    QTestState *q = start();
    const uint64_t seed = 0x0123456789abcdefull;

    counts(q, 1, 1, 2);
    pattern(q, 1, seed);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 0x5a);
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, psa_ref(seed, 0x5a));
    pattern(q, 1, 0x5a);
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, psa_ref(0, 0x5a));
    qtest_quit(q);
}

/*
 * 12.10.3.2.4: every write of PSA_SIGREG is a pattern; a 64-bit value
 * written as two words (L, then H) is two zero-padded patterns, which end
 * a sector of PCOUNT 2.
 */
static void test_word_halves(void)
{
    QTestState *q = start();

    counts(q, 1, 2, 1);
    mode(q, 1, M_SEMI);
    mw(q, CH(1) + PSA, 0x89abcdef);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    mw(q, CH(1) + PSA + 4, 0x01234567);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==,
                    psa_ref(psa_ref(0, 0x89abcdef),
                            0x0123456700000000ull));
    qtest_quit(q);
}

/*
 * 12.10.3.2.4 / 12.10.3.1.1: a 128-byte burst to a channel's block is
 * 16 doubleword patterns for the pattern counter, as 16 PSA_SIGREG
 * writes would be.
 */
static void test_burst_counts(void)
{
    QTestState *q = start();
    uint8_t buf[128];
    uint64_t sig = 0;

    for (int i = 0; i < 128; i++) {
        buf[i] = i * 7 + 1;
    }
    for (int k = 0; k < 16; k++) {
        uint64_t d = 0;

        for (int b = 7; b >= 0; b--) {
            d = d << 8 | buf[8 * k + b];
        }
        sig = psa_ref(sig, d);
    }
    counts(q, 1, 16, 1);
    mode(q, 1, M_SEMI);
    qtest_memwrite(q, MCU_MCRC + CPY(1), buf, 64);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_memwrite(q, MCU_MCRC + CPY(1) + 64, buf + 64, 64);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, sig);
    qtest_quit(q);
}

/*
 * 12.10.3.2.4 / 12.10.3.2.11.4: in AUTO mode the request for the
 * next sector's CRC value follows every sector's end, a failing or
 * underrunning one too.
 */
static void test_dma_after_fail(void)
{
    QTestState *q = start();

    watch(q);
    counts(q, 1, 1, 4);
    mode(q, 1, M_AUTO);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 1);
    pattern(q, 1, 1);                             /* no CRC_REG: underrun */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL | UNDER));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 2);
    crc(q, 1, 0);                                 /* a wrong value */
    pattern(q, 1, 1);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 3);
    qtest_quit(q);
}

/*
 * 12.10.3.2.5: the read-only register is PSA_SECSIGREG (TI's text
 * says "PSA Signature Register", which 12.10.3.2.4 has read/write): a
 * write leaves PSA_SECSIGREG as the sector left it.
 */
static void test_secsig_ro(void)
{
    QTestState *q = start();
    uint64_t s;

    counts(q, 1, 1, 4);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 0x77);
    s = mrq(q, CH(1) + SECSIG);
    g_assert_cmphex(s, ==, psa_ref(0, 0x77));
    qtest_writeq(q, MCU_MCRC + CH(1) + SECSIG, 0x1122334455667788ull);
    qtest_writel(q, MCU_MCRC + CH(1) + SECSIG + 4, 0);
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, s);
    qtest_quit(q);
}

/*
 * 12.10.3.2.5: in Semi-CPU mode a read of either word of
 * PSA_SECSIGREG (L or H) is the CPU's read of the signature: the next
 * sector does not overrun. Model reading (TI names the register, not its
 * halves).
 */
static void test_secsig_half_read(void)
{
    QTestState *q = start();

    counts(q, 1, 1, 8);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 1);
    (void)mr(q, CH(1) + SECSIG + 4);              /* H only */
    pattern(q, 1, 2);
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, OVER), ==, 0);
    (void)mr(q, CH(1) + SECSIG);                  /* L only */
    pattern(q, 1, 3);
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, OVER), ==, 0);
    pattern(q, 1, 4);                             /* not read */
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, OVER), ==, ST(1, OVER));
    qtest_quit(q);
}

/*
 * 12.10.3.2.5 / 12.10.3.2.11.3: at a Semi-CPU overrun the new
 * sector's signature still overwrites the unread one in PSA_SECSIGREG.
 */
static void test_semi_overrun_secsig(void)
{
    QTestState *q = start();

    counts(q, 1, 1, 4);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 0xaa);
    pattern(q, 1, 0xbb);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT | OVER));
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, psa_ref(0, 0xbb));
    qtest_quit(q);
}

/*
 * 12.10.3.2.6: each channel has its own CRC_REG and its own "most
 * current value" flag: a value written to channel 1 serves channel 1's
 * sector only; channel 2's sector at the same time underruns.
 */
static void test_crc_flag_per_channel(void)
{
    QTestState *q = start();

    counts(q, 1, 1, 4);
    counts(q, 2, 1, 4);
    mw(q, MCRC_CTRL2, M_AUTO | M_AUTO << 8);
    crc(q, 1, psa_ref(0, 0x42));
    pattern(q, 1, 0x42);
    pattern(q, 2, 0x42);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(2, FAIL | UNDER));
    qtest_quit(q);
}

/*
 * 12.10.3.2.6: the sector is compared with the last value
 * written to CRC_REG before its end (an earlier one is overwritten), and
 * CRC_REG keeps that value after the compare (only the flag is cleared).
 */
static void test_crc_reg_rewrite(void)
{
    QTestState *q = start();
    const uint64_t good = psa_ref(0, 0x99);

    counts(q, 1, 1, 4);
    mode(q, 1, M_AUTO);
    crc(q, 1, ~good);
    crc(q, 1, good);
    pattern(q, 1, 0x99);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmphex(mrq(q, CH(1) + CRCREG), ==, good);
    crc(q, 1, good);
    crc(q, 1, ~good);
    pattern(q, 1, 0x99);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmphex(mrq(q, CH(1) + CRCREG), ==, ~good);
    qtest_quit(q);
}

/*
 * 12.10.3.2.7: RAW_DATAREG holds the last pattern compressed in AUTO
 * and Semi-CPU mode as in Full-CPU mode. A write in data capture mode
 * (a seed, not compressed) is saved too (TI names no mode; the model's
 * HW-VERIFY at mcrc_psa_write()), as the zero-padded written lanes.
 */
static void test_raw_modes(void)
{
    QTestState *q = start();

    counts(q, 1, 2, 4);
    counts(q, 2, 2, 4);
    mw(q, MCRC_CTRL2, M_AUTO | M_SEMI << 8);
    pattern(q, 1, 0x1111222233334444ull);
    g_assert_cmphex(mrq(q, CH(1) + RAW), ==, 0x1111222233334444ull);
    pattern(q, 2, 0x5555666677778888ull);
    g_assert_cmphex(mrq(q, CH(2) + RAW), ==, 0x5555666677778888ull);
    mode(q, 2, M_CAPTURE);
    pattern(q, 2, 0x9999);
    g_assert_cmphex(mrq(q, CH(2) + PSA), ==, 0x9999);
    g_assert_cmphex(mrq(q, CH(2) + RAW), ==, 0x9999);
    /* a narrow seed: the written lanes, the others zero */
    qtest_writeb(q, MCU_MCRC + CH(2) + PSA + 5, 0xa5);
    g_assert_cmphex(mrq(q, CH(2) + PSA), ==, 0x0000a50000009999ull);
    g_assert_cmphex(mrq(q, CH(2) + RAW), ==, 0x0000a50000000000ull);
    /* channel 1 kept its pattern */
    g_assert_cmphex(mrq(q, CH(1) + RAW), ==, 0x1111222233334444ull);
    qtest_quit(q);
}

/*
 * 12.10.3.2.4 and 12.10.3.2.11.7 (set, change mode, "release"):
 * PSA_SWREn is a level. While it stays 1 channel n's PSA is held at zero:
 * a pattern is not compressed and not counted, a seed is not planted
 * (RAW_DATAREG still saves the write, T20); the other channels run on.
 * After the release the channel compresses from zero.
 */
static void test_psa_swre_held(void)
{
    QTestState *q = start();

    counts(q, 1, 2, 4);
    mw(q, MCRC_INTS, 0x1f1f);
    mode(q, 1, M_FULL);
    mode(q, 2, M_FULL);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 1);          /* PSA_SWRE1 held */
    pattern(q, 1, 1);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);
    g_assert_cmphex(mrq(q, CH(1) + RAW), ==, 1);
    pattern(q, 2, 1);                                   /* ch 2 runs */
    g_assert_cmphex(mrq(q, CH(2) + PSA), ==, 0x1b);
    mode(q, 1, M_CAPTURE);
    pattern(q, 1, 0xabcd);                              /* no seed */
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);
    g_assert_cmphex(mrq(q, CH(1) + RAW), ==, 0xabcd);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 7);                                   /* not counted */
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);
    g_assert_cmphex(mr(q, MCRC_CTRL0), ==, 1);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 0);          /* release */
    pattern(q, 1, 1);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0x1b);
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, CCIT), ==, 0);
    pattern(q, 1, 2);
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, CCIT), ==, ST(1, CCIT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.9: the pattern counter is pre-loaded from PCOUNT at the
 * start of a sector: a PCOUNT write in the middle of a sector applies
 * from the next sector on.
 */
static void test_pcount_next_sector(void)
{
    QTestState *q = start();

    counts(q, 1, 2, 4);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 1);
    mw(q, CH(1) + PCOUNT, 1);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    pattern(q, 1, 2);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    (void)mrq(q, CH(1) + SECSIG);
    mw(q, MCRC_STATUS, ST(1, CCIT));
    pattern(q, 1, 3);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.10 / 12.10.3.2.11.3: in AUTO mode CURSEC takes
 * the number of failing sectors only (a passing one leaves it), a frozen
 * CURSEC stays over the end of the block while the sector counter starts
 * again, and passing sectors raise no overrun however long CURSEC stays
 * unread.
 */
static void test_cursec_pass_kept(void)
{
    QTestState *q = start();
    const uint64_t good = psa_ref(0, 7);

    counts(q, 1, 1, 2);
    mode(q, 1, M_AUTO);
    for (int i = 0; i < 4; i++) {                 /* two passing blocks */
        crc(q, 1, good);
        pattern(q, 1, 7);
    }
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 0);
    crc(q, 1, good);                              /* block 3: sector 1 */
    pattern(q, 1, 7);
    crc(q, 1, ~good);                             /* sector 2 fails */
    pattern(q, 1, 7);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    for (int i = 0; i < 3; i++) {                 /* block 4 and on: pass */
        crc(q, 1, good);
        pattern(q, 1, 7);
    }
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 2);
    qtest_quit(q);
}

/*
 * 12.10.3.2.10 / 12.10.3.2.11.3: CURSEC is released only when it has
 * been read and CHi_CRC_FAIL cleared; a second fail after the read alone
 * is an overrun and CURSEC keeps the first sector (the model's HW-VERIFY
 * reading at mcrc_pattern()).
 */
static void test_cursec_half_service(void)
{
    QTestState *q = start();

    counts(q, 1, 1, 8);
    mode(q, 1, M_AUTO);
    crc(q, 1, 1);
    pattern(q, 1, 0);                             /* sector 1 fails */
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 1);   /* read */
    crc(q, 1, 1);
    pattern(q, 1, 0);                             /* sector 2 fails */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL | OVER));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 1);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11 (Table 12-513 lists AUTO, Semi-CPU and Full-CPU):
 * data capture mode raises no interrupt, no DMA request, and no counter
 * runs: patterns are seeds, no sector ends, no timeout.
 */
static void test_capture_no_events(void)
{
    QTestState *q = start();

    watch(q);
    counts(q, 1, 1, 1);
    mw(q, CH(1) + WDTOPLD, 100);
    mw(q, CH(1) + BCTOPLD, 100);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_SEMI);
    mode(q, 1, M_CAPTURE);
    for (int i = 0; i < 4; i++) {
        pattern(q, 1, i + 1);
    }
    STEP_US(q, 1000);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmphex(mr(q, MCRC_BUSY), ==, 0);
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, 0);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 4);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 0);
    g_assert_false(qtest_get_irq(q, IRQ_INT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.5: after a timeout the counter stays stopped: with
 * the flag cleared no second timeout comes on its own (the model's
 * HW-VERIFY at mcrc_timer_cb()). A pattern that comes after the
 * watchdog timeout still pre-loads BCTOPLD and times the block.
 */
static void test_timeout_once(void)
{
    QTestState *q = start();

    counts(q, 1, 2, 1);
    mw(q, CH(1) + WDTOPLD, 100);                  /* 51.2 us */
    mw(q, CH(1) + BCTOPLD, 1000);                 /* 512 us */
    mode(q, 1, M_SEMI);
    STEP_US(q, 60);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    mw(q, MCRC_STATUS, ST(1, TMO));
    STEP_US(q, 2000);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    pattern(q, 1, 1);                             /* BCTOPLD loaded */
    STEP_US(q, 500);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    STEP_US(q, 20);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.5: the counter runs in AUTO and Semi-CPU mode only:
 * switching a counting channel to Full-CPU or data capture mode stops it.
 */
static void test_timeout_mode_stop(void)
{
    QTestState *q = start();

    mw(q, CH(1) + WDTOPLD, 1000);
    mw(q, CH(2) + WDTOPLD, 1000);
    mw(q, MCRC_CTRL2, M_SEMI | M_AUTO << 8);
    STEP_US(q, 100);
    mw(q, MCRC_CTRL2, M_FULL | M_CAPTURE << 8);
    STEP_US(q, 2000);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.5: a pre-load value is taken when the counter is
 * loaded: a WDTOPLD write while the counter runs changes the next load,
 * not the running count.
 */
static void test_timeout_preload_latched(void)
{
    QTestState *q = start();

    mw(q, CH(1) + WDTOPLD, 1000);                 /* 512 us */
    mode(q, 1, M_SEMI);
    STEP_US(q, 100);
    mw(q, CH(1) + WDTOPLD, 10);
    STEP_US(q, 400);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    STEP_US(q, 20);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    qtest_quit(q);
}

/*
 * 12.10.3.3.2.2 (BCTOPLD left at its reset 0 "means no timeout"),
 * 12.10.3.2.11.5: with WDTOPLD set and BCTOPLD 0 the first pattern ends
 * the watchdog and the block runs untimed.
 */
static void test_bctopld_zero(void)
{
    QTestState *q = start();

    counts(q, 1, 4, 1);
    mw(q, CH(1) + WDTOPLD, 100);                  /* 51.2 us */
    mode(q, 1, M_SEMI);
    STEP_US(q, 10);
    pattern(q, 1, 1);
    STEP_US(q, 5000);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmphex(mr(q, MCRC_BUSY), ==, 1);     /* block unfinished */
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.5: each channel has its own timeout counter and
 * pre-loads: channel 1 times out on its WDTOPLD, channel 2 later on its
 * own, channel 3 (no pre-load) never.
 */
static void test_timeout_per_channel(void)
{
    QTestState *q = start();

    mw(q, CH(1) + WDTOPLD, 100);                  /* 51.2 us */
    mw(q, CH(2) + WDTOPLD, 1000);                 /* 512 us */
    mw(q, MCRC_CTRL2, M_SEMI | M_SEMI << 8 | M_SEMI << 16);
    STEP_US(q, 60);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    STEP_US(q, 500);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO) | ST(2, TMO));
    STEP_US(q, 5000);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO) | ST(2, TMO));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.6 (Table 12-514): the overrun of channel n reads
 * 10h + n (11h-14h) from INT_OFFSET, channel 1 first.
 */
static void test_int_offset_overrun(void)
{
    QTestState *q = start();

    mw(q, MCRC_CTRL2, M_SEMI | M_SEMI << 8 | M_SEMI << 16 | M_SEMI << 24);
    for (int n = 4; n >= 1; n--) {
        counts(q, n, 1, 4);
        pattern(q, n, 1);
        pattern(q, n, 2);
    }
    mw(q, MCRC_INTS, 0x04040404);                 /* overrun only */
    for (int n = 1; n <= 4; n++) {
        g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0x10 + n);
    }
    g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0x01010101);  /* CCIT kept */
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.6 (Table 12-514): the underrun of channel n reads
 * 18h + n (19h-1Ch); the CRC fail that comes with it (12.10.3.2.11.4)
 * reads first (n, priority order).
 */
static void test_int_offset_underrun(void)
{
    QTestState *q = start();

    mw(q, MCRC_CTRL2, M_AUTO | M_AUTO << 8 | M_AUTO << 16 | M_AUTO << 24);
    for (int n = 1; n <= 4; n++) {
        counts(q, n, 1, 4);
        pattern(q, n, 1);                         /* no CRC_REG */
    }
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0x0a0a0a0a);
    mw(q, MCRC_INTS, 0x0a0a0a0a);
    for (int n = 1; n <= 4; n++) {
        g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, n);
    }
    for (int n = 1; n <= 4; n++) {
        g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0x18 + n);
    }
    g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.6 (Table 12-514): channels 2-4 have offsets of their
 * own for each condition: compression complete 9h + (n - 1) (9h-Ch),
 * timeout 20h + n (21h-24h).
 */
static void test_int_offset_channels(void)
{
    QTestState *q = start();

    for (int n = 1; n <= 4; n++) {
        counts(q, n, 1, 4);
        mw(q, CH(n) + WDTOPLD, 100);
    }
    mw(q, MCRC_CTRL2, M_SEMI | M_SEMI << 8 | M_SEMI << 16 | M_SEMI << 24);
    STEP_US(q, 60);
    mw(q, MCRC_INTS, 0x10101010);
    for (int n = 1; n <= 4; n++) {
        g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0x20 + n);
    }
    for (int n = 4; n >= 1; n--) {
        pattern(q, n, 1);
    }
    mw(q, MCRC_INTS, 0x01010101);
    for (int n = 1; n <= 4; n++) {
        g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0x08 + n);
    }
    g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.6: the INT_OFFSET read that clears the last pending
 * enabled flag drops INT_MCRC_INTR; with another still pending it stays.
 */
static void test_int_offset_line(void)
{
    QTestState *q = start();

    watch(q);
    counts(q, 1, 1, 4);
    counts(q, 2, 1, 4);
    mw(q, MCRC_INTS, ST(1, CCIT) | ST(2, CCIT));
    mw(q, MCRC_CTRL2, M_SEMI | M_SEMI << 8);
    pattern(q, 1, 1);
    pattern(q, 2, 1);
    g_assert_true(qtest_get_irq(q, IRQ_INT));
    g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0x09);
    g_assert_true(qtest_get_irq(q, IRQ_INT));
    g_assert_cmphex(mr(q, MCRC_INT_OFFSET), ==, 0x0a);
    g_assert_false(qtest_get_irq(q, IRQ_INT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.7: restarting channel 1 with byte writes leaves
 * channel 2 running: its unfinished sector ends as programmed, with the
 * signature of all its patterns.
 */
static void test_restart_others_run(void)
{
    QTestState *q = start();

    counts(q, 1, 2, 4);
    counts(q, 2, 2, 4);
    mw(q, MCRC_CTRL2, M_SEMI | M_SEMI << 8);
    pattern(q, 1, 0x10);
    pattern(q, 2, 0x20);
    restart(q, 1, M_SEMI);
    g_assert_cmphex(mr(q, MCRC_CTRL2), ==, M_SEMI | M_SEMI << 8);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);
    g_assert_cmphex(mrq(q, CH(2) + PSA), ==, psa_ref(0, 0x20));
    pattern(q, 2, 0x21);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(2, CCIT));
    g_assert_cmphex(mrq(q, CH(2) + SECSIG), ==,
                    psa_ref(psa_ref(0, 0x20), 0x21));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.7 / 12.10.3.2.10: the restart (its PSA software reset
 * clears CURSEC) releases a frozen CURSEC: with CHi_CRC_FAIL cleared but
 * CURSEC not read, the next fail after a restart records its sector
 * without an overrun (without the restart it would overrun,
 * /j784s4-safety/mcrc-debug).
 */
static void test_restart_unfreezes(void)
{
    QTestState *q = start();

    counts(q, 1, 1, 4);
    mode(q, 1, M_AUTO);
    crc(q, 1, 1);
    pattern(q, 1, 0);                             /* sector 1 fails */
    mw(q, MCRC_STATUS, ST(1, FAIL));              /* CURSEC not read */
    restart(q, 1, M_AUTO);
    crc(q, 1, 0);
    pattern(q, 1, 0);                             /* sector 1 passes */
    crc(q, 1, 1);
    pattern(q, 1, 0);                             /* sector 2 fails */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 2);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.7 / 12.10.3.2.4: a channel taken through data capture
 * mode in its restart can be planted with a new seed before the new mode.
 */
static void test_restart_new_seed(void)
{
    QTestState *q = start();
    const uint64_t seed = 0xfedcba9876543210ull;

    counts(q, 1, 1, 4);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 1);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 1);
    mode(q, 1, M_CAPTURE);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 0);
    pattern(q, 1, seed);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, seed);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 2);
    g_assert_cmphex(mrq(q, CH(1) + SECSIG), ==, psa_ref(seed, 2));
    qtest_quit(q);
}

/*
 * 12.10.3.2.13: a write to an unimplemented location is dropped: it
 * reads 0 after, and the registers around it are unchanged. (TI's
 * statement is about reads, M20; that no bus error comes is not
 * observable through a qtest write.)
 */
static void test_unimplemented_write(void)
{
    QTestState *q = start();
    static const uint32_t off[] = { 0x004, 0x054, 0x150, 0x1fc };

    mw(q, CH(1) + BCTOPLD, 0x123);
    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        mw(q, off[i], 0xffffffff);
        g_assert_cmphex(mr(q, off[i]), ==, 0);
    }
    g_assert_cmphex(mr(q, MCRC_CTRL0), ==, 0);
    g_assert_cmphex(mr(q, CH(1) + BCTOPLD), ==, 0x123);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.3.1 / 12.10.3.3.3 (2048 sectors, so 2048 pre-recorded CRC
 * values): over a block of SCOUNT 2048 the controller asks for one CRC
 * value per sector, 2048 requests after the first, and every sector is
 * compared with its own value.
 */
static void test_dma_2048(void)
{
    QTestState *q = start();

    watch(q);
    counts(q, 1, 1, 2048);
    mode(q, 1, M_AUTO);
    for (unsigned s = 1; s <= 2048; s++) {
        crc(q, 1, psa_ref(0, s));
        pattern(q, 1, s);
    }
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 2049);
    g_assert_cmphex(mr(q, MCRC_BUSY), ==, 0);     /* the block is done */
    qtest_quit(q);
}

/*
 * 12.10.3.2.12: MCRC_CTRL1 PWDN puts the module in power down, clearing it
 * wakes the module up. Reading (the model's HW-VERIFY(safety) at
 * mcrc_pwdn_set()): while powered down a PSA_SIGREG write is dropped and
 * the timeout counter stands still; after the wake-up the patterns are
 * compressed again and the counter runs on from where it stood.
 */
static void test_pwdn_wake(void)
{
    QTestState *q = start();

    restart(q, 1, M_FULL);
    counts(q, 2, 2, 1);
    mw(q, CH(2) + WDTOPLD, 100);                  /* 51.2 us */
    mode(q, 2, M_SEMI);                           /* counter loaded */
    STEP_US(q, 30);
    mw(q, MCRC_CTRL1, 1);
    g_assert_cmphex(mr(q, MCRC_CTRL1), ==, 1);
    pattern(q, 1, 1);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, 0);  /* not compressed */
    g_assert_cmphex(mrq(q, CH(1) + RAW), ==, 0);  /* nor captured */
    STEP_US(q, 100);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);   /* counter stood still */
    mw(q, MCRC_CTRL1, 0);                         /* wake up */
    g_assert_cmphex(mr(q, MCRC_CTRL1), ==, 0);
    pattern(q, 1, 1);
    g_assert_cmphex(mrq(q, CH(1) + PSA), ==, psa_ref(0, 1));
    g_assert_cmphex(mrq(q, CH(1) + RAW), ==, 1);
    STEP_US(q, 15);                               /* 45 us counted */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    STEP_US(q, 10);                               /* 55 us: past 51.2 */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(2, TMO));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    static const struct { const char *path; void (*fn)(void); } t[] = {
        { "two-instances", test_two_instances },
        { "system-reset", test_system_reset },
        { "psa-read-mid-sector", test_psa_read_mid_sector },
        { "seed-first-sector", test_seed_first_sector },
        { "word-halves", test_word_halves },
        { "burst-counts", test_burst_counts },
        { "dma-after-fail", test_dma_after_fail },
        { "secsig-ro", test_secsig_ro },
        { "secsig-half-read", test_secsig_half_read },
        { "semi-overrun-secsig", test_semi_overrun_secsig },
        { "crc-flag-per-channel", test_crc_flag_per_channel },
        { "crc-reg-rewrite", test_crc_reg_rewrite },
        { "raw-modes", test_raw_modes },
        { "psa-swre-held", test_psa_swre_held },
        { "pwdn-wake", test_pwdn_wake },
        { "pcount-next-sector", test_pcount_next_sector },
        { "cursec-pass-kept", test_cursec_pass_kept },
        { "cursec-half-service", test_cursec_half_service },
        { "capture-no-events", test_capture_no_events },
        { "timeout-once", test_timeout_once },
        { "timeout-mode-stop", test_timeout_mode_stop },
        { "timeout-preload-latched", test_timeout_preload_latched },
        { "bctopld-zero", test_bctopld_zero },
        { "timeout-per-channel", test_timeout_per_channel },
        { "int-offset-overrun", test_int_offset_overrun },
        { "int-offset-underrun", test_int_offset_underrun },
        { "int-offset-channels", test_int_offset_channels },
        { "int-offset-line", test_int_offset_line },
        { "restart-others-run", test_restart_others_run },
        { "restart-unfreezes", test_restart_unfreezes },
        { "restart-new-seed", test_restart_new_seed },
        { "unimplemented-write", test_unimplemented_write },
        { "dma-2048", test_dma_2048 },
    };

    g_test_init(&argc, &argv, NULL);
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        g_autofree char *p = g_strdup_printf("/j784s4-mcrc-t2-behav/mcrc/%s",
                                             t[i].path);

        qtest_add_func(p, t[i].fn);
    }
    return g_test_run();
}
