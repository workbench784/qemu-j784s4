/*
 * QTest: the j784s4-evm R5F cores as CPUs, released over TISCI
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * With r5f=all the eight R5F cores (MCU R5FSS0 cores 0-1, MAIN R5FSS0-2
 * cores 0-1, split mode) are CPUs 8-15, off until the DMSC releases them:
 * an R5 runs while its device is ON, its local reset (SET_DEVICE_RESETS
 * bit 0) deasserted and CORE_HALT clear, from its boot vector in ARM
 * state (hw/misc/ti-dmsc-proc.c). The sequences are Linux's
 * k3_r5_remoteproc ones, sent by host 12 on Linux's secure proxy threads
 * 13 (request) and 11 (answer).
 *
 * /j784s4-evm/r5/tcm-alias: each core's program is written into its ATCM
 * through the core's SoC window (MCU 0x41000000/0x41400000, MAIN
 * 0x05c00000...; the A72's view), a word into its BTCM at window + 0x10000.
 * Released, each core copies the word at 0x41010000 of its own view (its
 * private BTCM) to DDR: all eight words arrive, so each alias is the RAM
 * the core sees and the views are private.
 *
 * /j784s4-evm/r5/privid: four cores (MCU R5FSS0 cores 0 and 1, MAIN
 * R5FSS0 core 0, MAIN R5FSS2 core 1) each store a word to a hole
 * (0x40108000, between MCU_DCC0 and MCU_DCC1); with -d unimp the
 * catch-all's line names each core with its Route ID and its default
 * Priv ID (96, 97, 212, 217: appendix 003-isc-and-priv-id.csv).
 *
 * /j784s4-evm/r5/start-stop: MAIN R5FSS0 core 0 (processor 0x06, device
 * 339): no run before CORE_HALT is cleared; then a marker in DDR and
 * GET_STATUS WFI; CORE_HALT set stops it (a second marker stays unwritten),
 * a new boot vector and the halt cleared run it again there; the local
 * reset stops it, deasserted it starts again; the put stops it. Each
 * power-on (device off to ON) zeroes both TCMs unless MEM_INIT_DIS is set
 * (TI Linux tcm_ecc_autoinit): read back 0, and kept with MEM_INIT_DIS.
 * The tests load the TCMs after the device is ON, as Linux does.
 *
 * /j784s4-evm/r5/system-reset: MAIN R5FSS0 core 0 released, running a
 * counter loop into DDR; after QMP system_reset the counter stands still
 * and GET_STATUS gives CORE_HALT and WFI (the core off, as the DMSC's
 * reset says); requested and released again, it counts again.
 * /j784s4-evm/r5/timer-vim: five cores, each enabling one VIM input with
 * SCTLR.VE clear and its handler at 0x18 reading IRQVEC; the qtest starts
 * one timer per core: main_timer4 -> MAIN input 293, main_timer12 -> 168,
 * mcu_timer0 -> 452, and on the MCU cores mcu_timer1 -> 39, mcu_timer4 ->
 * 108 (TRM appendix sheet 1). Each core's handler runs in IRQ mode, gets
 * the vector from IRQVEC and reads ACTIRQ = VALID | input.
 *
 * /j784s4-evm/r5/vic-port: MAIN R5FSS2 core 0 with SCTLR.VE set and
 * main_timer11 (input 300): the core goes straight to the input's vector
 * (0x200), not to 0x18, and ACTIRQ reads VALID | 300 without software
 * reading IRQVEC (the VIM's VIC port, hw/intc/ti-k3-vim.c).
 *
 * /j784s4-evm/r5/irq-set-main-r5, irq-set-mcu-r5: an RM_IRQ_SET (router
 * form, src_id = dst_id = 283) routes a main NAVSS router input to an
 * output wired to R5 VIMs; the input raised (qtest), the watching cores'
 * VIMs show the input in RAW and STS (a program on each core copies them
 * to DDR), a core not wired stays clear, a clear while routed latches
 * again; RM_IRQ_RELEASE zeroes the MUXCNTL and the clear then holds. MAIN:
 * host 35 on 87/86, output 200 -> R5FSS0 core 0 input 232; host 47 on
 * 137/136, output 380 -> R5FSS2 core 1 input 252. MCU: Linux (host 12)
 * with secondary host 3 (output 401) and 5 (output 405), inputs 377 and
 * 381 of both MCU cores.
 *
 * /j784s4-evm/r5/periph-port-regs: the CP15 peripheral port region
 * registers of MCU R5FSS0 core 0 and R5FSS0 core 0 read TI's port
 * resets, and the virtual one takes an MCR (test_periph_port_regs()).
 *
 * /j784s4-evm/r5/vbusp-port-gate: the core's own VIM and RAT answer only
 * while its VBUSP (AHB) port is enabled and its window covers them (TRM
 * SPRUJ52E 6.3.2.9; test_vbusp_port_gate()).
 *
 * /j784s4-evm/r5/tisci-main-r5-host, -secure: a TISCI_MSG_VERSION from
 * host 35 (MAIN_0_R5_0) on main proxy thread 87, answered on 86, and from
 * host 36 (MAIN_0_R5_1, secure context) on 92 with the secure header word
 * before the TISCI header, answered on 91 with it (TI PDK j784s4
 * tisci_sec_proxy.h; hw/arm/ti-j784s4.c J784S4_MAIN_R5_THREAD()).
 *
 * The vCPUs must run: TCG, with the tispl-mini firmware path so that A72
 * CPU 0 waits in WFI. Waits are bounded, 5 s each.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define FIT                 "tests/qtest/tispl-mini.itb"
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define MSG_BYTES           60
#define REQ_THREAD          13
#define ANS_THREAD          11
#define HOST_LINUX          12

#define AOP                 (1u << 1)
#define ACK                 (1u << 1)

#define SET_DEVICE          0x0200
#define SET_DEVICE_RESETS   0x0202
#define PROC_REQUEST        0xc000
#define PROC_RELEASE        0xc001
#define SET_CONFIG          0xc100
#define SET_CTRL            0xc101
#define GET_STATUS          0xc400

#define DEV_ON              2
#define DEV_AUTO_OFF        0
#define R5_CTRL_HALT        0x1
#define R5_CFG              0x3800  /* ATCM_EN | BTCM_EN | TCM_RSTBASE */
#define R5_MEM_INIT_DIS     0x4000
#define ST_WFI              0x02
#define ST_LOCKSTEP_PERMITTED 0x100
#define R5_CFG_LOCKSTEP     0x100
#define MCU_CLSTR0_CFG      0x45a50040ULL
#define MAIN_CLSTR0_CFG(n)  (0x45a40040ULL + (n) * 0x1000)

#define CPU0_ENTRY          0x70000000ULL
#define DDR_OUT             0x80001000ULL
#define R5_BTCM             0x41010000U

typedef struct R5 {
    uint8_t proc;
    uint32_t dev;
    uint64_t soc;           /* ATCM in the SoC map; BTCM at + 0x10000 */
} R5;

static const R5 r5s[] = {
    { 0x01, 346, 0x41000000 }, { 0x02, 347, 0x41400000 },
    { 0x06, 339, 0x05c00000 }, { 0x07, 340, 0x05d00000 },
    { 0x08, 341, 0x05e00000 }, { 0x09, 342, 0x05f00000 },
    { 0x0a, 343, 0x05900000 }, { 0x0b, 344, 0x05a00000 },
};

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_LINUX;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

/* A request on main proxy thread @tx, its answer read on @rx. */
static bool sci_xfer(QTestState *qts, int tx, int rx, const Msg *req,
                     Msg *ans)
{
    Msg r;
    int i;

    for (i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(tx) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(rx)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(rx)) & 0xff, >, 0);
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i],
                 qtest_readl(qts, SP_TARGET(rx) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(r.b[3], ==, req->b[3]);
    if (ans) {
        *ans = r;
    }
    return ldl_le_p(&r.b[4]) & ACK;
}

static bool sci_send(QTestState *qts, const Msg *req, Msg *ans)
{
    return sci_xfer(qts, REQ_THREAD, ANS_THREAD, req, ans);
}

static bool proc_msg(QTestState *qts, uint16_t type, uint8_t id)
{
    Msg m = msg(type);

    m.b[8] = id;
    return sci_send(qts, &m, NULL);
}

static bool set_device(QTestState *qts, uint32_t dev, uint8_t state)
{
    Msg m = msg(SET_DEVICE);

    stl_le_p(&m.b[8], dev);
    m.b[16] = state;
    return sci_send(qts, &m, NULL);
}

static bool set_resets(QTestState *qts, uint32_t dev, uint32_t resets)
{
    Msg m = msg(SET_DEVICE_RESETS);

    stl_le_p(&m.b[8], dev);
    stl_le_p(&m.b[12], resets);
    return sci_send(qts, &m, NULL);
}

static bool set_config_flags(QTestState *qts, uint8_t id, uint32_t bv,
                             uint32_t set, uint32_t clr)
{
    Msg m = msg(SET_CONFIG);

    m.b[8] = id;
    stl_le_p(&m.b[9], bv);
    stl_le_p(&m.b[17], set);
    stl_le_p(&m.b[21], clr);
    return sci_send(qts, &m, NULL);
}

static bool set_config(QTestState *qts, uint8_t id, uint32_t bv)
{
    return set_config_flags(qts, id, bv, R5_CFG, 0);
}

static bool set_ctrl(QTestState *qts, uint8_t id, uint32_t set, uint32_t clr)
{
    Msg m = msg(SET_CTRL);

    m.b[8] = id;
    stl_le_p(&m.b[9], set);
    stl_le_p(&m.b[13], clr);
    return sci_send(qts, &m, NULL);
}

static uint32_t get_status(QTestState *qts, uint8_t id, uint32_t *bv)
{
    Msg m = msg(GET_STATUS);
    Msg r;

    m.b[8] = id;
    g_assert_true(sci_send(qts, &m, &r));
    g_assert_cmpuint(r.b[8], ==, id);
    if (bv) {
        *bv = ldl_le_p(&r.b[9]);
    }
    return ldl_le_p(&r.b[25]);
}

static bool poll_word(QTestState *qts, uint64_t at, uint32_t val)
{
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, at) == val) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static bool poll_wfi(QTestState *qts, uint8_t id)
{
    for (int i = 0; i < 500; i++) {
        if (get_status(qts, id, NULL) & ST_WFI) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

/* ARM: r1 = [r0 = BTCM]; [DDR_OUT + 4 * slot] = r1; wfi; b .-4 */
static void put_copy(QTestState *qts, uint64_t at, int slot)
{
    static const uint32_t code[] = {
        0xe59f0010,         /* ldr r0, [pc, #16]  -> 0x18 */
        0xe5901000,         /* ldr r1, [r0] */
        0xe59f200c,         /* ldr r2, [pc, #12]  -> 0x1c */
        0xe5821000,         /* str r1, [r2] */
        0xe320f003,         /* wfi */
        0xeafffffd,         /* b 0x10 */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x18, R5_BTCM);
    qtest_writel(qts, at + 0x1c, DDR_OUT + 4 * slot);
}

/* ARM: [DDR_OUT + 4 * slot] = val; wfi; b .-4 */
static void put_mark(QTestState *qts, uint64_t at, int slot, uint32_t val)
{
    static const uint32_t code[] = {
        0xe59f000c,         /* ldr r0, [pc, #12]  -> 0x14 */
        0xe59f100c,         /* ldr r1, [pc, #12]  -> 0x18 */
        0xe5801000,         /* str r1, [r0] */
        0xe320f003,         /* wfi */
        0xeafffffd,         /* b 0xc */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x14, DDR_OUT + 4 * slot);
    qtest_writel(qts, at + 0x18, val);
}

static QTestState *start_args(const char *machine_opts, const char *args)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,r5f=all%s,tispl=" FIT
                                  " -accel tcg -S %s", machine_opts, args);

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    for (int i = 0; i < 16; i++) {
        qtest_writel(qts, DDR_OUT + 4 * i, 0);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    while (qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff) {
        qtest_readl(qts, SP_TARGET(ANS_THREAD) + 0x3c);
    }
    return qts;
}

static QTestState *start_with(const char *machine_opts)
{
    return start_args(machine_opts, "");
}

static QTestState *start(void)
{
    return start_with("");
}

/*
 * Linux's order: request, halt and configure, device on, reset off. For
 * split mode on a lockstep-permitted cluster Linux clears LOCKSTEP on core
 * 0 (TI Linux 11.02.18 k3_r5_rproc_configure); MCU R5FSS0 is permitted
 * and starts in lockstep when the machine says r5-lockstep=mcu; split
 * only by default (r5-lockstep=none).
 */
static void prepare(QTestState *qts, const R5 *r, uint32_t bv)
{
    bool core0 = (r - r5s) % 2 == 0;
    uint32_t clr = core0 && (get_status(qts, r->proc, NULL) &
                             ST_LOCKSTEP_PERMITTED) ? R5_CFG_LOCKSTEP : 0;

    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config_flags(qts, r->proc, bv, R5_CFG, clr));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(set_resets(qts, r->dev, 0));
}

/*
 * Each R5 core's default Priv ID (appendix ISC and
 * Priv ID sheet: MCU R5FSS0 CPU0 96, CPU1 97;
 * R5FSSk CPUc 212 + 2k + c) and its Route ID in the -d unimp line of a
 * store to a hole (MCU_DCC0 .. MCU_DCC1, nothing in TRM Table 2-2).
 */
#define R5_HOLE             0x40108000U

