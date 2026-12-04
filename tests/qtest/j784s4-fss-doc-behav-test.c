/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: TI J784S4 MCU_FSS0, behaviours of TRM 12.3.1 (Flash Subsystem)
 * not shown by the area's other cases: the two FSS paths, each on its own
 * flash and both at once; 32-byte block copy through the data windows;
 * FSS0 over OSPI0 with the HyperBus interface's LPSC off; execute in place
 * on both paths; an FSS path whose interface's LPSC is off reaches no
 * flash; the OTFA's write protection and the ECC write check on the
 * one FSS0 path at once.
 *
 * Sources: TRM SPRUJ52E 12.3.1.1 (FSS0 reaches OSPI0 or HyperBus, FSS1
 * only OSPI1), 12.3.1.1.1 (XIP and 32-byte block copy), 12.3.1.3.1 (the two
 * paths can be used simultaneously), 12.3.1.3.5 Table 12-208 (the regions:
 * FSS0 region 0 4_0000_0000h, boot space 5000_0000h; FSS1 region 0
 * 6_0000_0000h, boot space 5800_0000h), 12.3.1.4.3 (only the interface in
 * use has to be enabled), 12.3.1.3.3 (both paths, FSS0 and FSS1, support
 * XIP and BC modes); TRM 5.2.2 Table 5-13 (WKUP_PSC0 LPSC 10
 * mcu_ospi_0, 12 mcu_hyperbus); register workbook sheet 118 (MCU_FSS0
 * SYSCONFIG HB_OSPI "1 select hb path. 0 select ospi path") and sheet 121
 * (OSPI_FLASH_CFG_CONFIG_REG reset 80780081h).
 *
 * The flashes are blank (FFh) without -drive; a word written through a
 * controller's own window (region 3) programs its flash.
 *
 * The XIP case runs A72 core 0 under TCG (as j784s4-a72ss-doc-behav-test.c)
 * on a stub in MSMC SRAM that calls whatever address the test puts in its
 * mailbox; the code it calls sits in the flash and is fetched through the
 * FSS data windows. Sources (aarch64-linux-gnu-as, objcopy -O binary):
 *
 *   MSMC stub, at 7000_0000h, mailbox 7000_2000h:
 *   _start: movz x2, #0x7000, lsl #16; movk x2, #0x2000   // mailbox
 *   wait:   ldr w3, [x2, #4]                              // GO
 *           cbz w3, wait
 *           ldr x5, [x2, #0x10]                           // target
 *           blr x5
 *           str wzr, [x2, #4]                             // GO = 0: done
 *           dsb sy
 *           b wait
 *
 *   flash code, at the offset the test names:
 *           adr x7, .                                     // its own PC
 *           str x7, [x2, #0x20]
 *           movz w6, #<tag>
 *           str w6, [x2, #0x0c]
 *           ret
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define FSS             0x47000000ULL
#define FSS_SYSCONFIG   0x04
#define HB_OSPI         0x2u

#define OSPI0           0x47040000ULL
#define OSPI0_R3        0x500000000ULL      /* OSPI0's own window */
#define OSPI1_R3        0x700000000ULL      /* OSPI1's own window */
#define FSS0_R0         0x400000000ULL
#define FSS0_BOOT       0x50000000ULL
#define FSS1_R0         0x600000000ULL
#define FSS1_BOOT       0x58000000ULL

#define WKUP_PSC        0x42000000ULL
#define MDSTAT(n)       (0x800 + 4 * (n))
#define MDCTL(n)        (0xa00 + 4 * (n))
#define PTCMD           0x120
#define LPSC_OSPI0      10
#define LPSC_OSPI1      11
#define LPSC_HYPERBUS   12

/*
 * FSS1 reaches OSPI1 only (12.3.1.1), FSS0 OSPI0 (with HB_OSPI 0); the
 * two paths work side by side (12.3.1.3.1), and FSS0's path select leaves
 * FSS1 alone.
 */
static void test_two_paths(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writel(q, OSPI0_R3 + 0x1000, 0x00000a0a);
    qtest_writel(q, OSPI1_R3 + 0x1000, 0x00000b0b);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x1000), ==, 0x00000a0a);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x1000), ==, 0x00000a0a);
    g_assert_cmphex(qtest_readl(q, FSS1_R0 + 0x1000), ==, 0x00000b0b);
    g_assert_cmphex(qtest_readl(q, FSS1_BOOT + 0x1000), ==, 0x00000b0b);

    /* both paths in turn, each write lands on its own flash */
    for (uint32_t i = 0; i < 8; i++) {
        qtest_writel(q, FSS0_R0 + 0x2000 + 4 * i, 0x00c00000 | i);
        qtest_writel(q, FSS1_R0 + 0x2000 + 4 * i, 0x00d00000 | i);
    }
    for (uint32_t i = 0; i < 8; i++) {
        g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x2000 + 4 * i), ==,
                        0x00c00000 | i);
        g_assert_cmphex(qtest_readl(q, OSPI1_R3 + 0x2000 + 4 * i), ==,
                        0x00d00000 | i);
        g_assert_cmphex(qtest_readl(q, FSS1_BOOT + 0x2000 + 4 * i), ==,
                        0x00d00000 | i);
        g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x2000 + 4 * i), ==,
                        0x00c00000 | i);
    }

    /* HB_OSPI 1: FSS0 leaves OSPI0; FSS1 still reads OSPI1 */
    qtest_writel(q, FSS + FSS_SYSCONFIG, HB_OSPI);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x1000), !=, 0x00000a0a);
    g_assert_cmphex(qtest_readl(q, FSS1_R0 + 0x1000), ==, 0x00000b0b);
    g_assert_cmphex(qtest_readl(q, FSS1_BOOT + 0x1000), ==, 0x00000b0b);
    qtest_writel(q, FSS + FSS_SYSCONFIG, 0);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x1000), ==, 0x00000a0a);
    qtest_quit(q);
}

