/*
 * TI K3 (J784S4) ECAP: enhanced capture
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance: TRM SPRUJ52E 12.4.1 (ECAP: 12.4.1.3.1.1 capture mode,
 * 12.4.1.3.1.2 APWM mode, 12.4.1.3.1.1.6 interrupts), 12.4.3 (EQEP);
 * register workbook J784S4_Registers_Public_20250808 sheets 103_ECAP0 and
 * 114_EQEP0 (TI's 16-bit register pairs packed in 32-bit words: ECCTL =
 * ECCTL1 | ECCTL2 << 16, ECINT_EN_FLG = ECEINT | ECFLG << 16,
 * ECINT_CLR_FRC = ECCLR | ECFRC << 16); what TI's software does: MCAL Icu
 * ecap_hw V0 (16-bit accesses to the halves, 32-bit CAPn reads), Linux
 * 11.02.18 pwm-tiecap.c.
 * Model note: docs/j784s4/blocks/epwm-ecap-eqep/model.md.
 *
 * ECAP: the 32-bit time stamp counter TSCNT runs in simulated time at
 * ECAP_FICLK ("ficlk-hz", 125 MHz) while ECCTL.TSCNTSTP = 1. Capture
 * mode: edges of the GPIO input "capin" go through the event prescaler
 * and the Mod4 sequencer's polarity selects into CAP1-4. APWM mode: TSCNT
 * counts 0..CAP1, the GPIO output "apwm" is high while TSCNT < CAP2
 * (APWMPOL inverts), CAP3/CAP4 are the shadows loaded at the period.
 * Not modelled: debug suspend (FREE_SOFT stored), the input filter.
 *
 * The EQEP (12.4.3, sheet 114_EQEP0) is hw/timer/ti-k3-eqep.c.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/timer/ti-k3-epwm.h"
#include "migration/vmstate.h"

#define R_TSCNT     0x00
#define R_CNTPHS    0x04
#define R_CAP1      0x08
#define R_CAP4      0x14
#define R_ECCTL     0x28
#define R_ECINT_EN_FLG  0x2c
#define R_ECINT_CLR_FRC 0x30
#define R_PID       0x5c

#define ECAP_PID    0x44d24100u     /* sheet 103: ECAP_PID reset */

/* ECCTL (32-bit) */
#define CAPPOL(k)       BIT(2 * (k))
#define CTRRST(k)       BIT(2 * (k) + 1)
#define CAPLDEN         BIT(8)
#define EVTFLTPS(v)     (((v) >> 9) & 0x1f)
#define CONT_ONESHT     BIT(16)
#define STOPVALUE(v)    (((v) >> 17) & 3)
#define REARM           BIT(19)
#define TSCNTSTP        BIT(20)
#define SYNCI_EN        BIT(21)
#define SYNCO_SEL(v)    (((v) >> 22) & 3)
#define SWSYNC          BIT(24)
#define CAP_APWM        BIT(25)
#define APWMPOL         BIT(26)
#define ECCTL_RW        0x06f7ffff  /* all but FILTER, SWSYNC, REARM */

/* interrupt bits (ECEINT / ECFLG / ECCLR / ECFRC, 16-bit halves) */
#define F_INT       BIT(0)
#define F_CEVT(k)   BIT(1 + (k))
#define F_CNTOVF    BIT(5)
#define F_PRDEQ     BIT(6)
#define F_CMPEQ     BIT(7)
#define F_ALL       0xfe

static void ecap_schedule(TIK3EcapState *s);

static int64_t ecap_now(void)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

static uint64_t ecap_ticks(TIK3EcapState *s, int64_t now)
{
    if (now <= s->epoch_ns || !s->ficlk_hz) {
        return 0;
    }
    return muldiv64(now - s->epoch_ns, s->ficlk_hz, NANOSECONDS_PER_SECOND);
}

/* the time of tick @k after the epoch (rounded up) */
static int64_t ecap_tick_time(TIK3EcapState *s, uint64_t k)
{
    uint64_t t = muldiv64(k, NANOSECONDS_PER_SECOND, s->ficlk_hz);

    if (muldiv64(t, s->ficlk_hz, NANOSECONDS_PER_SECOND) != k) {
        t++;
    }
    return s->epoch_ns + t;
}

