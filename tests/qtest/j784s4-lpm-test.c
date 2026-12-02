/*
 * QTest: the J784S4's low-power modes on j784s4-evm (the implementer's
 * tests, hw/arm/ti-j784s4-lpm.c, the DMSC's LPM messages, PMIC-A's PFSM)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TISCI from Linux's host (A72_2, 12: writes thread 13, reads 11) and from
 * TF-A's (host 10: writes thread 2, reads 1, the secure header word first).
 * Sources as in the model: TISCI 11.02.15 pm/lpm.html, general/core.html
 * QUERY_FW_CAPS; TI U-Boot 11.02.18 board/ti/j784s4/evm.c; TPS6594-Q1
 * SLVSEA7B 8.7 (RTC, FSM_NSLEEP_TRIGGERS), TI SLVUCI2A Table 5-1.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define LNX_TX              13
#define LNX_RX              11
#define TFA_TX              2
#define TFA_RX              1
#define MSG_BYTES           56
#define AOP                 (1u << 1)
#define ACK                 (1u << 1)

#define PMCTRL_IO_0         0x43014084ULL
#define PMCTRL_IO_1         0x43014088ULL
#define MCU_GEN_WAKE_CTRL   0x43018310ULL
#define MCU_GEN_WAKE_STAT1  0x4301831cULL
#define WKUP_PART6_LOCK0    0x43019008ULL
#define WKUP_PART6_LOCK1    0x4301900cULL
#define WKUP_PADCONFIG47    0x4301c0bcULL
/* wkup_gpio0's interrupt router (TISCI 177), MUXCNTL of output 18 */
#define WKUP_GPIO_MUXCNTL18 (0x42200000ULL + 0x4 + 4 * 18)
#define IO_ISO_STATUS       (1u << 25)
#define IO_ON_STATUS        (1u << 5)

/* wkup_i2c0 (OMAP I2C v2) to PMIC-A at 0x48, as tps6594-test.c does */
#define WKUP_I2C0_BASE      0x42120000ULL
#define I2C_V2_IRQSTATUS_RAW 0x24
#define I2C_V2_SYSC         0x10
#define I2C_V2_SYSS         0x90
#define I2C_V2_CNT          0x98
#define I2C_V2_DATA         0x9c
#define I2C_V2_CON          0xa4
#define I2C_V2_SA           0xac
#define I2C_STAT_NACK       (1 << 1)
#define I2C_CON_START_WRITE ((1 << 15) | (1 << 10) | (1 << 9) | (1 << 1) | 1)

static void pmic_write1(QTestState *qts, uint8_t reg, uint8_t v)
{
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SA, 0x48);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CNT, 2);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CON, I2C_CON_START_WRITE);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_DATA, reg);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_DATA, v);
    g_assert_false(qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_IRQSTATUS_RAW) &
                   I2C_STAT_NACK);
}

/*
 * What TI's Linux tps6594-core does at probe (SLVUCI2A 6.1, 6.2): the
 * NSLEEP bits set, then the start-up interrupts cleared; until then the
 * pending ENABLE_INT, an ON request, keeps PMIC-A in ACTIVE whatever the
 * NSLEEP bits say, and no suspend-to-RAM is taken.
 */
static void pmic_startup_ack(QTestState *qts)
{
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SYSC, 1 << 1);
    (void)qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_SYSS);
    pmic_write1(qts, 0x86, 0x03);
    pmic_write1(qts, 0x66, 0x01);
    pmic_write1(qts, 0x65, 0x26);
}

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type, uint8_t host)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = host;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

