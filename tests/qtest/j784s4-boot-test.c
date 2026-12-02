/*
 * QTest for the j784s4-evm firmware boot path:
 * tispl= (TI's tispl.bin FIT loaded as TI's R5 SPL does), bootmode= (the
 * WKUP/MAIN DEVSTAT boot pins) and the GTC register model.
 *
 * The FIT is tests/qtest/tispl-mini.itb in the build directory, built from
 * tests/data/j784s4/tispl-mini.dts by tests/qtest/meson.build.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bswap.h"

#define FIT                 "tests/qtest/tispl-mini.itb"
#define WKUP_DEVSTAT        0x43000030ULL
#define MAIN_DEVSTAT        0x00100030ULL
#define GTC                 0x00a90000ULL
#define GTC_CNTCR           (GTC + 0x00)
#define GTC_CNTCV_LO        (GTC + 0x08)
#define GTC_CNTCV_HI        (GTC + 0x0c)
#define GTC_CNTFID0         (GTC + 0x20)
#define GTC_CNTSR           (GTC + 0x04)
#define GTC_CNTFID1         (GTC + 0x24)
#define GTC_CFG0            0x00a80000ULL
#define GTC_CFG2            0x00aa0000ULL
#define GTC_CFG3            0x00ab0000ULL

static void check_bytes(QTestState *qts, uint64_t addr, const char *hex)
{
    size_t n = strlen(hex) / 2;
    g_autofree uint8_t *got = g_malloc(n);

    qtest_memread(qts, addr, got, n);
    for (size_t i = 0; i < n; i++) {
        unsigned v;

        sscanf(hex + 2 * i, "%2x", &v);
        g_assert_cmphex(got[i], ==, v);
    }
}

static void check_loaded(QTestState *qts)
{
    /* x509 headers skipped: only the payloads land */
    check_bytes(qts, 0x70000000, "11223344aabbccdd");
    /* raw, though its first byte is 0x30: not TI's 30 82 xx xx 30 82 */
    check_bytes(qts, 0x9e800000, "30000014");
    check_bytes(qts, 0x80080000, "0102030405060708090a0b0c0d");
    /* the DM image (arch arm32) is not loaded */
    g_assert_cmphex(qtest_readl(qts, 0x89000000), ==, 0);
    /* fdt-0 right behind the SPL's 13 bytes, as spl_fit_append_fdt() */
    check_bytes(qts, 0x8008000d, "d00dfeed00000073");
}

static void test_tispl_load(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT);

    check_loaded(qts);
    /* default boot pins with tispl=: eMMC (B=1, A=001); MAIN in 23:16 */
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, 0x10008);
    g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT), ==, 0x01);

    /* a system reset writes the images again (TF-A's SYSTEM_RESET) */
    qtest_writel(qts, 0x70000000, 0);
    qtest_writel(qts, 0x8008000d, 0);
    qtest_system_reset(qts);
    check_loaded(qts);
    qtest_quit(qts);
}

/*
 * A raw arm64 image whose first byte is 0x30
 * ("b" forward by 0xc0, 30 00 00 14) is loaded whole, as TI's SPL does
 * (ti_secure_cert_detected() wants 30 82 xx xx 30 82); the model refused
 * such a FIT before ("x509 header ... leaves no payload").
 */
static void test_tispl_raw_0x30(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT);

    g_assert_cmphex(qtest_readl(qts, 0x9e800000), ==, 0x14000030);
    /* nothing of it lands before its load address */
    g_assert_cmphex(qtest_readl(qts, 0x9e7ffffc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x9e800004), ==, 0);
    qtest_quit(qts);
}

/*
 * A copy of the FIT with each big-endian 32-bit cell @from (an image's load
 * and entry) set to @to, in a temporary file; returns its path.
 */
