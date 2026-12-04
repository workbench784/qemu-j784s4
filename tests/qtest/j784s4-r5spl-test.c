/*
 * QTest for the J784S4 machine's R5 boot path (tiboot3=): the ROM
 * stand-in's placement, TIFS's boot notification on the SA3 secure
 * proxy, TISCI from TI's R5 SPL (host 4) on the MCU NAVSS secure proxy,
 * and the CLEC registers the SPL programs.
 *
 * The tiboot3.bin is synthetic, written by the test: a DER SEQUENCE
 * holding only TI's ext_boot_info extension (1.3.6.1.4.1.294.1.9) with
 * one component, the R5 SPL (compType 1, bootCore 16), followed by its
 * bytes. The machine's loader reads nothing else of the certificate.
 * Under qtest the R5 doesn't run, so the test plays the SPL; the RAT
 * test runs a few R5 instructions under TCG instead, since only the R5
 * sees its RAT.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define SBL_ADDR            0x41c00000
#define ROM_EXTBOOT_DATA    0x41cfdb00
#define ROM_BOOT_INDEX      0x41cfdbfc

/* SA3 secure proxy: TIFS's boot notification on thread 5. */
#define SA3_TARGET(t)       (0x43600000ULL + (t) * 0x1000)
#define SA3_RT(t)           (0x44880000ULL + (t) * 0x1000)
#define SA3_SCFG(t)         (0x44861000ULL + (t) * 0x1000) /* THREAD_CTRL */
#define SA3_NOTIFY          5

/* MCU NAVSS secure proxy: host 4 sends on 8, reads on 6. */
#define MCU_TARGET(t)       (0x2a480000ULL + (t) * 0x1000)
#define MCU_RT(t)           (0x2a380000ULL + (t) * 0x1000)
#define MCU_SCFG(t)         (0x2a401000ULL + (t) * 0x1000) /* THREAD_CTRL */
#define R5SPL_TX            8
#define R5SPL_RX            6

#define SCFG_RX             (1U << 31)
#define MSG_WORDS           15          /* 60-byte messages */
#define TISCI_BOOT_NOTIFY   0x000a
#define TISCI_BOARD_CONFIG  0x000b
#define TISCI_LPM_SAVE_ADDR 0x0313
#define TISCI_VERSION       0x0002
#define TISCI_FLAG_AOP      (1U << 1)
#define TISCI_FLAG_ACK      (1U << 1)
#define HOST_DMSC           0
#define HOST_R5SPL          4

#define CLEC                0x78000000ULL
#define CLEC_MRR(j)         (CLEC + 0x1000 + (j) * 0x10000ULL)

#define CC_CFG              0x4d21000000ULL
#define R5_RESULT           (SBL_ADDR + 0x100)

/* A DER element: tag, definite length, content. */
static void der(GByteArray *out, uint8_t tag, const uint8_t *data,
                size_t len)
{
    uint8_t hdr[6] = { tag };
    size_t n = 1;

    if (len < 0x80) {
        hdr[n++] = len;
    } else {
        hdr[n++] = 0x82;
        hdr[n++] = len >> 8;
        hdr[n++] = len;
    }
    g_byte_array_append(out, hdr, n);
    g_byte_array_append(out, data, len);
}

static void der_int(GByteArray *out, uint32_t v)
{
    uint8_t b[5] = { 0, v >> 24, v >> 16, v >> 8, v };

    der(out, 0x02, b, 5);       /* leading 0: always positive */
}

static char *write_file(GByteArray *cert)
{
    g_autoptr(GError) err = NULL;
    char *path;
    int fd;

    fd = g_file_open_tmp("j784s4-tiboot3-XXXXXX.bin", &path, &err);
    g_assert_no_error(err);
    g_assert_cmpint(write(fd, cert->data, cert->len), ==, cert->len);
    close(fd);
    return path;
}

static char *write_tiboot3_at(const uint8_t *sbl, size_t sbl_len,
                              uint32_t dest)
{
    static const uint8_t oid[] = {
        0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x09
    };
    g_autoptr(GByteArray) comp = g_byte_array_new();
    g_autoptr(GByteArray) info = g_byte_array_new();
    g_autoptr(GByteArray) infoseq = g_byte_array_new();
    g_autoptr(GByteArray) ext = g_byte_array_new();
    g_autoptr(GByteArray) cert = g_byte_array_new();

    /* compType, bootCore, compOpts, destAddr, compSize */
    der_int(comp, 1);
    der_int(comp, 16);
    der_int(comp, 0);
    der_int(comp, dest);
    der_int(comp, sbl_len);
    der_int(info, sbl_len);     /* extImgSize */
    der_int(info, 1);           /* numComp */
    der(info, 0x30, comp->data, comp->len);
    der(infoseq, 0x30, info->data, info->len);
    der(ext, 0x06, oid, sizeof(oid));
    der(ext, 0x04, infoseq->data, infoseq->len);
    der(cert, 0x30, ext->data, ext->len);
    g_byte_array_append(cert, sbl, sbl_len);
    return write_file(cert);
}

static char *write_tiboot3(const uint8_t *sbl, size_t sbl_len)
{
    return write_tiboot3_at(sbl, sbl_len, SBL_ADDR);
}

/*
 * A boot image with only TI's Boot Info extension 1.3.6.1.4.1.294.1.1
 * (TRM SPRUJ52E 4.5.4.1): cert_type, boot_core, core_opts INTEGERs,
 * load_addr an OCTET STRING (big-endian), image_size; no ext_boot_info.
 */
static char *write_tiboot3_legacy(uint32_t cert_type, uint32_t boot_core,
                                  uint32_t core_opts, const uint8_t *sbl,
                                  size_t sbl_len)
{
    static const uint8_t oid[] = {
        0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x01
    };
    uint8_t addr[4] = { (SBL_ADDR >> 24) & 0xff, (SBL_ADDR >> 16) & 0xff,
                        (SBL_ADDR >> 8) & 0xff, SBL_ADDR & 0xff };
    g_autoptr(GByteArray) info = g_byte_array_new();
    g_autoptr(GByteArray) infoseq = g_byte_array_new();
    g_autoptr(GByteArray) ext = g_byte_array_new();
    g_autoptr(GByteArray) cert = g_byte_array_new();

    der_int(info, cert_type);
    der_int(info, boot_core);
    der_int(info, core_opts);
    der(info, 0x04, addr, sizeof(addr));
    der_int(info, sbl_len);
    der(infoseq, 0x30, info->data, info->len);
    der(ext, 0x06, oid, sizeof(oid));
    der(ext, 0x04, infoseq->data, infoseq->len);
    der(cert, 0x30, ext->data, ext->len);
    g_byte_array_append(cert, sbl, sbl_len);
    return write_file(cert);
}

static QTestState *start_r5_path_pins(const char *pins)
{
    static const uint8_t sbl[8] = { 0xfe, 0xff, 0xff, 0xea,     /* b . */
                                    0x11, 0x22, 0x33, 0x44 };
    g_autofree char *path = write_tiboot3(sbl, sizeof(sbl));
    QTestState *qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s%s", path,
                                  pins);

    unlink(path);
    return qts;
}

static QTestState *start_r5_path(void)
{
    return start_r5_path_pins("");
}

/*
 * The ROM stand-in follows the boot pins: No-boot (B=1, A=111; TRM
 * SPRUJ52E 4.3.3 "ROM code is bypassed") and a reserved MCU-only mode
 * (MCU 6 = 1, B=1, A=000, not in Table 4-6) load nothing; OSPI (B=0,
 * A=001) boots tiboot3= as the eMMC default does.
 */
static void test_rom_boot_pins(void)
{
    static const struct {
        const char *pins;
        bool boots;
    } c[] = {
        { ",bootmode=noboot", false },
        { ",mcu-bootmode=0x38,main-bootmode=0x01", false },
        { ",mcu-bootmode=0x40,main-bootmode=0x01", false },
        { ",bootmode=ospi", true },
        { ",bootmode=qspi", true },
        { ",bootmode=uart", true },
        { ",mcu-bootmode=0x48,main-bootmode=0x00", true },   /* MCU only OSPI */
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *qts = start_r5_path_pins(c[i].pins);

        g_assert_cmphex(qtest_readl(qts, SBL_ADDR), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_quit(qts);
    }
}

/* The ROM stand-in: the SPL at its destAddr, the ROM's boot data. */
static void test_rom_standin(void)
{
    QTestState *qts = start_r5_path();
    char magic[8] = { 0 };

    g_assert_cmphex(qtest_readl(qts, SBL_ADDR), ==, 0xeafffffe);
    g_assert_cmphex(qtest_readl(qts, SBL_ADDR + 4), ==, 0x44332211);
    qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
    g_assert_cmpstr(magic, ==, "EXTBOOT");
    g_assert_cmpuint(qtest_readl(qts, ROM_EXTBOOT_DATA + 8), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, 0);
    qtest_quit(qts);
}

/*
 * The ROM's boot parameter tables (TRM SPRUJ52E 4.4 Tables 4-58, 4-59,
 * 4-67, 4-71, 4-72; 4.7.2 Table 4-82): index 0 at 0x41cfdbfc, table 0
 * (primary mode) at 0x41cfdc00, table 1 (backup mode) at 0x41cfde00:
 * length, checksum 0, peripheral id, magic 0x01AD0911, and the mode's
 * part with TI's defaults and the pins' values (4.3); Fast-xSPI Table
 * 4-68 (4.4.6). xSPI has no id in
 * Table 4-59: no table. MCU_MSRAM0 is 1 MB (4.7.1): its last word is RAM.
 */
#define PTAB(n)             (0x41cfdc00 + (n) * 0x200)
#define PTAB_MAGIC          0x01ad0911

static void check_ptab_header(QTestState *qts, int n, uint16_t len,
                              uint16_t id)
{
    g_assert_cmphex(qtest_readw(qts, PTAB(n)), ==, len);
    g_assert_cmphex(qtest_readw(qts, PTAB(n) + 2), ==, 0);     /* checksum */
    g_assert_cmpuint(qtest_readw(qts, PTAB(n) + 4), ==, id);
    g_assert_cmphex(qtest_readl(qts, PTAB(n) + 12), ==, PTAB_MAGIC);
}

static void check_ptab_mmcsd(QTestState *qts, int n, bool emmc,
                             uint8_t port, uint8_t width, uint32_t mode)
{
    uint32_t t = PTAB(n);

    check_ptab_header(qts, n, 440, emmc ? 101 : 100);
    g_assert_cmpuint(qtest_readb(qts, t + 256), ==, port);
    g_assert_cmpuint(qtest_readb(qts, t + 257), ==, emmc);
    g_assert_cmpuint(qtest_readb(qts, t + 258), ==, emmc);     /* bootAck */
    g_assert_cmpuint(qtest_readb(qts, t + 259), ==, emmc);     /* media */
    g_assert_cmpuint(qtest_readb(qts, t + 260), ==, width);
    g_assert_cmpuint(qtest_readb(qts, t + 261), ==, emmc);     /* bootAlt */
    g_assert_cmphex(qtest_readb(qts, t + 262), ==, port ? 0x33 : 0x18);
    g_assert_cmpuint(qtest_readl(qts, t + 264), ==, 0);        /* max freq */
    g_assert_cmpuint(qtest_readl(qts, t + 272), ==, 40000);
    g_assert_cmphex(qtest_readw(qts, t + 276), ==, '\\');
    g_assert_cmphex(qtest_readw(qts, t + 278), ==, 't');
    g_assert_cmphex(qtest_readw(qts, t + 276 + 2 * 11), ==, 'n');
    g_assert_cmphex(qtest_readw(qts, t + 276 + 2 * 12), ==, 0);
    g_assert_cmphex(qtest_readl(qts, t + 404), ==, mode);
    g_assert_cmphex(qtest_readl(qts, t + 424), ==, 0);
    g_assert_cmphex(qtest_readl(qts, t + 428), ==, 0x400000);
}

static void test_rom_param_tables(void)
{
    QTestState *qts;
    uint32_t t = PTAB(0);

    /* default: eMMC (MCU 008h, BOOTMODE 01h), no backup */
    qts = start_r5_path();
    g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, 0);
    check_ptab_mmcsd(qts, 0, true, 0, 8, 0x1144d091);
    g_assert_cmpuint(qtest_readl(qts, t + 8), ==, 0);   /* timeout */
    g_assert_cmphex(qtest_readw(qts, PTAB(1)), ==, 0);
    qtest_writel(qts, 0x41cffffc, 0x5a5a1234);          /* 1 MB MSRAM */
    g_assert_cmphex(qtest_readl(qts, 0x41cffffc), ==, 0x5a5a1234);
    qtest_quit(qts);

    /* SD: port 1 (MMCSD1, 3.3 V), file system; then raw (BOOTMODE 4) */
    qts = start_r5_path_pins(",bootmode=sd");
    check_ptab_mmcsd(qts, 0, false, 1, 0, 0x1144d091);
    qtest_quit(qts);
    qts = start_r5_path_pins(",mcu-bootmode=0,main-bootmode=0x71");
    check_ptab_mmcsd(qts, 0, false, 1, 1, 0x1144c180);
    qtest_quit(qts);

    /* OSPI 1S-1S-8S 0x8B, 8 dummy, 33 MHz */
    qts = start_r5_path_pins(",bootmode=ospi");
    check_ptab_header(qts, 0, 312, 85);
    g_assert_cmpuint(qtest_readb(qts, t + 256), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, t + 258), ==, 1);
    g_assert_cmpuint(qtest_readb(qts, t + 259), ==, 1);
    g_assert_cmpuint(qtest_readb(qts, t + 260), ==, 8);
    g_assert_cmpuint(qtest_readb(qts, t + 261), ==, 24);
    g_assert_cmphex(qtest_readb(qts, t + 264), ==, 0x8b);
    g_assert_cmpuint(qtest_readb(qts, t + 266), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, t + 272), ==, 33000);
    g_assert_cmphex(qtest_readl(qts, t + 280), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, t + 296), ==, 0);
    g_assert_cmphex(qtest_readl(qts, t + 300), ==, 0x400000);
    qtest_quit(qts);

    /* QSPI: BOOTMODE 6 = 0 is MCU_OSPI1; 1S-1S-4S 0x6B */
    qts = start_r5_path_pins(",bootmode=qspi");
    check_ptab_header(qts, 0, 312, 80);
    g_assert_cmpuint(qtest_readb(qts, t + 256), ==, 1);
    g_assert_cmpuint(qtest_readb(qts, t + 260), ==, 4);
    g_assert_cmphex(qtest_readb(qts, t + 264), ==, 0x6b);
    qtest_quit(qts);

    /* SPI (B=1, A=110): port 0, mode 3, CS 1, 0x03, no dummy, 4.156 MHz */
    qts = start_r5_path_pins(",mcu-bootmode=0x30,main-bootmode=0x31");
    check_ptab_header(qts, 0, 312, 50);
    g_assert_cmpuint(qtest_readb(qts, t + 256), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, t + 260), ==, 1);
    g_assert_cmpuint(qtest_readb(qts, t + 262), ==, 3);
    g_assert_cmpuint(qtest_readb(qts, t + 263), ==, 1);
    g_assert_cmphex(qtest_readb(qts, t + 264), ==, 0x03);
    g_assert_cmpuint(qtest_readb(qts, t + 266), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, t + 272), ==, 4156);
    g_assert_cmphex(qtest_readl(qts, t + 300), ==, 0x4000);
    qtest_quit(qts);

    /* UART: XMODEM, 115200 8N1 from 48 MHz, magics 0x49 and 0xB7 */
    qts = start_r5_path_pins(",bootmode=uart");
    check_ptab_header(qts, 0, 282, 60);
    g_assert_cmphex(qtest_readb(qts, t + 256), ==, 0x49);
    g_assert_cmphex(qtest_readb(qts, t + 257), ==, 0x3f);
    g_assert_cmpuint(qtest_readb(qts, t + 260), ==, 10);
    g_assert_cmpuint(qtest_readb(qts, t + 261), ==, 3);
    g_assert_cmpuint(qtest_readb(qts, t + 262), ==, 20);
    g_assert_cmpuint(qtest_readl(qts, t + 264), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, t + 268), ==, 48000);
    g_assert_cmpuint(qtest_readl(qts, t + 272), ==, 115200);
    g_assert_cmpuint(qtest_readb(qts, t + 276), ==, 0);
    g_assert_cmpuint(qtest_readb(qts, t + 277), ==, 8);
    g_assert_cmpuint(qtest_readb(qts, t + 278), ==, 2);
    g_assert_cmpuint(qtest_readb(qts, t + 280), ==, 16);
    g_assert_cmphex(qtest_readb(qts, t + 281), ==, 0xb7);
    qtest_quit(qts);

    /* eMMC with backup UART on WKUP_UART0 (BOOTMODE 3:1 = 3, 7 = 1) */
    qts = start_r5_path_pins(",main-bootmode=0x87");
    check_ptab_mmcsd(qts, 0, true, 0, 8, 0x1144d091);
    check_ptab_header(qts, 1, 282, 60);
    g_assert_cmpuint(qtest_readl(qts, PTAB(1) + 264), ==, 1);
    qtest_quit(qts);

    /* eMMC with backup MMC/SD on MMCSD1 (BOOTMODE 3:1 = 5, 7 = 1) */
    qts = start_r5_path_pins(",main-bootmode=0x8b");
    check_ptab_mmcsd(qts, 1, false, 1, 0, 0x1144d091);
    qtest_quit(qts);

    /*
     * Fast-xSPI (MCU_BOOTMODE 5:3 = 3, BOOTMODE 0 = 1; 4.3.9 no config
     * pins, no backup): Table 4-68 for 8D-8D-8D SFDP boot, id 160
     */
    qts = start_r5_path_pins(",mcu-bootmode=0x18,main-bootmode=0x01");
    check_ptab_header(qts, 0, 306, 160);
    {
        static const uint8_t b[][2] = {
            { 0, 0 }, { 1, 0 }, { 2, 8 }, { 3, 8 }, { 4, 8 }, { 5, 24 },
            { 6, 0 }, { 7, 0 }, { 8, 0xee }, { 9, 0 }, { 10, 20 },
            { 11, 0 }, { 12, 0 }, { 13, 1 }, { 24, 1 }, { 25, 0 },
        };
        for (size_t k = 0; k < ARRAY_SIZE(b); k++) {
            g_assert_cmphex(qtest_readb(qts, t + 256 + b[k][0]), ==,
                            b[k][1]);
        }
    }
    g_assert_cmpuint(qtest_readw(qts, t + 270), ==, 0);        /* module */
    g_assert_cmpuint(qtest_readl(qts, t + 272), ==, 100000);
    g_assert_cmphex(qtest_readl(qts, t + 276), ==, 0x08080808);
    g_assert_cmphex(qtest_readl(qts, t + 282), ==, 0xffffffff);
    g_assert_cmpuint(qtest_readl(qts, t + 286), ==, 0);        /* int clk */
    g_assert_cmpuint(qtest_readl(qts, t + 290), ==, 0);        /* indac */
    g_assert_cmpuint(qtest_readl(qts, t + 294), ==, 0);        /* index */
    g_assert_cmphex(qtest_readl(qts, t + 298), ==, 0);
    g_assert_cmphex(qtest_readl(qts, t + 302), ==, 0x400000);
    g_assert_cmphex(qtest_readl(qts, t + 306), ==, 0);         /* beyond */
    g_assert_cmphex(qtest_readl(qts, PTAB(1) + 12), ==, 0);    /* no backup */
    qtest_quit(qts);

    /* xSPI: no peripheral id in Table 4-59, no table */
    qts = start_r5_path_pins(",bootmode=xspi");
    g_assert_cmphex(qtest_readl(qts, t + 12), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SBL_ADDR), ==, 0xeafffffe);
    qtest_quit(qts);
}

