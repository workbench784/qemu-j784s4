/*
 * TI MCANSS: the K3 wrapper around a Bosch M_CAN core (J784S4 MCAN)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - TI's J784S4 register workbook J784S4_Registers_Public_20250808.xlsx,
 *   sheet 156 ("155_MCAN0"): MCAN_PID 0x00 = 0x68E05101, CTRL 0x04 = 0x8
 *   (6 EXT_TS_CNTR_EN, 5 AUTOWAKEUP, 4 WAKEUPREQEN, 3 DBGSUSP_FREE), STAT
 *   0x08 (2 ENABLE_FDOE, 1 MEM_INIT_DONE), ICS 0x0C (W, clear), IRS 0x10
 *   (R/W1TS), IECS 0x14 (W1TC), IE 0x18 (R/W1TS), IES 0x1C (IRS & IE), EOI
 *   0x20 (7:0), EXT_TS_PRESCALER 0x24 (23:0), EXT_TS_UNSERVICED_INTR_CNTR
 *   0x28 (4:0); bit 0 of the interrupt registers is EXT_TS_CNTR_OVFL.
 *   ECC aggregator (same sheet, ECC_AGGR_*): REV 0x66A03A01, STAT NUM_RAMS
 *   2, RAM 0 MSGMEM and RAM 1 CTRL_EDC_VBUSS (SEC/DED_STATUS_REG0 bits);
 *   the generic K3 aggregator TYPE_TI_K3_ECC_AGGR (hw/misc/ti-k3-safety.c)
 *   as a child, its corrected/uncorrected level outputs this device's
 *   ECC_CORR/UNCORR_LVL_INT_0 (TRM Table 12-363).
 * - TRM SPRUJ52E 12.4.4.3.4.1 "External Timestamp Counter": a 16-bit
 *   counter on ICLK through the 24-bit prescaler, enabled by
 *   CTRL.EXT_TS_CNTR_EN (disabled: reset to 0); a rollover sets IRS and
 *   increments the unserviced counter, ICS decrements it, EOI "will issue
 *   another pulse if the interrupt counter is not zero".
 * - The core is TYPE_M_CAN (hw/net/can/m_can.c), a child of this device.
 *
 * Model and guesses
 * -----------------
 * - STAT reads MEM_INIT_DONE = 1 at once (the workbook's flop reset is 0;
 *   hardware sets it when its RAM init is done) and ENABLE_FDOE = the "fd"
 *   property (default on: every J784S4 MCAN is CAN FD, TRM 12.4.4.1).
 * - Counter rate ICLK / PRESCALER, a PRESCALER of 0 counting as 1
 *   (workbook sheet 155, MCAN_EXT_TS_PRESCALER 23:0: the host clock
 *   divided by it sets the rate, and 0h acts as 1h);
 *   a prescaler write while counting keeps the count and goes on at the
 *   new rate (TRM SPRUJ52E 12.4.4.3.4.1: a disable sets the counter
 *   back to zero, and while enabled it keeps counting up;
 *   the part of a tick under way is dropped, a model choice). TI's Linux
 *   11.02.18 m_can.c uses the internal counter (TSCC.TSS = 1, l.1612)
 *   and writes no MCANSS register (grep prescal|ext_ts in m_can/).
 *   The core reads the
 *   counter as its timestamp when TSCC.TSS = 2.
 * - EOI with 0 (the timestamp interrupt) while unserviced > 0 sets IRS
 *   again: the level line re-asserts (the TRM's "pulse").
 * - ECC: the core's message RAM is bound to the aggregator's RAM 0
 *   (ti_k3_ecc_aggr_set_ram()): an injection (ECC_CTRL FORCE_SEC /
 *   FORCE_DED, with ECC_ERR_CTRL1 row or FORCE_N_ROW, ERROR_ONCE) is met on
 *   the next access of the row, by the host or the core (TRM
 *   12.10.6.2.7.4.3 step 4): a single-bit error is corrected (the data
 *   reads good), counted in ECC_ERR_STAT1 and SEC status; a double-bit one
 *   reads with the ECC_ERR_CTRL2 bits flipped, counted and DED status, and
 *   when the core's own read meets it, IR.BEU and CCCR.INIT (workbook
 *   MCAN_CORE_IR[21], TRM 12.4.4.3.3.1). RAM 1 (CTRL_EDC_VBUSS) has no
 *   memory: the aggregator takes its injection itself.
 * - Power down, TRM SPRUJ52E 12.4.4.3.3.8 (ti_mcanss_update_req()): GPIO
 *   input "clkstop-req" (the PSC's clock stop request) and "dbg-suspend"
 *   (the debug suspend request, honoured while CTRL.DBGSUSP_FREE = 0)
 *   make the core's clock stop request (m_can.c: CCCR.CSR reads 1, INIT
 *   once the pending Tx requests are done and the bus is idle, then the
 *   acknowledge; INIT held while acknowledged); a suspend also stops the
 *   core's read auto-clear (12.4.4.3.3.8.2). Output "clkstop-ack" is the
 *   core's acknowledge while the PSC requests. When the request is
 *   removed and the core drops its acknowledge, CTRL.AUTOWAKEUP and
 *   WAKEUPREQEN clear CCCR.INIT (read-modify-write); without them software
 *   does. Output "wakeup-req": with WAKEUPREQEN, set by a dominant RX
 *   (a frame on the bus) while the core's clock is stopped, cleared when
 *   the request is removed and the acknowledge drops, or by a reset
 *   (12.4.4.3.3.8.3). On the J784S4 MAIN PSC0 drives "clkstop-req" of
 *   MCAN0-17 and waits for "clkstop-ack" (ti_j784s4_clkstop()), and its
 *   module reset resets the whole MCANSS (ti_mcanss_module_reset(),
 *   ti_j784s4_mcan_resets()); QEMU has no debug suspend signal (a gdb
 *   stop halts the whole machine); TI does not say where the wakeup
 *   request goes (Table 12-363 lists no such output).
 * - EOI 1 and 2 (the core's lines): accepted; those lines are levels.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/net/can/ti-mcanss.h"
#include "trace.h"

#define SS_PID          0x00
#define SS_CTRL         0x04
#define SS_STAT         0x08
#define SS_ICS          0x0c
#define SS_IRS          0x10
#define SS_IECS         0x14
#define SS_IE           0x18
#define SS_IES          0x1c
#define SS_EOI          0x20
#define SS_PRESCALER    0x24
#define SS_UNSERVICED   0x28

#define CTRL_EXT_TS_EN  BIT(6)
#define CTRL_AUTOWAKEUP BIT(5)
#define CTRL_WAKEUPREQEN BIT(4)
#define CTRL_DBGSUSP_FREE BIT(3)
#define CTRL_MASK       0x78

/* ICLK divider: PRESCALER, 0 acts as 1 (workbook sheet 155) */
static uint32_t ti_mcanss_div(TIMcanssState *s)
{
    return s->prescaler ? s->prescaler : 1;
}

