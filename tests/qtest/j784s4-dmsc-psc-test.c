/*
 * QTests (the implementer's): TISCI devices on the j784s4-evm
 * drive their LPSCs and read them back, per host with exclusive claims
 * (TISCI 12.02.03 pm/devices.html; TRM SPRUJ52E 5.2.2 Tables 5-11 to
 * 5-13; ti-dmsc-j784s4-psc.c), and GET_CLOCK's current state follows the
 * device (pm/clocks.html).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-tisci.h"

#define PSC0            0x00400000ULL      /* MAIN PSC0 */
#define PDSTAT(n)       (0x200 + 4 * (n))
#define PDCTL(n)        (0x300 + 4 * (n))
#define MDSTAT(n)       (0x800 + 4 * (n))
#define MDCTL(n)        (0xa00 + 4 * (n))
#define PTCMD           0x120

#define SET_CLOCK       0x0100
#define GET_CLOCK       0x0101
#define SET_DEVICE      0x0200
#define GET_DEVICE      0x0201
#define SET_RESETS      0x0202
#define F_ACK           (1U << 1)
#define F_RESET_ISO     (1U << 9)
#define F_EXCLUSIVE     (1U << 10)

#define UART5           392     /* LPSC 45, domain 1 (Table 5-11) */
#define UART8           395
#define DMPAC0          92      /* LPSC 103, domain 28: "can be disabled" */

/* Host 12 on threads 13/11 (Linux), host 35 on 87/86 (MAIN R5FSS0 core 0) */
typedef struct Host {
    uint8_t id;
    unsigned tx, rx;
} Host;

static const Host linux_host = { 12, 13, 11 };
static const Host r5_host = { 35, 87, 86 };

/* A request on the host's thread; its answer is read by sp_recv() */
static void sp_send(QTestState *qts, const Host *h, uint16_t type,
                    uint32_t flags, uint8_t *req)
{
    static uint8_t seq;

    stw_le_p(&req[0], type);
    req[2] = h->id;
    req[3] = ++seq;
    stl_le_p(&req[4], (1U << 1) | flags);
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        qtest_writel(qts, TISCI_SP_TARGET(h->tx) + 4 + 4 * i,
                     ldl_le_p(&req[4 * i]));
    }
}

/* The answer to @req: its flags word */
static uint32_t sp_recv(QTestState *qts, const Host *h, const uint8_t *req,
                        uint8_t *resp)
{
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, TISCI_SP_RT(h->rx)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, TISCI_SP_RT(h->rx)) & 0xff, >, 0);
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        stl_le_p(&resp[4 * i],
                 qtest_readl(qts, TISCI_SP_TARGET(h->rx) + 4 + 4 * i));
    }
    g_assert_cmpuint(resp[3], ==, req[3]);
    return ldl_le_p(&resp[4]);
}

static uint32_t xfer(QTestState *qts, const Host *h, uint16_t type,
                     uint32_t flags, uint8_t *req, uint8_t *resp)
{
    sp_send(qts, h, type, flags, req);
    return sp_recv(qts, h, req, resp);
}

static bool set_device(QTestState *qts, const Host *h, uint32_t dev,
                       uint8_t state, uint32_t flags)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stl_le_p(&req[8], dev);
    req[16] = state;
    return xfer(qts, h, SET_DEVICE, flags, req, resp) & F_ACK;
}

static bool set_resets(QTestState *qts, uint32_t dev, uint32_t resets)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stl_le_p(&req[8], dev);
    stl_le_p(&req[12], resets);
    return xfer(qts, &linux_host, SET_RESETS, 0, req, resp) & F_ACK;
}

typedef struct DevState {
    uint32_t ctx_loss, resets;
    uint8_t prog, cur;
} DevState;

static DevState get_device(QTestState *qts, const Host *h, uint32_t dev)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];
    DevState d;

    stl_le_p(&req[8], dev);
    g_assert_true(xfer(qts, h, GET_DEVICE, 0, req, resp) & F_ACK);
    d.ctx_loss = ldl_le_p(&resp[8]);
    d.resets = ldl_le_p(&resp[12]);
    d.prog = resp[16];
    d.cur = resp[17];
    return d;
}

static uint8_t clock_current(QTestState *qts, uint32_t dev, uint8_t clk)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stl_le_p(&req[8], dev);
    req[12] = clk;
    stl_le_p(&req[13], clk);
    g_assert_true(xfer(qts, &linux_host, GET_CLOCK, 0, req, resp) & F_ACK);
    return resp[9];
}

static void set_clock(QTestState *qts, uint32_t dev, uint8_t clk,
                      uint8_t state)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stl_le_p(&req[8], dev);
    req[12] = clk;
    req[13] = state;
    stl_le_p(&req[14], clk);
    g_assert_true(xfer(qts, &linux_host, SET_CLOCK, 0, req, resp) & F_ACK);
}

