/*
 * QTests for the J784S4 GPIO modules (ti-k3-gpio) on the j784s4-evm
 * machine
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's register spreadsheet
 * J784S4_Registers_Public_20250808.xlsx sheet 126 (layout, reset values),
 * TRM SPRUJ52E §12.1.2 (behaviour) and §5.5.16.3 (pins wired), TISCI
 * 12.02.03 interrupt_cfg.html (bank -> router input, router output ->
 * GIC INTID). The TISCI helpers are those of ti-k3-intr-test.c: host 12
 * (A72_2) writes secure proxy thread 13 and reads thread 11.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qobject/qdict.h"
#include "qobject/qjson.h"
#include "qapi/error.h"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60

#define AOP                 (1U << 1)
#define ACK                 (1U << 1)
#define RM_IRQ_SET          0x1000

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
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return resp;
}

static bool acked(const Msg *r)
{
    return ldl_le_p(&r->b[4]) & ACK;
}

static bool irq_msg(QTestState *qts, uint16_t type, uint32_t valid,
                    uint16_t src_id, uint16_t src_index, uint16_t dst_id,
                    uint16_t dst_irq, uint8_t shost)
{
    Msg m = msg(type), r;

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], src_id);
    stw_le_p(&m.b[14], src_index);
    stw_le_p(&m.b[16], dst_id);
    stw_le_p(&m.b[18], dst_irq);
    m.b[27] = shost;
    r = xfer(qts, &m);
    return acked(&r);
}

static bool irq_set(QTestState *qts, uint16_t dev, uint16_t in, uint16_t out)
{
    return irq_msg(qts, RM_IRQ_SET, 0x3, dev, in, dev, out, 0xff);
}

#define MAIN0               0x00600000ULL
#define WKUP0               0x42110000ULL
#define MAIN0_PATH          "/machine/soc/main-gpio0"
#define WKUP0_PATH          "/machine/soc/wkup-gpio0"
#define GIC_PATH            "/machine/soc/gic"

#define PID_REG             0x00
#define PCR                 0x04
#define BINTEN              0x08
#define SET(k)              (0x10 + 0x28 * (k))
#define DIR(k)              (SET(k) + 0x00)
#define OUT_DATA(k)         (SET(k) + 0x04)
#define SET_DATA(k)         (SET(k) + 0x08)
#define CLR_DATA(k)         (SET(k) + 0x0c)
#define IN_DATA(k)          (SET(k) + 0x10)
#define SET_RIS_TRIG(k)     (SET(k) + 0x14)
#define CLR_RIS_TRIG(k)     (SET(k) + 0x18)
#define SET_FAL_TRIG(k)     (SET(k) + 0x1c)
#define CLR_FAL_TRIG(k)     (SET(k) + 0x20)
#define INTSTAT(k)          (SET(k) + 0x24)
#define GPIO_PID            0x44832905

static const uint64_t bases[] = {
    0x00600000, 0x00610000, 0x00620000, 0x00630000, 0x42110000, 0x42100000,
};

static int count(const char *text, const char *what)
{
    int n = 0;

    for (const char *p = text; (p = strstr(p, what)); p++) {
        n++;
    }
    return n;
}

/*
 * The pads as software sets them up for GPIO use: at reset nearly every
 * PADCONFIGn has TX_DIS = 1 (register sheet 76, e.g. PADCONFIG1 08214007h:
 * "1 - Driver is disabled"), so no GPIO output reaches its pin until the
 * pad is written. MUXMODE 7, receiver on, no pull, driver on: MAIN
 * PADCONFIG0-66 and WKUP PADCONFIG0-100 (no 13, 25, 98, 99). After each
 * reset again: the reset takes the pads back.
 */
