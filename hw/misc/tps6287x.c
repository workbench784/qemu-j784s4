/*
 * TI TPS6287x / TPS6287x-Q1 I2C step-down converters: TPS62872 (12 A) and
 * TPS62873 (15 A), one model with the part as a subtype
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Users: the J784S4 EVM's VDD_CPU_AVS (wkup_i2c0 0x40) and VDD_CORE_0V8
 * (0x43) supplies (TI's k3-j784s4-j742s2-evm-common.dtsi, "ti,tps62873";
 * the PDN user guide SLVUCI2 names the TPS62873Y1-Q1); TI's U-Boot R5 SPL
 * sets the AVS class 0 voltage of VDD_CPU_AVS through it (drivers/misc/
 * k3_avs.c, drivers/power/regulator/tps6287x_regulator.c: CONTROL2 read
 * for VRANGE, VSET written). Other boards add them by -device
 * (tps62872 / tps62873, bus=<i2c bus>, address=<VSEL strap>, variant=).
 *
 * Provenance (vendor PDFs in downloads/tps6287x/, not committed):
 *  - SLVSFJ3E, "TPS6287x-Q1 2.7V to 6V Input, 6A, 9A, 12A, 15A, Fast
 *    Transient Stackable Synchronous Automotive Step-Down Converters With
 *    I2C Interface and Remote Sense", rev. E, May 2022, revised August
 *    2026: Table 4-1 (Q1 variants, address per VSEL), Table 7-5 (Q1 start-up
 *    VSET per variant and VSEL), section 8 (register map).
 *  - SLVSGC5E, "TPS6287x 2.7V to 6V Input, 6A, 9A, 12A, 15A, Fast Transient
 *    Stackable Synchronous Step-Down Converters With I2C Interface and
 *    Remote Sense", rev. E, January 2023, revised October 2025: section 4
 *    (Z variants), 6.5 (thresholds, ILIM, td(EN)2, td(RAMP), td(PG)),
 *    7.3.3-7.3.16 (enable, start-up, ranges, protections, PG, thermal),
 *    7.4 (standby / on), 7.5 (I2C), Table 7-5 (Z variants), 7-7 (PG),
 *    7-10 (address), section 8 (register map, identical to SLVSFJ3E's).
 *
 * Registers (section 8, Table 8-1; reserved addresses read 0x00, 7.5.2):
 *  0x00 VSET     R/W, reset from the variant and the VSEL pin (Table 7-5)
 *  0x01 CONTROL1 reset 0x2A: 7 RESET (reads 0; resets the registers and
 *                starts up again, 7.5.4), 6 SSCEN, 5 SWEN, 4 FPWMEN,
 *                3 DISCHEN, 2 HICCUPEN, 1:0 VRAMP (Table 8-4)
 *  0x02 CONTROL2 reset 0x09: 3:2 VRANGE (Table 7-3/7-4: 0.4 V + 1.25 mV,
 *                2.5 mV, 5 mV * VSET; 0.8 V + 10 mV * VSET), 1:0 SSTIME
 *                (td(RAMP) 0.5/1/2/4 ms); 7:4 reserved, read 0 (Table 8-5)
 *  0x03 CONTROL3 reset 0x00: 1 SINGLE, 0 PGBLNKDVS; 7:2 reserved (8-6)
 *  0x04 STATUS   R, reset 0x02 (Table 8-7): 5 HICCUP, 4 ILIM, 3 TWARN,
 *                2 TSHUT, 1 PBUV, 0 PBOV; each set while its condition is
 *                present and cleared by a read once it has gone (7.3.13.2,
 *                7.3.13.3, 7.3.14.1, 7.3.16): a read returns the flags
 *                latched since the last read and leaves those still present
 *
 * Behaviour:
 *  - The VSEL pin picks the start-up VSET and the I2C address together
 *    (Table 4-1 footnote 1, Table 7-10): the model takes the VSEL setting
 *    from the address (variant's base + 0: 6.2 kOhm to GND, + 1: GND,
 *    + 2: VIN, + 3: 47 kOhm to VIN) and property "variant" (Table 7-5).
 *  - A VRANGE change counts from the next VSET write (7.3.6.1).
 *  - On mode = EN high, SWEN = 1, below thermal shutdown (7.4.4); UVLO and
 *    OVLO are not modelled (no VIN). Entering it starts a soft start:
 *    td(EN)2 (100 us, 6.5) after an EN rising edge or a RESET, none after
 *    SWEN 0 -> 1 ("without the enable delay", Table 8-4) or the end of a
 *    thermal shutdown, then td(RAMP) per SSTIME to the PG rising edge
 *    (6.5: "measured from when device starts switching to rising edge of
 *    PG"). During soft start the output goes to the VSET of its start and
 *    a VSET written meanwhile applies after it (7.3.6.2).
 *  - PG (GPIO out "pg", 1 = high impedance, pulled up; 0 = low): high
 *    only when on, out of soft start, not in hiccup and the output inside
 *    the window (Table 7-7, 7.3.14.1). A window fault (PBUV / PBOV
 *    from "output-uv" / "output-ov" while regulating) pulls PG low only
 *    after it has lasted td(PG) = 40 us (6.5, the PG deglitch on the
 *    falling edge); one gone sooner leaves PG high (its STATUS flag still
 *    latches). PG rises at once when the cause has gone.
 *  - Faults from the board side, QOM properties settable at run time:
 *    "temperature" (junction, degC, default 25): TWARN above 150, gone
 *    below 130; TSHUT above 170 (stops switching, PG low), gone below 150
 *    with a new soft start (6.5 TW/TSD and hysteresis, 7.3.16);
 *    "load-ma" (output current, mA): above the part's high-side current
 *    limit (6.5 ILIM typ: TPS62872 20 A, TPS62873 24 A) the device is in
 *    current limit: ILIM with HICCUPEN = 0, HICCUP and PG low with
 *    HICCUPEN = 1 (7.3.13); "output-uv" / "output-ov": the output outside
 *    the PG window by a board fault (PBUV / PBOV, PG low, 7.3.14.1).
 *  - Read-only QOM properties: "microvolt" (the output voltage the
 *    converter regulates to, 0 when not switching), "rated-current-ma".
 *  - GPIO in "en": the EN pin; its level before anything drives it is
 *    property "en-level" (default high: EN pulled up, as on TI's EVM).
 *
 * I2C: the single-byte write (register address, data) and read (register
 * address, repeated start, data) of Figures 7-20 / 7-21.
 * HW-VERIFY(tps6287x): further bytes of one transfer go to / come from the same register (no address auto-increment), a read without an address byte reads the register last addressed, and a write to a reserved address or bit is ignored; TI: SLVSFJ3E/SLVSGC5E 7.5.2 give only the single-byte formats and "reserved addresses read 0x00", TI's U-Boot and Linux drivers use single-register transfers only; check: on the EVM i2c dev (wkup_i2c0), i2c md 0x40 0 5 against five single reads i2c md 0x40 <n> 1
 *
 * DVS (7.3.6.4, Table 7-6): a VSET written while the converter regulates,
 * or one written during soft start once it ends (7.3.6.2), ramps the
 * output ("microvolt") linearly from where it is at the VRAMP slew rate
 * (10, 5, 1.25, 0.5 mV/us); a new VSET mid-ramp ramps on from the present
 * voltage. With PGBLNKDVS = 1, PG is high (high impedance) for the ramp
 * (7.3.14.1, Table 8-6); the STATUS flags still latch.
 *
 * Not modelled: VIN (UVLO, OVLO, the 1.4 V register reset), the PG
 * deglitch on the falling edges of EN, SWEN, thermal shutdown, hiccup and
 * RESET (PG falls at once there, see HW-VERIFY at tps6287x_update()), the
 * EN pin's open-drain pull-down (SINGLE = 0, at faults) and the I2C
 * silence for td(EN)2 after RESET, MODE/SYNC, FSEL, SSC, output discharge
 * (DISCHEN), stacked operation (SYNC_OUT, PG as an input), the variants
 * with I2C addresses outside Table 7-5 (Q1 Y6, Y7, Y9) and those without
 * I2C (N0-N3). SSCEN, FPWMEN,
 * DISCHEN and SINGLE are stored only.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/misc/tps6287x.h"
#include "migration/vmstate.h"

enum { R_VSET, R_CONTROL1, R_CONTROL2, R_CONTROL3, R_STATUS, R_NUM };

#define CONTROL1_RESET_VAL  0x2a
#define CONTROL1_RESET_BIT  0x80
#define CONTROL1_SWEN       0x20
#define CONTROL1_HICCUPEN   0x04
#define CONTROL3_PGBLNKDVS  0x01
#define CONTROL2_RESET_VAL  0x09        /* VRANGE 10b, SSTIME 01b */
#define STATUS_RESET_VAL    0x02