static uint64_t ti_mcanss_ticks(TIMcanssState *s)
{
    int64_t ns;

    if (!(s->ctrl & CTRL_EXT_TS_EN)) {
        return 0;
    }
    ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->ts_base_ns;
    return s->ts_offset +
           muldiv64(ns, s->iclk_hz, NANOSECONDS_PER_SECOND) /
           ti_mcanss_div(s);
}

static uint16_t ti_mcanss_ext_ts(void *opaque)
{
    return ti_mcanss_ticks(opaque) & 0xffff;
}

/* the debug suspend request, honoured (CTRL.DBGSUSP_FREE = 0) */
static bool ti_mcanss_suspended(TIMcanssState *s)
{
    return s->dbg_susp && !(s->ctrl & CTRL_DBGSUSP_FREE);
}

/*
 * The core's clock stop request: the PSC's, or a graceful debug suspend
 * (TRM 12.4.4.3.3.8.2: "when the suspend request is asserted, a clock stop
 * request to the MCAN core is performed").
 * HW-VERIFY(mcan): with MCANSS_CTRL.DBGSUSP_FREE = 0 a debug suspend is graceful: INIT is set only after the pending Tx requests are done and the bus is idle; there is no immediate suspend on the J784S4 (no register selects it); TI: TRM SPRUJ52E 12.4.4.3.3.8.2 names two suspend modes, immediate and graceful, and describes only the graceful one "(see the MCANSS_CTRL[3] DBGSUSP_FREE bit)"; the workbook's DBGSUSP_FREE is 0 honour, 1 disregard; check: MCU_MCAN0 with CTRL 0x40520004 = 0x0 sending a long FD frame in a loop to a second node, halt the MCU R5F from the debugger mid-frame: the frame on the bus is complete (graceful) and CCCR 0x40528018 reads INIT = 1 while halted
 */
