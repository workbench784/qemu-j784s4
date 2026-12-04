/*
 * QTests from the J784S4's silicon errata and the K3 drivers' hardware
 * expectations
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Each case names its source (erratum id in TI's J784S4 errata sheet
 * SPRZ536C, or the Linux/U-Boot commit) and which way the model goes:
 * "match silicon", "accept the workaround without showing the bug" or
 * "warn, never hang". The cases come from TI's errata and known
 * driver fixes (numbers #n and #Dn).
 *
 * Guest-error lines are checked through "-d guest_errors -D <file>" in a
 * temporary directory the case removes.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

/* ---- common: TISCI over the secure proxy as host 12 (A72_2) ---- */

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define MSG_BYTES           60
#define ACK                 (1U << 1)

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = 12;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], 1U << 1);         /* AOP */
    return m;
}

static Msg xfer(QTestState *qts, const Msg *req)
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
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return resp;
}

static bool tisci(QTestState *qts, const Msg *m)
{
    Msg r = xfer(qts, m);

    return ldl_le_p(&r.b[4]) & ACK;
}

/* A temporary directory with the guest-error log of one QEMU */
typedef struct Log {
    char *dir, *path;
} Log;

static QTestState *start_log(Log *l, const char *extra)
{
    QTestState *qts;

    l->dir = g_dir_make_tmp("j784s4-errata-XXXXXX", NULL);
    g_assert(l->dir);
    l->path = g_strdup_printf("%s/qemu.log", l->dir);
    qts = qtest_initf("-machine j784s4-evm -d guest_errors -D %s %s",
                      l->path, extra ? extra : "");
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

/* How many lines of the log contain @what (the log is flushed per line) */
static int log_count(Log *l, const char *what)
{
    g_autofree char *text = NULL;
    g_auto(GStrv) lines = NULL;
    int n = 0;

    if (!g_file_get_contents(l->path, &text, NULL, NULL)) {
        return 0;
    }
    lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        n += strstr(lines[i], what) != NULL;
    }
    return n;
}

static void stop_log(QTestState *qts, Log *l)
{
    qtest_quit(qts);
    unlink(l->path);
    rmdir(l->dir);
    g_free(l->path);
    g_free(l->dir);
}

/* ---- #1 UART i2310 ---- */

#define UART8               0x02880000ULL   /* main_uart8, serial_hd(0) */
#define UREG(n)             (UART8 + ((n) << 2))
#define U_RBR               UREG(0)
#define U_IER               UREG(1)
#define U_IIR               UREG(2)
#define U_FCR               UREG(2)
#define U_EFR               UREG(2)
#define U_LCR               UREG(3)
#define U_MCR               UREG(4)
#define U_TCR               UREG(6)
#define U_TLR               UREG(7)
#define U_MDR1              (UART8 + 0x20)
#define U_SCR               (UART8 + 0x40)
#define U_RX_LVL            (UART8 + 0x64)  /* UART_OMAP_RX_LVL 0x19 */
#define U_EFR2              (UART8 + 0x8c)  /* UART_OMAP_EFR2 0x23 */
#define U_TO_L              (UART8 + 0x98)  /* UART_OMAP_TO_L 0x26 */
#define U_TO_H              (UART8 + 0x9c)  /* UART_OMAP_TO_H 0x27 */
#define EFR2_TIMEOUT_BEHAVE 0x40

/*
 * #1, erratum i2310 (SPRZ536C; Linux 9d141c1e6157, c128a1b0): RX timeout
 * signalled after the FIFO was drained. 8250_omap's omap8250_irq() (TI
 * Linux 11.02.18 l.671-686, mainline the same) applies, when IIR said RX
 * timeout and RX_LVL is 0: save EFR2, TO_H, TO_L; TO_H = TO_L = 0xFF;
 * EFR2 = TIMEOUT_BEHAVE; read IIR; restore EFR2, TO_H, TO_L. Direction:
 * accept the workaround, never raise a spurious timeout. Pass: after the
 * sequence IIR reads 0xC1 (nothing pending), IER and EFR2/TO_H/TO_L are
 * back to the saved values, and no RX timeout comes with the FIFO empty.
 */
