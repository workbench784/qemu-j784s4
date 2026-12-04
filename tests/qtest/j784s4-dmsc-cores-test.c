/*
 * QTest: the j784s4-evm DMSC starts and stops an A72 for TF-A
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * On the firmware path (tispl=) TF-A's PSCI CPU_ON is PROC_REQUEST,
 * SET_CONFIG (boot vector), SET_CTRL and SET_DEVICE ON of the core's
 * device; CPU_OFF is WAIT_PROC_BOOT_STATUS (WFI) and a SET_DEVICE put
 * (TF-A e0c4d3903b plat/ti/k3/common/k3_psci.c l.42-82, 116-130). This
 * test sends that sequence for processor 33 (device 203, the second A72)
 * over TF-A's secure proxy threads (host 10, request thread 2, answer
 * thread 1, secure header word first) and checks that the vCPU really
 * runs code at the boot vector, sits in WFI, is stopped by the put and is
 * started again at a second vector. It also checks the owner: host 12
 * (Linux's threads 13 and 11) gets a NAK while host 10 owns the core; a
 * free core any host of the SoC may take (TI's empty processor access
 * list: "no policing", TISCI security/PROC_BOOT). A second
 * test checks PROC_HANDOVER (only by the owner, only to a host of TI's
 * host table) and host 255, which once wrapped to "free". A third
 * checks an R5F processor, which has no CPU: Linux's k3_r5_remoteproc
 * sequence (PROC_REQUEST, GET_STATUS, SET_CTRL CORE_HALT, SET_CONFIG) is
 * stored and read back, a second host is refused until the owner's
 * PROC_RELEASE.
 *
 * The vCPUs must run, so the machine uses TCG (an "-accel tcg" before
 * libqtest's own "-accel qtest" wins). Waits are bounded, 5 s each.
 * A fourth test parks the core in WFE: it reads WFE, not WFI, and is
 * stopped only by the 100 ms limit. Not covered: TF-A itself (see the
 * boot test), the second cluster.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define FIT                 "tests/qtest/tispl-mini.itb"
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define MSG_BYTES           60

#define AOP                 (1u << 1)
#define ACK                 (1u << 1)

#define SET_DEVICE          0x0200
#define PROC_REQUEST        0xc000
#define PROC_HANDOVER       0xc005
#define PROC_RELEASE        0xc001
#define SET_CONFIG          0xc100
#define SET_CTRL            0xc101
#define GET_STATUS          0xc400
#define WAIT_PROC_BOOT      0xc401

#define DEV_ON              2
#define DEV_AUTO_OFF        0
#define CTRL_ACINACTM       0x001
#define CTRL_AINACTS        0x002
#define CTRL_L2FLUSHREQ     0x100
#define ST_WFI              0x02

#define PROC_A72_1          33
#define DEV_A72_1           203

#define CPU0_ENTRY          0x70000000ULL
#define VEC1                0x70010000ULL
#define VEC2                0x70020000ULL
#define MARKER_OFF          20

typedef struct Client {
    int req_thread, ans_thread;
    uint8_t host;
    int skip;                   /* bytes before the TISCI header */
} Client;

static const Client tfa = { 2, 1, 10, 4 };
static const Client linux_a72 = { 13, 11, 12, 0 };
static const Client optee = { 7, 6, 11, 4 };
/* Linux's threads; the DMSC checks the TISCI header's host. */
static const Client host255 = { 13, 11, 255, 0 };

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

/* A request: TISCI header at c->skip, payload from byte 8 of it. */
static Msg msg(const Client *c, uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };
    uint8_t *h = &m.b[c->skip];

    stw_le_p(&h[0], type);
    h[2] = c->host;
    h[3] = ++seq;
    stl_le_p(&h[4], AOP);
    return m;
}

static uint8_t *pl(const Client *c, Msg *m)
{
    return &m->b[c->skip + 8];
}

static Msg xfer(QTestState *qts, const Client *c, const Msg *req)
{
    Msg r;
    int i;

    for (i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(c->req_thread) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(c->ans_thread)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(c->ans_thread)) & 0xff, >, 0);
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i],
                 qtest_readl(qts, SP_TARGET(c->ans_thread) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[c->skip]), ==,
                    lduw_le_p(&req->b[c->skip]));
    g_assert_cmpuint(r.b[c->skip + 3], ==, req->b[c->skip + 3]);
    return r;
}

static bool sci_send(QTestState *qts, const Client *c, const Msg *req)
{
    Msg r = xfer(qts, c, req);

    return ldl_le_p(&r.b[c->skip + 4]) & ACK;
}

static bool proc_msg(QTestState *qts, const Client *c, uint16_t type)
{
    Msg m = msg(c, type);

    pl(c, &m)[0] = PROC_A72_1;
    return sci_send(qts, c, &m);
}

static bool handover(QTestState *qts, const Client *c, uint8_t to)
{
    Msg m = msg(c, PROC_HANDOVER);

    pl(c, &m)[0] = PROC_A72_1;
    pl(c, &m)[1] = to;
    return sci_send(qts, c, &m);
}

static bool set_config(QTestState *qts, const Client *c, uint64_t bv)
{
    Msg m = msg(c, SET_CONFIG);
    uint8_t *p = pl(c, &m);

    p[0] = PROC_A72_1;
    stl_le_p(p + 1, (uint32_t)bv);
    stl_le_p(p + 5, bv >> 32);
    return sci_send(qts, c, &m);
}

static bool set_ctrl(QTestState *qts, const Client *c, uint32_t set,
                     uint32_t clr)
{
    Msg m = msg(c, SET_CTRL);
    uint8_t *p = pl(c, &m);

    p[0] = PROC_A72_1;
    stl_le_p(p + 1, set);
    stl_le_p(p + 5, clr);
    return sci_send(qts, c, &m);
}

static bool set_device(QTestState *qts, const Client *c, uint8_t state)
{
    Msg m = msg(c, SET_DEVICE);
    uint8_t *p = pl(c, &m);

    stl_le_p(p, DEV_A72_1);
    p[8] = state;
    return sci_send(qts, c, &m);
}

static bool wait_boot(QTestState *qts, uint32_t set_all, uint32_t clr_all)
{
    Msg m = msg(&tfa, WAIT_PROC_BOOT);
    uint8_t *p = pl(&tfa, &m);

    p[0] = PROC_A72_1;
    p[1] = 1;                   /* num_wait_iterations, 1-255 */
    p[2] = 1;                   /* num_match_iterations, 1-255 */
    stl_le_p(p + 5, set_all);
    stl_le_p(p + 13, clr_all);
    return sci_send(qts, &tfa, &m);
}

static uint32_t get_status(QTestState *qts, uint64_t *bv)
{
    Msg m = msg(&tfa, GET_STATUS);
    Msg r;
    const uint8_t *p;

    pl(&tfa, &m)[0] = PROC_A72_1;
    r = xfer(qts, &tfa, &m);
    g_assert_true(ldl_le_p(&r.b[tfa.skip + 4]) & ACK);
    p = &r.b[tfa.skip + 8];
    g_assert_cmpuint(p[0], ==, PROC_A72_1);
    if (bv) {
        *bv = (uint32_t)ldl_le_p(p + 1) |
              (uint64_t)(uint32_t)ldl_le_p(p + 5) << 32;
    }
    return ldl_le_p(p + 17);
}

/* adr x0, marker; movz w1, #val; str w1, [x0]; wfi; b .-4; marker: 0 */
static void put_code(QTestState *qts, uint64_t at, uint16_t val)
{
    qtest_writel(qts, at + 0, 0x100000a0);
    qtest_writel(qts, at + 4, 0x52800001 | ((uint32_t)val << 5));
    qtest_writel(qts, at + 8, 0xb9000001);
    qtest_writel(qts, at + 12, 0xd503207f);
    qtest_writel(qts, at + 16, 0x17ffffff);
    qtest_writel(qts, at + MARKER_OFF, 0);
}

