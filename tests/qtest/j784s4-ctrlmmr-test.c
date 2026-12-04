/*
 * QTest: the j784s4-evm's CTRL_MMR registers stored from TI's register
 * workbook J784S4_Registers_Public_20250808 sheet 76_CTRL_MMR0 (resets
 * and R/W fields, hw/arm/ti-j784s4-ctrlmmr-regs.c.inc): PADCONFIGn
 * (WKUP_EVT read-only, LOCK), TIMERn_CTRL/TIMERIOn_CTRL, PCIEn_CTRL,
 * ACSPCIEn_CTRL; and the LOCKn_KICK0/1 kick protection (TRM SPRUJ52E
 * 5.1.2.3: keys 68EF3490h/D172BC5Ah, KICK0 bit 0 UNLOCKED), stored by
 * default and enforced with ctrlmmr-lock=on; the boot pins (mcu-bootmode=,
 * main-bootmode=, bootmode=) in DEVSTAT/BOOTCFG, POST_STAT, and the reset
 * causes in RESET_SRC_STAT and RST_STAT.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define MAIN                0x00100000ULL
#define MCU                 0x40f00000ULL
#define WKUP                0x43000000ULL
#define PADCONFIG(b, n)     ((b) + 0x1c000 + 4 * (n))
#define PCIE0_CTRL          (MAIN + 0x4070)
#define PCIE3_CTRL          (MAIN + 0x407c)
#define TIMER0_CTRL         (MAIN + 0x4200)
#define TIMERIO0_CTRL       (MAIN + 0x4280)
#define MCU_TIMER1_CTRL     (MCU + 0x4204)
#define MCU_TIMERIO0_CTRL   (MCU + 0x4280)
#define ACSPCIE0_CTRL       (MAIN + 0x18090)
#define KICK0(b, p)         ((b) + 0x4000 * (p) + 0x1008)
#define KICK1(b, p)         ((b) + 0x4000 * (p) + 0x100c)
#define KEY0                0x68ef3490
#define KEY1                0xd172bc5a
#define LOCK                0x80000000u
#define WKUP_EVT            0x40000000u
#define MTOG_IDLE_STAT      0x80000000u

/*
 * Boot pins (TRM SPRUJ52E 4.3, Tables 4-2 to 4-11) in WKUP DEVSTAT/BOOTCFG
 * (MCU 9:0, MAIN 23:16; sheet 76 l.51824-51833) and MAIN DEVSTAT/BOOTCFG
 * (7:0; l.12-17): DEVSTAT R/W, BOOTCFG read-only, both reset to the pins.
 */
#define WKUP_DEVSTAT        (WKUP + 0x30)
#define WKUP_BOOTCFG        (WKUP + 0x34)
#define MAIN_DEVSTAT        (MAIN + 0x30)
#define MAIN_BOOTCFG        (MAIN + 0x34)
#define POST_SEL_STAT       (WKUP + 0x38)
#define POST_OPT            (WKUP + 0x3c)
#define POST_STAT           (WKUP + 0xc2c0)
#define RESET_SRC_STAT      (WKUP + 0x50)
#define MAIN_WARM_RST_CTRL  (WKUP + 0x18174)
#define RST_STAT            (WKUP + 0x18178)

/*
 * The machine with every kick-locked partition unlocked, as TI's SPL
 * leaves most of them (mmr_unlock(): KICK0 then KICK1; TRM 5.1.2.3): the
 * plain machine starts with all of them locked.
 */
static void kick_all(QTestState *q)
{
    static const uint64_t base[3] = { 0x00100000, 0x40f00000, 0x43000000 };

    for (int i = 0; i < 3; i++) {
        for (int p = 0; p < 8; p++) {
            if ((i == 0 && (p == 4 || p == 6)) || (i == 1 && p > 3)) {
                continue;   /* no kick registers */
            }
            qtest_writel(q, KICK0(base[i], p), KEY0);
            qtest_writel(q, KICK1(base[i], p), KEY1);
        }
    }
}

static QTestState *open_init(const char *args)
{
    QTestState *q = qtest_init(args);

    kick_all(q);
    return q;
}

static QTestState *open_initf(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static QTestState *open_initf(const char *fmt, ...)
{
    va_list ap;
    g_autofree char *args = NULL;

    va_start(ap, fmt);
    args = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    return open_init(args);
}

static void check_pins(const char *args, uint32_t mcu, uint32_t main_pins)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm%s", args);
    uint32_t wkup = mcu | main_pins << 16;

    g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, wkup);
    g_assert_cmphex(qtest_readl(qts, WKUP_BOOTCFG), ==, wkup);
    g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT), ==, main_pins);
    g_assert_cmphex(qtest_readl(qts, MAIN_BOOTCFG), ==, main_pins);
    qtest_quit(qts);
}

/* Primary mode A (MCU 5:3) and B (BOOTMODE 0), Table 4-8 */
static void test_pins_primary(void)
{
    check_pins(",mcu-bootmode=0x08,main-bootmode=0x01", 0x08, 0x01); /* eMMC */
    check_pins(",mcu-bootmode=0x38,main-bootmode=0x00", 0x38, 0x00); /* UART */
    check_pins(",mcu-bootmode=0x18,main-bootmode=0x01", 0x18, 0x01);
}

/* Backup mode (BOOTMODE 3:1, Table 4-9) and its config bit 7 (4-11) */
static void test_pins_backup(void)
{
    check_pins(",mcu-bootmode=0x08,main-bootmode=0x0b", 0x08, 0x0b); /* SD */
    check_pins(",mcu-bootmode=0x08,main-bootmode=0x87", 0x08, 0x87);
}

/* Primary config BOOTMODE 6:4 (Table 4-10), e.g. MMC/SD port 1 */
static void test_pins_config(void)
{
    check_pins(",mcu-bootmode=0x00,main-bootmode=0x71", 0x00, 0x71);
}

/* MCU only (MCU 6), PLL config (2:0, Table 4-3), POST pins (9:8, 4-5) */
static void test_pins_mcu(void)
{
    static const struct {
        uint32_t mcu, post_stat;
    } c[] = {
        { 0x04f, 0x103 },   /* MCU only OSPI, no PLL setup, POST option 1 */
        { 0x10a, 0x103 },   /* option 2: LBISTs in parallel, PBIST */
        { 0x209, 0x001 },   /* option 3: SMS LBIST only */
        { 0x30b, 0 },       /* bypass */
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *a = g_strdup_printf(",mcu-bootmode=0x%x", c[i].mcu);
        QTestState *qts = qtest_initf("-machine j784s4-evm%s", a);

        g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, c[i].mcu);
        g_assert_cmphex(qtest_readl(qts, POST_STAT), ==, c[i].post_stat);
        g_assert_cmphex(qtest_readl(qts, POST_SEL_STAT), ==, 0);
        g_assert_cmphex(qtest_readl(qts, POST_OPT), ==, 0x20f0e);
        qtest_quit(qts);
    }
}

/* bootmode= keeps its values; a pin property wins for its own pins */
static void test_pins_bootmode(void)
{
    check_pins(",bootmode=sd", 0x00, 0x41);
    check_pins(",bootmode=sd,mcu-bootmode=0x308", 0x308, 0x41);
    check_pins(",bootmode=qspi,main-bootmode=0x01", 0x10, 0x01);
    check_pins("", 0, 0);
}

/* DEVSTAT is R/W (sheet 76), BOOTCFG keeps the latched pins; reset */
static void test_pins_rw(void)
{
    QTestState *qts = open_init("-machine j784s4-evm,bootmode=emmc");

    qtest_writel(qts, WKUP_DEVSTAT, 0xffffffff);
    qtest_writel(qts, WKUP_BOOTCFG, 0);
    qtest_writel(qts, MAIN_DEVSTAT, 0xffffffff);
    qtest_writel(qts, MAIN_BOOTCFG, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, 0x00ff03ff);
    g_assert_cmphex(qtest_readl(qts, WKUP_BOOTCFG), ==, 0x10008);
    g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT), ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, MAIN_BOOTCFG), ==, 0x01);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, 0x10008);
    g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT), ==, 0x01);
    qtest_quit(qts);
}

/*
 * Reset causes in RESET_SRC_STAT (sheet 76 l.51855-51872) and RST_STAT
 * (l.53668-53672): power-on 0 and both DONE bits; a MAIN warm reset
 * (SW_MAIN_WARMRST, bit 1, W1C); TISCI SYS_RESET, WKUP_DMSC0's warm reset
 * (WARM_OUT_RST, bit 16), which keeps the earlier bits; MCU_WARM_RST_CTRL
 * 0110 (SW_MCU_WARMRST, bit 0, l.53675), the same; a QEMU system
 * reset (MCU_PORz, power-on) clears them.
 */
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)

static uint32_t wait_src(QTestState *qts, uint32_t bits)
{
    uint32_t v = 0;

    for (int i = 0; i < 200; i++) {
        v = qtest_readl(qts, RESET_SRC_STAT);
        if ((v & bits) == bits) {
            break;
        }
        g_usleep(10 * 1000);
    }
    return v;
}

/* HW-VERIFY(ctrl): a warm reset (SW_MCU_WARMRST, TISCI SYS_RESET, MCU_RESETz, thermal) keeps the RESET_SRC_STAT cause bits already set and adds its own; only MCU_PORz clears the register; TI: silent (TRM SPRUJ52E 5.3 Tables 5-29/5-30 and workbook sheet 76 l.51855-51872 list the write-1-to-clear cause bits, not which reset clears them); check: EVM: reboot once from Linux (TISCI SYS_RESET), stop in U-Boot and md.l 0x43000050 1 (expect bit 16; if it reads 0 TI's boot software clears the register and the check needs JTAG before the R5 SPL runs); do not clear it; unlock WKUP partition 6 (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a); mw.l 0x4301817c 0x00060000 (SW_MCU_WARMRST: the board reboots); stop in U-Boot again, md.l 0x43000050 1: the model is right at 0x00010001, a chip that clears on warm reset reads 0x00000001 */
/* HW-VERIFY(ctrl): TISCI SYS_RESET is recorded as RESET_SRC_STAT bit 16 WARM_OUT_RST (the sheet's SMS warm reset read as WKUP_DMSC0's warm reset), never as bit 19 COLD_OUT_RST; TI: TRM SPRUJ52E Table 5-29 lists WKUP_DMSC0 warm and cold resets as equivalent to MCU_RESETz and workbook sheet 76 l.51862 says a SMS Warm reset occurred; neither ties the TISCI SYS_RESET message (0x0005) to one of the two bits; check: EVM: in U-Boot clear the causes (unlock WKUP partition 0: mw.l 0x43001008 0x68ef3490; mw.l 0x4300100c 0xd172bc5a; mw.l 0x43000050 0x01190b0b), boot Linux, reboot, stop in U-Boot, md.l 0x43000050 1: the model is right at 0x00010000 (0x00080000 would be the cold bit) */
static void test_reset_causes(void)
{
    QTestState *qts = open_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RST_STAT), ==, 0x10001);
    qtest_writel(qts, MAIN_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, 2), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RST_STAT), ==, 0x10001);
    qtest_writel(qts, RESET_SRC_STAT, 2);               /* W1C */
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    qtest_writel(qts, MAIN_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, 2), ==, 2);

    /* SYS_RESET (0x0005), host 12 (A72_2) on thread 13, AOP */
    qtest_writel(qts, SP_TARGET(13) + 0x04, (1u << 24) | (12 << 16) | 5);
    qtest_writel(qts, SP_TARGET(13) + 0x08, 0);
    qtest_writel(qts, SP_TARGET(13) + 0x3c, 0);
    g_assert_cmphex(wait_src(qts, 0x10000), ==, 0x10002);
    g_assert_cmphex(qtest_readl(qts, RST_STAT), ==, 0x10001);
    kick_all(qts);      /* the warm reset locked the partitions again */

    /* MCU_WARM_RST_CTRL SW_WARMRST 0110: SW_MCU_WARMRST (bit 0) */
    g_assert_cmphex(qtest_readl(qts, WKUP + 0x1817c), ==, 0xf0000);
    qtest_writel(qts, WKUP + 0x1817c, 0x60000);
    g_assert_cmphex(wait_src(qts, 1), ==, 0x10003);
    g_assert_cmphex(qtest_readl(qts, WKUP + 0x1817c), ==, 0xf0000);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    qtest_quit(qts);
}

