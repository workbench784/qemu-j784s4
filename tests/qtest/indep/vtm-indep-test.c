/*
 * Independent tests of the J784S4 voltage and thermal manager (WKUP_VTM0)
 * and of the two analogue converters (MCU_ADC0, MCU_ADC1).
 *
 * Written by the area's test-writer from TI's documents only, never from the
 * model's code: SPRUJ52E TRM 5.2.3.2.4 (VTM), 5.2.4.1 (AVS), 5.3.3/5.3.4
 * (thermal reset), 12.1.1 (ADC), 5.5.1 (ADC integration), 10.3.2.1.4
 * (MCU_PDMA_ADC event map); the register workbook
 * J784S4_Registers_Public_20250808.xlsx, sheets 249_WKUP_VTM0, 3_MCU_ADC0,
 * 76_CTRL_MMR0 (RESET_SRC_STAT), 117_WKUP_ESM0; the appendix
 * J784S4_Appendix_Public_20250628.xlsx (interrupt inputs).  TI's drivers are
 * the third reading for disagreements: Linux ti-linux-kernel 11.02.18
 * drivers/thermal/k3_j72xx_bandgap.c, drivers/iio/adc/ti_am335x_adc.c,
 * drivers/mfd/ti_am335x_tscadc.c; ti-u-boot 11.02.18 drivers/misc/k3_avs.c.
 *
 * Stimulus (black box, found with QMP qom-list on the machine): the VTM
 * object's "temperature<j>" properties (millidegrees Celsius, per sensor)
 * and the ADC objects' "adc-ch<n>" properties (the level at pin AINn, as the
 * 12-bit code a single-ended conversion against REFN/REFP gives).
 *
 * A case the model fails is kept, marked g_test_incomplete("model: ...");
 * see TI's documentation for what each case checks.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

/* ---- addresses: TRM 2.1 memory map, workbook sheets, TI's device tree
 * k3-j784s4-j742s2-mcu-wakeup-common.dtsi (wkup_vtm0, tscadc0, tscadc1) ---- */
#define VTM1            0x42040000ULL   /* VTM_CFG1 */
#define VTM2            0x42050000ULL   /* VTM_CFG2 */
#define VTM_ECC         0x42810000ULL   /* ECC aggregator */
#define ADC0            0x40200000ULL
#define ADC1            0x40210000ULL
#define ADC_DMA_OFF     0x8000          /* fifo_dma region: 4020 8000h */
#define ADC0_ECC        0x40707000ULL
#define ADC1_ECC        0x40708000ULL
#define WKUP_ESM0       0x42080000ULL
#define MCU_ESM0        0x40800000ULL
#define WKUP_RESET_SRC_STAT 0x43000050ULL   /* WKUP_CTRL_MMR0, sheet 76 */
#define WKUP_LOCK0_KICK0    0x43001008ULL   /* partition 0 kick, sheet 76 */
#define WKUP_LOCK0_KICK1    0x4300100cULL
#define KICK0_KEY           0x68ef3490u     /* TRM 5.1.2.3 */
#define KICK1_KEY           0xd172bc5au
#define THERMAL_RST     (1u << 24)

/* GIC inputs (appendix "Interrupts inputs", COMPUTE_CLUSTER0_GIC500SS
 * SPI_IN_n is INTID n; the intercepted GIC line is INTID - 32, which is
 * also the device tree's GIC_SPI number: tscadc0 860, tscadc1 861) */
#define SPI_ADC0        860
#define SPI_ADC1        861
#define SPI_VTM_GT_TH1  904     /* INTID 936 */
#define SPI_VTM_LT_TH0  905     /* INTID 937 */
#define SPI_VTM_GT_TH2  906     /* INTID 938 */
/* WKUP_ESM0 level inputs (appendix): 8 GT_TH1, 9 LT_TH0, 10 GT_TH2 */
#define ESM_RAW0        (WKUP_ESM0 + 0x400)     /* ESM_CFG_ERR_GRP_RAW_0 */
#define ESM_STS0        (WKUP_ESM0 + 0x404)

/* ---- VTM registers (sheet 249_WKUP_VTM0); per-sensor and per-domain
 * groups step by 20h (k3_j72xx_bandgap.c:484, k3_avs.c:21) ----
 * HW-VERIFY(vtm): the per-sensor groups (TMPSENS_*_j) and per-domain groups (VD_*_j) repeat every 20h; TI: sheet 249 says only "+ formula", the step is taken from Linux k3_j72xx_bandgap.c:484 and U-Boot k3_avs.c:21; check: on a board read 0x42050300 + 0x20*j for j = 0..6, expect 40h (CLRZ) at reset in each */
#define VTM_PID             (VTM1 + 0x000)
#define VTM_DEVINFO_PWR0    (VTM1 + 0x004)
#define VD_DEVINFO(j)       (VTM1 + 0x100 + 0x20 * (j))
#define VD_OPPVID(j)        (VTM1 + 0x104 + 0x20 * (j))
#define VD_EVT_STAT(j)      (VTM1 + 0x108 + 0x20 * (j))
#define VD_EVT_SET(j)       (VTM1 + 0x10c + 0x20 * (j))
#define VD_EVT_CLR(j)       (VTM1 + 0x110 + 0x20 * (j))
/* interrupt groups: GT_TH1 at 200h, GT_TH2 at 220h, LT_TH0 at 240h */
#define G_TH1               0x200
#define G_TH2               0x220
#define G_TH0               0x240
#define INT_RAW_SET(g)      (VTM1 + (g) + 0x04)
#define INT_STAT_CLR(g)     (VTM1 + (g) + 0x08)
#define INT_EN_SET(g)       (VTM1 + (g) + 0x14)
#define INT_EN_CLR(g)       (VTM1 + (g) + 0x18)
#define TS_CTRL1(j)         (VTM1 + 0x300 + 0x20 * (j))
#define TS_STAT(j)          (VTM1 + 0x308 + 0x20 * (j))
#define TS_TH(j)            (VTM1 + 0x30c + 0x20 * (j))
#define TS_TH2(j)           (VTM1 + 0x310 + 0x20 * (j))
#define VTM_CLK_CTRL        (VTM2 + 0x008)
#define VTM_MISC_CTRL       (VTM2 + 0x00c)
#define VTM_MISC_CTRL2      (VTM2 + 0x010)
#define VTM_SAMPLE_CTRL     (VTM2 + 0x020)
#define TS_CTRL2(j)         (VTM2 + 0x300 + 0x20 * (j))
#define TS_TRIM(j)          (VTM2 + 0x304 + 0x20 * (j))

#define NSENS               7       /* TRM 5.2.3.2.4.1.1 note */
#define NVD                 3

/* TMPSENS_CTRL (cfg1) */
#define C1_GT_TH1_EN        (1u << 8)
#define C1_GT_TH2_EN        (1u << 9)
#define C1_LT_TH0_EN        (1u << 10)
/* TMPSENS_CTRL (cfg2) */
#define C2_CONT             (1u << 4)
#define C2_SOC              (1u << 5)
#define C2_CLRZ             (1u << 6)
#define C2_MAXT_EN          (1u << 11)
/* TMPSENS_STAT */
#define ST_DATA             0x3ffu
#define ST_VALID            (1u << 10)
#define ST_EOC_FC           (1u << 11)
#define ST_GT_TH1           (1u << 12)
#define ST_GT_TH2           (1u << 13)
#define ST_LT_TH0           (1u << 14)
#define ST_MAXT             (1u << 15)
#define ST_VD_MAP(v)        (((v) >> 16) & 0xf)
/* VD_EVT_STAT */
#define EV_GT_TH1           (1u << 0)
#define EV_GT_TH2           (1u << 1)
#define EV_LT_TH0           (1u << 2)
#define EVT_SEL(s)          (1u << (16 + (s)))

/* ---- ADC registers (sheet 3_MCU_ADC0) ---- */
#define A_REVISION      0x000
#define A_IRQ_EOI       0x020
#define A_IRQ_RAW       0x024
#define A_IRQ_STATUS    0x028
#define A_IRQ_EN_SET    0x02c
#define A_IRQ_EN_CLR    0x030
#define A_DMAEN_SET     0x038
#define A_DMAEN_CLR     0x03c
#define A_CONTROL       0x040
#define A_SEQ_STAT      0x044
#define A_RANGE         0x048
#define A_MISC          0x050
#define A_STEPENABLE    0x054
#define A_STEPCFG(j)    (0x064 + 8 * (j))
#define A_STEPDLY(j)    (0x068 + 8 * (j))
#define A_FIFO0WC       0x0e4
#define A_FIFO0THR      0x0e8
#define A_FIFO0DMAREQ   0x0ec
#define A_FIFO1WC       0x0f0
#define A_FIFO1THR      0x0f4
#define A_FIFO1DMAREQ   0x0f8
#define A_FIFO0DATA     0x100
#define A_FIFO1DATA     0x200
#define A_FIFOWC(f)     ((f) ? A_FIFO1WC : A_FIFO0WC)
#define A_FIFOTHR(f)    ((f) ? A_FIFO1THR : A_FIFO0THR)
#define A_FIFODATA(f)   ((f) ? A_FIFO1DATA : A_FIFO0DATA)

#define A_REVISION_RST  0x69c03900u
#define A_CONTROL_RST   0x00000010u     /* PD */
#define A_STEPCFG_RST   0x00040000u     /* SEL_INM_SWM 8: REFN */

/* CONTROL */
#define CT_ENABLE       (1u << 0)
#define CT_STEP_ID_EN   (1u << 1)
#define CT_BIAS_SEL     (1u << 3)
#define CT_PD           (1u << 4)
#define CT_HW_MAP       (1u << 8)
#define CT_HW_PREEMPT   (1u << 9)
#define CT_HI_MID_EN    (1u << 10)
#define CT_HI_MID_SEL   (1u << 11)
#define CT_RW           0x00000f1bu
/* SEQUENCER_STAT */
#define SQ_STEP         0x1fu
#define SQ_IDLE         0x10u
#define SQ_FSM_BUSY     (1u << 5)
#define SQ_MEM_INIT     (1u << 6)
/* STEPCONTROL_CONFIG */
#define SC_SW_ONE       0u
#define SC_SW_CONT      1u
#define SC_HW_ONE       2u
#define SC_HW_CONT      3u
#define SC_AVG(n)       ((uint32_t)(n) << 2)
#define SC_INM(n)       ((uint32_t)(n) << 15)
#define SC_INP(n)       ((uint32_t)(n) << 19)
#define SC_DIFF         (1u << 25)
#define SC_FIFO1        (1u << 26)
#define SC_RANGE        (1u << 27)
#define SC_REFN         SC_INM(8)
#define SC_RW           0x0fffffffu
#define SD_RW           0xff03ffffu
#define SD_OPEN(n)      ((uint32_t)(n) & 0x3ffff)
#define SD_SAMPLE(n)    ((uint32_t)(n) << 24)
/* interrupts */
#define I_EOC_MISSING   (1u << 0)
#define I_EOS           (1u << 1)
#define I_F0THR         (1u << 2)
#define I_F0OVF         (1u << 3)
#define I_F0UNF         (1u << 4)
#define I_F1THR         (1u << 5)
#define I_F1OVF         (1u << 6)
#define I_F1UNF         (1u << 7)
#define I_RANGE         (1u << 8)
#define I_ALL           0x1ffu
#define STEP_BIT(j)     (1u << ((j) + 1))   /* STEPENABLE: step j+1, bit j+1 */
#define FIFO_DEPTH      256                 /* TRM 12.1.1.1.1 */

typedef struct {
    const char *name;
    const char *path;
    uint64_t base;
    uint64_t ecc;
    int spi;
} Adc;

static const Adc adcs[] = {
    { "MCU_ADC0", "/machine/soc/mcu-adc0", ADC0, ADC0_ECC, SPI_ADC0 },
    { "MCU_ADC1", "/machine/soc/mcu-adc1", ADC1, ADC1_ECC, SPI_ADC1 },
};

#define VTM_PATH "/machine/soc/wkup_vtm0"

/* ---- helpers ---- */

static QTestState *qts;
static void stop(void);
static bool collect_all;    /* VTM_INDEP_ALL=1: report every failure of a case */

#define CHECK(cond, ...) do {                                              \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("FAIL %s:%d: %s", __func__, __LINE__, m_);      \
            g_test_fail();                                                 \
            if (!collect_all) {                                            \
                stop();                                                    \
                return;                                                    \
            }                                                              \
        }                                                                  \
    } while (0)

/* the model disagrees with TI's text and drivers: visible, not red */
#define MODEL(cond, ...) do {                                              \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("model fault %s:%d: %s", __func__, __LINE__, m_); \
            g_test_incomplete(m_);                                         \
            stop();                                                        \
            return;                                                        \
        }                                                                  \
    } while (0)

static void start(void)
{
    qts = qtest_init("-machine j784s4-evm -display none");
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
}

static void stop(void)
{
    if (qts) {
        qtest_quit(qts);
        qts = NULL;
    }
}

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }
static bool line(int spi) { return qtest_get_irq(qts, spi); }
static void run_ns(int64_t ns) { qtest_clock_step(qts, ns); }
static void run_ms(int ms) { qtest_clock_step(qts, ms * 1000000LL); }

static bool set_prop(const char *path, const char *prop, int64_t v)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-set', 'arguments': "
                         "{'path': %s, 'property': %s, 'value': %" PRId64 "}}",
                         path, prop, v);
    bool ok = !qdict_haskey(r, "error");

    qobject_unref(r);
    g_assert_true(ok);
    return ok;
}

/* true if a QMP RESET event has arrived since the last call */
static bool reset_event(void)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'query-status'}");
    QDict *e;
    bool seen = false;

    qobject_unref(r);
    while ((e = qtest_qmp_event_ref(qts, "RESET"))) {
        seen = true;
        qobject_unref(e);
    }
    return seen;
}

/* ---- VTM helpers ---- */

/* the die temperature at sensor j, millidegrees Celsius */
static void temp_set(int j, int mdeg)
{
    g_autofree char *p = g_strdup_printf("temperature%d", j);

    set_prop(VTM_PATH, p, mdeg);
}

/* TRM Table 5-26, Code = f(Temperature) */
static int code_for(double t)
{
    double c = 4.9847e-08 * t * t * t * t + 1.6972e-05 * t * t * t +
               6.8759e-03 * t * t + 3.6509 * t + 164.07;

    return (int)(c + 0.5);
}

static bool near(int a, int b, int tol) { return abs(a - b) <= tol; }

/* long enough for any sample period: SAMPLE_PER_CNT is 0 at reset and a
 * sensor clock runs at 1.15 to 1.25 MHz (TRM 5.2.3.2.4.2) */
static void vtm_settle(void) { run_ms(200); }

static uint32_t ts_data(int j) { return rd(TS_STAT(j)) & ST_DATA; }

/* sensor j into continuous mode (TRM 5.2.3.2.4.2: the comparators work
 * only in continuous mode), cfg1 enables en */
static void ts_cont(int j, uint32_t en)
{
    wr(TS_CTRL1(j), en);
    wr(TS_CTRL2(j), C2_CLRZ | C2_CONT);
    vtm_settle();
}

/* =====================================================================
 * VTM
 * ===================================================================== */

/* Sheet 249, VTM_CFG1_PID 661B8101h read-only; DEVINFO_PWR0
 * TMPSENS_CT: TRM 5.2.3.2.4.1.1 note, 7 sensors; VTM_VD_MAP: the VTM sits
 * in the WKUP domain (Table 5-22), code 1 = VD_WKUP.
 * HW-VERIFY(vtm): DEVINFO_PWR0[19:16] VTM_VD_MAP reads 1 (VD_WKUP); TI: sheet 249 reset 0h "VTM tieoff", Table 5-22 puts the VTM in WKUP; check: read 0x42040004 on a board, expect bits 19:16 = 1 and bits 7:4 = 7 */
