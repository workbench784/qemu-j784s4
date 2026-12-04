/*
 * QTests for the TI J784S4 EVM's OSPI controllers and their flashes
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * ospi0 (0x47040000, data window 0x5_0000_0000, S28HS512T) and ospi1
 * (0x47050000, data window 0x7_0000_0000, n25q512a11 for the EVM's
 * MT25QU512A): QEMU's Versal Cadence OSPI with TI's properties and m25p80
 * flashes backed by -drive if=mtd. Each controller is driven the three
 * ways TI's driver uses: STIG (read ID, erase, program, read), direct
 * access through the data window (1, 2, 4 and 8-byte reads and writes) and
 * indirect transfers through the trigger range at offset 0 of the window.
 * Then QEMU is started again on the same image files and the data is read
 * back: persistence across a restart, and the image file holds it at the
 * flash offset.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define FLASH_SIZE          (64 * 1024 * 1024)

/* Cadence OSPI registers */
#define CONFIG              0x00
#define DEV_INSTR_RD        0x04
#define DEV_INSTR_WR        0x08
#define DEV_SIZE            0x14
#define IND_AHB_TRIGGER     0x1c
#define IND_RD_CTRL         0x60
#define IND_RD_START        0x68
#define IND_RD_NUM          0x6c
#define IND_WR_CTRL         0x70
#define IND_WR_START        0x78
#define IND_WR_NUM          0x7c
#define IND_TRIGGER_RANGE   0x80
#define CMD_CTRL            0x90
#define CMD_ADDR            0x94
#define CMD_RD_LO           0xa0
#define CMD_RD_HI           0xa4
#define CMD_WR_LO           0xa8
#define CMD_WR_HI           0xac
#define OPCODE_EXT_LOWER    0xe0
#define MODULE_ID           0xfc

/* CONFIG bits TI's U-Boot sets for 8D-8D-8D (cadence_qspi.h) */
#define CONFIG_DTR_PROTO    (1u << 24)
#define CONFIG_DUAL_OPCODE  (1u << 30)
/* OPCODE_EXT_LOWER fields (CQSPI_REG_OP_EXT_*_LSB) */
#define EXT_READ_LSB        24
#define EXT_STIG_LSB        0
/* DEV_INSTR_RD instruction, address and data types: 3 is octal */
#define INSTR_OCTAL         ((3u << 8) | (3u << 12) | (3u << 16))

#define CMD_OPCODE(op)      ((uint32_t)(op) << 24)
#define CMD_RD(n)           ((1u << 23) | (((n) - 1) << 20))
#define CMD_ADDR_EN(n)      ((1u << 19) | (((n) - 1) << 16))
#define CMD_WR(n)           ((1u << 15) | (((n) - 1) << 12))
#define CMD_DUMMY(c)        ((c) << 7)
#define CMD_EXEC            1u
#define IND_START           1u
#define IND_DONE            (1u << 5)
#define INSTR_DUMMY(c)      ((uint32_t)(c) << 24)

/* Flash commands */
#define WREN                0x06
#define RDID                0x9f
#define RDSFDP              0x5a
#define READ4               0x13
#define FAST_READ4          0x0c
#define PP4                 0x12
#define SE4                 0xdc
#define RDAR                0x65
#define WRAR                0x71
#define RDSR                0x05
#define WRDI                0x04
#define FAST_READ           0x0b
#define RD_FAST_8D          0xee
#define SRSTEN              0x66
#define SRST                0x99

/* Semper volatile registers (U-Boot's SPINOR_REG_CYPRESS_*) */
#define CFR2V               0x800003
#define CFR5V               0x800006
#define CFR2_MEMLAT_MASK    0xf
#define CFR2_MEMLAT_11_24   0xb
#define CFR5_OCT_DTR_EN     0x43

/* Where the test writes: TI's ospi.rootfs partition offset */
#define T_ADDR              0x800000
#define T_STIG              (T_ADDR + 0x00)
#define T_DAC               (T_ADDR + 0x40)
#define T_INDAC             (T_ADDR + 0x100)

typedef struct OspiCase {
    const char *name;
    uint64_t base;
    uint64_t data;
    uint8_t id[6];
    bool sfdp;
    bool cypress;
} OspiCase;

static const OspiCase cases[] = {
    { "ospi0", 0x47040000ULL, 0x500000000ULL,
      { 0x34, 0x5b, 0x1a, 0x0f, 0x03, 0x90 }, true, true },
    { "ospi1", 0x47050000ULL, 0x700000000ULL,
      { 0x20, 0xbb, 0x20, 0x10, 0x44, 0x00 }, false, false },
};

static const uint64_t stig_pattern = 0x8877665544332211ULL;
static const uint64_t dac_q = 0x0123456789abcdefULL;
static const uint32_t indac_pattern[4] = {
    0xdeadbeef, 0xcafef00d, 0x01020304, 0xa5a55a5a,
};

static void stig(QTestState *qts, const OspiCase *c, uint32_t cmd)
{
    qtest_writel(qts, c->base + CMD_CTRL, cmd | CMD_EXEC);
    g_assert_cmphex(qtest_readl(qts, c->base + CMD_CTRL) & CMD_EXEC, ==, 0);
}

static void stig_wren(QTestState *qts, const OspiCase *c)
{
    stig(qts, c, CMD_OPCODE(WREN));
}

static uint64_t stig_read(QTestState *qts, const OspiCase *c, uint8_t op,
                          uint32_t addr, int nbytes, int dummy)
{
    qtest_writel(qts, c->base + CMD_ADDR, addr);
    stig(qts, c, CMD_OPCODE(op) | CMD_ADDR_EN(4) | CMD_RD(8) |
         CMD_DUMMY(dummy));
    return qtest_readl(qts, c->base + CMD_RD_LO) |
           (uint64_t)qtest_readl(qts, c->base + CMD_RD_HI) << 32;
}

/* 4-byte addresses, 256 B pages for the controller's own page splitting */
static void ospi_setup(QTestState *qts, const OspiCase *c)
{
    uint32_t v = qtest_readl(qts, c->base + DEV_SIZE);

    qtest_writel(qts, c->base + DEV_SIZE, (v & ~0xfu) | 3);
    /* FAST_READ4 with 8 dummy cycles, PP4 */
    qtest_writel(qts, c->base + DEV_INSTR_RD, FAST_READ4 | INSTR_DUMMY(8));
    qtest_writel(qts, c->base + DEV_INSTR_WR, PP4);
}

static void test_ospi_reset(QTestState *qts, const OspiCase *c)
{
    /* TRM reset values (SPRUJ52E): CONFIG idle, enabled, DAC on */
    g_assert_cmphex(qtest_readl(qts, c->base + CONFIG), ==, 0x80780081);
    g_assert_cmphex(qtest_readl(qts, c->base + DEV_SIZE), ==, 0x101002);
    g_assert_cmphex(qtest_readl(qts, c->base + MODULE_ID), ==, 0x03000300);
}

static void test_ospi_id(QTestState *qts, const OspiCase *c)
{
    uint64_t id;

    stig(qts, c, CMD_OPCODE(RDID) | CMD_RD(6));
    id = qtest_readl(qts, c->base + CMD_RD_LO) |
         (uint64_t)qtest_readl(qts, c->base + CMD_RD_HI) << 32;
    for (int i = 0; i < 6; i++) {
        g_assert_cmphex((id >> (8 * i)) & 0xff, ==, c->id[i]);
    }
}

/* S28HS512T: SFDP by a direct read (3-byte address, 8 dummy), RDAR/WRAR */
static void test_ospi_cypress(QTestState *qts, const OspiCase *c)
{
    uint32_t v = qtest_readl(qts, c->base + DEV_SIZE);

    if (!c->sfdp) {
        return;
    }
    qtest_writel(qts, c->base + DEV_SIZE, (v & ~0xfu) | 2);
    qtest_writel(qts, c->base + DEV_INSTR_RD, RDSFDP | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readl(qts, c->data), ==, 0x50444653);  /* SFDP */
    /* BFPT header's ID LSB 0x00 and its pointer 0x40 */
    g_assert_cmphex(qtest_readl(qts, c->data + 0xc), ==, 0xff000040);
    /* SCCR DWORD 1: volatile register offset */
    g_assert_cmphex(qtest_readl(qts, c->data + 0xa0), ==, 0x00800000);
    qtest_writel(qts, c->base + DEV_SIZE, v);

    if (!c->cypress) {
        return;
    }
    /* RDAR of CFR3V (3-byte address mode): uniform sectors, 512 B pages */
    qtest_writel(qts, c->base + CMD_ADDR, 0x800004);
    stig(qts, c, CMD_OPCODE(RDAR) | CMD_ADDR_EN(3) | CMD_RD(1));
    g_assert_cmphex(qtest_readl(qts, c->base + CMD_RD_LO) & 0xff, ==, 0x18);
    /* WRAR CFR2V ADRBYT: 4-byte addresses, then RDAR with 4 */
    stig_wren(qts, c);
    qtest_writel(qts, c->base + CMD_ADDR, 0x800003);
    qtest_writel(qts, c->base + CMD_WR_LO, 0x88);
    stig(qts, c, CMD_OPCODE(WRAR) | CMD_ADDR_EN(3) | CMD_WR(1));
    qtest_writel(qts, c->base + CMD_ADDR, 0x800003);
    stig(qts, c, CMD_OPCODE(RDAR) | CMD_ADDR_EN(4) | CMD_RD(1));
    g_assert_cmphex(qtest_readl(qts, c->base + CMD_RD_LO) & 0xff, ==, 0x88);
}