static bool poll_marker(QTestState *qts, uint64_t at, uint32_t val)
{
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, at + MARKER_OFF) == val) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static bool poll_wfi(QTestState *qts)
{
    for (int i = 0; i < 500; i++) {
        if (get_status(qts, NULL) & ST_WFI) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

/* Anything queued at reset on an answer thread. */
static void drain(QTestState *qts, const Client *c)
{
    while (qtest_readl(qts, SP_RT(c->ans_thread)) & 0xff) {
        qtest_readl(qts, SP_TARGET(c->ans_thread) + 0x3c);
    }
}

static void test_cpu_on_off(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    uint64_t bv;

    /* CPU 0 waits in WFI at TF-A's entry; core 33's code at two vectors. */
    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    put_code(qts, VEC1, 0x1234);
    put_code(qts, VEC2, 0x5678);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);
    drain(qts, &linux_a72);

    /* CPU_ON, TF-A's order. */
    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_true(set_config(qts, &tfa, VEC1));
    g_assert_true(set_ctrl(qts, &tfa, 0,
                           CTRL_L2FLUSHREQ | CTRL_AINACTS | CTRL_ACINACTM));
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_true(poll_marker(qts, VEC1, 0x1234));
    g_assert_true(poll_wfi(qts));
    get_status(qts, &bv);
    g_assert_cmphex(bv, ==, VEC1);

    /* Owned by host 10: host 12 is refused. */
    g_assert_false(proc_msg(qts, &linux_a72, PROC_REQUEST));
    g_assert_false(set_config(qts, &linux_a72, VEC2));

    /* A wait for "not WFI" is checked once and fails. */
    g_assert_false(wait_boot(qts, 0, ST_WFI));

    /* CPU_OFF, then CPU_ON at the second vector. */
    g_assert_true(wait_boot(qts, ST_WFI, 0));
    g_assert_true(set_device(qts, &tfa, DEV_AUTO_OFF));
    g_assert_true(set_config(qts, &tfa, VEC2));
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_true(poll_marker(qts, VEC2, 0x5678));
    g_assert_true(poll_wfi(qts));
    get_status(qts, &bv);
    g_assert_cmphex(bv, ==, VEC2);

    /*
     * Released, the core is free: with TI's empty access list host 12 may
     * take it ("no policing"), and TF-A is then refused.
     */
    g_assert_true(proc_msg(qts, &tfa, PROC_RELEASE));
    g_assert_true(proc_msg(qts, &linux_a72, PROC_REQUEST));
    g_assert_false(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_false(set_device(qts, &tfa, DEV_AUTO_OFF));
    g_assert_true(proc_msg(qts, &linux_a72, PROC_RELEASE));
    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));

    qtest_quit(qts);
}

/*
 * TISCI security/PROC_BOOT ARMV8 status_flags_1: WFE (bit 0) "Set if the
 * core is in WFE state", WFI (bit 1) "Set if the core is in WFI state",
 * STANDBYWFIL2 (bit 5) "Set if the cluster's L2 WFI is achieved". Core
 * 33 waits in WFE (no event comes: no SEV, event stream off): it reads
 * WFE, not WFI, and its cluster is not in L2 WFI; TF-A's CPU_OFF wait for
 * WFI is NAKed, a wait for WFI or WFE (set_any) ACKed. Before, a vCPU
 * halted in WFE read WFI. After the put the core is stopped (here by the
 * 100 ms limit, as it never reaches WFI) and reads WFI, as off cores do.
 */
#define ST_WFE              0x01
#define ST_STANDBYWFIL2     0x20

/* adr x0, marker; movz w1, #val; str w1, [x0]; wfe; b .-4; marker: 0 */
static void put_code_wfe(QTestState *qts, uint64_t at, uint16_t val)
{
    put_code(qts, at, val);
    qtest_writel(qts, at + 12, 0xd503205f);
}

static bool wait_boot_any(QTestState *qts, uint32_t set_any)
{
    Msg m = msg(&tfa, WAIT_PROC_BOOT);
    uint8_t *p = pl(&tfa, &m);

    p[0] = PROC_A72_1;
    p[1] = 1;                   /* num_wait_iterations, 1-255 */
    p[2] = 1;                   /* num_match_iterations, 1-255 */
    stl_le_p(p + 9, set_any);
    return sci_send(qts, &tfa, &m);
}

static void test_wfe_status(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    uint32_t st = 0;

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    put_code_wfe(qts, VEC1, 0x4321);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);

    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_true(set_config(qts, &tfa, VEC1));
    g_assert_true(set_ctrl(qts, &tfa, 0,
                           CTRL_L2FLUSHREQ | CTRL_AINACTS | CTRL_ACINACTM));
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_true(poll_marker(qts, VEC1, 0x4321));
    for (int i = 0; i < 500 && !(st & ST_WFE); i++) {
        st = get_status(qts, NULL);
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(st & (ST_WFE | ST_WFI | ST_STANDBYWFIL2), ==, ST_WFE);
    g_assert_false(wait_boot(qts, ST_WFI, 0));
    g_assert_true(wait_boot_any(qts, ST_WFI | ST_WFE));
    g_assert_true(wait_boot(qts, ST_WFE, ST_WFI));

    g_assert_true(set_device(qts, &tfa, DEV_AUTO_OFF));
    g_assert_true(poll_wfi(qts));
    g_assert_cmphex(get_status(qts, NULL) & ST_WFE, ==, 0);
    qtest_quit(qts);
}

/*
 * The compute cluster's DMSC_BOOT registers (workbook sheet 61; TRM
 * 6.2.2.10) for cluster 0: RST_VEC_LO/HI_CP01 are core 33's boot vector
 * (what SET_CONFIG gave; a write moves the next start), and PM_STATUS0's
 * CPUc_WFI / CPUc_WFE / STANDBY_WFI_L2 follow the vCPUs: core 0 in WFI,
 * core 1 parked in WFE, cores 2-3 off read 0x2d; with core 1 off again
 * all four read WFI and the cluster is in L2 WFI (0x200f, the reset).
 * Before, RST_VEC read 0 and PM_STATUS kept 0x200f whatever the cores did.
 */
#define CCB_BASE            0x45a00000ULL
#define CCB_PORT(n)         (CCB_BASE + 0x1000 * ((n) + 1))
#define CCB_RST_VEC_LO(n, c) (CCB_PORT(n) + 0x08 + 8 * (c))
#define CCB_RST_VEC_HI(n, c) (CCB_PORT(n) + 0x0c + 8 * (c))
#define CCB_PM_STATUS(n)    (CCB_PORT(n) + 0x2c)
#define PM_STATUS_SEEN      0x20ffu     /* L2 WFI, CPU0-3 WFE and WFI */

static bool poll_pm_status(QTestState *qts, uint32_t want)
{
    for (int i = 0; i < 500; i++) {
        if ((qtest_readl(qts, CCB_PM_STATUS(0)) & PM_STATUS_SEEN) == want) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static void test_cc_boot_follows_cores(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    uint64_t bv;

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    put_code(qts, VEC1, 0x1111);
    put_code_wfe(qts, VEC2, 0x2222);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);

    /* cluster 1: all four cores off, L2 in WFI (TI's reset 200Fh) */
    g_assert_cmphex(qtest_readl(qts, CCB_PM_STATUS(1)), ==, 0x200f);

    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_true(set_config(qts, &tfa, VEC1));
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_LO(0, 1)), ==,
                    (uint32_t)VEC1);
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_HI(0, 1)), ==, 0);

    /* the register moves the start: core 33 runs the WFE code at VEC2 */
    qtest_writel(qts, CCB_RST_VEC_LO(0, 1), (uint32_t)VEC2);
    get_status(qts, &bv);
    g_assert_cmphex(bv, ==, VEC2);
    g_assert_true(set_ctrl(qts, &tfa, 0,
                           CTRL_L2FLUSHREQ | CTRL_AINACTS | CTRL_ACINACTM));
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_true(poll_marker(qts, VEC2, 0x2222));
    g_assert_cmpuint(qtest_readl(qts, VEC1 + MARKER_OFF), ==, 0);
    g_assert_true(poll_pm_status(qts, 0x2d));

    /* put: stopped (by the 100 ms limit), off again */
    g_assert_true(set_device(qts, &tfa, DEV_AUTO_OFF));
    g_assert_true(poll_pm_status(qts, 0x200f));
    qtest_quit(qts);
}

/*
 * PM_STATUS of the A72 ports at reset, as TI's silicon leaves them: the A72
 * cores are held in reset at power-on until the boot chain on the MCU R5F
 * starts them (TRM SPRUJ52E 6.2.2.10: boot mode and vector are set while
 * the core is still in reset; 4.2: the MCU R5F boots first), so every
 * core reads WFI and
 * so does the L2 cache: TI's reset 200Fh (workbook sheet 61, PM_STATUSn) on both
 * clusters. The machine with the MCU R5F (mcu-r5f=on) keeps all eight
 * A72s off as the board does; the plain machine starts A72 core 0 at once
 * (the -kernel shortcut), so there PM_STATUS0 reads Eh, core 0 running
 * (test_cc_boot_follows_cores shows the bits follow the cores). Every
 * field is R: writes of all ones and of 0 change nothing.
 */