/*
 * A Linux reboot on the -kernel path: QEMU's PSCI SYSTEM_RESET stands in
 * for TI's BL31, which sends TISCI SYS_RESET, WKUP_DMSC0's warm reset
 * (Table 5-29): RESET_SRC_STAT WARM_OUT_RST (bit 16), and the warm keeps
 * of 5.3.7.3 (pad config, DEVSTAT), as on the tispl= path. The image
 * at DDR + 0x80000 calls SYSTEM_RESET once (a flag word in DDR, which
 * no reset touches, says it did) and spins after the reboot.
 */
static void test_psci_system_reset(void)
{
    static const uint32_t code[] = {
        0xd2b00121,     /* movz x1, #0x8009, lsl #16: the flag */
        0xb9400022,     /* ldr w2, [x1] */
        0x35000002,     /* cbnz w2, . (rebooted: spin) */
        0x52800022,     /* movz w2, #1 */
        0xb9000022,     /* str w2, [x1] */
        0x52800120,     /* movz w0, #9 */
        0x72b08000,     /* movk w0, #0x8400, lsl #16: SYSTEM_RESET */
        0xd4000003,     /* smc #0 */
        0x14000000,     /* b . */
    };
    const uint64_t flag = 0x80090000ULL;
    g_autofree char *path = NULL;
    uint32_t img[ARRAY_SIZE(code)];
    int fd = g_file_open_tmp("j784s4-ctrlmmr-XXXXXX", &path, NULL);
    QTestState *q;

    g_assert_cmpint(fd, >=, 0);
    for (size_t i = 0; i < ARRAY_SIZE(code); i++) {
        img[i] = cpu_to_le32(code[i]);
    }
    g_assert_cmpint(write(fd, img, sizeof(img)), ==, sizeof(img));
    close(fd);
    q = open_initf("-machine j784s4-evm,bare-kernel=on -kernel %s "
                   "-accel tcg -S", path);
    unlink(path);
    g_assert_cmphex(qtest_readl(q, RESET_SRC_STAT), ==, 0);
    qtest_writel(q, PADCONFIG(WKUP, 2), 0x00050001);
    qtest_writel(q, WKUP_DEVSTAT, 0x00ff03ff);
    qtest_qmp_assert_success(q, "{ 'execute': 'cont' }");
    g_assert_cmphex(wait_src(q, 1u << 16), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(q, flag), ==, 1);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 2)), ==, 0x00050001);
    g_assert_cmphex(qtest_readl(q, WKUP_DEVSTAT), ==, 0x00ff03ff);
    qtest_quit(q);
}

/*
 * Reset sources from outside the registers (TRM SPRUJ52E Table 5-29):
 * the MCU_RESETz and RESET_REQz pins (SoC gpio-in, active low, falling
 * edge) and the VTM's THERM_MAXTEMP_OUTRANGE_ALERT (5.2, a warm reset).
 */
static void test_reset_pins(void)
{
    QTestState *qts = open_init("-machine j784s4-evm");

    qtest_set_irq_in(qts, "/machine/soc", "reset-reqz", 0, 0);
    g_assert_cmphex(wait_src(qts, 1u << 9), ==, 1u << 9);  /* MAIN only */
    qtest_set_irq_in(qts, "/machine/soc", "reset-reqz", 0, 1);
    qtest_writel(qts, RESET_SRC_STAT, 1u << 9);
    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 0);
    g_assert_cmphex(wait_src(qts, 1u << 8), ==, 1u << 8);
    /* held low: no second reset; back high and low again: one more */
    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 1);
    kick_all(qts);      /* the warm reset locked the partitions again */
    qtest_writel(qts, RESET_SRC_STAT, 1u << 8);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);

    /* VTM_CFG2 0x42050000: TS0 MAXT_OUTRG_EN, THR 1022 / THR0 1000, ANY_EN */
    qtest_writel(qts, 0x42050300, (1u << 11) | 0x50);   /* CLRZ, CONT */
    qtest_writel(qts, 0x42050010, (1000u << 16) | 1022);
    qtest_writel(qts, 0x4205000c, 1);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    qobject_unref(qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                            "'path':'/machine/soc/wkup_vtm0',"
                            "'property':'temperature','value':160000}}"));
    /* the sensor latches the new code at its next conversion end */
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(wait_src(qts, 1u << 24), ==, 1u << 24);
    /*
     * a warm reset: the VTM keeps its POR-only registers (sheet 249) and
     * the alert; cooled to THR0 the alert falls and the reset is released
     * (TRM 5.2.3.2.4.2.4.1; tests/qtest/j784s4-vtm-test.c maxt)
     */
    g_assert_cmphex(qtest_readl(qts, 0x4205000c), ==, 1);
    qtest_writel(qts, RESET_SRC_STAT, 1u << 24);
    qobject_unref(qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                            "'path':'/machine/soc/wkup_vtm0',"
                            "'property':'temperature','value':45000}}"));
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(wait_src(qts, 1u << 24), ==, 1u << 24);
    qtest_quit(qts);
}

static void test_padconfig(void)
{
    QTestState *q = open_init("-machine j784s4-evm");

    /* sheet 76 l.27580, l.27707, l.36346, l.64222, l.64306 */
    g_assert_cmphex(qtest_readl(q, PADCONFIG(MAIN, 0)), ==, 0x00004007);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(MAIN, 1)), ==, 0x08214007);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(MAIN, 68)), ==, 0x00044000);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 0)), ==, 0x08214007);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 1)), ==, 0x08254007);
    /* R/W bits only: WKUP_EVT (30, R) and the reserved 10:9, 6 stay 0 */
    qtest_writel(q, PADCONFIG(MAIN, 1), ~LOCK);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(MAIN, 1)), ==, 0x3ffff9bf);
    qtest_writel(q, PADCONFIG(MAIN, 1), 0x00050001);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(MAIN, 1)), ==, 0x00050001);
    /* LOCK: locked from further writes, until reset */
    qtest_writel(q, PADCONFIG(WKUP, 2), LOCK | 0x7);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 2)), ==, LOCK | 0x7);
    qtest_writel(q, PADCONFIG(WKUP, 2), 0x1);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 2)), ==, LOCK | 0x7);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 2)), ==, 0x08214007);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(MAIN, 1)), ==, 0x08214007);
    qtest_quit(q);
}

static void test_timerio_pcie(void)
{
    QTestState *q = open_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(q, TIMER0_CTRL), ==, 0);
    qtest_writel(q, TIMER0_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, TIMER0_CTRL), ==, 0x7);
    qtest_writel(q, TIMERIO0_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, TIMERIO0_CTRL), ==, 0x1f);
    qtest_writel(q, MCU_TIMER1_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, MCU_TIMER1_CTRL), ==, 0x10f);
    g_assert_cmphex(qtest_readl(q, MCU_TIMERIO0_CTRL), ==, 0xf);
    /* PCIEn_CTRL: GENERATION_SEL 1:0 reset 2, MODE_SEL 7, LANE_COUNT 9:8 */
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x2);
    g_assert_cmphex(qtest_readl(q, PCIE3_CTRL), ==, 0x2);
    qtest_writel(q, PCIE0_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x383);
    /* ACSPCIEn_CTRL: BANDGAP_OK (bit 24, R) 1 */
    g_assert_cmphex(qtest_readl(q, ACSPCIE0_CTRL), ==, 0x01000003);
    qtest_writel(q, ACSPCIE0_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, ACSPCIE0_CTRL), ==, 0x01000103);
    qtest_quit(q);
}

/* Default: the kick state is stored and read back, writes go through. */
/* HW-VERIFY(ctrl): LOCKn_KICK0 reads back its key bits 31:1 as written with bit 0 the UNLOCKED status, and LOCKn_KICK1 reads back as written; TI: workbook sheet 76_CTRL_MMR0 LOCKn_KICK0/1 rows give 31:0 R/W reset 0 and KICK0 bit 0 UNLOCKED; TRM SPRUJ52E 5.1.2.3 does not say what a read of a written key returns; check: U-Boot: mw.l 0x43001008 0 (locks WKUP partition 0); mw.l 0x43001008 0x68ef3490; md.l 0x43001008 1 reads 0x68ef3490 if the model is right; mw.l 0x4300100c 0xd172bc5a; md.l 0x43001008 2: 0x68ef3491 0xd172bc5a (a chip that hides the keys reads 0x00000001 0x00000000) */
static void test_kick_stored(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)), ==, 0);
    qtest_writel(q, PCIE0_CTRL, 0x80);     /* locked, not enforced */
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x80);
    qtest_writel(q, KICK0(MAIN, 1), KEY0);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)), ==, KEY0);
    qtest_writel(q, KICK1(MAIN, 1), KEY1);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)), ==, KEY0 | 1);
    g_assert_cmphex(qtest_readl(q, KICK1(MAIN, 1)), ==, KEY1);
    /* other partitions stay locked */
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 0)), ==, 0);
    /* any other value locks */
    qtest_writel(q, KICK1(MAIN, 1), 0);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)), ==, KEY0);
    qtest_writel(q, KICK1(MAIN, 1), KEY1);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)), ==, KEY0 | 1);
    qtest_writel(q, KICK0(MAIN, 1), 0x1234);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)), ==, 0x1234);
    /* KICK1 alone (KICK0 not the key) does not unlock */
    qtest_writel(q, KICK1(MAIN, 1), KEY1);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)) & 1, ==, 0);
    /* MCU and WKUP partitions; MAIN partition 4 has no kick registers */
    qtest_writel(q, KICK0(MCU, 3), KEY0);
    qtest_writel(q, KICK1(MCU, 3), KEY1);
    g_assert_cmphex(qtest_readl(q, KICK0(MCU, 3)), ==, KEY0 | 1);
    qtest_writel(q, KICK0(WKUP, 7), KEY0);
    qtest_writel(q, KICK1(WKUP, 7), KEY1);
    g_assert_cmphex(qtest_readl(q, KICK0(WKUP, 7)), ==, KEY0 | 1);
    qtest_writel(q, KICK0(MAIN, 4), KEY0);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 4)), ==, 0);
    /* reset locks */
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, KICK0(WKUP, 7)), ==, 0);
    g_assert_cmphex(qtest_readl(q, KICK1(WKUP, 7)), ==, 0);
    qtest_quit(q);
}