static char *fit_with_load(uint32_t from, uint32_t to)
{
    g_autofree char *data = NULL;
    g_autoptr(GError) err = NULL;
    uint8_t f[4], t[4];
    gsize len;
    char *path;
    int fd, n = 0;

    stl_be_p(f, from);
    stl_be_p(t, to);
    g_assert_true(g_file_get_contents(FIT, &data, &len, &err));
    for (gsize i = 0; i + 4 <= len; i++) {
        if (!memcmp(data + i, f, 4)) {
            memcpy(data + i, t, 4);
            n++;
        }
    }
    g_assert_cmpint(n, ==, 2);          /* load and entry */
    fd = g_file_open_tmp("j784s4-tispl-XXXXXX.itb", &path, &err);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, data, len), ==, len);
    close(fd);
    return path;
}

/*
 * Run QEMU with tispl=@fit: it must exit 1 with @msg on stderr. The
 * -device of a type that doesn't exist makes QEMU exit after machine init
 * if the tispl= check let the image through, so the test never hangs.
 */
static void check_tispl_rejected(const char *fit, const char *msg)
{
    g_autofree char *machine = g_strdup_printf("j784s4-evm,tispl=%s", fit);
    const char *argv[] = {
        qtest_qemu_binary(NULL), "-machine", machine, "-accel", "qtest",
        "-display", "none", "-nodefaults", "-device", "no-such-device",
        NULL,
    };
    g_autofree char *err_out = NULL;
    g_autoptr(GError) err = NULL;
    gint status;

    g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL,
                               G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL,
                               &err_out, &status, &err));
    g_test_message("stderr: %s", err_out);
    g_assert_nonnull(strstr(err_out, msg));
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 1);
}

/*
 * An image whose load address isn't RAM is refused ("is not inside RAM",
 * j784s4_evm_load_tispl()): OP-TEE at main_uart0 (0x02800000, a device),
 * and TF-A's 8 payload bytes at 0xfffffffc, across the end of the 2 GiB of
 * DDR at 0x80000000. Not tested before.
 */
static void test_tispl_outside_ram(void)
{
    g_autofree char *mmio = fit_with_load(0x9e800000, 0x02800000);
    g_autofree char *edge = fit_with_load(0x70000000, 0xfffffffc);

    check_tispl_rejected(mmio, "image tee at 0x2800000 size 0x4 is not "
                         "inside RAM");
    check_tispl_rejected(edge, "image atf at 0xfffffffc size 0x8 is not "
                         "inside RAM");
    unlink(mmio);
    unlink(edge);
}

/*
 * tispl= stands in for TI's R5 SPL, which on a board has set up the
 * console UART (main_uart8, serial_hd(0)) with U-Boot's ns16550_init
 * before the A72s start: 16x mode (MDR1 0), 8N1, DTR | RTS, divisor 26
 * (115200 from 48 MHz). Firmware that prints there without writing MDR1
 * (OP-TEE; mainline TF-A builds for main_uart0) needs it. Other UARTs,
 * and every UART without tispl= or -kernel, reset to MDR1 7 (disabled).
 */
#define MAIN_UART(n)        (0x02800000ULL + (n) * 0x10000)
#define UART_LCR            0x0c
#define UART_MCR            0x10
#define UART_LSR            0x14
#define UART_MDR1           0x20

static void check_console_preset(QTestState *qts)
{
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(8) + UART_MDR1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(8) + UART_LCR), ==, 0x03);
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(8) + UART_MCR), ==, 0x03);
    /* THR and the transmitter empty: a byte written goes out */
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(8) + UART_LSR) & 0x60, ==, 0x60);
    qtest_writel(qts, MAIN_UART(8) + UART_LCR, 0x83);
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(8) + 0x00), ==, 26);
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(8) + 0x04), ==, 0);
    qtest_writel(qts, MAIN_UART(8) + UART_LCR, 0x03);
}

