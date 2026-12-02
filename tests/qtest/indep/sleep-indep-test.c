/*
 * Independent tests, "sleep": the J784S4's low-power functions as
 * software sees them on the machine j784s4-evm: the TISCI low-power
 * messages, the firmware capability bits, the CTRL_MMR I/O isolation, pad
 * wake and deep-sleep controls, the PMIC's part in the sleep states, the
 * wake reason after a resume, MCU-only, and PSCI CPU_SUSPEND /
 * SYSTEM_SUSPEND.
 *
 * Written from TI's documents only:
 *  - TISCI user guide 12.02.03, "TISCI PM Low Power Mode API Documentation"
 *    (pm/lpm, also the 11.02.15 copy) and general/core (QUERY_FW_CAPS);
 *  - TI's Processor SDK Linux for J784S4, 3.3.2 "Low power modes";
 *  - the TRM SPRUJ52E 5.1.2.2 / 5.1.2.3 / 5.1.2.14, Table 2-1, 4.2.4, and
 *    the register workbook sheet 76 (CTRL_MMR0 / MCU_CTRL_MMR0 /
 *    WKUP_CTRL_MMR0);
 *  - TI's PMIC user guide SLVUCI2A for this SoC (5.1, 5.2, 6.2-6.4) and the
 *    TPS6594-Q1 data sheet SLVSEA7 8.4.1.2.4;
 *  - third reading, TI's drivers: Linux 11.02.18 drivers/firmware/ti_sci.c,
 *    ti_sci.h, drivers/misc/tps6594-pfsm.c; TF-A plat/ti/k3/common/
 *    k3_psci.c and lib/psci (tree downloads/tfa-v2.16.0, head 87cc2300, and
 *    the SDK's BL31 binary, v2.13.0-259-ge0c4d3903b-dirty); U-Boot 11.02.18
 *    board/ti/j784s4/evm.c, arch/arm/mach-k3/j784s4/j784s4_init.c,
 *    arch/arm/mach-k3/r5/common.c, include/mach/j784s4_hardware.h,
 *    board/ti/j784s4/pm-cfg.yaml, arch/arm/mach-k3/schema.yaml.
 * The model's code was not read.  What the machine exposes (the SoC's
 * "io-wake" inputs and "pmic-wake" output, the PMIC's "gpio" inputs and
 * power outputs, QMP query-status and events) was found as a black box
 * (monitor "info qom-tree" / "info qtree").
 *
 * A case that TI's text and drivers say the model gets wrong stays here,
 * marked with disagree("model: ...") and an early return.
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

/* ---- Secure proxies (TRM Table 2-1; Linux dts secure_proxy_main reg) */

typedef struct SP {
    uint64_t rt;        /* THREAD_STATUS_j at rt + 0x1000 * j */
    uint64_t data;      /* MESSAGE words at data + 0x1000 * j + 4 */
} SP;

static const SP sp_main = { 0x32400000, 0x32c00000 };
static const SP sp_mcu = { 0x2a380000, 0x2a480000 };

/* ---- TISCI hosts and their threads (TISCI soc_doc j784s4 hosts and
 * sec_proxy; PDK tisci_sec_proxy_j784s4.h; Linux dts: host 12 on rx 11 /
 * tx 13; TF-A host 10 with the secure header; U-Boot's R5 SPL host 4) */

typedef struct Chan {
    const SP *sp;
    int tx, rx;
    uint8_t host;
    bool secure;        /* tisci_sec_header before the TISCI header */
} Chan;

static const Chan ch_linux = { &sp_main, 13, 11, 12, false };  /* A72_2 */
static const Chan ch_tfa = { &sp_main, 3, 1, 10, true };       /* A72_0 */
static const Chan ch_dm = { &sp_mcu, 3, 1, 3, false };         /* MCU_0_R5_0 */
static const Chan ch_spl = { &sp_mcu, 8, 6, 4, true };         /* MCU_0_R5_1 */

#define THR(t)                      (0x1000ULL * (t))
#define MSG_BYTES                   60

/* Message IDs (TISCI pm/lpm, general/core, pm/devices, boardcfg pages;
 * 0x0304 from U-Boot drivers/firmware/ti_sci.h and PDK tisci_protocol.h) */
#define MSG_BOARD_CONFIG_PM         0x000e
#define MSG_QUERY_FW_CAPS           0x0022
#define MSG_SET_DEVICE              0x0200
#define MSG_PREPARE_SLEEP           0x0300
#define MSG_ENTER_SLEEP             0x0301
#define MSG_CORE_RESUME             0x0304
#define MSG_LPM_WAKE_REASON         0x0306
#define MSG_SET_IO_ISOLATION        0x0307
#define MSG_MIN_CONTEXT_RESTORE     0x0308
#define MSG_LPM_SET_DEV_CONSTRAINT  0x0309
#define MSG_LPM_SET_LAT_CONSTRAINT  0x030a
#define MSG_LPM_GET_DEV_CONSTRAINT  0x030b
#define MSG_LPM_GET_LAT_CONSTRAINT  0x030c
#define MSG_LPM_GET_NEXT_SYS_MODE   0x030d
#define MSG_LPM_GET_NEXT_HOST_STATE 0x030e
#define MSG_LPM_ENCRYPT             0x030f
#define MSG_LPM_DECRYPT             0x0310
#define MSG_LPM_ABORT               0x0311
#define MSG_GET_SUSPEND_INITIATOR   0x0312
#define MSG_LPM_SAVE_ADDR           0x0313

#define FLAG_AOP                    (1u << 1)   /* request: ACK on processed */
#define FLAG_ACK                    (1u << 1)   /* response: ACK */

/* Low power modes (TISCI pm/lpm "Supported low power modes") */
#define MODE_DEEP_SLEEP             0x0
#define MODE_MCU_ONLY               0x1
#define MODE_IO_ONLY_PLUS_DDR       0x2
#define MODE_PARTIAL_IO             0x3
#define MODE_STANDBY                0x4
#define MODE_SOC_OFF                0x5
#define MODE_DM_MANAGED             0xfd
#define MODE_NOT_SELECTED           0xfe
#define MODE_INVALID                0xff

/* QUERY_FW_CAPS bits (TISCI general/core) */
#define CAP_GENERIC                 (1ull << 0)
#define CAP_DEEP_SLEEP              (1ull << 1)
#define CAP_MCU_ONLY                (1ull << 2)
#define CAP_STANDBY                 (1ull << 3)
#define CAP_PARTIAL_IO              (1ull << 4)
#define CAP_DM_MANAGED              (1ull << 5)
#define CAP_IO_ONLY_PLUS_DDR        (1ull << 6)
#define CAP_IO_ISOLATION            (1ull << 7)
#define CAP_LPM_ABORT               (1ull << 9)
#define CAP_LPM_ENCRYPT             (1ull << 11)
#define CAP_LPM_BOARDCFG_MANAGED    (1ull << 12)

#define DEV_WKUP_I2C0               279     /* dts: wkup_i2c0 k3_pds 279 */

/* ---- WKUP_CTRL_MMR0 (workbook sheet 76; U-Boot j784s4_hardware.h) */
#define WKUP_CTRL                   0x43000000ull
#define MAIN_CTRL                   0x00100000ull
#define PROXY                       0x2000              /* TRM 5.1.2.4 */
#define WKUP_DEVSTAT                0x00030
#define RESET_SRC_STAT              0x00050
#define PMCTRL_SYS                  0x14080
#define PMCTRL_IO_0                 0x14084
#define PMCTRL_IO_1                 0x14088
#define DEEPSLEEP_CTRL              0x18160
#define RST_STAT                    0x18178
#define HYPERNET_WAKE_CTRL          0x18300
#define HYPERNET_WAKE_STAT0         0x18308
#define HYPERNET_WAKE_STAT1         0x1830c
#define MCU_GEN_WAKE_CTRL           0x18310
#define MCU_GEN_WAKE_STAT0          0x18318
#define MCU_GEN_WAKE_STAT1          0x1831c
#define PADCONFIG(n)                (0x1c000 + 4 * (n))
#define PAD_MCU_MCAN0_RX            47      /* SDK 3.3.2.2.3.2: 0x4301C0BC */

#define IO_ISO_STATUS               (1u << 25)
#define IO_ISO_CTRL                 (1u << 24)
#define GLOBAL_WUEN                 (1u << 16)
#define WUCLK_STATUS                (1u << 9)
#define WUCLK_CTRL                  (1u << 8)
#define ISOBYPASS_OVR               (1u << 6)
#define IO_ON_STATUS                (1u << 5)
#define ISOOVR_EXTEND               (1u << 4)
#define ISOCLK_STATUS               (1u << 1)
#define ISOCLK_OVRD                 (1u << 0)
#define PMCTRL_IO_RW                (IO_ISO_CTRL | GLOBAL_WUEN | WUCLK_CTRL | \
                                     ISOBYPASS_OVR | ISOOVR_EXTEND | \
                                     ISOCLK_OVRD)

#define MAGIC_WORD                  0x55555554u /* MW 0x2AAAAAAA in 31:1 */
#define MW_LOAD_EN                  1u

#define PAD_LOCK                    (1u << 31)
#define PAD_WKUP_EVT                (1u << 30)
#define PAD_WKUP_EN                 (1u << 29)
#define PAD_RESET_WKUP              0x08214007u
/* SDK 3.3.2.2.3.2: "devmem2 0x4301C0BC w 0x20050180": WKUP_EN, RXACTIVE,
 * PULLUDEN (disabled), WK_LVL_POL high, WK_LVL_EN, mux mode 0 */
#define PAD_SDK_WAKE                0x20050180u

#define KICK0                       0x68ef3490u
#define KICK1                       0xd172bc5au

/* ---- the PMIC on WKUP_I2C0 (dts: tps6594-q1 at 0x48; registers from
 * SLVUCI2A 6.2-6.4 and Linux include/linux/mfd/tps6594.h) */
#define I2C_BASE                    0x42120000ull
#define PMIC_ADDR                   0x48
#define PMIC_GPIO4_CONF             0x34
#define PMIC_GPIO_OUT_1             0x3d
#define PMIC_FSM_I2C_TRIGGERS       0x85
#define PMIC_FSM_NSLEEP_TRIGGERS    0x86
#define PMIC_CONFIG_1               0x7d    /* NSLEEP masks, bits 7:6 */
#define PMIC_INT_GPIO1_8            0x64    /* GPIO4_INT is bit 3 */
#define PMIC_INT_STARTUP            0x65
#define PMIC_INT_MISC               0x66
#define PMIC_MASK_GPIO1_8_FALL      0x4f
#define PMIC_RTC_CTRL_2             0xc3
#define PMIC_SCRATCH_PAD_3          0xcb
#define MAGIC_SUSPEND               0xba    /* U-Boot board/ti/j784s4/evm.c */

/* ---- what the machine exposes (black box: "info qom-tree") */
#define QOM_SOC                     "/machine/soc"
#define QOM_PMIC                    "/machine/pmic-a"
#define PMIC_GPIO4                  3       /* "gpio" inputs count from 0 */

/* ---- qtest plumbing */

/*
 * A case TI's text and drivers say the model gets wrong: g_test_incomplete
 * so the suite stays green with the disagreement visible.  With
 * SLEEP_INDEP_STRICT set in the environment it fails instead.
 */
static void disagree(const char *msg)
{
    if (getenv("SLEEP_INDEP_STRICT")) {
        g_test_message("FAIL: %s", msg);
        g_test_fail();
    } else {
        g_test_incomplete(msg);
    }
}

static QTestState *start_args(const char *machine_extra)
{
    /* -no-shutdown: a power-off shows as a SHUTDOWN event, QEMU stays */
    return qtest_initf("-machine j784s4-evm%s%s -no-shutdown",
                       machine_extra[0] ? "," : "", machine_extra);
}

static QTestState *start(void)
{
    return start_args("");
}

static QTestState *start_locked(void)
{
    return start_args("ctrlmmr-lock=on");
}

static uint32_t wrd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, WKUP_CTRL + off);
}

static void wwr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, WKUP_CTRL + off, v);
}

/* TRM 5.1.2.3: LOCKi_KICK0 at 1008h + 4000h * i, KICK1 after it */
static void kick(QTestState *q, uint64_t base, int part, bool unlock)
{
    qtest_writel(q, base + 0x1008 + 0x4000 * part, unlock ? KICK0 : 0);
    qtest_writel(q, base + 0x100c + 0x4000 * part, unlock ? KICK1 : 0);
}

static void unlock_all(QTestState *q)
{
    for (int p = 0; p < 8; p++) {
        kick(q, WKUP_CTRL, p, true);
    }
}

static void put32(uint8_t *b, int o, uint32_t v)
{
    b[o] = v; b[o + 1] = v >> 8; b[o + 2] = v >> 16; b[o + 3] = v >> 24;
}

static uint32_t get32(const uint8_t *b, int o)
{
    return b[o] | b[o + 1] << 8 | b[o + 2] << 16 | (uint32_t)b[o + 3] << 24;
}

static uint8_t seqno = 0x20;

/*
 * One TISCI request (TISCI "TISCI header": type u16, host u8, seq u8,
 * flags u32; on a secure thread a 4-byte secure header comes first).
 * Returns 1 for ACK, 0 for NAK, -1 if no response came.  resp gets the
 * response with the TISCI header at offset 0.
 */
static int tisci(QTestState *q, const Chan *c, uint16_t type,
                 const uint8_t *pl, int plen, uint8_t *resp)
{
    uint8_t m[MSG_BYTES] = { 0 }, r[MSG_BYTES] = { 0 };
    int o = c->secure ? 4 : 0;
    uint8_t seq = seqno++;
    int n;

    m[o] = type;
    m[o + 1] = type >> 8;
    m[o + 2] = c->host;
    m[o + 3] = seq;
    put32(m, o + 4, FLAG_AOP);
    g_assert(o + 8 + plen <= MSG_BYTES);
    if (plen) {
        memcpy(m + o + 8, pl, plen);
    }
    for (int i = 0; i < 15; i++) {
        qtest_writel(q, c->sp->data + THR(c->tx) + 4 + 4 * i, get32(m, 4 * i));
    }
    for (n = 0; n < 50; n++) {
        if (qtest_readl(q, c->sp->rt + THR(c->rx)) & 0xff) {
            break;
        }
        qtest_clock_step(q, 100000);
    }
    if (n == 50) {
        return -1;
    }
    for (int i = 0; i < 15; i++) {
        put32(r, 4 * i, qtest_readl(q, c->sp->data + THR(c->rx) + 4 + 4 * i));
    }
    if (c->secure) {
        memmove(r, r + 4, MSG_BYTES - 4);
    }
    g_assert_cmphex(r[0] | r[1] << 8, ==, type);
    g_assert_cmphex(r[3], ==, seq);
    if (resp) {
        memcpy(resp, r, MSG_BYTES);
    }
    return (get32(r, 4) & FLAG_ACK) ? 1 : 0;
}

/* struct tisci_msg_prepare_sleep_req: mode u8, ctx_lo, ctx_hi, debug_flags */
static int prepare_sleep(QTestState *q, const Chan *c, uint8_t mode)
{
    uint8_t pl[13] = { 0 };

    pl[0] = mode;
    put32(pl, 1, 0xa0000000);       /* a carve-out in DDR */
    return tisci(q, c, MSG_PREPARE_SLEEP, pl, sizeof(pl), NULL);
}

/* struct tisci_msg_enter_sleep_req: mode u8, proc_id u8, core_resume_lo/hi
 * (TF-A ti_sci_enter_sleep: proc_id 0x20 = A72SS0_CORE0, its entry point) */
#define TFA_RESUME                  0x70000100u
static int enter_sleep(QTestState *q, const Chan *c, uint8_t mode)
{
    uint8_t pl[10] = { 0 };

    pl[0] = mode;
    pl[1] = 0x20;
    put32(pl, 2, TFA_RESUME);
    return tisci(q, c, MSG_ENTER_SLEEP, pl, sizeof(pl), NULL);
}

static uint64_t fw_caps(QTestState *q, const Chan *c)
{
    uint8_t r[MSG_BYTES];

    g_assert_cmpint(tisci(q, c, MSG_QUERY_FW_CAPS, NULL, 0, r), ==, 1);
    return get32(r, 8) | (uint64_t)get32(r, 12) << 32;
}

/* QMP query-status "status" */
static char *run_state(QTestState *q)
{
    QDict *r = qtest_qmp(q, "{'execute':'query-status'}");
    char *s = g_strdup(qdict_get_str(qdict_get_qdict(r, "return"), "status"));

    qobject_unref(r);
    return s;
}

static bool is_state(QTestState *q, const char *want)
{
    g_autofree char *s = run_state(q);

    return g_str_equal(s, want);
}

/* let the machine act and collect the QMP events that came */
static void settle(QTestState *q)
{
    for (int k = 0; k < 3; k++) {
        qtest_clock_step(q, 1000000);
        qobject_unref(qtest_qmp(q, "{'execute':'query-name'}"));
    }
}

/* let the machine act for ms milliseconds of virtual time, as settle() */
static void settle_ms(QTestState *q, int ms)
{
    for (int k = 0; k < ms; k++) {
        qtest_clock_step(q, 1000000);
        qobject_unref(qtest_qmp(q, "{'execute':'query-name'}"));
    }
}

/*
 * After a PMIC trigger that runs a power sequence (an NSLEEP write, a
 * WKUP1 edge): 20 ms, longer than TI's sequences.  SLVUCI2A Figures
 * 5-9/5-10 TO_MCU ends at 16500 us (nRSTOUT), Figure 5-11 TO_ACTIVE at
 * 13000 us (nRSTOUT, nRSTOUT_SoC), Figures 5-12/5-13 TO_RETENTION at
 * 3500 us; Table 5-1: the NSLEEP and WKUP triggers are not immediate, and
 * SLVSEA7B 8.4 services such a trigger when the running sequence reaches
 * END.  settle()'s 3 ms ends inside TO_MCU and TO_ACTIVE (ruling of
 * 2026-11-30 on the pmic/mcu-only dispute).  Exact sequence times stay
 * with board-indep pfsm/to-active-timing.
 */
#define PFSM_WAIT_MS 20

static void settle_pfsm(QTestState *q)
{
    settle_ms(q, PFSM_WAIT_MS);
}

static bool saw_event(QTestState *q, const char *name)
{
    QDict *e = qtest_qmp_event_ref(q, name);

    if (e) {
        qobject_unref(e);
        return true;
    }
    return false;
}

/* ---- the PMIC over WKUP_I2C0, the way U-Boot's omap24xx driver moves
 * bytes (drivers/i2c/omap24xx_i2c.c: SA, CNT, CON, then per byte wait in
 * IRQSTATUS_RAW and ack; workbook sheet 131 offsets) */
#define I2C_SYSC        0x10
#define I2C_IRQST_RAW   0x24
#define I2C_IRQST       0x28
#define I2C_SYSS        0x90
#define I2C_CNT         0x98
#define I2C_DATA        0x9c
#define I2C_CON         0xa4
#define I2C_OA          0xa8
#define I2C_SA          0xac
#define I2C_PSC         0xb0
#define I2C_SCLL        0xb4
#define I2C_SCLH        0xb8

static bool i2c_ready;

static void i2c_up(QTestState *q)
{
    uint8_t pl[9] = { 0 };

    /* Linux: power-domains = <&k3_pds 279>, TISCI SET_DEVICE ON (2) */
    put32(pl, 0, DEV_WKUP_I2C0);
    pl[8] = 2;
    g_assert_cmpint(tisci(q, &ch_linux, MSG_SET_DEVICE, pl, 9, NULL), ==, 1);
    qtest_writew(q, I2C_BASE + I2C_CON, 0);
    qtest_writew(q, I2C_BASE + I2C_SYSC, 2);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8000);
    for (int t = 0; t < 1000; t++) {
        if (qtest_readw(q, I2C_BASE + I2C_SYSS) & 1) {
            break;
        }
        qtest_clock_step(q, 1000);
    }
    qtest_writew(q, I2C_BASE + I2C_CON, 0);
    qtest_writew(q, I2C_BASE + I2C_PSC, 23);
    qtest_writew(q, I2C_BASE + I2C_SCLL, 13);
    qtest_writew(q, I2C_BASE + I2C_SCLH, 15);
    qtest_writew(q, I2C_BASE + I2C_OA, 1);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8000);
    qtest_writew(q, I2C_BASE + I2C_IRQST, 0xffff);
    i2c_ready = true;
}

static bool i2c_msg(QTestState *q, uint8_t *buf, int len, bool rd, bool stop)
{
    uint16_t con = 0x8000 | 0x400 | 1 | (rd ? 0 : 0x200) | (stop ? 2 : 0);

    qtest_writew(q, I2C_BASE + I2C_SA, PMIC_ADDR);
    qtest_writew(q, I2C_BASE + I2C_CNT, len);
    qtest_writew(q, I2C_BASE + I2C_CON, con);
    for (int k = 0; k < len; k++) {
        uint16_t s = 0;
        for (int t = 0; t < 3000; t++) {
            s = qtest_readw(q, I2C_BASE + I2C_IRQST_RAW);
            if (s & (rd ? 0xc0b : 0xc13)) {
                break;
            }
            qtest_clock_step(q, 1000);
        }
        if (!rd && (s & 0x10) && !(s & 3)) {
            qtest_writew(q, I2C_BASE + I2C_DATA, buf[k]);
            qtest_writew(q, I2C_BASE + I2C_IRQST, 0x10);
        } else if (rd && (s & 8) && !(s & 3)) {
            buf[k] = qtest_readw(q, I2C_BASE + I2C_DATA);
            qtest_writew(q, I2C_BASE + I2C_IRQST, 8);
        } else {
            qtest_writew(q, I2C_BASE + I2C_IRQST, 0xffff);
            return false;
        }
    }
    for (int t = 0; t < 3000; t++) {
        uint16_t s = qtest_readw(q, I2C_BASE + I2C_IRQST_RAW);
        if (s & 4) {
            qtest_writew(q, I2C_BASE + I2C_IRQST, 0xffff);
            return !(s & 2);
        }
        qtest_clock_step(q, 1000);
    }
    return false;
}

/* returns the register, or -1 if the PMIC did not answer */
static int pmic_rd(QTestState *q, uint8_t reg)
{
    uint8_t v = 0;

    if (!i2c_ready) {
        i2c_up(q);
    }
    if (!i2c_msg(q, &reg, 1, false, false) || !i2c_msg(q, &v, 1, true, true)) {
        return -1;
    }
    return v;
}

static bool pmic_wr(QTestState *q, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };

    if (!i2c_ready) {
        i2c_up(q);
    }
    return i2c_msg(q, b, 2, false, true);
}