static void stig_erase(QTestState *qts, const OspiCase *c, uint32_t addr)
{
    stig_wren(qts, c);
    qtest_writel(qts, c->base + CMD_ADDR, addr);
    stig(qts, c, CMD_OPCODE(SE4) | CMD_ADDR_EN(4));
}

static void test_ospi_stig(QTestState *qts, const OspiCase *c)
{
    stig_erase(qts, c, T_ADDR);
    stig_erase(qts, c, 0);
    g_assert_cmphex(stig_read(qts, c, READ4, T_STIG, 8, 0), ==,
                    UINT64_MAX);

    stig_wren(qts, c);
    qtest_writel(qts, c->base + CMD_ADDR, T_STIG);
    qtest_writel(qts, c->base + CMD_WR_LO, (uint32_t)stig_pattern);
    qtest_writel(qts, c->base + CMD_WR_HI, stig_pattern >> 32);
    stig(qts, c, CMD_OPCODE(PP4) | CMD_ADDR_EN(4) | CMD_WR(8));

    g_assert_cmphex(stig_read(qts, c, READ4, T_STIG, 8, 0), ==,
                    stig_pattern);
    /*
     * m25p80's dummy convention: 8 dummy cycles on one line are one dummy
     * byte. With them FAST_READ4 reads the same; without, the flash would
     * take the first data byte as its dummy byte.
     */
    g_assert_cmphex(stig_read(qts, c, FAST_READ4, T_STIG, 8, 8), ==,
                    stig_pattern);
    g_assert_cmphex(stig_read(qts, c, FAST_READ4, T_STIG, 8, 0), ==,
                    stig_pattern << 8);
}

static void test_ospi_dac(QTestState *qts, const OspiCase *c)
{
    uint64_t w = c->data;

    /* Reads of every size, through FAST_READ4 with 8 dummy cycles */
    g_assert_cmphex(qtest_readq(qts, w + T_STIG), ==, stig_pattern);
    g_assert_cmphex(qtest_readl(qts, w + T_STIG + 4), ==,
                    (uint32_t)(stig_pattern >> 32));
    g_assert_cmphex(qtest_readw(qts, w + T_STIG + 2), ==, 0x4433);
    g_assert_cmphex(qtest_readb(qts, w + T_STIG + 7), ==, 0x88);
    /* Offset 0 is in the indirect trigger range, idle: a direct read */
    g_assert_cmphex(qtest_readl(qts, w), ==, 0xffffffff);

    /* Writes of every size (the controller sends WREN itself) */
    qtest_writeq(qts, w + T_DAC, dac_q);
    qtest_writel(qts, w + T_DAC + 8, 0x11223344);
    qtest_writew(qts, w + T_DAC + 12, 0x5566);
    qtest_writeb(qts, w + T_DAC + 14, 0x77);
    g_assert_cmphex(qtest_readq(qts, w + T_DAC), ==, dac_q);
    g_assert_cmphex(qtest_readq(qts, w + T_DAC + 8), ==,
                    0xff77556611223344ULL);
    g_assert_cmphex(stig_read(qts, c, READ4, T_DAC, 8, 0), ==, dac_q);
}

static void test_ospi_indac(QTestState *qts, const OspiCase *c)
{
    uint64_t w = c->data;

    qtest_writel(qts, c->base + IND_AHB_TRIGGER, 0);
    g_assert_cmphex(qtest_readl(qts, c->base + IND_TRIGGER_RANGE), ==, 4);

    /* Indirect write of 16 bytes through the trigger range */
    qtest_writel(qts, c->base + IND_WR_START, T_INDAC);
    qtest_writel(qts, c->base + IND_WR_NUM, sizeof(indac_pattern));
    qtest_writel(qts, c->base + IND_WR_CTRL, IND_START);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, w + 4 * i, indac_pattern[i]);
    }
    g_assert_cmphex(qtest_readl(qts, c->base + IND_WR_CTRL) & IND_DONE, ==,
                    IND_DONE);
    qtest_writel(qts, c->base + IND_WR_CTRL, IND_DONE);

    /* Indirect read of the same 16 bytes */
    qtest_writel(qts, c->base + IND_RD_START, T_INDAC);
    qtest_writel(qts, c->base + IND_RD_NUM, sizeof(indac_pattern));
    qtest_writel(qts, c->base + IND_RD_CTRL, IND_START);
    g_assert_cmphex(qtest_readl(qts, c->base + IND_RD_CTRL) & IND_DONE, ==,
                    IND_DONE);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, w + 4 * i), ==, indac_pattern[i]);
    }
    qtest_writel(qts, c->base + IND_RD_CTRL, IND_DONE);

    /* Done: offset 0 reads the flash directly again */
    g_assert_cmphex(qtest_readl(qts, w), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, w + T_INDAC + 12), ==, indac_pattern[3]);
}

static void check_data(QTestState *qts, const OspiCase *c)
{
    uint64_t w = c->data;

    g_assert_cmphex(qtest_readq(qts, w + T_STIG), ==, stig_pattern);
    g_assert_cmphex(qtest_readq(qts, w + T_DAC), ==, dac_q);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, w + T_INDAC + 4 * i), ==,
                        indac_pattern[i]);
    }
}

static void check_image(const char *path)
{
    g_autofree uint8_t *buf = g_malloc(0x200);
    int fd = open(path, O_RDONLY);
    uint64_t q;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(pread(fd, buf, 0x200, T_ADDR), ==, 0x200);
    close(fd);
    memcpy(&q, buf + (T_STIG - T_ADDR), 8);
    g_assert_cmphex(le64_to_cpu(q), ==, stig_pattern);
    memcpy(&q, buf + (T_DAC - T_ADDR), 8);
    g_assert_cmphex(le64_to_cpu(q), ==, dac_q);
    g_assert_cmphex((uint32_t)ldl_le_p(buf + (T_INDAC - T_ADDR)), ==,
                    indac_pattern[0]);
}

static char *make_image(void)
{
    char *path = NULL;
    int fd = g_file_open_tmp("qtest-j784s4-ospi-XXXXXX", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, FLASH_SIZE), ==, 0);
    close(fd);
    return path;
}

static QTestState *start(const char *img0, const char *img1)
{
    return qtest_initf("-machine j784s4-evm "
                       "-drive if=mtd,index=0,format=raw,file=%s "
                       "-drive if=mtd,index=1,format=raw,file=%s",
                       img0, img1);
}

static void test_ospi_all(void)
{
    g_autofree char *img0 = make_image();
    g_autofree char *img1 = make_image();
    QTestState *qts = start(img0, img1);

    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        const OspiCase *c = &cases[i];

        test_ospi_reset(qts, c);
        test_ospi_id(qts, c);
        test_ospi_cypress(qts, c);
        ospi_setup(qts, c);
        test_ospi_stig(qts, c);
        test_ospi_dac(qts, c);
        test_ospi_indac(qts, c);
        check_data(qts, c);
    }
    qtest_quit(qts);

    /* The host sees the data at its offset in each image file */
    check_image(img0);
    check_image(img1);

    /* A second QEMU on the same images reads the data back */
    qts = start(img0, img1);
    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        ospi_setup(qts, &cases[i]);
        check_data(qts, &cases[i]);
    }
    qtest_quit(qts);

    unlink(img0);
    unlink(img1);
}

/*
 * The S28HS512T on ospi0 to 8D-8D-8D and back, with the register sequence
 * of TI's U-Boot 11.02.18 (j784s4_evm_*_defconfig: SPI_FLASH_S28HX_T,
 * SPI_FLASH_SOFT_RESET, SPI_FLASH_SOFT_RESET_ON_BOOT):
 * - spi_nor_cypress_octal_dtr_enable() (spi-nor-core.c l.3970), in
 *   1S-1S-1S: WREN, RDAR CFR2V, WRAR CFR2V with MEMLAT 0xb (24 cycles),
 *   WREN, WRAR CFR5V = 0x43 (OPI, DDR and bit 6). RDAR and WRAR take
 *   addr_mode_nbytes address bytes: 3, CFR2N ADRBYT being clear.
 * - Each 8D op then: cadence_qspi_enable_dtr() (cadence_qspi_apb.c l.662)
 *   sets CONFIG DTR_PROTO and DUAL_OPCODE and puts the opcode's extension
 *   byte in OPCODE_EXT_LOWER (STIG bits 7:0, read bits 31:24). The flash
 *   does not check the extension: the test sends 0, except for the soft
 *   reset, which repeats the opcode (spi_nor_soft_reset(), l.4349).
 * - read_sr() in 8D (l.489): RDSR with rdsr_addr_nbytes = 4
 *   (s28hx_t_post_sfdp_fixup(), l.4061), rdsr_dummy 4 cycles (the SFDP's
 *   xSPI Profile 1.0 DWORD 1 bit 28 clear, spi_nor_parse_profile1()),
 *   2 data bytes.
 * - The 8D read: U-Boot takes 0xEE from the Profile table (tested too);
 *   0x0b first, with the same MEMLAT latency, 24 dummy
 *   cycles (read_dummy = 24; spi-nor doubles the bytes for DTR,
 *   cadence_qspi_calc_dummy() halves them back to cycles), 4 address
 *   bytes, octal instruction, address and data types
 *   (cadence_qspi_apb_read_setup(), cadence_qspi_calc_rdreg()).
 * - spi_nor_soft_reset(): 66h and 99h in 8D; the next 1S op clears the
 *   CONFIG bits again.
 * The model sends the 8D phases as bytes, one dummy byte per cycle.
 */