/* SET_DEVICE ON / AUTO_OFF moves the device's LPSC, GET_DEVICE reads it */
static void test_set_device_lpsc(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    DevState d;

    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 0);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.cur, ==, 0);
    g_assert_cmpuint(d.ctx_loss, ==, 0);

    g_assert_true(set_device(qts, &linux_host, UART8, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(1)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(45)), ==, 0x103);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.prog, ==, 2);
    g_assert_cmpuint(d.cur, ==, 1);

    /* RETENTION: Disable, the device stays on (powered) */
    g_assert_true(set_device(qts, &linux_host, UART8, 1, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 2);
    g_assert_cmpuint(get_device(qts, &linux_host, UART8).cur, ==, 1);

    /* AUTO_OFF: SwRstDisable, context lost once; domain 1 stays on */
    g_assert_true(set_device(qts, &linux_host, UART8, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(1)) & 1, ==, 1);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.prog, ==, 0);
    g_assert_cmpuint(d.cur, ==, 0);
    g_assert_cmpuint(d.ctx_loss, ==, 1);

    /* UART5 shares LPSC 45: on while either is held */
    g_assert_true(set_device(qts, &linux_host, UART5, 2, 0));
    g_assert_true(set_device(qts, &linux_host, UART8, 2, 0));
    g_assert_true(set_device(qts, &linux_host, UART8, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 3);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.prog, ==, 0);
    g_assert_cmpuint(d.cur, ==, 1);
    g_assert_true(set_device(qts, &linux_host, UART5, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 0);

    /* a domain the TRM says can be disabled goes off with its last LPSC */
    g_assert_true(set_device(qts, &linux_host, DMPAC0, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(28)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(103)) & 0x3f, ==, 3);
    g_assert_true(set_device(qts, &linux_host, DMPAC0, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(28)) & 1, ==, 0);
    g_assert_cmpuint(get_device(qts, &linux_host, DMPAC0).cur, ==, 0);
    qtest_quit(qts);
}

/* What TI's R5 SPL writes to a PSC shows in GET_DEVICE */
static void test_psc_register_path(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    DevState d;

    qtest_writel(qts, PSC0 + PDCTL(1), 1);
    qtest_writel(qts, PSC0 + MDCTL(45), 0x103);
    qtest_writel(qts, PSC0 + PTCMD, 1U << 1);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.prog, ==, 0);
    g_assert_cmpuint(d.cur, ==, 1);
    /* the SPL turns it off: context lost */
    qtest_writel(qts, PSC0 + MDCTL(45), 0x100);
    qtest_writel(qts, PSC0 + PTCMD, 1U << 1);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.cur, ==, 0);
    g_assert_cmpuint(d.ctx_loss, ==, 1);
    qtest_quit(qts);
}

/* Two hosts: the device is on while either holds it; exclusive claims */
static void test_hosts_exclusive(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_true(set_device(qts, &linux_host, UART8, 2, F_EXCLUSIVE));
    g_assert_false(set_device(qts, &r5_host, UART8, 2, 0));
    g_assert_false(set_device(qts, &r5_host, UART8, 1, 0));
    /* a put by the other host is no claim: ACK */
    g_assert_true(set_device(qts, &r5_host, UART8, 0, 0));
    g_assert_true(set_device(qts, &linux_host, UART8, 0, 0));
    g_assert_true(set_device(qts, &r5_host, UART8, 2, 0));
    /* held by host 35 now: host 12 can't claim it exclusively */
    g_assert_false(set_device(qts, &linux_host, UART8, 2, F_EXCLUSIVE));
    g_assert_true(set_device(qts, &linux_host, UART8, 2, 0));
    g_assert_cmpuint(get_device(qts, &linux_host, UART8).prog, ==, 2);
    g_assert_true(set_device(qts, &linux_host, UART8, 0, 0));
    /* each host reads its own programmed state; the device stays on */
    g_assert_cmpuint(get_device(qts, &linux_host, UART8).prog, ==, 0);
    g_assert_cmpuint(get_device(qts, &r5_host, UART8).prog, ==, 2);
    g_assert_cmpuint(get_device(qts, &linux_host, UART8).cur, ==, 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 3);
    g_assert_true(set_device(qts, &r5_host, UART8, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 0);
    qtest_quit(qts);
}

/* SET_DEVICE_RESETS: LRST bit 0, MRST bit 1; RESET_ISO flag */
static void test_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_true(set_device(qts, &linux_host, UART8, 2, F_RESET_ISO));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(45)), ==, 0x1103);
    g_assert_true(set_device(qts, &linux_host, UART8, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(45)), ==, 0x103);
    /* MRST with the device enabled: SyncReset */
    g_assert_true(set_resets(qts, UART8, 2));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 1);
    g_assert_cmpuint(get_device(qts, &linux_host, UART8).resets, ==, 2);
    /* LRST: LRSTZ clear whatever the module state */
    g_assert_true(set_resets(qts, UART8, 1));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(45)) & 0x100, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x100, ==, 0);
    g_assert_true(set_resets(qts, UART8, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x100, ==, 0x100);
    /* MRST in retention: SwRstDisable, the device powered but off */
    g_assert_true(set_device(qts, &linux_host, UART8, 1, 0));
    g_assert_true(set_resets(qts, UART8, 2));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(1)) & 1, ==, 1);
    qtest_quit(qts);
}

