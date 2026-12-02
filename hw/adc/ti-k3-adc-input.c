/*
 * Board-side inputs of the TI K3 ADC (MCU_ADC0/1, hw/adc/ti-k3-adc.c):
 * a fixed voltage and an NTC thermistor divider on one AIN pin
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance: no part datasheet; these stand for the resistors and
 * sources a board puts on the SoC's MCU_ADCn_AIN0-7 pins. The pin's
 * range and reference: TDA4VP-Q1 datasheet SPRSP79D (Rev. D, August
 * 2026) 6.6.7 "ADC12B Electrical Characteristics" (full-scale input range
 * VSS to VDDA_ADC0/1) and Table 5 (MCU_ADCn_REFP/REFN, 1.8 V VDDA_ADCn);
 * the code from the voltage: TRM SPRUJ52E 12.1.1.3.2, done by
 * ti_k3_adc_set_input_uv(). The thermistor: the Beta-parameter equation
 * R(T) = R25 * exp(B * (1/T - 1/298.15 K)) that NTC vendors give for
 * their B25/85 value; the 10 kOhm / B = 3435 K defaults are a common
 * 0402/0603 automotive NTC, not a specific board's part.
 *
 * Bus-less devices for -device (after the SoC exists), each driving one
 * input of one ADC:
 *
 *   -device ti-k3-adc-input,id=vbat,adc=mcu-adc0,channel=0,mv=1650
 *       "mv": the voltage on the pin in mV, live (qom-set
 *       /machine/peripheral/vbat mv 1700). A supply or current seen
 *       through a divider or a sense amplifier is the board's arithmetic:
 *       mv = V * Rbottom / (Rtop + Rbottom), mv = I * Rshunt * gain.
 *
 *   -device ti-k3-adc-ntc,id=t0,adc=mcu-adc1,channel=0,temp-mc=25000
 *       "temp-mc": the thermistor's temperature in milli-degrees C, live.
 *       Fixed at creation: "beta" (K), "r25-ohm", "pullup-ohm" (the fixed
 *       divider resistor), "supply-mv" (the divider's top) and
 *       "ntc-high" (false: NTC from the pin to ground, the fixed resistor
 *       from the supply to the pin, so the voltage falls as it warms;
 *       true: the other way round). The pin gets
 *       supply * Rntc / (Rpullup + Rntc), or supply * Rpullup /
 *       (Rpullup + Rntc) with ntc-high.
 *
 * "adc" is the ADC's QOM path, a partial one will do ("mcu-adc0",
 * "mcu-adc1"); "channel" is AIN 0-7. The value is pushed to the ADC when
 * the device is realized and on every change; the last writer of an
 * input wins (these, the ADC's own "adc-ch<n>" / "ain<n>-mv"). A reset
 * changes nothing here: the board's inputs are not the SoC's state.
 * Not modelled: the pin's source impedance against the ADC's sampling
 * capacitor (SPRSP79D 6.6.7 CIN 5.5 pF), self-heating, the thermistor's
 * tolerance; the value is exact.
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "qemu/module.h"
#include "hw/core/qdev-properties.h"
#include "hw/adc/ti-k3-adc.h"
#include "migration/vmstate.h"

#define TYPE_TI_K3_ADC_PIN      "ti-k3-adc-pin"
#define TYPE_TI_K3_ADC_INPUT    "ti-k3-adc-input"
#define TYPE_TI_K3_ADC_NTC      "ti-k3-adc-ntc"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3AdcPinState, TI_K3_ADC_PIN)

#define KELVIN_0C       273.15
#define KELVIN_25C      298.15

struct TIK3AdcPinState {
    DeviceState parent_obj;

    char *adc_path;
    uint8_t channel;
    TIK3AdcState *adc;
    /* the pin's voltage now, in µV, from the subtype's values */
    uint64_t (*uv)(TIK3AdcPinState *s);

    /* ti-k3-adc-input */
    uint32_t mv;
    /* ti-k3-adc-ntc */
    int32_t temp_mc;
    uint32_t beta;
    uint32_t r25_ohm;
    uint32_t pullup_ohm;
    uint32_t supply_mv;
    bool ntc_high;
};

static void adc_pin_push(TIK3AdcPinState *s)
{
    if (s->adc) {
        ti_k3_adc_set_input_uv(s->adc, s->channel, s->uv(s));
    }
}

static void adc_pin_realize(DeviceState *dev, Error **errp)
{
    TIK3AdcPinState *s = TI_K3_ADC_PIN(dev);
    bool ambiguous = false;
    Object *o;

    if (!s->adc_path) {
        error_setg(errp, "'adc' (the ADC's QOM path, e.g. mcu-adc0) is "
                   "required");
        return;
    }
    if (s->channel >= TI_K3_ADC_CHANNELS) {
        error_setg(errp, "channel %u: the ADC has AIN0-%d", s->channel,
                   TI_K3_ADC_CHANNELS - 1);
        return;
    }
    o = object_resolve_path_type(s->adc_path, TYPE_TI_K3_ADC, &ambiguous);
    if (!o) {
        error_setg(errp, "adc '%s': %s", s->adc_path,
                   ambiguous ? "more than one ADC matches" :
                   "no " TYPE_TI_K3_ADC " there");
        return;
    }
    if (object_dynamic_cast(OBJECT(dev), TYPE_TI_K3_ADC_NTC) &&
        (!s->r25_ohm || !s->pullup_ohm || !s->supply_mv)) {
        error_setg(errp, "r25-ohm, pullup-ohm and supply-mv must not be 0");
        return;
    }
    s->adc = TI_K3_ADC(o);
    adc_pin_push(s);
}

