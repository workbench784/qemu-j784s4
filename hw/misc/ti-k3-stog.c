/*
 * TI K3 target timeout gasket (STOG, the MCU_TIMEOUT_64B gaskets)
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Function: TRM SPRUJ52E 3.2.7 (a STOG ends a faulty target's
 *   transactions and returns error status to the initiator), 3.2.7.3.1
 *   (flush mode: FLUSH.FL = 0xF; outstanding transactions flushed, new
 *   commands not forwarded), 3.2.7.3.2.1-3 (what is logged and when: the
 *   information registers are loaded only when no interrupt is
 *   outstanding; the INFO counts increment until saturated and a second
 *   event while one is pending loses its information), 3.2.7.3.3.1-3
 *   (the service sequence: write the count serviced to ERR_TM_INFO /
 *   ERR_UN_INFO, clear ERR; when step 4's write leaves the count above 0,
 *   the interrupt comes again after step 5's write), 3.2.7.3.4 (initialisation, software flush).
 * - Registers: TI's register workbook J784S4_Registers_Public_20250808,
 *   sheets 1, 130, 135, 136, 152, 207, 233, 234, 240 (the same 18
 *   registers in all nine): PID 0x00, CFG 0x04, INFO 0x08, ENABLE 0x0C
 *   (EN 3:0), FLUSH 0x10 (EXT_FL 31 R, FL 3:0 R/W), TIMEOUT 0x14 (TO
 *   29:0, reset 3FFFFFFFh), TIMER 0x18 (EON 31:30 R, CNTR 29:0 R/WTC),
 *   ERR_RAW 0x20 (R/W1TS), ERR 0x24 (R/W1TC), ERR_MSK_SET 0x28 (W1TS,
 *   reset 7), ERR_MSK_CLR 0x2C (W1TC, reset 7), ERR_TM_INFO 0x30 and
 *   ERR_UN_INFO 0x34 (CNT 1:0, R/WTD), ERR_VAL 0x38 (RID 27:16, OID
 *   11:8, DIR 2, TYP 1, VAL 0), ERR_TAG 0x3C (TAG 27:16, CID 11:0),
 *   ERR_BYT 0x40 (CBYTECNT 25:16, OBYTECNT 9:0), ERR_ADDR_U 0x44,
 *   ERR_ADDR_L 0x48. Bits ERR_*: CMD 2, UNEXP 1, TIMEOUT 0. Per-instance
 *   PID and CFG resets are properties (the SoC sets the sheet's values),
 *   as is ERR_MSK's (err-mask-reset: 7 in the STOG sheets, 0 in sheets
 *   246/247, the VBUSP source safety gaskets, with the same 18 registers).
 *   window-size 0: no self-test target, no window (no MMIO 1).
 * - What TI's software does with it: TI SDL (sdl_tog.c, sdl_ip_tog.c,
 *   sdlr_tog.h: the sheet's offsets) writes TIMEOUT and ERR_RAW and reads
 *   them back through TIMEOUT and ERR, sets ENABLE 0xF, FLUSH 0xF, the
 *   masks, clears ERR, and in its tog test sets TIMEOUT 1, flush mode,
 *   and reads the gasket's self-test target (TRM Table 5-197) to raise
 *   the ESM event; its handler needs ERR_VAL.VAL 1.
 * - The target window: TRM 5.5.32.1 Table 5-197 gives each STOG's
 *   self-test target address; the SoC maps this device's second region
 *   over that target's region of the memory map. The window is enabled
 *   only while the gasket ends transactions there, so in normal use it
 *   is not in the map at all.
 *
 * Readings (TI is silent or disagrees; each has its HW-VERIFY line):
 * - The ENABLE reset value and the offsets follow the sheet, not the
 *   text of 3.2.7.3.4.1.
 * - When a transaction times out: QEMU's targets answer at once, so a
 *   target is taken to answer in "target-latency" gasket clocks (64);
 *   with the gasket enabled and TIMEOUT.TO below that, every access in
 *   the window times out (TIMEOUT 1, as TI's self-test sets it, does;
 *   the reset value and TI's working values 0x1000000/0x10000000 never).
 * - A timed-out or flushed access is answered with a bus error
 *   (MEMTX_ERROR: a data abort on the R5F and the A72); a flushed access
 *   raises no interrupt by itself, a timed-out one is a transaction
 *   timeout (ERR_RAW.TIMEOUT, ERR_TM_INFO.CNT, the information
 *   registers).
 * - ERR_VAL.TYP 0 is a timeout, 1 an unexpected response; DIR 1 is a
 *   write; ERR_BYT.OBYTECNT is the access size, CBYTECNT 0 (nothing
 *   answered); TAG/CID/OID 0 (QEMU's transactions carry none); RID the
 *   initiator's Route ID as the SoC's lookup gives it.
 * - TIMER counts the gasket clock ("clock-hz") while ENABLE is non-zero;
 *   CNTR wraps at TO (the cycles of an eon) and EON counts the wraps
 *   modulo 4; any write to TIMER clears both.
 * - ERR_TM_INFO / ERR_UN_INFO: CNT saturates at 3; a write subtracts the
 *   value written, floor 0.
 * - An 8- or 16-bit access reaches only the addressed bytes of a
 *   register, a 64-bit access two registers.
 * - A command timeout (3.2.7.3.1, 3.2.7.3.2.2, 3.2.7.3.3.3): QEMU's
 *   targets accept a command at once, so a destination is taken to
 *   accept in "accept-latency" gasket clocks (0, the default: at once).
 *   With the gasket enabled, not in flush mode, and TIMEOUT.TO below
 *   that, an access in the window is a command timeout: ERR_RAW.CMD (the
 *   first interrupt, the command pushed onto the timeout queue), the
 *   gasket in software flush (FLUSH.FL 0xF), then the transaction timing
 *   out from the queue as a transaction timeout (ERR_RAW.TIMEOUT,
 *   ERR_TM_INFO.CNT, the information registers: the second interrupt).
 *   The next access is flushed until software clears FL.
 * - FLUSH.EXT_FL (3.2.7.3, 3.2.7.3.4.2: the flush input from the
 *   unprotected side's reset) is the level of GPIO input "ext-flush";
 *   while it is high the gasket is in hardware flush: EXT_FL reads 1 and
 *   every access to the target is flushed (answered by the gasket) as in
 *   software flush, whatever FL holds. The SoC wires RTI15's module reset (MAIN PSC0
 *   LPSC 86) to ipphy_to_rti_gpu_stog8's input, no reset to the others.
 * - An unexpected response (3.2.7.3.2.3, 3.2.7.3.3.2): QEMU's targets
 *   answer at once, so by default none arises. With property
 *   "late-response" on, a target whose transaction the gasket timed out
 *   (a transaction timeout with the command forwarded: not in flush mode,
 *   not a command timeout) still answers, "target-latency" gasket clocks
 *   after the access; the gasket holds no transaction for that response,
 *   so it is an unexpected response: ERR_RAW.UNEXP, ERR_UN_INFO.CNT, and,
 *   with no interrupt outstanding, ERR_VAL (VAL, TYP 1, DIR, RID), ERR_TAG
 *   (CID 0) and ERR_BYT (OBYTECNT the access size) loaded; ERR_ADDR_U/L
 *   are not (TI lists only direction/order ID, route ID/CID and byte
 *   count). A late response arriving in flush mode (software or hardware)
 *   is discarded (3.2.7.3.1 "responses from the destination are
 *   discarded").
 * - Not modelled: INFO's scoreboard (always 0: nothing is ever
 *   outstanding).
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-stog.h"

#define R_PID           0x00
#define R_CFG           0x04
#define R_INFO          0x08
#define R_ENABLE        0x0c
#define R_FLUSH         0x10
#define R_TIMEOUT       0x14
#define R_TIMER         0x18
#define R_ERR_RAW       0x20
#define R_ERR           0x24
#define R_ERR_MSK_SET   0x28
#define R_ERR_MSK_CLR   0x2c
#define R_ERR_TM_INFO   0x30
#define R_ERR_UN_INFO   0x34
#define R_ERR_VAL       0x38
#define R_ERR_TAG       0x3c
#define R_ERR_BYT       0x40
#define R_ERR_ADDR_U    0x44
#define R_ERR_ADDR_L    0x48

#define EN_MASK         0xfu
#define FL_MASK         0xfu
#define FL_FLUSH        0xfu    /* FLUSH.FL: 0xF flush mode, else normal */
#define TO_MASK         0x3fffffffu
#define TO_RESET        0x3fffffffu
#define CNTR_MASK       0x3fffffffu
#define CNT_MASK        3u
#define CNT_MAX         3u