#define ST_HICCUP   0x20
#define ST_ILIM     0x10
#define ST_TWARN    0x08
#define ST_TSHUT    0x04
#define ST_PBUV     0x02
#define ST_PBOV     0x01

/* SLVSGC5E 6.5 */
#define TD_EN2_NS   (100 * SCALE_US)    /* EN high to switching, VIN up */
#define TD_PG_NS    (40 * SCALE_US)     /* td(PG): PG falling-edge deglitch */
#define TW_RISE     150                 /* degC, hysteresis 20 */
#define TW_FALL     130
#define TSD_RISE    170                 /* degC, hysteresis 20 */
#define TSD_FALL    150

/* Table 7-6: DVS slew rate per VRAMP, in uV per us */
static const uint32_t vramp_uv_per_us[4] = { 10000, 5000, 1250, 500 };

static const int64_t td_ramp_ns[4] = {
    500 * SCALE_US, 1000 * SCALE_US, 2000 * SCALE_US, 4000 * SCALE_US,
};

typedef struct TPS6287xVariant {
    const char *name;
    uint8_t addr_base;      /* the address with VSEL 6.2 kOhm to GND */
    uint8_t vrange;         /* the start-up VRANGE */
    uint8_t vset[4];        /* VSEL: 6.2k to GND, GND, VIN, 47k to VIN */
} TPS6287xVariant;