static void test_privid(void)
{
    static const struct {
        int r5;
        const char *who;    /* the line's "by <who> (cpu n) ..." */
        const char *ids;    /* and at its end */
    } want[] = {
        /* Route IDs: appendix 008-route-id.csv l.75, 73, 58, 68 (WMST) */
        { 0, "by mcu-r5f0-0 (", "route 4076 priv-id 96\n" },
        { 1, "by mcu-r5f0-1 (", "route 4072 priv-id 97\n" },
        { 2, "by main-r5f0-0 (", "route 2689 priv-id 212\n" },
        { 7, "by main-r5f2-1 (", "route 2699 priv-id 217\n" },
    };
    g_autofree char *log = NULL, *text = NULL, *args = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("r5-privid-XXXXXX.log", &log, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    args = g_strdup_printf("-d unimp -D %s", log);
    qts = start_args("", args);
    /*
     * Powered first, as test_tcm_alias: power-on zeroes the TCMs. Core 0
     * of MAIN R5FSS2 (r5s[6]) too, though it runs nothing: split mode
     * powers a cluster's core 0 before its core 1, and the DMSC NAKs
     * SET_DEVICE ON of a core 1 whose core 0 is off
     * (ti_dmsc_r5_order_ok()).
     */
    for (int i = 0; i < ARRAY_SIZE(want); i++) {
        if (want[i].r5 == 7) {
            prepare(qts, &r5s[6], 0);
        }
        prepare(qts, &r5s[want[i].r5], 0);
    }
    for (int i = 0; i < ARRAY_SIZE(want); i++) {
        const R5 *r = &r5s[want[i].r5];

        put_mark(qts, r->soc, 0, 0x5a5a0000 | i);
        qtest_writel(qts, r->soc + 0x14, R5_HOLE + 4 * i);
    }
    for (int i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_true(set_ctrl(qts, r5s[want[i].r5].proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < 200; i++) {
        g_usleep(10 * 1000);
        qtest_readl(qts, SP_RT(ANS_THREAD));
    }
    qtest_quit(qts);
    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    for (int i = 0; i < ARRAY_SIZE(want); i++) {
        const char *at = strstr(text, want[i].who);
        const char *eol = at ? strchr(at, '\n') : NULL;
        const char *ids = at ? strstr(at, want[i].ids) : NULL;

        if (!at || !eol || ids != eol + 1 - strlen(want[i].ids)) {
            g_printerr("log:\n%s\n", text);
        }
        g_assert_nonnull(at);
        g_assert_nonnull(eol);
        g_assert_true(ids == eol + 1 - strlen(want[i].ids));
    }
}

/*
 * The TCM bootstraps from SET_CONFIG (ti-dmsc-proc.c r5_tcm_bootstraps()):
 * ATCM_EN -> INITRAMA, BTCM_EN -> INITRAMB, TCM_RSTBASE -> LOCZRAMA (TRM
 * SPRUJ52E 6.3 l.421-427); the CP15 TCM region registers reset from them
 * (ARM DDI 0460D Tables 4-43/4-44; size b00110 32KB in [6:2]). Core 0 of
 * R5FSS0 with TCM_RSTBASE clear boots from its BTCM at 0 (ATCM at
 * 0x41010000); core 1 with ATCM_EN clear runs from MSMC.
 */
static void put_tcm_regs(QTestState *qts, uint64_t at, int slot)
{
    static const uint32_t code[] = {
        0xe59f2014,         /* ldr r2, [pc, #20]  -> 0x1c */
        0xee193f31,         /* mrc p15, 0, r3, c9, c1, 1 (ATCM) */
        0xe5823000,         /* str r3, [r2] */
        0xee193f11,         /* mrc p15, 0, r3, c9, c1, 0 (BTCM) */
        0xe5823004,         /* str r3, [r2, #4] */
        0xe320f003,         /* wfi */
        0xeafffffd,         /* b 0x14 */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x1c, DDR_OUT + 8 * slot);
}

static void test_tcm_bootstraps(void)
{
    static const struct {
        int core;
        uint32_t bv, set, clr, atcm, btcm;
    } t[] = {
        { 2, 0, 0x3000, 0x0800, 0x41010019, 0x00000019 },
        { 3, CPU0_ENTRY + 0x100, 0x1800, 0x2000, 0x00000018, 0x41010019 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        const R5 *r = &r5s[t[i].core];

        g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
        g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
        g_assert_true(set_config_flags(qts, r->proc, t[i].bv, t[i].set,
                                       t[i].clr));
        g_assert_true(set_device(qts, r->dev, DEV_ON));
        g_assert_true(set_resets(qts, r->dev, 0));
        put_tcm_regs(qts, t[i].bv ? t[i].bv : r->soc + 0x10000, i);
        g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        g_assert_true(poll_word(qts, DDR_OUT + 8 * i + 4, t[i].btcm));
        g_assert_cmphex(qtest_readl(qts, DDR_OUT + 8 * i), ==, t[i].atcm);
    }
    qtest_quit(qts);
}

/*
 * The peripheral port region registers (CP15 c15, c0, 1 Normal AXI = TI's
 * VBUSM normal port, c0, 2 Virtual AXI = VBUSM virtual port, c0, 3 AHB =
 * VBUSP port) reset to TRM SPRUJ52E Tables 6-16/6-17 (5.5.29.1, 5.5.29.4):
 * MCU R5FSS0 has no VBUSM port (0, 0) and VBUSP 0x40000000 16 MB on; a
 * MAIN core VBUSM 0x02000000 32 MB on, the virtual port the same range
 * off, VBUSP 0x0F800000 8 MB on. The virtual port can be enabled by an
 * MCR (all ones reads base, size and enable back, 0xFFFFF03F).
 */
static void put_ppr_regs(QTestState *qts, uint64_t at, int slot)
{
    static const uint32_t code[] = {
        0xe59f2038,         /* ldr r2, [pc, #56]  -> 0x40 */
        0xee1f3f30,         /* mrc p15, 0, r3, c15, c0, 1 (normal) */
        0xe5823000,         /* str r3, [r2] */
        0xee1f3f50,         /* mrc p15, 0, r3, c15, c0, 2 (virtual) */
        0xe5823004,         /* str r3, [r2, #4] */
        0xee1f3f70,         /* mrc p15, 0, r3, c15, c0, 3 (AHB) */
        0xe5823008,         /* str r3, [r2, #8] */
        0xe59f1020,         /* ldr r1, [pc, #32]  -> 0x44 */
        0xee0f1f50,         /* mcr p15, 0, r1, c15, c0, 2 */
        0xee1f3f50,         /* mrc p15, 0, r3, c15, c0, 2 */
        0xe582300c,         /* str r3, [r2, #12] */
        0xe320f003,         /* wfi */
        0xeafffffd,         /* b 0x2c */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x40, DDR_OUT + 16 * slot);
    qtest_writel(qts, at + 0x44, 0xffffffff);
}

static void test_periph_port_regs(void)
{
    static const struct {
        int core;
        uint32_t normal, virt, ahb;
    } t[] = {
        { 0, 0x00000000, 0x00000000, 0x4000001f },  /* MCU R5FSS0 core 0 */
        { 2, 0x02000021, 0x02000020, 0x0f80001d },  /* R5FSS0 core 0 */
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        const R5 *r = &r5s[t[i].core];

        prepare(qts, r, 0);
        put_ppr_regs(qts, r->soc, i);
        g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        uint64_t o = DDR_OUT + 16 * i;

        g_assert_true(poll_word(qts, o + 12, 0xfffff03f));
        g_assert_cmphex(qtest_readl(qts, o), ==, t[i].normal);
        g_assert_cmphex(qtest_readl(qts, o + 4), ==, t[i].virt);
        g_assert_cmphex(qtest_readl(qts, o + 8), ==, t[i].ahb);
    }
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 6.3.2.9: "the VBUSP peripheral interface must be enabled
 * in order to use RAT and VIM", whose bases lie "within the VBUSP
 * peripheral interface address space". Each core reads its VIM PID and
 * RAT PID with the port at reset, with its enable (CP15 c15, c0, 3 bit 0)
 * cleared, with the port moved off them (enabled), and back at reset; a
 * data abort leaves 0xAB. The program sits in the ATCM at 0, its data
 * abort vector at 0x10.
 */
#define VIM_PID_VAL         0x60900001
#define RAT_PID_VAL         0x66801100

static void put_vbusp_gate(QTestState *qts, uint64_t at, int slot,
                           uint32_t vim, uint32_t moved)
{
    static const struct { uint32_t o, w; } code[] = {
        { 0x00, 0xea00000e },  /* b 0x40 */
        { 0x04, 0xeafffffe },  /* b . */
        { 0x08, 0xeafffffe },  /* b . */
        { 0x0c, 0xeafffffe },  /* b . */
        { 0x10, 0xe3a030ab },  /* mov r3, #0xab (data abort: marker) */
        { 0x14, 0xe25ef004 },  /* subs pc, lr, #4 (to the next one) */
        { 0x40, 0xe59f2088 },  /* ldr r2, [pc, #136]  -> 0xd0 (out) */
        { 0x44, 0xe59f4088 },  /* ldr r4, [pc, #136]  -> 0xd4 (VIM) */
        { 0x48, 0xe59f8088 },  /* ldr r8, [pc, #136]  -> 0xd8 (RAT) */
        { 0x4c, 0xe59f7088 },  /* ldr r7, [pc, #136]  -> 0xdc (moved) */
        { 0x50, 0xe5943000 },  /* ldr r3, [r4] */
        { 0x54, 0xe5823000 },  /* str r3, [r2, #0] */
        { 0x58, 0xe5983000 },  /* ldr r3, [r8] */
        { 0x5c, 0xe5823004 },  /* str r3, [r2, #4] */
        { 0x60, 0xee1f5f70 },  /* mrc p15, 0, r5, c15, c0, 3 (VBUSP) */
        { 0x64, 0xe3c56001 },  /* bic r6, r5, #1 */
        { 0x68, 0xee0f6f70 },  /* mcr p15, 0, r6, c15, c0, 3 (off) */
        { 0x6c, 0xf57ff06f },  /* isb */
        { 0x70, 0xe5943000 },  /* ldr r3, [r4] */
        { 0x74, 0xe5823008 },  /* str r3, [r2, #8] */
        { 0x78, 0xe5983000 },  /* ldr r3, [r8] */
        { 0x7c, 0xe582300c },  /* str r3, [r2, #12] */
        { 0x80, 0xee0f7f70 },  /* mcr p15, 0, r7, c15, c0, 3 (moved) */
        { 0x84, 0xf57ff06f },  /* isb */
        { 0x88, 0xe5943000 },  /* ldr r3, [r4] */
        { 0x8c, 0xe5823010 },  /* str r3, [r2, #16] */
        { 0x90, 0xe5983000 },  /* ldr r3, [r8] */
        { 0x94, 0xe5823014 },  /* str r3, [r2, #20] */
        { 0x98, 0xee0f5f70 },  /* mcr p15, 0, r5, c15, c0, 3 (back) */
        { 0x9c, 0xf57ff06f },  /* isb */
        { 0xa0, 0xe5943000 },  /* ldr r3, [r4] */
        { 0xa4, 0xe5823018 },  /* str r3, [r2, #24] */
        { 0xa8, 0xe5983000 },  /* ldr r3, [r8] */
        { 0xac, 0xe582301c },  /* str r3, [r2, #28] */
        { 0xb0, 0xe320f003 },  /* wfi */
        { 0xb4, 0xeafffffd },  /* b 0xb0 */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + code[i].o, code[i].w);
    }
    qtest_writel(qts, at + 0xd0, DDR_OUT + 32 * slot);
    qtest_writel(qts, at + 0xd4, vim);
    qtest_writel(qts, at + 0xd8, vim + 0x10000);   /* the RAT */
    qtest_writel(qts, at + 0xdc, moved);
}

static void test_vbusp_port_gate(void)
{
    static const struct {
        int core;
        uint32_t vim, moved;
    } t[] = {
        /* MCU R5FSS0 core 0: VBUSP 0x40000000 16 MB -> 0x50000000 */
        { 0, 0x40f80000, 0x5000001f },
        /* R5FSS0 core 0: VBUSP 0x0F800000 8 MB -> 0x0E800000 */
        { 2, 0x0ff80000, 0x0e80001d },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        const R5 *r = &r5s[t[i].core];

        prepare(qts, r, 0);
        put_vbusp_gate(qts, r->soc, i, t[i].vim, t[i].moved);
        g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        uint64_t o = DDR_OUT + 32 * i;

        g_assert_true(poll_word(qts, o + 28, RAT_PID_VAL));
        /* at reset */
        g_assert_cmphex(qtest_readl(qts, o), ==, VIM_PID_VAL);
        g_assert_cmphex(qtest_readl(qts, o + 4), ==, RAT_PID_VAL);
        /* port off: neither answers */
        g_assert_cmphex(qtest_readl(qts, o + 8), !=, VIM_PID_VAL);
        g_assert_cmphex(qtest_readl(qts, o + 12), !=, RAT_PID_VAL);
        /* port on, window elsewhere: neither answers */
        g_assert_cmphex(qtest_readl(qts, o + 16), !=, VIM_PID_VAL);
        g_assert_cmphex(qtest_readl(qts, o + 20), !=, RAT_PID_VAL);
        /* back at reset */
        g_assert_cmphex(qtest_readl(qts, o + 24), ==, VIM_PID_VAL);
    }
    qtest_quit(qts);
}

/*
 * The R5FSS CORE0/CORE1 ECC aggregators of all four clusters (sheets
 * 232/233; stubs, ti-k3-safety): REV 66A02A01h, NUM_RAMS 24h (CORE0) /
 * 23h (CORE1); VECTOR selects RAM 27, the VIM RAM (TRM Table 6-24), and
 * its wrapper registers hold what is written.
 */
static void test_r5_ecc_aggr(void)
{
    static const struct { uint64_t a; uint32_t n; } agg[] = {
        { 0x40080000, 0x24 }, { 0x02a68000, 0x24 }, { 0x02a69000, 0x24 },
        { 0x02a6b000, 0x24 }, { 0x400c0000, 0x23 }, { 0x05b10000, 0x23 },
        { 0x05b30000, 0x23 }, { 0x05b50000, 0x23 },
    };
    QTestState *qts = start_with("");

    for (int i = 0; i < ARRAY_SIZE(agg); i++) {
        g_assert_cmphex(qtest_readl(qts, agg[i].a), ==, 0x66a02a01);
        g_assert_cmphex(qtest_readl(qts, agg[i].a + 0x0c), ==, agg[i].n);
        qtest_writel(qts, agg[i].a + 0x08, 27);
        g_assert_cmphex(qtest_readl(qts, agg[i].a + 0x08) & 0x7ff, ==, 27);
    }
    qtest_quit(qts);
}

/*
 * R5FSS COMMON0 (sheet 231): EVNT_BUS at its four bases, REVID 0x60800103,
 * the registers' resets and access, the counters by ESM_SET/ESM_CLR
 * (TRM 6.3.2.12); DISABLE_CR COMBINE_TCM_LOCKSTEP_MODE 1 leaves a lockstep
 * core 0's ATCM at 32 KiB; the MAIN COMPARE_CFG (CCMR5) blocks answer.
 */
static void test_common0(void)
{
    static const uint64_t eb[] = {
        0x4072f000, 0x02a2d000, 0x02a2e000, 0x02a33000,
    };
    static const uint64_t ccm[] = { 0x05b00000, 0x05b20000, 0x05b40000 };
    QTestState *qts = start_with(",r5-lockstep=mcu");

    for (int i = 0; i < ARRAY_SIZE(eb); i++) {
        g_assert_cmphex(qtest_readl(qts, eb[i] + 0x40), ==, 0x60800103);
        for (int o = 0; o <= 0x24; o += 4) {
            g_assert_cmphex(qtest_readl(qts, eb[i] + o), ==, 0);
        }
    }
    /* ESM_SET sets, ESM_STATUS shows; the group's ESM_CLR bits clear it */
    qtest_writel(qts, eb[1] + 0x18, 0xf);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x14), ==, 0xf);
    qtest_writel(qts, eb[1] + 0x1c, 0x000000ff);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x14), ==, 0xe);
    qtest_writel(qts, eb[1] + 0x1c, 0xffffff00);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x14), ==, 0);
    /* mask: MASK_ESM_SET sets, MASK_ESM_CLR clears, both read it */
    qtest_writel(qts, eb[1] + 0x20, 0x5);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x24), ==, 0x5);
    qtest_writel(qts, eb[1] + 0x24, 0x1);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x20), ==, 0x4);
    /* read-only registers keep 0 */
    qtest_writel(qts, eb[1] + 0x04, 0xffffffff);
    qtest_writel(qts, eb[1] + 0x40, 0);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x40), ==, 0x60800103);
    /* DISABLE_CR: only bit 0 */
    qtest_writel(qts, eb[1] + 0x00, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, eb[1] + 0x00), ==, 1);

    /* MCU R5FSS0 in lockstep: ATCM window 64 KiB, 32 KiB with combine off */
    qtest_writel(qts, 0x41008000, 0x600d0001);
    g_assert_cmphex(qtest_readl(qts, 0x41008000), ==, 0x600d0001);
    qtest_writel(qts, eb[0], 1);
    g_assert_cmphex(qtest_readl(qts, 0x41008000), !=, 0x600d0001);
    qtest_writel(qts, eb[0], 0);
    g_assert_cmphex(qtest_readl(qts, 0x41008000), ==, 0x600d0001);

    for (int i = 0; i < ARRAY_SIZE(ccm); i++) {
        for (int o = 0; o <= 0x18; o += 4) {
            g_assert_cmphex(qtest_readl(qts, ccm[i] + o), ==, 0);
        }
        qtest_writel(qts, ccm[i] + 0x04, 0x6);      /* self-test key */
        g_assert_cmphex(qtest_readl(qts, ccm[i] + 0x04), ==, 0x6);
        g_assert_cmphex(qtest_readl(qts, ccm[i] + 0x00) & 0x100, ==, 0x100);
    }
    qtest_quit(qts);
}