static void pads_gpio(QTestState *qts)
{
    /* TRM 5.1.2.3: partition 7 (the pads) takes writes once kicked */
    qtest_writel(qts, 0x0011d008, 0x68ef3490);
    qtest_writel(qts, 0x0011d00c, 0xd172bc5a);
    qtest_writel(qts, 0x4301d008, 0x68ef3490);
    qtest_writel(qts, 0x4301d00c, 0xd172bc5a);
    for (int n = 0; n <= 66; n++) {
        qtest_writel(qts, 0x0011c000 + 4 * n, 0x00050007);
    }
    for (int n = 0; n <= 100; n++) {
        if (n != 13 && n != 25 && n != 98 && n != 99) {
            qtest_writel(qts, 0x4301c000 + 4 * n, 0x00050007);
        }
    }
}

static QTestState *gpio_init(const char *args)
{
    /* pmic_*() poll WKUP_I2C0 without stepping the clock: no bus timing */
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off %s",
                                  args);

    pads_gpio(qts);
    return qts;
}

static void drive(QTestState *qts, const char *path, int pin, int level)
{
    qtest_set_irq_in(qts, path, NULL, pin, level);
}

/* 1. Reset values at all six bases; reserved offsets RAZ and logged. */
static void test_reset(void)
{
    g_autofree char *dir = g_dir_make_tmp("ti-k3-gpio-XXXXXX", NULL);
    g_autofree char *log = g_strdup_printf("%s/qemu.log", dir);
    g_autofree char *args = g_strdup_printf("-machine j784s4-evm "
                                            "-d guest_errors -D %s", log);
    g_autofree char *text = NULL;
    QTestState *qts;

    g_assert(dir);
    qts = qtest_init(args);
    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        uint64_t b = bases[i];

        g_assert_cmphex(qtest_readl(qts, b + PID_REG), ==, GPIO_PID);
        g_assert_cmphex(qtest_readl(qts, b + PCR), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + BINTEN), ==, 0);
        for (int k = 0; k < 5; k++) {
            g_assert_cmphex(qtest_readl(qts, b + DIR(k)), ==, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + OUT_DATA(k)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, b + SET_RIS_TRIG(k)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, b + SET_FAL_TRIG(k)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, b + INTSTAT(k)), ==, 0);
            /*
             * Undriven inputs read 0; wkup_gpio0 39 is PMIC-A's nINT, low
             * after power-up: BIST_PASS_INT and ENABLE_INT are pending
             * until software clears them (TI SLVUCI2A 6.1). wkup_gpio1
             * reads the same pad (shared pads), so it reads 0 there too.
             */
            g_assert_cmphex(qtest_readl(qts, b + IN_DATA(k)), ==, 0);
        }
    }
    g_assert_cmphex(qtest_readl(qts, MAIN0 + 0x0c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + 0xd8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + 0xfc), ==, 0);
    /*
     * Pins without a pad (main 66-143): their register bits are stored as
     * the sheet gives them (R/W, W1TS, W1TC), but no pad follows them
     * (IN_DATA 0, no edge). TI's probe idiom (CLR_*_TRIG and INTSTAT =
     * ~0) is not logged; the first write that sets such a bit is, once
     * per reset.
     */
    qtest_writel(qts, MAIN0 + CLR_RIS_TRIG(2), 0xffffffff);
    qtest_writel(qts, MAIN0 + CLR_FAL_TRIG(3), 0xffffffff);
    qtest_writel(qts, MAIN0 + INTSTAT(2), 0xffffffff);
    qtest_writel(qts, MAIN0 + CLR_DATA(2), 0xffffffff);
    qtest_writel(qts, MAIN0 + DIR(2), 0xffffffff);
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(2), 0xffffffff);
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(3), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + SET_RIS_TRIG(2)), ==,
                    0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + SET_RIS_TRIG(3)), ==,
                    0xffffffff);
    qtest_writel(qts, MAIN0 + OUT_DATA(2), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + OUT_DATA(2)), ==, 0xffffffff);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + OUT_DATA(2)), ==, 0);
    qtest_writel(qts, MAIN0 + OUT_DATA(2), 0xffffffff);
    qtest_writel(qts, MAIN0 + SET_DATA(2), 0x3);
    qtest_system_reset(qts);
    pads_gpio(qts);
    qtest_writel(qts, MAIN0 + DIR(2), 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + DIR(2)), ==, 0);
    qtest_writel(qts, MAIN0 + OUT_DATA(2), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(2)), ==, 0x3);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(2)), ==, 0);
    /* bank 8: bits 31:16 reserved, DIR8's read FFFFh */
    qtest_writel(qts, MAIN0 + DIR(4), 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + DIR(4)), ==, 0xffff0000);
    qtest_writel(qts, MAIN0 + OUT_DATA(4), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + OUT_DATA(4)), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(4)), ==, 0);
    /* wkup: 89 pins, set 2 bits 0-24 have a pad */
    qtest_writel(qts, WKUP0 + OUT_DATA(2), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + OUT_DATA(2)), ==, 0xffffffff);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    g_assert_cmpint(count(text, "read of reserved offset"), ==, 3);
    g_assert_cmpint(count(text, "pins without a pad"), ==, 4);
    g_assert_cmpint(count(text, "dev 163: write 0xffffffff to 0x74 sets "
                          "bits 0xfffffffc of pins without a pad"), ==, 1);
    g_assert_cmpint(count(text, "dev 163: write 0xffffffff to 0x64 sets "
                          "bits 0xfffffffc of pins without a pad"), ==, 1);
    g_assert_cmpint(count(text, "dev 163: write 0x00000000 to 0x60 sets "
                          "bits 0xfffffffc of pins without a pad"), ==, 1);
    g_assert_cmpint(count(text, "dev 167: write 0xffffffff to 0x64 sets "
                          "bits 0xfe000000 of pins without a pad"), ==, 1);
    unlink(log);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/* 2. Outputs: SET/CLR_DATA, IN_DATA follows, the out-line follows. */