static void test_tispl_console(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT);

    check_console_preset(qts);
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(2) + UART_MDR1), ==, 7);
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(0) + UART_MDR1), ==, 7);
    /* a system reset loads tispl.bin again: the same console state */
    qtest_writel(qts, MAIN_UART(8) + UART_MDR1, 7);
    qtest_system_reset(qts);
    check_console_preset(qts);
    qtest_quit(qts);

    /* no tispl=: the console UART resets as TI's sheet 243 gives */
    qts = qtest_init("-machine j784s4-evm");
    g_assert_cmphex(qtest_readl(qts, MAIN_UART(8) + UART_MDR1), ==, 7);
    qtest_quit(qts);
}

static void test_bootmode(void)
{
    static const struct {
        const char *mode;
        uint32_t wkup, main;
    } modes[] = {
        { "emmc", 0x10008, 0x01 },
        { "sd",   0x410000, 0x41 },
        { "ospi", 0x08, 0x00 },
        { "xspi", 0x18, 0x00 },
    };

    for (int i = 0; i < ARRAY_SIZE(modes); i++) {
        QTestState *qts = qtest_initf("-machine j784s4-evm,bootmode=%s",
                                      modes[i].mode);

        g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, modes[i].wkup);
        g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT), ==, modes[i].main);
        qtest_quit(qts);
    }
}

static void test_devstat_default(void)
{
    /* no tispl=, no bootmode=: all pins 0, DEVSTAT reads 0 as before */
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT), ==, 0);
    qtest_quit(qts);
}

static uint64_t gtc_cntcv(QTestState *qts)
{
    uint32_t hi, lo;

    do {
        hi = qtest_readl(qts, GTC_CNTCV_HI);
        lo = qtest_readl(qts, GTC_CNTCV_LO);
    } while (hi != qtest_readl(qts, GTC_CNTCV_HI));
    return ((uint64_t)hi << 32) | lo;
}

static void test_gtc(void)
{
    /* spl-standin=on: what -kernel and tispl= get, TI's R5 SPL's state */
    QTestState *qts = qtest_init("-machine j784s4-evm,spl-standin=on");
    uint64_t a, b;

    /* what TI's R5 SPL leaves: enabled (EN | HDBG), 200 MHz */
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0x3);
    g_assert_cmpuint(qtest_readl(qts, GTC_CNTFID0), ==, 200000000);

    /* CNTCV: 200 ticks per microsecond of virtual time */
    a = gtc_cntcv(qts);
    qtest_clock_step(qts, 1000000);
    b = gtc_cntcv(qts);
    g_assert_cmpuint(b - a, ==, 200000);

    /* CNTFID0 is stored */
    qtest_writel(qts, GTC_CNTFID0, 25000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_CNTFID0), ==, 25000000);

    /* a value loaded while disabled: CNTCV counts on from it on EN */
    qtest_writel(qts, GTC_CNTCR, 0x2);
    qtest_writel(qts, GTC_CNTCV_HI, 0x12);
    qtest_writel(qts, GTC_CNTCV_LO, 0x34);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0x2);
    qtest_writel(qts, GTC_CNTCR, 0x3);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(gtc_cntcv(qts), ==, 0x1200000034ULL + 200);

    /* reset restores the R5 SPL's state */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0x3);
    g_assert_cmpuint(qtest_readl(qts, GTC_CNTFID0), ==, 200000000);
    qtest_quit(qts);
}

static void test_gtc_enable(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,spl-standin=on");
    uint64_t a, b;

    /* EN=0 holds CNTCV, also across virtual time */
    qtest_writel(qts, GTC_CNTCR, 0x2);
    a = gtc_cntcv(qts);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(gtc_cntcv(qts), ==, a);

    /* EN=1 counts on from the held value */
    qtest_writel(qts, GTC_CNTCR, 0x3);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(gtc_cntcv(qts), ==, a + 200);

    /* a CNTCV write while enabled is ignored */
    b = gtc_cntcv(qts);
    qtest_writel(qts, GTC_CNTCV_LO, 0);
    qtest_writel(qts, GTC_CNTCV_HI, 0x55);
    g_assert_cmphex(gtc_cntcv(qts), ==, b);

    /* 64-bit accesses: a whole-count read, a load in one write */
    qtest_writel(qts, GTC_CNTCR, 0x2);
    qtest_writeq(qts, GTC_CNTCV_LO, 0x0000000affffff00ULL);
    g_assert_cmphex(qtest_readq(qts, GTC_CNTCV_LO), ==,
                    0x0000000affffff00ULL);
    qtest_writel(qts, GTC_CNTCR, 0x3);
    qtest_clock_step(qts, 5000);        /* 1000 ticks: carries */
    g_assert_cmphex(qtest_readq(qts, GTC_CNTCV_LO), ==,
                    0x0000000affffff00ULL + 1000);
    qtest_quit(qts);
}