/* Send @req on @tx (with the secure word first if @secure), read @rx. */
static Msg xfer_on(QTestState *qts, const Msg *req, int tx, int rx,
                   bool secure)
{
    Msg resp = { { 0 } };
    int off = secure ? 4 : 0;

    if (secure) {
        qtest_writel(qts, SP_TARGET(tx) + 4, 0);
    }
    for (int i = 0; i < (60 - off) / 4; i++) {
        qtest_writel(qts, SP_TARGET(tx) + 4 + off + 4 * i,
                     i < MSG_BYTES / 4 ? ldl_le_p(&req->b[4 * i]) : 0);
    }
    for (int i = 0; i < 200; i++) {
        if (qtest_readl(qts, SP_RT(rx)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(rx)) & 0xff, >, 0);
    for (int i = 0; i < (60 - off) / 4; i++) {
        uint32_t w = qtest_readl(qts, SP_TARGET(rx) + 4 + off + 4 * i);

        if (i < MSG_BYTES / 4) {
            stl_le_p(&resp.b[4 * i], w);
        }
    }
    if (secure) {
        /* the last word pops the message */
        qtest_readl(qts, SP_TARGET(rx) + 0x3c);
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    return resp;
}

static Msg lnx(QTestState *qts, const Msg *req)
{
    return xfer_on(qts, req, LNX_TX, LNX_RX, false);
}

static bool acked(const Msg *r)
{
    return ldl_le_p(&r->b[4]) & ACK;
}

static const char *status(QTestState *qts)
{
    static char buf[32];
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-status' }");
    QDict *ret = qdict_get_qdict(rsp, "return");

    g_strlcpy(buf, qdict_get_str(ret, "status"), sizeof(buf));
    qobject_unref(rsp);
    return buf;
}

static int64_t qom_int(QTestState *qts, const char *path, const char *prop)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': %s, 'property': %s } }", path, prop);
    int64_t v;

    g_assert(qdict_haskey(rsp, "return"));
    if (qobject_type(qdict_get(rsp, "return")) == QTYPE_QBOOL) {
        v = qdict_get_bool(rsp, "return");      /* lpm-suspended */
    } else {
        v = qdict_get_int(rsp, "return");
    }
    qobject_unref(rsp);
    return v;
}

/* the PMIC's FSM state name, "fsm-state" (tps6594.c) */
static void assert_pmic_state(QTestState *qts, const char *want)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': '/machine/pmic-a', "
                           "'property': 'fsm-state' } }");

    g_assert(qdict_haskey(rsp, "return"));
    g_assert_cmpstr(qdict_get_str(rsp, "return"), ==, want);
    qobject_unref(rsp);
}

static void wait_status(QTestState *qts, const char *want)
{
    for (int i = 0; i < 300 && strcmp(status(qts), want); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpstr(status(qts), ==, want);
}

/* ENTER_SLEEP from TF-A's host, no answer asked (as TF-A sends it). */
static void enter_sleep(QTestState *qts, uint8_t mode, uint64_t resume)
{
    Msg m = msg(0x0301, 10);

    stl_le_p(&m.b[4], 0);
    m.b[8] = mode;
    m.b[9] = 32;            /* proc_id of A72_0 core 0 */
    stl_le_p(&m.b[10], resume);
    stl_le_p(&m.b[14], resume >> 32);
    qtest_writel(qts, SP_TARGET(TFA_TX) + 4, 0);
    for (int i = 0; i < 14; i++) {
        qtest_writel(qts, SP_TARGET(TFA_TX) + 8 + 4 * i,
                     i < MSG_BYTES / 4 ? ldl_le_p(&m.b[4 * i]) : 0);
    }
}

#define FW_CAPS_J784S4  0x1d941ull

/* QUERY_FW_CAPS, LPM_GET_NEXT_SYS_MODE, PREPARE_SLEEP, CORE_RESUME */
static void test_caps_and_mode(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    Msg m, r;

    m = msg(0x0022, 12);
    r = lnx(qts, &m);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldq_le_p(&r.b[8]), ==, FW_CAPS_J784S4);

    /* TISCI pm/lpm.html: LPM_GET_NEXT_SYS_MODE is AM62x-family only */
    m = msg(0x030d, 12);
    r = lnx(qts, &m);
    g_assert_false(acked(&r));
    m = msg(0x0300, 12);
    m.b[8] = 2;
    r = lnx(qts, &m);
    g_assert_true(acked(&r));
    /* no low-power exit in progress: CORE_RESUME, MIN_CONTEXT_RESTORE NAK */
    m = msg(0x0304, 12);
    r = lnx(qts, &m);
    g_assert_false(acked(&r));
    m = msg(0x0308, 10);
    r = xfer_on(qts, &m, TFA_TX, TFA_RX, true);
    g_assert_false(acked(&r));
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm -global ti-dmsc.lpm=off");
    m = msg(0x0022, 12);
    r = lnx(qts, &m);
    g_assert_cmphex(ldq_le_p(&r.b[8]), ==, 0x10101);
    qtest_quit(qts);
}

