/*
 * TI J784S4 ATL0: Audio Tracking Logic (TRM SPRUJ52E 12.5.1)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TRM SPRUJ52E 12.5.1.1 (features, not-supported list, Table
 * 12-376 clocks and reset); register workbook
 * J784S4_Registers_Public_20250808 sheet 4_atl0 (29 registers, field
 * text); TRM 5.5.2 (integration: MOD_OUT unconnected, ATCLK and the word
 * select muxes); TISCI J784S4 SoC doc clocks.txt "Clocks for ATL0 Device" (ID 2:
 * ATL_CLK mux, ATCLK_OUT 0-3 outputs, AWS/BWS muxed inputs from the
 * McASP frame syncs); TI Linux 11.02.18 drivers/clk/ti/clk-dra7-atl.c
 * (same register layout: enable = ATLCR.INT_DIV then SWEN = 1, disable =
 * SWEN = 0, ATCLK = parent / (INT_DIV + 1)). TI documents the measuring
 * and adjusting circuits only in NDA TRMs (TI E2E thread 671374); where
 * the public text is silent the model says HW-VERIFY.
 *
 * One module, four instances i = 0-3 at 0x200 + 0x80 i:
 *   PPMR    0x00  PPM_SD (15), PPM_SET (8:0), R/W
 *   BBSR    0x04  SMP_CNT (15:0), RO: the measuring circuit's count
 *   ATLCR   0x08  CLK_DIV_SEL (5), INT_DIV (4:0, reset 24), R/W
 *   SWEN    0x10  ENABLE (0), R/W
 *   BWSMUX  0x14  SELECT (3:0): atl_io_port_bws[SELECT]
 *   AWSMUX  0x18  SELECT (3:0): atl_io_port_aws[SELECT]
 *   PCLKMUX 0x1C  SELECT (0): core clock 0 vbus_clk, 1 atl_clk
 * plus REVISION at 0x000 (RO, 0A072100h). Reserved bits read 0 and
 * ignore writes; offsets the workbook does not list read 0 and log a
 * guest error.
 *
 * Behaviour:
 * - ATCLK (clock output "atclk<i>", the TISCI ATL_IO_PORT_ATCLK_OUT_<i>):
 *   with ENABLE = 1, core / (INT_DIV + 1), adjusted by PPM_SET / 2^20,
 *   down when PPM_SD = 1, up when 0 (the workbook's PPMR text); with
 *   ENABLE = 0 the output is stopped (period 0). The model gives the
 *   average frequency of the pulse-stolen clock, not its cycle pattern.
 *   HW-VERIFY(atl-atclk-off): ATCLK stops while ENABLE = 0; TI: silent
 *   (Linux gates the clock by SWEN = 0); check: scope an ATCLK-driven
 *   McASP AHCLKX with SWEN 0.
 *   HW-VERIFY(atl-ppm-avg): pulse stealing averages to exactly
 *   core / (INT_DIV + 1) * (1 +/- PPM_SET / 2^20); TI: PPMR "PPM
 *   adjustment = PPMSET/2^20", the stealing pattern undocumented; check:
 *   count ATCLK edges over 1 s with PPM_SET = 511.
 * - Measuring circuit (BBSR): the selected AWS and BWS port inputs
 *   (GPIO inputs "aws" and "bws", 16 each, level; the SoC's McASP frame
 *   syncs drive them once a McASP model exists). While ENABLE = 1 a
 *   rising edge of the selected AWS starts a measurement, the next rising
 *   edge of the selected BWS ends it: SMP_CNT = core-clock cycles between
 *   the two, modulo 2^16.
 *   HW-VERIFY(atl-bbsr-unit): SMP_CNT counts core-clock cycles from an
 *   AWS rising edge to the next BWS rising edge; TI: "16-bit Sample
 *   Count" from AWS and BWS, "error counting timers" on the core clock
 *   (12.5.1.1.1), measurement "relative to an arbitrary initial value"
 *   (SWEN text), the circuit itself undocumented; check: drive AWS and
 *   BWS from two McASPs with a known offset and read BBSR.
 * - ENABLE = 0 forces the instance's internal state to its known state:
 *   SMP_CNT reads 0 and a measurement in progress is dropped (SWEN
 *   text: every register but ATLCR.INT_DIV goes to zero).
 *   HW-VERIFY(atl-swen-force): the forcing acts on the measuring and
 *   adjusting state, not on the software-written PPMR/ATLCR/mux
 *   registers, which keep their values; TI: the SWEN text has
 *   every register but ATLCR.INT_DIV go to zero; Linux writes
 *   ATLCR and the muxes before SWEN = 1, which would not work if they
 *   were held; check: write ATLCR = 5 with SWEN = 0 and read it back.
 * - PCLKMUX selects the instance's core clock: 0 vbus_clk (property
 *   "vbus-clk-hz"), 1 atl_clk (property "atl-clk-hz", the TISCI
 *   DEV_ATL0_ATL_CLK, default its parent 0 HSDIV2_16FFT_MAIN_4_HSDIVOUT1
 *   294.912 MHz as the DMSC model's table).
 *   HW-VERIFY(atl-pclkmux-inst): each instance's PCLKMUX selects its own
 *   core clock; TI: the field text says "ATL[0-3] core clock select" in
 *   each of the four registers and Linux writes only instance 0's;
 *   check: set ATL1 PCLKMUX only and measure ATCLK_OUT_1.
 *   HW-VERIFY(atl-vbus-hz): vbus_clk 250 MHz (MAIN_SYSCLK0 / 2); TI:
 *   TISCI lists no VBUS clock for ATL0; check: measure ATCLK with
 *   PCLKMUX = 0 and INT_DIV = 0.
 * - ATLCR.CLK_DIV_SEL selects MODCLK (AWS / 2^16 or / 2^12), which only
 *   leaves the module on ATL_MOD_OUT[3-0], not supported on this device
 *   (12.5.1.1.2): stored, nothing to drive.
 * - Reset: every register to the workbook's reset (mod_g_rst_n) at a
 *   system reset and at ATL0's LPSC module reset (PSC0 LPSC 4, the SoC
 *   wires it).
 *
 * - Ports: TRM 5.5.2.3 puts a device-level mux per instance (CTRL_MMR0
 *   ATL_AWSn_SEL/ATL_BWSn_SEL, n 0-3: McASP0-4 frame syncs, the
 *   AUDIO_EXT_REFCLKs) before the module's 16-way AWSMUX/BWSMUX.
 *   HW-VERIFY(atl-port-map): port n is fed by the device mux n (n 0-3),
 *   ports 4-15 unconnected; TI: silent on which port each feeds; check:
 *   route McASP0 AFSX by ATL_AWS1_SEL and find the AWSMUX value that
 *   measures it. The SoC drives ports 0-3 from those muxes
 *   (hw/arm/ti-j784s4.c, j784s4_atl_ws_update()).
 * - No interrupt: the appendix's interrupt sheets list none for ATL0.
 *
 * Limits: atl_clk does not follow the DMSC's TISCI set-freq/set-parent
 * or CTRL_MMR ATL_CLKSEL (a fixed property); no McASP consumes ATCLK and
 * the McASP model's frame syncs drive no pin (only its GPIO mode does);
 * smart ATL_CLK_STOP and
 * ATL_MOD_OUT are not supported on the device (12.5.1.1.2).
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "qemu/bitops.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j784s4-atl.h"

#define ATL_REVISION        0x000
#define ATL_INST_BASE       0x200
#define ATL_INST_STRIDE     0x80

#define ATL_PPMR            0x00
#define ATL_BBSR            0x04
#define ATL_ATLCR           0x08
#define ATL_SWEN            0x10
#define ATL_BWSMUX          0x14
#define ATL_AWSMUX          0x18
#define ATL_PCLKMUX         0x1C

#define ATL_PPMR_SD         (1u << 15)
#define ATL_PPMR_SET        0x1FFu
#define ATL_ATLCR_INT_DIV   0x1Fu
#define ATL_SWEN_ENABLE     1u
#define ATL_MUX_MASK        0xFu
#define ATL_PCLKMUX_MASK    1u
#define ATL_BBSR_MASK       0xFFFFu

/*
 * Offset, reset and R/W mask of each register (row 0 REVISION, in the
 * module; then the instance's registers, offsets in the instance), from
 * the workbook, generated.
 */