#define T_8D                0x900000

static const uint64_t pattern_8d[2] = {
    0x0f1e2d3c4b5a6978ULL, 0x8796a5b4c3d2e1f0ULL,
};

static void ext_set(QTestState *qts, const OspiCase *c, int lsb, uint8_t ext)
{
    uint32_t v = qtest_readl(qts, c->base + OPCODE_EXT_LOWER);

    v &= ~(0xffu << lsb);
    qtest_writel(qts, c->base + OPCODE_EXT_LOWER, v | (uint32_t)ext << lsb);
}

static void dtr_set(QTestState *qts, const OspiCase *c, bool on)
{
    uint32_t v = qtest_readl(qts, c->base + CONFIG);

    v &= ~(CONFIG_DTR_PROTO | CONFIG_DUAL_OPCODE);
    if (on) {
        v |= CONFIG_DTR_PROTO | CONFIG_DUAL_OPCODE;
    }
    qtest_writel(qts, c->base + CONFIG, v);
}

/* A STIG op in 8D: extension byte, then CMD_CTRL as for 1S */
static void stig_8d(QTestState *qts, const OspiCase *c, uint32_t cmd,
                    uint8_t ext)
{
    ext_set(qts, c, EXT_STIG_LSB, ext);
    stig(qts, c, cmd);
}

static uint8_t rdar_1s(QTestState *qts, const OspiCase *c, uint32_t reg)
{
    qtest_writel(qts, c->base + CMD_ADDR, reg);
    stig(qts, c, CMD_OPCODE(RDAR) | CMD_ADDR_EN(3) | CMD_RD(1));
    return qtest_readl(qts, c->base + CMD_RD_LO) & 0xff;
}

static void wrar_1s(QTestState *qts, const OspiCase *c, uint32_t reg,
                    uint8_t val)
{
    qtest_writel(qts, c->base + CMD_ADDR, reg);
    qtest_writel(qts, c->base + CMD_WR_LO, val);
    stig(qts, c, CMD_OPCODE(WRAR) | CMD_ADDR_EN(3) | CMD_WR(1));
}

/* RDSR in 8D: 4 address bytes (0), dummy cycles, 2 data bytes */
static uint16_t rdsr_8d_dummy(QTestState *qts, const OspiCase *c, int dummy)
{
    qtest_writel(qts, c->base + CMD_ADDR, 0);
    stig_8d(qts, c, CMD_OPCODE(RDSR) | CMD_ADDR_EN(4) | CMD_RD(2) |
            CMD_DUMMY(dummy), 0);
    return qtest_readl(qts, c->base + CMD_RD_LO) & 0xffff;
}

/* read_sr() in 8D: rdsr_dummy 4 */
static uint16_t rdsr_8d(QTestState *qts, const OspiCase *c)
{
    return rdsr_8d_dummy(qts, c, 4);
}

/* RDAR in 8D: 4 address bytes, dummy cycles, 2 data bytes */
static uint16_t rdar_8d(QTestState *qts, const OspiCase *c, uint32_t reg,
                        int dummy)
{
    qtest_writel(qts, c->base + CMD_ADDR, reg);
    stig_8d(qts, c, CMD_OPCODE(RDAR) | CMD_ADDR_EN(4) | CMD_RD(2) |
            CMD_DUMMY(dummy), 0);
    return qtest_readl(qts, c->base + CMD_RD_LO) & 0xffff;
}

static void test_ospi_8d(void)
{
    const OspiCase *c = &cases[0];
    g_autofree char *img0 = make_image();
    g_autofree char *img1 = make_image();
    uint8_t buf[sizeof(pattern_8d)];
    QTestState *qts;
    uint8_t cfr2;
    int fd;

    /* Known flash contents at T_8D, put there by the host */
    for (int i = 0; i < ARRAY_SIZE(pattern_8d); i++) {
        stq_le_p(buf + 8 * i, pattern_8d[i]);
    }
    fd = open(img0, O_WRONLY);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(pwrite(fd, buf, sizeof(buf), T_8D), ==, sizeof(buf));
    close(fd);
    qts = start(img0, img1);

    /* spi_nor_cypress_octal_dtr_enable(), in 1S-1S-1S */
    stig_wren(qts, c);
    cfr2 = rdar_1s(qts, c, CFR2V);
    g_assert_cmphex(cfr2, ==, 0x08);            /* CFR2N: MEMLAT 8 */
    cfr2 = (cfr2 & ~CFR2_MEMLAT_MASK) | CFR2_MEMLAT_11_24;
    wrar_1s(qts, c, CFR2V, cfr2);
    g_assert_cmphex(rdar_1s(qts, c, CFR2V), ==, 0x0b);
    stig_wren(qts, c);
    g_assert_cmphex(rdar_1s(qts, c, CFR5V), ==, 0x40);  /* CFR5N: 1S */
    wrar_1s(qts, c, CFR5V, CFR5_OCT_DTR_EN);

    /* The flash is in 8D now: the controller's DTR and dual opcode */
    dtr_set(qts, c, true);
    g_assert_cmphex(qtest_readl(qts, c->base + CONFIG), ==,
                    0x80780081 | CONFIG_DTR_PROTO | CONFIG_DUAL_OPCODE);
    qtest_writel(qts, c->base + DEV_INSTR_RD, INSTR_OCTAL);

    /* RDSR in 8D: WRAR left WEL clear; WREN sets it, WRDI clears it */
    g_assert_cmphex(rdsr_8d(qts, c), ==, 0x0000);
    stig_8d(qts, c, CMD_OPCODE(WREN), 0);
    g_assert_cmphex(rdsr_8d(qts, c), ==, 0x0202);
    stig_8d(qts, c, CMD_OPCODE(WRDI), 0);
    g_assert_cmphex(rdsr_8d(qts, c), ==, 0x0000);

    /* Direct read in 8D: 0x0b, 4 address bytes, 24 dummy cycles */
    qtest_writel(qts, c->base + DEV_SIZE,
                 (qtest_readl(qts, c->base + DEV_SIZE) & ~0xfu) | 3);
    ext_set(qts, c, EXT_READ_LSB, 0);
    qtest_writel(qts, c->base + DEV_INSTR_RD,
                 FAST_READ | INSTR_OCTAL | INSTR_DUMMY(24));
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==, pattern_8d[0]);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D + 8), ==, pattern_8d[1]);
    g_assert_cmphex(qtest_readl(qts, c->data + T_8D + 4), ==,
                    (uint32_t)(pattern_8d[0] >> 32));
    /*
     * With 1S's 8 dummy cycles the flash is still in its 24-cycle
     * latency when the controller reads: the 8 bytes read 0
     */
    qtest_writel(qts, c->base + DEV_INSTR_RD,
                 FAST_READ | INSTR_OCTAL | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==, 0);

    /*
     * The read U-Boot and Linux send: Read Fast EEh (the Profile 1.0
     * table's DWORD 1, SPINOR_OP_CYPRESS_RD_FAST), extension 11h, the
     * same MEMLAT latency, and the data from the address on
     */
    ext_set(qts, c, EXT_READ_LSB, (uint8_t)~RD_FAST_8D);
    qtest_writel(qts, c->base + DEV_INSTR_RD,
                 RD_FAST_8D | INSTR_OCTAL | INSTR_DUMMY(24));
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==, pattern_8d[0]);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D + 8), ==, pattern_8d[1]);
    g_assert_cmphex(qtest_readl(qts, c->data + T_8D + 12), ==,
                    (uint32_t)(pattern_8d[1] >> 32));
    ext_set(qts, c, EXT_READ_LSB, 0);
    qtest_writel(qts, c->base + DEV_INSTR_RD,
                 FAST_READ | INSTR_OCTAL | INSTR_DUMMY(24));

    /* spi_nor_soft_reset(): 66h, 99h in 8D, the extension repeated */
    stig_8d(qts, c, CMD_OPCODE(SRSTEN), SRSTEN);
    stig_8d(qts, c, CMD_OPCODE(SRST), SRST);
    dtr_set(qts, c, false);
    g_assert_cmphex(qtest_readl(qts, c->base + CONFIG), ==, 0x80780081);

    /* Back in 1S-1S-1S, the volatile registers from CFR2N and CFR5N */
    g_assert_cmphex(rdar_1s(qts, c, CFR5V), ==, 0x40);
    g_assert_cmphex(rdar_1s(qts, c, CFR2V), ==, 0x08);
    stig(qts, c, CMD_OPCODE(RDSR) | CMD_RD(1));
    g_assert_cmphex(qtest_readl(qts, c->base + CMD_RD_LO) & 0xff, ==, 0);
    ospi_setup(qts, c);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==, pattern_8d[0]);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D + 8), ==, pattern_8d[1]);
    g_assert_cmphex(stig_read(qts, c, READ4, T_8D, 8, 0), ==, pattern_8d[0]);
    qtest_quit(qts);

    unlink(img0);
    unlink(img1);
}