/* HW-VERIFY(uart): after 8250_omap's i2310 workaround sequence (TO_H = TO_L = FFh, EFR2 TIMEOUT_BEHAVE set, IIR read, the three restored) with the RX FIFO empty, IIR reads C1h (nothing pending) and no further RX timeout interrupt comes; TI: errata sheet SPRZ536C i2310 describes the spurious RX timeout and the workaround; the register values after it are the Linux driver's expectation (8250_omap.c omap8250_irq()); check: no direct check from user space; closest observable: Linux on the EVM receiving short bursts on a main UART with a debug print of IIR after the workaround in omap8250_irq(): the model is right if it prints 0xc1 and the UART's /proc/interrupts count does not run away */
static void test_uart_i2310(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-errata-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/con", dir);
    g_autofree char *in = g_strdup_printf("%s.in", path);
    g_autofree char *out = g_strdup_printf("%s.out", path);
    QTestState *qts;
    gint64 deadline;
    uint8_t efr2, to_h, to_l;
    int fd;

    g_assert_cmpint(mkfifo(in, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out, 0600), ==, 0);
    qts = qtest_initf("-machine j784s4-evm -chardev pipe,id=con,path=%s "
                      "-serial chardev:con", path);
    /* omap8250_restore_regs() in short: FIFO on, RX trigger 48 */
    qtest_writeb(qts, U_LCR, 0xbf);
    qtest_writeb(qts, U_EFR, 0x10);
    qtest_writeb(qts, U_LCR, 0x80);
    qtest_writeb(qts, U_MCR, 0x40);
    qtest_writeb(qts, U_FCR, 0x01);
    qtest_writeb(qts, U_LCR, 0xbf);
    qtest_writeb(qts, U_TCR, 0xd4);
    qtest_writeb(qts, U_TLR, 0xc0);
    qtest_writeb(qts, U_LCR, 0);
    qtest_writeb(qts, U_MCR, 0);
    qtest_writeb(qts, U_SCR, 0xc8);
    qtest_writeb(qts, U_LCR, 0x80);
    qtest_writeb(qts, UREG(0), 26);     /* 115200 baud from 3 MHz */
    qtest_writeb(qts, UREG(1), 0);
    qtest_writeb(qts, U_LCR, 0x03);
    qtest_writeb(qts, U_MDR1, 0);       /* 16x mode (resets to 7: off) */
    qtest_writeb(qts, U_IER, 0x05);     /* RLSI | RDI */
    /* Values the workaround must put back (not the reset ones) */
    qtest_writeb(qts, U_TO_L, 0x34);
    qtest_writeb(qts, U_TO_H, 0x12);

    /* One byte, below the trigger: it waits for the RX timeout */
    fd = open(in, O_WRONLY | O_NONBLOCK);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, "a", 1), ==, 1);
    deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!qtest_readb(qts, U_RX_LVL) &&
           g_get_monotonic_time() < deadline) {
        qtest_clock_step(qts, 1000);
        g_usleep(1000);
    }
    g_assert_cmpuint(qtest_readb(qts, U_RX_LVL), ==, 1);
    /* TO_H:L = 0x1234 bit times at 115200: 40 ms (TRM 12.1.6.3.8.1.3.7.1) */
    qtest_clock_step(qts, 50 * 1000 * 1000);
    g_assert_cmphex(qtest_readb(qts, U_IIR), ==, 0xcc);     /* RX timeout */
    g_assert_cmphex(qtest_readb(qts, U_RBR), ==, 'a');      /* drained */

    /* omap8250_irq(): the i2310 workaround, as Linux writes it */
    g_assert_cmpuint(qtest_readb(qts, U_RX_LVL), ==, 0);
    efr2 = qtest_readb(qts, U_EFR2);
    to_h = qtest_readb(qts, U_TO_H);
    to_l = qtest_readb(qts, U_TO_L);
    g_assert_cmphex(to_h, ==, 0x12);
    g_assert_cmphex(to_l, ==, 0x34);
    qtest_writeb(qts, U_TO_H, 0xff);
    qtest_writeb(qts, U_TO_L, 0xff);
    qtest_writeb(qts, U_EFR2, EFR2_TIMEOUT_BEHAVE);
    qtest_readb(qts, U_IIR);
    qtest_writeb(qts, U_EFR2, efr2);
    qtest_writeb(qts, U_TO_H, to_h);
    qtest_writeb(qts, U_TO_L, to_l);

    /* The end state */
    g_assert_cmphex(qtest_readb(qts, U_IIR), ==, 0xc1);
    g_assert_cmphex(qtest_readb(qts, U_IER), ==, 0x05);
    g_assert_cmphex(qtest_readb(qts, U_EFR2), ==, efr2);
    g_assert_cmphex(qtest_readb(qts, U_TO_H), ==, 0x12);
    g_assert_cmphex(qtest_readb(qts, U_TO_L), ==, 0x34);
    /* No RX timeout with the FIFO empty, however long it waits */
    for (int i = 0; i < 10; i++) {
        qtest_clock_step(qts, 100 * 1000 * 1000);
        g_assert_cmphex(qtest_readb(qts, U_IIR), ==, 0xc1);
    }
    g_assert_cmpuint(qtest_readb(qts, U_RX_LVL), ==, 0);

    close(fd);
    qtest_quit(qts);
    unlink(in);
    unlink(out);
    rmdir(dir);
}

/* ---- #2 and #D10: R5 processors over TISCI ---- */

#define SET_DEVICE          0x0200
#define PROC_REQUEST        0xc000
#define PROC_SET_CONFIG     0xc100
#define PROC_SET_CTRL       0xc101
#define SET_DEVICE_RESETS   0x0202
#define CTRL_CORE_HALT      0x00000001U
#define PROC_GET_STATUS     0xc400
#define DEV_AUTO_OFF        0
#define DEV_ON              2
#define CFG_LOCKSTEP        0x00000100U
#define CFG_ATCM_EN         0x00002000U
#define CFG_SINGLE_CORE     0x00008000U
/* reset: TCM_RSTBASE, BTCM_EN (CORE_CFG 0x880), DBG_EN, DBG_NIDEN */
#define CFG_RESET           0x00001803U
#define STS_LOCKSTEP_PERMITTED 0x00000100U

