/*
 * QTests for the J784S4 GPU wrapper registers (ti-j784s4-gpu)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every register of TI's sheet 128: its reset value (from the split's
 * registers.tsv, j784s4-gpu-regs.h) and a write/readback; then each
 * register's behaviour, with the CTRL_MMR0 pins, interrupts, clock and
 * GTC it is wired to (TRM SPRUJ52E 5.5.18.3, 12.9.1.2.3; the appendix's
 * interrupt sheets).
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "j784s4-tisci.h"

#define GPU             0x4e20000000ULL

#define CTRL_MMR0       0x00100000
#define GP_IN_REQ       (CTRL_MMR0 + 0x4500)
#define GP_IN_ACK       (CTRL_MMR0 + 0x4504)
#define GP_OUT_REQ      (CTRL_MMR0 + 0x4508)
#define GP_OUT_ACK      (CTRL_MMR0 + 0x450c)
#define PWR_REQ         (CTRL_MMR0 + 0x45c0)
#define PWR_ACK         (CTRL_MMR0 + 0x45c4)
#define WKUP_WARMRST    0x43018174
#define WKUP_RST_STAT   0x43018178

#define GICD            0x01800000
#define GICD_ISPENDR(n) (GICD + 0x200 + 4 * (n))
#define PWR_INTID       60      /* GPU_PWRCTRL_REQ_OUT_0: SPI_IN_60 */
#define OS_INTID        56      /* OS_IRQ_OUT_0-3: SPI_IN_56-59 */

#define MAIN_ESM        0x00700000
#define ESM_RAW(ev)     (MAIN_ESM + 0x400 + (ev) / 32 * 0x20)
#define ESM_STS(ev)     (ESM_RAW(ev) + 4)
#define SAFETY_EV       128

#define GTC_CNTCR       0x00a90000
#define GTC_CNTCVS      0x00aa0000

/* register offsets (sheet 128, names without RGX_CR_) */
#define CLK_CTRL            0x00000
#define CLK_STATUS          0x00008
#define PRODUCT_ID          0x00018
#define CORE_ID             0x00020
#define POWER_EVENT         0x00038
#define CLK_XTPLUS_CTRL     0x00080
#define CLK_XTPLUS_STATUS   0x00088
#define SOC_TIMER_GRAY      0x000e0
#define EVENT_ENABLE        0x00128
#define EVENT_STATUS        0x00130
#define EVENT_CLEAR         0x00138
#define GPIO_OUTPUT_DATA    0x00140
#define GPIO_OUTPUT_REQ     0x00148
#define GPIO_INPUT_DATA     0x00150
#define GPIO_INPUT_ACK      0x00158
#define TIMER               0x00160
#define IRQ_OS_STATUS(n)    (0x00bd8 + 0x10000 * (n))
#define HOST_IRQ            0x00be0
#define IRQ_OS_CLEAR(n)     (0x00be8 + 0x10000 * (n))
#define PM_VHEAP_LOAD       0x00250
#define MCU_GLB_CFI         0x01720
#define MCU_GLB_CFI_EVENT   0x01728
#define SCRATCH0            0x01a00
#define TFBC_ZLS_CFI        0x01470
#define TFBC_PBE_CFI        0x01478
#define FW_MEM_FAULT        0x030b0
#define FW_MEM_INVAL        0x030c0
#define MTIME_SET           0x03148
#define MTIME_CMP           0x03150
#define MTIME_STAT          0x03158
#define MTIME_CTRL          0x03160
#define ACE_MAINT_CFG       0x038c8
#define ACE_MAINT_STATUS    0x038d0
#define MULTICORE_GPU       0x0f300
#define MULTICORE_SYSTEM    0x0f308
#define ECC_INIT_KICK       0x0f348
#define ECC_INIT_DONE       0x0f350
#define SAFETY_ENABLE       0x0f390
#define SAFETY_STATUS       0x0f398
#define SAFETY_CLEAR        0x0f3a0
#define TRP_FAIL            0x0f3a8
#define SAFE_COMPUTE_FAIL   0x0f3e0
#define GPU_LOCKUP          0x0f3e8

typedef struct {
    uint32_t off;
    uint64_t reset, rw;
    const char *name;
} Reg;

static const Reg regs[] = {
#include "j784s4-gpu-regs.h"
};

/* the GPU's two bus bandwidth limiters, sheets 133/134 (stubs) */
typedef struct {
    uint32_t addr, reset, rw;
    const char *name;
} LimReg;

static const LimReg lim_regs[] = {
#include "j784s4-gpu-limiter-regs.h"
};

static QTestState *gpu_start(void)
{
    /* no GIC security: the Non-secure qtest reads see Group 0 pending */
    return qtest_init("-machine j784s4-evm,offscope-alarm=off,ctrlmmr-lock=off "
                      "-global ti-j784s4.a72-has-el3=off");
}

static uint64_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readq(qts, GPU + off);
}

static void wr(QTestState *qts, uint32_t off, uint64_t v)
{
    qtest_writeq(qts, GPU + off, v);
}

static void check_reg(QTestState *qts, const Reg *r, uint64_t want,
                      const char *when)
{
    uint64_t got = rd(qts, r->off);

    if (got != want) {
        g_test_message("%s (+0x%x) %s: 0x%" PRIx64 ", want 0x%" PRIx64,
                       r->name, r->off, when, got, want);
        g_test_fail();
    }
}

