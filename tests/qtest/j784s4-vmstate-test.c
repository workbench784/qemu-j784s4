/*
 * QTest: device state of the j784s4-evm machine survives a migration
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A source QEMU is put into a known state over MMIO and TISCI, migrated
 * over a unix socket to a destination started with "-incoming defer", and
 * the destination is checked for the same state:
 * - DMSC: SET_DEVICE (395 on, exclusive), SET_CLOCK (395/0 state 2) and
 *   SET_CLOCK_PARENT (161/7 to 9) read back with GET_DEVICE, GET_CLOCK,
 *   GET_CLOCK_PARENT and GET_FREQ;
 * - secure proxy: a reply left unread on the reply thread is read on the
 *   destination, and a request whose words up to the last were written on
 *   the source is committed on the destination and answered there;
 * - CTRL_MMR0's stored ENET1_CTRL and the pad configuration RAM;
 * - the CLEC's event flags and input levels (ti-k3-clec version 2):
 *   CTRL_MMR0 IPC_SET0 and IPC_SET1 high flag events 0 and 2; on the
 *   destination ECR_0 flags event 0 again (its input still high) until
 *   IPC_CLR0; its dropped flags and SoC outputs (version 3): event 45
 *   sent with RTMAP 0 keeps its EDR flag, event 300 sent to SoC out 5
 *   keeps GIC SPI 517 high until ECR_300 lowers it on the destination;
 *   its ESM outputs: A72SS0 CORE0's ECC aggregator DED level, raised on
 *   the source, holds ESM0 input 55 (CLEC ESM out 7) high on the
 *   destination (the raw bit sets again after a clear) until the
 *   aggregator's enable is cleared there;
 * - main_sdhci0's PHY stub (PHY_CTRL4);
 * - the FSAS genregs (ti-k3-fss, version 2): FRAG_ADR, the ECC region and
 *   a write error capture left by the ECC write check;
 * - mcu_i2c0's own address and prescaler;
 * - the DMSC's cores (subsection ti-dmsc/cores): processor 33's owner
 *   (TF-A, host 10: host 12's PROC_REQUEST is NAKed), boot vector,
 *   configuration and control flags and the L2F_DONE status they imply;
 * - the EVM's TCA6424 (exp2, main_i2c0 0x22) output registers;
 * - main_spi0's CHCONF(1);
 * - a CPSW9G ALE table entry; a VSC8514's (MDIO 0x11) page register
 *   (31), a register on extended page 1 (ACTIPHY_CNTL, 20) and a standard
 *   register written through extended page 1 (ANAR, 4), read back on
 *   page 1 and on page 0.
 * Not covered here: the RAT is not on this machine (the AM64x RAT sits
 * in the R5F's address space, which qtest cannot reach).
 *
 * gtc-push: the GTC's push event (PUSHEVT 19) routed through
 * TIMESYNC_INTRTR0 IN_1 to CPSW9G CPTS HW1, migrated while the output is
 * high (subsection ti-k3-gtc/push: its level, next toggle and timer):
 * the destination sees no event on the fall and one on the next rise,
 * 2^20 counts after the source's and not a ns earlier. qtest's virtual
 * clock is not migrated: the destination's is set to the source's first.
 *
 * queue: requests committed but not yet answered. The DMSC's bottom half
 * runs in the main loop between any two qtest or QMP commands, so a
 * running VM answers each before the migration; a stopped one doesn't
 * (the DMSC answers only while the VM runs). The source is stopped, three
 * requests are committed on one client (SET_CLOCK_PARENT 161/7 to 9,
 * GET_CLOCK_PARENT, GET_FREQ of the same clock: the oldest in the client's
 * version 1 fields, two in subsection ti-dmsc/client/queue), migrated;
 * the destination, paused like the source, answers none until "cont",
 * then all three in order: the secure proxy's read thread queues the three
 * answers, read back in order, the GET_FREQ at the new parent's rate.
 *
 * ale-learn: CPSW9G learns a source address from a frame on port 5 (a
 * socket netdev), the ALE's age timer (AGING_CTRL 2: 10 ms at the
 * default 200 MHz ale-clock-hz) is armed and 4 ms of virtual time pass;
 * migrated, the destination has the learned entry, touched, and the
 * timer's remaining 6 ms: touched at +5 ms, untouched at +7 ms (one pass),
 * freed one period later. The qtest accelerator's virtual clock is not
 * migrated (accel/qtest/qtest.c's counter; a real accelerator's is, in
 * timers_state), so the test sets the destination's clock to the
 * source's before stepping; the timer's expiry is the migrated state.
 *
 * read-queue: answers waiting on the secure proxy's read thread. Three
 * requests are answered on the source and not read (the oldest answer in
 * the thread's version 1 fields, two in subsection
 * ti-sec-proxy/thread/queue), migrated; the destination reads all three
 * in order.
 *
 * mcan: main_mcan0 sends three classic frames to main_mcan1 on one
 * can-bus; main_mcan1 acknowledges the first. Migrated with two frames
 * in main_mcan1's RX FIFO0 (in its message RAM) and three elements in
 * main_mcan0's TX event FIFO, the destination has the same fill levels,
 * indices, IR bits, interrupt line and element contents; acknowledging
 * the second frame there, and a fourth frame sent on the destination,
 * show the FIFO state and the bus link work after the load.
 *
 * r5-running: with r5f=all (TCG, the tispl-mini firmware path, A72 CPU 0
 * in a WFI loop), MAIN R5FSS0 core 0 (processor 0x06, device 339) is
 * released with Linux's sequence and runs a counter loop from its ATCM
 * into DDR. The source is stopped and migrated; on the destination the
 * ATCM holds the program, after cont the counter rises again (the vCPU
 * and ti-dmsc/r5/run came across), GET_STATUS gives the boot vector and
 * the core not halted, and CORE_HALT from host 12 (the owner, from
 * ti-dmsc/r5) stops it: the counter stands, GET_STATUS shows WFI.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS        "-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define TISCI_HOST_A72_2    12
#define MSG_BYTES           60

#define AOP                 (1u << 1)
#define ACK                 (1u << 1)
#define DEVICE_EXCLUSIVE    (1u << 10)

#define VERSION             0x0002
#define SET_CLOCK           0x0100
#define GET_CLOCK           0x0101
#define SET_CLOCK_PARENT    0x0102
#define GET_CLOCK_PARENT    0x0103
#define GET_FREQ            0x010e
#define SET_DEVICE          0x0200
#define GET_DEVICE          0x0201

#define CTRL_MMR0           0x00100000ULL
#define ENET1_CTRL          0x4034
#define CLEC_EFR0           0x7800a000ULL
#define CLEC_ECR(j)         (0x78004000ULL + 0x10000ULL * (j))
#define CLEC_MRR(j)         (0x78001000ULL + 0x10000ULL * (j))
#define CLEC_ESR(j)         (0x78003000ULL + 0x10000ULL * (j))
#define CLEC_EDR1           0x7800b004ULL
#define A72SS0_C0_ECC       0x4d20010400ULL     /* DED_STATUS0 0x140 */
#define ESM0_RAW1           0x00700420ULL       /* inputs 32-63 */
#define ESM0_STS1           0x00700424ULL       /* R/W1TC */
#define ESM0_IN55           (1u << 23)
/* GICD_SPISR: the SPI input wires, bit n % 32 of word n / 32 (INTID n) */
#define GICD_SPI_WIRE(n)    (0x01800000ULL + 0xc080 + 4 * ((n) / 32))
#define MAIN_PMX0_BASE      0x0011c000ULL
#define SDHCI0_PHY_BASE     0x04f88000ULL
#define FSAS_BASE           0x47010000ULL
#define PHY_CTRL4           0x10c
#define MCU_I2C0_BASE       0x40b00000ULL
#define I2C_OA              0xa8
#define I2C_PSC             0xb0

/* TF-A's DMSC client: host 10, request thread 2, answers on thread 1 */
#define TFA_TX              2
#define TFA_RX              1
#define TISCI_HOST_TFA      10
#define PROC_REQUEST        0xc000
#define SET_CONFIG          0xc100
#define SET_CTRL            0xc101
#define GET_STATUS          0xc400
#define PROC_A72_1          33
#define BOOTVECTOR          0x0000000180123000ULL
#define CONFIG_FLAGS        0x00000003
#define CTRL_L2FLUSHREQ     0x00000100
#define ST_L2F_DONE         0x00000010

/* main_i2c0 (I2C v2 register layout) and the TCA6424 behind it */
#define I2C0_BASE           0x02000000ULL
#define I2C_V2_SYSC         0x10
#define I2C_V2_IRQSTATUS_RAW 0x24
#define I2C_V2_SYSS         0x90
#define I2C_V2_CNT          0x98
#define I2C_V2_DATA         0x9c
#define I2C_V2_CON          0xa4
#define I2C_V2_SA           0xac
#define I2C_SYSC_SRST       (1 << 1)
#define I2C_STAT_NACK       (1 << 1)
#define I2C_CON_EN          (1 << 15)
#define I2C_CON_MST         (1 << 10)
#define I2C_CON_TRX         (1 << 9)
#define I2C_CON_STP         (1 << 1)
#define I2C_CON_STT         (1 << 0)
#define EXP2_ADDR           0x22
#define TCA_AI_OUTPUT0      (0x80 | 0x04)
#define TCA_OUTPUTS         0x00a55aU