static bool set_device(QTestState *qts, uint32_t dev, uint8_t state)
{
    Msg m = msg(SET_DEVICE);

    stl_le_p(&m.b[8], dev);
    m.b[16] = state;
    return tisci(qts, &m);
}

static bool set_resets(QTestState *qts, uint32_t dev, uint32_t resets)
{
    Msg m = msg(SET_DEVICE_RESETS);

    stl_le_p(&m.b[8], dev);
    stl_le_p(&m.b[12], resets);
    return tisci(qts, &m);
}

static bool set_ctrl(QTestState *qts, uint8_t id, uint32_t set, uint32_t clr)
{
    Msg m = msg(PROC_SET_CTRL);

    m.b[8] = id;
    stl_le_p(&m.b[9], set);
    stl_le_p(&m.b[13], clr);
    return tisci(qts, &m);
}

static bool proc_request(QTestState *qts, uint8_t id)
{
    Msg m = msg(PROC_REQUEST);

    m.b[8] = id;
    return tisci(qts, &m);
}

static bool set_config(QTestState *qts, uint8_t id, uint32_t set,
                       uint32_t clr)
{
    Msg m = msg(PROC_SET_CONFIG);

    m.b[8] = id;
    stl_le_p(&m.b[17], set);
    stl_le_p(&m.b[21], clr);
    return tisci(qts, &m);
}

/* GET_STATUS: the configuration flags; *@sts the status flags */
static uint32_t get_config(QTestState *qts, uint8_t id, uint32_t *sts)
{
    Msg m = msg(PROC_GET_STATUS), r;

    m.b[8] = id;
    r = xfer(qts, &m);
    g_assert_true(ldl_le_p(&r.b[4]) & ACK);
    *sts = ldl_le_p(&r.b[25]);
    return ldl_le_p(&r.b[17]);
}

/*
 * #D10, U-Boot 445b45042c63 "remoteproc: k3-r5: Fix rproc init failure on
 * Split-mode _only_ devices" and TI Linux k3_r5_rproc_configure(): "the
 * LockStep configuration bit is Read-only on Split-mode _only_ devices
 * and system firmware will NACK any requests with the bit configured";
 * SINGLE_CORE "can only be configured on Core0", else NAK. The model
 * reports LOCKSTEP_PERMITTED clear. Direction: match the firmware: NAK,
 * configuration unchanged, a guest-error line. Linux and U-Boot don't
 * send the bit when lockstep is not permitted, so they are unaffected.
 */
/* HW-VERIFY(tisci): the firmware NAKs a TISCI processor SET_CONFIG that sets the LockStep bit on an R5F cluster whose lockstep fuse is not set, or SINGLE_CORE on core 1, and leaves the configuration unchanged; TI: not established in this pass (taken from U-Boot commit 445b45042c63 and TI Linux k3_r5_rproc_configure(): the LockStep bit is read-only on split-mode-only devices and system firmware will NACK any requests with the bit configured); check: on an EVM whose MAIN R5F clusters are split-only: from U-Boot or a Linux test module send the TISCI processor set-config message for a MAIN R5F core with the LockStep bit set: the model is right if the reply has no ACK and a following get-status shows the old configuration */
static void test_r5_lockstep_config(void)
{
    Log l;
    QTestState *qts = start_log(&l, NULL);
    uint32_t sts;

    g_assert_true(proc_request(qts, 0x06));     /* MAIN R5FSS0 core 0 */
    g_assert_true(proc_request(qts, 0x07));     /* MAIN R5FSS0 core 1 */
    g_assert_true(set_config(qts, 0x06, CFG_ATCM_EN, 0));
    g_assert_cmphex(get_config(qts, 0x06, &sts), ==, CFG_ATCM_EN | CFG_RESET);
    g_assert_cmphex(sts & STS_LOCKSTEP_PERMITTED, ==, 0);
    g_assert_false(set_config(qts, 0x06, 0, CFG_LOCKSTEP));
    g_assert_false(set_config(qts, 0x06, CFG_LOCKSTEP, CFG_ATCM_EN));
    g_assert_cmphex(get_config(qts, 0x06, &sts), ==, CFG_ATCM_EN | CFG_RESET);
    g_assert_cmpint(log_count(&l, "LOCKSTEP, read-only"), ==, 2);
    /* SINGLE_CORE: core 0 only */
    g_assert_false(set_config(qts, 0x07, CFG_SINGLE_CORE, 0));
    g_assert_cmphex(get_config(qts, 0x07, &sts), ==, CFG_RESET);
    g_assert_true(set_config(qts, 0x06, CFG_SINGLE_CORE, 0));
    g_assert_cmphex(get_config(qts, 0x06, &sts), ==,
                    CFG_ATCM_EN | CFG_SINGLE_CORE | CFG_RESET);
    g_assert_cmpint(log_count(&l, "core 0 only"), ==, 1);
    stop_log(qts, &l);
}