/*
 * The S28HS512T's 8D-8D-8D latencies (Infineon data sheet 002-18216
 * Rev. AB): memory reads take CFR2V MEMLAT's cycles of Table 55 (8-8-8:
 * MEMLAT 8, the factory default, 20 cycles; 0 five; 0xb 24), Read ID
 * takes 4 address bytes and CFR3V VRGLAT's cycles of Table 57 (3 at its
 * default, 4 with VRGLAT 01). TI's PDK board flash driver reads the ID in
 * 8D with 4 address bytes and 3 dummy cycles (Nor_xspiOpen) and reads the
 * array at MEMLAT 8 with 20 dummy cycles (Nor_ospiSetOpcode, no PHY), as
 * Linux's cypress_nor_octal_dtr_en() reads the ID. The model sends one
 * byte per 8D dummy cycle.
 */
#define CFR3V               0x800004

static uint64_t rdid_8d(QTestState *qts, const OspiCase *c, int dummy)
{
    qtest_writel(qts, c->base + CMD_ADDR, 0);
    stig_8d(qts, c, CMD_OPCODE(RDID) | CMD_ADDR_EN(4) | CMD_RD(6) |
            CMD_DUMMY(dummy), 0);
    return qtest_readl(qts, c->base + CMD_RD_LO) |
           (uint64_t)(qtest_readl(qts, c->base + CMD_RD_HI) & 0xffff) << 32;
}

static void wrar_8d(QTestState *qts, const OspiCase *c, uint32_t reg,
                    uint8_t val)
{
    stig_8d(qts, c, CMD_OPCODE(WREN), 0);
    qtest_writel(qts, c->base + CMD_ADDR, reg);
    qtest_writel(qts, c->base + CMD_WR_LO, val);
    stig_8d(qts, c, CMD_OPCODE(WRAR) | CMD_ADDR_EN(4) | CMD_WR(1), 0);
}

static void read_8d_dummy(QTestState *qts, const OspiCase *c, int dummy)
{
    qtest_writel(qts, c->base + DEV_INSTR_RD,
                 FAST_READ | INSTR_OCTAL | INSTR_DUMMY(dummy));
}

static void test_ospi_8d_latency(void)
{
    const OspiCase *c = &cases[0];
    g_autofree char *img0 = make_image();
    g_autofree char *img1 = make_image();
    const uint64_t id = 0x90030f1a5b34ULL;      /* 34 5b 1a 0f 03 90 */
    uint8_t buf[sizeof(pattern_8d)];
    QTestState *qts;
    int fd;

    for (int i = 0; i < ARRAY_SIZE(pattern_8d); i++) {
        stq_le_p(buf + 8 * i, pattern_8d[i]);
    }
    fd = open(img0, O_WRONLY);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(pwrite(fd, buf, sizeof(buf), T_8D), ==, sizeof(buf));
    close(fd);
    qts = start(img0, img1);

    /* To 8D-8D-8D by WRAR CFR5V, MEMLAT left at its default 8 */
    stig_wren(qts, c);
    wrar_1s(qts, c, CFR5V, CFR5_OCT_DTR_EN);
    dtr_set(qts, c, true);
    qtest_writel(qts, c->base + DEV_INSTR_RD, INSTR_OCTAL);
    qtest_writel(qts, c->base + DEV_SIZE,
                 (qtest_readl(qts, c->base + DEV_SIZE) & ~0xfu) | 3);
    ext_set(qts, c, EXT_READ_LSB, 0);

    /* Read ID: 4 address bytes, 3 cycles of VRGLAT 00 */
    g_assert_cmphex(rdid_8d(qts, c, 3), ==, id);
    /* without the dummy cycles the first 3 bytes are the latency's */
    g_assert_cmphex(rdid_8d(qts, c, 0), ==, (id << 24) & 0xffffffffffffULL);

    /* MEMLAT 8: 20 cycles; with 24 the data starts 4 bytes on */
    read_8d_dummy(qts, c, 20);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==, pattern_8d[0]);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D + 8), ==, pattern_8d[1]);
    read_8d_dummy(qts, c, 24);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==,
                    (pattern_8d[0] >> 32) | (pattern_8d[1] << 32));

    /* MEMLAT 0: 5 cycles; MEMLAT 0xb: 24 */
    wrar_8d(qts, c, CFR2V, 0x00);
    read_8d_dummy(qts, c, 5);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==, pattern_8d[0]);
    wrar_8d(qts, c, CFR2V, CFR2_MEMLAT_11_24);
    read_8d_dummy(qts, c, 24);
    g_assert_cmphex(qtest_readq(qts, c->data + T_8D), ==, pattern_8d[0]);

    /* VRGLAT 01 (CFR3V 0x58, uniform sectors and 512 B pages kept): 4 */
    wrar_8d(qts, c, CFR3V, 0x58);
    g_assert_cmphex(rdid_8d(qts, c, 4), ==, id);
    g_assert_cmphex(rdid_8d(qts, c, 3), ==, (id << 8) & 0xffffffffffffULL);

    qtest_quit(qts);
    unlink(img0);
    unlink(img1);
}

/*
 * The S28HS512T's register read latency in 8D-8D-8D (Infineon data sheet
 * 002-18216 Rev. AB): Read Status (4.8.3.2) and Read Any Register of a
 * volatile register (4.8.3.1) wait CFR3V VRGLAT's cycles of Table 57
 * (3 at VRGLAT 00, 4 at 01), Read Any Register of a non-volatile register
 * CFR2V MEMLAT's of Table 55 (20 at MEMLAT 8). The SFDP carries the xSPI
 * Profile 1.0 table of Table 91, whose DWORD 1 bit 28 (clear) makes TI's
 * U-Boot and Linux send 4 dummy cycles with Read Status in 8D (rdsr_dummy,
 * spi_nor_parse_profile1()); Linux polls STR1V by Read Any Register with
 * the same 4 (cypress_nor_sr_ready_and_clear_reg()), TI's CSL example
 * reads CFR2V/CFR3V with 4. More dummy cycles than the latency still
 * return the register (the HW-VERIFY mark at RDSR in m25p80.c); fewer
 * give the latency's bytes (0) first.
 */
#define CFR2N               0x000003
#define CFR3V_VRGLAT_01     0x58

static void test_ospi_8d_reg_latency(void)
{
    const OspiCase *c = &cases[0];
    g_autofree char *img0 = make_image();
    g_autofree char *img1 = make_image();
    uint32_t v;
    QTestState *qts;

    qts = start(img0, img1);

    /* SFDP in 1S: 4 parameter headers, the 4th the xSPI Profile 1.0 */
    v = qtest_readl(qts, c->base + DEV_SIZE);
    qtest_writel(qts, c->base + DEV_SIZE, (v & ~0xfu) | 2);
    qtest_writel(qts, c->base + DEV_INSTR_RD, RDSFDP | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readl(qts, c->data + 0x4), ==, 0xff030108);
    g_assert_cmphex(qtest_readl(qts, c->data + 0x20), ==, 0x05010005);
    g_assert_cmphex(qtest_readl(qts, c->data + 0x24), ==, 0xff000110);
    g_assert_cmphex(qtest_readl(qts, c->data + 0x110), ==, 0x0b80ee00);
    g_assert_cmphex(qtest_readl(qts, c->data + 0x114), ==, 0x65657171);
    g_assert_cmphex(qtest_readl(qts, c->data + 0x118), ==, 0x96ffb000);
    g_assert_cmphex(qtest_readl(qts, c->data + 0x11c), ==, 0x00000ba8);
    g_assert_cmphex(qtest_readl(qts, c->data + 0x120), ==, 0xa21c550c);
    qtest_writel(qts, c->base + DEV_SIZE, v);

    /* To 8D-8D-8D by WRAR CFR5V, MEMLAT and VRGLAT at their defaults */
    stig_wren(qts, c);
    wrar_1s(qts, c, CFR5V, CFR5_OCT_DTR_EN);
    dtr_set(qts, c, true);
    qtest_writel(qts, c->base + DEV_INSTR_RD, INSTR_OCTAL);

    /* Read Status, WEL set: 3 cycles of VRGLAT 00; U-Boot's 4 */
    stig_8d(qts, c, CMD_OPCODE(WREN), 0);
    g_assert_cmphex(rdsr_8d_dummy(qts, c, 3), ==, 0x0202);
    g_assert_cmphex(rdsr_8d_dummy(qts, c, 4), ==, 0x0202);
    /* short of the latency: its bytes read 0 first */
    g_assert_cmphex(rdsr_8d_dummy(qts, c, 2), ==, 0x0200);
    g_assert_cmphex(rdsr_8d_dummy(qts, c, 0), ==, 0x0000);

    /* Read Any Register, volatile CFR2V (MEMLAT 8): VRGLAT's 3 */
    g_assert_cmphex(rdar_8d(qts, c, CFR2V, 3), ==, 0x0808);
    g_assert_cmphex(rdar_8d(qts, c, CFR2V, 4), ==, 0x0808);
    g_assert_cmphex(rdar_8d(qts, c, CFR2V, 2), ==, 0x0800);
    /* Linux's STR1V poll: WEL still set */
    g_assert_cmphex(rdar_8d(qts, c, 0x800000, 4), ==, 0x0202);

    /* Read Any Register, non-volatile CFR2N: MEMLAT 8's 20 cycles */
    g_assert_cmphex(rdar_8d(qts, c, CFR2N, 20), ==, 0x0808);
    g_assert_cmphex(rdar_8d(qts, c, CFR2N, 19), ==, 0x0800);
    g_assert_cmphex(rdar_8d(qts, c, CFR2N, 4), ==, 0x0000);

    /* VRGLAT 01 (CFR3V 0x58): 4 cycles */
    wrar_8d(qts, c, CFR3V, CFR3V_VRGLAT_01);
    stig_8d(qts, c, CMD_OPCODE(WREN), 0);
    g_assert_cmphex(rdsr_8d_dummy(qts, c, 4), ==, 0x0202);
    g_assert_cmphex(rdsr_8d_dummy(qts, c, 3), ==, 0x0200);
    g_assert_cmphex(rdar_8d(qts, c, CFR3V, 4), ==, 0x5858);
    g_assert_cmphex(rdar_8d(qts, c, CFR3V, 3), ==, 0x5800);

    qtest_quit(qts);
    unlink(img0);
    unlink(img1);
}