/* ctrlmmr-lock=on: a locked partition refuses writes. */
static void test_kick_enforced(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=on");

    qtest_writel(q, PCIE0_CTRL, 0x80);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x2);
    qtest_writel(q, PADCONFIG(WKUP, 3), 0x1);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 3)), ==, 0x08254007);
    qtest_writel(q, KICK0(MAIN, 1), KEY0);
    qtest_writel(q, KICK1(MAIN, 1), KEY1);
    qtest_writel(q, PCIE0_CTRL, 0x80);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x80);
    qtest_writel(q, KICK0(WKUP, 7), KEY0);
    qtest_writel(q, KICK1(WKUP, 7), KEY1);
    qtest_writel(q, PADCONFIG(WKUP, 3), 0x1);
    g_assert_cmphex(qtest_readl(q, PADCONFIG(WKUP, 3)), ==, 0x1);
    /* relock: refused again */
    qtest_writel(q, KICK0(MAIN, 1), 0);
    qtest_writel(q, PCIE0_CTRL, 0x1);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x80);
    qtest_quit(q);
}

/*
 * ctrlmmr-lock=auto (the default): enforced; with spl-standin on (its
 * auto: -kernel or tispl= and no tiboot3=) the partitions TI's SPL
 * ctrl_mmr_unlock()s (U-Boot 11.02.18 j784s4_init.c: WKUP 0-4, 6, 7, MCU
 * 0-3, MAIN 0, 1, 2, 3, 5, 7) start unlocked, the rest (WKUP 5) locked; a
 * locked write sets KICK_ERR and latches the fault. Without the stand-in
 * (the plain machine, tiboot3=) every partition is locked out of reset.
 */
static void test_kick_auto(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,spl-standin=on");
    static const uint8_t open[3][8] = {
        { 1, 1, 1, 1, 0, 1, 0, 1 }, { 1, 1, 1, 1 },
        { 1, 1, 1, 1, 1, 0, 1, 1 },
    };
    static const uint64_t base[3] = { MAIN, MCU, WKUP };

    for (int i = 0; i < 3; i++) {
        for (int p = 0; p < 8; p++) {
            if ((i == 0 && (p == 4 || p == 6)) || (i == 1 && p > 3)) {
                continue;   /* no kick registers */
            }
            g_assert_cmphex(qtest_readl(q, KICK0(base[i], p)) & 1, ==,
                            open[i][p]);
        }
    }
    qtest_writel(q, PCIE0_CTRL, 0x80);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x80);
    /* WKUP PMCTRL_SYS (partition 5) refused, KICK_ERR and the fault */
    qtest_writel(q, WKUP + 0x14080, 0x30);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14080), ==, 0x10);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1010), ==, 0x4);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1024), ==, 0x43014080);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1028) & 0x3f, ==, 0x10);
    qtest_writel(q, WKUP + 0x1030, 1);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1024), ==, 0);
    /* a reset unlocks them again */
    qtest_writel(q, KICK0(MAIN, 1), 0);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)) & 1, ==, 0);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)) & 1, ==, 1);
    qtest_quit(q);

    /* ctrlmmr-lock=on: all locked at reset */
    q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=on");
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 1)) & 1, ==, 0);
    qtest_quit(q);

    /* the plain machine (no stand-in for TI's SPL): the same */
    q = qtest_init("-machine j784s4-evm");
    for (int i = 0; i < 3; i++) {
        for (int p = 0; p < 8; p++) {
            if ((i == 0 && (p == 4 || p == 6)) || (i == 1 && p > 3)) {
                continue;   /* no kick registers */
            }
            g_assert_cmphex(qtest_readl(q, KICK0(base[i], p)) & 1, ==, 0);
        }
    }
    qtest_writel(q, PCIE0_CTRL, 0x80);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x2);    /* its reset */
    /*
     * Partition 0's lock covers its interrupt and fault registers (TRM
     * 5.1.2.3 read literally): the locked write above left KICK_ERR, a
     * locked INTR_ENABLE or FAULT_CLEAR write changes nothing.
     */
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1010), ==, 0x4);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1024), ==, 0x00104070);
    /* FAULT_ATTR: no CPU behind a qtest access, ROUTEID and PRIVID 0 */
    g_assert_cmphex(qtest_readl(q, MAIN + 0x102c), ==, 0);
    qtest_writel(q, MAIN + 0x1018, 0xf);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1018), ==, 0);
    qtest_writel(q, MAIN + 0x1030, 1);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1024), ==, 0x00104070);
    qtest_writel(q, KICK0(MAIN, 0), KEY0);
    qtest_writel(q, KICK1(MAIN, 0), KEY1);
    qtest_writel(q, MAIN + 0x1030, 1);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1024), ==, 0);
    qtest_writel(q, MAIN + 0x1014, 0xf);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1010), ==, 0);
    qtest_quit(q);
}

/*
 * Every sheet-76 register of the generated tables answers its reset at
 * its Proxy0 address and, in a proxied partition, at + 0x2000 (unless a
 * register of its own is there): the stored table and the stubs
 * (hw/arm/ti-j784s4-ctrlmmr-{regs,stubs}.c.inc).
 * The exceptions are registers the model serves with a value
 * of its own, each named with why.
 */
enum { J784S4_CMMR_MAIN, J784S4_CMMR_MCU, J784S4_CMMR_WKUP };
typedef struct {
    uint8_t inst;
    uint32_t offset, reset, mask, w1c, w1s, share, andwith;
    const char *name;
} J784S4CtrlMmrStub;
#include "../../hw/arm/ti-j784s4-ctrlmmr-stubs.c.inc"
static const struct {
    uint8_t inst;
    uint32_t offset, reset, mask;
} j784s4_ctrlmmr_regs[] = {
#include "../../hw/arm/ti-j784s4-ctrlmmr-regs.c.inc"
};
/* the eFuse-loaded registers: their fuse bits read the fuses */
typedef struct {
    uint8_t inst;
    uint32_t offset, fuse, reset, rw;
    uint8_t value;
    const char *name;
} J784S4Efuse;
#include "../../hw/arm/ti-j784s4-efuse.c.inc"
static const uint64_t cmmr_base[] = { MAIN, MCU, WKUP };
static const uint32_t cmmr_proxy[] = {
    J784S4_MAIN_PROXY_PARTS, J784S4_MCU_PROXY_PARTS, J784S4_WKUP_PROXY_PARTS
};

/* Served by the model with another value than the sheet's Reset */
static const struct {
    uint8_t inst;
    uint32_t offset, value;
    const char *why;
} cmmr_own[] = {
    { J784S4_CMMR_MAIN, 0x30, 0x01, "MAIN_DEVSTAT: boot pins (emmc)" },
    { J784S4_CMMR_MAIN, 0x34, 0x01, "MAIN_BOOTCFG: boot pins (emmc)" },
    { J784S4_CMMR_WKUP, 0x14, 0x0bb8002f, "JTAGID: SR1.0" },
    { J784S4_CMMR_WKUP, 0x18, 0x2bc00005, "JTAG_USER_ID: TDA4VH88, PKG 5" },
    { J784S4_CMMR_WKUP, 0x30, 0x10008, "WKUP_DEVSTAT: boot pins (emmc)" },
    { J784S4_CMMR_WKUP, 0x34, 0x10008, "WKUP_BOOTCFG: boot pins (emmc)" },
    { J784S4_CMMR_WKUP, 0xc2c0, 0x103, "POST_STAT: POST pins 00" },
    { J784S4_CMMR_WKUP, 0x14084, 0x20, "PMCTRL_IO_0: IO_ON_STATUS" },
    { J784S4_CMMR_WKUP, 0x14088, 0x20, "PMCTRL_IO_1: IO_ON_STATUS" },
    /* HW-VERIFY(efuse): POST_OPT reads 0x00020F0E: option 1 runs SMS LBIST, MCU LBIST and MCU PBIST in series (bits 3:1), option 2 the same in parallel (bits 11:8), option 3 SMS LBIST only (bit 17); POST_SEL_STAT reads 0 (the MCU_BOOTMODE POST pins choose); TI: workbook sheet 76 l.51834-51854 gives both registers reset X (efuse); TRM SPRUJ52E Table 4-5 lists the option sequences and says production devices do not support eFuse override; the fused value itself is not given; check: U-Boot: md.l 0x43000038 2 (POST_SEL_STAT, POST_OPT): the model is right at 0x00000000 0x00020f0e */
    { J784S4_CMMR_WKUP, 0x3c, 0x20f0e, "POST_OPT: inferred" },
    { J784S4_CMMR_WKUP, 0x18178, 0x10001, "RST_STAT: both domains done" },
    { J784S4_CMMR_WKUP, 0x18004, 0x100, "POR_STAT: a healthy chip" },
    { J784S4_CMMR_MCU, 0x200, 0x00123456, "MAC_ID0: default NIC MAC" },
    { J784S4_CMMR_MCU, 0x204, 0x5254, "MAC_ID1: default NIC MAC" },
    { J784S4_CMMR_MAIN, 0x210, 0xb012104c, "PCI_DEVICE_ID: B012h default" },
    { J784S4_CMMR_MAIN, 0x220, 0x61670451, "USB_DEVICE_ID: 6167h default" },
    { J784S4_CMMR_MAIN, 0x18090, 0x01000003, "ACSPCIE0_CTRL: BANDGAP_OK" },
    { J784S4_CMMR_MAIN, 0x18094, 0x01000003, "ACSPCIE1_CTRL: BANDGAP_OK" },
    { J784S4_CMMR_WKUP, 0x14400, 0x1, "SMS_WFI_STATUS: TIFS M4 in WFI" },
    { J784S4_CMMR_WKUP, 0x180b0, 0x206, "IO_VOLTAGE_STAT: the EVM's" },
    { J784S4_CMMR_MCU, 0x208, 0x1, "MAC_ID_COUNT: one MAC fused" },
    { J784S4_CMMR_WKUP, 0x20, 0x554d4551, "DIE_ID0: the stand-in \"QEMU\"" },
    { J784S4_CMMR_WKUP, 0x24, 0x38374a2d, "DIE_ID1: \"-J78\"" },
    { J784S4_CMMR_WKUP, 0x28, 0x2d345334, "DIE_ID2: \"4S4-\"" },
    { J784S4_CMMR_WKUP, 0x2c, 0x304d5645, "DIE_ID3: \"EVM0\"" },
    { J784S4_CMMR_MAIN, 0xc280, 0x71d66f87, "MCU0_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc284, 0x71d66f87, "MCU1_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc288, 0x53e1ef7b, "DMPAC_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc28c, 0x5c43b468, "VPAC0_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc290, 0x57b0478f, "DSP0_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc294, 0x57b0478f, "DSP1_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc298, 0x57b0478f, "DSP2_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc29c, 0x57b0478f, "DSP3_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc2a0, 0x14df0200, "MPU0_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc2a4, 0x14df0200, "MPU1_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc2b0, 0xec6abe22, "VPAC1_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc2c0, 0x71d66f87, "MCU2_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc600, 0x87da5a92, "MPU0_CORE0_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc620, 0x87da5a92, "MPU0_CORE1_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc640, 0x87da5a92, "MPU0_CORE2_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc660, 0x87da5a92, "MPU0_CORE3_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc680, 0x87da5a92, "MPU1_CORE0_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc6a0, 0x87da5a92, "MPU1_CORE1_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc6c0, 0x87da5a92, "MPU1_CORE2_LBIST_SIG: expected MISR" },
    { J784S4_CMMR_MAIN, 0xc6e0, 0x87da5a92, "MPU1_CORE3_LBIST_SIG: expected MISR" },
};

static bool cmmr_expect(int inst, uint32_t off, uint32_t *v)
{
    for (size_t i = 0; i < ARRAY_SIZE(cmmr_own); i++) {
        if (cmmr_own[i].inst == inst && cmmr_own[i].offset == off) {
            *v = cmmr_own[i].value;
            return true;
        }
    }
    return false;
}