/*
 * #2, R5 split mode core order (PSC limitation; TI Linux 61f6f68447ab
 * "Wait for core0 power-up before powering up core1" and Padhi's sysfs
 * follow-up, Fixes 6dedbd1d5443: core1 is never powered before core0 and
 * core0 never powered down before core1). Silicon hangs on the wrong
 * order. Direction: model the rule, without a hang: the firmware NAKs
 * the SET_DEVICE and logs a guest error; the right order starts both.
 * MCU R5FSS0 core 0 is the boot core (powered by the ROM): core 1 there
 * may go on with core 0's device not set ON by a host.
 */
/* HW-VERIFY(tisci): a TISCI SET_DEVICE that powers core 1 of a split-mode R5F cluster while core 0 is off, or powers core 0 down while core 1 is on, is NAKed by the firmware (the model's stand-in for the hang of real silicon); TI: not established in this pass (TI Linux commit 61f6f68447ab: core 1 is never powered before core 0; the errata test's header says silicon hangs on the wrong order; no TI text gives the firmware's answer); check: EVM with both cores of a MAIN R5F cluster off: send TISCI_MSG_SET_DEVICE (0x0200) ON for the cluster's core 1 device first: the model is right if the reply is a NAK; a hang of the core's power-up or an ACK means the NAK is the model's invention only */
static void test_r5_split_core_order(void)
{
    Log l;
    QTestState *qts = start_log(&l, NULL);

    g_assert_false(set_device(qts, 340, DEV_ON));   /* core1, core0 off */
    g_assert_cmpint(log_count(&l, "R5 core 1 (device 340)"), ==, 1);
    g_assert_true(set_device(qts, 339, DEV_ON));
    g_assert_true(set_device(qts, 340, DEV_ON));
    g_assert_false(set_device(qts, 339, DEV_AUTO_OFF)); /* core1 still on */
    g_assert_cmpint(log_count(&l, "R5 core 0 (device 339)"), ==, 1);
    g_assert_true(set_device(qts, 340, DEV_AUTO_OFF));
    g_assert_true(set_device(qts, 339, DEV_AUTO_OFF));
    /* Other clusters alike; the boot cluster's core 1 may go first */
    g_assert_false(set_device(qts, 344, DEV_ON));
    g_assert_true(set_device(qts, 347, DEV_ON));
    g_assert_true(set_device(qts, 347, DEV_AUTO_OFF));
    stop_log(qts, &l);
}

/*
 * TRM SPRUJ52E 6.3.2.2 / 6.3.2.4.1: "CPU1 cannot be out of reset if CPU0 is
 * not", for the local resets (TISCI SET_DEVICE_RESETS bit 0) too: core 1's
 * reset is not released, nor core 1 powered with its reset released, while
 * core 0 is in reset; core 0 is not put in reset while core 1 is out of reset
 * and released to run (CORE_HALT clear). A halted core 1 may stay out of
 * reset (TI's SBL). The MCU cluster's core 0 is the boot core: its core 1 is
 * free.
 */
static void test_r5_split_reset_order(void)
{
    Log l;
    QTestState *qts = start_log(&l, NULL);

    g_assert_true(set_device(qts, 339, DEV_ON));
    g_assert_true(set_resets(qts, 339, 1));         /* core 0 in reset */
    g_assert_true(set_resets(qts, 340, 1));         /* core 1 off: free */
    g_assert_true(set_device(qts, 340, DEV_ON));    /* its reset held */
    g_assert_false(set_resets(qts, 340, 0));
    g_assert_cmpint(log_count(&l, "releases R5 core 1 (device 340)"), ==, 1);
    g_assert_true(set_resets(qts, 339, 0));
    g_assert_true(set_resets(qts, 340, 0));         /* now in order */

    /* core 1 out of reset but halted: core 0 may go into reset */
    g_assert_true(set_resets(qts, 339, 1));
    g_assert_true(set_resets(qts, 339, 0));
    g_assert_true(proc_request(qts, 0x07));
    g_assert_true(set_ctrl(qts, 0x07, 0, CTRL_CORE_HALT));
    g_assert_false(set_resets(qts, 339, 1));        /* core 1 released */
    g_assert_cmpint(log_count(&l, "puts R5 core 0 (device 339)"), ==, 1);
    g_assert_true(set_ctrl(qts, 0x07, CTRL_CORE_HALT, 0));
    g_assert_true(set_resets(qts, 339, 1));
    g_assert_true(set_resets(qts, 339, 0));

    /* powering core 1 with its reset released while core 0 is in reset */
    g_assert_true(set_device(qts, 340, DEV_AUTO_OFF));
    g_assert_true(set_resets(qts, 339, 1));
    g_assert_false(set_device(qts, 340, DEV_ON));
    g_assert_cmpint(log_count(&l, "local reset released"), ==, 1);
    g_assert_true(set_resets(qts, 339, 0));
    g_assert_true(set_device(qts, 340, DEV_ON));

    /* MCU R5FSS0: core 0 is the boot core, core 1 is not held by it */
    g_assert_true(set_resets(qts, 347, 1));
    g_assert_true(set_device(qts, 347, DEV_ON));
    g_assert_true(set_resets(qts, 347, 0));
    g_assert_true(set_device(qts, 347, DEV_AUTO_OFF));
    stop_log(qts, &l);
}

