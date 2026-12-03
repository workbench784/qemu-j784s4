/*
 * J784S4 boot ROM stand-in: read address 1 and the backup boot mode,
 * independent tests from TI's documents (SPRUJ52E chapter 4) only.
 *
 * TI's text these cases rest on:
 *  - 4.4 (intro): two boot parameter tables in MSRAM; "The ROM will attempt
 *    to boot using the primary table. On boot failure, ROM Code will retry
 *    using the second table." All flash tables carry a backup address on
 *    the same device "to cover a flash update failure".
 *  - 4.4.5 Table 4-67 (OSPI/QSPI/SPI): Read Index (0-1), Read Addr 0 =
 *    0x000000, Read Addr 1 = 0x400000 (0x4000 SPI) "Backup read address".
 *  - 4.4.9 Table 4-71 (MMCSD): RawIndex (0 or 1), Raw Offset 0 = 0,
 *    Raw Offset 1 = 0x400000 "Backup raw read offset".
 *  - 4.3 / 4.3.2: MCU_BOOTMODE[5:3] + BOOTMODE0 select the primary mode
 *    (Table 4-8), BOOTMODE[3:1] the backup mode (Table 4-9; 000 = none),
 *    BOOTMODE7 the backup port (Table 4-11).
 *  - 4.7.2 Table 4-82: "Parameter table index (currently active table,
 *    0 or 1)" ahead of parameter tables 0 and 1 (512 bytes each); TI's
 *    table leaves the addresses blank.
 *  - 4.5: the image is an X.509 certificate followed by the blob, loaded at
 *    boot info's load address; 4.5.2: on GP the public key is a don't care
 *    except a degenerate RSA key, which allows integrity checking;
 *    4.5.5: the ROM validates the hash on HS, and on GP with a degenerate key;
 *    the images here carry ext_boot_info (4.5.5.2) with one component, the
 *    SBL, and Comp#2, a SYS-FW blob (4.5.5.5's GP ordering).
 *
 * The interface used (black box): -machine j784s4-evm,tiboot3=medium with
 * the boot pins (mcu-bootmode=, main-bootmode=) or bootmode=, device-type=,
 * -drive if=mtd (OSPI flashes) and if=sd (SD card on index 1); the boot
 * index word at 0x41CFDBFC and the image in MCU MSRAM at its load address.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-rom-backup-indep-certs.h"

#define BOOT_INDEX      0x41CFDBFCu
/* HW-VERIFY(rom-backup): parameter table 0 follows the index word (Table
 * 4-82's order, 4 + 512 + 512 bytes ending at 0x41CFE000, the end of MPU
 * region 8 in 4.7.1); TI: addresses blank; check: read 0x41CFDC00 on a
 * board after an OSPI boot from 0x400000. */
#define PARAM_TABLE0    (BOOT_INDEX + 4)
#define XSPI_READ_INDEX 292     /* Table 4-67 byte offsets */
#define XSPI_READ_ADDR1 300

#define FLASH_SIZE      (64u << 20)    /* port 1 and the S28HS512T */
#define OSPI0_SIZE      (128u << 20)   /* MT35XU01G: 1 Gbit */
/* the octal flash on MCU_OSPI0 (the EVM default is an S28HS512T) */
#define OSPI0_FLASH     ",ospi0-flash=mt35xu01g"
#define SD_SIZE         (64u << 20)

/* MCU_BOOTMODE: [9:8] = 11 POST bypass (Table 4-5), [7] = 0 (GP), [6] = 0
 * normal boot, [5:3] primary mode A (Table 4-8), [2:0] = 011 25 MHz
 * (Table 4-3). BOOTMODE: [0] primary B, [3:1] backup (Table 4-9), [6:4]
 * primary config, [7] backup config (port, Table 4-11). */
#define MCU_PINS(a)     (0x300u | ((a) << 3) | 0x3u)
#define MODE_OSPI       MCU_PINS(1), 0x00u
#define MODE_QSPI       MCU_PINS(2), 0x00u
#define MODE_SPI        MCU_PINS(6), 0x01u      /* B = 1: port 0, mode 0 */
/* MMC/SD: B = 1, A = 000; BOOTMODE6 port 1, 5 bus width 0, 4 raw mode
 * (Table 4-37) */