/* Without -drive the flashes are blank and still answer */
static void test_ospi_no_drive(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        test_ospi_id(qts, &cases[i]);
        ospi_setup(qts, &cases[i]);
        g_assert_cmphex(qtest_readq(qts, cases[i].data + T_ADDR), ==,
                        UINT64_MAX);
    }
    qtest_quit(qts);
}

/*
 * ospi1-flash=s28hs01gt: OSPI1 has an Infineon S28HS01GT (1 Gbit,
 * 512 x 256 KiB): its ID, the SFDP density, CFR3V, and erase, program
 * and read in the last sector, beyond the EVM part's 64 MiB, through STIG
 * and the direct window.
 */
#define S28_FLASH_SIZE      (128 * 1024 * 1024)
#define S28_LAST_SECTOR     (S28_FLASH_SIZE - 256 * 1024)

static void test_ospi_s28hs01gt(void)
{
    static const OspiCase c = {
        "ospi1", 0x47050000ULL, 0x700000000ULL,
        { 0x34, 0x5b, 0x1b, 0x0f, 0x03, 0x90 }, true, true,
    };
    char *path = NULL;
    int fd = g_file_open_tmp("qtest-j784s4-s28hs01gt-ospi-XXXXXX", &path, NULL);
    QTestState *qts;
    uint64_t q;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, S28_FLASH_SIZE), ==, 0);
    qts = qtest_initf("-machine j784s4-evm,ospi1-flash=s28hs01gt "
                      "-drive if=mtd,index=1,format=raw,file=%s", path);
    test_ospi_id(qts, &c);
    /* BFPT DWORD 2: density 1 Gbit - 1 (3-byte address SFDP read) */
    qtest_writel(qts, c.base + DEV_SIZE,
                 (qtest_readl(qts, c.base + DEV_SIZE) & ~0xfu) | 2);
    qtest_writel(qts, c.base + DEV_INSTR_RD, RDSFDP | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readl(qts, c.data), ==, 0x50444653);
    g_assert_cmphex(qtest_readl(qts, c.data + 0x44), ==, 0x3fffffff);
    test_ospi_cypress(qts, &c);     /* RDAR CFR3V 0x18; 4-byte addresses */
    ospi_setup(qts, &c);

    stig_erase(qts, &c, S28_LAST_SECTOR);
    g_assert_cmphex(stig_read(qts, &c, READ4, S28_LAST_SECTOR + 0x100, 8, 0),
                    ==, UINT64_MAX);
    stig_wren(qts, &c);
    qtest_writel(qts, c.base + CMD_ADDR, S28_LAST_SECTOR + 0x100);
    qtest_writel(qts, c.base + CMD_WR_LO, (uint32_t)stig_pattern);
    qtest_writel(qts, c.base + CMD_WR_HI, stig_pattern >> 32);
    stig(qts, &c, CMD_OPCODE(PP4) | CMD_ADDR_EN(4) | CMD_WR(8));
    g_assert_cmphex(stig_read(qts, &c, READ4, S28_LAST_SECTOR + 0x100, 8, 0),
                    ==, stig_pattern);
    g_assert_cmphex(qtest_readq(qts, c.data + S28_LAST_SECTOR + 0x100), ==,
                    stig_pattern);
    g_assert_cmphex(qtest_readq(qts, c.data + S28_LAST_SECTOR), ==,
                    UINT64_MAX);
    qtest_quit(qts);

    /* the image holds it, at the same offset */
    g_assert_cmpint(pread(fd, &q, 8, S28_LAST_SECTOR + 0x100), ==, 8);
    g_assert_cmphex(le64_to_cpu(q), ==, stig_pattern);
    close(fd);
    unlink(path);
    g_free(path);
}

/*
 * ospi0-flash=mt35xu01g, a Micron MT35XU01G (1 Gbit, ID
 * 2c 5b 1b 10 41 00) behind TI's controller, which sends its dummy
 * cycles:
 * - Linux (no mt35xu01g in TI's micron-st.c: the SFDP-described generic
 *   part): the SFDP header, Fast Read 0Ch with 4-byte address and 8
 *   dummy cycles;
 * - U-Boot (spi-nor-ids.c mt35xu01g, SPI_NOR_OCTAL_READ |
 *   SPI_NOR_4B_OPCODES): Octal Output Fast Read 7Ch, 1S-1S-8S, 8 dummy
 *   cycles;
 * - the volatile registers by 81h/85h: dummy cycles that the reads then
 *   take, and the 8D-8D-8D switch of Linux's micron_st_nor_octal_dtr_en()
 *   (20 dummy cycles, I/O mode E7h; ID and status with 8 dummy cycles,
 *   0xFD reads) and back (FFh 1Fh in one write).
 */
#define MT35_FLASH_SIZE     (128 * 1024 * 1024)
#define MT35_LAST           (MT35_FLASH_SIZE - 0x100)
#define MT_RDVR             0x85
#define MT_WRVR             0x81
#define MT_OOR4             0x7c
#define MT_DTR_RD           0xfd
#define INSTR_DATA_OCTAL    (3u << 16)

static uint16_t mt_rdvr_1s(QTestState *qts, const OspiCase *c, uint32_t reg)
{
    qtest_writel(qts, c->base + CMD_ADDR, reg);
    stig(qts, c, CMD_OPCODE(MT_RDVR) | CMD_ADDR_EN(3) | CMD_RD(2) |
         CMD_DUMMY(8));
    return qtest_readl(qts, c->base + CMD_RD_LO) & 0xffff;
}

static void mt_wrvr_1s(QTestState *qts, const OspiCase *c, uint32_t reg,
                       uint8_t val)
{
    stig_wren(qts, c);
    qtest_writel(qts, c->base + CMD_ADDR, reg);
    qtest_writel(qts, c->base + CMD_WR_LO, val);
    stig(qts, c, CMD_OPCODE(MT_WRVR) | CMD_ADDR_EN(3) | CMD_WR(1));
}