static bool cmmr_listed(int inst, uint32_t off)
{
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_stubs); i++) {
        if (j784s4_ctrlmmr_stubs[i].inst == inst &&
            j784s4_ctrlmmr_stubs[i].offset == off) {
            return true;
        }
    }
    return false;
}

static unsigned cmmr_bad;

static void check_reset(QTestState *q, int inst, uint32_t off, uint32_t rst,
                        const char *name, unsigned *n)
{
    uint64_t a = cmmr_base[inst] + off;
    uint32_t want = rst;

    /* served by other models' regions over the CTRL_MMR window */
    if (g_str_has_suffix(name, "_LBIST_MISR")) {
        return;
    }

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_efuses); i++) {
        if (j784s4_efuses[i].inst == inst &&
            j784s4_efuses[i].offset == off) {
            want = (rst & ~j784s4_efuses[i].fuse) |
                   (j784s4_efuses[i].reset & j784s4_efuses[i].fuse);
        }
    }
    cmmr_expect(inst, off, &want);
    if (strstr(name, "_MTOG")) {
        want |= MTOG_IDLE_STAT;     /* reset X: idle (test_mtog()) */
    }
    if (qtest_readl(q, a) != want) {
        g_test_message("%s 0x%x %s reads 0x%x, sheet 0x%x", inst == 0 ?
                       "MAIN" : inst == 1 ? "MCU" : "WKUP", off, name,
                       qtest_readl(q, a), want);
        cmmr_bad++;
    }
    if ((cmmr_proxy[inst] >> (off / 0x4000)) & 1 && !(off & 0x2000) &&
        !cmmr_listed(inst, off + 0x2000)) {
        if (qtest_readl(q, a + 0x2000) != want) {
            g_test_message("0x%" PRIx64 " Proxy1 reads 0x%x", a + 0x2000,
                           qtest_readl(q, a + 0x2000));
            cmmr_bad++;
        }
    }
    (*n)++;
}

static void test_all_resets(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,bootmode=emmc");
    unsigned n = 0;

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_stubs); i++) {
        check_reset(q, j784s4_ctrlmmr_stubs[i].inst,
                    j784s4_ctrlmmr_stubs[i].offset,
                    j784s4_ctrlmmr_stubs[i].reset,
                    j784s4_ctrlmmr_stubs[i].name, &n);
    }
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_regs); i++) {
        check_reset(q, j784s4_ctrlmmr_regs[i].inst,
                    j784s4_ctrlmmr_regs[i].offset,
                    j784s4_ctrlmmr_regs[i].reset, "table", &n);
    }
    g_test_message("%u registers checked, %u not at their reset", n,
                   cmmr_bad);
    g_assert_cmpuint(cmmr_bad, ==, 0);
    qtest_quit(q);
}

/*
 * One register per stub group (sheet 76 l.41-239, 496, 242): R/W, read-
 * only, reserved bits, W1S/W1C SET/CLR pairs (IPC_SET0/IPC_CLR0), the
 * error interrupt's raw/enabled/enable registers, the write-only
 * FAULT_CLR, CLAIMREG and its READONLY copy, the Proxy1 copy; and the
 * -d unimp line once per stub register (MMR_CFG1), none for the IPC and
 * claim registers, whose function the CTRL_MMR model performs.
 */
static void test_stub_groups(void)
{
    g_autofree char *log = NULL;
    g_autofree char *txt = NULL;
    int fd = g_file_open_tmp("ctrlmmr-unimp-XXXXXX.log", &log, NULL);
    QTestState *q;
    const char *p;
    int lines = 0;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    q = open_initf("-machine j784s4-evm -d unimp -D %s", log);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x0), ==, 0x61800214);  /* PID */
    qtest_writel(q, MAIN + 0x8, 0);                       /* MMR_CFG1, R */
    g_assert_cmphex(qtest_readl(q, MAIN + 0x8), ==, 0x800000bf);
    qtest_writel(q, MAIN + 0x1020, 0xffffffff);       /* eoi 7:0 R/W */
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1020), ==, 0xff);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x3020), ==, 0xff);  /* Proxy1 */
    qtest_writel(q, MAIN + 0x3020, 0x12);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1020), ==, 0x12);
    /* IPC_SET0 31:4, 0 R/W1TS; IPC_CLR0 the same bits R/W1TC; 3:1 rsvd */
    /* (IPC_SET0[0] reads 0, "Read returns 0"; IPC_CLR0[0] the state) */
    qtest_writel(q, MAIN + 0x100, 0x1f);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x100), ==, 0x10);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x180), ==, 0x11);
    qtest_writel(q, MAIN + 0x100, 0x20);                  /* 0s keep */
    g_assert_cmphex(qtest_readl(q, MAIN + 0x180), ==, 0x31);
    qtest_writel(q, MAIN + 0x180, 0x10);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x180), ==, 0x21);
    /* intr_raw_status W1S, enabled = raw & enable, its W1C clears raw */
    qtest_writel(q, MCU + 0x1010, 0x4);
    g_assert_cmphex(qtest_readl(q, MCU + 0x1014), ==, 0);
    qtest_writel(q, MCU + 0x1018, 0x6);
    g_assert_cmphex(qtest_readl(q, MCU + 0x1014), ==, 0x4);
    qtest_writel(q, MCU + 0x101c, 0x2);              /* enable_clear */
    g_assert_cmphex(qtest_readl(q, MCU + 0x1018), ==, 0x4);
    qtest_writel(q, MCU + 0x1014, 0x4);
    g_assert_cmphex(qtest_readl(q, MCU + 0x1010), ==, 0);
    qtest_writel(q, WKUP + 0x1030, 1);              /* FAULT_CLR, W */
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1030), ==, 0);
    /* CLAIMREG_P0_R0 R/W at 0x3100, its READONLY copy at 0x1100 */
    qtest_writel(q, WKUP + 0x3100, 0xa5a5a5a5);
    qtest_writel(q, WKUP + 0x1100, 0);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1100), ==, 0xa5a5a5a5);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x3100), ==, 0);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x100), ==, 0);
    qtest_quit(q);

    g_assert_true(g_file_get_contents(log, &txt, NULL, NULL));
    for (p = txt; (p = strstr(p, "(MMR_CFG1): register stored")); p++) {
        lines++;
    }
    g_assert_cmpint(lines, ==, 1);
    g_assert_null(strstr(txt, "(IPC_SET0)"));
    g_assert_null(strstr(txt, "(IPC_CLR0)"));
    g_assert_null(strstr(txt, "(CLAIMREG_P0_R0"));
    unlink(log);
}

/*
 * Proxy claims (TRM SPRUJ52E 5.1.2.4). Every CLAIMREG_Pp_Ry of the three
 * instances (sheet 76; the stub table's rows, 156 of them) resets to 0,
 * takes a write at its Proxy1 address (p * 0x4000 + 0x3100 + 4y) only and
 * reads the same value at its Proxy0 address (CLAIMREG_Pp_Ry_READONLY,
 * - 0x2000), where a write changes nothing. With bit (o mod 128) / 4 of
 * CLAIMREG_Pp_Ry (y = (o mod 16384) / 128) set, the register at offset o
 * is read-only at its Proxy0 address (the write refused, PROXY_ERR raised
 * and the fault latched) and written through its Proxy1 address; its
 * neighbours stay writable; clearing the bit releases it. The claim
 * registers obey their partition's kick lock (KICK_ERR) and reset to 0.
 */
static void test_claims(void)
{
    QTestState *q = open_init("-machine j784s4-evm");
    unsigned n = 0;

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_stubs); i++) {
        const J784S4CtrlMmrStub *t = &j784s4_ctrlmmr_stubs[i];
        uint64_t a = cmmr_base[t->inst] + t->offset;

        if (!g_str_has_prefix(t->name, "CLAIMREG_P") ||
            g_str_has_suffix(t->name, "_READONLY")) {
            continue;
        }
        g_assert_cmphex(t->offset & 0x3fff, >=, 0x3100);
        g_assert_cmphex(t->offset & 0x3fff, <, 0x3180);
        g_assert_cmphex(qtest_readl(q, a), ==, 0);
        g_assert_cmphex(qtest_readl(q, a - 0x2000), ==, 0);
        qtest_writel(q, a - 0x2000, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, a), ==, 0);
        qtest_writel(q, a, 0x80000001);
        g_assert_cmphex(qtest_readl(q, a), ==, 0x80000001);
        g_assert_cmphex(qtest_readl(q, a - 0x2000), ==, 0x80000001);
        qtest_writel(q, a, 0);
        g_assert_cmphex(qtest_readl(q, a - 0x2000), ==, 0);
        n++;
    }
    g_assert_cmpuint(n, ==, 156);
    /* none of that was an error: READONLY writes are silently dropped */
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(qtest_readl(q, cmmr_base[i] + 0x1010) & 0xc, ==, 0);
    }

    /* MAIN partition 1: PCIE0_CTRL (0x4070) is bit 28 of CLAIMREG_P1_R0 */
    qtest_writel(q, MAIN + 0x1030, 1);                  /* FAULT_CLEAR */
    qtest_writel(q, MAIN + 0x1014, 0xf);                /* raw W1C */
    qtest_writel(q, MAIN + 0x7100, BIT(28));
    g_assert_cmphex(qtest_readl(q, MAIN + 0x5100), ==, BIT(28));
    qtest_writel(q, PCIE0_CTRL, 0x81);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x2);  /* refused */
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1010), ==, 0x8);  /* PROXY_ERR */
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1024), ==, 0x00104070);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1028) & 0x3f, ==, 0x10);
    qtest_writel(q, PCIE0_CTRL + 4, 0x81);              /* PCIE1_CTRL: free */
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL + 4), ==, 0x81);
    qtest_writel(q, PCIE0_CTRL + 0x2000, 0x81);         /* Proxy1 writes */
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x81);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL + 0x2000), ==, 0x81);
    /* the next 128-byte block is CLAIMREG_P1_R1: SERDES0_LN0_CTRL bit 0 */
    qtest_writel(q, MAIN + 0x7104, BIT(0));
    qtest_writel(q, MAIN + 0x4080, 0x3);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x4080), ==, 0);
    qtest_writel(q, MAIN + 0x6080, 0x3);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x4080), ==, 0x3);
    /* released: Proxy0 writes again */
    qtest_writel(q, MAIN + 0x7100, 0);
    qtest_writel(q, MAIN + 0x7104, 0);
    qtest_writel(q, PCIE0_CTRL, 0x2);
    g_assert_cmphex(qtest_readl(q, PCIE0_CTRL), ==, 0x2);
    qtest_writel(q, MAIN + 0x4080, 0);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x4080), ==, 0);

    /* WKUP partition 0: WKUP_DEVSTAT (0x30) is bit 12 of CLAIMREG_P0_R0 */
    {
        uint32_t d = qtest_readl(q, WKUP_DEVSTAT);

        qtest_writel(q, WKUP + 0x1030, 1);
        qtest_writel(q, WKUP + 0x1014, 0xf);
        qtest_writel(q, WKUP + 0x3100, BIT(12));
        qtest_writel(q, WKUP_DEVSTAT, d ^ 1);
        g_assert_cmphex(qtest_readl(q, WKUP_DEVSTAT), ==, d);
        g_assert_cmphex(qtest_readl(q, WKUP + 0x1010), ==, 0x8);
        g_assert_cmphex(qtest_readl(q, WKUP + 0x1024), ==, 0x43000030);
        qtest_writel(q, WKUP_DEVSTAT + 0x2000, d ^ 1);
        g_assert_cmphex(qtest_readl(q, WKUP_DEVSTAT), ==, d ^ 1);
        qtest_writel(q, WKUP_DEVSTAT + 0x2000, d);
    }

    /* the kick lock: a locked partition's claim registers take nothing */
    qtest_writel(q, KICK0(MCU, 1), 0);
    qtest_writel(q, MCU + 0x1014, 0xf);
    qtest_writel(q, MCU + 0x7100, BIT(16));             /* CLAIMREG_P1_R0 */
    g_assert_cmphex(qtest_readl(q, MCU + 0x5100), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU + 0x1010) & 0x4, ==, 0x4);

    /* reset releases every claim */
    qtest_writel(q, WKUP + 0x3100, BIT(12));
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1100), ==, 0);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x3100), ==, 0);
    qtest_quit(q);
}

