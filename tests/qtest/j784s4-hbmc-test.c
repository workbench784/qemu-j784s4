/*
 * QTest: J784S4 HyperBus controller interrupt (TRM SPRUJ52E 12.3.3.3.1,
 * register workbook sheet 120 HYPERBUS_CORE_IER / HYPERBUS_CORE_ISR,
 * appendix J784S4_Appendix_Public_20250628 002-interrupts-outputs
 * MCU_FSS0_HYPERBUS1P0_0): the memory's INT# (the controller device's
 * GPIO input "hpb-int", 1 = asserted) shows in ISR RPCINTS; IER RPCINTE
 * gates it onto MCU_FSS0_HYPERBUS1P0_0_HPB_INTR_OUT_0, an active high
 * level on GIC500SS_SPI_IN_874 (INTID 874: GICD_ISPENDR27 bit 10, a level
 * SPI reads pending while high); IER INTP reverses IENOn; IER's reserved
 * bits and ISR take no write; WKUP PSC0 LPSC 12 (the HyperBus module
 * reset) clears IER and with it the line.
 *
 * The controller core (TRM 12.3.3.4.1, Tables 12-222 / 12-223, sheet 120
 * hyperbus_core; hw/misc/ti-k3-hbmc.c): each register's reset and access;
 * MBAR_y picks the chip select from address bits 31:24; MCR_y CRT selects
 * the HyperRAM's register space; CSR reports the latest read's and
 * write's decode error and read stall; LBR loops written data back; a
 * HyperRAM on CS0# (-global ti-k3-hbmc.hyperram-size=8M; TI's EVM has
 * none) is read and written through FSS0's regions with FSS SYSCONFIG
 * HB_OSPI set (Table 12-208).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"

#define HBMC            0x47034000ULL
#define IER             (HBMC + 0x04)
#define ISR             (HBMC + 0x08)
#define IER_INTP        (1u << 31)
#define IER_RPCINTE     (1u << 0)

#define CSR             (HBMC + 0x00)
#define MBAR(j)         (HBMC + 0x10 + 4 * (j))
#define MCR(j)          (HBMC + 0x20 + 4 * (j))
#define MTR(j)          (HBMC + 0x30 + 4 * (j))
#define GPOR            (HBMC + 0x40)
#define WPR             (HBMC + 0x44)
#define LBR             (HBMC + 0x48)
#define CSR_WDECERR     (1u << 24)
#define CSR_RDSSTALL    (1u << 11)
#define CSR_RDECERR     (1u << 8)
#define MCR_CRT         (1u << 5)
#define MCR_DEVTYPE     (1u << 4)

#define HBMC_PATH       "/machine/soc/mcu_fss0_hbmc"

/* FSS0 (sheet 118 SYSCONFIG HB_OSPI; TRM Table 12-208 regions 3, 0, 1) */
#define FSS_SYSCONFIG   0x47000004ULL
#define HB_OSPI         (1u << 1)
#define REGION3         0x500000000ULL
#define REGION0         0x400000000ULL
#define REGION1         0x50000000ULL
#define GICD_ISPENDR(n) (0x01800200ULL + 4 * (n))
#define HPB_INTID       874

#define WKUP_PSC        0x42000000ULL
#define LPSC_HYPERBUS   12

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm "
                      "-global ti-j784s4.a72-has-el3=off");
}

static QTestState *start_ram(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global ti-j784s4.a72-has-el3=off "
                               "-global ti-k3-hbmc.hyperram-size=8M");

    qtest_writel(q, FSS_SYSCONFIG, HB_OSPI);
    return q;
}

static bool line(QTestState *q)
{
    return qtest_readl(q, GICD_ISPENDR(HPB_INTID / 32)) &
           BIT(HPB_INTID % 32);
}

static void mem_int(QTestState *q, int level)
{
    qtest_set_irq_in(q, HBMC_PATH, "hpb-int", 0, level);
}

/* 12.3.3.3.1, sheet 120: status follows INT#, RPCINTE gates the line */
static void test_enable(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, IER), ==, 0);
    g_assert_cmphex(qtest_readl(q, ISR), ==, 0);
    g_assert_false(line(q));

    mem_int(q, 1);
    g_assert_cmphex(qtest_readl(q, ISR), ==, 1);    /* status, not enabled */
    g_assert_false(line(q));

    qtest_writel(q, IER, IER_RPCINTE);
    g_assert_cmphex(qtest_readl(q, IER), ==, IER_RPCINTE);
    g_assert_true(line(q));

    qtest_writel(q, ISR, 0xffffffff);               /* R: no clear */
    g_assert_cmphex(qtest_readl(q, ISR), ==, 1);
    g_assert_true(line(q));

    mem_int(q, 0);                                  /* the memory releases */
    g_assert_cmphex(qtest_readl(q, ISR), ==, 0);
    g_assert_false(line(q));

    mem_int(q, 1);
    g_assert_true(line(q));
    qtest_writel(q, IER, 0);                        /* disable: line down */
    g_assert_false(line(q));
    g_assert_cmphex(qtest_readl(q, ISR), ==, 1);
    qtest_quit(q);
}