/*
 * Nothing to boot (no -kernel, tispl= or tiboot3=): the GTC as TI resets
 * it (sheet 129: CNTCR 0, CNTFID0 0; TRM 12.9.1.1.1 "Disabled at
 * power-up"), GTC_CLKSEL 0 (sheet 76), and its count follows GTC_CLK:
 * GTC_CLKSEL 15 is MAIN_SYSCLK0, 500 MHz (TRM 5.4), 1 MAIN_PLL0 HSDIV6.
 */
static void test_gtc_reset_off(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t a;

    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x00108030), ==, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(gtc_cntcv(qts), ==, 0);

    qtest_writel(qts, GTC_CNTCR, 0x3);
    /* LOCK2_KICK0/1: GTC_CLKSEL is in CTRL_MMR0 partition 2 */
    qtest_writel(qts, 0x00109008, 0x68ef3490);
    qtest_writel(qts, 0x0010900c, 0xd172bc5a);
    qtest_writel(qts, 0x00108030, 15);
    a = gtc_cntcv(qts);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(gtc_cntcv(qts) - a, ==, 500000);
    /* a rate change counts on from the count so far */
    a = gtc_cntcv(qts);
    qtest_writel(qts, 0x00108030, 1);
    qtest_clock_step(qts, 1000000);
    g_test_message("GTC_CLKSEL 1: %" PRIu64 " ticks per ms",
                   gtc_cntcv(qts) - a);
    g_assert_cmpuint(gtc_cntcv(qts), >, a);

    /* a system reset is the power-on reset: off again, CLKSEL 0 */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x00108030), ==, 0);
    g_assert_cmphex(gtc_cntcv(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * The four frames, TI's register workbook 20250808 sheet 129
 * (GTC0): resets, read-only fields, CNTCVS = CNTCV.
 */
static void test_gtc_frames(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,spl-standin=on");
    uint64_t a;

    /* GTC_CFG0: PID, GTC_PID, PUSHEVT (5:0 R/W) */
    g_assert_cmphex(qtest_readl(qts, GTC_CFG0 + 0x0), ==, 0x61800209);
    g_assert_cmphex(qtest_readl(qts, GTC_CFG0 + 0x4), ==, 0x661a0000);
    g_assert_cmphex(qtest_readl(qts, GTC_CFG0 + 0x8), ==, 0);
    qtest_writel(qts, GTC_CFG0 + 0x8, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, GTC_CFG0 + 0x8), ==, 0x3f);
    qtest_writel(qts, GTC_CFG0 + 0x0, 0);           /* read-only */
    g_assert_cmphex(qtest_readl(qts, GTC_CFG0 + 0x0), ==, 0x61800209);

    /* GTC_CFG1: CNTSR and CNTFID1 0, CNTCR FCREQ (31:8) read-only */
    g_assert_cmphex(qtest_readl(qts, GTC_CNTSR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID1), ==, 0);
    qtest_writel(qts, GTC_CNTFID1, 1);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID1), ==, 0);
    qtest_writel(qts, GTC_CNTCR, 0xffffff03);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0x3);

    /* GTC_CFG2: CNTCVS reads the count, 64-bit at once; read-only */
    qtest_writel(qts, GTC_CNTCR, 0x2);
    a = gtc_cntcv(qts);
    g_assert_cmphex(qtest_readl(qts, GTC_CFG2 + 0x0), ==, (uint32_t)a);
    g_assert_cmphex(qtest_readl(qts, GTC_CFG2 + 0x4), ==, a >> 32);
    g_assert_cmphex(qtest_readq(qts, GTC_CFG2), ==, a);
    qtest_writel(qts, GTC_CFG2 + 0x0, 0);
    g_assert_cmphex(qtest_readq(qts, GTC_CFG2), ==, a);
    qtest_writel(qts, GTC_CNTCR, 0x3);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readq(qts, GTC_CFG2), ==, a + 200);

    /* GTC_CFG3: CNTTIDR 0, no timer frames */
    g_assert_cmphex(qtest_readl(qts, GTC_CFG3 + 0x8), ==, 0);

    /* device reset: PUSHEVT 0 again */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GTC_CFG0 + 0x8), ==, 0);
    qtest_quit(qts);
}