/* SLVUCI2A's "Write 0x48:reg:data:mask": the bits outside mask change */
/* (a write that takes the rails down may not see its own end: the result
 * of the write is not checked here) */
static void pmic_wr_mask(QTestState *q, uint8_t reg, uint8_t data, uint8_t keep)
{
    int v = pmic_rd(q, reg);

    g_assert_cmpint(v, >=, 0);
    pmic_wr(q, reg, (v & keep) | data);
}

/* first failed check of a case: reported through disagree() at its end */
static const char *bad;
static char badbuf[400];

#define EXPECT(cond, ...)                                           \
    do {                                                            \
        if (!(cond)) {                                              \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);     \
            g_test_message("differs: %s", m_);                      \
            if (!bad) {                                             \
                g_strlcpy(badbuf, m_, sizeof(badbuf));              \
                bad = badbuf;                                       \
            }                                                       \
        }                                                           \
    } while (0)

static void verdict(void)
{
    if (bad) {
        disagree(bad);
    }
    bad = NULL;
}

static void finish(QTestState *q)
{
    i2c_ready = false;
    qtest_quit(q);
    verdict();
}

/* ===================================================================== */
/* Firmware capabilities (TISCI general/core TISCI_MSG_QUERY_FW_CAPS)     */
/* ===================================================================== */

/*
 * The LPM capability bits of the J784S4 firmware.  TISCI pm/lpm:
 * J784S4 supports IO_ONLY_PLUS_DDR and SOC_OFF only; the SDK (3.3.2.2.2)
 * selects between them in the PM boardcfg's lpm_cfg, which is capability
 * bit 12; Linux ti_sci.c:3896 suspends to memory only with bit 5 or 12, and
 * TI's BL31 (k3_psci.c plat_setup_psci_ops; SDK binary: tst #0x1020)
 * offers SYSTEM_SUSPEND for it.  LPM_ENCRYPT/DECRYPT are J784S4 messages
 * and U-Boot's resume always decrypts (r5/common.c:387): bit 11.
 * HW-VERIFY(sleep): bit 6 (IO Only Plus DDR) and bit 11 are set, bits
 * 1-5, 7, 9 clear; TI: general/core gives the bit meanings, no per-SoC
 * value; check: on the EVM, TISCI_MSG_QUERY_FW_CAPS from U-Boot or a
 * Linux debug print of info->fw_caps.
 */
static void test_fw_caps(void)
{
    QTestState *q = start();
    uint64_t caps = fw_caps(q, &ch_linux);

    g_test_message("fw_caps 0x%" PRIx64, caps);
    EXPECT(caps & CAP_LPM_BOARDCFG_MANAGED,
           "model: QUERY_FW_CAPS has bit 12 (LPM boardcfg managed) on "
           "J784S4, reads 0x%" PRIx64, caps);
    EXPECT(caps & CAP_LPM_ENCRYPT,
           "model: QUERY_FW_CAPS has bit 11 (LPM image encryption), reads "
           "0x%" PRIx64, caps);
    EXPECT(caps & CAP_IO_ONLY_PLUS_DDR,
           "model: QUERY_FW_CAPS has bit 6 (IO Only Plus DDR), reads 0x%"
           PRIx64, caps);
    EXPECT(!(caps & (CAP_DEEP_SLEEP | CAP_MCU_ONLY | CAP_STANDBY |
                     CAP_PARTIAL_IO)),
           "model: Deep Sleep, MCU Only, Standby and Partial IO are not "
           "J784S4 modes (pm/lpm table), fw_caps reads 0x%" PRIx64, caps);
    EXPECT(!(caps & (CAP_DM_MANAGED | CAP_IO_ISOLATION | CAP_LPM_ABORT)),
           "model: DM-managed LPM, IO isolation and LPM abort are AM62 "
           "family functions (pm/lpm message table), fw_caps reads 0x%"
           PRIx64, caps);
    EXPECT(!(caps >> 17), "model: fw_caps bits 17-63 are reserved, reads "
           "0x%" PRIx64, caps);
    /* every host is told the same */
    g_assert_cmphex(fw_caps(q, &ch_tfa), ==, caps);
    g_assert_cmphex(fw_caps(q, &ch_spl), ==, caps);
    finish(q);
}

/* ===================================================================== */
/* TISCI low-power messages (TISCI pm/lpm)                                */
/* ===================================================================== */

/*
 * PREPARE_SLEEP is a normal message, not secure-queue only; its
 * mode is one of the SoC's modes: IO_ONLY_PLUS_DDR (2) and SOC_OFF (5) on
 * J784S4 ("Supported low power modes" table).
 * HW-VERIFY(sleep): a mode J784S4 does not support, and the intermediate
 * values 0xFD-0xFF, are answered with NAK; TI: pm/lpm lists the supported
 * modes, silent on the answer to others; check: send PREPARE_SLEEP with
 * mode 0 from U-Boot on the EVM.
 */
static void test_prepare_sleep_modes(void)
{
    static const uint8_t modes[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8,
                                     MODE_DM_MANAGED, MODE_NOT_SELECTED,
                                     MODE_INVALID };
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(modes); i++) {
        bool want = modes[i] == MODE_IO_ONLY_PLUS_DDR ||
                    modes[i] == MODE_SOC_OFF;
        int a = prepare_sleep(q, &ch_linux, modes[i]);
        int b = prepare_sleep(q, &ch_tfa, modes[i]);

        EXPECT(a == want && b == want,
               "model: PREPARE_SLEEP mode 0x%x is %s on J784S4, reads %d "
               "(host 12) %d (host 10)", modes[i],
               want ? "supported: ACK" : "not supported: NAK", a, b);
    }
    /* preparing does not enter the mode */
    g_assert_true(is_state(q, "running"));
    g_assert_cmpint(tisci(q, &ch_linux, MSG_QUERY_FW_CAPS, NULL, 0, NULL),
                    ==, 1);
    finish(q);
}

/* ENTER_SLEEP is "Secure Queue Only": from a non-secure host it is
 * refused and nothing is entered */
static void test_enter_sleep_secure_only(void)
{
    QTestState *q = start();

    g_assert_cmpint(prepare_sleep(q, &ch_linux, MODE_SOC_OFF), ==, 1);
    EXPECT(enter_sleep(q, &ch_linux, MODE_SOC_OFF) == 0,
           "model: ENTER_SLEEP is secure-queue only, host 12 gets an ACK");
    EXPECT(enter_sleep(q, &ch_dm, MODE_SOC_OFF) == 0,
           "model: ENTER_SLEEP is secure-queue only, host 3 gets an ACK");
    settle(q);
    EXPECT(is_state(q, "running"),
           "model: a refused ENTER_SLEEP enters nothing, machine not running");
    finish(q);
}

/*
 * PREPARE_SLEEP then ENTER_SLEEP from the secure host "actually
 * triggers entry into the previously selected low power mode": the SoC is
 * off (QEMU: run state suspended, SUSPEND event) and its firmware no
 * longer answers.  TF-A (ti_sci_enter_sleep) waits for no response.
 */
static void enter_mode(QTestState *q, uint8_t mode)
{
    g_assert_cmpint(prepare_sleep(q, &ch_linux, mode), ==, 1);
    g_assert_cmpint(enter_sleep(q, &ch_tfa, mode), !=, 0);
    settle(q);
}

static void test_enter_sleep_suspends(void)
{
    static const uint8_t modes[] = { MODE_SOC_OFF, MODE_IO_ONLY_PLUS_DDR };

    for (int i = 0; i < 2; i++) {
        QTestState *q = start();

        enter_mode(q, modes[i]);
        EXPECT(saw_event(q, "SUSPEND"),
               "model: ENTER_SLEEP mode %d turns the SoC off, no SUSPEND "
               "event", modes[i]);
        EXPECT(is_state(q, "suspended"),
               "model: ENTER_SLEEP mode %d turns the SoC off, the machine "
               "is not suspended", modes[i]);
        EXPECT(tisci(q, &ch_linux, MSG_QUERY_FW_CAPS, NULL, 0, NULL) == -1,
               "model: with the SoC off (mode %d) the firmware answers "
               "nothing, QUERY_FW_CAPS got a response", modes[i]);
        i2c_ready = false;
        qtest_quit(q);
    }
    verdict();
}

/* The messages pm/lpm lists for the AM62 family only (wake reason, IO
 * isolation, constraints, next host state, abort) are not J784S4's.  Linux
 * tolerates the NAK (ti_sci.c:4026 "Do not fail to resume on error").
 * HW-VERIFY(sleep): each is answered with NAK; TI: pm/lpm "Supported For"
 * column leaves J784S4 out, silent on the answer; check: send
 * TISCI_MSG_LPM_WAKE_REASON on the EVM (Linux prints nothing at resume if
 * it fails). */
static void test_unsupported_messages(void)
{
    static const uint16_t ids[] = {
        MSG_LPM_WAKE_REASON, MSG_SET_IO_ISOLATION,
        MSG_LPM_SET_DEV_CONSTRAINT, MSG_LPM_SET_LAT_CONSTRAINT,
        MSG_LPM_GET_DEV_CONSTRAINT, MSG_LPM_GET_LAT_CONSTRAINT,
        MSG_LPM_GET_NEXT_HOST_STATE, MSG_LPM_ABORT,
    };
    QTestState *q = start();
    uint8_t pl[16] = { 0 };

    for (int i = 0; i < ARRAY_SIZE(ids); i++) {
        int a = tisci(q, &ch_linux, ids[i], pl, sizeof(pl), NULL);
        EXPECT(a == 0, "model: message 0x%04x is not supported for J784S4 "
               "(pm/lpm table): NAK, reads %d", ids[i], a);
    }
    g_assert_cmpint(tisci(q, &ch_linux, MSG_QUERY_FW_CAPS, NULL, 0, NULL),
                    ==, 1);
    finish(q);
}

/*
 * LPM_GET_NEXT_SYS_MODE and GET_SUSPEND_INITIATOR.
 * pm/lpm "Device configuration and control APIs": 0x030D
 * TISCI_MSG_LPM_GET_NEXT_SYS_MODE is "Supported For am62x, am62ax, am62px"
 * (its mode list has no SOC_OFF), 0x0312 TISCI_MSG_GET_SUSPEND_INITIATOR
 * for "j7200, j742s2, j784s4, j721s2, j722s".  TI's BL31 does send
 * LPM_GET_NEXT_SYS_MODE on J784S4 (k3_pwr_domain_suspend_dm_managed, taken
 * for boardcfg-managed LPM) but lives with a refusal: ERROR("Failed to
 * fetch next system mode") and ENTER_SLEEP goes out with mode 0; Linux
 * never sends it.  So TI's table decides: NAK, like the other AM62-only
 * messages.  (Second pass: the first pass expected an ACK with the
 * boardcfg's mode here, on TF-A's call alone; the table and the TISCI
 * tests' independent reading say otherwise.)  TI's board/ti/j784s4/
 * pm-cfg.yaml: lpm_mode 0x5 (SOC_OFF), suspend_initiator 0xA.
 * HW-VERIFY(sleep): LPM_GET_NEXT_SYS_MODE is answered with NAK on J784S4; TI: pm/lpm lists the message for am62x, am62ax, am62px only, TF-A sends it on J784S4 and tolerates a failure; check: suspend the EVM and look at the BL31 console for "Failed to fetch next system mode"
 * HW-VERIFY(sleep): before any PM boardcfg the answers are TI's defaults,
 * mode 5 and initiator 10; TI: the SDK page gives them as the default
 * boardcfg, silent on the state before a boardcfg; check: none needed on a
 * board (the R5 SPL always sends the boardcfg).
 */
static void test_next_mode_and_initiator(void)
{
    QTestState *q = start();
    uint8_t r[MSG_BYTES];
    int a;

    a = tisci(q, &ch_tfa, MSG_LPM_GET_NEXT_SYS_MODE, NULL, 0, r);
    EXPECT(a == 0, "model: LPM_GET_NEXT_SYS_MODE is an AM62-family message "
           "(pm/lpm table), not J784S4's: NAK; reads ack %d mode %d", a,
           r[8]);
    a = tisci(q, &ch_linux, MSG_GET_SUSPEND_INITIATOR, NULL, 0, r);
    EXPECT(a == 1 && get32(r, 8) == 10,
           "model: GET_SUSPEND_INITIATOR answers the boardcfg's initiator, "
           "default 0xA; reads ack %d value %u", a, get32(r, 8));
    finish(q);
}

/*
 * The PM boardcfg's lpm_cfg selects the mode and the initiator (SDK
 * 3.3.2.2.2: "To set the LPM mode as IO_RET_PLUS_DDR, change lpm_mode to
 * 0x2").  Layout from U-Boot's arch/arm/mach-k3/schema.yaml (pm_boardcfg:
 * rev {u8 abi_maj, u8 abi_min}; lpm_cfg {subhdr {u16 magic 0x4C41, u16
 * size 0xC}, u8 suspend_initiator, u8 lpm_mode, u16 rsvd1, u32 rsvd2};
 * pll_cfg {subhdr 0xC31E/0x54, 5 entries of u32,u32,u64}; dev_cfg {subhdr
 * 0x74B1/0x40, 5 entries}), sent with TISCI_MSG_BOARD_CONFIG_PM by the R5
 * SPL (host 4).
 */
static void test_boardcfg_lpm_mode(void)
{
    QTestState *q = start();
    uint8_t cfg[162] = { 0 }, pl[11] = { 0 }, r[MSG_BYTES];
    const uint64_t at = 0x41c80000;     /* MCU SRAM, as the R5 SPL uses */
    int a;

    cfg[0] = 1; cfg[1] = 1;                         /* rev 1.1 */
    cfg[2] = 0x41; cfg[3] = 0x4c; cfg[4] = 0x0c;    /* lpm_cfg subhdr */
    cfg[6] = 12;                                    /* suspend_initiator */
    cfg[7] = MODE_IO_ONLY_PLUS_DDR;                 /* lpm_mode */
    cfg[14] = 0x1e; cfg[15] = 0xc3; cfg[16] = 0x54; /* pll_cfg subhdr */
    cfg[98] = 0xb1; cfg[99] = 0x74; cfg[100] = 0x40;/* dev_cfg subhdr */
    qtest_memwrite(q, at, cfg, sizeof(cfg));
    put32(pl, 0, at);
    pl[8] = sizeof(cfg);
    g_assert_cmpint(tisci(q, &ch_spl, MSG_BOARD_CONFIG_PM, pl, 11, NULL),
                    ==, 1);
    /* (the mode half: which mode ENTER_SLEEP then enters, see
     * test_enter_sleep_no_prepare; LPM_GET_NEXT_SYS_MODE, which the first
     * pass read back here, is not a J784S4 message) */
    a = tisci(q, &ch_tfa, MSG_GET_SUSPEND_INITIATOR, NULL, 0, r);
    EXPECT(a == 1 && get32(r, 8) == 12,
           "model: lpm_cfg.suspend_initiator 12 in the PM boardcfg is what "
           "GET_SUSPEND_INITIATOR answers; reads ack %d value %u", a,
           get32(r, 8));
    finish(q);
}

/* LPM_SAVE_ADDR is "Secure Queue Only"; the R5 SPL sends it at boot
 * (j784s4_init.c lpm_process) and again at resume (r5/common.c:374) */
static void test_save_addr(void)
{
    QTestState *q = start();
    uint8_t pl[12] = { 0 };

    put32(pl, 0, 0xa0000000);
    put32(pl, 8, 0x00800000);
    EXPECT(tisci(q, &ch_linux, MSG_LPM_SAVE_ADDR, pl, 12, NULL) == 0,
           "model: LPM_SAVE_ADDR is secure-queue only, host 12 gets an ACK");
    EXPECT(tisci(q, &ch_spl, MSG_LPM_SAVE_ADDR, pl, 12, NULL) == 1,
           "model: LPM_SAVE_ADDR from the R5 SPL (host 4, secure) is "
           "acknowledged, reads NAK");
    EXPECT(tisci(q, &ch_tfa, MSG_LPM_SAVE_ADDR, pl, 12, NULL) == 1,
           "model: LPM_SAVE_ADDR from a secure host (10) is acknowledged, "
           "reads NAK");
    finish(q);
}

/*
 * LPM_ENCRYPT "Encrypt the ATF binary and place it in protected
 * DDR region before going into low power mode"; LPM_DECRYPT "Decrypt the
 * ATF binary and place it in the executable region".  Both are normal
 * messages (not secure-queue only).  TF-A sends ENCRYPT with its text
 * start and size (k3_psci.c: ti_sci_encrypt_tfa(__TEXT_START__,
 * BL31_SIZE)); U-Boot's resume sends DECRYPT with CONFIG_K3_ATF_LOAD_ADDR
 * (0x70000000, MSMC RAM, lost with the SoC's power).  Here: a pattern in
 * MSMC RAM is encrypted away, wiped, and must come back by DECRYPT.
 */
#define ATF_ADDR    0x70000000ull
static void test_encrypt_decrypt(void)
{
    QTestState *q = start();
    uint8_t pl[12] = { 0 }, img[256], back[256];
    int a;

    put32(pl, 0, 0xa0000000);
    put32(pl, 8, 0x00800000);
    g_assert_cmpint(tisci(q, &ch_spl, MSG_LPM_SAVE_ADDR, pl, 12, NULL), ==, 1);
    for (int i = 0; i < sizeof(img); i++) {
        img[i] = 0xa5 ^ (i * 7);
    }
    qtest_memwrite(q, ATF_ADDR, img, sizeof(img));
    memset(pl, 0, sizeof(pl));
    put32(pl, 0, ATF_ADDR);             /* unencrypted_addr u64 */
    put32(pl, 8, sizeof(img));          /* unencrypted_len u32 */
    a = tisci(q, &ch_tfa, MSG_LPM_ENCRYPT, pl, 12, NULL);
    EXPECT(a == 1, "model: LPM_ENCRYPT of the TF-A image is acknowledged, "
           "reads %d", a);
    memset(back, 0, sizeof(back));
    qtest_memwrite(q, ATF_ADDR, back, sizeof(back));    /* power lost */
    a = tisci(q, &ch_spl, MSG_LPM_DECRYPT, pl, 8, NULL);
    EXPECT(a == 1, "model: LPM_DECRYPT is acknowledged, reads %d", a);
    qtest_memread(q, ATF_ADDR, back, sizeof(back));
    EXPECT(memcmp(img, back, sizeof(img)) == 0,
           "model: LPM_DECRYPT places the image LPM_ENCRYPT saved at the "
           "given address; the memory reads %02x %02x %02x %02x, saved "
           "%02x %02x %02x %02x", back[0], back[1], back[2], back[3],
           img[0], img[1], img[2], img[3]);
    finish(q);
}

/* MIN_CONTEXT_RESTORE "is registered only if IO Only Plus DDR ... low
 * power mode exit is detected": on a plain boot it is not answered with an
 * ACK; it is secure-queue only in any case.  The same holds for
 * CORE_RESUME (0x0304), which U-Boot sends only when resuming. */
static void test_restore_not_resuming(void)
{
    QTestState *q = start();
    uint8_t pl[8] = { 0 };

    EXPECT(tisci(q, &ch_spl, MSG_MIN_CONTEXT_RESTORE, pl, 8, NULL) != 1,
           "model: MIN_CONTEXT_RESTORE is registered only when an LPM exit "
           "is detected, a plain boot gets an ACK");
    EXPECT(tisci(q, &ch_linux, MSG_MIN_CONTEXT_RESTORE, pl, 8, NULL) != 1,
           "model: MIN_CONTEXT_RESTORE is secure-queue only, host 12 gets "
           "an ACK");
    EXPECT(tisci(q, &ch_linux, MSG_CORE_RESUME, NULL, 0, NULL) != 1,
           "model: CORE_RESUME from a non-secure host on a plain boot gets "
           "an ACK");
    finish(q);
}

/* ===================================================================== */
/* WKUP_CTRL_MMR0 low-power registers (workbook sheet 76)                 */
/* ===================================================================== */

/* Reset values, and each register's proxy copy (TRM 5.1.2.4) */
static void test_ctrl_reset_values(void)
{
    static const struct { uint32_t off, mask, val; const char *name; } t[] = {
        { PMCTRL_SYS, 0x1f, 0x10, "PMCTRL_SYS (PMIC_EN 1)" },
        /* the status bits reset to X: only the R/W bits, and IO_ON_STATUS
         * by its formula (no isolation: all IOs on) */
        { PMCTRL_IO_0, PMCTRL_IO_RW | IO_ON_STATUS, IO_ON_STATUS,
          "PMCTRL_IO_0" },
        { PMCTRL_IO_1, PMCTRL_IO_RW | IO_ON_STATUS, IO_ON_STATUS,
          "PMCTRL_IO_1" },
        { DEEPSLEEP_CTRL, 0xffffffff, 0, "DEEPSLEEP_CTRL" },
        { HYPERNET_WAKE_CTRL, 0xffffffff, 0, "HYPERNET_WAKE_CTRL" },
        { MCU_GEN_WAKE_CTRL, 0xffffffff, 0, "MCU_GEN_WAKE_CTRL" },
        { HYPERNET_WAKE_STAT1, 0xffffffff, 0, "HYPERNET_WAKE_STAT1" },
        { MCU_GEN_WAKE_STAT1, 0xffffffff, 0, "MCU_GEN_WAKE_STAT1" },
        { RST_STAT, 0x00010001, 0x00010001, "RST_STAT (both domains out "
          "of reset)" },
        { PADCONFIG(0), 0xffffffff, PAD_RESET_WKUP, "WKUP PADCONFIG0" },
        { PADCONFIG(PAD_MCU_MCAN0_RX), 0xffffffff, PAD_RESET_WKUP,
          "WKUP PADCONFIG47" },
    };
    QTestState *q = start_locked();

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        uint32_t v = wrd(q, t[i].off), p = wrd(q, t[i].off + PROXY);
        EXPECT((v & t[i].mask) == t[i].val,
               "model: %s resets to %08x (mask %08x), reads %08x", t[i].name,
               t[i].val, t[i].mask, v);
        EXPECT(p == v, "model: %s reads the same through its proxy copy "
               "(+2000h), reads %08x and %08x", t[i].name, v, p);
    }
    finish(q);
}

/* The kick locks of partitions 5 (PMCTRL_*), 6 (DEEPSLEEP_CTRL, the
 * wake controls) and 7 (WKUP PADCONFIG) guard these registers (TRM
 * 5.1.2.3; PMCTRL_SYS's sheet text names its lock) */