/* GET_CLOCK current state: REQ, or AUTO with the device on */
static void test_clock_state(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmpuint(clock_current(qts, UART8, 0), ==, 0);
    g_assert_true(set_device(qts, &linux_host, UART8, 2, 0));
    g_assert_cmpuint(clock_current(qts, UART8, 0), ==, 1);
    set_clock(qts, UART8, 0, 0);            /* UNREQ */
    g_assert_cmpuint(clock_current(qts, UART8, 0), ==, 0);
    set_clock(qts, UART8, 0, 1);            /* AUTO */
    g_assert_true(set_device(qts, &linux_host, UART8, 0, 0));
    g_assert_cmpuint(clock_current(qts, UART8, 0), ==, 0);
    set_clock(qts, UART8, 0, 2);            /* REQ, the device off */
    g_assert_cmpuint(clock_current(qts, UART8, 0), ==, 1);
    qtest_quit(qts);
}

/*
 * PSC0 PD 1, PD_mcanss, "PD can be disabled: No" (TRM SPRUJ52E 5.2.2
 * Table 5-11), is on from reset; its LPSCs 34-47 stay in SwRstDisable.
 */
static void test_pd1_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(1)), ==, 0x301);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDCTL(1)) & 1, ==, 1);
    for (unsigned m = 34; m <= 47; m++) {
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(m)), ==, 0);
    }
    g_assert_cmpuint(get_device(qts, &linux_host, UART8).cur, ==, 0);
    /* a domain that can be disabled is off */
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(28)), ==, 0);
    /* and after a system reset */
    qtest_writel(qts, PSC0 + PDCTL(1), 0);
    qtest_writel(qts, PSC0 + PTCMD, 1U << 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(1)) & 1, ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(1)), ==, 0x301);
    qtest_quit(qts);
}

/*
 * A direct boot (spl-standin=on, as -kernel and tispl= have it): the
 * PSCs start as TI's R5 SPL leaves them when it starts A72 core 0
 * (ti-j784s4.c j784s4_psc_direct_boot()): UART8's LPSC 45 among them.
 */
#define BOLTON          0x00420000ULL      /* BOLTON_PSC0 */
#define WKUP_PSC0       0x42000000ULL
#define UART8_MVR       (0x02880000ULL + 0x50)

static void test_direct_boot_start(void)
{
    static const struct { uint64_t base; unsigned lpsc, pd; } on[] = {
        { PSC0, 9, 0 }, { PSC0, 14, 0 }, { PSC0, 15, 0 }, { PSC0, 16, 0 },
        { PSC0, 17, 0 }, { PSC0, 45, 1 }, { PSC0, 78, 14 }, { PSC0, 80, 15 },
        { PSC0, 120, 38 }, { PSC0, 121, 38 },
        { BOLTON, 12, 3 }, { BOLTON, 13, 3 },
        { WKUP_PSC0, 3, 0 }, { WKUP_PSC0, 4, 0 }, { WKUP_PSC0, 5, 0 },
        { WKUP_PSC0, 10, 0 },
    };
    QTestState *qts = qtest_init("-machine j784s4-evm,spl-standin=on,"
                                 "psc-gate=on");
    DevState d;

    for (int pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; i < ARRAY_SIZE(on); i++) {
            g_assert_cmphex(qtest_readl(qts, on[i].base + MDSTAT(on[i].lpsc)),
                            ==, 0x1e03);
            g_assert_cmphex(qtest_readl(qts, on[i].base + MDCTL(on[i].lpsc)),
                            ==, 3);
            g_assert_cmphex(qtest_readl(qts, on[i].base + PDSTAT(on[i].pd)),
                            ==, 0x301);
        }
        /* the boot medium's MMCSD (25, 23), the A72 cores 1-7: off */
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(25)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(23)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(44)), ==, 0);
        /* UART8 answers with psc-gate=on (MVR non-zero) */
        g_assert_cmphex(qtest_readl(qts, UART8_MVR), !=, 0);
        /* TISCI reads it back: on, not programmed by any host */
        d = get_device(qts, &linux_host, UART8);
        g_assert_cmpuint(d.cur, ==, 1);
        g_assert_cmpuint(d.prog, ==, 0);
        /* again after a system reset */
        qtest_system_reset(qts);
    }
    qtest_quit(qts);

    /*
     * no direct boot: LPSC 45 off, UART8 gated; A72 core 0 runs from reset
     * on this machine (no MCU R5F), so its LPSC 80 follows it: Enable,
     * LRSTZ 0 as on a direct boot
     */
    qts = qtest_init("-machine j784s4-evm,psc-gate=on");
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)), ==, 0x1e03);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(80)), ==, 3);
    g_assert_cmphex(qtest_readl(qts, UART8_MVR), ==, 0);
    qtest_quit(qts);
}

/*
 * RTIn sits in A72 core n's LPSC (TRM SPRUJ52E Table 5-11); the LPSC
 * follows the core: Enable while it runs (A72 core 0 runs from reset in
 * this machine, cores 1-7 start powered off), whatever the RTI asks;
 * the RTI's request counts only while its core runs.
 */
#define RTI0            348     /* LPSC 80, PD 15, with A72SS0_CORE0 */
#define RTI1            349     /* LPSC 81, PD 16, with A72SS0_CORE1 */
#define A72SS0          198     /* LPSC 78, PD 14 */
#define A72SS0_CORE0    202     /* LPSC 80, PD 15 */
#define A72SS0_CORE1    203     /* LPSC 81, PD 16 */
#define UART4           391     /* LPSC 45 with UART8 */
#define GPIO2           164     /* LPSC 9 with GTC0 */
#define GTC0            61
#define RTI1_DWDCTRL    (0x02210000ULL + 0x90)  /* 5312ACEDh from reset */
#define GTC_CNTFID0     (0x00A90000ULL + 0x20)