/*
 * SOC_OFF: ENTER_SLEEP suspends the machine; PMIC-A goes to retention
 * with MAGIC_SUSPEND in SCRATCH_PAD_REG_3; the push button (QMP
 * system_wakeup) brings it back; an IRQ route set before is released
 * (FW_CAPS bit 14: the router's MUXCNTL cleared) and is set again.
 */
static bool irq_set(QTestState *qts)
{
    Msg m = msg(0x1000, 12), r;

    stl_le_p(&m.b[8], 0x3);
    stw_le_p(&m.b[12], 177);    /* wkup_gpio0's router, input 105 */
    stw_le_p(&m.b[14], 105);
    stw_le_p(&m.b[16], 177);
    stw_le_p(&m.b[18], 18);
    m.b[27] = 0xff;
    r = lnx(qts, &m);
    return acked(&r);
}

static void test_soc_off(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    pmic_startup_ack(qts);
    g_assert_true(irq_set(qts));
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_MUXCNTL18), !=, 0);
    assert_pmic_state(qts, "ACTIVE");
    enter_sleep(qts, 0, 0x70000000);       /* TF-A e0c4d3903b: DEEP_SLEEP */
    wait_status(qts, "suspended");
    assert_pmic_state(qts, "RETENTION");
    g_assert_cmpint(qom_int(qts, "/machine/soc", "lpm-suspended"), ==, 1);
    /* SOC_OFF isolates no IO */
    g_assert_cmphex(qtest_readl(qts, PMCTRL_IO_0) & IO_ISO_STATUS, ==, 0);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_wakeup' }");
    wait_status(qts, "running");
    assert_pmic_state(qts, "ACTIVE");
    g_assert_cmpint(qom_int(qts, "/machine/soc", "lpm-suspended"), ==, 0);
    g_assert_cmphex(qom_int(qts, "/machine/soc", "lpm-wake-source"), ==,
                    0x91);
    /* the route was lost; TI's Linux sets it again */
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_MUXCNTL18), ==, 0);
    g_assert_true(irq_set(qts));
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_MUXCNTL18), !=, 0);
    qtest_quit(qts);
}

/*
 * IO_ONLY_PLUS_DDR: the IO chains isolated (IO_ISO_STATUS, MCU_GEN IO
 * mode); TI's test pin WKUP_PADCONFIG47 (MCU_MCAN0_RX) with WKUP_EN, a
 * level on it wakes the SoC through PMIC_WAKE and the PMIC; the wake is
 * the power-on with the isolation kept, released by TI U-Boot's sequence.
 */