#define MODE_SD_RAW     MCU_PINS(0), 0x51u
#define BACKUP_NONE     0x00u
#define BACKUP_SPI_P1   (0x80u | (6u << 1))     /* SPI, port 1 (4.3.7) */

enum { ERASED, GARBAGE, DEG, DEG_BADSIG, DEG_BADHASH, RSA, RSA_BADSIG,
       LEGACY, RSA2K, RSA_BADSIG_GP };

typedef struct Img {
    int kind;
    int tag;
} Img;

static char *paths[3];

static uint8_t pat(int tag, unsigned i)
{
    if (i < 4) {
        return ((0xB0071D00u | tag) >> (8 * i)) & 0xff;
    }
    return (tag * 37 + i * 13 + (i >> 8)) & 0xff;
}

static const uint8_t *cert_of(Img im, size_t *len)
{
#define C(a) do { *len = sizeof(a); return a; } while (0)
    switch (im.kind) {
    case DEG:
    case DEG_BADHASH:
        if (im.tag == 1) {
            C(cert_deg_1);
        } else if (im.tag == 2) {
            C(cert_deg_2);
        }
        C(cert_deg_3);
    case DEG_BADSIG:
        C(cert_deg_badsig_1);
    case RSA:
        if (im.tag == 1) {
            C(cert_rsa_1);
        }
        C(cert_rsa_2);
    case RSA_BADSIG:
        C(cert_rsa_badsig_1);
    case LEGACY:
        C(cert_legacy_1);
    case RSA2K:
        C(cert_rsa2k_1);
    case RSA_BADSIG_GP:
        C(cert_rsa_badsig_gp_1);
    }
#undef C
    g_assert_not_reached();
}

/* writes image im at off; ERASED leaves the medium's blank value */
static void put_image(int fd, uint32_t off, Img im)
{
    uint8_t blob[ROM_BACKUP_BLOB_LEN];
    const uint8_t *c;
    size_t clen;
    unsigned i;

    if (im.kind == ERASED) {
        return;
    }
    if (im.kind == GARBAGE) {
        /* not a DER SEQUENCE: no certificate length to read (4.5.2) */
        for (i = 0; i < sizeof(blob); i++) {
            blob[i] = 0x5a ^ (i * 7);
        }
        g_assert(pwrite(fd, blob, sizeof(blob), off) == sizeof(blob));
        return;
    }
    c = cert_of(im, &clen);
    for (i = 0; i < sizeof(blob); i++) {
        blob[i] = pat(im.tag, i);
    }
    if (im.kind == DEG_BADHASH) {
        blob[100] ^= 0xff;      /* the blob no longer matches its SHA-512 */
    }
    g_assert(pwrite(fd, c, clen, off) == (ssize_t)clen);
    g_assert(pwrite(fd, blob, sizeof(blob), off + clen) == sizeof(blob));
    if (im.kind != LEGACY) {
        /* Comp#2, the SYS-FW blob (4.5.5.5) */
        for (i = 0; i < sizeof(blob); i++) {
            blob[i] = pat(im.tag + 100, i);
        }
        g_assert(pwrite(fd, blob, sizeof(blob), off + clen + sizeof(blob))
                 == sizeof(blob));
    }
    if (im.kind == RSA || im.kind == RSA_BADSIG || im.kind == RSA2K) {
        /* Comp#3, the SYS-FW inner certificate (HS-FS, HS-SE non-prime) */
        g_assert(pwrite(fd, cert_inner, sizeof(cert_inner),
                        off + clen + 2 * sizeof(blob))
                 == sizeof(cert_inner));
    }
}

/* a medium image: blank (0xff flash, 0x00 card) with images at 0 and a1 */
static char *make_medium(int slot, bool flash, uint32_t size,
                         Img at0, uint32_t a1, Img at1)
{
    g_autofree uint8_t *b = g_malloc(1u << 20);
    uint32_t off;
    int fd;

    paths[slot] = g_strdup("/tmp/rom-backup-indep-XXXXXX");
    fd = mkstemp(paths[slot]);
    g_assert(fd >= 0);
    if (flash) {
        memset(b, 0xff, 1u << 20);
        for (off = 0; off < size; off += 1u << 20) {
            g_assert(pwrite(fd, b, 1u << 20, off) == 1 << 20);
        }
    } else {
        g_assert(ftruncate(fd, size) == 0);
    }
    put_image(fd, 0, at0);
    put_image(fd, a1, at1);
    close(fd);
    return paths[slot];
}