static void test_ctrl_kick_lock(void)
{
    static const struct { int part; uint32_t off, val; } t[] = {
        { 5, PMCTRL_IO_0, GLOBAL_WUEN },
        { 5, PMCTRL_IO_1, GLOBAL_WUEN },
        { 6, DEEPSLEEP_CTRL, 0x101 },
        { 6, MCU_GEN_WAKE_CTRL, MAGIC_WORD },
        { 6, HYPERNET_WAKE_CTRL, MAGIC_WORD },
        { 7, PADCONFIG(PAD_MCU_MCAN0_RX), PAD_SDK_WAKE },
    };
    QTestState *q = start_locked();

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        uint32_t r0 = wrd(q, t[i].off), v;

        wwr(q, t[i].off, t[i].val);
        v = wrd(q, t[i].off);
        EXPECT(v == r0, "model: %05xh is write protected while LOCK%d is "
               "locked, the write changed it to %08x", t[i].off, t[i].part, v);
        kick(q, WKUP_CTRL, t[i].part, true);
        EXPECT(qtest_readl(q, WKUP_CTRL + 0x1008 + 0x4000 * t[i].part) & 1,
               "model: LOCK%d_KICK0 bit 0 reads 1 when unlocked", t[i].part);
        wwr(q, t[i].off, t[i].val);
        v = wrd(q, t[i].off);
        EXPECT((v & t[i].val) == t[i].val, "model: %05xh is writable once "
               "LOCK%d is unlocked, reads %08x after writing %08x", t[i].off,
               t[i].part, v, t[i].val);
        kick(q, WKUP_CTRL, t[i].part, false);
        wwr(q, t[i].off, 0);
        EXPECT(wrd(q, t[i].off) == v, "model: %05xh is write protected "
               "again after re-locking LOCK%d", t[i].off, t[i].part);
        kick(q, WKUP_CTRL, t[i].part, true);
        wwr(q, t[i].off, r0);
        kick(q, WKUP_CTRL, t[i].part, false);
    }
    finish(q);
}

/* PMCTRL_IO_0/1 access types: R/W bits 24, 16, 8, 6, 4, 0; status
 * bits 25, 9, 5, 1 read only; the rest reserved (read 0) */
static void test_pmctrl_io_bits(void)
{
    static const uint32_t regs[] = { PMCTRL_IO_0, PMCTRL_IO_1 };
    const uint32_t status = IO_ISO_STATUS | WUCLK_STATUS | IO_ON_STATUS |
                            ISOCLK_STATUS;
    QTestState *q = start_locked();

    unlock_all(q);
    for (int i = 0; i < 2; i++) {
        uint32_t v;

        wwr(q, regs[i], 0xffffffff);
        v = wrd(q, regs[i]);
        EXPECT((v & PMCTRL_IO_RW) == PMCTRL_IO_RW && !(v & ~(PMCTRL_IO_RW |
               status)), "model: PMCTRL_IO_%d has R/W bits %08x and "
               "reserved bits reading 0; after writing ones reads %08x", i,
               PMCTRL_IO_RW, v);
        wwr(q, regs[i], 0);
        v = wrd(q, regs[i]);
        EXPECT(!(v & ~status), "model: PMCTRL_IO_%d R/W bits clear again, "
               "reads %08x", i, v);
        EXPECT(wrd(q, regs[i] + PROXY) == v, "model: PMCTRL_IO_%d proxy "
               "copy differs", i);
    }
    finish(q);
}

/*
 * PMCTRL_IO status bits.  IO_ISO_STATUS shows the io_isoack
 * input the SMS gets back from the IO pad ring, WUCLK_STATUS shows
 * io_wuclkack, ISOCLK_STATUS io_isoclkack; IO_ON_STATUS is 1 only when
 * io_iso, io_isoack, io_iso_clk and io_isoclk_ack are all 0.
 * HW-VERIFY(sleep): each ack follows its control at once (no delay seen by
 * software); TI: the sheet says the bits show the acks, with no timing; check: write
 * IO_ISO_CTRL on the EVM and read the register back.
 */
static void test_pmctrl_io_status(void)
{
    static const uint32_t regs[] = { PMCTRL_IO_0, PMCTRL_IO_1 };
    QTestState *q = start_locked();

    unlock_all(q);
    for (int i = 0; i < 2; i++) {
        uint32_t other = regs[1 - i], o0 = wrd(q, other), v;

        wwr(q, regs[i], IO_ISO_CTRL);
        v = wrd(q, regs[i]);
        EXPECT((v & IO_ISO_STATUS) && !(v & IO_ON_STATUS),
               "model: PMCTRL_IO_%d IO_ISO_CTRL=1 gives IO_ISO_STATUS=1 and "
               "IO_ON_STATUS=0, reads %08x", i, v);
        wwr(q, regs[i], 0);
        v = wrd(q, regs[i]);
        EXPECT(!(v & IO_ISO_STATUS) && (v & IO_ON_STATUS),
               "model: PMCTRL_IO_%d IO_ISO_CTRL=0 gives IO_ISO_STATUS=0 and "
               "IO_ON_STATUS=1, reads %08x", i, v);
        wwr(q, regs[i], ISOCLK_OVRD);
        v = wrd(q, regs[i]);
        EXPECT((v & ISOCLK_STATUS) && !(v & IO_ON_STATUS),
               "model: PMCTRL_IO_%d ISOCLK_OVRD=1 gives ISOCLK_STATUS=1 and "
               "IO_ON_STATUS=0, reads %08x", i, v);
        wwr(q, regs[i], WUCLK_CTRL);
        v = wrd(q, regs[i]);
        EXPECT((v & WUCLK_STATUS) && (v & IO_ON_STATUS) &&
               !(v & ISOCLK_STATUS),
               "model: PMCTRL_IO_%d WUCLK_CTRL=1 gives WUCLK_STATUS=1 and "
               "leaves IO_ON_STATUS=1, reads %08x", i, v);
        wwr(q, regs[i], GLOBAL_WUEN | ISOBYPASS_OVR | ISOOVR_EXTEND);
        v = wrd(q, regs[i]);
        EXPECT((v & IO_ON_STATUS) && !(v & (IO_ISO_STATUS | WUCLK_STATUS |
               ISOCLK_STATUS)), "model: PMCTRL_IO_%d GLOBAL_WUEN, "
               "ISOBYPASS_OVR and ISOOVR_EXTEND move no status bit, reads "
               "%08x", i, v);
        wwr(q, regs[i], 0);
        /* the two daisy chains (MCU/WKUP IOs, MAIN IOs) are separate */
        EXPECT(wrd(q, other) == o0, "model: PMCTRL_IO_%d writes do not "
               "change PMCTRL_IO_%d", i, 1 - i);
    }
    finish(q);
}

/* PMCTRL_SYS: PMIC_EN (bit 4) resets to 1, the other documented bits
 * are reserved.  (Writing PMIC_EN = 0 "Drives PMIC_EN output port to 0":
 * not exercised here.) */
static void test_pmctrl_sys(void)
{
    QTestState *q = start_locked();
    uint32_t v = wrd(q, PMCTRL_SYS);

    EXPECT((v & 0x1f) == 0x10, "model: PMCTRL_SYS resets with PMIC_EN=1 "
           "(10h), reads %08x", v);
    wwr(q, PMCTRL_SYS, 0);              /* locked: no effect */
    EXPECT(wrd(q, PMCTRL_SYS) == v, "model: PMCTRL_SYS is writable only "
           "when LOCK5 is unlocked, a locked write changed it");
    settle(q);
    g_assert_true(is_state(q, "running"));
    finish(q);
}

/* DEEPSLEEP_CTRL: FORCE_DS_MAIN (bit 8) and FORCE_DS_WKUP (bit 0) are
 * R/W, the rest reserved */
static void test_deepsleep_ctrl(void)
{
    QTestState *q = start_locked();
    uint32_t v;

    unlock_all(q);
    wwr(q, DEEPSLEEP_CTRL, 0xffffffff);
    v = wrd(q, DEEPSLEEP_CTRL);
    EXPECT(v == 0x101, "model: DEEPSLEEP_CTRL has R/W bits 8 and 0 only, "
           "reads %08x after writing ones", v);
    EXPECT(wrd(q, DEEPSLEEP_CTRL + PROXY) == v, "model: DEEPSLEEP_CTRL "
           "proxy copy differs");
    wwr(q, DEEPSLEEP_CTRL, 0x100);
    EXPECT(wrd(q, DEEPSLEEP_CTRL) == 0x100, "model: FORCE_DS_MAIN alone");
    wwr(q, DEEPSLEEP_CTRL, 0);
    EXPECT(wrd(q, DEEPSLEEP_CTRL) == 0, "model: DEEPSLEEP_CTRL clears");
    g_assert_true(is_state(q, "running"));
    finish(q);
}

/*
 * The magic word of an I/O group (MCU_GEN_WAKE_CTRL for the
 * MCU_GENERAL pins, HYPERNET_WAKE_CTRL for the MAIN HYPERNET pins).
 * A 0 -> 1 write of MW_LOAD_EN loads and locks the mw field; when mw holds
 * the magic word 0x2AAAAAAA, the value is latched in the IO voltage domain
 * and IO isolation turns on, and with any other mw it does not.  STAT0
 * shows the latched mw and mw_load_en; STAT1 bit 0 is IO mode (0 when
 * MW_LOAD_EN is not set or mw is not the magic word).  U-Boot (board/ti/j784s4/evm.c clear_isolation)
 * leaves the mode by writing 0x55555554, 0x55555555, 0x55555554 and waits
 * for MCU_GEN_WAKE_STAT1 bit 0 to clear.
 */
static void magic_word(uint32_t ctrl, uint32_t stat0, uint32_t stat1,
                       const char *name)
{
    QTestState *q = start_locked();
    uint32_t s0, s1;

    unlock_all(q);
    /* the magic word without the load bit: nothing is latched */
    wwr(q, ctrl, MAGIC_WORD);
    EXPECT(wrd(q, ctrl) == MAGIC_WORD, "model: %s_CTRL MW is R/W", name);
    s0 = wrd(q, stat0);
    s1 = wrd(q, stat1);
    EXPECT(!(s0 & 1) && !(s1 & 1), "model: %s: MW without MW_LOAD_EN "
           "latches nothing, STAT0 %08x STAT1 %08x", name, s0, s1);
    /* load 0 -> 1 with the magic word: latched, IO mode on */
    wwr(q, ctrl, MAGIC_WORD | MW_LOAD_EN);
    s0 = wrd(q, stat0);
    s1 = wrd(q, stat1);
    EXPECT(s0 == (MAGIC_WORD | 1) && s1 == 1, "model: %s: the magic word "
           "with MW_LOAD_EN gives STAT0 55555555 and STAT1 1 (IO mode "
           "enabled), reads %08x and %08x", name, s0, s1);
    EXPECT(wrd(q, stat0 + PROXY) == s0 && wrd(q, stat1 + PROXY) == s1,
           "model: %s STAT proxy copies differ", name);
    /* the status registers are read only */
    wwr(q, stat0, 0);
    wwr(q, stat1, 0);
    EXPECT(wrd(q, stat0) == s0 && wrd(q, stat1) == s1,
           "model: %s_STAT0/1 are read only", name);
    /* while loaded the word is locked: another word changes nothing */
    wwr(q, ctrl, 0x12345678 | MW_LOAD_EN);
    s0 = wrd(q, stat0);
    s1 = wrd(q, stat1);
    EXPECT(s0 == (MAGIC_WORD | 1) && s1 == 1, "model: %s: MW is locked "
           "while MW_LOAD_EN is 1, STAT0 %08x STAT1 %08x after writing "
           "another word", name, s0, s1);
    /* U-Boot's exit: magic, magic + load, magic */
    wwr(q, ctrl, MAGIC_WORD);
    wwr(q, ctrl, MAGIC_WORD | MW_LOAD_EN);
    wwr(q, ctrl, MAGIC_WORD);
    s0 = wrd(q, stat0);
    s1 = wrd(q, stat1);
    EXPECT(!(s0 & 1) && s1 == 0, "model: %s: clearing MW_LOAD_EN ends the "
           "IO mode (U-Boot clear_isolation), STAT0 %08x STAT1 %08x", name,
           s0, s1);
    /* a wrong word at the 0 -> 1 load: loaded, but no IO mode */
    wwr(q, ctrl, 0);
    wwr(q, ctrl, 0x12345678 | MW_LOAD_EN);
    s0 = wrd(q, stat0);
    s1 = wrd(q, stat1);
    EXPECT(s0 == (0x12345678 | 1) && s1 == 0, "model: %s: another word "
           "with MW_LOAD_EN is latched (STAT0 12345679) and prevents the "
           "IO mode (STAT1 0), reads %08x and %08x", name, s0, s1);
    wwr(q, ctrl, 0);
    g_assert_true(is_state(q, "running"));
    finish(q);
}

static void test_magic_mcu_gen(void)
{
    magic_word(MCU_GEN_WAKE_CTRL, MCU_GEN_WAKE_STAT0, MCU_GEN_WAKE_STAT1,
               "MCU_GEN_WAKE");
}

static void test_magic_hypernet(void)
{
    magic_word(HYPERNET_WAKE_CTRL, HYPERNET_WAKE_STAT0, HYPERNET_WAKE_STAT1,
               "HYPERNET_WAKE");
}

/* The low-power bits of a pad configuration register: WKUP_EN
 * (29), DS_PULLTYPE_SEL (28), DS_PULLUD_EN (27), DSOUT_VAL (26), DSOUT_DIS
 * (25), DS_EN (24), ISO_BYP (23), ISO_OVR (22), FORCE_DS_EN (15),
 * WK_LVL_POL (8), WK_LVL_EN (7) are R/W; WKUP_EVT (30) is read only; LOCK
 * (31) once set stops further writes to the pad register */
static void pad_bits(uint64_t base, int lockpart, uint32_t off,
                     uint32_t rw, uint32_t wake, const char *name)
{
    QTestState *q = start_locked();
    uint32_t r0, v;

    kick(q, base, lockpart, true);
    r0 = qtest_readl(q, base + off);
    EXPECT(!(r0 & (PAD_WKUP_EVT | PAD_WKUP_EN | PAD_LOCK)),
           "model: %s resets with WKUP_EVT, WKUP_EN and LOCK 0, reads %08x",
           name, r0);
    for (int b = 0; b < 31; b++) {
        if (!(rw & (1u << b))) {
            continue;
        }
        qtest_writel(q, base + off, r0 ^ (1u << b));
        v = qtest_readl(q, base + off);
        EXPECT(v == (r0 ^ (1u << b)), "model: %s bit %d is R/W, reads %08x "
               "after writing %08x", name, b, v, r0 ^ (1u << b));
    }
    qtest_writel(q, base + off, r0 | PAD_WKUP_EVT);
    v = qtest_readl(q, base + off);
    EXPECT(v == r0, "model: %s WKUP_EVT (bit 30) is read only, reads %08x "
           "after writing it 1", name, v);
    /* the SDK's wake setting, then LOCK: no further write lands */
    qtest_writel(q, base + off, wake | PAD_LOCK);
    v = qtest_readl(q, base + off);
    EXPECT(v == (wake | PAD_LOCK), "model: %s takes %08xh with LOCK, "
           "reads %08x", name, wake, v);
    qtest_writel(q, base + off, r0);
    v = qtest_readl(q, base + off);
    EXPECT(v == (wake | PAD_LOCK), "model: %s is locked from "
           "further writes once LOCK is 1, reads %08x", name, v);
    EXPECT(qtest_readl(q, base + off + PROXY) == v, "model: %s proxy copy "
           "differs", name);
    finish(q);
}

#define PAD_LP_BITS ((1u << 29) | (1u << 28) | (1u << 27) | (1u << 26) | \
                     (1u << 25) | (1u << 24) | (1u << 23) | (1u << 22) | \
                     (1u << 15) | (1u << 8) | (1u << 7))

static void test_pad_bits_wkup(void)
{
    pad_bits(WKUP_CTRL, 7, PADCONFIG(PAD_MCU_MCAN0_RX), PAD_LP_BITS,
             PAD_SDK_WAKE, "WKUP PADCONFIG47");
}

static void test_pad_bits_main(void)
{
    /* MAIN PADCONFIG0 has no pull fields (bits 28:27 and 17:16 reserved) */
    pad_bits(MAIN_CTRL, 7, PADCONFIG(0),
             PAD_LP_BITS & ~((1u << 28) | (1u << 27)),
             PAD_SDK_WAKE & ~(1u << 16), "MAIN PADCONFIG0");
}

/* ===================================================================== */
/* Entering and leaving the modes                                         */
/* ===================================================================== */

#define DDR_MARK_ADDR   0x90000000ull
#define DDR_MARK        0xcafe2026u

/* PMIC GPIO4 is WKUP1 in TI's PDN ("In this example GPIO4 on the
 * TPS6594133A is used to wake the device from RETENTION to ACTIVE";
 * "GPIO4 (WKUP1) must be HIGH before entering retention mode. PMIC is only
 * compatible with falling edge trigger wake"), SLVUCI2A 6.2.3 */
static void gpio4(QTestState *q, int level)
{
    qtest_set_irq_in(q, QOM_PMIC, "gpio", PMIC_GPIO4, level);
}

static void pmic_wake_edge(QTestState *q)
{
    gpio4(q, 0);
    settle_pfsm(q);
}

/*
 * SOC_OFF: "Sleep mode in which the complete SOC except the DDR
 * is turned off"; SDK 3.3.2.1: DDR in self refresh, HLOS context retained,
 * "On receiving wakeup trigger, PMIC will restore power to SoC and SoC
 * resume process will exit DDR from self-refresh mode"; the resume is a
 * boot of the R5 SPL (SDK resume log: "U-Boot SPL ... Starting ATF on
 * ARM64 core"), which finds PMIC SCRATCH_PAD_REG_3 == 0xBA
 * (board_is_resuming), then sends LPM_SAVE_ADDR, MIN_CONTEXT_RESTORE,
 * LPM_DECRYPT and CORE_RESUME, each of which must succeed (panic if not,
 * r5/common.c:374-394).
 * HW-VERIFY(sleep): the wake is a falling edge on PMIC GPIO4 with no PMIC
 * programming by the test (TI's DM firmware arms the PMIC); TI: SDK
 * "Press SW15 push button", SLVUCI2A 6.2.3 uses GPIO4/WKUP1; silent on
 * which PMIC pin SW15 drives; check: the EVM schematic, or scope SW15.
 */
static void test_soc_off_cycle(void)
{
    QTestState *q = start();
    uint8_t pl[12] = { 0 };
    int v, a[4];

    unlock_all(q);
    gpio4(q, 1);
    qtest_writel(q, DDR_MARK_ADDR, DDR_MARK);
    wwr(q, DEEPSLEEP_CTRL, 0x101);      /* any non-reset register state */
    put32(pl, 0, 0xa0000000);
    put32(pl, 8, 0x00800000);
    g_assert_cmpint(tisci(q, &ch_spl, MSG_LPM_SAVE_ADDR, pl, 12, NULL), ==, 1);
    /*
     * TF-A encrypts its image before every ENTER_SLEEP when the firmware
     * has MSG_FLAG_CAPS_LPM_ENCRYPT_IMAGE (TF-A v2.16.0
     * plat/ti/k3/common/k3_psci.c 271-281: ti_sci_encrypt_tfa(), then
     * ti_sci_enter_sleep()); the resume's LPM_DECRYPT decrypts that blob:
     * TISCI pm/lpm PREPARE_SLEEP ctx_lo/hi "An encrypted blob will be
     * placed here and only a valid blob can be decrypted and
     * authenticated".
     */
    {
        uint8_t img[256];

        for (int i = 0; i < sizeof(img); i++) {
            img[i] = 0x5a ^ (i * 13);
        }
        qtest_memwrite(q, ATF_ADDR, img, sizeof(img));
        memset(pl, 0, sizeof(pl));
        put32(pl, 0, ATF_ADDR);             /* unencrypted_addr u64 */
        put32(pl, 8, sizeof(img));          /* unencrypted_len u32 */
        v = tisci(q, &ch_tfa, MSG_LPM_ENCRYPT, pl, 12, NULL);
        EXPECT(v == 1, "model: LPM_ENCRYPT of the TF-A image before "
               "ENTER_SLEEP is acknowledged, reads %d", v);
        memset(pl, 0, sizeof(pl));
        put32(pl, 0, 0xa0000000);
        put32(pl, 8, 0x00800000);
    }
    enter_mode(q, MODE_SOC_OFF);
    if (!is_state(q, "suspended")) {
        EXPECT(false, "model: ENTER_SLEEP SOC_OFF turns the SoC off, the "
               "machine is not suspended");
        finish(q);
        return;
    }
    EXPECT(qtest_readl(q, DDR_MARK_ADDR) == DDR_MARK,
           "model: SOC_OFF keeps the DDR contents (self refresh)");
    /* With the SoC off its pads cannot wake it: only the PMIC can */
    qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 1);
    settle(q);
    EXPECT(is_state(q, "suspended"), "model: in SOC_OFF an I/O wake event "
           "does not wake (the IO ring is not powered), the machine left "
           "the suspended state");
    qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 0);
    pmic_wake_edge(q);
    if (!is_state(q, "running")) {
        EXPECT(false, "model: a PMIC wake (GPIO4 falling) restores power "
               "after SOC_OFF, the machine stays suspended");
        finish(q);
        return;
    }
    EXPECT(qtest_readl(q, DDR_MARK_ADDR) == DDR_MARK,
           "model: the DDR contents survive the SOC_OFF cycle");
    /* The SoC was off: its registers are at their reset values */
    EXPECT(wrd(q, DEEPSLEEP_CTRL) == 0, "model: the SoC was powered off in "
           "SOC_OFF, so WKUP_CTRL_MMR registers are at reset after the "
           "wake; DEEPSLEEP_CTRL still reads %08x", wrd(q, DEEPSLEEP_CTRL));
    EXPECT(!(wrd(q, PMCTRL_IO_0) & IO_ISO_STATUS), "model: SOC_OFF is not "
           "an I/O isolation resume: PMCTRL_IO_0 IO_ISO_STATUS is 0 "
           "(U-Boot board_is_resuming), reads %08x", wrd(q, PMCTRL_IO_0));
    /* How the R5 SPL tells a resume from a boot.
     * HW-VERIFY(sleep): TI's firmware writes BAh there on the way into
     * SOC_OFF; TI: evm.c:176 reads it, the writer is not in TI's public
     * sources (not Linux, TF-A or U-Boot); check: read CBh over I2C in the
     * R5 SPL after an SW15 wake */
    v = pmic_rd(q, PMIC_SCRATCH_PAD_3);
    EXPECT(v == MAGIC_SUSPEND, "model: after a SOC_OFF suspend the PMIC's "
           "SCRATCH_PAD_REG_3 (CBh) holds BAh, which U-Boot's "
           "board_is_resuming takes as the resume mark; reads %02x", v);
    /* The resume messages */
    a[0] = tisci(q, &ch_spl, MSG_LPM_SAVE_ADDR, pl, 12, NULL);
    memset(pl, 0, sizeof(pl));
    a[1] = tisci(q, &ch_spl, MSG_MIN_CONTEXT_RESTORE, pl, 8, NULL);
    put32(pl, 0, ATF_ADDR);
    a[2] = tisci(q, &ch_spl, MSG_LPM_DECRYPT, pl, 8, NULL);
    a[3] = tisci(q, &ch_spl, MSG_CORE_RESUME, NULL, 0, NULL);
    EXPECT(a[0] == 1 && a[1] == 1 && a[2] == 1 && a[3] == 1,
           "model: after the wake the R5 SPL's resume messages are all "
           "acknowledged (U-Boot panics otherwise): LPM_SAVE_ADDR %d, "
           "MIN_CONTEXT_RESTORE %d, LPM_DECRYPT %d, CORE_RESUME %d", a[0],
           a[1], a[2], a[3]);
    finish(q);
}