/*
 * The power glitch detectors (TRM SPRUJ52E 5.2.3.2.3, Figure 5-6, Table
 * 5-21; sheet 76 *_GLDTC_CTRL/STAT, WKUP partition 6): a comparator's
 * output (the SoC's "gldtc-glitch" gpio-in, line 2i the low and 2i + 1
 * the high comparator of detector i) sets its STAT flag (THRESH_LOW_FLAG
 * bit 0, THRESH_HI_FLAG bit 8) only while CTRL PWDB (31) and RSTB (30)
 * are both 1, at once when it is already high as they become 1; the flag
 * stays when the comparator falls, STAT is read-only, clearing RSTB or
 * PWDB clears the flags. A flag is a WKUP_ESM0 level event (appendix:
 * events 20-31; VDD_CPU1 none). A power-on reset clears the flags.
 */
#define WKUP_ESM_RAW0       0x42080400ULL
#define WKUP_ESM_STS0       0x42080404ULL
/*
 * The trims (LP_FILTER_SEL 18:16, THRESH_HI_SEL 13:8, THRESH_LO_SEL 5:0)
 * set to a window, 60 kHz, high 110 % (21h), low 90 % (21h): by sheet 76's
 * tables the fuse-default 0 is high 93.5 % and low 106.5 % of the
 * monitored voltage, inside the band, where the comparators on the
 * steady supplies (pok-<supply>-mv) would trip at once.
 */
#define GLDTC_TRIMS         0x00073f3fu
#define GLDTC_WINDOW        0x00042121u

static void glitch(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, "/machine/soc", "gldtc-glitch", n, level);
}

static void test_gldtc(void)
{
    static const struct {
        uint32_t ctrl, stat;
        int esm;
    } d[7] = {
        { 0x18180, 0x181a0, 28 }, { 0x18184, 0x181a4, -1 },     /* VDD_CPU, 1 */
        { 0x18190, 0x181b0, 24 }, { 0x18194, 0x181b4, 30 },     /* VDD_CORE */
        { 0x18198, 0x181b8, 26 }, { 0x181c0, 0x181d0, 20 },     /* VDD_MCU */
        { 0x181c4, 0x181d4, 22 },
    };
    QTestState *q = open_init("-machine j784s4-evm");
    uint32_t c0;

    for (int i = 0; i < 7; i++) {
        uint64_t ctrl = WKUP + d[i].ctrl, stat = WKUP + d[i].stat;
        uint32_t lo = d[i].esm >= 0 ? BIT(d[i].esm) : 0;
        uint32_t hi = d[i].esm >= 0 ? BIT(d[i].esm + 1) : 0;

        c0 = qtest_readl(q, ctrl);
        g_assert_cmphex(c0 & 0xc0000000, ==, 0);        /* off at reset */
        c0 = (c0 & ~GLDTC_TRIMS) | GLDTC_WINDOW;
        g_assert_cmphex(qtest_readl(q, stat), ==, 0);
        /* off, or PWDB alone: nothing is latched */
        glitch(q, 2 * i, 1);
        glitch(q, 2 * i + 1, 1);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0);
        glitch(q, 2 * i, 0);
        glitch(q, 2 * i + 1, 0);
        qtest_writel(q, ctrl, c0 | 0x80000000);
        glitch(q, 2 * i + 1, 1);
        glitch(q, 2 * i + 1, 0);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0);
        g_assert_cmphex(qtest_readl(q, WKUP_ESM_RAW0) & (lo | hi), ==, 0);
        /* PWDB and RSTB: a glitch on the high comparator stays latched */
        qtest_writel(q, ctrl, c0 | 0xc0000000);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0);
        glitch(q, 2 * i + 1, 1);
        glitch(q, 2 * i + 1, 0);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0x100);
        g_assert_cmphex(qtest_readl(q, WKUP_ESM_RAW0) & (lo | hi), ==, hi);
        qtest_writel(q, stat, 0);                       /* R */
        g_assert_cmphex(qtest_readl(q, stat), ==, 0x100);
        glitch(q, 2 * i, 1);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0x101);
        g_assert_cmphex(qtest_readl(q, WKUP_ESM_RAW0) & (lo | hi), ==,
                        lo | hi);
        glitch(q, 2 * i, 0);
        /* RSTB low clears both flags, the ESM events fall */
        qtest_writel(q, ctrl, c0 | 0x80000000);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0);
        qtest_writel(q, WKUP_ESM_STS0, lo | hi);
        g_assert_cmphex(qtest_readl(q, WKUP_ESM_RAW0) & (lo | hi), ==, 0);
        /* a comparator already high when the detector is enabled */
        glitch(q, 2 * i, 1);
        qtest_writel(q, ctrl, c0 | 0xc0000000);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0x1);
        glitch(q, 2 * i, 0);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0x1);
        /* PWDB low ("Disable all functions") clears it as well */
        qtest_writel(q, ctrl, c0 | 0x40000000);
        g_assert_cmphex(qtest_readl(q, stat), ==, 0);
        qtest_writel(q, WKUP_ESM_STS0, lo | hi);
        g_assert_cmphex(qtest_readl(q, WKUP_ESM_RAW0) & (lo | hi), ==, 0);
        qtest_writel(q, ctrl, c0);
    }
    /* a power-on reset clears a latched flag (VDD_CORE high: event 25) */
    c0 = (qtest_readl(q, WKUP + 0x18190) & ~GLDTC_TRIMS) | GLDTC_WINDOW;
    qtest_writel(q, WKUP + 0x18190, c0 | 0xc0000000);
    glitch(q, 5, 1);
    glitch(q, 5, 0);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x181b0), ==, 0x100);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18190) & 0xc0000000, ==, 0);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x181b0), ==, 0);
    g_assert_cmphex(qtest_readl(q, WKUP_ESM_RAW0) & BIT(25), ==, 0);
    qtest_quit(q);
}

/*
 * Every IPC_SETx/IPC_CLRx pair of CTRL_MMR0 (x = 0-3, 8-19, 28, 29) and
 * MCU_CTRL_MMR0 (0, 1, 8), the stub table's rows (TRM SPRUJ52E 5.1.2.6,
 * sheet 76): reset 0; a 1 written to an IPC_SET bit (R/W1TS) sets it in
 * both registers, a 1 to an IPC_CLR bit (R/W1TC) clears both, 0s keep;
 * IPC_SETx[0] reads 0 ("Read returns 0"), IPC_CLRx[0] the interrupt;
 * bits 3:1 reserved; the Proxy1 copy (+0x2000) is the same pair; no kick
 * needed (5.1.2.6 Note): the partitions stay locked and no KICK_ERR is
 * raised. The interrupts at their cores: /j784s4-ctrlmmr/ipc-targets.
 */
static void test_ipc_pairs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    unsigned n = 0;

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_stubs); i++) {
        const J784S4CtrlMmrStub *t = &j784s4_ctrlmmr_stubs[i];
        uint64_t set = cmmr_base[t->inst] + t->offset, clr = set + 0x80;

        if (!g_str_has_prefix(t->name, "IPC_SET")) {
            continue;
        }
        g_assert_cmphex(qtest_readl(q, set), ==, 0);
        g_assert_cmphex(qtest_readl(q, clr), ==, 0);
        qtest_writel(q, set, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, set), ==, 0xfffffff0);
        g_assert_cmphex(qtest_readl(q, clr), ==, 0xfffffff1);
        qtest_writel(q, set, 0);                        /* 0s keep */
        g_assert_cmphex(qtest_readl(q, clr), ==, 0xfffffff1);
        qtest_writel(q, clr + 0x2000, 0x0000fff1);      /* Proxy1, W1C */
        g_assert_cmphex(qtest_readl(q, set), ==, 0xffff0000);
        g_assert_cmphex(qtest_readl(q, clr), ==, 0xffff0000);
        g_assert_cmphex(qtest_readl(q, clr + 0x2000), ==, 0xffff0000);
        qtest_writel(q, set + 0x2000, 0x1);             /* Proxy1, W1S */
        g_assert_cmphex(qtest_readl(q, clr), ==, 0xffff0001);
        qtest_writel(q, clr, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, clr), ==, 0);
        g_assert_cmphex(qtest_readl(q, set), ==, 0);
        n++;
    }
    g_assert_cmpuint(n, ==, 21);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 0)) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(q, KICK0(MCU, 0)) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1010) & 0x4, ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU + 0x1010) & 0x4, ==, 0);
    qtest_quit(q);
}

/*
 * MULTI_DDR_CFG0/1 and DDR_CFG_LOAD (sheet 76 l.26512, 26663, 26966):
 * the CTRL_MMR0 stubs above the DDRSS model's ctrl_mmr_lp4 window, with
 * the sheet's resets and R/W fields; the window and both registers also
 * at their Proxy1 copies (+0x2000), the same storage.
 */
/*
 * The initiator timeout gaskets' controls (TRM SPRUJ52E 3.2.7.2, Table
 * 5-196; sheet 76): the 27 MAIN_MTOGn_CTRL of CTRL_MMR0 (4600h-46ACh,
 * partition 1) and MCU_MTOG0_CTRL of MCU_CTRL_MMR0 (4300h, partition 1).
 * IDLE_STAT (bit 31, R) reads 1 out of reset, after every write and over a
 * forced timeout (FORCE_TIMEOUT 95h with TIMEOUT_EN: no transaction is
 * held in QEMU); FORCE_TIMEOUT 23:16, TIMEOUT_EN 15 and TIMEOUT_VAL 2:0
 * are R/W, the reserved bits read 0; the Proxy1 copy (+2000h) is the same
 * register. The registers log no "register stored" -d unimp line (their
 * idle status is modelled; the forced timeout's ESM event: j784s4-stog).
 */