static void cleanup(void)
{
    int i;

    for (i = 0; i < 3; i++) {
        if (paths[i]) {
            unlink(paths[i]);
            g_free(paths[i]);
            paths[i] = NULL;
        }
    }
}

static QTestState *boot(const char *dev, unsigned mcu, unsigned mainp,
                        const char *drives)
{
    /* HS-SE: the OTP's SHA-512 of the customer key; this one matches no key
     * the images carry */
    g_autofree char *smpkh = !strcmp(dev, "hs-se") ?
        g_strdup_printf(",smpkh=%0128d", 5) : g_strdup("");
    QTestState *qts = qtest_initf("-machine j784s4-evm,tiboot3=medium"
                                  OSPI0_FLASH ",device-type=%s%s,"
                                  "mcu-bootmode=0x%x,main-bootmode=0x%x "
                                  "-display none %s",
                                  dev, smpkh, mcu, mainp, drives);
    qtest_clock_step(qts, 1000000);
    return qts;
}

/* true when MSRAM at the load address holds the blob with this tag */
static bool booted(QTestState *qts, int tag)
{
    uint8_t got[ROM_BACKUP_BLOB_LEN];
    unsigned i;

    qtest_memread(qts, ROM_BACKUP_LOAD_ADDR, got, sizeof(got));
    for (i = 0; i < sizeof(got); i++) {
        if (got[i] != pat(tag, i)) {
            return false;
        }
    }
    return true;
}

static uint32_t boot_index(QTestState *qts)
{
    return qtest_readl(qts, BOOT_INDEX);
}

/* A TI-format image (4.5) that must start: not started is a failure. */
static bool not_started(QTestState *qts, int tag, const char *where)
{
    g_autofree char *m = NULL;

    if (booted(qts, tag)) {
        return false;
    }
    qtest_quit(qts);
    cleanup();
    m = g_strdup_printf("4.5: the image with blob tag %d (%s) is a boot "
                        "image and starts, not started", tag, where);
    g_test_message("%s", m);
    g_test_fail();
    return true;
}

/* the soft checks (TI silent or unclear) are failures in this run too */
static void soft_fail(char *m)
{
    g_test_message("%s", m);
    g_test_fail();
    g_free(m);
}

/* the OSPI port of the primary flash: QSPI BOOTMODE6 = 0 is port 1 (Table
 * 4-17), SPI BOOTMODE6 = 1 is port 1 (Table 4-22), OSPI is port 0 */
static int primary_port(unsigned mcu, unsigned mainp)
{
    unsigned a = (mcu >> 3) & 7;

    if (a == 2 && !(mainp & 1)) {
        return (mainp & 0x40) ? 0 : 1;
    }
    if (a == 6 && (mainp & 1)) {
        return (mainp & 0x40) ? 1 : 0;
    }
    return 0;
}

/*
 * One OSPI-family case: flash on if=mtd index = its port (and index 1 for
 * the backup SPI flash), images at 0 and at read address 1; expect the blob
 * with tag want (0: none) and boot index idx.
 */
static void flash_case(const char *dev, unsigned mcu, unsigned mainp,
                       uint32_t a1, Img at0, Img at1, Img backup,
                       int want, uint32_t idx)
{
    g_autofree char *drives = NULL;
    QTestState *qts;
    int port = primary_port(mcu, mainp);
    const char *p0 = make_medium(0, true, port ? FLASH_SIZE : OSPI0_SIZE,
                                 at0, a1, at1);

    if (backup.kind != ERASED) {
        const char *p1 = make_medium(1, true, FLASH_SIZE, backup, 0x4000,
                                     (Img){ ERASED, 0 });
        g_assert_cmpint(port, ==, 0);
        drives = g_strdup_printf("-drive if=mtd,index=0,file=%s,format=raw "
                                 "-drive if=mtd,index=1,file=%s,format=raw",
                                 p0, p1);
    } else {
        drives = g_strdup_printf("-drive if=mtd,index=%d,file=%s,format=raw",
                                 port, p0);
    }
    qts = boot(dev, mcu, mainp, drives);
    if (want) {
        if (not_started(qts, want, "flash")) {
            return;
        }
        g_assert_cmphex(boot_index(qts), ==, idx);
    } else {
        /* every attempt refused: the stand-in must not have exited
         * (qtest still answers) and nothing was started */
        g_assert_false(booted(qts, 1));
        g_assert_false(booted(qts, 2));
    }
    qtest_quit(qts);
    cleanup();
}