static void adc_pin_unrealize(DeviceState *dev)
{
    TI_K3_ADC_PIN(dev)->adc = NULL;
}

static const Property adc_pin_properties[] = {
    DEFINE_PROP_STRING("adc", TIK3AdcPinState, adc_path),
    DEFINE_PROP_UINT8("channel", TIK3AdcPinState, channel, 0),
};

static const VMStateDescription vmstate_adc_pin = {
    .name = TYPE_TI_K3_ADC_PIN,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(mv, TIK3AdcPinState),
        VMSTATE_INT32(temp_mc, TIK3AdcPinState),
        VMSTATE_END_OF_LIST()
    },
};

static void adc_pin_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = adc_pin_realize;
    dc->unrealize = adc_pin_unrealize;
    dc->vmsd = &vmstate_adc_pin;
    dc->hotpluggable = false;
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
    device_class_set_props(dc, adc_pin_properties);
}

/* ti-k3-adc-input: "mv" on the pin */

static uint64_t adc_input_uv(TIK3AdcPinState *s)
{
    return (uint64_t)s->mv * 1000;
}

static void adc_input_get_mv(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    visit_type_uint32(v, name, &TI_K3_ADC_PIN(obj)->mv, errp);
}

static void adc_input_set_mv(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    TIK3AdcPinState *s = TI_K3_ADC_PIN(obj);
    uint32_t mv;

    if (!visit_type_uint32(v, name, &mv, errp)) {
        return;
    }
    s->mv = mv;
    adc_pin_push(s);
}

static void adc_input_init(Object *obj)
{
    TIK3AdcPinState *s = TI_K3_ADC_PIN(obj);

    s->uv = adc_input_uv;
    object_property_add(obj, "mv", "uint32", &uint32_type_info,
                        adc_input_get_mv, adc_input_set_mv, NULL, NULL);
}

static void adc_input_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "TI K3 ADC: a fixed voltage (mV) on one AIN pin";
}

/* ti-k3-adc-ntc: an NTC thermistor divider on the pin */

static double ntc_ohm(TIK3AdcPinState *s)
{
    double t = s->temp_mc / 1000.0 + KELVIN_0C;

    return s->r25_ohm * exp(s->beta * (1.0 / t - 1.0 / KELVIN_25C));
}

static uint64_t adc_ntc_uv(TIK3AdcPinState *s)
{
    double r = ntc_ohm(s);
    double frac;

    if (isinf(r)) {             /* near 0 K: an open circuit */
        frac = s->ntc_high ? 0.0 : 1.0;
    } else {
        frac = (s->ntc_high ? s->pullup_ohm : r) / (s->pullup_ohm + r);
    }

    return (uint64_t)floor(s->supply_mv * 1000.0 * frac + 0.5);
}

static void adc_ntc_get_temp(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    visit_type_int32(v, name, &TI_K3_ADC_PIN(obj)->temp_mc, errp);
}

static void adc_ntc_set_temp(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    TIK3AdcPinState *s = TI_K3_ADC_PIN(obj);
    int32_t temp;

    if (!visit_type_int32(v, name, &temp, errp)) {
        return;
    }
    if (temp <= -273150) {
        error_setg(errp, "%s %d: at or below 0 K (-273150)", name, temp);
        return;
    }
    s->temp_mc = temp;
    adc_pin_push(s);
}

static const Property adc_ntc_properties[] = {
    /*
     * HW-VERIFY(adc-ntc): a board's temperature inputs are taken as 10 kOhm (25 C) NTCs with B25/85 = 3435 K, each from the AIN pin to ground with a 10 kOhm resistor from the 1.8 V VDDA_ADC rail to the pin; TI: silent (board design), SPRSP79D 6.6.7 only bounds the pin to VSS..VDDA_ADC0/1; check: on a TDA4VP88 board's schematic, the NTC part number (its B value and R25) and the divider resistor and rail on each MCU_ADCn_AINm used for a temperature
     */
    DEFINE_PROP_UINT32("beta", TIK3AdcPinState, beta, 3435),
    DEFINE_PROP_UINT32("r25-ohm", TIK3AdcPinState, r25_ohm, 10000),
    DEFINE_PROP_UINT32("pullup-ohm", TIK3AdcPinState, pullup_ohm, 10000),
    DEFINE_PROP_UINT32("supply-mv", TIK3AdcPinState, supply_mv, 1800),
    DEFINE_PROP_BOOL("ntc-high", TIK3AdcPinState, ntc_high, false),
};

static void adc_ntc_init(Object *obj)
{
    TIK3AdcPinState *s = TI_K3_ADC_PIN(obj);

    s->uv = adc_ntc_uv;
    s->temp_mc = 25000;
    object_property_add(obj, "temp-mc", "int32", &int32_type_info,
                        adc_ntc_get_temp, adc_ntc_set_temp, NULL, NULL);
}

static void adc_ntc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "TI K3 ADC: an NTC thermistor divider on one AIN pin";
    device_class_set_props(dc, adc_ntc_properties);
}

static const TypeInfo adc_pin_types[] = {
    {
        .name = TYPE_TI_K3_ADC_PIN,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(TIK3AdcPinState),
        .class_init = adc_pin_class_init,
        .abstract = true,
    }, {
        .name = TYPE_TI_K3_ADC_INPUT,
        .parent = TYPE_TI_K3_ADC_PIN,
        .instance_init = adc_input_init,
        .class_init = adc_input_class_init,
    }, {
        .name = TYPE_TI_K3_ADC_NTC,
        .parent = TYPE_TI_K3_ADC_PIN,
        .instance_init = adc_ntc_init,
        .class_init = adc_ntc_class_init,
    },
};

DEFINE_TYPES(adc_pin_types)