static const struct {
    hwaddr off;
    uint32_t reset, rw;
} atl_regs[] = {
#include "ti-j784s4-atl-regs.c.inc"
};

/* the field of TIJ784S4AtlInst holding instance offset off, or NULL */
static uint32_t *atl_field(TIJ784S4AtlInst *in, hwaddr off)
{
    switch (off) {
    case ATL_PPMR:
        return &in->ppmr;
    case ATL_BBSR:
        return &in->bbsr;
    case ATL_ATLCR:
        return &in->atlcr;
    case ATL_SWEN:
        return &in->swen;
    case ATL_BWSMUX:
        return &in->bwsmux;
    case ATL_AWSMUX:
        return &in->awsmux;
    case ATL_PCLKMUX:
        return &in->pclkmux;
    }
    return NULL;
}

static int atl_row(hwaddr off)
{
    for (int r = 1; r < ARRAY_SIZE(atl_regs); r++) {
        if (atl_regs[r].off == off) {
            return r;
        }
    }
    return -1;
}

#define ATL_PPM_ONE         (1u << 20)

static uint64_t atl_core_hz(TIJ784S4AtlState *s, int i)
{
    return s->inst[i].pclkmux & ATL_PCLKMUX_MASK ? s->atl_clk_hz
                                                 : s->vbus_clk_hz;
}

