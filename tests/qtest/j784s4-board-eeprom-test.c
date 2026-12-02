/*
 * QTest for the j784s4-evm board ID EEPROM, an at24c-eeprom (CAV24C256,
 * 32 KiB, 2-byte offsets) at wkup_i2c0 0x50, reached through the OMAP I2C
 * (V2) registers as tps6594-test does: TI's board ID records of the EVM
 * (magic, BOARD_ID, BOARD_INFO, four DDR_INFO, MAC_INFO, END_LIST), the
 * board-serial property, the MAC record's address, a write and read
 * back, and a -drive backing that replaces the built-in content.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define WKUP_I2C0_BASE       0x42120000ULL
#define I2C_V2_SYSC          0x10
#define I2C_V2_IRQSTATUS_RAW 0x24
#define I2C_V2_SYSS          0x90
#define I2C_V2_CNT           0x98
#define I2C_V2_DATA          0x9c
#define I2C_V2_CON           0xa4
#define I2C_V2_SA            0xac

#define I2C_SYSC_SRST   (1 << 1)
#define I2C_STAT_NACK   (1 << 1)
#define I2C_CON_EN      (1 << 15)
#define I2C_CON_MST     (1 << 10)
#define I2C_CON_TRX     (1 << 9)
#define I2C_CON_STP     (1 << 1)
#define I2C_CON_STT     (1 << 0)

#define EEPROM_ADDR     0x50
#define EEPROM_SIZE     (32 * 1024)

static QTestState *ee_init(const char *extra)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm%s", extra);

    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_SYSS);
    return qts;
}

/* Returns true if the target acknowledged. */
static bool ee_tx(QTestState *qts, const uint8_t *b, int n, bool stop)
{
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SA, EEPROM_ADDR);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_DATA, b[i]);
    }
    return !(qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_IRQSTATUS_RAW) &
             I2C_STAT_NACK);
}

/* 2-byte offset (big-endian), repeated start, n bytes read. */
static void ee_read(QTestState *qts, uint16_t off, uint8_t *b, int n)
{
    uint8_t a[2] = { off >> 8, off & 0xff };

    g_assert_true(ee_tx(qts, a, 2, false));
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_DATA) & 0xff;
    }
}

/*
 * TI's layout (U-Boot board/ti/common/board_detect.h, PDK board.h) with
 * the J784S4 EVM's records of TI's EVM user guide SPRUJ62 3.8 Table 3-6,
 * little-endian: magic, BOARD_ID {0x01, len 0x10B}, BOARD_INFO {0x10,
 * len 46}, name at 0x0a, serial at 0x34, four DDR_INFO {0x11, len 2,
 * 0xC560} from 0x38, MAC_INFO {0x13, len 194, control 0} at 0x4c with
 * main CPSW1 port 1's MAC at 0x51, END_LIST at 0x111, erased after.
 * TI's i2c_extended_testapp compares bytes 0x01-0x0a with 55 33 ee 01 0b
 * 01 10 2e 00 4a (i2c_extended_testapp.c l.131-132, SOC_J784S4).
 */
static void check_records(QTestState *qts, const char *serial,
                          const uint8_t *mac)
{
    static const uint8_t head[10] = {
        0xaa, 0x55, 0x33, 0xee, 0x01, 0x0b, 0x01, 0x10, 0x2e, 0x00
    };
    static const uint8_t ti_test[10] = {
        85, 51, 238, 1, 11, 1, 16, 46, 0, 74
    };
    static const uint8_t ddr[5] = { 0x11, 0x02, 0x00, 0x60, 0xc5 };
    static const uint8_t mac_head[5] = { 0x13, 0xc2, 0x00, 0x00, 0x00 };
    uint8_t b[0x120];

    ee_read(qts, 0, b, sizeof(b));
    g_assert_cmpmem(b, 10, head, 10);
    g_assert_cmpmem(b + 1, 10, ti_test, 10);
    g_assert_cmpmem(b + 0x0a, 16, "J784S4X-EVM\0\0\0\0\0", 16);
    g_assert_cmpmem(b + 0x1a, 26, "E1014101E1000101" "0126" "000000", 26);
    g_assert_cmpmem(b + 0x34, 4, serial, 4);
    for (int i = 0; i < 4; i++) {
        g_assert_cmpmem(b + 0x38 + 5 * i, 5, ddr, 5);
    }
    g_assert_cmpmem(b + 0x4c, 5, mac_head, 5);
    if (mac) {
        g_assert_cmpmem(b + 0x51, 6, mac, 6);
    } else {
        /* QEMU's default NIC MAC, 52:54:00:12:34:xx: unicast */
        g_assert_cmpmem(b + 0x51, 5, "\x52\x54\x00\x12\x34", 5);
    }
    for (int i = 0x57; i < 0x111; i++) {
        g_assert_cmphex(b[i], ==, 0);
    }
    g_assert_cmphex(b[0x111], ==, 0xfe);
    for (int i = 0x112; i < sizeof(b); i++) {
        g_assert_cmphex(b[i], ==, 0xff);
    }
    /* Erased to the end; the offset is 15 bits wide. */
    ee_read(qts, EEPROM_SIZE - 2, b, 2);
    g_assert_cmphex(b[0], ==, 0xff);
    g_assert_cmphex(b[1], ==, 0xff);
}