/*
 * Table 7-5 of each data sheet. The Q1 standard part (TPS6287xQWRXSRQ1)
 * is "Q1"; the others by their part-number infix.
 */
static const TPS6287xVariant tps6287x_variants[] = {
    /* SLVSFJ3E Table 7-5, addresses Table 4-1 */
    { "Q1", 0x40, 2, { 0x5a, 0x46, 0x5f, 0x78 } },
    { "Y0", 0x40, 2, { 0x14, 0x46, 0x5f, 0x82 } },
    { "Y1", 0x40, 2, { 0x50, 0x46, 0x5f, 0x50 } },
    /* 1.8, 1.5, 1.75, 3.3 V */
    { "Y2", 0x30, 3, { 0x64, 0x46, 0x5f, 0xfa } },
    { "Y3", 0x40, 2, { 0x52, 0x46, 0x5f, 0x78 } },
    { "Y4", 0x40, 2, { 0x5a, 0x46, 0x5f, 0x5a } },
    /* 1.1, 1.5, 1.75, 3.3 V */
    { "Y5", 0x10, 3, { 0x1e, 0x46, 0x5f, 0xfa } },
    /* SLVSGC5E Table 7-5, addresses section 4 */
    { "Z0", 0x40, 2, { 0x50, 0x46, 0x5f, 0x50 } },
    { "Z1", 0x40, 2, { 0x28, 0x46, 0x5f, 0x64 } },
    { "Z2", 0x40, 2, { 0x14, 0x46, 0x5f, 0x82 } },
    { "Z4", 0x40, 2, { 0x5a, 0x46, 0x5f, 0x78 } },
    { "Z5", 0x40, 2, { 0x00, 0x46, 0x5f, 0x00 } },
    /* not in Table 7-5: section 4's 0.500 V at 0x40 and 0x43 */
    { "Z6", 0x40, 2, { 0x14, 0x46, 0x5f, 0x14 } },
};

/* HW-VERIFY(tps6287x): the Q1 Y2 and Y5 variants start in VRANGE 11b (CONTROL2 reads 0x0D after reset), as their Table 7-5 VSET codes give the listed voltages only in the 0.8 V + 10 mV range; TI: SLVSFJ3E Table 8-5 gives CONTROL2 reset 9h for all parts, Table 7-5 lists 0x64 = 1800 mV, 0xFA = 3300 mV; check: on a Y2/Y5 part read register 0x02 after power-up */

struct TPS6287xClass {
    I2CSlaveClass parent_class;

    const char *part;
    uint32_t rated_ma;      /* section 4 OUTPUT CURRENT */
    uint32_t ilim_ma;       /* 6.5 ILIM, high-side, DC, typical */
};

struct TPS6287xState {
    I2CSlave parent_obj;

    uint8_t regs[R_NUM];    /* regs[R_STATUS] unused: see status */
    uint8_t ptr;
    uint8_t range;          /* VRANGE as of the last VSET write */
    bool have_ptr;          /* this transfer's address byte came */
    uint8_t status;         /* STATUS flags latched since the last read */
    bool en;                /* EN pin level */
    bool on;                /* switching (7.4.4 on mode) */
    bool soft_start;        /* from switching on to PG's rising edge */
    uint8_t ss_vset, ss_range;  /* the target of this soft start */
    bool tw_hot, tsd_hot;   /* the thermal comparators, with hysteresis */
    bool pg;                /* PG pin level */
    int32_t temperature;
    uint32_t load_ma;
    bool out_uv, out_ov;
    QEMUTimer *ss_timer;
    QEMUTimer *pg_timer;    /* td(PG): a window fault not yet on the pin */
    bool dvs;               /* a DVS ramp is under way */
    uint32_t dvs_from_uv, dvs_to_uv, dvs_rate;  /* rate in uV per us */
    int64_t dvs_start_ns;
    QEMUTimer *dvs_timer;   /* the end of the DVS ramp */
    qemu_irq pg_irq;