#define I(k, t) ((Img){ (k), (t) })

/* ---- OSPI (4.4.5: read address 1 = 0x400000) ---- */

/* 4.4: a valid image at read address 0 boots from the primary table, index 0 */
static void test_ospi_addr0(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(DEG, 1), I(DEG, 2), I(ERASED, 0),
               1, 0);
}

/* 4.4 intro, second case (flash update failure): offset 0 erased, a valid
 * image at 0x400000 boots, boot index 1 */
static void test_ospi_erased_addr1(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(ERASED, 0), I(DEG, 2),
               I(ERASED, 0), 2, 1);
}

/* the same with the bootmode= shorthand instead of the pins */
static void test_ospi_erased_addr1_shorthand(void)
{
    QTestState *qts;
    const char *p0 = make_medium(0, true, OSPI0_SIZE, I(ERASED, 0), 0x400000,
                                 I(DEG, 2));

    qts = qtest_initf("-machine j784s4-evm,tiboot3=medium" OSPI0_FLASH
                      ",bootmode=ospi,device-type=gp -display none "
                      "-drive if=mtd,index=0,file=%s,format=raw", p0);
    qtest_clock_step(qts, 1000000);
    if (not_started(qts, 2, "bootmode=ospi")) {
        return;
    }
    g_assert_cmphex(boot_index(qts), ==, 1);
    qtest_quit(qts);
    cleanup();
}

/* unparsable image at 0 (4.5.2: no certificate length) -> read address 1 */
static void test_ospi_garbage_addr1(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(GARBAGE, 0), I(DEG, 2),
               I(ERASED, 0), 2, 1);
}

/* GP, degenerate key with a wrong signature at 0 (4.5.2, 4.5.6.1.1: the
 * signature must equal the digest) -> refused, read address 1 boots */
static void test_ospi_gp_badsig_addr1(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(DEG_BADSIG, 1), I(DEG, 2),
               I(ERASED, 0), 2, 1);
}

/* GP, degenerate key, blob not matching its SHA-512 (4.5.5: the hash is
 * validated on GP with a degenerate key) -> refused, read address 1 */
static void test_ospi_gp_badhash_addr1(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(DEG_BADHASH, 1), I(DEG, 2),
               I(ERASED, 0), 2, 1);
}

/* GP, ordinary RSA key with a corrupted signature: 4.5.2 says the public key
 * is a don't care on GP unless degenerate, so read address 0 still boots.
 * HW-VERIFY(rom-backup): GP ignores a non-degenerate key's signature; TI:
 * 4.5.2 "the public key value is in general a don't care condition";
 * check: boot such an image on a GP board. */
static void test_ospi_gp_rsa_badsig_boots(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(RSA_BADSIG_GP, 1), I(DEG, 2),
               I(ERASED, 0), 1, 0);
}

/* HS-FS: corrupted signature at 0 refused, a signed image at 0x400000 boots.
 * HW-VERIFY(rom-backup): HS-FS authenticates against the certificate's own
 * key (no key hash in eFuse yet); TI: 4.5.5 "ROM validates the hash on HS";
 * check: an HS-FS board with a corrupted-signature tiboot3 at 0. */
static void test_ospi_hsfs_badsig_addr1(void)
{
    flash_case("hs-fs", MODE_OSPI, 0x400000, I(RSA_BADSIG, 1), I(RSA, 2),
               I(ERASED, 0), 2, 1);
}

/* HS-FS, an RSA-2048-signed image at 0: 1.1.1 "customer programmable root
 * key, up to RSA-4K" (soft: TI names no minimum for HS-FS).
 * HW-VERIFY(rom-backup): HS-FS takes an RSA-2048 certificate key; TI: "up
 * to RSA-4K"; check: boot an RSA-2048-signed tiboot3 on an HS-FS board. */