static void test_tcm_alias(void)
{
    QTestState *qts = start();

    /* Powered first, as Linux loads: power-on zeroes the TCMs. */
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        prepare(qts, &r5s[i], 0);
    }
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        put_copy(qts, r5s[i].soc, i);
        qtest_writel(qts, r5s[i].soc + 0x10000, 0xc0de0000 | i);
        g_assert_cmphex(qtest_readl(qts, r5s[i].soc + 0x10000), ==,
                        0xc0de0000 | i);
    }
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        g_assert_true(set_ctrl(qts, r5s[i].proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        g_assert_true(poll_word(qts, DDR_OUT + 4 * i, 0xc0de0000 | i));
        g_assert_true(poll_wfi(qts, r5s[i].proc));
    }
    qtest_quit(qts);
}

/*
 * Each core's RAT logs its own source ID (TRM SPRUJ52E 5.5.30.2.1: MCU
 * R5FSS0 cores 2 and 3, R5FSS0 4 and 5, R5FSS1 6 and 7, R5FSS2 80 and
 * 81): on all eight cores a program in the ATCM makes RAT region 0 four
 * bytes at RS_B (identity), stores eight bytes there with STRD (a
 * boundary crossing, TRM 6.3.2.7.3) and copies EXCEPTION_LOGGING_HEADER0
 * (RAT + 0x824) to DDR: TYPE_F 4 (RAT) and SRC_ID [23:8].
 */
#define RS_B                0x80002000U

static void put_rat_srcid(QTestState *qts, uint64_t at, uint32_t rat,
                          int slot)
{
    static const uint32_t code[] = {
        0xe59f0030,         /* ldr r0, [pc, #48]  -> 0x38: the RAT */
        0xe59f1030,         /* ldr r1, [pc, #48]  -> 0x3c: RS_B */
        0xe59f2030,         /* ldr r2, [pc, #48]  -> 0x40: the slot */
        0xe5801024,         /* str r1, [r0, #0x24]  region 0 BASE */
        0xe5801028,         /* str r1, [r0, #0x28]  TRANS_L */
        0xe3a03000,         /* mov r3, #0 */
        0xe580302c,         /* str r3, [r0, #0x2c]  TRANS_U */
        0xe59f3020,         /* ldr r3, [pc, #32]  -> 0x44 */
        0xe5803020,         /* str r3, [r0, #0x20]  CTRL: EN, 4 bytes */
        0xe1c160f0,         /* strd r6, r7, [r1]  crossing */
        0xe5903824,         /* ldr r3, [r0, #0x824]  HEADER0 */
        0xe5823000,         /* str r3, [r2] */
        0xe320f003,         /* wfi */
        0xeafffffd,         /* b 0x30 */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x38, rat);
    qtest_writel(qts, at + 0x3c, RS_B);
    qtest_writel(qts, at + 0x40, DDR_OUT + 4 * slot);
    qtest_writel(qts, at + 0x44, 0x80000002);
}

static void test_rat_srcid(void)
{
    static const uint16_t src_id[] = { 2, 3, 4, 5, 6, 7, 80, 81 };
    QTestState *qts = start();

    /* Powered first, as test_tcm_alias: power-on zeroes the TCMs. */
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        prepare(qts, &r5s[i], 0);
    }
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        put_rat_srcid(qts, r5s[i].soc, i < 2 ? 0x40f90000 : 0x0ff90000, i);
    }
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        g_assert_true(set_ctrl(qts, r5s[i].proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        uint32_t h = 0;

        for (int t = 0; t < 500 && !h; t++) {
            h = qtest_readl(qts, DDR_OUT + 4 * i);
            if (!h) {
                g_usleep(10 * 1000);
            }
        }
        g_test_message("core %d HEADER0 0x%08x", i, h);
        g_assert_cmphex(h >> 24, ==, 4);
        g_assert_cmpuint((h >> 8) & 0xffff, ==, src_id[i]);
    }
    qtest_quit(qts);
}

static uint32_t get_config(QTestState *qts, uint8_t id)
{
    Msg m = msg(GET_STATUS);
    Msg r;

    m.b[8] = id;
    g_assert_true(sci_send(qts, &m, &r));
    return ldl_le_p(&r.b[17]);
}

/*
 * Lockstep of MCU R5FSS0: permitted and on from reset
 * (the eFuse, r5-lockstep=mcu, not the default), shown in TISCI and CLSTR0_CFG; LOCKSTEP
 * only on core 0; Linux's lockstep order (core 1 powered first); core 0
 * reads ATCM and BTCM above 32 KiB (CPU1's TCMs stacked on), core 1 never
 * runs. Then MAIN R5FSS0, split-only by default, and CLSTR0_CFG writes.
 */
static void test_lockstep(void)
{
    static const uint32_t code[] = {
        0xe59f0018,         /* ldr r0, [pc, #24]  -> 0x20 */
        0xe5901000,         /* ldr r1, [r0] */
        0xe59f0014,         /* ldr r0, [pc, #20]  -> 0x24 */
        0xe5902000,         /* ldr r2, [r0] */
        0xe59f0010,         /* ldr r0, [pc, #16]  -> 0x28 */
        0xe8800006,         /* stm r0, {r1, r2} */
        0xe320f003,         /* wfi */
        0xeafffffd,         /* b 0x18 */
        0x00008000,         /* ATCM + 32 KiB */
        0x41018000,         /* BTCM + 32 KiB */
        (uint32_t)DDR_OUT,
    };
    QTestState *qts = start_with(",r5-lockstep=mcu");
    const R5 *c0 = &r5s[0], *c1 = &r5s[1];

    g_assert_cmphex(get_status(qts, 0x01, NULL) & ST_LOCKSTEP_PERMITTED, ==,
                    ST_LOCKSTEP_PERMITTED);
    g_assert_cmphex(get_status(qts, 0x02, NULL) & ST_LOCKSTEP_PERMITTED, ==,
                    ST_LOCKSTEP_PERMITTED);
    g_assert_cmphex(get_config(qts, 0x01) & R5_CFG_LOCKSTEP, ==,
                    R5_CFG_LOCKSTEP);
    g_assert_cmphex(get_config(qts, 0x02) & R5_CFG_LOCKSTEP, ==,
                    R5_CFG_LOCKSTEP);
    g_assert_cmphex(qtest_readl(qts, MCU_CLSTR0_CFG), ==, 0x9);
    g_assert_cmphex(get_status(qts, 0x06, NULL) & ST_LOCKSTEP_PERMITTED, ==,
                    0);
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(0)), ==, 0);
    qtest_writel(qts, MAIN_CLSTR0_CFG(0), 0x1);
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(0)), ==, 0);

    for (int i = 0; i < 2; i++) {
        g_assert_true(proc_msg(qts, PROC_REQUEST, r5s[i].proc));
        g_assert_true(set_ctrl(qts, r5s[i].proc, R5_CTRL_HALT, 0));
    }
    g_assert_false(set_config_flags(qts, c1->proc, 0, R5_CFG,
                                    R5_CFG_LOCKSTEP));
    g_assert_true(set_config_flags(qts, c1->proc, 0, R5_CFG, 0));
    g_assert_true(set_config_flags(qts, c0->proc, 0, R5_CFG, 0));
    g_assert_true(set_config_flags(qts, c0->proc, 0, R5_CFG_LOCKSTEP, 0));
    g_assert_true(set_device(qts, c1->dev, DEV_ON));
    g_assert_true(set_device(qts, c0->dev, DEV_ON));
    g_assert_true(set_resets(qts, c1->dev, 0));
    g_assert_true(set_resets(qts, c0->dev, 0));
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, c0->soc + 4 * i, code[i]);
    }
    qtest_writel(qts, c0->soc + 0x8000, 0xa7c40000);
    qtest_writel(qts, c0->soc + 0x18000, 0xb7c40000);
    g_assert_cmphex(qtest_readl(qts, c0->soc + 0xfffc), ==, 0);
    put_mark(qts, c1->soc, 2, 0xbad1);
    g_assert_true(set_ctrl(qts, c1->proc, 0, R5_CTRL_HALT));
    g_assert_true(set_ctrl(qts, c0->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT, 0xa7c40000));
    g_assert_true(poll_word(qts, DDR_OUT + 4, 0xb7c40000));
    g_assert_true(poll_wfi(qts, c0->proc));
    g_usleep(100 * 1000);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 8), ==, 0);

    /* CLSTR0_CFG: LOCKSTEP R/W with LOCKSTEP_EN, the rest stored. */
    qtest_writel(qts, MCU_CLSTR0_CFG, 0x10);
    g_assert_cmphex(qtest_readl(qts, MCU_CLSTR0_CFG), ==, 0x18);
    g_assert_cmphex(get_config(qts, 0x01) & R5_CFG_LOCKSTEP, ==, 0);
    qtest_quit(qts);
}

/*
 * The CCMR5 self test of MCU R5FSS0 while the cluster runs in lockstep
 * (TRM 6.3.2.5.1.3: during the self test both CPUs keep executing
 * normally, the compare checking nothing): core 0 counts in a loop into
 * DDR; the self-test key 6h in CCMKEYR1 (0x400F0004) leaves the count
 * advancing, STC1 set, and CMPE1 and the compare error (MCU_ESM0 event
 * 97, raw status bit 1 at 0x40800460) clear; back to compare mode (key
 * 0) the core still runs. The model's self test takes no time.
 */
#define MCU_CCM_SR1         0x400f0000ULL
#define MCU_CCM_KEYR1       0x400f0004ULL
#define MCU_ESM0_RAW3       0x40800460ULL

static void count_moves(QTestState *qts)
{
    uint32_t a = qtest_readl(qts, DDR_OUT), b = a;

    for (int i = 0; i < 500 && b == a; i++) {
        g_usleep(10 * 1000);
        b = qtest_readl(qts, DDR_OUT);
    }
    g_assert_cmphex(b, !=, a);
}

static void test_lockstep_ccm_selftest(void)
{
    static const uint32_t code[] = {
        0xe59f000c,         /* ldr r0, [pc, #12]  -> 0x14 */
        0xe3a01000,         /* mov r1, #0 */
        0xe2811001,         /* add r1, r1, #1 */
        0xe5801000,         /* str r1, [r0] */
        0xeafffffc,         /* b 0x08 */
        (uint32_t)DDR_OUT,
    };
    QTestState *qts = start_with(",r5-lockstep=mcu");
    const R5 *c0 = &r5s[0], *c1 = &r5s[1];

    for (int i = 0; i < 2; i++) {
        g_assert_true(proc_msg(qts, PROC_REQUEST, r5s[i].proc));
        g_assert_true(set_ctrl(qts, r5s[i].proc, R5_CTRL_HALT, 0));
    }
    g_assert_true(set_config_flags(qts, c1->proc, 0, R5_CFG, 0));
    g_assert_true(set_config_flags(qts, c0->proc, 0, R5_CFG, 0));
    g_assert_true(set_device(qts, c1->dev, DEV_ON));
    g_assert_true(set_device(qts, c0->dev, DEV_ON));
    g_assert_true(set_resets(qts, c1->dev, 0));
    g_assert_true(set_resets(qts, c0->dev, 0));
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, c0->soc + 4 * i, code[i]);
    }
    g_assert_cmphex(qtest_readl(qts, MCU_CCM_SR1) & 0x10103, ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW3) & 0x2, ==, 0);
    g_assert_true(set_ctrl(qts, c1->proc, 0, R5_CTRL_HALT));
    g_assert_true(set_ctrl(qts, c0->proc, 0, R5_CTRL_HALT));
    count_moves(qts);

    qtest_writel(qts, MCU_CCM_KEYR1, 0x6);                  /* self test */
    g_assert_cmphex(qtest_readl(qts, MCU_CCM_KEYR1), ==, 0x6);
    count_moves(qts);
    /* STC1 set, STE1, STET1 and CMPE1 clear; no compare error */
    g_assert_cmphex(qtest_readl(qts, MCU_CCM_SR1) & 0x10103, ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW3) & 0x2, ==, 0);
    count_moves(qts);

    qtest_writel(qts, MCU_CCM_KEYR1, 0x0);                  /* compare */
    count_moves(qts);
    g_assert_cmphex(qtest_readl(qts, MCU_CCM_SR1) & 0x10003, ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW3) & 0x2, ==, 0);
    qtest_quit(qts);
}

/*
 * r5-lockstep=main1: only MAIN R5FSS1 is lockstep-capable. Then the
 * default, every cluster split-only (TI's EVM and SK dtbs: cluster-mode 0),
 * on the EVM and the SK-AM69.
 */
static void test_lockstep_main(void)
{
    static const char *const machines[] = { "j784s4-evm", "am69-sk" };
    QTestState *qts = qtest_init("-machine j784s4-evm,r5-lockstep=main1 "
                                 "-accel tcg -S");

    g_assert_cmphex(qtest_readl(qts, MCU_CLSTR0_CFG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(1)), ==, 0x9);
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(2)), ==, 0);
    qtest_quit(qts);

    for (int m = 0; m < ARRAY_SIZE(machines); m++) {
        qts = qtest_initf("-machine %s -accel tcg -S", machines[m]);
        g_assert_cmphex(qtest_readl(qts, MCU_CLSTR0_CFG), ==, 0);
        for (int c = 0; c < 3; c++) {
            g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(c)), ==, 0);
        }
        qtest_quit(qts);
    }
}