#define SPI0_BASE           0x02100000ULL
#define MCSPI_CHCONF1       (0x12c + 0x14 * 1)
#define CHCONF1_VAL         ((15u << 7) | (1u << 6) | (2u << 12) | (1u << 18))

#define CPSW9G              0x0c000000ULL
#define MDIO_CONTROL        0x00f04
#define MDIO_USER_ACCESS0   0x00f80
#define MDIO_ENABLE         (1u << 30)
#define UA_GO               (1u << 31)
#define UA_WRITE            (1u << 30)
#define UA_ACK              (1u << 29)
#define ALE_TBLCTL          0x3e020
#define ALE_TBLW2           0x3e034
#define ALE_TBLW1           0x3e038
#define ALE_TBLW0           0x3e03c
#define ALE_TBLCTL_WRITE    (1u << 31)
#define ALE_IDX             7
#define VSC_ADDR            0x11
#define VSC_ACTIPHY         20          /* extended page 1 */
#define VSC_ACTIPHY_VAL     0x0204
#define VSC_ANAR_VAL        0x0de1      /* reset 0x01e1 */
#define ALE_CONTROL         0x3e008
#define ALE_AGING_CTRL      0x3e014
#define ALE_PORTCTL(n)      (0x3e040 + 4 * (n))
#define ALE_CTL_ENABLE      (1u << 31)
#define ALE_CTL_CLEAR       (1u << 30)
#define ALE_PORT_FWD        3
#define NU_STAT_PORT_EN     0x20014
#define PN_MAC_CONTROL(n)   (0x22330 + 0x1000 * ((n) - 1))
#define MAC_UP              0xa1        /* GMII_EN | GIG | FULLDUPLEX */
#define LEARN_PORT          5
#define AGE_PERIOD_NS       (10 * 1000 * 1000)

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type, uint32_t flags, uint32_t dev)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = TISCI_HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], flags | AOP);
    stl_le_p(&m.b[8], dev);
    return m;
}

static void send_words(QTestState *qts, const Msg *req, int from, int to)
{
    for (int i = from; i < to; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
}

static void wait_reply(QTestState *qts)
{
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
}

static Msg read_reply(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return resp;
}

static Msg xfer(QTestState *qts, const Msg *req)
{
    send_words(qts, req, 0, MSG_BYTES / 4);
    wait_reply(qts);
    return read_reply(qts, req);
}

static bool acked(const Msg *r)
{
    return ldl_le_p(&r->b[4]) & ACK;
}

static Msg clk_req(uint16_t type, uint32_t dev, uint8_t clk)
{
    Msg m = msg(type, 0, dev);

    m.b[12] = clk;
    return m;
}

static void get_device(QTestState *qts, uint32_t id, uint8_t *prog,
                       uint8_t *cur)
{
    Msg req = msg(GET_DEVICE, 0, id);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    *prog = r.b[16];
    *cur = r.b[17];
}

static uint8_t get_clock_parent(QTestState *qts, uint32_t dev, uint8_t clk)
{
    Msg req = clk_req(GET_CLOCK_PARENT, dev, clk);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    return r.b[8];
}

static uint8_t get_clock_state(QTestState *qts, uint32_t dev, uint8_t clk)
{
    Msg req = clk_req(GET_CLOCK, dev, clk);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    return r.b[8];
}

static uint64_t get_freq(QTestState *qts, uint32_t dev, uint8_t clk)
{
    Msg req = clk_req(GET_FREQ, dev, clk);
    Msg r = xfer(qts, &req);

    g_assert_true(acked(&r));
    return ldq_le_p(&r.b[8]);
}

/* A request of TF-A's: secure header word 0, then the TISCI message. */
static Msg tfa_xfer(QTestState *qts, uint16_t type, const uint8_t *pl,
                    size_t n)
{
    static uint8_t seq;
    uint8_t b[MSG_BYTES] = { 0 };
    Msg r;

    stw_le_p(&b[4], type);
    b[6] = TISCI_HOST_TFA;
    b[7] = ++seq;
    stl_le_p(&b[8], AOP);
    memcpy(&b[12], pl, n);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TFA_TX) + 4 + 4 * i, ldl_le_p(&b[4 * i]));
    }
    for (int i = 0; i < 100 &&
         !(qtest_readl(qts, SP_RT(TFA_RX)) & 0xff); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TFA_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i], qtest_readl(qts, SP_TARGET(TFA_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[4]), ==, type);
    g_assert_cmpuint(r.b[7], ==, seq);
    g_assert_true(ldl_le_p(&r.b[8]) & ACK);
    return r;
}

static void exp2_tx(QTestState *qts, const uint8_t *b, int n, bool stop)
{
    qtest_writew(qts, I2C0_BASE + I2C_V2_SA, EXP2_ADDR);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, I2C0_BASE + I2C_V2_DATA, b[i]);
    }
    g_assert_cmphex(qtest_readw(qts, I2C0_BASE + I2C_V2_IRQSTATUS_RAW) &
                    I2C_STAT_NACK, ==, 0);
}

static uint32_t exp2_outputs(QTestState *qts)
{
    uint8_t cmd = TCA_AI_OUTPUT0;
    uint32_t v = 0;

    exp2_tx(qts, &cmd, 1, false);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CNT, 3);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < 3; i++) {
        v |= (qtest_readw(qts, I2C0_BASE + I2C_V2_DATA) & 0xff) << (8 * i);
    }
    return v;
}

static uint32_t mdio_xfer(QTestState *qts, bool write, unsigned reg,
                          uint16_t data)
{
    uint32_t v;

    qtest_writel(qts, CPSW9G + MDIO_USER_ACCESS0,
                 UA_GO | (write ? UA_WRITE : 0) | (reg << 21) |
                 (VSC_ADDR << 16) | data);
    v = qtest_readl(qts, CPSW9G + MDIO_USER_ACCESS0);
    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_ACK);
    return v & 0xffff;
}

static void ale_read_at(QTestState *qts, unsigned idx, uint32_t *e)
{
    qtest_writel(qts, CPSW9G + ALE_TBLCTL, idx);
    e[0] = qtest_readl(qts, CPSW9G + ALE_TBLW0);
    e[1] = qtest_readl(qts, CPSW9G + ALE_TBLW1);
    e[2] = qtest_readl(qts, CPSW9G + ALE_TBLW2);
}

static void ale_read(QTestState *qts, uint32_t *e)
{
    ale_read_at(qts, ALE_IDX, e);
}

static const char *migration_status(QTestState *qts)
{
    static char buf[32];
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
    QDict *ret = qdict_get_qdict(rsp, "return");

    g_assert(ret);
    g_strlcpy(buf, qdict_haskey(ret, "status") ?
              qdict_get_str(ret, "status") : "none", sizeof(buf));
    qobject_unref(rsp);
    return buf;
}