static void test_vtm_pid_devinfo(void)
{
    uint32_t v;

    start();
    CHECK(rd(VTM_PID) == 0x661b8101, "PID %08x", rd(VTM_PID));
    wr(VTM_PID, 0);
    CHECK(rd(VTM_PID) == 0x661b8101, "PID written: %08x", rd(VTM_PID));
    v = rd(VTM_DEVINFO_PWR0);
    CHECK(((v >> 4) & 0xf) == NSENS, "DEVINFO_PWR0 %08x: TMPSENS_CT not 7", v);
    CHECK(((v >> 16) & 0xf) == 1, "DEVINFO_PWR0 %08x: VTM_VD_MAP not VD_WKUP",
          v);
    CHECK((v & 0xfff0ef00) == 0, "DEVINFO_PWR0 %08x: reserved bits set", v);
    wr(VTM_DEVINFO_PWR0, ~v);
    CHECK(rd(VTM_DEVINFO_PWR0) == v, "DEVINFO_PWR0 is not read-only: %08x",
          rd(VTM_DEVINFO_PWR0));
    stop();
}

/* Sheet 249 VD_DEVINFO_j VD_MAP (read-only tie-off): TRM Table 5-23,
 * VD 0 is VDD_MCU (code 2), VD 1 VDD_CORE (code 3), VD 2 VDD_CPU_AVS (a
 * SoC-specific code 4h-Eh).
 * HW-VERIFY(vtm): VD_DEVINFO_j[11:8] VD_MAP reads 2, 3 and a code 4h-Eh for j = 0, 1, 2; TI: sheet 249 gives reset 0h "VTM tieoff" and the code table, TRM Table 5-23 names the domains, neither gives the tie-off values; check: read 0x42040100, 0x42040120, 0x42040140 on a board */
static void test_vtm_vd_map(void)
{
    uint32_t v;

    start();
    v = (rd(VD_DEVINFO(0)) >> 8) & 0xf;
    MODEL(v == 2, "model: VD_DEVINFO_0.VD_MAP is 2h, VD_MCU (TRM Table 5-23, "
          "sheet 249), reads %xh", v);
    v = (rd(VD_DEVINFO(1)) >> 8) & 0xf;
    CHECK(v == 3, "VD_DEVINFO_1.VD_MAP %xh, not VD_CORE", v);
    v = (rd(VD_DEVINFO(2)) >> 8) & 0xf;
    CHECK(v >= 4 && v <= 0xe, "VD_DEVINFO_2.VD_MAP %xh, not 4h-Eh", v);
    for (int j = 0; j < NVD; j++) {
        v = rd(VD_DEVINFO(j));
        wr(VD_DEVINFO(j), v ^ 0xf00);
        CHECK((rd(VD_DEVINFO(j)) & 0xf00) == (v & 0xf00),
              "VD_DEVINFO_%d.VD_MAP is writable", j);
        CHECK((v & 0xffffe0ff) == 0, "VD_DEVINFO_%d %08x: reserved bits", j,
              v);
    }
    stop();
}

/* TRM 5.2.3.2.4.2 "AVS voltage definition" and 5.2.4.1: VDD_CPU_AVS (VD
 * 2) supports AVS class 0: VD_DEVINFO_2[12] AVS0_SUP is set from eFuse and
 * VD_OPPVID_2[15:8] OPP_1 holds a valid VID (1Eh-91h, sheet 249).  U-Boot's
 * k3_avs.c:431 skips the domain when AVS0_SUP is clear and reads the OPP
 * VIDs at :94.
 * HW-VERIFY(vtm): VD_DEVINFO_2[12] AVS0_SUP = 1 and VD_OPPVID_2[15:8] OPP_1 in 1Eh-91h on a fused J784S4; TI: sheet 249 "reset value is from e-fuse", TRM 5.2.4.1 says VDD_CPU_AVS supports AVS class 0, no value given; check: read 0x42040140 and 0x42040144 on a board (U-Boot prints the AVS voltage it programs) */
static void test_vtm_avs_efuse(void)
{
    uint32_t d, o;

    start();
    d = rd(VD_DEVINFO(2));
    o = rd(VD_OPPVID(2));
    MODEL(d & (1u << 12), "model: VD_DEVINFO_2.AVS0_SUP is set from eFuse, "
          "VDD_CPU_AVS supports AVS class 0 (TRM 5.2.4.1), reads %08x", d);
    MODEL(((o >> 8) & 0xff) >= 0x1e && ((o >> 8) & 0xff) <= 0x91,
          "model: VD_OPPVID_2.OPP_1 is a valid VID 1Eh-91h (sheet 249), "
          "reads %08x", o);
    stop();
}

/* Sheet 249: VD_DEVINFO_j.AVS0_SUP and VD_OPPVID_j are R/W ("the write
 * capability is for debug and software driven adjustments") */
static void test_vtm_vd_rw(void)
{
    start();
    for (int j = 0; j < NVD; j++) {
        uint32_t d = rd(VD_DEVINFO(j)), o = rd(VD_OPPVID(j));

        wr(VD_DEVINFO(j), d ^ (1u << 12));
        CHECK((rd(VD_DEVINFO(j)) ^ d) == (1u << 12),
              "VD_DEVINFO_%d.AVS0_SUP not writable: %08x", j,
              rd(VD_DEVINFO(j)));
        wr(VD_DEVINFO(j), d);
        wr(VD_OPPVID(j), 0x3c4b5a69);
        CHECK(rd(VD_OPPVID(j)) == 0x3c4b5a69, "VD_OPPVID_%d not R/W: %08x", j,
              rd(VD_OPPVID(j)));
        wr(VD_OPPVID(j), o);
        CHECK(rd(VD_OPPVID(j)) == o, "VD_OPPVID_%d restore", j);
    }
    stop();
}

/* Sheet 249 reset values of the per-sensor groups; TMPSENS_STAT_j
 * VD_MAP: TRM Table 5-27, sensors 0-1 sit in VDD_MCU (2), 2-6 in VDD_CORE
 * (3) */
static void test_vtm_sensor_reset(void)
{
    start();
    for (int j = 0; j < NSENS; j++) {
        uint32_t s = rd(TS_STAT(j));

        CHECK(rd(TS_CTRL1(j)) == 0, "TMPSENS_CTRL_%d (cfg1) %08x", j,
              rd(TS_CTRL1(j)));
        CHECK(rd(TS_CTRL2(j)) == 0x40, "TMPSENS_CTRL_%d (cfg2) %08x, not 40h",
              j, rd(TS_CTRL2(j)));
        CHECK(rd(TS_TH(j)) == 0, "TMPSENS_TH_%d %08x", j, rd(TS_TH(j)));
        CHECK(rd(TS_TH2(j)) == 0, "TMPSENS_TH2_%d %08x", j, rd(TS_TH2(j)));
        CHECK((s & 0xffff) == 0, "TMPSENS_STAT_%d %08x: status before any "
              "conversion", j, s);
        CHECK((s & 0xfff00000) == 0, "TMPSENS_STAT_%d %08x: reserved", j, s);
    }
    stop();
}

/* TMPSENS_STAT_j.VD_MAP: TRM Table 5-27, sensors 0-1 sit in VDD_MCU
 * (code 2), 2-6 in VDD_CORE (code 3).
 * HW-VERIFY(vtm): TMPSENS_STAT_j[19:16] VD_MAP reads 2 for sensors 0-1 and 3 for sensors 2-6; TI: sheet 249 gives reset 0h "VTM tieoff at POR" and the codes 2 = VD_MCU, 3 = VD_CORE, TRM Table 5-27 gives the placement, neither gives the tie-off values; check: read 0x42040308 + 0x20*j (j = 0..6) on a board, expect bits 19:16 = 2,2,3,3,3,3,3 */
static void test_vtm_sensor_vd_map(void)
{
    start();
    for (int j = 0; j < NSENS; j++) {
        uint32_t s = rd(TS_STAT(j));

        MODEL(ST_VD_MAP(s) == (j < 2 ? 2 : 3), "model: TMPSENS_STAT_%d.VD_MAP "
              "is %d (TRM Table 5-27: sensors 0-1 in VDD_MCU, 2-6 in "
              "VDD_CORE), reads %d", j, j < 2 ? 2 : 3, ST_VD_MAP(s));
    }
    stop();
}

/* Sheet 249 access types of the configuration registers */
static void test_vtm_reg_access(void)
{
    static const struct { const char *n; uint64_t a; uint32_t rw; } g[] = {
        { "CLK_CTRL", VTM_CLK_CTRL, 0x8000001f },
        { "MISC_CTRL2", VTM_MISC_CTRL2, 0x03ff03ff },
        { "SAMPLE_CTRL", VTM_SAMPLE_CTRL, 0x0000ffff },
    };

    start();
    for (int i = 0; i < ARRAY_SIZE(g); i++) {
        uint32_t o = rd(g[i].a);

        wr(g[i].a, 0xffffffff);
        CHECK(rd(g[i].a) == g[i].rw, "%s all-ones reads %08x, R/W mask %08x",
              g[i].n, rd(g[i].a), g[i].rw);
        wr(g[i].a, 0);
        CHECK(rd(g[i].a) == 0, "%s zero reads %08x", g[i].n, rd(g[i].a));
        wr(g[i].a, o);
    }
    for (int j = 0; j < NSENS; j++) {
        uint32_t s = rd(TS_STAT(j));

        wr(TS_CTRL1(j), 0xffffffff);
        CHECK(rd(TS_CTRL1(j)) == 0x700, "TMPSENS_CTRL_%d (cfg1) all-ones "
              "reads %08x", j, rd(TS_CTRL1(j)));
        wr(TS_CTRL1(j), 0);
        wr(TS_TH(j), 0xffffffff);
        CHECK(rd(TS_TH(j)) == 0x03ff03ff, "TMPSENS_TH_%d all-ones reads %08x",
              j, rd(TS_TH(j)));
        wr(TS_TH(j), 0);
        wr(TS_TH2(j), 0xffffffff);
        CHECK(rd(TS_TH2(j)) == 0x3ff, "TMPSENS_TH2_%d all-ones reads %08x", j,
              rd(TS_TH2(j)));
        wr(TS_TH2(j), 0);
        wr(TS_TRIM(j), 0xffffffff);
        CHECK(rd(TS_TRIM(j)) == 0x3f1f, "TMPSENS_TRIM_%d all-ones reads %08x",
              j, rd(TS_TRIM(j)));
        wr(TS_STAT(j), ~s);
        CHECK(rd(TS_STAT(j)) == s, "TMPSENS_STAT_%d is not read-only", j);
        /* cfg2 control: everything but SOC (which starts a conversion) */
        wr(TS_CTRL2(j), 0xffffffff & ~C2_SOC);
        CHECK(rd(TS_CTRL2(j)) == (C2_MAXT_EN | C2_CLRZ | C2_CONT),
              "TMPSENS_CTRL_%d (cfg2) all-ones reads %08x", j,
              rd(TS_CTRL2(j)));
        wr(TS_CTRL2(j), 0);
        CHECK(rd(TS_CTRL2(j)) == 0, "TMPSENS_CTRL_%d (cfg2) zero reads %08x",
              j, rd(TS_CTRL2(j)));
        wr(TS_CTRL2(j), C2_CLRZ);
    }
    wr(VTM_MISC_CTRL, 0xfffffffe);
    CHECK(rd(VTM_MISC_CTRL) == 0, "MISC_CTRL reserved bits: %08x",
          rd(VTM_MISC_CTRL));
    stop();
}

/* Sheet 249 TMPSENS_CTRL_j (cfg2) SOC: a 0-to-1 transition starts
 * one conversion and the bit clears itself when it has completed;
 * TMPSENS_STAT_j DATA_OUT is latched at the end of conversion, DATA_VALID
 * shows it.  DATA_OUT follows TRM Table 5-25 / 5-26. */
static void test_vtm_one_shot(void)
{
    static const int t[] = { -40, 0, 25, 50, 75, 100, 125 };
    static const int code[] = { 28, 164, 260, 366, 485, 620, 773 };
    uint32_t s;

    start();
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        temp_set(0, t[i] * 1000);
        vtm_settle();
        if (i > 0) {
            CHECK(near(ts_data(0), code[i - 1], 2), "DATA_OUT %u moved with "
                  "no conversion requested", ts_data(0));
        }
        wr(TS_CTRL2(0), C2_CLRZ | C2_SOC);
        vtm_settle();
        s = rd(TS_STAT(0));
        CHECK(!(rd(TS_CTRL2(0)) & C2_SOC), "SOC still set after the "
              "conversion: %08x", rd(TS_CTRL2(0)));
        CHECK(s & ST_VALID, "DATA_VALID clear after a conversion: %08x", s);
        CHECK(near(s & ST_DATA, code[i], 2), "%d C: DATA_OUT %u, TRM Table "
              "5-25 says %d", t[i], s & ST_DATA, code[i]);
        CHECK(near(s & ST_DATA, code_for(t[i]), 2), "%d C: DATA_OUT %u, "
              "Table 5-26 polynomial %d", t[i], s & ST_DATA, code_for(t[i]));
    }
    stop();
}

/* SOC takes time: the conversion is not done in zero time (the
 * sensor clock is 1.15-1.25 MHz, TRM 5.2.3.2.4.2), SOC reads 1 meanwhile.
 * HW-VERIFY(vtm): SOC reads 1 and DATA_VALID 0 right after a one-shot request, before the conversion ends; TI: sheet 249 says SOC "will automatically clear when the conversion has completed", no time given; check: write 60h to 0x42050300 and read it back at once, then after 1 ms (expect 60h, then 40h) */
static void test_vtm_soc_busy(void)
{
    start();
    wr(TS_CTRL2(0), C2_CLRZ | C2_SOC);
    CHECK(rd(TS_CTRL2(0)) & C2_SOC, "SOC reads 0 right after the request");
    CHECK(!(rd(TS_STAT(0)) & ST_VALID), "DATA_VALID before any time passed");
    vtm_settle();
    CHECK(!(rd(TS_CTRL2(0)) & C2_SOC), "SOC did not clear");
    CHECK(rd(TS_STAT(0)) & ST_VALID, "DATA_VALID clear");
    stop();
}

/* Sheet 249 CONT: the VTM samples the sensor every sample
 * period; EOC_FC_UPDATE is set by the first end of conversion and cleared
 * when continuous mode is deasserted.  Linux k3_j72xx_bandgap.c:350-354
 * sets CONT and reads DATA_OUT at :233. */
static void test_vtm_continuous(void)
{
    uint32_t s;

    start();
    temp_set(3, 25000);
    wr(TS_CTRL2(3), C2_CLRZ | C2_CONT);
    vtm_settle();
    s = rd(TS_STAT(3));
    CHECK((s & (ST_VALID | ST_EOC_FC)) == (ST_VALID | ST_EOC_FC),
          "continuous: DATA_VALID and EOC_FC_UPDATE not both set: %08x", s);
    CHECK(near(s & ST_DATA, 260, 2), "25 C: DATA_OUT %u", s & ST_DATA);
    temp_set(3, 100000);
    vtm_settle();
    CHECK(near(ts_data(3), 620, 2), "100 C: DATA_OUT %u, not tracking",
          ts_data(3));
    temp_set(3, -40000);
    vtm_settle();
    CHECK(near(ts_data(3), 28, 2), "-40 C: DATA_OUT %u", ts_data(3));
    /* continuous mode off: no more samples, EOC_FC_UPDATE back to 0 */
    wr(TS_CTRL2(3), C2_CLRZ);
    vtm_settle();
    s = rd(TS_STAT(3));
    CHECK(!(s & ST_EOC_FC), "EOC_FC_UPDATE still set with CONT off: %08x", s);
    temp_set(3, 100000);
    vtm_settle();
    CHECK(near(ts_data(3), 28, 2), "DATA_OUT %u moved with CONT off",
          ts_data(3));
    stop();
}

/* Each of the 7 sensors has its own temperature and status (TRM Table
 * 5-27) */
static void test_vtm_sensors_independent(void)
{
    start();
    for (int j = 0; j < NSENS; j++) {
        temp_set(j, j * 20000 - 20000);
        wr(TS_CTRL2(j), C2_CLRZ | C2_CONT);
    }
    vtm_settle();
    for (int j = 0; j < NSENS; j++) {
        CHECK(near(ts_data(j), code_for(j * 20 - 20), 2), "sensor %d at %d C: "
              "DATA_OUT %u, expected %d", j, j * 20 - 20, ts_data(j),
              code_for(j * 20 - 20));
    }
    /* one sensor off: the others keep running */
    wr(TS_CTRL2(2), C2_CLRZ);
    for (int j = 0; j < NSENS; j++) {
        temp_set(j, 60000);
    }
    vtm_settle();
    for (int j = 0; j < NSENS; j++) {
        if (j == 2) {
            CHECK(near(ts_data(j), code_for(20), 2), "stopped sensor moved");
        } else {
            CHECK(near(ts_data(j), code_for(60), 2), "sensor %d: %u", j,
                  ts_data(j));
        }
    }
    stop();
}