/* ---- #3, #4, #5: the main UDMAP's block copy ---- */

#define RM_RING_CFG         0x1110
#define TX_CH_CFG           0x1205
#define RX_CH_CFG           0x1215
#define PSIL_PAIR           0x1280
#define UDMAP_DEV           319
#define NAVSS_DEV           280
#define RINGACC_DEV         315
#define TCHANRT(c)          (0x35000000ULL + (c) * 0x1000)
#define RCHANRT(c)          (0x34000000ULL + (c) * 0x1000)
#define RT_CTL              0x000
#define RT_BCNT             0x408
#define CTL_EN              (1U << 31)
#define CTL_TDOWN           (1U << 30)
#define CTL_FTDOWN          (1U << 28)
#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_OCC            0x18
#define CQ                  878
#define RAM                 0x80000000ULL
#define RING0_MEM           (RAM + 0x100000)
#define CQ_MEM              (RAM + 0x101000)
#define DESC                (RAM + 0x102000)
#define SRC                 (RAM + 0x200000)
#define DST                 (RAM + 0x300000)
#define BIG_SRC             (RAM + 0x1000000)
#define BIG_DST             (RAM + 0x3000000)
#define TCM_DESC            0x05c00000ULL   /* MAIN R5FSS0 core 0 ATCM */
#define CSF_SUPR_EVT        0x04
#define CSF_EOL_ICNT0       0x10
#define CSF_EOP             0x80

static bool ring_cfg(QTestState *qts, uint16_t ring, uint64_t base)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], 16);
    m.b[28] = 1;                        /* MESSAGE */
    m.b[29] = 1;                        /* 8-byte elements */
    return tisci(qts, &m);
}

/* tchan 0 and rchan 0 as udma_tisci_m2m_channel_config() sets them up */
static void bcopy_setup(QTestState *qts)
{
    Msg m;

    g_assert_true(ring_cfg(qts, 0, RING0_MEM));
    g_assert_true(ring_cfg(qts, CQ, CQ_MEM));
    m = msg(TX_CH_CFG);
    stl_le_p(&m.b[8], 0x4e1f);
    stw_le_p(&m.b[12], UDMAP_DEV);
    m.b[20] = 12;                       /* block copy */
    stw_le_p(&m.b[22], 4);
    stw_le_p(&m.b[25], CQ);
    m.b[33] = 3;
    g_assert_true(tisci(qts, &m));
    m = msg(RX_CH_CFG);
    stl_le_p(&m.b[8], 0x5e1f);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[16], 4);
    stw_le_p(&m.b[18], CQ);
    m.b[30] = 12;
    m.b[33] = 3;
    g_assert_true(tisci(qts, &m));
    m = msg(PSIL_PAIR);
    stl_le_p(&m.b[8], NAVSS_DEV);
    stl_le_p(&m.b[12], 0x1000);
    stl_le_p(&m.b[16], 0x9000);
    g_assert_true(tisci(qts, &m));
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
}

/* A one-TR descriptor at @d: type 15, ICNT0 x ICNT1 bytes, CSF @csf */
static void bcopy_desc(QTestState *qts, uint64_t d, uint64_t src,
                       uint64_t dst, uint16_t cnt0, uint16_t cnt1,
                       uint8_t csf)
{
    uint8_t z[64 * 2 + 4] = { 0 };
    uint64_t t = d + 64;

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, 3U << 30);                 /* TR, one TR */
    qtest_writel(qts, d + 4, (2U << 24) | 0x3fff);  /* 64-byte records */
    qtest_writel(qts, d + 8, CQ);
    qtest_writel(qts, d + 128, 0xff);               /* response */
    qtest_writel(qts, t, 15 | ((uint32_t)csf << 24));
    qtest_writew(qts, t + 4, cnt0);
    qtest_writew(qts, t + 6, cnt1);
    qtest_writeq(qts, t + 8, src);
    qtest_writel(qts, t + 16, cnt0);
    qtest_writew(qts, t + 20, 1);
    qtest_writew(qts, t + 22, 1);
    qtest_writel(qts, t + 36, cnt0);
    qtest_writeq(qts, t + 40, dst);
    qtest_writew(qts, t + 56, cnt0);
    qtest_writew(qts, t + 58, cnt1);
    qtest_writew(qts, t + 60, 1);
    qtest_writew(qts, t + 62, 1);
}