static void test_ospi_mt35xu01g(void)
{
    static const OspiCase c = {
        "ospi0", 0x47040000ULL, 0x500000000ULL,
        { 0x2c, 0x5b, 0x1b, 0x10, 0x41, 0x00 }, true, false,
    };
    char *path = NULL;
    int fd = g_file_open_tmp("qtest-j784s4-mt35xu01g-XXXXXX", &path, NULL);
    uint8_t buf[sizeof(pattern_8d)];
    uint32_t dev_size;
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, MT35_FLASH_SIZE), ==, 0);
    for (int i = 0; i < ARRAY_SIZE(pattern_8d); i++) {
        stq_le_p(buf + 8 * i, pattern_8d[i]);
    }
    g_assert_cmpint(pwrite(fd, buf, sizeof(buf), T_ADDR), ==, sizeof(buf));
    g_assert_cmpint(pwrite(fd, buf, sizeof(buf), MT35_LAST), ==,
                    sizeof(buf));
    qts = qtest_initf("-machine j784s4-evm,ospi0-flash=mt35xu01g "
                      "-drive if=mtd,index=0,format=raw,file=%s", path);

    test_ospi_id(qts, &c);

    /* SFDP: 3-byte address, 8 dummy cycles; signature, BFPT density */
    dev_size = qtest_readl(qts, c.base + DEV_SIZE);
    qtest_writel(qts, c.base + DEV_SIZE, (dev_size & ~0xfu) | 2);
    qtest_writel(qts, c.base + DEV_INSTR_RD, RDSFDP | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readl(qts, c.data), ==, 0x50444653);
    g_assert_cmphex(qtest_readl(qts, c.data + 0x8), ==, 0x10010600);
    g_assert_cmphex(qtest_readl(qts, c.data + 0x34), ==, 0x3fffffff);

    /* Linux: Fast Read 0Ch, 4-byte address, 8 dummy cycles (one byte) */
    ospi_setup(qts, &c);
    g_assert_cmphex(qtest_readq(qts, c.data + T_ADDR), ==, pattern_8d[0]);
    g_assert_cmphex(qtest_readq(qts, c.data + T_ADDR + 8), ==,
                    pattern_8d[1]);
    g_assert_cmphex(qtest_readq(qts, c.data + MT35_LAST), ==, pattern_8d[0]);
    g_assert_cmphex(stig_read(qts, &c, FAST_READ4, T_ADDR, 8, 8), ==,
                    pattern_8d[0]);

    /* U-Boot: Octal Output Fast Read 7Ch (1S-1S-8S), 8 dummy cycles */
    qtest_writel(qts, c.base + DEV_INSTR_RD,
                 MT_OOR4 | INSTR_DATA_OCTAL | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readq(qts, c.data + T_ADDR), ==, pattern_8d[0]);
    g_assert_cmphex(qtest_readl(qts, c.data + T_ADDR + 12), ==,
                    (uint32_t)(pattern_8d[1] >> 32));

    /* Volatile registers: I/O mode FFh, dummy cycles 1Fh (default) */
    g_assert_cmphex(mt_rdvr_1s(qts, &c, 0), ==, 0x1fff);
    /* 16 dummy cycles: the reads need two dummy bytes now */
    mt_wrvr_1s(qts, &c, 1, 16);
    stig(qts, &c, CMD_OPCODE(RDSR) | CMD_RD(1));
    g_assert_cmphex(qtest_readl(qts, c.base + CMD_RD_LO) & 0xff, ==, 0);
    g_assert_cmphex(mt_rdvr_1s(qts, &c, 1) & 0xff, ==, 16);
    g_assert_cmphex(stig_read(qts, &c, FAST_READ4, T_ADDR, 8, 16), ==,
                    pattern_8d[0]);
    g_assert_cmphex(stig_read(qts, &c, FAST_READ4, T_ADDR, 8, 8), !=,
                    pattern_8d[0]);

    /* micron_st_nor_octal_dtr_en(): 20 dummy cycles, then E7h */
    mt_wrvr_1s(qts, &c, 1, 20);
    mt_wrvr_1s(qts, &c, 0, 0xe7);
    dtr_set(qts, &c, true);
    qtest_writel(qts, c.base + DEV_INSTR_RD, INSTR_OCTAL);
    /* Read ID in 8D: no address, 8 dummy cycles */
    stig_8d(qts, &c, CMD_OPCODE(RDID) | CMD_RD(6) | CMD_DUMMY(8), RDID);
    g_assert_cmphex(qtest_readl(qts, c.base + CMD_RD_LO), ==, 0x101b5b2c);
    g_assert_cmphex(qtest_readl(qts, c.base + CMD_RD_HI) & 0xffff, ==,
                    0x0041);
    /* Read Status in 8D: no address, 8 dummy cycles, 2 bytes */
    stig_8d(qts, &c, CMD_OPCODE(WREN), WREN);
    stig_8d(qts, &c, CMD_OPCODE(RDSR) | CMD_RD(2) | CMD_DUMMY(8), RDSR);
    g_assert_cmphex(qtest_readl(qts, c.base + CMD_RD_LO) & 0xffff, ==,
                    0x0202);
    /* 0xFD with 20 dummy cycles reads the data, 16 do not */
    ext_set(qts, &c, EXT_READ_LSB, MT_DTR_RD);
    qtest_writel(qts, c.base + DEV_INSTR_RD,
                 MT_DTR_RD | INSTR_OCTAL | INSTR_DUMMY(20));
    g_assert_cmphex(qtest_readq(qts, c.data + T_ADDR), ==, pattern_8d[0]);
    g_assert_cmphex(qtest_readq(qts, c.data + T_ADDR + 8), ==,
                    pattern_8d[1]);
    qtest_writel(qts, c.base + DEV_INSTR_RD,
                 MT_DTR_RD | INSTR_OCTAL | INSTR_DUMMY(16));
    g_assert_cmphex(qtest_readq(qts, c.data + T_ADDR), !=, pattern_8d[0]);

    /* micron_st_nor_octal_dtr_dis(): FFh, 1Fh from 00h, in 8D */
    qtest_writel(qts, c.base + CMD_ADDR, 0);
    qtest_writel(qts, c.base + CMD_WR_LO, 0x1fff);
    stig_8d(qts, &c, CMD_OPCODE(MT_WRVR) | CMD_ADDR_EN(4) | CMD_WR(2),
            MT_WRVR);
    dtr_set(qts, &c, false);
    test_ospi_id(qts, &c);
    ospi_setup(qts, &c);        /* 1S instruction type for the STIG too */
    g_assert_cmphex(mt_rdvr_1s(qts, &c, 0), ==, 0x1fff);
    g_assert_cmphex(qtest_readq(qts, c.data + T_ADDR), ==, pattern_8d[0]);
    qtest_quit(qts);

    close(fd);
    unlink(path);
    g_free(path);
}

/*
 * The flashes write their image back in the order the guest changed it,
 * and all of it is in the image file once the VM stops and once QEMU
 * exits, also with programs queued behind a 64 MiB bulk erase. A mirror
 * of each flash, kept by the test, is compared with the whole image file.
 */
#define BE                  0xc7

typedef struct SyncFlash {
    const OspiCase *c;
    uint32_t sector;
    char *img;
    uint8_t *mirror;
} SyncFlash;

static void sync_erase(QTestState *qts, SyncFlash *f, uint8_t op,
                       uint32_t addr)
{
    stig_wren(qts, f->c);
    if (op == BE) {
        stig(qts, f->c, CMD_OPCODE(BE));
        memset(f->mirror, 0xff, FLASH_SIZE);
    } else {
        qtest_writel(qts, f->c->base + CMD_ADDR, addr);
        stig(qts, f->c, CMD_OPCODE(op) | CMD_ADDR_EN(4));
        memset(f->mirror + addr, 0xff, f->sector);
    }
}

static void sync_prog(QTestState *qts, SyncFlash *f, uint32_t addr,
                      uint64_t v)
{
    stig_wren(qts, f->c);
    qtest_writel(qts, f->c->base + CMD_ADDR, addr);
    qtest_writel(qts, f->c->base + CMD_WR_LO, (uint32_t)v);
    qtest_writel(qts, f->c->base + CMD_WR_HI, v >> 32);
    stig(qts, f->c, CMD_OPCODE(PP4) | CMD_ADDR_EN(4) | CMD_WR(8));
    for (int i = 0; i < 8; i++) {
        f->mirror[addr + i] &= v >> (8 * i);
    }
}

/* 16 programs in the sector at addr, one per 4 KiB, each its own value */
static void sync_prog_sector(QTestState *qts, SyncFlash *f, uint32_t addr,
                             uint64_t seed)
{
    for (int i = 0; i < 16; i++) {
        sync_prog(qts, f, addr + i * (f->sector / 16) + 8 * i,
                  seed * 0x0101010101010101ULL + i);
    }
}

static void sync_check(SyncFlash *f)
{
    g_autofree uint8_t *buf = g_malloc(FLASH_SIZE);
    int fd = open(f->img, O_RDONLY);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(pread(fd, buf, FLASH_SIZE, 0), ==, FLASH_SIZE);
    close(fd);
    if (memcmp(buf, f->mirror, FLASH_SIZE)) {
        for (uint32_t i = 0; i < FLASH_SIZE; i++) {
            if (buf[i] != f->mirror[i]) {
                g_test_message("%s: image byte 0x%x", f->c->name, i);
                g_assert_cmphex(buf[i], ==, f->mirror[i]);
            }
        }
    }
}

static void test_ospi_sync_stop_exit(void)
{
    SyncFlash fl[2] = {
        { &cases[0], 256 * 1024, make_image(), g_malloc0(FLASH_SIZE) },
        { &cases[1], 64 * 1024, make_image(), g_malloc0(FLASH_SIZE) },
    };
    QTestState *qts = start(fl[0].img, fl[1].img);

    for (int i = 0; i < 2; i++) {
        ospi_setup(qts, fl[i].c);
    }

    /* ospi0: erase, program, erase again and program the same sector */
    sync_erase(qts, &fl[0], SE4, T_ADDR);
    sync_prog_sector(qts, &fl[0], T_ADDR, 0x11);
    sync_erase(qts, &fl[0], SE4, T_ADDR);
    sync_prog_sector(qts, &fl[0], T_ADDR, 0x22);
    /* ospi1: program, then a bulk erase and programs right behind it */
    sync_prog_sector(qts, &fl[1], T_ADDR, 0x33);
    sync_erase(qts, &fl[1], BE, 0);
    sync_prog_sector(qts, &fl[1], T_ADDR, 0x44);
    sync_prog_sector(qts, &fl[1], 0, 0x55);

    /* By the time "stop" returns the images hold all of it */
    qtest_qmp_assert_success(qts, "{ 'execute': 'stop' }");
    sync_check(&fl[0]);
    sync_check(&fl[1]);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");

    /* Then the same the other way round, and QEMU quits at once */
    sync_prog_sector(qts, &fl[0], 0, 0x66);
    sync_erase(qts, &fl[0], BE, 0);
    sync_prog_sector(qts, &fl[0], T_ADDR + fl[0].sector, 0x77);
    sync_erase(qts, &fl[1], SE4, T_ADDR);
    sync_prog_sector(qts, &fl[1], T_ADDR, 0x88);
    sync_erase(qts, &fl[1], SE4, T_ADDR);
    sync_prog_sector(qts, &fl[1], T_ADDR, 0x99);
    qtest_quit(qts);

    for (int i = 0; i < 2; i++) {
        sync_check(&fl[i]);
        unlink(fl[i].img);
        g_free(fl[i].img);
        g_free(fl[i].mirror);
    }
}

/*
 * Chip select held: the test takes ospi0's sysbus outputs (its interrupt
 * and chip selects; qtest intercepts them) and drives the flash's CS#
 * itself, so a page program stays open after its STIG transfer and the
 * page is still dirty when the VM stops, is saved or QEMU quits.
 */
#define OSPI0_PATH          "/machine/soc/ospi0"
#define FLASH0_PATH         OSPI0_PATH "/spi0/child[0]"
#define BE_LOOPS            32