/* ERR_VAL */
#define VAL_VAL         (1u << 0)
#define VAL_TYP_UNEXP   (1u << 1)
#define VAL_DIR_WRITE   (1u << 2)
#define VAL_RID_SHIFT   16
#define VAL_RID_MASK    0xfffu

/*
 * HW-VERIFY(bus): a STOG is disabled at reset (ENABLE 0); TI: the sheet gives ENABLE reset 0h "0 - Disabled", TRM 3.2.7.3.4.1 says "Default enabled"; check: after power-on, before any software touches it, read 0x0261000C (navss_to_ac_non_safe_stog4 ENABLE): 0 means the model is right
 * HW-VERIFY(bus): the register offsets are the sheet's (ENABLE 0x0C, FLUSH 0x10, TIMEOUT 0x14), not TRM 3.2.7.3.3.1/3.2.7.3.4.1's (Enable +0x08, Timeout Value +0x10); TI: the two disagree, TI SDL sdlr_tog.h follows the sheet; check: read 0x02610014 at reset (3FFFFFFFh expected), write 0xF to 0x0261000C and read it back
 */

static bool stog_timing_out(TIK3Stog *s)
{
    /*
     * HW-VERIFY(bus): a transaction times out when the gasket is enabled and TIMEOUT.TO is below the cycles the target takes to answer (property target-latency, 64 gasket clocks); TO 1 always times out, the reset value and TI SDL's working values (0x1000000, 0x10000000) never; TI: 3.2.7.3.3.1 "within the time allotted (programmed by the Timeout Value Register)", the sheet "cycles in each eon", silent on how many eons and on a target's answer time; check: SDL tog test on the EVM (TIMEOUT 1 plus a read of the Table 5-197 self-test address times out), then repeat with TO 16, 64, 256 and note from which TO the read of 0x02200000 (RTI0, behind stog1) stops raising ESM0 event 401
     */
    return (s->enable & EN_MASK) && s->timeout < s->target_latency;
}