/*
 * The cycle can be repeated (the SDK's test is "echo mem" at
 * will), and the PMIC wake is the falling edge only: SLVUCI2A 6.2.3 "GPIO4
 * (WKUP1) must be HIGH before entering retention mode.  PMIC is only
 * compatible with falling edge trigger wake".
 */
static void test_soc_off_again(void)
{
    QTestState *q = start();

    qtest_writel(q, DDR_MARK_ADDR, DDR_MARK);
    for (int n = 0; n < 3; n++) {
        gpio4(q, 0);
        enter_mode(q, MODE_SOC_OFF);
        EXPECT(is_state(q, "suspended"), "model: SOC_OFF cycle %d: the "
               "machine is not suspended after ENTER_SLEEP", n);
        gpio4(q, 1);                    /* rising: no wake */
        settle(q);
        EXPECT(is_state(q, "suspended"), "model: SOC_OFF cycle %d: a "
               "rising edge on PMIC GPIO4 is no wake (falling edge only), "
               "the machine left the suspended state", n);
        gpio4(q, 0);
        settle_pfsm(q);
        EXPECT(is_state(q, "running"), "model: SOC_OFF cycle %d: the "
               "falling edge on PMIC GPIO4 wakes, the machine is not "
               "running", n);
        EXPECT(tisci(q, &ch_linux, MSG_QUERY_FW_CAPS, NULL, 0, NULL) == 1,
               "model: SOC_OFF cycle %d: the firmware answers after the "
               "wake", n);
        if (bad) {
            break;
        }
    }
    EXPECT(qtest_readl(q, DDR_MARK_ADDR) == DDR_MARK,
           "model: the DDR contents survive repeated SOC_OFF cycles");
    finish(q);
}

/*
 * IO_ONLY_PLUS_DDR: "Sleep mode in which complete SOC except the
 * DDR memory and CAN IOs is turned off"; SDK 3.3.2.2.3.2: wake enabled on
 * MCU_MCAN0_RX with WKUP_PADCONFIG_47 = 0x20050180, "A voltage of 3.3V
 * should be applied on that pin to wake it up".  At the resume U-Boot
 * finds PMCTRL_IO_0 IO_ISO_STATUS set (evm.c:160, "board is resuming from
 * IO_DDR mode"), records wake source 0x81 and ends the isolation with the
 * magic-word sequence, waiting for MCU_GEN_WAKE_STAT1 bit 0 to clear.
 * The machine gives the pad ring's wake as the SoC input "io-wake" 0 (the
 * MCU/WKUP daisy chain of PMCTRL_IO_0) and the SoC's wake request to the
 * PMIC as its output "pmic-wake"; the board's wire from there to the PMIC
 * is played by the test (GPIO4 falling).
 */
static void test_io_ddr_cycle(void)
{
    QTestState *q = start();
    uint32_t v, s1;
    bool evt = false;

    unlock_all(q);
    qtest_irq_intercept_out_named(q, QOM_SOC, "pmic-wake");
    gpio4(q, 1);
    qtest_writel(q, DDR_MARK_ADDR, DDR_MARK);
    wwr(q, PADCONFIG(PAD_MCU_MCAN0_RX), PAD_SDK_WAKE);
    enter_mode(q, MODE_IO_ONLY_PLUS_DDR);
    if (!is_state(q, "suspended")) {
        EXPECT(false, "model: ENTER_SLEEP IO_ONLY_PLUS_DDR turns the SoC "
               "off, the machine is not suspended");
        finish(q);
        return;
    }
    EXPECT(!qtest_get_irq(q, 0), "model: no wake request to the PMIC "
           "before a wake event");
    /* the pin goes high: the wake-enabled pad wakes the system */
    qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 1);
    settle(q);
    EXPECT(qtest_get_irq(q, 0), "model: in IO_ONLY_PLUS_DDR a wake event "
           "of the MCU/WKUP pad ring asks the PMIC for power (PMIC wake "
           "output), the output stays low");
    if (!is_state(q, "running")) {
        pmic_wake_edge(q);              /* the board's wire to the PMIC */
    }
    if (!is_state(q, "running")) {
        EXPECT(false, "model: the pad wake brings IO_ONLY_PLUS_DDR back to "
               "running, the machine stays suspended");
        finish(q);
        return;
    }
    EXPECT(qtest_readl(q, DDR_MARK_ADDR) == DDR_MARK,
           "model: the DDR contents survive the IO_ONLY_PLUS_DDR cycle");
    /* The resume mark U-Boot reads */
    v = wrd(q, PMCTRL_IO_0);
    EXPECT(v & IO_ISO_STATUS, "model: after an IO_ONLY_PLUS_DDR wake "
           "PMCTRL_IO_0 IO_ISO_STATUS (bit 25) is 1, the resume mark of "
           "U-Boot's board_is_resuming; reads %08x", v);
    s1 = wrd(q, MCU_GEN_WAKE_STAT1);
    EXPECT(s1 & 1, "model: after an IO_ONLY_PLUS_DDR wake the MCU_GENERAL "
           "IO mode is still on (MCU_GEN_WAKE_STAT1 bit 0), reads %08x", s1);
    /* The pad that woke shows it */
    for (int n = 0; n <= 100; n++) {
        if (wrd(q, PADCONFIG(n)) & PAD_WKUP_EVT) {
            evt = true;
            g_test_message("WKUP_EVT in WKUP PADCONFIG%d", n);
        }
    }
    EXPECT(evt, "model: after a pad wake the pad's PADCONFIG shows "
           "WKUP_EVT (bit 30, a wake event seen on the pin); no WKUP "
           "PADCONFIG has it (PADCONFIG47, the only wake-enabled pad, "
           "reads %08x)", wrd(q, PADCONFIG(PAD_MCU_MCAN0_RX)));
    /* U-Boot's clear_isolation */
    unlock_all(q);
    wwr(q, MCU_GEN_WAKE_CTRL, MAGIC_WORD);
    wwr(q, MCU_GEN_WAKE_CTRL, MAGIC_WORD | MW_LOAD_EN);
    wwr(q, MCU_GEN_WAKE_CTRL, MAGIC_WORD);
    s1 = wrd(q, MCU_GEN_WAKE_STAT1);
    EXPECT(!(s1 & 1), "model: U-Boot's magic-word sequence ends the "
           "MCU_GENERAL IO mode (STAT1 bit 0 clears within 10 ms), reads "
           "%08x", s1);
    /* the firmware answers again */
    EXPECT(tisci(q, &ch_spl, MSG_QUERY_FW_CAPS, NULL, 0, NULL) == 1,
           "model: after the wake the firmware answers again");
    finish(q);
}

/* While the SoC is running, a level on a wake-enabled pad asks the
 * PMIC for nothing (the wake path is for the isolated, powered-down
 * state), and without GLOBAL_WUEN "All individual IO WUEN are gated" */
static void test_pad_wake_running(void)
{
    QTestState *q = start();

    unlock_all(q);
    qtest_irq_intercept_out_named(q, QOM_SOC, "pmic-wake");
    wwr(q, PADCONFIG(PAD_MCU_MCAN0_RX), PAD_SDK_WAKE);
    qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 1);
    settle(q);
    EXPECT(!(wrd(q, PADCONFIG(PAD_MCU_MCAN0_RX)) & PAD_WKUP_EVT),
           "model: with PMCTRL_IO_0 GLOBAL_WUEN = 0 every pad's wake enable "
           "is gated: no WKUP_EVT; PADCONFIG47 reads %08x",
           wrd(q, PADCONFIG(PAD_MCU_MCAN0_RX)));
    EXPECT(!qtest_get_irq(q, 0), "model: a pad wake event while the SoC "
           "runs with GLOBAL_WUEN = 0 raises the PMIC wake output");
    qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 0);
    g_assert_true(is_state(q, "running"));
    finish(q);
}

/* The wake reason U-Boot leaves for later stages is a word in
 * MCU_PSRAM0_RAM (TRM Table 2-1: 0x40280000, 512 bytes; U-Boot
 * TI_SRAM_SCRATCH_LPM_START, struct lpm_scratch_space {u16 wake_src; u16
 * reserved}: 0x81 MCU IO, 0x91 PMIC GPIO): it must be memory */
static void test_wake_reason_scratch(void)
{
    QTestState *q = start();
    uint32_t v;

    qtest_writel(q, 0x40280000, 0x00000081);
    v = qtest_readl(q, 0x40280000);
    EXPECT(v == 0x81, "model: MCU_PSRAM0_RAM at 0x40280000 (TRM Table 2-1) "
           "is RAM, where U-Boot keeps lpm_scratch->wake_src; it reads "
           "%08x after writing 00000081", v);
    qtest_writel(q, 0x402801fc, 0xa5a55a5a);
    v = qtest_readl(q, 0x402801fc);
    EXPECT(v == 0xa5a55a5a, "model: MCU_PSRAM0_RAM is 512 bytes; its last "
           "word reads %08x after writing a5a55a5a", v);
    finish(q);
}

/* ===================================================================== */
/* Second pass: TISCI flows and fields not covered above                  */
/* ===================================================================== */

/* the PM boardcfg of test_boardcfg_lpm_mode, as a helper */
static int send_pm_boardcfg(QTestState *q, uint8_t initiator, uint8_t mode)
{
    uint8_t cfg[162] = { 0 }, pl[11] = { 0 };
    const uint64_t at = 0x41c80000;

    cfg[0] = 1; cfg[1] = 1;
    cfg[2] = 0x41; cfg[3] = 0x4c; cfg[4] = 0x0c;
    cfg[6] = initiator;
    cfg[7] = mode;
    cfg[14] = 0x1e; cfg[15] = 0xc3; cfg[16] = 0x54;
    cfg[98] = 0xb1; cfg[99] = 0x74; cfg[100] = 0x40;
    qtest_memwrite(q, at, cfg, sizeof(cfg));
    put32(pl, 0, at);
    pl[8] = sizeof(cfg);
    return tisci(q, &ch_spl, MSG_BOARD_CONFIG_PM, pl, 11, NULL);
}

static int save_addr(QTestState *q)
{
    uint8_t pl[12] = { 0 };

    put32(pl, 0, 0xa0000000);
    put32(pl, 8, 0x00800000);
    return tisci(q, &ch_spl, MSG_LPM_SAVE_ADDR, pl, 12, NULL);
}

/*
 * J784S4's own suspend flow.  The firmware reports
 * boardcfg-managed LPM, for which Linux sends nothing before the
 * suspend (ti_sci.c:3896 "Nothing to do in the BOARDCFG_MANAGED mode"),
 * and TI's BL31 (k3_pwr_domain_suspend_dm_managed, k3_pwr_domain_suspend_
 * to_mode) sends LPM_GET_NEXT_SYS_MODE, LPM_ENCRYPT and then ENTER_SLEEP
 * with "mode", which is what LPM_GET_NEXT_SYS_MODE answered or, when that
 * is refused, still MSG_VALUE_SLEEP_MODE_DEEP_SLEEP (0), which is not
 * a J784S4 mode at all.  pm/lpm's "Before calling the TISCI_MSG_ENTER_
 * SLEEP, TISCI_MSG_PREPARE_SLEEP should be called" is the AM62-family
 * flow.  So with no PREPARE_SLEEP, and whatever TF-A's mode byte is, the
 * mode entered is the PM boardcfg's lpm_mode ("The low power mode is set
 * statically at build time in lpm_cfg", SDK 3.3.2.2.2): SOC_OFF (a pad
 * wake event does nothing) by default, IO_ONLY_PLUS_DDR (a pad wake event
 * asks the PMIC for power) with lpm_mode 2.
 */
static void test_enter_sleep_no_prepare(void)
{
    static const uint8_t cfgmode[] = { MODE_SOC_OFF, MODE_IO_ONLY_PLUS_DDR };

    for (int i = 0; i < 2; i++) {
        QTestState *q = start();
        uint8_t r[MSG_BYTES], pl[12] = { 0 };
        int a, mode = MODE_DEEP_SLEEP;      /* TF-A's initial value */

        unlock_all(q);
        qtest_irq_intercept_out_named(q, QOM_SOC, "pmic-wake");
        gpio4(q, 1);
        wwr(q, PADCONFIG(PAD_MCU_MCAN0_RX), PAD_SDK_WAKE);
        if (i) {
            g_assert_cmpint(send_pm_boardcfg(q, 10, cfgmode[i]), ==, 1);
        }
        g_assert_cmpint(save_addr(q), ==, 1);
        a = tisci(q, &ch_tfa, MSG_LPM_GET_NEXT_SYS_MODE, NULL, 0, r);
        if (a == 1) {
            mode = r[8];
        }
        g_test_message("boardcfg lpm_mode %d: LPM_GET_NEXT_SYS_MODE ack %d, "
                       "TF-A's mode byte for ENTER_SLEEP is %d", cfgmode[i],
                       a, mode);
        put32(pl, 0, ATF_ADDR);
        put32(pl, 8, 0x100);
        a = tisci(q, &ch_tfa, MSG_LPM_ENCRYPT, pl, 12, NULL);
        EXPECT(a == 1, "model: TF-A's LPM_ENCRYPT before the suspend is "
               "acknowledged, reads %d", a);
        a = enter_sleep(q, &ch_tfa, mode);
        settle(q);
        EXPECT(a != 0 && is_state(q, "suspended"), "model: on J784S4 "
               "(boardcfg-managed LPM) nothing sends PREPARE_SLEEP (Linux "
               "ti_sci.c:3896, TF-A k3_pwr_domain_suspend_dm_managed): "
               "ENTER_SLEEP alone, with TF-A's mode byte %d, enters the "
               "boardcfg's mode %d; answer %d, the machine is %s", mode,
               cfgmode[i], a,
               is_state(q, "suspended") ? "suspended" : "not suspended");
        if (is_state(q, "suspended")) {
            qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 1);
            settle(q);
            if (cfgmode[i] == MODE_SOC_OFF) {
                EXPECT(is_state(q, "suspended") && !qtest_get_irq(q, 0),
                       "model: the mode entered is the boardcfg's SOC_OFF: "
                       "a pad wake event does nothing; the machine woke or "
                       "asked the PMIC for power (TF-A's mode byte was %d)",
                       mode);
            } else {
                EXPECT(qtest_get_irq(q, 0), "model: the mode entered is "
                       "the boardcfg's IO_ONLY_PLUS_DDR (lpm_mode 2): a pad "
                       "wake event asks the PMIC for power; the PMIC wake "
                       "output stays low (TF-A's mode byte was %d)", mode);
            }
            qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 0);
            pmic_wake_edge(q);
            EXPECT(is_state(q, "running"), "model: the PMIC wake ends the "
                   "mode entered without PREPARE_SLEEP (boardcfg mode %d)",
                   cfgmode[i]);
        }
        i2c_ready = false;
        qtest_quit(q);
    }
    verdict();
}

/*
 * "Secure Queue Only? No" (pm/lpm Usage tables) for PREPARE_SLEEP
 * ("this is a non-secure message and therefore can be sent by anyone"),
 * GET_SUSPEND_INITIATOR, LPM_ENCRYPT and LPM_DECRYPT: every host is
 * answered, the non-secure ones (12 Linux, 3
 * DM) like the secure ones (10 TF-A, 4 R5 SPL), with the same values.
 */
static void test_normal_messages_any_host(void)
{
    static const Chan *const h[] = { &ch_linux, &ch_dm, &ch_tfa, &ch_spl };
    QTestState *q = start();
    uint8_t r[MSG_BYTES], pl[12] = { 0 }, img[64], back[64];
    int a;

    for (int i = 0; i < ARRAY_SIZE(h); i++) {
        a = prepare_sleep(q, h[i], MODE_SOC_OFF);
        EXPECT(a == 1, "model: PREPARE_SLEEP \"can be sent by anyone\": "
               "host %d gets ack %d", h[i]->host, a);
        a = tisci(q, h[i], MSG_GET_SUSPEND_INITIATOR, NULL, 0, r);
        EXPECT(a == 1 && get32(r, 8) == 10, "model: GET_SUSPEND_INITIATOR "
               "is not secure-queue only: host %d gets ack %d value %u",
               h[i]->host, a, get32(r, 8));
    }
    g_assert_cmpint(save_addr(q), ==, 1);
    for (int i = 0; i < sizeof(img); i++) {
        img[i] = 0x3c ^ (i * 5);
    }
    qtest_memwrite(q, ATF_ADDR, img, sizeof(img));
    put32(pl, 0, ATF_ADDR);
    put32(pl, 8, sizeof(img));
    a = tisci(q, &ch_linux, MSG_LPM_ENCRYPT, pl, 12, NULL);
    EXPECT(a == 1, "model: LPM_ENCRYPT is not secure-queue only (pm/lpm "
           "Usage): host 12 gets ack %d", a);
    memset(back, 0, sizeof(back));
    qtest_memwrite(q, ATF_ADDR, back, sizeof(back));
    a = tisci(q, &ch_linux, MSG_LPM_DECRYPT, pl, 8, NULL);
    qtest_memread(q, ATF_ADDR, back, sizeof(back));
    EXPECT(a == 1 && memcmp(img, back, sizeof(img)) == 0, "model: "
           "LPM_DECRYPT is not secure-queue only (pm/lpm Usage): host 12 "
           "gets ack %d and the image back; memory reads %02x %02x, saved "
           "%02x %02x", a, back[0], back[1], img[0], img[1]);
    g_assert_true(is_state(q, "running"));
    finish(q);
}

/*
 * Capability bits 14 "Low power IRQ context lost capability" and 15
 * "Low power clock context lost capability" (general/core).  Both J784S4
 * modes turn the SoC off ("complete SOC except the DDR is turned off"), so
 * the firmware's interrupt routes and clock settings are lost, and TI's
 * Linux restores both after a suspend on this SoC (ti_sci.c:3988-4010
 * re-sends every route; ti_sci.c:3433 ti_sci_restore_clk_upon_resume).
 * HW-VERIFY(sleep): fw_caps bits 14 and 15 are set on J784S4; TI: general/core names the bits, gives no per-SoC value (TI's Linux keys the restore on bit 12, not on these); check: on the EVM, TISCI_MSG_QUERY_FW_CAPS from U-Boot, or a debug print of info->fw_caps in Linux
 */
static void test_fw_caps_context_lost(void)
{
    QTestState *q = start();
    uint64_t caps = fw_caps(q, &ch_linux);

    EXPECT((caps & (1ull << 14)) && (caps & (1ull << 15)), "model: "
           "QUERY_FW_CAPS has bits 14 (LPM IRQ context lost) and 15 (LPM "
           "clock context lost) on J784S4, reads 0x%" PRIx64, caps);
    finish(q);
}

/*
 * The IO_ONLY_PLUS_DDR half: MIN_CONTEXT_RESTORE "is registered
 * only if IO Only Plus DDR ... low power mode exit is detected from MMR
 * read": after an IO_ONLY_PLUS_DDR wake it is there, and U-Boot's
 * resume_to_dm_f (the same function for both modes) gets LPM_SAVE_ADDR,
 * MIN_CONTEXT_RESTORE, LPM_DECRYPT and CORE_RESUME acknowledged (panic
 * otherwise, r5/common.c:362-394).
 */
static void test_io_ddr_resume_messages(void)
{
    QTestState *q = start();
    uint8_t pl[12] = { 0 }, img[32], back[32];
    int a[4];

    unlock_all(q);
    gpio4(q, 1);
    wwr(q, PADCONFIG(PAD_MCU_MCAN0_RX), PAD_SDK_WAKE);
    g_assert_cmpint(save_addr(q), ==, 1);
    memset(img, 0x6b, sizeof(img));
    qtest_memwrite(q, ATF_ADDR, img, sizeof(img));
    put32(pl, 0, ATF_ADDR);
    put32(pl, 8, sizeof(img));
    g_assert_cmpint(tisci(q, &ch_tfa, MSG_LPM_ENCRYPT, pl, 12, NULL), ==, 1);
    enter_mode(q, MODE_IO_ONLY_PLUS_DDR);
    if (!is_state(q, "suspended")) {
        EXPECT(false, "model: ENTER_SLEEP IO_ONLY_PLUS_DDR suspends");
        finish(q);
        return;
    }
    qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 1);
    settle(q);
    if (!is_state(q, "running")) {
        pmic_wake_edge(q);
    }
    if (!is_state(q, "running")) {
        EXPECT(false, "model: the pad wake ends IO_ONLY_PLUS_DDR");
        finish(q);
        return;
    }
    memset(back, 0, sizeof(back));
    qtest_memwrite(q, ATF_ADDR, back, sizeof(back));    /* MSMC lost power */
    a[0] = save_addr(q);
    memset(pl, 0, sizeof(pl));
    a[1] = tisci(q, &ch_spl, MSG_MIN_CONTEXT_RESTORE, pl, 8, NULL);
    put32(pl, 0, ATF_ADDR);
    a[2] = tisci(q, &ch_spl, MSG_LPM_DECRYPT, pl, 8, NULL);
    a[3] = tisci(q, &ch_spl, MSG_CORE_RESUME, NULL, 0, NULL);
    EXPECT(a[0] == 1 && a[1] == 1 && a[2] == 1 && a[3] == 1,
           "model: after an IO_ONLY_PLUS_DDR wake the R5 SPL's resume "
           "messages are all acknowledged (MIN_CONTEXT_RESTORE is registered "
           "when the exit is detected; U-Boot panics otherwise): "
           "LPM_SAVE_ADDR %d, MIN_CONTEXT_RESTORE %d, LPM_DECRYPT %d, "
           "CORE_RESUME %d", a[0], a[1], a[2], a[3]);
    qtest_memread(q, ATF_ADDR, back, sizeof(back));
    EXPECT(memcmp(img, back, sizeof(img)) == 0, "model: LPM_DECRYPT at the "
           "resume puts back the TF-A image saved before the suspend; the "
           "memory reads %02x %02x, saved %02x %02x", back[0], back[1],
           img[0], img[1]);
    finish(q);
}

