/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 Error Location Module (ELM0 of the J784S4)
 *
 * Sources: J784S4 TRM SPRUJ52E 12.3.5 (12.3.5.2.1 software reset,
 * 12.3.5.2.3 interrupt, 12.3.5.2.4-12.3.5.2.6 processing, Table 12-279
 * status decoding, 12.3.5.3.2/12.3.5.3.3 worked examples) and the
 * register workbook J784S4_Registers_Public_20250808 sheet 112_ELM0
 * (offsets, resets, field access). Base 0x05380000 (TRM Table 2-1 ELM0),
 * one level interrupt ELM0_ELM_POROCPSINTERRUPT_LVL_OUT_0 (appendix
 * J784S4_Appendix_Public_20250628: GIC INTID 41, MAIN2MCU_LVL_INTRTR0
 * input 7, R5FSSx_COREy input 279).
 *
 * What it does: eight syndrome contexts (SYNDROME_FRAGMENT_0..6_i, stride
 * 40h); writing SYNDROME_VALID (FRAGMENT_6_i bit 16) runs the BCH error
 * location for that context at once: the 4-, 8- or 16-bit BCH code over
 * GF(2^13) (ECC_BCH_LEVEL 0, 1, 2), the input taken as the remainder of
 * the read buffer times x^(13 t) modulo the code's generator, as the GPMC
 * computes it; syndromes, Berlekamp-Massey, then a Chien search over the
 * buffer's ECC_SIZE * 4 bit addresses. The result goes to
 * LOCATION_STS_i (ECC_CORRECTABLE, ECC_NB_ERRORS, stride 100h) and
 * ERROR_LOCATION_0..15_i (bit addresses in ascending order, stride 100h);
 * SYNDROME_VALID clears; IRQSTATUS LOC_VALID_i sets; in page mode
 * (PAGE_CTRL not 0) PAGE_VALID sets once every tagged context has
 * LOC_VALID. IRQSTATUS is write-1-to-clear; the line is IRQSTATUS &
 * IRQENABLE. Early completion (no error; more errors than the level)
 * leaves ERROR_LOCATION_n_i unchanged (TRM 12.3.5.2.5). SOFTRESET
 * returns every register to its reset and then reads 0; RESETDONE then
 * reads 1.
 * Checked against TI's worked examples: 12.3.5.3.2 (BCH8, four errors at
 * 1AFh, 426h, 775h, D7Ch) and 12.3.5.3.3 polynomials 0, 2 and 3
 * (tests/qtest/j784s4-elm-gpmc-test.c).
 *
 * Limits: the engine finishes within the write that starts it (the
 * hardware takes time and serves waiting contexts round-robin: the order
 * of completion is not observable here). CLOCKACTIVITYOCP, SIDLEMODE and
 * AUTOGATING are stored, nothing behind them (no idle protocol).
 *
 * HW-VERIFY(elm): ERROR_LOCATION bit address p of an error is the power
 * x^(p + 13 t) found by the search, i.e. the input is the remainder of
 * the buffer times x^(13 t); TI: 12.3.5.3.2 and polynomials 0 and 2 of
 * 12.3.5.3.3 decode to TI's addresses this way, but 12.3.5.3.3 gives
 * polynomial 1 the addresses 4h and 1036h where this model finds 4h and a
 * root at x^158 (below 13 t = 208: no buffer address; the model reports
 * it uncorrectable); check: on a board load 12.3.5.3.3's polynomial 1
 * with ECC_BCH_LEVEL 2 and ECC_SIZE 420h, read LOCATION_STS_1 and
 * ERROR_LOCATION_0/1_1.
 * HW-VERIFY(elm): a root whose bit address is ECC_SIZE * 4 or more is
 * not a location; when fewer locations than the locator's degree are
 * found the status is ECC_CORRECTABLE 0, ECC_NB_ERRORS the degree, and
 * the locations found are written; TI: 12.3.5.2.4 gives the buffer length past
 * which the engine stops searching for errors,
 * 12.3.5.2.5 full runs log locations as found; check: on a board run
 * 12.3.5.3.2's polynomial with ECC_SIZE 100h and read LOCATION_STS_0.
 * HW-VERIFY(elm): ECC_BCH_LEVEL 3 (TI: reserved) decodes as 16-bit; TI:
 * sheet 112 lists 0-2 only; check: on a board load a BCH16 polynomial
 * with level 3 and compare LOCATION_STS_0 with level 2.
 * HW-VERIFY(elm): SYSSTS RESETDONE reads 0 from power-on or a module
 * (LPSC) reset until a SOFTRESET completes, then 1; TI: sheet 112 gives
 * reset 0 and "on SW user perspective when module is accessible is 1",
 * Table 12-283 polls it to 1 after SOFTRESET; check: on a board read
 * 0x05380014 after enabling LPSC 8, then after writing SOFTRESET.
 * HW-VERIFY(elm): sub-word writes merge into the 32-bit register (W1C:
 * the other bytes write 0); TI: silent for the ELM; check: on a board
 * write a byte to 0x05380080 and read the word back.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-k3-elm.h"