static void test_output(void)
{
    QTestState *qts = gpio_init("-machine j784s4-evm");

    qtest_irq_intercept_out(qts, MAIN0_PATH);
    qtest_writel(qts, MAIN0 + DIR(0), ~0x20u);
    qtest_writel(qts, MAIN0 + SET_DATA(0), 0x20);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + OUT_DATA(0)), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + SET_DATA(0)), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + CLR_DATA(0)), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0x20);
    g_assert_true(qtest_get_irq(qts, 5));
    qtest_writel(qts, MAIN0 + CLR_DATA(0), 0x20);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    g_assert_false(qtest_get_irq(qts, 5));
    /* An input pin: OUT changes, the pin does not. */
    qtest_writel(qts, MAIN0 + SET_DATA(0), 0x40);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + OUT_DATA(0)), ==, 0x40);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    g_assert_false(qtest_get_irq(qts, 6));
    /* ... until it becomes an output; IN_DATA reads what it drives. */
    qtest_writel(qts, MAIN0 + DIR(0), ~0x60u);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0x40);
    g_assert_true(qtest_get_irq(qts, 6));
    /* An output ignores the outside level. */
    drive(qts, MAIN0_PATH, 6, 0);
    drive(qts, MAIN0_PATH, 5, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0x40);
    /* OUT_DATA written whole, set 1 (pins 32-63). */
    qtest_writel(qts, MAIN0 + DIR(1), 0);
    qtest_writel(qts, MAIN0 + OUT_DATA(1), 0x80000001);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(1)), ==, 0x80000001);
    g_assert_true(qtest_get_irq(qts, 32));
    g_assert_true(qtest_get_irq(qts, 63));
    qtest_quit(qts);
}

/*
 * PMIC-A's nINT (wkup_gpio0 39) is low after power-up: BIST_PASS_INT and
 * ENABLE_INT are pending (TI SLVUCI2A 6.1). Clear them over wkup_i2c0 as
 * TI's Linux tps6594-core does at probe (NSLEEP bits first), so that nINT
 * is high.
 */
