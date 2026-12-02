/*
 * QTests of the J784S4 MCAN registers: reset values and access types of
 * every MCANSS wrapper and M_CAN core register of TI's register workbook
 * (sheet 155, table j784s4-mcan-regs.c.inc made from it), on all 20
 * instances (main_mcan0-17, mcu_mcan0/1), and the ECC aggregators'
 * identification registers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * /j784s4-mcan-regs/reset: every register of every instance reads its
 * workbook reset value (MCANSS_STAT: MEM_INIT_DONE and ENABLE_FDOE read
 * 1, the model's RAM init is done at once and every J784S4 MCAN is CAN
 * FD; TRM 12.4.4.1); each ECC aggregator REV 66A03A01h, STAT 2.
 * /j784s4-mcan-regs/access: on main_mcan0, main_mcan4, main_mcan17 and
 * mcu_mcan1: the R/W registers take every R/W field bit and nothing else
 * in configuration mode (CCCR.INIT and CCE) and keep their value outside
 * it if protected (TRM 12.4.4.3.3.1); R registers ignore writes; the
 * reserved words read 0 and set IR.ARA; the wrapper's set/clear pairs.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct McanReg {
    int region;
    uint32_t off, reset, rw, r, w1tc, w1ts, w, wtc;
    const char *name;
} McanReg;

static const McanReg regs[] = {
#include "j784s4-mcan-regs.c.inc"
};

#define NUM     20

static uint64_t SS(int n)
{
    return n < 14 ? 0x02700000ULL + n * 0x10000 :
           n < 18 ? 0x02680000ULL + (n - 14) * 0x10000 :
                    0x40520000ULL + (n - 18) * 0x40000;
}

static uint64_t CORE(int n)
{
    return SS(n) + (n < 18 ? 0x1000 : 0x8000);
}

static uint64_t ECC(int n)
{
    return n < 8 ? 0x02a78000ULL + n * 0x1000 :
           n < 18 ? 0x02a40000ULL + (n - 8) * 0x1000 :
                    0x40700000ULL + (n - 18) * 0x1000;
}

static uint64_t addr(int n, const McanReg *r)
{
    return (r->region ? CORE(n) : SS(n)) + r->off;
}

#define CCCR    0x18
#define IR      0x50
#define INIT    1
#define CCE     2
#define IR_ARA  (1u << 29)

/* registers the access test leaves to the function tests */
static bool special(const McanReg *r)
{
    static const char *const names[] = {
        "MCAN_CORE_CCCR",       /* INIT/CCE handshake: ti-mcan-test */
        "MCAN_CORE_TEST",       /* needs CCCR.TEST: below */
        "MCAN_CORE_TSCV", "MCAN_CORE_TOCV",     /* counters */
        "MCAN_CORE_TXBAR", "MCAN_CORE_TXBCR",   /* requests */
        "MCAN_CORE_RXF0A", "MCAN_CORE_RXF1A", "MCAN_CORE_TXEFA",
    };

    for (int i = 0; i < ARRAY_SIZE(names); i++) {
        if (!strcmp(r->name, names[i])) {
            return true;
        }
    }
    return false;
}

/* M_CAN registers writable only with INIT = CCE = 1 (TRM 12.4.4.3.3.1) */
static bool protected(const McanReg *r)
{
    static const char *const names[] = {
        "MCAN_CORE_DBTP", "MCAN_CORE_RWD", "MCAN_CORE_NBTP",
        "MCAN_CORE_TSCC", "MCAN_CORE_TOCC", "MCAN_CORE_TDCR",
        "MCAN_CORE_GFC", "MCAN_CORE_SIDFC", "MCAN_CORE_XIDFC",
        "MCAN_CORE_XIDAM", "MCAN_CORE_RXF0C", "MCAN_CORE_RXBC",
        "MCAN_CORE_RXF1C", "MCAN_CORE_RXESC", "MCAN_CORE_TXBC",
        "MCAN_CORE_TXESC", "MCAN_CORE_TXEFC",
    };

    for (int i = 0; i < ARRAY_SIZE(names); i++) {
        if (!strcmp(r->name, names[i])) {
            return true;
        }
    }
    return false;
}