/*
 * The I2C, Hyperflash and Ethernet tables (TRM SPRUJ52E 4.4.4 Table 4-66,
 * 4.4.11 Table 4-73, 4.4.7 Table 4-69) with the pins of 4.3.10 Table
 * 4-35, 4.3.4 Table 4-13 and 4.3.13 Tables 4-41 to 4-43: primary modes
 * by MCU_BOOTMODE 5:3 (A) and BOOTMODE 0 (B), backup by BOOTMODE 3:1.
 * The Ethernet table's MAC is the fused one (MCU MAC_ID0/1, the -nic MAC).
 */
#define PTAB_NIC    " -nic hubport,hubid=0,mac=02:12:34:56:78:9a"

static void check_ptab_i2c(QTestState *qts, int n, uint16_t eeprom,
                           uint16_t busy)
{
    uint32_t t = PTAB(n);

    check_ptab_header(qts, n, 282, 40);
    g_assert_cmpuint(qtest_readb(qts, t + 256), ==, 0);        /* port */
    g_assert_cmphex(qtest_readb(qts, t + 257), ==, 0x4e);      /* master */
    g_assert_cmpuint(qtest_readl(qts, t + 260), ==, 0);        /* mod clk */
    g_assert_cmpuint(qtest_readw(qts, t + 264), ==, 400);
    g_assert_cmphex(qtest_readw(qts, t + 266), ==, eeprom);
    g_assert_cmpuint(qtest_readw(qts, t + 268), ==, 0);        /* index */
    g_assert_cmphex(qtest_readw(qts, t + 270), ==, 0);
    g_assert_cmphex(qtest_readw(qts, t + 272), ==, 0x8000);
    g_assert_cmpuint(qtest_readw(qts, t + 280), ==, busy);
}

static void check_ptab_eth(QTestState *qts, int n, uint16_t id,
                           uint8_t iface, uint8_t clkout, uint8_t freq,
                           uint8_t rmii_clk, uint8_t query)
{
    static const uint8_t mac[6] = { 0x02, 0x12, 0x34, 0x56, 0x78, 0x9a };
    static const char vendor[] = "TI K3 Bootp Boot";
    uint32_t t = PTAB(n);

    check_ptab_header(qts, n, 512, id);
    g_assert_cmpuint(qtest_readw(qts, t + 256), ==, 0);        /* mod freq */
    g_assert_cmpuint(qtest_readb(qts, t + 258), ==, 0);        /* port */
    g_assert_cmpuint(qtest_readb(qts, t + 259), ==, iface);
    g_assert_cmpuint(qtest_readb(qts, t + 260), ==, 0);        /* init */
    g_assert_cmphex(qtest_readb(qts, t + 261), ==, clkout);
    g_assert_cmphex(qtest_readb(qts, t + 262), ==, freq);
    g_assert_cmphex(qtest_readb(qts, t + 263), ==, rmii_clk);
    g_assert_cmphex(qtest_readb(qts, t + 264), ==, 0x01);
    g_assert_cmphex(qtest_readb(qts, t + 265), ==, query);
    g_assert_cmpuint(qtest_readb(qts, t + 268), ==, 1);        /* BOOTP */
    g_assert_cmpuint(qtest_readw(qts, t + 270), ==, 4000);
    g_assert_cmpuint(qtest_readw(qts, t + 272), ==, 1000);
    g_assert_cmpuint(qtest_readw(qts, t + 274), ==, 10);
    g_assert_cmpuint(qtest_readw(qts, t + 276), ==, 10);
    for (int i = 0; i < 6; i++) {
        g_assert_cmphex(qtest_readb(qts, t + 280 + i), ==, mac[i]);
        g_assert_cmphex(qtest_readb(qts, t + 321 + i), ==, mac[i]);
    }
    g_assert_cmphex(qtest_readl(qts, t + 288), ==, 0);         /* IP */
    for (size_t i = 0; i < 20; i++) {
        g_assert_cmphex(qtest_readb(qts, t + 300 + i), ==,
                        i < sizeof(vendor) - 1 ? vendor[i] : 0);
    }
    g_assert_cmpuint(qtest_readb(qts, t + 320), ==, 1);        /* Ethernet */
    g_assert_cmpuint(qtest_readb(qts, t + 329), ==, 7);        /* ID len */
    g_assert_cmphex(qtest_readb(qts, t + 384), ==, 0);         /* filename */
}

static void test_rom_param_tables_2(void)
{
    QTestState *qts;
    uint32_t t = PTAB(0);

    /* I2C (B=0, A=110): EEPROM 0x51 (BOOTMODE 4), bus reset (6 = 0) */
    qts = start_r5_path_pins(",mcu-bootmode=0x30,main-bootmode=0x10");
    check_ptab_i2c(qts, 0, 0x51, 8000);
    qtest_quit(qts);
    /* EEPROM 0x50, no bus reset (BOOTMODE 6 = 1) */
    qts = start_r5_path_pins(",mcu-bootmode=0x30,main-bootmode=0x40");
    check_ptab_i2c(qts, 0, 0x50, 0);
    qtest_quit(qts);

    /* Hyperflash (B=0, A=000): 83 MHz, 166 MHz with BOOTMODE 6 = 1 */
    qts = start_r5_path_pins(",mcu-bootmode=0,main-bootmode=0");
    check_ptab_header(qts, 0, 300, 90);
    g_assert_cmpuint(qtest_readb(qts, t + 256), ==, 0);        /* port */
    g_assert_cmpuint(qtest_readb(qts, t + 257), ==, 0);        /* DDR */
    g_assert_cmpuint(qtest_readb(qts, t + 258), ==, 0);        /* Csel */
    g_assert_cmpuint(qtest_readb(qts, t + 259), ==, 1);        /* nCsel */
    g_assert_cmpuint(qtest_readw(qts, t + 264), ==, 0);        /* ref kHz */
    g_assert_cmpuint(qtest_readl(qts, t + 268), ==, 83333);
    g_assert_cmphex(qtest_readl(qts, t + 272), ==, 0);         /* CS0 */
    g_assert_cmphex(qtest_readl(qts, t + 276), ==, 0);         /* CS1 */
    g_assert_cmpuint(qtest_readl(qts, t + 280), ==, 0);        /* index */
    g_assert_cmphex(qtest_readl(qts, t + 284), ==, 0);
    g_assert_cmphex(qtest_readl(qts, t + 288), ==, 0x400000);
    qtest_quit(qts);
    qts = start_r5_path_pins(",mcu-bootmode=0,main-bootmode=0x40");
    g_assert_cmpuint(qtest_readl(qts, t + 268), ==, 166666);
    qtest_quit(qts);

    /* RGMII (B=0, A=100): internal delay, MDIO scan */
    qts = start_r5_path_pins(",mcu-bootmode=0x20,main-bootmode=0" PTAB_NIC);
    check_ptab_eth(qts, 0, 21, 0, 0x11, 0x20, 0x61, 0x31);
    qtest_quit(qts);
    /* external delay (BOOTMODE 5), RGMII status (BOOTMODE 4) */
    qts = start_r5_path_pins(",mcu-bootmode=0x20,main-bootmode=0x30" PTAB_NIC);
    check_ptab_eth(qts, 0, 21, 1, 0x11, 0x20, 0x61, 0x30);
    qtest_quit(qts);

    /* RMII (B=1, A=100): 50 MHz out (BOOTMODE 6), internal clock (5) */
    qts = start_r5_path_pins(",mcu-bootmode=0x20,main-bootmode=0x61" PTAB_NIC);
    check_ptab_eth(qts, 0, 22, 2, 0x10, 0x21, 0x60, 0x31);
    qtest_quit(qts);
    qts = start_r5_path_pins(",mcu-bootmode=0x20,main-bootmode=0x01" PTAB_NIC);
    check_ptab_eth(qts, 0, 22, 2, 0x11, 0x21, 0x61, 0x31);
    qtest_quit(qts);

    /* eMMC with backup Ethernet (BOOTMODE 3:1 = 4): 7 = 0 RGMII, 1 RMII */
    qts = start_r5_path_pins(",main-bootmode=0x09" PTAB_NIC);
    check_ptab_mmcsd(qts, 0, true, 0, 8, 0x1144d091);
    check_ptab_eth(qts, 1, 20, 0, 0x11, 0x20, 0x61, 0x31);
    qtest_quit(qts);
    qts = start_r5_path_pins(",main-bootmode=0x89" PTAB_NIC);
    check_ptab_eth(qts, 1, 20, 2, 0x11, 0x21, 0x61, 0x31);
    qtest_quit(qts);

    /* eMMC with backup I2C (BOOTMODE 3:1 = 7): 0x50, bus reset */
    qts = start_r5_path_pins(",main-bootmode=0x8f");
    check_ptab_i2c(qts, 1, 0x50, 8000);
    qtest_quit(qts);
}

/*
 * What the ROM leaves in WKUP_PSC0 (TRM SPRUJ52E 5.3.7.4 names the LPSCs;
 * the TRM is silent on their state, the reading is TI's DM's): in a
 * normal boot LPSC 4 (wkupmcu2main) and 5 (main2wkupmcu) in Enable, so TI's
 * DM in the SBL (rm_pm_hal mmr_unlock_all()) finds LPSC 4 on and kicks
 * CTRL_MMR0 partition 2 open for its GTC_CLKSEL write; without that it
 * printed "Failed to set GTC clock parent". MCU-only (MCU pin 6) leaves
 * them in reset, as do the plain machine, mcu-r5f=on (no ROM) and pins
 * that bypass the ROM (No-boot, TRM 4.3.3). A system reset is a new
 * power-on, where the ROM turns them on again: software that turned LPSC 4
 * off before it finds it on after the reset.
 */
#define WKUP_PSC0_MDSTAT(n) (0x42000800 + 4 * (n))
#define WKUP_PSC0_MDCTL(n)  (0x42000a00 + 4 * (n))
#define WKUP_PSC0_PTCMD     0x42000120
#define WKUP_PSC0_PTSTAT    0x42000128

static void test_rom_bridge_lpscs(void)
{
    static const struct {
        const char *machine;
        bool tiboot3;
        bool on;        /* LPSC 4 and 5 */
        bool r5;        /* LPSC 19, the boot core's */
    } c[] = {
        { "", true, true, true },
        { ",bootmode=ospi", true, true, true },
        { ",bootmode=sd", true, true, true },
        { ",mcu-bootmode=0x48,main-bootmode=0x00", true, false, true },
        { "", false, false, false },
        { ",mcu-r5f=on", false, false, true },
        { ",bootmode=noboot", true, false, true },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *qts = c[i].tiboot3 ? start_r5_path_pins(c[i].machine) :
            qtest_initf("-machine j784s4-evm%s", c[i].machine);

        for (int m = 4; m <= 5; m++) {
            g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_MDSTAT(m)) & 0x3f, ==,
                            c[i].on ? 3 : 0);
            g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_MDCTL(m)) & 0x1f, ==,
                            c[i].on ? 3 : 0);
        }
        /* the boot core's own LPSC 19 is on whenever the R5 is a CPU */
        g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_MDSTAT(19)) & 0x3f, ==,
                        c[i].r5 ? 3 : 0);
        if (i == 0) {
            /* LPSC 4 off (NEXT SwRstDisable, GO on PD 0), then a power-on */
            qtest_writel(qts, WKUP_PSC0_MDCTL(4), 0);
            qtest_writel(qts, WKUP_PSC0_PTCMD, 1);
            g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_PTSTAT) & 1, ==, 0);
            g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_MDSTAT(4)) & 0x3f, ==,
                            0);
            qtest_system_reset(qts);
            for (int m = 4; m <= 5; m++) {
                g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_MDSTAT(m)) & 0x3f,
                                ==, 3);
                g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_MDCTL(m)) & 0x1f,
                                ==, 3);
            }
        }
        qtest_quit(qts);
    }
}

/*
 * tiboot3= without bootmode= gives the eMMC boot pins, as tispl= does:
 * TI's R5 SPL's spl_boot_device() (j784s4_init.c) then picks MMC1. Before,
 * DEVSTAT stayed unimplemented (0, OSPI) and the SPL found no boot device.
 */
static void test_boot_pins(void)
{
    QTestState *qts = start_r5_path();

    g_assert_cmphex(qtest_readl(qts, 0x43000030), ==, 0x10008); /* WKUP */
    g_assert_cmphex(qtest_readl(qts, 0x00100030), ==, 0x01);  /* MAIN */
    qtest_quit(qts);
}

/*
 * At reset TIFS's BOOT_NOTIFICATION waits on SA3 thread 5, a read
 * thread (U-Boot's k3_sec_proxy_verify_thread() wants scfg bit 31),
 * with the secure header word (0) before the TISCI header.
 */
static void test_boot_notification(void)
{
    QTestState *qts = start_r5_path();
    uint32_t hdr;

    g_assert_cmphex(qtest_readl(qts, SA3_SCFG(SA3_NOTIFY)) & SCFG_RX, ==,
                    SCFG_RX);
    g_assert_cmpuint(qtest_readl(qts, SA3_RT(SA3_NOTIFY)) & 0xff, ==, 1);
    g_assert_cmphex(qtest_readl(qts, SA3_TARGET(SA3_NOTIFY) + 4), ==, 0);
    hdr = qtest_readl(qts, SA3_TARGET(SA3_NOTIFY) + 8);
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_BOOT_NOTIFY);
    g_assert_cmpuint((hdr >> 16) & 0xff, ==, HOST_DMSC);
    /* Reading the message's last word pops it. */
    qtest_readl(qts, SA3_TARGET(SA3_NOTIFY) + 4 * MSG_WORDS);
    g_assert_cmpuint(qtest_readl(qts, SA3_RT(SA3_NOTIFY)) & 0xff, ==, 0);
    qtest_quit(qts);
}

/* Without tiboot3= the SA3 thread stays empty: the A72 paths unchanged. */
static void test_no_notification_without_tiboot3(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmpuint(qtest_readl(qts, SA3_RT(SA3_NOTIFY)) & 0xff, ==, 0);
    qtest_quit(qts);
}

/*
 * A secure-framed BOARD_CONFIG from host 4 on MCU thread 8 is ACKed on
 * thread 6, the answer framed the same way, with the request's seq.
 */
static void test_board_config_mcu(void)
{
    QTestState *qts = start_r5_path();
    uint32_t msg[MSG_WORDS] = { 0 };
    uint32_t hdr;
    int i;

    g_assert_cmphex(qtest_readl(qts, MCU_SCFG(R5SPL_TX)) & SCFG_RX, ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_SCFG(R5SPL_RX)) & SCFG_RX, ==,
                    SCFG_RX);
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 0);

    {
        /* a boardcfg with TI's substructure magics (BOARDCFG.html) */
        static const uint8_t blob[29] = {
            0x00, 0x01, 0xd3, 0xc1, 7, 0, 0, 0, 0, 0x07, 0x12, 7, 0, 0, 0,
            0, 0xc3, 0xa5, 5, 0, 8, 0x0c, 0x02, 8, 0,
        };

        qtest_memwrite(qts, 0x41c80000, blob, sizeof(blob));
    }
    msg[0] = 0;                                 /* secure header */
    msg[1] = TISCI_BOARD_CONFIG | HOST_R5SPL << 16 | 0x5a << 24;
    msg[2] = TISCI_FLAG_AOP;
    msg[3] = 0x41c80000;                        /* boardcfg address lo */
    msg[4] = 0;                                 /* hi */
    msg[5] = 0x40;                              /* size */
    for (i = 0; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(R5SPL_TX) + 4 + 4 * i, msg[i]);
    }
    for (i = 0; i < 100; i++) {
        if (qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 4), ==, 0);
    hdr = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 8);
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_BOARD_CONFIG);
    g_assert_cmpuint(hdr >> 24, ==, 0x5a);
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 12) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    qtest_quit(qts);
}