static void flash0_cs(QTestState *qts, int level)
{
    qtest_set_irq_in(qts, FLASH0_PATH, "ssi-gpio-cs", 0, level);
}

/* ospi0: WREN, then an 8-byte page program left open (CS# held low) */
static void sync_prog_open(QTestState *qts, SyncFlash *f, uint32_t addr,
                           uint64_t v)
{
    flash0_cs(qts, 0);
    stig_wren(qts, f->c);
    flash0_cs(qts, 1);
    flash0_cs(qts, 0);
    qtest_writel(qts, f->c->base + CMD_ADDR, addr);
    qtest_writel(qts, f->c->base + CMD_WR_LO, (uint32_t)v);
    qtest_writel(qts, f->c->base + CMD_WR_HI, v >> 32);
    stig(qts, f->c, CMD_OPCODE(PP4) | CMD_ADDR_EN(4) | CMD_WR(8));
    for (int i = 0; i < 8; i++) {
        f->mirror[addr + i] &= v >> (8 * i);
    }
}

/* QEMU's peak resident memory in KiB, 0 where /proc does not tell */
static uint64_t vm_hwm_kib(QTestState *qts)
{
    g_autofree char *path = g_strdup_printf("/proc/%d/status",
                                            (int)qtest_pid(qts));
    g_autofree char *buf = NULL;
    char *p;

    if (!g_file_get_contents(path, &buf, NULL, NULL)) {
        return 0;
    }
    p = strstr(buf, "VmHWM:");
    return p ? strtoull(p + strlen("VmHWM:"), NULL, 10) : 0;
}

static void test_ospi_sync_cs_held(void)
{
    SyncFlash fl[2] = {
        { &cases[0], 256 * 1024, make_image(), g_malloc0(FLASH_SIZE) },
        { &cases[1], 64 * 1024, make_image(), g_malloc0(FLASH_SIZE) },
    };
    QTestState *qts = start(fl[0].img, fl[1].img);
    uint64_t hwm;

    for (int i = 0; i < 2; i++) {
        ospi_setup(qts, fl[i].c);
    }
    /* erased first, so the open page programs change the image */
    sync_erase(qts, &fl[0], SE4, T_ADDR);
    sync_erase(qts, &fl[0], SE4, 0);
    qtest_irq_intercept_out_named(qts, OSPI0_PATH, "sysbus-irq");

    /* A stop with ospi0's page program still open: the page is in */
    sync_prog_open(qts, &fl[0], T_ADDR + 0x10, 0x1122334455667788ULL);
    qtest_qmp_assert_success(qts, "{ 'execute': 'stop' }");
    sync_check(&fl[0]);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    flash0_cs(qts, 1);

    /*
     * ospi1: bulk erases in a row, a program behind each. The image
     * write-back keeps one chunk, not a 64 MiB copy per erase. The bound
     * only catches the old FIFO of 64 MiB copies, and only when four or
     * more of them were alive at once (likely, but up to timing): the
     * bitmap keeps far below it whatever happens.
     */
    hwm = vm_hwm_kib(qts);
    for (int i = 0; i < BE_LOOPS; i++) {
        sync_erase(qts, &fl[1], BE, 0);
        sync_prog(qts, &fl[1], T_ADDR + i * 0x1000,
                  0xa5a5a5a5a5a5a5a5ULL ^ i);
    }
    if (hwm) {
        g_assert_cmpuint(vm_hwm_kib(qts) - hwm, <, 256 * 1024);
    }

    /* QEMU quits with ospi0's page program open: the page is in */
    sync_prog_open(qts, &fl[0], 0x100, 0x0f1e2d3c4b5a6978ULL);
    qtest_quit(qts);

    for (int i = 0; i < 2; i++) {
        sync_check(&fl[i]);
        unlink(fl[i].img);
        g_free(fl[i].img);
        g_free(fl[i].mirror);
    }
}

/*
 * savevm with ospi0's page program open: the stop before the drain writes
 * the page out, so the save does not wait on a parked write. -snapshot
 * puts a qcow2 overlay over both images, so savevm can store a snapshot.
 */
static void test_ospi_sync_savevm(void)
{
    SyncFlash f = { &cases[0], 256 * 1024, make_image(),
                    g_malloc0(FLASH_SIZE) };
    g_autofree char *img1 = make_image();
    QTestState *qts = qtest_initf("-machine j784s4-evm -snapshot "
                                  "-drive if=mtd,index=0,format=raw,file=%s "
                                  "-drive if=mtd,index=1,format=raw,file=%s",
                                  f.img, img1);
    char *r;

    ospi_setup(qts, f.c);
    stig_erase(qts, f.c, T_ADDR);
    qtest_irq_intercept_out_named(qts, OSPI0_PATH, "sysbus-irq");
    sync_prog_open(qts, &f, T_ADDR, 0x0123456789abcdefULL);
    /* (code that waits on a parked write here hangs: a meson timeout) */
    r = qtest_hmp(qts, "savevm s1");
    g_assert_cmpstr(r, ==, "");
    g_free(r);
    r = qtest_hmp(qts, "info snapshots");
    g_assert_nonnull(strstr(r, "s1"));
    g_free(r);
    flash0_cs(qts, 1);
    qtest_quit(qts);

    /* the overlay took the writes: the image file itself is still blank */
    memset(f.mirror, 0, FLASH_SIZE);
    sync_check(&f);
    unlink(f.img);
    unlink(img1);
    g_free(f.img);
    g_free(f.mirror);
}

/*
 * Writes made while the VM is stopped (qtest here, monitor or gdbstub in
 * use) get no vm stop after them: the shutdown notifier writes them out
 * when QEMU quits (qemu_cleanup's drain, which waits for this flash's
 * writes, comes after it). Two bulk erases (64 chunks each) with
 * programs behind them and a page program left open; the quit follows
 * the last erase and its two programs at once, so most of its chunks are
 * still to be written.
 */
static void test_ospi_sync_stopped_quit(void)
{
    SyncFlash fl[2] = {
        { &cases[0], 256 * 1024, make_image(), g_malloc0(FLASH_SIZE) },
        { &cases[1], 64 * 1024, make_image(), g_malloc0(FLASH_SIZE) },
    };
    QTestState *qts = start(fl[0].img, fl[1].img);

    for (int i = 0; i < 2; i++) {
        ospi_setup(qts, fl[i].c);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'stop' }");

    sync_erase(qts, &fl[0], BE, 0);
    sync_prog_sector(qts, &fl[0], T_ADDR, 0x12);
    qtest_irq_intercept_out_named(qts, OSPI0_PATH, "sysbus-irq");
    sync_prog_open(qts, &fl[0], T_ADDR + fl[0].sector + 0x40,
                   0x8899aabbccddeeffULL);
    sync_erase(qts, &fl[1], BE, 0);
    sync_prog(qts, &fl[1], T_ADDR, 0x3456789abcdef012ULL);
    sync_prog(qts, &fl[1], FLASH_SIZE - 8, 0x56789abcdef01234ULL);
    qtest_quit(qts);

    for (int i = 0; i < 2; i++) {
        sync_check(&fl[i]);
        unlink(fl[i].img);
        g_free(fl[i].img);
        g_free(fl[i].mirror);
    }
}

/* ospi0 with its chip selects taken by the test: WREN, then SE4 at addr */
static void flash0_erase(QTestState *qts, SyncFlash *f, uint32_t addr)
{
    flash0_cs(qts, 0);
    stig_wren(qts, f->c);
    flash0_cs(qts, 1);
    flash0_cs(qts, 0);
    qtest_writel(qts, f->c->base + CMD_ADDR, addr);
    stig(qts, f->c, CMD_OPCODE(SE4) | CMD_ADDR_EN(4));
    flash0_cs(qts, 1);
    memset(f->mirror + addr, 0xff, f->sector);
}

/* qemu-img with the given arguments; it must succeed */
static void G_GNUC_PRINTF(1, 2) run_qemu_img(const char *fmt, ...)
{
    char *img = realpath(getenv("QTEST_QEMU_IMG"), NULL);
    g_autofree char *args = NULL;
    g_autofree char *cli = NULL;
    g_autofree char *out = NULL;
    g_autofree char *errout = NULL;
    GError *err = NULL;
    va_list ap;
    int rc;

    va_start(ap, fmt);
    args = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    g_assert_nonnull(img);
    cli = g_strdup_printf("%s %s", img, args);
    free(img);
    g_assert_true(g_spawn_command_line_sync(cli, &out, &errout, &rc, &err));
    g_assert_no_error(err);
    if (!g_spawn_check_exit_status(rc, &err)) {
        g_test_message("%s: %s", cli, errout);
        g_assert_no_error(err);
    }
}

/*
 * savevm of a VM that is stopped already, so no vm stop handler runs: a
 * bulk erase and programs made while it is stopped, one page program
 * left open, are all in the snapshot. ospi0's image is a qcow2 file.
 * After the save the open program ends and a sector is erased. After
 * the quit, the image as it is now and snapshot s1 (qemu-img snapshot
 * -a) are converted to raw and each compared with its mirror.
 */