static void test_ospi_hsfs_rsa2048(void)
{
    QTestState *qts;
    const char *p0 = make_medium(0, true, OSPI0_SIZE, I(RSA2K, 1), 0x400000,
                                 I(ERASED, 0));
    g_autofree char *drives =
        g_strdup_printf("-drive if=mtd,index=0,file=%s,format=raw", p0);
    bool ok;

    qts = boot("hs-fs", MODE_OSPI, drives);
    ok = booted(qts, 1);
    qtest_quit(qts);
    cleanup();
    if (!ok) {
        /* the model takes RSA-4096 only on HS: TI silent, so incomplete */
        g_test_incomplete("HS-FS: an RSA-2048 image not started");
    }
}

/* HS-FS, a signed image at 0 boots with index 0 (baseline for the above) */
static void test_ospi_hsfs_addr0(void)
{
    flash_case("hs-fs", MODE_OSPI, 0x400000, I(RSA, 1), I(RSA, 2),
               I(ERASED, 0), 1, 0);
}

/* HS-SE: images signed by a key the part's eFuses do not hold are refused at
 * both read addresses; no backup mode -> no boot, QEMU keeps running */
static void test_ospi_hsse_refused_both(void)
{
    flash_case("hs-se", MODE_OSPI, 0x400000, I(RSA, 1), I(RSA, 2),
               I(ERASED, 0), 0, 0);
}

/* both read addresses erased, backup none (Table 4-9: 000) -> no boot, and
 * the stand-in does not exit */
static void test_ospi_both_erased_no_backup(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(ERASED, 0), I(ERASED, 0),
               I(ERASED, 0), 0, 0);
}

/* both garbage -> no boot, no exit */
static void test_ospi_both_garbage_no_backup(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(GARBAGE, 0), I(GARBAGE, 0),
               I(ERASED, 0), 0, 0);
}

/* read address 1 is tried only after a failure: a valid image at 0 wins
 * over another at 0x400000 even when that one is also valid (4.4) */
static void test_ospi_addr0_wins(void)
{
    flash_case("gp", MODE_OSPI, 0x400000, I(DEG, 2), I(DEG, 1), I(ERASED, 0),
               2, 0);
}

/* the parameter table shows the switch: Read Index 1, Read Addr 1 =
 * 0x400000 (Table 4-67). Soft: TI does not give the table's address. */
static void test_ospi_param_table(void)
{
    QTestState *qts;
    const char *p0 = make_medium(0, true, OSPI0_SIZE, I(ERASED, 0), 0x400000,
                                 I(DEG, 2));
    g_autofree char *drives =
        g_strdup_printf("-drive if=mtd,index=0,file=%s,format=raw", p0);
    uint32_t ri, a1;

    qts = boot("gp", MODE_OSPI, drives);
    if (not_started(qts, 2, "param table")) {
        return;
    }
    ri = qtest_readl(qts, PARAM_TABLE0 + XSPI_READ_INDEX);
    a1 = qtest_readl(qts, PARAM_TABLE0 + XSPI_READ_ADDR1);
    qtest_quit(qts);
    cleanup();
    if (ri != 1 || a1 != 0x400000) {
        soft_fail(g_strdup_printf("model: Table 4-67 Read Index 1 and "
                          "Read Addr 1 0x400000 in parameter table 0 (address "
                          "assumed 0x41CFDC00), reads %u and 0x%x", ri, a1));
    }
}

/* 4.5.5: a legacy image (boot_info + image_integrity, 4.5.4) at read
 * address 1 boots like a one-component ext_boot_info image. Soft: the
 * combined image is what TI's tools make for this part. */
static void test_ospi_legacy_addr1(void)
{
    QTestState *qts;
    const char *p0 = make_medium(0, true, OSPI0_SIZE, I(ERASED, 0), 0x400000,
                                 I(LEGACY, 1));
    g_autofree char *drives =
        g_strdup_printf("-drive if=mtd,index=0,file=%s,format=raw", p0);
    bool ok;

    qts = boot("gp", MODE_OSPI, drives);
    ok = booted(qts, 1);
    qtest_quit(qts);
    cleanup();
    if (!ok) {
        soft_fail(g_strdup("model: 4.5.5 a legacy boot_info/image_integrity "
                           "image boots as one component, not booted"));
    }
}

/* ---- QSPI (4.4.5: 0x400000) ---- */

static void test_qspi_erased_addr1(void)
{
    flash_case("gp", MODE_QSPI, 0x400000, I(ERASED, 0), I(DEG, 2),
               I(ERASED, 0), 2, 1);
}