/* sheet 120 IER: INTP and RPCINTE only; INTP 1 reverses IENOn */
static void test_polarity(void)
{
    QTestState *q = start();

    qtest_writel(q, IER, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, IER), ==, IER_INTP | IER_RPCINTE);
    /*
     * HW-VERIFY(mmc): with INTP 1 the subsystem's inversion of IENOn makes HPB_INTR_OUT_0 high while no enabled interrupt is pending; TI: sheet 120 IER INTP and TRM 12.3.3.3.1, silent on INTP 1; check: write 0x80000000 to 0x47034004 on an EVM with no HyperBus memory interrupt and read 0x0180026C bit 10
     */
    g_assert_true(line(q));
    mem_int(q, 1);
    g_assert_false(line(q));
    qtest_writel(q, IER, IER_INTP);
    g_assert_true(line(q));
    qtest_writel(q, IER, IER_RPCINTE);
    g_assert_true(line(q));
    qtest_writel(q, IER, 0);
    g_assert_false(line(q));
    qtest_quit(q);
}

static void hpb_lpsc(QTestState *q, uint32_t next)
{
    qtest_writel(q, WKUP_PSC + 0xa00 + 4 * LPSC_HYPERBUS, next);
    qtest_writel(q, WKUP_PSC + 0x120, 1);           /* PTCMD GO0 */
    g_assert_cmphex(qtest_readl(q, WKUP_PSC + 0x800 + 4 * LPSC_HYPERBUS) &
                    0x1f, ==, next);
}

/*
 * 12.3.3.3: the module reset (LPSC 12) clears IER; INT# is the memory's.
 * LPSC 12 starts in SwRstDisable (the module reset asserted): software
 * enables the module before it programs IER, and only the move from
 * Enable back to SwRstDisable is a module reset.
 */
static void test_module_reset(void)
{
    QTestState *q = start();

    hpb_lpsc(q, 3);                                 /* Enable */
    mem_int(q, 1);
    qtest_writel(q, IER, IER_RPCINTE);
    g_assert_true(line(q));
    hpb_lpsc(q, 0);                                 /* SwRstDisable */
    g_assert_false(line(q));
    hpb_lpsc(q, 3);                                 /* Enable */
    g_assert_cmphex(qtest_readl(q, IER), ==, 0);
    g_assert_cmphex(qtest_readl(q, ISR), ==, 1);
    g_assert_false(line(q));
    qtest_quit(q);
}

/* sheet 120: TI's resets */
static void test_reset_values(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    for (int j = 0; j < 2; j++) {
        g_assert_cmphex(qtest_readl(q, MBAR(j)), ==, 0);
        g_assert_cmphex(qtest_readl(q, MCR(j)), ==, 3);     /* WRAPSIZE */
        g_assert_cmphex(qtest_readl(q, MTR(j)), ==, 1);     /* LTCY */
    }
    g_assert_cmphex(qtest_readl(q, GPOR), ==, 0);
    g_assert_cmphex(qtest_readl(q, WPR), ==, 0);
    g_assert_cmphex(qtest_readl(q, LBR), ==, 0);
    qtest_quit(q);
}

/* sheet 120: the R/W fields take a write, R fields and RFU bits do not */
static void test_access(void)
{
    static const struct {
        uint64_t addr;
        uint32_t rst, rw;
    } r[] = {
        { CSR, 0, 0 },
        { MBAR(0), 0, 0xff000000 }, { MBAR(1), 0, 0xff000000 },
        { MCR(0), 3, 0x87ff0033 }, { MCR(1), 3, 0x87ff0033 },
        { MTR(0), 1, 0xffffff0f }, { MTR(1), 1, 0xffffff0f },
        { GPOR, 0, 0x3 }, { WPR, 0, 0x1 }, { LBR, 0, 0x1 },
    };
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(r); i++) {
        qtest_writel(q, r[i].addr, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, r[i].addr), ==, r[i].rw | r[i].rst);
        qtest_writel(q, r[i].addr, 0);
        g_assert_cmphex(qtest_readl(q, r[i].addr), ==, r[i].rst & ~r[i].rw);
        qtest_writel(q, r[i].addr, r[i].rst);
    }
    /* a byte write changes its byte only */
    qtest_writel(q, MTR(1), 0x12345601);
    qtest_writeb(q, MTR(1) + 2, 0xab);
    g_assert_cmphex(qtest_readl(q, MTR(1)), ==, 0x12ab5601);
    g_assert_cmphex(qtest_readb(q, MTR(1) + 3), ==, 0x12);
    qtest_quit(q);
}