/* HW-VERIFY(sleep): at ENTER_SLEEP for IO_ONLY_PLUS_DDR TI's DM firmware sets IO_ISO_CTRL (bit 24) and GLOBAL_WUEN (bit 16) in both PMCTRL_IO_0 and PMCTRL_IO_1 and loads the MCU_GEN_WAKE_CTRL magic word; for SOC_OFF it sets none of them; IO_ISO_STATUS and MCU_GEN_WAKE_STAT1 stay set over the SoC's power-off until the resume boot releases them; TI: silent on the sequence (the DM is a binary; TISCI 11.02.15 pm/lpm.html only names the modes); TI U-Boot 11.02.18 board/ti/j784s4/evm.c board_is_resuming() reads PMCTRL_IO_0 IO_ISO_STATUS to tell an IO_ONLY_PLUS_DDR resume; check: EVM with TI SDK 11.02 Linux: choose IO_ONLY_PLUS_DDR as the SDK's Low power modes page says, arm the pad (devmem2 0x4301C0BC w 0x20050180), echo mem > /sys/power/state, wake by a level on MCU_MCAN0_RX; with JTAG halt the MCU R5 at the first instruction of the R5 SPL and read 0x43014084, 0x43014088 and 0x4301831c: the model is right if bits 25, 24 and 16 are set in both PMCTRL words and bit 0 of 0x4301831c is 1; repeat with SOC_OFF (wake by the PMIC button): bits 25 and 24 clear */
/* HW-VERIFY(sleep): a pad drives PMIC_WAKE only in IO_ONLY_PLUS_DDR while its chain's PMCTRL_IO register has GLOBAL_WUEN and IO_ISO_CTRL set, and the wake is reported as source 0x81 (MCU_IO) for a pad of the PMCTRL_IO_0 chain (MCU/WKUP pads), 0x80 (MAIN_IO) for the PMCTRL_IO_1 chain, 0x91 (PMIC_GPIO) for a wake by the PMIC; TI: not established in this pass (the codes are TI U-Boot 11.02.18's wake source values; which chain gives which code and the GLOBAL_WUEN gating are the model's reading of the workbook's PMCTRL_IO text); check: after the MCU_MCAN0_RX wake from IO_ONLY_PLUS_DDR on the EVM send TISCI_MSG_LPM_WAKE_REASON (0x0306) and read its wake source: the model is right at 0x81; a wake by the PMIC's button gives 0x91 */
/* HW-VERIFY(sleep): a PADCONFIG's WKUP_EVT (bit 30) latches on a pad event whenever WKUP_EN (bit 29) is set, also in active mode with the IO chain not isolated, and is cleared only by writing WKUP_EN = 0 (or by reset); writing 1 to WKUP_EVT does nothing; TI: the workbook's PADCONFIG rows give WKUP_EVT read-only (Wake event occurred on pin), WKUP_EN, WK_LVL_EN and WK_LVL_POL; when the latch is armed and what clears it are not said; check: Linux on the EVM: unlock WKUP partition 7 (devmem2 0x4301d008 w 0x68ef3490; devmem2 0x4301d00c w 0xd172bc5a); devmem2 0x4301c0bc w 0x20050180 (WKUP_PADCONFIG47, MCU_MCAN0_RX, wake on a high level: the value of TI's SDK low power page); devmem2 0x4301c0bc w reads bit 30 = 1 at once if the model is right (the pin idles high); devmem2 0x4301c0bc w 0x60050180 leaves bit 30 at 1; devmem2 0x4301c0bc w 0x00050180 clears it */
static void test_io_ddr_pad_wake(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,wake-pads=w47");
    Msg m, r;

    pmic_startup_ack(qts);

    /* TI SDK "Low power modes": devmem2 0x4301C0BC w 0x20050180 */
    qtest_writel(qts, WKUP_PADCONFIG47, 0x20050180);
    m = msg(0x0300, 12);
    m.b[8] = 2;
    r = lnx(qts, &m);
    g_assert_true(acked(&r));
    enter_sleep(qts, 0, 0x70000000);
    wait_status(qts, "suspended");
    g_assert_cmphex(qtest_readl(qts, PMCTRL_IO_0) & (IO_ISO_STATUS |
                    IO_ON_STATUS), ==, IO_ISO_STATUS);
    g_assert_cmphex(qtest_readl(qts, PMCTRL_IO_1) & IO_ISO_STATUS, ==,
                    IO_ISO_STATUS);
    g_assert_cmphex(qtest_readl(qts, MCU_GEN_WAKE_STAT1) & 1, ==, 1);
    g_usleep(100 * 1000);
    g_assert_cmpstr(status(qts), ==, "suspended");
    /* WK_LVL_EN with WK_LVL_POL 1: a high level wakes */
    qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments': "
                             "{ 'path': '/machine/wkup-pad-wake47', "
                             "'property': 'level', 'value': true } }");
    wait_status(qts, "running");
    g_assert_cmphex(qom_int(qts, "/machine/soc", "lpm-wake-source"), ==,
                    0x81);
    /*
     * The wake is the SoC's power-on: the IO ring stays isolated until the
     * resume boot releases it. TI U-Boot 11.02.18 board/ti/j784s4/evm.c
     * board_is_resuming() reads IO_ISO_STATUS in PMCTRL_IO_0 at the R5
     * SPL's start to find an IO_ONLY_PLUS_DDR resume, then
     * clear_isolation() writes the MCU_GEN_WAKE_CTRL magic sequence and
     * waits for MCU_GEN_WAKE_STAT1 MCU_GEN_IO_MODE to clear.
     */
    g_assert_cmphex(qtest_readl(qts, PMCTRL_IO_0) & (IO_ISO_STATUS |
                    IO_ON_STATUS), ==, IO_ISO_STATUS);
    g_assert_cmphex(qtest_readl(qts, MCU_GEN_WAKE_STAT1) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_PADCONFIG47) >> 30 & 1, ==, 1);
    /* WKUP_CTRL_MMR0 partition 6 kick (locked at the power-on) */
    qtest_writel(qts, WKUP_PART6_LOCK0, 0x68ef3490);
    qtest_writel(qts, WKUP_PART6_LOCK1, 0xd172bc5a);
    qtest_writel(qts, MCU_GEN_WAKE_CTRL, 0x55555554);
    qtest_writel(qts, MCU_GEN_WAKE_CTRL, 0x55555555);
    qtest_writel(qts, MCU_GEN_WAKE_CTRL, 0x55555554);
    g_assert_cmphex(qtest_readl(qts, MCU_GEN_WAKE_STAT1) & 1, ==, 0);
    qtest_quit(qts);
}