#define WKUP_I2C0_BASE      0x42120000ULL

static void pmic_write1(QTestState *qts, uint8_t reg, uint8_t v)
{
    qtest_writew(qts, WKUP_I2C0_BASE + 0xac, 0x48);             /* SA */
    qtest_writew(qts, WKUP_I2C0_BASE + 0x98, 2);                /* CNT */
    qtest_writew(qts, WKUP_I2C0_BASE + 0xa4, 0x8603);  /* EN MST TRX STP STT */
    qtest_writew(qts, WKUP_I2C0_BASE + 0x9c, reg);
    qtest_writew(qts, WKUP_I2C0_BASE + 0x9c, v);
    g_assert_false(qtest_readw(qts, WKUP_I2C0_BASE + 0x24) & 2);  /* NACK */
}

static void pmic_startup_ack(QTestState *qts)
{
    qtest_writew(qts, WKUP_I2C0_BASE + 0x10, 2);                /* SRST */
    (void)qtest_readw(qts, WKUP_I2C0_BASE + 0x90);
    pmic_write1(qts, 0x86, 0x03);
    pmic_write1(qts, 0x66, 0x01);
    pmic_write1(qts, 0x65, 0x26);
}

/* 3. Inputs: in-line and the pin<N> property. */
static void test_input(void)
{
    QTestState *qts = gpio_init("-machine j784s4-evm");
    QDict *r;

    pmic_startup_ack(qts);
    drive(qts, WKUP0_PATH, 40, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(1)), ==, 0x180);
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': '" WKUP0_PATH "', 'property': 'pin40' } }");
    g_assert_true(qdict_get_bool(r, "return"));
    qobject_unref(r);
    r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                  " 'path': '" WKUP0_PATH "', 'property': 'pin40',"
                  " 'value': false } }");
    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(1)), ==, 0x80);
    r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                  " 'path': '" MAIN0_PATH "', 'property': 'pin65',"
                  " 'value': true } }");
    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(2)), ==, 0x2);
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': '" WKUP0_PATH "', 'property': 'pin39' } }");
    g_assert_true(qdict_get_bool(r, "return"));
    qobject_unref(r);
    /* No property for an unwired pin. */
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': '" MAIN0_PATH "', 'property': 'pin66' } }");
    g_assert_true(qdict_haskey(r, "error"));
    qobject_unref(r);
    qtest_quit(qts);
}

/* 4. Edge detection into INTSTAT. */
static void test_edges(void)
{
    QTestState *qts = gpio_init("-machine j784s4-evm");

    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), 0x8);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + SET_RIS_TRIG(0)), ==, 0x8);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + CLR_RIS_TRIG(0)), ==, 0x8);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + SET_FAL_TRIG(0)), ==, 0);
    /* Rising only. */
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x8);
    qtest_writel(qts, MAIN0 + INTSTAT(0), 0x8);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0);
    drive(qts, MAIN0_PATH, 3, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0);
    /* Falling only. */
    qtest_writel(qts, MAIN0 + CLR_RIS_TRIG(0), 0x8);
    qtest_writel(qts, MAIN0 + SET_FAL_TRIG(0), 0x8);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + SET_RIS_TRIG(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + CLR_FAL_TRIG(0)), ==, 0x8);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0);
    drive(qts, MAIN0_PATH, 3, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x8);
    /* Write 1 clears; 0 bits stay. */
    qtest_writel(qts, MAIN0 + INTSTAT(0), 0x4);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x8);
    qtest_writel(qts, MAIN0 + INTSTAT(0), 0x8);
    /* Both edges. */
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), 0x8);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x8);
    qtest_writel(qts, MAIN0 + INTSTAT(0), 0x8);
    drive(qts, MAIN0_PATH, 3, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x8);
    qtest_writel(qts, MAIN0 + INTSTAT(0), 0x8);
    /* Setting a trigger on a steady level latches nothing. */
    drive(qts, MAIN0_PATH, 7, 1);
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), 0x80);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0);
    /* An output toggled by software triggers too (pin 36, set 1 bit 4). */
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(1), 0x10);
    qtest_writel(qts, MAIN0 + DIR(1), ~0x10u);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(1)), ==, 0);
    qtest_writel(qts, MAIN0 + SET_DATA(1), 0x10);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(1)), ==, 0x10);
    /* A pin becoming an output at a new level is an edge as well. */
    qtest_writel(qts, MAIN0 + SET_FAL_TRIG(0), 0x80);
    qtest_writel(qts, MAIN0 + DIR(0), ~0x80u);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x80);
    qtest_quit(qts);
}