/*
 * TI's DM firmware (PDK Sciclient, MCU_0_R5_1's secure context) reads the
 * MCU proxy's config register (SEC_PROXY0_CFG_MMRS 0x285b0000 + 4, TRM
 * appendix) for the message size, then writes on the high priority thread
 * 7 and reads the answer on 6 (PDK j784s4 tisci_sec_proxy.h). Before, the
 * register was unmapped (0: it wrote past the window) and 7 had no client.
 */
#define MCU_SP_MMRS_CONFIG  0x285b0004ULL
#define R5SEC_HI_TX         7

static void test_dm_high_priority(void)
{
    QTestState *qts = start_r5_path();
    uint32_t hdr;
    int i;

    g_assert_cmphex(qtest_readl(qts, MCU_SP_MMRS_CONFIG) >> 16, ==,
                    MSG_WORDS * 4 + 4);
    g_assert_cmphex(qtest_readl(qts, MCU_SCFG(R5SEC_HI_TX)) & SCFG_RX, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SEC_HI_TX)) & 0xff, ==, 10);
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 4, 0);  /* secure header */
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 8,
                 TISCI_VERSION | HOST_R5SPL << 16 | 0x33 << 24);
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 12, TISCI_FLAG_AOP);
    for (i = 3; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 4 + 4 * i, 0);
    }
    for (i = 0; i < 500 && !(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff);
         i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 4), ==, 0);
    hdr = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 8);
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_VERSION);
    g_assert_cmpuint(hdr >> 24, ==, 0x33);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 12) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    qtest_quit(qts);
}

/*
 * TI's PDK on mcu1_0, the DM, forwards a request to TIFS on DM2TIFS's
 * notify_resp thread (TISCI_SEC_PROXY_DM2TIFS_WRITE_NOTIFY_RESP_THREAD_ID
 * 24, 2 messages) with the requester's host kept in the header and polls
 * the answer on DM2TIFS's response thread (21, 4 messages); secure
 * framing (PDK sciclient.c Sciclient_serviceGetThreadIds() l.612-640,
 * Sciclient_servicePrepareHeader() l.714-721). A VERSION forwarded for
 * MCU_0_R5_0 (host 3) and one for MAIN_0_R5_0 (35, a sciserver client)
 * are answered there; on DM2TIFS's high_priority thread (22) the header
 * must name DM2TIFS (250), so host 3 there is NAKed. An RX_CH_CFG
 * forwarded for host 35 is checked against host 35's resources (rchan
 * 61, HOST_ID_ALL flows 114-117: ACK; host 12's rchan 4: NAK).
 */
#define DM2TIFS_FWD_TX      24
#define DM2TIFS_HI_TX       22
#define DM2TIFS_RESP_RX     21
#define HOST_MCU_0_R5_0     3
#define HOST_MAIN_0_R5_0    35
#define HOST_DM2TIFS        250
#define TISCI_RX_CH_CFG     0x1215

static uint32_t dm2tifs(QTestState *qts, int tx, uint16_t type, uint8_t host,
                        uint8_t seq, const uint32_t *pl, int npl)
{
    uint32_t hdr, flags;
    int i;

    qtest_writel(qts, MCU_TARGET(tx) + 4, 0);       /* secure header */
    qtest_writel(qts, MCU_TARGET(tx) + 8,
                 type | (uint32_t)host << 16 | (uint32_t)seq << 24);
    qtest_writel(qts, MCU_TARGET(tx) + 12, TISCI_FLAG_AOP);
    for (i = 3; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(tx) + 4 + 4 * i,
                     i - 3 < npl ? pl[i - 3] : 0);
    }
    for (i = 0; i < 500 &&
         !(qtest_readl(qts, MCU_RT(DM2TIFS_RESP_RX)) & 0xff); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(DM2TIFS_RESP_RX)) & 0xff, ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(DM2TIFS_RESP_RX) + 4), ==, 0);
    hdr = qtest_readl(qts, MCU_TARGET(DM2TIFS_RESP_RX) + 8);
    g_assert_cmphex(hdr & 0xffff, ==, type);
    g_assert_cmpuint(hdr >> 24, ==, seq);
    /* the flags word; reading the last word frees the message */
    flags = qtest_readl(qts, MCU_TARGET(DM2TIFS_RESP_RX) + 12);
    qtest_readl(qts, MCU_TARGET(DM2TIFS_RESP_RX) + 4 + 4 * (MSG_WORDS - 1));
    return flags;
}

static void test_dm_forward(void)
{
    QTestState *qts = start_r5_path();
    /* RX_CH_CFG payload: valid (no CQ), nav 319, index; fetch 4; flows */
    uint32_t rx61[] = { 0x5e0f, 319 | 61 << 16, 4, 0, 114 | 4 << 16,
                        2 << 16, 3 << 8 };
    uint32_t rx4[] = { 0x5e0f, 319 | 4 << 16, 4, 0, 114 | 4 << 16,
                       2 << 16, 3 << 8 };

    g_assert_cmphex(qtest_readl(qts, MCU_SCFG(DM2TIFS_FWD_TX)) & SCFG_RX, ==,
                    0);
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(DM2TIFS_FWD_TX)) & 0xff, ==, 2);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_VERSION,
                            HOST_MCU_0_R5_0, 0x41, NULL, 0) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_VERSION,
                            HOST_MAIN_0_R5_0, 0x42, NULL, 0) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_HI_TX, TISCI_VERSION,
                            HOST_DM2TIFS, 0x43, NULL, 0) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_HI_TX, TISCI_VERSION,
                            HOST_MCU_0_R5_0, 0x44, NULL, 0) &
                    TISCI_FLAG_ACK, ==, 0);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_RX_CH_CFG,
                            HOST_MAIN_0_R5_0, 0x45, rx61,
                            ARRAY_SIZE(rx61)) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_RX_CH_CFG,
                            HOST_MAIN_0_R5_0, 0x46, rx4, ARRAY_SIZE(rx4)) &
                    TISCI_FLAG_ACK, ==, 0);
    qtest_quit(qts);
}

/*
 * TI's PDK DM (mcu1_0, sciclient_direct.c l.565-606)
 * has its own RM process RM_IRQ_SET/RELEASE first, programming the ring's
 * OES and the INTA map, and forwards the request to TIFS on DM2TIFS's
 * notify_resp thread (24) only after its own ACK. Here host 3's own
 * request (MCU_0_R5_0 high_priority, thread 2, answers on 1) stands in
 * for the DM's RM: MCU ring 208 (host 3's GP rings 208-239 of 328 in TI's
 * rm-cfg) to MCU INTA 331 VINT 54 event 16584. The forward of the same
 * map is ACKed, so is the forward of its release after the release; the
 * same request on host 3's own thread is still NAKed, and a forward that
 * names another event than the ring sends is NAKed.
 */
#define MCU_R5_0_TX         2
#define MCU_R5_0_RX         1
#define TISCI_RM_IRQ_SET    0x1000
#define TISCI_RM_IRQ_REL    0x1001

static uint32_t mcu_r5_0(QTestState *qts, uint16_t type, uint8_t seq,
                         const uint32_t *pl, int npl)
{
    uint32_t hdr, flags;
    int i;

    qtest_writel(qts, MCU_TARGET(MCU_R5_0_TX) + 4,
                 type | (uint32_t)HOST_MCU_0_R5_0 << 16 |
                 (uint32_t)seq << 24);
    qtest_writel(qts, MCU_TARGET(MCU_R5_0_TX) + 8, TISCI_FLAG_AOP);
    for (i = 2; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(MCU_R5_0_TX) + 4 + 4 * i,
                     i - 2 < npl ? pl[i - 2] : 0);
    }
    for (i = 0; i < 500 &&
         !(qtest_readl(qts, MCU_RT(MCU_R5_0_RX)) & 0xff); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(MCU_R5_0_RX)) & 0xff, ==, 1);
    hdr = qtest_readl(qts, MCU_TARGET(MCU_R5_0_RX) + 4);
    g_assert_cmphex(hdr & 0xffff, ==, type);
    g_assert_cmpuint(hdr >> 24, ==, seq);
    flags = qtest_readl(qts, MCU_TARGET(MCU_R5_0_RX) + 8);
    qtest_readl(qts, MCU_TARGET(MCU_R5_0_RX) + 4 + 4 * (MSG_WORDS - 1));
    return flags;
}

static void test_dm_forward_irq(void)
{
    QTestState *qts = start_r5_path();
    /* valid: ia_id, vint, global_event, vint_status_bit; ring 208 of 328 */
    uint32_t map[] = { 0x3c, 328 | 208 << 16, 0, 331 | 54 << 16, 16584 };
    uint32_t other[] = { 0x3c, 328 | 208 << 16, 0, 331 | 55 << 16, 16585 };

    g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_SET, 0x50, map,
                             ARRAY_SIZE(map)) & TISCI_FLAG_ACK, ==,
                    TISCI_FLAG_ACK);
    /* IMAP of event 16584 - 16384 (MCU INTA 331's first event 16384) */
    g_assert_cmphex(qtest_readq(qts, 0x28560000 + 8 * 200), ==, 54 << 8);
    /*
     * The mapped status bit is enabled (TISCI rm_irq.html RM_IRQ_SET: "the
     * mapping is enabled after it is configured"): VINT 54 ENABLE_SET of
     * the MCU INTA's INTR region (0x2A700000 + 0x1000 * vint). TI's PDK
     * UDMA driver never writes it; its completion interrupt needs it.
     */
    g_assert_cmphex(qtest_readq(qts, 0x2a700000 + 0x1000 * 54), ==, 1);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_RM_IRQ_SET,
                            HOST_MCU_0_R5_0, 0x51, map, ARRAY_SIZE(map)) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_SET, 0x52, map,
                             ARRAY_SIZE(map)) & TISCI_FLAG_ACK, ==, 0);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_RM_IRQ_SET,
                            HOST_MCU_0_R5_0, 0x53, other,
                            ARRAY_SIZE(other)) & TISCI_FLAG_ACK, ==, 0);
    g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_REL, 0x54, map,
                             ARRAY_SIZE(map)) & TISCI_FLAG_ACK, ==,
                    TISCI_FLAG_ACK);
    g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_RM_IRQ_REL,
                            HOST_MCU_0_R5_0, 0x55, map, ARRAY_SIZE(map)) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    g_assert_cmphex(qtest_readq(qts, 0x28560000 + 8 * 200), ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x2a700000 + 0x1000 * 54), ==, 0);
    g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_REL, 0x56, map,
                             ARRAY_SIZE(map)) & TISCI_FLAG_ACK, ==, 0);

    /*
     * Router form, as TI's PDK DM does it for MCU NAVSS router 324 (input
     * 58 = MCU INTA VINT 58, output 14 = MCU R5 core 0 VIM 78): the DM
     * writes MUXCNTL itself, then forwards; on release it writes 0, then
     * forwards. Both forwards are ACKed; a plain release of the cleared
     * output is still NAKed.
     */
    {
        uint32_t rt[] = { 0x3, 324 | 58 << 16, 324 | 14 << 16 };
        uint64_t mux14 = 0x28540000 + 4 + 4 * 14;

        qtest_writel(qts, mux14, 0x1003a);
        g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_RM_IRQ_SET,
                                HOST_MCU_0_R5_0, 0x57, rt, ARRAY_SIZE(rt)) &
                        TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
        g_assert_cmphex(qtest_readl(qts, mux14), ==, 0x1003a);
        qtest_writel(qts, mux14, 0);
        g_assert_cmphex(dm2tifs(qts, DM2TIFS_FWD_TX, TISCI_RM_IRQ_REL,
                                HOST_MCU_0_R5_0, 0x58, rt, ARRAY_SIZE(rt)) &
                        TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
        g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_REL, 0x59, rt,
                                 ARRAY_SIZE(rt)) & TISCI_FLAG_ACK, ==, 0);
    }

    /*
     * OES form with a channel trigger as global_event, as TI's PDK
     * Udma_chChain() sends it (udma_ch.c l.2080-2105): MCU UDMAP 329
     * event index 0x40f -> tchan 16's global trigger 0 (0xDC00 + 2 * 16);
     * release likewise. An index outside the trigger range and the SEVTs
     * is still NAKed.
     */
    {
        uint32_t trig[] = { 0x10, 329 | 0x40f << 16, 0, 0, 0xdc00 + 32 };
        uint32_t bad[] = { 0x10, 329 | 0x40f << 16, 0, 0, 0xdc00 + 256 };

        g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_SET, 0x5a, bad,
                                 ARRAY_SIZE(bad)) & TISCI_FLAG_ACK, ==, 0);
        g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_SET, 0x5b, trig,
                                 ARRAY_SIZE(trig)) & TISCI_FLAG_ACK, ==,
                        TISCI_FLAG_ACK);
        g_assert_cmphex(mcu_r5_0(qts, TISCI_RM_IRQ_REL, 0x5c, trig,
                                 ARRAY_SIZE(trig)) & TISCI_FLAG_ACK, ==,
                        TISCI_FLAG_ACK);
    }
    qtest_quit(qts);
}

/*
 * Read thread 6 holds 20 answers (TI PDK j784s4 tisci_sec_proxy.h l.99,
 * TISCI_SEC_PROXY_MCU_0_R5_1_READ_RESPONSE_NUM_MESSAGES): 20 VERSION
 * requests on 7, none read, all 20 answers queued; a 21st answer is
 * dropped; then read back in order. Before, the thread held 8.
 */
#define R5SPL_RX_DEPTH      20

static void send_version_hi(QTestState *qts, uint8_t seq)
{
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 4, 0);  /* secure header */
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 8,
                 TISCI_VERSION | HOST_R5SPL << 16 | (uint32_t)seq << 24);
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 12, TISCI_FLAG_AOP);
    for (int i = 3; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 4 + 4 * i, 0);
    }
}

static void wait_rx_count(QTestState *qts, uint32_t n)
{
    for (int i = 0; i < 500 && (qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff) < n;
         i++) {
        g_usleep(10 * 1000);
    }
}

static void test_response_depth(void)
{
    QTestState *qts = start_r5_path();
    int n;

    for (n = 0; n < R5SPL_RX_DEPTH; n++) {
        send_version_hi(qts, 0x40 + n);
        wait_rx_count(qts, n + 1);
        g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, n + 1);
    }
    send_version_hi(qts, 0x40 + n);
    /* The DMSC answers within a few ms; give it 100 ms to overflow. */
    for (int i = 0; i < 10; i++) {
        g_usleep(10 * 1000);
        qtest_clock_step(qts, 1000000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==,
                     R5SPL_RX_DEPTH);
    for (n = 0; n < R5SPL_RX_DEPTH; n++) {
        uint32_t hdr = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 8);

        g_assert_cmphex(hdr & 0xffff, ==, TISCI_VERSION);
        g_assert_cmpuint(hdr >> 24, ==, 0x40 + n);
        qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x3c);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 0);
    qtest_quit(qts);
}

/*
 * LPM_SAVE_ADDR, as TI's R5 SPL sends it before loading the DM firmware
 * (ti_sci_cmd_lpm_save_addr(): u64 address, u32 size, ACK on processed),
 * is ACKed; the model only stores the region.
 */
static void test_lpm_save_addr(void)
{
    QTestState *qts = start_r5_path();
    uint32_t msg[MSG_WORDS] = { 0 };
    uint32_t hdr;
    int i;

    msg[0] = 0;                                 /* secure header */
    msg[1] = TISCI_LPM_SAVE_ADDR | HOST_R5SPL << 16 | 0x33 << 24;
    msg[2] = TISCI_FLAG_AOP;
    msg[3] = 0xa5000000;                        /* ctx_addr lo */
    msg[4] = 0;                                 /* hi */
    msg[5] = 0x10000;                           /* size */
    for (i = 0; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(R5SPL_TX) + 4 + 4 * i, msg[i]);
    }
    for (i = 0; i < 100; i++) {
        if (qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 4), ==, 0);
    hdr = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 8);
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_LPM_SAVE_ADDR);
    g_assert_cmpuint(hdr >> 24, ==, 0x33);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 12) &
                    TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    qtest_quit(qts);
}

/*
 * The CLEC: MRRs reset to S | IS_LVL | RTMAP 1 and keep what TI's R5
 * SPL writes (program_mpu_clec_events(): slots 512 and 513); GELRS.LOCK
 * makes MRR writes drop; PID reads its reset value.
 */