/* TIMER counts from its reset value: checked by the callers */
static void check_all_reset(QTestState *qts, const char *when)
{
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        if (regs[i].off != TIMER) {
            check_reg(qts, &regs[i], regs[i].reset, when);
        }
    }
}

/* every register reads TI's reset, whole and as two 32-bit halves */
static void test_reset(void)
{
    QTestState *qts = gpu_start();

    g_assert_cmpint(ARRAY_SIZE(regs), ==, 933);
    check_all_reset(qts, "at reset");
    g_assert_cmphex(rd(qts, TIMER), ==, 0);         /* no time passed */
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        uint64_t a = GPU + regs[i].off;

        g_assert_cmphex(qtest_readl(qts, a), ==, (uint32_t)regs[i].reset);
        g_assert_cmphex(qtest_readl(qts, a + 4), ==, regs[i].reset >> 32);
    }
    qtest_quit(qts);
}

/*
 * Write all ones, zeros and the reset value to every register: the R/W bits
 * (less the self-clearing ones) store, the R bits keep TI's reset, the W
 * bits read 0. CLK_STATUS, the fault status and HOST_IRQ (which sets an
 * OS's status), which the behaviour moves, are tested on their own;
 * ECC_RAM_INIT_KICK's last write (0) leaves ECC_RAM_INIT_DONE at reset.
 */
static void test_readback(void)
{
    QTestState *qts = gpu_start();

    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const Reg *r = &regs[i];
        uint64_t keep = r->reset & ~r->rw;

        if (r->off == FW_MEM_FAULT || r->off == HOST_IRQ) {
            continue;
        }
        wr(qts, r->off, UINT64_MAX);
        if (r->off == CLK_STATUS) {
            continue;
        }
        check_reg(qts, r, keep | r->rw, "after all ones");
        wr(qts, r->off, 0);
        check_reg(qts, r, keep, "after zero");
        wr(qts, r->off, 0xa5a5a5a5a5a5a5a5ULL);
        check_reg(qts, r, keep | (r->rw & 0xa5a5a5a5a5a5a5a5ULL),
                  "after a5");
        wr(qts, r->off, r->reset);
        check_reg(qts, r, r->reset, "after the reset value");
    }
    qtest_quit(qts);
}

/* 8, 16, 32 and unaligned accesses act on the bytes they cover */
static void test_widths(void)
{
    QTestState *qts = gpu_start();

    wr(qts, SCRATCH0, 0x44332211);
    g_assert_cmphex(qtest_readb(qts, GPU + SCRATCH0 + 1), ==, 0x22);
    g_assert_cmphex(qtest_readw(qts, GPU + SCRATCH0 + 2), ==, 0x4433);
    qtest_writeb(qts, GPU + SCRATCH0 + 3, 0xaa);
    qtest_writew(qts, GPU + SCRATCH0, 0xbbcc);
    g_assert_cmphex(rd(qts, SCRATCH0), ==, 0xaa33bbcc);
    /* a byte of an R register stays; of CLK_CTRL only its lane changes */
    qtest_writeb(qts, GPU + PRODUCT_ID + 2, 0);
    g_assert_cmphex(rd(qts, PRODUCT_ID), ==, 0x08470000);
    qtest_writeb(qts, GPU + CLK_CTRL, 0);
    g_assert_cmphex(rd(qts, CLK_CTRL), ==, 0x002aaa002a22aa00ULL);
    /* across two registers (SCRATCH0 and SCRATCH1) */
    wr(qts, SCRATCH0, 0);
    wr(qts, SCRATCH0 + 8, 0);
    qtest_memwrite(qts, GPU + SCRATCH0 + 1, "\x01\x02\x03", 3);
    g_assert_cmphex(rd(qts, SCRATCH0), ==, 0x03020100);
    /* an offset without a register reads 0 and keeps nothing */
    qtest_writeq(qts, GPU + 0x10, UINT64_MAX);
    g_assert_cmphex(qtest_readq(qts, GPU + 0x10), ==, 0);
    qtest_writel(qts, GPU + 0x7fffc, UINT32_MAX);
    g_assert_cmphex(qtest_readl(qts, GPU + 0x7fffc), ==, 0);
    qtest_quit(qts);
}

/* the identity registers are fixed; the 48 scratch registers hold apart */
static void test_ident_scratch(void)
{
    QTestState *qts = gpu_start();
    int ids = 0, scratch = 0;

    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const char *n = regs[i].name;

        if (g_str_has_prefix(n, "CORE_ID") || g_str_has_prefix(n, "CORE_IP") ||
            !strcmp(n, "PRODUCT_ID") || !strcmp(n, "MULTICORE_GPU") ||
            !strcmp(n, "MULTICORE_SYSTEM")) {
            wr(qts, regs[i].off, ~regs[i].reset);
            check_reg(qts, &regs[i], regs[i].reset, "identity written");
            ids++;
        }
        if (strstr(n, "SCRATCH")) {
            wr(qts, regs[i].off, 0x5c000000 + regs[i].off);
            scratch++;
        }
    }
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        if (strstr(regs[i].name, "SCRATCH")) {
            /* OSn_SCRATCH2/3 keep 8 bits, the others 32 (sheet 128) */
            check_reg(qts, &regs[i],
                      (regs[i].reset & ~regs[i].rw) |
                      ((0x5c000000 + regs[i].off) & regs[i].rw), "scratch");
        }
    }
    g_assert_cmpint(scratch, ==, 48);
    g_assert_cmpint(ids, ==, 13);
    g_assert_cmphex(rd(qts, CORE_ID), ==, 0x002400350068031cULL);
    g_assert_cmphex(rd(qts, MULTICORE_GPU), ==, 0x78);
    g_assert_cmphex(rd(qts, MULTICORE_SYSTEM), ==, 1);
    qtest_quit(qts);
}