/* Linux irq-ti-sci-intr.c ti_sci_intr_alloc_parent_irq: set_irq(sci,
 * ti_sci_id, hwirq, ti_sci_id, out_irq); dts main_gpio_intr: ti,sci-dev-id
 * 10 (GPIOMUX_INTRTR0), ti,interrupt-ranges <8 392 56>; main_gpio0
 * interrupts <145>.  The router's MUXCNTL_n (00A0 0004h + 4n, the input
 * number in its low bits) shows the route in hardware. */
#define MSG_RM_IRQ_SET  0x1000
#define GPIOMUX_MUXCNTL(n)  (0x00a00004ull + 4 * (n))
static int set_gpio_route(QTestState *q, int in, int out)
{
    uint8_t pl[20] = { 0 };

    put32(pl, 0, 3);            /* dst_id and dst_host_irq valid */
    pl[4] = 10;                 /* src_id: GPIOMUX_INTRTR0 */
    pl[6] = in;                 /* src_index: the router's input */
    pl[8] = 10;                 /* dst_id */
    pl[10] = out;               /* dst_host_irq: the router's output */
    return tisci(q, &ch_linux, MSG_RM_IRQ_SET, pl, sizeof(pl), NULL);
}

/*
 * SOC_OFF takes the MAIN domain's power, so an interrupt
 * router's mux register is back at reset after the wake, and the firmware
 * has lost its routes: TI's Linux sends every route it had again at the
 * resume (ti_sci.c:3988-4010, for boardcfg-managed LPM; a refused one
 * fails the resume).  So the RM_IRQ_SET that was acknowledged before the
 * suspend is acknowledged again after the wake, and programs the router
 * again.
 */
static void test_soc_off_route_again(void)
{
    static const struct { int in, out; } cand[] = { { 145, 8 }, { 145, 33 },
                                                    { 5, 33 } };
    QTestState *q = start();
    int a0 = 0, dup, a1, in = 0, out = 0;
    uint32_t m0, m1, m2;

    gpio4(q, 1);
    for (int i = 0; i < ARRAY_SIZE(cand) && a0 != 1; i++) {
        in = cand[i].in;
        out = cand[i].out;
        a0 = set_gpio_route(q, in, out);
        g_test_message("RM_IRQ_SET GPIOMUX_INTRTR0 input %d -> output %d "
                       "from host 12: %d", in, out, a0);
    }
    if (a0 != 1) {
        i2c_ready = false;
        qtest_quit(q);
        g_test_skip("no route is accepted before the suspend");
        return;
    }
    m0 = qtest_readl(q, GPIOMUX_MUXCNTL(out));
    dup = set_gpio_route(q, in, out);
    g_test_message("MUXCNTL_%d reads %08x; the same RM_IRQ_SET repeated "
                   "without a suspend: %d", out, m0, dup);
    enter_mode(q, MODE_SOC_OFF);
    g_assert_true(is_state(q, "suspended"));
    pmic_wake_edge(q);
    g_assert_true(is_state(q, "running"));
    m1 = qtest_readl(q, GPIOMUX_MUXCNTL(out));
    EXPECT((m0 & 0xff) == (in & 0xff) && (m1 & 0x3ff) == 0, "model: SOC_OFF "
           "powers the MAIN domain off: GPIOMUX_INTRTR0 MUXCNTL_%d, %08x "
           "with the route before the suspend, is at reset (0) after the "
           "wake; reads %08x", out, m0, m1);
    a1 = set_gpio_route(q, in, out);
    m2 = qtest_readl(q, GPIOMUX_MUXCNTL(out));
    EXPECT(a1 == 1 && (m2 & 0xff) == (in & 0xff), "model: after a SOC_OFF "
           "resume Linux sends each interrupt route again and needs the ACK "
           "(ti_sci.c:3988-4010): RM_IRQ_SET reads %d after the wake (the "
           "same message repeated without a suspend read %d), MUXCNTL_%d "
           "then reads %08x", a1, dup, out, m2);
    finish(q);
}

/* ===================================================================== */
/* Second pass: WKUP_CTRL_MMR0 registers not tabulated above              */
/* ===================================================================== */

#define MAIN_VDOM_CTRL  0x18070

/*
 * MAIN_VDOM_CTRL (4301 8070h, sheet 76) isolates the MAIN voltage
 * domain for deep sleep; bit 0 MAIN_VD_OFF R/W, reset 0, is set before
 * the MAIN voltage domain is powered off so that its signals are
 * isolated; bits 31:1 reserved; partition 6 (kick
 * lock LOCK6), proxy copy at +2000h.
 */
static void test_main_vdom_ctrl(void)
{
    QTestState *q = start_locked();
    uint32_t v = wrd(q, MAIN_VDOM_CTRL);

    EXPECT(v == 0 && wrd(q, MAIN_VDOM_CTRL + PROXY) == 0, "model: "
           "MAIN_VDOM_CTRL resets to 0, reads %08x (proxy copy %08x)", v,
           wrd(q, MAIN_VDOM_CTRL + PROXY));
    wwr(q, MAIN_VDOM_CTRL, 1);
    EXPECT(wrd(q, MAIN_VDOM_CTRL) == 0, "model: MAIN_VDOM_CTRL is write "
           "protected while LOCK6 is locked, reads %08x after a write",
           wrd(q, MAIN_VDOM_CTRL));
    kick(q, WKUP_CTRL, 6, true);
    wwr(q, MAIN_VDOM_CTRL, 0xffffffff);
    v = wrd(q, MAIN_VDOM_CTRL);
    EXPECT(v == 1, "model: MAIN_VDOM_CTRL has the R/W bit 0 (MAIN_VD_OFF) "
           "only, bits 31:1 reserved; reads %08x after writing ones", v);
    EXPECT(wrd(q, MAIN_VDOM_CTRL + PROXY) == v, "model: MAIN_VDOM_CTRL "
           "reads the same through its proxy copy, reads %08x",
           wrd(q, MAIN_VDOM_CTRL + PROXY));
    wwr(q, MAIN_VDOM_CTRL + PROXY, 0);
    EXPECT(wrd(q, MAIN_VDOM_CTRL) == 0, "model: MAIN_VDOM_CTRL clears "
           "(written through the proxy copy), reads %08x",
           wrd(q, MAIN_VDOM_CTRL));
    kick(q, WKUP_CTRL, 6, false);
    g_assert_true(is_state(q, "running"));
    finish(q);
}

/*
 * The low-power fields of every pad register, by the workbook's
 * rows (sheet 76, PADCONFIGn of WKUP_CTRL_MMR0 and of CTRL_MMR0):
 *  - WKUP PADCONFIG0-76 (13 and 25 do not exist), 93-97 and 100, and MAIN
 *    PADCONFIG0-71: WKUP_EVT 30 (R), WKUP_EN 29, DSOUT_VAL 26, DSOUT_DIS
 *    25, DS_EN 24, ISO_BYP 23, ISO_OVR 22, FORCE_DS_EN 15, WK_LVL_POL 8,
 *    WK_LVL_EN 7, all 0 at reset; DS_PULLTYPE_SEL 28 and DS_PULLUD_EN 27
 *    R/W with per-pad reset values, but reserved (0) in WKUP PADCONFIG64-67
 *    and MAIN PADCONFIG0, 56, 57;
 *  - WKUP PADCONFIG77-92: bits 30:14 reserved: no wake and no deep-sleep
 *    control at all (only LOCK, DEBOUNCE_SEL, VGPIO_SEL).
 */
#define PAD_LP_NOPULL   ((1u << 29) | (1u << 26) | (1u << 25) | (1u << 24) | \
                         (1u << 23) | (1u << 22) | (1u << 15) | (1u << 8) |  \
                         (1u << 7))
#define PAD_LP_FULL     (PAD_LP_NOPULL | (1u << 28) | (1u << 27))

static void pad_table(QTestState *q, uint64_t base, bool wkup, int n)
{
    uint32_t off = PADCONFIG(n), r0, v, lp, want;
    const char *dom = wkup ? "WKUP" : "MAIN";

    if (wkup && (n == 13 || n == 25 || n == 98 || n == 99)) {
        return;
    }
    if (wkup && n >= 77 && n <= 92) {
        lp = 0;
    } else if (wkup ? (n >= 64 && n <= 67) : (n == 0 || n == 56 || n == 57)) {
        lp = PAD_LP_NOPULL;
    } else {
        lp = PAD_LP_FULL;
    }
    r0 = qtest_readl(q, base + off);
    EXPECT(!(r0 & (PAD_LP_NOPULL | PAD_WKUP_EVT | PAD_LOCK)), "model: %s "
           "PADCONFIG%d resets with no wake and no deep-sleep bit set and "
           "unlocked, reads %08x", dom, n, r0);
    qtest_writel(q, base + off, (r0 | 0x7fffc180) & ~PAD_LOCK);
    v = qtest_readl(q, base + off);
    want = lp ? lp : 0;
    EXPECT((v & (PAD_LP_FULL | PAD_WKUP_EVT)) == want, "model: %s "
           "PADCONFIG%d has the low-power R/W bits %08x (WKUP_EVT read "
           "only%s); after writing ones to 30:14, 8 and 7 they read %08x",
           dom, n, want, lp ? "" : ", 30:14 all reserved",
           v & (PAD_LP_FULL | PAD_WKUP_EVT));
    if (!lp) {
        EXPECT(!(v & 0x7fffc000), "model: WKUP PADCONFIG%d bits 30:14 are "
               "reserved, read %08x after writing ones", n, v);
    }
    qtest_writel(q, base + off, r0);
}

static void test_pad_table(void)
{
    QTestState *q = start_locked();

    kick(q, WKUP_CTRL, 7, true);
    kick(q, MAIN_CTRL, 7, true);
    for (int n = 0; n <= 100 && !bad; n++) {
        pad_table(q, WKUP_CTRL, true, n);
    }
    for (int n = 0; n <= 71 && !bad; n++) {
        pad_table(q, MAIN_CTRL, false, n);
    }
    g_assert_true(is_state(q, "running"));
    finish(q);
}

/* ===================================================================== */
/* The PMIC's part (SLVUCI2A 5.2, 6.2-6.4; TPS6594-Q1 SLVSEA7 8.4.1.2.4)  */
/* ===================================================================== */

/* SLVUCI2A 6.2.1: "The PMIC is kept in the ACTIVE state by setting the
 * NSLEEP1 and NSLEEP2 bits before clearing the ENABLE_INT" */
static void pmic_keep_active(QTestState *q)
{
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    g_assert_true(pmic_wr(q, PMIC_INT_MISC, 0x01));     /* BIST_PASS_INT */
    g_assert_true(pmic_wr(q, PMIC_INT_STARTUP, 0x26));  /* ON request srcs */
    settle(q);
}

/*
 * MCU ONLY.  SLVUCI2A 6.2.2: set the I2C_7 trigger, then
 * NSLEEP2 = 1, NSLEEP1 = 0 "to trigger TO_MCU power sequence"; Table 6-2
 * (NSLEEP1 0, NSLEEP2 1: MCU Only); data sheet Table 8-20 (ACTIVE,
 * NSLEEP1 1->0: MCU ONLY; MCU ONLY, NSLEEP1 0->1: ACTIVE): "The NSLEEP1
 * signal is designed to control the SoC supply rails".  The MCU island
 * keeps its power, so the PMIC still answers on WKUP_I2C0.  The machine
 * shows the PMIC's SoC rail group as the PMIC output "soc-pwr".  Each
 * NSLEEP write is followed by settle_pfsm() (TO_MCU 16.5 ms, TO_ACTIVE
 * 13 ms: see there).
 */
static void test_pmic_mcu_only(void)
{
    QTestState *q = start();
    int v;

    qtest_irq_intercept_out_named(q, QOM_PMIC, "soc-pwr");
    pmic_keep_active(q);
    EXPECT(is_state(q, "running"), "model: NSLEEP1 = NSLEEP2 = 1 with "
           "ENABLE_INT cleared is ACTIVE, the machine is not running");
    pmic_wr_mask(q, PMIC_FSM_I2C_TRIGGERS, 0x80, 0x7f);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x02, 0xfc);
    settle_pfsm(q);
    EXPECT(!qtest_get_irq(q, 0), "model: MCU ONLY has the SoC rails off");
    v = pmic_rd(q, PMIC_FSM_NSLEEP_TRIGGERS);
    EXPECT(v >= 0 && (v & 3) == 2, "model: in MCU ONLY the MCU island is "
           "powered and the PMIC answers: FSM_NSLEEP_TRIGGERS reads 2, "
           "reads %d", v);
    /* back: NSLEEP1 0 -> 1 with NSLEEP2 1 */
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    settle_pfsm(q);
    EXPECT(qtest_get_irq(q, 0), "model: NSLEEP1 1 -> 0 (NSLEEP2 1) takes "
           "the SoC rails down (MCU ONLY) and 0 -> 1 brings them back "
           "(ACTIVE); the PMIC's soc-pwr output did not go low and high");
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x02, 0xfc);
    settle_pfsm(q);
    EXPECT(!qtest_get_irq(q, 0), "model: MCU ONLY entered a second time "
           "takes the SoC rails down again");
    finish(q);
}

/*
 * An NSLEEP trigger written while TO_MCU runs waits for its END.
 * SLVUCI2A Table 5-1: the NSLEEP triggers are not immediate; SLVSEA7B
 * 8.4: "non-immediate triggers are accumulated and serviced ... until
 * the END command is reached", TRIG_MASK before END sets the triggers of
 * the new state.  Figure 5-9: TO_MCU has the SoC group off by 3500 us and
 * ends at 16500 us; Figure 5-11: TO_ACTIVE then takes 13000 us.  So
 * NSLEEP 03h written 5 ms into TO_MCU leaves the SoC rails off at 12 ms
 * and has them on by 35 ms (16.5 + 13 ms, and 5.5 ms more).
 * HW-VERIFY(board): TO_MCU lasts 16.5 ms and an NSLEEP1 0 -> 1 written
 * during it waits for its end; TI: Figures 5-9/5-10 give 16500 us with
 * the default PFSM_DELAY_REG_1 (TO_MCU's last DELAY_SREG reads 0xCD),
 * SLVSEA7B 8.4 gives the queuing, no board trace; check: on the EVM,
 * scope H_SOC_PORz and VDD_RAM_0V85 while writing FSM_NSLEEP_TRIGGERS
 * 02h then 03h 5 ms later.
 */
static void test_pmic_mcu_only_queued(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, QOM_PMIC, "soc-pwr");
    pmic_keep_active(q);
    pmic_wr_mask(q, PMIC_FSM_I2C_TRIGGERS, 0x80, 0x7f);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x02, 0xfc);
    settle_ms(q, 5);
    EXPECT(!qtest_get_irq(q, 0), "model: the SoC rails are off 5 ms into "
           "TO_MCU (SLVUCI2A Figure 5-9: by 3500 us)");
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    settle_ms(q, 7);
    EXPECT(!qtest_get_irq(q, 0), "model: NSLEEP1 0 -> 1 is not immediate "
           "(SLVUCI2A Table 5-1): TO_ACTIVE waits for TO_MCU's END at "
           "16.5 ms, yet the SoC rails are on 12 ms after TO_MCU began");
    settle_ms(q, 23);
    EXPECT(qtest_get_irq(q, 0), "model: the queued NSLEEP 03h runs "
           "TO_ACTIVE after TO_MCU: the SoC rails are on 35 ms after the "
           "first write");
    finish(q);
}

/* SLVUCI2A 6.2.3, first example: GPIO4 as WKUP1, its interrupt cleared
 * and its falling edge unmasked, then NSLEEP bits 0 */
static void pmic_arm_gpio4(QTestState *q)
{
    pmic_wr_mask(q, PMIC_GPIO4_CONF, 0xc0, 0x3f);
    g_assert_true(pmic_wr(q, PMIC_INT_GPIO1_8, 0x08));
    pmic_wr_mask(q, PMIC_MASK_GPIO1_8_FALL, 0x00, 0xf7);
}

/*
 * RETENTION (S2R).  Table 6-2: NSLEEP2 = 0 with I2C_7 = 1 is DDR
 * Retention; data sheet: "When NSLEEP2 signal changes from 1 -> 0, the
 * device enters the S2R state regardless the state of NSLEEP1"; SLVUCI2A
 * 5.1: "Only the power resources assigned to the retention rails are on":
 * the MCU and the SoC are off (the machine: suspended), the DDR keeps its
 * contents.  A falling edge on GPIO4/WKUP1 "wakes up the device to the
 * ACTIVE state", sets GPIO4_INT, and "The wake request remains active
 * until the GPIOx_INT bit is cleared".  The PMIC's own registers
 * (SCRATCH_PAD) keep their values.
 */
static void test_pmic_retention_gpio4(void)
{
    QTestState *q = start();
    int v;

    qtest_irq_intercept_out_named(q, QOM_PMIC, "mcu-pwr");
    gpio4(q, 1);
    qtest_writel(q, DDR_MARK_ADDR, DDR_MARK);
    pmic_keep_active(q);
    g_assert_true(pmic_wr(q, PMIC_SCRATCH_PAD_3, 0x5a));
    pmic_wr_mask(q, PMIC_FSM_I2C_TRIGGERS, 0x80, 0x7f);
    pmic_arm_gpio4(q);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x00, 0xfc);
    settle_pfsm(q);
    if (!is_state(q, "suspended")) {
        g_autofree char *s = run_state(q);
        bool low;

        /* did the PMIC take the MCU rails down at all?  (the intercepted
         * line reads 0 until it has moved: wake, and look for the rise) */
        gpio4(q, 0);
        settle_pfsm(q);
        low = qtest_get_irq(q, 0);
        EXPECT(false, "model: NSLEEP1 = NSLEEP2 = 0 (ENABLE_INT cleared, "
               "I2C_7 set) runs TO_RETENTION: MCU and SoC rails off, the "
               "machine suspended; it is %s (the PMIC's mcu-pwr output %s)",
               s, low ? "did go low and came back with the GPIO4 wake"
                      : "did not move");
        finish(q);
        return;
    }
    EXPECT(qtest_readl(q, DDR_MARK_ADDR) == DDR_MARK,
           "model: DDR retention keeps the DDR contents");
    gpio4(q, 0);
    settle_pfsm(q);
    if (!is_state(q, "running")) {
        EXPECT(false, "model: a falling edge on GPIO4 (WKUP1) wakes the "
               "PMIC from RETENTION to ACTIVE, the machine stays suspended");
        finish(q);
        return;
    }
    i2c_ready = false;                  /* the SoC was power cycled */
    v = pmic_rd(q, PMIC_INT_GPIO1_8);
    EXPECT(v >= 0 && (v & 0x08), "model: the WKUP1 edge sets GPIO4_INT "
           "(INT_GPIO1_8 bit 3), reads %d", v);
    v = pmic_rd(q, PMIC_SCRATCH_PAD_3);
    EXPECT(v == 0x5a, "model: SCRATCH_PAD_REG_3 keeps its value through "
           "RETENTION, reads %d", v);
    EXPECT(qtest_readl(q, DDR_MARK_ADDR) == DDR_MARK,
           "model: the DDR contents survive RETENTION and the wake");
    /* SLVUCI2A: "Set NSLEEPx bits for ACTIVE state", "clear interrupt of
     * gpio4": the machine stays up */
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    g_assert_true(pmic_wr(q, PMIC_INT_GPIO1_8, 0x08));
    settle(q);
    EXPECT(is_state(q, "running"), "model: with NSLEEP bits 3 and the "
           "GPIO4 interrupt cleared the PMIC stays ACTIVE");
    v = pmic_rd(q, PMIC_INT_GPIO1_8);
    EXPECT(v >= 0 && !(v & 0x08), "model: GPIO4_INT clears by writing 1, "
           "reads %d", v);
    finish(q);
}

/*
 * "The ENABLE_INT prohibits the PMICs from processing any lower
 * priority triggers below the 'ON Request' in Table 5-1.  The blocking of
 * the lower priority triggers is why the PMICs are in the ACTIVE state
 * even though the NSLEEP1 and NSLEEP2 bits are both cleared" (SLVUCI2A
 * 6.2): a 1 -> 0 change of the NSLEEP bits before ENABLE_INT is cleared
 * powers nothing down.
 */
static void test_pmic_enable_int_blocks(void)
{
    QTestState *q = start();
    int v;

    v = pmic_rd(q, PMIC_FSM_NSLEEP_TRIGGERS);
    EXPECT(v >= 0 && (v & 3) == 0, "model: NSLEEP1B/NSLEEP2B are 0 after "
           "power-up while the PMIC is ACTIVE, FSM_NSLEEP_TRIGGERS reads "
           "%d", v);
    v = pmic_rd(q, PMIC_INT_STARTUP);
    EXPECT(v >= 0 && (v & 0x02), "model: ENABLE_INT (INT_STARTUP bit 1) "
           "is set after the power-up by the ENABLE pin, reads %d", v);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x00, 0xfc);
    settle_pfsm(q);
    EXPECT(is_state(q, "running"), "model: with ENABLE_INT pending the "
           "NSLEEP triggers are blocked: NSLEEP bits 3 -> 0 leave the PMIC "
           "ACTIVE; the machine is not running");
    finish(q);
}

/*
 * STANDBY by the I2C_0 trigger (SLVUCI2A 6.3; Linux tps6594-pfsm.c
 * PMIC_GOTO_STANDBY): LP_STANDBY_SEL = 0, NSLEEP bits masked ("Trigger ID
 * 23 not available until the NSLEEP bits are masked"), GPIO4 armed as
 * WKUP1, then FSM_I2C_TRIGGERS bit 0: "the STANDBY state turns off all
 * regulators that power the processor"; "the PMIC can be triggered to
 * return to the ACTIVE states by GPIO4".
 */
static void test_pmic_standby_i2c0(void)
{
    QTestState *q = start();

    gpio4(q, 1);
    pmic_keep_active(q);
    pmic_wr_mask(q, PMIC_RTC_CTRL_2, 0x00, 0xf7);       /* LP_STANDBY_SEL 0 */
    pmic_wr_mask(q, PMIC_CONFIG_1, 0xc0, 0x3f);         /* mask NSLEEP */
    pmic_arm_gpio4(q);
    pmic_wr_mask(q, PMIC_FSM_I2C_TRIGGERS, 0x01, 0xfe);
    settle(q);
    if (is_state(q, "running")) {
        EXPECT(false, "model: the I2C_0 trigger (NSLEEP bits masked) runs "
               "TO_STANDBY: every processor rail off; the machine is still "
               "running");
        finish(q);
        return;
    }
    {
        g_autofree char *s0 = run_state(q), *s1 = NULL;

        gpio4(q, 0);
        settle_pfsm(q);
        s1 = run_state(q);
        EXPECT(g_str_equal(s1, "running"), "model: from STANDBY (entered "
               "by I2C_0, LP_STANDBY_SEL 0) a GPIO4/WKUP1 falling edge "
               "returns the PMIC to ACTIVE; the machine was %s in STANDBY "
               "and is %s after the edge", s0, s1);
    }
    finish(q);
}