static void test_start_stop(void)
{
    QTestState *qts = start();
    const R5 *r = &r5s[2];          /* MAIN R5FSS0 core 0 */
    uint32_t bv;

    /* Halted: on and out of reset, nothing runs. */
    prepare(qts, r, 0);
    put_mark(qts, r->soc, 0, 0x1234);
    put_mark(qts, r->soc + 0x100, 1, 0x5678);
    put_mark(qts, r->soc + 0x200, 2, 0x9abc);
    g_usleep(100 * 1000);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT), ==, 0);

    /* Released: the marker, then WFI. */
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT, 0x1234));
    g_assert_true(poll_wfi(qts, r->proc));

    /*
     * Halted, new code and a new boot vector: nothing until released,
     * then it starts at 0 again, in the ATCM (the vector is read back,
     * but a TCM at 0 holds the exception vectors, TRM SPRUJ52E 6.3.2.9).
     */
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    put_mark(qts, r->soc, 1, 0x5678);
    g_assert_true(set_config(qts, r->proc, 0x100));
    g_usleep(100 * 1000);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 4), ==, 0);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT + 4, 0x5678));
    get_status(qts, r->proc, &bv);
    g_assert_cmphex(bv, ==, 0x100);

    /* The local reset stops it; deasserted, it starts at 0 again. */
    g_assert_true(set_resets(qts, r->dev, 1));
    put_mark(qts, r->soc, 2, 0x9abc);
    g_assert_true(set_config(qts, r->proc, 0x200));
    g_usleep(100 * 1000);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 8), ==, 0);
    g_assert_true(set_resets(qts, r->dev, 0));
    g_assert_true(poll_word(qts, DDR_OUT + 8, 0x9abc));

    /* The put stops it; ON again restarts it at vector 0. */
    g_assert_true(set_device(qts, r->dev, DEV_AUTO_OFF));
    qtest_writel(qts, DDR_OUT, 0);
    g_usleep(100 * 1000);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT), ==, 0);
    put_mark(qts, r->soc, 0, 0x1234);
    g_assert_true(set_config_flags(qts, r->proc, 0, R5_MEM_INIT_DIS, 0));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(poll_word(qts, DDR_OUT, 0x1234));

    /*
     * Powered on again, its TCMs read 0 (the ECC auto-initialisation);
     * with MEM_INIT_DIS set they keep their contents.
     */
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_device(qts, r->dev, DEV_AUTO_OFF));
    qtest_writel(qts, r->soc + 0x10000, 0xb7c0b7c0);
    g_assert_true(set_config_flags(qts, r->proc, 0, 0, R5_MEM_INIT_DIS));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    for (int i = 0; i < 0x8000; i += 0x1000) {
        g_assert_cmphex(qtest_readl(qts, r->soc + i), ==, 0);
        g_assert_cmphex(qtest_readl(qts, r->soc + 0x10000 + i), ==, 0);
    }
    put_mark(qts, r->soc, 0, 0x4321);
    qtest_writel(qts, r->soc + 0x10000, 0xb7c0b7c0);
    g_assert_true(set_device(qts, r->dev, DEV_AUTO_OFF));
    g_assert_true(set_config_flags(qts, r->proc, 0, R5_MEM_INIT_DIS, 0));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_cmphex(qtest_readl(qts, r->soc + 0x10000), ==, 0xb7c0b7c0);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT, 0x4321));

    /* Its sibling, core 1, never ran: its marker slot is still 0. */
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 12), ==, 0);
    g_assert_true(proc_msg(qts, PROC_RELEASE, r->proc));
    qtest_quit(qts);
}

/*
 * A MAIN R5F powered through PSC0's registers, as TI's PDK SBL does with
 * its own PM code (sbl_boot_test_all_cores): TISCI PROC_REQUEST, SET_CTRL
 * CORE_HALT and SET_CONFIG to TIFS, the device on by PSC0 LPSC 93 (domain
 * 24, TRM SPRUJ52E Table 5-11) with no SET_DEVICE, then CORE_HALT
 * cleared: the core runs. The LPSC leaving Enable powers it off (status
 * WFI without CLK_GATED); Enable again zeroes its TCMs (MEM_INIT_DIS
 * clear) and it starts at 0 again.
 */
#define PSC0_PTCMD          0x00400120ULL
#define PSC0_PDCTL(d)       (0x00400300ULL + 4 * (d))
#define PSC0_MDSTAT(m)      (0x00400800ULL + 4 * (m))
#define PSC0_MDCTL(m)       (0x00400a00ULL + 4 * (m))
#define PD_R5FSS0           24
#define LPSC_R5FSS0_CORE0   93
#define ST_CLK_GATED        0x04

static void psc0_lpsc(QTestState *qts, unsigned lpsc, unsigned pd,
                      uint32_t next)
{
    qtest_writel(qts, PSC0_PDCTL(pd), qtest_readl(qts, PSC0_PDCTL(pd)) | 1);
    qtest_writel(qts, PSC0_MDCTL(lpsc),
                 (qtest_readl(qts, PSC0_MDCTL(lpsc)) & ~0x1fu) | next);
    qtest_writel(qts, PSC0_PTCMD, 1u << pd);
    g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(lpsc)) & 0x1f, ==, next);
}

static bool poll_status(QTestState *qts, uint8_t id, uint32_t mask,
                        uint32_t val)
{
    for (int i = 0; i < 500; i++) {
        if ((get_status(qts, id, NULL) & mask) == val) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static void test_psc_register_power(void)
{
    QTestState *qts = start();
    const R5 *r = &r5s[2];          /* MAIN R5FSS0 core 0, device 339 */

    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config_flags(qts, r->proc, 0, R5_CFG, 0));
    qtest_writel(qts, r->soc, 0xb7c0b7c0);
    psc0_lpsc(qts, LPSC_R5FSS0_CORE0, PD_R5FSS0, 3);
    /* powered on: the TCMs were zeroed; halted, nothing runs */
    g_assert_cmphex(qtest_readl(qts, r->soc), ==, 0);
    put_mark(qts, r->soc, 0, 0x1234);
    g_usleep(100 * 1000);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT), ==, 0);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT, 0x1234));
    g_assert_true(poll_status(qts, r->proc, ST_WFI | ST_CLK_GATED,
                              ST_WFI | ST_CLK_GATED));

    /*
     * TISCI SET_DEVICE ON with the LPSC already in Enable: no power-on
     * edge, so the TCMs keep the code
     */
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_cmphex(qtest_readl(qts, r->soc + 0x18), ==, 0x1234);

    /* SwRstDisable: off (WFI, the clock not merely gated) */
    psc0_lpsc(qts, LPSC_R5FSS0_CORE0, PD_R5FSS0, 0);
    g_assert_true(poll_status(qts, r->proc, ST_WFI | ST_CLK_GATED, ST_WFI));

    /* halted, on again: TCMs zeroed, the new code runs from 0 */
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    psc0_lpsc(qts, LPSC_R5FSS0_CORE0, PD_R5FSS0, 3);
    g_assert_cmphex(qtest_readl(qts, r->soc + 0x14), ==, 0);
    put_mark(qts, r->soc, 1, 0x5678);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT + 4, 0x5678));

    /* its sibling, core 1 (LPSC 94), stays off */
    g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(LPSC_R5FSS0_CORE0 + 1)) &
                    0x1f, ==, 0);
    g_assert_cmphex(get_status(qts, r5s[3].proc, NULL) &
                    (ST_WFI | ST_CLK_GATED), ==, ST_WFI);
    g_assert_true(proc_msg(qts, PROC_RELEASE, r->proc));
    qtest_quit(qts);
}

/*
 * The exception vector bootstrap (TRM SPRUJ52E 6.3.2.9, 6.3.2.11 first
 * method) and the SEC_MMR registers behind TISCI (workbook sheets 238,
 * 239): reset values; with no TCM at 0 the core's reset vector comes from
 * the 32 bytes at the boot vector (here in MSMC RAM: with the MPU off an
 * R5F executes only below 0x80000000, ARM DDI 0460D Table 7-1); R5_RESET
 * and R5_LPSC only for the MCU R5F.
 */
#define SECMMR_MAIN(c)      (0x45a40000ULL + 0x1000 * (c))
#define SECMMR_MCU          0x45a50000ULL
#define SECMMR_DBG_MAIN(c)  (0x45944000ULL + 0x1000 * (c))
#define SECMMR_DBG_MCU      0x45950000ULL
#define BOOTVEC_RAM         0x70010000U

static void test_bootvec_remap(void)
{
    QTestState *qts = start();
    const R5 *r = &r5s[2];          /* MAIN R5FSS0 core 0 */
    uint32_t bv;

    /* reset values, as registers and as GET_STATUS gives them */
    g_assert_cmphex(qtest_readl(qts, SECMMR_MCU), ==, 0x61800213);
    g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(0)), ==, 0x61800214);
    g_assert_cmphex(qtest_readl(qts, SECMMR_MCU + 0x190), ==, 0x41800000);
    for (int c = 0; c < 3; c++) {
        g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(c) + 0x20), ==, 0x2ff10);
        for (int k = 0; k < 2; k++) {
            uint64_t core = SECMMR_MAIN(c) + 0x100 + 0x80 * k;

            g_assert_cmphex(qtest_readl(qts, core), ==, 0x880);
            g_assert_cmphex(qtest_readl(qts, core + 0x10), ==, 0x200);
            g_assert_cmphex(qtest_readl(qts, core + 0x14), ==, 0);
            g_assert_cmphex(qtest_readl(qts, core + 0x20), ==, 1);
            g_assert_cmphex(qtest_readl(qts, SECMMR_DBG_MAIN(c) + 0x40 * k),
                            ==, 0xaa00);
        }
    }
    g_assert_cmphex(qtest_readl(qts, SECMMR_DBG_MCU + 0x40), ==, 0xaa00);
    get_status(qts, r->proc, &bv);
    g_assert_cmphex(bv, ==, 0x200);
    g_assert_cmphex(get_config(qts, r->proc), ==, 0x1803);

    /* no TCM enabled, the vectors and the code in MSMC RAM */
    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config_flags(qts, r->proc, BOOTVEC_RAM, 0, 0x3000));
    g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(0) + 0x100), ==, 0x800);
    g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(0) + 0x110), ==,
                    BOOTVEC_RAM);
    qtest_writel(qts, BOOTVEC_RAM, 0xe51ff004);     /* ldr pc, [pc, #-4] */
    qtest_writel(qts, BOOTVEC_RAM + 4, BOOTVEC_RAM + 0x40);
    put_mark(qts, BOOTVEC_RAM + 0x40, 0, 0xb007);
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(set_resets(qts, r->dev, 0));
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(0) + 0x120), ==, 0);
    g_assert_true(poll_word(qts, DDR_OUT, 0xb007));
    g_assert_true(poll_wfi(qts, r->proc));
    /*
     * WFI with CLK_GATED: status, and PMSTAT (WFI bit 0 low in WFI, WFE
     * bit 1 high, CLK_GATE bit 3; sheet 239)
     */
    g_assert_cmphex(get_status(qts, r->proc, NULL) & 0x7, ==, 0x6);
    g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(0) + 0x130), ==, 0xa);

    /* GEN_IGN_BOOTVECTOR keeps the vector; a write of BOOTVECT_LO moves it */
    g_assert_true(set_config_flags(qts, r->proc, 0x12345680, 0, 1U << 28));
    get_status(qts, r->proc, &bv);
    g_assert_cmphex(bv, ==, BOOTVEC_RAM);
    qtest_writel(qts, SECMMR_MAIN(0) + 0x110, 0x700200ff);
    get_status(qts, r->proc, &bv);
    g_assert_cmphex(bv, ==, 0x70020080);

    /* R5_RESET, R5_LPSC: not for a MAIN R5F (ACK, no effect) */
    g_assert_true(set_ctrl(qts, r->proc, 0x4, 0x2));
    g_assert_true(poll_wfi(qts, r->proc));
    g_assert_cmphex(get_status(qts, r->proc, NULL) & 0x7, ==, 0x6);
    qtest_quit(qts);
}

/*
 * SEC_MMR0 (sheet 239) CLSTR0_CFG of MAIN R5FSS0: RSVD (31:5), TEINIT (1)
 * and DBG_NO_CLKSTOP (2) R/W, LOCKSTEP_EN (3) R (0: no lockstep here).
 * TEINIT 1: "Exception handling state at reset: 1 - Thumb mode", so the
 * reset vector's code at the boot vector runs as Thumb (no TCM at 0:
 * the vectors are the 32 bytes at the boot vector, as bootvec-remap);
 * DBG_NO_CLKSTOP 1: "CPU clocks not stopped in standby mode", so in WFI
 * PMSTAT reads WFI (bit 0) low, WFE (bit 1) high and CLK_GATE (bit 3) 0,
 * and GET_STATUS shows WFI without CLK_GATED.
 */
#define TEINIT_BV           0x70040000U

static void test_secmmr_teinit_noclkstop(void)
{
    QTestState *qts = start();
    const R5 *r = &r5s[2];          /* MAIN R5FSS0 core 0 */

    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(0)), ==, 0);
    qtest_writel(qts, MAIN_CLSTR0_CFG(0), 0xffffffe6);
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(0)), ==, 0xffffffe6);
    qtest_writel(qts, MAIN_CLSTR0_CFG(0), 0x6);     /* TEINIT, NO_CLKSTOP */
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(0)), ==, 0x6);

    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config_flags(qts, r->proc, TEINIT_BV, 0, 0x3000));
    g_assert_cmphex(qtest_readl(qts, MAIN_CLSTR0_CFG(0)), ==, 0x6);
    /*
     * Thumb at the reset vector: ldr r0, [pc, #8] (-> 0x0c); ldr r1,
     * [pc, #12] (-> 0x10); str r1, [r0]; wfi; b 0x06; nop
     */
    qtest_writel(qts, TEINIT_BV + 0x00, 0x49034802);
    qtest_writel(qts, TEINIT_BV + 0x04, 0xbf306001);
    qtest_writel(qts, TEINIT_BV + 0x08, 0xbf00e7fd);
    qtest_writel(qts, TEINIT_BV + 0x0c, DDR_OUT + 4 * 5);
    qtest_writel(qts, TEINIT_BV + 0x10, 0x7e57);
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(set_resets(qts, r->dev, 0));
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT + 4 * 5, 0x7e57));
    g_assert_true(poll_wfi(qts, r->proc));
    g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(0) + 0x130), ==, 0x2);
    g_assert_cmphex(get_status(qts, r->proc, NULL) & 0x7, ==, ST_WFI);
    /* DBG_NO_CLKSTOP 0 again: the clock stops in WFI */
    qtest_writel(qts, MAIN_CLSTR0_CFG(0), 0x2);
    g_assert_cmphex(qtest_readl(qts, SECMMR_MAIN(0) + 0x130), ==, 0xa);
    g_assert_cmphex(get_status(qts, r->proc, NULL) & 0x7, ==, 0x6);
    g_assert_true(proc_msg(qts, PROC_RELEASE, r->proc));
    qtest_quit(qts);
}

/*
 * SEC_MMR0 (sheet 239) COREm_DBG_CFG and COREm_PMSTAT as the core sees
 * them. DBG_CFG drives DBGENm (15:12) and NIDENm (11:8), enabled only at
 * 4'hA: ARM DDI 0460D Table 12-9 (DBGDSCR SPIDdis 16 = !DBGEN, SPNIDdis
 * 17 = !(DBGEN || NIDEN), MDBGen reads 0 while DBGEN is LOW), Table
 * 12-41 (DBGEN LOW: debug events ignored) and p. 6-6 (PMU event
 * counters count only with non-invasive debug enabled). PMSTAT: WFI and
 * WFE read 0 while the core is in that state, CLK_GATE 1 while its clock
 * is stopped; reset (core off) 0.
 *
 * The code, at BV + 0x40 (vectors in the 32 bytes at BV): [DDR_OUT] =
 * DBGDSCRint; PMU counter 0 on SW_INCR, one PMSWINC, [+4] = PMXEVCNTR;
 * MDBGen written through DBGDSCRext, [+8] = DBGDSCRint, [+20] =
 * DBGDSCRext (SPIDdis/SPNIDdis read-only in both views, MDBGen as
 * written); breakpoint 0 on the next instruction: [+12] = 1 if it runs
 * on, 2 from the prefetch abort; [+16] = 0xd0e; then @fin (WFI, WFE or
 * NOP) in a loop.
 */
#define DBG_BV              0x70030000U
#define DBG_CODE            (DBG_BV + 0x40)
#define DBG_FIN             (DBG_CODE + 0x6c)
#define A32_NOP             0xe320f000
#define A32_WFE             0xe320f002
#define A32_WFI             0xe320f003