static void test_event_clear(void)
{
    QTestState *qts = gpu_start();

    wr(qts, EVENT_STATUS, UINT64_MAX);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0x18fffe);
    wr(qts, EVENT_CLEAR, 0x100402);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0x08fbfc);
    g_assert_cmphex(rd(qts, EVENT_CLEAR), ==, 0);
    qtest_writeb(qts, GPU + EVENT_CLEAR + 1, 0xf0);     /* bits 15:12 */
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0x080bfc);
    wr(qts, EVENT_CLEAR, UINT64_MAX);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0);
    qtest_quit(qts);
}

static bool esm_raw(QTestState *qts)
{
    return qtest_readl(qts, ESM_RAW(SAFETY_EV)) & BIT(SAFETY_EV % 32);
}

static void esm_clear(QTestState *qts)
{
    qtest_writel(qts, ESM_STS(SAFETY_EV), BIT(SAFETY_EV % 32));
}

/* the failure pulses, STATUS, ENABLE, CLEAR and the line to ESM0 */
static void test_safety(void)
{
    static const struct {
        uint32_t reg;
        uint32_t bit;
    } pulse[] = {
        { TRP_FAIL, BIT(3) }, { SAFE_COMPUTE_FAIL, BIT(5) },
        { GPU_LOCKUP, BIT(7) },
    };
    QTestState *qts = gpu_start();

    for (int i = 0; i < ARRAY_SIZE(pulse); i++) {
        wr(qts, pulse[i].reg, 0);
        g_assert_cmphex(rd(qts, SAFETY_STATUS), ==, 0);
        wr(qts, pulse[i].reg, 1);
        g_assert_cmphex(rd(qts, pulse[i].reg), ==, 0);
        g_assert_cmphex(rd(qts, SAFETY_STATUS), ==, pulse[i].bit);
        g_assert_false(esm_raw(qts));                   /* not enabled */
        wr(qts, SAFETY_ENABLE, pulse[i].bit);
        g_assert_true(esm_raw(qts));
        wr(qts, SAFETY_CLEAR, pulse[i].bit);
        g_assert_cmphex(rd(qts, SAFETY_STATUS), ==, 0);
        esm_clear(qts);
        g_assert_false(esm_raw(qts));                   /* the line fell */
        wr(qts, SAFETY_ENABLE, 0);
    }
    /* another bit's enable does not drive the line; disabling drops it */
    wr(qts, TRP_FAIL, 1);
    wr(qts, SAFETY_ENABLE, BIT(7));
    g_assert_false(esm_raw(qts));
    wr(qts, SAFETY_ENABLE, BIT(3));
    g_assert_true(esm_raw(qts));
    esm_clear(qts);
    g_assert_true(esm_raw(qts));                        /* still high */
    wr(qts, SAFETY_ENABLE, 0);
    esm_clear(qts);
    g_assert_false(esm_raw(qts));
    g_assert_cmphex(rd(qts, SAFETY_STATUS), ==, BIT(3));
    qtest_quit(qts);
}

/* CLK_STATUS follows the forced modes; automatic leaves the idle value */
static void test_clk_status(void)
{
    QTestState *qts = gpu_start();

    wr(qts, CLK_CTRL, 0);                               /* all off */
    g_assert_cmphex(rd(qts, CLK_STATUS), ==, 0);
    wr(qts, CLK_CTRL, 0x0015550015115555ULL);           /* all on */
    g_assert_cmphex(rd(qts, CLK_STATUS), ==, 0x07f075ffULL);
    wr(qts, CLK_CTRL, 0x002aaa002a22aaaaULL);           /* all auto */
    g_assert_cmphex(rd(qts, CLK_STATUS), ==, 0x600000);
    /* one at a time: ISP (1:0) on, SIDEKICK (45:44) off */
    wr(qts, CLK_CTRL, 0x002aaa002a22aaa9ULL);
    g_assert_cmphex(rd(qts, CLK_STATUS), ==, 0x600001);
    wr(qts, CLK_CTRL, 0x002a8a002a22aaaaULL);
    g_assert_cmphex(rd(qts, CLK_STATUS), ==, 0x200000);
    /* USCS (53:52) on */
    wr(qts, CLK_CTRL, 0x001aaa002a22aaaaULL);
    g_assert_cmphex(rd(qts, CLK_STATUS), ==, 0x04600000);
    g_assert_cmphex(rd(qts, CLK_XTPLUS_STATUS), ==, 0);
    wr(qts, CLK_XTPLUS_CTRL, 1ULL << 34);               /* ASTC on */
    g_assert_cmphex(rd(qts, CLK_XTPLUS_STATUS), ==, BIT(7));
    wr(qts, CLK_XTPLUS_CTRL, 2ULL << 34);
    g_assert_cmphex(rd(qts, CLK_XTPLUS_STATUS), ==, 0);
    qtest_quit(qts);
}