    /* properties */
    char *variant_name;
    bool en_init;
    const TPS6287xVariant *variant;
    uint8_t vsel;           /* 0..3: Table 7-5's rows */
};

static uint32_t tps6287x_uv(uint8_t range, uint8_t vset)
{
    static const uint32_t base[4] = { 400000, 400000, 400000, 800000 };
    static const uint32_t step[4] = { 1250, 2500, 5000, 10000 };

    return base[range] + step[range] * vset;
}

uint32_t tps6287x_microvolt(TPS6287xState *s)
{
    if (!s->on) {
        return 0;
    }
    if (s->soft_start) {
        return tps6287x_uv(s->ss_range, s->ss_vset);
    }
    if (s->dvs) {
        uint64_t d = (uint64_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) -
                                s->dvs_start_ns) * s->dvs_rate / 1000;

        if (s->dvs_to_uv >= s->dvs_from_uv) {
            return MIN(s->dvs_from_uv + d, s->dvs_to_uv);
        }
        return d >= s->dvs_from_uv - s->dvs_to_uv ? s->dvs_to_uv
                                                   : s->dvs_from_uv - d;
    }
    return tps6287x_uv(s->range, s->regs[R_VSET]);
}

static void tps6287x_dvs_stop(TPS6287xState *s)
{
    s->dvs = false;
    timer_del(s->dvs_timer);
}

/*
 * Ramp from @from_uv to the VSET target (7.3.6.4).
 * HW-VERIFY(tps6287x): the ramp is linear at the VRAMP rate read when it starts (a VRAMP write mid-ramp counts from the next VSET write), a VSET written mid-ramp ramps on from the present output voltage, and the output reaches the target at |delta| / rate; TI: SLVSGC5E 7.3.6.4 and Table 7-6 give the slew rates (and 0.5/1/5/10 us per step) but not the step size, nor what a VRAMP or VSET write during a ramp does; check: on a board with VRAMP 11b write VSET 50 mV up, then again 50 mV up 50 us later, and scope VOUT: 25 mV, then 125 us more to the second target
 */
static void tps6287x_dvs_start(TPS6287xState *s, uint32_t from_uv)
{
    uint32_t to_uv = tps6287x_uv(s->range, s->regs[R_VSET]);
    uint32_t delta = to_uv > from_uv ? to_uv - from_uv : from_uv - to_uv;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!delta) {
        tps6287x_dvs_stop(s);
        return;
    }
    s->dvs = true;
    s->dvs_from_uv = from_uv;
    s->dvs_to_uv = to_uv;
    s->dvs_rate = vramp_uv_per_us[extract32(s->regs[R_CONTROL1], 0, 2)];
    s->dvs_start_ns = now;
    timer_mod(s->dvs_timer,
              now + DIV_ROUND_UP((uint64_t)delta * 1000, s->dvs_rate));
}

static bool tps6287x_overload(TPS6287xState *s)
{
    return s->on && s->load_ma > TPS6287X_GET_CLASS(s)->ilim_ma;
}

static bool tps6287x_hiccup(TPS6287xState *s)
{
    return tps6287x_overload(s) && (s->regs[R_CONTROL1] & CONTROL1_HICCUPEN);
}

/* The output is up and in regulation, as far as the device knows */
static bool tps6287x_regulating(TPS6287xState *s)
{
    return s->on && !s->soft_start && !tps6287x_hiccup(s);
}

/*
 * HW-VERIFY(tps6287x): PBUV is a present condition whenever the output is not regulating (EN low, SWEN 0, thermal shutdown, soft start, hiccup), so a STATUS read in those states returns PBUV = 1 again; TI: SLVSGC5E Table 8-7 gives PBUV reset 1b (output down at power-up), 7.3.14.1 says PG is low in those states but not whether the window comparator flags PBUV then; check: on a board pull EN low, read register 0x04 twice: 0x02 both times if the model is right
 */
static uint8_t tps6287x_conditions(TPS6287xState *s)
{
    bool reg = tps6287x_regulating(s);
    uint8_t c = 0;

    if (tps6287x_overload(s)) {
        c |= tps6287x_hiccup(s) ? ST_HICCUP : ST_ILIM;
    }
    if (s->tw_hot) {
        c |= ST_TWARN;
    }
    if (s->tsd_hot) {
        c |= ST_TSHUT;
    }
    if (!reg || s->out_uv) {
        c |= ST_PBUV;
    }
    if (reg && s->out_ov) {
        c |= ST_PBOV;
    }
    return c;
}