/*
 * Table 12-223 steps 8 and 10, Table 12-208: the HyperRAM array through
 * FSS0's regions 3, 0 and 1 with HB_OSPI 1; HB_OSPI 0 is OSPI0 again
 */
static void test_memory(void)
{
    QTestState *q = start_ram();

    qtest_writel(q, REGION3 + 0x100, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x100), ==, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x100), ==, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(q, REGION1 + 0x100), ==, 0xdeadbeef);
    qtest_writeb(q, REGION0 + 0x101, 0x5a);
    qtest_writew(q, REGION1 + 0x102, 0x1234);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x100), ==, 0x12345aef);
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x100), ==, 0x5aef);
    qtest_writeq(q, REGION3 + 0x7ffff8, 0x0123456789abcdefULL);
    g_assert_cmphex(qtest_readq(q, REGION0 + 0x7ffff8), ==,
                    0x0123456789abcdefULL);
    /* HW-VERIFY(mmc): the 8 MiB array's upper address bits are not decoded (it repeats); TI: silent; check: see ti-k3-hbmc.c */
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x800100), ==, 0x12345aef);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);

    /* HB_OSPI 0: region 3 is OSPI0's window, the HyperRAM keeps its data */
    qtest_writel(q, FSS_SYSCONFIG, 0);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x100), !=, 0x12345aef);
    qtest_writel(q, FSS_SYSCONFIG, HB_OSPI);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x100), ==, 0x12345aef);
    qtest_quit(q);
}

/*
 * 12.3.3.4.1: MBAR_y address bits 31:24 pick the chip select; CSR RDECERR /
 * WDECERR for an address no chip select takes, RDSSTALL for a read of a
 * chip select with nothing on it; the error bits are the latest read's
 * and the latest write's
 */
static void test_mbar_csr(void)
{
    QTestState *q = start_ram();

    qtest_writel(q, REGION3 + 0x100, 0xcafef00d);
    qtest_writel(q, MBAR(0), 0x01ffffff);           /* A_LSB reads 0 */
    g_assert_cmphex(qtest_readl(q, MBAR(0)), ==, 0x01000000);
    /* the memory sees the offset from its base */
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x1000100), ==, 0xcafef00d);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    /* below both bases */
    qtest_writel(q, MBAR(1), 0x02000000);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x100), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSR), ==, CSR_RDECERR);
    qtest_writel(q, REGION3 + 0x100, 0x11111111);
    g_assert_cmphex(qtest_readl(q, CSR), ==, CSR_RDECERR | CSR_WDECERR);
    /* CS1# (no memory): the read stalls; the write before it was fine */
    qtest_writel(q, REGION3 + 0x2000000, 0x22222222);
    g_assert_cmphex(qtest_readl(q, CSR), ==, CSR_RDECERR);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x2000000), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSR), ==, CSR_RDSSTALL);
    /* a good read clears the read bits */
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x1000100), ==, 0xcafef00d);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    /* CS1# above CS0#: CS0# ends at MBAR1 */
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x1ffff00), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    qtest_writel(q, CSR, 0xffffffff);               /* R */
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    qtest_quit(q);
}

/* without a HyperRAM (the EVM) CS0# stalls a read */
static void test_no_memory(void)
{
    QTestState *q = start();

    qtest_writel(q, FSS_SYSCONFIG, HB_OSPI);
    qtest_writel(q, REGION3, 0x12345678);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    g_assert_cmphex(qtest_readl(q, REGION3), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSR), ==, CSR_RDSSTALL);
    qtest_quit(q);
}

/*
 * Table 12-223 steps 4, 9 and 10: MCR CRT 1 reaches the HyperRAM's
 * register space (ID0, ID1, CR0, CR1), CRT 0 its array; DEVTYPE is stored
 */