static void ecap_irq_eval(TIK3EcapState *s)
{
    if ((s->ecflg & s->eceint & F_ALL) && !(s->ecflg & F_INT)) {
        s->ecflg |= F_INT;
        qemu_irq_raise(s->irq);
        qemu_irq_lower(s->irq);
    }
}

static void ecap_flag(TIK3EcapState *s, uint16_t f)
{
    s->ecflg |= f;
    ecap_irq_eval(s);
}

static void ecap_drive(TIK3EcapState *s)
{
    bool lvl = false;

    if (s->ecctl & CAP_APWM) {
        lvl = ((uint64_t)s->tscnt < s->cap[1]) ^ !!(s->ecctl & APWMPOL);
    }
    if (lvl != s->out_level) {
        s->out_level = lvl;
        qemu_set_irq(s->apwm, lvl);
    }
}

/* APWM: the period (CTR = PRD): shadow loads, flag, sync out */
static void ecap_apwm_period(TIK3EcapState *s)
{
    s->cap[0] = s->cap[2];
    s->cap[1] = s->cap[3];
    ecap_flag(s, F_PRDEQ);
    if (SYNCO_SEL(s->ecctl) == 1) {
        qemu_irq_raise(s->synco);
        qemu_irq_lower(s->synco);
    }
}

/* bring TSCNT from s->epoch_ns to @now, with the events on the way */
static void ecap_advance(TIK3EcapState *s, int64_t now)
{
    uint64_t target, done = 0;

    if (!s->running) {
        return;
    }
    target = ecap_ticks(s, now);
    if (!(s->ecctl & CAP_APWM)) {
        uint64_t c = (uint64_t)s->tscnt + target;

        if (c > UINT32_MAX) {
            ecap_flag(s, F_CNTOVF);
        }
        s->tscnt = c;
        done = target;
    }
    while (done < target) {
        uint64_t n = target - done, c = s->tscnt, prd = s->cap[0];
        uint64_t cmp = s->cap[1], d, cyc = prd + 1;

        if (!s->prd_hit && c <= prd && n > 2 * cyc) {
            /* whole periods: their flags and shadow loads once */
            done += (n / cyc - 1) * cyc;
            if (cmp <= prd) {
                ecap_flag(s, F_CMPEQ);
            }
            ecap_apwm_period(s);
            continue;
        }
        /*
         * TSCNT = PRD resets the counter at the next tick (12.4.1.3.1.2),
         * also when the shadow load at that match changed CAP1.
         */
        if (s->prd_hit || c == prd) {
            d = 1;                      /* to 0 */
        } else if (c < prd) {
            d = (cmp > c && cmp < prd ? cmp : prd) - c;
        } else {
            d = (1ull << 32) - c;       /* past CAP1: to the wrap */
        }
        if (n < d) {
            s->tscnt = c + n;
            done = target;
            break;
        }
        done += d;
        if (s->prd_hit || c == prd || c + d > UINT32_MAX) {
            if (!s->prd_hit && c != prd) {
                ecap_flag(s, F_CNTOVF);
            }
            s->prd_hit = false;
            s->tscnt = 0;
        } else {
            s->tscnt = c + d;
            if (s->tscnt == cmp) {
                ecap_flag(s, F_CMPEQ);
            }
            if (s->tscnt == prd) {
                ecap_apwm_period(s);
                s->prd_hit = true;
            }
        }
        ecap_drive(s);
    }
    s->epoch_ns = ecap_tick_time(s, target);    /* whole ticks only */
}

static void ecap_rebase(TIK3EcapState *s, int64_t now)
{
    if (!(s->ecctl & CAP_APWM)) {
        s->prd_hit = false;
    }
    s->running = (s->ecctl & TSCNTSTP) && s->ficlk_hz;
    s->epoch_ns = now;
    ecap_drive(s);
    ecap_schedule(s);
}

static void ecap_schedule(TIK3EcapState *s)
{
    uint64_t c = s->tscnt, prd = s->cap[0], cmp = s->cap[1], d;

    if (!s->running) {
        timer_del(s->timer);
        return;
    }
    if (!(s->ecctl & CAP_APWM)) {
        d = (1ull << 32) - c;           /* the overflow */
    } else if (s->prd_hit || c == prd) {
        d = 1;
    } else if (c < prd) {
        d = (cmp > c && cmp < prd ? cmp : prd) - c;
    } else {
        d = (1ull << 32) - c;
    }
    timer_mod(s->timer, ecap_tick_time(s, d));
}