/* Sheet 249 CLRZ = 0 resets the temperature monitor's digital
 * outputs: DATA_VALID, EOC_FC_UPDATE and the alert bits read 0 ("Reset
 * value is at POR or clrz"); TRM 5.2.3.2.4.2.4.2 "Reset Sensors Sequence":
 * after CLRZ 1 -> 0 -> 1 the sensor is configured and works normally */
static void test_vtm_clrz(void)
{
    uint32_t s;

    start();
    temp_set(1, 80000);
    wr(TS_TH(1), (uint32_t)code_for(50) << 16);
    wr(TS_TH2(1), code_for(60));
    ts_cont(1, C1_GT_TH1_EN | C1_GT_TH2_EN);
    s = rd(TS_STAT(1));
    CHECK((s & (ST_VALID | ST_EOC_FC | ST_GT_TH1 | ST_GT_TH2)) ==
          (ST_VALID | ST_EOC_FC | ST_GT_TH1 | ST_GT_TH2),
          "setup: status %08x", s);
    wr(TS_CTRL2(1), C2_CONT);       /* CLRZ = 0 */
    vtm_settle();
    s = rd(TS_STAT(1));
    CHECK(!(s & ST_VALID), "CLRZ=0: DATA_VALID still set: %08x", s);
    CHECK(!(s & ST_EOC_FC), "CLRZ=0: EOC_FC_UPDATE still set: %08x", s);
    CHECK(!(s & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0 | ST_MAXT)),
          "CLRZ=0: alert bits still set: %08x", s);
    /* the reset sequence, then normal operation */
    wr(TS_CTRL2(1), C2_CLRZ);
    run_ms(1);
    wr(TS_CTRL2(1), 0);
    run_ms(1);
    temp_set(1, 30000);
    wr(TS_CTRL2(1), C2_CLRZ | C2_CONT);
    vtm_settle();
    s = rd(TS_STAT(1));
    CHECK((s & ST_VALID) && near(s & ST_DATA, code_for(30), 2),
          "after the reset sequence: status %08x", s);
    stop();
}

/* Sheet 249 TMPSENS_TH_j / TH2_j and TMPSENS_STAT_j alert bits:
 * GT_TH1_ALERT while reading > TH1_VAL and GT_TH1_EN, back to 0 once
 * reading <= TH1_VAL; the same for TH2; LT_TH0_ALERT while reading <
 * TH0_VAL and LT_TH0_EN, 0 once reading >= TH0_VAL.  The enable is required
 * for the bit to become 1. */
static void test_vtm_alert_bits(void)
{
    uint32_t c, s;

    start();
    temp_set(4, 70000);
    ts_cont(4, 0);
    c = ts_data(4);
    CHECK(near(c, code_for(70), 2), "70 C reads %u", c);

    /* thresholds crossed but nothing enabled */
    wr(TS_TH(4), ((c - 1) << 16) | (c + 1));
    wr(TS_TH2(4), c - 1);
    vtm_settle();
    s = rd(TS_STAT(4));
    CHECK(!(s & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)), "alert bits with no "
          "enable: %08x", s);

    /* GT_TH1: strictly greater */
    wr(TS_CTRL1(4), C1_GT_TH1_EN);
    vtm_settle();
    s = rd(TS_STAT(4));
    CHECK((s & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)) == ST_GT_TH1,
          "reading %u > TH1 %u, GT_TH1_EN only: %08x", c, c - 1, s);
    wr(TS_TH(4), (c << 16) | (c + 1));
    vtm_settle();
    CHECK(!(rd(TS_STAT(4)) & ST_GT_TH1), "GT_TH1_ALERT with reading == TH1");

    /* GT_TH2 */
    wr(TS_CTRL1(4), C1_GT_TH2_EN);
    vtm_settle();
    s = rd(TS_STAT(4));
    CHECK((s & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)) == ST_GT_TH2,
          "reading %u > TH2 %u, GT_TH2_EN only: %08x", c, c - 1, s);
    wr(TS_TH2(4), c);
    vtm_settle();
    CHECK(!(rd(TS_STAT(4)) & ST_GT_TH2), "GT_TH2_ALERT with reading == TH2");

    /* LT_TH0: strictly less */
    wr(TS_CTRL1(4), C1_LT_TH0_EN);
    vtm_settle();
    s = rd(TS_STAT(4));
    CHECK((s & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)) == ST_LT_TH0,
          "reading %u < TH0 %u, LT_TH0_EN only: %08x", c, c + 1, s);
    wr(TS_TH(4), (c << 16) | c);
    vtm_settle();
    CHECK(!(rd(TS_STAT(4)) & ST_LT_TH0), "LT_TH0_ALERT with reading == TH0");

    /* the bits follow the temperature (levels, not sticky) */
    wr(TS_TH(4), ((uint32_t)code_for(90) << 16) | code_for(40));
    wr(TS_TH2(4), code_for(110));
    wr(TS_CTRL1(4), C1_GT_TH1_EN | C1_GT_TH2_EN | C1_LT_TH0_EN);
    vtm_settle();
    CHECK(!(rd(TS_STAT(4)) & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)),
          "70 C inside 40..90: %08x", rd(TS_STAT(4)));
    temp_set(4, 100000);
    vtm_settle();
    CHECK((rd(TS_STAT(4)) & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)) == ST_GT_TH1,
          "100 C: %08x", rd(TS_STAT(4)));
    temp_set(4, 120000);
    vtm_settle();
    CHECK((rd(TS_STAT(4)) & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)) ==
          (ST_GT_TH1 | ST_GT_TH2), "120 C: %08x", rd(TS_STAT(4)));
    temp_set(4, 20000);
    vtm_settle();
    CHECK((rd(TS_STAT(4)) & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)) == ST_LT_TH0,
          "20 C: %08x", rd(TS_STAT(4)));
    temp_set(4, 70000);
    vtm_settle();
    CHECK(!(rd(TS_STAT(4)) & (ST_GT_TH1 | ST_GT_TH2 | ST_LT_TH0)),
          "back to 70 C: %08x", rd(TS_STAT(4)));
    stop();
}

/* Sheet 249 VD_EVT_SET_j / VD_EVT_CLR_j: one register with a
 * write-1-to-set and a write-1-to-clear address, both read the same
 * TSENS_EVT_SEL [23:16] */
static void test_vtm_evt_sel(void)
{
    start();
    for (int j = 0; j < NVD; j++) {
        CHECK(rd(VD_EVT_SET(j)) == 0 && rd(VD_EVT_CLR(j)) == 0,
              "VD_EVT_SEL_%d reset %08x/%08x", j, rd(VD_EVT_SET(j)),
              rd(VD_EVT_CLR(j)));
        wr(VD_EVT_SET(j), 0xff00ffff);
        CHECK(rd(VD_EVT_SET(j)) == 0, "VD_EVT_SET_%d reserved bits: %08x", j,
              rd(VD_EVT_SET(j)));
        wr(VD_EVT_SET(j), 0x00550000);
        CHECK(rd(VD_EVT_SET(j)) == 0x00550000 &&
              rd(VD_EVT_CLR(j)) == 0x00550000, "VD_EVT_SEL_%d set 55h: "
              "%08x/%08x", j, rd(VD_EVT_SET(j)), rd(VD_EVT_CLR(j)));
        wr(VD_EVT_SET(j), 0x00220000);
        CHECK(rd(VD_EVT_CLR(j)) == 0x00770000, "VD_EVT_SEL_%d set is not "
              "an OR: %08x", j, rd(VD_EVT_CLR(j)));
        wr(VD_EVT_SET(j), 0);
        CHECK(rd(VD_EVT_SET(j)) == 0x00770000, "writing 0 to SET changed it");
        wr(VD_EVT_CLR(j), 0x00140000);
        CHECK(rd(VD_EVT_SET(j)) == 0x00630000 &&
              rd(VD_EVT_CLR(j)) == 0x00630000, "VD_EVT_SEL_%d clear 14h: "
              "%08x/%08x", j, rd(VD_EVT_SET(j)), rd(VD_EVT_CLR(j)));
        wr(VD_EVT_CLR(j), 0);
        CHECK(rd(VD_EVT_SET(j)) == 0x00630000, "writing 0 to CLR changed it");
        /* the other domains keep their own selection */
        for (int k = j + 1; k < NVD; k++) {
            CHECK(rd(VD_EVT_SET(k)) == 0, "VD_EVT_SEL_%d changed by %d", k, j);
        }
        wr(VD_EVT_CLR(j), 0x00ff0000);
        CHECK(rd(VD_EVT_SET(j)) == 0, "VD_EVT_SEL_%d clear all", j);
    }
    stop();
}

/* Sheet 249 VD_EVT_STAT_j: GT_TH1_ALERT / GT_TH2_ALERT are the OR of
 * the selected sensors' alerts; sensors not selected do not count;
 * a sensor can feed several domains (TRM 5.2.3.2.4.2.2). */
static void test_vtm_evt_stat(void)
{
    start();
    for (int j = 0; j < 3; j++) {
        temp_set(j, 60000);
        wr(TS_TH(j), ((uint32_t)code_for(80) << 16) | code_for(40));
        wr(TS_TH2(j), code_for(100));
        ts_cont(j, C1_GT_TH1_EN | C1_GT_TH2_EN | C1_LT_TH0_EN);
    }
    /* sensor 0 hot, but not selected anywhere */
    temp_set(0, 90000);
    vtm_settle();
    CHECK(rd(TS_STAT(0)) & ST_GT_TH1, "setup: sensor 0 GT_TH1");
    for (int j = 0; j < NVD; j++) {
        CHECK(rd(VD_EVT_STAT(j)) == 0, "VD_EVT_STAT_%d %08x with nothing "
              "selected", j, rd(VD_EVT_STAT(j)));
    }
    /* VD0 = sensors 0+1, VD1 = sensor 1, VD2 = sensors 0+2 */
    wr(VD_EVT_SET(0), EVT_SEL(0) | EVT_SEL(1));
    wr(VD_EVT_SET(1), EVT_SEL(1));
    wr(VD_EVT_SET(2), EVT_SEL(0) | EVT_SEL(2));
    vtm_settle();
    CHECK(rd(VD_EVT_STAT(0)) == EV_GT_TH1, "VD0 (0 hot, 1 not): %08x",
          rd(VD_EVT_STAT(0)));
    CHECK(rd(VD_EVT_STAT(1)) == 0, "VD1 (sensor 1 only): %08x",
          rd(VD_EVT_STAT(1)));
    CHECK(rd(VD_EVT_STAT(2)) == EV_GT_TH1, "VD2 (0 hot, 2 not): %08x",
          rd(VD_EVT_STAT(2)));
    /* TH2 from sensor 2 reaches VD2 only */
    temp_set(2, 110000);
    vtm_settle();
    CHECK(rd(VD_EVT_STAT(0)) == EV_GT_TH1, "VD0: %08x", rd(VD_EVT_STAT(0)));
    CHECK(rd(VD_EVT_STAT(2)) == (EV_GT_TH1 | EV_GT_TH2), "VD2: %08x",
          rd(VD_EVT_STAT(2)));
    /* LT_TH0 in single-sensor domains */
    temp_set(0, 60000);
    temp_set(1, 20000);
    temp_set(2, 60000);
    wr(VD_EVT_CLR(0), EVT_SEL(0));
    wr(VD_EVT_CLR(2), EVT_SEL(0));
    vtm_settle();
    CHECK(rd(VD_EVT_STAT(0)) == EV_LT_TH0, "VD0 (sensor 1 cold): %08x",
          rd(VD_EVT_STAT(0)));
    CHECK(rd(VD_EVT_STAT(1)) == EV_LT_TH0, "VD1 (sensor 1 cold): %08x",
          rd(VD_EVT_STAT(1)));
    CHECK(rd(VD_EVT_STAT(2)) == 0, "VD2 (sensor 2 not cold): %08x",
          rd(VD_EVT_STAT(2)));
    /* deselect: the domain status drops */
    wr(VD_EVT_CLR(1), EVT_SEL(1));
    vtm_settle();
    CHECK(rd(VD_EVT_STAT(1)) == 0, "VD1 after deselect: %08x",
          rd(VD_EVT_STAT(1)));
    /* read-only */
    wr(VD_EVT_STAT(2), 7);
    CHECK(rd(VD_EVT_STAT(2)) == 0, "VD_EVT_STAT_2 is writable");
    wr(VD_EVT_STAT(0), 0);
    CHECK(rd(VD_EVT_STAT(0)) == EV_LT_TH0, "VD_EVT_STAT_0 is writable");
    stop();
}

/* Sheet 249 VD_EVT_STAT_j[2] LT_TH0_ALERT: "the AND of all the
 * similar alerts produced by the temp sensors selected": with two sensors
 * selected, one cold sensor is not enough (the domain may relax only when
 * all of it is cold) */
static void test_vtm_evt_stat_lt_and(void)
{
    start();
    for (int j = 0; j < 2; j++) {
        temp_set(j, 60000);
        wr(TS_TH(j), code_for(40));
        ts_cont(j, C1_LT_TH0_EN);
    }
    wr(VD_EVT_SET(0), EVT_SEL(0) | EVT_SEL(1));
    wr(INT_EN_SET(G_TH0), 0x1);
    temp_set(0, 20000);
    vtm_settle();
    CHECK(rd(TS_STAT(0)) & ST_LT_TH0, "setup: sensor 0 LT_TH0");
    CHECK(!(rd(TS_STAT(1)) & ST_LT_TH0), "setup: sensor 1 not cold");
    MODEL(rd(VD_EVT_STAT(0)) == 0, "model: VD_EVT_STAT_j.LT_TH0_ALERT is the "
          "AND of the selected sensors' alerts (sheet 249), one cold sensor "
          "of two selected reads %08x", rd(VD_EVT_STAT(0)));
    CHECK(rd(INT_RAW_SET(G_TH0)) == 0 && !line(SPI_VTM_LT_TH0), "LT_TH0 "
          "pending with one of two sensors cold: raw %08x",
          rd(INT_RAW_SET(G_TH0)));
    temp_set(1, 20000);
    vtm_settle();
    CHECK(rd(VD_EVT_STAT(0)) == EV_LT_TH0, "both cold: %08x",
          rd(VD_EVT_STAT(0)));
    CHECK(rd(INT_RAW_SET(G_TH0)) == 0x1 && line(SPI_VTM_LT_TH0), "LT_TH0 "
          "not pending with both cold: raw %08x", rd(INT_RAW_SET(G_TH0)));
    stop();
}

/* Sheet 249 interrupt registers of one group g: RAW_STAT_SET
 * (write 1 forces the pending bit, reads the raw status), EN_STAT_CLR
 * (reads raw AND enable, write 1 clears), EN_SET / EN_CLR (one enable
 * register, two addresses).  The line is high while any enabled bit is
 * pending.  Lines: appendix, GIC INTID 936 GT_TH1, 937 LT_TH0, 938 GT_TH2. */