/*
 * HW-VERIFY(stog): hardware flush (the EXT_FL input high) ends every access the way software flush does (flushed, a bus error, no interrupt), whatever FL holds, and clearing FL does not end it; a timeout still wins over a flush as in software flush; TI: 3.2.7.3 and 3.2.7.3.4.2: the flush input comes from the unprotected side's reset and the gasket keeps answering arriving transactions while flushed, the sheet: EXT_FL 31 R "External Flush Value"; silent on an interrupt, on FL during hardware flush and on which reset drives each gasket's input; check: on the EVM put the CBASS behind ipphy_to_ipphy_stog1 into reset, read 0x0260A010 (bit 31 set), read 0x02200000 with aborts handled (abort, ERR_RAW 0x0260A020 stays 0), write 0 to 0x0260A010 and read again (still aborts)
 */
static bool stog_flushing(TIK3Stog *s)
{
    return (s->flush & FL_MASK) == FL_FLUSH || s->ext_flush;
}

/*
 * HW-VERIFY(stog): a command times out when the gasket is enabled, not in flush mode, and TIMEOUT.TO is below the cycles the destination takes to accept it (property accept-latency, default 0: QEMU's targets accept at once, so never by default); the gasket then sets ERR_RAW.CMD, enters software flush (FL 0xF) and, the transaction timing out from the timeout queue at once, ERR_RAW.TIMEOUT with ERR_TM_INFO and the information registers as a transaction timeout; TI: 3.2.7.3.1: a command that times out before the destination side has accepted it puts the gasket into software flush on its own (flush field 4'b1111), 3.2.7.3.2.2: two interrupts, the first as the timed-out command goes onto the timeout queue, the second as the transaction leaves the queue timed out, each with the same information logged, silent on the time between the two; check: on the EVM hold a target's destination side so it accepts no command (e.g. a gasket whose destination CBASS is in reset with hardware flush off), set TIMEOUT 0x100, ENABLE 0xF, read the self-test address: ERR_RAW reads 5 (CMD and TIMEOUT), FLUSH reads 0xF, ERR_TM_INFO 1
 */
static bool stog_cmd_timing_out(TIK3Stog *s)
{
    return (s->enable & EN_MASK) && !stog_flushing(s) &&
           s->timeout < s->accept_latency;
}

static void stog_update(TIK3Stog *s)
{
    qemu_set_irq(s->irq, (s->raw & s->mask & TI_K3_STOG_ERR_ALL) != 0);
    if (s->window_size) {
        memory_region_set_enabled(&s->window,
                                  stog_timing_out(s) || stog_flushing(s) ||
                                  stog_cmd_timing_out(s));
    }
}