static void ti_mcanss_update_req(TIMcanssState *s)
{
    DeviceState *core = DEVICE(&s->core);

    qemu_set_irq(qdev_get_gpio_in_named(core, "suspend", 0),
                 ti_mcanss_suspended(s));
    qemu_set_irq(qdev_get_gpio_in_named(core, "clkstop-req", 0),
                 s->psc_req || ti_mcanss_suspended(s));
    qemu_set_irq(s->clkstop_ack_out, s->core_ack && s->psc_req);
}

static void ti_mcanss_psc_req_in(void *opaque, int n, int level)
{
    TIMcanssState *s = opaque;

    s->psc_req = level;
    ti_mcanss_update_req(s);
}

static void ti_mcanss_dbg_susp_in(void *opaque, int n, int level)
{
    TIMcanssState *s = opaque;

    s->dbg_susp = level;
    ti_mcanss_update_req(s);
}

static void ti_mcanss_set_wakeup(TIMcanssState *s, bool on)
{
    if (s->wakeup != on) {
        s->wakeup = on;
        trace_ti_mcanss_wakeup(DEVICE(s)->canonical_path, on);
        qemu_set_irq(s->wakeup_out, on);
    }
}

/*
 * The core's clock stop acknowledge. Its fall after the request was
 * removed (neither the PSC's nor a suspend left) ends the power down: the
 * wakeup request drops and, with AUTOWAKEUP and WAKEUPREQEN, an FSM
 * clears CCCR.INIT (TRM 12.4.4.3.3.8.1, 12.4.4.3.3.8.3).
 * HW-VERIFY(mcan): the automatic wakeup (CCCR.INIT cleared by the MCANSS after the clock stop request is removed and the acknowledge drops) needs both MCANSS_CTRL.AUTOWAKEUP and WAKEUPREQEN; with AUTOWAKEUP alone software clears INIT; TI: TRM SPRUJ52E 12.4.4.3.3.8.1, 12.4.4.3.3.8.2 and 12.4.4.3.3.8.3 enable it by "setting the MCANSS_CTRL[5] AUTOWAKEUP and MCANSS_CTRL[4] WAKEUPREQEN bits", 12.4.4.3.3.8 by "the MCANSS_CTRL[5] AUTOWAKEUP bit" alone; check: MCU_MCAN0 with CTRL 0x40520004 = 0x28 (AUTOWAKEUP only), CCCR 0x40528018 = 0x0, switch the module off and on over TISCI (device MCU_MCAN0) and read CCCR: INIT = 1 is the model, INIT = 0 means AUTOWAKEUP alone suffices
 */
static void ti_mcanss_core_ack(void *opaque, int n, int level)
{
    TIMcanssState *s = opaque;
    bool fell = s->core_ack && !level;

    s->core_ack = level;
    qemu_set_irq(s->clkstop_ack_out, s->core_ack && s->psc_req);
    if (fell && !s->psc_req && !ti_mcanss_suspended(s)) {
        ti_mcanss_set_wakeup(s, false);
        if ((s->ctrl & (CTRL_AUTOWAKEUP | CTRL_WAKEUPREQEN)) ==
            (CTRL_AUTOWAKEUP | CTRL_WAKEUPREQEN)) {
            m_can_clear_init(&s->core);
        }
    }
}

/*
 * A dominant level on the RX pin (the core's "rx-dominant"): the wakeup
 * event of TRM 12.4.4.3.3.8.3, with WAKEUPREQEN.
 * HW-VERIFY(mcan): the wakeup request is raised by a dominant RX only while the core's clock is stopped (its clock stop acknowledged), not while it runs, and stays raised until the clock stop request is removed and the acknowledge drops or the module is reset; TI: TRM SPRUJ52E 12.4.4.3.3.8.3: "If the MCANSS_CTRL[4] WAKEUPREQEN bit is set, the MCAN module provides a wakeup request" on a dominant RX, with no condition on the module's state, and names where it is de-asserted; Table 12-363 lists no wakeup output and TI does not say where it goes; check: on a board, MCU_MCAN0 with CTRL 0x40520004 = 0x18, switch the module off over TISCI and send a frame from a second node: see whether the module (or its PSC's MDSTAT) wakes; repeat with the module on and running
 */