/* ATCLK of instance i: period in Clock units (2^-32 ns), 0 = stopped */
static uint64_t atl_atclk_period(TIJ784S4AtlState *s, int i)
{
    TIJ784S4AtlInst *in = &s->inst[i];
    uint64_t core = atl_core_hz(s, i);
    uint64_t ppm = in->ppmr & ATL_PPMR_SET;
    uint64_t scale, lo, hi;

    if (!(in->swen & ATL_SWEN_ENABLE) || !core) {
        return 0;
    }
    scale = in->ppmr & ATL_PPMR_SD ? ATL_PPM_ONE - ppm : ATL_PPM_ONE + ppm;
    /* period = 2^32 * 1e9 * (INT_DIV + 1) * 2^20 / (core * scale) */
    mulu64(&lo, &hi, (1ull << 32) * NANOSECONDS_PER_SECOND,
           (uint64_t)((in->atlcr & ATL_ATLCR_INT_DIV) + 1) * ATL_PPM_ONE);
    divu128(&lo, &hi, core * scale);
    return hi ? UINT64_MAX : lo;
}

static void atl_update_clock(TIJ784S4AtlState *s, int i)
{
    if (clock_set(s->atclk[i], atl_atclk_period(s, i))) {
        clock_propagate(s->atclk[i]);
    }
}

static void atl_force(TIJ784S4AtlInst *in)
{
    in->bbsr = 0;
    in->aws_ns = -1;
}