/* TRM 5.5.18.3, the firmware transmit channel's steps */
static void test_gpio_out(void)
{
    QTestState *qts = gpu_start();

    wr(qts, GPIO_OUTPUT_DATA, 0xa5);
    wr(qts, GPIO_OUTPUT_REQ, 1);                        /* 1 */
    g_assert_cmphex(qtest_readl(qts, GP_OUT_REQ), ==, 0x80a5);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0);
    qtest_writel(qts, GP_OUT_REQ, 0);                   /* read only */
    g_assert_cmphex(qtest_readl(qts, GP_OUT_REQ), ==, 0x80a5);
    qtest_writel(qts, GP_OUT_ACK, 0x8000);              /* 5 */
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(13));
    wr(qts, EVENT_CLEAR, BIT(13));
    qtest_writel(qts, GP_OUT_ACK, 0x8000);              /* no new edge */
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0);
    wr(qts, GPIO_OUTPUT_REQ, 0);                        /* 9, 10 */
    g_assert_cmphex(qtest_readl(qts, GP_OUT_ACK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GP_OUT_REQ), ==, 0x00a5);
    /* a second transfer */
    wr(qts, GPIO_OUTPUT_DATA, 0x3c);
    wr(qts, GPIO_OUTPUT_REQ, 1);
    g_assert_cmphex(qtest_readl(qts, GP_OUT_REQ), ==, 0x803c);
    qtest_writel(qts, GP_OUT_ACK, 0x8000);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(13));
    qtest_quit(qts);
}

/* TRM 5.5.18.3, the firmware receive channel's steps */
static void test_gpio_in(void)
{
    QTestState *qts = gpu_start();

    g_assert_cmphex(qtest_readl(qts, GP_IN_ACK), ==, 0);    /* 1 */
    qtest_writel(qts, GP_IN_REQ, 0x8000 | 0x5a);            /* 3, 4 */
    g_assert_cmphex(rd(qts, GPIO_INPUT_DATA), ==, 0x5a);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(12));
    wr(qts, GPIO_INPUT_ACK, 1);                             /* 8 */
    g_assert_cmphex(qtest_readl(qts, GP_IN_ACK), ==, 0x8000);
    qtest_writel(qts, GP_IN_ACK, 0);                        /* read only */
    g_assert_cmphex(qtest_readl(qts, GP_IN_ACK), ==, 0x8000);
    wr(qts, EVENT_CLEAR, BIT(12));
    qtest_writel(qts, GP_IN_REQ, 0x5a);                     /* 11, 12 */
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0);
    wr(qts, GPIO_INPUT_ACK, 0);                             /* 14, 15 */
    g_assert_cmphex(qtest_readl(qts, GP_IN_ACK), ==, 0);
    qtest_writel(qts, GP_IN_REQ, 0x8000 | 0x11);            /* 17 */
    g_assert_cmphex(rd(qts, GPIO_INPUT_DATA), ==, 0x11);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(12));
    qtest_quit(qts);
}

static bool gic_pending(QTestState *qts, unsigned intid)
{
    return qtest_readl(qts, GICD_ISPENDR(intid / 32)) & BIT(intid % 32);
}

static bool pwr_pending(QTestState *qts)
{
    return gic_pending(qts, PWR_INTID);
}

/* the pending bits of OS_IRQ_OUT_0-3, bit n for line n */
static unsigned os_pending(QTestState *qts)
{
    unsigned p = 0;

    for (int n = 0; n < 4; n++) {
        p |= gic_pending(qts, OS_INTID + n) << n;
    }
    return p;
}

/* the power control handshake: request, interrupt, complete or abort */
static void test_power(void)
{
    QTestState *qts = gpu_start();

    g_assert_false(pwr_pending(qts));
    /* mask 0x81, domain 0x0105 (bits 2:0 = 5), type 1, no request yet */
    wr(qts, POWER_EVENT, 0x81010501);
    g_assert_cmphex(qtest_readl(qts, PWR_REQ), ==, 0x1581);
    g_assert_false(pwr_pending(qts));
    wr(qts, POWER_EVENT, 0x81010503);
    g_assert_cmphex(qtest_readl(qts, PWR_REQ), ==, 0x11581);
    g_assert_true(pwr_pending(qts));
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, 0);
    qtest_writel(qts, PWR_ACK, 0x1);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(10));
    g_assert_true(pwr_pending(qts));                /* until REQ drops */
    wr(qts, POWER_EVENT, 0x81010501);
    g_assert_false(pwr_pending(qts));
    g_assert_cmphex(qtest_readl(qts, PWR_REQ), ==, 0x1581);
    g_assert_cmphex(qtest_readl(qts, PWR_ACK), ==, 0);
    wr(qts, EVENT_CLEAR, UINT64_MAX);
    /* a power down refused */
    wr(qts, POWER_EVENT, 0x01000102);
    g_assert_cmphex(qtest_readl(qts, PWR_REQ), ==, 0x10101);
    qtest_writel(qts, PWR_ACK, 0x10000);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(11));
    wr(qts, POWER_EVENT, 0);
    g_assert_cmphex(qtest_readl(qts, PWR_ACK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PWR_REQ), ==, 0);
    qtest_quit(qts);
}