static void test_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int n = 0; n < NUM; n++) {
        for (int i = 0; i < ARRAY_SIZE(regs); i++) {
            const McanReg *r = &regs[i];
            uint32_t want = r->reset;

            if (r->region == 0 && r->off == 0x8) {
                want = 0x6;     /* MCANSS_STAT, see the header */
            }
            if (qtest_readl(q, addr(n, r)) != want) {
                g_test_message("instance %d %s 0x%" PRIx64, n, r->name,
                               addr(n, r));
            }
            g_assert_cmphex(qtest_readl(q, addr(n, r)), ==, want);
            if (r->region == 2) {
                /* a reserved word's read sets IR.ARA (IR is R/W1TC) */
                g_assert_cmphex(qtest_readl(q, CORE(n) + IR), ==, IR_ARA);
                qtest_writel(q, CORE(n) + IR, IR_ARA);
                g_assert_cmphex(qtest_readl(q, CORE(n) + IR), ==, 0);
            }
        }
        g_assert_cmphex(qtest_readl(q, ECC(n)), ==, 0x66a03a01);
        g_assert_cmphex(qtest_readl(q, ECC(n) + 0xc), ==, 2);
    }
    qtest_quit(q);
}

static void access_one(QTestState *q, int n)
{
    /* configuration mode */
    qtest_writel(q, CORE(n) + CCCR, INIT);
    qtest_writel(q, CORE(n) + CCCR, INIT | CCE);
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const McanReg *r = &regs[i];
        uint64_t a = addr(n, r);
        uint32_t want;

        if (r->region != 1 || special(r)) {
            continue;
        }
        if (r->rw && !r->w1tc && !r->w1ts && !r->w && !r->wtc) {
            /* R/W: every field bit and nothing else */
            qtest_writel(q, a, 0xffffffff);
            want = r->rw;
            if (!strcmp(r->name, "MCAN_CORE_RWD")) {
                want |= 0xff00;     /* WDV = WDC: the RAM answers at once */
            }
            g_assert_cmphex(qtest_readl(q, a), ==, want);
            qtest_writel(q, a, 0);
            g_assert_cmphex(qtest_readl(q, a), ==, 0);
            qtest_writel(q, a, r->reset);
            g_assert_cmphex(qtest_readl(q, a), ==, r->reset);
        } else if (!r->rw && !r->w1tc && !r->w1ts && !r->w && !r->wtc &&
                   strcmp(r->name, "MCAN_CORE_ECR") &&
                   strcmp(r->name, "MCAN_CORE_PSR")) {
            /* R (and CUST, all reserved): writes ignored */
            qtest_writel(q, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(q, a), ==, r->reset);
        }
    }
    /* the R/W1TC New Data flags: a write of 1 to a clear flag does nothing */
    qtest_writel(q, CORE(n) + 0x98, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x98), ==, 0);
    /* IR.ARA cleared by writing 1, reserved words: read 0, set ARA */
    qtest_writel(q, CORE(n) + IR, 0xffffffff);
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const McanReg *r = &regs[i];

        if (r->region != 2) {
            continue;
        }
        g_assert_cmphex(qtest_readl(q, addr(n, r)), ==, 0);
        g_assert_cmphex(qtest_readl(q, CORE(n) + IR), ==, IR_ARA);
        qtest_writel(q, CORE(n) + IR, IR_ARA);
        qtest_writel(q, addr(n, r), 0xffffffff);
        g_assert_cmphex(qtest_readl(q, CORE(n) + IR), ==, IR_ARA);
        qtest_writel(q, CORE(n) + IR, IR_ARA);
    }
    /* TEST: writable with CCCR.TEST; TX = 3 recessive, RX reads 1 */
    qtest_writel(q, CORE(n) + 0x10, 0x70);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x10), ==, 0);
    qtest_writel(q, CORE(n) + CCCR, INIT | CCE | 0x80);
    qtest_writel(q, CORE(n) + 0x10, 0xff);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x10), ==, 0xf0);
    /*
     * TX = 2 (dominant) with CCCR.INIT set: the TX pin stays recessive
     * (TRM 12.4.4.3.3.1), so RX reads 1; dominant once INIT is cleared:
     * j784s4-mcan-func-test tx-dominant-init (M3)
     */
    qtest_writel(q, CORE(n) + 0x10, 0x40);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x10), ==, 0xc0);
    qtest_writel(q, CORE(n) + CCCR, INIT | CCE);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x10), ==, 0);
    qtest_writel(q, CORE(n) + CCCR, INIT | CCE | 0x80);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x10), ==, 0x80);  /* reset */
    qtest_writel(q, CORE(n) + CCCR, INIT | CCE);
    /* CCCR.CSA is R */
    qtest_writel(q, CORE(n) + CCCR, INIT | CCE | 0x8);
    g_assert_cmphex(qtest_readl(q, CORE(n) + CCCR), ==, INIT | CCE);

    /* out of configuration mode: the protected registers keep their value */
    qtest_writel(q, CORE(n) + CCCR, INIT);
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const McanReg *r = &regs[i];

        if (r->region != 1 || !protected(r)) {
            continue;
        }
        qtest_writel(q, addr(n, r), ~r->reset);
        g_assert_cmphex(qtest_readl(q, addr(n, r)), ==, r->reset);
    }
    /* IE, ILS, ILE, TXBTIE, TXBCIE: writable at any time */
    qtest_writel(q, CORE(n) + 0x54, 0xffffffff);      /* 20: BECE (sheet) */
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x54), ==, 0x3fffffff);
    qtest_writel(q, CORE(n) + 0x58, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x58), ==, 0x3fffffff);
    qtest_writel(q, CORE(n) + 0x5c, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0x5c), ==, 3);
    qtest_writel(q, CORE(n) + 0xe0, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0xe0), ==, 0xffffffff);
    qtest_writel(q, CORE(n) + 0xe4, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CORE(n) + 0xe4), ==, 0xffffffff);
    for (uint32_t o = 0x54; o <= 0x5c; o += 4) {
        qtest_writel(q, CORE(n) + o, 0);
    }

    /* the wrapper */
    qtest_writel(q, SS(n) + 0x00, 0xffffffff);              /* PID: R */
    g_assert_cmphex(qtest_readl(q, SS(n)), ==, 0x68e05101);
    qtest_writel(q, SS(n) + 0x04, 0xffffffff);              /* CTRL 6:3 */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x04), ==, 0x78);
    qtest_writel(q, SS(n) + 0x04, 0x08);
    qtest_writel(q, SS(n) + 0x08, 0xffffffff);              /* STAT: R */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x08), ==, 0x6);
    qtest_writel(q, SS(n) + 0x18, 0xffffffff);              /* IE W1TS */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x18), ==, 1);
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x1c), ==, 0);   /* IES */
    qtest_writel(q, SS(n) + 0x10, 0xffffffff);              /* IRS W1TS */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x10), ==, 1);
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x1c), ==, 1);
    qtest_writel(q, SS(n) + 0x1c, 0);                       /* IES: R */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x1c), ==, 1);
    qtest_writel(q, SS(n) + 0x14, 1);                       /* IECS W1TC */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x1c), ==, 0);
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x14), ==, 0);   /* W: reads 0 */
    qtest_writel(q, SS(n) + 0x0c, 1);                       /* ICS clears */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x0c), ==, 0);
    qtest_writel(q, SS(n) + 0x24, 0xffffffff);              /* PRESCALER */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x24), ==, 0xffffff);
    qtest_writel(q, SS(n) + 0x24, 0);
    qtest_writel(q, SS(n) + 0x28, 0xffffffff);              /* CNTR: R */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x28), ==, 0);
    qtest_writel(q, SS(n) + 0x20, 0xff);                    /* EOI: W */
    g_assert_cmphex(qtest_readl(q, SS(n) + 0x20), ==, 0);
}

static void test_access(void)
{
    static const int inst[] = { 0, 4, 17, 19 };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        g_test_message("instance %d", inst[i]);
        access_one(q, inst[i]);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-regs/reset", test_reset);
    qtest_add_func("/j784s4-mcan-regs/access", test_access);
    return g_test_run();
}