#include "migration/vmstate.h"

#define ELM_REVISION            0x000
#define ELM_SYSCONFIG           0x010
#define ELM_SYSSTS              0x014
#define ELM_IRQSTS              0x018
#define ELM_IRQEN               0x01c
#define ELM_LOCATION_CONFIG     0x020
#define ELM_PAGE_CTRL           0x080
#define ELM_SYNDROME_BASE       0x400   /* + 40h i + 4 k */
#define ELM_LOCATION_STS_BASE   0x800   /* + 100h i */
#define ELM_ERROR_LOC_BASE      0x880   /* + 100h i + 4 n */

#define ELM_REVISION_VAL        0x20
#define ELM_SYSCONFIG_RESET     0x11
#define ELM_SYSCONFIG_MASK      0x11b
#define ELM_SYSCONFIG_SOFTRESET 0x2
#define ELM_IRQ_MASK            0x1ff
#define ELM_IRQ_PAGE_VALID      0x100
#define ELM_LOCCFG_MASK         0x07ff0003
#define ELM_PAGE_CTRL_MASK      0xff
#define ELM_FRAG6_MASK          0x0001ffff
#define ELM_SYNDROME_VALID      0x00010000
#define ELM_STS_CORRECTABLE     0x100
#define ELM_STS_NB_MASK         0x1f
#define ELM_LOC_MASK            0x1fff

/* GF(2^13), x^13 + x^4 + x^3 + x + 1 (the GPMC/ELM BCH field) */
#define GF_M        13
#define GF_N        ((1 << GF_M) - 1)
#define GF_POLY     0x201b
#define ELM_TMAX    16

static uint16_t gf_exp[2 * GF_N];
static uint16_t gf_log[GF_N + 1];

static void gf_init(void)
{
    uint32_t x = 1;

    if (gf_exp[0]) {
        return;
    }
    for (int i = 0; i < GF_N; i++) {
        gf_exp[i] = x;
        gf_log[x] = i;
        x <<= 1;
        if (x >> GF_M) {
            x ^= GF_POLY;
        }
    }
    for (int i = GF_N; i < 2 * GF_N; i++) {
        gf_exp[i] = gf_exp[i - GF_N];
    }
}

static inline uint16_t gf_mul(uint16_t a, uint16_t b)
{
    return (a && b) ? gf_exp[gf_log[a] + gf_log[b]] : 0;
}

static inline uint16_t gf_div(uint16_t a, uint16_t b)
{
    return a ? gf_exp[gf_log[a] + GF_N - gf_log[b]] : 0;
}

static void elm_update_irq(TIK3ElmState *s)
{
    qemu_set_irq(s->irq, !!(s->irqstatus & s->irqenable & ELM_IRQ_MASK));
}

/*
 * Run context @i: TRM 12.3.5.2.5-12.3.5.2.6. Returns nothing; leaves the
 * status, the locations (full runs only), LOC_VALID_i and PAGE_VALID.
 */