static bool tps6287x_pg(TPS6287xState *s)
{
    return tps6287x_regulating(s) && !s->out_uv && !s->out_ov;
}

static bool tps6287x_want_on(TPS6287xState *s)
{
    return s->en && (s->regs[R_CONTROL1] & CONTROL1_SWEN) && !s->tsd_hot;
}

static void tps6287x_set_pg(TPS6287xState *s, bool pg)
{
    timer_del(s->pg_timer);
    if (pg != s->pg) {
        s->pg = pg;
        qemu_set_irq(s->pg_irq, pg);
    }
}

/* td(PG) ran out with the window fault still there */
static void tps6287x_pg_deglitch_done(void *opaque)
{
    TPS6287xState *s = opaque;

    tps6287x_set_pg(s, tps6287x_pg(s));
}

/*
 * Re-evaluate the mode, the flags and PG after any change; @delay_ns is
 * the enable delay if the change switches the converter on.
 * HW-VERIFY(tps6287x): the 40 us PG deglitch applies to a window fault (PBUV / PBOV while the converter regulates); PG falls at once when the converter stops regulating (EN low, SWEN 0, thermal shutdown, hiccup, RESET) and rises at once when the cause has gone; TI: SLVSGC5E 6.5 gives td(PG) 40 us as the deglitch on PG's falling edge without naming the causes it applies to, 7.3.14.1 says PG goes low when the device is disabled or in those faults; check: on a board scope PG and EN: drive EN low and measure EN falling to PG falling (under 40 us if the model is right), then pull the output 10 % low for 20 us with an electronic load: PG must stay high
 */
static void tps6287x_update(TPS6287xState *s, int64_t delay_ns)
{
    bool want = tps6287x_want_on(s);
    bool pg;

    if (want && !s->on) {
        s->on = true;
        s->soft_start = true;
        s->ss_vset = s->regs[R_VSET];
        s->ss_range = s->range;
        timer_mod(s->ss_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  delay_ns + td_ramp_ns[extract32(s->regs[R_CONTROL2], 0, 2)]);
    } else if (!want && s->on) {
        s->on = false;
        s->soft_start = false;
        timer_del(s->ss_timer);
        tps6287x_dvs_stop(s);
    }
    s->status |= tps6287x_conditions(s);
    pg = tps6287x_pg(s);
    /*
     * HW-VERIFY(tps6287x): with PGBLNKDVS = 1 a window fault during the ramp leaves PG high, and one still there when the ramp ends pulls PG low td(PG) after the end; TI: SLVSGC5E 7.3.14.1 says the device ignores the window comparator for the ramping time and PG again reflects it afterwards, without saying whether the deglitch counts from the fault or from the ramp's end; check: on a board with PGBLNKDVS = 1 and VRAMP 11b, step VSET 100 mV while holding the output 10 % low with a load, and scope PG: high for 200 us, low 40 us after
     */
    if (s->dvs && tps6287x_regulating(s) &&
        (s->regs[R_CONTROL3] & CONTROL3_PGBLNKDVS)) {
        tps6287x_set_pg(s, true);
        return;
    }
    if (!pg && s->pg && tps6287x_regulating(s)) {
        /* a window fault: PG stays high for td(PG) first */
        if (!timer_pending(s->pg_timer)) {
            timer_mod(s->pg_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + TD_PG_NS);
        }
        return;
    }
    tps6287x_set_pg(s, pg);
}

static void tps6287x_soft_start_done(void *opaque)
{
    TPS6287xState *s = opaque;

    s->soft_start = false;
    /* a VSET written during soft start: ramp to it now (7.3.6.2) */
    tps6287x_dvs_start(s, tps6287x_uv(s->ss_range, s->ss_vset));
    tps6287x_update(s, 0);
}

static void tps6287x_dvs_done(void *opaque)
{
    TPS6287xState *s = opaque;

    s->dvs = false;
    tps6287x_update(s, 0);
}

static void tps6287x_load_defaults(TPS6287xState *s)
{
    s->range = s->variant->vrange;
    s->regs[R_VSET] = s->variant->vset[s->vsel];
    s->regs[R_CONTROL1] = CONTROL1_RESET_VAL;
    s->regs[R_CONTROL2] = deposit32(CONTROL2_RESET_VAL, 2, 2, s->range);
    s->regs[R_CONTROL3] = 0;
    s->regs[R_STATUS] = 0;
    s->status = STATUS_RESET_VAL;
}

static void tps6287x_set_en(void *opaque, int n, int level)
{
    TPS6287xState *s = opaque;

    s->en = level;
    tps6287x_update(s, TD_EN2_NS);
}