static void test_mtog(void)
{
    g_autofree char *log = NULL;
    g_autofree char *txt = NULL;
    int fd = g_file_open_tmp("ctrlmmr-mtog-XXXXXX.log", &log, NULL);
    QTestState *q;
    unsigned n = 0;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    q = open_initf("-machine j784s4-evm -d unimp -D %s", log);
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_stubs); i++) {
        const J784S4CtrlMmrStub *t = &j784s4_ctrlmmr_stubs[i];
        uint64_t a = cmmr_base[t->inst] + t->offset;

        if (!strstr(t->name, "_MTOG")) {
            continue;
        }
        g_assert_true(t->inst == J784S4_CMMR_MAIN ?
                      t->offset >= 0x4600 && t->offset <= 0x46ac :
                      t->inst == J784S4_CMMR_MCU && t->offset == 0x4300);
        g_assert_cmphex(qtest_readl(q, a), ==, MTOG_IDLE_STAT);
        qtest_writel(q, a, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, a), ==, 0x80ff8007);
        g_assert_cmphex(qtest_readl(q, a + 0x2000), ==, 0x80ff8007);
        qtest_writel(q, a + 0x2000, 0x00000003);              /* Proxy1 */
        g_assert_cmphex(qtest_readl(q, a), ==, 0x80000003);
        /* the self-test: enable, force, clear */
        qtest_writel(q, a, 0x00008003);
        qtest_writel(q, a, 0x00958003);
        g_assert_cmphex(qtest_readl(q, a), ==, 0x80958003);
        qtest_writel(q, a, 0);
        g_assert_cmphex(qtest_readl(q, a), ==, MTOG_IDLE_STAT);
        /* another FORCE_TIMEOUT value, or 95h without TIMEOUT_EN: normal */
        qtest_writel(q, a, 0x00940000 | 0x8000);
        qtest_writel(q, a, 0x00950000);
        g_assert_cmphex(qtest_readl(q, a), ==, 0x80950000);
        n++;
    }
    g_assert_cmpuint(n, ==, 28);
    /* a reset: the controls back to 0, still idle */
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x4600), ==, MTOG_IDLE_STAT);
    g_assert_cmphex(qtest_readl(q, MCU + 0x4300), ==, MTOG_IDLE_STAT);
    qtest_quit(q);

    g_assert_true(g_file_get_contents(log, &txt, NULL, NULL));
    g_assert_null(strstr(txt, "_MTOG0_CTRL): register stored"));
    g_assert_null(strstr(txt, "(MAIN_MTOG43_CTRL)"));
    unlink(log);
}

static void test_ddr_cfg(void)
{
    QTestState *q = open_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(q, 0x00114100), ==, 0x4);
    g_assert_cmphex(qtest_readl(q, 0x00114104), ==, 0x1);
    g_assert_cmphex(qtest_readl(q, 0x00114110), ==, 0x0);
    qtest_writel(q, 0x00114100, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, 0x00114100), ==, 0x3f3f001f);
    g_assert_cmphex(qtest_readl(q, 0x00116100), ==, 0x3f3f001f);
    qtest_writel(q, 0x00116104, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, 0x00114104), ==, 0x000f1f0f);
    qtest_writel(q, 0x00114110, 0x60000000);
    g_assert_cmphex(qtest_readl(q, 0x00114110), ==, 0x60000001);
    qtest_writel(q, 0x00114110, 0);
    g_assert_cmphex(qtest_readl(q, 0x00114110), ==, 0x00000001);
    /* the DDRSS FSP_CLKCHNG_ACK0 at Proxy0 and Proxy1 */
    qtest_writel(q, 0x001140c0, 1);
    g_assert_cmphex(qtest_readl(q, 0x001160c0), ==, 1);
    qtest_quit(q);
}

/*
 * The sleep area's WKUP_CTRL_MMR0 registers (sheet 76 l.53276-53328,
 * l.58786-58795): PMCTRL_IO_0/1 status bits follow their controls,
 * IO_ON_STATUS 1 out of reset; FW_CTRL_OUT0 reads its SET/CLR pair;
 * MCU_GEN_WAKE_CTRL latches the magic word on a MW_LOAD_EN 0 to 1 write
 * and TI U-Boot's clear_isolation() sequence ends with STAT1 clear.
 */
/* HW-VERIFY(sleep): the PMCTRL_IO_0/1 status bits follow their controls within the same write: IO_ISO_STATUS (bit 25) = IO_ISO_CTRL (24), WUCLK_STATUS (9) = WUCLK_CTRL (8), ISOCLK_STATUS (1) = ISOCLK_OVRD (0), and IO_ON_STATUS (5) is 1 while neither IO_ISO_CTRL nor ISOCLK_OVRD is set; TI: workbook sheet 76 l.53276-53328 describes the status bits as the pad ring's acknowledges (io_isoack, io_wuclkack, io_isoclkack) and gives an io_on_status equation; no delay is given; check: U-Boot with WKUP partition 5 unlocked (mw.l 0x43015008 0x68ef3490; mw.l 0x4301500c 0xd172bc5a): md.l 0x43014084 1 (bit 5 set at rest); write the value back with bit 8 (WUCLK_CTRL) set; md.l 0x43014084 1: the model is right if bit 9 already reads 1 on this first read; clear bit 8 again; do not set bit 24 here (it freezes the MCU/WKUP pads) */
/* HW-VERIFY(sleep): MCU_GEN_WAKE_CTRL: a 0 to 1 write of MW_LOAD_EN (bit 0) latches MW (bits 31:1) into MCU_GEN_WAKE_STAT0 and sets MCU_GEN_WAKE_STAT1 bit 0 (IO mode) if MW is 2AAAAAAAh; writes with MW_LOAD_EN still 1 change nothing; writing MW_LOAD_EN = 0 clears STAT0 bit 0 and STAT1 bit 0 at once; TI: workbook sheet 76 l.58786-58795 gives the magic word and the load enable; the release by MW_LOAD_EN = 0 and its timing are TI U-Boot 11.02.18's expectation (board/ti/j784s4/evm.c clear_isolation() writes 0x55555554, 0x55555555, 0x55555554 and waits for STAT1 to clear); check: U-Boot with WKUP partition 6 unlocked (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a): mw.l 0x43018310 0x55555554; mw.l 0x43018310 0x55555555; md.l 0x43018318 2: the model is right at 0x55555555 0x00000001; mw.l 0x43018310 0x55555554; md.l 0x43018318 2: 0x55555554 0x00000000; side effect: the MCU_GENERAL pads are latched in between */
static void test_sleep_regs(void)
{
    QTestState *q = open_init("-machine j784s4-evm");

    for (int p = 5; p <= 6; p++) {
        qtest_writel(q, KICK0(WKUP, p), KEY0);
        qtest_writel(q, KICK1(WKUP, p), KEY1);
    }
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14084), ==, 0x20);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14088), ==, 0x20);
    qtest_writel(q, WKUP + 0x14084, 0x01010100);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14084), ==, 0x03010300);
    qtest_writel(q, WKUP + 0x14088, 0x00000001);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14088), ==, 0x00000003);
    qtest_writel(q, WKUP + 0x14084, 0x00010000);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14084), ==, 0x00010020);
    qtest_writel(q, WKUP + 0x14044, 0x3);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14040), ==, 0x3);
    qtest_writel(q, WKUP + 0x14048, 0x1);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14040), ==, 0x2);
    qtest_writel(q, WKUP + 0x18310, 0x55555554);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1831c), ==, 0);
    qtest_writel(q, WKUP + 0x18310, 0x55555555);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18318), ==, 0x55555555);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1831c), ==, 1);
    qtest_writel(q, WKUP + 0x18310, 0x12345679);   /* locked */
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18318), ==, 0x55555555);
    qtest_writel(q, WKUP + 0x18310, 0x55555554);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18318), ==, 0x55555554);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1831c), ==, 0);
    qtest_writel(q, WKUP + 0x18310, 0x12345679);   /* not the magic */
    g_assert_cmphex(qtest_readl(q, WKUP + 0x1831c), ==, 0);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x14084), ==, 0x20);
    qtest_quit(q);
}

/*
 * CTRL_MMR0 IPC_SET8-15 raise the A72 cores' GIC PPI (TRM Table 5-5;
 * appendix sheet 1 GIC_PPI0_0..3_IN_0, PPI1_0..3_IN_0; INTID 16 is the
 * model's reading, HW-VERIFY in hw/arm/ti-j784s4.c); not kick protected.
 * An MCU_RESETz-class warm reset keeps the power monitoring registers
 * (TRM 5.3.7.3 1c) and, as before, the pads (1d).
 */
static void test_ipc_ppi_pm_keep(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    for (int c = 0; c < 8; c++) {
        int ppi = 960 + 32 * c + 16;

        g_assert_false(qtest_get_irq(q, ppi));
        qtest_writel(q, MAIN + 0x100 + 4 * (8 + c), 1);
        g_assert_true(qtest_get_irq(q, ppi));
        g_assert_false(qtest_get_irq(q, 960 + 32 * ((c + 1) % 8) + 16));
        qtest_writel(q, MAIN + 0x180 + 4 * (8 + c), 1);
        g_assert_false(qtest_get_irq(q, ppi));
    }

    kick_all(q);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18110), ==, 0x80000000);
    qtest_writel(q, WKUP + 0x18110, 0x8000005a);
    qtest_writel(q, WKUP + 0x18200, 0x00008105);    /* PRG_PP_MCU_CTRL */
    qtest_writel(q, WKUP + 0x18104, 0x3);           /* MAIN_POR_TO_CTRL */
    qtest_writel(q, WKUP + 0x1817c, 0x60000);       /* SW_MCU_WARMRST */
    g_assert_cmphex(wait_src(q, 1) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(q, KICK0(WKUP, 6)) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18110), ==, 0x8000005a);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18200) & 0x8105, ==, 0x8105);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18104), ==, 0);   /* reset */
    /* a power-on reset (QEMU's system reset) resets them */
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, WKUP + 0x18110), ==, 0x80000000);
    qtest_quit(q);
}

/*
 * The IPC registers as interrupts to their cores (TRM SPRUJ52E 5.1.2.6,
 * sheet 76 IPC_SETx/IPC_CLRx, appendix sheet 2 interrupt outputs), each
 * read at the target: an A72 core's PPI (INTID 16, the model's reading)
 * in its redistributor's GICR_ISPENDR0 (a level: pending while high;
 * no security, so the Non-secure qtest reads see Group 0), the C7x
 * cores' CLEC events 0, 2, 4, 6 in EFR_0, the MAIN R5F VIM inputs as
 * lines (the VIMs are private to the R5s; the MCU R5F's RAW is read by
 * its own program in /j784s4-r5spl/ipc-vim). Reset values 0; the
 * partitions stay locked (no kick) for the IPC part: the IPC registers
 * are not write protected (5.1.2.6 Note) while partition 0's INTR_ENABLE
 * is. Last, CTRL_MMR0's ACCESS_ERR_0 (that KICK_ERR, enabled after a
 * kick) reaches CLEC event 780.
 */
#define GICR_ISPENDR0(c)    (0x01900000ULL + 0x20000 * (c) + 0x10200)
#define CLEC                0x78000000ULL
#define CLEC_EFR0           (CLEC + 0xa000)
#define CLEC_MRR(j)         (CLEC + 0x1000 + 0x10000ULL * (j))
#define CLEC_ESR(j)         (CLEC + 0x3000 + 0x10000ULL * (j))
#define CLEC_ECR(j)         (CLEC + 0x4000 + 0x10000ULL * (j))
#define IPC_SET(b, x)       ((b) + 0x100 + 4 * (x))
#define IPC_CLR(b, x)       ((b) + 0x180 + 4 * (x))