static void ti_mcanss_rx_dominant(void *opaque, int n, int level)
{
    TIMcanssState *s = opaque;

    if (level && (s->ctrl & CTRL_WAKEUPREQEN) && s->core_ack) {
        ti_mcanss_set_wakeup(s, true);
    }
}

static void ti_mcanss_update_irq(TIMcanssState *s)
{
    qemu_set_irq(s->rollover_irq, s->irs & s->ie & 1);
}

static void ti_mcanss_arm(TIMcanssState *s)
{
    uint64_t next_tick, left;

    if (!(s->ctrl & CTRL_EXT_TS_EN)) {
        timer_del(s->ts_timer);
        return;
    }
    next_tick = (s->ts_rollovers + 1) << 16;
    left = next_tick > s->ts_offset ? next_tick - s->ts_offset : 0;
    timer_mod(s->ts_timer, s->ts_base_ns +
              muldiv64(left * ti_mcanss_div(s),
                       NANOSECONDS_PER_SECOND, s->iclk_hz) + 1);
}

static void ti_mcanss_timer(void *opaque)
{
    TIMcanssState *s = opaque;
    uint64_t total = ti_mcanss_ticks(s) >> 16;

    while (s->ts_rollovers < total) {
        s->ts_rollovers++;
        s->irs |= 1;
        if (s->unserviced < 31) {
            s->unserviced++;
        }
        m_can_ext_ts_wrapped(&s->core);
    }
    trace_ti_mcanss_rollover(DEVICE(s)->canonical_path, s->unserviced);
    ti_mcanss_update_irq(s);
    ti_mcanss_arm(s);
}

static void ti_mcanss_restart(TIMcanssState *s)
{
    s->ts_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->ts_offset = 0;
    s->ts_rollovers = 0;
    ti_mcanss_arm(s);
}

/*
 * A new PRESCALER while counting: the count so far is kept and goes on at
 * the new rate (TRM 12.4.4.3.4.1: only a disable resets it; the part of a
 * tick under way at the write is dropped).
 * HW-VERIFY(mcan): a write to MCANSS_EXT_TS_PRESCALER while the external timestamp counter runs keeps the count reached so far and goes on at the new rate; the fraction of a tick under way is dropped; TI: TRM SPRUJ52E 12.4.4.3.4.1 has a disable zero the counter and an enabled one keep counting up, and is silent on a prescaler change while enabled; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards): in configuration mode (CCCR 0x40528018 = 0x1 then 0x3) TSCC 0x40528020 = 0x2, CCCR = 0x0, PRESCALER 0x40520024 = 0x00FFFFFF (7.45 ticks a second at 125 MHz), CTRL 0x40520004 = 0x48, wait 10 s, read TSCV 0x40528024 (about 74), write PRESCALER = 0x007FFFFF, read TSCV at once: the model is right if it still reads about 74 and then counts twice as fast, wrong if it restarted from 0
 */
static void ti_mcanss_set_prescaler(TIMcanssState *s, uint32_t v)
{
    if (s->ctrl & CTRL_EXT_TS_EN) {
        s->ts_offset = ti_mcanss_ticks(s);
        s->ts_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    s->prescaler = v;
    ti_mcanss_arm(s);
}

static uint64_t ti_mcanss_read(void *opaque, hwaddr addr, unsigned size)
{
    TIMcanssState *s = opaque;
    uint32_t v = 0;

    switch (addr) {
    case SS_PID:
        v = 0x68e05101;
        break;
    case SS_CTRL:
        v = s->ctrl;
        break;
    case SS_STAT:
        /*
         * HW-VERIFY(mcan): MCANSS_STAT reads MEM_INIT_DONE (bit 1) = 1 from the first access after reset or after the module is switched on, and ENABLE_FDOE (bit 2) = 1 on every instance; TI: register workbook sheet 155_MCAN0 gives the STAT flop's reset as 0 with MEM_INIT_DONE set when the message RAM initialisation is done (no duration); TRM SPRUJ52E 12.4.4.1 has every J784S4 MCAN CAN FD capable; check: `devmem2 0x40520008 w` under Linux with can0 up (MCU_MCAN0 wrapper STAT): the model is right for running software if it reads 0x6; to see the window, switch MCAN0's module on over TISCI (device 245) with JTAG attached and read 0x02700008 at once
         */
        v = BIT(1) | (s->fd ? BIT(2) : 0);
        break;
    case SS_IRS:
        v = s->irs;
        break;
    case SS_IE:
        v = s->ie;
        break;
    case SS_IES:
        v = s->irs & s->ie;
        break;
    case SS_PRESCALER:
        v = s->prescaler;
        break;
    case SS_UNSERVICED:
        v = s->unserviced;
        break;
    case SS_ICS:
    case SS_IECS:
    case SS_EOI:
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved 0x%02x\n",
                      DEVICE(s)->canonical_path, (unsigned)addr);
        break;
    }
    trace_ti_mcanss_read(DEVICE(s)->canonical_path, addr, v);
    return v;
}