/*
 * IO_ONLY_PLUS_DDR woken by a pad of the SoC's own (no wake-pads=): the
 * GPIO pad WKUP_PADCONFIG48 (WKUP_GPIO0_0, data sheet SPRSP79D Table 5-1)
 * with WKUP_EN latches WKUP_EVT on a change of the pin once the DM has
 * set GLOBAL_WUEN, and the MCU/WKUP IO chain wakes the SoC.
 */
static void test_io_ddr_gpio_pad_wake(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint64_t pad48 = 0x4301c0c0;
    Msg m, r;

    /* TRM 5.1.2.3: WKUP_CTRL_MMR0 partition 7 (the pads), kicked open */
    qtest_writel(qts, 0x4301d008, 0x68ef3490);
    qtest_writel(qts, 0x4301d00c, 0xd172bc5a);
    qtest_writel(qts, pad48, 0x20050007);       /* WKUP_EN, input, GPIO */
    m = msg(0x0300, 12);
    m.b[8] = 2;
    r = lnx(qts, &m);
    g_assert_true(acked(&r));
    enter_sleep(qts, 0, 0x70000000);
    wait_status(qts, "suspended");
    g_usleep(100 * 1000);
    g_assert_cmpstr(status(qts), ==, "suspended");
    g_assert_cmphex(qtest_readl(qts, pad48) >> 30 & 1, ==, 0);
    qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments': "
                             "{ 'path': '/machine/soc/wkup-gpio0', "
                             "'property': 'pin0', 'value': true } }");
    wait_status(qts, "running");
    g_assert_cmphex(qom_int(qts, "/machine/soc", "lpm-wake-source"), ==,
                    0x81);
    g_assert_cmphex(qtest_readl(qts, pad48) >> 30 & 1, ==, 1);
    qtest_quit(qts);
}

/*
 * IO_ONLY_PLUS_DDR woken by a MAIN pad behind a board's wake-pads= device:
 * a TDA4VP88 board's wake-up input (wake-pads=62,
 * PADCONFIG62 = MMC1_DAT1 / GPIO0_62, its level to main_gpio0 62 by
 * gpio-wire). The pad's latch reaches the MAIN IO chain (PMCTRL_IO_1),
 * PMIC_WAKE and the PMIC; the wake source is MAIN_IO (0x80); after the
 * power-on the pad keeps its configuration with WKUP_EVT and its level
 * still reaches the GPIO.
 */
static void test_io_ddr_main_pad_wake(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,wake-pads=62 "
                                 "-device gpio-wire,"
                                 "from=/machine/pad-wake62:0,"
                                 "to=/machine/soc/main-gpio0:62");
    const uint64_t pad62 = 0x0011c0f8;
    /* main_gpio0 IN_DATA of pins 32-63 (DIR 0x38, IN 0x48): pin 62 bit 30 */
    const uint64_t in23 = 0x00600048;
    Msg m, r;

    pmic_startup_ack(qts);
    /* WKUP_EN, receiver on, WK_LVL_EN with WK_LVL_POL 1, mux 7 (GPIO) */
    qtest_writel(qts, pad62, 0x20050187);
    g_assert_cmphex(qtest_readl(qts, pad62), ==, 0x20050187);
    g_assert_cmphex(qtest_readl(qts, in23) >> 30 & 1, ==, 0);
    m = msg(0x0300, 12);
    m.b[8] = 2;
    r = lnx(qts, &m);
    g_assert_true(acked(&r));
    enter_sleep(qts, 0, 0x70000000);
    wait_status(qts, "suspended");
    g_assert_cmphex(qtest_readl(qts, PMCTRL_IO_1) & IO_ISO_STATUS, ==,
                    IO_ISO_STATUS);
    g_usleep(100 * 1000);
    g_assert_cmpstr(status(qts), ==, "suspended");
    g_assert_cmphex(qtest_readl(qts, pad62) >> 30 & 1, ==, 0);
    qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments': "
                             "{ 'path': '/machine/pad-wake62', "
                             "'property': 'level', 'value': true } }");
    wait_status(qts, "running");
    g_assert_cmphex(qom_int(qts, "/machine/soc", "lpm-wake-source"), ==,
                    0x80);
    g_assert_cmphex(qtest_readl(qts, pad62), ==, 0x60050187);
    g_assert_cmphex(qtest_readl(qts, in23) >> 30 & 1, ==, 1);
    /* WKUP_EN = 0 releases the latch */
    qtest_writel(qts, pad62, 0x00050187);
    g_assert_cmphex(qtest_readl(qts, pad62) >> 30 & 1, ==, 0);
    qtest_quit(qts);
}