static void test_clec(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(qts, CLEC), ==, 0x60100100);
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR(0)), ==, 0x81010000);
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR(2047)), ==, 0x81010000);
    /* U-Boot's values: ESE, IS_LVL, RTMAP 2, EXT_EVTNUM 193 and 192 */
    qtest_writel(qts, CLEC_MRR(512), 0x4102c100);
    qtest_writel(qts, CLEC_MRR(513), 0x4102c000);
    g_assert_cmphex(qtest_readl(qts, 0x7a001000), ==, 0x4102c100);
    g_assert_cmphex(qtest_readl(qts, 0x7a011000), ==, 0x4102c000);
    /* read-only bits stay 0 */
    qtest_writel(qts, CLEC_MRR(3), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR(3)), ==, 0xc17fff3f);
    /* no event flagged */
    g_assert_cmphex(qtest_readl(qts, CLEC + 0xa000), ==, 0);
    /* the secure lock */
    qtest_writel(qts, CLEC + 0xc000, 1);
    g_assert_cmphex(qtest_readl(qts, CLEC + 0xc000), ==, 1);
    qtest_writel(qts, CLEC_MRR(512), 0);
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR(512)), ==, 0x4102c100);
    /* a system reset restores the reset values */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR(512)), ==, 0x81010000);
    g_assert_cmphex(qtest_readl(qts, CLEC + 0xc000), ==, 0);
    qtest_quit(qts);
}

/*
 * The four LPDDR4 DDRSS controllers as TI's R5 SPL drives them
 * (drivers/ram/k3-ddrss/k3-ddrss.c, lpddr4.c): DRAM_CLASS reads back,
 * START raises five frequency change requests in ctrl_mmr_lp4, each
 * acknowledged with ACK 1 then 0, and then PI init done and MC_INIT_DONE
 * are set; the acknowledge registers clear them.
 */
#define DDRSS_CFG(i)        (0x02990000 + 0x20000 * (i))
#define DDRSS_SS(i)         (0x02980000 + 0x20000 * (i))
#define DDRSS_PI_INT_STATUS 0x213c
#define DDRSS_PI_INT_ACK    0x2140
#define DDRSS_INT_STATUS_0  0x494
#define DDRSS_INT_ACK_0     0x49c
#define LP4_REQ(i)          (0x00114080 + 0x10 * (i))
#define LP4_ACK(i)          (0x001140c0 + 0x10 * (i))

static void test_ddrss(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < 4; i++) {
        uint32_t cfg = DDRSS_CFG(i);

        qtest_writel(qts, cfg, 0xb00);          /* DRAM_CLASS LPDDR4 */
        /* CONTROLLER_ID 0x1046 (31:16, read only; sheet 79 fields) */
        g_assert_cmphex(qtest_readl(qts, cfg), ==, 0x10460b00);
        qtest_writel(qts, DDRSS_SS(i) + 0x20, 0x1ef);
        g_assert_cmphex(qtest_readl(qts, DDRSS_SS(i) + 0x20), ==, 0x1ef);
        /* the status registers are read only */
        qtest_writel(qts, cfg + DDRSS_PI_INT_STATUS, 1);
        g_assert_cmphex(qtest_readl(qts, cfg + DDRSS_PI_INT_STATUS), ==, 0);
        g_assert_cmphex(qtest_readl(qts, LP4_REQ(i)), ==, 0);

        qtest_writel(qts, cfg, 0xb01);          /* START */
        g_assert_cmphex(qtest_readl(qts, cfg), ==, 0x10460b01);
        for (int n = 0; n < 5; n++) {
            uint32_t req = qtest_readl(qts, LP4_REQ(i));

            g_assert_cmphex(req & 0x80, ==, 0x80);
            g_assert_cmpuint(req & 3, <, 3);
            g_assert_cmphex(qtest_readl(qts, cfg + DDRSS_PI_INT_STATUS),
                            ==, 0);
            qtest_writel(qts, LP4_ACK(i), 1);
            g_assert_cmphex(qtest_readl(qts, LP4_REQ(i)) & 0x80, ==, 0);
            qtest_writel(qts, LP4_ACK(i), 0);
        }
        g_assert_cmphex(qtest_readl(qts, LP4_REQ(i)) & 0x80, ==, 0);
        g_assert_cmphex(qtest_readl(qts, cfg + DDRSS_PI_INT_STATUS) & 1,
                        ==, 1);
        g_assert_cmphex(qtest_readl(qts, cfg + DDRSS_INT_STATUS_0) &
                        (1 << 9), ==, 1 << 9);
        qtest_writel(qts, cfg + DDRSS_PI_INT_ACK, 1);
        qtest_writel(qts, cfg + DDRSS_INT_ACK_0, 1 << 9);
        g_assert_cmphex(qtest_readl(qts, cfg + DDRSS_PI_INT_STATUS), ==, 0);
        g_assert_cmphex(qtest_readl(qts, cfg + DDRSS_INT_STATUS_0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, cfg + DDRSS_INT_ACK_0), ==, 0);
    }
    /* DDR4: no handshake, init done at once */
    qtest_writel(qts, DDRSS_CFG(1), 0xa00);
    qtest_writel(qts, DDRSS_CFG(1), 0xa01);
    g_assert_cmphex(qtest_readl(qts, LP4_REQ(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(1) + DDRSS_PI_INT_STATUS),
                    ==, 1);
    /* MULTI_DDR_CFG0 is kept */
    qtest_writel(qts, 0x00114100, 0xc0003);
    g_assert_cmphex(qtest_readl(qts, 0x00114100), ==, 0xc0003);
    qtest_quit(qts);
}

/*
 * The processor initiated frequency change of TRM SPRUJ52E 8.2.3.5 (sheet
 * 76 CTRL_MMR0 l.26440-26509): REQ_TYPE and REQ (bit 8) in
 * CHNG_DDR4_FSP_REQn are R/W, the rest of the word reads 0; setting REQ
 * gives CHNG_DDR4_FSP_ACKn ACK (bit 7) with ERROR (bit 0) clear, which is
 * read only; clearing REQ drops ACK. FSP_CLKCHNG_ACKn keeps only bit 0.
 */
#define LP4_CHNG_REQ(i)     (0x00114000 + 0x10 * (i))
#define LP4_CHNG_ACK(i)     (0x00114004 + 0x10 * (i))

/*
 * The implementer's tests of the DDRSS behaviour (sheet 79 field texts,
 * U-Boot's INT_STATUS bit numbers): resets, LP_CMD, BIST, mode register
 * read/write, the V2A interrupt and its output, the ECC aggregators.
 */
#define DDRSS_ECC(i)        (0x4d200b0000ULL + 0xc00 * (i))
/* sysbus IRQ n * 14 + k: DDRSSn output k (CONTROLLER 0, V2A 1, ...) */
#define DDR_IRQ(n, k)       ((n) * 14 + (k))

static void test_ddrss_behaviour(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint64_t c = DDRSS_CFG(2), ss = DDRSS_SS(2), e = DDRSS_ECC(2);

    qtest_irq_intercept_out_named(qts, "/machine/soc/ddrss", "sysbus-irq");

    /* sheet resets: CTL_141 LP_STATE 0x40/0x40, SS_ID_REV, aggregator */
    g_assert_cmphex(qtest_readl(qts, c + 0x234) & 0x7f7f, ==, 0x4040);
    g_assert_cmphex(qtest_readl(qts, ss + 0x0), ==, 0x68045100);
    g_assert_cmphex(qtest_readl(qts, ss + 0x20), ==, 0x0ff18273);
    g_assert_cmphex(qtest_readl(qts, e + 0x0), ==, 0x66a03a01);
    g_assert_cmphex(qtest_readl(qts, e + 0x40c), ==, 1);    /* VBUS RAMs */
    /* read only: CONTROLLER_ID, INT_STATUS_0 */
    qtest_writel(qts, c, 0);
    g_assert_cmphex(qtest_readl(qts, c), ==, 0x10460000);

    /* LP_CMD exit (U-Boot writes 0x02 << 24 and waits for 0x4040) */
    qtest_writel(qts, c + 0x210, 0x02000000 | 0x0b04);
    g_assert_cmphex(qtest_readl(qts, c + 0x210), ==, 0x0b04);
    g_assert_cmphex(qtest_readl(qts, c + 0x494) & (1 << 10), ==, 1 << 10);
    g_assert_cmphex(qtest_readl(qts, c + 0x234) & 0x4f4f, ==, 0x4040);
    qtest_writel(qts, c + 0x49c, 1 << 10);
    g_assert_cmphex(qtest_readl(qts, c + 0x494), ==, 0);
    qtest_writel(qts, c + 0x210, 0x2e000000);     /* entry, state 3 */
    g_assert_cmphex(qtest_readl(qts, c + 0x234) & 0x7f7f, ==, 0x4b4b);
    qtest_writel(qts, c + 0x210, 0x01000000);     /* exit */
    g_assert_cmphex(qtest_readl(qts, c + 0x234) & 0x7f7f, ==, 0x4040);

    /* BIST: data check enabled passes, done interrupt */
    qtest_writel(qts, c + 0x308, 0x01000000);
    qtest_writel(qts, c + 0x308, 0x01000001);
    g_assert_cmphex(qtest_readl(qts, c + 0x308), ==, 0x01000100);
    g_assert_cmphex(qtest_readl(qts, c + 0x494) & (1 << 11), ==, 1 << 11);

    /* mode registers: MR4 read, write done in INT_STATUS_1 */
    qtest_writel(qts, c + 0x280, 0x01010400);     /* go, cs 1, MR4 */
    g_assert_cmphex(qtest_readl(qts, c + 0x280), ==, 0x00010400);
    g_assert_cmphex(qtest_readl(qts, c + 0x284), ==, 0x103);
    g_assert_cmphex(qtest_readl(qts, c + 0x494) & (1 << 27), ==, 1 << 27);
    qtest_writel(qts, c + 0x27c, 0x02000000);
    /* bit 12: the OR of the other INT_STATUS bits (LPDDR4_INTR_LOR_BITS) */
    g_assert_cmphex(qtest_readl(qts, c + 0x498), ==, 0x1004);
    qtest_writel(qts, c + 0x4a0, 0x4);
    g_assert_cmphex(qtest_readl(qts, c + 0x498), ==, 0x1000);
    qtest_writel(qts, c + 0x49c, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + 0x498), ==, 0);

    /* CONTROLLER interrupt (GIC SPI 276): status & ~mask */
    qtest_writel(qts, c + 0x49c, 0xffffffff);
    qtest_writel(qts, c + 0x4a4, ~(1u << 10));
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 0)));
    qtest_writel(qts, c + 0x210, 0x01000000);     /* LP_DONE */
    g_assert_true(qtest_get_irq(qts, DDR_IRQ(2, 0)));
    qtest_writel(qts, c + 0x49c, 1 << 10);
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 0)));
    qtest_writel(qts, c + 0x4a4, 0xffffffff);

    /* V2A interrupt: raw W1TS, status, enable set/clear, W1TC */
    qtest_writel(qts, ss + 0xa0, 0x9);
    g_assert_cmphex(qtest_readl(qts, ss + 0xa0), ==, 0x9);
    g_assert_cmphex(qtest_readl(qts, ss + 0xa4), ==, 0);
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 6)));
    qtest_writel(qts, ss + 0xa8, 0x9);
    g_assert_cmphex(qtest_readl(qts, ss + 0xa4), ==, 0x9);
    g_assert_true(qtest_get_irq(qts, DDR_IRQ(2, 6)));   /* DRAM_ECC_CORR */
    g_assert_true(qtest_get_irq(qts, DDR_IRQ(2, 1)));   /* V2A_OTHER_ERR */
    qtest_writel(qts, ss + 0xac, 0x1);
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 1)));
    g_assert_cmphex(qtest_readl(qts, ss + 0xac), ==, 0x8);
    qtest_writel(qts, ss + 0xa4, 0x8);
    g_assert_cmphex(qtest_readl(qts, ss + 0xa0), ==, 0x1);
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 6)));
    qtest_writel(qts, ss + 0xac, 0x3f);
    g_assert_cmphex(qtest_readl(qts, ss + 0xa8), ==, 0);
    /* EDC counter: only a write of 0x1 clears */
    qtest_writel(qts, ss + 0x80, 0x2);
    g_assert_cmphex(qtest_readl(qts, ss + 0x80), ==, 0);
    /* ECC ranges are R/W, ECC_STR reset 0x7ffff (sheet fields) */
    g_assert_cmphex(qtest_readl(qts, ss + 0x130), ==, 0x7ffff);
    qtest_writel(qts, ss + 0x130, 0x800);
    g_assert_cmphex(qtest_readl(qts, ss + 0x130), ==, 0x800);
    /*
     * ECC_1B/2B_ERR_ADR_LOG (R/W1TC, sheet 79): only a write of 0x1 pops
     * or clears, other values have no effect; no error is ever logged,
     * so both read 0 with their masks whatever is written.
     */
    qtest_writel(qts, ss + 0x158, 0x1ffffffe);
    qtest_writel(qts, ss + 0x160, 0x1);
    g_assert_cmphex(qtest_readl(qts, ss + 0x158), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ss + 0x15c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ss + 0x160), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ss + 0x164), ==, 0);

    /* ECC aggregator: vector read done, status W1TS, enable pairs */
    qtest_writel(qts, e + 0x808, 0x8003);
    g_assert_cmphex(qtest_readl(qts, e + 0x808), ==, 0x01000003);
    qtest_writel(qts, e + 0x808, 0x3);
    g_assert_cmphex(qtest_readl(qts, e + 0x808), ==, 0x3);
    qtest_writel(qts, e + 0x840, 0x4);
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 12)));
    qtest_writel(qts, e + 0x880, 0x4);
    g_assert_cmphex(qtest_readl(qts, e + 0x8c0), ==, 0x4);
    g_assert_true(qtest_get_irq(qts, DDR_IRQ(2, 12)));  /* CFG corr */
    qtest_writel(qts, e + 0x8c0, 0x4);
    g_assert_cmphex(qtest_readl(qts, e + 0x880), ==, 0);
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 12)));
    g_assert_cmphex(qtest_readl(qts, e + 0x840), ==, 0x4);

    /* PLL_FREQ_CHANGE_REQ (output 3) while FSP_CLKCHNG_REQ is pending */
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 3)));
    qtest_writel(qts, c, 0xb01);
    g_assert_true(qtest_get_irq(qts, DDR_IRQ(2, 3)));
    qtest_writel(qts, LP4_ACK(2), 1);
    g_assert_false(qtest_get_irq(qts, DDR_IRQ(2, 3)));
    qtest_writel(qts, LP4_ACK(2), 0);
    g_assert_true(qtest_get_irq(qts, DDR_IRQ(2, 3)));

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, e + 0x840), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ss + 0x130), ==, 0x7ffff);
    qtest_quit(qts);
}

static void test_ddrss_fsp_chng(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_REQ(i)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_ACK(i)), ==, 0);
        qtest_writel(qts, LP4_CHNG_REQ(i), 0xfffffefe);  /* REQ_TYPE 2 */
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_REQ(i)), ==, 0x2);
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_ACK(i)), ==, 0);
        qtest_writel(qts, LP4_CHNG_REQ(i), 0x102);       /* REQ */
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_REQ(i)), ==, 0x102);
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_ACK(i)), ==, 0x80);
        qtest_writel(qts, LP4_CHNG_ACK(i), 0);           /* read only */
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_ACK(i)), ==, 0x80);
        qtest_writel(qts, LP4_CHNG_REQ(i), 0x2);         /* REQ dropped */
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_ACK(i)), ==, 0);
        /* the other controllers are untouched */
        g_assert_cmphex(qtest_readl(qts, LP4_CHNG_ACK((i + 1) % 4)), ==, 0);
        qtest_writel(qts, LP4_CHNG_REQ(i), 0);
        /* FSP_CLKCHNG_ACKn: one R/W bit */
        qtest_writel(qts, LP4_ACK(i), 0xfffffffe);
        g_assert_cmphex(qtest_readl(qts, LP4_ACK(i)), ==, 0);
    }
    /* reserved words read 0 */
    qtest_writel(qts, 0x00114040, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x00114040), ==, 0);
    qtest_quit(qts);
}

/*
 * The MCU R5's RAT, on its own view: the R5 (under TCG) programs region 0
 * as TI's R5 SPL does for errata i2437 (0xc0000000, 64 KB, to
 * 0x4d_2100_0000), writes 0xf00 to CC_CNTRL through it and reads it back,
 * reads the RAT's PID, disables the region and writes 0x1234 to
 * 0xc0000200 again, which then is DDR. Results at R5_RESULT.
 */
static void test_rat(void)
{
    static const uint32_t prog[] = {
        0xe3000000, 0xe34400f9,     /* r0 = 0x40f90000, the RAT */
        0xe3001000, 0xe34c1000,     /* r1 = 0xc0000000 */
        0xe5801024,                 /* BASE_0 = r1 */
        0xe3421100, 0xe5801028,     /* TRANS_L_0 = 0x21000000 */
        0xe300104d, 0xe580102c,     /* TRANS_U_0 = 0x4d */
        0xe3001010, 0xe3481000,     /* r1 = 0x80000010: enable, 64 KB */
        0xe5801020,                 /* CTRL_0 = r1 */
        0xe3002f00,                 /* r2 = 0xf00 */
        0xe3003200, 0xe34c3000,     /* r3 = 0xc0000200 */
        0xe5832000,                 /* [r3] = r2: CC_CNTRL */
        0xe5934000,                 /* r4 = [r3] */
        0xe3005100, 0xe34451c0,     /* r5 = R5_RESULT */
        0xe5854000,                 /* [r5] = r4 */
        0xe5906000, 0xe5856004,     /* [r5 + 4] = PID */
        0xe3001000, 0xe5801020,     /* CTRL_0 = 0 */
        0xe3017234, 0xe5837000,     /* [r3] = 0x1234: now DDR */
        0xe3008d0e, 0xe5858008,     /* [r5 + 8] = 0xd0e: done */
        0xeafffffe,                 /* b . */
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;

    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);

    g_assert_cmphex(qtest_readl(qts, CC_CFG), ==, 0x60020000);
    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_RESULT + 8) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 8), ==, 0xd0e);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT), ==, 0xf00);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4), ==, 0x66801100);
    g_assert_cmphex(qtest_readl(qts, CC_CFG + 0x200), ==, 0xf00);
    g_assert_cmphex(qtest_readl(qts, 0xc0000200), ==, 0x1234);
    /* CC_CNTRL keeps only its writable bits */
    qtest_writel(qts, CC_CFG + 0x200, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, CC_CFG + 0x200), ==, 0x00ff0f03);
    qtest_quit(qts);
}