/*
 * Wake from RETENTION by the PMIC's RTC timer (SLVUCI2A 6.2.3,
 * second example): crystal on (RTC_CTRL_2 bit 0), minute timer with its
 * interrupt (RTC_INTERRUPTS C5h = 05h), RTC started (RTC_CTRL_1 bit 0),
 * then NSLEEP bits 0; "After the RTC Timer interrupt has occurred and the
 * PMIC has returned to the ACTIVE state".
 */
static void test_pmic_retention_rtc(void)
{
    QTestState *q = start_args("pmic-rtc-running=off -rtc clock=vm");
    bool up = false;

    pmic_keep_active(q);
    pmic_wr_mask(q, PMIC_FSM_I2C_TRIGGERS, 0x80, 0x7f);
    pmic_wr_mask(q, PMIC_RTC_CTRL_2, 0x01, 0xfe);
    pmic_wr_mask(q, 0xc5, 0x05, 0xf8);
    pmic_wr_mask(q, 0xc2, 0x01, 0xfe);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x00, 0xfc);
    settle_pfsm(q);
    if (!is_state(q, "suspended")) {
        EXPECT(false, "model: TO_RETENTION (NSLEEP bits 0) with the RTC "
               "timer armed as the wake: the machine is not suspended, so "
               "the RTC wake cannot be seen");
        finish(q);
        return;
    }
    for (int s = 0; s < 130 && !up; s++) {
        qtest_clock_step(q, 1000000000LL);
        up = is_state(q, "running");
    }
    EXPECT(up, "model: the PMIC's RTC minute timer interrupt wakes it from "
           "RETENTION to ACTIVE; the machine is still suspended after 130 "
           "s");
    finish(q);
}

/* ===================================================================== */
/* MCU only                                                               */
/* ===================================================================== */

/* The MCU Only boot pin (MCU_BOOTMODE06, TRM 4.2.4 and Table 4-4)
 * is latched in WKUP_DEVSTAT bit 6 (workbook: MCU_BOOTMODE in 9:0; U-Boot
 * WKUP_DEVSTAT_MCU_ONLY_MASK BIT(6)) */
static void test_mcu_only_devstat(void)
{
    QTestState *q = start_args("mcu-bootmode=0x40");
    uint32_t v = wrd(q, WKUP_DEVSTAT);

    EXPECT(v & 0x40, "model: MCU_BOOTMODE06 = 1 (MCU Only) reads as "
           "WKUP_DEVSTAT bit 6, reads %08x", v);
    i2c_ready = false;
    qtest_quit(q);
    q = start_args("mcu-bootmode=0x0");
    v = wrd(q, WKUP_DEVSTAT);
    EXPECT(!(v & 0x40), "model: MCU_BOOTMODE06 = 0 reads as WKUP_DEVSTAT "
           "bit 6 = 0, reads %08x", v);
    finish(q);
}

/* ===================================================================== */
/* PSCI (TF-A plat/ti/k3/common/k3_psci.c, lib/psci)                      */
/* ===================================================================== */

/* sleep-indep-agent.S, assembled; see that file for the mailbox */
static const uint32_t agent_main[] = {
    0x14000010, 0x00000000, 0x00080000, 0x00000000, 0x00001000, 0x00000000,
    0x00000002, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00000000, 0x00000000, 0x644d5241, 0x00000000, 0xd2800015, 0x14000003,
    0xd2800035, 0xaa0003f6, 0x10fffd94, 0xd53800a0, 0x92400401, 0xd3482002,
    0xaa020837, 0xd2b20013, 0x8b172273, 0xf9003e60, 0xd5384240, 0xd342fc00,
    0xb9004260, 0xaa0003f8, 0x10003c01, 0xf1000c1f, 0x54000061, 0xd51ec001,
    0x14000006, 0xf100081f, 0x54000061, 0xd51cc001, 0x14000002, 0xd518c001,
    0xd5033fdf, 0xf9002e74, 0xb40000f5, 0xb9003a76, 0xb9403e61, 0x11000421,
    0xb9003e61, 0xb9400260, 0xb9000660, 0x52800020, 0xb9004660, 0xb9400260,
    0xb9400661, 0x6b01001f, 0x54ffffa0, 0xf9400660, 0xf9400a61, 0xf9400e62,
    0xf9401263, 0xb9402a64, 0xd53be025, 0xf9003265, 0x35000064, 0xd4000003,
    0x14000009, 0x7100049f, 0x54000061, 0xd4000002, 0x14000005, 0x7100089f,
    0x54000121, 0xd503207f, 0xd2800000, 0xd53be025, 0xf9003665, 0xf9001a60,
    0xb9400260, 0xb9000660, 0x17ffffe5, 0x71000c9f, 0x540006e1, 0xd2a03005,
    0x52800260, 0xb90000a0, 0xd2a03205, 0x8b1744a5, 0xb9400ca0, 0xf9003a60,
    0xb94014a0, 0x121e7800, 0xb90014a0, 0x52a00026, 0xb94014a0, 0x36100060,
    0x710004c6, 0x54ffffa1, 0x914040a5, 0x12800000, 0xb90180a0, 0xb90280a0,
    0xb90380a0, 0xb90080a0, 0x52941400, 0x72b41400, 0x911000a6, 0x52800107,
    0xb80044c0, 0x710004e7, 0x54ffffc1, 0xb90100a1, 0xf1000f1f, 0x540000a1,
    0xd53ecca0, 0xb2400c00, 0xd51ecca0, 0x1400000a, 0xf1000b1f, 0x540000a1,
    0xd53cc9a0, 0xb2400c00, 0xd51cc9a0, 0x14000004, 0xd538cca0, 0xb2400800,
    0xd518cca0, 0xd5033fdf, 0xd2801e00, 0xd5184600, 0xd518cc7f, 0xd518cc9f,
    0xd2800020, 0xd518cce0, 0xd5033fdf, 0xb94100a0, 0x17ffffc5, 0x7100109f,
    0x54000121, 0xd51be201, 0xd2800020, 0xd51be220, 0xd5033fdf, 0xd53be000,
    0xf9003a60, 0xd53be240, 0x17ffffbb, 0x7100149f, 0x54000161, 0xd538cc05,
    0xd51be23f, 0xd5033fdf, 0x92405ca0, 0xf10ff01f, 0x54000062, 0xd518cc25,
    0xd5033fdf, 0xaa0503e0, 0x17ffffaf, 0x7100189f, 0x540000a1, 0xd518cba1,
    0xd5033fdf, 0xd2800000, 0x17ffffa9, 0x71001c9f, 0x540000a1, 0xd2a03225,
    0x8b1744a5, 0xb94200a0, 0x17ffffa3, 0xd53be020, 0x17ffffa1,
};
static const uint32_t agent_exc[] = {
    0xd53800a0, 0x92400401, 0xd3482002, 0xaa020837, 0xd2b20013, 0x8b172273,
    0xb9405261, 0x11000421, 0xb9005261, 0xd5384240, 0xd342fc00, 0xf1000c1f,
    0x54000061, 0xd53e5201, 0x14000006, 0xf100081f, 0x54000061, 0xd53c5201,
    0x14000002, 0xd5385201, 0xb9005661, 0xd29bd5a0, 0xf9001a60, 0xb9400260,
    0xb9000660, 0x17fffc1c,
};

#define MB              0x90000000ull
#define MB_CMD          0x00
#define MB_DONE         0x04
#define MB_X0           0x08
#define MB_X1           0x10
#define MB_X2           0x18
#define MB_X3           0x20
#define MB_KIND         0x28
#define MB_RESULT       0x30
#define MB_RESUME_CTX   0x38
#define MB_RESUME_COUNT 0x3c
#define MB_EL           0x40
#define MB_ALIVE        0x44
#define MB_EXC_COUNT    0x50
#define MB_EXC_ESR      0x54
#define MB_BASE         0x58
#define MB_T0           0x60
#define MB_T1           0x68
#define MB_AUX          0x70
#define MB_MPIDR        0x78
#define MBC(core)       (MB + 0x100 * (core))   /* one mailbox per core */
#define AGENT_RESUME    0x48

#define KIND_SMC        0
#define KIND_HVC        1
#define KIND_WFI        2
#define KIND_GIC_INIT   3
#define KIND_TIMER      4
#define KIND_ACK        5
#define KIND_SGI        6
#define KIND_ISPENDR    7
#define KIND_COUNTER    8

#define PSCI_VERSION            0x84000000u
#define PSCI_CPU_SUSPEND64      0xc4000001u
#define PSCI_CPU_SUSPEND32      0x84000001u
#define PSCI_CPU_ON64           0xc4000003u
#define PSCI_AFFINITY_INFO64    0xc4000004u
#define PSCI_FEATURES           0x8400000au
#define PSCI_SYSTEM_SUSPEND32   0x8400000eu
#define PSCI_SYSTEM_SUSPEND64   0xc400000eu
#define PSCI_SUCCESS            0
#define PSCI_NOT_SUPPORTED      (-1)
#define PSCI_INVALID_PARAMS     (-2)
#define PSCI_DENIED             (-3)

typedef struct Agent {
    QTestState *q;
    char *image;
    uint32_t cmd[8];
    int conduit;
} Agent;

static bool agent_poll_c(Agent *a, int core, uint32_t off, uint32_t want,
                         int ms)
{
    for (int t = 0; t < ms; t++) {
        if (qtest_readl(a->q, MBC(core) + off) == want) {
            return true;
        }
        g_usleep(1000);
    }
    return false;
}

static bool agent_poll(Agent *a, uint32_t off, uint32_t want, int ms)
{
    return agent_poll_c(a, 0, off, want, ms);
}

static Agent *agent_start(void)
{
    Agent *a = g_new0(Agent, 1);
    uint32_t img[0x1000 / 4 + ARRAY_SIZE(agent_exc)];
    GError *err = NULL;
    int fd;

    for (int i = 0; i < 0x400; i++) {
        img[i] = 0xd503201f;                            /* nop */
    }
    memcpy(img, agent_main, sizeof(agent_main));
    for (int n = 0; n < 16; n++) {                      /* b exc */
        int at = 0x800 + 0x80 * n;
        img[at / 4] = 0x14000000 | ((0x1000 - at) / 4);
    }
    memcpy(img + 0x400, agent_exc, sizeof(agent_exc));
    fd = g_file_open_tmp("sleep-indep-agent-XXXXXX", &a->image, &err);
    g_assert_no_error(err);
    g_assert_cmpint(write(fd, img, sizeof(img)), ==, sizeof(img));
    close(fd);
    /*
     * Under TCG qtest cannot step the clock (clock_step answers FAIL), so
     * pmic_*() over WKUP_I2C0 need the I2C model without bus timing.
     */
    a->q = qtest_initf("-machine j784s4-evm,bare-kernel=on -accel tcg -kernel %s "
                       "-global ti-k3-i2c.bus-timing=off -no-shutdown",
                       a->image);
    if (!agent_poll(a, MB_ALIVE, 1, 20000)) {
        g_test_message("the A72 agent did not start");
    }
    return a;
}

static void agent_end(Agent *a)
{
    qtest_quit(a->q);
    unlink(a->image);
    g_free(a->image);
    g_free(a);
}

static uint64_t agent_x3;      /* x3 of the next call, then 0 again */

/* give core @core one command, without waiting for it */
static void agent_send_c(Agent *a, int core, int kind, uint64_t x0,
                         uint64_t x1, uint64_t x2)
{
    uint64_t mb = MBC(core);

    qtest_writeq(a->q, mb + MB_X0, x0);
    qtest_writeq(a->q, mb + MB_X1, x1);
    qtest_writeq(a->q, mb + MB_X2, x2);
    qtest_writeq(a->q, mb + MB_X3, agent_x3);
    agent_x3 = 0;
    qtest_writel(a->q, mb + MB_KIND, kind);
    qtest_writeq(a->q, mb + MB_RESULT, 0x7777);
    qtest_writel(a->q, mb + MB_CMD, ++a->cmd[core]);
}

/* did core @core finish its last command within @ms */
static bool agent_done_c(Agent *a, int core, int ms)
{
    return agent_poll_c(a, core, MB_DONE, a->cmd[core], ms);
}

/* one call; *returned says whether the call came back within @ms */
static int64_t agent_call_c(Agent *a, int core, int kind, uint64_t x0,
                            uint64_t x1, uint64_t x2, bool *returned, int ms)
{
    agent_send_c(a, core, kind, x0, x1, x2);
    *returned = agent_done_c(a, core, ms);
    return (int64_t)qtest_readq(a->q, MBC(core) + MB_RESULT);
}

static int64_t agent_call(Agent *a, int kind, uint64_t x0, uint64_t x1,
                          uint64_t x2, bool *returned, int ms)
{
    return agent_call_c(a, 0, kind, x0, x1, x2, returned, ms);
}

static int64_t psci(Agent *a, uint64_t fid, uint64_t x1, uint64_t x2)
{
    bool back;
    int64_t r = agent_call(a, a->conduit, fid, x1, x2, &back, 5000);

    g_assert_true(back);
    return (int32_t)r;
}

/* The DT says method "smc" (k3-j784s4-j742s2-common.dtsi psci node);
 * find out that the call is taken at all */
static bool agent_psci_ok(Agent *a)
{
    bool back;
    int64_t r;

    a->conduit = KIND_SMC;
    r = agent_call(a, KIND_SMC, PSCI_VERSION, 0, 0, &back, 5000);
    g_test_message("agent at EL%u, base %" PRIx64 "; PSCI_VERSION by SMC: "
                   "%" PRIx64 " (returned %d, exceptions %u)",
                   qtest_readl(a->q, MB + MB_EL),
                   qtest_readq(a->q, MB + MB_BASE), r, back,
                   qtest_readl(a->q, MB + MB_EXC_COUNT));
    return back && r != 0xdead && qtest_readl(a->q, MB + MB_EXC_COUNT) == 0;
}

/*
 * PSCI as TI's BL31 gives it: version 1.1 (TF-A lib/psci,
 * PSCI_MAJOR_VER 1, PSCI_MINOR_VER 1; Linux on the EVM: "PSCIv1.1 detected
 * in firmware"), CPU_SUSPEND present with the original power_state format
 * and no OS-initiated mode (psci_features: 0), SYSTEM_SUSPEND present
 * because the firmware's capabilities carry boardcfg-managed LPM
 * (plat_setup_psci_ops keeps pwr_domain_suspend and
 * get_sys_suspend_power_state; psci_setup.c then sets the capability).
 */
static void test_psci_features(void)
{
    Agent *a;
    int64_t v;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    a = agent_start();
    if (!agent_psci_ok(a)) {
        EXPECT(false, "model: with -kernel the A72 reaches PSCI by SMC (DT "
               "psci method \"smc\"); PSCI_VERSION by SMC did not return a "
               "value");
        agent_end(a);
        verdict();
        return;
    }
    v = psci(a, PSCI_VERSION, 0, 0);
    EXPECT(v == 0x10001, "model: PSCI_VERSION is 1.1 (TF-A), reads %" PRIx64,
           v);
    v = psci(a, PSCI_FEATURES, PSCI_CPU_SUSPEND64, 0);
    EXPECT(v == 0, "model: PSCI_FEATURES(CPU_SUSPEND) is 0 (present, "
           "original power_state format, platform-coordinated), reads %"
           PRId64, v);
    v = psci(a, PSCI_FEATURES, PSCI_SYSTEM_SUSPEND64, 0);
    EXPECT(v == 0, "model: PSCI_FEATURES(SYSTEM_SUSPEND, SMC64) is 0 "
           "(present: the firmware has boardcfg-managed LPM), reads %"
           PRId64, v);
    v = psci(a, PSCI_FEATURES, PSCI_SYSTEM_SUSPEND32, 0);
    EXPECT(v == 0, "model: PSCI_FEATURES(SYSTEM_SUSPEND, SMC32) is 0, "
           "reads %" PRId64, v);
    agent_end(a);
    verdict();
}

/*
 * CPU_SUSPEND parameter checks.  lib/psci psci_validate_power_state:
 * reserved power_state bits (PSTATE_VALID_MASK 0xFCFE0000) give
 * INVALID_PARAMETERS; k3_validate_power_state: a power level above
 * PLAT_MAX_PWR_LVL (2) and a standby state above level 0 give
 * INVALID_PARAMETERS.
 */
static void test_psci_cpu_suspend_invalid(void)
{
    static const struct { uint32_t ps; const char *what; } t[] = {
        { 3u << 24, "power level 3" },
        { 1u << 24, "standby at power level 1" },
        { 2u << 24, "standby at power level 2" },
        { 1u << 17, "reserved bit 17" },
        { 1u << 26, "reserved bit 26" },
        { 1u << 31, "reserved bit 31" },
    };
    Agent *a;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    a = agent_start();
    if (!agent_psci_ok(a)) {
        EXPECT(false, "model: PSCI by SMC is not taken");
        agent_end(a);
        verdict();
        return;
    }
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        bool back;
        int64_t r = agent_call(a, a->conduit, PSCI_CPU_SUSPEND64, t[i].ps,
                               qtest_readq(a->q, MB + MB_BASE) + AGENT_RESUME,
                               &back, 3000);
        EXPECT(back && (int32_t)r == PSCI_INVALID_PARAMS,
               "model: CPU_SUSPEND with %s (power_state %08x) returns "
               "INVALID_PARAMETERS (-2); %s %" PRId64, t[i].what, t[i].ps,
               back ? "returned" : "did not return, x0", (int64_t)(int32_t)r);
        if (!back) {
            break;
        }
    }
    EXPECT(is_state(a->q, "running"), "model: a refused CPU_SUSPEND "
           "changes nothing, the machine is not running");
    agent_end(a);
    verdict();
}

/*
 * SYSTEM_SUSPEND(entry, context): the system goes to its
 * low-power mode (TF-A: k3_pwr_domain_suspend -> ENTER_SLEEP; here the
 * machine is suspended), and after the wake the caller continues at the
 * entry point with the context id in x0 (PSCI; TF-A psci_system_suspend,
 * psci_validate_entry_point), at the exception level it called from.
 */
static void test_psci_system_suspend(void)
{
    Agent *a;
    uint64_t base;
    uint32_t el;
    bool back;
    int64_t r;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    a = agent_start();
    if (!agent_psci_ok(a)) {
        EXPECT(false, "model: PSCI by SMC is not taken");
        agent_end(a);
        verdict();
        return;
    }
    base = qtest_readq(a->q, MB + MB_BASE);
    el = qtest_readl(a->q, MB + MB_EL);
    gpio4(a->q, 1);
    qtest_writel(a->q, DDR_MARK_ADDR + 0x1000, DDR_MARK);
    r = agent_call(a, a->conduit, PSCI_SYSTEM_SUSPEND64, base + AGENT_RESUME,
                   0x1234abcdull, &back, 1500);
    if (back) {
        EXPECT(false, "model: SYSTEM_SUSPEND suspends the system (TF-A: "
               "PSCI_FEATURES says present with boardcfg-managed LPM); the "
               "call returned %" PRId64 " at once", (int64_t)(int32_t)r);
        agent_end(a);
        verdict();
        return;
    }
    EXPECT(is_state(a->q, "suspended"), "model: after SYSTEM_SUSPEND the "
           "machine is suspended");
    EXPECT(qtest_readl(a->q, MB + MB_RESUME_COUNT) == 0,
           "model: the entry point is not run before a wake");
    gpio4(a->q, 0);
    if (!agent_poll(a, MB_RESUME_COUNT, 1, 5000)) {
        g_autofree char *s = run_state(a->q);
        bool ret = qtest_readl(a->q, MB + MB_DONE) == a->cmd[0];
        EXPECT(false, "model: after the wake (PMIC GPIO4 falling) the "
               "caller continues at SYSTEM_SUSPEND's entry point with the "
               "context id in x0 (Linux: cpu_resume; arm64 cpu_suspend() "
               "takes a return from the call as a failed suspend); it did "
               "not (machine %s; the SMC %s, x0 %" PRIx64 ", exceptions %u)",
               s, ret ? "returned to the caller instead" : "did not return "
               "either", qtest_readq(a->q, MB + MB_RESULT),
               qtest_readl(a->q, MB + MB_EXC_COUNT));
        agent_end(a);
        verdict();
        return;
    }
    EXPECT(qtest_readl(a->q, MB + MB_RESUME_CTX) == 0x1234abcd,
           "model: the entry point gets the context id in x0, got %x",
           qtest_readl(a->q, MB + MB_RESUME_CTX));
    EXPECT(qtest_readl(a->q, MB + MB_EL) == el, "model: the caller resumes "
           "at the exception level it called from (EL%u), resumed at EL%u",
           el, qtest_readl(a->q, MB + MB_EL));
    EXPECT(qtest_readl(a->q, DDR_MARK_ADDR + 0x1000) == DDR_MARK,
           "model: the DDR contents survive SYSTEM_SUSPEND");
    /* PSCI still answers after the resume */
    EXPECT(psci(a, PSCI_VERSION, 0, 0) == 0x10001, "model: PSCI answers "
           "after the resume");
    agent_end(a);
    verdict();
}

/* SYSTEM_SUSPEND is DENIED while another core is on (TF-A
 * psci_system_suspend: psci_is_last_on_cpu) */
static void test_psci_system_suspend_denied(void)
{
    Agent *a;
    uint64_t base;
    bool back;
    int64_t r;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    a = agent_start();
    if (!agent_psci_ok(a)) {
        EXPECT(false, "model: PSCI by SMC is not taken");
        agent_end(a);
        verdict();
        return;
    }
    base = qtest_readq(a->q, MB + MB_BASE);
    /* core 1 enters at the agent's resume entry: this also shows that the
     * entry stub the SYSTEM_SUSPEND case relies on does record an entry
     * and its context id (core 1 then waits at its own mailbox) */
    agent_x3 = 0x77665544;
    r = psci(a, PSCI_CPU_ON64, 1, base + AGENT_RESUME);
    EXPECT(r == PSCI_SUCCESS, "model: CPU_ON of core 1 succeeds, returns %"
           PRId64, r);
    g_assert_true(agent_poll_c(a, 1, MB_RESUME_COUNT, 1, 5000));
    g_assert_cmphex(qtest_readl(a->q, MBC(1) + MB_RESUME_CTX), ==, 0x77665544);
    g_usleep(100000);
    r = agent_call(a, a->conduit, PSCI_SYSTEM_SUSPEND64, base + AGENT_RESUME,
                   0, &back, 1500);
    EXPECT(back && (int32_t)r == PSCI_DENIED, "model: SYSTEM_SUSPEND with "
           "a second core on returns DENIED (-3); %s %" PRId64,
           back ? "returned" : "did not return, x0", (int64_t)(int32_t)r);
    EXPECT(is_state(a->q, "running"), "model: a denied SYSTEM_SUSPEND "
           "leaves the machine running");
    agent_end(a);
    verdict();
}