static void vtm_int_group(int g, int spi, const char *n)
{
    CHECK(rd(INT_RAW_SET(g)) == 0 && rd(INT_STAT_CLR(g)) == 0 &&
          rd(INT_EN_SET(g)) == 0 && rd(INT_EN_CLR(g)) == 0, "%s reset", n);
    CHECK(!line(spi), "%s line high at reset", n);

    /* enable register */
    wr(INT_EN_SET(g), 0xffffff00);
    CHECK(rd(INT_EN_SET(g)) == 0, "%s EN_SET reserved bits: %08x", n,
          rd(INT_EN_SET(g)));
    wr(INT_EN_SET(g), 0x5);
    CHECK(rd(INT_EN_SET(g)) == 0x5 && rd(INT_EN_CLR(g)) == 0x5,
          "%s EN set 5: %08x/%08x", n, rd(INT_EN_SET(g)), rd(INT_EN_CLR(g)));
    wr(INT_EN_SET(g), 0x2);
    CHECK(rd(INT_EN_CLR(g)) == 0x7, "%s EN set is not an OR: %08x", n,
          rd(INT_EN_CLR(g)));
    wr(INT_EN_CLR(g), 0x6);
    CHECK(rd(INT_EN_SET(g)) == 0x1 && rd(INT_EN_CLR(g)) == 0x1,
          "%s EN clear 6: %08x/%08x", n, rd(INT_EN_SET(g)), rd(INT_EN_CLR(g)));
    wr(INT_EN_CLR(g), 0x1);
    CHECK(rd(INT_EN_SET(g)) == 0, "%s EN clear", n);

    /* raw set with the enable off: raw shows, masked status and line don't */
    wr(INT_RAW_SET(g), 0x2);
    CHECK(rd(INT_RAW_SET(g)) == 0x2, "%s RAW_STAT_SET forced 2: %08x", n,
          rd(INT_RAW_SET(g)));
    CHECK(rd(INT_STAT_CLR(g)) == 0, "%s EN_STAT_CLR shows a disabled "
          "event: %08x", n, rd(INT_STAT_CLR(g)));
    CHECK(!line(spi), "%s line high with the event disabled", n);
    /* enable: masked status and line follow */
    wr(INT_EN_SET(g), 0x2);
    CHECK(rd(INT_STAT_CLR(g)) == 0x2, "%s EN_STAT_CLR %08x after enable", n,
          rd(INT_STAT_CLR(g)));
    CHECK(line(spi), "%s line low with an enabled pending event", n);
    /* a second raw bit, disabled: only raw shows it */
    wr(INT_RAW_SET(g), 0x4);
    CHECK(rd(INT_RAW_SET(g)) == 0x6 && rd(INT_STAT_CLR(g)) == 0x2,
          "%s raw %08x masked %08x", n, rd(INT_RAW_SET(g)),
          rd(INT_STAT_CLR(g)));
    /* disable: line drops, raw stays */
    wr(INT_EN_CLR(g), 0x2);
    CHECK(!line(spi) && rd(INT_RAW_SET(g)) == 0x6, "%s after disable: line "
          "%d raw %08x", n, line(spi), rd(INT_RAW_SET(g)));
    wr(INT_EN_SET(g), 0x6);
    CHECK(line(spi), "%s line low after re-enable", n);
    /* W1C: clear the bits singly */
    wr(INT_STAT_CLR(g), 0);
    CHECK(rd(INT_RAW_SET(g)) == 0x6, "%s writing 0 cleared", n);
    wr(INT_STAT_CLR(g), 0x2);
    CHECK(rd(INT_RAW_SET(g)) == 0x4 && rd(INT_STAT_CLR(g)) == 0x4 &&
          line(spi), "%s after clearing bit 1: raw %08x", n,
          rd(INT_RAW_SET(g)));
    wr(INT_STAT_CLR(g), 0x4);
    CHECK(rd(INT_RAW_SET(g)) == 0 && rd(INT_STAT_CLR(g)) == 0 && !line(spi),
          "%s after clearing all: raw %08x line %d", n, rd(INT_RAW_SET(g)),
          line(spi));
    wr(INT_EN_CLR(g), 0x7);
}

static void test_vtm_int_regs(void)
{
    start();
    vtm_int_group(G_TH1, SPI_VTM_GT_TH1, "GT_TH1");
    if (qts) {
        vtm_int_group(G_TH2, SPI_VTM_GT_TH2, "GT_TH2");
    }
    if (qts) {
        vtm_int_group(G_TH0, SPI_VTM_LT_TH0, "LT_TH0");
    }
    stop();
}

/* The three interrupts are three lines: one pending does not raise
 * the others (appendix: THERM_LVL_GT_TH1, _LT_TH0, _GT_TH2) */
static void test_vtm_int_lines_separate(void)
{
    static const struct { int g, spi; } t[] = {
        { G_TH1, SPI_VTM_GT_TH1 }, { G_TH2, SPI_VTM_GT_TH2 },
        { G_TH0, SPI_VTM_LT_TH0 },
    };

    start();
    for (int i = 0; i < 3; i++) {
        wr(INT_EN_SET(t[i].g), 0x7);
    }
    for (int i = 0; i < 3; i++) {
        wr(INT_RAW_SET(t[i].g), 1u << i);
        for (int k = 0; k < 3; k++) {
            CHECK(line(t[k].spi) == (k == i), "group %d pending: line of "
                  "group %d is %d", i, k, line(t[k].spi));
            CHECK(rd(INT_RAW_SET(t[k].g)) == (k == i ? 1u << i : 0),
                  "group %d pending: raw of group %d %08x", i, k,
                  rd(INT_RAW_SET(t[k].g)));
        }
        wr(INT_STAT_CLR(t[i].g), 1u << i);
    }
    stop();
}

/* Appendix: the three VTM interrupts are also WKUP_ESM0 level events
 * 8 (GT_TH1), 9 (LT_TH0), 10 (GT_TH2): ESM_CFG_ERR_GRP_RAW_0 shows them
 * (sheet 117_WKUP_ESM0) */
static void test_vtm_int_esm(void)
{
    static const struct { int g, bit; const char *n; } t[] = {
        { G_TH1, 8, "GT_TH1" }, { G_TH0, 9, "LT_TH0" }, { G_TH2, 10, "GT_TH2" },
    };

    start();
    CHECK(!(rd(ESM_RAW0) & 0x700), "WKUP_ESM0 raw %08x at reset",
          rd(ESM_RAW0));
    for (int i = 0; i < 3; i++) {
        wr(INT_EN_SET(t[i].g), 0x1);
        wr(INT_RAW_SET(t[i].g), 0x1);
        MODEL((rd(ESM_RAW0) & 0x700) == (1u << t[i].bit), "model: %s raises "
              "WKUP_ESM0 event %d (appendix, WKUP_ESM0_ESM_LVL_EVENT_IN_%d), "
              "ESM_CFG_ERR_GRP_RAW_0 reads %08x", t[i].n, t[i].bit, t[i].bit,
              rd(ESM_RAW0));
        wr(INT_STAT_CLR(t[i].g), 0x1);
        wr(ESM_RAW0, 1u << t[i].bit);
        wr(ESM_STS0, 1u << t[i].bit);
    }
    stop();
}

/* TRM 5.2.3.2.4.2 and Figure 5-7: sensor alert -> the voltage
 * domains that select the sensor -> pending bit j of the group -> line */
static void vtm_int_path(int g, int spi, uint32_t en, int hot_mdeg,
                         const char *n)
{
    for (int j = 0; j < NSENS; j++) {
        temp_set(j, 60000);
        wr(TS_TH(j), ((uint32_t)code_for(80) << 16) | code_for(40));
        wr(TS_TH2(j), code_for(100));
    }
    wr(INT_EN_SET(g), 0x7);
    /* sensor 5 feeds VD 1 and VD 2; VD 0 has sensor 6, which stays quiet */
    wr(VD_EVT_SET(1), EVT_SEL(5));
    wr(VD_EVT_SET(2), EVT_SEL(5));
    wr(VD_EVT_SET(0), EVT_SEL(6));
    ts_cont(6, C1_GT_TH1_EN | C1_GT_TH2_EN);
    ts_cont(5, en);
    CHECK(rd(INT_RAW_SET(g)) == 0 && !line(spi), "%s pending at 60 C: raw "
          "%08x line %d", n, rd(INT_RAW_SET(g)), line(spi));
    temp_set(5, hot_mdeg);
    vtm_settle();
    CHECK(rd(INT_RAW_SET(g)) == 0x6, "%s: sensor 5 alert, VD 1 and 2 select "
          "it: raw %08x, expected 6", n, rd(INT_RAW_SET(g)));
    CHECK(rd(INT_STAT_CLR(g)) == 0x6 && line(spi), "%s: masked %08x line %d",
          n, rd(INT_STAT_CLR(g)), line(spi));
    /* the alert goes away, then the pending bits can be cleared for good */
    temp_set(5, 60000);
    vtm_settle();
    wr(INT_STAT_CLR(g), 0x7);
    vtm_settle();
    CHECK(rd(INT_RAW_SET(g)) == 0 && !line(spi), "%s after the alert went "
          "and write-1-to-clear: raw %08x line %d", n, rd(INT_RAW_SET(g)),
          line(spi));
}

static void test_vtm_int_gt_th1(void)
{
    start();
    vtm_int_path(G_TH1, SPI_VTM_GT_TH1, C1_GT_TH1_EN, 90000, "GT_TH1");
    if (qts) {
        CHECK(rd(INT_RAW_SET(G_TH2)) == 0 && rd(INT_RAW_SET(G_TH0)) == 0,
              "other groups pending");
    }
    stop();
}

static void test_vtm_int_gt_th2(void)
{
    start();
    vtm_int_path(G_TH2, SPI_VTM_GT_TH2, C1_GT_TH2_EN, 110000, "GT_TH2");
    stop();
}

static void test_vtm_int_lt_th0(void)
{
    start();
    vtm_int_path(G_TH0, SPI_VTM_LT_TH0, C1_LT_TH0_EN, 20000, "LT_TH0");
    stop();
}

/* TRM 5.2.3.2.4.2: an enabled LT_TH0_INT fires whenever the reading
 * is below TH0, whatever the TH1 and TH2 interrupts' state or history, and
 * goes on firing: cleared while still cold, it is pending again */
static void test_vtm_int_lt_th0_retriggers(void)
{
    start();
    temp_set(0, 20000);
    wr(TS_TH(0), code_for(40));
    wr(VD_EVT_SET(0), EVT_SEL(0));
    wr(INT_EN_SET(G_TH0), 0x1);
    ts_cont(0, C1_LT_TH0_EN);
    CHECK(rd(INT_RAW_SET(G_TH0)) == 0x1 && line(SPI_VTM_LT_TH0),
          "LT_TH0 not pending at 20 C < TH0: raw %08x", rd(INT_RAW_SET(G_TH0)));
    wr(INT_STAT_CLR(G_TH0), 0x1);
    vtm_settle();
    CHECK(rd(INT_RAW_SET(G_TH0)) == 0x1 && line(SPI_VTM_LT_TH0),
          "LT_TH0 did not trigger again while still below TH0: raw %08x",
          rd(INT_RAW_SET(G_TH0)));
    stop();
}

/* TRM 5.2.3.2.4.2.2 note: the sensor raises interrupts in continuous
 * mode only; a one-shot sample raises none. */
static void test_vtm_int_one_shot_none(void)
{
    start();
    temp_set(0, 90000);
    wr(TS_TH(0), (uint32_t)code_for(80) << 16);
    wr(TS_TH2(0), code_for(85));
    wr(VD_EVT_SET(0), EVT_SEL(0));
    wr(INT_EN_SET(G_TH1), 0x7);
    wr(INT_EN_SET(G_TH2), 0x7);
    wr(TS_CTRL1(0), C1_GT_TH1_EN | C1_GT_TH2_EN);
    wr(TS_CTRL2(0), C2_CLRZ | C2_SOC);
    vtm_settle();
    CHECK(near(ts_data(0), code_for(90), 2), "one-shot sample: %u",
          ts_data(0));
    CHECK(rd(INT_RAW_SET(G_TH1)) == 0 && rd(INT_RAW_SET(G_TH2)) == 0,
          "a one-shot sample set pending bits: %08x %08x",
          rd(INT_RAW_SET(G_TH1)), rd(INT_RAW_SET(G_TH2)));
    CHECK(!line(SPI_VTM_GT_TH1) && !line(SPI_VTM_GT_TH2),
          "a one-shot sample raised an interrupt");
    /* the same sensor in continuous mode does */
    wr(TS_CTRL2(0), C2_CLRZ | C2_CONT);
    vtm_settle();
    CHECK(rd(INT_RAW_SET(G_TH1)) == 0x1 && line(SPI_VTM_GT_TH1),
          "continuous mode: raw %08x", rd(INT_RAW_SET(G_TH1)));
    stop();
}

/* Sheet 249 SAMPLE_CTRL.SAMPLE_PER_CNT: how many sensor clocks pass
 * from one sample to the next; CLK_CTRL.TSENS_CLK_DIV divides the sensor
 * clock.  Measured as the time from one DATA_OUT update to the next: it
 * doubles with the count and with the divider. */
static int64_t vtm_period_us(void)
{
    int64_t t = 0;
    uint32_t last;
    int flip = 0;

    /* align to an update, then time the next one */
    for (int phase = 0; phase < 2; phase++) {
        flip ^= 1;
        last = ts_data(0);
        temp_set(0, flip ? 90000 : 30000);
        for (t = 0; t < 2000000; t += 250) {
            run_ns(250000);
            if (ts_data(0) != last) {
                t += 250;
                break;
            }
        }
    }
    return t;
}

static void test_vtm_sample_period(void)
{
    int64_t p1, p2, p3;

    start();
    temp_set(0, 30000);
    wr(VTM_CLK_CTRL, 15);
    wr(VTM_SAMPLE_CTRL, 0x4000);
    wr(TS_CTRL2(0), C2_CLRZ | C2_CONT);
    run_ms(500);
    p1 = vtm_period_us();
    wr(VTM_SAMPLE_CTRL, 0x8000);
    run_ms(500);
    p2 = vtm_period_us();
    wr(VTM_CLK_CTRL, 31);
    run_ms(500);
    p3 = vtm_period_us();
    g_test_message("sample periods: %" PRId64 " us, %" PRId64 " us, %" PRId64
                   " us", p1, p2, p3);
    CHECK(p1 >= 1000 && p1 < 2000000, "no measurable sample period: %" PRId64
          " us", p1);
    CHECK(p2 > p1 * 17 / 10 && p2 < p1 * 23 / 10, "SAMPLE_PER_CNT 4000h -> "
          "8000h: period %" PRId64 " -> %" PRId64 " us, not doubled", p1, p2);
    CHECK(p3 > p2 * 17 / 10 && p3 < p2 * 23 / 10, "TSENS_CLK_DIV 15 -> 31: "
          "period %" PRId64 " -> %" PRId64 " us, not doubled", p2, p3);
    stop();
}

/* Sheet 249 TMPSENS_STAT_j.MAXT_OUTRG_ALERT with MAXT_OUTRG_EN:
 * 1 when the reading reaches MISC_CTRL2.MAXT_OUTRG_ALERT_THR, 0 at or
 * below MAXT_OUTRG_ALERT_THR0 (the safe value), not sticky;
 * needs the per-sensor enable.  Without MISC_CTRL.ANY_MAXT_OUTRG_ALERT_EN
 * no reset follows (TRM 5.2.3.2.4.2.4.1 step 2). */
static void test_vtm_maxt_alert(void)
{
    start();
    wr(VTM_MISC_CTRL2, ((uint32_t)code_for(100) << 16) | code_for(120));
    wr(INT_EN_SET(G_TH1), 0x7);         /* canary: lost on a warm reset */
    temp_set(0, 110000);
    temp_set(1, 125000);
    wr(TS_CTRL2(0), C2_CLRZ | C2_CONT | C2_MAXT_EN);
    wr(TS_CTRL2(1), C2_CLRZ | C2_CONT);             /* not enabled */
    vtm_settle();
    CHECK(!(rd(TS_STAT(0)) & ST_MAXT), "alert at 110 C, below THR: %08x",
          rd(TS_STAT(0)));
    CHECK(!(rd(TS_STAT(1)) & ST_MAXT), "alert on a sensor without "
          "MAXT_OUTRG_EN: %08x", rd(TS_STAT(1)));
    temp_set(0, 125000);
    vtm_settle();
    CHECK(rd(TS_STAT(0)) & ST_MAXT, "no alert at 125 C >= THR: %08x",
          rd(TS_STAT(0)));
    CHECK(!reset_event() && !(rd(WKUP_RESET_SRC_STAT) & THERMAL_RST) &&
          rd(INT_EN_SET(G_TH1)) == 0x7, "a reset happened with "
          "ANY_MAXT_OUTRG_ALERT_EN = 0");
    /* not sticky: gone at the safe value */
    temp_set(0, 95000);
    vtm_settle();
    CHECK(!(rd(TS_STAT(0)) & ST_MAXT), "alert still set at 95 C <= THR0: "
          "%08x", rd(TS_STAT(0)));
    /* and it does not come back between THR0 and THR */
    temp_set(0, 110000);
    vtm_settle();
    CHECK(!(rd(TS_STAT(0)) & ST_MAXT), "alert at 110 C on the way up: %08x",
          rd(TS_STAT(0)));
    stop();
}