static void wait_migration(QTestState *qts)
{
    for (int i = 0; i < 30000; i++) {
        const char *st = migration_status(qts);

        g_assert_cmpstr(st, !=, "failed");
        if (!strcmp(st, "completed")) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_not_reached();
}

static void test_migrate(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;
    Msg req, r, pending, partial;
    uint8_t prog, cur, pl[17];
    /* an ALE unicast address entry (type 1), 02:00:00:00:00:42 */
    static const uint32_t ale_e[3] = { 0x00000042, 0x10000200, 0x0 };
    uint32_t e[3];

    g_assert(dir);
    src = qtest_init(MACHINE_ARGS);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");

    /* Drain anything queued at reset on the reply thread. */
    while (qtest_readl(src, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(src, SP_TARGET(TISCI_RX) + 0x3c);
    }

    /* DMSC state, from reset values that differ from the set ones. */
    get_device(src, 395, &prog, &cur);
    g_assert_cmpuint(prog, ==, 0);
    g_assert_cmpuint(cur, ==, 0);
    req = msg(SET_DEVICE, DEVICE_EXCLUSIVE, 395);
    req.b[16] = 2;
    r = xfer(src, &req);
    g_assert_true(acked(&r));

    g_assert_cmpuint(get_clock_state(src, 395, 0), !=, 2);
    req = clk_req(SET_CLOCK, 395, 0);
    req.b[13] = 2;
    r = xfer(src, &req);
    g_assert_true(acked(&r));

    g_assert_cmpuint(get_clock_parent(src, 161, 7), !=, 9);
    req = clk_req(SET_CLOCK_PARENT, 161, 7);
    req.b[13] = 9;
    r = xfer(src, &req);
    g_assert_true(acked(&r));
    g_assert_cmpuint(get_freq(src, 161, 7), ==, 166666666);

    /* Processor 33 owned by TF-A, with vector, config and L2FLUSHREQ. */
    while (qtest_readl(src, SP_RT(TFA_RX)) & 0xff) {
        qtest_readl(src, SP_TARGET(TFA_RX) + 0x3c);
    }
    memset(pl, 0, sizeof(pl));
    pl[0] = PROC_A72_1;
    tfa_xfer(src, PROC_REQUEST, pl, 1);
    stl_le_p(&pl[1], (uint32_t)BOOTVECTOR);
    stl_le_p(&pl[5], BOOTVECTOR >> 32);
    stl_le_p(&pl[9], CONFIG_FLAGS);
    tfa_xfer(src, SET_CONFIG, pl, 17);
    memset(pl + 1, 0, sizeof(pl) - 1);
    stl_le_p(&pl[1], CTRL_L2FLUSHREQ);
    tfa_xfer(src, SET_CTRL, pl, 9);
    req = msg(PROC_REQUEST, 0, 0);
    req.b[8] = PROC_A72_1;
    r = xfer(src, &req);
    g_assert_false(acked(&r));

    /* TCA6424 outputs (reset 0xffffff), McSPI CHCONF, ALE, VSC8514 page */
    qtest_writew(src, I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(src, I2C0_BASE + I2C_V2_SYSS);
    {
        uint8_t b[4] = { TCA_AI_OUTPUT0, TCA_OUTPUTS & 0xff,
                         (TCA_OUTPUTS >> 8) & 0xff, TCA_OUTPUTS >> 16 };

        g_assert_cmphex(exp2_outputs(src), ==, 0xffffff);
        exp2_tx(src, b, 4, true);
        g_assert_cmphex(exp2_outputs(src), ==, TCA_OUTPUTS);
    }
    qtest_writel(src, SPI0_BASE + MCSPI_CHCONF1, CHCONF1_VAL);
    g_assert_cmphex(qtest_readl(src, SPI0_BASE + MCSPI_CHCONF1), ==,
                    CHCONF1_VAL);
    qtest_writel(src, CPSW9G + ALE_TBLW0, ale_e[0]);
    qtest_writel(src, CPSW9G + ALE_TBLW1, ale_e[1]);
    qtest_writel(src, CPSW9G + ALE_TBLW2, ale_e[2]);
    qtest_writel(src, CPSW9G + ALE_TBLCTL, ALE_TBLCTL_WRITE | ALE_IDX);
    ale_read(src, e);
    g_assert_cmpmem(e, sizeof(e), ale_e, sizeof(ale_e));
    qtest_writel(src, CPSW9G + MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(mdio_xfer(src, false, 31, 0), ==, 0);
    mdio_xfer(src, true, 31, 1);
    g_assert_cmphex(mdio_xfer(src, false, 31, 0), ==, 1);
    /* ext1 20 resets to 0xa004 (VMDS-10446 Table 45, vsc8514-core.c) */
    g_assert_cmphex(mdio_xfer(src, false, VSC_ACTIPHY, 0), ==, 0xa004);
    g_assert_cmphex(mdio_xfer(src, false, 4, 0), ==, 0x01e1);
    mdio_xfer(src, true, VSC_ACTIPHY, VSC_ACTIPHY_VAL);
    mdio_xfer(src, true, 4, VSC_ANAR_VAL);
    g_assert_cmphex(mdio_xfer(src, false, VSC_ACTIPHY, 0), ==,
                    VSC_ACTIPHY_VAL);

    /* A reply left unread, and a request short of its committing word. */
    pending = msg(VERSION, 0, 0);
    send_words(src, &pending, 0, MSG_BYTES / 4);
    wait_reply(src);
    partial = msg(GET_DEVICE, 0, 395);
    send_words(src, &partial, 0, MSG_BYTES / 4 - 1);

    /* Registers that hold what is written. */
    qtest_writel(src, CTRL_MMR0 + ENET1_CTRL, 0x12);
    qtest_writel(src, MAIN_PMX0_BASE + 0x40, 0x0005000b);
    qtest_writel(src, SDHCI0_PHY_BASE + PHY_CTRL4, 0x00100310);
    qtest_writel(src, FSAS_BASE + 0x08, 0x00c0ffee);            /* FRAG_ADR */
    qtest_writel(src, FSAS_BASE + 0x34, 1);                     /* RGSIZ */
    qtest_writel(src, FSAS_BASE + 0x04, 1);                     /* ECC_EN */
    qtest_writel(src, 0x400000104ULL, 0);       /* region 0: not aligned */
    g_assert_cmphex(qtest_readl(src, FSAS_BASE + 0x78), ==, 0x80001000);
    qtest_writew(src, MCU_I2C0_BASE + I2C_OA, 0x0155);
    qtest_writew(src, MCU_I2C0_BASE + I2C_PSC, 0x0009);
    qtest_writel(src, CTRL_MMR0 + 0x100, 1);            /* IPC_SET0 */
    qtest_writel(src, CTRL_MMR0 + 0x104, 1);            /* IPC_SET1 */
    g_assert_cmphex(qtest_readl(src, CLEC_EFR0), ==, 0x5);
    qtest_writel(src, CLEC_MRR(45), 0xc1000700);   /* ESE, RTMAP 0, EXT 7 */
    qtest_writel(src, CLEC_ESR(45), 1);
    qtest_writel(src, CLEC_MRR(300), 0xc1020500);  /* ESE, RTMAP 2, EXT 5 */
    qtest_writel(src, CLEC_ESR(300), 1);
    g_assert_cmphex(qtest_readl(src, CLEC_EDR1), ==, (1u << 13));
    g_assert_cmphex(qtest_readl(src, GICD_SPI_WIRE(517)) & (1u << 5), ==,
                    (1u << 5));
    qtest_writel(src, A72SS0_C0_ECC + 0x180, 1);       /* DED_ENABLE_SET0 */
    qtest_writel(src, A72SS0_C0_ECC + 0x140, 1);       /* DED_STATUS0 */
    g_assert_cmphex(qtest_readl(src, ESM0_RAW1) & ESM0_IN55, ==, ESM0_IN55);
    g_assert_cmphex(qtest_readl(src, CTRL_MMR0 + ENET1_CTRL), ==, 0x12);
    g_assert_cmphex(qtest_readw(src, MCU_I2C0_BASE + I2C_OA), ==, 0x0155);
    g_assert_cmphex(qtest_readw(src, MCU_I2C0_BASE + I2C_PSC), ==, 0x0009);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    /* The unread reply, then the request committed here. */
    g_assert_cmpuint(qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff, >, 0);
    r = read_reply(dst, &pending);
    g_assert_true(acked(&r));
    send_words(dst, &partial, MSG_BYTES / 4 - 1, MSG_BYTES / 4);
    wait_reply(dst);
    r = read_reply(dst, &partial);
    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[16], ==, 2);

    get_device(dst, 395, &prog, &cur);
    g_assert_cmpuint(prog, ==, 2);
    g_assert_cmpuint(cur, ==, 1);
    g_assert_cmpuint(get_clock_state(dst, 395, 0), ==, 2);
    g_assert_cmpuint(get_clock_parent(dst, 161, 7), ==, 9);
    g_assert_cmpuint(get_freq(dst, 161, 7), ==, 166666666);

    g_assert_cmphex(qtest_readl(dst, CTRL_MMR0 + ENET1_CTRL), ==, 0x12);
    g_assert_cmphex(qtest_readl(dst, MAIN_PMX0_BASE + 0x40), ==, 0x0005000b);
    g_assert_cmphex(qtest_readl(dst, SDHCI0_PHY_BASE + PHY_CTRL4), ==,
                    0x00100310);
    g_assert_cmphex(qtest_readl(dst, FSAS_BASE + 0x08), ==, 0x00c0ffee);
    g_assert_cmphex(qtest_readl(dst, FSAS_BASE + 0x34), ==, 1);
    g_assert_cmphex(qtest_readl(dst, FSAS_BASE + 0x14), ==, 4);
    g_assert_cmphex(qtest_readl(dst, FSAS_BASE + 0x78), ==, 0x80001000);
    g_assert_cmphex(qtest_readw(dst, MCU_I2C0_BASE + I2C_OA), ==, 0x0155);
    g_assert_cmphex(qtest_readw(dst, MCU_I2C0_BASE + I2C_PSC), ==, 0x0009);
    g_assert_cmphex(qtest_readl(dst, CLEC_EFR0), ==, 0x5);
    g_assert_cmphex(qtest_readl(dst, CTRL_MMR0 + 0x180), ==, 1);
    qtest_writel(dst, CLEC_ECR(0), 1);
    g_assert_cmphex(qtest_readl(dst, CLEC_EFR0), ==, 0x5);
    qtest_writel(dst, CTRL_MMR0 + 0x180, 1);            /* IPC_CLR0 */
    qtest_writel(dst, CLEC_ECR(0), 1);
    g_assert_cmphex(qtest_readl(dst, CLEC_EFR0), ==, 0x4);
    g_assert_cmphex(qtest_readl(dst, CLEC_EDR1), ==, (1u << 13));
    g_assert_cmphex(qtest_readl(dst, GICD_SPI_WIRE(517)) & (1u << 5), ==,
                    (1u << 5));
    qtest_writel(dst, CLEC_ECR(300), 1);
    g_assert_cmphex(qtest_readl(dst, GICD_SPI_WIRE(517)) & (1u << 5), ==, 0);
    qtest_writel(dst, ESM0_STS1, ESM0_IN55);
    g_assert_cmphex(qtest_readl(dst, ESM0_RAW1) & ESM0_IN55, ==, ESM0_IN55);
    qtest_writel(dst, A72SS0_C0_ECC + 0x1c0, 1);       /* DED_ENABLE_CLR0 */
    qtest_writel(dst, ESM0_STS1, ESM0_IN55);
    g_assert_cmphex(qtest_readl(dst, ESM0_RAW1) & ESM0_IN55, ==, 0);

    memset(pl, 0, sizeof(pl));
    pl[0] = PROC_A72_1;
    r = tfa_xfer(dst, GET_STATUS, pl, 1);
    g_assert_cmpuint(r.b[12], ==, PROC_A72_1);
    g_assert_cmphex((uint32_t)ldl_le_p(&r.b[13]) |
                    (uint64_t)(uint32_t)ldl_le_p(&r.b[17]) << 32,
                    ==, BOOTVECTOR);
    g_assert_cmphex(ldl_le_p(&r.b[21]), ==, CONFIG_FLAGS);
    g_assert_cmphex(ldl_le_p(&r.b[25]), ==, CTRL_L2FLUSHREQ);
    g_assert_cmphex(ldl_le_p(&r.b[29]) & ST_L2F_DONE, ==, ST_L2F_DONE);
    req = msg(PROC_REQUEST, 0, 0);
    req.b[8] = PROC_A72_1;
    r = xfer(dst, &req);
    g_assert_false(acked(&r));

    g_assert_cmphex(exp2_outputs(dst), ==, TCA_OUTPUTS);
    g_assert_cmphex(qtest_readl(dst, SPI0_BASE + MCSPI_CHCONF1), ==,
                    CHCONF1_VAL);
    ale_read(dst, e);
    g_assert_cmpmem(e, sizeof(e), ale_e, sizeof(ale_e));
    g_assert_cmphex(mdio_xfer(dst, false, 31, 0), ==, 1);
    g_assert_cmphex(mdio_xfer(dst, false, VSC_ACTIPHY, 0), ==,
                    VSC_ACTIPHY_VAL);
    g_assert_cmphex(mdio_xfer(dst, false, 4, 0), ==, VSC_ANAR_VAL);
    mdio_xfer(dst, true, 31, 0);
    g_assert_cmphex(mdio_xfer(dst, false, 4, 0), ==, VSC_ANAR_VAL);
    g_assert_cmphex(mdio_xfer(dst, false, VSC_ACTIPHY, 0), ==, 0);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

static void test_queue(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;
    Msg req[3], r;

    g_assert(dir);
    src = qtest_init(MACHINE_ARGS);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");
    while (qtest_readl(src, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(src, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_cmpuint(get_clock_parent(src, 161, 7), !=, 9);

    qtest_qmp_assert_success(src, "{ 'execute': 'stop' }");
    req[0] = clk_req(SET_CLOCK_PARENT, 161, 7);
    req[0].b[13] = 9;
    req[1] = clk_req(GET_CLOCK_PARENT, 161, 7);
    req[2] = clk_req(GET_FREQ, 161, 7);
    for (int i = 0; i < 3; i++) {
        send_words(src, &req[i], 0, MSG_BYTES / 4);
    }
    /* Stopped: nothing answered, all three wait in the queue. */
    g_assert_cmpuint(qtest_readl(src, SP_RT(TISCI_RX)) & 0xff, ==, 0);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    g_assert_cmpuint(qtest_readl(src, SP_RT(TISCI_RX)) & 0xff, ==, 0);
    qtest_quit(src);

    g_assert_cmpuint(qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff, ==, 0);
    qtest_qmp_assert_success(dst, "{ 'execute': 'cont' }");
    /*
     * The secure proxy's read thread queues the three answers: read in
     * order, the GET_FREQ at the new parent's rate (the SET ran before it).
     */
    for (int i = 0; i < 100; i++) {
        if ((qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff) >= 3) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff, ==, 3);
    r = read_reply(dst, &req[0]);
    g_assert_true(acked(&r));
    g_assert_cmpuint(qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff, ==, 2);
    r = read_reply(dst, &req[1]);
    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 9);
    r = read_reply(dst, &req[2]);
    g_assert_true(acked(&r));
    g_assert_cmpuint(ldq_le_p(&r.b[8]), ==, 166666666);
    g_assert_cmpuint(qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff, ==, 0);
    g_assert_cmpuint(get_clock_parent(dst, 161, 7), ==, 9);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * RM_UDMAP_FLOW_DELEGATE's delegation (vmstate subsection
 * ti-dmsc/flow-delegates): A72_2 gives its common flow 82 of the main
 * UDMAP (319) to TF-A's host 10; after the migration TF-A may still
 * configure it (tfa_xfer() asserts the ACK).
 */
static void test_flow_delegate(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    const uint8_t flow_cfg[] = { 0, 0, 0, 0, 319 & 0xff, 319 >> 8, 82, 0 };
    QTestState *src, *dst;
    Msg m;

    g_assert(dir);
    src = qtest_init(MACHINE_ARGS);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");
    while (qtest_readl(src, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(src, SP_TARGET(TISCI_RX) + 0x3c);
    }
    m = msg(0x1234, 0, 1);              /* valid: delegated_host */
    stw_le_p(&m.b[12], 319);
    stw_le_p(&m.b[14], 82);
    m.b[16] = TISCI_HOST_TFA;
    m = xfer(src, &m);
    g_assert_true(acked(&m));
    tfa_xfer(src, 0x1230, flow_cfg, sizeof(flow_cfg));

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    tfa_xfer(dst, 0x1230, flow_cfg, sizeof(flow_cfg));
    qtest_quit(dst);
    unlink(sock);
    rmdir(dir);
}

static void test_read_queue(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;
    Msg req[3], r;

    g_assert(dir);
    src = qtest_init(MACHINE_ARGS);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");
    while (qtest_readl(src, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(src, SP_TARGET(TISCI_RX) + 0x3c);
    }

    req[0] = msg(VERSION, 0, 0);
    req[1] = clk_req(GET_CLOCK_PARENT, 161, 7);
    req[2] = msg(GET_DEVICE, 0, 395);
    for (int i = 0; i < 3; i++) {
        send_words(src, &req[i], 0, MSG_BYTES / 4);
    }
    for (int i = 0; i < 100; i++) {
        if ((qtest_readl(src, SP_RT(TISCI_RX)) & 0xff) >= 3) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(src, SP_RT(TISCI_RX)) & 0xff, ==, 3);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    for (int i = 0; i < 3; i++) {
        g_assert_cmpuint(qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff, ==,
                         3 - i);
        r = read_reply(dst, &req[i]);
        g_assert_true(acked(&r));
    }
    g_assert_cmpuint(qtest_readl(dst, SP_RT(TISCI_RX)) & 0xff, ==, 0);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/* -nic: MCU CPSW, main CPSW1, CPSW9G ports 1-4 (no PHY), port 5 on @fd */
#define MCAN_SS(n)          (0x02700000ULL + (n) * 0x10000)
#define MCAN(n, off)        (MCAN_SS(n) + 0x1000 + (off))
#define MCAN_RAM(n, off)    (MCAN_SS(n) + 0x8000 + (off))
#define MCAN_ARGS           "-object can-bus,id=canbus -global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off," \
                            "mcan-main0-bus=canbus,mcan-main1-bus=canbus " \
                            "-global m_can.timing=instant"
#define MCAN_RXF0_OFF       0x0400
#define MCAN_TXE_OFF        0x3a00
#define MCAN_TXB_OFF        0x3b00
#define MCAN_ELEM           72

static void mcan_config(QTestState *q, int n)
{
    qtest_writel(q, MCAN(n, 0x18), 1);                 /* CCCR INIT */
    qtest_writel(q, MCAN(n, 0x18), 3);                 /* INIT | CCE */
    qtest_writel(q, MCAN(n, 0xa0), MCAN_RXF0_OFF | 64 << 16);
    qtest_writel(q, MCAN(n, 0xbc), 0x777);             /* RXESC */
    qtest_writel(q, MCAN(n, 0xf0), MCAN_TXE_OFF | 32 << 16);
    qtest_writel(q, MCAN(n, 0xc0), MCAN_TXB_OFF | 32 << 24);
    qtest_writel(q, MCAN(n, 0xc8), 7);                 /* TXESC */
    qtest_writel(q, MCAN(n, 0x54), 0x3fffffff);        /* IE */
    qtest_writel(q, MCAN(n, 0x5c), 1);                 /* ILE */
    qtest_writel(q, MCAN(n, 0x18), 0);                 /* run */
}

static void mcan_send(QTestState *q, int n, uint32_t id, uint32_t data)
{
    int put = (qtest_readl(q, MCAN(n, 0xc4)) >> 16) & 0x1f;

    qtest_writel(q, MCAN_RAM(n, MCAN_TXB_OFF + put * MCAN_ELEM), id << 18);
    qtest_writel(q, MCAN_RAM(n, MCAN_TXB_OFF + put * MCAN_ELEM + 4),
                 1 << 23 | 4 << 16);           /* EFC, DLC 4 */
    qtest_writel(q, MCAN_RAM(n, MCAN_TXB_OFF + put * MCAN_ELEM + 8), data);
    qtest_writel(q, MCAN(n, 0xd0), 1u << put);         /* TXBAR */
}

/*
 * irq: check the int0 line too. The qtest intercept replaces the GIC's
 * inputs and sees only qemu_set_irq() calls, none of which a load makes
 * (the level is the GIC's migrated state), so the destination's line is
 * checked only after the model drives it again.
 */
static void mcan_check(QTestState *q, uint32_t rxf0s, uint32_t first,
                       bool irq)
{
    uint32_t get = (rxf0s >> 8) & 0x3f;

    g_assert_cmphex(qtest_readl(q, MCAN(1, 0xa4)), ==, rxf0s);
    g_assert_cmphex(qtest_readl(q, MCAN(1, 0x50)) & 1, ==, 1);  /* RF0N */
    if (irq) {
        g_assert_true(qtest_get_irq(q, 156 + 3 - 32));
    }
    for (uint32_t i = 0; i < (rxf0s & 0x7f); i++) {
        uint32_t e = MCAN_RXF0_OFF + (get + i) % 64 * MCAN_ELEM;

        g_assert_cmphex(qtest_readl(q, MCAN_RAM(1, e)), ==,
                        (0x100 + first + i) << 18);
        g_assert_cmphex(qtest_readl(q, MCAN_RAM(1, e + 8)), ==,
                        0xcafe0000 + first + i);
    }
}

static void test_mcan(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;

    g_assert(dir);
    src = qtest_init(MCAN_ARGS);
    dst = qtest_init(MCAN_ARGS " -incoming defer");
    qtest_irq_intercept_in(src, "/machine/soc/gic");
    qtest_irq_intercept_in(dst, "/machine/soc/gic");
    mcan_config(src, 0);
    mcan_config(src, 1);
    for (int i = 0; i < 3; i++) {
        mcan_send(src, 0, 0x100 + i, 0xcafe0000 + i);
    }
    qtest_writel(src, MCAN(1, 0xa8), 0);               /* RXF0A */
    /* fill 2, get 1, put 3 */
    mcan_check(src, 2 | 1 << 8 | 3 << 16, 1, true);
    g_assert_cmphex(qtest_readl(src, MCAN(0, 0xf4)) & 0x3f, ==, 3);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    mcan_check(dst, 2 | 1 << 8 | 3 << 16, 1, false);
    g_assert_cmphex(qtest_readl(dst, MCAN(0, 0xf4)) & 0x3f, ==, 3);
    g_assert_cmphex(qtest_readl(dst, MCAN_RAM(0, MCAN_TXE_OFF +
                                              2 * 8)), ==, 0x102 << 18);
    qtest_writel(dst, MCAN(1, 0xa8), 1);
    mcan_check(dst, 1 | 2 << 8 | 3 << 16, 2, false);
    mcan_send(dst, 0, 0x103, 0xcafe0003);
    mcan_check(dst, 2 | 2 << 8 | 4 << 16, 2, true);
    g_assert_cmphex(qtest_readl(dst, MCAN(0, 0xf4)) & 0x3f, ==, 4);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

#define GTC_PUSHEVT         0x00a80008ULL
#define GTC_CNTCR           0x00a90000ULL
#define GTC_CNTCV_LO        0x00a90008ULL
#define TIMESYNC_MUXCNTL_26 (0x00a40000ULL + 0x4 + 4 * 26)
#define CPTS9G              (0x0c000000ULL + 0x3d000)

/* the ns that @counts GTC_CLK edges take, rounded up */
static int64_t gtc_ns(uint64_t hz, uint64_t counts)
{
    return (counts * 1000000000ULL + hz - 1) / hz;
}

/* one HW1 push event of CPSW9G's CPTS: its time stamp (EVENT_0, _3; RCLK) */
static uint64_t cpts_hw1_pop(QTestState *qts)
{
    uint64_t ts;

    g_assert_cmphex(qtest_readl(qts, CPTS9G + 0x20) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS9G + 0x38) & 0x1ff00000, ==,
                    (3 << 20) | (1 << 24));
    ts = qtest_readl(qts, CPTS9G + 0x34) |
         (uint64_t)qtest_readl(qts, CPTS9G + 0x40) << 32;
    qtest_writel(qts, CPTS9G + 0x30, 1);
    return ts;
}

static void test_gtc_push(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    const uint64_t half = 1ULL << 19;
    QTestState *src, *dst;
    uint64_t hz, t1, t2;
    int64_t t0, now;

    g_assert(dir);
    src = qtest_init(MACHINE_ARGS);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");
    /* GTC_CLK over 1 ms (the GTC is off at reset with no boot code) */
    qtest_writel(src, GTC_CNTCR, 1);
    qtest_clock_step(src, 1000000);
    hz = qtest_readl(src, GTC_CNTCV_LO) * 1000ULL;
    g_assert_cmpuint(hz, >, 0);
    qtest_writel(src, GTC_CNTCR, 0);
    qtest_writel(src, GTC_CNTCV_LO, 0);

    qtest_writel(src, TIMESYNC_MUXCNTL_26, (1u << 16) | 1);
    qtest_writel(src, CPTS9G + 0x04, 1 | (1 << 5) | (1 << 8)); /* MODE64 */
    qtest_writel(src, GTC_PUSHEVT, 19);
    t0 = qtest_clock_step(src, 1);    /* a step of 0 fails: now + 1 */
    qtest_writel(src, GTC_CNTCR, 1);
    /* past the first rise (2^19), high until 2^20 */
    now = qtest_clock_step(src, gtc_ns(hz, half + half / 2));
    t1 = cpts_hw1_pop(src);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    qtest_clock_set(dst, now);
    g_assert_cmphex(qtest_readl(dst, GTC_PUSHEVT), ==, 19);
    g_assert_cmphex(qtest_readl(dst, CPTS9G + 0x20) & 1, ==, 0);
    /* the fall at 2^20, then the rise at 3 * 2^19 and not before */
    qtest_clock_set(dst, t0 + gtc_ns(hz, 3 * half) - 1);
    g_assert_cmphex(qtest_readl(dst, CPTS9G + 0x20) & 1, ==, 0);
    qtest_clock_step(dst, 1);
    t2 = cpts_hw1_pop(dst);
    g_assert_cmpuint(t2, >, t1);
    g_assert_cmphex(qtest_readl(dst, CPTS9G + 0x20) & 1, ==, 0);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

static QTestState *learn_init(int fd, bool incoming)
{
    return qtest_initf("%s -nic user,id=mcunet -nic user,id=mainnet"
                       " -nic user,id=c9p1 -nic user,id=c9p2"
                       " -nic user,id=c9p3 -nic user,id=c9p4"
                       " -nic socket,id=c9p5,fd=%d%s", MACHINE_ARGS, fd,
                       incoming ? " -incoming defer" : "");
}

static void test_ale_learn(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    /*
     * 02:00:00:00:00:05 learned on port 5: type ADDR (bits 61:60 = 1),
     * unicast type touched (63:62 = 3) or untouched (1), port at 66 (4
     * bits on CPSW9G's 9 ports)
     */
    static const uint32_t touched[3] = { 0x00000005, 0xd0000200,
                                         LEARN_PORT << 2 };
    static const uint32_t untouched[3] = { 0x00000005, 0x50000200,
                                           LEARN_PORT << 2 };
    static const uint32_t freed[3] = { 0, 0, 0 };
    uint8_t frame[4 + 60] = { 0 };
    QTestState *src, *dst;
    int ss[2], ds[2];
    int64_t t;
    uint32_t e[3];

    g_assert(dir);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, ss), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, ds), ==, 0);
    src = learn_init(ss[1], false);
    dst = learn_init(ds[1], true);
    close(ss[1]);
    close(ds[1]);

    /* the ALE on, not VLAN aware; port 5 forwarding, its MAC up */
    qtest_writel(src, CPSW9G + NU_STAT_PORT_EN, 1u << LEARN_PORT);
    qtest_writel(src, CPSW9G + ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_CLEAR);
    qtest_writel(src, CPSW9G + ALE_CONTROL, ALE_CTL_ENABLE);
    qtest_writel(src, CPSW9G + ALE_PORTCTL(0), ALE_PORT_FWD);
    qtest_writel(src, CPSW9G + ALE_PORTCTL(LEARN_PORT), ALE_PORT_FWD);
    qtest_writel(src, CPSW9G + PN_MAC_CONTROL(LEARN_PORT), MAC_UP);
    ale_read_at(src, 0, e);
    g_assert_cmpmem(e, sizeof(e), freed, sizeof(freed));

    /* a broadcast from 02:00:00:00:00:05, -netdev socket's framing */
    stl_be_p(frame, 60);
    memset(frame + 4, 0xff, 6);
    frame[4 + 6] = 0x02;
    frame[4 + 11] = LEARN_PORT;
    frame[4 + 12] = 0x08;
    g_assert_cmpint(write(ss[0], frame, sizeof(frame)), ==, sizeof(frame));
    for (int i = 0; i < 500; i++) {
        ale_read_at(src, 0, e);
        if (e[0] || e[1] || e[2]) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpmem(e, sizeof(e), touched, sizeof(touched));

    /* the age timer armed, 4 of its 10 ms passed on the source */
    qtest_writel(src, CPSW9G + ALE_AGING_CTRL, 2);
    t = qtest_clock_step(src, 4 * 1000 * 1000);
    ale_read_at(src, 0, e);
    g_assert_cmpmem(e, sizeof(e), touched, sizeof(touched));

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    ale_read_at(dst, 0, e);
    g_assert_cmpmem(e, sizeof(e), touched, sizeof(touched));
    g_assert_cmphex(qtest_readl(dst, CPSW9G + ALE_AGING_CTRL), ==, 2);
    /* the source's virtual time (see the header comment) */
    g_assert_cmpint(qtest_clock_set(dst, t), ==, t);
    qtest_clock_step(dst, 5 * 1000 * 1000);
    ale_read_at(dst, 0, e);
    g_assert_cmpmem(e, sizeof(e), touched, sizeof(touched));
    qtest_clock_step(dst, 2 * 1000 * 1000);
    ale_read_at(dst, 0, e);
    g_assert_cmpmem(e, sizeof(e), untouched, sizeof(untouched));
    qtest_clock_step(dst, AGE_PERIOD_NS);
    ale_read_at(dst, 0, e);
    g_assert_cmpmem(e, sizeof(e), freed, sizeof(freed));
    qtest_quit(dst);

    close(ss[0]);
    close(ds[0]);
    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * main-reset: the SoC container's own state (vmstate "ti-j784s4"). On the
 * source a SW_MAIN_WARMRST sets RESET_SRC_STAT bit 1 (SW_MAIN_WARMRST);
 * then, with POR_RST_ISO_DONE_Z set and MAIN_POR_TO_CTRL 5 (500 us), a
 * SW_MAIN_POR is held (TRM 5.3.7.4): migrated 200 us into the hold. The
 * destination reads RESET_SRC_STAT 2h and TIMER0's TLDR as written (no
 * reset yet); at the source's time plus 400 us the held PORz times out
 * (the migrated latch, cause and timer): TLDR back to 0, RESET_SRC_STAT
 * 0Ah (the warm reset's bit kept, SW_MAIN_POR's added), WKUP_ESM0 event
 * 17 (PORZ_TIMEOUT) raised.
 */
#define WKUP_CTRL           0x43000000ULL
#define RESET_SRC_STAT      (WKUP_CTRL + 0x50)
#define MAIN_POR_TO_CTRL    (WKUP_CTRL + 0x18104)
#define POR_RST_CTRL        (WKUP_CTRL + 0x18170)
#define MAIN_WARM_RST       (WKUP_CTRL + 0x18174)
#define TIMER0_TLDR         (0x02400000ULL + 0x40)
#define WKUP_ESM_RAW0       (0x42080000ULL + 0x400)

static void test_main_reset(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;
    int64_t t;

    g_assert(dir);
    src = qtest_init(MACHINE_ARGS);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");

    qtest_writel(src, MAIN_WARM_RST, 0x60000);
    qtest_clock_step(src, 1000);
    g_assert_cmphex(qtest_readl(src, RESET_SRC_STAT), ==, 0x2);
    qtest_writel(src, TIMER0_TLDR, 0x5a);
    qtest_writel(src, POR_RST_CTRL, 0xf0001);
    qtest_writel(src, MAIN_POR_TO_CTRL, 5);
    qtest_writel(src, POR_RST_CTRL, 0x60001);
    t = qtest_clock_step(src, 200 * 1000);
    g_assert_cmphex(qtest_readl(src, TIMER0_TLDR), ==, 0x5a);
    g_assert_cmphex(qtest_readl(src, RESET_SRC_STAT), ==, 0x2);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    g_assert_cmphex(qtest_readl(dst, RESET_SRC_STAT), ==, 0x2);
    g_assert_cmphex(qtest_readl(dst, TIMER0_TLDR), ==, 0x5a);
    g_assert_cmphex(qtest_readl(dst, WKUP_ESM_RAW0) & (1u << 17), ==, 0);
    /* the source's virtual time (see the ale-learn comment) */
    g_assert_cmpint(qtest_clock_set(dst, t), ==, t);
    qtest_clock_step(dst, 200 * 1000);
    g_assert_cmphex(qtest_readl(dst, TIMER0_TLDR), ==, 0x5a);
    qtest_clock_step(dst, 200 * 1000);
    g_assert_cmphex(qtest_readl(dst, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(dst, RESET_SRC_STAT), ==, 0xa);
    g_assert_cmphex(qtest_readl(dst, WKUP_ESM_RAW0) & (1u << 17), ==,
                    1u << 17);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * warm-next: a warm reset requested and not yet done is migrated. The
 * source runs with "-action reboot=shutdown,shutdown=pause", so its
 * SW_MCU_WARMRST (MCU_WARM_RST_CTRL SW_WARMRST 0110) pauses it with the
 * reset still to come: ESM INFO.LAST_RESET 0, VTM MISC_CTRL2 as written.
 * Migrated, the destination's reset (system_reset) is that warm reset:
 * the three ESMs see ESM_RST (LAST_RESET 1, TRM 12.10.2.3.3; subsection
 * ti-k3-esm/warm-next), the VTM its module reset only (MISC_CTRL2 kept,
 * sheet 249; ti-k3-vtm/warm-next) and the DMSC keeps the extended OTP
 * MMRs' power-on copy (a row programmed before shows only after a POR;
 * otp_warm_next in ti-dmsc/otp). A second system_reset is a POR again.
 */
#define MCU_WARM_RST        (WKUP_CTRL + 0x1817c)
#define WKUP_ESM_INFO       (0x42080000ULL + 0x04)
#define MAIN_ESM_INFO       (0x00700000ULL + 0x04)
#define VTM_MISC_CTRL2      (0x42050000ULL + 0x10)
#define WARM_ARGS           MACHINE_ARGS ",device-type=hs-fs"
#define BCFG_SEC            0x000d
#define READ_OTP_MMR        0x9022
#define WRITE_OTP_ROW       0x9023
#define BCFG_ADDR           0x41c00000ULL   /* MCU OCMC SRAM */
#define WKUP_I2C0           0x42120000ULL   /* PMIC-A I2C1 */
#define PMIC_A              0x48            /* SLVUCI2A Table 4-11 */
#define PMIC_MISC_CTRL      0x81            /* SLVSEA7B 8.7.1.122 */
#define PMIC_NRSTOUT        (1u << 0)

/*
 * The DMSC's extended OTP over TF-A's secure queue (device-type hs-fs):
 * the security board configuration (secbcfg-raw.bin, made at build time
 * into the build tree's tests/data/ti-k3-cert: every MMR open, write_host
 * 10), WRITE_OTP_ROW and READ_OTP_MMR as in j784s4-efuse-test.
 */
static char *otp_bcfg_path(void)
{
    return g_test_build_filename(G_TEST_BUILT, "..", "data", "ti-k3-cert",
                                 "secbcfg-raw.bin", NULL);
}

static void otp_bcfg(QTestState *qts)
{
    g_autofree char *path = otp_bcfg_path();
    g_autofree gchar *blob = NULL;
    gsize len;
    uint8_t p[11] = { 0 };

    g_assert_true(g_file_get_contents(path, &blob, &len, NULL));
    qtest_memwrite(qts, BCFG_ADDR, blob, len);
    stl_le_p(p, BCFG_ADDR);
    stw_le_p(p + 8, len);
    tfa_xfer(qts, BCFG_SEC, p, sizeof(p));
}

static void otp_write_row(QTestState *qts, uint8_t row, uint32_t val,
                          uint32_t mask)
{
    uint8_t p[9] = { row };

    stl_le_p(p + 1, val);
    stl_le_p(p + 5, mask);
    tfa_xfer(qts, WRITE_OTP_ROW, p, sizeof(p));
}

static uint32_t otp_read_mmr(QTestState *qts, uint8_t idx)
{
    Msg r = tfa_xfer(qts, READ_OTP_MMR, &idx, 1);

    return ldl_le_p(&r.b[12]);
}

static const char *run_status(QTestState *qts)
{
    static char buf[32];
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-status' }");
    QDict *ret = qdict_get_qdict(rsp, "return");

    g_assert(ret);
    g_strlcpy(buf, qdict_get_str(ret, "status"), sizeof(buf));
    qobject_unref(rsp);
    return buf;
}

static void test_warm_next(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;

    g_assert(dir);
    src = qtest_init(WARM_ARGS " -action reboot=shutdown,shutdown=pause");
    dst = qtest_init(WARM_ARGS " -incoming defer");

    qtest_writel(src, VTM_MISC_CTRL2, 0x03ff03fe);
    /* fuse row 1 bit 0: MMR 0 bit 23 at the next power-on only */
    otp_bcfg(src);
    otp_write_row(src, 1, 1, 1);
    g_assert_cmphex(otp_read_mmr(src, 0), ==, 0);
    qtest_writel(src, MCU_WARM_RST, 0x60000);
    qtest_qmp_eventwait(src, "SHUTDOWN");
    g_assert_cmpstr(run_status(src), ==, "shutdown");
    /* the reset is still to come */
    g_assert_cmphex(qtest_readl(src, WKUP_ESM_INFO), ==, 0x204);
    g_assert_cmphex(qtest_readl(src, VTM_MISC_CTRL2), ==, 0x03ff03fe);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    g_assert_cmphex(qtest_readl(dst, WKUP_ESM_INFO), ==, 0x204);
    g_assert_cmphex(qtest_readl(dst, VTM_MISC_CTRL2), ==, 0x03ff03fe);
    qtest_qmp_assert_success(dst, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(dst, "RESET");
    g_assert_cmphex(qtest_readl(dst, WKUP_ESM_INFO), ==, 0x80000204);
    g_assert_cmphex(qtest_readl(dst, MAIN_ESM_INFO), ==, 0x80000216);
    g_assert_cmphex(qtest_readl(dst, VTM_MISC_CTRL2), ==, 0x03ff03fe);
    /* the DMSC's OTP MMRs kept their power-on copy (ti-dmsc/otp) */
    qtest_qmp_assert_success(dst, "{ 'execute': 'cont' }");
    otp_bcfg(dst);
    g_assert_cmphex(otp_read_mmr(dst, 0), ==, 0);
    /* consumed: the next reset is a POR */
    qtest_qmp_assert_success(dst, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(dst, "RESET");
    g_assert_cmphex(qtest_readl(dst, WKUP_ESM_INFO), ==, 0x204);
    g_assert_cmphex(qtest_readl(dst, VTM_MISC_CTRL2), ==, 0);
    otp_bcfg(dst);
    g_assert_cmphex(otp_read_mmr(dst, 0), ==, 0x00800000);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * pmic-wake1: MCU_PWR_CTRL WAKE_EN (bit 16) drives PMIC_WAKE1 ("pmic-wake"
 * 1, subsection ti-j784s4/pmic-wake1). Migrated while it is high, the
 * destination has the line's level: the same WAKE_EN written there sends
 * no new edge, clearing it lowers the line.
 */
#define MCU_PWR_CTRL        (WKUP_CTRL + 0x4008)

static void test_pmic_wake1(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;

    g_assert(dir);
    src = qtest_init(MACHINE_ARGS);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");

    qtest_irq_intercept_out_named(src, "/machine/soc", "pmic-wake");
    qtest_writel(src, MCU_PWR_CTRL, 0x10000);
    g_assert_true(qtest_get_irq(src, 1));

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    g_assert_cmphex(qtest_readl(dst, MCU_PWR_CTRL), ==, 0x10000);
    qtest_irq_intercept_out_named(dst, "/machine/soc", "pmic-wake");
    qtest_writel(dst, MCU_PWR_CTRL, 0x10000);
    g_assert_false(qtest_get_irq(dst, 1));      /* no edge sent again */
    qtest_writel(dst, MCU_PWR_CTRL, 0);
    g_assert_false(qtest_get_irq(dst, 1));
    qtest_writel(dst, MCU_PWR_CTRL, 0x10000);
    g_assert_true(qtest_get_irq(dst, 1));
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * warm-next-poweron: a power-on requested while a warm reset is pending
 * is the reset that comes. The source pauses at SW_MCU_WARMRST as in
 * warm-next; then PMIC-A's nRSTOUT (MCU_PORz on the EVM, SLVUCI2A 2.2)
 * goes low, cleared in MISC_CTRL over wkup_i2c0: MCU_PORz resets all
 * domains (TRM SPRUJ52E Table 5-29), so the reset is a power-on for the
 * three ESMs (ESM_POR_RST: LAST_RESET 0, TRM 12.10.2.3.3), the VTM (its
 * POR reset: MISC_CTRL2 0, sheet 249) and the DMSC (the extended OTP
 * MMRs loaded again: row 1 bit 0 shows in MMR 0). What the warm request
 * kept in the CTRL_MMRs and PLLs is not kept either: RESET_SRC_STAT reads
 * its POR value (no SW_MCU_WARMRST bit 0: only MCU_PORz clears it), the
 * WKUP and MAIN pad configuration (5.3.7.3 1d), WKUP and MAIN DEVSTAT (the
 * pins again, 1j) and MAIN PLL14's unlock (5.3.8 Table 5-32: PORz resets
 * the MAIN PLLs) read their reset values.
 */
#define WKUP_PAD2           (WKUP_CTRL + 0x1c008)
#define MAIN_PAD1           (0x00100000ULL + 0x1c004)
#define WKUP_DEVSTAT        (WKUP_CTRL + 0x30)
#define MAIN_DEVSTAT        (0x00100000ULL + 0x30)
#define PLL14_LOCKKEY0      0x0068e010ULL
#define PLL14_LOCKKEY1      0x0068e014ULL
static void pmic_tx(QTestState *qts, const uint8_t *b, int n, bool stop)
{
    qtest_writew(qts, WKUP_I2C0 + I2C_V2_SA, PMIC_A);
    qtest_writew(qts, WKUP_I2C0 + I2C_V2_CNT, n);
    qtest_writew(qts, WKUP_I2C0 + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, WKUP_I2C0 + I2C_V2_DATA, b[i]);
    }
    g_assert_cmphex(qtest_readw(qts, WKUP_I2C0 + I2C_V2_IRQSTATUS_RAW) &
                    I2C_STAT_NACK, ==, 0);
}

static uint8_t pmic_rd(QTestState *qts, uint8_t reg)
{
    pmic_tx(qts, &reg, 1, false);
    qtest_writew(qts, WKUP_I2C0 + I2C_V2_CNT, 1);
    qtest_writew(qts, WKUP_I2C0 + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    return qtest_readw(qts, WKUP_I2C0 + I2C_V2_DATA) & 0xff;
}

static void pmic_wr(QTestState *qts, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };

    pmic_tx(qts, b, 2, true);
}

static void test_warm_next_poweron(void)
{
    QTestState *qts = qtest_init(WARM_ARGS
                                 " -action reboot=shutdown,shutdown=pause");
    static const uint64_t kept[] = { RESET_SRC_STAT, WKUP_PAD2, MAIN_PAD1,
                                     WKUP_DEVSTAT, MAIN_DEVSTAT };
    static const uint32_t val[] = { 0, 0x00050001, 0x00050001, 0x00ff03ff,
                                    0xff };
    uint32_t por[ARRAY_SIZE(kept)];
    uint8_t misc;

    for (int i = 0; i < ARRAY_SIZE(kept); i++) {
        por[i] = qtest_readl(qts, kept[i]);
        if (i) {
            qtest_writel(qts, kept[i], val[i]);
            g_assert_cmphex(qtest_readl(qts, kept[i]), ==, val[i]);
            g_assert_cmphex(val[i], !=, por[i]);
        }
    }
    g_assert_cmphex(por[0], ==, 0);
    g_assert_cmphex(qtest_readl(qts, PLL14_LOCKKEY0) & 1, ==, 0);
    qtest_writel(qts, PLL14_LOCKKEY0, 0x68ef3490);
    qtest_writel(qts, PLL14_LOCKKEY1, 0xd172bc5a);
    g_assert_cmphex(qtest_readl(qts, PLL14_LOCKKEY0) & 1, ==, 1);
    qtest_writel(qts, VTM_MISC_CTRL2, 0x03ff03fe);
    otp_bcfg(qts);
    otp_write_row(qts, 1, 1, 1);
    qtest_writel(qts, MCU_WARM_RST, 0x60000);
    qtest_qmp_eventwait(qts, "SHUTDOWN");
    g_assert_cmpstr(run_status(qts), ==, "shutdown");
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM_INFO), ==, 0x204);

    /* MCU_PORz with the warm reset still to come */
    qtest_writew(qts, WKUP_I2C0 + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, WKUP_I2C0 + I2C_V2_SYSS);
    misc = pmic_rd(qts, PMIC_MISC_CTRL);
    g_assert_cmphex(misc & PMIC_NRSTOUT, ==, PMIC_NRSTOUT);
    pmic_wr(qts, PMIC_MISC_CTRL, misc & ~PMIC_NRSTOUT);
    qtest_qmp_eventwait(qts, "SHUTDOWN");   /* its reset request */
    pmic_wr(qts, PMIC_MISC_CTRL, misc);

    /*
     * With -action reboot=shutdown, system_reset is a shutdown request
     * too (qemu_system_reset_request()): no RESET would ever come. The
     * reset that follows is a reset again.
     */
    qtest_qmp_assert_success(qts, "{ 'execute': 'set-action',"
                             " 'arguments': { 'reboot': 'reset' } }");
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM_INFO), ==, 0x204);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM_INFO), ==, 0x216);
    g_assert_cmphex(qtest_readl(qts, VTM_MISC_CTRL2), ==, 0);
    for (int i = 0; i < ARRAY_SIZE(kept); i++) {
        g_assert_cmphex(qtest_readl(qts, kept[i]), ==, por[i]);
    }
    g_assert_cmphex(qtest_readl(qts, PLL14_LOCKKEY0) & 1, ==, 0);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    otp_bcfg(qts);
    g_assert_cmphex(otp_read_mmr(qts, 0), ==, 0x00800000);
    qtest_quit(qts);
}

#define R5_FIT              "tests/qtest/tispl-mini.itb"
#define R5_ARGS             "-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off,r5f=all,tispl=" \
                            R5_FIT " -accel tcg -S"
#define R5_CPU0_ENTRY       0x70000000ULL
#define R5_DDR_OUT          0x80001000ULL
#define R5_ATCM             0x05c00000ULL
#define R5_PROC             0x06
#define R5_DEV              339
#define R5_CTRL_HALT        0x1
#define R5_ST_WFI           0x02

static Msg r5_proc_msg(uint16_t type)
{
    Msg m = msg(type, 0, 0);

    m.b[8] = R5_PROC;
    return m;
}

static void r5_send(QTestState *qts, const Msg *m)
{
    Msg r = xfer(qts, m);

    g_assert_true(acked(&r));
}

static void r5_set_ctrl(QTestState *qts, uint32_t set, uint32_t clr)
{
    Msg m = r5_proc_msg(0xc101);        /* SET_CTRL */

    stl_le_p(&m.b[9], set);
    stl_le_p(&m.b[13], clr);
    r5_send(qts, &m);
}

static Msg r5_status(QTestState *qts)
{
    Msg m = r5_proc_msg(0xc400);        /* GET_STATUS */
    Msg r = xfer(qts, &m);

    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, R5_PROC);
    return r;
}

/* The DDR word at @at changes within 1 s. */
static bool r5_moves(QTestState *qts, uint64_t at)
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

static void test_r5_running(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    /* ARM: r1 = 0; loop: [R5_DDR_OUT] = ++r1 */
    static const uint32_t code[] = {
        0xe59f000c,         /* ldr r0, [pc, #12]  -> 0x14 */
        0xe3a01000,         /* mov r1, #0 */
        0xe2811001,         /* add r1, r1, #1 */
        0xe5801000,         /* str r1, [r0] */
        0xeafffffc,         /* b 0x8 */
        (uint32_t)R5_DDR_OUT,
    };
    QTestState *src, *dst;
    Msg m, r;

    /* built by tests/qtest/meson.build only when dtc is found */
    if (!g_file_test(R5_FIT, G_FILE_TEST_EXISTS)) {
        g_test_skip(R5_FIT " not built: dtc not found");
        if (dir) {
            g_rmdir(dir);
        }
        return;
    }
    g_assert(dir);
    src = qtest_init(R5_ARGS);
    dst = qtest_init(R5_ARGS " -incoming defer");
    qtest_writel(src, R5_CPU0_ENTRY, 0xd503207f);       /* wfi */
    qtest_writel(src, R5_CPU0_ENTRY + 4, 0x17ffffff);   /* b .-4 */
    qtest_writel(src, R5_DDR_OUT, 0);
    qtest_qmp_assert_success(src, "{ 'execute': 'cont' }");
    while (qtest_readl(src, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(src, SP_TARGET(TISCI_RX) + 0x3c);
    }

    /* Linux's order: request, halt, configure, on, reset off, load, go. */
    m = r5_proc_msg(0xc000);            /* PROC_REQUEST */
    r5_send(src, &m);
    r5_set_ctrl(src, R5_CTRL_HALT, 0);
    m = r5_proc_msg(0xc100);            /* SET_CONFIG, vector 0 */
    stl_le_p(&m.b[17], 0x3800);         /* ATCM_EN | BTCM_EN | TCM_RSTBASE */
    r5_send(src, &m);
    m = msg(0x0200, 0, R5_DEV);         /* SET_DEVICE ON */
    m.b[16] = 2;
    r5_send(src, &m);
    m = msg(0x0202, 0, R5_DEV);         /* SET_DEVICE_RESETS 0 */
    r5_send(src, &m);
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        qtest_writel(src, R5_ATCM + 4 * i, code[i]);
    }
    r5_set_ctrl(src, 0, R5_CTRL_HALT);
    g_assert_true(r5_moves(src, R5_DDR_OUT));

    qtest_qmp_assert_success(src, "{ 'execute': 'stop' }");
    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    /* The TCM RAM came across; stopped, the counter stands. */
    for (int i = 0; i < ARRAY_SIZE(code); i++) {
        g_assert_cmphex(qtest_readl(dst, R5_ATCM + 4 * i), ==, code[i]);
    }
    g_assert_false(r5_moves(dst, R5_DDR_OUT));
    qtest_qmp_assert_success(dst, "{ 'execute': 'cont' }");
    g_assert_true(r5_moves(dst, R5_DDR_OUT));
    r = r5_status(dst);
    g_assert_cmphex(ldl_le_p(&r.b[9]), ==, 0);
    /* with the debug enables, DBG_CFG's reset (0xAA00) */
    g_assert_cmphex(ldl_le_p(&r.b[17]), ==, 0x3803);
    g_assert_cmphex(ldl_le_p(&r.b[21]), ==, 0);

    /* The owner's CORE_HALT on the destination stops it. */
    r5_set_ctrl(dst, R5_CTRL_HALT, 0);
    g_usleep(50 * 1000);
    g_assert_false(r5_moves(dst, R5_DDR_OUT));
    r = r5_status(dst);
    g_assert_cmphex(ldl_le_p(&r.b[21]), ==, R5_CTRL_HALT);
    g_assert_cmphex(ldl_le_p(&r.b[25]) & R5_ST_WFI, ==, R5_ST_WFI);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * uart-tx-wake: the WER[7] TX wake-up (TRM SPRUJ52E 12.1.6.3.5.1.2; the
 * model's rising-edge reading is a HW-VERIFY in ti-am64-uart.c) keeps its
 * last-seen TX event across a migration. On MAIN_UART2, SCR[4] and WER[7]
 * on, the TX event occurs (SSR[1] set), SCR[4] cleared and set again
 * (SSR[1] 0, the event still pending: no new edge), migrated; on the
 * destination a WER write (a line update) leaves SSR[1] at 0. In CIR mode
 * the event is IIR[5] TX_STATUS_IT, whose state (subsection ti-ir) loads
 * after the edge state (ti-ext); in UART mode the THR interrupt. Once the
 * event is taken (IIR read) the next one wakes again.
 */
#define U2                  0x02820000ULL
#define U2_IER              (U2 + 0x04)
#define U2_IIR              (U2 + 0x08)
#define U2_FCR              (U2 + 0x08)
#define U2_LCR              (U2 + 0x0c)
#define U2_MDR1             (U2 + 0x20)
#define U2_SCR              (U2 + 0x40)
#define U2_SSR              (U2 + 0x44)
#define U2_WER              (U2 + 0x5c)

static QTestState *uart_tx_wake_migrate(QTestState *src)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-vmstate-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *dst;

    g_assert(dir);
    dst = qtest_init(MACHINE_ARGS " -incoming defer");
    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);
    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
    return dst;
}

static void uart_tx_wake_up(QTestState *qts, unsigned mode)
{
    qtest_writel(qts, U2_MDR1, 7);
    qtest_writel(qts, U2_LCR, 0x80);
    qtest_writel(qts, U2, 26);                  /* DLL: 115.2 kbps */
    qtest_writel(qts, U2_IER, 0);               /* DLH */
    qtest_writel(qts, U2_LCR, 0x03);
    qtest_writel(qts, U2_FCR, 0x07);
    qtest_writel(qts, U2_MDR1, mode);
    g_assert_cmphex(qtest_readl(qts, U2_WER), ==, 0xff);
    qtest_writel(qts, U2_SCR, 0x10);
    g_assert_cmphex(qtest_readl(qts, U2_SSR) & 2, ==, 0);
}

/* SSR[1] cleared by SCR[4] = 0, SCR[4] set again: the event stays */
static void uart_tx_wake_rearm(QTestState *qts)
{
    g_assert_cmphex(qtest_readl(qts, U2_SSR) & 2, ==, 2);
    qtest_writel(qts, U2_SCR, 0x00);
    qtest_writel(qts, U2_SCR, 0x10);
    g_assert_cmphex(qtest_readl(qts, U2_SSR) & 2, ==, 0);
}

static void test_uart_tx_wake(void)
{
    QTestState *src, *dst;

    /* CIR (MDR1 = 6): TX_STATUS_IT once a frame has gone out */
    src = qtest_init(MACHINE_ARGS);
    uart_tx_wake_up(src, 6);
    qtest_writel(src, U2_IER, 0x20);
    qtest_writel(src, U2, 0x55);
    qtest_clock_step(src, 100 * 1000 * 1000);
    uart_tx_wake_rearm(src);
    dst = uart_tx_wake_migrate(src);
    g_assert_cmphex(qtest_readl(dst, U2_SSR) & 2, ==, 0);
    qtest_writel(dst, U2_WER, 0xff);
    g_assert_cmphex(qtest_readl(dst, U2_SSR) & 2, ==, 0);   /* no edge */
    g_assert_cmphex(qtest_readl(dst, U2_IIR), ==, 0x20);    /* read clears */
    qtest_writel(dst, U2, 0x55);
    qtest_clock_step(dst, 100 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(dst, U2_SSR) & 2, ==, 2);   /* next wakes */
    qtest_quit(dst);

    /* UART 16x (MDR1 = 0): the THR interrupt, THR empty */
    src = qtest_init(MACHINE_ARGS);
    uart_tx_wake_up(src, 0);
    qtest_writel(src, U2_IER, 0x02);
    uart_tx_wake_rearm(src);
    dst = uart_tx_wake_migrate(src);
    g_assert_cmphex(qtest_readl(dst, U2_SSR) & 2, ==, 0);
    qtest_writel(dst, U2_WER, 0xff);
    g_assert_cmphex(qtest_readl(dst, U2_SSR) & 2, ==, 0);   /* no edge */
    g_assert_cmphex(qtest_readl(dst, U2_IIR) & 0x3f, ==, 0x02);
    qtest_writel(dst, U2, 0x55);
    qtest_clock_step(dst, 100 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(dst, U2_SSR) & 2, ==, 2);   /* next wakes */
    qtest_quit(dst);
}

static void test_no_vectors(void)
{
    g_test_skip("test vectors not built (no host openssl)");
}

int main(int argc, char **argv)
{
    g_autofree char *bcfg = NULL;
    bool vec;

    g_test_init(&argc, &argv, NULL);
    bcfg = otp_bcfg_path();
    vec = g_file_test(bcfg, G_FILE_TEST_EXISTS);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-evm/vmstate/r5-running", test_r5_running);
    }
    qtest_add_func("/j784s4-evm/vmstate/migrate", test_migrate);
    qtest_add_func("/j784s4-evm/vmstate/queue", test_queue);
    qtest_add_func("/j784s4-evm/vmstate/read-queue", test_read_queue);
    qtest_add_func("/j784s4-evm/vmstate/flow-delegate", test_flow_delegate);
    qtest_add_func("/j784s4-evm/vmstate/ale-learn", test_ale_learn);
    qtest_add_func("/j784s4-evm/vmstate/mcan", test_mcan);
    qtest_add_func("/j784s4-evm/vmstate/gtc-push", test_gtc_push);
    qtest_add_func("/j784s4-evm/vmstate/main-reset", test_main_reset);
    qtest_add_func("/j784s4-evm/vmstate/warm-next",
                   vec ? test_warm_next : test_no_vectors);
    qtest_add_func("/j784s4-evm/vmstate/pmic-wake1", test_pmic_wake1);
    qtest_add_func("/j784s4-evm/vmstate/warm-next-poweron",
                   vec ? test_warm_next_poweron : test_no_vectors);
    qtest_add_func("/j784s4-evm/vmstate/uart-tx-wake", test_uart_tx_wake);
    return g_test_run();
}