/* PROC_BOOT GET_STATUS of A72_0 core 0 from TF-A's host: status_flags_1 */
#define ST_WFI              (1u << 1)
static uint32_t a72_0_status(QTestState *qts)
{
    Msg m = msg(0xc400, 10), r;

    m.b[8] = 32;
    r = xfer_on(qts, &m, TFA_TX, TFA_RX, true);
    g_assert_true(acked(&r));
    g_assert_cmpuint(r.b[8], ==, 32);
    return ldl_le_p(&r.b[25]);
}

/*
 * ENTER_SLEEP powers off the A72s that are on (CPU 0 here, on at reset on
 * the -kernel path), so they must be off for QEMU's CPU code as a PSCI
 * CPU_OFF leaves them: power state off and halt reason PSCI, which
 * arm_cpu_has_work() asserts together. On the -kernel path the wake neither
 * resets the SoC (no cold resume) nor resumes a core (no tispl=), so CPU 0
 * stays off and its vCPU thread, kicked by the wake's resume, looks at it
 * as soon as it has the BQL. Before the fix QEMU aborted here every time;
 * on the plain machine only when that thread won the race with the wake's
 * system reset. Two cycles: the second finds CPU 0 off already.
 */
static void test_a72_off_resume(void)
{
    g_autofree char *img = NULL;
    QTestState *qts;
    int fd = g_file_open_tmp("j784s4-lpm-XXXXXX", &img, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, "\0\0\0\0\0\0\0\0", 8), ==, 8);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm,bare-kernel=on -kernel %s", img);
    unlink(img);                /* read into a ROM blob at the start */
    pmic_startup_ack(qts);
    /* CPU 0 is on (under qtest it does not run: no WFI) */
    g_assert_cmphex(a72_0_status(qts) & ST_WFI, ==, 0);
    for (int cycle = 0; cycle < 2; cycle++) {
        enter_sleep(qts, 0, 0x70000000);
        wait_status(qts, "suspended");
        g_assert_cmpint(qom_int(qts, "/machine/soc", "lpm-suspended"), ==, 1);
        qtest_qmp_assert_success(qts, "{ 'execute': 'system_wakeup' }");
        wait_status(qts, "running");
        /* give CPU 0's vCPU thread its turn at the BQL */
        for (int i = 0; i < 20; i++) {
            g_usleep(5 * 1000);
            g_assert_cmpstr(status(qts), ==, "running");
        }
        g_assert_cmpint(qom_int(qts, "/machine/soc", "lpm-suspended"), ==, 0);
        /* ENTER_SLEEP turned CPU 0 off: an off core reads WFI */
        g_assert_cmphex(a72_0_status(qts) & ST_WFI, ==, ST_WFI);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-lpm/caps-and-mode", test_caps_and_mode);
    qtest_add_func("/j784s4-lpm/soc-off", test_soc_off);
    qtest_add_func("/j784s4-lpm/io-ddr-pad-wake", test_io_ddr_pad_wake);
    qtest_add_func("/j784s4-lpm/io-ddr-gpio-pad-wake",
                   test_io_ddr_gpio_pad_wake);
    qtest_add_func("/j784s4-lpm/io-ddr-main-pad-wake",
                   test_io_ddr_main_pad_wake);
    qtest_add_func("/j784s4-lpm/a72-off-resume", test_a72_off_resume);
    return g_test_run();
}