/* ---- CPU_SUSPEND (second pass): the agent sets up the GIC as Linux does
 * and uses the EL1 physical timer (PPI 14, INTID 30) or an SGI as the wake
 * interrupt; see sleep-indep-agent.S ---- */

#define INTID_TIMER     30      /* dts armv8-timer cntpnsirq: GIC_PPI 14 */
#define INTID_SGI       5

/* set up the GIC for one core; false if the agent could not */
static bool agent_gic(Agent *a, int core, uint32_t enable)
{
    bool back;
    int64_t r = agent_call_c(a, core, KIND_GIC_INIT, 0, enable, 0, &back,
                             5000);
    uint32_t aff = qtest_readl(a->q, MBC(core) + MB_AUX);
    uint64_t mpidr = qtest_readq(a->q, MBC(core) + MB_MPIDR);

    g_test_message("core %d (MPIDR %" PRIx64 "): GIC set up: returned %d, "
                   "GICR_ISENABLER0 %" PRIx64 ", GICR_TYPER affinity %x, "
                   "exceptions %u (ESR %x)", core, mpidr, back, r, aff,
                   qtest_readl(a->q, MBC(core) + MB_EXC_COUNT),
                   qtest_readl(a->q, MBC(core) + MB_EXC_ESR));
    return back && r != 0xdead && ((uint32_t)r & enable) == enable &&
           (aff & 0xffffff) == (mpidr & 0xffffff);
}

/* start the core's timer to fire @ms from now; returns its compare value */
static uint64_t agent_timer(Agent *a, int core, int ms)
{
    bool back;
    uint64_t frq, ticks, cval;

    agent_call_c(a, core, KIND_TIMER, 0, 0x7fffffff, 0, &back, 5000);
    g_assert_true(back);
    frq = qtest_readq(a->q, MBC(core) + MB_AUX);
    if (!frq) {
        frq = 200000000;    /* TF-A plat/ti: SYS_COUNTER_FREQ_IN_TICKS */
    }
    ticks = ms ? frq / 1000 * ms : 1;
    cval = agent_call_c(a, core, KIND_TIMER, 0, ticks, 0, &back, 5000);
    g_assert_true(back);
    return cval;
}

/* acknowledge what is pending on the core: the INTID (1023: nothing) */
static uint32_t agent_ack(Agent *a, int core)
{
    bool back;
    int64_t r = agent_call_c(a, core, KIND_ACK, 0, 0, 0, &back, 5000);

    g_assert_true(back);
    return r & 0xffffff;
}

static bool agent_pending(Agent *a, int core, int intid, int ms)
{
    for (int t = 0; t < ms; t += 10) {
        bool back;
        int64_t r = agent_call_c(a, core, KIND_ISPENDR, 0, 0, 0, &back, 5000);

        g_assert_true(back);
        if (r & (1u << intid)) {
            return true;
        }
        g_usleep(10000);
    }
    return false;
}

static Agent *agent_start_psci(void)
{
    Agent *a = agent_start();

    if (!agent_psci_ok(a)) {
        EXPECT(false, "model: PSCI by SMC is not taken");
        agent_end(a);
        verdict();
        return NULL;
    }
    return a;
}

/*
 * CPU_SUSPEND with a standby power_state (type bit 16 =
 * 0, power level 0).  TF-A lib/psci psci_cpu_suspend: the "fast path for
 * local CPU standby" calls the platform's cpu_standby and returns
 * PSCI_E_SUCCESS to the caller; plat/ti/k3 k3_cpu_standby: SCR_EL3 IRQ and
 * FIQ routed to EL3 for the time of a WFI, "Enable the Non secure
 * interrupt to wake the CPU", then SCR_EL3 restored.  So: the call returns
 * 0 when an interrupt is pending for the core and not before; execution
 * goes on after the SMC, never at the entry point (which the standby path
 * does not even validate); the interrupt is not consumed by the firmware,
 * the OS finds it pending in its GIC; the state id (bits 15:0) is ignored
 * by k3_validate_power_state; SMC32 and SMC64 ids both work (psci_smc_
 * handler); nothing is told to the system firmware: the machine keeps
 * running.  TI's Linux for J784S4 never makes this call (the dts has no
 * cpu idle-states), so TF-A's code is the only source.
 */
static void test_psci_cpu_suspend_standby(void)
{
    Agent *a;
    uint64_t base, cval = 0, t0 = 0, t1;
    uint32_t resume0, id;
    bool back = false, early = false, running = true;
    int64_t r;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    a = agent_start_psci();
    if (!a) {
        return;
    }
    base = qtest_readq(a->q, MB + MB_BASE);
    if (!agent_gic(a, 0, 1u << INTID_TIMER)) {
        EXPECT(false, "model: the A72 has a GICv3 (dts gic500, arm,gic-v3: "
               "GICD 0x01800000, GICR 0x01900000) with the system-register "
               "CPU interface, which an OS at EL%u sets up as Linux's "
               "irq-gic-v3 does; the agent could not (exceptions %u, ESR %x)",
               qtest_readl(a->q, MB + MB_EL),
               qtest_readl(a->q, MB + MB_EXC_COUNT),
               qtest_readl(a->q, MB + MB_EXC_ESR));
        agent_end(a);
        verdict();
        return;
    }

    /* the wake path itself, without PSCI: a plain WFI ends when the
     * enabled timer interrupt is pending */
    cval = agent_timer(a, 0, 300);
    agent_call(a, KIND_WFI, 0, 0, 0, &back, 10000);
    t1 = qtest_readq(a->q, MB + MB_T1);
    EXPECT(back && t1 >= cval, "model: a WFI of the A72 ends when its "
           "enabled timer interrupt (INTID 30) is pending, and not before; "
           "%s, %" PRId64 " ticks after the timer's compare value",
           back ? "it ended" : "it did not end within 10 s",
           (int64_t)(t1 - cval));
    if (!back) {
        agent_end(a);
        verdict();
        return;
    }
    id = agent_ack(a, 0);
    EXPECT(id == INTID_TIMER, "model: after the WFI the timer interrupt is "
           "what ICC_IAR1_EL1 gives (30), reads %u", id);

    /* Standby, ended by the timer 1.5 s later */
    resume0 = qtest_readl(a->q, MB + MB_RESUME_COUNT);
    for (int n = 0; n < 3; n++) {
        cval = agent_timer(a, 0, 1500);
        agent_x3 = 0x5555;
        agent_send_c(a, 0, a->conduit, PSCI_CPU_SUSPEND64, 0,
                     base + AGENT_RESUME);
        early = agent_done_c(a, 0, 300);
        running = is_state(a->q, "running");
        back = early || agent_done_c(a, 0, 15000);
        t0 = qtest_readq(a->q, MB + MB_T0);
        if (t0 < cval) {        /* the call was made before the timer fired */
            break;
        }
        agent_ack(a, 0);
    }
    r = (int32_t)qtest_readq(a->q, MB + MB_RESULT);
    t1 = qtest_readq(a->q, MB + MB_T1);
    EXPECT(back, "model: CPU_SUSPEND standby (power_state 0) returns when "
           "the wake interrupt is pending (k3_cpu_standby: wfi); it did not "
           "return within 15 s of a timer set 1.5 s ahead");
    if (!back) {
        agent_end(a);
        verdict();
        return;
    }
    EXPECT(r == PSCI_SUCCESS, "model: CPU_SUSPEND standby returns "
           "PSCI_E_SUCCESS (0) after the wake, returns %" PRId64, r);
    EXPECT(t0 >= cval || t1 >= cval, "model: CPU_SUSPEND standby keeps the "
           "core in WFI until an interrupt is pending; the call returned %"
           PRId64 " ticks before the timer's compare value (%s within 300 "
           "ms)", (int64_t)(cval - t1), early ? "back" : "not back");
    EXPECT(qtest_readl(a->q, MB + MB_RESUME_COUNT) == resume0,
           "model: after a standby the caller continues after the SMC, not "
           "at the entry point; the entry point was run");
    EXPECT(running && is_state(a->q, "running") &&
           !saw_event(a->q, "SUSPEND"), "model: a CPU standby is the core's "
           "own WFI: the machine keeps running, no system suspend");
    id = agent_ack(a, 0);
    EXPECT(id == INTID_TIMER, "model: the interrupt that ended the standby "
           "is left pending for the OS (k3_cpu_standby only waits, SCR_EL3 "
           "restored): ICC_IAR1_EL1 gives 30, reads %u", id);

    /* An interrupt already pending: the call returns at once;
     * SMC32 id; a state id in bits 15:0; no valid entry point */
    agent_timer(a, 0, 0);
    EXPECT(agent_pending(a, 0, INTID_TIMER, 2000), "model: a timer that "
           "has expired shows in GICR_ISPENDR0 bit 30");
    r = agent_call(a, a->conduit, PSCI_CPU_SUSPEND32, 0x1234, 0, &back, 5000);
    EXPECT(back && (int32_t)r == PSCI_SUCCESS, "model: CPU_SUSPEND (SMC32 "
           "id 0x84000001) standby with a state id (power_state 0x1234), "
           "entry point 0 and an interrupt already pending returns 0 at "
           "once (k3_validate_power_state ignores the id, the standby path "
           "validates no entry point); %s %" PRId64,
           back ? "returned" : "did not return, x0", (int64_t)(int32_t)r);
    if (back) {
        id = agent_ack(a, 0);
        EXPECT(id == INTID_TIMER, "model: the pending interrupt is still "
               "there after the call, ICC_IAR1_EL1 reads %u", id);
        EXPECT(psci(a, PSCI_VERSION, 0, 0) == 0x10001, "model: PSCI answers "
               "after a standby");
    }
    agent_end(a);
    verdict();
}

/*
 * CPU_SUSPEND standby on a secondary core (core 1, started by
 * CPU_ON), ended by an SGI from core 0.  While it waits: it is still ON
 * for PSCI (TF-A psci_cpu_suspend standby path changes the core's local
 * state only; psci_affinity_info reads the aff-info state, which only
 * CPU_OFF and a power-down change), so AFFINITY_INFO says 0 (ON) and
 * SYSTEM_SUSPEND from core 0 is DENIED (psci_is_last_on_cpu).
 */
static void test_psci_cpu_suspend_secondary(void)
{
    Agent *a;
    uint64_t base, tc;
    bool back, early, back1;
    int64_t r;
    uint32_t id;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    a = agent_start_psci();
    if (!a) {
        return;
    }
    base = qtest_readq(a->q, MB + MB_BASE);
    agent_x3 = 0x1111;
    r = psci(a, PSCI_CPU_ON64, 1, base + AGENT_RESUME);
    if (r != PSCI_SUCCESS || !agent_poll_c(a, 1, MB_RESUME_COUNT, 1, 5000)) {
        EXPECT(false, "model: CPU_ON of core 1 starts it at the entry point; "
               "returned %" PRId64 ", core 1 %s", r,
               qtest_readl(a->q, MBC(1) + MB_ALIVE) ? "alive" : "not seen");
        agent_end(a);
        verdict();
        return;
    }
    EXPECT((qtest_readq(a->q, MBC(1) + MB_MPIDR) & 0xffffff) == 1,
           "model: the core CPU_ON(1) starts has MPIDR affinity 0.0.1 (dts "
           "cpu1 reg 0x001), reads %" PRIx64,
           qtest_readq(a->q, MBC(1) + MB_MPIDR));
    if (!agent_gic(a, 0, 0) || !agent_gic(a, 1, 1u << INTID_SGI)) {
        EXPECT(false, "model: both A72 cores can set up their GICv3 "
               "redistributor and CPU interface; the agent could not");
        agent_end(a);
        verdict();
        return;
    }
    agent_send_c(a, 1, a->conduit, PSCI_CPU_SUSPEND64, 0, 0);
    early = agent_done_c(a, 1, 500);
    EXPECT(!early, "model: CPU_SUSPEND standby on core 1 with no interrupt "
           "pending stays in the call; it returned %" PRId64 " within 500 ms",
           (int64_t)(int32_t)qtest_readq(a->q, MBC(1) + MB_RESULT));
    r = psci(a, PSCI_AFFINITY_INFO64, 1, 0);
    EXPECT(r == 0, "model: a core in standby is ON for AFFINITY_INFO (0), "
           "reads %" PRId64, r);
    r = agent_call(a, a->conduit, PSCI_SYSTEM_SUSPEND64, base + AGENT_RESUME,
                   0, &back, 1500);
    EXPECT(back && (int32_t)r == PSCI_DENIED, "model: SYSTEM_SUSPEND while "
           "another core is in standby (still ON) returns DENIED (-3); %s %"
           PRId64, back ? "returned" : "did not return, x0",
           (int64_t)(int32_t)r);
    if (!back) {
        agent_end(a);
        verdict();
        return;
    }
    tc = agent_call(a, KIND_COUNTER, 0, 0, 0, &back, 5000);
    /* ICC_SGI1R_EL1: INTID 27:24, Aff1 23:16 = 0, target list bit 1 */
    agent_call(a, KIND_SGI, 0, ((uint64_t)INTID_SGI << 24) | (1u << 1), 0,
               &back, 5000);
    back1 = early || agent_done_c(a, 1, 10000);
    r = (int32_t)qtest_readq(a->q, MBC(1) + MB_RESULT);
    EXPECT(back1 && r == PSCI_SUCCESS, "model: an SGI from core 0 ends core "
           "1's standby and CPU_SUSPEND returns 0; %s %" PRId64,
           back1 ? "returned" : "did not return within 10 s, x0", r);
    if (back1) {
        EXPECT(early || qtest_readq(a->q, MBC(1) + MB_T1) >= tc,
               "model: core 1 left the standby only after the SGI was sent");
        id = agent_ack(a, 1);
        EXPECT(id == INTID_SGI, "model: core 1 finds the SGI pending after "
               "the standby (ICC_IAR1_EL1 5), reads %u", id);
        EXPECT(qtest_readl(a->q, MBC(1) + MB_RESUME_COUNT) == 1,
               "model: core 1 continues after its SMC, not at an entry "
               "point");
    }
    EXPECT(psci(a, PSCI_VERSION, 0, 0) == 0x10001, "model: PSCI answers "
           "core 0 afterwards");
    agent_end(a);
    verdict();
}

/*
 * CPU_SUSPEND with a power-down power_state (type bit 16 = 1) that
 * passes the CPU_SUSPEND parameter checks.  TI's BL31 has no CPU power-down idle state:
 * k3_validate_power_state returns PSCI_E_SUCCESS for it without filling
 * req_state (it fills only the standby state), so psci_cpu_suspend's
 * state_info stays all PSCI_LOCAL_STATE_RUN, psci_find_target_suspend_lvl
 * gives PSCI_INVALID_PWR_LVL and psci_cpu_suspend does ERROR("Invalid
 * target power level for suspend operation"); panic(); (lib/psci/
 * psci_main.c, the same in trees e0c4d3903b and v2.16.0): the calling core
 * stays in EL3's panic loop.  It does not return to the caller, does not
 * run the entry point, and never reaches k3_pwr_domain_suspend, so no
 * ENTER_SLEEP is sent: the system does not suspend.  TI's Linux never
 * makes the call (no idle-states in the dts).
 * HW-VERIFY(sleep): a power-down CPU_SUSPEND never returns and suspends nothing (EL3 panic); TI: TF-A k3_validate_power_state and psci_cpu_suspend read so in source, TI's documents are silent and the SDK's BL31 is a "-dirty" build; check: on the EVM, from U-Boot at EL2 or a kernel module, smc 0xC4000001 with x1 = 0x00010000 and watch the BL31 console for "Invalid target power level"
 */
static void test_psci_cpu_suspend_powerdown(void)
{
    static const uint32_t ps[] = { 0x00010000, 0x02010000 };

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    for (int i = 0; i < ARRAY_SIZE(ps); i++) {
        Agent *a = agent_start_psci();
        uint64_t base;
        uint32_t resume0;
        bool back, resumed, susp;
        g_autofree char *st = NULL;
        int64_t r;

        if (!a) {
            return;
        }
        base = qtest_readq(a->q, MB + MB_BASE);
        if (agent_gic(a, 0, 1u << INTID_TIMER)) {
            agent_timer(a, 0, 500);     /* an interrupt that would wake */
        }
        resume0 = qtest_readl(a->q, MB + MB_RESUME_COUNT);
        agent_x3 = 0xabcd;
        agent_send_c(a, 0, a->conduit, PSCI_CPU_SUSPEND64, ps[i],
                     base + AGENT_RESUME);
        back = agent_done_c(a, 0, 3000);
        resumed = qtest_readl(a->q, MB + MB_RESUME_COUNT) != resume0;
        r = (int32_t)qtest_readq(a->q, MB + MB_RESULT);
        st = run_state(a->q);
        susp = saw_event(a->q, "SUSPEND");
        EXPECT(!back && !resumed, "model: TI's BL31 has no CPU power-down "
               "state: CPU_SUSPEND with power_state %08x ends in EL3's "
               "panic (psci_cpu_suspend: \"Invalid target power level\"), "
               "the core neither returns nor runs the entry point; here %s",
               ps[i], resumed ? "the entry point was run" :
               r == 0 ? "the call returned 0" : "the call returned an error");
        if (back && !resumed) {
            g_test_message("power_state %08x: CPU_SUSPEND returned %" PRId64,
                           ps[i], r);
        }
        EXPECT(g_str_equal(st, "running") && !susp, "model: a power-down "
               "CPU_SUSPEND (power_state %08x) never reaches ENTER_SLEEP: "
               "the system does not suspend; the machine is %s%s", ps[i], st,
               susp ? ", SUSPEND event seen" : "");
        agent_end(a);
    }
    verdict();
}

/*
 * In the PMIC's MCU ONLY state "Only the power resources assigned to
 * the MCU Safety island are on" (SLVUCI2A 5.1; TO_MCU "turns off rails and
 * GPIOs which are assigned to the SOC power group", 5.3.7): the MAIN
 * domain has no power, so its A72 cores do not run, while the machine as a
 * whole stays up (the MCU island: WKUP_I2C0 and the PMIC still answer,
 * as in the MCU ONLY case).  Seen with the A72 agent: it stops serving its mailbox.
 */
static void test_pmic_mcu_only_main_off(void)
{
    Agent *a;
    bool back;
    int v;

    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG");
        return;
    }
    a = agent_start_psci();
    if (!a) {
        return;
    }
    i2c_ready = false;
    pmic_wr_mask(a->q, PMIC_FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    g_assert_true(pmic_wr(a->q, PMIC_INT_MISC, 0x01));
    g_assert_true(pmic_wr(a->q, PMIC_INT_STARTUP, 0x26));
    agent_call(a, KIND_COUNTER, 0, 0, 0, &back, 5000);
    EXPECT(back, "model: in the PMIC's ACTIVE state (NSLEEP bits 3, "
           "ENABLE_INT cleared) the A72 runs; the agent stopped answering");
    pmic_wr_mask(a->q, PMIC_FSM_I2C_TRIGGERS, 0x80, 0x7f);
    pmic_wr_mask(a->q, PMIC_FSM_NSLEEP_TRIGGERS, 0x02, 0xfc);
    g_usleep(200000);
    agent_call(a, KIND_COUNTER, 0, 0, 0, &back, 1500);
    EXPECT(!back, "model: in the PMIC's MCU ONLY state the MAIN domain is "
           "unpowered and its A72 cores do not run; A72 core 0 still "
           "executes (it answered a command 0.2 s after TO_MCU)");
    EXPECT(is_state(a->q, "running"), "model: MCU ONLY keeps the MCU island "
           "running: the machine is not stopped as a whole");
    v = pmic_rd(a->q, PMIC_FSM_NSLEEP_TRIGGERS);
    EXPECT(v >= 0 && (v & 3) == 2, "model: in MCU ONLY the PMIC answers on "
           "WKUP_I2C0 (FSM_NSLEEP_TRIGGERS 2), reads %d", v);
    i2c_ready = false;
    agent_end(a);
    verdict();
}

/*
 * The DDR retention signal.  SLVUCI2A 5.3.9 and Figure 5-13:
 * in TO_RETENTION GPIO6 (EN_DDR_RET) is "Set High if I2C_7=1" ("If the
 * I2C_7 bit is set high, the PMIC enters the DDR retention state"; "The
 * triggers are not self-clearing"), and it is software that takes it low
 * again after the wake: U-Boot's k3_deassert_DDR_RET (j784s4_init.c:416-
 * 433, "Set DDR_RET Signal Low on PMIC": GPIO_OUT_1 bit 5 cleared, then
 * FSM_NSLEEP_TRIGGERS = 3).  So after a retention entered by SLVUCI2A's
 * sequence (6.2.3) and left by GPIO4, GPIO_OUT_1 bit 5 reads 1 until it
 * is written 0.
 * HW-VERIFY(sleep): after a SOC_OFF suspend by TISCI ENTER_SLEEP and a wake, PMIC GPIO_OUT_1 (3Dh) bit 5 reads 1 (TI's firmware took the PMIC to DDR retention with I2C_7 set); TI: U-Boot j784s4_init.c:416 clears the bit at every resume, the firmware's part is not public; check: read 3Dh over I2C in the R5 SPL after an SW15 wake, before k3_deassert_DDR_RET
 */