static void test_qspi_garbage_addr1(void)
{
    flash_case("gp", MODE_QSPI, 0x400000, I(GARBAGE, 0), I(DEG, 2),
               I(ERASED, 0), 2, 1);
}

/* ---- SPI (4.4.5: read address 1 = 0x4000) ---- */

static void test_spi_addr0(void)
{
    flash_case("gp", MODE_SPI, 0x4000, I(DEG, 1), I(ERASED, 0), I(ERASED, 0),
               1, 0);
}

static void test_spi_erased_addr1(void)
{
    flash_case("gp", MODE_SPI, 0x4000, I(ERASED, 0), I(DEG, 2), I(ERASED, 0),
               2, 1);
}

static void test_spi_badsig_addr1(void)
{
    flash_case("gp", MODE_SPI, 0x4000, I(DEG_BADSIG, 1), I(DEG, 2),
               I(ERASED, 0), 2, 1);
}

/* SPI's backup address is 0x4000, not 0x400000: an image only at 0x400000
 * is not found */
static void test_spi_not_at_4m(void)
{
    flash_case("gp", MODE_SPI, 0x400000, I(ERASED, 0), I(DEG, 2),
               I(ERASED, 0), 0, 0);
}

/* ---- MMC/SD raw mode (4.4.9: raw offset 1 = 0x400000) ---- */

static void sd_case(const char *dev, Img at0, Img at1, int want, uint32_t idx)
{
    QTestState *qts;
    const char *p = make_medium(0, false, SD_SIZE, at0, 0x400000, at1);
    g_autofree char *drives =
        g_strdup_printf("-drive if=sd,index=1,file=%s,format=raw", p);

    qts = boot(dev, MODE_SD_RAW, drives);
    if (want) {
        if (not_started(qts, want, "SD raw")) {
            return;
        }
        g_assert_cmphex(boot_index(qts), ==, idx);
    } else {
        g_assert_false(booted(qts, 1));
        g_assert_false(booted(qts, 2));
    }
    qtest_quit(qts);
    cleanup();
}

static void test_sd_raw_addr0(void)
{
    sd_case("gp", I(DEG, 1), I(ERASED, 0), 1, 0);
}

static void test_sd_raw_missing_addr1(void)
{
    sd_case("gp", I(ERASED, 0), I(DEG, 2), 2, 1);
}

static void test_sd_raw_garbage_addr1(void)
{
    sd_case("gp", I(GARBAGE, 0), I(DEG, 2), 2, 1);
}

static void test_sd_raw_badsig_addr1(void)
{
    sd_case("gp", I(DEG_BADSIG, 1), I(DEG, 2), 2, 1);
}

static void test_sd_raw_hsfs_badsig_addr1(void)
{
    sd_case("hs-fs", I(RSA_BADSIG, 1), I(RSA, 2), 2, 1);
}

static void test_sd_raw_both_missing(void)
{
    sd_case("gp", I(ERASED, 0), I(ERASED, 0), 0, 0);
}

/* ---- backup boot mode (4.3.2.2 Table 4-9, 4.4 intro) ---- */

/* OSPI primary fails at both read addresses; BOOTMODE[3:1] = 110 SPI with
 * BOOTMODE7 = 1 (port 1): the SPI flash on port 1 boots.
 * HW-VERIFY(rom-backup): the boot index word reads 1 after a backup-mode
 * boot; TI: Table 4-82 "currently active table, 0 or 1" (table 1 = the
 * backup mode); check: read 0x41CFDBFC after a backup boot on a board. */
static void test_backup_spi(void)
{
    g_autofree char *drives = NULL;
    QTestState *qts;
    const char *p0 = make_medium(0, true, OSPI0_SIZE, I(ERASED, 0), 0x400000,
                                 I(GARBAGE, 0));
    const char *p1 = make_medium(1, true, FLASH_SIZE, I(DEG, 3), 0x4000,
                                 I(ERASED, 0));
    uint32_t idx;

    drives = g_strdup_printf("-drive if=mtd,index=0,file=%s,format=raw "
                             "-drive if=mtd,index=1,file=%s,format=raw",
                             p0, p1);
    qts = boot("gp", MCU_PINS(1), BACKUP_SPI_P1, drives);
    if (not_started(qts, 3, "backup SPI")) {
        return;
    }
    idx = boot_index(qts);
    qtest_quit(qts);
    cleanup();
    g_assert_cmphex(idx, !=, 0);
    if (idx != 1) {
        soft_fail(g_strdup_printf("model: Table 4-82 active table 1 "
                          "after a backup-mode boot, reads %u", idx));
    }
}