/*
 * HW-VERIFY(bus): TIMER counts the gasket clock (property clock-hz, 250 MHz) while ENABLE is non-zero; CNTR wraps at TIMEOUT.TO and EON counts the wraps modulo 4; any write to TIMER clears CNTR and EON; TI: the sheet gives EON 31:30 "current eon", CNTR 29:0 "free-running timer", R/WTC; TRM 3.2.7.3 silent on the clock and the wrap; check: with stog4 enabled and TIMEOUT 0x100, read 0x02610018 repeatedly: CNTR stays below 0x100 and EON steps 0,1,2,3,0; write 0 to it and read CNTR near 0
 */
static uint64_t stog_cycles(TIK3Stog *s)
{
    uint64_t c = s->timer_cycles;

    if (s->enable & EN_MASK) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

        c += muldiv64(now - s->timer_ns, s->clock_hz, NANOSECONDS_PER_SECOND);
    }
    return c;
}

static void stog_timer_settle(TIK3Stog *s)
{
    s->timer_cycles = stog_cycles(s);
    s->timer_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

static uint32_t stog_timer_read(TIK3Stog *s)
{
    uint64_t c = stog_cycles(s);
    uint64_t eon = s->timeout ? s->timeout : 1;

    return ((uint32_t)((c / eon) & 3) << 30) | (uint32_t)((c % eon) & CNTR_MASK);
}

static uint32_t stog_reg_read(TIK3Stog *s, hwaddr off)
{
    switch (off) {
    case R_PID:
        return s->pid;
    case R_CFG:
        return s->cfg;
    case R_INFO:
        return 0;           /* nothing outstanding in QEMU */
    case R_ENABLE:
        return s->enable;
    case R_FLUSH:
        return s->flush | (s->ext_flush ? (1u << 31) : 0);    /* EXT_FL */
    case R_TIMEOUT:
        return s->timeout;
    case R_TIMER:
        return stog_timer_read(s);
    case R_ERR_RAW:
        return s->raw;
    case R_ERR:
        return s->raw & s->mask;
    case R_ERR_MSK_SET:
    case R_ERR_MSK_CLR:
        return s->mask;
    case R_ERR_TM_INFO:
        return s->tm_cnt;
    case R_ERR_UN_INFO:
        return s->un_cnt;
    case R_ERR_VAL:
        return s->err_val;
    case R_ERR_TAG:
        return s->err_tag;
    case R_ERR_BYT:
        return s->err_byt;
    case R_ERR_ADDR_U:
        return s->err_addr_u;
    case R_ERR_ADDR_L:
        return s->err_addr_l;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_STOG, off);
        return 0;
    }
}

/*
 * HW-VERIFY(bus): ERR_TM_INFO / ERR_UN_INFO CNT saturates at 3 and a write subtracts the value written (floor 0); TI: the sheet gives CNT 1:0 "R/WTD", 3.2.7.3.2.1 "incremented (until saturated)", 3.2.7.3.3.1 step 4 "Write the number of timed out events serviced"; check: four timeouts on stog1 (TIMEOUT 1, four reads of 0x02200000) before service, read 0x0260A030 (3 expected), write 1, read 2
 */
static void stog_count_sub(uint32_t *cnt, uint32_t v)
{
    v &= CNT_MASK;
    *cnt = v >= *cnt ? 0 : *cnt - v;
}

/*
 * One register write; lanes: the byte lanes written (a narrow access).
 * The R/W fields keep the bytes not written; the W1TS, W1TC and
 * subtracting registers see 0 there (no change).
 */
static void stog_reg_write(TIK3Stog *s, hwaddr off, uint32_t v,
                           uint32_t lanes)
{
    switch (off) {
    case R_ENABLE:
        stog_timer_settle(s);
        s->enable = ((s->enable & ~lanes) | (v & lanes)) & EN_MASK;
        break;
    case R_FLUSH:
        s->flush = ((s->flush & ~lanes) | (v & lanes)) & FL_MASK;
        break;
    case R_TIMEOUT:
        stog_timer_settle(s);
        s->timeout = ((s->timeout & ~lanes) | (v & lanes)) & TO_MASK;
        break;
    case R_TIMER:
        s->timer_cycles = 0;
        s->timer_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        break;
    case R_ERR_RAW:
        s->raw |= v & TI_K3_STOG_ERR_ALL;
        break;
    case R_ERR:
        s->raw &= ~(v & TI_K3_STOG_ERR_ALL);
        /* 3.2.7.3.3.1/.2: the interrupt re-issues while a count is left */
        if ((v & TI_K3_STOG_ERR_TIMEOUT) && s->tm_cnt) {
            s->raw |= TI_K3_STOG_ERR_TIMEOUT;
        }
        if ((v & TI_K3_STOG_ERR_UNEXP) && s->un_cnt) {
            s->raw |= TI_K3_STOG_ERR_UNEXP;
        }
        break;
    case R_ERR_MSK_SET:
        s->mask |= v & TI_K3_STOG_ERR_ALL;
        break;
    case R_ERR_MSK_CLR:
        s->mask &= ~(v & TI_K3_STOG_ERR_ALL);
        break;
    case R_ERR_TM_INFO:
        stog_count_sub(&s->tm_cnt, v);
        break;
    case R_ERR_UN_INFO:
        stog_count_sub(&s->un_cnt, v);
        break;
    case R_PID:
    case R_CFG:
    case R_INFO:
    case R_ERR_VAL:
    case R_ERR_TAG:
    case R_ERR_BYT:
    case R_ERR_ADDR_U:
    case R_ERR_ADDR_L:
        break;              /* read-only */
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of reserved offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_STOG, off);
        return;
    }
    stog_update(s);
}