/* Wait for one completion on the CQ; its ring element */
static uint64_t cq_pop(QTestState *qts)
{
    for (int i = 0; i < 2000; i++) {
        if (qtest_readl(qts, RING_RT(CQ) + RING_OCC) & 0x1fffff) {
            break;
        }
        g_usleep(1000);
    }
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC) & 0x1fffff,
                     >=, 1);
    return qtest_readq(qts, RING_FIFO(CQ) + 0x1f8);
}

/* One copy of @cnt0 x @cnt1 bytes with descriptor @d: completed and right */
static void bcopy_check(QTestState *qts, uint64_t d, uint16_t cnt0,
                        uint16_t cnt1, uint8_t csf, uint8_t seed)
{
    size_t n = cnt0 * cnt1;
    g_autofree uint8_t *src = g_malloc(n);
    g_autofree uint8_t *dst = g_malloc0(n);

    for (size_t i = 0; i < n; i++) {
        src[i] = seed + i * 7;
    }
    qtest_memwrite(qts, SRC, src, n);
    qtest_memwrite(qts, DST, dst, n);
    bcopy_desc(qts, d, SRC, DST, cnt0, cnt1, csf);
    qtest_writeq(qts, RING_FIFO(0) + 0x200 + 0x1f8, d);
    g_assert_cmphex(cq_pop(qts), ==, d);
    g_assert_cmphex(qtest_readl(qts, d + 128) & 0xff, ==, 0);  /* status */
    qtest_memread(qts, DST, dst, n);
    g_assert_cmpint(memcmp(src, dst, n), ==, 0);
}

/*
 * #3, erratum i2234 (SPRZ536C; Linux k3-udma.c sets CPPI5_TR_CSF_EOL_ICNT0
 * for UDMA): a type 15 TR with ICNT0 < 64 and no EOL hangs on silicon.
 * Direction: warn, never hang: both copies complete with the right data,
 * the one without EOL_ICNT0 logs one "i2234" guest error.
 */
static void test_udma_i2234(void)
{
    Log l;
    QTestState *qts = start_log(&l, NULL);

    bcopy_setup(qts);
    bcopy_check(qts, DESC, 16, 4, CSF_SUPR_EVT | CSF_EOL_ICNT0 | CSF_EOP,
                1);
    g_assert_cmpint(log_count(&l, "i2234"), ==, 0);
    bcopy_check(qts, DESC, 16, 4, CSF_SUPR_EVT | CSF_EOP, 2);
    g_assert_cmpint(log_count(&l, "i2234"), ==, 1);
    /* ICNT0 of 64 is fine without EOL */
    bcopy_check(qts, DESC, 64, 4, CSF_SUPR_EVT | CSF_EOP, 3);
    g_assert_cmpint(log_count(&l, "i2234"), ==, 1);
    stop_log(qts, &l);
}

/*
 * #5, erratum i2320 (SPRZ536C, "Workaround: None"): UDMA descriptors and
 * TRs must not be in an R5F's TCM. Direction: warn (a lint), keep
 * working: the copy with its descriptor in MAIN R5FSS0 core 0's ATCM (SoC
 * alias 0x05c00000) completes and one "i2320" guest error names it; one
 * in DDR logs nothing.
 */
static void test_udma_i2320(void)
{
    Log l;
    QTestState *qts = start_log(&l, NULL);

    bcopy_setup(qts);
    bcopy_check(qts, DESC, 256, 4, CSF_SUPR_EVT | CSF_EOL_ICNT0 | CSF_EOP,
                4);
    g_assert_cmpint(log_count(&l, "i2320"), ==, 0);
    bcopy_check(qts, TCM_DESC, 256, 4,
                CSF_SUPR_EVT | CSF_EOL_ICNT0 | CSF_EOP, 5);
    g_assert_cmpint(log_count(&l, "i2320"), ==, 1);
    stop_log(qts, &l);
}

/*
 * #4, erratum i2146 (SPRZ536C): FTDOWN is not readable in the tchan's RT
 * CTL. Direction: match silicon: FTDOWN (bit 28) reads 0, also while the
 * forced teardown waits behind a copy in flight; the teardown completes
 * and the teardown-complete message has the forced bit (31) set.
 */
static void test_udma_i2146(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint32_t cnt0 = 32768, cnt1 = 1024;       /* 32 MiB */
    uint32_t ctl, bcnt;

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    bcopy_setup(qts);
    bcopy_desc(qts, DESC, BIG_SRC, BIG_DST, cnt0, cnt1,
               CSF_SUPR_EVT | CSF_EOL_ICNT0 | CSF_EOP);
    qtest_writeq(qts, RING_FIFO(0) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN | CTL_FTDOWN);
    ctl = qtest_readl(qts, TCHANRT(0) + RT_CTL);
    bcnt = qtest_readl(qts, TCHANRT(0) + RT_BCNT);
    g_assert_cmphex(ctl & CTL_FTDOWN, ==, 0);
    if (bcnt < cnt0 * cnt1) {
        /* In flight: EN still reads 1 */
        g_assert_cmphex(ctl & CTL_EN, ==, CTL_EN);
    } else {
        g_test_message("the copy was done before the read (%u bytes)",
                       bcnt);
    }
    /* The copy, then the forced teardown's message */
    g_assert_cmphex(cq_pop(qts), ==, DESC);
    g_assert_cmphex(cq_pop(qts) & 0xffffffff, ==, 0x80000001);
    /*
     * EN clear, TX_TEARDOWN left set: workbook sheet 208 TCHANRT_CTL_j
     * bit 30 stays 1 once the teardown has finished; FTDOWN reads 0
     * (i2146).
     */
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, CTL_TDOWN);
    qtest_quit(qts);
}