static void test_crt(void)
{
    QTestState *q = start_ram();

    qtest_writel(q, REGION3 + 0x1000, 0x55aa55aa);
    qtest_writel(q, MCR(0), MCR_CRT | MCR_DEVTYPE);
    /* HW-VERIFY(mmc): ID0 0C81h, ID1 0, CR0 8F1Fh, CR1 FFC1h for a 64 Mb HyperRAM; TI: silent; check: see ti-k3-hbmc.c */
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x0), ==, 0x0c81);
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x2), ==, 0x0000);
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x1000), ==, 0x8f1f);
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x1002), ==, 0xffc1);
    qtest_writew(q, REGION3 + 0x1000, 0x8f17);      /* CR0 latency */
    qtest_writew(q, REGION3 + 0x0, 0xffff);         /* ID0: no write */
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x1000), ==, 0x8f17);
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x0), ==, 0x0c81);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    /* the array did not see the register writes */
    qtest_writel(q, MCR(0), MCR_DEVTYPE);
    g_assert_cmphex(qtest_readl(q, MCR(0)), ==, MCR_DEVTYPE);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x1000), ==, 0x55aa55aa);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x0), ==, 0);
    qtest_quit(q);
}

/*
 * sheet 120 LBR LOOPBACK: written data comes back as read data, the
 * memory is not reached; WPR (WP#, which a HyperRAM lacks), GPOR (12.3.3.1.2
 * "not used") and MTR (timing) do not change what is read or written
 */
static void test_loopback_wp(void)
{
    QTestState *q = start_ram();

    qtest_writel(q, REGION3 + 0x200, 0xa5a5a5a5);
    qtest_writel(q, LBR, 1);
    qtest_writel(q, REGION3 + 0x200, 0x11223344);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x300), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x400), ==, 0x11223344);
    qtest_writel(q, LBR, 0);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x200), ==, 0xa5a5a5a5);

    qtest_writel(q, WPR, 1);
    qtest_writel(q, GPOR, 3);
    qtest_writel(q, MTR(0), 0xffffff0e);
    qtest_writel(q, REGION3 + 0x200, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x200), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    qtest_quit(q);
}

/*
 * 12.3.3.3: the module reset (LPSC 12) restores every hyperbus_core reset
 * value; the HyperRAM's array and CR0 are the memory's and stay
 */
static void test_module_reset_core(void)
{
    QTestState *q = start_ram();

    hpb_lpsc(q, 3);
    qtest_writel(q, REGION3 + 0x40, 0x600dd00d);
    qtest_writel(q, MCR(0), MCR_CRT | MCR_DEVTYPE);
    qtest_writew(q, REGION3 + 0x1000, 0x8f27);
    qtest_writel(q, MBAR(1), 0x08000000);
    qtest_writel(q, MTR(1), 0x11223304);
    qtest_writel(q, GPOR, 2);
    qtest_writel(q, WPR, 1);
    qtest_writel(q, LBR, 1);
    qtest_writel(q, MBAR(0), 0x04000000);
    /* loop-back: no write yet, no decode */
    g_assert_cmphex(qtest_readl(q, REGION3), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    qtest_writel(q, LBR, 0);
    g_assert_cmphex(qtest_readl(q, REGION3), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSR), ==, CSR_RDECERR);
    hpb_lpsc(q, 0);
    hpb_lpsc(q, 3);
    g_assert_cmphex(qtest_readl(q, CSR), ==, 0);
    g_assert_cmphex(qtest_readl(q, MBAR(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, MBAR(1)), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCR(0)), ==, 3);
    g_assert_cmphex(qtest_readl(q, MTR(1)), ==, 1);
    g_assert_cmphex(qtest_readl(q, GPOR), ==, 0);
    g_assert_cmphex(qtest_readl(q, WPR), ==, 0);
    g_assert_cmphex(qtest_readl(q, LBR), ==, 0);
    g_assert_cmphex(qtest_readl(q, REGION3 + 0x40), ==, 0x600dd00d);
    qtest_writel(q, MCR(0), MCR_CRT | MCR_DEVTYPE);
    g_assert_cmphex(qtest_readw(q, REGION3 + 0x1000), ==, 0x8f27);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/hbmc/enable", test_enable);
    qtest_add_func("/j784s4/hbmc/polarity", test_polarity);
    qtest_add_func("/j784s4/hbmc/module-reset", test_module_reset);
    qtest_add_func("/j784s4/hbmc/reset-values", test_reset_values);
    qtest_add_func("/j784s4/hbmc/access", test_access);
    qtest_add_func("/j784s4/hbmc/memory", test_memory);
    qtest_add_func("/j784s4/hbmc/mbar-csr", test_mbar_csr);
    qtest_add_func("/j784s4/hbmc/no-memory", test_no_memory);
    qtest_add_func("/j784s4/hbmc/crt", test_crt);
    qtest_add_func("/j784s4/hbmc/loopback-wp", test_loopback_wp);
    qtest_add_func("/j784s4/hbmc/module-reset-core", test_module_reset_core);
    return g_test_run();
}