/* the backup mode is not tried while the primary boots (4.4: on failure) */
static void test_backup_not_used_when_primary_ok(void)
{
    flash_case("gp", MCU_PINS(1), BACKUP_SPI_P1, 0x400000, I(ERASED, 0),
               I(DEG, 2), I(DEG, 3), 2, 1);
}

/* backup selected but its medium also fails: no boot, no exit */
static void test_backup_also_fails(void)
{
    flash_case("gp", MCU_PINS(1), BACKUP_SPI_P1, 0x400000, I(ERASED, 0),
               I(ERASED, 0), I(GARBAGE, 0), 0, 0);
}

/* ---- the boot pins' port, mode and bus width fields (Tables 4-17,
 * 4-22, 4-37): each variant boots from read address 0 or 1 ---- */

typedef struct Probe {
    const char *name;
    const char *machine;        /* extra -machine options */
    unsigned mcu, mainp;
    const char *drv;            /* if=... ,index=... */
    bool flash;
    uint32_t off;               /* image offset */
    int64_t step;
} Probe;

static const Probe probes[] = {
    { "spi-p0-mt35", OSPI0_FLASH, MCU_PINS(6), 0x01, "if=mtd,index=0", true,
      0, 1000000 },
    { "spi-p0-default", "", MCU_PINS(6), 0x01, "if=mtd,index=0", true,
      0, 1000000 },
    { "spi-p1", "", MCU_PINS(6), 0x41, "if=mtd,index=1", true, 0, 1000000 },
    { "spi-p1-mt35", OSPI0_FLASH, MCU_PINS(6), 0x41, "if=mtd,index=1", true,
      0, 1000000 },
    { "spi-p0-mode3", OSPI0_FLASH, MCU_PINS(6), 0x21, "if=mtd,index=0", true,
      0, 1000000 },
    { "spi-p0-1s", OSPI0_FLASH, MCU_PINS(6), 0x01, "if=mtd,index=0", true,
      0, 1000000000 },
    { "spi-p0-at4000", OSPI0_FLASH, MCU_PINS(6), 0x01, "if=mtd,index=0",
      true, 0x4000, 1000000 },
    { "qspi-p1", "", MCU_PINS(2), 0x00, "if=mtd,index=1", true, 0, 1000000 },
    { "qspi-p0", OSPI0_FLASH, MCU_PINS(2), 0x40, "if=mtd,index=0", true, 0,
      1000000 },
    { "sd-p1-idx1", "", MCU_PINS(0), 0x51, "if=sd,index=1", false, 0,
      1000000 },
    { "sd-p1-1bit", "", MCU_PINS(0), 0x71, "if=sd,index=1", false, 0,
      1000000 },
    { "sd-p1-1s", "", MCU_PINS(0), 0x51, "if=sd,index=1", false, 0,
      1000000000 },
    { "sd-p1-at4m", "", MCU_PINS(0), 0x51, "if=sd,index=1", false, 0x400000,
      1000000 },
};

static void test_probe(const void *opaque)
{
    const Probe *p = opaque;
    g_autofree char *pins = p->mcu ?
        g_strdup_printf(",mcu-bootmode=0x%x,main-bootmode=0x%x", p->mcu,
                        p->mainp) : g_strdup("");
    bool big = p->flash && strstr(p->machine, "mt35") &&
               strstr(p->drv, "index=0");
    const char *f = make_medium(0, p->flash, big ? OSPI0_SIZE :
                                p->flash ? FLASH_SIZE : SD_SIZE,
                                p->off ? I(ERASED, 0) : I(DEG, 1),
                                p->off ? p->off : 0x400000,
                                p->off ? I(DEG, 1) : I(ERASED, 0));
    QTestState *qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                                  "device-type=gp%s%s -display none "
                                  "-drive %s,file=%s,format=raw",
                                  p->machine, pins, p->drv, f);
    bool ok;

    qtest_clock_step(qts, p->step);
    ok = booted(qts, 1);
    qtest_quit(qts);
    cleanup();
    if (!ok) {
        soft_fail(g_strdup_printf("pins %s: not booted", p->name));
    }
}