static void test_cc_boot_pm_status_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,mcu-r5f=on");

    for (unsigned n = 0; n < 2; n++) {
        g_assert_cmphex(qtest_readl(qts, CCB_PM_STATUS(n)), ==, 0x200f);
        qtest_writel(qts, CCB_PM_STATUS(n), 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, CCB_PM_STATUS(n)), ==, 0x200f);
        qtest_writel(qts, CCB_PM_STATUS(n), 0);
        g_assert_cmphex(qtest_readl(qts, CCB_PM_STATUS(n)), ==, 0x200f);
    }
    qtest_quit(qts);
}

/*
 * DMSC_BOOT beyond the A72 vectors: the A72 ports' CP_CONFIG AARCH is the
 * cores' TISCI AARCH32 flag; the C7x ports' RST_VEC_LO/HI_CPn0 and
 * CP_CONFIG L2 latencies are TISCI's C7x boot vector and config flags
 * (processor 0x30 + n - 4); CPn1-3 of a C7x port are storage (one core);
 * MISC_CORE_CONFIGn of a C7x port is reserved (reads 0, writes dropped);
 * PM_FFI_CONFIGn / PM_FFI_DRUk_CONFIG FORCE_TIMEOUT with
 * ENABLE_TIMEOUT_DETECT raise the gasket's ESM0 level event (TRM
 * 8.1.2.14.3.1, the appendix: port 0 253, port 4 257, DRU0 261, DRU7
 * 363), sticky until detection is disabled.
 */
#define CCB_CP_CONFIG(n)    (CCB_PORT(n) + 0x04)
#define CCB_MISC_CORE(n)    (CCB_PORT(n) + 0x30)
#define CCB_PM_FFI(n)       (CCB_PORT(n) + 0x34)
#define CCB_PM_FFI_DRU(k)   (CCB_BASE + 0x10 + 4 * (k))
#define PROC_C7X(c)         (0x30 + (c))
#define CFG_AARCH32         0x100
#define ESM0                0x00700000ULL
#define ESM_RAW(ev)         (0x400 + 0x20 * ((ev) / 32))

static bool esm0_raw(QTestState *qts, int ev)
{
    return (qtest_readl(qts, ESM0 + ESM_RAW(ev)) >> (ev % 32)) & 1;
}

static void esm0_clear(QTestState *qts, int ev)
{
    qtest_writel(qts, ESM0 + ESM_RAW(ev) + 4, 1u << (ev % 32));
}

static bool proc_cfg(QTestState *qts, uint8_t proc, uint64_t bv, uint32_t set,
                     uint32_t clr)
{
    Msg m = msg(&tfa, SET_CONFIG);
    uint8_t *p = pl(&tfa, &m);

    p[0] = proc;
    stl_le_p(p + 1, (uint32_t)bv);
    stl_le_p(p + 5, bv >> 32);
    stl_le_p(p + 9, set);
    stl_le_p(p + 13, clr);
    return sci_send(qts, &tfa, &m);
}

static void proc_status(QTestState *qts, uint8_t proc, uint64_t *bv,
                        uint32_t *cfg)
{
    Msg m = msg(&tfa, GET_STATUS);
    Msg r;
    const uint8_t *p;

    pl(&tfa, &m)[0] = proc;
    r = xfer(qts, &tfa, &m);
    g_assert_true(ldl_le_p(&r.b[tfa.skip + 4]) & ACK);
    p = &r.b[tfa.skip + 8];
    *bv = (uint32_t)ldl_le_p(p + 1) |
          (uint64_t)(uint32_t)ldl_le_p(p + 5) << 32;
    *cfg = ldl_le_p(p + 9);
}

static void test_cc_boot_tisci(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    Msg m;
    uint64_t bv;
    uint32_t cfg;

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);

    /* A72 port 0: AARCH Fh (all AArch64) is TISCI's AARCH32 flag clear */
    g_assert_cmphex(qtest_readl(qts, CCB_CP_CONFIG(0)), ==, 0x0420000f);
    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_true(proc_cfg(qts, PROC_A72_1, VEC1, CFG_AARCH32, 0));
    g_assert_cmphex(qtest_readl(qts, CCB_CP_CONFIG(0)), ==, 0x0420000d);
    qtest_writel(qts, CCB_CP_CONFIG(0), 0x0420000f);
    proc_status(qts, PROC_A72_1, &bv, &cfg);
    g_assert_cmphex(cfg & CFG_AARCH32, ==, 0);
    qtest_writel(qts, CCB_CP_CONFIG(0), 0x0420000d);
    proc_status(qts, PROC_A72_1, &bv, &cfg);
    g_assert_cmphex(cfg & CFG_AARCH32, ==, CFG_AARCH32);

    /* C71SS0 (port 4): the boot vector both ways */
    m = msg(&tfa, PROC_REQUEST);
    pl(&tfa, &m)[0] = PROC_C7X(0);
    g_assert_true(sci_send(qts, &tfa, &m));
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_LO(4, 0)), ==, 0);
    g_assert_true(proc_cfg(qts, PROC_C7X(0), 0x1a2b3c4d00ULL, 0, 0));
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_LO(4, 0)), ==, 0x2b3c4d00);
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_HI(4, 0)), ==, 0x1a);
    qtest_writel(qts, CCB_RST_VEC_LO(4, 0), 0xa0000000);
    qtest_writel(qts, CCB_RST_VEC_HI(4, 0), 0x0);
    proc_status(qts, PROC_C7X(0), &bv, &cfg);
    g_assert_cmphex(bv, ==, 0xa0000000);
    /* C71SS1's vector is its own; core 1 of a C7x port is storage only */
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_LO(5, 0)), ==, 0);
    qtest_writel(qts, CCB_RST_VEC_LO(4, 1), 0x12345678);
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_LO(4, 1)), ==, 0x12345678);
    proc_status(qts, PROC_C7X(0), &bv, &cfg);
    g_assert_cmphex(bv, ==, 0xa0000000);

    /* the L2 latencies: TI's resets 1 / 2 until TISCI sets them */
    g_assert_cmphex(qtest_readl(qts, CCB_CP_CONFIG(4)), ==, 0x0420000f);
    g_assert_true(proc_cfg(qts, PROC_C7X(0), 0xa0000000, 0x53, 0));
    g_assert_cmphex(qtest_readl(qts, CCB_CP_CONFIG(4)), ==, 0x0a60000f);
    qtest_writel(qts, CCB_CP_CONFIG(4), 0x0880000f);  /* access 4, pipe 4 */
    proc_status(qts, PROC_C7X(0), &bv, &cfg);
    g_assert_cmphex(cfg, ==, 0x44);
    g_assert_cmphex(qtest_readl(qts, CCB_CP_CONFIG(4)), ==, 0x0880000f);

    /* MISC_CORE_CONFIG4: 31:0 reserved */
    qtest_writel(qts, CCB_MISC_CORE(4), 0x7);
    g_assert_cmphex(qtest_readl(qts, CCB_MISC_CORE(4)), ==, 0);

    /* FFI gaskets: force with detection on raises the ESM0 event */
    g_assert_false(esm0_raw(qts, 253));
    qtest_writel(qts, CCB_PM_FFI(0), 0x2);          /* force, detect off */
    g_assert_false(esm0_raw(qts, 253));
    qtest_writel(qts, CCB_PM_FFI(0), 0x3);
    g_assert_true(esm0_raw(qts, 253));
    qtest_writel(qts, CCB_PM_FFI(0), 0x1);          /* sticky */
    esm0_clear(qts, 253);
    g_assert_true(esm0_raw(qts, 253));              /* level still high */
    qtest_writel(qts, CCB_PM_FFI(0), 0x0);
    esm0_clear(qts, 253);
    g_assert_false(esm0_raw(qts, 253));
    g_assert_cmphex(qtest_readl(qts, CCB_PM_FFI(0)), ==, 0);
    qtest_writel(qts, CCB_PM_FFI(4), 0x1f);
    g_assert_true(esm0_raw(qts, 257));
    qtest_writel(qts, CCB_PM_FFI_DRU(0), 0x3);
    g_assert_true(esm0_raw(qts, 261));
    qtest_writel(qts, CCB_PM_FFI_DRU(7), 0x3);
    g_assert_true(esm0_raw(qts, 363));
    g_assert_cmphex(qtest_readl(qts, CCB_PM_FFI_DRU(7)), ==, 0x3);
    qtest_quit(qts);
}