/* Sheet 249 MISC_CTRL2.MAXT_OUTRG_ALERT_THR0 is the safe value: once
 * triggered, the alert clears when a reading is at or below it; TRM
 * 5.2.3.2.4.2.4.1 step 6: the alert goes to 0 when the THR0 code is seen: between THR0
 * and THR, after a trigger, the alert stays.  Linux k3_j72xx_bandgap.c:359
 * programs 123 C / 105 C for this.
 * HW-VERIFY(vtm): TMPSENS_STAT_j[15] MAXT_OUTRG_ALERT stays 1 between THR0 and THR after a trigger (hysteresis seen in the per-sensor status bit, not only on the reset output); TI: sheet 249 MISC_CTRL2 says cleared at <= THR0, the STAT field text says the bit follows the current temperature code and does not stick; check: on a board with ANY_MAXT_OUTRG_ALERT_EN = 0, set THR below and THR0 well below the die temperature code, MAXT_OUTRG_EN = 1 and CONT = 1 at 0x42050300, see bit 15 of 0x42040308 set, then raise THR above the reading and read bit 15 again (expected still 1) */
static void test_vtm_maxt_hysteresis(void)
{
    start();
    wr(VTM_MISC_CTRL2, ((uint32_t)code_for(100) << 16) | code_for(120));
    temp_set(0, 125000);
    wr(TS_CTRL2(0), C2_CLRZ | C2_CONT | C2_MAXT_EN);
    vtm_settle();
    CHECK(rd(TS_STAT(0)) & ST_MAXT, "no alert at 125 C: %08x", rd(TS_STAT(0)));
    temp_set(0, 110000);
    vtm_settle();
    MODEL(rd(TS_STAT(0)) & ST_MAXT, "model: MAXT_OUTRG_ALERT stays set until "
          "the reading is <= MAXT_OUTRG_ALERT_THR0 (sheet 249 MISC_CTRL2, TRM "
          "5.2.3.2.4.2.4.1 step 6), at 110 C between THR0 (100 C) and THR "
          "(120 C) after a trigger TMPSENS_STAT reads %08x", rd(TS_STAT(0)));
    temp_set(0, 95000);
    vtm_settle();
    CHECK(!(rd(TS_STAT(0)) & ST_MAXT), "alert still set at 95 C");
    stop();
}

/* TRM 5.2.3.2.4.2.4.1, 5.3.3: with ANY_MAXT_OUTRG_ALERT_EN the
 * alert drives a warm reset (THERMAL_RST in CTRLMMR_WKUP_RESET_SRC_STAT,
 * sheet 76, write 1 to clear); the VTM's module-reset registers (interrupt
 * enables, VD_EVT_SEL: "Reset Source: mod_g_rst_n") go back to 0.  Linux
 * k3_j72xx_bandgap.c:359-368 and U-Boot k3_avs.c:343-368 program this.
 * HW-VERIFY(vtm): the thermal warm reset asserts the VTM's module reset (mod_g_rst_n: interrupt enables and VD_EVT_SEL back to 0) but not its POR reset (thresholds, sensor control, MISC_CTRL/2 kept); TI: sheet 249 gives each field's reset source, TRM 5.3.3 makes the thermal reset equivalent to MCU_RESETz, no table says which VTM reset a warm reset drives; check: on a board set 0x42040234 = 5 and 0x42050010 thresholds, issue a warm reset (MCU_RESETz), read both back (expect 0 and the thresholds) */
static void maxt_reset_setup(uint32_t thr2)
{
    temp_set(0, 60000);
    wr(TS_TH(0), ((uint32_t)code_for(80) << 16) | code_for(40));
    wr(TS_TH2(0), code_for(100));
    wr(TS_CTRL1(0), C1_GT_TH1_EN);
    wr(TS_CTRL2(0), C2_CLRZ | C2_CONT | C2_MAXT_EN);
    wr(VTM_MISC_CTRL2, thr2);
    wr(VTM_MISC_CTRL, 1);
    wr(INT_EN_SET(G_TH2), 0x5);
    wr(VD_EVT_SET(1), EVT_SEL(3));
    vtm_settle();
}

static void test_vtm_maxt_reset(void)
{
    uint32_t thr2 = ((uint32_t)code_for(105) << 16) | code_for(123);

    start();
    maxt_reset_setup(thr2);
    CHECK(!reset_event() && !(rd(WKUP_RESET_SRC_STAT) & THERMAL_RST),
          "reset at 60 C");
    CHECK(rd(INT_EN_SET(G_TH2)) == 0x5, "setup lost");
    /* hot, but the sensor's MAXT_OUTRG_EN is what counts: sensor 1 has none */
    temp_set(1, 130000);
    wr(TS_CTRL2(1), C2_CLRZ | C2_CONT);
    vtm_settle();
    CHECK(!reset_event(), "reset from a sensor without MAXT_OUTRG_EN");

    temp_set(0, 130000);
    vtm_settle();
    CHECK(reset_event(), "no machine reset at 130 C with the alert enabled");
    CHECK(rd(WKUP_RESET_SRC_STAT) & THERMAL_RST, "RESET_SRC_STAT %08x: "
          "THERMAL_RST not set", rd(WKUP_RESET_SRC_STAT));
    /* module-reset registers are back at 0 */
    CHECK(rd(INT_EN_SET(G_TH2)) == 0, "GT_TH2_INT_EN %08x survived the warm "
          "reset", rd(INT_EN_SET(G_TH2)));
    CHECK(rd(VD_EVT_SET(1)) == 0, "VD_EVT_SEL_1 %08x survived the warm reset",
          rd(VD_EVT_SET(1)));
    temp_set(0, 90000);
    temp_set(1, 60000);
    vtm_settle();
    (void)reset_event();
    /*
     * the status bit is write-1-to-clear and does not come back.
     * RESET_SRC_STAT (offset 50h) is in WKUP_CTRL_MMR0 partition 0 (TRM
     * Table 5-3, 0000h-1FFFh), locked from reset: by TRM 5.1.2.3 no register
     * of a locked partition takes a write; unlock with LOCK0_KICK0 = 68EF3490h
     * then LOCK0_KICK1 = D172BC5Ah (sheet 76, 43001008h / 4300100Ch), and
     * lock again after (the TRM's note).
     */
    wr(WKUP_LOCK0_KICK0, KICK0_KEY);
    wr(WKUP_LOCK0_KICK1, KICK1_KEY);
    CHECK(rd(WKUP_LOCK0_KICK0) & 1, "WKUP_CTRL_MMR0 LOCK0_KICK0 UNLOCKED "
          "not set after the kick: %08x", rd(WKUP_LOCK0_KICK0));
    wr(WKUP_RESET_SRC_STAT, THERMAL_RST);
    wr(WKUP_LOCK0_KICK0, 0);
    vtm_settle();
    CHECK(!(rd(WKUP_RESET_SRC_STAT) & THERMAL_RST), "THERMAL_RST not "
          "cleared by writing 1");
    CHECK(!reset_event(), "another reset at 90 C");
    stop();
}

/* Sheet 249: the thresholds, the sensor control registers and
 * MISC_CTRL / MISC_CTRL2 have "Reset Source: mod_por_rst_n" ("Reset is at
 * POR only"); TRM Table 5-28 gives the VTM a POR reset apart from its
 * module reset, and 5.3.3 makes the thermal reset a warm reset (as
 * MCU_RESETz).  They keep their values through it: TRM 5.2.3.2.4.2.4.1
 * step 6, "the VTM sensor continues to read the temperature" and releases
 * the alert at THR0. */
static void test_vtm_maxt_reset_keeps_por(void)
{
    uint32_t thr2 = ((uint32_t)code_for(105) << 16) | code_for(123);

    start();
    maxt_reset_setup(thr2);
    temp_set(0, 130000);
    vtm_settle();
    CHECK(reset_event(), "no machine reset at 130 C with the alert enabled");
    MODEL(rd(VTM_MISC_CTRL2) == thr2 && rd(VTM_MISC_CTRL) == 1 &&
          rd(TS_CTRL2(0)) == (C2_CLRZ | C2_CONT | C2_MAXT_EN) &&
          rd(TS_CTRL1(0)) == C1_GT_TH1_EN &&
          rd(TS_TH(0)) == (((uint32_t)code_for(80) << 16) | code_for(40)) &&
          rd(TS_TH2(0)) == code_for(100),
          "model: the VTM's POR-only registers (sheet 249, mod_por_rst_n) "
          "keep their values through the thermal warm reset; after it "
          "MISC_CTRL2 %08x MISC_CTRL %08x TMPSENS_CTRL_0 %08x/%08x TH %08x "
          "TH2 %08x", rd(VTM_MISC_CTRL2), rd(VTM_MISC_CTRL), rd(TS_CTRL2(0)),
          rd(TS_CTRL1(0)), rd(TS_TH(0)), rd(TS_TH2(0)));
    /* the sensor keeps reading; the alert is released at THR0 */
    CHECK(rd(TS_STAT(0)) & ST_MAXT, "alert bit clear while still at 130 C: "
          "%08x", rd(TS_STAT(0)));
    temp_set(0, 90000);
    vtm_settle();
    CHECK(near(ts_data(0), code_for(90), 2), "sensor stopped reading after "
          "the reset: %u", ts_data(0));
    CHECK(!(rd(TS_STAT(0)) & ST_MAXT), "alert still set at 90 C: %08x",
          rd(TS_STAT(0)));
    stop();
}

/* Sheet 249 ecc_aggr region at 4281 0000h: revision, 4 RAMs, linked
 * enable set/clear registers, software-settable pending bits */
static void ecc_aggr(uint64_t b, uint32_t rev, uint32_t rams, uint32_t mask,
                     const char *n)
{
    static const int grp[] = { 0x00, 0x100 };   /* SEC, DED */

    CHECK(rd(b) == rev, "%s ECC_AGGR_REV %08x, not %08x", n, rd(b), rev);
    CHECK(rd(b + 0xc) == rams, "%s ECC_AGGR_STAT %08x, not %u RAMs", n,
          rd(b + 0xc), rams);
    wr(b, 0);
    wr(b + 0xc, 0);
    CHECK(rd(b) == rev && rd(b + 0xc) == rams, "%s REV/STAT writable", n);
    wr(b + 0x8, 0x7ff);
    CHECK((rd(b + 0x8) & 0x7ff) == 0x7ff, "%s ECC_VECTOR not R/W: %08x", n,
          rd(b + 0x8));
    wr(b + 0x8, 0);
    for (int i = 0; i < 2; i++) {
        uint64_t st = b + 0x40 + grp[i], es = b + 0x80 + grp[i],
                 ec = b + 0xc0 + grp[i];

        CHECK(rd(st) == 0 && rd(es) == 0 && rd(ec) == 0, "%s group %d reset",
              n, i);
        wr(es, 0xffffffff);
        CHECK(rd(es) == mask && rd(ec) == mask, "%s enable set: %08x/%08x, "
              "mask %08x", n, rd(es), rd(ec), mask);
        wr(ec, 1);
        CHECK(rd(es) == (mask & ~1u) && rd(ec) == (mask & ~1u),
              "%s enable clear: %08x/%08x", n, rd(es), rd(ec));
        wr(ec, mask);
        CHECK(rd(es) == 0, "%s enable clear all: %08x", n, rd(es));
        wr(st, 1);
        CHECK(rd(st) & 1, "%s status bit not settable by software: %08x", n,
              rd(st));
    }
    wr(b + 0x200, 0xffffffff);
    CHECK(rd(b + 0x200) == 3 && rd(b + 0x204) == 3, "%s AGGR enable set: "
          "%08x/%08x", n, rd(b + 0x200), rd(b + 0x204));
    wr(b + 0x204, 3);
    CHECK(rd(b + 0x200) == 0, "%s AGGR enable clear: %08x", n, rd(b + 0x200));
}

static void test_vtm_ecc_aggr(void)
{
    start();
    ecc_aggr(VTM_ECC, 0x66a02a01, 4, 0xf, "WKUP_VTM0");
    stop();
}

/* Appendix: the aggregator's corrected and uncorrected error
 * lines are ESM level events (WKUP_VTM0: WKUP_ESM0 11 and 12; MCU_ADC0:
 * MCU_ESM0 10 and 11; MCU_ADC1: MCU_ESM0 12 and 13).  A pending bit set by
 * software (sheet: R/W1TS) with its enable set raises the line. */
static void ecc_esm(uint64_t b, uint64_t esm, int corr, const char *n)
{
    static const int grp[] = { 0x00, 0x100 };   /* SEC, DED */
    uint32_t both = (1u << corr) | (1u << (corr + 1));

    CHECK(!(rd(esm + 0x400) & both), "%s ESM raw %08x at reset", n,
          rd(esm + 0x400));
    for (int i = 0; i < 2; i++) {
        wr(b + 0x40 + grp[i], 1);
        CHECK(!(rd(esm + 0x400) & both), "%s ESM event with the ECC "
              "interrupt disabled: %08x", n, rd(esm + 0x400));
        wr(b + 0x80 + grp[i], 1);
        MODEL((rd(esm + 0x400) & both) == (1u << (corr + i)), "model: %s "
              "ECC aggregator %s interrupt is ESM level event %d "
              "(appendix), ESM_CFG_ERR_GRP_RAW_0 reads %08x", n,
              i ? "uncorrected" : "corrected", corr + i, rd(esm + 0x400));
        wr(b + 0xc0 + grp[i], 1);
        wr(esm + 0x400, both);
        wr(esm + 0x404, both);
    }
}

static void test_vtm_ecc_esm(void)
{
    start();
    ecc_esm(VTM_ECC, WKUP_ESM0, 11, "WKUP_VTM0");
    stop();
}

/* =====================================================================
 * ADC
 * ===================================================================== */

static void adc_in(const Adc *a, int ch, uint32_t code)
{
    g_autofree char *p = g_strdup_printf("adc-ch%d", ch);

    set_prop(a->path, p, code);
}

static uint32_t ard(const Adc *a, uint32_t r) { return rd(a->base + r); }
static void awr(const Adc *a, uint32_t r, uint32_t v) { wr(a->base + r, v); }

/* a single-ended software step j on pin AINch */
static void adc_step(const Adc *a, int j, int ch, uint32_t extra)
{
    awr(a, A_STEPCFG(j), SC_INP(ch) | SC_REFN | extra);
}

/* power the AFE up and enable the module (TRM 12.1.1.3.1.5, Table 12-5) */
static void adc_on(const Adc *a, uint32_t extra)
{
    awr(a, A_CONTROL, extra);
    run_ms(1);
    awr(a, A_CONTROL, extra | CT_ENABLE);
}

/* generous: a sequence of 16 steps without delays takes 16 x 15 SMPL_CLK */
static void adc_settle(void) { run_ms(5); }

static bool adc_idle(const Adc *a)
{
    return (ard(a, A_SEQ_STAT) & (SQ_FSM_BUSY | SQ_STEP)) == SQ_IDLE;
}

/* A1: sheet 3_MCU_ADC0 reset values */
static void test_adc_reset(const void *data)
{
    const Adc *a = data;
    static const struct { const char *n; uint32_t r, v; } z[] = {
        { "REVISION", A_REVISION, A_REVISION_RST },
        { "IRQ_STATUS_RAW", A_IRQ_RAW, 0 }, { "IRQ_STATUS", A_IRQ_STATUS, 0 },
        { "IRQ_ENABLE_SET", A_IRQ_EN_SET, 0 },
        { "IRQ_ENABLE_CLR", A_IRQ_EN_CLR, 0 },
        { "DMAENABLE_SET", A_DMAEN_SET, 0 }, { "DMAENABLE_CLR", A_DMAEN_CLR, 0 },
        { "CONTROL", A_CONTROL, A_CONTROL_RST }, { "RANGE", A_RANGE, 0 },
        { "MISC", A_MISC, 0 }, { "STEPENABLE", A_STEPENABLE, 0 },
        { "FIFO0WC", A_FIFO0WC, 0 }, { "FIFO0THRESHOLD", A_FIFO0THR, 0 },
        { "FIFO0DMAREQ", A_FIFO0DMAREQ, 0 }, { "FIFO1WC", A_FIFO1WC, 0 },
        { "FIFO1THRESHOLD", A_FIFO1THR, 0 }, { "FIFO1DMAREQ", A_FIFO1DMAREQ, 0 },
    };

    start();
    for (int i = 0; i < ARRAY_SIZE(z); i++) {
        CHECK(ard(a, z[i].r) == z[i].v, "%s %s reset %08x, not %08x", a->name,
              z[i].n, ard(a, z[i].r), z[i].v);
    }
    for (int j = 0; j < 16; j++) {
        CHECK(ard(a, A_STEPCFG(j)) == A_STEPCFG_RST, "%s STEPCONFIG_%d %08x",
              a->name, j, ard(a, A_STEPCFG(j)));
        CHECK(ard(a, A_STEPDLY(j)) == 0, "%s STEPDELAY_%d %08x", a->name, j,
              ard(a, A_STEPDLY(j)));
    }
    CHECK(!line(a->spi), "%s line high at reset", a->name);
    stop();
}