static void ti_mcanss_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    TIMcanssState *s = opaque;
    uint32_t v = val, old;

    trace_ti_mcanss_write(DEVICE(s)->canonical_path, addr, v);
    switch (addr) {
    case SS_CTRL:
        old = s->ctrl;
        s->ctrl = v & CTRL_MASK;
        if ((old ^ s->ctrl) & CTRL_EXT_TS_EN) {
            ti_mcanss_restart(s);
        }
        if ((old ^ s->ctrl) & CTRL_DBGSUSP_FREE) {
            ti_mcanss_update_req(s);    /* a suspend now honoured, or not */
        }
        break;
    case SS_ICS:
        if ((v & 1) && (s->irs & 1)) {
            s->irs &= ~1;
            if (s->unserviced) {
                s->unserviced--;
            }
        }
        break;
    case SS_IRS:
        s->irs |= v & 1;
        break;
    case SS_IECS:
        s->ie &= ~(v & 1);
        break;
    case SS_IE:
        s->ie |= v & 1;
        break;
    case SS_EOI:
        /*
         * 0: the timestamp interrupt, pulsed again while the unserviced
         * counter is not 0. 1, 2 (mcan[0], mcan[1]): the core's lines are
         * levels that follow IR & IE, nothing to re-pulse.
         */
        /*
         * HW-VERIFY(mcan): writing 0 to MCANSS_EOI while MCANSS_EXT_TS_UNSERVICED_INTR_CNTR is not zero sets MCANSS_IRS bit 0 again (the level line to the GIC rises again and software must clear it through ICS); TI: TRM SPRUJ52E 12.4.4.3.4.1: EOI pulses again while the interrupt counter is not zero; it does not say whether IRS reads set again; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards): PRESCALER 0x40520024 = 0x1, CTRL 0x40520004 = 0x48, wait 10 ms (several rollovers), PRESCALER = 0x00FFFFFF (no further rollover for hours), read UNSERVICED 0x40520028 (2 or more), write ICS 0x4052000C = 0x1, read IRS 0x40520010 (0), write EOI 0x40520020 = 0x0, read IRS: the model is right if bit 0 is set again
         */
        if ((v & 0xff) == 0 && s->unserviced) {
            s->irs |= 1;
        }
        break;
    case SS_PRESCALER:
        ti_mcanss_set_prescaler(s, v & 0xffffff);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08x to read-only or "
                      "reserved 0x%02x\n", DEVICE(s)->canonical_path, v,
                      (unsigned)addr);
        break;
    }
    ti_mcanss_update_irq(s);
}