/*
 * The FFI timeout gaskets count (TRM 8.1.2.14.3 table, 8.1.2.14.3.1): with
 * detection on and the interface hung ("ffi-hang", a test input) the
 * sticky timed-out event reaches ESM0 after CPU_TIMEOUT_VAL's cycle count
 * (0: 1024, 1: 4096, 7: 4194303; 1 ns a cycle), not a cycle earlier; no
 * count without detection or without a hang; the hang ending or detection
 * cleared stops it, and the next start counts from 0.
 */
#define CCB_SOC             "/machine/soc/dmsc-boot"

static void ffi_hang(QTestState *qts, int line, int level)
{
    qtest_set_irq_in(qts, CCB_SOC, "ffi-hang", line, level);
}

static void test_cc_boot_ffi_timeout(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* hung, detection off: nothing counts */
    ffi_hang(qts, 0, 1);
    qtest_clock_step(qts, 5000);
    g_assert_false(esm0_raw(qts, 253));
    /* detection on, value 0: 1024 cycles from the enable */
    qtest_writel(qts, CCB_PM_FFI(0), 0x1);
    qtest_clock_step(qts, 1023);
    g_assert_false(esm0_raw(qts, 253));
    qtest_clock_step(qts, 1);
    g_assert_true(esm0_raw(qts, 253));
    /* sticky past the hang's end; detection off clears it */
    ffi_hang(qts, 0, 0);
    esm0_clear(qts, 253);
    g_assert_true(esm0_raw(qts, 253));
    qtest_writel(qts, CCB_PM_FFI(0), 0x0);
    esm0_clear(qts, 253);
    g_assert_false(esm0_raw(qts, 253));

    /* detection on, no hang: nothing counts */
    qtest_writel(qts, CCB_PM_FFI(0), 0x5);          /* value 1: 4096 */
    qtest_clock_step(qts, 10000);
    g_assert_false(esm0_raw(qts, 253));
    /* the hang ending first stops the count; the next counts from 0 */
    ffi_hang(qts, 0, 1);
    qtest_clock_step(qts, 4000);
    ffi_hang(qts, 0, 0);
    qtest_clock_step(qts, 1000);
    g_assert_false(esm0_raw(qts, 253));
    ffi_hang(qts, 0, 1);
    qtest_clock_step(qts, 4095);
    g_assert_false(esm0_raw(qts, 253));
    qtest_clock_step(qts, 1);
    g_assert_true(esm0_raw(qts, 253));
    qtest_writel(qts, CCB_PM_FFI(0), 0x0);
    ffi_hang(qts, 0, 0);
    esm0_clear(qts, 253);

    /* port 4: detection cleared mid count stops it */
    ffi_hang(qts, 4, 1);
    qtest_writel(qts, CCB_PM_FFI(4), 0x1);
    qtest_clock_step(qts, 1000);
    qtest_writel(qts, CCB_PM_FFI(4), 0x0);
    qtest_clock_step(qts, 1000);
    g_assert_false(esm0_raw(qts, 257));
    qtest_writel(qts, CCB_PM_FFI(4), 0x1);
    qtest_clock_step(qts, 1023);
    g_assert_false(esm0_raw(qts, 257));
    qtest_clock_step(qts, 1);
    g_assert_true(esm0_raw(qts, 257));
    g_assert_false(esm0_raw(qts, 253));             /* only its own line */

    /* DRU0 (line 8), value 7: 4194303 cycles */
    ffi_hang(qts, 8, 1);
    qtest_writel(qts, CCB_PM_FFI_DRU(0), 0x1d);
    qtest_clock_step(qts, 4194302);
    g_assert_false(esm0_raw(qts, 261));
    qtest_clock_step(qts, 1);
    g_assert_true(esm0_raw(qts, 261));
    g_assert_cmphex(qtest_readl(qts, CCB_PM_FFI_DRU(0)), ==, 0x1d);
    qtest_quit(qts);
}

/*
 * The compute cluster's Priv-ID and debug configuration registers (sheet
 * 61 region CC): TI's resets (the A72 CPU Priv IDs as system firmware
 * leaves them, 1), and a LOCK that freezes its Priv ID and itself. Before,
 * both blocks read 0 and ignored writes.
 */
#define CC_PRIVID           0x45830000ULL
#define CC_DBG              0x45900000ULL

static void test_cc_privid(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const uint32_t pac_base[] = { 0, 0, 0, 0, 0x15, 0x1a, 0x1f, 0x24 };
    static const uint32_t cacheacc[] = { 5, 0xa, 0, 0, 0x19, 0x1e, 0x23, 0x28 };

    for (unsigned p = 0; p < 8; p++) {
        if (p == 2 || p == 3) {
            continue;
        }
        for (unsigned c = 0; c < 4; c++) {
            uint64_t a = CC_PRIVID + 0x100 * p + 8 * c;

            g_assert_cmphex(qtest_readl(qts, a), ==,
                            p < 2 ? 1 : pac_base[p] + c);
            g_assert_cmphex(qtest_readl(qts, a + 4), ==, 0);
            g_assert_cmphex(qtest_readl(qts, CC_DBG + 0x10 * (p + 1) + 4 * c),
                            ==, 0xaaaa);
        }
        g_assert_cmphex(qtest_readl(qts, CC_PRIVID + 0x100 * p + 0x20), ==,
                        cacheacc[p]);
    }
    g_assert_cmphex(qtest_readl(qts, CC_DBG), ==, 0xaaaa);
    g_assert_cmphex(qtest_readl(qts, CC_DBG + 0x130), ==, 0xaaaa);

    /* COREPAC4 core 1: write, lock, then neither it nor the lock moves */
    qtest_writel(qts, CC_PRIVID + 0x408, 0x130);
    g_assert_cmphex(qtest_readl(qts, CC_PRIVID + 0x408), ==, 0x30);
    qtest_writel(qts, CC_PRIVID + 0x40c, 1);
    qtest_writel(qts, CC_PRIVID + 0x408, 0x31);
    qtest_writel(qts, CC_PRIVID + 0x40c, 0);
    g_assert_cmphex(qtest_readl(qts, CC_PRIVID + 0x408), ==, 0x30);
    g_assert_cmphex(qtest_readl(qts, CC_PRIVID + 0x40c), ==, 1);
    /* the neighbour is not locked */
    qtest_writel(qts, CC_PRIVID + 0x410, 0x40);
    g_assert_cmphex(qtest_readl(qts, CC_PRIVID + 0x410), ==, 0x40);
    /* the debug fields are 15:0 */
    qtest_writel(qts, CC_DBG + 0x14, 0xffff5555);
    g_assert_cmphex(qtest_readl(qts, CC_DBG + 0x14), ==, 0x5555);

    /*
     * Every C7x CPU_PRIVID (C71SS0-3): PRIVID 7:0 R/W, 31:8 reserved R 0;
     * its LOCK bit 0 R/W (COREPAC4 core 1 is locked above: skipped).
     */
    for (unsigned p = 4; p < 8; p++) {
        for (unsigned c = 0; c < 4; c++) {
            uint64_t a = CC_PRIVID + 0x100 * p + 8 * c;

            if (p == 4 && c == 1) {
                continue;
            }
            qtest_writel(qts, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, a), ==, 0xff);
            qtest_writel(qts, a, 0);
            g_assert_cmphex(qtest_readl(qts, a), ==, 0);
            qtest_writel(qts, a + 4, 0xfffffffe);
            g_assert_cmphex(qtest_readl(qts, a + 4), ==, 0);
        }
    }
    /* CACHEACC_PRIVID of every COREPAC: 7:0 R/W, and its own LOCK */
    for (unsigned p = 0; p < 8; p++) {
        uint64_t a = CC_PRIVID + 0x100 * p + 0x20;

        if (p == 2 || p == 3) {
            continue;
        }
        g_assert_cmphex(qtest_readl(qts, a + 4), ==, 0);
        qtest_writel(qts, a, 0xffffff40 + p);
        g_assert_cmphex(qtest_readl(qts, a), ==, 0x40 + p);
        qtest_writel(qts, a + 4, 1);
        qtest_writel(qts, a, 0x7f);
        qtest_writel(qts, a + 4, 0);
        g_assert_cmphex(qtest_readl(qts, a), ==, 0x40 + p);
        g_assert_cmphex(qtest_readl(qts, a + 4), ==, 1);
    }
    /* the cache lock leaves the cores' Priv IDs writable */
    qtest_writel(qts, CC_PRIVID + 0x500, 0x55);
    g_assert_cmphex(qtest_readl(qts, CC_PRIVID + 0x500), ==, 0x55);
    /* COREPAC 2 and 3 have no rows: read 0, writes dropped */
    qtest_writel(qts, CC_PRIVID + 0x200, 0x12);
    g_assert_cmphex(qtest_readl(qts, CC_PRIVID + 0x200), ==, 0);

    /*
     * All 29 DBG_CFG: MSMC at 0, COREPAC 0, 1, 4-7 cores at 0x10 (p + 1)
     * + 4 c, MSMC4-7 at 0x100 + 0x10 n; AAAAh, 15:0 R/W, 31:16 R 0.
     */
    {
        uint64_t dbg[29];
        unsigned k = 0;

        dbg[k++] = CC_DBG;
        for (unsigned p = 0; p < 8; p++) {
            if (p == 2 || p == 3) {
                continue;
            }
            for (unsigned c = 0; c < 4; c++) {
                dbg[k++] = CC_DBG + 0x10 * (p + 1) + 4 * c;
            }
        }
        for (unsigned n = 0; n < 4; n++) {
            dbg[k++] = CC_DBG + 0x100 + 0x10 * n;
        }
        g_assert_cmpuint(k, ==, ARRAY_SIZE(dbg));
        for (k = 0; k < ARRAY_SIZE(dbg); k++) {
            if (dbg[k] != CC_DBG + 0x14) {      /* written above */
                g_assert_cmphex(qtest_readl(qts, dbg[k]), ==, 0xaaaa);
            }
            qtest_writel(qts, dbg[k], 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, dbg[k]), ==, 0xffff);
            qtest_writel(qts, dbg[k], 0);
            g_assert_cmphex(qtest_readl(qts, dbg[k]), ==, 0);
        }
        /* COREPAC 2's slots and the gaps between MSMCn read 0 */
        g_assert_cmphex(qtest_readl(qts, CC_DBG + 0x30), ==, 0);
        g_assert_cmphex(qtest_readl(qts, CC_DBG + 0x104), ==, 0);
    }

    qtest_quit(qts);
}