/*
 * A QEMU tracing the bank pulses and GIC input changes to a log file;
 * the counts come from that file (qtest's
 * IRQ intercept keeps only the current level, which a pulse leaves low;
 * the GIC's pending bits are secure-only to qtest's non-secure accesses).
 */
static QTestState *start_traced(char **logpath, const char *extra)
{
    int fd = g_file_open_tmp("ti-k3-gpio-test-XXXXXX.log", logpath, NULL);
    QTestState *qts;

    g_assert(fd >= 0);
    close(fd);
    /* pmic_*() poll WKUP_I2C0 without stepping the clock: no bus timing */
    qts = qtest_initf("-machine j784s4-evm -D %s -trace ti_k3_gpio_irq"
                      " -trace gicv3_dist_set_irq"
                      " -global ti-k3-i2c.bus-timing=off %s", *logpath, extra);
    pads_gpio(qts);
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static int count_in(const char *logpath, const char *what)
{
    g_autofree char *text = NULL;

    g_assert_true(g_file_get_contents(logpath, &text, NULL, NULL));
    return count(text, what);
}

static void stop_traced(QTestState *qts, char *logpath)
{
    qtest_quit(qts);
    unlink(logpath);
    g_free(logpath);
}

#define PULSES0(log)    count_in(log, "dev 163 bank 0 irq pulse")
#define PULSES1(log)    count_in(log, "dev 163 bank 1 irq pulse")

/*
 * 5. The bank interrupt is a pulse per event that sets a new INTSTAT
 * bit while BINTEN enables the bank (TRM Table 12-7: "Pulse"); a BINTEN
 * write enabling a bank with bits pending gives one pulse.
 */
static void test_bank_irq(void)
{
    char *log;
    QTestState *qts = start_traced(&log, "");

    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), BIT(3) | BIT(20));
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(3));
    g_assert_cmpint(PULSES0(log), ==, 0);
    qtest_writel(qts, MAIN0 + BINTEN, 0x1);
    g_assert_cmpint(PULSES0(log), ==, 1);
    /* rewriting the same enable is no new event */
    qtest_writel(qts, MAIN0 + BINTEN, 0x1);
    g_assert_cmpint(PULSES0(log), ==, 1);
    drive(qts, MAIN0_PATH, 20, 1);
    g_assert_cmpint(PULSES1(log), ==, 0);
    qtest_writel(qts, MAIN0 + BINTEN, 0x3);
    g_assert_cmpint(PULSES1(log), ==, 1);
    g_assert_cmpint(PULSES0(log), ==, 1);
    /* clearing sends nothing */
    qtest_writel(qts, MAIN0 + INTSTAT(0), BIT(3) | BIT(20));
    g_assert_cmpint(PULSES0(log), ==, 1);
    g_assert_cmpint(PULSES1(log), ==, 1);
    /* a new edge after the clear pulses again */
    drive(qts, MAIN0_PATH, 3, 0);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmpint(PULSES0(log), ==, 2);
    /* an edge on a bit still pending is no new bit: no pulse */
    drive(qts, MAIN0_PATH, 3, 0);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmpint(PULSES0(log), ==, 2);
    /* disabled: latched, no pulse */
    qtest_writel(qts, MAIN0 + INTSTAT(0), BIT(3));
    qtest_writel(qts, MAIN0 + BINTEN, 0x2);
    drive(qts, MAIN0_PATH, 3, 0);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(3));
    g_assert_cmpint(PULSES0(log), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + BINTEN), ==, 0x2);
    /* Bank 4 (pins 64-65), the last with pins on a main instance. */
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(2), BIT(1));
    qtest_writel(qts, MAIN0 + BINTEN, 0xffff);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + BINTEN), ==, 0xffff);
    g_assert_cmpint(PULSES0(log), ==, 3);   /* bank 0 enabled, 3 pending */
    drive(qts, MAIN0_PATH, 65, 1);
    g_assert_cmpint(count_in(log, "dev 163 bank 4 irq pulse"), ==, 1);
    /* An unwired pin (70) has no effect. */
    drive(qts, MAIN0_PATH, 70, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(2)), ==, BIT(1));
    g_assert_cmpint(count_in(log, "dev 163 bank 5 irq pulse"), ==, 0);
    stop_traced(qts, log);
}