static void test_rti_core_lpsc(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)) & 0x3f, ==, 3);
    g_assert_true(set_device(qts, &linux_host, RTI0, 2, F_EXCLUSIVE));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(15)) & 1, ==, 1);
    g_assert_cmpuint(get_device(qts, &linux_host, RTI0).cur, ==, 1);
    /* the RTI's request releases LRSTZ, as for any device set ON */
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(80)), ==, 0x103);
    /* AUTO_OFF leaves the core's LPSC on: the core runs */
    g_assert_true(set_device(qts, &linux_host, RTI0, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)) & 0x3f, ==, 3);
    /* core 1 is off: its LPSC stays off (SwRstDisable) for the RTI */
    g_assert_true(set_device(qts, &linux_host, RTI1, 2, F_EXCLUSIVE));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 0);
    g_assert_cmpuint(get_device(qts, &linux_host, RTI1).prog, ==, 2);
    g_assert_cmpuint(get_device(qts, &linux_host, RTI1).cur, ==, 0);
    qtest_quit(qts);
}

/*
 * The core's processor (TISCI security/PROC_BOOT) from Linux's host: a
 * free core may be taken by any host of the SoC (ti-dmsc-proc.c).
 */
#define PROC_REQUEST    0xc000
#define SET_CONFIG      0xc100
#define GET_STATUS      0xc400
#define PROC_A72_1      33      /* A72SS0_CORE1 */
#define ST_WFI          0x02    /* status_flags_1: WFI, or off */

static bool proc_send(QTestState *qts, uint16_t type, uint64_t bv)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    req[8] = PROC_A72_1;
    if (type == SET_CONFIG) {
        stl_le_p(&req[9], (uint32_t)bv);
        stl_le_p(&req[13], bv >> 32);
    }
    return xfer(qts, &linux_host, type, 0, req, resp) & F_ACK;
}

static uint32_t proc_status(QTestState *qts)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    req[8] = PROC_A72_1;
    g_assert_true(xfer(qts, &linux_host, GET_STATUS, 0, req, resp) & F_ACK);
    g_assert_cmpuint(resp[8], ==, PROC_A72_1);
    return ldl_le_p(&resp[25]);
}

/*
 * Let every vCPU thread run the work queued on it (a core's start from
 * arm_set_cpu_on(), its stop from arm_set_cpu_off()): those run on the
 * core's own thread in wall time, however far virtual time is stepped,
 * and on a loaded host that thread may not get to run for a while. A VM
 * stop returns once every vCPU thread has stopped, and a vCPU thread runs
 * its queued work under the BQL as it stops (system/cpus.c
 * pause_all_vcpus(), qemu_process_cpu_events_common()), so after "stop"
 * the queued work has run; "cont" lets the VM go on, no virtual time
 * passed.
 */
static void flush_vcpus(QTestState *qts)
{
    qtest_qmp_assert_success(qts, "{ 'execute': 'stop' }");
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
}

/*
 * Core 1's vCPU thread has run the start SET_DEVICE ON queued: GET_STATUS
 * no longer reads WFI (off; under qtest a started core never halts). A
 * put that comes before it stops the core at once (/on-put-before-start);
 * the tests of the put's WFI wait wait for this first.
 */
static void wait_core1_runs(QTestState *qts)
{
    flush_vcpus(qts);
    for (int i = 0; i < 500 && (proc_status(qts) & ST_WFI); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(proc_status(qts) & ST_WFI, ==, 0);
}

/*
 * The core's own device (PSCI CPU_ON / CPU_OFF through TF-A: SET_DEVICE
 * ON / a put of A72SS0_CORE1): its LPSC on with the start, off once the
 * core has stopped, with RTI1 set ON or not; GET_DEVICE reads the core
 * as the PSC has it. An RTI set ON before its core starts reads once the
 * core runs (psc-gate=on), and a system reset leaves nothing raised.
 */
static void test_core_follow(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,psc-gate=on");
    DevState d;

    /* RTI1 ON before its core starts: gated, LPSC 81 off */
    g_assert_true(set_device(qts, &linux_host, RTI1, 2, F_EXCLUSIVE));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, RTI1_DWDCTRL), ==, 0);
    g_assert_cmpuint(get_device(qts, &linux_host, A72SS0_CORE1).cur, ==, 0);
    /* CPU_ON: the core starts, its LPSC with it; the RTI reads */
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, RTI1_DWDCTRL), ==, 0x5312aced);
    g_assert_cmpuint(get_device(qts, &linux_host, A72SS0_CORE1).cur, ==, 1);
    g_assert_cmpuint(get_device(qts, &linux_host, RTI1).cur, ==, 1);
    wait_core1_runs(qts);
    /*
     * CPU_OFF: the put waits for the core's WFI (at most 100 ms: this
     * core runs no code), the LPSC stays on meanwhile; then the core is
     * stopped (its vCPU thread powers it off, in wall time: flushed)
     * and the LPSC follows at the next poll of the put's timer
     */
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 0, 0));
    qtest_clock_step(qts, 50 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    qtest_clock_step(qts, 60 * 1000 * 1000);
    flush_vcpus(qts);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(qts, RTI1_DWDCTRL), ==, 0);
    d = get_device(qts, &linux_host, A72SS0_CORE1);
    g_assert_cmpuint(d.cur, ==, 0);
    g_assert_cmpuint(d.ctx_loss, ==, 1);
    d = get_device(qts, &linux_host, RTI1);
    g_assert_cmpuint(d.cur, ==, 0);
    g_assert_cmpuint(d.prog, ==, 2);
    g_assert_cmpuint(d.ctx_loss, ==, 1);
    /* started again: on again, the RTI's ON still counted */
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, RTI1_DWDCTRL), ==, 0x5312aced);
    /* a system reset: core 1 off again, nothing left raised */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(qts, RTI1_DWDCTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)), ==, 0x1e03);
    d = get_device(qts, &linux_host, RTI1);
    g_assert_cmpuint(d.prog, ==, 0);
    g_assert_cmpuint(d.cur, ==, 0);
    qtest_quit(qts);
}

