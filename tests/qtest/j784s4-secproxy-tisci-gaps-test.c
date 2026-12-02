/*
 * QTest: J784S4 secure proxy and TISCI behaviours that had no case
 * (TRM 10.2.6 and TI's TISCI documentation)
 *
 * - error-loses-buffer: a thread that enters the error state loses its
 *   current buffer and ignores accesses until the status bit is cleared
 *   (TRM SPRUJ52E 10.2.6.2.6.5), shown on A72_2's outbound thread 13 with
 *   debug reads (10.2.6.2.13: no side effect).
 * - rm-before-boardcfg: no RM service before the RM board configuration
 *   (TISCI 3_boardcfg BOARDCFG_RM), shown with the DMSC's
 *   rm-bcfg-standin property off; the machine's default has QEMU stand in
 *   for the boot chain that sends BOARD_CONFIG_RM.
 * - sec-handover: SEC_HANDOVER (0x9030) is for secure queues only and is
 *   accepted only from the host the security board configuration's
 *   sec_handover_cfg names (handover_msg_sender); with sender 0 (TI's
 *   sec-cfg.yaml) from nobody. The handover itself is not modelled.
 *
 * Hosts and threads (TISCI 12.02.03 J784S4 sec_proxy page): A72_2 host 12
 * sends on thread 13 and is answered on 11 (non-secure); A72_0 (TF-A)
 * host 10 on 2 / 1 and A72_1 (OP-TEE) host 11 on 7 / 6 (secure: a word
 * before the TISCI header).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define RT              0x32400000ULL
#define TARGET          0x32c00000ULL
#define THR(t)          (0x1000ULL * (t))
#define STATUS(t)       (RT + THR(t))
#define DATA(t)         (TARGET + THR(t))

#define ST_ERROR        (1u << 31)
#define ST_CUR(v)       ((v) & 0xff)

#define MSG_BYTES       60
#define AOP             (1u << 1)
#define ACK             (1u << 1)

#define MSG_VERSION         0x0002
#define BOARD_CONFIG_RM     0x000c
#define BOARD_CONFIG_SEC    0x000d
#define RM_GET_RANGE        0x1500
#define SEC_HANDOVER        0x9030

typedef struct Client {
    int req_thread, ans_thread;
    uint8_t host;
    int skip;                   /* bytes before the TISCI header */
} Client;

static const Client tfa = { 2, 1, 10, 4 };
static const Client optee = { 7, 6, 11, 4 };
static const Client linux_a72 = { 13, 11, 12, 0 };

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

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

static bool wait_cur(QTestState *qts, uint64_t status, unsigned want)
{
    for (int i = 0; i < 500; i++) {
        if (ST_CUR(qtest_readl(qts, status)) == want) {
            return true;
        }
        qtest_clock_step(qts, 100000);
        g_usleep(1000);
    }
    return false;
}

static void drain(QTestState *qts, const Client *c)
{
    while (ST_CUR(qtest_readl(qts, STATUS(c->ans_thread)))) {
        qtest_readl(qts, DATA(c->ans_thread) + 0x3c);
    }
}

/* Send a request and take its response; true: ACK */
static bool sci_send(QTestState *qts, const Client *c, const Msg *req)
{
    Msg r;
    int i;

    for (i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, DATA(c->req_thread) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    g_assert_true(wait_cur(qts, STATUS(c->ans_thread), 1));
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i],
                 qtest_readl(qts, DATA(c->ans_thread) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[c->skip]), ==,
                    lduw_le_p(&req->b[c->skip]));
    g_assert_cmpuint(r.b[c->skip + 3], ==, req->b[c->skip + 3]);
    return ldl_le_p(&r.b[c->skip + 4]) & ACK;
}

/* Read a word through the monitor's x (a CPU debug access, emudbg set) */
static uint32_t debug_readl(QTestState *qts, uint64_t addr)
{
    g_autofree char *out = qtest_hmp(qts, "x /1wx 0x%" PRIx64, addr);
    const char *p = strstr(out, ": 0x");

    g_assert_nonnull(p);
    return g_ascii_strtoull(p + 2, NULL, 16);
}

/* RT writes as TIFS (Priv ID 202): its boot firewalls let only TIFS in */
static void tifs_writel(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qtest_writel(qts, a, v);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", false);
}

/*
 * TRM 10.2.6.2.6.5: a read of an outbound thread is an
 * error; the half-written message is gone, the status bit is set, writes
 * are ignored until it is cleared, then the thread sends again. No credit
 * is taken by the lost buffer.
 */