/*
 * COMPUTE_CLUSTERHP0_DMSC_BOOT (sheet 61), every register the model only
 * stores: TI's reset, R/W fields keep a write, R fields and reserved bits
 * keep their reset. The common page (GIC_CONFIG, MISC_CONFIG, PM_FFI_DRU0-
 * 9_CONFIG); CP_CONFIG, MISC_CORE_CONFIG and PM_FFI_CONFIG of the A72 ports
 * 0, 1; the C7x ports 4-7 whole but PM_STATUS (CC_DEF 90000FFh, RST_VEC
 * stored: no C7x core, MISC_CORE_CONFIG all reserved). The A72 ports'
 * RST_VEC and PM_STATUS follow the cores (test_cc_boot_follows_cores).
 */
typedef struct CcbReg {
    uint32_t off;
    uint32_t reset;
    uint32_t rw;
} CcbReg;

static void ccb_check(QTestState *qts, uint64_t a, const CcbReg *r)
{
    g_assert_cmphex(qtest_readl(qts, a), ==, r->reset);
    qtest_writel(qts, a, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, a), ==, r->reset | r->rw);
    qtest_writel(qts, a, 0);
    g_assert_cmphex(qtest_readl(qts, a), ==, r->reset & ~r->rw);
    qtest_writel(qts, a, r->reset);
    g_assert_cmphex(qtest_readl(qts, a), ==, r->reset);
}

static void test_cc_boot_sheet61(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const CcbReg common[] = {
        { 0x00, 0x60000000, 0 },            /* CC_REVISION */
        { 0x04, 0x00000806, 0 },            /* MSMC_DEF */
        { 0x08, 0x0000ff00, 0x0000ff01 },   /* GIC_CONFIG */
        { 0x0c, 0,          0x000f000f },   /* MISC_CONFIG */
    };
    static const CcbReg a72[] = {
        { 0x04, 0x0420000f, 0x9fe00fff },   /* CP_CONFIG */
        { 0x30, 0,          0x7 },          /* MISC_CORE_CONFIG */
        { 0x34, 0,          0x1f },         /* PM_FFI_CONFIG */
    };
    static const CcbReg c7x[] = {
        { 0x00, 0x090000ff, 0 },            /* CC_DEF */
        { 0x04, 0x0420000f, 0x9fe00fff },   /* CP_CONFIG */
        { 0x08, 0,          0xffffffff },   /* RST_VEC_LO_CPn0 */
        { 0x0c, 0,          0x0001ffff },   /* RST_VEC_HI_CPn0 */
        { 0x10, 0,          0xffffffff },
        { 0x14, 0,          0x0001ffff },
        { 0x18, 0,          0xffffffff },
        { 0x1c, 0,          0x0001ffff },
        { 0x20, 0,          0xffffffff },
        { 0x24, 0,          0x0001ffff },   /* RST_VEC_HI_CPn3 */
        { 0x28, 0x00000f18, 0x00000fff },   /* PM_CONFIG */
        { 0x30, 0,          0 },            /* MISC_CORE_CONFIG: reserved */
        { 0x34, 0,          0x1f },         /* PM_FFI_CONFIG */
    };

    for (size_t i = 0; i < ARRAY_SIZE(common); i++) {
        ccb_check(qts, CCB_BASE + common[i].off, &common[i]);
    }
    for (unsigned d = 0; d < 10; d++) {     /* PM_FFI_DRU0-9_CONFIG */
        CcbReg r = { 0x10 + 4 * d, 0, 0x1f };

        ccb_check(qts, CCB_BASE + r.off, &r);
    }
    g_assert_cmphex(qtest_readl(qts, CCB_BASE + 0x38), ==, 0);  /* hole */
    for (unsigned n = 0; n < 2; n++) {
        for (size_t i = 0; i < ARRAY_SIZE(a72); i++) {
            ccb_check(qts, CCB_PORT(n) + a72[i].off, &a72[i]);
        }
    }
    for (unsigned n = 4; n < 8; n++) {
        for (size_t i = 0; i < ARRAY_SIZE(c7x); i++) {
            ccb_check(qts, CCB_PORT(n) + c7x[i].off, &c7x[i]);
        }
        /* PM_STATUS: all R, TI's reset (L2 and the four cores in WFI) */
        g_assert_cmphex(qtest_readl(qts, CCB_PM_STATUS(n)), ==, 0x200f);
        qtest_writel(qts, CCB_PM_STATUS(n), 0);
        g_assert_cmphex(qtest_readl(qts, CCB_PM_STATUS(n)), ==, 0x200f);
    }
    /* ports 2, 3 and 8 have no rows */
    g_assert_cmphex(qtest_readl(qts, CCB_PORT(2) + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CCB_PORT(3) + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CCB_PORT(8) + 0x04), ==, 0);
    qtest_quit(qts);
}

/* Ownership and handover (no core is started). */
static void test_owner(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);
    drain(qts, &optee);
    drain(qts, &linux_a72);

    /*
     * A free A72 with TI's empty processor access list: any host of the
     * SoC may take it (TISCI security/PROC_BOOT: "By default, we permit
     * all processors to be controlled by any other Host (no policing)");
     * host 255 (no host) is refused.
     */
    g_assert_true(proc_msg(qts, &linux_a72, PROC_REQUEST));
    g_assert_true(proc_msg(qts, &linux_a72, PROC_RELEASE));
    g_assert_false(proc_msg(qts, &host255, PROC_REQUEST));
    g_assert_false(set_config(qts, &host255, VEC1));
    /* Nobody hands over a free core, not even a secure host. */
    g_assert_false(handover(qts, &tfa, 12));

    /* Owned by TF-A: a non-owner's handover is refused, secure or not. */
    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_false(handover(qts, &linux_a72, 12));
    g_assert_false(handover(qts, &optee, 11));
    g_assert_false(proc_msg(qts, &optee, PROC_REQUEST));
    /* The owner hands over only to a host of the table. */
    g_assert_false(handover(qts, &tfa, 255));
    g_assert_false(handover(qts, &tfa, 128));
    g_assert_false(handover(qts, &tfa, 114));
    g_assert_true(set_config(qts, &tfa, VEC1));

    /* Handed to Linux's host, which then owns it alone. */
    g_assert_true(handover(qts, &tfa, 12));
    g_assert_false(set_config(qts, &tfa, VEC2));
    g_assert_true(set_config(qts, &linux_a72, VEC2));
    g_assert_true(proc_msg(qts, &linux_a72, PROC_RELEASE));
    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_false(proc_msg(qts, &linux_a72, PROC_REQUEST));

    qtest_quit(qts);
}