/*
 * HW-VERIFY(bus): an 8- or 16-bit access to a STOG register reaches only the addressed bytes of the 32-bit register (a narrow write keeps the other bytes of ENABLE, FLUSH and TIMEOUT and writes 0 to the others of a W1TS, W1TC or count register), a 64-bit access the two registers at addr and addr + 4; TI: silent (the register sheets give 32-bit registers only, no access width rule); check: on the EVM write 0x5A with a byte store to 0x02610014 (navss_to_ac_non_safe_stog4 TIMEOUT) and read it as a word: 3FFFFF5Ah means the model is right
 */
static uint64_t stog_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3Stog *s = opaque;
    hwaddr off = addr & ~3ull;

    if (size == 8) {
        return stog_reg_read(s, off) |
               ((uint64_t)stog_reg_read(s, off + 4) << 32);
    }
    return extract32(stog_reg_read(s, off), (addr & 3) * 8, size * 8);
}

static void stog_write(void *opaque, hwaddr addr, uint64_t value,
                       unsigned size)
{
    TIK3Stog *s = opaque;
    hwaddr off = addr & ~3ull;
    unsigned sh = (addr & 3) * 8;

    if (size == 8) {
        stog_reg_write(s, off, value, UINT32_MAX);
        stog_reg_write(s, off + 4, value >> 32, UINT32_MAX);
        return;
    }
    stog_reg_write(s, off, (uint32_t)value << sh,
                   (uint32_t)MAKE_64BIT_MASK(sh, size * 8));
}