/*
 * The boot hold: on a direct boot the start state's LPSCs stay on through
 * a sibling's ON -> AUTO_OFF (UART4 on UART8's LPSC 45, GPIO2 on GTC0's
 * LPSC 9, A72SS0 on 78), with psc-gate=on; UART8 and GTC0 keep programmed
 * state AUTO_OFF. A register write that turns LPSC 45 off ends the hold
 * and costs UART8 its context; the next sibling put then powers it off.
 */
static void test_boot_hold(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,spl-standin=on,"
                                 "psc-gate=on");
    static const struct { uint32_t dev; unsigned lpsc; } sib[] = {
        { UART4, 45 }, { GPIO2, 9 }, { A72SS0, 78 },
    };
    DevState d;

    for (unsigned i = 0; i < ARRAY_SIZE(sib); i++) {
        g_assert_true(set_device(qts, &linux_host, sib[i].dev, 2, 0));
        g_assert_true(set_device(qts, &linux_host, sib[i].dev, 0, 0));
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(sib[i].lpsc)) & 0x3f,
                        ==, 3);
        d = get_device(qts, &linux_host, sib[i].dev);
        g_assert_cmpuint(d.prog, ==, 0);
        g_assert_cmpuint(d.cur, ==, 1);
        g_assert_cmpuint(d.ctx_loss, ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(1)), ==, 0x301);
    g_assert_cmphex(qtest_readl(qts, UART8_MVR), !=, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID0), !=, 0);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.prog, ==, 0);
    g_assert_cmpuint(d.cur, ==, 1);
    g_assert_cmpuint(d.ctx_loss, ==, 0);
    g_assert_cmpuint(get_device(qts, &linux_host, GTC0).prog, ==, 0);
    /* the held devices themselves ON then AUTO_OFF: still held */
    g_assert_true(set_device(qts, &linux_host, UART8, 2, 0));
    g_assert_true(set_device(qts, &linux_host, UART8, 0, 0));
    g_assert_true(set_device(qts, &linux_host, GTC0, 2, 0));
    g_assert_true(set_device(qts, &linux_host, GTC0, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(9)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, UART8_MVR), !=, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID0), !=, 0);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.prog, ==, 0);
    g_assert_cmpuint(d.cur, ==, 1);
    g_assert_cmpuint(d.ctx_loss, ==, 0);
    g_assert_cmpuint(get_device(qts, &linux_host, GTC0).ctx_loss, ==, 0);

    /* a register write (as TI's R5 SPL or SBL makes) lowers LPSC 45 */
    qtest_writel(qts, PSC0 + MDCTL(45), 0);
    qtest_writel(qts, PSC0 + PTCMD, 1U << 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 0);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.cur, ==, 0);
    g_assert_cmpuint(d.ctx_loss, ==, 1);
    /* no hold left: ON then AUTO_OFF of UART4 ends with LPSC 45 off */
    g_assert_true(set_device(qts, &linux_host, UART4, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 3);
    g_assert_true(set_device(qts, &linux_host, UART4, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, UART8_MVR), ==, 0);
    /* a register write that turns it on holds it again */
    qtest_writel(qts, PSC0 + MDCTL(45), 3);
    qtest_writel(qts, PSC0 + PTCMD, 1U << 1);
    g_assert_true(set_device(qts, &linux_host, UART4, 2, 0));
    g_assert_true(set_device(qts, &linux_host, UART4, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)) & 0x3f, ==, 3);

    /* a system reset: the start state and its hold again, no loss yet */
    qtest_system_reset(qts);
    g_assert_true(set_device(qts, &linux_host, UART4, 2, 0));
    g_assert_true(set_device(qts, &linux_host, UART4, 0, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(45)), ==, 0x1f03);
    d = get_device(qts, &linux_host, UART8);
    g_assert_cmpuint(d.cur, ==, 1);
    g_assert_cmpuint(d.ctx_loss, ==, 0);
    qtest_quit(qts);
}