static void test_ospi_sync_savevm_stopped(void)
{
    SyncFlash f = { &cases[0], 256 * 1024, make_image(),
                    g_malloc0(FLASH_SIZE) };
    g_autofree char *qcow = make_image();
    g_autofree uint8_t *at_save = g_malloc(FLASH_SIZE);
    QTestState *qts;
    char *r;

    if (!have_qemu_img()) {
        g_test_skip("QTEST_QEMU_IMG not set: the test needs a qcow2 image");
        goto out;
    }
    g_assert_true(mkimg(qcow, "qcow2", FLASH_SIZE >> 20));
    qts = qtest_initf("-machine j784s4-evm "
                      "-drive if=mtd,index=0,format=qcow2,file=%s", qcow);

    ospi_setup(qts, f.c);
    qtest_qmp_assert_success(qts, "{ 'execute': 'stop' }");
    sync_erase(qts, &f, BE, 0);
    sync_prog_sector(qts, &f, T_ADDR, 0x5a);
    qtest_irq_intercept_out_named(qts, OSPI0_PATH, "sysbus-irq");
    sync_prog_open(qts, &f, FLASH_SIZE - 0x100, 0x0123456789abcdefULL);
    r = qtest_hmp(qts, "savevm s1");
    g_assert_cmpstr(r, ==, "");
    g_free(r);
    memcpy(at_save, f.mirror, FLASH_SIZE);

    flash0_cs(qts, 1);
    flash0_erase(qts, &f, T_ADDR);
    qtest_quit(qts);

    /* the image now: T_ADDR's sector erased again */
    run_qemu_img("convert -f qcow2 -O raw %s %s", qcow, f.img);
    sync_check(&f);
    /* snapshot s1: the programs in T_ADDR's sector, the open page */
    run_qemu_img("snapshot -a s1 %s", qcow);
    run_qemu_img("convert -f qcow2 -O raw %s %s", qcow, f.img);
    memcpy(f.mirror, at_save, FLASH_SIZE);
    sync_check(&f);

out:
    unlink(f.img);
    unlink(qcow);
    g_free(f.img);
    g_free(f.mirror);
}

/*
 * More flashes on the other chip selects (TRM SPRUJ52E 1.2.39 "OSPI
 * supports up to 4 devices"; 12.3.2.1.1: MCU_FSS0_OSPI0 has four chip
 * selects, MCU_FSS0_OSPI1 two; 12.3.2.2 Table 12-211 N_SS_OUT0-3 and
 * N_SS_OUT0-1): ospi0-cs1-flash=mt25qu512a (backed by -drive
 * if=mtd,index=2), ospi0-cs3-flash=mt35xu01g (blank), ospi1-cs1-flash=
 * s28hs512t (index 5). CONFIG PERIPH_CS_LINES with PERIPH_SEL_DEC 0
 * (one of four selects low: xxx0 CS0, xx01 CS1, x011 CS2, 0111 CS3)
 * picks the flash a STIG Read ID and a direct read reach; CS2 of ospi0
 * has none. The board's flash stays on chip select 0 of each.
 */
#define CFG_CS_SHIFT        10
#define CFG_CS_MASK         (0xfu << CFG_CS_SHIFT)
#define CS_PATTERN0         0x1122334455667788ULL
#define CS_PATTERN1         0x99aabbccddeeff00ULL

static void ospi_select(QTestState *qts, const OspiCase *c, uint32_t lines)
{
    uint32_t v = qtest_readl(qts, c->base + CONFIG);

    qtest_writel(qts, c->base + CONFIG,
                 (v & ~CFG_CS_MASK) | (lines << CFG_CS_SHIFT));
    g_assert_cmphex((qtest_readl(qts, c->base + CONFIG) & CFG_CS_MASK) >>
                    CFG_CS_SHIFT, ==, lines);
}

static int cs_image(const uint64_t pattern, char **path)
{
    int fd = g_file_open_tmp("qtest-j784s4-ospi-cs-XXXXXX", path, NULL);
    uint64_t q = cpu_to_le64(pattern);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, FLASH_SIZE), ==, 0);
    g_assert_cmpint(pwrite(fd, &q, 8, 0), ==, 8);
    return fd;
}

static void test_ospi_chip_selects(void)
{
    static const OspiCase mt25_on_0 = {
        "ospi0", 0x47040000ULL, 0x500000000ULL,
        { 0x20, 0xbb, 0x20, 0x10, 0x44, 0x00 }, false, false,
    };
    static const OspiCase mt35_on_0 = {
        "ospi0", 0x47040000ULL, 0x500000000ULL,
        { 0x2c, 0x5b, 0x1b, 0x10, 0x41, 0x00 }, false, false,
    };
    static const OspiCase s28_on_1 = {
        "ospi1", 0x47050000ULL, 0x700000000ULL,
        { 0x34, 0x5b, 0x1a, 0x0f, 0x03, 0x90 }, false, false,
    };
    char *path0 = NULL, *path1 = NULL;
    int fd0 = cs_image(CS_PATTERN0, &path0);
    int fd1 = cs_image(CS_PATTERN1, &path1);
    QTestState *qts;
    uint32_t id;

    qts = qtest_initf("-machine j784s4-evm,ospi0-cs1-flash=mt25qu512a,"
                      "ospi0-cs3-flash=mt35xu01g,ospi1-cs1-flash=s28hs512t "
                      "-drive if=mtd,index=2,format=raw,file=%s "
                      "-drive if=mtd,index=5,format=raw,file=%s",
                      path0, path1);

    /* reset: PERIPH_CS_LINES 0000 selects CS0, the board's flashes */
    test_ospi_id(qts, &cases[0]);
    test_ospi_id(qts, &cases[1]);

    /* ospi0: CS1, CS3, then CS2 (nothing there), then CS0 again */
    ospi_select(qts, &cases[0], 0xd);
    test_ospi_id(qts, &mt25_on_0);
    ospi_select(qts, &cases[0], 0x7);
    test_ospi_id(qts, &mt35_on_0);
    ospi_select(qts, &cases[0], 0xb);
    stig(qts, &cases[0], CMD_OPCODE(RDID) | CMD_RD(3));
    id = qtest_readl(qts, cases[0].base + CMD_RD_LO) & 0xffffff;
    g_assert_true(id == 0 || id == 0xffffff);
    ospi_select(qts, &cases[0], 0xe);
    test_ospi_id(qts, &cases[0]);

    /* ospi0 CS1's flash holds its drive (index 2): STIG and direct reads */
    ospi_select(qts, &cases[0], 0xd);
    ospi_setup(qts, &cases[0]);
    g_assert_cmphex(stig_read(qts, &cases[0], READ4, 0, 8, 0), ==,
                    CS_PATTERN0);
    g_assert_cmphex(qtest_readq(qts, cases[0].data), ==, CS_PATTERN0);
    /* CS0's S28HS512T (no drive) is blank there */
    ospi_select(qts, &cases[0], 0xe);
    g_assert_cmphex(qtest_readq(qts, cases[0].data), ==, UINT64_MAX);

    /* ospi1: CS1 holds the S28HS512T and its drive (index 5) */
    ospi_select(qts, &cases[1], 0xd);
    test_ospi_id(qts, &s28_on_1);
    ospi_setup(qts, &cases[1]);
    g_assert_cmphex(qtest_readq(qts, cases[1].data), ==, CS_PATTERN1);
    ospi_select(qts, &cases[1], 0xe);
    test_ospi_id(qts, &cases[1]);
    g_assert_cmphex(qtest_readq(qts, cases[1].data), ==, UINT64_MAX);
    qtest_quit(qts);

    /* without the properties chip selects 1-3 have no flash (TI's EVM) */
    qts = qtest_init("-machine j784s4-evm");
    for (int k = 0; k < 2; k++) {
        ospi_select(qts, &cases[k], 0xd);
        stig(qts, &cases[k], CMD_OPCODE(RDID) | CMD_RD(3));
        id = qtest_readl(qts, cases[k].base + CMD_RD_LO) & 0xffffff;
        g_assert_true(id == 0 || id == 0xffffff);
    }
    qtest_quit(qts);

    close(fd0);
    close(fd1);
    unlink(path0);
    unlink(path1);
    g_free(path0);
    g_free(path1);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-ospi/stig-dac-indac-persistence", test_ospi_all);
    qtest_add_func("/j784s4-ospi/no-drive", test_ospi_no_drive);
    qtest_add_func("/j784s4-ospi/s28hs512t-8d-8d-8d", test_ospi_8d);
    qtest_add_func("/j784s4-ospi/s28hs512t-8d-latency",
                   test_ospi_8d_latency);
    qtest_add_func("/j784s4-ospi/s28hs512t-8d-reg-latency",
                   test_ospi_8d_reg_latency);
    qtest_add_func("/j784s4-ospi/s28hs01gt", test_ospi_s28hs01gt);
    qtest_add_func("/j784s4-ospi/mt35xu01g", test_ospi_mt35xu01g);
    qtest_add_func("/j784s4-ospi/chip-selects", test_ospi_chip_selects);
    qtest_add_func("/j784s4-ospi/sync-stop-exit", test_ospi_sync_stop_exit);
    qtest_add_func("/j784s4-ospi/sync-cs-held-bulk-erases",
                   test_ospi_sync_cs_held);
    qtest_add_func("/j784s4-ospi/sync-savevm", test_ospi_sync_savevm);
    qtest_add_func("/j784s4-ospi/sync-stopped-quit",
                   test_ospi_sync_stopped_quit);
    qtest_add_func("/j784s4-ospi/sync-savevm-stopped",
                   test_ospi_sync_savevm_stopped);

    return g_test_run();
}