/* MSMC_CFGS0 and MSMC2_CFGS0: TI's sheet 59 resets and access */
#define MSMC_CFG            0x6e000000ULL
#define MSMC2_CFG           0x6c800000ULL

static void test_msmc_cfg(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x3080), ==, 0x80000000);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x6000), ==,
                    0x003f003f003f0040ULL);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x6200), ==,
                    0x003f003f003f0040ULL);
    /* erratum i2378's writes, 32-bit */
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x8000), ==, 0x303);
    qtest_writel(qts, MSMC_CFG + 0x8000, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x8000), ==, 0x0f0f3333);
    qtest_writel(qts, MSMC_CFG + 0x8008, 0x303);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x8008), ==, 0x303);
    /* SBNDCOH: the high word on its own */
    qtest_writel(qts, MSMC_CFG + 0x6004, 0x00110022);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x6000), ==,
                    0x00110022003f0040ULL);
    /* writeback-invalidate: WBINV_ACTIVE 0 once its window is over */
    qtest_writel(qts, MSMC_CFG + 0x4000, 0x11);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x4000), ==, 0);
    /* CACHE_CTRL: R/W fields stored, SZ_TRANSITION 0 after the resize */
    qtest_writel(qts, MSMC_CFG + 0x1000, 0xffffffff);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x1000), ==, 0x50f);
    /* null-target error: set, enable, status, clear */
    qtest_writel(qts, MSMC_CFG + 0x5008, 1);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x5008), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x5000), ==, 0);
    qtest_writel(qts, MSMC_CFG + 0x5018, 1);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x5000), ==, 1);
    qtest_writel(qts, MSMC_CFG + 0x5010, 1);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x5008), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x5000), ==, 0);
    qtest_writel(qts, MSMC_CFG + 0x5020, 1);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x5018), ==, 0);
    /* read-only */
    qtest_writel(qts, MSMC_CFG + 0xa000, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0xa000), ==, 0);
    /* MSMC2 only: PRIO_ARB_CTRL, AW_NC_OVERRIDE */
    g_assert_cmphex(qtest_readq(qts, MSMC2_CFG + 0x9000), ==, 0x800000);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x9000), ==, 0);
    qtest_writel(qts, MSMC2_CFG + 0xb000, 0xff);
    g_assert_cmphex(qtest_readq(qts, MSMC2_CFG + 0xb000), ==, 0xf);
    /* reset */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MSMC_CFG + 0x8000), ==, 0x303);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x6000), ==,
                    0x003f003f003f0040ULL);
    qtest_quit(qts);
}

/*
 * MSMC SRAM carve-out and null slave (TRM 8.1.2.3.2, 8.1.2.5): CACHE_SIZE
 * 2 takes the top 2 MB; accesses there and past 8 MB are addressing
 * errors, flagged in SMIRSTAT, counted, the first one captured.
 */