static const MemoryRegionOps stog_ops = {
    .read = stog_read,
    .write = stog_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

/*
 * HW-VERIFY(bus): ERR_VAL of a transaction timeout: VAL 1, TYP 0 (timeout; 1 = unexpected response), DIR 1 for a write, RID the initiator's Route ID, OID 0; ERR_TAG 0; ERR_BYT OBYTECNT the access size, CBYTECNT 0; TI: the sheet names the fields ("Type Indicator", "Direction"), 3.2.7.3.3.1 step 2 distinguishes "the type field is Unexpected Response", neither gives the encodings; check: SDL tog test on stog1 (TIMEOUT 1, a 4-byte read of 0x02200000) from the MCU R5F core 0, then read 0x0260A038/3C/40/44/48: TYP, DIR 0, RID the core's read Route ID, OBYTECNT 4, ADDR_L 0x02200000
 */
static void stog_log_timeout(TIK3Stog *s, hwaddr off, unsigned size,
                             bool write, MemTxAttrs attrs)
{
    uint64_t addr = s->window_base + off;

    /* 3.2.7.3.2.1: logged only when no interrupt is outstanding */
    if (!(s->raw & (TI_K3_STOG_ERR_TIMEOUT | TI_K3_STOG_ERR_UNEXP))) {
        uint16_t rid = 0;
        uint8_t privid = 0;

        if (s->ids) {
            s->ids(attrs, write, &rid, &privid);
        }
        s->err_val = VAL_VAL | (write ? VAL_DIR_WRITE : 0) |
                     ((rid & VAL_RID_MASK) << VAL_RID_SHIFT);
        s->err_tag = 0;
        s->err_byt = size & 0x3ff;
        s->err_addr_u = addr >> 32;
        s->err_addr_l = (uint32_t)addr;
    }
    if (s->tm_cnt < CNT_MAX) {
        s->tm_cnt++;
    }
    s->raw |= TI_K3_STOG_ERR_TIMEOUT;
}

/*
 * HW-VERIFY(stog): with property late-response on, the target of a transaction the gasket timed out (not in flush mode, not a command timeout) answers target-latency gasket clocks after the access, and that response, the gasket holding no transaction for it, is an unexpected response: ERR_RAW.UNEXP, ERR_UN_INFO.CNT (saturating at 3), and with no timeout or unexpected-response interrupt outstanding ERR_VAL = VAL 1, TYP 1, DIR, RID; ERR_TAG 0; ERR_BYT OBYTECNT the access size; ERR_ADDR_U/L untouched; a late response arriving in flush mode is discarded without an interrupt; TI: 3.2.7.3.2.3 names the registers loaded ("Direction/orderid, Routeid/cid, Bytecnt") and the count, 3.2.7.3.1 "responses from the destination are discarded" in flush mode, both silent on what makes a response unexpected; check: on the EVM, stog1 TIMEOUT 1, ENABLE 0xF, FLUSH 0, read 0x02200000 (RTI0 answers late), service the timeout (ERR_TM_INFO 1, ERR 1), then read 0x0260A020 (ERR_RAW 2 expected), 0x0260A034 (1) and 0x0260A038 (TYP bit 1 set)
 */
static void stog_late_arrive(TIK3Stog *s, uint32_t val, uint32_t byt)
{
    if (stog_flushing(s)) {
        s->discarded++;
        return;
    }
    /* 3.2.7.3.2.3: logged only when no interrupt is outstanding */
    if (!(s->raw & (TI_K3_STOG_ERR_TIMEOUT | TI_K3_STOG_ERR_UNEXP))) {
        s->err_val = VAL_VAL | VAL_TYP_UNEXP | val;
        s->err_tag = 0;
        s->err_byt = byt;
    }
    if (s->un_cnt < CNT_MAX) {
        s->un_cnt++;
    }
    s->raw |= TI_K3_STOG_ERR_UNEXP;
    s->unexpected++;
}

static void stog_late_timer_arm(TIK3Stog *s)
{
    if (s->late_n) {
        timer_mod(s->late_timer, s->late_at[0]);
    } else {
        timer_del(s->late_timer);
    }
}

static void stog_late_tick(void *opaque)
{
    TIK3Stog *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t i = 0;

    while (i < s->late_n && s->late_at[i] <= now) {
        stog_late_arrive(s, s->late_val[i], s->late_byt[i]);
        i++;
    }
    if (i) {
        s->late_n -= i;
        memmove(s->late_at, s->late_at + i, s->late_n * sizeof(s->late_at[0]));
        memmove(s->late_val, s->late_val + i,
                s->late_n * sizeof(s->late_val[0]));
        memmove(s->late_byt, s->late_byt + i,
                s->late_n * sizeof(s->late_byt[0]));
        stog_update(s);
    }
    stog_late_timer_arm(s);
}

/* a timed-out transaction's target answers target-latency clocks later */
static void stog_late_queue(TIK3Stog *s, unsigned size, bool write,
                            MemTxAttrs attrs)
{
    uint16_t rid = 0;
    uint8_t privid = 0;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (s->late_n >= TI_K3_STOG_LATE_MAX) {
        qemu_log_mask(LOG_UNIMP, "%s: more than %d late responses on their "
                      "way; this one is dropped\n", TYPE_TI_K3_STOG,
                      TI_K3_STOG_LATE_MAX);
        return;
    }
    if (s->ids) {
        s->ids(attrs, write, &rid, &privid);
    }
    s->late_at[s->late_n] = now + muldiv64(s->target_latency,
                                           NANOSECONDS_PER_SECOND,
                                           s->clock_hz ? s->clock_hz : 1);
    s->late_val[s->late_n] = (write ? VAL_DIR_WRITE : 0) |
                             ((rid & VAL_RID_MASK) << VAL_RID_SHIFT);
    s->late_byt[s->late_n] = size & 0x3ff;
    s->late_n++;
    stog_late_timer_arm(s);
}

/*
 * HW-VERIFY(bus): an access the gasket ends (timed out, or flushed in flush mode) is answered with a bus error, and a flushed access raises no interrupt by itself; flush mode applies whether or not ENABLE is set; TI: 3.2.7 "return error status back to the initiator", 3.2.7.3.3 "an appropriate response", 3.2.7.3.1 "new commands are not forwarded and are flushed" (silent on an interrupt and on ENABLE); TI SDL's tog test runs its injecting read with a data abort handler that skips the instruction (tog_test_func.c TOG_datAbortExceptionHandler, r5f_startup handlers.asm); check: on the EVM with stog1 in flush mode (0x0260A010 = 0xF) and TIMEOUT at reset, read 0x02200000 from the MCU R5F: note whether it aborts and whether ESM0 event 401 or ERR_RAW (0x0260A020) sets
 */
static MemTxResult stog_window_access(TIK3Stog *s, hwaddr off, unsigned size,
                                      bool write, MemTxAttrs attrs)
{
    const char *how;

    if (stog_cmd_timing_out(s)) {
        /* the first interrupt, flush mode, then the queued timeout */
        s->raw |= TI_K3_STOG_ERR_CMD;
        s->flush = FL_FLUSH;
        stog_log_timeout(s, off, size, write, attrs);
        s->cmd_timed_out++;
        s->timed_out++;
        how = "command timed out";
    } else if (stog_timing_out(s)) {
        stog_log_timeout(s, off, size, write, attrs);
        s->timed_out++;
        /* forwarded (not in flush mode): its target answers late */
        if (s->late_response && !stog_flushing(s)) {
            stog_late_queue(s, size, write, attrs);
        }
        how = "timed out";
    } else {
        s->flushed++;
        how = "flushed";
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: %s of 0x%" PRIx64 " %s by the "
                  "gasket\n", object_get_canonical_path_component(OBJECT(s)),
                  write ? "write" : "read", s->window_base + off, how);
    stog_update(s);
    return s->bus_error ? MEMTX_ERROR : MEMTX_OK;
}

static MemTxResult stog_window_read(void *opaque, hwaddr off, uint64_t *data,
                                    unsigned size, MemTxAttrs attrs)
{
    *data = 0;
    return stog_window_access(opaque, off, size, false, attrs);
}

static MemTxResult stog_window_write(void *opaque, hwaddr off, uint64_t value,
                                     unsigned size, MemTxAttrs attrs)
{
    return stog_window_access(opaque, off, size, true, attrs);
}

static const MemoryRegionOps stog_window_ops = {
    .read_with_attrs = stog_window_read,
    .write_with_attrs = stog_window_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

void ti_k3_stog_set_ids(TIK3Stog *s, TIK3StogIdsFn fn)
{
    s->ids = fn;
}

static void stog_reset_hold(Object *obj, ResetType type)
{
    TIK3Stog *s = TI_K3_STOG(obj);

    s->enable = 0;
    s->flush = 0;
    s->timeout = TO_RESET;
    s->raw = 0;
    s->mask = s->err_mask_reset & TI_K3_STOG_ERR_ALL;
    s->tm_cnt = 0;
    s->un_cnt = 0;
    s->err_val = 0;
    s->err_tag = 0;
    s->err_byt = 0;
    s->err_addr_u = 0;
    s->err_addr_l = 0;
    s->timer_cycles = 0;
    s->timer_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->flushed = 0;
    s->timed_out = 0;
    s->cmd_timed_out = 0;
    s->unexpected = 0;
    s->discarded = 0;
    s->late_n = 0;
    if (s->late_timer) {
        timer_del(s->late_timer);
    }
    stog_update(s);
}

/* the flush input (FLUSH.EXT_FL): a level, kept over the gasket's reset */
static void stog_ext_flush(void *opaque, int n, int level)
{
    TIK3Stog *s = opaque;

    s->ext_flush = level != 0;
    stog_update(s);
}

static void stog_init(Object *obj)
{
    TIK3Stog *s = TI_K3_STOG(obj);

    memory_region_init_io(&s->iomem, obj, &stog_ops, s, TYPE_TI_K3_STOG,
                          TI_K3_STOG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in_named(DEVICE(obj), stog_ext_flush, "ext-flush", 1);
    object_property_add_uint32_ptr(obj, "flushed-count", &s->flushed,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "timed-out-count", &s->timed_out,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "cmd-timed-out-count",
                                   &s->cmd_timed_out, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "unexpected-count",
                                   &s->unexpected, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "discarded-count",
                                   &s->discarded, OBJ_PROP_FLAG_READ);
    s->late_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, stog_late_tick, s);
}

static void stog_realize(DeviceState *dev, Error **errp)
{
    TIK3Stog *s = TI_K3_STOG(dev);
    g_autofree char *name = g_strdup_printf("%s-window",
                            object_get_canonical_path_component(OBJECT(dev)));

    if (!s->window_size) {
        return;                 /* no self-test target: no window (MMIO 1) */
    }
    memory_region_init_io(&s->window, OBJECT(dev), &stog_window_ops, s,
                          name, s->window_size);
    memory_region_set_enabled(&s->window, false);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->window);
}

static int stog_post_load(void *opaque, int version_id)
{
    TIK3Stog *s = opaque;

    if (s->late_n > TI_K3_STOG_LATE_MAX) {
        return -EINVAL;
    }
    stog_update(s);
    return 0;
}

static const VMStateDescription vmstate_stog = {
    .name = TYPE_TI_K3_STOG,
    .version_id = 3,
    .minimum_version_id = 1,
    .post_load = stog_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(enable, TIK3Stog),
        VMSTATE_UINT32(flush, TIK3Stog),
        VMSTATE_UINT32(timeout, TIK3Stog),
        VMSTATE_UINT32(raw, TIK3Stog),
        VMSTATE_UINT32(mask, TIK3Stog),
        VMSTATE_UINT32(tm_cnt, TIK3Stog),
        VMSTATE_UINT32(un_cnt, TIK3Stog),
        VMSTATE_UINT32(err_val, TIK3Stog),
        VMSTATE_UINT32(err_tag, TIK3Stog),
        VMSTATE_UINT32(err_byt, TIK3Stog),
        VMSTATE_UINT32(err_addr_u, TIK3Stog),
        VMSTATE_UINT32(err_addr_l, TIK3Stog),
        VMSTATE_UINT64(timer_cycles, TIK3Stog),
        VMSTATE_INT64(timer_ns, TIK3Stog),
        VMSTATE_UINT32(flushed, TIK3Stog),
        VMSTATE_UINT32(timed_out, TIK3Stog),
        VMSTATE_UINT32_V(cmd_timed_out, TIK3Stog, 2),
        VMSTATE_BOOL_V(ext_flush, TIK3Stog, 3),
        VMSTATE_UINT32_V(unexpected, TIK3Stog, 3),
        VMSTATE_UINT32_V(discarded, TIK3Stog, 3),
        VMSTATE_UINT32_V(late_n, TIK3Stog, 3),
        VMSTATE_INT64_ARRAY_V(late_at, TIK3Stog, TI_K3_STOG_LATE_MAX, 3),
        VMSTATE_UINT32_ARRAY_V(late_val, TIK3Stog, TI_K3_STOG_LATE_MAX, 3),
        VMSTATE_UINT32_ARRAY_V(late_byt, TIK3Stog, TI_K3_STOG_LATE_MAX, 3),
        VMSTATE_TIMER_PTR_V(late_timer, TIK3Stog, 3),
        VMSTATE_END_OF_LIST()
    },
};