/*
 * The MCU R5's VIM (TRM SPRUJ52E 6.3.3: MCU_R5FSS_VIC_CFG at 0x40f80000,
 * private to the core) and its MPIDR, from which TI's PDK startup takes
 * the VIM base (cluster 0: 0x40f80000). R5 code: the register file's
 * read-backs, then a software interrupt (RAW W1S) taken through IRQVEC
 * and ended by a write to it. IRQs stay masked in CPSR.
 */
#define A_MOVW(rd, v)       (0xe3000000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_MOVT(rd, v)       (0xe3400000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_LDR(rt, rn, off)  (0xe5900000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_STR(rt, rn, off)  (0xe5800000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_MRC_MPIDR_R3      0xee103fb0
#define A_B_SELF            0xeafffffe
#define VIM_CHECK(rd, off, i) A_LDR(3, rd, off), A_STR(3, 5, 4 * (i))

/*
 * An R5 STRD to LOCKn_KICK0/KICK1 (TI's SDL pok_app: "strd r1, r2,
 * [r0]" from SDL examples/pok/main.c l.194, TI ARM CLANG) is one 64-bit
 * store in QEMU (here in A32, where Rt must be even: r2, r3); the
 * CTRL_MMR took at most 4 bytes and the R5 got a data
 * abort. Now it is two 32-bit writes, KICK0 first, and unlocks the
 * partition; LDRD reads both back. WKUP partition 6 (LOCK6_KICK0 at
 * 0x43019008), locked first by a plain store of 0 to KICK0.
 */
#define A_STRD_R2_R0        0xe1c020f0      /* strd r2, r3, [r0] */
#define A_LDRD_R4_R0        0xe1c040d0      /* ldrd r4, r5, [r0] */

static void kick_strd_at(uint32_t kick0)
{
    const uint32_t prog[] = {
        A_MOVW(0, (kick0 & 0xffff)), A_MOVT(0, (kick0 >> 16)),
        A_MOVW(2, 0x3490), A_MOVT(2, 0x68ef),
        A_MOVW(3, 0xbc5a), A_MOVT(3, 0xd172),
        A_MOVW(6, (R5_RESULT & 0xffff)), A_MOVT(6, (R5_RESULT >> 16)),
        A_MOVW(7, 0), A_STR(7, 0, 0),           /* KICK0 = 0: locked */
        A_LDR(7, 0, 0), A_STR(7, 6, 12),
        A_STRD_R2_R0,
        A_LDRD_R4_R0,
        A_STR(4, 6, 0), A_STR(5, 6, 4),
        A_MOVW(3, 0xd0e), A_STR(3, 6, 8),
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;

    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,tiboot3=%s,ctrlmmr-lock=on "
                      "-accel tcg", path);
    unlink(path);

    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_RESULT + 8) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 8), ==, 0xd0e);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 12) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT), ==, 0x68ef3491);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4), ==, 0xd172bc5a);
    g_assert_cmphex(qtest_readl(qts, kick0) & 1, ==, 1);
    qtest_quit(qts);
}

static void test_kick_strd(void)
{
    kick_strd_at(0x43019008);
}

/*
 * The same STRD to a PLL's LOCKKEY0/LOCKKEY1 (MCU PLL0 of MCU PLL_CFG,
 * KEY0 at 0x40d00010): the PLL block took at most 4 bytes and the R5 got
 * a data abort; now two 32-bit writes, KEY0 first, unlocking the PLL.
 */
static void test_pll_kick_strd(void)
{
    kick_strd_at(0x40d00010);
}

static void test_vim(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MOVW(0, 0x0000), A_MOVT(0, 0x40f8),   /* r0 = VIM */
        A_MOVW(1, 0x1000), A_MOVT(1, 0x40f8),   /* r1 = PRI_INT_0 */
        A_MOVW(2, 0x2000), A_MOVT(2, 0x40f8),   /* r2 = VEC_INT_0 */
        A_MRC_MPIDR_R3, A_STR(3, 5, 0),         /* [0] MPIDR */
        VIM_CHECK(0, 0x000, 1),                 /* [1] PID */
        VIM_CHECK(0, 0x004, 2),                 /* [2] INFO */
        VIM_CHECK(1, 0x018, 3),                 /* [3] PRI_INT_6 reset */
        A_MOVW(3, 0xfff3), A_STR(3, 1, 0x014),  /* PRI_INT_5 = 0xfff3 */
        VIM_CHECK(1, 0x014, 4),                 /* [4] PRI_INT_5 */
        A_MOVW(3, 0x5677), A_MOVT(3, 0x1234), A_STR(3, 2, 0x014),
        VIM_CHECK(2, 0x014, 5),                 /* [5] VEC_INT_5 */
        A_MOVW(3, 0x20), A_STR(3, 0, 0x408),    /* INTR_EN_SET_0: 5 */
        A_STR(3, 0, 0x400),                     /* RAW_0: set 5 */
        VIM_CHECK(0, 0x008, 6),                 /* [6] PRIIRQ */
        VIM_CHECK(0, 0x410, 7),                 /* [7] IRQSTS_0 */
        VIM_CHECK(0, 0x010, 8),                 /* [8] IRQGSTS */
        VIM_CHECK(0, 0x018, 9),                 /* [9] IRQVEC: acks */
        VIM_CHECK(0, 0x020, 10),                 /* [10] ACTIRQ */
        VIM_CHECK(0, 0x008, 11),                 /* [11] PRIIRQ, masked */
        A_MOVW(3, 0x20), A_STR(3, 0, 0x404),    /* STS_0: clear 5 */
        A_STR(3, 0, 0x018),                     /* IRQVEC: end */
        VIM_CHECK(0, 0x020, 12),                 /* [12] ACTIRQ */
        VIM_CHECK(0, 0x400, 13),                 /* [13] RAW_0 */
        VIM_CHECK(0, 0x40c, 14),                 /* [14] INTR_EN_CLR_0 */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x3c),    /* [15] done */
        A_B_SELF,
    };
    static const uint32_t expect[] = {
        0, 0x60900001, 0x200, 0xf, 0x3, 0x12345674, 0x80030005, 0x20,
        0x1, 0x12345674, 0x80030005, 0, 0, 0, 0x20,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;

    g_assert_cmpuint(sizeof(prog), <=, R5_RESULT - SBL_ADDR);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);

    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_RESULT + 0x3c) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 0x3c), ==, 0xd0e);
    /* MPIDR: Aff1 (cluster) 0 and Aff0 (core) 0; bits 31:30 as QEMU sets */
    g_assert_cmphex(qtest_readl(qts, R5_RESULT) & 0xffff, ==, expect[0]);
    for (size_t i = 1; i < ARRAY_SIZE(expect); i++) {
        g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4 * i), ==, expect[i]);
    }
    /* the VIM is private to the R5: the SoC side sees nothing of it */
    g_assert_cmphex(qtest_readl(qts, 0x40f80004), !=, 0x200);
    qtest_quit(qts);
}

/*
 * MCU_CTRL_MMR0 IPC_SET0/1 as the MCU R5F core 0 sees them (TRM SPRUJ52E
 * 5.1.2.6 Table 5-6; appendix sheet 2: MCU_CTRL_MMR0_IPC_SET0/1 to both
 * MCU cores' INTR_IN 44/45): the core writes IPC_SETx and reads its own
 * VIM's RAW_1 (inputs 32-63). The line is a level, high from IPC_SETx[0]
 * to IPC_CLRx[0]; the VIM latches it, a clear of STS while high latches
 * again. IPC_SETx[0] reads 0, IPC_CLRx[0] the state, the source bits a
 * set/clear pair. Partition 0 stays locked (no kick: KICK0 bit 0 reads
 * 0): the IPC registers are not write protected (5.1.2.6 Note). IPC_SET8
 * (to WKUP_TIFS0/HSM0, no VIM input) sets its bit and no VIM input.
 * Results at R5_RESULT.
 */
static void test_ipc_vim(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MOVW(0, 0x0000), A_MOVT(0, 0x40f8),   /* r0 = VIM */
        A_MOVW(1, 0x0000), A_MOVT(1, 0x40f0),   /* r1 = MCU_CTRL_MMR0 */
        A_MOVW(2, 0x1000), A_MOVT(2, 0x40f0),   /* r2 = + 0x1000 */
        A_MOVW(4, 1),
        VIM_CHECK(2, 0x008, 0),                 /* [0] LOCK0_KICK0 */
        VIM_CHECK(0, 0x420, 1),                 /* [1] RAW_1 */
        A_STR(4, 1, 0x100),                     /* IPC_SET0 = 1 */
        VIM_CHECK(0, 0x420, 2),                 /* [2] RAW_1: 44 */
        VIM_CHECK(1, 0x100, 3),                 /* [3] IPC_SET0 */
        VIM_CHECK(1, 0x180, 4),                 /* [4] IPC_CLR0 */
        A_MOVW(3, 0x1000), A_STR(3, 0, 0x424),  /* STS_1: clear 44 */
        VIM_CHECK(0, 0x420, 5),                 /* [5] RAW_1: again */
        A_STR(4, 1, 0x180),                     /* IPC_CLR0 = 1 */
        VIM_CHECK(0, 0x420, 6),                 /* [6] RAW_1: kept */
        A_MOVW(3, 0x1000), A_STR(3, 0, 0x424),  /* STS_1: clear 44 */
        VIM_CHECK(0, 0x420, 7),                 /* [7] RAW_1 */
        A_MOVW(3, 0x31), A_STR(3, 1, 0x104),    /* IPC_SET1: src 4, 5 */
        VIM_CHECK(0, 0x420, 8),                 /* [8] RAW_1: 45 */
        VIM_CHECK(1, 0x104, 9),                 /* [9] IPC_SET1 */
        VIM_CHECK(1, 0x184, 10),                /* [10] IPC_CLR1 */
        A_MOVW(3, 0x21), A_STR(3, 1, 0x184),    /* IPC_CLR1: 0, src 5 */
        VIM_CHECK(1, 0x104, 11),                /* [11] IPC_SET1 */
        A_MOVW(3, 0x2000), A_STR(3, 0, 0x424),  /* STS_1: clear 45 */
        VIM_CHECK(0, 0x420, 12),                /* [12] RAW_1 */
        A_STR(4, 1, 0x120),                     /* IPC_SET8 = 1 */
        VIM_CHECK(1, 0x1a0, 13),                /* [13] IPC_CLR8 */
        VIM_CHECK(0, 0x420, 14),                /* [14] RAW_1 */
        VIM_CHECK(2, 0x008, 15),                /* [15] LOCK0_KICK0 */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x40),    /* [16] done */
        A_B_SELF,
    };
    static const uint32_t expect[] = {
        0, 0, 0x1000, 0, 1, 0x1000, 0x1000, 0, 0x2000, 0x30, 0x31, 0x10,
        0, 1, 0, 0,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;

    g_assert_cmpuint(sizeof(prog), <=, R5_RESULT - SBL_ADDR);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,tiboot3=%s -accel tcg", path);
    unlink(path);

    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_RESULT + 0x40) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 0x40), ==, 0xd0e);
    for (size_t i = 0; i < ARRAY_SIZE(expect); i++) {
        g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4 * i), ==, expect[i]);
    }
    /* the SoC side sees the same registers */
    g_assert_cmphex(qtest_readl(qts, 0x40f00104), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, 0x40f001a0), ==, 1);
    qtest_quit(qts);
}

/*
 * A72 core 0 started through the MAIN PSC, as TI's R5 SPL does it (U-Boot
 * 11.02.18 ti_k3_arm64_rproc.c k3_arm64_load()/start(): PROC_REQUEST,
 * SET_CONFIG of the boot vector, power_domain_on() of device 202, then
 * PROC_RELEASE; dev-data.c: device 202 is psc 2 (0x00400000) LPSC 80 in
 * domain 15, which depends on LPSC 78 and domain 14). The PSC writes are
 * ti-power-domain.c's ti_lpsc_transition(): read-modify-write of the
 * state bits only, so MDCTL.LRSTZ keeps its reset value 0.
 */
#define MAIN_PSC            0x00400000ULL
#define PSC_PTCMD           (MAIN_PSC + 0x120)
#define PSC_PTSTAT          (MAIN_PSC + 0x128)
#define PSC_PDCTL(d)        (MAIN_PSC + 0x300 + (d) * 4)
#define PSC_MDSTAT(m)       (MAIN_PSC + 0x800 + (m) * 4)
#define PSC_MDCTL(m)        (MAIN_PSC + 0xa00 + (m) * 4)
#define PD_A72_CLUSTER0     14
#define PD_A72_0            15
#define LPSC_A72_CLUSTER0   78
#define LPSC_A72_0          80

#define TISCI_PROC_REQUEST  0xc000
#define TISCI_PROC_RELEASE  0xc001
#define TISCI_SET_CONFIG    0xc100
#define TISCI_GET_STATUS    0xc400
#define PROC_A72_0          0x20
#define PROC_ST_WFI         0x02

#define A72_VEC1            0x70000000ULL
#define A72_VEC2            0x70010000ULL
#define A72_MARKER          20

/* One TISCI request from host 4 on MCU thread 8; returns the answer. */
static void r5spl_sci(QTestState *qts, uint16_t type, const uint8_t *pl,
                      size_t len, uint8_t ans[MSG_WORDS * 4])
{
    static uint8_t seq;
    uint8_t m[MSG_WORDS * 4] = { 0 };
    int i;

    seq++;
    /* m[0..3]: the secure header, 0. */
    stl_le_p(&m[4], type | HOST_R5SPL << 16 | (uint32_t)seq << 24);
    stl_le_p(&m[8], TISCI_FLAG_AOP);
    memcpy(&m[12], pl, len);
    for (i = 0; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(R5SPL_TX) + 4 + 4 * i,
                     ldl_le_p(&m[4 * i]));
    }
    for (i = 0; i < 500 && !(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff);
         i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 1);
    for (i = 0; i < MSG_WORDS; i++) {
        stl_le_p(&ans[4 * i],
                 qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&ans[4]), ==, type);
    g_assert_cmpuint(ans[7], ==, seq);
    g_assert_cmphex(ldl_le_p(&ans[8]) & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
}

static void r5spl_proc_id(QTestState *qts, uint16_t type, uint8_t id)
{
    uint8_t pl[1] = { id }, ans[MSG_WORDS * 4];

    r5spl_sci(qts, type, pl, sizeof(pl), ans);
}

static void r5spl_proc(QTestState *qts, uint16_t type)
{
    uint8_t pl[1] = { PROC_A72_0 }, ans[MSG_WORDS * 4];

    r5spl_sci(qts, type, pl, sizeof(pl), ans);
}

static void r5spl_set_config_id(QTestState *qts, uint8_t id, uint64_t bv)
{
    uint8_t pl[17] = { id }, ans[MSG_WORDS * 4];

    stl_le_p(&pl[1], (uint32_t)bv);
    stl_le_p(&pl[5], bv >> 32);
    r5spl_sci(qts, TISCI_SET_CONFIG, pl, sizeof(pl), ans);
}

static void r5spl_set_config(QTestState *qts, uint64_t bv)
{
    uint8_t pl[17] = { PROC_A72_0 }, ans[MSG_WORDS * 4];

    stl_le_p(&pl[1], (uint32_t)bv);
    stl_le_p(&pl[5], bv >> 32);
    r5spl_sci(qts, TISCI_SET_CONFIG, pl, sizeof(pl), ans);
}

/* GET_STATUS's status flags (byte 17 of the payload). */
static uint32_t r5spl_status(QTestState *qts)
{
    uint8_t pl[1] = { PROC_A72_0 }, ans[MSG_WORDS * 4];

    r5spl_sci(qts, TISCI_GET_STATUS, pl, sizeof(pl), ans);
    g_assert_cmpuint(ans[12], ==, PROC_A72_0);
    return ldl_le_p(&ans[12 + 17]);
}

/* ti_pd_transition() and ti_pd_wait(): GO, PTSTAT polled clear. */
static void psc_go(QTestState *qts, unsigned pd)
{
    /* PTCMD/PTSTAT for domains 0-31, PTCMD_H/PTSTAT_H for 32-42 */
    qtest_writel(qts, PSC_PTCMD + 4 * (pd / 32), 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(qts, PSC_PTSTAT + 4 * (pd / 32)) &
                    (1u << (pd % 32)), ==, 0);
}

static void psc_pdctl(QTestState *qts, unsigned pd, uint32_t state)
{
    uint32_t v = qtest_readl(qts, PSC_PDCTL(pd));

    qtest_writel(qts, PSC_PDCTL(pd), (v & ~1u) | state);
}

/* The MDCTL write, GO of its domain, and ti_lpsc_wait() (busy 5:4). */
static void psc_mdctl(QTestState *qts, unsigned lpsc, unsigned pd,
                      uint32_t state)
{
    uint32_t v = qtest_readl(qts, PSC_MDCTL(lpsc));

    qtest_writel(qts, PSC_MDCTL(lpsc), (v & ~0x3fu) | state);
    psc_go(qts, pd);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(lpsc)) & 0x30, ==, 0);
}