static void test_msmc_null_slave(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, 0x70600000, 0x5a5a5a5a);
    qtest_writeq(qts, MSMC_CFG + 0x1000, 2);
    qtest_clock_step(qts, 1000 * 1000);     /* the size transition */
    g_assert_cmphex(qtest_readl(qts, 0x705ffffc), ==, 0);
    qtest_writel(qts, 0x705ffffc, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, 0x705ffffc), ==, 0x12345678);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x5008), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x70600000), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x5008), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0xa000), ==, 0x70600000);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0xa008) & 0x3ff, ==, 4);
    qtest_writel(qts, 0x72000000, 0);              /* past 8 MB: counted */
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0xa000), ==, 0x70600000);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0xa018), ==, 2);
    qtest_writeq(qts, MSMC_CFG + 0x5010, 1);       /* SMIRC re-arms */
    qtest_writel(qts, 0x72000000, 0);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0xa000), ==, 0x72000000);
    /* back to all SRAM: the contents were kept */
    qtest_writeq(qts, MSMC_CFG + 0x1000, 0);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, 0x70600000), ==, 0x5a5a5a5a);
    qtest_writeq(qts, MSMC_CFG + 0x1000, 8);
    qtest_clock_step(qts, 1000 * 1000);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x70000000 + 0x10), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MSMC_CFG + 0x5008), ==, 0);
    qtest_quit(qts);
}

/*
 * COMPUTE_CLUSTERHP0_DMSC_BOOT (sheet 61): resets, and PM_CONFIG0's L2
 * flush request answered in PM_STATUS0 (L2_HW_FLUSH, bit 12).
 * PM_STATUSn follows the A72 cores (ti-j7-cc-boot.c): TI's reset 200Fh
 * is every core held in reset, as with mcu-r5f=on (the A72s off until
 * TISCI releases them); the plain machine boots A72 core 0 directly, so
 * there cluster 0 reads core 0 running (not WFI, no L2 standby), Eh.
 */
static void test_cc_boot(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, 0x45a0102c), ==, 0xe);
    g_assert_cmphex(qtest_readl(qts, 0x45a0202c), ==, 0x200f);
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm,mcu-r5f=on");
    g_assert_cmphex(qtest_readl(qts, 0x45a00000), ==, 0x60000000);
    g_assert_cmphex(qtest_readl(qts, 0x45a01000), ==, 0x0001ff01);
    g_assert_cmphex(qtest_readl(qts, 0x45a05000), ==, 0x090000ff);
    g_assert_cmphex(qtest_readl(qts, 0x45a0102c), ==, 0x200f);
    qtest_writel(qts, 0x45a01028, 0xf18 | (1 << 5));
    g_assert_cmphex(qtest_readl(qts, 0x45a0102c), ==, 0x300f);
    qtest_writel(qts, 0x45a01028, 0xf18);
    g_assert_cmphex(qtest_readl(qts, 0x45a0102c), ==, 0x200f);
    qtest_writel(qts, 0x45a01008, 0x70000000);
    g_assert_cmphex(qtest_readl(qts, 0x45a01008), ==, 0x70000000);
    g_assert_cmphex(qtest_readl(qts, 0x45a03000), ==, 0);   /* port 2 */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x45a01008), ==, 0);
    qtest_quit(qts);
}

/* NAVSS0 NBSS, NB0, NB1, MSMC0 slave VIRTID: sheets 189-191 */
static void test_nbss(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, 0x03700000), ==, 0x66436200);
    g_assert_cmphex(qtest_readl(qts, 0x03702000), ==, 0x66100101);
    g_assert_cmphex(qtest_readl(qts, 0x03703000), ==, 0x66100101);
    g_assert_cmphex(qtest_readl(qts, 0x03710000), ==, 0x66382100);
    /* TI's R5 SPL setup_navss_nb(): NB0 bit 1, NB1 bit 2 (NB1 3 bits) */
    qtest_writel(qts, 0x03702010, 0x6);
    qtest_writel(qts, 0x03703010, 0xc);
    g_assert_cmphex(qtest_readl(qts, 0x03702010), ==, 0x2);
    g_assert_cmphex(qtest_readl(qts, 0x03703010), ==, 0x4);
    qtest_writel(qts, 0x0371004c, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x0371004c), ==, 0xfff);
    qtest_writel(qts, 0x03700000, 0);
    g_assert_cmphex(qtest_readl(qts, 0x03700000), ==, 0x66436200);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x03702010), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x0371004c), ==, 0);
    qtest_quit(qts);
}