/* HOST_IRQ sets an OS's status, its CLEAR clears it; OS 0-3 have a line */
static void test_host_irq(void)
{
    QTestState *qts = gpu_start();

    g_assert_cmphex(os_pending(qts), ==, 0);
    for (int os = 0; os < 8; os++) {
        wr(qts, HOST_IRQ, os);
        g_assert_cmphex(rd(qts, HOST_IRQ), ==, os);
        for (int k = 0; k < 8; k++) {
            g_assert_cmphex(rd(qts, IRQ_OS_STATUS(k)), ==, k == os);
        }
        g_assert_cmphex(os_pending(qts), ==, os < 4 ? BIT(os) : 0);
        wr(qts, IRQ_OS_CLEAR(os), 0);                   /* no clear */
        g_assert_cmphex(rd(qts, IRQ_OS_STATUS(os)), ==, 1);
        wr(qts, IRQ_OS_CLEAR(os), 1);
        g_assert_cmphex(rd(qts, IRQ_OS_CLEAR(os)), ==, 1);  /* R/W */
        g_assert_cmphex(rd(qts, IRQ_OS_STATUS(os)), ==, 0);
        g_assert_cmphex(os_pending(qts), ==, 0);
        /* a new trigger while CLEAR holds 1 sets the status again */
        wr(qts, HOST_IRQ, os);
        g_assert_cmphex(rd(qts, IRQ_OS_STATUS(os)), ==, 1);
        wr(qts, IRQ_OS_CLEAR(os), 1);
        wr(qts, IRQ_OS_CLEAR(os), 0);
    }
    /* two OSes at once; a CLEAR clears only its own */
    wr(qts, HOST_IRQ, 2);
    wr(qts, HOST_IRQ, 3);
    g_assert_cmphex(os_pending(qts), ==, 0xc);
    wr(qts, IRQ_OS_CLEAR(3), 1);
    g_assert_cmphex(os_pending(qts), ==, 0x4);
    g_assert_cmphex(rd(qts, IRQ_OS_STATUS(2)), ==, 1);
    /* the status is read only; a write without OSID's byte triggers none */
    wr(qts, IRQ_OS_STATUS(2), 0);
    g_assert_cmphex(rd(qts, IRQ_OS_STATUS(2)), ==, 1);
    qtest_writeb(qts, GPU + HOST_IRQ + 1, 0xff);
    g_assert_cmphex(rd(qts, IRQ_OS_STATUS(1)), ==, 0);
    g_assert_cmphex(rd(qts, IRQ_OS_STATUS(2)), ==, 1);
    qtest_writeb(qts, GPU + HOST_IRQ, 1);
    g_assert_cmphex(rd(qts, IRQ_OS_STATUS(1)), ==, 1);
    g_assert_cmphex(os_pending(qts), ==, 0x6);
    qtest_quit(qts);
}

/* EVENT_STATUS & EVENT_ENABLE, the events to the host, on OS_IRQ_OUT_0 */
static void test_event_irq(void)
{
    QTestState *qts = gpu_start();

    wr(qts, EVENT_ENABLE, BIT(12));                     /* GPIO_REQ only */
    wr(qts, GPIO_OUTPUT_REQ, 1);
    qtest_writel(qts, GP_OUT_ACK, 0x8000);              /* GPIO_ACK */
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(13));
    g_assert_cmphex(os_pending(qts), ==, 0);
    wr(qts, EVENT_ENABLE, BIT(13));
    g_assert_cmphex(os_pending(qts), ==, 1);
    wr(qts, EVENT_CLEAR, BIT(13));
    g_assert_cmphex(os_pending(qts), ==, 0);
    qtest_writel(qts, GP_IN_REQ, 0x8000);               /* GPIO_REQ */
    g_assert_cmphex(os_pending(qts), ==, 0);
    wr(qts, EVENT_ENABLE, BIT(12) | BIT(13));
    g_assert_cmphex(os_pending(qts), ==, 1);
    /* with HOST_IRQ's OS 0 too: the line holds until both are gone */
    wr(qts, HOST_IRQ, 0);
    wr(qts, EVENT_ENABLE, 0);
    g_assert_cmphex(os_pending(qts), ==, 1);
    wr(qts, IRQ_OS_CLEAR(0), 1);
    g_assert_cmphex(os_pending(qts), ==, 0);
    /* a status written (R/W) counts as well */
    wr(qts, EVENT_ENABLE, BIT(5));
    wr(qts, EVENT_STATUS, BIT(5));
    g_assert_cmphex(os_pending(qts), ==, 1);
    wr(qts, EVENT_STATUS, 0);
    g_assert_cmphex(os_pending(qts), ==, 0);
    qtest_quit(qts);
}

/* ECC_RAM_INIT_KICK: a 1 initialises a block's RAMs at once, a 0 clears */
static void test_ecc_init(void)
{
    QTestState *qts = gpu_start();

    g_assert_cmphex(rd(qts, ECC_INIT_DONE), ==, 0);
    wr(qts, ECC_INIT_KICK, UINT64_MAX);
    g_assert_cmphex(rd(qts, ECC_INIT_KICK), ==, 0);     /* write only */
    g_assert_cmphex(rd(qts, ECC_INIT_DONE), ==, 0x1e);
    wr(qts, ECC_INIT_DONE, 0);                          /* read only */
    g_assert_cmphex(rd(qts, ECC_INIT_DONE), ==, 0x1e);
    wr(qts, ECC_INIT_KICK, 0);
    g_assert_cmphex(rd(qts, ECC_INIT_DONE), ==, 0);
    wr(qts, ECC_INIT_KICK, 0x8);                        /* USC */
    g_assert_cmphex(rd(qts, ECC_INIT_DONE), ==, 0x8);
    wr(qts, ECC_INIT_KICK, 0x1);                        /* reserved bit 0 */
    g_assert_cmphex(rd(qts, ECC_INIT_DONE), ==, 0);
    qtest_writeb(qts, GPU + ECC_INIT_KICK + 1, 0xff);   /* not its byte */
    g_assert_cmphex(rd(qts, ECC_INIT_DONE), ==, 0);
    qtest_quit(qts);
}