/*
 * 6. End to end: bank interrupt -> GPIOMUX router (programmed by
 * RM_IRQ_SET) -> GIC. wkup_gpio0 pin 39 is bank 2, router 177 input 105,
 * output 18 = INTID 962 (SPI 930); main_gpio0 pin 3 is bank 0, router 10
 * input 145, output 32 = INTID 416 (SPI 384). Each pulse reaches the GIC
 * as a rise and a fall of its input, the rise latching an edge-triggered
 * SPI (Linux configures them so: ti,intr-trigger-type = <1>). Three
 * events on one bank, one bit left pending throughout, give three rises.
 */
#define GIC_RISES(log, intid) \
    count_in(log, "interrupt " #intid " level changed to 1")
#define GIC_FALLS(log, intid) \
    count_in(log, "interrupt " #intid " level changed to 0")

static void test_to_gic(void)
{
    char *log;
    QTestState *qts = start_traced(&log, "");

    g_assert_true(irq_set(qts, 177, 105, 18));
    g_assert_true(irq_set(qts, 10, 145, 32));

    pmic_startup_ack(qts);                  /* nINT (pin 39) high */
    qtest_writel(qts, WKUP0 + SET_FAL_TRIG(1), BIT(7));
    qtest_writel(qts, WKUP0 + BINTEN, 0x3f);
    g_assert_cmpint(GIC_RISES(log, 962), ==, 0);
    drive(qts, WKUP0_PATH, 39, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(1)), ==, BIT(7));
    g_assert_cmpint(GIC_RISES(log, 962), ==, 1);
    g_assert_cmpint(GIC_FALLS(log, 962), ==, 1);

    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), BIT(3) | BIT(4));
    qtest_writel(qts, MAIN0 + BINTEN, 0x1f);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmpint(GIC_RISES(log, 416), ==, 1);
    /* pin 4 while 3 is pending */
    drive(qts, MAIN0_PATH, 4, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x18);
    g_assert_cmpint(GIC_RISES(log, 416), ==, 2);
    /* clear 3 only (as per-pin service does), 4 stays; 3 again */
    qtest_writel(qts, MAIN0 + INTSTAT(0), BIT(3));
    drive(qts, MAIN0_PATH, 3, 0);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0x18);
    g_assert_cmpint(GIC_RISES(log, 416), ==, 3);
    g_assert_cmpint(GIC_FALLS(log, 416), ==, 3);
    stop_traced(qts, log);
}

/* 7. PMIC-A's nINT falls on wkup_gpio0 pin 39 when an interrupt is raised. */
static void test_pmic_nint(void)
{
    QTestState *qts = gpio_init("-machine j784s4-evm");
    QDict *r;

    pmic_startup_ack(qts);
    qtest_writel(qts, WKUP0 + SET_FAL_TRIG(1), BIT(7));
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(1)) & BIT(7), ==, BIT(7));
    /* INT_ESM (0x6c) bit 0 */
    r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                  " 'path': '/machine/pmic-a', 'property': 'raise-int',"
                  " 'value': %u } }", (0x6c << 8) | 0x01);
    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(1)) & BIT(7), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(1)), ==, BIT(7));
    qtest_quit(qts);
}