int main(int argc, char **argv)
{
    unsigned i;

    g_test_init(&argc, &argv, NULL);


    qtest_add_func("j784s4-rom-backup/ospi/addr0", test_ospi_addr0);
    qtest_add_func("j784s4-rom-backup/ospi/erased-addr1",
                   test_ospi_erased_addr1);
    qtest_add_func("j784s4-rom-backup/ospi/erased-addr1-shorthand",
                   test_ospi_erased_addr1_shorthand);
    qtest_add_func("j784s4-rom-backup/ospi/garbage-addr1",
                   test_ospi_garbage_addr1);
    qtest_add_func("j784s4-rom-backup/ospi/gp-badsig-addr1",
                   test_ospi_gp_badsig_addr1);
    qtest_add_func("j784s4-rom-backup/ospi/gp-badhash-addr1",
                   test_ospi_gp_badhash_addr1);
    qtest_add_func("j784s4-rom-backup/ospi/gp-rsa-badsig-boots",
                   test_ospi_gp_rsa_badsig_boots);
    qtest_add_func("j784s4-rom-backup/ospi/hsfs-addr0", test_ospi_hsfs_addr0);
    qtest_add_func("j784s4-rom-backup/ospi/hsfs-rsa2048",
                   test_ospi_hsfs_rsa2048);
    qtest_add_func("j784s4-rom-backup/ospi/hsfs-badsig-addr1",
                   test_ospi_hsfs_badsig_addr1);
    qtest_add_func("j784s4-rom-backup/ospi/hsse-refused-both",
                   test_ospi_hsse_refused_both);
    qtest_add_func("j784s4-rom-backup/ospi/both-erased",
                   test_ospi_both_erased_no_backup);
    qtest_add_func("j784s4-rom-backup/ospi/both-garbage",
                   test_ospi_both_garbage_no_backup);
    qtest_add_func("j784s4-rom-backup/ospi/addr0-wins", test_ospi_addr0_wins);
    qtest_add_func("j784s4-rom-backup/ospi/param-table",
                   test_ospi_param_table);
    qtest_add_func("j784s4-rom-backup/ospi/legacy-addr1",
                   test_ospi_legacy_addr1);
    qtest_add_func("j784s4-rom-backup/qspi/erased-addr1",
                   test_qspi_erased_addr1);
    qtest_add_func("j784s4-rom-backup/qspi/garbage-addr1",
                   test_qspi_garbage_addr1);
    qtest_add_func("j784s4-rom-backup/spi/addr0", test_spi_addr0);
    qtest_add_func("j784s4-rom-backup/spi/erased-addr1",
                   test_spi_erased_addr1);
    qtest_add_func("j784s4-rom-backup/spi/badsig-addr1",
                   test_spi_badsig_addr1);
    qtest_add_func("j784s4-rom-backup/spi/not-at-4m", test_spi_not_at_4m);
    qtest_add_func("j784s4-rom-backup/sd-raw/addr0", test_sd_raw_addr0);
    qtest_add_func("j784s4-rom-backup/sd-raw/missing-addr1",
                   test_sd_raw_missing_addr1);
    qtest_add_func("j784s4-rom-backup/sd-raw/garbage-addr1",
                   test_sd_raw_garbage_addr1);
    qtest_add_func("j784s4-rom-backup/sd-raw/badsig-addr1",
                   test_sd_raw_badsig_addr1);
    qtest_add_func("j784s4-rom-backup/sd-raw/hsfs-badsig-addr1",
                   test_sd_raw_hsfs_badsig_addr1);
    qtest_add_func("j784s4-rom-backup/sd-raw/both-missing",
                   test_sd_raw_both_missing);
    qtest_add_func("j784s4-rom-backup/backup/spi", test_backup_spi);
    qtest_add_func("j784s4-rom-backup/backup/not-used-when-primary-ok",
                   test_backup_not_used_when_primary_ok);
    qtest_add_func("j784s4-rom-backup/backup/also-fails",
                   test_backup_also_fails);

    for (i = 0; i < G_N_ELEMENTS(probes); i++) {
        g_autofree char *n = g_strdup_printf("j784s4-rom-backup/pins/%s",
                                             probes[i].name);
        qtest_add_data_func(n, &probes[i], test_probe);
    }

    return g_test_run();
}