static void ecap_timer_cb(void *opaque)
{
    TIK3EcapState *s = opaque;

    ecap_advance(s, ecap_now());
    ecap_schedule(s);
}

/* ---- capture (12.4.1.3.1.1) ---- */

static void ecap_event(TIK3EcapState *s, bool rising)
{
    unsigned k = s->mod4;

    if (s->frozen || rising == !!(s->ecctl & CAPPOL(k))) {
        return;             /* stopped, or not this slot's polarity */
    }
    if (s->ecctl & CAPLDEN) {
        s->cap[k] = s->tscnt;
    }
    if (s->ecctl & CTRRST(k)) {
        s->tscnt = 0;
    }
    /*
     * HW-VERIFY(ecap): in continuous mode Mod4 wraps after CEVT4 whatever STOPVALUE says (a 4-deep circular buffer); TI: sheet 103 STOPVALUE text speaks of one-shot mode only, C28x-era texts call it the wrap value in continuous mode; check: ECAP0 continuous, STOPVALUE = 1, CAPLDEN = 1, four rising edges on ECAP0_IN: CAP3 and CAP4 loaded (non-zero) means a 4-deep wrap
     * One-shot: at event STOPVALUE + 1 Mod4 freezes and ECCTL.CAPLDEN is
     * cleared, inhibiting the CAP loads (12.4.1.3.1.1.5 "During one-shot
     * operation, this bit is cleared ... automatically when a stop
     * condition occurs"); REARM_RESET sets it again (below).
     */
    if ((s->ecctl & CONT_ONESHT) && k == STOPVALUE(s->ecctl)) {
        s->frozen = true;
        s->ecctl &= ~CAPLDEN;
    } else {
        s->mod4 = (k + 1) & 3;
    }
    ecap_flag(s, F_CEVT(k));
}

static void ecap_capin(void *opaque, int n, int level)
{
    TIK3EcapState *s = opaque;
    int64_t now = ecap_now();
    unsigned ps = EVTFLTPS(s->ecctl);
    bool rising = level && !s->in_level;
    bool falling = !level && s->in_level;

    s->in_level = level;
    if ((s->ecctl & CAP_APWM) || (!rising && !falling)) {
        return;                         /* APWM: the pin is an output */
    }
    ecap_advance(s, now);
    /*
     * HW-VERIFY(ecap): with EVTFLTPS = N (1-31) the prescaled signal toggles on every Nth rising input edge (one rising edge out per 2N in), and its edges go to the polarity selects; TI: sheet 103 EVTFLTPS "Divide by 2N", 12.4.1.3.1.1.1 shows the divided waveform, 12.4.1.1.1 says 1 to 16; check: ECAP0 EVTFLTPS = 2 (divide by 4), CAP1POL rising, 8 rising edges on ECAP0_IN: CEVT1 and CEVT2 (with CAP2POL rising) each once
     */
    if (ps) {
        if (!rising) {
            return;
        }
        if (++s->pscnt < ps) {
            return;
        }
        s->pscnt = 0;
        s->psout = !s->psout;
        ecap_event(s, s->psout);
    } else {
        ecap_event(s, rising);
    }
    ecap_schedule(s);
}

static void ecap_sync(TIK3EcapState *s)
{
    int64_t now = ecap_now();

    ecap_advance(s, now);
    if (s->ecctl & SYNCI_EN) {
        s->tscnt = s->cntphs;
        s->prd_hit = false;
    }
    if (SYNCO_SEL(s->ecctl) == 0) {
        qemu_irq_raise(s->synco);
        qemu_irq_lower(s->synco);
    }
    ecap_drive(s);
    ecap_schedule(s);
}

static void ecap_synci(void *opaque, int n, int level)
{
    if (level) {
        ecap_sync(opaque);
    }
}

/* ---- registers ---- */

static uint32_t ecap_read32(TIK3EcapState *s, hwaddr off)
{
    switch (off) {
    case R_TSCNT:
        return s->tscnt;
    case R_CNTPHS:
        return s->cntphs;
    case R_CAP1 ... R_CAP4:
        return s->cap[(off - R_CAP1) / 4];
    case R_ECCTL:
        return s->ecctl;
    case R_ECINT_EN_FLG:
        return s->eceint | (uint32_t)s->ecflg << 16;
    case R_ECINT_CLR_FRC:
        return 0;
    case R_PID:
        return ECAP_PID;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ecap: read of 0x%02x\n",
                      (unsigned)off);
        return 0;
    }
}