static void put_dbg_code(QTestState *qts)
{
    static const uint32_t vec[] = {
        0xe51ff004, DBG_CODE,               /* reset: ldr pc, [pc, #-4] */
        0xeafffffe,                         /* svc: b . */
        0xe51ff004, DBG_CODE + 0x74,        /* prefetch abort -> pabt */
        0xeafffffe, 0xeafffffe, 0xeafffffe,
    };
    static const uint32_t code[] = {
        0xe59f0078,         /* ldr r0, =DDR_OUT */
        0xee102e11,         /* mrc p14, 0, r2, c0, c1, 0  DBGDSCRint */
        0xe5802000,         /* str r2, [r0] */
        0xe3a01001,         /* mov r1, #1 */
        0xee091f1c,         /* mcr p15, 0, r1, c9, c12, 0  PMCR.E */
        0xee091f3c,         /* mcr p15, 0, r1, c9, c12, 1  PMCNTENSET */
        0xe3a03000,         /* mov r3, #0 */
        0xee093fbc,         /* mcr p15, 0, r3, c9, c12, 5  PMSELR */
        0xee093f3d,         /* mcr p15, 0, r3, c9, c13, 1  SW_INCR */
        0xee091f9c,         /* mcr p15, 0, r1, c9, c12, 4  PMSWINC */
        0xee192f5d,         /* mrc p15, 0, r2, c9, c13, 2  PMXEVCNTR */
        0xe5802004,         /* str r2, [r0, #4] */
        0xe3a02902,         /* mov r2, #0x8000  MDBGen */
        0xee002e52,         /* mcr p14, 0, r2, c0, c2, 2  DBGDSCRext */
        0xee102e11,         /* mrc p14, 0, r2, c0, c1, 0 */
        0xe5802008,         /* str r2, [r0, #8] */
        0xee102e52,         /* mrc p14, 0, r2, c0, c2, 2  DBGDSCRext */
        0xe5802014,         /* str r2, [r0, #20] */
        0xe28f200c,         /* adr r2, bp */
        0xee002e90,         /* mcr p14, 0, r2, c0, c0, 4  DBGBVR0 */
        0xe59f202c,         /* ldr r2, =0x1e7  E, PMC 11, BAS 1111 */
        0xee002eb0,         /* mcr p14, 0, r2, c0, c0, 5  DBGBCR0 */
        0xf57ff06f,         /* isb */
        0xe3a02001,         /* bp: mov r2, #1 */
        0xe580200c,         /* str r2, [r0, #12] */
        0xe59f201c,         /* done: ldr r2, =0xd0e */
        0xe5802010,         /* str r2, [r0, #16] */
        A32_NOP,            /* fin: (patched) */
        0xeafffffd,         /* b fin */
        0xe3a02002,         /* pabt: mov r2, #2 */
        0xe580200c,         /* str r2, [r0, #12] */
        0xeafffff8,         /* b done */
        (uint32_t)DDR_OUT, 0x1e7, 0xd0e,
    };

    for (int i = 0; i < ARRAY_SIZE(vec); i++) {
        qtest_writel(qts, DBG_BV + 4 * i, vec[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, DBG_CODE + 4 * i, code[i]);
    }
}

/* Halt the core, set DBG_CFG and the end instruction, start it afresh. */
static void dbg_run(QTestState *qts, const R5 *r, uint64_t dbg_cfg,
                    uint32_t cfg, uint32_t fin)
{
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    qtest_writel(qts, dbg_cfg, cfg);
    g_assert_cmphex(qtest_readl(qts, dbg_cfg), ==, cfg & 0xff00);
    qtest_writel(qts, DBG_FIN, fin);
    for (int i = 0; i < 6; i++) {
        qtest_writel(qts, DDR_OUT + 4 * i, 0);
    }
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT + 16, 0xd0e));
}

static void secmmr_dbg_pmstat(int ri, uint64_t blk, uint64_t dbg, int k)
{
    static const struct {
        uint32_t cfg;       /* DBG_CFG written */
        uint32_t dscr;      /* DBGDSCRint at start */
        uint32_t cnt;       /* PMU counter 0 after one SW_INCR */
        uint32_t dscr_mdbg; /* DBGDSCRint after MDBGen written */
        uint32_t bp;        /* 1 ran on, 2 breakpoint taken */
        uint32_t ext;       /* DBGDSCRext after MDBGen written */
    } c[] = {
        { 0xaa00, 0x00000, 1, 0x08000, 2, 0x08000 }, /* reset: both on */
        { 0x0a00, 0x10000, 1, 0x10000, 1, 0x18000 }, /* NIDEN only */
        { 0x0000, 0x30000, 0, 0x30000, 1, 0x38000 }, /* both disabled */
        { 0x5a00, 0x10000, 1, 0x10000, 1, 0x18000 }, /* DBGEN 5h: not Ah */
        { 0xa500, 0x00000, 1, 0x08000, 2, 0x08000 }, /* DBGEN only */
        { 0xbbff, 0x30000, 0, 0x30000, 1, 0x38000 }, /* neither; 7:0 RAZ */
    };
    QTestState *qts = start();
    const R5 *r = &r5s[ri];
    uint64_t pmstat = blk + 0x130 + 0x80 * k;
    uint64_t clstr_cfg = blk + 0x40;

    dbg += 0x40 * k;
    /* reset: DBG_CFG AA00h, PMSTAT 0 (core off) */
    g_assert_cmphex(qtest_readl(qts, dbg), ==, 0xaa00);
    g_assert_cmphex(qtest_readl(qts, pmstat), ==, 0);
    /* CLSTRn_PMCTRL / PMSTAT: "Not used for Pulsar", read 0, writes lost */
    qtest_writel(qts, blk + 0x80, 0xffffffff);
    qtest_writel(qts, blk + 0x90, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, blk + 0x80), ==, 0);
    g_assert_cmphex(qtest_readl(qts, blk + 0x90), ==, 0);

    put_dbg_code(qts);
    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config_flags(qts, r->proc, DBG_BV, 0, 0x3000));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(set_resets(qts, r->dev, 0));
    /* powered but held by CORE_HALT: stopped as before, the reset 0 */
    g_assert_cmphex(qtest_readl(qts, pmstat), ==, 0);

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        dbg_run(qts, r, dbg, c[i].cfg, A32_NOP);
        g_assert_cmphex(qtest_readl(qts, DDR_OUT), ==, c[i].dscr);
        g_assert_cmphex(qtest_readl(qts, DDR_OUT + 4), ==, c[i].cnt);
        g_assert_cmphex(qtest_readl(qts, DDR_OUT + 8), ==, c[i].dscr_mdbg);
        g_assert_cmphex(qtest_readl(qts, DDR_OUT + 12), ==, c[i].bp);
        g_assert_cmphex(qtest_readl(qts, DDR_OUT + 20), ==, c[i].ext);
        /* running: neither WFI nor WFE (both high), clock running */
        g_assert_cmphex(qtest_readl(qts, pmstat), ==, 0x3);
        /* TISCI GET_CONFIG's DBG_EN (bit 0), DBG_NIDEN (bit 1) */
        g_assert_cmphex(get_config(qts, r->proc) & 0x3, ==,
                        ((c[i].cfg >> 12) == 0xa ? 1 : 0) |
                        (((c[i].cfg >> 8) & 0xf) == 0xa ? 2 : 0));
    }

    /* TISCI SET_CONFIG clears DBG_EN: DBG_CFG DBGEN 0, the core sees it */
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    qtest_writel(qts, dbg, 0xaa00);
    g_assert_true(set_config_flags(qts, r->proc, DBG_BV, 0, 0x1));
    g_assert_cmphex(qtest_readl(qts, dbg), ==, 0x0a00);
    qtest_writel(qts, DDR_OUT + 16, 0);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(poll_word(qts, DDR_OUT + 16, 0xd0e));
    g_assert_cmphex(qtest_readl(qts, DDR_OUT), ==, 0x10000);
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 12), ==, 1);

    /* WFI: WFI bit low, CLK_GATE while DBG_NO_CLKSTOP is 0 */
    dbg_run(qts, r, dbg, 0xaa00, A32_WFI);
    g_assert_true(poll_word(qts, pmstat, 0xa));
    g_assert_cmphex(get_status(qts, r->proc, NULL) & 0x7, ==, 0x6);
    qtest_writel(qts, clstr_cfg, qtest_readl(qts, clstr_cfg) | 0x4);
    g_assert_cmphex(qtest_readl(qts, pmstat), ==, 0x2);
    qtest_writel(qts, clstr_cfg, qtest_readl(qts, clstr_cfg) & ~0x4);

    /* WFE: WFE bit low, CLK_GATE; TISCI status WFE (bit 0) */
    dbg_run(qts, r, dbg, 0xaa00, A32_WFE);
    g_assert_true(poll_word(qts, pmstat, 0x9));
    g_assert_cmphex(get_status(qts, r->proc, NULL) & 0x7, ==, 0x5);

    /* off again: the reset value */
    g_assert_true(set_device(qts, r->dev, DEV_AUTO_OFF));
    g_assert_true(poll_word(qts, pmstat, 0));
    qtest_quit(qts);
}

static void test_secmmr_dbg_pmstat(void)
{
    secmmr_dbg_pmstat(4, SECMMR_MAIN(1), SECMMR_DBG_MAIN(1), 0);
}

static void test_secmmr_dbg_pmstat_mcu(void)
{
    secmmr_dbg_pmstat(1, SECMMR_MCU, SECMMR_DBG_MCU, 1);
}

/*
 * R5F debug resources (TRM 13.5.1: eight hardware breakpoints, six
 * watchpoints), in monitor mode (DBGDSCR MDBGen) as the core sees them.
 * The code at BV + 0x40, r0 = DDR_OUT, r4/r5 the resume point and result
 * slot of each step (undefined: 3, prefetch abort: 2, data abort: 4, ran
 * on: 1): [+0] = DBGDIDR; [+4] DBGBVR8 and [+8] DBGWVR6 written (absent:
 * undefined); [+12] breakpoint 7 on the next instruction; [+16] watchpoint
 * 5 on a word store to [+0x20] (the store does not happen); [+0x24] =
 * 0xd0e; then a loop.
 */
#define BPWP_BV             DBG_BV
#define BPWP_CODE           (BPWP_BV + 0x40)

static void test_r5_dbg_bkpt_wpt(void)
{
    static const uint32_t vec[] = {
        /* only these 32 bytes are the vectors: literals in svc/irq/fiq */
        0xe59ff000,             /* reset: ldr pc, [pc, #0] -> 0x08 */
        0xe59ff008,             /* undefined: -> 0x14 */
        BPWP_CODE,
        0xe59ff004,             /* prefetch abort: -> 0x18 */
        0xe59ff004,             /* data abort: -> 0x1c */
        BPWP_CODE + 0x9c, BPWP_CODE + 0xac, BPWP_CODE + 0xbc,
    };
    static const uint32_t code[] = {
        0xe59f00c4,         /* ldr r0, =DDR_OUT */
        0xe28f4008,         /* adr r4, s0 */
        0xe3a05000,         /* mov r5, #0 */
        0xee102e10,         /* mrc p14, 0, r2, c0, c0, 0  DBGDIDR */
        0xe5802000,         /* str r2, [r0] */
        0xe3a02902,         /* mov r2, #0x8000  MDBGen */
        0xee002e52,         /* mcr p14, 0, r2, c0, c2, 2  DBGDSCRext */
        0xe28f400c,         /* adr r4, s1 */
        0xe3a05004,         /* mov r5, #4 */
        0xee002e98,         /* mcr p14, 0, r2, c0, c8, 4  DBGBVR8 */
        0xe3a02001,         /* mov r2, #1 */
        0xe7802005,         /* str r2, [r0, r5] */
        0xe28f400c,         /* adr r4, s2 */
        0xe3a05008,         /* mov r5, #8 */
        0xee002ed6,         /* mcr p14, 0, r2, c0, c6, 6  DBGWVR6 */
        0xe3a02001,         /* mov r2, #1 */
        0xe7802005,         /* str r2, [r0, r5] */
        0xe28f401c,         /* adr r4, s3 */
        0xe3a0500c,         /* mov r5, #12 */
        0xe28f200c,         /* adr r2, bp */
        0xee002e97,         /* mcr p14, 0, r2, c0, c7, 4  DBGBVR7 */
        0xe59f2074,         /* ldr r2, =0x1e7  E, PMC 11, BAS 1111 */
        0xee002eb7,         /* mcr p14, 0, r2, c0, c7, 5  DBGBCR7 */
        0xf57ff06f,         /* isb */
        0xe3a02001,         /* bp: mov r2, #1 */
        0xe7802005,         /* str r2, [r0, r5] */
        0xe28f4020,         /* adr r4, s4 */
        0xe3a05010,         /* mov r5, #16 */
        0xe2802020,         /* add r2, r0, #0x20 */
        0xee002ed5,         /* mcr p14, 0, r2, c0, c5, 6  DBGWVR5 */
        0xe59f2054,         /* ldr r2, =0x1f7  E, PAC 11, LSC store, BAS 1111 */
        0xee002ef5,         /* mcr p14, 0, r2, c0, c5, 7  DBGWCR5 */
        0xf57ff06f,         /* isb */
        0xe3a02001,         /* mov r2, #1 */
        0xe5802020,         /* str r2, [r0, #0x20]  (watched) */
        0xe7802005,         /* str r2, [r0, r5] */
        0xe59f2040,         /* ldr r2, =0xd0e */
        0xe5802024,         /* str r2, [r0, #0x24] */
        0xeafffffe,         /* b . */
        0xe3a02003,         /* und: mov r2, #3 */
        0xe7802005,         /* str r2, [r0, r5] */
        0xf1020013,         /* cps #0x13  (SVC) */
        0xe1a0f004,         /* mov pc, r4 */
        0xe3a02002,         /* pabt: mov r2, #2 */
        0xe7802005,         /* str r2, [r0, r5] */
        0xf1020013,         /* cps #0x13 */
        0xe1a0f004,         /* mov pc, r4 */
        0xe3a02004,         /* dabt: mov r2, #4 */
        0xe7802005,         /* str r2, [r0, r5] */
        0xf1020013,         /* cps #0x13 */
        0xe1a0f004,         /* mov pc, r4 */
        (uint32_t)DDR_OUT,
        0x1e7,
        0x1f7,
        0xd0e,
    };
    static const uint32_t want[] = { 3, 3, 2, 4 };
    QTestState *qts = start();
    const R5 *r = &r5s[1];
    uint32_t didr;

    for (int i = 0; i < ARRAY_SIZE(vec); i++) {
        qtest_writel(qts, BPWP_BV + 4 * i, vec[i]);
    }
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, BPWP_CODE + 4 * i, code[i]);
    }
    for (int i = 0; i < 10; i++) {
        qtest_writel(qts, DDR_OUT + 4 * i, 0);
    }
    g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
    g_assert_true(set_ctrl(qts, r->proc, R5_CTRL_HALT, 0));
    g_assert_true(set_config_flags(qts, r->proc, BPWP_BV, 0, 0x3000));
    g_assert_true(set_device(qts, r->dev, DEV_ON));
    g_assert_true(set_resets(qts, r->dev, 0));
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    if (!poll_word(qts, DDR_OUT + 0x24, 0xd0e)) {
        for (int i = 0; i < 10; i++) {
            fprintf(stderr, "out[%d] = 0x%08x\n", i,
                    qtest_readl(qts, DDR_OUT + 4 * i));
        }
        g_assert_not_reached();
    }

    didr = qtest_readl(qts, DDR_OUT);
    g_assert_cmphex(didr >> 28, ==, 5);             /* WRPs: six */
    g_assert_cmphex((didr >> 24) & 0xf, ==, 7);     /* BRPs: eight */
    g_assert_cmphex((didr >> 16) & 0xf, ==, 3);     /* v7 Debug */
    for (int i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_cmphex(qtest_readl(qts, DDR_OUT + 4 + 4 * i), ==, want[i]);
    }
    /* the watched store did not happen */
    g_assert_cmphex(qtest_readl(qts, DDR_OUT + 0x20), ==, 0);
    g_assert_true(proc_msg(qts, PROC_RELEASE, r->proc));
    qtest_quit(qts);
}