/* 32-byte block copy (12.3.1.1.1) through each path's windows */
static void test_block_copy(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint8_t want0[32], want1[32], got[32];

    for (int i = 0; i < 32; i++) {
        want0[i] = 0x10 + i;
        want1[i] = 0x80 + i;
    }
    qtest_memwrite(q, OSPI0_R3 + 0x3020, want0, sizeof(want0));
    qtest_memwrite(q, OSPI1_R3 + 0x3020, want1, sizeof(want1));

    qtest_memread(q, FSS0_R0 + 0x3020, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), want0, sizeof(want0));
    qtest_memread(q, FSS0_BOOT + 0x3020, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), want0, sizeof(want0));
    qtest_memread(q, FSS1_R0 + 0x3020, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), want1, sizeof(want1));
    qtest_memread(q, FSS1_BOOT + 0x3020, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), want1, sizeof(want1));
    qtest_quit(q);
}

static void lpsc(QTestState *q, int n, uint32_t next)
{
    qtest_writel(q, WKUP_PSC + MDCTL(n), next);
    qtest_writel(q, WKUP_PSC + PTCMD, 1);                   /* GO0 */
    g_assert_cmphex(qtest_readl(q, WKUP_PSC + MDSTAT(n)) & 0x1f, ==, next);
}

/*
 * 12.3.1.4.3: FSS0 serves OSPI0 or HyperBus and only the interface in use
 * has to be enabled: OSPI0's LPSC on, HyperBus's off, FSS0 works.
 */
static void test_interface_power(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,psc-gate=on");

    lpsc(q, LPSC_OSPI0, 3);                                 /* Enable */
    lpsc(q, LPSC_HYPERBUS, 0);                              /* SwRstDisable */
    g_assert_cmphex(qtest_readl(q, OSPI0), ==, 0x80780081); /* CONFIG */
    qtest_writel(q, OSPI0_R3 + 0x4000, 0x5a5a0000);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x4000), ==, 0x5a5a0000);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x4000), ==, 0x5a5a0000);
    qtest_writel(q, FSS0_R0 + 0x4004, 0x0000a5a5);
    g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x4004), ==, 0x0000a5a5);
    qtest_quit(q);
}