static void test_gtc_subword(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,spl-standin=on");

    /* a byte write to CNTCR's byte 1 keeps EN and HDBG in byte 0 */
    qtest_writeb(qts, GTC_CNTCR + 1, 0x00);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0x3);
    /* a byte write to byte 0 changes only it */
    qtest_writeb(qts, GTC_CNTCR, 0x2);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0x2);
    g_assert_cmphex(qtest_readb(qts, GTC_CNTCR), ==, 0x2);
    /* a half-word write merges into CNTFID0 */
    qtest_writew(qts, GTC_CNTFID0 + 2, 0x0001);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID0), ==,
                    (200000000 & 0xffff) | 0x10000);
    g_assert_cmphex(qtest_readw(qts, GTC_CNTFID0 + 2), ==, 0x0001);
    qtest_quit(qts);
}

#define TRNG                0x40910000ULL
#define TRNG_STATUS         (TRNG + 0x10)
#define TRNG_CONTROL        (TRNG + 0x14)
#define TRNG_ENABLE         (1U << 10)

static void test_trng(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t v[8];
    bool nonzero = false;
    int i;

    /* disabled: no READY, outputs read 0 */
    g_assert_cmphex(qtest_readl(qts, TRNG_STATUS) & 1, ==, 0);
    for (i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, TRNG + 4 * i), ==, 0);
    }

    /* enabled: READY, outputs give data */
    qtest_writel(qts, TRNG_CONTROL, TRNG_ENABLE);
    g_assert_cmphex(qtest_readl(qts, TRNG_STATUS) & 1, ==, 1);
    for (i = 0; i < 8; i++) {
        v[i] = qtest_readl(qts, TRNG + 4 * (i % 4));
        nonzero |= v[i] != 0;
    }
    g_assert_true(nonzero);
    g_assert_true(memcmp(v, v + 4, sizeof(v) / 2) != 0);
    qtest_writel(qts, TRNG_STATUS, 1);  /* INTACK */

    /* disabled again: 0 */
    qtest_writel(qts, TRNG_CONTROL, 0);
    g_assert_cmphex(qtest_readl(qts, TRNG), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-boot/tispl-load", test_tispl_load);
    qtest_add_func("/j784s4-boot/tispl-raw-0x30", test_tispl_raw_0x30);
    qtest_add_func("/j784s4-boot/tispl-outside-ram", test_tispl_outside_ram);
    qtest_add_func("/j784s4-boot/tispl-console", test_tispl_console);
    qtest_add_func("/j784s4-boot/bootmode", test_bootmode);
    qtest_add_func("/j784s4-boot/devstat-default", test_devstat_default);
    qtest_add_func("/j784s4-boot/gtc", test_gtc);
    qtest_add_func("/j784s4-boot/gtc-enable", test_gtc_enable);
    qtest_add_func("/j784s4-boot/gtc-subword", test_gtc_subword);
    qtest_add_func("/j784s4-boot/gtc-frames", test_gtc_frames);
    qtest_add_func("/j784s4-boot/gtc-reset-off", test_gtc_reset_off);
    qtest_add_func("/j784s4-boot/msmc-cfg", test_msmc_cfg);
    qtest_add_func("/j784s4-boot/nbss", test_nbss);
    qtest_add_func("/j784s4-boot/msmc-null-slave", test_msmc_null_slave);
    qtest_add_func("/j784s4-boot/cc-boot", test_cc_boot);
    qtest_add_func("/j784s4-boot/trng", test_trng);

    return g_test_run();
}