/*
 * A SET_DEVICE ON while a put waits for the core's WFI: the core stops
 * and starts again, and its LPSC stays in Enable all through (no context
 * loss for the core or RTI1); after it LRSTZ is 0 again once RTI1 is off
 * and the core went through a stop. That last check is a reading, not
 * TI: the HW-VERIFY(psc) line above ti_dmsc_psc_update_lpsc() ("MDCTL.
 * LRSTZ stays 0 for a core's own start"; 221_PSC0 MDCTL.LRSTZ is R/W,
 * reset 0, "0 assert local reset", and TRM 5.3.2 ties PSC0's A72 local
 * reset to the CPU's), checked on the EVM as that line says.
 */
static void test_core_on_during_put(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,psc-gate=on");

    g_assert_true(set_device(qts, &linux_host, RTI1, 2, F_EXCLUSIVE));
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(81)) & 0x100, ==, 0x100);
    wait_core1_runs(qts);
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 0, 0));
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 2, 0));
    /*
     * the 100 ms WFI wait ends, the core is stopped and started again:
     * the stop and the start each run on core 1's vCPU thread in wall
     * time (flushed), the restart at the timer's poll after the stop
     */
    for (int i = 0; i < 150; i++) {
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
        g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 1);
    }
    flush_vcpus(qts);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 1);
    flush_vcpus(qts);
    g_assert_cmphex(proc_status(qts) & ST_WFI, ==, 0);
    g_assert_cmphex(qtest_readl(qts, RTI1_DWDCTRL), ==, 0x5312aced);
    g_assert_cmpuint(get_device(qts, &linux_host, A72SS0_CORE1).cur, ==, 1);
    g_assert_cmpuint(get_device(qts, &linux_host, A72SS0_CORE1).ctx_loss,
                     ==, 0);
    g_assert_cmpuint(get_device(qts, &linux_host, RTI1).ctx_loss, ==, 0);
    /* RTI1 off, CPU_OFF, CPU_ON: the core's own start reads LRSTZ 0 */
    g_assert_true(set_device(qts, &linux_host, RTI1, 0, 0));
    wait_core1_runs(qts);
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 0, 0));
    qtest_clock_step(qts, 110 * 1000 * 1000);
    flush_vcpus(qts);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 0);
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    /* the reading (HW-VERIFY(psc), see above): LRSTZ 0 */
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(81)), ==, 3);
    qtest_quit(qts);
}

/*
 * The tiboot3= path (MCU R5F as a CPU, A72 core 0 powered off): TI's R5
 * SPL's own GO of PSC0 LPSC 80 starts A72 core 0 (the "lpsc-on" edge),
 * and the LPSC stays where the SPL put it: Enable, PD 15 on, MDCTL NEXT
 * 3, with no context loss for the core or RTI0. LRSTZ (MDCTL and MDSTAT
 * bit 8) is left out: what it reads for a running A72 is a reading
 * (HW-VERIFY(psc) above ti_dmsc_psc_update_lpsc()), not TI.
 */
static void test_a72_register_edge(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,mcu-r5f=on");
    DevState d;

    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)), ==, 0);
    qtest_writel(qts, PSC0 + PDCTL(15), 1);
    qtest_writel(qts, PSC0 + MDCTL(80), 3);
    qtest_writel(qts, PSC0 + PTCMD, 1U << 15);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)) & ~0x100u, ==,
                    0x1e03);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(15)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDCTL(15)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDCTL(80)) & ~0x100u, ==, 3);
    for (int i = 0; i < 10; i++) {
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(80)) & 0x3f, ==, 3);
    }
    d = get_device(qts, &linux_host, A72SS0_CORE0);
    g_assert_cmpuint(d.cur, ==, 1);
    g_assert_cmpuint(d.ctx_loss, ==, 0);
    g_assert_cmpuint(get_device(qts, &linux_host, RTI0).ctx_loss, ==, 0);
    qtest_quit(qts);
}


/*
 * SET_DEVICE ON of A72 core 1 and then its put, both handled before the
 * core's vCPU thread has run the queued start: the two requests are
 * queued while the VM is stopped (-S) and handled in one pass on "cont".
 * The core ends off and stays off: GET_STATUS reads it off (WFI; under
 * qtest a running core never halts), and its LPSC goes off well before
 * the put's 100 ms WFI wait would end (the core ran no code), with one
 * context loss, then stays off.
 * Two of these are readings, not TI: the WFI wait and its 100 ms are the
 * HW-VERIFY(tisci) line above CORE_MAX_POLLS in ti-dmsc-proc.c ("a put
 * ... takes effect only once the core sits in WFI"), and that a put
 * finding the start not yet run skips the wait is QEMU's window (on
 * silicon the core runs once released: the HW-VERIFY(tisci) line above
 * core_start() in ti-dmsc-proc.c); the off core reading WFI is the
 * HW-VERIFY(tisci) line above cpu_wait_flags() there; the
 * context loss is the HW-VERIFY(tisci) line on context_loss_count in
 * ti-dmsc.c ("goes up by one each time a device's LPSCs leave the on
 * states"), the LPSC off the HW-VERIFY(psc) line above
 * ti_dmsc_psc_update_lpsc() ("goes to SwRstDisable ... once a put of the
 * core's device ... has stopped it").
 */