/* write @v under @mask (the bytes the access covers) to the word at @off */
static void ecap_write32(TIK3EcapState *s, hwaddr off, uint32_t v,
                         uint32_t mask, int64_t now)
{
    uint32_t old;
    int k;

    switch (off) {
    case R_TSCNT:
        s->tscnt = (s->tscnt & ~mask) | (v & mask);
        s->prd_hit = false;
        break;
    case R_CNTPHS:
        s->cntphs = (s->cntphs & ~mask) | (v & mask);
        break;
    case R_CAP1 ... R_CAP4:
        k = (off - R_CAP1) / 4;
        s->cap[k] = (s->cap[k] & ~mask) | (v & mask);
        /* APWM: CAP1/CAP2 writes also go to the shadows CAP3/CAP4 */
        if ((s->ecctl & CAP_APWM) && k < 2) {
            s->cap[k + 2] = s->cap[k];
        }
        break;
    case R_ECCTL:
        old = s->ecctl;
        s->ecctl = (old & ~(mask & ECCTL_RW)) | (v & mask & ECCTL_RW);
        /*
         * REARM_RESET (sheet 103): Mod4 to 0, unfrozen, capture register
         * loads enabled: CAPLDEN set again, the one-shot stop's clear undone.
         * HW-VERIFY(ecap): a re-arm sets ECCTL.CAPLDEN (cleared by the one-shot stop); TI: sheet 103 REARM_RESET "3. Enables Capture Register Loads" and 12.4.1.3.1.1.5 (the stop clears CAPLDEN) vs 12.4.1.3.1.1.3 "permits loading ... providing the ECAP_ECCTL[8] CAPLDEN bit is set"; check: ECAP0 ECCTL = 0x00130100 (one-shot, STOPVALUE 1, TSCNTSTP, CAPLDEN), two rising edges on ECAP0_IN, read ECCTL bit 8 (0), write REARM_RESET (bit 19) alone in the high half, read bit 8 (1 = the model)
         */
        if (v & mask & REARM) {
            s->mod4 = 0;
            s->frozen = false;
            s->ecctl |= CAPLDEN;
        }
        if ((old ^ s->ecctl) & CAP_APWM) {
            s->pscnt = 0;
            s->psout = false;
        }
        if ((old ^ s->ecctl) & (TSCNTSTP | CAP_APWM | APWMPOL)) {
            ecap_rebase(s, now);
        }
        if ((old ^ s->ecctl) & (0x1f << 9)) {
            s->pscnt = 0;
        }
        if (v & mask & SWSYNC) {
            ecap_sync(s);
        }
        break;
    case R_ECINT_EN_FLG:
        s->eceint = (s->eceint & ~mask) | (v & mask & F_ALL);
        ecap_irq_eval(s);
        break;
    case R_ECINT_CLR_FRC:
        v &= mask;
        s->ecflg &= ~(v & 0xff);
        s->ecflg |= (v >> 16) & F_ALL;
        ecap_irq_eval(s);
        break;
    case R_PID:
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ecap: write of 0x%02x\n",
                      (unsigned)off);
        break;
    }
}

static uint64_t ecap_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3EcapState *s = opaque;
    uint32_t v;

    ecap_advance(s, ecap_now());
    v = ecap_read32(s, off & ~3);
    return size == 4 ? v : extract32(v, (off & 3) * 8, size * 8);
}

static void ecap_write(void *opaque, hwaddr off, uint64_t v, unsigned size)
{
    TIK3EcapState *s = opaque;
    int64_t now = ecap_now();
    unsigned sh = (off & 3) * 8;
    uint32_t mask = size == 4 ? UINT32_MAX : MAKE_64BIT_MASK(sh, size * 8);

    ecap_advance(s, now);
    ecap_write32(s, off & ~3, (uint32_t)v << sh, mask, now);
    ecap_drive(s);
    ecap_schedule(s);
}

static const MemoryRegionOps ecap_ops = {
    .read = ecap_read,
    .write = ecap_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = { .min_access_size = 1, .max_access_size = 4 },
    .valid = { .min_access_size = 1, .max_access_size = 8 },
};