static const Property stog_properties[] = {
    DEFINE_PROP_UINT32("pid", TIK3Stog, pid, 0x66066100),
    DEFINE_PROP_UINT32("cfg", TIK3Stog, cfg, 0x00200004),
    DEFINE_PROP_UINT64("window-base", TIK3Stog, window_base, 0),
    DEFINE_PROP_UINT64("window-size", TIK3Stog, window_size, 0),
    DEFINE_PROP_UINT32("target-latency", TIK3Stog, target_latency, 64),
    /* gasket clocks a destination takes to accept a command (0: at once) */
    DEFINE_PROP_UINT32("accept-latency", TIK3Stog, accept_latency, 0),
    /* on: a timed-out transaction's target answers late (unexpected) */
    DEFINE_PROP_BOOL("late-response", TIK3Stog, late_response, false),
    DEFINE_PROP_UINT32("clock-hz", TIK3Stog, clock_hz, 250000000),
    /* off: an ended access reads 0 without a bus error (a test aid) */
    DEFINE_PROP_BOOL("bus-error", TIK3Stog, bus_error, true),
    /* ERR_MSK_SET/CLR reset: 7 in the STOG sheets, 0 in the safeg ones */
    DEFINE_PROP_UINT32("err-mask-reset", TIK3Stog, err_mask_reset,
                       TI_K3_STOG_ERR_ALL),
};

static void stog_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    rc->phases.hold = stog_reset_hold;
    dc->realize = stog_realize;
    dc->vmsd = &vmstate_stog;
    device_class_set_props(dc, stog_properties);
    dc->user_creatable = false;
}

static const TypeInfo stog_info = {
    .name = TYPE_TI_K3_STOG,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3Stog),
    .instance_init = stog_init,
    .class_init = stog_class_init,
};

static void stog_register_types(void)
{
    type_register_static(&stog_info);
}

type_init(stog_register_types)