static void test_records(void)
{
    QTestState *qts = ee_init("");

    check_records(qts, "0001", NULL);
    qtest_quit(qts);
}

static void test_board_serial(void)
{
    QTestState *qts = ee_init(",board-serial=A5C3");

    check_records(qts, "A5C3", NULL);
    qtest_quit(qts);
}

/* at24 is writable: a page write and read back, then the records kept. */
static void test_write_read(void)
{
    QTestState *qts = ee_init("");
    uint8_t w[6] = { 0x02, 0x00, 0x11, 0x22, 0x33, 0x44 };
    uint8_t r[4];

    g_assert_true(ee_tx(qts, w, sizeof(w), true));
    ee_read(qts, 0x200, r, 4);
    g_assert_cmpmem(r, 4, w + 2, 4);
    check_records(qts, "0001", NULL);
    qtest_quit(qts);
}

/* The MAC record's first address is main CPSW1 port 1's: the second -nic. */
static void test_mac(void)
{
    static const uint8_t mac[6] = { 0x02, 0x12, 0x34, 0x56, 0x78, 0x9a };
    QTestState *qts = ee_init(" -nic hubport,hubid=0,mac=02:00:00:00:00:01"
                              " -nic hubport,hubid=0,mac=02:12:34:56:78:9a");

    check_records(qts, "0001", mac);
    qtest_quit(qts);
}

/* -global at24c-eeprom.drive=: a board's dump replaces the records. */
static void test_drive(void)
{
    g_autofree char *path = NULL;
    g_autofree char *args = NULL;
    g_autofree uint8_t *img = g_malloc0(EEPROM_SIZE);
    int fd = g_file_open_tmp("board-eeprom-XXXXXX", &path, NULL);
    QTestState *qts;
    uint8_t r[4];

    g_assert_cmpint(fd, >=, 0);
    for (int i = 0; i < EEPROM_SIZE; i++) {
        img[i] = i * 7;
    }
    g_assert_cmpint(write(fd, img, EEPROM_SIZE), ==, EEPROM_SIZE);
    close(fd);
    args = g_strdup_printf(" -drive if=none,id=ee,format=raw,file=%s"
                           " -global at24c-eeprom.drive=ee", path);
    qts = ee_init(args);
    ee_read(qts, 0, r, 4);
    g_assert_cmpmem(r, 4, img, 4);
    ee_read(qts, 0x1234, r, 4);
    g_assert_cmpmem(r, 4, img + 0x1234, 4);
    qtest_quit(qts);
    unlink(path);
}

/* No other target in 0x50..0x57 (the board's other EEPROMs aren't here). */
static void test_absent(void)
{
    QTestState *qts = ee_init("");
    uint8_t a[2] = { 0, 0 };

    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SA, EEPROM_ADDR + 1);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CNT, 2);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 I2C_CON_STP);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_DATA, a[0]);
    g_assert_true(qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_IRQSTATUS_RAW) &
                  I2C_STAT_NACK);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-board-eeprom/records", test_records);
    qtest_add_func("/j784s4-board-eeprom/board-serial", test_board_serial);
    qtest_add_func("/j784s4-board-eeprom/mac", test_mac);
    qtest_add_func("/j784s4-board-eeprom/write-read", test_write_read);
    qtest_add_func("/j784s4-board-eeprom/drive", test_drive);
    qtest_add_func("/j784s4-board-eeprom/absent", test_absent);
    return g_test_run();
}