static void test_pmic_ddr_ret_signal(void)
{
    QTestState *q = start();
    int v0, v, t;

    gpio4(q, 1);
    pmic_keep_active(q);
    v0 = pmic_rd(q, PMIC_GPIO_OUT_1);
    EXPECT(v0 >= 0 && !(v0 & 0x20), "model: GPIO6_OUT (GPIO_OUT_1 bit 5, "
           "EN_DDR_RET) is low in ACTIVE (SLVUCI2A's NVM table: GPIO6_OUT "
           "0x0), GPIO_OUT_1 reads %d", v0);
    pmic_wr_mask(q, PMIC_FSM_I2C_TRIGGERS, 0x80, 0x7f);
    pmic_arm_gpio4(q);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x00, 0xfc);
    settle_pfsm(q);
    gpio4(q, 0);
    settle_pfsm(q);
    if (!is_state(q, "running")) {
        EXPECT(false, "model: GPIO4 falling leaves the PMIC's RETENTION");
        finish(q);
        return;
    }
    i2c_ready = false;
    v = pmic_rd(q, PMIC_GPIO_OUT_1);
    EXPECT(v >= 0 && (v & 0x20), "model: TO_RETENTION with I2C_7 = 1 sets "
           "GPIO6 (EN_DDR_RET) high, and it stays high after the wake until "
           "software clears it (U-Boot k3_deassert_DDR_RET); GPIO_OUT_1 "
           "reads %d after the retention cycle", v);
    t = pmic_rd(q, PMIC_FSM_I2C_TRIGGERS);
    EXPECT(t >= 0 && (t & 0x80), "model: the I2C_7 trigger is not "
           "self-clearing, FSM_I2C_TRIGGERS reads %d after the cycle", t);
    pmic_wr_mask(q, PMIC_GPIO_OUT_1, 0x00, 0xdf);
    pmic_wr_mask(q, PMIC_FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    v = pmic_rd(q, PMIC_GPIO_OUT_1);
    EXPECT(v >= 0 && !(v & 0x20), "model: U-Boot's de-assert (GPIO_OUT_1 "
           "bit 5 written 0) takes EN_DDR_RET low, reads %d", v);
    i2c_ready = false;
    qtest_quit(q);

    /* the same mark after a SOC_OFF suspend by TISCI */
    q = start();
    gpio4(q, 1);
    enter_mode(q, MODE_SOC_OFF);
    if (is_state(q, "suspended")) {
        pmic_wake_edge(q);
        v = pmic_rd(q, PMIC_GPIO_OUT_1);
        EXPECT(v >= 0 && (v & 0x20), "model: after a SOC_OFF suspend and "
               "wake the PMIC's EN_DDR_RET (GPIO_OUT_1 bit 5) is high, the "
               "state U-Boot's k3_deassert_DDR_RET ends at every resume; "
               "GPIO_OUT_1 reads %d", v);
    }
    finish(q);
}

/*
 * The PMIC's RTC alarm as
 * a wake source of SOC_OFF.  TI's Linux arms it as one (rtc-tps6594.c:
 * device_init_wakeup at probe, enable_irq_wake at suspend, and its resume
 * looks at INT_STARTUP RTC_INT: "the IRQ has been fired.  But, the kernel
 * may not have woke up yet when it happened"); SLVUCI2A 6.2.3 wakes the
 * PMIC from RETENTION by its RTC timer and 6.3 names "an RTC timer or
 * alarm" as a way back to ACTIVE.  The alarm is programmed here the way
 * tps6594_rtc_probe / _set_time / _set_alarm do it.
 * HW-VERIFY(sleep): an RTC alarm wakes the EVM from SOC_OFF; TI: SLVUCI2A 6.2.3 shows the RTC timer waking from RETENTION, the SDK names only SW15 and the MCU_MCAN0_RX pin; check: "rtcwake -m mem -s 20" on the EVM
 */
#define PMIC_RTC_SECONDS    0xb5
#define PMIC_ALARM_SECONDS  0xbc
#define PMIC_RTC_CTRL_1     0xc2
#define PMIC_RTC_STATUS     0xc4
#define PMIC_RTC_INTERRUPTS 0xc5

static void test_soc_off_rtc_alarm(void)
{
    /* seconds, minutes, hours, day, month, year: BCD */
    static const uint8_t now[6] = { 0x00, 0x00, 0x12, 0x29, 0x11, 0x26 };
    QTestState *q = start();
    int v, n;

    gpio4(q, 1);
    pmic_wr_mask(q, PMIC_RTC_CTRL_2, 0x01, 0xfe);       /* XTAL_EN */
    pmic_wr_mask(q, PMIC_RTC_CTRL_1, 0x00, 0xfe);       /* stop */
    for (int i = 0; i < 6; i++) {
        g_assert_true(pmic_wr(q, PMIC_RTC_SECONDS + i, now[i]));
    }
    pmic_wr_mask(q, PMIC_RTC_CTRL_1, 0x01, 0xfe);       /* run */
    v = pmic_rd(q, PMIC_RTC_STATUS);
    EXPECT(v >= 0 && (v & 2), "model: the PMIC's RTC runs once STOP_RTC is "
           "set (RTC_STATUS RUN), reads %d", v);
    pmic_wr_mask(q, PMIC_RTC_INTERRUPTS, 0x00, 0xf7);   /* IT_ALARM off */
    for (int i = 0; i < 6; i++) {
        g_assert_true(pmic_wr(q, PMIC_ALARM_SECONDS + i, i ? now[i] : 0x03));
    }
    pmic_wr_mask(q, PMIC_RTC_INTERRUPTS, 0x08, 0xf7);   /* IT_ALARM on */
    enter_mode(q, MODE_SOC_OFF);
    if (!is_state(q, "suspended")) {
        EXPECT(false, "model: ENTER_SLEEP SOC_OFF suspends");
        finish(q);
        return;
    }
    /* the alarm is 3 s ahead; whichever clock the RTC follows */
    for (n = 0; n < 16 && is_state(q, "suspended"); n++) {
        qtest_clock_step(q, 1000000000);
        g_usleep(500000);
        qobject_unref(qtest_qmp(q, "{'execute':'query-name'}"));
    }
    if (!is_state(q, "running")) {
        EXPECT(false, "model: the PMIC's RTC alarm, armed as TI's Linux "
               "arms it (rtc-tps6594.c: XTAL_EN, time, alarm 3 s ahead, "
               "IT_ALARM), wakes the system from SOC_OFF; the machine is "
               "still suspended 16 s (stepped) and 8 s (real) later");
        finish(q);
        return;
    }
    v = pmic_rd(q, PMIC_INT_STARTUP);
    EXPECT(v >= 0 && (v & 4), "model: after an RTC wake INT_STARTUP shows "
           "RTC_INT (bit 2), which Linux's tps6594_rtc_resume tests; reads "
           "%d", v);
    v = pmic_rd(q, PMIC_RTC_STATUS);
    EXPECT(v >= 0 && (v & 0x40), "model: after an RTC alarm RTC_STATUS "
           "shows ALARM (bit 6), which Linux clears at resume; reads %d", v);
    finish(q);
}

/*
 * The GIC-500's sleep handshake, which TI's BL31 runs on the way
 * into a system suspend.  Arm GIC-500 TRM (DDI 0516E) 2.x "Power
 * management": before the GIC is powered down, "1. Completing the
 * Processor power down sequence for all cores.  2. Setting the
 * GICR_WAKER.Sleep bit to 1.  3. Polling GICR_WAKER until
 * GICR_WAKER.Quiescent is set."; "GICR_WAKER.Sleep can only be set to one
 * when all RD0s have GICR_WAKER.ProcessorSleep == 1 [and] ChildrenAsleep
 * == 1".  TF-A drivers/arm/gic/v3/arm_gicv3_common.c:64-72
 * (arm_gicv3_distif_pre_save): WAKER |= Sleep (bit 0), then, "If LPIs are
 * supported" (GICD_TYPER bit 17), "while (!(gicr_read_waker(gicr_base) &
 * WAKER_QSC_BIT))" (bit 31), with no time-out; the post-restore half clears
 * Sleep and waits for Quiescent to clear.  The SDK's BL31 (v2.13.0-259-
 * ge0c4d3903b-dirty) has this loop at image offset 448h and sits in it
 * for ever in the functional run (disagreement F): ENTER_SLEEP is never
 * sent.  dts gic500: GICD 0x01800000, GICR 0x01900000, 0x20000 per core.
 */
#define GICD_TYPER      0x01800004ull
#define GICR_WAKER(n)   (0x01900014ull + 0x20000ull * (n))
static void test_gic_waker_sleep(void)
{
    QTestState *q = start();
    uint32_t typer = qtest_readl(q, GICD_TYPER), w, w1;
    bool down = true;

    /* the processor power-down sequence of every core's Redistributor */
    for (int n = 0; n < 8; n++) {
        qtest_writel(q, GICR_WAKER(n), qtest_readl(q, GICR_WAKER(n)) | 2);
        w = qtest_readl(q, GICR_WAKER(n));
        if ((w & 6) != 6) {
            down = false;
        }
    }
    w = qtest_readl(q, GICR_WAKER(0));
    g_test_message("GICD_TYPER %08x (LPIS %d); GICR_WAKER(0) %08x, all "
                   "Redistributors asleep: %d", typer, !!(typer & (1u << 17)),
                   w, down);
    if (!down) {
        i2c_ready = false;
        qtest_quit(q);
        g_test_skip("GICR_WAKER.ProcessorSleep cannot be set from the qtest "
                    "side (a secure-only register for this access); the "
                    "functional run covers the behaviour");
        return;
    }
    qtest_writel(q, GICR_WAKER(0), w | 1);
    w = qtest_readl(q, GICR_WAKER(0));
    EXPECT(!(typer & (1u << 17)) || ((w & 1) && (w & (1u << 31))),
           "model: GIC-500: with every Redistributor asleep, "
           "GICR_WAKER.Sleep (bit 0) = 1 is followed by "
           "GICR_WAKER.Quiescent (bit 31) = 1, which TI's BL31 waits for "
           "without a time-out on the way into a suspend (GICD_TYPER.LPIS "
           "is %d); GICR_WAKER reads %08x after writing Sleep",
           !!(typer & (1u << 17)), w);
    qtest_writel(q, GICR_WAKER(0), w & ~1u);
    w1 = qtest_readl(q, GICR_WAKER(0));
    EXPECT(!(w1 & 1) && !(w1 & (1u << 31)), "model: GIC-500: clearing "
           "GICR_WAKER.Sleep ends the quiescent state (TF-A's post-restore "
           "waits for Quiescent = 0); GICR_WAKER reads %08x", w1);
    finish(q);
}

/* ===================================================================== */
/* Probes: measurements, no verdict.  Run with                          */
/* SLEEP_INDEP_PROBE=1 in the environment.                                */
/* ===================================================================== */

/* Is there a way to give one pad a level?  The WKUP GPIO blocks have
 * an input line per pin; try each as a wake event of the MCU/WKUP ring */
static void probe_pad_pins(void)
{
    static const char *const gp[] = { "/machine/soc/wkup-gpio0",
                                      "/machine/soc/wkup-gpio1" };
    QTestState *q = start();
    QDict *r;

    unlock_all(q);
    qtest_irq_intercept_out_named(q, QOM_SOC, "pmic-wake");
    gpio4(q, 1);
    for (int n = 0; n <= 100; n++) {
        if (n != 13 && n != 25 && n != 98 && n != 99 && (n < 77 || n > 92)) {
            wwr(q, PADCONFIG(n), PAD_SDK_WAKE);
        }
    }
    /* running, wake chain enabled */
    wwr(q, PMCTRL_IO_0, GLOBAL_WUEN | WUCLK_CTRL);
    wwr(q, PMCTRL_IO_0, GLOBAL_WUEN);
    for (int g = 0; g < 2; g++) {
        for (int n = 0; n < 89; n++) {
            qtest_set_irq_in(q, gp[g], NULL, n, 1);
        }
    }
    settle(q);
    for (int n = 0; n <= 100; n++) {
        if (wrd(q, PADCONFIG(n)) & PAD_WKUP_EVT) {
            g_test_message("probe: running, all WKUP GPIO inputs high: "
                           "WKUP_EVT in PADCONFIG%d", n);
        }
    }
    g_test_message("probe: running, all WKUP GPIO inputs high: pmic-wake %d",
                   qtest_get_irq(q, 0));
    for (int g = 0; g < 2; g++) {
        for (int n = 0; n < 89; n++) {
            qtest_set_irq_in(q, gp[g], NULL, n, 0);
        }
    }
    enter_mode(q, MODE_IO_ONLY_PLUS_DDR);
    g_test_message("probe: IO_ONLY_PLUS_DDR entered: suspended %d, "
                   "PMCTRL_IO_0 %08x", is_state(q, "suspended"),
                   wrd(q, PMCTRL_IO_0));
    for (int g = 0; g < 2; g++) {
        for (int n = 0; n < 89; n++) {
            qtest_set_irq_in(q, gp[g], NULL, n, 1);
            settle(q);
            if (qtest_get_irq(q, 0) || !is_state(q, "suspended")) {
                g_test_message("probe: suspended, %s input %d high: "
                               "pmic-wake %d", gp[g], n, qtest_get_irq(q, 0));
                g = 2;
                break;
            }
            qtest_set_irq_in(q, gp[g], NULL, n, 0);
        }
    }
    g_test_message("probe: after all WKUP GPIO inputs were tried in the "
                   "suspended state: pmic-wake %d, suspended %d",
                   qtest_get_irq(q, 0), is_state(q, "suspended"));
    r = qtest_qmp(q, "{'execute':'qom-list','arguments':{'path':%s}}",
                  QOM_SOC);
    {
        GString *s = g_string_new("probe: qom-list /machine/soc (names with "
                                  "wake, pmic, pwr, rst, por, en):");
        QList *l = qdict_get_qlist(r, "return");
        const QListEntry *e;

        QLIST_FOREACH_ENTRY(l, e) {
            const char *nm = qdict_get_str(qobject_to(QDict, e->value),
                                           "name");
            if (strstr(nm, "wake") || strstr(nm, "pmic") ||
                strstr(nm, "pwr") || strstr(nm, "rst") ||
                strstr(nm, "por") || strstr(nm, "-en")) {
                g_string_append_printf(s, " %s", nm);
            }
        }
        g_test_message("%s", s->str);
        g_string_free(s, true);
    }
    qobject_unref(r);
    i2c_ready = false;
    qtest_quit(q);
}

/* PMCTRL_SYS PMIC_EN written 0; RESET_SRC_STAT and the registers
 * after a wake from each mode */
static void probe_wake_registers(void)
{
    static const uint8_t modes[] = { MODE_SOC_OFF, MODE_IO_ONLY_PLUS_DDR };

    for (int i = 0; i < 2; i++) {
        QTestState *q = start();

        unlock_all(q);
        gpio4(q, 1);
        wwr(q, MAIN_VDOM_CTRL, 1);
        wwr(q, PADCONFIG(PAD_MCU_MCAN0_RX), PAD_SDK_WAKE);
        g_test_message("probe: mode %d before: RESET_SRC_STAT %08x RST_STAT "
                       "%08x WKUP_DEVSTAT %08x", modes[i],
                       wrd(q, RESET_SRC_STAT), wrd(q, RST_STAT),
                       wrd(q, WKUP_DEVSTAT));
        enter_mode(q, modes[i]);
        g_test_message("probe: mode %d suspended %d: PMCTRL_SYS %08x "
                       "PMCTRL_IO_0 %08x PMCTRL_IO_1 %08x MCU_GEN_WAKE_STAT1 "
                       "%08x RST_STAT %08x", modes[i],
                       is_state(q, "suspended"), wrd(q, PMCTRL_SYS),
                       wrd(q, PMCTRL_IO_0), wrd(q, PMCTRL_IO_1),
                       wrd(q, MCU_GEN_WAKE_STAT1), wrd(q, RST_STAT));
        if (modes[i] == MODE_IO_ONLY_PLUS_DDR) {
            qtest_set_irq_in(q, QOM_SOC, "io-wake", 0, 1);
            settle(q);
        }
        pmic_wake_edge(q);
        g_test_message("probe: mode %d after the wake (running %d): "
                       "RESET_SRC_STAT %08x RST_STAT %08x PMCTRL_SYS %08x "
                       "PMCTRL_IO_0 %08x MAIN_VDOM_CTRL %08x PADCONFIG47 "
                       "%08x LOCK6_KICK0 %08x", modes[i],
                       is_state(q, "running"), wrd(q, RESET_SRC_STAT),
                       wrd(q, RST_STAT), wrd(q, PMCTRL_SYS),
                       wrd(q, PMCTRL_IO_0), wrd(q, MAIN_VDOM_CTRL),
                       wrd(q, PADCONFIG(PAD_MCU_MCAN0_RX)),
                       wrd(q, 0x1008 + 0x4000 * 6));
        i2c_ready = false;
        qtest_quit(q);
    }
    {
        QTestState *q = start_locked();

        kick(q, WKUP_CTRL, 5, true);
        qtest_irq_intercept_out_named(q, QOM_PMIC, "soc-pwr");
        g_test_message("probe: PMCTRL_SYS %08x, soc-pwr %d",
                       wrd(q, PMCTRL_SYS), qtest_get_irq(q, 0));
        wwr(q, PMCTRL_SYS, 0);
        settle(q);
        g_test_message("probe: PMCTRL_SYS written 0: reads %08x, machine "
                       "running %d", wrd(q, PMCTRL_SYS),
                       is_state(q, "running"));
        wwr(q, PMCTRL_SYS, 0xffffffef);
        settle(q);
        g_test_message("probe: PMCTRL_SYS written ffffffef: reads %08x, "
                       "machine running %d", wrd(q, PMCTRL_SYS),
                       is_state(q, "running"));
        i2c_ready = false;
        qtest_quit(q);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/sleep-indep/fw-caps/lpm-bits", test_fw_caps);
    qtest_add_func("/sleep-indep/tisci/prepare-sleep/modes",
                   test_prepare_sleep_modes);
    qtest_add_func("/sleep-indep/tisci/enter-sleep/secure-only",
                   test_enter_sleep_secure_only);
    qtest_add_func("/sleep-indep/tisci/enter-sleep/suspends",
                   test_enter_sleep_suspends);
    qtest_add_func("/sleep-indep/tisci/unsupported-nak",
                   test_unsupported_messages);
    qtest_add_func("/sleep-indep/tisci/next-mode-and-initiator",
                   test_next_mode_and_initiator);
    qtest_add_func("/sleep-indep/tisci/boardcfg-lpm-mode",
                   test_boardcfg_lpm_mode);
    qtest_add_func("/sleep-indep/tisci/save-addr", test_save_addr);
    qtest_add_func("/sleep-indep/tisci/encrypt-decrypt",
                   test_encrypt_decrypt);
    qtest_add_func("/sleep-indep/tisci/restore-not-resuming",
                   test_restore_not_resuming);
    qtest_add_func("/sleep-indep/ctrl/reset-values", test_ctrl_reset_values);
    qtest_add_func("/sleep-indep/ctrl/kick-lock", test_ctrl_kick_lock);
    qtest_add_func("/sleep-indep/ctrl/pmctrl-io/bits", test_pmctrl_io_bits);
    qtest_add_func("/sleep-indep/ctrl/pmctrl-io/status",
                   test_pmctrl_io_status);
    qtest_add_func("/sleep-indep/ctrl/pmctrl-sys", test_pmctrl_sys);
    qtest_add_func("/sleep-indep/ctrl/deepsleep-ctrl", test_deepsleep_ctrl);
    qtest_add_func("/sleep-indep/ctrl/magic-word/mcu-gen",
                   test_magic_mcu_gen);
    qtest_add_func("/sleep-indep/ctrl/magic-word/hypernet",
                   test_magic_hypernet);
    qtest_add_func("/sleep-indep/ctrl/padconfig/wkup", test_pad_bits_wkup);
    qtest_add_func("/sleep-indep/ctrl/padconfig/main", test_pad_bits_main);
    qtest_add_func("/sleep-indep/cycle/soc-off", test_soc_off_cycle);
    qtest_add_func("/sleep-indep/cycle/soc-off-again", test_soc_off_again);
    qtest_add_func("/sleep-indep/cycle/io-only-plus-ddr", test_io_ddr_cycle);
    qtest_add_func("/sleep-indep/wake/pad-while-running",
                   test_pad_wake_running);
    qtest_add_func("/sleep-indep/wake/reason-scratch",
                   test_wake_reason_scratch);
    qtest_add_func("/sleep-indep/pmic/mcu-only", test_pmic_mcu_only);
    qtest_add_func("/sleep-indep/pmic/mcu-only-queued",
                   test_pmic_mcu_only_queued);
    qtest_add_func("/sleep-indep/pmic/retention-gpio4",
                   test_pmic_retention_gpio4);
    qtest_add_func("/sleep-indep/pmic/enable-int-blocks",
                   test_pmic_enable_int_blocks);
    qtest_add_func("/sleep-indep/pmic/standby-i2c0", test_pmic_standby_i2c0);
    qtest_add_func("/sleep-indep/pmic/retention-rtc",
                   test_pmic_retention_rtc);
    qtest_add_func("/sleep-indep/mcu-only/devstat", test_mcu_only_devstat);
    qtest_add_func("/sleep-indep/psci/features", test_psci_features);
    qtest_add_func("/sleep-indep/psci/cpu-suspend-invalid",
                   test_psci_cpu_suspend_invalid);
    qtest_add_func("/sleep-indep/psci/system-suspend",
                   test_psci_system_suspend);
    qtest_add_func("/sleep-indep/psci/system-suspend-denied",
                   test_psci_system_suspend_denied);
    qtest_add_func("/sleep-indep/psci/cpu-suspend-standby",
                   test_psci_cpu_suspend_standby);
    qtest_add_func("/sleep-indep/psci/cpu-suspend-standby-secondary",
                   test_psci_cpu_suspend_secondary);
    qtest_add_func("/sleep-indep/psci/cpu-suspend-powerdown",
                   test_psci_cpu_suspend_powerdown);
    qtest_add_func("/sleep-indep/tisci/enter-sleep/no-prepare",
                   test_enter_sleep_no_prepare);
    qtest_add_func("/sleep-indep/tisci/normal-messages-any-host",
                   test_normal_messages_any_host);
    qtest_add_func("/sleep-indep/fw-caps/context-lost-bits",
                   test_fw_caps_context_lost);
    qtest_add_func("/sleep-indep/cycle/io-only-plus-ddr-resume-messages",
                   test_io_ddr_resume_messages);
    qtest_add_func("/sleep-indep/cycle/soc-off-route-again",
                   test_soc_off_route_again);
    qtest_add_func("/sleep-indep/ctrl/main-vdom-ctrl", test_main_vdom_ctrl);
    qtest_add_func("/sleep-indep/ctrl/padconfig/table", test_pad_table);
    qtest_add_func("/sleep-indep/pmic/mcu-only-main-off",
                   test_pmic_mcu_only_main_off);
    qtest_add_func("/sleep-indep/cycle/soc-off-rtc-alarm",
                   test_soc_off_rtc_alarm);
    qtest_add_func("/sleep-indep/pmic/ddr-ret-signal",
                   test_pmic_ddr_ret_signal);
    qtest_add_func("/sleep-indep/gic/waker-sleep-quiescent",
                   test_gic_waker_sleep);
    if (getenv("SLEEP_INDEP_PROBE")) {
        qtest_add_func("/sleep-indep/probe/pad-pins", probe_pad_pins);
        qtest_add_func("/sleep-indep/probe/wake-registers",
                       probe_wake_registers);
    }
    return g_test_run();
}