/* operations that are over at once, the fault status, the cache op */
static void test_operations(void)
{
    static const uint32_t selfclear[] = {
        PM_VHEAP_LOAD, PM_VHEAP_LOAD + 8, PM_VHEAP_LOAD + 16,
        TFBC_ZLS_CFI, TFBC_PBE_CFI, FW_MEM_INVAL,
    };
    QTestState *qts = gpu_start();

    for (int i = 0; i < ARRAY_SIZE(selfclear); i++) {
        wr(qts, selfclear[i], 0xf);
        g_assert_cmphex(rd(qts, selfclear[i]), ==, 0);
    }
    wr(qts, MCU_GLB_CFI, 0x3f);
    g_assert_cmphex(rd(qts, MCU_GLB_CFI_EVENT), ==, 0);

    wr(qts, FW_MEM_FAULT, UINT64_MAX);
    g_assert_cmphex(rd(qts, FW_MEM_FAULT), ==, 0);
    qtest_writeb(qts, GPU + FW_MEM_FAULT, 1);
    g_assert_cmphex(rd(qts, FW_MEM_FAULT), ==, 0);

    wr(qts, ACE_MAINT_CFG, 0x2);                    /* not enabled */
    g_assert_cmphex(rd(qts, ACE_MAINT_STATUS), ==, 0);
    wr(qts, ACE_MAINT_CFG, 0x1);                    /* no operation */
    g_assert_cmphex(rd(qts, ACE_MAINT_STATUS), ==, 0);
    for (int bit = 1; bit <= 3; bit++) {
        wr(qts, ACE_MAINT_CFG, 0x1000 | BIT(bit) | 1);
        g_assert_cmphex(rd(qts, ACE_MAINT_STATUS), ==, 1);
        wr(qts, ACE_MAINT_STATUS, 0);               /* the acknowledge */
        g_assert_cmphex(rd(qts, ACE_MAINT_STATUS), ==, 0);
    }
    qtest_quit(qts);
}

static void test_mtime(void)
{
    QTestState *qts = gpu_start();

    wr(qts, MTIME_SET, 0x123456789abcdef0ULL);
    g_assert_cmphex(rd(qts, MTIME_STAT), ==, 0x123456789abcdef0ULL);
    wr(qts, MTIME_CMP, 0x55);
    wr(qts, MTIME_CTRL, BIT(31) | 2);               /* SOFT_RESET */
    g_assert_cmphex(rd(qts, MTIME_STAT), ==, 0);
    g_assert_cmphex(rd(qts, MTIME_SET), ==, 0);
    g_assert_cmphex(rd(qts, MTIME_CMP), ==, 0);
    wr(qts, MTIME_SET, 7);                          /* held at 0 */
    wr(qts, MTIME_CMP, 8);
    g_assert_cmphex(rd(qts, MTIME_SET), ==, 0);
    g_assert_cmphex(rd(qts, MTIME_CMP), ==, 0);
    g_assert_cmphex(rd(qts, MTIME_STAT), ==, 0);
    wr(qts, MTIME_CTRL, 2);
    wr(qts, MTIME_SET, 7);
    g_assert_cmphex(rd(qts, MTIME_STAT), ==, 7);
    qtest_quit(qts);
}

/* TIMER: the core clock (TISCI 181/1) / 256; bit 63 repeats bit 31 */
static void test_timer(void)
{
    const int64_t s = 1000000000;
    QTestState *qts = gpu_start();
    uint64_t hz = tisci_get(qts, TISCI_GET_FREQ, 181, 1);
    uint64_t t0, t1, v;

    g_assert_cmpuint(hz, ==, 200000000);
    t0 = rd(qts, TIMER);
    qtest_clock_step(qts, s);
    t1 = rd(qts, TIMER);
    g_assert_cmpuint(t1 - t0, ==, hz / 256);        /* 781250 */
    wr(qts, TIMER, 0);                              /* read only */
    g_assert_cmpuint(rd(qts, TIMER), ==, t1);
    /* past 2^31 counts: 2749 s at 200 MHz */
    qtest_clock_step(qts, 2800 * s);
    v = rd(qts, TIMER);
    g_assert_true(v & (1ULL << 31));
    g_assert_true(v & (1ULL << 63));
    g_assert_cmpuint(extract64(v, 0, 48), ==, t1 + 2800 * (hz / 256));
    g_assert_cmphex(extract64(v, 48, 15), ==, 0);
    qtest_quit(qts);
}

/* SOC_TIMER_GRAY is the GTC's count, Gray coded */
static void test_soc_timer(void)
{
    QTestState *qts = gpu_start();
    uint64_t c;

    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_writel(qts, GTC_CNTCR, 1);
    qtest_clock_step(qts, 1234567890);
    c = qtest_readl(qts, GTC_CNTCVS) |
        (uint64_t)qtest_readl(qts, GTC_CNTCVS + 4) << 32;
    g_assert_cmpuint(c, >, 0);
    g_assert_cmphex(rd(qts, SOC_TIMER_GRAY), ==, c ^ (c >> 1));
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, SOC_TIMER_GRAY), !=, c ^ (c >> 1));
    qtest_quit(qts);
}