static void elm_process(TIK3ElmState *s, int i)
{
    static const int level_t[4] = { 4, 8, 16, 16 };
    int t = level_t[s->location_config & 3];
    int nbits = GF_M * t;
    uint32_t span = ((s->location_config >> 16) & 0x7ff) * 4;
    uint16_t S[2 * ELM_TMAX + 1] = { 0 };
    uint16_t C[2 * ELM_TMAX + 1] = { 1 }, B[2 * ELM_TMAX + 1] = { 1 };
    uint16_t T[2 * ELM_TMAX + 1];
    uint16_t b = 1, sts;
    int L = 0, m = 1, found = 0;
    bool any = false;

    /* syndromes S_j = r(alpha^j), j = 1..2t, of the input remainder r */
    for (int k = 0; k < nbits; k++) {
        if (!((s->syndrome[i][k / 32] >> (k % 32)) & 1)) {
            continue;
        }
        any = true;
        for (int j = 1; j <= 2 * t; j++) {
            S[j] ^= gf_exp[(j * k) % GF_N];
        }
    }
    if (!any) {
        /* early completion, no error (Table 12-279 row 1) */
        sts = ELM_STS_CORRECTABLE;
        goto done;
    }

    /* Berlekamp-Massey: the error locator C(x) of degree L */
    for (int n = 0; n < 2 * t; n++) {
        uint16_t d = S[n + 1];

        for (int k = 1; k <= L; k++) {
            d ^= gf_mul(C[k], S[n + 1 - k]);
        }
        if (d == 0) {
            m++;
            continue;
        }
        memcpy(T, C, sizeof(T));
        for (int k = m; k <= 2 * t; k++) {
            C[k] ^= gf_mul(gf_div(d, b), B[k - m]);
        }
        if (2 * L <= n) {
            L = n + 1 - L;
            memcpy(B, T, sizeof(B));
            b = d;
            m = 1;
        } else {
            m++;
        }
    }
    if (L > t) {
        /* early completion, too many errors (Table 12-279 row 3) */
        sts = MIN(L, ELM_STS_NB_MASK);
        goto done;
    }

    /*
     * Chien search over the buffer's bit addresses p: the error at x^e,
     * e = p + 13 t, is a root alpha^-e of C. Ascending p as TI's examples.
     */
    for (uint32_t p = 0; p < span && p + nbits < GF_N && found < L; p++) {
        uint32_t e = p + nbits;
        uint16_t v = 0;

        for (int k = 0; k <= L; k++) {
            if (C[k]) {
                v ^= gf_exp[(gf_log[C[k]] + (GF_N - e) * (uint32_t)k) % GF_N];
            }
        }
        if (v == 0) {
            s->error_location[i][found++] = p & ELM_LOC_MASK;
        }
    }
    sts = (found == L ? ELM_STS_CORRECTABLE : 0) | (L & ELM_STS_NB_MASK);

done:
    s->location_status[i] = sts;
    s->syndrome[i][6] &= ~ELM_SYNDROME_VALID;
    s->irqstatus |= 1u << i;
    if (s->page_ctrl &&
        (s->irqstatus & s->page_ctrl) == s->page_ctrl) {
        s->irqstatus |= ELM_IRQ_PAGE_VALID;
    }
}

static void elm_reset_regs(TIK3ElmState *s)
{
    s->sysconfig = ELM_SYSCONFIG_RESET;
    s->sysstatus = 0;
    s->irqstatus = 0;
    s->irqenable = 0;
    s->location_config = 0;
    s->page_ctrl = 0;
    memset(s->syndrome, 0, sizeof(s->syndrome));
    memset(s->location_status, 0, sizeof(s->location_status));
    memset(s->error_location, 0, sizeof(s->error_location));
}

static bool elm_decode(hwaddr off, int *i, int *k)
{
    if (off >= ELM_SYNDROME_BASE && off < ELM_SYNDROME_BASE + 0x200) {
        *i = (off - ELM_SYNDROME_BASE) / 0x40;
        *k = ((off - ELM_SYNDROME_BASE) % 0x40) / 4;
        return *k < TI_K3_ELM_FRAGS;
    }
    return false;
}

static bool elm_decode_loc(hwaddr off, int *i, int *n)
{
    if (off >= ELM_LOCATION_STS_BASE && off < ELM_LOCATION_STS_BASE + 0x800) {
        hwaddr r = (off - ELM_LOCATION_STS_BASE) % 0x100;

        *i = (off - ELM_LOCATION_STS_BASE) / 0x100;
        if (r == 0) {
            *n = -1;
            return true;
        }
        if (r >= 0x80 && r < 0x80 + 4 * TI_K3_ELM_LOCS) {
            *n = (r - 0x80) / 4;
            return true;
        }
    }
    return false;
}

static uint32_t elm_read32(TIK3ElmState *s, hwaddr off, bool *ok)
{
    int i, k;

    *ok = true;
    switch (off) {
    case ELM_REVISION:
        return ELM_REVISION_VAL;
    case ELM_SYSCONFIG:
        return s->sysconfig & ~ELM_SYSCONFIG_SOFTRESET;
    case ELM_SYSSTS:
        return s->sysstatus;
    case ELM_IRQSTS:
        return s->irqstatus;
    case ELM_IRQEN:
        return s->irqenable;
    case ELM_LOCATION_CONFIG:
        return s->location_config;
    case ELM_PAGE_CTRL:
        return s->page_ctrl;
    }
    if (elm_decode(off, &i, &k)) {
        return s->syndrome[i][k];
    }
    if (elm_decode_loc(off, &i, &k)) {
        return k < 0 ? s->location_status[i] : s->error_location[i][k];
    }
    *ok = false;
    return 0;
}

