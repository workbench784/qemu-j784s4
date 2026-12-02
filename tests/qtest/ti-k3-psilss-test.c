/*
 * QTests for the J784S4 PSI-L subsystems' MMRs (hw/dma/ti-k3-psilss.c):
 * NAVSS0_PSILSS_0 with its VIRT_ALIAS_0-15 windows, MCU_NAVSS0_PSILSS_0
 * and the peripherals' PSILSSs (MAIN_USART, CPSW, DEBUG, CSI, DMPAC_VPAC)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's register workbook J784S4_Registers_Public_20250808
 * sheets 71, 73, 83, 94, 154, 196, 197 (ti-k3-psilss-regs.h, generated);
 * TRM SPRUJ52E 10.2.9.2.3 (link status, links gone down while the PSILSS
 * is out of reset, an event on it; an endpoint's reset takes its link
 * down), Tables 10-145/10-146 (endpoint order, HW-VERIFY in the model),
 * Table 5-11 (CSI_RX_IF0 LPSC 53 in domain 2, VPAC0 LPSC 106 in domain
 * 29). The INTA side as tests/qtest/ti-k3-navss-test.c: Linux's TISCI
 * RM_RING_CFG and RM_IRQ_SET for host 12 (A72_2), event 56 to the main
 * UDMASS INTA's VINT 56 bit 0.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "ti-k3-psilss-regs.h"

#define P_PID       0x00
#define P_CONFIG    0x04
#define P_EVENT     0x10
#define P_LINK      0x20
#define P_DOWN      0x40

typedef struct Psilss {
    const char *path;
    uint64_t base;
    unsigned eps;
} Psilss;

static const Psilss psilss[] = {
    { "/machine/soc/main-psilss", 0x31170000ULL, 30 },
    { "/machine/soc/mcu-psilss", 0x285e0000ULL, 21 },
    { "/machine/soc/usart-psilss", 0x03400000ULL, 5 },
    { "/machine/soc/cpsw-psilss", 0x03404000ULL, 5 },
    { "/machine/soc/debug-psilss", 0x03408000ULL, 3 },
    { "/machine/soc/csi-psilss", 0x03410000ULL, 6 },
    { "/machine/soc/dmpac-psilss", 0x0341c000ULL, 6 },
};
#define CSI         (&psilss[5])
#define DMPAC       (&psilss[6])

/* NAVSS0_VIRT_ALIAS_n_PSILSS0_CFG_MMRS (sheet 197) */
#define MAIN_ALIAS(n)   (0x4b01170000ULL + 0x10000000ULL * (n))

#define MAIN_PSC    0x00400000ULL

/* TISCI over the secure proxy, host 12 (as ti-k3-navss-test.c) */
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60
#define AOP                 (1U << 1)
#define ACK                 (1U << 1)
#define RM_IRQ_SET          0x1000
#define RM_RING_CFG         0x1110
#define DEV_RINGACC         315
#define DEV_INTA            321
#define INTA                0x33d00000ULL
#define VINT(v)             (INTA + 0x1000ULL * (v))
#define STATUS_SET          0x10
#define STATUS_CLEAR        0x18
#define DDR                 0x80000000ULL

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static bool xfer(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    return ldl_le_p(&resp.b[4]) & ACK;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static void set_link(QTestState *qts, const Psilss *p, int ep, int up)
{
    qtest_set_irq_in(qts, p->path, "link", ep, up);
}

/* every register of the seven sheets reads TI's reset */
static void test_resets(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(psilss_regs); i++) {
        uint32_t v = qtest_readl(qts, psilss_regs[i].addr);

        if (v != psilss_regs[i].reset) {
            g_test_message("%s at 0x%" PRIx64 ": 0x%08x, TI 0x%08x",
                           psilss_regs[i].name, psilss_regs[i].addr, v,
                           psilss_regs[i].reset);
        }
        g_assert_cmphex(v, ==, psilss_regs[i].reset);
    }
    qtest_quit(qts);
}