static void test_ipc_targets(void)
{
    static const uint64_t regs[] = {
        IPC_SET(MAIN, 0), IPC_CLR(MAIN, 0), IPC_SET(MAIN, 3),
        IPC_CLR(MAIN, 3), IPC_SET(MAIN, 8), IPC_CLR(MAIN, 8),
        IPC_SET(MAIN, 15), IPC_CLR(MAIN, 15), IPC_SET(MAIN, 16),
        IPC_CLR(MAIN, 16), IPC_SET(MAIN, 29), IPC_CLR(MAIN, 29),
        IPC_SET(MCU, 0), IPC_CLR(MCU, 0), IPC_SET(MCU, 1),
        IPC_CLR(MCU, 1), IPC_SET(MCU, 8), IPC_CLR(MCU, 8),
    };
    QTestState *q = qtest_init("-machine j784s4-evm,r5f=all -global "
                               "ti-j784s4.a72-has-el3=off");

    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        g_assert_cmphex(qtest_readl(q, regs[i]), ==, 0);
    }
    /* locked: partition 0 of both refuses INTR_ENABLE, takes the IPC */
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 0)) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(q, KICK0(MCU, 0)) & 1, ==, 0);
    qtest_writel(q, MAIN + 0x1018, 0xf);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1018), ==, 0);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x1010) & 4, ==, 4); /* KICK_ERR */

    /* A72: IPC_SET8 + c to core c's PPI 16 (cores 0 and 5) */
    for (int c = 0; c < 8; c += 5) {
        int other = (c + 1) % 8;

        g_assert_cmphex(qtest_readl(q, GICR_ISPENDR0(c)) & BIT(16), ==, 0);
        qtest_writel(q, IPC_SET(MAIN, 8 + c), 1);
        g_assert_cmphex(qtest_readl(q, GICR_ISPENDR0(c)) & BIT(16), ==,
                        BIT(16));
        g_assert_cmphex(qtest_readl(q, GICR_ISPENDR0(other)) & BIT(16), ==,
                        0);
        g_assert_cmphex(qtest_readl(q, IPC_SET(MAIN, 8 + c)), ==, 0);
        g_assert_cmphex(qtest_readl(q, IPC_CLR(MAIN, 8 + c)), ==, 1);
        qtest_writel(q, IPC_CLR(MAIN, 8 + c), 1);
        g_assert_cmphex(qtest_readl(q, IPC_CLR(MAIN, 8 + c)), ==, 0);
        g_assert_cmphex(qtest_readl(q, GICR_ISPENDR0(c)) & BIT(16), ==, 0);
    }
    /* the Proxy1 copy (IPC_SET9_PROXY, IPC_CLR9_PROXY) does the same */
    qtest_writel(q, MAIN + 0x2100 + 4 * 9, 1);
    g_assert_cmphex(qtest_readl(q, GICR_ISPENDR0(1)) & BIT(16), ==, BIT(16));
    qtest_writel(q, MAIN + 0x2180 + 4 * 9, 1);
    g_assert_cmphex(qtest_readl(q, GICR_ISPENDR0(1)) & BIT(16), ==, 0);
    /* the source bits alone raise nothing; they set and clear as a pair */
    qtest_writel(q, IPC_SET(MAIN, 10), 0x50);
    g_assert_cmphex(qtest_readl(q, IPC_SET(MAIN, 10)), ==, 0x50);
    g_assert_cmphex(qtest_readl(q, IPC_CLR(MAIN, 10)), ==, 0x50);
    g_assert_cmphex(qtest_readl(q, GICR_ISPENDR0(2)) & BIT(16), ==, 0);
    qtest_writel(q, IPC_CLR(MAIN, 10), 0x10);
    g_assert_cmphex(qtest_readl(q, IPC_SET(MAIN, 10)), ==, 0x40);

    /* C7x: IPC_SET0-3 to CLEC events 0, 2, 4, 6 */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0), ==, 0);
    for (int x = 0; x < 4; x++) {
        qtest_writel(q, IPC_SET(MAIN, x), 1);
        g_assert_cmphex(qtest_readl(q, CLEC_EFR0), ==,
                        (BIT(2 * x + 2) - 1) & 0x55);
    }
    /* a level (MRR IS_LVL, reset): ECR while high flags it again */
    qtest_writel(q, CLEC_ECR(0), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & 1, ==, 1);
    qtest_writel(q, IPC_CLR(MAIN, 0), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & 1, ==, 1);  /* latched */
    qtest_writel(q, CLEC_ECR(0), 2);                        /* PFLAG only */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & 1, ==, 1);
    qtest_writel(q, CLEC_ECR(0), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & 1, ==, 0);
    /* a pulse (IS_LVL 0): the edge flags it, ECR clears it while high */
    qtest_writel(q, CLEC_MRR(2), 0x80010000);
    qtest_writel(q, CLEC_ECR(2), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & 4, ==, 0);
    qtest_writel(q, IPC_SET(MAIN, 1), 1);                   /* still high */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & 4, ==, 0);
    qtest_writel(q, IPC_CLR(MAIN, 1), 1);
    qtest_writel(q, IPC_SET(MAIN, 1), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & 4, ==, 4);
    /* ESR (ESE set: the test takes no side on ESE) sends; EDR stays 0 */
    qtest_writel(q, CLEC_MRR(9), 0xc1010000);
    qtest_writel(q, CLEC_MRR(2047), 0xc1010000);
    qtest_writel(q, CLEC_ESR(9), 0);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & BIT(9), ==, BIT(9));
    qtest_writel(q, CLEC_ESR(2047), 1);
    g_assert_cmphex(qtest_readl(q, CLEC + 0xa000 + 4 * 63), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, CLEC + 0xb000), ==, 0);
    qtest_writel(q, CLEC_ECR(9), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0) & BIT(9), ==, 0);

    /*
     * MAIN R5F: IPC_SET16/17 to VIM 0/1 of both R5FSS0 cores (core 1's
     * inputs watched: one intercept per qtest); IPC_SET28/29 go to
     * R5FSS2's 0/1, not here.
     */
    qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-1-vim");
    qtest_writel(q, IPC_SET(MAIN, 17), 1);
    g_assert_true(qtest_get_irq(q, 1));
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, IPC_SET(MAIN, 16), 1);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_writel(q, IPC_CLR(MAIN, 17), 1);
    g_assert_false(qtest_get_irq(q, 1));
    qtest_writel(q, IPC_CLR(MAIN, 16), 1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, IPC_SET(MAIN, 28), 1);
    qtest_writel(q, IPC_SET(MAIN, 29), 1);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    g_assert_cmphex(qtest_readl(q, IPC_CLR(MAIN, 28)), ==, 1);

    /*
     * CTRL_MMR0 ACCESS_ERR_0 to CLEC event 780 (appendix sheet 2): the
     * KICK_ERR raised above, enabled once partition 0 is kicked; EOI kept
     */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0 + 4 * 24) & BIT(12), ==, 0);
    qtest_writel(q, KICK0(MAIN, 0), KEY0);
    qtest_writel(q, KICK1(MAIN, 0), KEY1);
    qtest_writel(q, MAIN + 0x1018, 0x4);                    /* INTR_ENABLE */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0 + 4 * 24) & BIT(12), ==,
                    BIT(12));

    /* a reset lowers every line and clears the flags */
    qtest_writel(q, IPC_SET(MAIN, 16), 1);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_system_reset(q);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(qtest_readl(q, IPC_CLR(MAIN, 28)), ==, 0);
    g_assert_cmphex(qtest_readl(q, IPC_CLR(MAIN, 3)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0), ==, 0);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR0 + 4 * 24), ==, 0);
    qtest_quit(q);
}

/*
 * The CLEC's routing (TRM SPRUJ52E 9.2.2.1, 9.2.2.2.1, 9.2.2.2.3, Table
 * 9-2; appendix sheets 1/2; RTMAP values as TI's CSL names them: 1
 * DISABLE, 2 SYS): an ESR write with MRR.ESE 0 is refused; a sent or
 * input event with RTMAP 2 raises SOC_EVENTS_OUT_LEVEL_<EXT_EVTNUM> (GIC
 * SPI_IN 512 + k, 736 + k - 32) until ECR clears its EFR flag, and SoC
 * out 0 comes back as event 512; RTMAP 1 (reset) flags the event but
 * sends it nowhere; RTMAP 0 drops it (EDR flag, cleared by ECR) unless
 * EXT_EVTNUM is 128 or more (DRU/A72, not qualified by RTMAP); UART0's
 * line (GIC SPI_IN 224) is CLEC event 224, a level that ECR flags again
 * while it is high; an A72SS0 CORE0 ECC_AGGR DED reaches ESM0 level
 * input 55 through CLEC ESM out 7, an A72SS1 COMMON SEC input 65 (out 17).
 */
#define CLEC_EFR(w)         (CLEC + 0xa000 + 4 * (w))
#define CLEC_EDR(w)         (CLEC + 0xb000 + 4 * (w))
#define CLEC_FL(j)          BIT((j) % 32)
#define M_ESE               0x40000000u
#define M_RT(r, k)          (0x81000000u | ((r) << 16) | ((k) << 8))
#define SPI_WIRE(n)         (0x01800000ULL + 0xc080 + 4 * ((n) / 32))
#define ESM0_RAW(g)         (0x00700000ULL + 0x400 + 0x20 * (g))

static bool spi_high(QTestState *q, unsigned n)
{
    return qtest_readl(q, SPI_WIRE(n)) & BIT(n % 32);
}

/*
 * The CLEC's locks, a level input under an MRR rewrite and the RTI16-19
 * inputs (TRM SPRUJ52E 9.2.2.2.2, 9.2.2.2.3, sheet 58 GELRNS; appendix
 * sheet 1): GELRNS.LOCK drops the MRR writes of an S = 0 event, not of an
 * S = 1 one, and ESR still sends; an MRR rewrite to IS_LVL 1 while the
 * input is high and the flag clear flags the event at once (the model's
 * reading); RTI16's RTI_INTR_WWD (NMI reaction, a wrong WDKEY) is CLEC
 * event 1.
 */
#define GELRNS              (CLEC + 0xd000)
#define RTI16               0x02300000ULL
#define M_NS(r, k)          (M_RT(r, k) & ~0x80000000u)     /* S 0 */

static void test_clec_locks_inputs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm -action watchdog=none");

    qtest_writel(q, CLEC_MRR(520), M_ESE | M_NS(2, 13));
    qtest_writel(q, CLEC_MRR(521), M_ESE | M_RT(2, 14));
    qtest_writel(q, GELRNS, 1);
    qtest_writel(q, CLEC_MRR(520), M_ESE | M_NS(2, 15));
    qtest_writel(q, CLEC_MRR(521), M_ESE | M_RT(2, 16));
    g_assert_cmphex(qtest_readl(q, CLEC_MRR(520)), ==,
                    M_ESE | M_NS(2, 13));
    g_assert_cmphex(qtest_readl(q, CLEC_MRR(521)), ==, M_ESE | M_RT(2, 16));
    qtest_writel(q, CLEC_ESR(520), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(16)) & CLEC_FL(520), ==,
                    CLEC_FL(520));
    g_assert_true(spi_high(q, 525));
    qtest_writel(q, CLEC_ECR(520), 1);
    qtest_writel(q, GELRNS, 0);
    qtest_writel(q, CLEC_MRR(520), M_ESE | M_NS(2, 15));
    g_assert_cmphex(qtest_readl(q, CLEC_MRR(520)), ==,
                    M_ESE | M_NS(2, 15));

    /* UART0 (event 224) as a pulse, held high: rewritten to a level */
    qtest_writel(q, CLEC_MRR(224), (M_RT(2, 20) & ~0x01000000u));
    qtest_writel(q, 0x02800004, 0x2);
    g_assert_true(spi_high(q, 532));
    qtest_writel(q, CLEC_ECR(224), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(7)), ==, 0);
    g_assert_false(spi_high(q, 532));
    qtest_writel(q, CLEC_MRR(224), M_RT(2, 20));
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(7)), ==, CLEC_FL(224));
    g_assert_true(spi_high(q, 532));
    qtest_writel(q, 0x02800004, 0);
    qtest_writel(q, CLEC_ECR(224), 1);
    g_assert_false(spi_high(q, 532));

    /* RTI16: RTIDWWDRXNCTRL Ah, DWDCTRL on, a wrong WDKEY: CLEC event 1 */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(0)) & BIT(1), ==, 0);
    qtest_writel(q, RTI16 + 0xa4, 0xa);
    qtest_writel(q, RTI16 + 0x90, 0xa98559da);
    qtest_writel(q, RTI16 + 0x9c, 0x1234);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(0)) & BIT(1), ==, BIT(1));
    qtest_quit(q);
}