/* ---- #12 MSMC i2378 ---- */

/*
 * #12, erratum i2378 (SPRZ536C): software writes 0x303 to RT_WAY_SELECT
 * (0x6E008000) and NRT_WAY_SELECT (0x6E008008). Direction: accept the
 * workaround: no abort, the value reads back.
 */
static void test_msmc_i2378(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, 0x6e008000, 0x303);
    qtest_writel(qts, 0x6e008008, 0x303);
    g_assert_cmphex(qtest_readl(qts, 0x6e008000), ==, 0x303);
    g_assert_cmphex(qtest_readl(qts, 0x6e008008), ==, 0x303);
    qtest_quit(qts);
}

/*
 * MCAN i2278/i2279 (SPRZ536C, SPRZ455G): dedicated TX buffers with the
 * same ID requested one after the other may go out of order on silicon.
 * The model does not reorder (non-deterministic on silicon); TI's two
 * workarounds must give buffer order: (a) one TXBAR write for all, (b)
 * the TX FIFO; and (c) separate requests go out in request order.
 * main_mcan0 sends, main_mcan1 receives on one can-bus, instant timing
 * (ti-mcan-test's setup). Byte 0 of each frame carries its buffer number.
 */
#define MCAN_CORE(n)    (0x02701000ULL + (n) * 0x10000)
#define MCAN_MRAM(n)    (0x02708000ULL + (n) * 0x10000)
#define MCAN_TXB        0x3b00
#define MCAN_RXF0       0x0400
#define MCAN_ELEM       72

static void mcan_wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, MCAN_CORE(n) + off, v);
}

static void mcan_setup(QTestState *q, int n, uint32_t txbc)
{
    mcan_wr(q, n, 0x18, 0x1);                       /* CCCR INIT */
    mcan_wr(q, n, 0x18, 0x3);                       /* INIT | CCE */
    mcan_wr(q, n, 0xa0, MCAN_RXF0 | 64 << 16);      /* RXF0C */
    mcan_wr(q, n, 0xbc, 0x777);                     /* RXESC */
    mcan_wr(q, n, 0xc0, MCAN_TXB | txbc);           /* TXBC */
    mcan_wr(q, n, 0xc8, 7);                         /* TXESC */
    mcan_wr(q, n, 0x18, 0);                         /* run, classic */
}

static void mcan_put(QTestState *q, int buf)
{
    uint64_t a = MCAN_MRAM(0) + MCAN_TXB + buf * MCAN_ELEM;

    qtest_writel(q, a, 0x123 << 18);                /* same std ID */
    qtest_writel(q, a + 4, 1 << 16);                /* DLC 1 */
    qtest_writel(q, a + 8, buf);
}

/* The receiver's RX FIFO 0 holds frames with byte 0 = order[0..3]. */
static void mcan_expect(QTestState *q, const int *order)
{
    uint32_t s = qtest_readl(q, MCAN_CORE(1) + 0xa4);   /* RXF0S */
    int get = (s >> 8) & 0x3f;

    g_assert_cmpuint(s & 0x7f, ==, 4);
    for (int i = 0; i < 4; i++) {
        uint64_t e = MCAN_MRAM(1) + MCAN_RXF0 + ((get + i) % 64) * MCAN_ELEM;

        g_assert_cmphex(qtest_readl(q, e), ==, 0x123 << 18);
        g_assert_cmpint(qtest_readl(q, e + 8) & 0xff, ==, order[i]);
    }
    mcan_wr(q, 1, 0xa8, (get + 3) % 64);            /* RXF0A: all read */
}

static void test_mcan_same_id(void)
{
    static const int in_order[4] = { 0, 1, 2, 3 };
    static const int requested[4] = { 2, 0, 3, 1 };
    QTestState *q = qtest_init("-object can-bus,id=canbus "
                               "-machine j784s4-evm,mcan-main0-bus=canbus,"
                               "mcan-main1-bus=canbus "
                               "-global m_can.timing=instant");

    /* (a) four dedicated buffers (NDTB 4, TFQS 0), one TXBAR write */
    mcan_setup(q, 0, 4 << 16);
    mcan_setup(q, 1, 0);
    for (int b = 0; b < 4; b++) {
        mcan_put(q, b);
    }
    mcan_wr(q, 0, 0xd0, 0xf);                       /* TXBAR */
    g_assert_cmphex(qtest_readl(q, MCAN_CORE(0) + 0xd8) & 0xf, ==, 0xf);
    mcan_expect(q, in_order);

    /* (c) the same buffers requested one at a time, out of number order */
    for (int i = 0; i < 4; i++) {
        mcan_put(q, requested[i]);
        mcan_wr(q, 0, 0xd0, 1u << requested[i]);
        qtest_clock_step(q, 100 * 1000);            /* 100 us apart */
    }
    mcan_expect(q, requested);

    /* (b) TX FIFO (TFQM 0, TFQS 4): FIFO order, whatever the put index */
    mcan_setup(q, 0, 4 << 24);
    for (int i = 0; i < 4; i++) {
        int put = (qtest_readl(q, MCAN_CORE(0) + 0xc4) >> 16) & 0x1f;
        uint64_t a = MCAN_MRAM(0) + MCAN_TXB + put * MCAN_ELEM;

        qtest_writel(q, a, 0x123 << 18);
        qtest_writel(q, a + 4, 1 << 16);
        qtest_writel(q, a + 8, i);
        mcan_wr(q, 0, 0xd0, 1u << put);
    }
    mcan_expect(q, in_order);
    qtest_quit(q);
}