/* PID, CONFIG, LINK read-only; EVENT 15:0 R/W; DOWN W1C of 0 bits */
static void test_access(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(psilss); i++) {
        uint64_t b = psilss[i].base;
        uint32_t pid = qtest_readl(qts, b + P_PID);

        qtest_writel(qts, b + P_PID, ~pid);
        qtest_writel(qts, b + P_CONFIG, 0);
        qtest_writel(qts, b + P_LINK, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + P_PID), ==, pid);
        g_assert_cmphex(qtest_readl(qts, b + P_CONFIG), ==, psilss[i].eps);
        g_assert_cmphex(qtest_readl(qts, b + P_LINK), ==, 0);
        qtest_writel(qts, b + P_EVENT, 0xabcd0000 | i);
        g_assert_cmphex(qtest_readl(qts, b + P_EVENT), ==, i);
        qtest_writel(qts, b + P_DOWN, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + P_DOWN), ==, 0);
    }
    /* the VIRT_ALIAS windows are NAVSS0_PSILSS_0's own registers */
    qtest_writel(qts, MAIN_ALIAS(7) + P_EVENT, 0x1234);
    g_assert_cmphex(qtest_readl(qts, 0x31170000ULL + P_EVENT), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, MAIN_ALIAS(15) + P_EVENT), ==, 0x1234);
    qtest_quit(qts);
}

/*
 * LINK follows each endpoint's link; a link going down sets its DOWN bit,
 * which stays (a link coming up again does not clear it) until a W1C
 */
static void test_link_down(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(psilss); i++) {
        const Psilss *p = &psilss[i];
        uint32_t all = p->eps >= 32 ? UINT32_MAX : (1u << p->eps) - 1;
        unsigned top = p->eps - 1;

        for (unsigned ep = 0; ep < p->eps; ep++) {
            set_link(qts, p, ep, 1);
            g_assert_cmphex(qtest_readl(qts, p->base + P_LINK), ==,
                            (2u << ep) - 1);
        }
        g_assert_cmphex(qtest_readl(qts, p->base + P_DOWN), ==, 0);
        g_assert_cmphex(qtest_readl(qts, p->base + P_LINK), ==, all);
        set_link(qts, p, top, 0);
        set_link(qts, p, 0, 0);
        g_assert_cmphex(qtest_readl(qts, p->base + P_LINK), ==,
                        all & ~(1u << top) & ~1u);
        g_assert_cmphex(qtest_readl(qts, p->base + P_DOWN), ==,
                        (1u << top) | 1u);
        /* a link already down going down again: nothing new */
        set_link(qts, p, top, 0);
        set_link(qts, p, top, 1);
        g_assert_cmphex(qtest_readl(qts, p->base + P_DOWN), ==,
                        (1u << top) | 1u);
        g_assert_cmphex(qtest_readl(qts, p->base + P_LINK), ==, all & ~1u);
        qtest_writel(qts, p->base + P_DOWN, 1u << top);
        g_assert_cmphex(qtest_readl(qts, p->base + P_DOWN), ==, 1);
        qtest_writel(qts, p->base + P_DOWN, 1);
        g_assert_cmphex(qtest_readl(qts, p->base + P_DOWN), ==, 0);
    }
    /* seen through a VIRT_ALIAS window too */
    g_assert_cmphex(qtest_readl(qts, MAIN_ALIAS(3) + P_LINK), ==,
                    0x3ffffffe);
    set_link(qts, &psilss[0], 5, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_ALIAS(3) + P_DOWN), ==, 1u << 5);
    qtest_writel(qts, MAIN_ALIAS(9) + P_DOWN, 1u << 5);
    g_assert_cmphex(qtest_readl(qts, 0x31170000ULL + P_DOWN), ==, 0);
    qtest_quit(qts);
}

/* PSC0: domain @pd on, LPSC @lpsc to @next (3 Enable, 0 SwRstDisable) */
static void psc_go(QTestState *qts, unsigned pd, unsigned lpsc,
                   uint32_t next)
{
    qtest_writel(qts, MAIN_PSC + 0x300 + 4 * pd, 1);
    qtest_writel(qts, MAIN_PSC + 0xa00 + 4 * lpsc, next);
    qtest_writel(qts, MAIN_PSC + 0x120, 1u << pd);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 4 * lpsc) & 0x1f,
                    ==, next);
}

/*
 * The SoC's endpoint links follow their LPSCs: CSI_RX_IF0 (LPSC 53) is
 * CSI_PSILSS0 endpoint 3 (RX0), VPAC0 (106) DMPAC_VPAC_PSILSS0 1 and 2
 */