static void test_clec_routing(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    /* ESE 0: a privilege error, nothing sent */
    qtest_writel(q, CLEC_MRR(37), M_RT(2, 3));
    qtest_writel(q, CLEC_ESR(37), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(1)), ==, 0);
    g_assert_false(spi_high(q, 515));
    /* ESE 1, RTMAP 2 (SYS): flag 37, SoC out 3 = SPI 515, a level */
    qtest_writel(q, CLEC_MRR(37), M_ESE | M_RT(2, 3));
    qtest_writel(q, CLEC_ESR(37), 0);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(1)), ==, CLEC_FL(37));
    g_assert_true(spi_high(q, 515));
    g_assert_false(spi_high(q, 514) || spi_high(q, 516));
    qtest_clock_step(q, 1000000);
    g_assert_true(spi_high(q, 515));
    /* SoC out 3 is back as event 515 (MRR at reset: flagged, not sent) */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(16)), ==, CLEC_FL(515));
    qtest_writel(q, CLEC_ECR(37), 2);                   /* PFLAG only */
    g_assert_true(spi_high(q, 515));
    qtest_writel(q, CLEC_ECR(37), 1);
    g_assert_false(spi_high(q, 515));
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(1)), ==, 0);
    qtest_writel(q, CLEC_ECR(515), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(16)), ==, 0);

    /* SoC out 40 = SPI 744; two events on one output: high until both */
    qtest_writel(q, CLEC_MRR(301), M_ESE | M_RT(2, 40));
    qtest_writel(q, CLEC_MRR(302), M_ESE | M_RT(2, 40));
    qtest_writel(q, CLEC_ESR(301), 1);
    qtest_writel(q, CLEC_ESR(302), 1);
    g_assert_true(spi_high(q, 744));
    qtest_writel(q, CLEC_ECR(301), 1);
    g_assert_true(spi_high(q, 744));
    qtest_writel(q, CLEC_ECR(302), 1);
    g_assert_false(spi_high(q, 744));

    /* RTMAP 1 (DISABLE, the reset value): flagged, sent nowhere */
    qtest_writel(q, CLEC_MRR(303), M_ESE | M_RT(1, 6));
    qtest_writel(q, CLEC_ESR(303), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(9)), ==, CLEC_FL(303));
    g_assert_cmphex(qtest_readl(q, CLEC_EDR(9)), ==, 0);
    g_assert_false(spi_high(q, 518));
    qtest_writel(q, CLEC_ECR(303), 1);

    /* RTMAP 0: dropped (EDR only); EXT_EVTNUM >= 128 is not */
    qtest_writel(q, CLEC_MRR(45), M_ESE | M_RT(0, 7));
    qtest_writel(q, CLEC_ESR(45), 1);
    qtest_writel(q, CLEC_MRR(46), M_ESE | M_RT(0, 192));
    qtest_writel(q, CLEC_ESR(46), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EDR(1)), ==, CLEC_FL(45));
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(1)), ==, CLEC_FL(46));
    g_assert_false(spi_high(q, 519));
    qtest_writel(q, CLEC_ECR(45), 1);
    qtest_writel(q, CLEC_ECR(46), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EDR(1)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(1)), ==, 0);
    /* EDR, EFR are read-only */
    qtest_writel(q, CLEC_EDR(1), ~0u);
    qtest_writel(q, CLEC_EFR(1), ~0u);
    g_assert_cmphex(qtest_readl(q, CLEC_EDR(1)) | qtest_readl(q, CLEC_EFR(1)),
                    ==, 0);

    /* UART0 IER THR (SPI_IN 224): CLEC event 224 to SoC out 20 (SPI 532) */
    qtest_writel(q, CLEC_MRR(224), M_RT(2, 20));
    g_assert_false(spi_high(q, 532));
    qtest_writel(q, 0x02800004, 0x2);
    g_assert_true(spi_high(q, 224));
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(7)), ==, CLEC_FL(224));
    g_assert_true(spi_high(q, 532));
    qtest_writel(q, CLEC_ECR(224), 1);                  /* still high */
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(7)), ==, CLEC_FL(224));
    g_assert_true(spi_high(q, 532));
    qtest_writel(q, 0x02800004, 0);
    g_assert_false(spi_high(q, 224));
    g_assert_true(spi_high(q, 532));                    /* pending */
    qtest_writel(q, CLEC_ECR(224), 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(7)), ==, 0);
    g_assert_false(spi_high(q, 532));

    /* the ESM outputs: Table 9-2's fixed map, not through the MRRs */
    g_assert_cmphex(qtest_readl(q, ESM0_RAW(1)), ==, 0);
    g_assert_cmphex(qtest_readl(q, ESM0_RAW(2)), ==, 0);
    qtest_writel(q, 0x4d20010400ULL + 0x180, 1);        /* DED_ENABLE_SET0 */
    qtest_writel(q, 0x4d20010400ULL + 0x140, 1);        /* DED_STATUS0 */
    g_assert_cmphex(qtest_readl(q, ESM0_RAW(1)), ==, BIT(55 - 32));
    qtest_writel(q, 0x4d20020000ULL + 0x80, 1);         /* SEC_ENABLE_SET0 */
    qtest_writel(q, 0x4d20020000ULL + 0x40, 1);         /* SEC_STATUS0 */
    g_assert_cmphex(qtest_readl(q, ESM0_RAW(2)), ==, BIT(65 - 64));

    /* a reset clears the flags and lowers the SoC outputs */
    qtest_writel(q, CLEC_MRR(400), M_ESE | M_RT(2, 9));
    qtest_writel(q, CLEC_ESR(400), 1);
    qtest_writel(q, CLEC_MRR(401), M_ESE | M_RT(0, 9));
    qtest_writel(q, CLEC_ESR(401), 1);
    g_assert_true(spi_high(q, 521));
    qtest_system_reset(q);
    g_assert_false(spi_high(q, 521));
    g_assert_cmphex(qtest_readl(q, CLEC_EFR(12)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CLEC_EDR(12)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CLEC_MRR(400)), ==, 0x81010000);
    /* the CLEC's SoC out 9 fell too: routed again, SPI 521 rises */
    qtest_writel(q, CLEC_MRR(400), M_ESE | M_RT(2, 9));
    qtest_writel(q, CLEC_ESR(400), 1);
    g_assert_true(spi_high(q, 521));
    qtest_writel(q, CLEC_ECR(400), 1);
    g_assert_false(spi_high(q, 521));
    qtest_quit(q);
}

/*
 * CTRL_MMR0 and MCU_CTRL_MMR0 ACCESS_ERR_0 (TRM SPRUJ52E 5.1.2.5; appendix
 * sheets 1 and 2: COMPUTE_CLUSTER0_GIC500SS_SPI_IN_780/781 and
 * COMPUTE_CLUSTER0_CLEC_SOC_EVENTS_IN_IN_780/781, SPI_IN_n being INTID n as
 * for UART0's SPI_IN_224 = TI's dtsi GIC_SPI 192): a software-set raw flag
 * (INTR_RAW_STATUS), once enabled, raises INTID 780/781 (GICD_SPISR) and
 * flags CLEC event 780/781; INTID and CLEC event 812/813 stay quiet.
 */
static void test_access_err_spi(void)
{
    static const struct {
        uint64_t base;
        unsigned intid;
    } c[] = { { MAIN, 780 }, { MCU, 781 } };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        unsigned n = c[i].intid;

        g_assert_false(spi_high(q, n));
        qtest_writel(q, KICK0(c[i].base, 0), KEY0);
        qtest_writel(q, KICK1(c[i].base, 0), KEY1);
        qtest_writel(q, c[i].base + 0x1010, 1);     /* raw: PROT_ERR set */
        g_assert_false(spi_high(q, n));
        qtest_writel(q, c[i].base + 0x1018, 1);     /* INTR_ENABLE */
        g_assert_true(spi_high(q, n));
        g_assert_false(spi_high(q, n + 32));
        g_assert_cmphex(qtest_readl(q, CLEC_EFR(n / 32)) & CLEC_FL(n), ==,
                        CLEC_FL(n));
        g_assert_cmphex(qtest_readl(q, CLEC_EFR((n + 32) / 32)) &
                        CLEC_FL(n + 32), ==, 0);
        qtest_writel(q, c[i].base + 0x101c, 1);     /* INTR_ENABLE_CLEAR */
        g_assert_false(spi_high(q, n));
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ctrlmmr/padconfig", test_padconfig);
    qtest_add_func("/j784s4-ctrlmmr/timerio-pcie", test_timerio_pcie);
    qtest_add_func("/j784s4-ctrlmmr/kick-stored", test_kick_stored);
    qtest_add_func("/j784s4-ctrlmmr/kick-enforced", test_kick_enforced);
    qtest_add_func("/j784s4-ctrlmmr/kick-auto", test_kick_auto);
    qtest_add_func("/j784s4-ctrlmmr/pins-primary", test_pins_primary);
    qtest_add_func("/j784s4-ctrlmmr/pins-backup", test_pins_backup);
    qtest_add_func("/j784s4-ctrlmmr/pins-config", test_pins_config);
    qtest_add_func("/j784s4-ctrlmmr/pins-mcu", test_pins_mcu);
    qtest_add_func("/j784s4-ctrlmmr/pins-bootmode", test_pins_bootmode);
    qtest_add_func("/j784s4-ctrlmmr/pins-rw", test_pins_rw);
    qtest_add_func("/j784s4-ctrlmmr/reset-causes", test_reset_causes);
    qtest_add_func("/j784s4-ctrlmmr/reset-pins", test_reset_pins);
    qtest_add_func("/j784s4-ctrlmmr/all-resets", test_all_resets);
    qtest_add_func("/j784s4-ctrlmmr/stub-groups", test_stub_groups);
    qtest_add_func("/j784s4-ctrlmmr/claims", test_claims);
    qtest_add_func("/j784s4-ctrlmmr/ipc-pairs", test_ipc_pairs);
    qtest_add_func("/j784s4-ctrlmmr/gldtc", test_gldtc);
    qtest_add_func("/j784s4-ctrlmmr/mtog", test_mtog);
    qtest_add_func("/j784s4-ctrlmmr/ddr-cfg", test_ddr_cfg);
    qtest_add_func("/j784s4-ctrlmmr/sleep-regs", test_sleep_regs);
    qtest_add_func("/j784s4-ctrlmmr/ipc-ppi-pm-keep", test_ipc_ppi_pm_keep);
    qtest_add_func("/j784s4-ctrlmmr/ipc-targets", test_ipc_targets);
    qtest_add_func("/j784s4-ctrlmmr/clec-routing", test_clec_routing);
    qtest_add_func("/j784s4-ctrlmmr/clec-locks-inputs",
                   test_clec_locks_inputs);
    qtest_add_func("/j784s4-ctrlmmr/access-err-spi", test_access_err_spi);
    qtest_add_func("/j784s4-ctrlmmr/psci-system-reset",
                   test_psci_system_reset);
    return g_test_run();
}