static void atl_aws_edge(TIJ784S4AtlState *s, int i)
{
    s->inst[i].aws_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

static void atl_bws_edge(TIJ784S4AtlState *s, int i)
{
    TIJ784S4AtlInst *in = &s->inst[i];
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t lo, hi;

    if (in->aws_ns < 0) {
        return;
    }
    /* cycles = elapsed ns * core Hz / 1e9 */
    mulu64(&lo, &hi, now - in->aws_ns, atl_core_hz(s, i));
    divu128(&lo, &hi, NANOSECONDS_PER_SECOND);
    in->bbsr = lo & ATL_BBSR_MASK;
    in->aws_ns = -1;
}

static void atl_port_in(TIJ784S4AtlState *s, bool bws, int n, bool level)
{
    bool *lv = bws ? &s->bws[n] : &s->aws[n];
    bool rise = level && !*lv;

    *lv = level;
    if (!rise) {
        return;
    }
    for (int i = 0; i < TI_ATL_INSTANCES; i++) {
        TIJ784S4AtlInst *in = &s->inst[i];

        if (!(in->swen & ATL_SWEN_ENABLE)) {
            continue;
        }
        if (bws && (in->bwsmux & ATL_MUX_MASK) == n) {
            atl_bws_edge(s, i);
        } else if (!bws && (in->awsmux & ATL_MUX_MASK) == n) {
            atl_aws_edge(s, i);
        }
    }
}

static void atl_aws_in(void *opaque, int n, int level)
{
    atl_port_in(opaque, false, n, level);
}

static void atl_bws_in(void *opaque, int n, int level)
{
    atl_port_in(opaque, true, n, level);
}

static uint64_t atl_read32(void *opaque, hwaddr addr)
{
    TIJ784S4AtlState *s = opaque;
    TIJ784S4AtlInst *in;
    hwaddr off;

    if (addr == ATL_REVISION) {
        return atl_regs[0].reset;
    }
    if (addr < ATL_INST_BASE) {
        goto bad;
    }
    in = &s->inst[(addr - ATL_INST_BASE) / ATL_INST_STRIDE];
    off = (addr - ATL_INST_BASE) % ATL_INST_STRIDE;
    if (off == ATL_BBSR) {
        return in->swen & ATL_SWEN_ENABLE ? in->bbsr : 0;
    }
    if (atl_field(in, off)) {
        return *atl_field(in, off);
    }
bad:
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-atl: read of reserved offset "
                  "0x%03" HWADDR_PRIx "\n", addr);
    return 0;
}

static void atl_write32(void *opaque, hwaddr addr, uint32_t val)
{
    TIJ784S4AtlState *s = opaque;
    TIJ784S4AtlInst *in;
    hwaddr off;
    int i, r;

    if (addr == ATL_REVISION) {
        return;                             /* read-only */
    }
    if (addr < ATL_INST_BASE) {
        goto bad;
    }
    i = (addr - ATL_INST_BASE) / ATL_INST_STRIDE;
    in = &s->inst[i];
    off = (addr - ATL_INST_BASE) % ATL_INST_STRIDE;
    r = atl_row(off);
    if (r < 0) {
        goto bad;
    }
    if (off == ATL_SWEN &&
        (in->swen & ATL_SWEN_ENABLE) != (val & ATL_SWEN_ENABLE)) {
        atl_force(in);                      /* a fresh start either way */
    }
    if (off == ATL_AWSMUX) {
        in->aws_ns = -1;                    /* a new AWS source */
    }
    /* read-only bits (BBSR, reserved) keep their value */
    *atl_field(in, off) = (*atl_field(in, off) & ~atl_regs[r].rw) |
                          (val & atl_regs[r].rw);
    atl_update_clock(s, i);
    return;
bad:
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-atl: write of reserved offset "
                  "0x%03" HWADDR_PRIx " value 0x%" PRIx32 "\n", addr, val);
}

/*
 * 8- and 16-bit accesses act on their bytes of the 32-bit register (a
 * write merges into the register's current value).
 * HW-VERIFY(atl-subword): sub-word accesses are byte lanes of the 32-bit
 * register; TI: registers are given as 32-bit only; check: a byte write
 * to ATLCR+1 from the A72 and read ATLCR back.
 */
static uint64_t atl_read(void *opaque, hwaddr addr, unsigned size)
{
    unsigned sh = (addr & 3) * 8;

    return extract32(atl_read32(opaque, addr & ~3), sh, size * 8);
}

static void atl_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    unsigned sh = (addr & 3) * 8;
    uint32_t w = val;

    if (size < 4) {
        w = deposit32(atl_read32(opaque, addr & ~3), sh, size * 8, val);
    }
    atl_write32(opaque, addr & ~3, w);
}