/* ARM: r1 = 0; loop: [DDR_OUT + 4 * slot] = ++r1 */
static void put_counter(QTestState *qts, uint64_t at, int slot)
{
    static const uint32_t code[] = {
        0xe59f000c,         /* ldr r0, [pc, #12]  -> 0x14 */
        0xe3a01000,         /* mov r1, #0 */
        0xe2811001,         /* add r1, r1, #1 */
        0xe5801000,         /* str r1, [r0] */
        0xeafffffc,         /* b 0x8 */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x14, DDR_OUT + 4 * slot);
}

/* The DDR word at @at changes within 1 s. */
static bool word_moves(QTestState *qts, uint64_t at)
{
    uint32_t v = qtest_readl(qts, at);

    for (int i = 0; i < 100; i++) {
        g_usleep(10 * 1000);
        if (qtest_readl(qts, at) != v) {
            return true;
        }
    }
    return false;
}

static void test_system_reset(void)
{
    QTestState *qts = start();
    const R5 *r = &r5s[2];          /* MAIN R5FSS0 core 0 */
    Msg m = msg(GET_STATUS);
    Msg a;

    prepare(qts, r, 0);
    put_counter(qts, r->soc, 0);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(word_moves(qts, DDR_OUT));

    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_usleep(100 * 1000);
    g_assert_false(word_moves(qts, DDR_OUT));

    /* The DMSC agrees: free, halted, the core off (WFI). */
    m.b[8] = r->proc;
    g_assert_true(sci_send(qts, &m, &a));
    g_assert_cmphex(ldl_le_p(&a.b[21]), ==, R5_CTRL_HALT);
    g_assert_cmphex(ldl_le_p(&a.b[25]) & ST_WFI, ==, ST_WFI);

    /* Released again after the reset, it runs again. */
    prepare(qts, r, 0);
    put_counter(qts, r->soc, 0);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(word_moves(qts, DDR_OUT));
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 5.3.7.5 step 3 and its Note: a MAIN warm reset (RESET_REQz,
 * here SW_MAIN_WARMRST) spares a reset-isolated LPSC ("resets and clocks
 * are not affected"; the Note's example is LPSC 93, MAIN R5FSS0 core 0).
 * MAIN R5FSS0 core 0 put ON with MSG_FLAG_DEVICE_RESET_ISO (PSC0 MDCTL_93
 * RESETISO, bit 12) runs its counter on through SW_MAIN_WARMRST, its LPSC
 * still in Enable and the DMSC's state of it kept (not halted, device ON);
 * a MAIN power-on reset (SW_MAIN_POR) stops it whatever RESETISO says, and
 * without RESETISO the warm reset stops it too.
 */
#define DEV_FLAG_RESET_ISO  (1u << 9)
#define PSC0_MDCTL_93       0x00400b74ULL
#define PSC0_MDSTAT_93      0x00400974ULL
#define PSC0_PDSTAT_24      0x00400260ULL
#define MDCTL_RESETISO      (1u << 12)
#define RESET_SRC_STAT      0x43000050ULL
#define POR_RST_CTRL        0x43018170ULL
#define MAIN_WARM_RST_CTRL  0x43018174ULL
#define SRC_SW_MAIN_WARMRST (1u << 1)
#define SRC_SW_MAIN_POR     (1u << 3)

static void main_reset_wait(QTestState *qts, uint64_t reg, uint32_t src)
{
    qtest_writel(qts, RESET_SRC_STAT, src);         /* W1C */
    qtest_writel(qts, reg, 0x60000);
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, RESET_SRC_STAT) & src) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT) & src, ==, src);
    g_usleep(100 * 1000);
}

static void counter_start(QTestState *qts, const R5 *r, bool iso)
{
    prepare(qts, r, 0);
    if (iso) {
        Msg m = msg(SET_DEVICE);

        stl_le_p(&m.b[4], AOP | DEV_FLAG_RESET_ISO);
        stl_le_p(&m.b[8], r->dev);
        m.b[16] = DEV_ON;
        g_assert_true(sci_send(qts, &m, NULL));
    }
    put_counter(qts, r->soc, 0);
    g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    g_assert_true(word_moves(qts, DDR_OUT));
    g_assert_cmphex(qtest_readl(qts, PSC0_MDCTL_93) & MDCTL_RESETISO, ==,
                    iso ? MDCTL_RESETISO : 0);
}

static void test_main_warm_reset_iso(void)
{
    QTestState *qts = start_with(",ctrlmmr-lock=off");
    const R5 *r = &r5s[2];          /* MAIN R5FSS0 core 0, LPSC 93 */
    Msg m = msg(GET_STATUS);
    Msg a;

    /* isolated: SW_MAIN_WARMRST leaves the core running */
    counter_start(qts, r, true);
    main_reset_wait(qts, MAIN_WARM_RST_CTRL, SRC_SW_MAIN_WARMRST);
    g_assert_true(word_moves(qts, DDR_OUT));
    g_assert_cmphex(qtest_readl(qts, PSC0_MDCTL_93) & (MDCTL_RESETISO | 0x1f),
                    ==, MDCTL_RESETISO | 3);
    g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT_93) & 0x1f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0_PDSTAT_24) & 0x1f, ==, 1);
    m.b[8] = r->proc;
    g_assert_true(sci_send(qts, &m, &a));
    g_assert_cmphex(ldl_le_p(&a.b[21]) & R5_CTRL_HALT, ==, 0);
    g_assert_cmphex(ldl_le_p(&a.b[25]) & ST_WFI, ==, 0);

    /* isolated, but SW_MAIN_POR: the core stops, the LPSC is reset */
    main_reset_wait(qts, POR_RST_CTRL, SRC_SW_MAIN_POR);
    g_assert_false(word_moves(qts, DDR_OUT));
    g_assert_cmphex(qtest_readl(qts, PSC0_MDCTL_93) & (MDCTL_RESETISO | 0x1f),
                    ==, 0);

    /* not isolated: SW_MAIN_WARMRST stops it */
    counter_start(qts, r, false);
    main_reset_wait(qts, MAIN_WARM_RST_CTRL, SRC_SW_MAIN_WARMRST);
    g_assert_false(word_moves(qts, DDR_OUT));
    g_assert_cmphex(qtest_readl(qts, PSC0_MDCTL_93) & (MDCTL_RESETISO | 0x1f),
                    ==, 0);
    qtest_quit(qts);
}

/*
 * The VIM test program (ARM, at the core's vector 0; clang
 * --target=armv7r-none-eabi): enable VIM input IRQN at priority 0 with
 * vector VICH, SCTLR |= VE, [DDR + 0] = READY, cpsie i, wfi loop. The IRQ
 * entry at 0x18 (0x100): r0 = IRQVEC | 1; the vector (0x200): r0 = 0x200;
 * both then [DDR + 4] = ACTIRQ, [DDR + 8] = CPSR, [DDR + 12] = r0; wfi.
 */
#define VIC_IRQN            0xc0
#define VIC_VE              0xc4
#define VIC_DDR             0xc8
#define VIC_VEC             0xcc
#define VIC_READY           0xd0
#define VIC_VIM             0x220
#define VIC_HANDLER         0x200
#define READY               0x5ead0000u
#define SCTLR_VE            (1u << 24)
#define VIM_VALID           (1u << 31)
#define CPSR_MODE_IRQ       0x12

static const struct {
    uint32_t off, insn;
} vic_code[] = {
    { 0x000, 0xea00000e },  /* b 0x40 */
    { 0x004, 0xeafffffe }, { 0x008, 0xeafffffe }, { 0x00c, 0xeafffffe },
    { 0x010, 0xeafffffe }, { 0x014, 0xeafffffe },   /* b . */
    { 0x018, 0xea000038 },  /* b 0x100 */
    { 0x01c, 0xeafffffe },
    { 0x040, 0xe59f41d8 },  /* ldr r4, [VIC_VIM] */
    { 0x044, 0xe59f5074 },  /* ldr r5, [VIC_IRQN] */
    { 0x048, 0xe59f8078 },  /* ldr r8, [VIC_DDR] */
    { 0x04c, 0xe59f0078 },  /* ldr r0, [VIC_VEC] */
    { 0x050, 0xe2841a02 },  /* add r1, r4, #0x2000 */
    { 0x054, 0xe7810105 },  /* str r0, [r1, r5, lsl #2]: vector */
    { 0x058, 0xe3a00000 },  /* mov r0, #0 */
    { 0x05c, 0xe2841a01 },  /* add r1, r4, #0x1000 */
    { 0x060, 0xe7810105 },  /* str r0, [r1, r5, lsl #2]: priority 0 */
    { 0x064, 0xe1a022a5 },  /* lsr r2, r5, #5 */
    { 0x068, 0xe0841282 },  /* add r1, r4, r2, lsl #5 */
    { 0x06c, 0xe205301f },  /* and r3, r5, #31 */
    { 0x070, 0xe3a00001 },  /* mov r0, #1 */
    { 0x074, 0xe1a00310 },  /* lsl r0, r0, r3 */
    { 0x078, 0xe5810408 },  /* str r0, [r1, #0x408]: INTR_EN_SET */
    { 0x07c, 0xee110f10 },  /* mrc p15, 0, r0, c1, c0, 0 */
    { 0x080, 0xe59f103c },  /* ldr r1, [VIC_VE] */
    { 0x084, 0xe1800001 },  /* orr r0, r0, r1 */
    { 0x088, 0xee010f10 },  /* mcr p15, 0, r0, c1, c0, 0 */
    { 0x08c, 0xf57ff06f },  /* isb */
    { 0x090, 0xe59f0038 },  /* ldr r0, [VIC_READY] */
    { 0x094, 0xe5880000 },  /* str r0, [r8] */
    { 0x098, 0xf1080080 },  /* cpsie i */
    { 0x09c, 0xe320f003 },  /* wfi */
    { 0x0a0, 0xeafffffd },  /* b 0x9c */
    { 0x100, 0xe5940018 },  /* ldr r0, [r4, #0x18]: IRQVEC */
    { 0x104, 0xe3800001 },  /* orr r0, r0, #1 */
    { 0x108, 0xea00003d },  /* b 0x204 */
    { 0x200, 0xe3a00c02 },  /* mov r0, #0x200 */
    { 0x204, 0xe5941020 },  /* ldr r1, [r4, #0x20]: ACTIRQ */
    { 0x208, 0xe5881004 },  /* str r1, [r8, #4] */
    { 0x20c, 0xe10f1000 },  /* mrs r1, cpsr */
    { 0x210, 0xe5881008 },  /* str r1, [r8, #8] */
    { 0x214, 0xe588000c },  /* str r0, [r8, #12] */
    { 0x218, 0xe320f003 },  /* wfi */
    { 0x21c, 0xeafffffd },  /* b 0x218 */
};

/* DM timer: overflow interrupt after 256 ticks of its 19.2 MHz clock. */
#define TIMER_IRQSTATUS_SET 0x2c
#define TIMER_TCLR          0x38
#define TIMER_TCRR          0x3c
#define TIMER_IRQ_OVF       (1u << 1)
#define TIMER_TCLR_ST       (1u << 0)

static void put_vic(QTestState *qts, const R5 *r, uint32_t vim, int irqn,
                    bool ve, uint64_t ddr)
{
    for (int i = 0; i < ARRAY_SIZE(vic_code); i++) {
        qtest_writel(qts, r->soc + vic_code[i].off, vic_code[i].insn);
    }
    qtest_writel(qts, r->soc + VIC_IRQN, irqn);
    qtest_writel(qts, r->soc + VIC_VE, ve ? SCTLR_VE : 0);
    qtest_writel(qts, r->soc + VIC_DDR, ddr);
    qtest_writel(qts, r->soc + VIC_VEC, VIC_HANDLER);
    qtest_writel(qts, r->soc + VIC_READY, READY);
    qtest_writel(qts, r->soc + VIC_VIM, vim);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, ddr + 4 * i, 0);
    }
}

static void timer_fire(QTestState *qts, uint64_t base)
{
    qtest_writel(qts, base + TIMER_IRQSTATUS_SET, TIMER_IRQ_OVF);
    qtest_writel(qts, base + TIMER_TCRR, 0xffffff00);
    qtest_writel(qts, base + TIMER_TCLR, TIMER_TCLR_ST);
}

typedef struct VimCase {
    int core;               /* r5s[] */
    uint64_t timer;
    int irqn;
} VimCase;

#define MAIN_VIM            0x0ff80000u
#define MCU_VIM             0x40f80000u
#define VIM_OUT(i)          (DDR_OUT + 0x100 + 0x10 * (i))

static void run_vim_cases(const VimCase *c, int n, bool ve, uint32_t path)
{
    QTestState *qts = start();

    for (int i = 0; i < n; i++) {
        prepare(qts, &r5s[c[i].core], 0);
        put_vic(qts, &r5s[c[i].core], c[i].core < 2 ? MCU_VIM : MAIN_VIM,
                c[i].irqn, ve, VIM_OUT(i));
        g_assert_true(set_ctrl(qts, r5s[c[i].core].proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < n; i++) {
        g_assert_true(poll_word(qts, VIM_OUT(i), READY));
        g_assert_cmphex(qtest_readl(qts, VIM_OUT(i) + 12), ==, 0);
        timer_fire(qts, c[i].timer);
    }
    for (int i = 0; i < n; i++) {
        g_assert_true(poll_word(qts, VIM_OUT(i) + 12, path));
        g_assert_cmphex(qtest_readl(qts, VIM_OUT(i) + 4), ==,
                        VIM_VALID | c[i].irqn);
        g_assert_cmphex(qtest_readl(qts, VIM_OUT(i) + 8) & 0x1f, ==,
                        CPSR_MODE_IRQ);
    }
    qtest_quit(qts);
}

static void test_timer_vim(void)
{
    static const VimCase c[] = {
        { 2, 0x02440000, 293 },     /* main_timer4, MAIN R5FSS0 core 0 */
        { 3, 0x024c0000, 168 },     /* main_timer12, MAIN R5FSS0 core 1 */
        { 4, 0x40400000, 452 },     /* mcu_timer0, MAIN R5FSS1 core 0 */
        { 0, 0x40410000, 39 },      /* mcu_timer1, MCU R5FSS0 core 0 */
        { 1, 0x40440000, 108 },     /* mcu_timer4, MCU R5FSS0 core 1 */
    };

    /* The IRQ entry at 0x18; IRQVEC returned the vector (| 1 marks it). */
    run_vim_cases(c, ARRAY_SIZE(c), false, VIC_HANDLER | 1);
}

static void test_vic_port(void)
{
    static const VimCase c[] = {
        { 6, 0x024b0000, 300 },     /* main_timer11, MAIN R5FSS2 core 0 */
    };

    /* Straight to the vector, acknowledged by the VIC port. */
    run_vim_cases(c, ARRAY_SIZE(c), true, VIC_HANDLER);
}

/*
 * A TISCI_MSG_VERSION from a MAIN R5 host: write thread @tx, answer on
 * @rx; @secure puts the secure header word (0) first.
 */
#define TISCI_VERSION       0x0002

static void main_r5_version(uint8_t host, int tx, int rx, bool secure)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    int o = secure ? 4 : 0;
    uint32_t hdr;
    int i;

    g_assert_cmpuint(qtest_readl(qts, SP_RT(rx)) & 0xff, ==, 0);
    if (secure) {
        qtest_writel(qts, SP_TARGET(tx) + 4, 0);
    }
    qtest_writel(qts, SP_TARGET(tx) + 4 + o,
                 TISCI_VERSION | host << 16 | 0x5a << 24);
    qtest_writel(qts, SP_TARGET(tx) + 8 + o, AOP);
    for (i = 2 + o / 4; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(tx) + 4 + 4 * i, 0);
    }
    for (i = 0; i < 500 && !(qtest_readl(qts, SP_RT(rx)) & 0xff); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(rx)) & 0xff, ==, 1);
    if (secure) {
        g_assert_cmphex(qtest_readl(qts, SP_TARGET(rx) + 4), ==, 0);
    }
    hdr = qtest_readl(qts, SP_TARGET(rx) + 4 + o);
    g_assert_cmphex(hdr & 0xffff, ==, TISCI_VERSION);
    g_assert_cmpuint(hdr >> 24, ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(rx) + 8 + o) & ACK, ==, ACK);
    /* nothing went to Linux's thread */
    g_assert_cmpuint(qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff, ==, 0);
    qtest_quit(qts);
}