static void dirty(QTestState *qts)
{
    wr(qts, SCRATCH0, 1);
    wr(qts, CLK_CTRL, 0);
    wr(qts, SAFETY_ENABLE, BIT(7));
    wr(qts, GPU_LOCKUP, 1);
    wr(qts, GPIO_OUTPUT_REQ, 1);
    wr(qts, POWER_EVENT, 2);
    g_assert_true(pwr_pending(qts));
    wr(qts, HOST_IRQ, 1);
    wr(qts, EVENT_ENABLE, UINT64_MAX);
    wr(qts, EVENT_STATUS, BIT(5));
    wr(qts, ECC_INIT_KICK, 0x1e);
    g_assert_cmphex(os_pending(qts), ==, 3);
}

/* @timer_max: the most TIMER can have counted since the reset */
static void check_after_reset(QTestState *qts, const char *when,
                              uint64_t timer_max)
{
    check_all_reset(qts, when);
    g_assert_cmpuint(rd(qts, TIMER), <=, timer_max);
    g_assert_false(pwr_pending(qts));
    g_assert_cmphex(os_pending(qts), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PWR_REQ), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GP_OUT_REQ), ==, 0);
    /* the handshake starts over */
    wr(qts, GPIO_OUTPUT_REQ, 1);
    qtest_writel(qts, GP_OUT_ACK, 0x8000);
    g_assert_cmphex(rd(qts, EVENT_STATUS), ==, BIT(13));
}

/* a system reset and a MAIN-domain reset put everything back */
static void test_system_reset(void)
{
    QTestState *qts = gpu_start();

    dirty(qts);
    qtest_clock_step(qts, 10000000000LL);           /* TIMER 7812500 */
    g_assert_cmpuint(rd(qts, TIMER), >=, 7812500);
    qtest_system_reset(qts);
    check_after_reset(qts, "after a system reset", 0);
    qtest_quit(qts);
}

static void test_main_reset(void)
{
    QTestState *qts = gpu_start();

    int64_t ns = 100000000;
    int i;

    dirty(qts);
    qtest_clock_step(qts, 10000000000LL);           /* TIMER 7812500 */
    g_assert_cmpuint(rd(qts, TIMER), >=, 7812500);
    qtest_writel(qts, WKUP_WARMRST, 0x00060000);    /* SW_MAIN_WARMRST */
    for (i = 0; i < 100 && !(qtest_readl(qts, WKUP_RST_STAT) & 1); i++) {
        qtest_clock_step(qts, 1000000);
    }
    qtest_clock_step(qts, ns);
    g_assert_cmphex(rd(qts, SCRATCH0), ==, 0);
    /* counted again from 0: at most the time since the write, at 200 MHz */
    check_after_reset(qts, "after a MAIN reset",
                      (ns + i * 1000000LL) / 1280);
    qtest_quit(qts);
}

/*
 * The firmware processor's own power island (TRM SPRUJ52E 6.5.2) as TI's
 * software switches it: TISCI device 181 GPU_SS (TI's DT power domain
 * "firmware") is PSC0 PD_GPUCOM 20 / LPSC_gpucom 86, device 182 GPUCORE
 * ("dust") is PD_GPUCORE 21 / LPSC_gpucore 88 (TRM 5.2.2 Table 5-11, both
 * "PD can be disabled: Yes"). The firmware island goes on alone and stays
 * on while the core island goes on and off.
 */
#define PSC0            0x00400000ULL
#define PSC_PDSTAT(p)   (PSC0 + 0x200 + 4 * (p))
#define PSC_MDSTAT(m)   (PSC0 + 0x800 + 4 * (m))
#define GPU_FW_DEV      181
#define GPU_CORE_DEV    182
#define TISCI_GET_DEVICE 0x0201

/* GET_DEVICE current_state (0 off, 1 on) */
static uint8_t gpu_dev_current(QTestState *qts, uint32_t dev)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], TISCI_GET_DEVICE);
    stl_le_p(&req[8], dev);
    g_assert_true(tisci_xfer(qts, req, resp) & (1U << 1));
    return resp[17];
}

/* @fw, @core: whether each island (domain on, LPSC Enable) is on */
static void check_islands(QTestState *qts, bool fw, bool core)
{
    g_assert_cmphex(qtest_readl(qts, PSC_PDSTAT(20)) & 0x1f, ==, fw);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(86)) & 0x1f, ==, fw ? 3 : 0);
    g_assert_cmphex(qtest_readl(qts, PSC_PDSTAT(21)) & 0x1f, ==, core);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(88)) & 0x1f, ==,
                    core ? 3 : 0);
    g_assert_cmpuint(gpu_dev_current(qts, GPU_FW_DEV), ==, fw);
    g_assert_cmpuint(gpu_dev_current(qts, GPU_CORE_DEV), ==, core);
}

static void test_power_islands(void)
{
    QTestState *qts = gpu_start();

    check_islands(qts, false, false);
    g_assert_true(tisci_set_device(qts, GPU_FW_DEV, 2));       /* ON */
    check_islands(qts, true, false);
    g_assert_true(tisci_set_device(qts, GPU_CORE_DEV, 2));
    check_islands(qts, true, true);
    g_assert_true(tisci_set_device(qts, GPU_CORE_DEV, 0));     /* AUTO_OFF */
    check_islands(qts, true, false);
    g_assert_true(tisci_set_device(qts, GPU_FW_DEV, 0));
    check_islands(qts, false, false);
    qtest_quit(qts);
}