static const MemoryRegionOps atl_ops = {
    .read = atl_read,
    .write = atl_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void atl_reset_hold(Object *obj, ResetType type)
{
    TIJ784S4AtlState *s = TI_J784S4_ATL(obj);

    for (int i = 0; i < TI_ATL_INSTANCES; i++) {
        TIJ784S4AtlInst *in = &s->inst[i];

        for (int r = 1; r < ARRAY_SIZE(atl_regs); r++) {
            *atl_field(in, atl_regs[r].off) = atl_regs[r].reset;
        }
        atl_force(in);
    }
}

static void atl_reset_exit(Object *obj, ResetType type)
{
    TIJ784S4AtlState *s = TI_J784S4_ATL(obj);

    for (int i = 0; i < TI_ATL_INSTANCES; i++) {
        atl_update_clock(s, i);
    }
}

static void atl_init(Object *obj)
{
    TIJ784S4AtlState *s = TI_J784S4_ATL(obj);
    DeviceState *dev = DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &atl_ops, s, "ti-j784s4-atl",
                          TI_ATL_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    for (int i = 0; i < TI_ATL_INSTANCES; i++) {
        g_autofree char *n = g_strdup_printf("atclk%d", i);

        s->atclk[i] = qdev_init_clock_out(dev, n);
    }
    qdev_init_gpio_in_named(dev, atl_aws_in, "aws", TI_ATL_PORTS);
    qdev_init_gpio_in_named(dev, atl_bws_in, "bws", TI_ATL_PORTS);
}

static int atl_post_load(void *opaque, int version_id)
{
    TIJ784S4AtlState *s = opaque;

    for (int i = 0; i < TI_ATL_INSTANCES; i++) {
        clock_set(s->atclk[i], atl_atclk_period(s, i));
    }
    return 0;
}

static const VMStateDescription vmstate_atl_inst = {
    .name = "ti-j784s4-atl-inst",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ppmr, TIJ784S4AtlInst),
        VMSTATE_UINT32(atlcr, TIJ784S4AtlInst),
        VMSTATE_UINT32(swen, TIJ784S4AtlInst),
        VMSTATE_UINT32(bwsmux, TIJ784S4AtlInst),
        VMSTATE_UINT32(awsmux, TIJ784S4AtlInst),
        VMSTATE_UINT32(pclkmux, TIJ784S4AtlInst),
        VMSTATE_UINT32(bbsr, TIJ784S4AtlInst),
        VMSTATE_INT64(aws_ns, TIJ784S4AtlInst),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_atl = {
    .name = TYPE_TI_J784S4_ATL,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = atl_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(inst, TIJ784S4AtlState, TI_ATL_INSTANCES, 1,
                             vmstate_atl_inst, TIJ784S4AtlInst),
        VMSTATE_BOOL_ARRAY(aws, TIJ784S4AtlState, TI_ATL_PORTS),
        VMSTATE_BOOL_ARRAY(bws, TIJ784S4AtlState, TI_ATL_PORTS),
        VMSTATE_END_OF_LIST()
    },
};

static const Property atl_props[] = {
    DEFINE_PROP_UINT64("vbus-clk-hz", TIJ784S4AtlState, vbus_clk_hz,
                       250000000),
    DEFINE_PROP_UINT64("atl-clk-hz", TIJ784S4AtlState, atl_clk_hz,
                       294912000),
};

static void atl_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->desc = "TI J784S4 Audio Tracking Logic (ATL0)";
    dc->vmsd = &vmstate_atl;
    device_class_set_props(dc, atl_props);
    rc->phases.hold = atl_reset_hold;
    rc->phases.exit = atl_reset_exit;
}

static const TypeInfo atl_info = {
    .name = TYPE_TI_J784S4_ATL,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4AtlState),
    .instance_init = atl_init,
    .class_init = atl_class_init,
};

static void atl_register_types(void)
{
    type_register_static(&atl_info);
}

type_init(atl_register_types)