static void test_lpsc(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, CSI->base + P_LINK), ==, 0);
    psc_go(qts, 2, 53, 3);
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_LINK), ==, 1u << 3);
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_DOWN), ==, 0);
    psc_go(qts, 2, 53, 0);
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_LINK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_DOWN), ==, 1u << 3);

    psc_go(qts, 29, 106, 3);
    g_assert_cmphex(qtest_readl(qts, DMPAC->base + P_LINK), ==, 0x6);
    psc_go(qts, 29, 106, 0);
    g_assert_cmphex(qtest_readl(qts, DMPAC->base + P_LINK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMPAC->base + P_DOWN), ==, 0x6);
    /* the other instances saw nothing */
    g_assert_cmphex(qtest_readl(qts, 0x31170000ULL + P_DOWN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x03400000ULL + P_DOWN), ==, 0);
    qtest_quit(qts);
}

/* struct ti_sci_msg_rm_ring_cfg_req, struct ti_sci_msg_req_manage_irq */
static void map_event56(QTestState *qts)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], DEV_RINGACC);
    stw_le_p(&m.b[14], 878);
    stl_le_p(&m.b[16], (uint32_t)DDR);
    stl_le_p(&m.b[24], 16);
    m.b[28] = 1;
    m.b[29] = 1;
    g_assert_true(xfer(qts, &m));
    m = msg(RM_IRQ_SET);
    stl_le_p(&m.b[8], 0x3c);
    stw_le_p(&m.b[12], DEV_RINGACC);
    stw_le_p(&m.b[14], 878);
    stw_le_p(&m.b[20], DEV_INTA);
    stw_le_p(&m.b[22], 56);
    stw_le_p(&m.b[24], 56);
    m.b[26] = 0;
    m.b[27] = 0xff;
    g_assert_true(xfer(qts, &m));
}

/*
 * A link going down sends global event EVENT.EVT: with EVT 56 mapped to
 * the main INTA's VINT 56 bit 0 its status sets; EVT FFFFh sends none
 */
static void test_event(void)
{
    QTestState *qts = start();

    map_event56(qts);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUS_SET), ==, 0);
    set_link(qts, CSI, 4, 1);
    set_link(qts, CSI, 4, 0);                   /* EVT FFFFh: no event */
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_DOWN), ==, 1u << 4);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUS_SET), ==, 0);

    qtest_writel(qts, CSI->base + P_EVENT, 56);
    set_link(qts, CSI, 4, 1);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUS_SET), ==, 0);
    set_link(qts, CSI, 4, 0);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUS_SET), ==, 1);
    qtest_writeq(qts, VINT(56) + STATUS_CLEAR, 1);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUS_SET), ==, 0);

    /* the MCU PSILSS's event goes the same way */
    qtest_writel(qts, psilss[1].base + P_EVENT, 56);
    set_link(qts, &psilss[1], 20, 1);
    set_link(qts, &psilss[1], 20, 0);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUS_SET), ==, 1);
    qtest_quit(qts);
}

/* a reset: EVENT FFFFh, DOWN 0, nothing latched by the reset itself */
static void test_reset(void)
{
    QTestState *qts = start();

    psc_go(qts, 2, 53, 3);
    set_link(qts, DMPAC, 0, 1);
    set_link(qts, DMPAC, 0, 0);
    qtest_writel(qts, DMPAC->base + P_EVENT, 0x77);
    g_assert_cmphex(qtest_readl(qts, DMPAC->base + P_DOWN), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_LINK), ==, 1u << 3);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, DMPAC->base + P_DOWN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DMPAC->base + P_EVENT), ==, 0xffff);
    /* the PSC's reset took CSI_RX_IF0's link down, inside the reset */
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_LINK), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CSI->base + P_DOWN), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-psilss/resets", test_resets);
    qtest_add_func("/ti-k3-psilss/access", test_access);
    qtest_add_func("/ti-k3-psilss/link-down", test_link_down);
    qtest_add_func("/ti-k3-psilss/lpsc", test_lpsc);
    qtest_add_func("/ti-k3-psilss/event", test_event);
    qtest_add_func("/ti-k3-psilss/reset", test_reset);
    return g_test_run();
}