/*
 * TRM 5.5.18.2 / 5.2.2 Table 5-11: the GPU's module reset is MAIN PSC0
 * LPSC 86 (LPSC_gpucom, PD 20 PD_GPUCOM). Enable, then SwRstDisable (the
 * module reset) and Enable again: every register back to its reset, the
 * CTRL_MMR0 pins and lines low, the acknowledges of the dropped requests
 * cleared (sheet 76), and the handshakes work again.
 */
#define PSC_PTCMD       (PSC0 + 0x120)
#define PSC_PDCTL(d)    (PSC0 + 0x300 + 4 * (d))
#define PSC_MDCTL(m)    (PSC0 + 0xa00 + 4 * (m))
#define GPU_PD          20
#define GPU_LPSC        86

static void gpu_lpsc(QTestState *qts, uint32_t next)
{
    uint32_t v = qtest_readl(qts, PSC_MDCTL(GPU_LPSC));

    qtest_writel(qts, PSC_PDCTL(GPU_PD), 1);
    qtest_writel(qts, PSC_MDCTL(GPU_LPSC), (v & ~0x1fu) | next);
    qtest_writel(qts, PSC_PTCMD, BIT(GPU_PD));
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(GPU_LPSC)) & 0x1f, ==, next);
}

static void test_module_reset(void)
{
    QTestState *qts = gpu_start();

    gpu_lpsc(qts, 3);                               /* Enable */
    dirty(qts);
    qtest_writel(qts, PWR_ACK, 0x1);                /* COMPLETE */
    qtest_writel(qts, GP_OUT_ACK, 0x8000);
    g_assert_cmphex(qtest_readl(qts, PWR_ACK), ==, 0x1);
    g_assert_cmphex(qtest_readl(qts, GP_OUT_ACK), ==, 0x8000);
    qtest_clock_step(qts, 1000000000LL);            /* TIMER 781250 */
    g_assert_cmpuint(rd(qts, TIMER), >=, 781250);
    gpu_lpsc(qts, 0);                               /* SwRstDisable */
    g_assert_cmphex(qtest_readl(qts, PWR_ACK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GP_OUT_ACK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GP_IN_ACK), ==, 0);
    gpu_lpsc(qts, 3);
    check_after_reset(qts, "after the LPSC 86 module reset", 16);
    qtest_quit(qts);
}

/*
 * The bandwidth limiters are stubs: TI's resets, the R/W bits store, the
 * others keep their reset (W and NONE bits read their reset 0).
 */
static void test_limiters(void)
{
    QTestState *qts = gpu_start();
    static const uint32_t pat[] = { 0xffffffff, 0x00000000, 0xa5a5a5a5 };

    for (int i = 0; i < ARRAY_SIZE(lim_regs); i++) {
        const LimReg *r = &lim_regs[i];
        uint32_t got = qtest_readl(qts, r->addr);

        if (got != r->reset) {
            g_test_message("%s reset: 0x%08x, want 0x%08x", r->name, got,
                           r->reset);
            g_test_fail();
        }
        for (int k = 0; k < ARRAY_SIZE(pat); k++) {
            uint32_t want = (r->reset & ~r->rw) | (pat[k] & r->rw);

            qtest_writel(qts, r->addr, pat[k]);
            got = qtest_readl(qts, r->addr);
            if (got != want) {
                g_test_message("%s after 0x%08x: 0x%08x, want 0x%08x",
                               r->name, pat[k], got, want);
                g_test_fail();
            }
        }
        qtest_writel(qts, r->addr, r->reset);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gpu/reset", test_reset);
    qtest_add_func("/j784s4-gpu/readback", test_readback);
    qtest_add_func("/j784s4-gpu/widths", test_widths);
    qtest_add_func("/j784s4-gpu/ident-scratch", test_ident_scratch);
    qtest_add_func("/j784s4-gpu/event-clear", test_event_clear);
    qtest_add_func("/j784s4-gpu/safety", test_safety);
    qtest_add_func("/j784s4-gpu/clk-status", test_clk_status);
    qtest_add_func("/j784s4-gpu/gpio-out", test_gpio_out);
    qtest_add_func("/j784s4-gpu/gpio-in", test_gpio_in);
    qtest_add_func("/j784s4-gpu/power", test_power);
    qtest_add_func("/j784s4-gpu/host-irq", test_host_irq);
    qtest_add_func("/j784s4-gpu/event-irq", test_event_irq);
    qtest_add_func("/j784s4-gpu/ecc-init", test_ecc_init);
    qtest_add_func("/j784s4-gpu/operations", test_operations);
    qtest_add_func("/j784s4-gpu/mtime", test_mtime);
    qtest_add_func("/j784s4-gpu/timer", test_timer);
    qtest_add_func("/j784s4-gpu/soc-timer", test_soc_timer);
    qtest_add_func("/j784s4-gpu/system-reset", test_system_reset);
    qtest_add_func("/j784s4-gpu/main-reset", test_main_reset);
    qtest_add_func("/j784s4-gpu/module-reset", test_module_reset);
    qtest_add_func("/j784s4-gpu/bw-limiters", test_limiters);
    qtest_add_func("/j784s4-gpu/power-islands", test_power_islands);
    return g_test_run();
}