/* adr x0, marker; movz w1, #val; str w1, [x0]; wfi; b .-4; marker: 0 */
static void a72_code(QTestState *qts, uint64_t at, uint16_t val)
{
    qtest_writel(qts, at + 0, 0x100000a0);
    qtest_writel(qts, at + 4, 0x52800001 | ((uint32_t)val << 5));
    qtest_writel(qts, at + 8, 0xb9000001);
    qtest_writel(qts, at + 12, 0xd503207f);
    qtest_writel(qts, at + 16, 0x17ffffff);
    qtest_writel(qts, at + A72_MARKER, 0);
}

/* Polls for 5 s, or 0.5 s where the marker must stay unwritten. */
static bool a72_marker(QTestState *qts, uint64_t at, uint32_t val,
                       int polls)
{
    for (int i = 0; i < polls; i++) {
        if (qtest_readl(qts, at + A72_MARKER) == val) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static void test_a72_lpsc(void)
{
    static const uint8_t sbl[8] = { 0xfe, 0xff, 0xff, 0xea,     /* b . */
                                    0x11, 0x22, 0x33, 0x44 };
    g_autofree char *path = write_tiboot3(sbl, sizeof(sbl));
    QTestState *qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s "
                                  "-accel tcg", path);

    unlink(path);
    a72_code(qts, A72_VEC1, 0x1234);
    a72_code(qts, A72_VEC2, 0x5678);

    /* Reset values (workbook, MAIN PSC sheet): MDCTL and MDSTAT 0. */
    g_assert_cmphex(qtest_readl(qts, PSC_MDCTL(LPSC_A72_0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(LPSC_A72_0)), ==, 0);

    r5spl_proc(qts, TISCI_PROC_REQUEST);
    r5spl_set_config(qts, A72_VEC1);

    /* Requested and configured, LPSC 80 still off: the core is off. */
    g_assert_false(a72_marker(qts, A72_VEC1, 0x1234, 50));
    g_assert_cmphex(r5spl_status(qts) & PROC_ST_WFI, ==, PROC_ST_WFI);

    /*
     * ti_lpsc_transition(80, ENABLE): its depend, LPSC 78 (domain 14),
     * first; then domain 15 (its depend 14 already on: GO only), LPSC 80.
     */
    psc_pdctl(qts, PD_A72_CLUSTER0, 1);
    psc_mdctl(qts, LPSC_A72_CLUSTER0, PD_A72_CLUSTER0, 3);
    g_assert_false(a72_marker(qts, A72_VEC1, 0x1234, 50));
    psc_go(qts, PD_A72_CLUSTER0);
    psc_pdctl(qts, PD_A72_0, 1);
    psc_mdctl(qts, LPSC_A72_0, PD_A72_0, 3);
    /* ENABLE, MCKOUT, MRSTZ, MRSTDONE, LRSTDONE; LRSTZ stays 0. */
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(LPSC_A72_0)), ==, 0x1e03);
    g_assert_cmphex(qtest_readl(qts, PSC_MDCTL(LPSC_A72_0)), ==, 3);

    /* The core runs from the boot vector and sits in WFI. */
    g_assert_true(a72_marker(qts, A72_VEC1, 0x1234, 500));
    r5spl_proc(qts, TISCI_PROC_RELEASE);

    /*
     * ti_lpsc_transition(80, SWRSTDISABLE): LPSC 78 off first (domain 14
     * still used by 15), then domains 15 and 14 off, then LPSC 80. In the
     * model LPSC 80 leaving ENABLE is SET_DEVICE AUTO_OFF of device 202:
     * the core is stopped once in WFI, and a later ENABLE starts it again
     * at the boot vector then set (here a second one).
     */
    psc_mdctl(qts, LPSC_A72_CLUSTER0, PD_A72_CLUSTER0, 0);
    psc_pdctl(qts, PD_A72_0, 0);
    psc_go(qts, PD_A72_0);
    psc_pdctl(qts, PD_A72_CLUSTER0, 0);
    psc_go(qts, PD_A72_CLUSTER0);
    psc_mdctl(qts, LPSC_A72_0, PD_A72_0, 0);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(LPSC_A72_0)), ==, 0xa00);

    r5spl_proc(qts, TISCI_PROC_REQUEST);
    r5spl_set_config(qts, A72_VEC2);
    g_assert_false(a72_marker(qts, A72_VEC2, 0x5678, 50));
    psc_pdctl(qts, PD_A72_CLUSTER0, 1);
    psc_mdctl(qts, LPSC_A72_CLUSTER0, PD_A72_CLUSTER0, 3);
    psc_go(qts, PD_A72_CLUSTER0);
    psc_pdctl(qts, PD_A72_0, 1);
    psc_mdctl(qts, LPSC_A72_0, PD_A72_0, 3);
    g_assert_true(a72_marker(qts, A72_VEC2, 0x5678, 500));
    qtest_quit(qts);
}

/*
 * The other seven A72 cores the same way, as TI's PDK SBL starts them
 * with its own PM code (sbl_boot_test_all_cores: TISCI PROC_REQUEST and
 * SET_CONFIG of processors 0x21-0x27, then each core's device on through
 * PSC0, no TISCI SET_DEVICE). The LPSCs and domains of devices 203-209
 * (TRM SPRUJ52E Table 5-11, ti-dmsc-j784s4-psc.c): A72SS0 cores 1-3 81,
 * 108, 109 (domains 16, 30, 31); A72SS1 (LPSC 82, domain 17) cores 0-3
 * 84, 85, 110, 111 (domains 18, 19, 32, 33).
 */
static void test_a72_lpsc_secondary(void)
{
    static const uint8_t sbl[8] = { 0xfe, 0xff, 0xff, 0xea,     /* b . */
                                    0x11, 0x22, 0x33, 0x44 };
    static const struct {
        uint8_t proc, lpsc, pd;
    } core[] = {
        { 0x21, 81, 16 }, { 0x22, 108, 30 }, { 0x23, 109, 31 },
        { 0x24, 84, 18 }, { 0x25, 85, 19 }, { 0x26, 110, 32 },
        { 0x27, 111, 33 },
    };
    g_autofree char *path = write_tiboot3(sbl, sizeof(sbl));
    QTestState *qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,"
                                  "tiboot3=%s -accel tcg", path);

    unlink(path);
    psc_pdctl(qts, PD_A72_CLUSTER0, 1);
    psc_mdctl(qts, LPSC_A72_CLUSTER0, PD_A72_CLUSTER0, 3);
    psc_pdctl(qts, 17, 1);
    psc_mdctl(qts, 82, 17, 3);
    for (int i = 0; i < ARRAY_SIZE(core); i++) {
        uint64_t vec = A72_VEC2 + 0x100 * (i + 1);

        a72_code(qts, vec, 0x1000 + i);
        r5spl_proc_id(qts, TISCI_PROC_REQUEST, core[i].proc);
        r5spl_set_config_id(qts, core[i].proc, vec);
        g_assert_false(a72_marker(qts, vec, 0x1000 + i, 20));
        psc_pdctl(qts, core[i].pd, 1);
        psc_mdctl(qts, core[i].lpsc, core[i].pd, 3);
        g_assert_true(a72_marker(qts, vec, 0x1000 + i, 500));
        r5spl_proc_id(qts, TISCI_PROC_RELEASE, core[i].proc);
    }
    qtest_quit(qts);
}

/*
 * PSC0 written while the machine resets (QEMU's -device loader, as
 * tools/ti-rtos-qemu-args.txt does for TI's sdl_rti_test, whose MAIN RTIs
 * share the A72 cores' LPSCs, TRM SPRUJ52E Table 5-11): domains 14 and 15
 * NEXT on, LPSC 78 and 80 Enable, one GO. The core starts once the reset
 * is over, at boot vector 0 (PSRAM2KECC0_RAM), as for the same writes
 * after reset (/j784s4-r5spl/a72-lpsc), and LPSC 80 stays in Enable;
 * before, the edge was dropped and the DMSC's first PSC sync put it back
 * to SwRstDisable. Code at 0: adr x0, #20; mov w1, #0x4321; str w1, [x0];
 * wfi; b .-4; the marker word at 0x14.
 */
static void test_a72_lpsc_reset_write(void)
{
    static const uint8_t sbl[8] = { 0xfe, 0xff, 0xff, 0xea,     /* b . */
                                    0x11, 0x22, 0x33, 0x44 };
    g_autofree char *path = write_tiboot3(sbl, sizeof(sbl));
    QTestState *qts = qtest_initf(
        "-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg "
        "-device loader,addr=0x0,data=0x52886421100000a0,data-len=8,cpu-num=0 "
        "-device loader,addr=0x8,data=0xd503207fb9000001,data-len=8,cpu-num=0 "
        "-device loader,addr=0x10,data=0x17ffffff,data-len=8,cpu-num=0 "
        "-device loader,addr=0x400338,data=0x1,data-len=4,cpu-num=0 "
        "-device loader,addr=0x40033c,data=0x1,data-len=4,cpu-num=0 "
        "-device loader,addr=0x400b38,data=0x3,data-len=4,cpu-num=0 "
        "-device loader,addr=0x400b40,data=0x3,data-len=4,cpu-num=0 "
        "-device loader,addr=0x400120,data=0xc000,data-len=4,cpu-num=0",
        path);

    unlink(path);
    g_assert_true(a72_marker(qts, 0, 0x4321, 500));
    g_usleep(100 * 1000);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(LPSC_A72_0)) & 0x1f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(LPSC_A72_CLUSTER0)) & 0x1f,
                    ==, 3);
    qtest_quit(qts);
}

/*
 * The RAT's register fields (TRM SPRUJ52E 6.3.4, Tables 6-80 to 6-112),
 * from the MCU R5 under TCG: reserved bits of CTRL_1 and TRANS_U_1 read
 * 0, the registers from 0x804 keep only their fields, the logging
 * HEADER/DATA read 0, PEND and ENABLE are W1S/W1C pairs that both read
 * the bit, CONFIG reads 0x300210. Results at R5_RESULT.
 */
#define A_MVN_R1_0          0xe3e01000
#define RAT_RD(off, i)      A_LDR(3, 0, off), A_STR(3, 5, 4 * (i))
#define RAT_WR(rs, off)     A_STR(rs, 0, off)

static void test_rat_regs(void)
{
    static const uint32_t prog[] = {
        A_MOVW(0, 0x0000), A_MOVT(0, 0x40f9),   /* r0 = the RAT */
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MVN_R1_0,                             /* r1 = ~0 */
        A_MOVW(2, 0xffff), A_MOVT(2, 0x7fff),   /* r2 = ~0 but EN */
        RAT_WR(2, 0x030), RAT_RD(0x030, 0),     /* CTRL_1 */
        RAT_WR(1, 0x03c), RAT_RD(0x03c, 1),     /* TRANS_U_1 */
        RAT_WR(1, 0x804), RAT_RD(0x804, 2),     /* DESTINATION_ID */
        RAT_WR(1, 0x820), RAT_RD(0x820, 3),     /* LOGGING_CONTROL */
        RAT_WR(1, 0x824), RAT_RD(0x824, 4),     /* HEADER0 (RO) */
        RAT_WR(1, 0x840), RAT_RD(0x844, 5),     /* PEND_SET */
        RAT_WR(1, 0x844), RAT_RD(0x840, 6),     /* PEND_CLEAR */
        RAT_WR(1, 0x848), RAT_RD(0x84c, 7),     /* ENABLE_SET */
        RAT_WR(1, 0x84c), RAT_RD(0x848, 8),     /* ENABLE_CLEAR */
        RAT_WR(1, 0x850), RAT_RD(0x850, 9),     /* EOI_REG */
        RAT_RD(0x004, 10),                      /* CONFIG */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x40),    /* done */
        A_B_SELF,
    };
    static const uint32_t want[] = {
        0x3f, 0xffff, 0xff, 0x3, 0, 1, 0, 1, 0, 0xffff, 0x300210,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;

    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);
    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_RESULT + 0x40) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 0x40), ==, 0xd0e);
    for (size_t i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4 * i), ==, want[i]);
    }
    qtest_quit(qts);
}

/*
 * VIM INTTYPE is storage only (TRM SPRUJ52E Table 6-67: "only
 * informational ... no effect on how the VIM hardware functions"): an
 * input typed pulse that is still high when software clears its status
 * is latched again, as a level-typed one is (6.3.2.6.9.1 step 3b). The
 * R5 waits on a flag word between the steps; the qtest drives input 7.
 */
#define A_CMP_R3(v)         (0xe3530000 | (v))
#define A_BNE_BACK3         0x1afffffc  /* to the LDR two before */
#define VIM_WAIT(v)         A_LDR(3, 5, 0x7c), A_CMP_R3(v), A_BNE_BACK3
#define VIM_PATH            "/machine/soc/mcu-r5f0-vim"

static void vim_flag(QTestState *qts, uint32_t want_done, uint32_t flag)
{
    gint64 end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;

    while (qtest_readl(qts, R5_RESULT + 0x3c) != want_done &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 0x3c), ==, want_done);
    qtest_writel(qts, R5_RESULT + 0x7c, flag);
}

static void test_vim_inttype(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MOVW(0, 0x0000), A_MOVT(0, 0x40f8),   /* r0 = VIM */
        A_MOVW(3, 0x80), A_STR(3, 0, 0x41c),    /* INTTYPE_0: 7 pulse */
        VIM_CHECK(0, 0x41c, 0),                 /* [0] INTTYPE_0 */
        A_MOVW(3, 1), A_STR(3, 5, 0x3c),        /* step 1 */
        VIM_WAIT(1),                            /* input 7 high */
        VIM_CHECK(0, 0x400, 1),                 /* [1] RAW_0 */
        A_MOVW(3, 0x80), A_STR(3, 0, 0x404),    /* STS_0: clear 7 */
        VIM_CHECK(0, 0x400, 2),                 /* [2] RAW_0, again */
        A_MOVW(3, 0), A_STR(3, 0, 0x41c),       /* INTTYPE_0: 7 level */
        A_MOVW(3, 0x80), A_STR(3, 0, 0x404),    /* STS_0: clear 7 */
        VIM_CHECK(0, 0x400, 3),                 /* [3] RAW_0, again */
        A_MOVW(3, 2), A_STR(3, 5, 0x3c),        /* step 2 */
        VIM_WAIT(2),                            /* input 7 low */
        VIM_CHECK(0, 0x400, 4),                 /* [4] RAW_0, kept */
        A_MOVW(3, 0x80), A_STR(3, 0, 0x404),    /* STS_0: clear 7 */
        VIM_CHECK(0, 0x400, 5),                 /* [5] RAW_0 */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x3c),    /* done */
        A_B_SELF,
    };
    static const uint32_t want[] = { 0x80, 0x80, 0x80, 0x80, 0x80, 0 };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;

    g_assert_cmpuint(sizeof(prog), <=, R5_RESULT - SBL_ADDR);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);
    vim_flag(qts, 1, 0);
    qtest_set_irq_in(qts, VIM_PATH, NULL, 7, 1);
    qtest_writel(qts, R5_RESULT + 0x7c, 1);
    vim_flag(qts, 2, 0);
    qtest_set_irq_in(qts, VIM_PATH, NULL, 7, 0);
    qtest_writel(qts, R5_RESULT + 0x7c, 2);
    vim_flag(qts, 0xd0e, 0);
    for (size_t i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4 * i), ==, want[i]);
    }
    qtest_quit(qts);
}

/*
 * The R5's CP15 TCM region registers (TRM SPRUJ52E 6.3.2.3, 6.3 l.414-430):
 * reset ENABLE 1 (INITRAMA/INITRAMB), ATCM at 0 and BTCM at 0x41010000
 * (LOCZRAMA 1), size 32 KB (b00110 in [6:2]); a new base moves the TCM in
 * the R5's view only, ENABLE 0 takes it out of the view, the SoC windows
 * (0x41000000, 0x41010000) stay. A base not aligned to the 32 KB is held
 * as written and placed aligned (ARM DDI 0460D Table 4-43: bits
 * [(log2(RAMSize)-1):12] ignored): the store at 0x70000000 is in the BTCM.
 */
#define A_MRC_ATCM_R3       0xee193f31
#define A_MRC_BTCM_R3       0xee193f11
#define A_MCR_ATCM_R3       0xee093f31
#define A_MCR_BTCM_R3       0xee093f11
#define TCM_MSMC            0x70000000u