#define STUB_BASE       0x70000000ULL
#define MBOX            0x70002000ULL
#define MB_GO           0x04
#define MB_TAG          0x0c
#define MB_TARGET       0x10
#define MB_PC           0x20

static const uint32_t xip_stub[] = {
    0xd2ae0002,     /* movz x2, #0x7000, lsl #16 */
    0xf2840002,     /* movk x2, #0x2000 */
    0xb9400443,     /* wait: ldr w3, [x2, #4] */
    0x34ffffe3,     /* cbz w3, wait */
    0xf9400845,     /* ldr x5, [x2, #0x10] */
    0xd63f00a0,     /* blr x5 */
    0xb900045f,     /* str wzr, [x2, #4] */
    0xd5033f9f,     /* dsb sy */
    0x17fffffa,     /* b wait */
};

/* movz w6, #tag */
#define MOVZ_W6(tag)    (0x52800006u | ((uint32_t)(tag) << 5))

static void xip_put(QTestState *q, uint64_t r3, uint32_t off, uint16_t tag)
{
    const uint32_t code[] = {
        0x10000007,     /* adr x7, . */
        0xf9001047,     /* str x7, [x2, #0x20] */
        MOVZ_W6(tag),   /* movz w6, #tag */
        0xb9000c46,     /* str w6, [x2, #0x0c] */
        0xd65f03c0,     /* ret */
    };

    for (unsigned i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(q, r3 + off + 4 * i, code[i]);
    }
}

/* A72 core 0 calls @addr; the flash code there leaves its tag and PC */
static void xip_call(QTestState *q, uint64_t addr, uint16_t tag)
{
    gint64 end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;

    qtest_writel(q, MBOX + MB_TAG, 0);
    qtest_writeq(q, MBOX + MB_PC, 0);
    qtest_writeq(q, MBOX + MB_TARGET, addr);
    qtest_writel(q, MBOX + MB_GO, 1);
    while (qtest_readl(q, MBOX + MB_GO) != 0) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    g_assert_cmphex(qtest_readl(q, MBOX + MB_TAG), ==, tag);
    g_assert_cmphex(qtest_readq(q, MBOX + MB_PC), ==, addr);
}

/*
 * 12.3.1.1.1 and 12.3.1.3.3: execute in place on both paths. The code is
 * programmed into OSPI0's and OSPI1's flashes through the controllers' own
 * windows and run by the A72 straight from FSS0's and FSS1's region 0 and
 * boot space; the PC it reports is the window address it was fetched from.
 */