static const MemoryRegionOps ti_mcanss_ops = {
    .read = ti_mcanss_read,
    .write = ti_mcanss_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/*
 * The message RAM's ECC wrapper (aggregator RAM 0, MCANSS_MSGMEM_WRAP_
 * MSGMEM_ECC: appendix sheet 9 "ECC Wrapper", "Inject with error
 * capture", accessible, row width 32) detected an error on an access of
 * @row: its side band signal to the core (TRM 12.4.4.3.6.1).
 */
static void ti_mcanss_ecc_error(void *opaque, unsigned ram, uint32_t row,
                                bool ded)
{
    TIMcanssState *s = opaque;

    trace_ti_mcanss_ecc_error(DEVICE(s)->canonical_path, ram, row, ded);
    if (ram == TI_MCANSS_ECC_MSGMEM) {
        m_can_ram_ecc_error(&s->core, ded);
    }
}

static void ti_mcanss_ecc_line(void *opaque, int n, int level)
{
    TIMcanssState *s = opaque;

    qemu_set_irq(s->ecc_irq[n], level);
}

static void ti_mcanss_reset_hold(Object *obj, ResetType type)
{
    TIMcanssState *s = TI_MCANSS(obj);

    s->ctrl = 0x8;
    s->irs = 0;
    s->ie = 0;
    s->prescaler = 0;
    s->unserviced = 0;
    s->ts_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->ts_offset = 0;
    s->ts_rollovers = 0;
    timer_del(s->ts_timer);
    qemu_set_irq(s->rollover_irq, 0);
    /* the wakeup request drops on a reset (TRM 12.4.4.3.3.8.3) */
    ti_mcanss_set_wakeup(s, false);
    /* the inputs are kept; DBGSUSP_FREE = 1 again: a suspend disregarded */
    ti_mcanss_update_req(s);
}

/*
 * The module reset (TRM SPRUJ52E 5.3.2 Table 5-28: mcanss_rst_mod_g_rst_n,
 * "Module Reset", driven by the MCAN's PSC LPSC): the wrapper, its M_CAN
 * core (registers, message RAM: MEM_INIT_DONE runs again) and the message
 * RAM's ECC aggregator. The core and the aggregator sit on the system bus
 * beside the wrapper, so a reset of the wrapper alone does not reach them.
 * The clock stop request and debug suspend inputs are kept (levels); a
 * wakeup request still raised drops (12.4.4.3.3.8.3).
 * HW-VERIFY(mcan): the MCANSS module reset also resets the MCAN's ECC aggregator (its ECC_CTRL, ECC_ERR_STAT and status registers back to their reset values); TI: Table 5-28 names one module reset per MCANSS instance, the TRM places the ECC aggregator inside the MCANSS (12.4.4.3.6 "The Message Memory is wrapped in an ECC wrapper ... controlled by an ECC Aggregator") and does not say which reset reaches it; check: MCAN0 with LPSC 34 in Enable, write its aggregator's ECC_VECTOR (0x02A78008) = 0x1, take LPSC 34 to SwRstDisable and back to Enable (MDCTL_34 0x00400A88 = 0 then 3, PTCMD 0x00400120 = 0x2 each time) and read ECC_VECTOR: bits 10:0 = 0 is the model, 1 means the aggregator keeps its state
 */
void ti_mcanss_module_reset(TIMcanssState *s)
{
    device_cold_reset(DEVICE(&s->core));
    device_cold_reset(DEVICE(&s->ecc));
    device_cold_reset(DEVICE(s));
}

static void ti_mcanss_instance_init(Object *obj)
{
    TIMcanssState *s = TI_MCANSS(obj);

    object_initialize_child(obj, "core", &s->core, TYPE_M_CAN);
    object_initialize_child(obj, "ecc-aggr", &s->ecc, TYPE_TI_K3_ECC_AGGR);
    object_property_add_alias(obj, "canbus", OBJECT(&s->core), "canbus");
    object_property_add_alias(obj, "cclk-hz", OBJECT(&s->core), "cclk-hz");
    object_property_add_alias(obj, "no-ack-error", OBJECT(&s->core),
                              "no-ack-error");
    object_property_add_alias(obj, "force-ack", OBJECT(&s->core),
                              "force-ack");
    qdev_init_gpio_in_named(DEVICE(obj), ti_mcanss_psc_req_in, "clkstop-req",
                            1);
    qdev_init_gpio_in_named(DEVICE(obj), ti_mcanss_dbg_susp_in,
                            "dbg-suspend", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->clkstop_ack_out, "clkstop-ack",
                             1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->wakeup_out, "wakeup-req", 1);
}

static void ti_mcanss_realize(DeviceState *dev, Error **errp)
{
    TIMcanssState *s = TI_MCANSS(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    SysBusDevice *core = SYS_BUS_DEVICE(&s->core);

    if (!s->iclk_hz) {
        error_setg(errp, "ti-mcanss: iclk-hz must not be 0");
        return;
    }
    if (!sysbus_realize(core, errp)) {
        return;
    }
    /* MCANn ECC aggregator: REV 66A03A01h, NUM_RAMS 2 (sheet 155) */
    if (!object_property_set_uint(OBJECT(&s->ecc), "num-rams", 2, errp) ||
        !object_property_set_uint(OBJECT(&s->ecc), "rev", 0x66a03a01,
                                  errp) ||
        !sysbus_realize(SYS_BUS_DEVICE(&s->ecc), errp)) {
        return;
    }
    /*
     * The message RAM behind its ECC wrapper (TRM 12.4.4.3.6 "The Message
     * Memory is wrapped in an ECC wrapper ... controlled by an ECC
     * Aggregator"): an injection (ECC_CTRL FORCE_SEC / FORCE_DED) is met
     * on the next access of its row, or of any row with FORCE_N_ROW (TRM
     * 12.10.6.2.7.4.3 step 4), by the host or by the core. RAM 1 (the TX
     * DMA events' EDC) has no memory: the aggregator takes its injection.
     */
    ti_k3_ecc_aggr_set_ram(&s->ecc, TI_MCANSS_ECC_MSGMEM, &s->core.mram_ram);
    ti_k3_ecc_aggr_set_error_fn(&s->ecc, ti_mcanss_ecc_error, s);
    m_can_set_ext_ts_source(&s->core, ti_mcanss_ext_ts, s);
    s->ts_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_mcanss_timer, s);
    memory_region_init_io(&s->ss_mr, OBJECT(s), &ti_mcanss_ops, s,
                          "ti-mcanss", TI_MCANSS_SS_SIZE);
    sysbus_init_mmio(sbd, &s->ss_mr);
    sysbus_init_mmio(sbd, sysbus_mmio_get_region(core, 0));
    sysbus_init_mmio(sbd, sysbus_mmio_get_region(core, 1));
    sysbus_init_mmio(sbd, sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->ecc), 0));
    sysbus_pass_irq(sbd, core);
    sysbus_init_irq(sbd, &s->rollover_irq);
    /* ECC_CORR/UNCORR_LVL_INT_0: the aggregator's level outputs 0 and 1 */
    sysbus_init_irq(sbd, &s->ecc_irq[0]);
    sysbus_init_irq(sbd, &s->ecc_irq[1]);
    sysbus_connect_irq(SYS_BUS_DEVICE(&s->ecc), 0,
                       qemu_allocate_irq(ti_mcanss_ecc_line, s, 0));
    sysbus_connect_irq(SYS_BUS_DEVICE(&s->ecc), 1,
                       qemu_allocate_irq(ti_mcanss_ecc_line, s, 1));
    qdev_pass_gpios(DEVICE(core), dev, "fe");
    qdev_pass_gpios(DEVICE(core), dev, "tx-dma");
    qdev_connect_gpio_out_named(DEVICE(core), "clkstop-ack", 0,
                                qemu_allocate_irq(ti_mcanss_core_ack, s, 0));
    qdev_connect_gpio_out_named(DEVICE(core), "rx-dominant", 0,
                                qemu_allocate_irq(ti_mcanss_rx_dominant, s,
                                                  0));
}