static void test_tcm_region(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MOVW(1, 0x0000), A_MOVT(1, 0x7000),   /* r1 = MSMC */
        A_MRC_ATCM_R3, A_STR(3, 5, 0),          /* [0] ATCM reset */
        A_MRC_BTCM_R3, A_STR(3, 5, 4),          /* [1] BTCM reset */
        A_MOVW(3, 0x4fff), A_MOVT(3, 0x7000),   /* 0x70004: [14:12] ignored */
        A_MCR_BTCM_R3, A_MRC_BTCM_R3, A_STR(3, 5, 8),   /* [2] BTCM */
        A_MOVW(4, 0xc0de), A_MOVT(4, 0x0b7),
        A_STR(4, 1, 0),                         /* into the BTCM */
        A_MOVW(3, 0x0000), A_MOVT(3, 0x7000),   /* off, at 0x70000000 */
        A_MCR_ATCM_R3, A_MRC_ATCM_R3, A_STR(3, 5, 12),  /* [3] ATCM */
        A_MOVW(3, 0x0001), A_MOVT(3, 0x4101),   /* BTCM back */
        A_MCR_BTCM_R3, A_MRC_BTCM_R3, A_STR(3, 5, 16),  /* [4] BTCM */
        A_MOVW(4, 0xfeed), A_STR(4, 1, 8),      /* into the MSMC */
        A_MOVW(3, 0x0001), A_MOVT(3, 0x0000),   /* ATCM back */
        A_MCR_ATCM_R3, A_MRC_ATCM_R3, A_STR(3, 5, 20),  /* [5] ATCM */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x3c),    /* done */
        A_B_SELF,
    };
    static const uint32_t want[] = {
        0x00000019, 0x41010019, 0x70004019, 0x70000018, 0x41010019,
        0x00000019,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;

    g_assert_cmpuint(sizeof(prog), <=, R5_RESULT - SBL_ADDR);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);
    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_RESULT + 0x3c) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 0x3c), ==, 0xd0e);
    for (size_t i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4 * i), ==, want[i]);
    }
    /* the store at the moved BTCM is in the BTCM's SoC window */
    g_assert_cmphex(qtest_readl(qts, 0x41010000), ==, 0x0b7c0de);
    g_assert_cmphex(qtest_readl(qts, TCM_MSMC), !=, 0x0b7c0de);
    /* the store with ATCM off at 0x70000000 went to the MSMC */
    g_assert_cmphex(qtest_readl(qts, TCM_MSMC + 8), ==, 0xfeed);
    g_assert_cmphex(qtest_readl(qts, 0x41000008), !=, 0xfeed);
    qtest_quit(qts);
}

/*
 * RAT boundary crossing exception (TRM SPRUJ52E 6.3.2.7.3, 6.3.4.8-19):
 * region 1 is 4 bytes at RX_D, region 2 1 byte at RX_D + 0x10. An STR
 * inside region 1 is not logged; an STRD (8 bytes) from it is: HEADER0
 * TYPE_F 4, SRC_ID 2 (MCU CPU0, Table 6-16), DEST_ID; HEADER1 CODE 1;
 * DATA0 the address; DATA3 BYTECNT 8 (its read releases the log).
 * Pending with ENABLE raises the EXP_INTR at VIM input 146; a crossing
 * while one is pending is not logged; DISABLE_INTR masks the interrupt,
 * DISABLE_F stops logging. Every crossing is annulled (TRM 8.4.1.1):
 * region 1's translation keeps the STR's 11111111h, not the STRD's
 * words, and the STRHs leave region 2's 0. Results at RX_RES.
 */
#define RX_RES              0x41c08000
#define RX_D                0x41c09000
#define RX_T                0x41c09100
#define A_STRD_R6_R1        0xe1c160f0          /* strd r6, r7, [r1] */
#define A_STRH_R6_R1_10     0xe1c161b0          /* strh r6, [r1, #0x10] */
#define RX_RD(rn, off, i)   A_LDR(3, rn, off), A_STR(3, 5, 4 * (i))
#define RX_SET(off, v)      A_MOVW(3, (v) & 0xffff), A_MOVT(3, (v) >> 16), \
                            A_STR(3, 0, off)

static void test_rat_exception(void)
{
    static const uint32_t prog[] = {
        A_MOVW(0, 0x0000), A_MOVT(0, 0x40f9),   /* r0 = the RAT */
        A_MOVW(8, 0x0000), A_MOVT(8, 0x40f8),   /* r8 = the VIM */
        A_MOVW(5, RX_RES & 0xffff), A_MOVT(5, RX_RES >> 16),
        A_MOVW(1, RX_D & 0xffff), A_MOVT(1, RX_D >> 16),
        RX_SET(0x804, 0x5a),                    /* DESTINATION_ID */
        RX_SET(0x848, 1),                       /* ENABLE_SET */
        RX_SET(0x034, RX_D), RX_SET(0x038, RX_T),
        RX_SET(0x030, 0x80000002),              /* region 1: 4 bytes */
        RX_SET(0x044, RX_D + 0x10), RX_SET(0x048, RX_T + 0x10),
        RX_SET(0x040, 0x80000000),              /* region 2: 1 byte */
        A_MOVW(6, 0x1111), A_MOVT(6, 0x1111),
        A_STR(6, 1, 0),                         /* inside: no log */
        RX_RD(0, 0x840, 0),                     /* [0] PEND */
        A_MOVW(6, 0x3333), A_MOVT(6, 0x3333),
        A_MOVW(7, 0x4444), A_MOVT(7, 0x4444),
        A_STRD_R6_R1,                           /* crossing */
        RX_RD(0, 0x824, 1), RX_RD(0, 0x828, 2), /* [1] [2] HEADER0/1 */
        RX_RD(0, 0x82c, 3), RX_RD(0, 0x830, 4), /* [3] [4] DATA0/1 */
        RX_RD(0, 0x834, 5),                     /* [5] DATA2 */
        RX_RD(0, 0x840, 6),                     /* [6] PEND */
        RX_RD(8, 0x480, 7),                     /* [7] VIM RAW_4 */
        A_STRH_R6_R1_10,                        /* crossing, held */
        RX_RD(0, 0x82c, 8),                     /* [8] DATA0 kept */
        RX_RD(0, 0x838, 9),                     /* [9] DATA3: release */
        RX_RD(0, 0x840, 10),                    /* [10] PEND */
        A_MOVW(3, 0), A_MOVT(3, 0x0004), A_STR(3, 8, 0x484),
        RX_RD(8, 0x480, 11),                    /* [11] RAW_4 cleared */
        A_STRH_R6_R1_10,                        /* crossing, logged */
        RX_RD(0, 0x82c, 12), RX_RD(0, 0x838, 13), /* [12] [13] */
        RX_SET(0x820, 2),                       /* DISABLE_INTR */
        A_MOVW(3, 0), A_MOVT(3, 0x0004), A_STR(3, 8, 0x484), /* RAW_4 */
        A_STRH_R6_R1_10,
        RX_RD(0, 0x840, 14), RX_RD(8, 0x480, 15), /* [14] [15] */
        RX_SET(0x844, 1),                       /* PEND_CLEAR */
        RX_SET(0x820, 1),                       /* DISABLE_F */
        A_STRH_R6_R1_10,
        RX_RD(0, 0x840, 16),                    /* [16] PEND */
        RX_RD(1, 0, 17),                        /* [17] via region 1 */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0xfc),    /* done */
        A_B_SELF,
    };
    static const uint32_t want[] = {
        0, 0x0400025a, 0x00010000, RX_D, 0, 0x2200, 1, 0x40000,
        RX_D, 8, 0, 0, RX_D + 0x10, 2, 1, 0, 0, 0x11111111,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;

    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);
    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, RX_RES + 0xfc) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, RX_RES + 0xfc), ==, 0xd0e);
    for (size_t i = 0; i < ARRAY_SIZE(want); i++) {
        g_test_message("[%zu] = 0x%08x", i, qtest_readl(qts, RX_RES + 4 * i));
    }
    for (size_t i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_cmphex(qtest_readl(qts, RX_RES + 4 * i), ==, want[i]);
    }
    /* TRM 8.4.1.1: the crossing STRD and STRHs were annulled */
    g_assert_cmphex(qtest_readl(qts, RX_T), ==, 0x11111111);
    g_assert_cmphex(qtest_readl(qts, RX_T + 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RX_D + 4), ==, 0);
    g_assert_cmphex(qtest_readw(qts, RX_T + 0x10), ==, 0);
    /* MCU_ESM0 event 36 (MCU_R5FSS0_CORE0_EXP_INTR_OUT_0) latched in RAW */
    g_assert_cmphex(qtest_readl(qts, 0x40800420) & 0x10, ==, 0x10);
    /* ... and not event 37 (core 1's) */
    g_assert_cmphex(qtest_readl(qts, 0x40800420) & 0x20, ==, 0);
    qtest_quit(qts);
}

/*
 * An error injected through MCU R5FSS0 core 0's ECC aggregator (TRM
 * SPRUJ52E 12.10.6.2.7.4.3): VECTOR selects the RAM, ECC_ERR_CTRL1 the
 * row, ECC_CTRL the force (b3 SEC, b4 DED, b5 N_ROW, b6 ERROR_ONCE).
 */
#define MCU_R5_ECC0         0x40080000
#define ECC_FORCE_DED       0x10
#define ECC_FORCE_SEC       0x08
#define ECC_FORCE_N_ROW     0x20
#define ECC_ERROR_ONCE      0x40
#define ECC_CTRL_BASE       0x07    /* ECC_ENABLE, ECC_CHECK, ENABLE_RMW */

static void ecc_inject(QTestState *qts, uint32_t ram, uint32_t row,
                       uint32_t force)
{
    qtest_writel(qts, MCU_R5_ECC0 + 0x08, ram);
    qtest_writel(qts, MCU_R5_ECC0 + 0x18, row);
    qtest_writel(qts, MCU_R5_ECC0 + 0x14, ECC_CTRL_BASE | force);
}

/*
 * VIM RAM double-bit error (TRM SPRUJ52E 6.3.2.6.6) injected through the
 * aggregator's RAM ID 27 (Table 6-24): with FORCE_DED on vector 7's row
 * and ERROR_ONCE, one IRQVEC gives DEDVEC, ACTIRQ keeping 7 and its
 * priority, the next gives the vector; with FORCE_N_ROW and no
 * ERROR_ONCE every load gives DEDVEC until ECC_CTRL drops the force.
 */
#define VIM_EOI             A_STR(3, 0, 0x018)

static void test_vim_dedvec(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MOVW(0, 0x0000), A_MOVT(0, 0x40f8),   /* r0 = VIM */
        A_MOVW(9, 0x2000), A_MOVT(9, 0x40f8),   /* r9 = VEC_INT_0 */
        A_MOVW(3, 0xa000), A_MOVT(3, 0x41c0),
        A_STR(3, 9, 0x1c),                      /* VEC_INT_7 */
        A_MOVW(3, 0xb000), A_MOVT(3, 0x41c0),
        A_STR(3, 0, 0x030),                     /* DEDVEC */
        A_MOVW(3, 0x80), A_STR(3, 0, 0x408),    /* INTR_EN_SET_0: 7 */
        A_MOVW(3, 1), A_STR(3, 5, 0x3c),        /* step 1 */
        VIM_WAIT(1),                            /* DED once, 7 high */
        VIM_CHECK(0, 0x018, 0),                 /* [0] IRQVEC */
        VIM_CHECK(0, 0x020, 1),                 /* [1] ACTIRQ */
        VIM_EOI,
        VIM_CHECK(0, 0x018, 2), VIM_EOI,        /* [2] IRQVEC */
        A_MOVW(3, 2), A_STR(3, 5, 0x3c),        /* step 2 */
        VIM_WAIT(2),                            /* DED any row */
        VIM_CHECK(0, 0x018, 3), VIM_EOI,        /* [3] */
        VIM_CHECK(0, 0x018, 4), VIM_EOI,        /* [4] */
        VIM_CHECK(9, 0x1c, 5),                  /* [5] VEC_INT_7 */
        A_MOVW(3, 3), A_STR(3, 5, 0x3c),        /* step 3 */
        VIM_WAIT(3),                            /* force off */
        VIM_CHECK(0, 0x018, 6), VIM_EOI,        /* [6] */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x3c),    /* done */
        A_B_SELF,
    };
    static const uint32_t want[] = {
        0x41c0b000, 0x800f0007, 0x41c0a000, 0x41c0b000, 0x41c0b000,
        0x41c0a000, 0x41c0a000,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;

    g_assert_cmpuint(sizeof(prog), <=, R5_RESULT - SBL_ADDR);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);
    vim_flag(qts, 1, 0);
    ecc_inject(qts, 27, 7, ECC_FORCE_DED | ECC_ERROR_ONCE);
    qtest_set_irq_in(qts, VIM_PATH, NULL, 7, 1);
    qtest_writel(qts, R5_RESULT + 0x7c, 1);
    vim_flag(qts, 2, 0);
    ecc_inject(qts, 27, 0, ECC_FORCE_DED | ECC_FORCE_N_ROW);
    qtest_writel(qts, R5_RESULT + 0x7c, 2);
    vim_flag(qts, 3, 0);
    ecc_inject(qts, 27, 0, 0);
    qtest_writel(qts, R5_RESULT + 0x7c, 3);
    vim_flag(qts, 0xd0e, 0);
    for (size_t i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4 * i), ==, want[i]);
    }
    qtest_quit(qts);
}

/*
 * The R5's ACTLR (ARM DDI 0460D 4.3.17): reset 0x20 (CEC b100), writable
 * but bit 18. Cache/TCM errors injected through the ECC aggregator count
 * in MCU_R5FSS0's EVNT_BUS (TRM SPRUJ52E 6.3.2.12, Tables 6-25/6-26) only
 * with PMCR.X set and, for a TCM, its ACTLR ECC check enable: ATCM bank 0
 * SEC -> SB EB4 and EB7, B0TCM DED with B0TCMPCEN clear -> nothing,
 * DDATA DED -> MB EB2, ITAG SEC -> SB EB0; ESM_STATUS and MCU_ESM0 event
 * 50 (ECC_SE_TO_ESM_0) follow.
 */
#define A_MRC_ACTLR_R3      0xee113f30
#define A_MCR_ACTLR_R3      0xee013f30
#define A_MCR_PMCR_R3       0xee093f1c
#define MCU_EVNTBUS         0x4072f000

/*
 * P5 (TRM 6.3.2.2.2): TCM ECC is
 * switched on per TCM by ACTLR ATCMPCEN (bit 25), B0TCMPCEN (26) and
 * B1TCMPCEN (27). With PMCR.X set and only B1TCMPCEN on, a B1TCM error
 * injected through the core's ECC aggregator (RAM IDs 25/26, Table 6-24)
 * counts in MCU_R5FSS0's EVNT_BUS (SEC: SB EB6 bits 13:12 and EB7 15:14;
 * DED: MB EB6 bits 13:12 and EB1 3:2, Tables 6-25/6-26), ATCM and B0TCM
 * errors do not; with B1TCMPCEN cleared again a B1TCM error counts nothing.
 */
static void test_ecc_b1tcm_enable(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MOVW(3, 0x10), A_MCR_PMCR_R3,         /* PMCR.X */
        A_MOVW(3, 0x0020), A_MOVT(3, 0x0800),   /* B1TCMPCEN, CEC */
        A_MCR_ACTLR_R3,
        A_MRC_ACTLR_R3, A_STR(3, 5, 0),         /* [0] */
        A_MOVW(3, 1), A_STR(3, 5, 0x3c),        /* step 1 */
        VIM_WAIT(1),
        A_MOVW(3, 0x0020), A_MCR_ACTLR_R3,      /* B1TCMPCEN clear */
        A_MRC_ACTLR_R3, A_STR(3, 5, 4),         /* [1] */
        A_MOVW(3, 2), A_STR(3, 5, 0x3c),        /* step 2 */
        VIM_WAIT(2),
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x3c),    /* done */
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;

    g_assert_cmpuint(sizeof(prog), <=, R5_RESULT - SBL_ADDR);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s "
                      "-accel tcg", path);
    unlink(path);
    vim_flag(qts, 1, 0);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 0), ==, 0x08000020);
    ecc_inject(qts, 21, 0, ECC_FORCE_SEC);      /* ATCM: not enabled */
    ecc_inject(qts, 23, 0, ECC_FORCE_SEC);      /* B0TCM: not enabled */
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0);
    ecc_inject(qts, 25, 0, ECC_FORCE_SEC);      /* B1TCM bank 0 SEC */
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0x5000);
    ecc_inject(qts, 26, 0, ECC_FORCE_DED);      /* B1TCM bank 1 DED */
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x0c), ==, 0x1004);
    ecc_inject(qts, 0, 0, 0);
    qtest_writel(qts, R5_RESULT + 0x7c, 1);
    vim_flag(qts, 2, 0);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4), ==, 0x00000020);
    ecc_inject(qts, 25, 0, ECC_FORCE_SEC);      /* B1TCM: not enabled now */
    ecc_inject(qts, 26, 0, ECC_FORCE_DED);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0x5000);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x0c), ==, 0x1004);
    qtest_writel(qts, R5_RESULT + 0x7c, 2);
    vim_flag(qts, 0xd0e, 0);
    qtest_quit(qts);
}