/* R5F processor messages, for processor @id. */
#define PROC_R5FSS1_C0      0x08
#define PROC_R5FSS2_C1      0x0b
#define R5_CTRL_HALT        0x00000001
/*
 * Reset (workbook sheet 239 SEC_MMR0): BOOTVECT_LO 200h, CORE_CFG 880h
 * (TCM_RSTBASE, BTCM_EN), DBG_CFG AA00h (DBG_EN, DBG_NIDEN)
 */
#define R5_RESET_VEC        0x200
#define R5_RESET_CFG        0x1803
#define R5_CFG_DBG          0x00000003
#define R5_CFG_TEINIT       0x00000200
#define R5_CFG_TCM_RSTBASE  0x00000800
#define R5_CFG_BTCM_EN      0x00001000
#define R5_CFG_ATCM_EN      0x00002000
/* bits 6:0 clear: an R5F vector table address (PROC_BOOT.html note) */
/* 48 bits: BOOTVECT_HI keeps 15:0 (workbook sheets 238, 239) */
#define R5_VEC              0x0000456789abcd80ULL

typedef struct R5Status {
    uint64_t bv;
    uint32_t cfg, ctrl, st;
} R5Status;

static bool r5_proc_msg(QTestState *qts, const Client *c, uint16_t type,
                        uint8_t id)
{
    Msg m = msg(c, type);

    pl(c, &m)[0] = id;
    return sci_send(qts, c, &m);
}

static bool r5_set_config(QTestState *qts, const Client *c, uint8_t id,
                          uint64_t bv, uint32_t set, uint32_t clr)
{
    Msg m = msg(c, SET_CONFIG);
    uint8_t *p = pl(c, &m);

    p[0] = id;
    stl_le_p(p + 1, (uint32_t)bv);
    stl_le_p(p + 5, bv >> 32);
    stl_le_p(p + 9, set);
    stl_le_p(p + 13, clr);
    return sci_send(qts, c, &m);
}

static bool r5_set_ctrl(QTestState *qts, const Client *c, uint8_t id,
                        uint32_t set, uint32_t clr)
{
    Msg m = msg(c, SET_CTRL);
    uint8_t *p = pl(c, &m);

    p[0] = id;
    stl_le_p(p + 1, set);
    stl_le_p(p + 5, clr);
    return sci_send(qts, c, &m);
}

static bool r5_get_status(QTestState *qts, const Client *c, uint8_t id,
                          R5Status *st)
{
    Msg m = msg(c, GET_STATUS);
    Msg r;
    const uint8_t *p;

    pl(c, &m)[0] = id;
    r = xfer(qts, c, &m);
    if (!(ldl_le_p(&r.b[c->skip + 4]) & ACK)) {
        return false;
    }
    p = &r.b[c->skip + 8];
    g_assert_cmpuint(p[0], ==, id);
    st->bv = (uint32_t)ldl_le_p(p + 1) |
             (uint64_t)(uint32_t)ldl_le_p(p + 5) << 32;
    st->cfg = ldl_le_p(p + 9);
    st->ctrl = ldl_le_p(p + 13);
    st->st = ldl_le_p(p + 17);
    return true;
}

static void test_r5_status(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    const uint32_t cfg = R5_CFG_ATCM_EN | R5_CFG_BTCM_EN |
                         R5_CFG_TCM_RSTBASE;
    R5Status st;

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);
    drain(qts, &linux_a72);

    /* A free R5: start values, halted. Not requested: no SET_CONFIG. */
    g_assert_true(r5_get_status(qts, &linux_a72, PROC_R5FSS1_C0, &st));
    g_assert_cmphex(st.bv, ==, R5_RESET_VEC);
    g_assert_cmphex(st.cfg, ==, R5_RESET_CFG);
    g_assert_cmphex(st.ctrl, ==, R5_CTRL_HALT);
    g_assert_cmphex(st.st, ==, 0);
    g_assert_false(r5_set_config(qts, &linux_a72, PROC_R5FSS1_C0, 0, cfg, 0));

    /* Linux's sequence (non-secure host 12), as k3_r5_remoteproc's. */
    g_assert_true(r5_proc_msg(qts, &linux_a72, PROC_REQUEST, PROC_R5FSS1_C0));
    g_assert_true(r5_set_ctrl(qts, &linux_a72, PROC_R5FSS1_C0,
                              R5_CTRL_HALT, 0));
    g_assert_true(r5_set_config(qts, &linux_a72, PROC_R5FSS1_C0, R5_VEC,
                                cfg | R5_CFG_TEINIT, 0));
    g_assert_true(r5_set_config(qts, &linux_a72, PROC_R5FSS1_C0, R5_VEC,
                                0, R5_CFG_TEINIT));
    g_assert_true(r5_get_status(qts, &linux_a72, PROC_R5FSS1_C0, &st));
    g_assert_cmphex(st.bv, ==, R5_VEC);
    g_assert_cmphex(st.cfg, ==, cfg | R5_CFG_DBG);
    g_assert_cmphex(st.ctrl, ==, R5_CTRL_HALT);
    g_assert_cmphex(st.st, ==, 0);
    /* Another R5 keeps its own state. */
    g_assert_true(r5_get_status(qts, &linux_a72, PROC_R5FSS2_C1, &st));
    g_assert_cmphex(st.bv, ==, R5_RESET_VEC);
    g_assert_cmphex(st.cfg, ==, R5_RESET_CFG);

    /* A second host (TF-A, secure) is refused while host 12 owns it. */
    g_assert_false(r5_proc_msg(qts, &tfa, PROC_REQUEST, PROC_R5FSS1_C0));
    g_assert_false(r5_set_ctrl(qts, &tfa, PROC_R5FSS1_C0, 0, R5_CTRL_HALT));
    g_assert_false(r5_set_config(qts, &tfa, PROC_R5FSS1_C0, 0, 0, cfg));
    /* GET_STATUS: "Any host within the access control list" (PROC_BOOT) */
    g_assert_true(r5_get_status(qts, &tfa, PROC_R5FSS1_C0, &st));
    g_assert_cmphex(st.bv, ==, R5_VEC);
    g_assert_false(r5_proc_msg(qts, &tfa, PROC_RELEASE, PROC_R5FSS1_C0));

    /* Released by the owner, the second host gets it and sees the state. */
    g_assert_true(r5_proc_msg(qts, &linux_a72, PROC_RELEASE, PROC_R5FSS1_C0));
    g_assert_false(r5_proc_msg(qts, &linux_a72, PROC_RELEASE,
                               PROC_R5FSS1_C0));
    g_assert_true(r5_proc_msg(qts, &tfa, PROC_REQUEST, PROC_R5FSS1_C0));
    g_assert_true(r5_set_ctrl(qts, &tfa, PROC_R5FSS1_C0, 0, R5_CTRL_HALT));
    g_assert_true(r5_get_status(qts, &tfa, PROC_R5FSS1_C0, &st));
    g_assert_cmphex(st.bv, ==, R5_VEC);
    g_assert_cmphex(st.cfg, ==, cfg | R5_CFG_DBG);
    g_assert_cmphex(st.ctrl, ==, 0);
    g_assert_false(r5_proc_msg(qts, &linux_a72, PROC_REQUEST,
                               PROC_R5FSS1_C0));

    qtest_quit(qts);
}

/*
 * BOARD_CONFIG_SECURITY's processor access list (TISCI 3_boardcfg
 * BOARDCFG_SEC, security/PROC_BOOT "API access control"): a listed
 * processor is controlled only by its entry's hosts, the master overrides
 * an owner; an unlisted one stays unpoliced.
 */