static void test_main_r5_host(void)
{
    main_r5_version(35, 87, 86, false);    /* MAIN_0_R5_0 */
}

static void test_main_r5_secure(void)
{
    main_r5_version(36, 92, 91, true);     /* MAIN_0_R5_1 */
}

/*
 * RM_IRQ_SET / RM_IRQ_RELEASE of a main NAVSS router output wired to an
 * R5 VIM (hw/arm/ti-j784s4.c; TI appendix sheet 2, PDK sciclient_irq_rm.c
 * soc/V6): outputs 192 + 32k .. +31 drive VIM inputs 224-255 of MAIN R5
 * core k, outputs 400-407 VIM inputs 376-383 of both MCU R5FSS0 cores.
 * The request is the router-only form PDK's Sciclient sends (src_id =
 * dst_id = 283, src_index the input, dst_host_irq the output). Each core
 * runs put_vim_watch(): it enables the input (STS is RAW masked by the
 * enable), then copies its VIM group's RAW and STS to DDR in a loop,
 * writes the word the test leaves at +8 to STS (W1C) and counts.
 */
#define RM_IRQ_SET          0x1000
#define RM_IRQ_RELEASE      0x1001
#define NAVSS_IR            283
#define NAVSS_PATH          "/machine/soc/main-navss-intr"
#define NAVSS_MUXCNTL(o)    (0x310e0000ULL + 4 + 4 * (o))
#define VIM_GROUP(base, n)  ((base) + 0x400 + 0x20 * ((n) / 32))
#define WATCH(i)            (DDR_OUT + 0x400 + 0x20 * (i))
#define SECONDARY_HOST      (1u << 31)

static void put_vim_watch(QTestState *qts, uint64_t at, uint32_t group,
                          uint32_t bit, uint64_t out)
{
    static const uint32_t code[] = {
        0xe59f0038,         /* ldr r0, [pc, #0x38]  -> 0x40: VIM group */
        0xe59f1038,         /* ldr r1, [pc, #0x38]  -> 0x44: DDR */
        0xe59f5038,         /* ldr r5, [pc, #0x38]  -> 0x48: the bit */
        0xe5805008,         /* str r5, [r0, #8]  INTR_EN_SET */
        0xe3a04000,         /* mov r4, #0 (IRQs stay masked: CPSR.I) */
        0xe5902000,         /* 0x14: ldr r2, [r0]      RAW */
        0xe5812000,         /* str r2, [r1] */
        0xe5902004,         /* ldr r2, [r0, #4]  STS */
        0xe5812004,         /* str r2, [r1, #4] */
        0xe5913008,         /* ldr r3, [r1, #8] */
        0xe5803004,         /* str r3, [r0, #4]  STS W1C */
        0xe2844001,         /* add r4, r4, #1 */
        0xe581400c,         /* str r4, [r1, #12] */
        0xeafffff6,         /* b 0x14 */
    };

    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(qts, at + 4 * i, code[i]);
    }
    qtest_writel(qts, at + 0x40, group);
    qtest_writel(qts, at + 0x44, out);
    qtest_writel(qts, at + 0x48, bit);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, out + 4 * i, 0);
    }
}

/* A fresh snapshot: wait for the core's loop count to move on twice. */
static void watch_sync(QTestState *qts, uint64_t out)
{
    uint32_t n = qtest_readl(qts, out + 12);

    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, out + 12) - n >= 2) {
            return;
        }
        g_usleep(10 * 1000);
    }
    g_assert_not_reached();
}

static Msg irq_req(uint16_t type, uint8_t host, uint32_t valid,
                   uint16_t in, uint16_t out, uint8_t shost)
{
    Msg m = msg(type);

    m.b[2] = host;
    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], NAVSS_IR);
    stw_le_p(&m.b[14], in);
    stw_le_p(&m.b[16], NAVSS_IR);
    stw_le_p(&m.b[18], out);
    m.b[27] = shost;
    return m;
}

typedef struct IrqCase {
    uint8_t host;           /* header host */
    int tx, rx;             /* its main proxy write and read threads */
    uint8_t shost;          /* 0xff, or the secondary host (valid bit 31) */
    uint16_t in, out;       /* router input and output */
    int vim_in;             /* the VIM input it reaches */
    int cores[2];           /* r5s[] indices watching (-1: none) */
    int other;              /* a core whose VIM must stay clear */
} IrqCase;

static void run_irq_case(const IrqCase *c)
{
    QTestState *qts = start();
    uint32_t bit = 1u << (c->vim_in % 32);
    uint32_t valid = 0x3 | (c->shost != 0xff ? SECONDARY_HOST : 0);
    int watch[3] = { c->cores[0], c->cores[1], c->other };
    Msg m;

    /*
     * Core 0s first, then core 1s: in split mode the DMSC refuses core 1
     * before its core 0 (PSC limitation, TI Linux 61f6f68447ab).
     */
    for (int k = 0; k < 6; k++) {
        int i = k % 3;
        const R5 *r;

        if (watch[i] < 0 || (watch[i] & 1) != k / 3) {
            continue;
        }
        r = &r5s[watch[i]];
        prepare(qts, r, 0);
        put_vim_watch(qts, r->soc,
                      VIM_GROUP(watch[i] < 2 ? MCU_VIM : MAIN_VIM, c->vim_in),
                      bit, WATCH(i));
        g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    }
    for (int i = 0; i < 3; i++) {
        if (watch[i] >= 0) {
            watch_sync(qts, WATCH(i));
            g_assert_cmphex(qtest_readl(qts, WATCH(i)) & bit, ==, 0);
        }
    }

    m = irq_req(RM_IRQ_SET, c->host, valid, c->in, c->out, c->shost);
    g_assert_true(sci_xfer(qts, c->tx, c->rx, &m, NULL));
    g_assert_cmphex(qtest_readl(qts, NAVSS_MUXCNTL(c->out)), ==,
                    (1u << 16) | c->in);
    qtest_set_irq_in(qts, NAVSS_PATH, NULL, c->in, 1);
    for (int i = 0; i < 3; i++) {
        uint32_t want = i < 2 ? bit : 0;

        if (watch[i] < 0) {
            continue;
        }
        watch_sync(qts, WATCH(i));
        g_assert_cmphex(qtest_readl(qts, WATCH(i)) & bit, ==, want);
        g_assert_cmphex(qtest_readl(qts, WATCH(i) + 4) & bit, ==, want);
    }
    /* Cleared while the line is high and routed: latched again. */
    for (int i = 0; i < 2; i++) {
        if (watch[i] >= 0) {
            qtest_writel(qts, WATCH(i) + 8, bit);
            watch_sync(qts, WATCH(i));
            qtest_writel(qts, WATCH(i) + 8, 0);
            watch_sync(qts, WATCH(i));
            g_assert_cmphex(qtest_readl(qts, WATCH(i) + 4) & bit, ==, bit);
        }
    }

    m = irq_req(RM_IRQ_RELEASE, c->host, valid, c->in, c->out, c->shost);
    g_assert_true(sci_xfer(qts, c->tx, c->rx, &m, NULL));
    g_assert_cmphex(qtest_readl(qts, NAVSS_MUXCNTL(c->out)), ==, 0);
    /* Released: the line is still high, but a clear now stays clear. */
    for (int i = 0; i < 2; i++) {
        if (watch[i] >= 0) {
            qtest_writel(qts, WATCH(i) + 8, bit);
            watch_sync(qts, WATCH(i));
            qtest_writel(qts, WATCH(i) + 8, 0);
            watch_sync(qts, WATCH(i));
            g_assert_cmphex(qtest_readl(qts, WATCH(i)) & bit, ==, 0);
            g_assert_cmphex(qtest_readl(qts, WATCH(i) + 4) & bit, ==, 0);
        }
    }
    /* A second release of the same route is refused. */
    g_assert_false(sci_xfer(qts, c->tx, c->rx, &m, NULL));
    qtest_set_irq_in(qts, NAVSS_PATH, NULL, c->in, 0);
    qtest_quit(qts);
}

static void test_irq_main_r5(void)
{
    static const IrqCase c[] = {
        /*
         * Host 35 (MAIN_0_R5_0, outputs 196-223) on 87/86: output 200 ->
         * R5FSS0 core 0 input 232; R5FSS0 core 1 must not see it.
         */
        { 35, 87, 86, 0xff, 436, 200, 232, { 2, -1 }, 3 },
        /*
         * Host 47 (MAIN_2_R5_2, outputs 356-383) on 137/136: output 380
         * -> R5FSS2 core 1 (k = 5) input 252; R5FSS2 core 0 stays clear.
         */
        { 47, 137, 136, 0xff, 437, 380, 252, { 7, -1 }, 6 },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        run_irq_case(&c[i]);
    }
}

static void test_irq_mcu_r5(void)
{
    static const IrqCase c[] = {
        /*
         * Outputs 400-403 belong to host 3 (MCU_0_R5_0), 404-407 to host
         * 5 (MCU_0_R5_2) in TI's rm-cfg.yaml; the model has no client for
         * those hosts' MCU proxy threads, so Linux (host 12, 13/11) names
         * them as secondary host. Output 401 -> input 377 and 405 -> 381
         * of both MCU cores; a MAIN core's VIM input stays clear.
         */
        { HOST_LINUX, REQ_THREAD, ANS_THREAD, 3, 438, 401, 377,
          { 0, 1 }, 2 },
        { HOST_LINUX, REQ_THREAD, ANS_THREAD, 5, 439, 405, 381,
          { 0, 1 }, 4 },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        run_irq_case(&c[i]);
    }
}

/*
 * /j784s4-evm/r5/periph-vim-raw: one MCU/WKUP instance of each of the
 * six areas raises its interrupt, and the R5 VIMs that TI's appendix
 * (sheet 2, 002-interrupts-outputs.csv) names show it in RAW and STS
 * (put_vim_watch() on the core), and nothing else of the watched inputs:
 * MCU R5FSS0 core 0 group 0 (MCU_MCAN0 EXT_TS_ROLLOVER 4, MCU_MCSPI0 20,
 * MCU_I2C0 23, MCU_UART0 30), MCU R5FSS0 core 1 group 3 (WKUP_I2C0 96,
 * WKUP_UART0 97, WKUP_GPIOMUX_INTRTR0 out 0 = 124, here WKUP_GPIO0 bank
 * 0 through router input 103), MAIN R5FSS0 core 0 group 14 (MCU_TIMER0
 * 452, MCU_I2C0 462, MCU_MCSPI0 464, MCU_UART0 467). The source is then
 * lowered, the VIM cleared (W1C), and RAW stays clear.
 */
#define MCU_UART0_BASE      0x40a00000ULL
#define MCU_I2C0_BASE       0x40b00000ULL
#define MCU_SPI0_BASE       0x40300000ULL
#define MCU_MCAN0_SS        0x40520000ULL
#define MCU_TIMER0_BASE     0x40400000ULL
#define WKUP_UART0_BASE     0x42300000ULL
#define WKUP_I2C0_BASE      0x42120000ULL
#define WKUP_GPIO0_BASE     0x42110000ULL
#define WKUP_GPIO_IR        0x42200000ULL

enum { SRC_MCU_UART0, SRC_MCU_I2C0, SRC_MCU_SPI0, SRC_MCU_MCAN0,
       SRC_MCU_TIMER0, SRC_WKUP_UART0, SRC_WKUP_I2C0, SRC_WKUP_GPIO0 };

static void periph_irq(QTestState *qts, int src, bool on)
{
    switch (src) {
    case SRC_MCU_UART0:     /* IER2 EN_TXFIFO_EMPTY; ISR2 resets to 3 */
    case SRC_WKUP_UART0:
        qtest_writel(qts, (src == SRC_MCU_UART0 ? MCU_UART0_BASE :
                           WKUP_UART0_BASE) + 0x6c, on ? 0x02 : 0);
        break;
    case SRC_MCU_I2C0:      /* SYSTEST ST_EN | SSB sets the events */
    case SRC_WKUP_I2C0: {
        uint64_t b = src == SRC_MCU_I2C0 ? MCU_I2C0_BASE : WKUP_I2C0_BASE;

        if (on) {
            qtest_writew(qts, b + 0xbc, (1 << 15) | (1 << 11));
        }
        qtest_writew(qts, b + (on ? 0x2c : 0x30), 1 << 2);  /* ARDY */
        break;
    }
    case SRC_MCU_SPI0:      /* channel 0 TX_EMPTY */
        qtest_writel(qts, MCU_SPI0_BASE + 0x11c, on ? 1 : 0);
        qtest_writel(qts, MCU_SPI0_BASE + 0x128, 1);
        qtest_writel(qts, MCU_SPI0_BASE + 0x134, on ? 1 : 0);
        break;
    case SRC_MCU_MCAN0:     /* EXT_TS rollover: 65536 ICLK, 0.5 ms */
        if (on) {
            qtest_writel(qts, MCU_MCAN0_SS + 0x18, 1);      /* IE */
            qtest_writel(qts, MCU_MCAN0_SS + 0x24, 0);
            qtest_writel(qts, MCU_MCAN0_SS + 4, 0x48);
            for (int i = 0; i < 500 &&
                 !qtest_readl(qts, MCU_MCAN0_SS + 0x28); i++) {
                g_usleep(1000);
            }
        } else {
            qtest_writel(qts, MCU_MCAN0_SS + 4, 0);
            qtest_writel(qts, MCU_MCAN0_SS + 0x0c, 1);      /* ICS */
        }
        break;
    case SRC_MCU_TIMER0:    /* OVF: IRQENABLE_SET/CLR, RAW W1S, STATUS W1C */
        qtest_writel(qts, MCU_TIMER0_BASE + (on ? 0x2c : 0x30), 2);
        qtest_writel(qts, MCU_TIMER0_BASE + (on ? 0x24 : 0x28), 2);
        break;
    case SRC_WKUP_GPIO0:    /* bank 0 pin 0 rising, router out 0 = in 103 */
        if (on) {
            qtest_writel(qts, WKUP_GPIO_IR + 4, (1u << 16) | 103);
            qtest_writel(qts, WKUP_GPIO0_BASE + 0x08, 1);   /* BINTEN */
            qtest_writel(qts, WKUP_GPIO0_BASE + 0x24, 1);   /* SET_RIS */
            qtest_set_irq_in(qts, "/machine/soc/wkup-gpio0", NULL, 0, 1);
        } else {
            qtest_set_irq_in(qts, "/machine/soc/wkup-gpio0", NULL, 0, 0);
            qtest_writel(qts, WKUP_GPIO0_BASE + 0x34, 1);   /* INTSTAT */
        }
        break;
    }
}