static int tps6287x_event(I2CSlave *i2c, enum i2c_event event)
{
    TPS6287xState *s = TPS6287X(i2c);

    if (event == I2C_START_SEND) {
        s->have_ptr = false;
    }
    return 0;
}

static uint8_t tps6287x_recv(I2CSlave *i2c)
{
    TPS6287xState *s = TPS6287X(i2c);
    uint8_t v;

    if (s->ptr >= R_NUM) {
        return 0;
    }
    if (s->ptr == R_STATUS) {
        v = s->status;
        s->status = tps6287x_conditions(s);
        return v;
    }
    return s->regs[s->ptr];
}

static int tps6287x_send(I2CSlave *i2c, uint8_t data)
{
    TPS6287xState *s = TPS6287X(i2c);

    if (!s->have_ptr) {
        s->ptr = data;
        s->have_ptr = true;
        return 0;
    }
    switch (s->ptr) {
    case R_VSET:
        if (s->on && !s->soft_start) {
            uint32_t from_uv = tps6287x_microvolt(s);

            s->regs[R_VSET] = data;
            s->range = extract32(s->regs[R_CONTROL2], 2, 2);
            tps6287x_dvs_start(s, from_uv);
        } else {
            s->regs[R_VSET] = data;
            s->range = extract32(s->regs[R_CONTROL2], 2, 2);
        }
        break;
    case R_CONTROL1:
        if (data & CONTROL1_RESET_BIT) {
            /* 7.5.4: defaults, and "a new start-up begins immediately" */
            tps6287x_load_defaults(s);
            s->on = false;
            s->soft_start = false;
            timer_del(s->ss_timer);
            tps6287x_dvs_stop(s);
            tps6287x_update(s, TD_EN2_NS);
            return 0;
        }
        s->regs[R_CONTROL1] = data & 0x7f;
        break;
    case R_CONTROL2:
        s->regs[R_CONTROL2] = data & 0x0f;
        break;
    case R_CONTROL3:
        s->regs[R_CONTROL3] = data & 0x03;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%02x to read-only or "
                      "reserved register 0x%02x\n",
                      object_get_typename(OBJECT(s)), data, s->ptr);
        return 0;
    }
    tps6287x_update(s, 0);
    return 0;
}

static void tps6287x_get_uv(Object *obj, Visitor *v, const char *name,
                            void *opaque, Error **errp)
{
    uint32_t uv = tps6287x_microvolt(TPS6287X(obj));

    visit_type_uint32(v, name, &uv, errp);
}

static void tps6287x_get_rated(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    uint32_t ma = TPS6287X_GET_CLASS(obj)->rated_ma;

    visit_type_uint32(v, name, &ma, errp);
}

static void tps6287x_get_temp(Object *obj, Visitor *v, const char *name,
                              void *opaque, Error **errp)
{
    visit_type_int32(v, name, &TPS6287X(obj)->temperature, errp);
}

static void tps6287x_set_temp(Object *obj, Visitor *v, const char *name,
                              void *opaque, Error **errp)
{
    TPS6287xState *s = TPS6287X(obj);
    int32_t t;

    if (!visit_type_int32(v, name, &t, errp)) {
        return;
    }
    s->temperature = t;
    if (t > TW_RISE) {
        s->tw_hot = true;
    } else if (t < TW_FALL) {
        s->tw_hot = false;
    }
    if (t > TSD_RISE) {
        s->tsd_hot = true;
    } else if (t < TSD_FALL) {
        s->tsd_hot = false;
    }
    /* back from thermal shutdown: a new soft start, no enable delay */
    tps6287x_update(s, 0);
}

static void tps6287x_get_load(Object *obj, Visitor *v, const char *name,
                              void *opaque, Error **errp)
{
    visit_type_uint32(v, name, &TPS6287X(obj)->load_ma, errp);
}

static void tps6287x_set_load(Object *obj, Visitor *v, const char *name,
                              void *opaque, Error **errp)
{
    TPS6287xState *s = TPS6287X(obj);

    if (visit_type_uint32(v, name, &s->load_ma, errp)) {
        tps6287x_update(s, 0);
    }
}

static bool tps6287x_get_uv_fault(Object *obj, Error **errp)
{
    return TPS6287X(obj)->out_uv;
}

static void tps6287x_set_uv_fault(Object *obj, bool value, Error **errp)
{
    TPS6287xState *s = TPS6287X(obj);

    s->out_uv = value;
    tps6287x_update(s, 0);
}

static bool tps6287x_get_ov_fault(Object *obj, Error **errp)
{
    return TPS6287X(obj)->out_ov;
}