static void test_proc_acl(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    const uint64_t blob = 0x80200000ULL;
    uint8_t cfg[349] = { 0, 1 };    /* TI's sec-cfg.yaml layout */
    R5Status st;
    Msg m;
    uint8_t *p;

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);
    drain(qts, &optee);
    drain(qts, &linux_a72);

    /* R5FSS1 core 0: master TF-A's host 10, secondary Linux's 12 */
    stw_le_p(cfg + 2, 0xf1ea);
    stw_le_p(cfg + 4, 164);
    stw_le_p(cfg + 166, 0x8d27);    /* host hierarchy */
    stw_le_p(cfg + 168, 68);
    stw_le_p(cfg + 234, 0x4081);    /* otp_config */
    stw_le_p(cfg + 236, 69);
    stw_le_p(cfg + 303, 0x5170);    /* dkek_config */
    stw_le_p(cfg + 305, 12);
    stw_le_p(cfg + 315, 0x23be);    /* sa2ul_cfg */
    stw_le_p(cfg + 323, 0x42af);    /* sec_dbg_config */
    stw_le_p(cfg + 325, 16);
    stw_le_p(cfg + 339, 0x608f);    /* sec_handover_cfg */
    stw_le_p(cfg + 341, 10);
    cfg[6] = PROC_R5FSS1_C0;
    cfg[7] = 10;
    cfg[8] = 12;
    qtest_memwrite(qts, blob, cfg, sizeof(cfg));
    m = msg(&tfa, 0x000d);
    p = pl(&tfa, &m);
    stl_le_p(p, (uint32_t)blob);
    stl_le_p(p + 4, blob >> 32);
    stw_le_p(p + 8, sizeof(cfg));
    g_assert_true(sci_send(qts, &tfa, &m));

    /* OP-TEE's host 11 is not in the entry */
    g_assert_false(r5_proc_msg(qts, &optee, PROC_REQUEST, PROC_R5FSS1_C0));
    g_assert_false(r5_get_status(qts, &optee, PROC_R5FSS1_C0, &st));
    /* host 12 takes it; no handover to a host outside the entry */
    g_assert_true(r5_proc_msg(qts, &linux_a72, PROC_REQUEST,
                              PROC_R5FSS1_C0));
    m = msg(&linux_a72, PROC_HANDOVER);
    p = pl(&linux_a72, &m);
    p[0] = PROC_R5FSS1_C0;
    p[1] = 11;
    g_assert_false(sci_send(qts, &linux_a72, &m));
    /* the recovery master overrides the owner */
    g_assert_true(r5_proc_msg(qts, &tfa, PROC_REQUEST, PROC_R5FSS1_C0));
    g_assert_false(r5_set_ctrl(qts, &linux_a72, PROC_R5FSS1_C0, 0,
                               R5_CTRL_HALT));
    g_assert_true(r5_get_status(qts, &linux_a72, PROC_R5FSS1_C0, &st));
    /* host 12, not the master, can't take it back */
    g_assert_false(r5_proc_msg(qts, &linux_a72, PROC_REQUEST,
                               PROC_R5FSS1_C0));
    /* an unlisted processor: no policing */
    g_assert_true(r5_proc_msg(qts, &optee, PROC_REQUEST, PROC_R5FSS2_C1));
    /* a wrong magic is refused, and a second board configuration has no
     * effect (BOARDCFG_SEC: "Subsequent security board configuration
     * messages do not have any effect"): the list stays */
    stw_le_p(cfg + 2, 0x1234);
    cfg[6] = 0;
    for (int i = 0; i < 2; i++) {
        qtest_memwrite(qts, blob, cfg, sizeof(cfg));
        m = msg(&tfa, 0x000d);
        p = pl(&tfa, &m);
        stl_le_p(p, (uint32_t)blob);
        stw_le_p(p + 8, sizeof(cfg));
        g_assert_true(sci_send(qts, &tfa, &m) == (i == 1));
        g_assert_false(r5_get_status(qts, &optee, PROC_R5FSS1_C0, &st));
        stw_le_p(cfg + 2, 0xf1ea);
    }
    /* a system reset: TI's empty list again */
    qtest_system_reset(qts);
    drain(qts, &tfa);
    drain(qts, &optee);
    drain(qts, &linux_a72);
    g_assert_true(r5_proc_msg(qts, &optee, PROC_REQUEST, PROC_R5FSS1_C0));
    qtest_quit(qts);
}

/*
 * GIC-500 1-of-N (GICD_IROUTERn.IRM = 1, review finding F1): an SPI that
 * targets any core goes to an awake core (GICR_WAKER.ProcessorSleep 0,
 * Arm DDI 0516E 2.2.6) whose CPU interface enables the SPI's group; a
 * core with the group off would only release it. Core 0 (EL3) wakes its
 * redistributor, enables Group 0 in GICD_CTLR, routes INTID 100 (no
 * source drives it) with IRM = 1, enables and pends it, keeps its own
 * ICC_IGRPEN0_EL1 at 0 and stores ICC_HPPIR0_EL1 in a loop. Core 1 is
 * started over TISCI, wakes its redistributor, waits for the go flag,
 * sets ICC_IGRPEN0_EL1 and stores its ICC_HPPIR0_EL1: 100 means the SPI
 * moved to it (before, it stayed on core 0, the lowest-numbered awake
 * one, and core 1 read 1023). Instructions: aarch64-linux-gnu-as of the
 * listing in each comment; DAIF stays masked from reset, so the SPI is
 * only seen, never taken.
 */
static const uint32_t gic1ofn_cpu0[] = {
    /* ICC_SRE_EL3 = 0xf; ICC_PMR_EL1 = 0xff; GICR0 WAKER = 0;
     * GICD_CTLR = 1; GICD_IROUTER100 = 1 << 31; ISENABLER3/ISPENDR3 =
     * bit 4; loop: str ICC_HPPIR0_EL1 -> marker (+0x68) */
    0xd28001e0, 0xd51ecca0, 0xd5033fdf, 0xd2801fe0, 0xd5184600, 0x580001e1,
    0xb900003f, 0x580001e1, 0x52800020, 0xb9000020, 0x580001c2, 0xd2b00000,
    0xf9000040, 0x52800200, 0xb9010c20, 0xb9020c20, 0x10000143, 0xd538c840,
    0xb9000060, 0x17fffffe, 0x01900014, 0x00000000, 0x01800000, 0x00000000,
    0x01806320, 0x00000000, 0x00000000,
};
#define GIC1OFN_CPU0_MARKER 0x68
static const uint32_t gic1ofn_cpu1[] = {
    /* ICC_SRE_EL3 = 0xf; ICC_PMR_EL1 = 0xff; GICR1 WAKER = 0; marker
     * (+0x60) = 0xaaaa; wait for [0x70010400] != 0; ICC_IGRPEN0_EL1 = 1;
     * loop: str ICC_HPPIR0_EL1 -> marker */
    0xd28001e0, 0xd51ecca0, 0xd5033fdf, 0xd2801fe0, 0xd5184600, 0x580001e1,
    0xb900003f, 0x10000223, 0x52955540, 0xb9000060, 0x58000184, 0xb9400080,
    0x34ffffe0, 0xd2800020, 0xd518ccc0, 0xd5033fdf, 0xd538c840, 0xb9000060,
    0x17fffffe, 0x00000000, 0x01920014, 0x00000000, 0x70010400, 0x00000000,
    0x00000000,
};
#define GIC1OFN_CPU1_MARKER 0x60
#define GIC1OFN_GO          0x400

/*
 * GIC-500 GICR_MISCSTATUSR (Arm DDI 0516E 3.13.1; sheet 124 l.8779 gives
 * only bits 31, 2:0): bit 31 the core's cpu_active (high while awake),
 * bits 2:0 the GIC's copies of its CPU interface enables EnableGrp1S,
 * EnableGrp1NS, EnableGrp0, as a Secure reader sees them; a Non-secure
 * reader (qtest) sees only Group 1 Non-secure, in bit 1 (ARE_NS is 1).
 * Core 0 at EL3 wakes RD0, sets ICC_IGRPEN1_EL3 = 3 and ICC_IGRPEN0_EL1
 * = 1 and stores its own (Secure) read of RD0's MISCSTATUSR in a loop.
 */
static const uint32_t miscstat_cpu0[] = {
    /* mov x0, #0xf; msr ICC_SRE_EL3, x0; isb; ldr x1, =0x01900014;
     * str wzr, [x1]; mov x0, #3; msr ICC_IGRPEN1_EL3, x0; mov x0, #1;
     * msr ICC_IGRPEN0_EL1, x0; isb; ldr x1, =0x0191c000; adr x3, marker
     * (+0x50); loop: ldr w0, [x1]; str w0, [x3]; b loop */
    0xd28001e0, 0xd51ecca0, 0xd5033fdf, 0x580001a1, 0xb900003f, 0xd2800060,
    0xd51ecce0, 0xd2800020, 0xd518ccc0, 0xd5033fdf, 0x58000101, 0x10000123,
    0xb9400020, 0xb9000060, 0x17fffffe, 0x00000000, 0x01900014, 0x00000000,
    0x0191c000, 0x00000000, 0x00000000,
};
#define MISCSTAT_CPU0_MARKER 0x50