/*
 * 8. A pin with a board driver (wkup_gpio0 39, PMIC-A nINT): qom-set
 * writes the same external level the PMIC drives, so it wins until the
 * PMIC next sends nINT (raise-int, a write to its interrupt registers, a
 * reset); a raise-int that keeps nINT low sends nothing the GPIO sees.
 */
static void qom_set(QTestState *qts, const char *path, const char *prop,
                    const char *json)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                         " 'path': %s, 'property': %s, 'value': %p } }",
                         path, prop, qobject_from_json(json, &error_abort));

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static void test_board_pin(void)
{
    QTestState *qts = gpio_init("-machine j784s4-evm");
    g_autofree char *esm0 = g_strdup_printf("%u", (0x6c << 8) | 0x01);
    g_autofree char *esm1 = g_strdup_printf("%u", (0x6c << 8) | 0x02);

    qtest_writel(qts, WKUP0 + SET_FAL_TRIG(1), BIT(7));
    qtest_writel(qts, WKUP0 + SET_RIS_TRIG(1), BIT(7));
    qom_set(qts, WKUP0_PATH, "pin39", "false");
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(1)) & BIT(7), ==, 0);
    qtest_writel(qts, WKUP0 + INTSTAT(1), BIT(7));
    /* the PMIC's interrupt is lost: nINT 0 onto a pin already 0 */
    qom_set(qts, "/machine/pmic-a", "raise-int", esm0);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(1)), ==, 0);
    /* qom-set high while the PMIC holds nINT low: the pin reads high */
    qom_set(qts, WKUP0_PATH, "pin39", "true");
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(1)) & BIT(7), ==,
                    BIT(7));
    qtest_writel(qts, WKUP0 + INTSTAT(1), BIT(7));
    /* the PMIC's next nINT update drives it again */
    qom_set(qts, "/machine/pmic-a", "raise-int", esm1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(1)) & BIT(7), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(1)), ==, BIT(7));
    qtest_quit(qts);
}

/*
 * 9. Board pull-ups: pull-up-lo/-hi (pins 0-63, 64-127) give undriven
 * inputs a high level from realize on, per instance through the SoC's
 * aliases; a device reset keeps them, driving the pin overrides them.
 */
static void test_pull_up(void)
{
    QTestState *qts = gpio_init("-machine j784s4-evm"
        " -global ti-j784s4.main-gpio0-pull-up-lo=0x8000000000000010"
        " -global ti-j784s4.wkup-gpio0-pull-up-hi=0x1000001");

    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(4));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(1)), ==, BIT(31));
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(2)), ==, BIT(0) | BIT(24));
    /* main_gpio2 reads the same (shared) pads */
    g_assert_cmphex(qtest_readl(qts, 0x00610000 + IN_DATA(0)), ==, BIT(4));
    drive(qts, MAIN0_PATH, 4, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    drive(qts, MAIN0_PATH, 4, 1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(4));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-gpio/reset", test_reset);
    qtest_add_func("/ti-k3-gpio/output", test_output);
    qtest_add_func("/ti-k3-gpio/input", test_input);
    qtest_add_func("/ti-k3-gpio/edges", test_edges);
    qtest_add_func("/ti-k3-gpio/bank-irq", test_bank_irq);
    qtest_add_func("/ti-k3-gpio/to-gic", test_to_gic);
    qtest_add_func("/ti-k3-gpio/pmic-nint", test_pmic_nint);
    qtest_add_func("/ti-k3-gpio/board-pin", test_board_pin);
    qtest_add_func("/ti-k3-gpio/pull-up", test_pull_up);
    return g_test_run();
}