static void ecap_reset_hold(Object *obj, ResetType type)
{
    TIK3EcapState *s = TI_K3_ECAP(obj);

    timer_del(s->timer);
    memset(s->cap, 0, sizeof(s->cap));
    s->cntphs = 0;
    s->ecctl = 0x00060000;              /* sheet 103: STOPVALUE 3 */
    s->eceint = s->ecflg = 0;
    s->tscnt = 0;
    s->epoch_ns = ecap_now();
    s->running = false;
    s->mod4 = 0;
    s->frozen = false;
    s->pscnt = 0;
    s->psout = false;
    s->prd_hit = false;
}

static void ecap_reset_exit(Object *obj, ResetType type)
{
    TIK3EcapState *s = TI_K3_ECAP(obj);

    s->out_level = false;
    qemu_set_irq(s->apwm, 0);
}

static void ecap_init(Object *obj)
{
    TIK3EcapState *s = TI_K3_ECAP(obj);
    DeviceState *dev = DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &ecap_ops, s, TYPE_TI_K3_ECAP,
                          0x100);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_out_named(dev, &s->apwm, TI_K3_ECAP_OUT, 1);
    qdev_init_gpio_out_named(dev, &s->synco, TI_K3_ECAP_SYNCO, 1);
    qdev_init_gpio_in_named(dev, ecap_capin, TI_K3_ECAP_IN, 1);
    qdev_init_gpio_in_named(dev, ecap_synci, TI_K3_ECAP_SYNCI, 1);
}

static void ecap_realize(DeviceState *dev, Error **errp)
{
    TIK3EcapState *s = TI_K3_ECAP(dev);

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ecap_timer_cb, s);
}

static void ecap_unrealize(DeviceState *dev)
{
    timer_free(TI_K3_ECAP(dev)->timer);
}

static const VMStateDescription vmstate_ecap = {
    .name = TYPE_TI_K3_ECAP,
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, TIK3EcapState),
        VMSTATE_UINT32(ficlk_hz, TIK3EcapState),
        VMSTATE_UINT32_ARRAY(cap, TIK3EcapState, 4),
        VMSTATE_UINT32(cntphs, TIK3EcapState),
        VMSTATE_UINT32(ecctl, TIK3EcapState),
        VMSTATE_UINT16(eceint, TIK3EcapState),
        VMSTATE_UINT16(ecflg, TIK3EcapState),
        VMSTATE_UINT32(tscnt, TIK3EcapState),
        VMSTATE_INT64(epoch_ns, TIK3EcapState),
        VMSTATE_BOOL(running, TIK3EcapState),
        VMSTATE_UINT8(mod4, TIK3EcapState),
        VMSTATE_BOOL(frozen, TIK3EcapState),
        VMSTATE_UINT8(pscnt, TIK3EcapState),
        VMSTATE_BOOL(psout, TIK3EcapState),
        VMSTATE_BOOL(in_level, TIK3EcapState),
        VMSTATE_BOOL(out_level, TIK3EcapState),
        VMSTATE_BOOL_V(prd_hit, TIK3EcapState, 2),
        VMSTATE_END_OF_LIST()
    }
};

static const Property ecap_properties[] = {
    /*
     * HW-VERIFY(ecap): ECAP_FICLK, the TSCNT rate, is 125 MHz; TI: TRM 12.4.1.1.2 names ECAP_FICLK without a rate; TI's PM data (PDK sciclient rm_pm_hal soc/j784s4 devices.c, J784S4_DEV_ECAP0_VBUS_CLK = MAIN PLL CHIP_DIV1 / 4); check: ECAP0 ECCTL = 0x00160000 (TSCNTSTP), read TSCNT (0x03100000) twice 1 ms apart by the GTC: 125000 apart
     */
    DEFINE_PROP_UINT32("ficlk-hz", TIK3EcapState, ficlk_hz, 125000000),
};

static void ecap_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 ECAP";
    dc->realize = ecap_realize;
    dc->unrealize = ecap_unrealize;
    dc->vmsd = &vmstate_ecap;
    rc->phases.hold = ecap_reset_hold;
    rc->phases.exit = ecap_reset_exit;
    device_class_set_props(dc, ecap_properties);
}

static const TypeInfo ecap_types[] = {
    {
        .name = TYPE_TI_K3_ECAP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3EcapState),
        .instance_init = ecap_init,
        .class_init = ecap_class_init,
    },
};

DEFINE_TYPES(ecap_types)