static void test_xip(void)
{
    char *stub_path;
    GError *err = NULL;
    QTestState *q;
    int fd;

    fd = g_file_open_tmp("j784s4-fss-xip-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, xip_stub, sizeof(xip_stub)) == sizeof(xip_stub));
    close(fd);

    q = qtest_initf("-machine j784s4-evm -accel tcg "
                    "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                    stub_path, (uint64_t)STUB_BASE);
    xip_put(q, OSPI0_R3, 0x5000, 0x0a0a);
    xip_put(q, OSPI1_R3, 0x5000, 0x0b0b);

    xip_call(q, FSS0_BOOT + 0x5000, 0x0a0a);
    xip_call(q, FSS0_R0 + 0x5000, 0x0a0a);
    xip_call(q, FSS1_BOOT + 0x5000, 0x0b0b);
    xip_call(q, FSS1_R0 + 0x5000, 0x0b0b);

    qtest_quit(q);
    unlink(stub_path);
    g_free(stub_path);
}

/*
 * 12.3.1.4.3: software enables the interface's LPSC before FSS
 * transactions use it; a transaction to a powered-down interface is
 * blocked. psc-gate=on: through a path whose interface's LPSC is not in
 * Enable a read gives 0 and a write leaves the flash alone (HW-VERIFY(psc)
 * in hw/misc/ti-k3-fss.c: what a blocked access returns TI does not say);
 * once the LPSC is enabled the same window shows the flash. psc-gate=log
 * passes the access.
 */
static void test_interface_power_off(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,psc-gate=on");

    /* the controllers' own windows (region 3) are not FSS paths */
    qtest_writel(q, OSPI0_R3 + 0x5000, 0x0a0a5a5a);
    qtest_writel(q, OSPI1_R3 + 0x5000, 0x0b0b5a5a);

    /* FSS0 over OSPI0 with LPSC 10 in SwRstDisable */
    lpsc(q, LPSC_OSPI0, 0);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x5000), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x5000), ==, 0);
    qtest_writel(q, FSS0_R0 + 0x5004, 0x12345678);
    qtest_writel(q, FSS0_BOOT + 0x5008, 0x9abcdef0);
    g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x5004), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x5008), ==, 0xffffffff);
    /* Disable (2) is not Enable either */
    lpsc(q, LPSC_OSPI0, 2);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x5000), ==, 0);
    /* Enable: the path reaches the flash again */
    lpsc(q, LPSC_OSPI0, 3);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x5000), ==, 0x0a0a5a5a);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x5000), ==, 0x0a0a5a5a);
    qtest_writel(q, FSS0_R0 + 0x5004, 0x12345678);
    g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x5004), ==, 0x12345678);

    /* FSS1 over OSPI1, LPSC 11 off, then on */
    lpsc(q, LPSC_OSPI1, 0);
    g_assert_cmphex(qtest_readl(q, FSS1_R0 + 0x5000), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSS1_BOOT + 0x5000), ==, 0);
    qtest_writel(q, FSS1_R0 + 0x5004, 0x13579bdf);
    g_assert_cmphex(qtest_readl(q, OSPI1_R3 + 0x5004), ==, 0xffffffff);
    lpsc(q, LPSC_OSPI1, 3);
    g_assert_cmphex(qtest_readl(q, FSS1_R0 + 0x5000), ==, 0x0b0b5a5a);
    g_assert_cmphex(qtest_readl(q, FSS1_BOOT + 0x5000), ==, 0x0b0b5a5a);
    /* the FSS's own registers (LPSC 0) answer whatever the interfaces do */
    lpsc(q, LPSC_OSPI0, 0);
    qtest_writel(q, FSS + FSS_SYSCONFIG, HB_OSPI);
    g_assert_cmphex(qtest_readl(q, FSS + FSS_SYSCONFIG) & HB_OSPI, ==,
                    HB_OSPI);
    qtest_writel(q, FSS + FSS_SYSCONFIG, 0);
    qtest_quit(q);

    /* psc-gate=log: logged, not blocked */
    q = qtest_init("-machine j784s4-evm,psc-gate=log");
    qtest_writel(q, OSPI1_R3 + 0x5000, 0x0b0b5a5a);
    lpsc(q, LPSC_OSPI1, 0);
    g_assert_cmphex(qtest_readl(q, FSS1_R0 + 0x5000), ==, 0x0b0b5a5a);
    qtest_quit(q);
}

/*
 * 12.3.1.3.1 (Figure 12-135) and 12.3.1.1: FSS0's OSPI0 path takes the ECC
 * and the OTFA together, both in MCU_FSS0_FSAS0 on the one path. Both on
 * at once (OTFA CCFG MASTER_EN_RD with region 0 write protected over flash
 * [0, 1000h); FSAS SYSCONFIG ECC_EN with its ECC region [0, 2000h)), a
 * non-aligned word write through FSS0 region 0:
 *  - at 104h, inside both: the OTFA's write protection refuses it (ISR
 *    WRT_ERR0, IRQADDINFO0 104h) and the ECC check sees nothing;
 *  - at 1104h, outside the OTFA region but in the ECC region: the ECC write
 *    check refuses it (ECC_WRITE_NONALIGN, ERR_WRT_TYPE WRT_ERR_ADR);
 *  - at 3004h, outside both: it reaches the flash.
 * Register workbook sheet 119 (fss_fsas_genregs at 4701_0000h,
 * fss_fsas_otfa_regs at 4702_0000h). The ECC codes themselves and the
 * OTFA's authentication are not modelled.
 * HW-VERIFY(fss): the OTFA's write protection is checked before the FSAS ECC write check, so a write refused by the OTFA leaves no ECC write event; TI: Figure 12-135 puts both in the FSAS on one path and gives no order; check: on an EVM with both set as here, write a word at 4_0000_0104h and read 47010014h (bit 2 clear) and 47020008h (bit 8 set)
 */