static void test_on_put_before_start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -S");
    uint8_t on[TISCI_MSG_BYTES] = { 0 }, off[TISCI_MSG_BYTES] = { 0 };
    uint8_t resp[TISCI_MSG_BYTES];
    DevState d;
    int i;

    stl_le_p(&on[8], A72SS0_CORE1);
    on[16] = 2;
    stl_le_p(&off[8], A72SS0_CORE1);
    off[16] = 0;
    sp_send(qts, &linux_host, SET_DEVICE, 0, on);
    sp_send(qts, &linux_host, SET_DEVICE, 0, off);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    g_assert_true(sp_recv(qts, &linux_host, on, resp) & F_ACK);
    g_assert_true(sp_recv(qts, &linux_host, off, resp) & F_ACK);
    /*
     * Core 1's vCPU thread runs the start and the stop behind it, in wall
     * time: a VM stop returns once every vCPU thread has stopped, and a
     * vCPU thread runs its queued work as it stops (system/cpus.c
     * pause_all_vcpus(), qemu_process_cpu_events_common()), so after
     * "stop" both have run, with no virtual time passed. GET_STATUS can
     * not tell (an off core reads WFI before its start too). Then 1 ms of
     * virtual time: the put's timer sees the core off, the LPSC goes off,
     * 99 ms before the WFI wait would end (the readings above).
     */
    qtest_qmp_assert_success(qts, "{ 'execute': 'stop' }");
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    qtest_clock_step(qts, 1000 * 1000);
    /* the readings (WFI wait skipped, LPSC off; see above) */
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 0);
    for (i = 0; i < 150; i++) {
        g_usleep(1000);
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 0);
    /* the reading (an off core reads WFI, see above) */
    g_assert_cmphex(proc_status(qts) & ST_WFI, ==, ST_WFI);
    d = get_device(qts, &linux_host, A72SS0_CORE1);
    g_assert_cmpuint(d.prog, ==, 0);
    g_assert_cmpuint(d.cur, ==, 0);
    /* the reading (context_loss_count, HW-VERIFY(tisci), see above) */
    g_assert_cmpuint(d.ctx_loss, ==, 1);
    /* the next ON starts it as usual */
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 2, 0));
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    qtest_quit(qts);
}

/*
 * A core the DMSC started that then stops without a put, as QEMU's own
 * PSCI CPU_OFF does on the -kernel path (QEMU plays TI's BL31 there: no
 * TISCI put follows): its LPSC goes off with it, GET_DEVICE reads it off
 * (programmed state still ON), one context loss. The core's code at its
 * boot vector calls CPU_OFF over SMC; QEMU's PSCI is turned on for the
 * A72s with -global, since the tispl= path (CPU 0 parked at TF-A's
 * entry) leaves it to TF-A. The vCPUs must run: TCG, 5 s waits.
 */
#define FIT             "tests/qtest/tispl-mini.itb"
#define A72_ENTRY       0x70000000ULL   /* TF-A's entry: CPU 0 */
#define VEC1            0x70010000ULL
#define VEC1_MARKER     (VEC1 + 28)

static void test_cpu_off_no_put(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S -global "
                                 "cortex-a72-arm-cpu.psci-conduit=1");
    static const uint32_t code[] = {
        0x100000e1,     /* adr x1, marker */
        0x52824682,     /* movz w2, #0x1234 */
        0xb9000022,     /* str w2, [x1] */
        0x52800040,     /* movz w0, #2 */
        0x72b08000,     /* movk w0, #0x8400, lsl #16: CPU_OFF */
        0xd4000003,     /* smc #0 */
        0x14000000,     /* b . */
        0,              /* marker */
    };
    DevState d;
    int i;

    qtest_writel(qts, A72_ENTRY, 0xd503207f);           /* wfi */
    qtest_writel(qts, A72_ENTRY + 4, 0x17ffffff);       /* b .-4 */
    for (size_t k = 0; k < ARRAY_SIZE(code); k++) {
        qtest_writel(qts, VEC1 + 4 * k, code[k]);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    /* anything queued at reset on Linux's answer thread */
    while (qtest_readl(qts, TISCI_SP_RT(linux_host.rx)) & 0xff) {
        qtest_readl(qts, TISCI_SP_TARGET(linux_host.rx) + 0x3c);
    }
    g_assert_true(proc_send(qts, PROC_REQUEST, 0));
    g_assert_true(proc_send(qts, SET_CONFIG, VEC1));
    g_assert_true(set_device(qts, &linux_host, A72SS0_CORE1, 2, 0));
    for (i = 0; i < 500 && qtest_readl(qts, VEC1_MARKER) != 0x1234; i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(qtest_readl(qts, VEC1_MARKER), ==, 0x1234);
    for (i = 0; i < 500 && !(proc_status(qts) & ST_WFI); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(proc_status(qts) & ST_WFI, ==, ST_WFI);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PDSTAT(16)) & 1, ==, 0);
    d = get_device(qts, &linux_host, A72SS0_CORE1);
    g_assert_cmpuint(d.prog, ==, 2);
    g_assert_cmpuint(d.cur, ==, 0);
    g_assert_cmpuint(d.ctx_loss, ==, 1);
    qtest_quit(qts);
}

/*
 * SET_CONFIG boot vector A, ON of A72 core 1, SET_CONFIG B and ON again,
 * all handled before the core's vCPU thread has run the first start
 * (queued under -S, handled in one pass on "cont"): the core starts at
 * B, the vector GET_STATUS reports, and A's code never runs. That the
 * second ON starts again a core which has run no code is a reading: the
 * HW-VERIFY(tisci) line above core_start() in ti-dmsc-proc.c. TCG and
 * CPU 0 parked as in /cpu-off-no-put; the code at each vector writes its
 * own marker word; 5 s wait.
 */