/* @val already merged for sub-word writes; @w1 the bits written as 1 */
static void elm_write32(TIK3ElmState *s, hwaddr off, uint32_t val,
                        uint32_t w1)
{
    int i, k;

    switch (off) {
    case ELM_SYSCONFIG:
        if (val & ELM_SYSCONFIG_SOFTRESET) {
            elm_reset_regs(s);
            s->sysstatus = 1;           /* RESETDONE */
        } else {
            s->sysconfig = val & ELM_SYSCONFIG_MASK;
        }
        break;
    case ELM_IRQSTS:
        s->irqstatus &= ~(w1 & ELM_IRQ_MASK);
        break;
    case ELM_IRQEN:
        s->irqenable = val & ELM_IRQ_MASK;
        break;
    case ELM_LOCATION_CONFIG:
        s->location_config = val & ELM_LOCCFG_MASK;
        break;
    case ELM_PAGE_CTRL:
        s->page_ctrl = val & ELM_PAGE_CTRL_MASK;
        break;
    case ELM_REVISION:
    case ELM_SYSSTS:
        break;                          /* read-only */
    default:
        if (elm_decode(off, &i, &k)) {
            if (k == 6) {
                s->syndrome[i][6] = val & ELM_FRAG6_MASK;
                if (val & ELM_SYNDROME_VALID) {
                    elm_process(s, i);
                }
            } else {
                s->syndrome[i][k] = val;
            }
        } else if (!elm_decode_loc(off, &i, &k)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-elm: write to unknown "
                          "offset 0x%03" HWADDR_PRIx "\n", off);
        }
        break;
    }
    elm_update_irq(s);
}

static uint64_t elm_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3ElmState *s = opaque;
    bool ok;
    uint32_t v = elm_read32(s, addr & ~3ULL, &ok);

    if (!ok) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-elm: read from unknown "
                      "offset 0x%03" HWADDR_PRIx "\n", addr);
    }
    return extract32(v, (addr & 3) * 8, size * 8);
}

static void elm_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    TIK3ElmState *s = opaque;
    hwaddr off = addr & ~3ULL;
    int sh = (addr & 3) * 8;
    uint32_t mask = (size == 4) ? 0xffffffffu : ((1u << (size * 8)) - 1) << sh;
    uint32_t w = ((uint32_t)val << sh) & mask;
    bool ok;
    uint32_t old = elm_read32(s, off, &ok);

    /* the SOFTRESET bit reads 0 */
    elm_write32(s, off, (old & ~mask) | w, w);
}

static const MemoryRegionOps elm_ops = {
    .read = elm_read,
    .write = elm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

static void elm_reset_hold(Object *obj, ResetType type)
{
    TIK3ElmState *s = TI_K3_ELM(obj);

    elm_reset_regs(s);
    elm_update_irq(s);
}

static void elm_init(Object *obj)
{
    TIK3ElmState *s = TI_K3_ELM(obj);

    gf_init();
    memory_region_init_io(&s->iomem, obj, &elm_ops, s, "elm0",
                          TI_K3_ELM_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static const VMStateDescription vmstate_elm = {
    .name = TYPE_TI_K3_ELM,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(sysconfig, TIK3ElmState),
        VMSTATE_UINT32(sysstatus, TIK3ElmState),
        VMSTATE_UINT32(irqstatus, TIK3ElmState),
        VMSTATE_UINT32(irqenable, TIK3ElmState),
        VMSTATE_UINT32(location_config, TIK3ElmState),
        VMSTATE_UINT32(page_ctrl, TIK3ElmState),
        VMSTATE_UINT32_2DARRAY(syndrome, TIK3ElmState, TI_K3_ELM_POLYS,
                               TI_K3_ELM_FRAGS),
        VMSTATE_UINT32_ARRAY(location_status, TIK3ElmState,
                             TI_K3_ELM_POLYS),
        VMSTATE_UINT32_2DARRAY(error_location, TIK3ElmState,
                               TI_K3_ELM_POLYS, TI_K3_ELM_LOCS),
        VMSTATE_END_OF_LIST()
    },
};

static void elm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 Error Location Module";
    dc->vmsd = &vmstate_elm;
    rc->phases.hold = elm_reset_hold;
}

static const TypeInfo elm_info = {
    .name = TYPE_TI_K3_ELM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3ElmState),
    .instance_init = elm_init,
    .class_init = elm_class_init,
};

static void elm_register_types(void)
{
    type_register_static(&elm_info);
}

type_init(elm_register_types)