static bool poll_word(QTestState *qts, uint64_t a, uint32_t val)
{
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, a) == val) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static void test_gic_1ofn(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");

    for (int i = 0; i < ARRAY_SIZE(gic1ofn_cpu0); i++) {
        qtest_writel(qts, CPU0_ENTRY + 4 * i, gic1ofn_cpu0[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(gic1ofn_cpu1); i++) {
        qtest_writel(qts, VEC1 + 4 * i, gic1ofn_cpu1[i]);
    }
    qtest_writel(qts, CPU0_ENTRY + GIC1OFN_CPU0_MARKER, 0);
    qtest_writel(qts, VEC1 + GIC1OFN_CPU1_MARKER, 0);
    qtest_writel(qts, VEC1 + GIC1OFN_GO, 0);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);
    drain(qts, &linux_a72);

    /* core 0 alone, its Group 0 off: it sees nothing (1023) */
    g_assert_true(poll_word(qts, CPU0_ENTRY + GIC1OFN_CPU0_MARKER, 1023));

    /* core 1 on (TF-A's CPU_ON order), awake, group still off */
    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_true(set_config(qts, &tfa, VEC1));
    g_assert_true(set_ctrl(qts, &tfa, 0,
                           CTRL_L2FLUSHREQ | CTRL_AINACTS | CTRL_ACINACTM));
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_true(poll_word(qts, VEC1 + GIC1OFN_CPU1_MARKER, 0xaaaa));

    /* core 1 enables Group 0: the IRM = 1 SPI moves to it */
    qtest_writel(qts, VEC1 + GIC1OFN_GO, 1);
    g_assert_true(poll_word(qts, VEC1 + GIC1OFN_CPU1_MARKER, 100));
    g_assert_cmpuint(qtest_readl(qts, CPU0_ENTRY + GIC1OFN_CPU0_MARKER), ==,
                     1023);
    qtest_quit(qts);
}

static void test_gic_miscstatusr(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");

    /* RD0 asleep at reset: cpu_active low, no enables */
    g_assert_cmphex(qtest_readl(qts, 0x0191c000), ==, 0);
    for (int i = 0; i < ARRAY_SIZE(miscstat_cpu0); i++) {
        qtest_writel(qts, CPU0_ENTRY + 4 * i, miscstat_cpu0[i]);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);
    drain(qts, &linux_a72);
    g_assert_true(poll_word(qts, CPU0_ENTRY + MISCSTAT_CPU0_MARKER,
                            0x80000007));
    g_assert_cmphex(qtest_readl(qts, 0x0191c000), ==, 0x80000002);
    /* read-only; core 1's RD (0x0193c000) still asleep */
    qtest_writel(qts, 0x0191c000, 0);
    g_assert_cmphex(qtest_readl(qts, 0x0191c000), ==, 0x80000002);
    g_assert_cmphex(qtest_readl(qts, 0x0193c000), ==, 0);
    /* RD0 asleep again: cpu_active low */
    qtest_writel(qts, 0x01900014, 2);
    g_assert_cmphex(qtest_readl(qts, 0x0191c000) >> 31, ==, 0);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 6.2.2.10: the compute cluster's RST_VEC_LO/HI_CPnc
 * (RVBARADDR) is latched into the A72 core's RVBAR while reset is
 * applied; out of reset RVBAR is read-only and holds that latched vector,
 * the boot vector. Core 33 reads RVBAR_EL3 at its boot vector and stores
 * it: the TISCI SET_CONFIG vector on the first start, the vector written
 * to RST_VEC_LO/HI_CP1 on the second (no SET_CONFIG), not the machine's
 * reset vector (TF-A's entry, which core 0 starts at). Before, RVBAR_EL3
 * read the machine's reset vector on every core.
 */
#define RVBAR_SENTINEL      0x5a5a5a5a5a5a5a5aULL

/* mrs x1, rvbar_el3; adr x0, marker; str x1, [x0]; wfi; b .-4; marker */
static void put_rvbar_code(QTestState *qts, uint64_t at)
{
    qtest_writel(qts, at + 0, 0xd53ec021);
    qtest_writel(qts, at + 4, 0x100000a0);      /* marker at at + 24 */
    qtest_writel(qts, at + 8, 0xf9000001);
    qtest_writel(qts, at + 12, 0xd503207f);
    qtest_writel(qts, at + 16, 0x17ffffff);
    qtest_writeq(qts, at + 24, RVBAR_SENTINEL);
}

static uint64_t poll_rvbar(QTestState *qts, uint64_t at)
{
    uint64_t v = RVBAR_SENTINEL;

    for (int i = 0; i < 500 && v == RVBAR_SENTINEL; i++) {
        v = qtest_readq(qts, at + 24);
        if (v == RVBAR_SENTINEL) {
            g_usleep(10 * 1000);
        }
    }
    return v;
}

static void test_rvbar_latch(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    put_rvbar_code(qts, VEC1);
    put_rvbar_code(qts, VEC2);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);

    /* first start: SET_CONFIG's vector, latched into RVBAR */
    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_true(set_config(qts, &tfa, VEC1));
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_cmphex(poll_rvbar(qts, VEC1), ==, VEC1);
    g_assert_true(poll_wfi(qts));

    /* stopped; RST_VEC_LO/HI_CP1 written directly, then started again */
    g_assert_true(wait_boot(qts, ST_WFI, 0));
    g_assert_true(set_device(qts, &tfa, DEV_AUTO_OFF));
    qtest_writel(qts, CCB_RST_VEC_LO(0, 1), (uint32_t)VEC2);
    qtest_writel(qts, CCB_RST_VEC_HI(0, 1), VEC2 >> 32);
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_cmphex(poll_rvbar(qts, VEC2), ==, VEC2);
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_LO(0, 1)), ==,
                    (uint32_t)VEC2);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 6.2.2.10 (Table 6-13 note 1): RST_VEC_LO/HI_CPnc hold more
 * bits than the SoC uses; the reset base vector is 40 bits. Core 33 is
 * started with RST_VEC_HI_CP1 bits 16:8 set above VEC1: the register
 * reads back as written, but the core starts at VEC1 (bits 39:0) and its
 * RVBAR_EL3 holds VEC1. Before, the core started at the full 49-bit
 * address and never reached VEC1.
 */
static void test_rvbar_40bit(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,tispl=" FIT
                                 " -accel tcg -S");
    uint32_t hi = 0x0001ff00 | (uint32_t)(VEC1 >> 32);

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    put_rvbar_code(qts, VEC1);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain(qts, &tfa);

    g_assert_true(proc_msg(qts, &tfa, PROC_REQUEST));
    g_assert_true(set_config(qts, &tfa, VEC2));
    qtest_writel(qts, CCB_RST_VEC_LO(0, 1), (uint32_t)VEC1);
    qtest_writel(qts, CCB_RST_VEC_HI(0, 1), hi);
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_HI(0, 1)), ==, hi);
    g_assert_true(set_device(qts, &tfa, DEV_ON));
    g_assert_cmphex(poll_rvbar(qts, VEC1), ==, VEC1);
    g_assert_true(poll_wfi(qts));
    g_assert_cmphex(qtest_readl(qts, CCB_RST_VEC_HI(0, 1)), ==, hi);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-evm/dmsc/cpu-on-off", test_cpu_on_off);
        qtest_add_func("/j784s4-evm/dmsc/wfe-status", test_wfe_status);
        qtest_add_func("/j784s4-evm/dmsc/owner", test_owner);
        qtest_add_func("/j784s4-evm/dmsc/r5-status", test_r5_status);
        qtest_add_func("/j784s4-evm/dmsc/proc-acl", test_proc_acl);
        qtest_add_func("/j784s4-evm/gic/1-of-n", test_gic_1ofn);
        qtest_add_func("/j784s4-evm/gic/miscstatusr", test_gic_miscstatusr);
        qtest_add_func("/j784s4-evm/cc-boot/follows-cores",
                       test_cc_boot_follows_cores);
        qtest_add_func("/j784s4-evm/cc-boot/tisci", test_cc_boot_tisci);
        qtest_add_func("/j784s4-evm/cc-boot/ffi-timeout",
                       test_cc_boot_ffi_timeout);
        qtest_add_func("/j784s4-evm/cc-boot/rvbar-latch", test_rvbar_latch);
        qtest_add_func("/j784s4-evm/cc-boot/rvbar-40bit", test_rvbar_40bit);
    }
    qtest_add_func("/j784s4-evm/cc/privid", test_cc_privid);
    qtest_add_func("/j784s4-evm/cc-boot/sheet61", test_cc_boot_sheet61);
    qtest_add_func("/j784s4-evm/cc-boot/pm-status-reset",
                   test_cc_boot_pm_status_reset);
    return g_test_run();
}