static void tps6287x_set_ov_fault(Object *obj, bool value, Error **errp)
{
    TPS6287xState *s = TPS6287X(obj);

    s->out_ov = value;
    tps6287x_update(s, 0);
}

static void tps6287x_realize(DeviceState *dev, Error **errp)
{
    TPS6287xState *s = TPS6287X(dev);
    uint8_t addr = I2C_SLAVE(dev)->address;
    const char *name = s->variant_name ? s->variant_name : "Y1";

    s->variant = NULL;
    for (int i = 0; i < ARRAY_SIZE(tps6287x_variants); i++) {
        if (!strcmp(tps6287x_variants[i].name, name)) {
            s->variant = &tps6287x_variants[i];
        }
    }
    if (!s->variant) {
        error_setg(errp, "%s: unknown variant '%s' (Q1, Y0-Y5, Z0-Z2, "
                   "Z4-Z6)", object_get_typename(OBJECT(dev)), name);
        return;
    }
    if (addr < s->variant->addr_base || addr > s->variant->addr_base + 3) {
        error_setg(errp, "%s: variant %s answers at 0x%02x-0x%02x (the VSEL "
                   "pin), not 0x%02x", object_get_typename(OBJECT(dev)),
                   name, s->variant->addr_base, s->variant->addr_base + 3,
                   addr);
        return;
    }
    s->vsel = addr - s->variant->addr_base;
    s->en = s->en_init;
}

/*
 * The registers reset when VIN falls below 1.4 V, not by EN (7.5.4,
 * 7.3.3): here on every QEMU reset (the board's supplies are not
 * modelled: a choice).
 * HW-VERIFY(tps6287x): at a machine reset the converter is already up and regulating (no soft start: PG high, "microvolt" the start-up voltage) if EN is high, with STATUS 0x02 (PBUV from power-up) until read; TI: SLVSGC5E 7.3.4 gives the start-up from VIN (td(EN)1 175 us + td(RAMP)), which on a board ends before the SoC leaves reset; check: on the board read register 0x04 twice from the first software that runs: 0x02 then 0x00
 */
static void tps6287x_reset_hold(Object *obj, ResetType type)
{
    TPS6287xState *s = TPS6287X(obj);

    tps6287x_load_defaults(s);
    s->ptr = 0;
    s->have_ptr = false;
    timer_del(s->ss_timer);
    timer_del(s->pg_timer);
    tps6287x_dvs_stop(s);
    s->soft_start = false;
    s->on = tps6287x_want_on(s);
    s->status |= tps6287x_conditions(s);
    s->pg = tps6287x_pg(s);
}

static void tps6287x_reset_exit(Object *obj, ResetType type)
{
    TPS6287xState *s = TPS6287X(obj);

    qemu_set_irq(s->pg_irq, s->pg);
}

static const VMStateDescription vmstate_tps6287x = {
    .name = TYPE_TPS6287X,
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TPS6287xState),
        VMSTATE_UINT8_ARRAY(regs, TPS6287xState, R_NUM),
        VMSTATE_UINT8(ptr, TPS6287xState),
        VMSTATE_UINT8(range, TPS6287xState),
        VMSTATE_BOOL(have_ptr, TPS6287xState),
        VMSTATE_UINT8(status, TPS6287xState),
        VMSTATE_BOOL(en, TPS6287xState),
        VMSTATE_BOOL(on, TPS6287xState),
        VMSTATE_BOOL(soft_start, TPS6287xState),
        VMSTATE_UINT8(ss_vset, TPS6287xState),
        VMSTATE_UINT8(ss_range, TPS6287xState),
        VMSTATE_BOOL(tw_hot, TPS6287xState),
        VMSTATE_BOOL(tsd_hot, TPS6287xState),
        VMSTATE_BOOL(pg, TPS6287xState),
        VMSTATE_INT32(temperature, TPS6287xState),
        VMSTATE_UINT32(load_ma, TPS6287xState),
        VMSTATE_BOOL(out_uv, TPS6287xState),
        VMSTATE_BOOL(out_ov, TPS6287xState),
        VMSTATE_TIMER_PTR(ss_timer, TPS6287xState),
        VMSTATE_TIMER_PTR(pg_timer, TPS6287xState),
        VMSTATE_BOOL(dvs, TPS6287xState),
        VMSTATE_UINT32(dvs_from_uv, TPS6287xState),
        VMSTATE_UINT32(dvs_to_uv, TPS6287xState),
        VMSTATE_UINT32(dvs_rate, TPS6287xState),
        VMSTATE_INT64(dvs_start_ns, TPS6287xState),
        VMSTATE_TIMER_PTR(dvs_timer, TPS6287xState),
        VMSTATE_END_OF_LIST()
    },
};