#define VEC_A           0x70020000ULL
#define VEC_B           0x70030000ULL
#define MARKER(v)       ((v) + 16)

static void put_marker_code(QTestState *qts, uint64_t vec, uint16_t mark)
{
    const uint32_t code[] = {
        0x10000081,                     /* adr x1, marker */
        0x52800002 | (mark << 5),       /* movz w2, #mark */
        0xb9000022,                     /* str w2, [x1] */
        0x14000000,                     /* b . */
        0,                              /* marker */
    };

    for (size_t k = 0; k < ARRAY_SIZE(code); k++) {
        qtest_writel(qts, vec + 4 * k, code[k]);
    }
}

static void test_config_on_before_start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    static const uint16_t type[] = {
        PROC_REQUEST, SET_CONFIG, SET_DEVICE, SET_CONFIG, SET_DEVICE,
    };
    static const uint64_t bv[] = { 0, VEC_A, 0, VEC_B, 0 };
    uint8_t req[ARRAY_SIZE(type)][TISCI_MSG_BYTES] = { 0 };
    uint8_t resp[TISCI_MSG_BYTES];
    int i;

    qtest_writel(qts, A72_ENTRY, 0xd503207f);           /* wfi */
    qtest_writel(qts, A72_ENTRY + 4, 0x17ffffff);       /* b .-4 */
    put_marker_code(qts, VEC_A, 0xa);
    put_marker_code(qts, VEC_B, 0xb);
    /* anything queued at reset on Linux's answer thread */
    while (qtest_readl(qts, TISCI_SP_RT(linux_host.rx)) & 0xff) {
        qtest_readl(qts, TISCI_SP_TARGET(linux_host.rx) + 0x3c);
    }
    for (size_t k = 0; k < ARRAY_SIZE(type); k++) {
        if (type[k] == SET_DEVICE) {
            stl_le_p(&req[k][8], A72SS0_CORE1);
            req[k][16] = 2;                             /* ON */
        } else {
            req[k][8] = PROC_A72_1;
            stl_le_p(&req[k][9], (uint32_t)bv[k]);
            stl_le_p(&req[k][13], bv[k] >> 32);
        }
        sp_send(qts, &linux_host, type[k], 0, req[k]);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    for (size_t k = 0; k < ARRAY_SIZE(type); k++) {
        g_assert_true(sp_recv(qts, &linux_host, req[k], resp) & F_ACK);
    }
    for (i = 0; i < 500 && qtest_readl(qts, MARKER(VEC_B)) != 0xb; i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(qtest_readl(qts, MARKER(VEC_B)), ==, 0xb);
    g_assert_cmphex(qtest_readl(qts, MARKER(VEC_A)), ==, 0);
    /*
     * GET_STATUS: boot vector B, the core running (no WFI: the
     * HW-VERIFY(tisci) line above cpu_wait_flags() in ti-dmsc-proc.c);
     * its LPSC in Enable (the HW-VERIFY(psc) line above
     * ti_dmsc_psc_update_lpsc())
     */
    memset(req[0], 0, TISCI_MSG_BYTES);
    req[0][8] = PROC_A72_1;
    g_assert_true(xfer(qts, &linux_host, GET_STATUS, 0, req[0], resp) &
                  F_ACK);
    g_assert_cmphex(ldl_le_p(&resp[9]) | (uint64_t)ldl_le_p(&resp[13]) << 32,
                    ==, VEC_B);
    g_assert_cmphex(ldl_le_p(&resp[25]) & ST_WFI, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(81)) & 0x3f, ==, 3);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dmsc-psc/set-device-lpsc", test_set_device_lpsc);
    qtest_add_func("/j784s4-dmsc-psc/register-path", test_psc_register_path);
    qtest_add_func("/j784s4-dmsc-psc/hosts-exclusive", test_hosts_exclusive);
    qtest_add_func("/j784s4-dmsc-psc/resets", test_resets);
    qtest_add_func("/j784s4-dmsc-psc/clock-state", test_clock_state);
    qtest_add_func("/j784s4-dmsc-psc/pd1-reset", test_pd1_reset);
    qtest_add_func("/j784s4-dmsc-psc/direct-boot-start",
                   test_direct_boot_start);
    qtest_add_func("/j784s4-dmsc-psc/rti-core-lpsc", test_rti_core_lpsc);
    qtest_add_func("/j784s4-dmsc-psc/core-follow", test_core_follow);
    qtest_add_func("/j784s4-dmsc-psc/boot-hold", test_boot_hold);
    qtest_add_func("/j784s4-dmsc-psc/core-on-during-put",
                   test_core_on_during_put);
    qtest_add_func("/j784s4-dmsc-psc/a72-register-edge",
                   test_a72_register_edge);
    qtest_add_func("/j784s4-dmsc-psc/on-put-before-start",
                   test_on_put_before_start);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-dmsc-psc/cpu-off-no-put",
                       test_cpu_off_no_put);
        qtest_add_func("/j784s4-dmsc-psc/config-on-before-start",
                       test_config_on_before_start);
    }
    return g_test_run();
}