#define FSAS_GEN        0x47010000ULL
#define G_SYSCONFIG     0x04
#define G_IRQ_RAW       0x14
#define G_ECC_RGSTRT    0x30
#define G_ECC_RGSIZ     0x34
#define G_ERR_WRT_TYPE  0x78
#define OTFA            0x47020000ULL
#define O_ISR           0x008
#define O_IS            0x00c
#define O_CCFG          0x018
#define O_RGCFG0        0x020
#define O_RGST0         0x028
#define O_RGSI0         0x02c
#define O_IRQADDINFO0   0x220

static void test_otfa_and_ecc(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writel(q, OTFA + O_RGST0, 0);
    qtest_writel(q, OTFA + O_RGSI0, 1);                 /* 4 KB */
    qtest_writel(q, OTFA + O_RGCFG0, 0x10);             /* WRT_PROTECT */
    qtest_writel(q, OTFA + O_CCFG, 0x80000000);         /* MASTER_EN_RD */
    qtest_writel(q, FSAS_GEN + G_ECC_RGSTRT, 0);
    qtest_writel(q, FSAS_GEN + G_ECC_RGSIZ, 2);         /* 8 KB */
    qtest_writel(q, FSAS_GEN + G_SYSCONFIG, 1);         /* ECC_EN */

    /* inside both: the OTFA refuses it first */
    qtest_writel(q, FSS0_R0 + 0x104, 0x11223344);
    g_assert_cmphex(qtest_readl(q, OTFA + O_ISR) & 0xf00, ==, 0x100);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IRQADDINFO0), ==, 0x104);
    g_assert_cmphex(qtest_readl(q, FSAS_GEN + G_IRQ_RAW) & 0x4, ==, 0);
    g_assert_cmphex(qtest_readl(q, FSAS_GEN + G_ERR_WRT_TYPE) >> 31, ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x104), ==, 0xffffffff);
    qtest_writel(q, OTFA + O_IS, 0x100);                /* clear WRT_ERR0 */

    /* outside the OTFA region, in the ECC region: the ECC check refuses */
    qtest_writel(q, FSS0_R0 + 0x1104, 0x55667788);
    g_assert_cmphex(qtest_readl(q, FSAS_GEN + G_IRQ_RAW) & 0x4, ==, 0x4);
    g_assert_cmphex(qtest_readl(q, FSAS_GEN + G_ERR_WRT_TYPE) &
                    0x80003000, ==, 0x80001000);        /* VALID, ADR */
    g_assert_cmphex(qtest_readl(q, OTFA + O_ISR) & 0xf00, ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x1104), ==, 0xffffffff);

    /* outside both: the write reaches the flash */
    qtest_writel(q, FSS0_R0 + 0x3004, 0x99aabbcc);
    g_assert_cmphex(qtest_readl(q, OSPI0_R3 + 0x3004), ==, 0x99aabbcc);
    g_assert_cmphex(qtest_readl(q, FSS0_R0 + 0x3004), ==, 0x99aabbcc);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-fss-doc-behav/xip", test_xip);
    qtest_add_func("/j784s4-fss-doc-behav/two-paths", test_two_paths);
    qtest_add_func("/j784s4-fss-doc-behav/block-copy", test_block_copy);
    qtest_add_func("/j784s4-fss-doc-behav/interface-power",
                   test_interface_power);
    qtest_add_func("/j784s4-fss-doc-behav/interface-power-off",
                   test_interface_power_off);
    qtest_add_func("/j784s4-fss-doc-behav/otfa-and-ecc", test_otfa_and_ecc);
    return g_test_run();
}