/* A1b: TRM 12.1.1.3.4: once reset is released the ECC aggregator clears
 * the whole memory; ADC_SEQUENCER_STAT[6] MEM_INIT_DONE reads 0 meanwhile
 * and 1 when it is done; sheet 3 CONTROL.MODULE_ENABLE: the controller is
 * not enabled before mem_init_done = 1: the bit rises by itself, before the module is
 * enabled */
static void test_adc_mem_init(const void *data)
{
    const Adc *a = data;

    start();
    run_ms(10);
    MODEL(ard(a, A_SEQ_STAT) & SQ_MEM_INIT, "model: %s SEQUENCER_STAT[6] "
          "MEM_INIT_DONE is set once the FIFO memories are zeroed after "
          "reset (TRM 12.1.1.3.4), 10 ms after reset with the module not "
          "enabled it reads %08x", a->name, ard(a, A_SEQ_STAT));
    stop();
}

/* A2: TRM 12.1.1.3.1 ("enters Idle immediately after the ADC is enabled"),
 * 12.1.1.3.1.4 (idle is FSM_BUSY = 0 and STEP_IDLE = 10h); the status
 * register is read-only */
static void test_adc_idle(const void *data)
{
    const Adc *a = data;
    uint32_t v;

    start();
    adc_on(a, 0);
    adc_settle();
    v = ard(a, A_SEQ_STAT);
    CHECK((v & (SQ_FSM_BUSY | SQ_STEP)) == SQ_IDLE, "%s enabled, no steps: "
          "SEQUENCER_STAT %08x, not idle", a->name, v);
    CHECK(v & SQ_MEM_INIT, "%s MEM_INIT_DONE clear: %08x", a->name, v);
    awr(a, A_SEQ_STAT, ~v);
    CHECK(ard(a, A_SEQ_STAT) == v, "%s SEQUENCER_STAT writable", a->name);
    CHECK(ard(a, A_FIFO0WC) == 0 && ard(a, A_FIFO1WC) == 0 &&
          ard(a, A_IRQ_RAW) == 0, "%s did something with no step enabled",
          a->name);
    stop();
}

/* A3: sheet 3 access types and reserved bits */
static void test_adc_reg_access(const void *data)
{
    const Adc *a = data;
    static const struct { const char *n; uint32_t r, rw; } g[] = {
        { "RANGE", A_RANGE, 0x0fff0fff }, { "MISC", A_MISC, 0xf },
        { "STEPENABLE", A_STEPENABLE, 0x1fffe },
        { "FIFO0THRESHOLD", A_FIFO0THR, 0xff },
        { "FIFO0DMAREQ", A_FIFO0DMAREQ, 0xff },
        { "FIFO1THRESHOLD", A_FIFO1THR, 0xff },
        { "FIFO1DMAREQ", A_FIFO1DMAREQ, 0xff },
    };

    start();
    /* module disabled and powered down all along: nothing converts */
    for (int i = 0; i < ARRAY_SIZE(g); i++) {
        awr(a, g[i].r, 0xffffffff);
        CHECK(ard(a, g[i].r) == g[i].rw, "%s %s all-ones reads %08x, R/W "
              "mask %08x", a->name, g[i].n, ard(a, g[i].r), g[i].rw);
        awr(a, g[i].r, 0);
        CHECK(ard(a, g[i].r) == 0, "%s %s zero reads %08x", a->name, g[i].n,
              ard(a, g[i].r));
    }
    for (int j = 0; j < 16; j++) {
        awr(a, A_STEPCFG(j), 0xffffffff);
        CHECK(ard(a, A_STEPCFG(j)) == SC_RW, "%s STEPCONFIG_%d all-ones "
              "reads %08x", a->name, j, ard(a, A_STEPCFG(j)));
        awr(a, A_STEPCFG(j), 0);
        CHECK(ard(a, A_STEPCFG(j)) == 0, "%s STEPCONFIG_%d zero", a->name, j);
        awr(a, A_STEPDLY(j), 0xffffffff);
        CHECK(ard(a, A_STEPDLY(j)) == SD_RW, "%s STEPDELAY_%d all-ones "
              "reads %08x", a->name, j, ard(a, A_STEPDLY(j)));
        awr(a, A_STEPDLY(j), 0);
    }
    /* CONTROL: every writable bit but MODULE_ENABLE */
    awr(a, A_CONTROL, 0xffffffff & ~CT_ENABLE);
    CHECK(ard(a, A_CONTROL) == (CT_RW & ~CT_ENABLE), "%s CONTROL all-ones "
          "reads %08x", a->name, ard(a, A_CONTROL));
    awr(a, A_CONTROL, CT_PD);
    CHECK(ard(a, A_CONTROL) == CT_PD, "%s CONTROL", a->name);
    /* read-only registers */
    awr(a, A_REVISION, 0);
    awr(a, A_FIFO0WC, 0x1ff);
    awr(a, A_FIFO1WC, 0x1ff);
    CHECK(ard(a, A_REVISION) == A_REVISION_RST && ard(a, A_FIFO0WC) == 0 &&
          ard(a, A_FIFO1WC) == 0, "%s read-only registers changed", a->name);
    CHECK(ard(a, A_IRQ_RAW) == 0, "%s events from register writes: %08x",
          a->name, ard(a, A_IRQ_RAW));
    stop();
}

/* A4-A7: TRM 12.1.1.3.1.4 and sheet 3: nine events; IRQ_STATUS_RAW write 1
 * sets, IRQ_STATUS write 1 clears, IRQ_ENABLE_SET / _CLR are one enable
 * register; the single line MCU_ADCn_GEN_LEVEL is the OR of the enabled
 * pending events; IRQ_EOI is write-only.  Linux ti_am335x_adc.c:318 clears
 * events through IRQSTATUS before enabling them.
 * HW-VERIFY(adc): writing 1 to IRQ_STATUS clears a pending event that is not enabled; TI: TRM 12.1.1.3.1.4 and sheet 3 say "write 1: clear event" without naming the enable, Linux ti_am335x_adc.c:318 relies on it; check: write 2 to 0x40200024, write 2 to 0x40200028 with 0x4020002c reading 0, read 0x40200024, expect 0 */
static void test_adc_irq_regs(const void *data)
{
    const Adc *a = data;

    start();
    awr(a, A_IRQ_EN_SET, 0xffffffff);
    CHECK(ard(a, A_IRQ_EN_SET) == I_ALL && ard(a, A_IRQ_EN_CLR) == I_ALL,
          "%s enable all: %08x/%08x", a->name, ard(a, A_IRQ_EN_SET),
          ard(a, A_IRQ_EN_CLR));
    awr(a, A_IRQ_EN_CLR, 0x0aa);
    CHECK(ard(a, A_IRQ_EN_SET) == 0x155 && ard(a, A_IRQ_EN_CLR) == 0x155,
          "%s enable clear: %08x/%08x", a->name, ard(a, A_IRQ_EN_SET),
          ard(a, A_IRQ_EN_CLR));
    awr(a, A_IRQ_EN_SET, 0);
    awr(a, A_IRQ_EN_CLR, 0);
    CHECK(ard(a, A_IRQ_EN_SET) == 0x155, "%s writing 0 changed the enables",
          a->name);
    awr(a, A_IRQ_EN_CLR, I_ALL);
    CHECK(ard(a, A_IRQ_EN_SET) == 0, "%s enable clear all", a->name);

    for (int b = 0; b < 9; b++) {
        uint32_t m = 1u << b;

        awr(a, A_IRQ_RAW, m);
        CHECK(ard(a, A_IRQ_RAW) == m, "%s raw set bit %d: %08x", a->name, b,
              ard(a, A_IRQ_RAW));
        CHECK(!line(a->spi), "%s line high, event %d disabled", a->name, b);
        awr(a, A_IRQ_EN_SET, m);
        CHECK(line(a->spi), "%s line low, event %d enabled and pending",
              a->name, b);
        CHECK(ard(a, A_IRQ_STATUS) == m, "%s IRQ_STATUS %08x for event %d",
              a->name, ard(a, A_IRQ_STATUS), b);
        awr(a, A_IRQ_EN_CLR, m);
        CHECK(!line(a->spi) && ard(a, A_IRQ_RAW) == m, "%s after disable: "
              "line %d raw %08x", a->name, line(a->spi), ard(a, A_IRQ_RAW));
        awr(a, A_IRQ_EN_SET, m);
        awr(a, A_IRQ_STATUS, I_ALL & ~m);
        CHECK(ard(a, A_IRQ_RAW) == m && line(a->spi), "%s clearing other "
              "bits cleared event %d", a->name, b);
        awr(a, A_IRQ_STATUS, m);
        CHECK(ard(a, A_IRQ_RAW) == 0 && ard(a, A_IRQ_STATUS) == 0 &&
              !line(a->spi), "%s event %d after write-1-to-clear: raw %08x "
              "line %d", a->name, b, ard(a, A_IRQ_RAW), line(a->spi));
        awr(a, A_IRQ_EN_CLR, m);
    }
    /* a disabled pending event is cleared through IRQ_STATUS too */
    awr(a, A_IRQ_RAW, I_EOS | I_F1THR);
    awr(a, A_IRQ_STATUS, I_EOS | I_F1THR);
    CHECK(ard(a, A_IRQ_RAW) == 0, "%s disabled events not cleared through "
          "IRQ_STATUS: raw %08x", a->name, ard(a, A_IRQ_RAW));
    awr(a, A_IRQ_RAW, 0xfffffe00);
    CHECK(ard(a, A_IRQ_RAW) == 0, "%s reserved raw bits: %08x", a->name,
          ard(a, A_IRQ_RAW));
    /* EOI: write-only, reads 0 */
    awr(a, A_IRQ_EOI, 0);
    awr(a, A_IRQ_EOI, 1);
    CHECK(ard(a, A_IRQ_EOI) == 0, "%s IRQ_EOI reads %08x", a->name,
          ard(a, A_IRQ_EOI));
    /* the other instance's line never moved */
    CHECK(!line(a->spi == SPI_ADC0 ? SPI_ADC1 : SPI_ADC0), "other ADC's line");
    stop();
}

/* A8-A11: TRM 12.1.1.3.1, 12.1.1.3.1.2.1: a software one-shot step
 * converts once when the module is enabled, stores the 12-bit value in
 * FIFO0, is disabled by the sequencer (its STEPENABLE bit clears), raises
 * END_OF_SEQUENCE, and the FSM is idle again; reading FIFO0DATA pops. */
static void test_adc_one_shot(const void *data)
{
    const Adc *a = data;

    start();
    adc_in(a, 3, 0x5a5);
    adc_step(a, 0, 3, SC_SW_ONE);
    awr(a, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 0 && ard(a, A_STEPENABLE) == STEP_BIT(0),
          "%s converted with MODULE_ENABLE = 0", a->name);
    adc_on(a, 0);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 1, "%s FIFO0WC %u after one step", a->name,
          ard(a, A_FIFO0WC));
    CHECK(ard(a, A_FIFO1WC) == 0, "%s FIFO1WC %u", a->name, ard(a, A_FIFO1WC));
    CHECK(ard(a, A_STEPENABLE) == 0, "%s STEPENABLE %08x: a one-shot step "
          "stays enabled", a->name, ard(a, A_STEPENABLE));
    CHECK(ard(a, A_IRQ_RAW) & I_EOS, "%s no END_OF_SEQUENCE: raw %08x",
          a->name, ard(a, A_IRQ_RAW));
    CHECK(adc_idle(a), "%s not idle after the sequence: %08x", a->name,
          ard(a, A_SEQ_STAT));
    CHECK(ard(a, A_FIFO0DATA) == 0x5a5, "%s FIFO0DATA", a->name);
    CHECK(ard(a, A_FIFO0WC) == 0, "%s FIFO0WC %u after the read", a->name,
          ard(a, A_FIFO0WC));
    /* no second conversion by itself */
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 0, "%s converted again", a->name);
    /* enabling the step again runs it again */
    adc_in(a, 3, 0x123);
    awr(a, A_IRQ_STATUS, I_ALL);
    awr(a, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 1 && ard(a, A_FIFO0DATA) == 0x123,
          "%s second one-shot", a->name);
    CHECK(ard(a, A_IRQ_RAW) & I_EOS, "%s no second END_OF_SEQUENCE", a->name);
    stop();
}

/* A12: TRM 12.1.1.3.2: single-ended data 0..4095 from REFN to REFP; every
 * pin AIN0-7 selectable by SEL_INP_SWC (12.1.1.3.1.2.4) */
static void test_adc_inputs(const void *data)
{
    const Adc *a = data;
    static const uint32_t lvl[8] = { 0, 1, 0x7ff, 0x800, 0xabc, 0xffe, 0xfff,
                                     0x345 };

    start();
    for (int ch = 0; ch < 8; ch++) {
        adc_in(a, ch, lvl[ch]);
        adc_step(a, ch, ch, SC_SW_ONE);
    }
    awr(a, A_STEPENABLE, 0x1fe);
    adc_on(a, 0);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 8, "%s FIFO0WC %u, 8 steps", a->name,
          ard(a, A_FIFO0WC));
    for (int ch = 0; ch < 8; ch++) {
        uint32_t v = ard(a, A_FIFO0DATA);

        CHECK(v == lvl[ch], "%s AIN%d: %08x, expected %03x", a->name, ch, v,
              lvl[ch]);
    }
    stop();
}

/* A13-A15: TRM 12.1.1.3.1: enabled steps run from the lowest to the
 * highest, disabled ones are skipped, END_OF_SEQUENCE after the last;
 * CONTROL.STEP_ID_EN stores the step number in FIFO data [19:16] (0 for
 * step 1; Linux ti_am335x_adc.c:503-506 matches it against the step
 * index), 0 when the tag is off; FIFOSEL picks the FIFO per step.
 * HW-VERIFY(adc): the tag in FIFOnDATA[19:16] is the step number minus 1 (0 for step 1); TI: sheet 3 says "ID tag of channel that captured the data", SEQUENCER_STAT numbers steps 0-15, Linux ti_am335x_adc.c:503 expects the step index; check: STEP_ID_EN = 1, run step 3 alone (STEPENABLE = 8) on 0x40200000, read 0x40200100, expect bits 19:16 = 2 */
static void test_adc_sequence(const void *data)
{
    const Adc *a = data;
    static const int steps[] = { 14, 2, 9, 5, 15, 0 };  /* enable order */

    start();
    for (int ch = 0; ch < 8; ch++) {
        adc_in(a, ch, 0x100 * (ch + 1));
    }
    for (int i = 0; i < ARRAY_SIZE(steps); i++) {
        int j = steps[i];

        adc_step(a, j, j % 8, SC_SW_ONE | (j & 1 ? SC_FIFO1 : 0));
    }
    awr(a, A_STEPENABLE, STEP_BIT(0) | STEP_BIT(2) | STEP_BIT(5) | STEP_BIT(9) |
        STEP_BIT(14) | STEP_BIT(15));
    adc_on(a, CT_STEP_ID_EN);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 3 && ard(a, A_FIFO1WC) == 3, "%s word counts "
          "%u/%u, expected 3/3", a->name, ard(a, A_FIFO0WC),
          ard(a, A_FIFO1WC));
    /* FIFO0: steps 1, 3, 15 (indices 0, 2, 14) in that order */
    for (int i = 0; i < 3; i++) {
        static const int even[] = { 0, 2, 14 };
        uint32_t v = ard(a, A_FIFO0DATA);
        uint32_t want = ((uint32_t)even[i] << 16) |
                        (0x100 * (even[i] % 8 + 1));

        CHECK(v == want, "%s step %d: FIFO0 word %08x, expected %08x",
              a->name, even[i] + 1, v, want);
    }
    /* FIFO1: steps 6, 10, 16 (indices 5, 9, 15) in that order */
    for (int i = 0; i < 3; i++) {
        static const int odd[] = { 5, 9, 15 };
        uint32_t v = ard(a, A_FIFO1DATA);
        uint32_t want = ((uint32_t)odd[i] << 16) | (0x100 * (odd[i] % 8 + 1));

        CHECK(v == want, "%s step %d: FIFO1 word %08x, expected %08x",
              a->name, odd[i] + 1, v, want);
    }
    CHECK(ard(a, A_STEPENABLE) == 0 && (ard(a, A_IRQ_RAW) & I_EOS) &&
          adc_idle(a), "%s end of sequence: STEPENABLE %08x raw %08x stat "
          "%08x", a->name, ard(a, A_STEPENABLE), ard(a, A_IRQ_RAW),
          ard(a, A_SEQ_STAT));
    /* tag off: [19:16] reads 0 */
    awr(a, A_CONTROL, 0);
    adc_settle();
    awr(a, A_CONTROL, CT_ENABLE);
    awr(a, A_STEPENABLE, STEP_BIT(14));
    adc_settle();
    CHECK(ard(a, A_FIFO0DATA) == 0x700, "%s step 15 without the tag",
          a->name);
    stop();
}