static void test_ecc_events(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        A_MRC_ACTLR_R3, A_STR(3, 5, 0),         /* [0] ACTLR reset */
        A_MVN_R1_0, 0xee011f30,                 /* ACTLR = r1 */
        A_MRC_ACTLR_R3, A_STR(3, 5, 4),         /* [1] all ones */
        A_MOVW(3, 0x0020), A_MOVT(3, 0x0200),   /* ATCMPCEN, CEC */
        A_MCR_ACTLR_R3,
        A_MRC_ACTLR_R3, A_STR(3, 5, 8),         /* [2] */
        A_MOVW(3, 1), A_STR(3, 5, 0x3c),        /* step 1: X clear */
        VIM_WAIT(1),
        A_MOVW(3, 0x10), A_MCR_PMCR_R3,         /* PMCR.X */
        A_MOVW(3, 2), A_STR(3, 5, 0x3c),        /* step 2: X set */
        VIM_WAIT(2),
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x3c),    /* done */
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;

    g_assert_cmpuint(sizeof(prog), <=, R5_RESULT - SBL_ADDR);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s -accel tcg", path);
    unlink(path);
    vim_flag(qts, 1, 0);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 0), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 4), ==, 0xfffbffff);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 8), ==, 0x02000020);
    ecc_inject(qts, 21, 0, ECC_FORCE_SEC);      /* PMCR.X clear: nothing */
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0);
    qtest_writel(qts, R5_RESULT + 0x7c, 1);
    vim_flag(qts, 2, 0);
    ecc_inject(qts, 21, 0, ECC_FORCE_SEC);      /* ATCM bank 0 SEC */
    ecc_inject(qts, 23, 0, ECC_FORCE_DED);      /* B0TCM: not enabled */
    ecc_inject(qts, 13, 0, ECC_FORCE_DED);      /* DDATA RAM0 DED */
    ecc_inject(qts, 2, 0, ECC_FORCE_SEC);       /* ITAG RAM2 SEC */
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0x4101);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x0c), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x14), ==, 0x3);
    g_assert_cmphex(qtest_readl(qts, 0x40800420) & 0x40000, ==, 0x40000);
    /*
     * Each event's 2-bit counter goes up by one per event "till
     * it reaches the max value of 3" (TRM 6.3.2.12): three more ATCM bank 0
     * SECs take EB4 (9:8) and EB7 (15:14) from 1 to 2, 3, 3; one ESM_CLR
     * write takes a counter down by one, three to 0 from 3, and further
     * writes leave it at 0; the single-bit interrupt (ESM_STATUS bit 0)
     * stays while any of its counters is non-zero.
     */
    ecc_inject(qts, 21, 0, ECC_FORCE_SEC);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0x8201);
    ecc_inject(qts, 21, 0, ECC_FORCE_SEC);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0xc301);
    ecc_inject(qts, 21, 0, ECC_FORCE_SEC);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0xc301);
    for (uint32_t want = 0xc201; want >= 0xc001; want -= 0x100) {
        qtest_writel(qts, MCU_EVNTBUS + 0x1c, 1u << 4);     /* EB4 */
        g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, want);
    }
    qtest_writel(qts, MCU_EVNTBUS + 0x1c, 1u << 4);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0xc001);
    qtest_writel(qts, MCU_EVNTBUS + 0x1c, (1u << 7) | (1u << 0));
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0x8000);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x14), ==, 0x3);
    qtest_writel(qts, MCU_EVNTBUS + 0x1c, 1u << 7);
    qtest_writel(qts, MCU_EVNTBUS + 0x1c, 1u << 7);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x14), ==, 0x2);
    qtest_writel(qts, MCU_EVNTBUS + 0x1c, 1u << (9 + 2));  /* MB EB2 */
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x0c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_EVNTBUS + 0x14), ==, 0);
    qtest_writel(qts, R5_RESULT + 0x7c, 2);
    vim_flag(qts, 0xd0e, 0);
    qtest_quit(qts);
}

/*
 * MCU R5FSS0 core 0 (processor 0x01) is the CPU tiboot3= runs on
 * (mcu-r5f0-cpu), and TI's PDK SBL hands over to its own MCU1_0 image
 * through it (sbl_slave_core_boot.c: PROC_REQUEST 0x01,
 * WAIT_PROC_BOOT_STATUS 0x01 for WFI|WFE, resets of 346, PROC_RELEASE).
 * Processor 0x01 is served, its device 346 starts ON held by the boot
 * host (4), and WAIT_PROC_BOOT_STATUS really waits: while the core runs
 * no answer comes, neither to the WAIT nor to a VERSION queued behind
 * it; when the core reaches WFI both are answered, the WAIT first. A
 * status that never comes is NAKed when the wait times out (TISCI
 * PROC_BOOT WAIT_STATUS: 255 x 255 us + 255 us; the model waits at
 * least 100 ms). Then the SBL's handoff: local reset of 346, a new boot
 * vector (ATCM at 0), reset released: the core restarts there.
 */
#define TISCI_PROC_REQUEST  0xc000
#define TISCI_PROC_RELEASE  0xc001
#define TISCI_PROC_CONFIG   0xc100
#define TISCI_PROC_STATUS   0xc400
#define TISCI_PROC_WAIT     0xc401
#define TISCI_GET_DEVICE    0x0201
#define TISCI_DEV_RESETS    0x0202
#define PROC_MCU_R5F0       0x01
#define DEV_MCU_R5F0        346
#define R5_ST_WFE           0x1
#define R5_ST_WFI           0x2
#define R5_CFG_TCM_RSTBASE  0x00000800U
#define R5_CFG_BTCM_EN      0x00001000U
#define R5_CFG_ATCM_EN      0x00002000U
#define MCU_ATCM_SOC        0x41000000ULL
#define A_CMP_R2_0          0xe3520000
#define A_WFI               0xe320f003

static void send_hi(QTestState *qts, uint16_t type, uint8_t seq,
                    const uint8_t *pl, size_t n)
{
    uint8_t buf[4 * (MSG_WORDS - 3)] = { 0 };

    g_assert(n <= sizeof(buf));
    memcpy(buf, pl, n);
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 4, 0);  /* secure header */
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 8,
                 type | HOST_R5SPL << 16 | (uint32_t)seq << 24);
    qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 12, TISCI_FLAG_AOP);
    for (int i = 3; i < MSG_WORDS; i++) {
        qtest_writel(qts, MCU_TARGET(R5SEC_HI_TX) + 4 + 4 * i,
                     ldl_le_p(buf + 4 * (i - 3)));
    }
}

/* The next answer on thread 6, words 0 (secure header) to 14 into @w */
static uint32_t read_answer(QTestState *qts, uint32_t *w)
{
    wait_rx_count(qts, 1);
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, >=, 1);
    for (int i = 0; i < MSG_WORDS; i++) {
        w[i] = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 4 + 4 * i);
    }
    return w[1];
}

static uint32_t call_hi(QTestState *qts, uint16_t type, uint8_t seq,
                        const uint8_t *pl, size_t n)
{
    uint32_t w[MSG_WORDS], hdr;

    send_hi(qts, type, seq, pl, n);
    hdr = read_answer(qts, w);
    g_assert_cmphex(hdr & 0xffff, ==, type);
    g_assert_cmpuint(hdr >> 24, ==, seq);
    return w[2];
}

static void wait_proc_msg(uint8_t *pl, uint32_t set_any, uint32_t clr_all)
{
    memset(pl, 0, 21);
    pl[0] = PROC_MCU_R5F0;
    pl[1] = 255;        /* num_wait_iterations */
    pl[2] = 1;          /* num_match_iterations */
    pl[3] = 255;        /* delay_per_iteration_us */
    pl[4] = 0;          /* delay_before_iteration_loop_start_us */
    stl_le_p(pl + 9, set_any);
    stl_le_p(pl + 13, clr_all);
}

static void wait_result(QTestState *qts, uint32_t off, uint32_t v)
{
    gint64 end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;

    while (qtest_readl(qts, R5_RESULT + off) != v &&
           g_get_monotonic_time() < end) {
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + off), ==, v);
}

static void test_mcu0_handoff(void)
{
    static const uint32_t prog[] = {
        A_MOVW(0, 0x0100), A_MOVT(0, 0x41c0),   /* r0 = R5_RESULT */
        A_MOVW(1, 0x05a1), A_STR(1, 0, 0),      /* [r0] = 0x5a1: runs */
        A_LDR(2, 0, 4), A_CMP_R2_0,             /* until [r0 + 4] != 0 */
        0x0afffffc,                             /* beq . - 8 */
        A_STR(2, 0, 8),                         /* [r0 + 8] = it */
        A_WFI, 0xeafffffd,                      /* wfi; b . - 4 */
    };
    static const uint32_t atcm[] = {
        A_MOVW(0, 0x0100), A_MOVT(0, 0x41c0),
        A_MOVW(1, 0x0a7c), A_STR(1, 0, 12),     /* [r0 + 12] = 0xa7c */
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)], code[sizeof(atcm)], pl[24];
    g_autofree char *path = NULL;
    QTestState *qts;
    uint32_t flags, hdr, w[MSG_WORDS];
    gint64 t0;

    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    for (size_t i = 0; i < ARRAY_SIZE(atcm); i++) {
        stl_le_p(code + 4 * i, atcm[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s "
                      "-accel tcg", path);
    unlink(path);
    wait_result(qts, 0, 0x5a1);

    /* Processor 0x01 is served; device 346 is ON, held by host 4. */
    memset(pl, 0, sizeof(pl));
    pl[0] = PROC_MCU_R5F0;
    flags = call_hi(qts, TISCI_PROC_REQUEST, 0x50, pl, 1);
    g_assert_cmphex(flags & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    stl_le_p(pl, DEV_MCU_R5F0);
    send_hi(qts, TISCI_GET_DEVICE, 0x51, pl, 4);
    hdr = read_answer(qts, w);
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_GET_DEVICE);
    g_assert_cmphex(w[2] & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    /*
     * resets 0; programmed_state ON (2); current_state HW ON (1): follows
     * WKUP_PSC0 LPSC 19 (LPSC_mcu_r5_0, TRM Table 5-13), on from reset
     * while the boot core runs (ti-k3-psc "boot-lpsc").
     */
    g_assert_cmphex(w[4], ==, 0);
    g_assert_cmphex(w[5] & 0xff, ==, 0x02);
    g_assert_cmphex((w[5] >> 8) & 0xff, ==, 0x01);
    g_assert_cmphex(qtest_readl(qts, 0x42000204) & 0x1f, ==, 1);
    g_assert_cmphex(qtest_readl(qts, 0x4200084c), ==, 0x1e03);

    /* The core spins: the WAIT and a VERSION behind it are not answered. */
    wait_proc_msg(pl, R5_ST_WFI | R5_ST_WFE, 0);
    send_hi(qts, TISCI_PROC_WAIT, 0x52, pl, 21);
    send_version_hi(qts, 0x53);
    g_usleep(10 * 1000);
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, ==, 0);
    qtest_writel(qts, R5_RESULT + 4, 0x60);
    wait_result(qts, 8, 0x60);
    hdr = read_answer(qts, w);
    flags = w[2];
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_PROC_WAIT);
    g_assert_cmpuint(hdr >> 24, ==, 0x52);
    g_assert_cmphex(flags & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    hdr = read_answer(qts, w);
    flags = w[2];
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_VERSION);
    g_assert_cmpuint(hdr >> 24, ==, 0x53);

    /* Neither WFI nor WFE, while the core sits in WFI: NAK on time-out. */
    wait_proc_msg(pl, 0, R5_ST_WFI | R5_ST_WFE);
    t0 = g_get_monotonic_time();
    send_hi(qts, TISCI_PROC_WAIT, 0x54, pl, 21);
    send_version_hi(qts, 0x55);
    hdr = read_answer(qts, w);
    flags = w[2];
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_PROC_WAIT);
    g_assert_cmpuint(hdr >> 24, ==, 0x54);
    g_assert_cmphex(flags & TISCI_FLAG_ACK, ==, 0);
    g_assert_cmpint(g_get_monotonic_time() - t0, >=, 60 * 1000);
    hdr = read_answer(qts, w);
    flags = w[2];
    g_assert_cmpuint(hdr >> 24, ==, 0x55);

    /* The SBL's handoff: reset, boot vector 0 in the ATCM, run. */
    qtest_memwrite(qts, MCU_ATCM_SOC, code, sizeof(code));
    stl_le_p(pl, DEV_MCU_R5F0);
    stl_le_p(pl + 4, 1);
    flags = call_hi(qts, TISCI_DEV_RESETS, 0x56, pl, 8);
    g_assert_cmphex(flags & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    memset(pl, 0, sizeof(pl));
    pl[0] = PROC_MCU_R5F0;
    stl_le_p(pl + 9, R5_CFG_ATCM_EN | R5_CFG_BTCM_EN | R5_CFG_TCM_RSTBASE);
    flags = call_hi(qts, TISCI_PROC_CONFIG, 0x57, pl, 17);
    g_assert_cmphex(flags & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    g_assert_cmphex(qtest_readl(qts, R5_RESULT + 12), ==, 0);
    stl_le_p(pl, DEV_MCU_R5F0);
    stl_le_p(pl + 4, 0);
    flags = call_hi(qts, TISCI_DEV_RESETS, 0x58, pl, 8);
    g_assert_cmphex(flags & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    wait_result(qts, 12, 0xa7c);
    memset(pl, 0, sizeof(pl));
    pl[0] = PROC_MCU_R5F0;
    flags = call_hi(qts, TISCI_PROC_RELEASE, 0x59, pl, 1);
    g_assert_cmphex(flags & TISCI_FLAG_ACK, ==, TISCI_FLAG_ACK);
    qtest_quit(qts);
}

/*
 * Boot Info core_opts bit 0 (TRM SPRUJ52E 4.5.4.1 Table 4-77): the MCU
 * R5 starts at load_addr in Thumb state. Thumb code: r0 = R5_RESULT from
 * a literal, [r0 + 0x20] = 0x55, b .; in Arm state it would not store.
 */
static void test_rom_thumb_start(void)
{
    static const uint8_t thumb[] = {
        0x01, 0x48,                 /* ldr r0, [pc, #4] */
        0x55, 0x21,                 /* movs r1, #0x55 */
        0x01, 0x62,                 /* str r1, [r0, #0x20] */
        0xfe, 0xe7,                 /* b . */
        0x00, 0x01, 0xc0, 0x41,     /* R5_RESULT */
    };
    g_autofree char *path = write_tiboot3_legacy(1, 0x10, 1, thumb,
                                                 sizeof(thumb));
    QTestState *qts = qtest_initf("-machine j784s4-evm,tiboot3=%s "
                                  "-accel tcg", path);

    unlink(path);
    wait_result(qts, 0x20, 0x55);
    qtest_quit(qts);
}

/*
 * The R5 restarts in the loaded SPL on every reset (TRM SPRUJ52E 4.2.3:
 * the reset vector points to the loaded SBL): the SPL counts its starts
 * in MSRAM, which a reset keeps; one start, a system reset, two.
 */
static void test_rom_reset_reentry(void)
{
    static const uint32_t prog[] = {
        A_MOVW(0, 0x0100), A_MOVT(0, 0x41c0),   /* r0 = R5_RESULT */
        A_LDR(1, 0, 0x24),
        0xe2811001,                             /* add r1, r1, #1 */
        A_STR(1, 0, 0x24),
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;

    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,tiboot3=%s -accel tcg", path);
    unlink(path);
    wait_result(qts, 0x24, 1);
    qtest_system_reset(qts);
    wait_result(qts, 0x24, 2);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-r5spl/rom-standin", test_rom_standin);
    qtest_add_func("/j784s4-r5spl/rom-boot-pins", test_rom_boot_pins);
    qtest_add_func("/j784s4-r5spl/rom-bridge-lpscs", test_rom_bridge_lpscs);
    qtest_add_func("/j784s4-r5spl/rom-param-tables", test_rom_param_tables);
    qtest_add_func("/j784s4-r5spl/rom-param-tables-2",
                   test_rom_param_tables_2);
    qtest_add_func("/j784s4-r5spl/boot-pins", test_boot_pins);
    qtest_add_func("/j784s4-r5spl/boot-notification", test_boot_notification);
    qtest_add_func("/j784s4-r5spl/no-notification-without-tiboot3",
                   test_no_notification_without_tiboot3);
    qtest_add_func("/j784s4-r5spl/board-config-mcu", test_board_config_mcu);
    qtest_add_func("/j784s4-r5spl/lpm-save-addr", test_lpm_save_addr);
    qtest_add_func("/j784s4-r5spl/dm-high-priority", test_dm_high_priority);
    qtest_add_func("/j784s4-r5spl/dm-forward", test_dm_forward);
    qtest_add_func("/j784s4-r5spl/dm-forward-irq", test_dm_forward_irq);
    qtest_add_func("/j784s4-r5spl/response-depth", test_response_depth);
    qtest_add_func("/j784s4-r5spl/clec", test_clec);
    qtest_add_func("/j784s4-r5spl/ddrss", test_ddrss);
    qtest_add_func("/j784s4-r5spl/ddrss-fsp-chng", test_ddrss_fsp_chng);
    qtest_add_func("/j784s4-r5spl/ddrss-behaviour", test_ddrss_behaviour);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-r5spl/rat", test_rat);
        qtest_add_func("/j784s4-r5spl/mcu0-handoff", test_mcu0_handoff);
        qtest_add_func("/j784s4-r5spl/rom-thumb-start", test_rom_thumb_start);
        qtest_add_func("/j784s4-r5spl/rom-reset-reentry",
                       test_rom_reset_reentry);
        qtest_add_func("/j784s4-r5spl/kick-strd", test_kick_strd);
        qtest_add_func("/j784s4-r5spl/pll-kick-strd", test_pll_kick_strd);
        qtest_add_func("/j784s4-r5spl/rat-regs", test_rat_regs);
        qtest_add_func("/j784s4-r5spl/rat-exception", test_rat_exception);
        qtest_add_func("/j784s4-r5spl/vim-dedvec", test_vim_dedvec);
        qtest_add_func("/j784s4-r5spl/ecc-events", test_ecc_events);
        qtest_add_func("/j784s4-r5spl/ecc-b1tcm-enable",
                       test_ecc_b1tcm_enable);
        qtest_add_func("/j784s4-r5spl/vim-inttype", test_vim_inttype);
        qtest_add_func("/j784s4-r5spl/tcm-region", test_tcm_region);
        qtest_add_func("/j784s4-r5spl/vim", test_vim);
        qtest_add_func("/j784s4-r5spl/ipc-vim", test_ipc_vim);
        qtest_add_func("/j784s4-r5spl/a72-lpsc", test_a72_lpsc);
        qtest_add_func("/j784s4-r5spl/a72-lpsc-secondary",
                       test_a72_lpsc_secondary);
        qtest_add_func("/j784s4-r5spl/a72-lpsc-reset-write",
                       test_a72_lpsc_reset_write);
    }
    return g_test_run();
}