/*
 * MCAN MRAF (Linux m_can.c applies its MRAF workaround only for CREL
 * version <= 3.1; SoC-problems table #18) and the level interrupt that
 * Linux 743375f8deee relies on (driver-fixes table #2): the model reports
 * CREL 3.2.x, never sets IR.MRAF (bit 17), and its int0 line is the level
 * of IR & IE, so acking one of two pending bits leaves it high.
 * main_mcan0 -> main_mcan1, as in mcan-same-id; int0 of main_mcan1 is
 * GIC SPI 159 - 32.
 */
static void test_mcan_mraf_level(void)
{
    QTestState *q = qtest_init("-object can-bus,id=canbus "
                               "-machine j784s4-evm,mcan-main0-bus=canbus,"
                               "mcan-main1-bus=canbus "
                               "-global m_can.timing=instant");
    const int spi1 = 159 - 32;
    uint32_t crel = qtest_readl(q, MCAN_CORE(1) + 0x00);

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    g_assert_cmphex(crel >> 20, ==, 0x323);          /* REL 3, STEP 2, SUB 3 */
    mcan_setup(q, 0, 4 << 16);
    mcan_setup(q, 1, 4 << 16);
    mcan_wr(q, 1, 0x54, 0x3fffffff);                /* IE: all */
    mcan_wr(q, 1, 0x5c, 1);                         /* ILE: int0 */
    mcan_wr(q, 1, 0xe0, 0xf);                       /* TXBTIE */
    mcan_wr(q, 1, 0x50, 0xffffffff);                /* IR: clear */
    g_assert_false(qtest_get_irq(q, spi1));

    /* mcan1 receives (RF0N) and then sends one itself (TC) */
    mcan_put(q, 0);
    mcan_wr(q, 0, 0xd0, 1);
    qtest_writel(q, MCAN_MRAM(1) + MCAN_TXB, 0x321 << 18);
    qtest_writel(q, MCAN_MRAM(1) + MCAN_TXB + 4, 1 << 16);
    mcan_wr(q, 1, 0xd0, 1);
    g_assert_cmphex(qtest_readl(q, MCAN_CORE(1) + 0x50) & 0x201, ==, 0x201);
    g_assert_cmphex(qtest_readl(q, MCAN_CORE(1) + 0x50) & (1u << 17), ==, 0);
    g_assert_true(qtest_get_irq(q, spi1));
    mcan_wr(q, 1, 0x50, 0x1);                       /* ack RF0N only */
    g_assert_true(qtest_get_irq(q, spi1));          /* TC still pending */
    mcan_wr(q, 1, 0x50, 0x200);                     /* ack TC */
    g_assert_cmphex(qtest_readl(q, MCAN_CORE(1) + 0x50) & 0x201, ==, 0);
    /* MRAF is write-1-to-clear like the rest and stays clear */
    mcan_wr(q, 1, 0x50, 1u << 17);
    g_assert_cmphex(qtest_readl(q, MCAN_CORE(1) + 0x50) & (1u << 17), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("j784s4-evm")) {
        qtest_add_func("/j784s4-errata/uart-i2310", test_uart_i2310);
        qtest_add_func("/j784s4-errata/r5-lockstep-config",
                       test_r5_lockstep_config);
        qtest_add_func("/j784s4-errata/r5-split-core-order",
                       test_r5_split_core_order);
        qtest_add_func("/j784s4-errata/r5-split-reset-order",
                       test_r5_split_reset_order);
        qtest_add_func("/j784s4-errata/udma-i2234", test_udma_i2234);
        qtest_add_func("/j784s4-errata/udma-i2146", test_udma_i2146);
        qtest_add_func("/j784s4-errata/udma-i2320", test_udma_i2320);
        qtest_add_func("/j784s4-errata/msmc-i2378", test_msmc_i2378);
        qtest_add_func("/j784s4-errata/mcan-same-id", test_mcan_same_id);
        qtest_add_func("/j784s4-errata/mcan-mraf-level",
                       test_mcan_mraf_level);
    }
    return g_test_run();
}