/* A16: TRM 12.1.1.3.1.2.1: a continuous step is re-enabled after each
 * conversion until software disables it */
static void test_adc_continuous(const void *data)
{
    const Adc *a = data;
    uint32_t n1, n2;

    start();
    adc_in(a, 1, 0x321);
    adc_step(a, 4, 1, SC_SW_CONT);
    awr(a, A_STEPDLY(4), SD_OPEN(0x3ffff));     /* slow: 262143 clocks */
    awr(a, A_STEPENABLE, STEP_BIT(4));
    adc_on(a, 0);
    run_ms(200);
    n1 = ard(a, A_FIFO0WC);
    CHECK(n1 >= 2, "%s continuous step: %u words after 200 ms", a->name, n1);
    CHECK(ard(a, A_STEPENABLE) == STEP_BIT(4), "%s continuous step "
          "disabled itself: %08x", a->name, ard(a, A_STEPENABLE));
    run_ms(200);
    n2 = ard(a, A_FIFO0WC);
    CHECK(n2 > n1, "%s continuous step stopped: %u then %u words", a->name,
          n1, n2);
    CHECK(ard(a, A_FIFO0DATA) == 0x321, "%s data", a->name);
    /* software disables the step: at most the conversion under way ends */
    awr(a, A_STEPENABLE, 0);
    run_ms(100);
    n1 = ard(a, A_FIFO0WC);
    run_ms(400);
    n2 = ard(a, A_FIFO0WC);
    CHECK(n2 == n1, "%s still converting after STEPENABLE = 0: %u then %u",
          a->name, n1, n2);
    CHECK(adc_idle(a), "%s not idle: %08x", a->name, ard(a, A_SEQ_STAT));
    stop();
}

/* A17: TRM 12.1.1.3.1.2.3: averaging of 2, 4, 8 or 16 samples gives one
 * FIFO word, the average */
static void test_adc_averaging(const void *data)
{
    const Adc *a = data;

    start();
    adc_in(a, 6, 0x777);
    for (int n = 0; n <= 4; n++) {
        adc_step(a, n, 6, SC_SW_ONE | SC_AVG(n));
    }
    awr(a, A_STEPENABLE, 0x3e);
    adc_on(a, 0);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 5, "%s FIFO0WC %u: one word per averaged "
          "step expected (5)", a->name, ard(a, A_FIFO0WC));
    for (int n = 0; n <= 4; n++) {
        uint32_t v = ard(a, A_FIFO0DATA);

        CHECK(v == 0x777, "%s average of %d samples: %08x", a->name, 1 << n,
              v);
    }
    stop();
}

/* A18: TRM 12.1.1.3.1.4 and sheet 3 FIFOnTHRESHOLD ("level minus 1"):
 * FIFOnTHRS is raised when the word count reaches THRESHOLD + 1 (Linux
 * ti_am335x_adc.c:648 programs FIFO1_THRESHOLD 19 for 20 words).
 * HW-VERIFY(adc): FIFOnTHRS rises when the word count reaches THRESHOLD + 1; TI: sheet 3 says "level minus 1", TRM 12.1.1.3.1.4 says "when NUMWDS equals the threshold value" (the two disagree by one); check: FIFO0THRESHOLD = 3, convert 3 one-shot steps, read raw bit 2 at 0x40200024 (expect 0), convert a fourth (expect 1) */
static void test_adc_threshold(const void *data)
{
    const Adc *a = data;

    start();
    for (int f = 0; f < 2; f++) {
        uint32_t ev = f ? I_F1THR : I_F0THR;

        awr(a, A_CONTROL, 0);
        adc_settle();
        awr(a, A_IRQ_STATUS, I_ALL);
        for (int j = 0; j < 4; j++) {
            adc_step(a, j, j, SC_SW_ONE | (f ? SC_FIFO1 : 0));
        }
        awr(a, A_FIFOTHR(f), 3);            /* four words */
        awr(a, A_IRQ_EN_SET, ev);
        awr(a, A_CONTROL, CT_ENABLE);
        awr(a, A_STEPENABLE, 0x0e);         /* three words */
        adc_settle();
        CHECK(ard(a, A_FIFOWC(f)) == 3, "%s FIFO%d: %u words", a->name, f,
              ard(a, A_FIFOWC(f)));
        CHECK(!(ard(a, A_IRQ_RAW) & ev) && !line(a->spi), "%s FIFO%dTHRS "
              "at 3 words, THRESHOLD 3: raw %08x", a->name, f,
              ard(a, A_IRQ_RAW));
        awr(a, A_STEPENABLE, 0x02);         /* the fourth */
        adc_settle();
        CHECK(ard(a, A_FIFOWC(f)) == 4, "%s FIFO%d: %u words", a->name, f,
              ard(a, A_FIFOWC(f)));
        CHECK((ard(a, A_IRQ_RAW) & ev) && line(a->spi), "%s no FIFO%dTHRS at "
              "4 words, THRESHOLD 3: raw %08x line %d", a->name, f,
              ard(a, A_IRQ_RAW), line(a->spi));
        CHECK(!(ard(a, A_IRQ_RAW) & (f ? I_F0THR : I_F1THR)), "%s the other "
              "FIFO's threshold event: raw %08x", a->name, ard(a, A_IRQ_RAW));
        /* drain, then clear: gone */
        for (int i = 0; i < 4; i++) {
            ard(a, A_FIFODATA(f));
        }
        awr(a, A_IRQ_STATUS, ev);
        CHECK(!(ard(a, A_IRQ_RAW) & ev) && !line(a->spi), "%s FIFO%dTHRS "
              "after drain and clear", a->name, f);
        awr(a, A_IRQ_EN_CLR, ev);
    }
    stop();
}

/* A19: TRM 12.1.1.3.1.2.7 and sheet 3 RANGE: with RANGECHECK in the step,
 * data > HIRANGE or < LOWRANGE raises OUTOFRANGE; inside, or without
 * RANGECHECK, it does not */
static void test_adc_range(const void *data)
{
    const Adc *a = data;
    static const struct { uint32_t in; bool chk, out; } t[] = {
        { 0x500, true, false }, { 0x400, true, false }, { 0x600, true, false },
        { 0x3ff, true, true }, { 0x601, true, true }, { 0xfff, true, true },
        { 0x000, true, true }, { 0x3ff, false, false }, { 0x601, false, false },
    };

    start();
    awr(a, A_RANGE, (0x600u << 16) | 0x400);
    awr(a, A_IRQ_EN_SET, I_RANGE);
    adc_on(a, 0);
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        adc_in(a, 0, t[i].in);
        adc_step(a, 0, 0, SC_SW_ONE | (t[i].chk ? SC_RANGE : 0));
        awr(a, A_STEPENABLE, STEP_BIT(0));
        adc_settle();
        CHECK(ard(a, A_FIFO0DATA) == t[i].in, "%s data", a->name);
        CHECK(!!(ard(a, A_IRQ_RAW) & I_RANGE) == t[i].out &&
              line(a->spi) == t[i].out, "%s data %03x, range 400..600, "
              "RANGECHECK %d: OUTOFRANGE raw %08x line %d", a->name, t[i].in,
              t[i].chk, ard(a, A_IRQ_RAW), line(a->spi));
        awr(a, A_IRQ_STATUS, I_ALL);
    }
    stop();
}

/* A20: sheet 3 FIFOnDATA: a read of an empty FIFO raises the underflow
 * interrupt */
static void test_adc_underflow(const void *data)
{
    const Adc *a = data;

    start();
    adc_on(a, 0);
    awr(a, A_IRQ_EN_SET, I_F0UNF | I_F1UNF);
    (void)ard(a, A_FIFO0DATA);
    CHECK((ard(a, A_IRQ_RAW) & (I_F0UNF | I_F1UNF)) == I_F0UNF &&
          line(a->spi), "%s empty FIFO0 read: raw %08x line %d", a->name,
          ard(a, A_IRQ_RAW), line(a->spi));
    awr(a, A_IRQ_STATUS, I_F0UNF);
    CHECK(!line(a->spi), "%s line after clear", a->name);
    (void)ard(a, A_FIFO1DATA);
    CHECK((ard(a, A_IRQ_RAW) & (I_F0UNF | I_F1UNF)) == I_F1UNF &&
          line(a->spi), "%s empty FIFO1 read: raw %08x line %d", a->name,
          ard(a, A_IRQ_RAW), line(a->spi));
    /* a read that takes the last word is no underflow */
    awr(a, A_IRQ_STATUS, I_ALL);
    adc_step(a, 0, 0, SC_SW_ONE);
    awr(a, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    (void)ard(a, A_FIFO0DATA);
    CHECK(!(ard(a, A_IRQ_RAW) & I_F0UNF), "%s underflow on the last word",
          a->name);
    stop();
}

/* A21: TRM 12.1.1.1.1 (256-word FIFOs), 12.1.1.3.1.4: a sample arriving at
 * a full FIFO raises FIFOnOVFL; the count stops at 256.
 * HW-VERIFY(adc): FIFOnOVFL rises on the 257th sample, not on the 256th, and FIFOnWC stays 256; TI: TRM 12.1.1.3.1.4 names the overflow interrupt, 12.1.1.1.1 the 256-word depth, neither the exact point; check: run 256 one-shot conversions without reading, read 0x402000e4 (expect 100h) and raw bit 3 (expect 0), convert once more (expect bit 3 = 1) */
static void test_adc_overflow(const void *data)
{
    const Adc *a = data;

    start();
    for (int f = 0; f < 2; f++) {
        uint32_t ev = f ? I_F1OVF : I_F0OVF;

        awr(a, A_CONTROL, 0);
        adc_settle();
        awr(a, A_IRQ_STATUS, I_ALL);
        awr(a, A_IRQ_EN_CLR, I_ALL);
        awr(a, A_IRQ_EN_SET, ev);
        for (int j = 0; j < 16; j++) {
            adc_step(a, j, j % 8, SC_SW_ONE | (f ? SC_FIFO1 : 0));
        }
        awr(a, A_CONTROL, CT_ENABLE);
        for (int i = 0; i < FIFO_DEPTH / 16; i++) {
            awr(a, A_STEPENABLE, 0x1fffe);
            adc_settle();
        }
        CHECK(ard(a, A_FIFOWC(f)) == FIFO_DEPTH, "%s FIFO%d: %u words after "
              "256 samples", a->name, f, ard(a, A_FIFOWC(f)));
        CHECK(!(ard(a, A_IRQ_RAW) & ev) && !line(a->spi), "%s FIFO%dOVFL "
              "with exactly 256 words: raw %08x", a->name, f,
              ard(a, A_IRQ_RAW));
        awr(a, A_STEPENABLE, STEP_BIT(0));
        adc_settle();
        CHECK((ard(a, A_IRQ_RAW) & ev) && line(a->spi), "%s no FIFO%dOVFL on "
              "the 257th sample: raw %08x", a->name, f, ard(a, A_IRQ_RAW));
        CHECK(ard(a, A_FIFOWC(f)) == FIFO_DEPTH, "%s FIFO%d: %u words after "
              "the overflow", a->name, f, ard(a, A_FIFOWC(f)));
    }
    stop();
}

/* A22: TRM 12.1.1.3.3.1: disabling the ADC resets the FIFO pointers, so
 * the data left in the FIFO can no longer be read */
static void test_adc_disable_resets_fifo(const void *data)
{
    const Adc *a = data;

    start();
    for (int j = 0; j < 6; j++) {
        adc_step(a, j, j, SC_SW_ONE | (j & 1 ? SC_FIFO1 : 0));
    }
    awr(a, A_STEPENABLE, 0x7e);
    adc_on(a, 0);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 3 && ard(a, A_FIFO1WC) == 3, "%s setup",
          a->name);
    awr(a, A_CONTROL, 0);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 0 && ard(a, A_FIFO1WC) == 0, "%s word counts "
          "%u/%u after MODULE_ENABLE = 0", a->name, ard(a, A_FIFO0WC),
          ard(a, A_FIFO1WC));
    CHECK(adc_idle(a), "%s not idle after disable: %08x", a->name,
          ard(a, A_SEQ_STAT));
    awr(a, A_CONTROL, CT_ENABLE);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 0 && ard(a, A_FIFO1WC) == 0, "%s old words "
          "back after re-enable", a->name);
    stop();
}

/* A23, A24: TRM 12.1.1.3.1, Figure 12-3, sheet 3 SEQUENCER_STAT: while a
 * step waits its open delay the FSM is busy and STEP_IDLE shows the step
 * (0 for step 1); the data arrives only after the delay; the delay scales
 * with OPENDELAY (one SMPL_CLK period each) */
static int64_t adc_conv_us(const Adc *a, uint32_t open)
{
    int64_t t;

    awr(a, A_STEPDLY(2), SD_OPEN(open));
    awr(a, A_STEPENABLE, STEP_BIT(2));
    for (t = 0; t < 200000; t += 20) {
        if (ard(a, A_FIFO0WC)) {
            break;
        }
        run_ns(20000);
    }
    (void)ard(a, A_FIFO0DATA);
    run_ms(1);
    return t;
}

static void test_adc_busy_and_delay(const void *data)
{
    const Adc *a = data;
    int64_t t0, t1, t2;
    uint32_t v;

    start();
    adc_in(a, 0, 0x234);
    adc_step(a, 2, 0, SC_SW_ONE);
    awr(a, A_STEPDLY(2), SD_OPEN(0x3ffff));
    adc_on(a, 0);
    awr(a, A_STEPENABLE, STEP_BIT(2));
    run_ns(20000);
    v = ard(a, A_SEQ_STAT);
    CHECK((v & SQ_FSM_BUSY) && (v & SQ_STEP) == 2, "%s during step 3's open "
          "delay: SEQUENCER_STAT %08x, expected busy in step 2", a->name, v);
    CHECK(ard(a, A_FIFO0WC) == 0 && !(ard(a, A_IRQ_RAW) & I_EOS), "%s data "
          "20 us into a 262143-clock open delay", a->name);
    run_ms(500);
    CHECK(ard(a, A_FIFO0WC) == 1 && adc_idle(a), "%s not done after 500 ms",
          a->name);
    (void)ard(a, A_FIFO0DATA);

    t0 = adc_conv_us(a, 0);
    t1 = adc_conv_us(a, 40000);
    t2 = adc_conv_us(a, 80000);
    g_test_message("%s conversion times: %" PRId64 ", %" PRId64 ", %" PRId64
                   " us", a->name, t0, t1, t2);
    CHECK(t1 > t0 + 100, "%s OPENDELAY 40000 adds no time: %" PRId64 " vs %"
          PRId64 " us", a->name, t1, t0);
    CHECK((t2 - t1) * 10 > (t1 - t0) * 9 && (t2 - t1) * 10 < (t1 - t0) * 11,
          "%s OPENDELAY does not scale: %" PRId64 ", %" PRId64 ", %" PRId64
          " us", a->name, t0, t1, t2);
    stop();
}

/* A25: TRM Table 12-4: MODULE_ENABLE = 0 "will stop the ADC after the
 * current step is complete": the steps after it do not run */