static void test_error_loses_buffer(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const Client *c = &linux_a72;
    uint64_t tx = DATA(c->req_thread);
    uint32_t credits;
    Msg m;

    drain(qts, c);
    credits = ST_CUR(qtest_readl(qts, STATUS(c->req_thread)));
    g_assert_cmpuint(credits, >, 0);

    /* a message begun: two words, no completion byte */
    qtest_writel(qts, tx + 4, 0x11111111);
    qtest_writel(qts, tx + 8, 0x22222222);
    g_assert_cmphex(debug_readl(qts, tx + 4), ==, 0x11111111);
    g_assert_cmphex(debug_readl(qts, tx + 8), ==, 0x22222222);
    g_assert_false(qtest_readl(qts, STATUS(c->req_thread)) & ST_ERROR);

    /* the error: a read against the thread's direction */
    qtest_readl(qts, tx + 4);
    g_assert_true(qtest_readl(qts, STATUS(c->req_thread)) & ST_ERROR);
    /* the current buffer is lost */
    g_assert_cmphex(debug_readl(qts, tx + 4), ==, 0);
    g_assert_cmphex(debug_readl(qts, tx + 8), ==, 0);
    /* accesses are ignored while the bit is set */
    qtest_writel(qts, tx + 4, 0x33333333);
    g_assert_cmphex(debug_readl(qts, tx + 4), ==, 0);
    qtest_writel(qts, tx + 0x3c, 0);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(c->req_thread))), ==,
                     credits);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(c->ans_thread))), ==, 0);

    /* cleared: idle again, a whole message goes and is answered */
    tifs_writel(qts, STATUS(c->req_thread), 0);
    g_assert_false(qtest_readl(qts, STATUS(c->req_thread)) & ST_ERROR);
    g_assert_cmphex(debug_readl(qts, tx + 4), ==, 0);
    m = msg(c, MSG_VERSION);
    g_assert_true(sci_send(qts, c, &m));
    g_assert_true(wait_cur(qts, STATUS(c->req_thread), credits));
    qtest_quit(qts);
}

static bool rm_range(QTestState *qts, const Client *c)
{
    Msg m = msg(c, RM_GET_RANGE);
    uint8_t *p = pl(c, &m);

    stw_le_p(p, 283);           /* the main NAVSS interrupt router */
    p[2] = 0;
    p[3] = 0xff;                /* HOST_ID_ALL */
    return sci_send(qts, c, &m);
}

static bool board_config_rm(QTestState *qts, const Client *c)
{
    Msg m = msg(c, BOARD_CONFIG_RM);
    uint8_t *p = pl(c, &m);

    stl_le_p(p, 0x80200000);
    stw_le_p(p + 8, 16);
    return sci_send(qts, c, &m);
}

/*
 * With no RM board configuration (rm-bcfg-standin off) an
 * RM request is NAKed while other services answer; after BOARD_CONFIG_RM
 * it is served; a reset takes the configuration away. The machine's
 * default serves RM from reset.
 */
static void test_rm_before_boardcfg(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-dmsc.rm-bcfg-standin=off");
    const Client *c = &linux_a72;
    Msg m;

    drain(qts, c);
    g_assert_false(rm_range(qts, c));
    m = msg(c, MSG_VERSION);
    g_assert_true(sci_send(qts, c, &m));
    g_assert_true(board_config_rm(qts, c));
    g_assert_true(rm_range(qts, c));

    qtest_system_reset(qts);
    drain(qts, c);
    g_assert_false(rm_range(qts, c));
    g_assert_true(board_config_rm(qts, c));
    g_assert_true(rm_range(qts, c));
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm");
    drain(qts, c);
    g_assert_true(rm_range(qts, c));
    qtest_quit(qts);
}

static bool sec_handover(QTestState *qts, const Client *c)
{
    Msg m = msg(c, SEC_HANDOVER);

    return sci_send(qts, c, &m);
}

/* BOARD_CONFIG_SECURITY in TI's sec-cfg.yaml layout, handover sender @sender */
static bool board_config_sec(QTestState *qts, const Client *c, uint8_t sender,
                             uint8_t to)
{
    const uint64_t blob = 0x80200000ULL;
    uint8_t cfg[349] = { 0, 1 };
    Msg m = msg(c, BOARD_CONFIG_SEC);
    uint8_t *p = pl(c, &m);

    stw_le_p(cfg + 2, 0xf1ea);      /* processor access list */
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
    cfg[343] = sender;              /* handover_msg_sender */
    cfg[344] = to;                  /* handover_to_host_id */
    qtest_memwrite(qts, blob, cfg, sizeof(cfg));
    stl_le_p(p, (uint32_t)blob);
    stl_le_p(p + 4, blob >> 32);
    stw_le_p(p + 8, sizeof(cfg));
    return sci_send(qts, c, &m);
}

/*
 * SEC_HANDOVER: NAK before a security board configuration
 * (a bare machine has none); once a configuration names host 10, an ACK
 * for host 10 and a NAK for another secure host and for a non-secure one;
 * gone again after a reset, and a configuration with sender 0 (TI's
 * sec-cfg.yaml) lets nobody send it.
 */
static void test_sec_handover(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    drain(qts, &tfa);
    drain(qts, &optee);
    drain(qts, &linux_a72);

    g_assert_false(sec_handover(qts, &tfa));
    g_assert_false(sec_handover(qts, &linux_a72));

    g_assert_true(board_config_sec(qts, &tfa, tfa.host, optee.host));
    g_assert_false(sec_handover(qts, &optee));
    g_assert_false(sec_handover(qts, &linux_a72));
    g_assert_true(sec_handover(qts, &tfa));
    /* the model keeps serving after the acknowledge */
    g_assert_true(rm_range(qts, &linux_a72));

    qtest_system_reset(qts);
    drain(qts, &tfa);
    drain(qts, &optee);
    g_assert_false(sec_handover(qts, &tfa));
    g_assert_true(board_config_sec(qts, &tfa, 0, 0));
    g_assert_false(sec_handover(qts, &tfa));
    g_assert_false(sec_handover(qts, &optee));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-secproxy-tisci-gaps/error-loses-buffer",
                   test_error_loses_buffer);
    qtest_add_func("/j784s4-secproxy-tisci-gaps/rm-before-boardcfg",
                   test_rm_before_boardcfg);
    qtest_add_func("/j784s4-secproxy-tisci-gaps/sec-handover",
                   test_sec_handover);
    return g_test_run();
}