static void test_periph_vim_raw(void)
{
    /* watcher: r5s[] index, VIM group's first input, bits watched */
    static const struct {
        int core;
        uint32_t first;
    } w[3] = { { 0, 0 }, { 1, 96 }, { 2, 448 } };
    static const struct {
        const char *name;
        int src;
        int vim[3];         /* TI's input on watcher 0, 1, 2; -1: none */
    } c[] = {
        { "MCU_UART0",  SRC_MCU_UART0,  { 30, 30, 467 } },
        { "MCU_I2C0",   SRC_MCU_I2C0,   { 23, 23, 462 } },
        { "MCU_MCSPI0", SRC_MCU_SPI0,   { 20, 20, 464 } },
        { "MCU_MCAN0",  SRC_MCU_MCAN0,  { 4, 4, 376 } },
        { "MCU_TIMER0", SRC_MCU_TIMER0, { 38, 38, 452 } },
        { "WKUP_UART0", SRC_WKUP_UART0, { 97, 97, 487 } },
        { "WKUP_I2C0",  SRC_WKUP_I2C0,  { 96, 96, 486 } },
        { "WKUP_GPIO0", SRC_WKUP_GPIO0, { 124, 124, -1 } },
    };
    uint32_t mask[3] = { 0 };
    QTestState *qts = start();

    /* Only the inputs in a watcher's group of 32 are seen by it. */
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        for (int k = 0; k < 3; k++) {
            int v = c[i].vim[k] - (int)w[k].first;

            if (v >= 0 && v < 32) {
                mask[k] |= 1u << v;
            }
        }
    }
    /* Core 0s first (the DMSC refuses core 1 before its core 0). */
    for (int o = 0; o < 3; o++) {
        int k = o == 0 ? 0 : o == 1 ? 2 : 1;
        const R5 *r = &r5s[w[k].core];

        prepare(qts, r, 0);
        put_vim_watch(qts, r->soc,
                      VIM_GROUP(w[k].core < 2 ? MCU_VIM : MAIN_VIM,
                                w[k].first),
                      mask[k], WATCH(k));
        g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    }
    for (int k = 0; k < 3; k++) {
        watch_sync(qts, WATCH(k));
        g_assert_cmphex(qtest_readl(qts, WATCH(k)) & mask[k], ==, 0);
    }
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_test_message("%s", c[i].name);
        periph_irq(qts, c[i].src, true);
        for (int k = 0; k < 3; k++) {
            int v = c[i].vim[k] - (int)w[k].first;
            uint32_t want = v >= 0 && v < 32 ? 1u << v : 0;

            watch_sync(qts, WATCH(k));
            g_assert_cmphex(qtest_readl(qts, WATCH(k)) & mask[k], ==, want);
            g_assert_cmphex(qtest_readl(qts, WATCH(k) + 4) & mask[k], ==,
                            want);
        }
        periph_irq(qts, c[i].src, false);
        for (int k = 0; k < 3; k++) {
            qtest_writel(qts, WATCH(k) + 8, mask[k]);
            watch_sync(qts, WATCH(k));
            qtest_writel(qts, WATCH(k) + 8, 0);
            watch_sync(qts, WATCH(k));
            g_assert_cmphex(qtest_readl(qts, WATCH(k)) & mask[k], ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * /j784s4-evm/r5/cpsw-vim-raw: each CPSW's STAT_PEND, MDIO_PEND and
 * EVNT_PEND (CPTS) raised in turn, and the R5 VIM inputs TI's appendix
 * (sheet 2, 002-interrupts-outputs.csv l.853-945) names show it in RAW
 * and STS, and nothing else of the watched inputs: CPSW_9XUSS_J7AM0 ->
 * R5FSSx_COREy_INTR_IN_96/97/98, CPSW1 -> 100/101/102, MCU_CPSW0 ->
 * 446/447/448 on the MAIN cores and MCU_R5FSS0_COREy_INTR_IN_32/35/34.
 * Watchers: MCU R5FSS0 core 0 group 1, MAIN R5FSS0 core 0 group 3,
 * MAIN R5FSS1 core 0 group 13, MAIN R5FSS2 core 0 group 14. Sources:
 * STAT_PEND by a direct write of 80000001h to STAT_1 RXGOODFRAMES
 * (STAT_PORT_EN clear), MDIO_PEND by a user access with USERINTMASK set,
 * EVNT_PEND by the CPTS INT_TEST bit (CONTROL bit 1, INTSTAT_RAW).
 */
static void cpsw_irq(QTestState *qts, uint64_t b, int k, bool on)
{
    switch (k) {
    case 0:                 /* STAT_1 RXGOODFRAMES, direct write */
        qtest_writel(qts, b + 0x3a200, on ? 0x80000001 : 0);
        break;
    case 1:                 /* MDIO: ENABLE, USER_INT_MASK_SET, GO */
        if (on) {
            qtest_writel(qts, b + 0xf04, 1u << 30);
            qtest_writel(qts, b + 0xf28, 1);
            qtest_writel(qts, b + 0xf80, 0x80000000);
        } else {
            qtest_writel(qts, b + 0xf20, 1);    /* USER_INT_RAW W1C */
            qtest_writel(qts, b + 0xf2c, 1);
        }
        break;
    case 2:                 /* CPTS: CPTS_EN | INT_TEST, INT_ENABLE */
        if (on) {
            qtest_writel(qts, b + 0x3d004, 3);
            qtest_writel(qts, b + 0x3d028, 1);
            qtest_writel(qts, b + 0x3d020, 1);
        } else {
            qtest_writel(qts, b + 0x3d020, 0);
            qtest_writel(qts, b + 0x3d028, 0);
            qtest_writel(qts, b + 0x3d004, 0);
        }
        break;
    }
}

static void test_cpsw_vim_raw(void)
{
    static const struct {
        int core;
        uint32_t first;
    } w[4] = { { 0, 32 }, { 2, 96 }, { 4, 416 }, { 6, 448 } };
    static const struct {
        const char *name;
        uint64_t base;
        int mcu[3], main[3];
    } c[3] = {
        { "MCU_CPSW0", 0x46000000, { 32, 35, 34 }, { 446, 447, 448 } },
        { "CPSW1", 0x0c200000, { -1, -1, -1 }, { 100, 101, 102 } },
        { "CPSW_9XUSS_J7AM0", 0x0c000000, { -1, -1, -1 }, { 96, 97, 98 } },
    };
    uint32_t mask[4] = { 0 };
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            for (int o = 0; o < 4; o++) {
                int v = (o == 0 ? c[i].mcu[k] : c[i].main[k]) -
                        (int)w[o].first;

                if (v >= 0 && v < 32) {
                    mask[o] |= 1u << v;
                }
            }
        }
    }
    for (int o = 0; o < 4; o++) {
        const R5 *r = &r5s[w[o].core];

        prepare(qts, r, 0);
        put_vim_watch(qts, r->soc,
                      VIM_GROUP(o == 0 ? MCU_VIM : MAIN_VIM, w[o].first),
                      mask[o], WATCH(o));
        g_assert_true(set_ctrl(qts, r->proc, 0, R5_CTRL_HALT));
    }
    for (int o = 0; o < 4; o++) {
        watch_sync(qts, WATCH(o));
        g_assert_cmphex(qtest_readl(qts, WATCH(o)) & mask[o], ==, 0);
    }
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            g_test_message("%s irq %d", c[i].name, k);
            cpsw_irq(qts, c[i].base, k, true);
            for (int o = 0; o < 4; o++) {
                int v = (o == 0 ? c[i].mcu[k] : c[i].main[k]) -
                        (int)w[o].first;
                uint32_t want = v >= 0 && v < 32 ? 1u << v : 0;

                watch_sync(qts, WATCH(o));
                g_assert_cmphex(qtest_readl(qts, WATCH(o)) & mask[o], ==,
                                want);
                g_assert_cmphex(qtest_readl(qts, WATCH(o) + 4) & mask[o],
                                ==, want);
            }
            cpsw_irq(qts, c[i].base, k, false);
            for (int o = 0; o < 4; o++) {
                qtest_writel(qts, WATCH(o) + 8, mask[o]);
                watch_sync(qts, WATCH(o));
                qtest_writel(qts, WATCH(o) + 8, 0);
                watch_sync(qts, WATCH(o));
                g_assert_cmphex(qtest_readl(qts, WATCH(o)) & mask[o], ==, 0);
            }
        }
    }
    qtest_quit(qts);
}

/*
 * /j784s4-evm/r5/start-memory: the peak resident memory of an r5f=all
 * QEMU up to its main loop stays below 1 GiB. Each FlatView rebuild
 * outside a memory transaction gives every address space's old map to
 * call_rcu, and the RCU thread runs its callbacks under the BQL
 * (util/rcu.c call_rcu_thread()), which the main thread holds through
 * the whole init: nothing is freed before the main loop. With r5f=all
 * (eight R5 views besides the system memory) the SoC's realize outside
 * one transaction, 1048 rebuilds, peaked at 4.0 GB, freed in the first
 * second of the main loop; in one transaction (43899cc094) 0.2 GB, of
 * which 128 MiB is
 * the two OSPI flashes' erased storage. Linux only (/proc), else skipped.
 */
static void test_start_memory(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all");
    g_autofree char *path = g_strdup_printf("/proc/%d/status",
                                            (int)qtest_pid(qts));
    g_autofree char *status = NULL;
    const char *hwm = NULL;

    if (g_file_get_contents(path, &status, NULL, NULL)) {
        hwm = strstr(status, "VmHWM:");
    }
    if (!hwm) {
        g_test_skip("no VmHWM in /proc/<pid>/status");
    } else {
        /* in kB */
        g_assert_cmpuint(g_ascii_strtoull(hwm + 6, NULL, 10), <,
                         1024 * 1024);
    }
    qtest_quit(qts);
}

/*
 * On a split-only cluster (the default, every LOCKSTEP_PERMITTED
 * clear) a SET_CONFIG that names LOCKSTEP in its set or its clear flags
 * is NAKed and has no effect (TI Linux 11.02.18 ti_k3_r5_remoteproc.c
 * l.1268-1275: "LockStep configuration bit is Read-only on Split-mode
 * _only_ devices and system firmware will NACK any requests with the bit
 * configured", so Linux leaves the bit out there). TI's PDK SBL
 * (sbl_slave_core_boot.c SBL_ConfigMcuLockStep) asks to clear it on each
 * cluster, takes the NAK as "NOT DONE" and goes on with a SET_CONFIG
 * without it, which is ACKed. Core 1 is NAKed too.
 */
static void test_lockstep_split_nak(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t bv;

    for (int i = 0; i < ARRAY_SIZE(r5s); i++) {
        const R5 *r = &r5s[i];

        g_assert_cmphex(get_status(qts, r->proc, NULL) &
                        ST_LOCKSTEP_PERMITTED, ==, 0);
        g_assert_true(proc_msg(qts, PROC_REQUEST, r->proc));
        g_assert_true(set_config_flags(qts, r->proc, 0x1000, R5_CFG, 0));
        g_assert_false(set_config_flags(qts, r->proc, 0x2000, 0,
                                        R5_CFG_LOCKSTEP));
        g_assert_false(set_config_flags(qts, r->proc, 0x3000,
                                        R5_CFG_LOCKSTEP, 0));
        get_status(qts, r->proc, &bv);
        g_assert_cmphex(bv, ==, 0x1000);
        g_assert_cmphex(get_config(qts, r->proc) & R5_CFG_LOCKSTEP, ==, 0);
        g_assert_true(set_config_flags(qts, r->proc, 0x4000, R5_CFG, 0));
        get_status(qts, r->proc, &bv);
        g_assert_cmphex(bv, ==, 0x4000);
        g_assert_true(proc_msg(qts, PROC_RELEASE, r->proc));
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-evm/r5/start-memory", test_start_memory);
    qtest_add_func("/j784s4-evm/r5/lockstep-split-nak",
                   test_lockstep_split_nak);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-evm/r5/privid", test_privid);
        qtest_add_func("/j784s4-evm/r5/tcm-alias", test_tcm_alias);
        qtest_add_func("/j784s4-evm/r5/rat-srcid", test_rat_srcid);
        qtest_add_func("/j784s4-evm/r5/tcm-bootstraps",
                       test_tcm_bootstraps);
        qtest_add_func("/j784s4-evm/r5/common0", test_common0);
        qtest_add_func("/j784s4-evm/r5/ecc-aggr", test_r5_ecc_aggr);
        qtest_add_func("/j784s4-evm/r5/periph-port-regs",
                       test_periph_port_regs);
        qtest_add_func("/j784s4-evm/r5/vbusp-port-gate",
                       test_vbusp_port_gate);
        qtest_add_func("/j784s4-evm/r5/start-stop", test_start_stop);
        qtest_add_func("/j784s4-evm/r5/psc-register-power",
                       test_psc_register_power);
        qtest_add_func("/j784s4-evm/r5/bootvec-remap", test_bootvec_remap);
        qtest_add_func("/j784s4-evm/r5/secmmr-teinit-noclkstop",
                       test_secmmr_teinit_noclkstop);
        qtest_add_func("/j784s4-evm/r5/secmmr-dbg-pmstat",
                       test_secmmr_dbg_pmstat);
        qtest_add_func("/j784s4-evm/r5/secmmr-dbg-pmstat-mcu",
                       test_secmmr_dbg_pmstat_mcu);
        qtest_add_func("/j784s4-evm/r5/dbg-bkpt-wpt", test_r5_dbg_bkpt_wpt);
        qtest_add_func("/j784s4-evm/r5/lockstep", test_lockstep);
        qtest_add_func("/j784s4-evm/r5/lockstep-ccm-selftest",
                       test_lockstep_ccm_selftest);
        qtest_add_func("/j784s4-evm/r5/lockstep-main", test_lockstep_main);
        qtest_add_func("/j784s4-evm/r5/system-reset", test_system_reset);
        qtest_add_func("/j784s4-evm/r5/main-warm-reset-iso",
                       test_main_warm_reset_iso);
        qtest_add_func("/j784s4-evm/r5/timer-vim", test_timer_vim);
        qtest_add_func("/j784s4-evm/r5/vic-port", test_vic_port);
        qtest_add_func("/j784s4-evm/r5/irq-set-main-r5", test_irq_main_r5);
        qtest_add_func("/j784s4-evm/r5/irq-set-mcu-r5", test_irq_mcu_r5);
        qtest_add_func("/j784s4-evm/r5/periph-vim-raw",
                       test_periph_vim_raw);
        qtest_add_func("/j784s4-evm/r5/cpsw-vim-raw", test_cpsw_vim_raw);
    }
    qtest_add_func("/j784s4-evm/r5/tisci-main-r5-host", test_main_r5_host);
    qtest_add_func("/j784s4-evm/r5/tisci-main-r5-secure",
                   test_main_r5_secure);
    return g_test_run();
}