static const VMStateDescription vmstate_ti_mcanss = {
    .name = TYPE_TI_MCANSS,
    .version_id = 3,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctrl, TIMcanssState),
        VMSTATE_UINT32(irs, TIMcanssState),
        VMSTATE_UINT32(ie, TIMcanssState),
        VMSTATE_UINT32(prescaler, TIMcanssState),
        VMSTATE_UINT32(unserviced, TIMcanssState),
        VMSTATE_INT64(ts_base_ns, TIMcanssState),
        VMSTATE_UINT64(ts_rollovers, TIMcanssState),
        VMSTATE_UINT64_V(ts_offset, TIMcanssState, 2),
        VMSTATE_TIMER_PTR(ts_timer, TIMcanssState),
        VMSTATE_BOOL_V(psc_req, TIMcanssState, 3),
        VMSTATE_BOOL_V(dbg_susp, TIMcanssState, 3),
        VMSTATE_BOOL_V(core_ack, TIMcanssState, 3),
        VMSTATE_BOOL_V(wakeup, TIMcanssState, 3),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_mcanss_properties[] = {
    DEFINE_PROP_UINT32("iclk-hz", TIMcanssState, iclk_hz, 125000000),
    DEFINE_PROP_BOOL("fd", TIMcanssState, fd, true),
};

static void ti_mcanss_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_mcanss_realize;
    dc->vmsd = &vmstate_ti_mcanss;
    rc->phases.hold = ti_mcanss_reset_hold;
    device_class_set_props(dc, ti_mcanss_properties);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
}

static const TypeInfo ti_mcanss_info = {
    .name = TYPE_TI_MCANSS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIMcanssState),
    .instance_init = ti_mcanss_instance_init,
    .class_init = ti_mcanss_class_init,
};

static void ti_mcanss_register_types(void)
{
    type_register_static(&ti_mcanss_info);
}

type_init(ti_mcanss_register_types)