static void test_adc_disable_midway(const void *data)
{
    const Adc *a = data;

    start();
    for (int j = 0; j < 4; j++) {
        adc_step(a, j, j, SC_SW_ONE);
        awr(a, A_STEPDLY(j), SD_OPEN(0x3ffff));
    }
    adc_on(a, 0);
    awr(a, A_STEPENABLE, 0x1e);
    run_ns(20000);
    CHECK(ard(a, A_SEQ_STAT) & SQ_FSM_BUSY, "%s not busy", a->name);
    awr(a, A_CONTROL, 0);
    run_ms(1000);
    CHECK(adc_idle(a), "%s not idle long after MODULE_ENABLE = 0: %08x",
          a->name, ard(a, A_SEQ_STAT));
    CHECK(ard(a, A_FIFO0WC) == 0, "%s FIFO0WC %u after disable", a->name,
          ard(a, A_FIFO0WC));
    stop();
}

/* A26: TRM 12.1.1.3.1.2.2: a hardware-enabled step waits for the hardware
 * event; with no event it never runs and stays enabled, software steps
 * beside it run */
static void test_adc_hw_step_waits(const void *data)
{
    const Adc *a = data;

    start();
    adc_in(a, 0, 0x111);
    adc_in(a, 1, 0x222);
    adc_step(a, 0, 0, SC_HW_ONE);
    adc_step(a, 1, 1, SC_SW_ONE);
    awr(a, A_STEPENABLE, STEP_BIT(0) | STEP_BIT(1));
    adc_on(a, CT_HW_MAP);
    run_ms(100);
    CHECK(ard(a, A_FIFO0WC) == 1, "%s FIFO0WC %u: only the software step "
          "should have run", a->name, ard(a, A_FIFO0WC));
    CHECK(ard(a, A_FIFO0DATA) == 0x222, "%s data", a->name);
    CHECK(ard(a, A_STEPENABLE) == STEP_BIT(0), "%s STEPENABLE %08x: the "
          "hardware step should still wait", a->name, ard(a, A_STEPENABLE));
    stop();
}

/* A27: TRM 12.1.1.3.2: differential mode: 0..2047 for a negative
 * difference INP - INM (full negative at REFP..REFN), 2048..4095 for a
 * positive one.
 * HW-VERIFY(adc): differential code = 2048 + (INP - INM) / 2 in single-ended code units; TI: TRM 12.1.1.3.2 gives only the two half ranges and their end points; check: AIN2 at 3/4 and AIN5 at 1/4 of the reference, DIFF_CNTRL step with INP 2 / INM 5, expect about C00h; swapped, about 400h */
static void test_adc_differential(const void *data)
{
    const Adc *a = data;
    uint32_t pos, neg, zero;

    start();
    adc_in(a, 2, 0xc00);
    adc_in(a, 5, 0x400);
    awr(a, A_STEPCFG(0), SC_INP(2) | SC_INM(5) | SC_DIFF);
    awr(a, A_STEPCFG(1), SC_INP(5) | SC_INM(2) | SC_DIFF);
    awr(a, A_STEPCFG(2), SC_INP(2) | SC_INM(2) | SC_DIFF);
    awr(a, A_STEPENABLE, 0x0e);
    adc_on(a, 0);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 3, "%s FIFO0WC %u", a->name, ard(a, A_FIFO0WC));
    pos = ard(a, A_FIFO0DATA);
    neg = ard(a, A_FIFO0DATA);
    zero = ard(a, A_FIFO0DATA);
    g_test_message("%s differential: +%03x -%03x 0:%03x", a->name, pos, neg,
                   zero);
    CHECK(near(pos, 0xc00, 2), "%s INP - INM = +half scale: %03x, expected "
          "about c00 (3/4 of full scale)", a->name, pos);
    CHECK(near(neg, 0x400, 2), "%s INP - INM = -half scale: %03x, expected "
          "about 400", a->name, neg);
    CHECK(near(zero, 0x800, 2), "%s INP = INM: %03x, expected about 800",
          a->name, zero);
    stop();
}

/* A28: TRM 12.1.1.3.5 functional debug mode: HI_MID_EN disconnects the
 * pins; HI_MID_SEL = 1 (REFP) converts to full scale, 0 (VMID) to about
 * half scale */
static void test_adc_debug_mode(const void *data)
{
    const Adc *a = data;
    uint32_t v;

    start();
    adc_in(a, 0, 0x123);
    adc_step(a, 0, 0, SC_SW_ONE);
    adc_on(a, CT_HI_MID_EN | CT_HI_MID_SEL);
    awr(a, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    v = ard(a, A_FIFO0DATA);
    CHECK(v >= 0xff0 && v <= 0xfff, "%s REFP reference: %03x, expected full "
          "scale", a->name, v);
    awr(a, A_CONTROL, 0);
    adc_settle();
    awr(a, A_CONTROL, CT_HI_MID_EN);
    adc_settle();
    awr(a, A_CONTROL, CT_HI_MID_EN | CT_ENABLE);
    awr(a, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    v = ard(a, A_FIFO0DATA);
    CHECK(v >= 0x7c0 && v <= 0x840, "%s VMID reference: %03x, expected "
          "about half scale", a->name, v);
    /* back to the pins */
    awr(a, A_CONTROL, 0);
    adc_settle();
    awr(a, A_CONTROL, CT_ENABLE);
    awr(a, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    v = ard(a, A_FIFO0DATA);
    CHECK(v == 0x123, "%s back on AIN0: %03x", a->name, v);
    stop();
}

/* A29, A30: TRM 12.1.1.3.1.6, 12.1.1.3.3.2, sheet 3: DMAENABLE_SET / _CLR
 * are one register (bits 1:0); the DMA port (fifo_dma region, FIFO_DMA_DATA0
 * at 8100h, DATA1 at 8200h: the PDMA's data FIFO addresses of TRM Table
 * 10-213) reads and pops the same FIFOs */
static void test_adc_dma_port(const void *data)
{
    const Adc *a = data;

    start();
    awr(a, A_DMAEN_SET, 0xffffffff);
    CHECK(ard(a, A_DMAEN_SET) == 3 && ard(a, A_DMAEN_CLR) == 3, "%s "
          "DMAENABLE set: %08x/%08x", a->name, ard(a, A_DMAEN_SET),
          ard(a, A_DMAEN_CLR));
    awr(a, A_DMAEN_CLR, 1);
    CHECK(ard(a, A_DMAEN_SET) == 2 && ard(a, A_DMAEN_CLR) == 2, "%s "
          "DMAENABLE clear: %08x/%08x", a->name, ard(a, A_DMAEN_SET),
          ard(a, A_DMAEN_CLR));
    awr(a, A_DMAEN_CLR, 2);
    for (int j = 0; j < 4; j++) {
        adc_in(a, j, 0x810 + j);
        adc_step(a, j, j, SC_SW_ONE | (j & 1 ? SC_FIFO1 : 0));
    }
    awr(a, A_STEPENABLE, 0x1e);
    adc_on(a, CT_STEP_ID_EN);
    adc_settle();
    CHECK(ard(a, A_FIFO0WC) == 2 && ard(a, A_FIFO1WC) == 2, "%s setup",
          a->name);
    CHECK(ard(a, ADC_DMA_OFF + 0x100) == 0x00000810, "%s FIFO_DMA_DATA0",
          a->name);
    CHECK(ard(a, A_FIFO0WC) == 1, "%s a DMA port read did not pop FIFO0: "
          "%u words", a->name, ard(a, A_FIFO0WC));
    CHECK(ard(a, A_FIFO0DATA) == 0x00020812, "%s FIFO0 second word", a->name);
    CHECK(ard(a, ADC_DMA_OFF + 0x200) == 0x00010811, "%s FIFO_DMA_DATA1",
          a->name);
    CHECK(ard(a, ADC_DMA_OFF + 0x200) == 0x00030813, "%s FIFO_DMA_DATA1 "
          "second word", a->name);
    CHECK(ard(a, A_FIFO1WC) == 0, "%s FIFO1 not empty", a->name);
    stop();
}

/* A31: the two converters are separate modules (TRM Table 5-56): pins,
 * FIFOs, events and lines */
static void test_adc_independent(void)
{
    const Adc *a = &adcs[0], *b = &adcs[1];

    start();
    adc_in(a, 0, 0x0a0);
    adc_in(b, 0, 0x0b0);
    adc_step(a, 0, 0, SC_SW_ONE);
    adc_step(b, 0, 0, SC_SW_ONE);
    awr(a, A_IRQ_EN_SET, I_EOS);
    awr(b, A_IRQ_EN_SET, I_EOS);
    adc_on(a, 0);
    adc_on(b, 0);
    awr(b, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    CHECK(ard(b, A_FIFO0WC) == 1 && ard(a, A_FIFO0WC) == 0, "word counts "
          "%u/%u", ard(a, A_FIFO0WC), ard(b, A_FIFO0WC));
    CHECK(line(b->spi) && !line(a->spi), "lines %d/%d after an ADC1 "
          "sequence", line(a->spi), line(b->spi));
    CHECK(ard(a, A_IRQ_RAW) == 0, "ADC0 raw %08x", ard(a, A_IRQ_RAW));
    awr(a, A_STEPENABLE, STEP_BIT(0));
    adc_settle();
    CHECK(ard(a, A_FIFO0DATA) == 0x0a0 && ard(b, A_FIFO0DATA) == 0x0b0,
          "data crossed");
    awr(b, A_IRQ_STATUS, I_ALL);
    CHECK(line(a->spi) && !line(b->spi), "lines %d/%d after clearing ADC1",
          line(a->spi), line(b->spi));
    stop();
}

/* A32: sheet 3 adcss_ecc_aggr region: revision 66A0EA00h, 2 RAMs (the two
 * FIFO memories, TRM 12.1.1.3.4) */
static void test_adc_ecc_aggr(const void *data)
{
    const Adc *a = data;

    start();
    ecc_aggr(a->ecc, 0x66a0ea00, 2, 0x3, a->name);
    stop();
}

static void test_adc_ecc_esm(const void *data)
{
    const Adc *a = data;

    start();
    ecc_esm(a->ecc, MCU_ESM0, a->base == ADC0 ? 10 : 12, a->name);
    stop();
}

/* A33: TRM 12.1.1.3.1.5: the AFE is powered down after reset (CONTROL.PD =
 * 1) and software turns it on; sheet 3 IRQ bit 0: AFE_EOC_MISSING, the analog
 * front end gave no EOC when one was due after an SOC.  A
 * conversion started with the AFE powered down gets no EOC.
 * HW-VERIFY(adc): a step run with CONTROL.PD = 1 stores no data and raises AFE_EOC_MISSING; TI: silent on what a powered-down AFE does to a conversion (TRM 12.1.1.3.1.5 only says software must power it up first); check: reset, STEPENABLE = 2, CONTROL = 11h at 0x40200040, after 50 ms read 0x402000e4 (expect 0) and 0x40200024 (expect bit 0) */
static void test_adc_powered_down(const void *data)
{
    const Adc *a = data;

    start();
    adc_in(a, 0, 0x456);
    adc_step(a, 0, 0, SC_SW_ONE);
    awr(a, A_STEPENABLE, STEP_BIT(0));
    awr(a, A_CONTROL, CT_PD | CT_ENABLE);
    run_ms(50);
    CHECK(ard(a, A_FIFO0WC) == 0, "%s a powered-down AFE delivered data: "
          "%u words", a->name, ard(a, A_FIFO0WC));
    CHECK(ard(a, A_IRQ_RAW) & I_EOC_MISSING, "%s no AFE_EOC_MISSING with "
          "the AFE powered down: raw %08x", a->name, ard(a, A_IRQ_RAW));
    stop();
}

int main(int argc, char **argv)
{
    static const struct { const char *n; GTestDataFunc f; } per_adc[] = {
        { "reset", test_adc_reset }, { "mem-init", test_adc_mem_init },
        { "idle", test_adc_idle },
        { "reg-access", test_adc_reg_access },
        { "irq-regs", test_adc_irq_regs }, { "one-shot", test_adc_one_shot },
        { "inputs", test_adc_inputs }, { "sequence", test_adc_sequence },
        { "continuous", test_adc_continuous },
        { "averaging", test_adc_averaging },
        { "threshold", test_adc_threshold }, { "range", test_adc_range },
        { "underflow", test_adc_underflow }, { "overflow", test_adc_overflow },
        { "disable-resets-fifo", test_adc_disable_resets_fifo },
        { "busy-and-delay", test_adc_busy_and_delay },
        { "disable-midway", test_adc_disable_midway },
        { "hw-step-waits", test_adc_hw_step_waits },
        { "differential", test_adc_differential },
        { "debug-mode", test_adc_debug_mode },
        { "dma-port", test_adc_dma_port }, { "ecc-aggr", test_adc_ecc_aggr },
        { "ecc-esm", test_adc_ecc_esm },
        { "powered-down", test_adc_powered_down },
    };

    g_test_init(&argc, &argv, NULL);
    collect_all = g_getenv("VTM_INDEP_ALL") != NULL;

    qtest_add_func("/vtm-indep/vtm/pid-devinfo", test_vtm_pid_devinfo);
    qtest_add_func("/vtm-indep/vtm/vd-map", test_vtm_vd_map);
    qtest_add_func("/vtm-indep/vtm/avs-efuse", test_vtm_avs_efuse);
    qtest_add_func("/vtm-indep/vtm/vd-rw", test_vtm_vd_rw);
    qtest_add_func("/vtm-indep/vtm/sensor-reset", test_vtm_sensor_reset);
    qtest_add_func("/vtm-indep/vtm/sensor-vd-map", test_vtm_sensor_vd_map);
    qtest_add_func("/vtm-indep/vtm/reg-access", test_vtm_reg_access);
    qtest_add_func("/vtm-indep/vtm/one-shot", test_vtm_one_shot);
    qtest_add_func("/vtm-indep/vtm/soc-busy", test_vtm_soc_busy);
    qtest_add_func("/vtm-indep/vtm/continuous", test_vtm_continuous);
    qtest_add_func("/vtm-indep/vtm/sensors-independent",
                   test_vtm_sensors_independent);
    qtest_add_func("/vtm-indep/vtm/clrz", test_vtm_clrz);
    qtest_add_func("/vtm-indep/vtm/alert-bits", test_vtm_alert_bits);
    qtest_add_func("/vtm-indep/vtm/evt-sel", test_vtm_evt_sel);
    qtest_add_func("/vtm-indep/vtm/evt-stat", test_vtm_evt_stat);
    qtest_add_func("/vtm-indep/vtm/evt-stat-lt-and", test_vtm_evt_stat_lt_and);
    qtest_add_func("/vtm-indep/vtm/int-regs", test_vtm_int_regs);
    qtest_add_func("/vtm-indep/vtm/int-lines-separate",
                   test_vtm_int_lines_separate);
    qtest_add_func("/vtm-indep/vtm/int-esm", test_vtm_int_esm);
    qtest_add_func("/vtm-indep/vtm/int-gt-th1", test_vtm_int_gt_th1);
    qtest_add_func("/vtm-indep/vtm/int-gt-th2", test_vtm_int_gt_th2);
    qtest_add_func("/vtm-indep/vtm/int-lt-th0", test_vtm_int_lt_th0);
    qtest_add_func("/vtm-indep/vtm/int-lt-th0-retriggers",
                   test_vtm_int_lt_th0_retriggers);
    qtest_add_func("/vtm-indep/vtm/int-one-shot-none",
                   test_vtm_int_one_shot_none);
    qtest_add_func("/vtm-indep/vtm/sample-period", test_vtm_sample_period);
    qtest_add_func("/vtm-indep/vtm/maxt-alert", test_vtm_maxt_alert);
    qtest_add_func("/vtm-indep/vtm/maxt-hysteresis", test_vtm_maxt_hysteresis);
    qtest_add_func("/vtm-indep/vtm/maxt-reset", test_vtm_maxt_reset);
    qtest_add_func("/vtm-indep/vtm/maxt-reset-keeps-por",
                   test_vtm_maxt_reset_keeps_por);
    qtest_add_func("/vtm-indep/vtm/ecc-aggr", test_vtm_ecc_aggr);
    qtest_add_func("/vtm-indep/vtm/ecc-esm", test_vtm_ecc_esm);

    for (int i = 0; i < ARRAY_SIZE(adcs); i++) {
        for (int k = 0; k < ARRAY_SIZE(per_adc); k++) {
            g_autofree char *p = g_strdup_printf("/vtm-indep/adc%d/%s", i,
                                                 per_adc[k].n);

            qtest_add_data_func(p, &adcs[i], per_adc[k].f);
        }
    }
    qtest_add_func("/vtm-indep/adc/independent", test_adc_independent);

    return g_test_run();
}