/* HW-VERIFY(tps6287x): with no "variant" given the part is a Y1 (TPS6287xY1-Q1: 0.800 V at 0x40/0x43, 0.750 V at 0x41, 0.875 V at 0x42) and EN is high (pulled up / tied to VIN) until something drives the "en" line; TI: SLVUCI2 names the TPS62873Y1-Q1 for TI's J784S4 power design, the board's part number and EN net are board-specific; check: read the part marking and VSEL strap on the board's schematic, and register 0x00 after power-up */
/* HW-VERIFY(tps6287x): when an overload in hiccup mode goes away the output is back in regulation at once (PG high, no new soft start modelled); TI: SLVSGC5E 7.3.13.2 says each hiccup ends in a new soft-start attempt and PG rises after it with the 40 us deglitch; check: on a board load the output past ILIM with HICCUPEN = 1, release it and scope PG: it rises about td(RAMP) + 40 us later */
static const Property tps6287x_props[] = {
    DEFINE_PROP_STRING("variant", TPS6287xState, variant_name),
    DEFINE_PROP_BOOL("en-level", TPS6287xState, en_init, true),
};

static void tps6287x_init(Object *obj)
{
    TPS6287xState *s = TPS6287X(obj);

    s->temperature = 25;
    s->ss_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                               tps6287x_soft_start_done, s);
    s->pg_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                               tps6287x_pg_deglitch_done, s);
    s->dvs_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps6287x_dvs_done, s);
    qdev_init_gpio_in_named(DEVICE(obj), tps6287x_set_en, "en", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->pg_irq, "pg", 1);
    object_property_add(obj, "microvolt", "uint32", &uint32_type_info,
                        tps6287x_get_uv, NULL, NULL, NULL);
    object_property_add(obj, "rated-current-ma", "uint32", &uint32_type_info,
                        tps6287x_get_rated, NULL, NULL, NULL);
    object_property_add(obj, "temperature", "int32", &int32_type_info,
                        tps6287x_get_temp, tps6287x_set_temp, NULL, NULL);
    object_property_add(obj, "load-ma", "uint32", &uint32_type_info,
                        tps6287x_get_load, tps6287x_set_load, NULL, NULL);
    object_property_add_bool(obj, "output-uv", tps6287x_get_uv_fault,
                             tps6287x_set_uv_fault);
    object_property_add_bool(obj, "output-ov", tps6287x_get_ov_fault,
                             tps6287x_set_ov_fault);
}

static void tps6287x_finalize(Object *obj)
{
    TPS6287xState *s = TPS6287X(obj);

    timer_free(s->ss_timer);
    timer_free(s->pg_timer);
    timer_free(s->dvs_timer);
}

static void tps6287x_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = tps6287x_realize;
    dc->vmsd = &vmstate_tps6287x;
    device_class_set_props(dc, tps6287x_props);
    k->event = tps6287x_event;
    k->recv = tps6287x_recv;
    k->send = tps6287x_send;
    rc->phases.hold = tps6287x_reset_hold;
    rc->phases.exit = tps6287x_reset_exit;
}

/* section 4 OUTPUT CURRENT; 6.5 ILIM (high-side, DC, typical) */
static void tps62872_class_init(ObjectClass *oc, const void *data)
{
    TPS6287xClass *tc = TPS6287X_CLASS(oc);

    DEVICE_CLASS(oc)->desc = "TI TPS62872 12 A step-down converter";
    tc->part = "TPS62872";
    tc->rated_ma = 12000;
    tc->ilim_ma = 20000;
}

static void tps62873_class_init(ObjectClass *oc, const void *data)
{
    TPS6287xClass *tc = TPS6287X_CLASS(oc);

    DEVICE_CLASS(oc)->desc = "TI TPS62873 15 A step-down converter";
    tc->part = "TPS62873";
    tc->rated_ma = 15000;
    tc->ilim_ma = 24000;
}

static const TypeInfo tps6287x_types[] = {
    {
        .name = TYPE_TPS6287X,
        .parent = TYPE_I2C_SLAVE,
        .abstract = true,
        .instance_size = sizeof(TPS6287xState),
        .instance_init = tps6287x_init,
        .instance_finalize = tps6287x_finalize,
        .class_size = sizeof(TPS6287xClass),
        .class_init = tps6287x_class_init,
    }, {
        .name = TYPE_TPS62872,
        .parent = TYPE_TPS6287X,
        .class_init = tps62872_class_init,
    }, {
        .name = TYPE_TPS62873,
        .parent = TYPE_TPS6287X,
        .class_init = tps62873_class_init,
    },
};

DEFINE_TYPES(tps6287x_types)
