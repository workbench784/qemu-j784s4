/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 (J784S4) I2C controller.
 *
 * The multi-controller HS I2C module of TRM SPRUJ52E section 12.1.3
 * (main_i2c0-6, mcu_i2c0-1, wkup_i2c0), with every register of TI's
 * register workbook J784S4_Registers_Public_20250808 sheet 131 (I2C0,
 * the same for all ten instances): reset values,
 * access and the functions the TRM gives. Not modelled, logged under
 * "-d unimp" once per controller: DMA requests and SCCB (both
 * "not supported" on this SoC, TRM 12.1.3.1.2 and 5.5.19), debug suspend
 * (FREE), and the clock activity in idle (SYSC.CLKACTIVITY: "local
 * power management of clock activity" not supported, 12.1.3.1.2).
 *
 * Idle and wake-up (TRM 12.1.3.3.4 Table 12-18, 5.5.19): SYSC.IDLEMODE
 * answers the LPSC's clock stop request (GPIO in "clkstop-req", out
 * "clkstop-ack"); while it is acknowledged (the functional clock off) a
 * START on the bus sets STC (12.1.3.4.1.1.2 step 7), and on an instance
 * with the CLKSTOP_WAKEUP output (property "clkstop-wakeup": WKUP_I2C0 only,
 * 5.5.19.1/2 and Figure 12-14) smart-idle wakeup-capable mode with
 * ENAWAKEUP raises GPIO out "clkstop-wakeup" for each event set in I2C_WE.
 * DMARXWAKE_EN/DMATXWAKE_EN are stored: DMA mode is not supported (5.5.19).
 *
 * Target mode (TRM 12.1.3.2.2.7/8, 12.1.3.3.6, 12.1.3.3.2.2): a
 * ti-k3-i2c-target device, plugged into another I2C bus with its
 * "controller" link to this controller, answers for it at OA, OA1-3
 * (7-bit, or 10-bit with I2C_CON XOAn; I2C_ACTOA shows which matched) and
 * the general call (GC).
 * Enabled without MST, the controller is a target receiver or
 * transmitter through its FIFOs: AAS from the address to the STOP or a
 * repeated START, RRDY/RDR, XRDY, ROVR and XUDF, BF and ARDY at the STOP.
 * It holds SCL (the bus controller waits) while its RX FIFO is full, its
 * TX FIFO is empty or SBLOCK blocks the clock for the active own address;
 * a ti-k3-i2c controller on that bus waits for the release.
 *
 * 10-bit addresses (TRM 12.1.3.2.2.4.1, Figure 12-10 (b); I2C_CON XSA and
 * XOA0-3): QEMU's I2C bus carries 7-bit addresses, so the bytes go on it as
 * they go on the wire: the first byte 11110XX + R/W is the bus address
 * 0x78-0x7B, the second address byte of a write is the first byte the
 * target receives. A ti-k3-i2c-target with a 10-bit own address answers the
 * first byte and ACKs the second only if it holds its low 8 bits (else
 * NACK); a read (11110XX1) is answered only in a repeated START after such
 * a write (the I2C-bus specification's 10-bit read). One 10-bit target per
 * XX on a bus (QEMU matches the first byte only).
 *
 * Arbitration (TRM 12.1.3.2.2.9, the AL branch of Figures 12-19 to 12-22):
 * the GPIO input "arbitration" is another controller transmitting on this
 * controller's bus (a board or a qtest drives it). While it is 1 that
 * controller holds SDA low where this one sends a 1, so this controller
 * loses arbitration at the first address or transmitted data byte with a
 * 1 bit: AL is set, STT, STP and MST are cleared and it is a target
 * receiver; BB stays 1 until the line falls (the other controller's STOP),
 * which sets BF.
 *
 * STC (12.1.3.4.1.1.2 step 7, "the functional clock must be inactive"):
 * another controller's START (the input rising, or an address phase on
 * the bus this controller is a target on) while the clock stop is
 * acknowledged sets STC.
 *
 * HW-VERIFY(i2c): STC is set only by a START seen while the clock stop is acknowledged (functional clock off), never with the clock running; TI: Table 12-20 STC "Start condition detected", 12.1.3.4.1.1.2 step 7 "For this test, the functional clock must be inactive", silent on STC with the clock on; check: WKUP_I2C0 IRQSTATUS_RAW 0x4212_0024 bit 6 after another controller's transfer, once with the module active, once in idle.
 *
 * Bus timing (TRM 12.1.3.3.2.1, Table 12-16): a START with the address
 * byte, each data byte and the STOP take the time the bit rate of I2C_PSC,
 * I2C_SCLL and I2C_SCLH gives from SYS_CLK (property "sys-clk-hz", 96 MHz,
 * Table 12-17), HS mode's second phase that of HSSCLL/HSSCLH; BB is 1 from
 * the START to the STOP. Property "bus-timing" (on/off/auto; auto is on):
 * with it off a transfer takes no guest time, for the qtests of boards and
 * targets that poll the bus without stepping the virtual clock (they pass
 * "-global ti-k3-i2c.bus-timing=off"). OPMODE 1 (HS) on an instance without
 * HS mode (property "hs-capable" false) is logged as a guest error.
 *
 * A reading TI's documents do not state outright carries a HW-VERIFY mark
 * at its place. Model note: docs/j784s4/blocks/i2c-i3c/model.md.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/ti_k3_i2c.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "trace.h"

/* Register offsets, sheet 131 */
#define R_REVNB_LO          0x00
#define R_REVNB_HI          0x04
#define R_SYSC              0x10
#define R_EOI               0x20
#define R_IRQSTATUS_RAW     0x24
#define R_IRQSTATUS         0x28
#define R_IRQENABLE_SET     0x2c
#define R_IRQENABLE_CLR     0x30
#define R_WE                0x34
#define R_DMARXENABLE_SET   0x38
#define R_DMATXENABLE_SET   0x3c
#define R_DMARXENABLE_CLR   0x40
#define R_DMATXENABLE_CLR   0x44
#define R_DMARXWAKE_EN      0x48
#define R_DMATXWAKE_EN      0x4c
#define R_IE                0x84    /* legacy */
#define R_STAT              0x88    /* legacy */
#define R_SYSS              0x90
#define R_BUF               0x94
#define R_CNT               0x98
#define R_DATA              0x9c
#define R_CON               0xa4
#define R_OA                0xa8
#define R_SA                0xac
#define R_PSC               0xb0
#define R_SCLL              0xb4
#define R_SCLH              0xb8
#define R_SYSTEST           0xbc
#define R_BUFSTAT           0xc0
#define R_OA1               0xc4
#define R_OA2               0xc8
#define R_OA3               0xcc
#define R_ACTOA             0xd0
#define R_SBLOCK            0xd4

/* Reset values (sheet 131), the others are 0 */
#define SYSC_RESET          0x0001  /* AUTOIDLE */
#define SA_RESET            0x03ff
#define SYSTEST_RESET       0x01e0  /* the four *_FUNC line bits */

/* Writable bits (sheet 131 R/W fields) */
/* CLKACTIVITY, IDLEMODE, ENAWAKEUP, AUTOIDLE; SRST acts, reads 0 */
#define SYSC_MASK           0x031d
#define IRQ_MASK            0x6fff  /* every event but BB (12), bit 15 */
#define WAKE_MASK           0x6f6f  /* WE, DMARXWAKE_EN, DMATXWAKE_EN */
#define BUF_MASK            0xbfbf  /* the FIFO clears act, read 0 */
#define CON_MASK            0xbff3  /* 14 and 3:2 reserved */
#define OA_MASK             0xe3ff  /* MCODE, OA */
#define ADDR_MASK           0x03ff  /* SA, OA1-3 */
#define SYSTEST_RW          0xf810  /* ST_EN, FREE, TMODE, SSB, SCCB_E_O */
#define SYSTEST_RW_TEST     0x0005  /* SCL_O, SDA_O: only with ST_EN */

/* IRQSTATUS bits */
#define ST_AL       (1 << 0)
#define ST_NACK     (1 << 1)
#define ST_ARDY     (1 << 2)
#define ST_RRDY     (1 << 3)
#define ST_XRDY     (1 << 4)
#define ST_GC       (1 << 5)
#define ST_STC      (1 << 6)
#define ST_AERR     (1 << 7)
#define ST_BF       (1 << 8)
#define ST_AAS      (1 << 9)
#define ST_XUDF     (1 << 10)
#define ST_ROVR     (1 << 11)
#define ST_BB       (1 << 12)
#define ST_RDR      (1 << 13)
#define ST_XDR      (1 << 14)

/* SYSTEST SSB sets these (TRM 12.1.3.3.9) */
#define ST_SSB_SET  (ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR | ST_ARDY | ST_NACK)

#define SYSC_SRST           (1 << 1)
#define SYSC_ENAWAKEUP      (1 << 2)
#define SYSC_CLKACTIVITY    0x0300
#define SYSC_IDLE_SMART_WAKE 3      /* IDLEMODE: smart-idle wakeup-capable */
#define BUF_RDMA_EN         (1 << 15)
#define BUF_RXFIFO_CLR      (1 << 14)
#define BUF_XDMA_EN         (1 << 7)
#define BUF_TXFIFO_CLR      (1 << 6)
#define CON_EN              (1 << 15)
#define CON_STB             (1 << 11)
#define CON_MST             (1 << 10)
#define CON_TRX             (1 << 9)
#define CON_XSA             (1 << 8)
#define CON_XOA0            (1 << 7)    /* XOA1-3: bits 6-4 */
#define CON_STP             (1 << 1)
#define CON_STT             (1 << 0)
#define SYSTEST_ST_EN       (1 << 15)
#define SYSTEST_FREE        (1 << 14)
#define SYSTEST_SSB         (1 << 11)
#define SYSTEST_SCCB_E_O    (1 << 4)
#define SYSTEST_SCL_I       (1 << 3)
#define SYSTEST_SCL_O       (1 << 2)
#define SYSTEST_SDA_I       (1 << 1)
#define SYSTEST_SCL_I_FUNC  (1 << 8)
#define SYSTEST_SCL_O_FUNC  (1 << 7)
#define SYSTEST_SDA_I_FUNC  (1 << 6)
#define SYSTEST_SDA_O_FUNC  (1 << 5)
/* input "line-held": n 0 SCL, n 1 SDA */
#define LINE_HELD_SCL       (1 << 0)
#define LINE_HELD_SDA       (1 << 1)
#define SYSTEST_SDA_O       (1 << 0)

enum { XFER_NONE, XFER_TX, XFER_RX };

/* target access (tgt): receiver (the bus controller writes), transmitter */
enum { TGT_NONE, TGT_RX, TGT_TX, TGT_ADDR10 };

/* the first byte of a 10-bit address on QEMU's 7-bit bus: 11110XX */
#define ADDR10_BUS(a)       (0x78 | (((a) >> 8) & 3))
/* cur_addr of a 10-bit access: bit 7 set, never a 7-bit address */
#define ADDR10_KEY(a)       (0x80 | ADDR10_BUS(a))

/* tgt_match: ACTOA bits 3:0 of the own addresses matched, or the GC */
#define TGT_MATCH_GC        (1 << 4)

/* a step on the bus: START + address byte, a data byte, STOP */
enum { STEP_NONE, STEP_ADDR, STEP_BYTE, STEP_STOP };

/* the "logged once" flags */
enum {
    LOGGED_TARGET   = 1 << 0,
    LOGGED_DMA      = 1 << 2,
    LOGGED_SCCB     = 1 << 3,
    LOGGED_TMODE2   = 1 << 4,
    LOGGED_FREE     = 1 << 5,
    LOGGED_THR      = 1 << 6,
    LOGGED_LOOPRX   = 1 << 7,
    LOGGED_PM       = 1 << 8,
    LOGGED_TIMING   = 1 << 9,
    LOGGED_HS       = 1 << 11,
    LOGGED_TGT_LOST = 1 << 13,
};

static void k3_i2c_log_once(TIK3I2CState *s, uint32_t flag, int mask,
                            const char *what)
{
    g_autofree char *path = NULL;

    if (s->logged & flag) {
        return;
    }
    s->logged |= flag;
    path = object_get_canonical_path(OBJECT(s));
    qemu_log_mask(mask, "ti-k3-i2c: %s: %s (logged once per controller)\n",
                  path, what);
}

static void k3_i2c_log_pm(TIK3I2CState *s)
{
    k3_i2c_log_once(s, LOGGED_PM, LOG_UNIMP,
                    s->wakeup_capable ?
                    "power management (SYSC CLKACTIVITY, DMARX/TXWAKE_EN): "
                    "stored, no function (TRM 12.1.3.1.2, 5.5.19: not "
                    "supported)" :
                    "power management (SYSC CLKACTIVITY/ENAWAKEUP, WE, "
                    "DMARX/TXWAKE_EN): stored, no function: this instance "
                    "has no CLKSTOP_WAKEUP output (TRM 5.5.19)");
}

static void k3_i2c_log_timing(TIK3I2CState *s)
{
    if (s->timing) {
        return;
    }
    k3_i2c_log_once(s, LOGGED_TIMING, LOG_UNIMP,
                    "bus timing (PSC, SCLL, SCLH, HS mode): bus-timing is "
                    "off, a transfer takes no guest time");
}

static unsigned k3_i2c_rx_thr(TIK3I2CState *s)
{
    return MIN(((s->buf >> 8) & 0x3f) + 1u, s->fifo_depth);
}

static unsigned k3_i2c_tx_thr(TIK3I2CState *s)
{
    return MIN((s->buf & 0x3f) + 1u, s->fifo_depth);
}

/*
 * TX: bytes the host still has to write into the FIFO for this access.
 *
 * HW-VERIFY(i2c): BUFSTAT.TXSTAT reads this count (DCOUNT left minus the bytes waiting in the TX FIFO); TI: 12.1.3.3.7.3 "the amount of data remaining to be written in the TX FIFO (the I2C_BUFSTAT[5-0] TXSTAT bit field)" at XDR, workbook "TX Buffer Status", silent outside the XDR case; check: at XRDY and at XDR of a 21-byte write with TXTRSH 15 read BUFSTAT before and after each DATA write.
 */
static unsigned k3_i2c_to_write(TIK3I2CState *s)
{
    unsigned used = fifo8_num_used(&s->tx);

    if (s->xfer != XFER_TX) {
        return 0;
    }
    return s->cnt > used ? s->cnt - used : 0;
}

/*
 * The level status bits, from the FIFO levels (TRM 12.1.3.3.7): RRDY while
 * the RX FIFO holds at least the RX threshold, RDR (draining) for fewer
 * when no more will come; XRDY while the host has at least the TX threshold
 * still to write and the TX FIFO room for it, XDR for fewer; XUDF while the
 * TX FIFO is empty and DCOUNT is not reached; ROVR while the RX FIFO is
 * full and bytes are still to come (the controller holds SCL low). A W1C
 * write of these has no lasting effect while the condition holds: the TRM
 * re-raises them ("If the condition is still present after clearing the
 * previous interrupt, another interrupt request is generated").
 *
 * HW-VERIFY(i2c): XUDF and ROVR are level conditions too (set while the underflow or overrun lasts, gone once DATA is written or read); TI: workbook IRQSTATUS_RAW XUDF/ROVR "Writing into this bit has no effect", 12.1.3.4.1.1.1.5/6 give only when they are set; check: cause an overrun (40-byte read, no DATA read), write 1 to ROVR, read IRQSTATUS_RAW, then read one DATA byte and read it again.
 *
 * HW-VERIFY(i2c): XRDY/XDR are raised only once the address phase is over and count against DCOUNT; TI: 12.1.3.3.7.1 gives the thresholds, silent on XRDY before the address is acknowledged; check: address an absent target with XRDY_IE set and see whether XRDY comes before NACK.
 *
 * Draining is a feature that is off unless enabled: RDR is raised only
 * with I2C_IRQENABLE_SET RDR_IE set and XDR only with XDR_IE set, in
 * I2C_IRQSTATUS_RAW as well (TRM 12.1.3.3.7.3: draining is off after
 * reset and turned on by I2C_IRQENABLE_SET[14] XDR_IE or [13] RDR_IE;
 * 12.1.3.3.7.2: with draining on, RDR and XDR may be polled as well). With it off,
 * the tail of a transfer below the threshold raises neither RRDY nor RDR
 * (nor XRDY nor XDR); the host finds it in BUFSTAT or from DCOUNT modulo
 * the threshold (12.1.3.3.7.3). TI Linux 11.02.18 i2c-omap sets RDR_IE and
 * XDR_IE whenever the module has a FIFO (omap_i2c_init(), iestate); TI
 * U-Boot never writes I2C_BUF, so its thresholds stay 1, where neither bit
 * can arise.
 *
 * HW-VERIFY(i2c): with RDR_IE (XDR_IE) 0 the RDR (XDR) bit of I2C_IRQSTATUS_RAW stays 0 at the end of a transfer shorter than the threshold, and setting the enable while the tail waits raises it; TI: 12.1.3.3.7.3 "By default, the draining feature is disabled; it can be enabled using the I2C_IRQENABLE_SET[14] XDR_IE or I2C_IRQENABLE_SET[13] RDR_IE bits", 12.1.3.3.7.2 RDR/XDR "can also be polled if the draining feature is enabled", silent on what the raw bits show with it disabled (the other reading: the raw bits are always set and the enables only gate the interrupt, as for every other IRQSTATUS_RAW bit); check: RXTRSH 7, IRQENABLE 0, a 5-byte read, read IRQSTATUS_RAW bit 13 and BUFSTAT.RXSTAT (5), then write IRQENABLE_SET 0x2000 and read IRQSTATUS_RAW again; likewise TXTRSH 7, a 3-byte write, bit 14.
 */
static void k3_i2c_update_cond(TIK3I2CState *s)
{
    unsigned lvl = fifo8_num_used(&s->rx);
    bool more_rx = (s->xfer == XFER_RX && s->cnt > 0) || s->tgt == TGT_RX;

    s->cond = 0;
    if (lvl >= k3_i2c_rx_thr(s)) {
        s->cond |= ST_RRDY;
    } else if (lvl > 0 && !more_rx && (s->ie & ST_RDR)) {
        s->cond |= ST_RDR;
    }
    if (more_rx && fifo8_is_full(&s->rx)) {
        s->cond |= ST_ROVR;
    }
    if (s->xfer == XFER_TX) {
        unsigned to_write = k3_i2c_to_write(s);
        unsigned room = fifo8_num_free(&s->tx);
        unsigned thr = k3_i2c_tx_thr(s);

        if (to_write >= thr && room >= thr) {
            s->cond |= ST_XRDY;
        } else if (to_write > 0 && to_write < thr && room >= to_write &&
                   (s->ie & ST_XDR)) {
            s->cond |= ST_XDR;
        }
        if (fifo8_is_empty(&s->tx) && s->cnt > 0) {
            s->cond |= ST_XUDF;
        }
        if (s->loopback && fifo8_is_full(&s->rx) &&
            !fifo8_is_empty(&s->tx)) {
            s->cond |= ST_ROVR;
        }
    }
    if (s->tgt == TGT_RX || s->tgt == TGT_TX ||
        (s->tgt == TGT_ADDR10 && s->tgt_ten)) {
        /*
         * HW-VERIFY(i2c): AAS is a level: 1 from the address match to the STOP (a repeated START to this target keeps it), and a write of 1 does not clear it; TI: Table 12-20 "Address recognized as target", workbook IRQSTATUS_RAW AAS R/W (GC beside it is R/W1C), silent on when it clears; check: address the controller as a target without STP, write IRQSTATUS 0x200, read IRQSTATUS_RAW, then send the STOP and read again.
         */
        s->cond |= ST_AAS;
    }
    if (s->tgt == TGT_TX) {
        /*
         * Target transmitter: the length is the bus controller's (TRM
         * 12.1.3.3.7.1 note: no draining, no XDR), so XRDY while the TX
         * FIFO has room for a threshold of bytes, XUDF while it is empty
         * (SCL held, TRM 12.1.3.2.2.7). What the bus controller does not
         * read stays in the TX FIFO for the next read until the host
         * writes I2C_BUF TXFIFO_CLR (the same note).
         *
         * HW-VERIFY(i2c): in target transmit mode XDR is never raised, even with XDR_IE (draining) set, and the bytes the bus controller did not read stay in the TX FIFO across the STOP; TI: 12.1.3.3.7.1 note "the draining feature must not be used" in target transmit mode, "data can remain in the TX FIFO" then and "must be cleared by setting the I2C_BUF[6] TXFIFO_CLR bit", silent on whether XDR is raised; check: XDR_IE 1, 5 bytes in the target's TX FIFO, another controller reads 2 with STOP: read IRQSTATUS_RAW bit 14, then read 1 byte more (third byte expected).
         *
         * HW-VERIFY(i2c): in target transmit mode XRDY is set while the TX FIFO has room for TXTRSH + 1 bytes and XUDF while it is empty after the address; TI: 12.1.3.3.7.1: raised while the TX FIFO is empty or below its threshold, 12.1.3.2.2.7: SCL is held low while the host must act (XUDF); check: TXTRSH 3, address the controller for a read with the TX FIFO empty, read IRQSTATUS_RAW, write 4 bytes to DATA and read it again.
         */
        if (fifo8_num_free(&s->tx) >= k3_i2c_tx_thr(s)) {
            s->cond |= ST_XRDY;
        }
        if (fifo8_is_empty(&s->tx)) {
            s->cond |= ST_XUDF;
        }
    }
}

/* The controller's QOM name for trace events, e.g. "mcu_i2c0". */
static const char *k3_i2c_name(TIK3I2CState *s)
{
    if (!s->trace_name) {
        const char *n = object_get_canonical_path_component(OBJECT(s));

        s->trace_name = g_strdup(n ? n : "ti-k3-i2c");
    }
    return s->trace_name;
}

/*
 * The clock stop handshake (TRM SPRUJ52E 12.1.3.3.4 Table 12-18, sheet 131
 * I2C_SYSC.IDLEMODE: force-idle, no-idle, smart-idle, smart-idle
 * wakeup-capable): the LPSC's request is acknowledged at once in
 * force-idle (0), never in no-idle (1), and in smart-idle (2, and 3,
 * which adds the wake-up request of k3_i2c_wake_eval()) once this
 * controller holds no bus and has no START or bus step under way (BB 0).
 * The acknowledge holds until the request drops.
 *
 * HW-VERIFY(i2c): in smart-idle (SYSC.IDLEMODE 2 or 3) the clock stop acknowledge waits until the controller has released the bus (BB 0, no START or address/data/STOP step under way), and once given holds until the request drops; force-idle acknowledges at once, no-idle never; TI: 12.1.3.3.4 Table 12-18 names the four idle modes, sheet 131 I2C_SYSC IDLEMODE "Idle Mode selection bits", silent on the activity smart-idle waits for; check: I2C1 (0x02010000) with LPSC 46 in Enable, SYSC 0x02010010 = 0x10, PSC 0x020100B0 = 23, SCLL/SCLH 0x020100B4/B8 = 53/55 (100 kHz), SA 0x020100AC = 0x7f (absent), CNT 0x02010098 = 1, CON 0x020100A4 = 0x8603, at once MDCTL_46 0x00400AB8 = 2 and PTCMD 0x00400120 = 2: PTSTAT 0x00400128 reads 2 until the NACK's STOP (model), then MDSTAT_46 0x004008B8 reads 2
 */
static void k3_i2c_clkstop_eval(TIK3I2CState *s)
{
    bool ack;

    if (!s->cs_req) {
        ack = false;
    } else if (s->cs_ack) {
        ack = true;
    } else {
        switch ((s->sysc >> 3) & 3) {
        case 0:
            ack = true;
            break;
        case 1:
            ack = false;
            break;
        default:
            ack = !s->bb && !s->pend_start && !s->pend_stop &&
                  s->step == STEP_NONE;
            break;
        }
    }
    if (ack != s->cs_ack) {
        s->cs_ack = ack;
        qemu_set_irq(s->clkstop_ack, ack);
    }
}

/*
 * The CLKSTOP_WAKEUP output (TRM 12.1.3.3.4 Table 12-18 "smart-idle
 * wakeup-capable", SYSC.ENAWAKEUP "enables the wake-up feature at module
 * level", I2C_WE "wakeup set" per event; 5.5.19.1/2: WKUP_I2C0's goes to
 * WKUP_TIFS0/HSM0 NVIC input 181, MCU_I2C0/1's "not supported", the MAIN
 * I2Cs have none, Figure 12-14): high while the clock stop is acknowledged
 * in IDLEMODE 3 with ENAWAKEUP and an event of IRQSTATUS_RAW is set whose
 * I2C_WE bit is set; it falls when the request drops (the clock is back),
 * the event is cleared or its enable goes.
 *
 * HW-VERIFY(i2c): the wake-up request is a level that holds from the enabled event while the clock is stopped until the clock stop request drops or the event is cleared, and an event pending before the request does not withhold the acknowledge; TI: Table 12-18 and the workbook (I2C_WE "wakeup set", SYSC ENAWAKEUP) name the enables only, not the wake-up signalling; check: WKUP_I2C0 SYSC 0x4212_0010 = 0x1C, WE 0x4212_0034 = 0x100 (BF), clock stop by TIFS, another controller's transfer on the bus: TIFS NVIC 181 pending until the clock returns.
 */
static void k3_i2c_wake_eval(TIK3I2CState *s)
{
    bool wake = s->wakeup_capable && s->cs_ack &&
                ((s->sysc >> 3) & 3) == SYSC_IDLE_SMART_WAKE &&
                (s->sysc & SYSC_ENAWAKEUP) &&
                ((s->events | s->cond) & s->we);

    if (wake != s->wake) {
        s->wake = wake;
        qemu_set_irq(s->clkstop_wakeup, wake);
    }
}

static void k3_i2c_update(TIK3I2CState *s);

/* The LPSC's clock stop request, a level */
static void k3_i2c_clkstop_req_in(void *opaque, int n, int level)
{
    TIK3I2CState *s = opaque;

    s->cs_req = level;
    k3_i2c_update(s);
}

static void k3_i2c_update(TIK3I2CState *s)
{
    int level;

    k3_i2c_clkstop_eval(s);

    k3_i2c_update_cond(s);
    level = !!((s->events | s->cond) & s->ie);
    k3_i2c_wake_eval(s);
    if (level != s->trace_irq) {
        s->trace_irq = level;
        trace_ti_k3_i2c_irq(k3_i2c_name(s), level, s->events | s->cond,
                            s->ie);
    }
    qemu_set_irq(s->irq, level);
}

/*
 * BB: this controller holds the bus, or it is addressed as a target, or
 * another controller transmits on the bus (input "arbitration").
 *
 * HW-VERIFY(i2c): BB is set while the controller is addressed as a target (START to STOP on the bus); TI: 12.1.3.2.2.3 "The bus is considered to be busy after the START condition (BB = 1) and free after the STOP condition (BB = 0)"; a START to another target is not seen in QEMU (its I2C bus tells only the addressed device), so BB does not follow those; check: on a bus with another controller, read BB of an idle controller during a transfer to a third device.
 */
static bool k3_i2c_bus_busy(TIK3I2CState *s)
{
    return s->bb || s->tgt != TGT_NONE || s->arb_in;
}

static uint16_t k3_i2c_raw(TIK3I2CState *s)
{
    return s->events | s->cond | (k3_i2c_bus_busy(s) ? ST_BB : 0);
}

/*
 * The target holds SCL low: its RX FIFO is full (ROVR, TRM 12.1.3.2.2.8),
 * its TX FIFO is empty (XUDF, 12.1.3.2.2.7), or SBLOCK blocks the clock
 * after the address phase (12.1.3.3.2.2).
 */
static bool k3_i2c_tgt_holds(TIK3I2CState *s)
{
    switch (s->tgt) {
    case TGT_RX:
        return s->tgt_block || fifo8_is_full(&s->rx);
    case TGT_TX:
        return s->tgt_block || fifo8_is_empty(&s->tx);
    default:
        return false;
    }
}

/*
 * As the bus controller: a ti-k3-i2c-target addressed on this bus holds
 * SCL, so the next byte waits (I2C clock synchronisation, TRM
 * 12.1.3.2.2.10).
 */
static bool k3_i2c_scl_held(TIK3I2CState *s)
{
    I2CNode *node;

    if (s->loopback || !s->bb) {
        return false;
    }
    QLIST_FOREACH(node, &s->bus->current_devs, next) {
        Object *o = object_dynamic_cast(OBJECT(node->elt),
                                        TYPE_TI_K3_I2C_TARGET);
        TIK3I2CState *t = o ? TI_K3_I2C_TARGET(o)->ctrl : NULL;

        if (t && k3_i2c_tgt_holds(t)) {
            return true;
        }
    }
    return false;
}

/*
 * A STOP condition: the bus is free (BF), STP and MST are cleared by the
 * hardware and the controller is a target receiver again (TRM Figures
 * 12-19/12-20).
 *
 * HW-VERIFY(i2c): MST is cleared only at the STOP, and stays set after an access without STP; TI: Figures 12-19/12-20, the box "STT and STP bits are cleared by hardware" against "STT, STP and MST bits are cleared by hardware" (drawn under the arbitration-lost branch); check: read I2C_CON after ARDY of an access with STP and of one without.
 *
 * HW-VERIFY(i2c): for a read with STP the STOP is sent when the last byte is received, before the host has read the FIFO (BF and BB 0 come before ARDY); TI: silent; check: 8-byte read with RXTRSH 7, read IRQSTATUS_RAW before reading DATA.
 */
static void k3_i2c_stop(TIK3I2CState *s)
{
    trace_ti_k3_i2c_stop(k3_i2c_name(s), s->cur_addr);
    if (s->bb && !s->loopback) {
        i2c_end_transfer(s->bus);
    }
    s->bb = false;
    s->in_hs = false;
    s->events |= ST_BF;
    if (s->pend_start) {
        /* a START written during the STOP follows it: its CON stays */
        s->bb = !s->loopback;
    } else {
        s->con &= ~(CON_STP | CON_MST);
    }
}

/* The access is over: ARDY ("registers are ready to be accessed again") */
static void k3_i2c_access_end(TIK3I2CState *s)
{
    s->events |= ST_ARDY;
    s->xfer = XFER_NONE;
    s->done = false;
}

/*
 * ARDY, once DCOUNT is reached: with STP after the STOP condition; for a
 * read only once the host has read the last byte from the RX FIFO.
 *
 * HW-VERIFY(i2c): ARDY of a controller-receive access waits for an empty RX FIFO; TI: 12.1.3.3.5 Table 12-20 ("previous access has been performed and registers are ready to be accessed again") and Figure 12-20 (ARDY tested before RDR and RRDY, and it ends the transfer) are silent on bytes still in the FIFO; TI Linux 11.02.18 i2c-omap.c omap_i2c_xfer_data() ends the message on ARDY without reading DATA, so an earlier ARDY would lose the tail of every read; check: on a board, read 8 bytes with RXTRSH 7 and no DATA read, and see whether IRQSTATUS_RAW shows ARDY with RRDY while BUFSTAT.RXSTAT is 8.
 *
 * HW-VERIFY(i2c): with STP, ARDY comes at the STOP condition, not at the last byte's ACK; TI: Figures 12-19/12-20 silent on the order; check: scope SCL/SDA against the interrupt line with only ARDY_IE set.
 */
static void k3_i2c_check_end(TIK3I2CState *s)
{
    if (s->xfer == XFER_NONE || !s->done || s->pend_stop ||
        s->step == STEP_STOP) {
        return;
    }
    if (s->xfer == XFER_RX && !fifo8_is_empty(&s->rx)) {
        return;
    }
    k3_i2c_access_end(s);
}

/*
 * A NACK (address or data): NACK and ARDY, as Linux's i2c-omap needs
 * (it completes the message on ARDY and returns -EREMOTEIO). STT and STP
 * are cleared (TRM Figures 12-19 to 12-22) and the controller sends the
 * STOP itself, with STP programmed or not (F2b): TI's SBL (PDK
 * I2C_primeTransfer_v1, polling) writes no STP after a NACK in the write
 * phase of a write-then-read and waits for BB 0 before its next transfer,
 * and it boots on EVMs without the ENET1 board, whose EEPROM at 0x54 it
 * reads. Linux's i2c-omap writes STP after the NACK, which then finds the
 * bus free (nothing to stop); U-Boot always programs STP.
 *
 * HW-VERIFY(i2c): a NACK on the address or a data byte sets ARDY together with NACK, without the host writing STP first; TI: Table 12-20 gives NACK "set when No Acknowledge is received" and ARDY "previous access has been performed", Figures 12-19 to 12-22 clear NACK and reprogram, silent on ARDY; TI Linux 11.02.18 i2c-omap.c omap_i2c_xfer_data() returns -EAGAIN on NACK alone and ends the message on ARDY; check: address an absent target with CON 0x8603 and with 0x8601 and read IRQSTATUS_RAW for bits 1 and 2.
 *
 * HW-VERIFY(i2c): after a NACK with STP 0 the controller sends a STOP by itself (BB falls, BF set, MST cleared), as TI's SBL needs (PDK 11.02 i2c_api.c I2C_primeTransfer_v1 writes no STP after a NACK of a write-then-read and then waits for BB 0; it boots on EVMs without the ENET1 board at 0x54); TI: Figures 12-19 to 12-22 say only "I2C_CON[0] STT and I2C_CON[1] STP bits are cleared by hardware" on NACK, 12.1.3.2.2.3 BB is 1 after S and 0 after P, silent on whether the module itself puts P on the bus after a NACK (the alternative: BB stays 1 and the SBL's wait ends by its timeout); check: on the EVM without the ENET1 board, at U-Boot's prompt on wkup_i2c0 (0x42120000): `mw.l 0x42120028 0xffff; mw.l 0x421200ac 0x54; mw.l 0x42120098 1; mw.l 0x421200a4 0x8601` (SA 0x54, CNT 1, MST|TRX|STT, no STP), then `md.l 0x42120024 1`: NACK (bit 1) set, BB (bit 12) 0 and BF (bit 8) 1.
 */
static void k3_i2c_nack(TIK3I2CState *s)
{
    trace_ti_k3_i2c_nack(k3_i2c_name(s), s->cur_addr, s->cnt);
    s->events |= ST_NACK | ST_ARDY;
    s->xfer = XFER_NONE;
    s->done = false;
    s->con &= ~CON_STT;
    s->pend_stop = true;                /* the STOP, STP programmed or not */
}

/*
 * Arbitration lost while sending @byte (TRM 12.1.3.2.2.9): the controller
 * switches to the target receiver mode and sets AL; STT, STP and MST are
 * cleared by the hardware (the AL branch of Figures 12-19 to 12-22). The
 * winner goes on with the bus: BB stays 1 (k3_i2c_bus_busy()) until it
 * sends its STOP. TI Linux 11.02.18 i2c-omap.c omap_i2c_xfer_data() ends
 * the message on AL alone (-EIO), TI's flow on AL waits for no ARDY.
 *
 * HW-VERIFY(i2c): losing arbitration sets AL only: no ARDY and no NACK, DCOUNT keeps the bytes not sent, the byte being sent is gone from the TX FIFO and the rest of the TX FIFO stays; TI: 12.1.3.2.2.9: the loser goes to target receiver mode, sets AL (I2C_IRQSTATUS_RAW[0]) and raises its interrupt, Figures 12-19/12-21 (AL branch: STT, STP and MST cleared, no ARDY), silent on CNT and the FIFO; check: two boards' controllers on one bus, both start a write at once (the other with the lower address), read IRQSTATUS_RAW, CNT, BUFSTAT and CON on the loser.
 *
 * HW-VERIFY(i2c): I2C_IRQSTATUS_RAW and I2C_IRQSTATUS read AL as 1 until it is cleared with a write of 1; TI: workbook IRQSTATUS_RAW/IRQSTATUS AL reads as 0 against the TRM flow of Figures 12-19 to 12-22 (save IRQSTATUS_RAW, test AL, clear AL), which needs it to read 1; check: lose arbitration on a board and read IRQSTATUS_RAW bit 0.
 */
static void k3_i2c_arb_lost(TIK3I2CState *s, uint8_t byte)
{
    trace_ti_k3_i2c_arb_lost(k3_i2c_name(s), s->cur_addr, byte);
    if (s->bb) {
        i2c_end_transfer(s->bus);       /* this controller's access is over */
    }
    s->bb = false;
    s->in_hs = false;
    s->pend_start = false;
    s->pend_stop = false;
    s->xfer = XFER_NONE;
    s->done = false;
    s->con &= ~(CON_STT | CON_STP | CON_MST);
    s->events |= ST_AL;
}

/*
 * The first byte of the address phase: the START byte with STB, the
 * first byte of a 10-bit address with XSA, else the 7-bit address and R/W.
 */
static uint8_t k3_i2c_addr_byte(TIK3I2CState *s)
{
    bool rd = !(s->con & CON_TRX);

    if (s->con & CON_STB) {
        return 0x01;
    }
    if (s->con & CON_XSA) {
        return 0xf0 | ((s->sa >> 7) & 6) | rd;
    }
    return ((s->sa & 0x7f) << 1) | rd;
}

/*
 * Another controller transmits (input "arbitration" 1): a byte this
 * controller sends with a 1 bit in it loses arbitration. A byte of zeros
 * does not (it matches the low SDA).
 *
 * HW-VERIFY(i2c): arbitration is lost only in the address phase and in controller transmit data bytes; in controller receive the controller drives only the ACK bits (low) and keeps the bus; TI: 12.1.3.2.2.9: arbitration goes on into the following bytes while the first bytes sent are equal, the workbook's AL: lost in controller transmit mode; check: two controllers on one bus, one reading from a target while the other writes to the same address, read IRQSTATUS_RAW AL on the reader.
 */
static bool k3_i2c_arb_check(TIK3I2CState *s, uint8_t byte)
{
    if (!s->arb_in || s->loopback || byte == 0) {
        return false;
    }
    k3_i2c_arb_lost(s, byte);
    return true;
}

/* DCOUNT is reached: the STOP follows if STP is programmed */
static void k3_i2c_count_done(TIK3I2CState *s)
{
    s->done = true;
    if (s->con & CON_STP) {
        s->pend_stop = true;
    }
}

/* The address phase of a START (or repeated START) is over */
static void k3_i2c_addr_done(TIK3I2CState *s)
{
    bool rd = !(s->con & CON_TRX);
    uint8_t addr = s->sa & 0x7f;

    s->pend_start = false;
    s->con &= ~CON_STT;
    if (((s->con >> 12) & 3) == 1 && s->hs_capable) {
        s->in_hs = true;
    }

    if (s->loopback) {
        /*
         * TRM Table 12-21, TMODE 3: in controller transmit mode the bytes
         * written to I2C_DATA come back in I2C_DATA through the FIFOs;
         * nothing goes on the bus.
         */
        if (rd) {
            k3_i2c_log_once(s, LOGGED_LOOPRX, LOG_GUEST_ERROR,
                            "SYSTEST loop-back is for controller transmit "
                            "only (TRM Table 12-21): access ignored");
            s->events |= ST_ARDY;
            return;
        }
        s->xfer = XFER_TX;
    } else if (s->con & CON_XSA) {
        /*
         * TRM 12.1.3.2.2.4.1, Figure 12-10 (b): 11110XX + R/W, then for a
         * write the address's last 8 bits as the next byte; for a read
         * the next byte is the target's data.
         *
         * HW-VERIFY(i2c): with XSA and TRX 0 the controller sends only the first byte 11110XX1 (no second address byte, no automatic write phase), so software reads with a 10-bit write of 0 bytes (STP 0) and a repeated START with TRX 0; TI: 12.1.3.2.2.4.1 "If the R/W_ bit is 1, the next byte contains data transmitted from the target to the controller", silent on how the controller reaches a target not yet addressed; check: CON XSA, TRX 0, STT|STP to a 10-bit target with no write before, scope SDA for one address byte and the NACK.
         */
        uint8_t key = ADDR10_KEY(s->sa);

        if (key != s->cur_addr) {
            i2c_end_transfer(s->bus);
        }
        s->cur_addr = key;
        if (i2c_start_transfer(s->bus, ADDR10_BUS(s->sa), rd) != 0) {
            trace_ti_k3_i2c_addr_nack(k3_i2c_name(s), key, rd);
            k3_i2c_nack(s);
            return;
        }
        if (!rd) {
            if (k3_i2c_arb_check(s, s->sa & 0xff)) {
                return;
            }
            if (i2c_send(s->bus, s->sa & 0xff) != 0) {
                trace_ti_k3_i2c_addr_nack(k3_i2c_name(s), key, rd);
                k3_i2c_nack(s);
                return;
            }
        }
        s->xfer = rd ? XFER_RX : XFER_TX;
    } else {
        /*
         * QEMU's i2c_start_transfer() on an open transfer restarts the
         * same target: a repeated START to another address ends the old
         * one first.
         */
        if (addr != s->cur_addr) {
            i2c_end_transfer(s->bus);
        }
        s->cur_addr = addr;
        if (i2c_start_transfer(s->bus, addr, rd) != 0) {
            trace_ti_k3_i2c_addr_nack(k3_i2c_name(s), addr, rd);
            k3_i2c_nack(s);
            return;
        }
        s->xfer = rd ? XFER_RX : XFER_TX;
    }
    /*
     * HW-VERIFY(i2c): DCOUNT 0 at the START is an access of no data bytes (address only, as U-Boot's probe of TI U-Boot 11.02.18 omap24xx_i2c.c does not use: it reads one byte); TI: workbook I2C_CNT "Data count", 0h, TRM 12.1.3.4.1.1.1.3 silent on 0 (older OMAP manuals give 65536 bytes); check: CNT 0, CON 0x8603 to a present target, count the SCL bytes on a scope.
     */
    if (s->cnt == 0) {
        k3_i2c_count_done(s);
    }
}

/* One data byte has gone over the bus */
static void k3_i2c_byte_done(TIK3I2CState *s)
{
    if (s->done || s->cnt == 0) {
        return;
    }
    if (s->xfer == XFER_TX) {
        uint8_t b;

        if (fifo8_is_empty(&s->tx)) {
            return;                         /* cleared meanwhile: XUDF */
        }
        if (k3_i2c_scl_held(s)) {
            return;                         /* the target holds SCL */
        }
        if (s->loopback) {
            if (fifo8_is_full(&s->rx)) {
                return;                     /* SCL held: ROVR */
            }
            b = fifo8_pop(&s->tx);
            trace_ti_k3_i2c_tx(k3_i2c_name(s), s->cur_addr, b, 1);
            fifo8_push(&s->rx, b);
        } else {
            b = fifo8_pop(&s->tx);
            if (k3_i2c_arb_check(s, b)) {
                return;
            }
            trace_ti_k3_i2c_tx(k3_i2c_name(s), s->cur_addr, b, 0);
            if (i2c_send(s->bus, b) != 0) {
                s->cnt--;
                k3_i2c_nack(s);
                return;
            }
        }
    } else if (s->xfer == XFER_RX) {
        uint8_t b;

        if (fifo8_is_full(&s->rx) || k3_i2c_scl_held(s)) {
            return;
        }
        b = i2c_recv(s->bus);
        trace_ti_k3_i2c_rx(k3_i2c_name(s), s->cur_addr, b);
        fifo8_push(&s->rx, b);
    } else {
        return;
    }
    if (--s->cnt == 0) {
        k3_i2c_count_done(s);
    }
}

/* What the bus does next; STEP_NONE while it waits for the host */
static int k3_i2c_next_step(TIK3I2CState *s)
{
    if (s->pend_stop) {
        return STEP_STOP;
    }
    if (s->pend_start) {
        return STEP_ADDR;
    }
    if (s->done || s->cnt == 0 || k3_i2c_scl_held(s)) {
        return STEP_NONE;
    }
    if (s->xfer == XFER_TX && !fifo8_is_empty(&s->tx) &&
        !(s->loopback && fifo8_is_full(&s->rx))) {
        return STEP_BYTE;
    }
    if (s->xfer == XFER_RX && !fifo8_is_full(&s->rx)) {
        return STEP_BYTE;
    }
    return STEP_NONE;
}

static void k3_i2c_step_done(TIK3I2CState *s, int step)
{
    switch (step) {
    case STEP_ADDR:
        if (s->pend_start && !k3_i2c_arb_check(s, k3_i2c_addr_byte(s))) {
            k3_i2c_addr_done(s);
        }
        break;
    case STEP_BYTE:
        k3_i2c_byte_done(s);
        break;
    case STEP_STOP:
        if (s->pend_stop) {
            s->pend_stop = false;
            k3_i2c_stop(s);
        }
        break;
    }
}

/*
 * One SCL period (TRM Table 12-16 and the notes under Table 12-17):
 * F/S and the first phase of HS: (SCLL + 7 + SCLH + 5) periods of
 * INTERNAL_CLK = SYS_CLK / (PSC + 1); the second phase of HS:
 * (HSSCLL + 7 + HSSCLH + 5) periods of SYS_CLK.
 */
static int64_t k3_i2c_bit_ns(TIK3I2CState *s, bool hs)
{
    uint64_t ticks;

    if (hs) {
        ticks = (s->scll >> 8) + 7 + (s->sclh >> 8) + 5;
    } else {
        ticks = ((s->scll & 0xff) + 7 + (s->sclh & 0xff) + 5) *
                (uint64_t)(s->psc + 1);
    }
    return MAX(1, muldiv64(ticks, NANOSECONDS_PER_SECOND, s->sys_clk_hz));
}

/*
 * How long a step takes on the bus: a byte is 8 bits and the ACK bit.
 *
 * HW-VERIFY(i2c): the START condition before the address byte and the STOP condition are counted as one SCL period each (and in HS mode the controller code is 10 F/S periods before the Sr); TI: 12.1.3.2.2.3 and Figure 12-9 give the waveforms without times, 12.1.3.2.2.4.2 the HS format; check: scope SCL/SDA for tSU;STA, tHD;STA and tSU;STO at the programmed rate.
 */
static int64_t k3_i2c_step_ns(TIK3I2CState *s, int step)
{
    bool hs = ((s->con >> 12) & 3) == 1 && s->hs_capable;

    int64_t stb = 0;

    switch (step) {
    case STEP_ADDR:
        /*
         * HW-VERIFY(i2c): with I2C_CON STB the START is followed by the start byte 0000 0001, its NACK bit and a repeated START (10 SCL periods at F/S speed) before the address byte, and no target answers it; TI: workbook I2C_CON STB "Start byte mode [master mode only]", TRM silent on the format (it is the I2C-bus specification's START byte); check: scope SDA/SCL of a transfer with CON 0x8E03.
         */
        if ((s->con & CON_STB) && !s->in_hs) {
            stb = 10 * k3_i2c_bit_ns(s, false);
        }
        /* a 10-bit write: the second address byte and its ACK */
        if ((s->con & CON_XSA) && (s->con & CON_TRX) && !s->loopback) {
            stb += 9 * k3_i2c_bit_ns(s, s->in_hs);
        }
        if (hs && !s->in_hs) {
            return stb + 10 * k3_i2c_bit_ns(s, false) +
                   10 * k3_i2c_bit_ns(s, true);
        }
        return stb + 10 * k3_i2c_bit_ns(s, hs);
    case STEP_BYTE:
        return 9 * k3_i2c_bit_ns(s, hs);
    default:
        return k3_i2c_bit_ns(s, s->in_hs);
    }
}

/*
 * Run the bus as far as it goes without the host: at once with bus-timing
 * off, else one step per timer expiry.
 */
static void k3_i2c_run(TIK3I2CState *s)
{
    while (s->step == STEP_NONE) {
        int step = k3_i2c_next_step(s);

        if (step == STEP_NONE) {
            break;
        }
        if (s->timing) {
            s->step = step;
            timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      k3_i2c_step_ns(s, step));
            break;
        }
        k3_i2c_step_done(s, step);
    }
    k3_i2c_check_end(s);
}

static void k3_i2c_timer(void *opaque)
{
    TIK3I2CState *s = opaque;
    int step = s->step;

    s->step = STEP_NONE;
    k3_i2c_step_done(s, step);
    k3_i2c_run(s);
    k3_i2c_update(s);
}

/* ---- target mode ---- */

/*
 * The bus this controller is a target on: wake its controller, which may
 * wait for SCL (k3_i2c_scl_held()). Another bus controller has no such
 * wait: it got its byte at once (k3_i2c_target_send/recv).
 */
static void k3_i2c_tgt_kick(TIK3I2CState *s)
{
    BusState *b = s->port ? qdev_get_parent_bus(DEVICE(s->port)) : NULL;
    Object *o = b && b->parent ?
                object_dynamic_cast(OBJECT(b->parent), TYPE_TI_K3_I2C) : NULL;

    if (o) {
        TIK3I2CState *c = TI_K3_I2C(o);

        k3_i2c_run(c);
        k3_i2c_update(c);
    }
}

/*
 * The end of a target access: the STOP (BF, ARDY), or the module reset
 * or I2C_EN = 0 (no events; the bus controller is released).
 *
 * HW-VERIFY(i2c): at the STOP that ends an access to this controller as a target, BF and ARDY are set and ACTOA reads 0 again; TI: Table 12-20 ARDY "previous access has been performed and registers are ready to be accessed again", BF "Bus free", workbook ACTOA "Own Address n active", silent on target mode timing; check: address the controller as a target with a 2-byte write with STP and read IRQSTATUS_RAW and ACTOA before and after the STOP.
 */
static void k3_i2c_tgt_end(TIK3I2CState *s, bool stop)
{
    bool was = s->tgt != TGT_NONE;

    s->tgt = TGT_NONE;
    s->actoa = 0;
    s->tgt_block = false;
    s->tgt_cand10 = 0;
    s->tgt_ten = false;
    if (was && stop) {
        s->events |= ST_BF | ST_ARDY;
    }
    if (was && !stop) {
        k3_i2c_tgt_kick(s);
    }
}

/*
 * The address phase on the bus the target is on: which own addresses
 * (ACTOA bits) or the general call match. Only an enabled controller
 * that is not itself a bus controller is addressed (TRM 12.1.3.2.2.8:
 * target receiver after the reset, MST 0).
 *
 * HW-VERIFY(i2c): in 7-bit mode OAn[6:0] is compared with the address and OAn[9:7] are ignored; an own address of 0 matches only the general call; TI: workbook OA/OA1-3 "Own address" 9:0, 12.1.3.3.6 "independently configured in 7-bit or 10-bit mode", silent on the unused bits; check: OA 0x2B0, CON EN, address 0x30 from another controller.
 *
 * HW-VERIFY(i2c): the general call (address 0) is always recognised, setting GC and AAS, with no enable bit; TI: Table 12-20 GC: the core sets it on detecting the general call address, no GC enable; check: write a byte to address 0 from another controller with the target's IRQENABLE 0 and read IRQSTATUS_RAW.
 */
static uint8_t k3_i2c_tgt_match(TIK3I2CState *s, uint8_t addr, bool bcast)
{
    uint8_t m = 0;

    s->tgt_match10 = 0;
    if (!(s->con & CON_EN) || (s->con & CON_MST) || s->bb ||
        s->pend_start) {
        return 0;
    }
    if (bcast) {
        return TGT_MATCH_GC;
    }
    for (int i = 0; i < 4; i++) {
        if (s->con & (CON_XOA0 >> i)) {
            /* 10-bit: the first byte 11110XX; the second byte decides */
            if (ADDR10_BUS(s->oa[i]) == addr) {
                s->tgt_match10 |= 1 << i;
            }
            continue;
        }
        if (addr && (s->oa[i] & 0x7f) == addr) {
            m |= 1 << i;
        }
    }
    return m;
}

static bool k3_i2c_target_match(I2CSlave *candidate, uint8_t address,
                                bool broadcast, I2CNodeList *current_devs)
{
    TIK3I2CState *s = TI_K3_I2C_TARGET(candidate)->ctrl;
    I2CNode *node;

    if (s->cs_ack) {
        /* a START on the bus while the functional clock is off */
        s->events |= ST_STC;
        k3_i2c_update(s);
    }
    s->tgt_match = k3_i2c_tgt_match(s, address, broadcast);
    if (!s->tgt_match && !s->tgt_match10) {
        return false;
    }
    node = g_new(I2CNode, 1);
    node->elt = candidate;
    QLIST_INSERT_HEAD(current_devs, node, next);
    return true;
}

static int k3_i2c_target_event(I2CSlave *i2c, enum i2c_event event)
{
    TIK3I2CState *s = TI_K3_I2C_TARGET(i2c)->ctrl;

    switch (event) {
    case I2C_START_SEND:
    case I2C_START_RECV:
        if (s->tgt == TGT_NONE) {
            /* the address phase: AAS (and GC), ACTOA, SBLOCK */
            if (!(s->con & CON_EN) || (!s->tgt_match && !s->tgt_match10)) {
                return 1;
            }
            if (!s->tgt_match) {
                /*
                 * The first byte of a 10-bit address (TRM 12.1.3.2.2.4.1):
                 * a write waits for the second address byte.
                 *
                 * HW-VERIFY(i2c): a 10-bit own address answers 11110XX1 (read) only in a repeated START after it was addressed by a 10-bit write; after a STOP the read is NACKed; TI: 12.1.3.2.2.4.1 "If the R/W_ bit is 1, the next byte contains data transmitted from the target", silent on the target's state (the I2C-bus specification's 10-bit read is write, Sr, read); check: CON XOA0, OA 0x2A5, from another controller CON XSA TRX 0 STT|STP to SA 0x2A5 with no write before: NACK, and AAS stays 0 on the target.
                 */
                if (event == I2C_START_RECV) {
                    return 1;
                }
                s->tgt_cand10 = s->tgt_match10;
                s->tgt = TGT_ADDR10;
                k3_i2c_update(s);
                return 0;
            }
            if (s->tgt_match & TGT_MATCH_GC) {
                if (event == I2C_START_RECV) {
                    return 1;           /* a general call is a write */
                }
                s->events |= ST_GC;
            }
            s->actoa = s->tgt_match & 0xf;
            /*
             * HW-VERIFY(i2c): SBLOCK OAn_EN holds SCL low after the address phase of an access at own address n, until the host writes OAn_EN 0; the general call is not blocked; TI: 12.1.3.3.2.2 "blocking of the I2C clock after the target addressing phase ... release ... by deasserting the corresponding bit in the I2C_SBLOCK register"; check: SBLOCK 1, write 2 bytes to OA from another controller, read its BUFSTAT and the target's RXSTAT, then write SBLOCK 0.
             */
            s->tgt_block = (s->sblock & s->actoa) != 0;
        }
        if (s->tgt_ten && event == I2C_START_SEND) {
            /* Sr + 11110XX0: the second address byte follows again */
            s->tgt_cand10 = s->actoa;
            s->tgt = TGT_ADDR10;
            k3_i2c_update(s);
            return 0;
        }
        /* a repeated START keeps AAS and ACTOA; R/W sets the direction */
        s->tgt = event == I2C_START_RECV ? TGT_TX : TGT_RX;
        k3_i2c_update(s);
        return 0;
    case I2C_FINISH:
        k3_i2c_tgt_end(s, true);
        k3_i2c_update(s);
        return 0;
    case I2C_START_SEND_ASYNC:
        return 1;                       /* no asynchronous send: NACK */
    default:
        return 0;
    }
}

/*
 * The second byte of a 10-bit address (TRM 12.1.3.2.2.4.1, Figure 12-10
 * (b)): the own addresses whose first byte matched and whose OAn[7:0] are
 * this byte are addressed (AAS, ACTOA, SBLOCK), the target is a receiver;
 * else it NACKs and is not addressed.
 */
static int k3_i2c_tgt_addr10(TIK3I2CState *s, uint8_t data)
{
    uint8_t m = 0;

    for (int i = 0; i < 4; i++) {
        if ((s->tgt_cand10 & (1 << i)) && (s->oa[i] & 0xff) == data) {
            m |= 1 << i;
        }
    }
    s->tgt_cand10 = 0;
    if (!m) {
        /* the bus controller is in its i2c_send(): no kick needed */
        s->tgt = TGT_NONE;
        s->actoa = 0;
        s->tgt_ten = false;
        s->tgt_block = false;
        k3_i2c_update(s);
        return 1;
    }
    if (!s->tgt_ten) {
        s->actoa = m;
        s->tgt_block = (s->sblock & s->actoa) != 0;
    }
    s->tgt_ten = true;
    s->tgt = TGT_RX;
    k3_i2c_update(s);
    return 0;
}

/*
 * A byte from the bus controller. A ti-k3-i2c controller waits while the
 * RX FIFO is full (k3_i2c_scl_held()); another one does not: the byte is
 * NACKed, logged.
 */
static int k3_i2c_target_send(I2CSlave *i2c, uint8_t data)
{
    TIK3I2CState *s = TI_K3_I2C_TARGET(i2c)->ctrl;

    if (s->tgt == TGT_ADDR10) {
        return k3_i2c_tgt_addr10(s, data);
    }
    if (s->tgt != TGT_RX) {
        return 1;
    }
    if (fifo8_is_full(&s->rx)) {
        k3_i2c_log_once(s, LOGGED_TGT_LOST, LOG_GUEST_ERROR,
                        "target mode: the bus controller does not wait "
                        "while SCL is held (RX FIFO full, TX FIFO empty "
                        "or SBLOCK): byte NACKed or read as 0xFF");
        return 1;
    }
    fifo8_push(&s->rx, data);
    k3_i2c_update(s);
    return 0;
}

static uint8_t k3_i2c_target_recv(I2CSlave *i2c)
{
    TIK3I2CState *s = TI_K3_I2C_TARGET(i2c)->ctrl;
    uint8_t b;

    if (s->tgt != TGT_TX || fifo8_is_empty(&s->tx)) {
        k3_i2c_log_once(s, LOGGED_TGT_LOST, LOG_GUEST_ERROR,
                        "target mode: the bus controller does not wait "
                        "while SCL is held (RX FIFO full, TX FIFO empty "
                        "or SBLOCK): byte NACKed or read as 0xFF");
        return 0xff;
    }
    b = fifo8_pop(&s->tx);
    k3_i2c_update(s);
    return b;
}

/*
 * CON.STT: a START (or repeated START); the bus is busy from here (TRM
 * 12.1.3.2.2.3), the address phase follows.
 */
static void k3_i2c_start(TIK3I2CState *s)
{
    s->xfer = XFER_NONE;
    s->done = false;
    s->loopback = (s->systest & SYSTEST_ST_EN) &&
                  ((s->systest >> 12) & 3) == 3;
    trace_ti_k3_i2c_start(k3_i2c_name(s), s->sa & 0x7f, !(s->con & CON_TRX),
                          s->bb, s->cnt, s->loopback);
    if (!s->loopback) {
        s->bb = true;
    }
    s->pend_start = true;
    k3_i2c_run(s);
}

/*
 * I2C_EN = 0 holds the functional part in reset (TRM 12.1.3.3.3): the
 * transfer state, both FIFOs and the status events; the configuration
 * registers keep their values.
 */
static void k3_i2c_functional_reset(TIK3I2CState *s)
{
    if (s->bb && !s->loopback) {
        i2c_end_transfer(s->bus);
    }
    timer_del(s->timer);
    s->step = STEP_NONE;
    s->pend_start = false;
    s->pend_stop = false;
    s->in_hs = false;
    s->bb = false;
    s->xfer = XFER_NONE;
    s->done = false;
    s->loopback = false;
    fifo8_reset(&s->rx);
    fifo8_reset(&s->tx);
    s->events = 0;
    k3_i2c_tgt_end(s, false);
}

static void k3_i2c_write_con(TIK3I2CState *s, uint16_t v)
{
    uint16_t old = s->con;

    s->con = v & CON_MASK;
    if (!(s->con & CON_EN)) {
        if (old & CON_EN) {
            k3_i2c_functional_reset(s);
        }
        return;
    }
    switch ((s->con >> 12) & 3) {                   /* OPMODE */
    case 1:
        if (!s->hs_capable) {
            k3_i2c_log_once(s, LOGGED_HS, LOG_GUEST_ERROR,
                            "I2C_CON OPMODE 1 (HS): this instance has no HS "
                            "mode (TRM 5.5.19.2/5.5.19.3: MCU_I2C1, "
                            "I2C1-6): run as F/S I2C");
        }
        break;
    case 2:
        k3_i2c_log_once(s, LOGGED_SCCB, LOG_UNIMP,
                        "SCCB mode (I2C_CON OPMODE 2) is not supported on "
                        "the J784S4 (TRM 5.5.19): run as F/S I2C");
        break;
    case 3:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-i2c: I2C_CON OPMODE 3 is "
                      "reserved (TRM Table 12-15)\n");
        break;
    }
    if (!(s->con & CON_MST)) {
        /*
         * Enabled without MST: an idle controller that answers as a
         * target at its own addresses. Linux's i2c-omap writes CON = EN
         * alone at every init (TI Linux 11.02 i2c-omap.c __omap_i2c_init()
         * and omap_i2c_reset()), so this is normal; it is addressed only
         * through a ti-k3-i2c-target linked to it.
         */
        if (!s->port) {
            k3_i2c_log_once(s, LOGGED_TARGET, LOG_UNIMP,
                            "enabled without MST: target mode needs a "
                            "ti-k3-i2c-target on a bus linked to this "
                            "controller; there is none, so it is never "
                            "addressed");
        }
        return;
    }
    if (s->con & CON_STT) {
        k3_i2c_start(s);
    } else if (s->con & CON_STP) {
        if (!s->bb) {
            s->con &= ~CON_STP;                     /* nothing to stop */
        } else if (!s->pend_start && (s->xfer == XFER_NONE || s->done)) {
            s->pend_stop = true;                    /* release a held bus */
            k3_i2c_run(s);
        }
        /* else: the STOP ends the access under way when DCOUNT is reached */
    }
}

static void k3_i2c_write_systest(TIK3I2CState *s, uint16_t v)
{
    uint16_t mask = SYSTEST_RW;

    /* SCL_O and SDA_O are read-only in functional mode (TRM 12.1.3.3.9) */
    if (v & SYSTEST_ST_EN) {
        mask |= SYSTEST_RW_TEST;
    }
    s->systest = v & mask;
    /*
     * HW-VERIFY(i2c): SSB written with ST_EN 0 sets no status bit; TI: 12.1.3.3.9: with ST_EN 1 (system test mode) setting SSB can set the status bits, functional mode not covered; check: write SYSTEST 0x0800, read IRQSTATUS_RAW.
     */
    if (v & SYSTEST_ST_EN) {
        if (v & SYSTEST_SSB) {
            s->events |= ST_SSB_SET;
        }
        switch ((v >> 12) & 3) {
        case 1:
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-i2c: I2C_SYSTEST TMODE 1 "
                          "is reserved (TRM Table 12-21)\n");
            break;
        case 2:
            if (!s->timing) {
                k3_i2c_log_once(s, LOGGED_TMODE2, LOG_UNIMP,
                                "SYSTEST TMODE 2 (SCL clock test): "
                                "bus-timing is off, SCL reads high");
            }
            break;
        }
    }
    if (v & SYSTEST_FREE) {
        k3_i2c_log_once(s, LOGGED_FREE, LOG_UNIMP,
                        "SYSTEST FREE (free running on breakpoint): debug "
                        "suspend is not supported on the J784S4 (TRM "
                        "12.1.3.1.2), stored only");
    }
    if (v & SYSTEST_SCCB_E_O) {
        k3_i2c_log_once(s, LOGGED_SCCB, LOG_UNIMP,
                        "SCCB (SYSTEST SCCB_E_O) is not supported on the "
                        "J784S4 (TRM 5.5.19): stored only");
    }
}

static uint16_t k3_i2c_read_systest(TIK3I2CState *s)
{
    uint16_t v = s->systest;

    if ((v & SYSTEST_ST_EN) && ((v >> 12) & 3) == 3) {
        /*
         * SCL/SDA I/O mode: the lines follow SCL_O and SDA_O (pull-ups,
         * no target holds a line); Linux's and U-Boot's bus recovery
         * drive SCL this way and read the lines back.
         *
         * HW-VERIFY(i2c): in TMODE 3 SCL_I/SDA_I and the four *_FUNC bits read the level driven by SCL_O/SDA_O; TI: Table 12-21 "the SCL and SDA are controlled with the I2C_SYSTEST[3-0] bits", workbook SCL_I/SDA_I "line sense input value", *_FUNC "[functional mode]"; whether the *_FUNC bits follow in test mode is not said; check: on a free bus toggle SCL_O and SDA_O in TMODE 3 and read SYSTEST.
         */
        bool scl_o = v & SYSTEST_SCL_O, sda_o = v & SYSTEST_SDA_O;
        bool scl = scl_o && !(s->line_held & LINE_HELD_SCL);
        bool sda = sda_o && !(s->line_held & LINE_HELD_SDA);

        /*
         * A device holding a line low (input "line-held") wins over
         * SCL_O/SDA_O on the wired-AND line (TRM 12.1.3.2.2.10): the
         * sense bits read 0, the output bits what this controller drives.
         */
        v |= (scl ? SYSTEST_SCL_I | SYSTEST_SCL_I_FUNC : 0) |
             (scl_o ? SYSTEST_SCL_O_FUNC : 0) |
             (sda ? SYSTEST_SDA_I | SYSTEST_SDA_I_FUNC : 0) |
             (sda_o ? SYSTEST_SDA_O_FUNC : 0);
    } else if ((v & SYSTEST_ST_EN) && ((v >> 12) & 3) == 2 && s->timing) {
        /*
         * Test of the SCL line (TRM Table 12-21): "driven with a
         * permanent clock as if controlled with the parameters set in
         * the I2C_PSC, I2C_SCLL, and I2C_SCLH registers": tLOW then tHIGH
         * of Table 12-16, SDA high.
         *
         * HW-VERIFY(i2c): the clock starts low at a multiple of its period of the virtual clock, and SCL_I, SCL_I_FUNC and SCL_O_FUNC all show it; TI: Table 12-21 silent on phase and on which sense bits follow; check: scope SCL with TMODE 2 and read SYSTEST in a loop.
         */
        int64_t ick = muldiv64(s->psc + 1, NANOSECONDS_PER_SECOND,
                               s->sys_clk_hz);
        int64_t low = MAX(1, ((s->scll & 0xff) + 7) * ick);
        int64_t high = MAX(1, ((s->sclh & 0xff) + 5) * ick);
        bool scl = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) % (low + high) >=
                   low;

        v |= (scl ? SYSTEST_SCL_I | (3 << 7) : 0) | (3 << 5);
    } else if (!s->bb) {
        /*
         * functional mode, idle bus: SCL and SDA high (reset 0x1E0).
         *
         * HW-VERIFY(i2c): while this controller holds the bus the four *_FUNC bits read 0 (the lines toggle on hardware); TI: workbook "SCL/SDA line input/output value [functional mode]", no more; TI Linux omap_i2c_wait_for_bb_valid() takes SCL_I_FUNC and SDA_I_FUNC both 1 as a free bus; check: read SYSTEST in a loop during a long transfer.
         */
        v |= SYSTEST_RESET;
        if (s->line_held & LINE_HELD_SCL) {
            v &= ~SYSTEST_SCL_I_FUNC;
        }
        if (s->line_held & LINE_HELD_SDA) {
            v &= ~SYSTEST_SDA_I_FUNC;
        }
    }
    return v;
}

/*
 * HW-VERIFY(i2c): RXFIFO_CLR and TXFIFO_CLR read 0 (self-clearing); TI: workbook I2C_BUF bits 14 and 6 "R/W, 0h, Receive/Transmit FIFO clear", silent on the read-back; TI Linux sets them and never clears them; check: write BUF 0x4040, read it back.
 *
 * HW-VERIFY(i2c): a threshold above the FIFO depth acts as the depth; TI: 12.1.3.3.7.1 gives RXTRSH/TXTRSH + 1 with no bound for a 32-byte FIFO and 6-bit fields; check: RXTRSH 63, a 40-byte read, see whether RRDY comes at 32 bytes.
 */
static void k3_i2c_write_buf(TIK3I2CState *s, uint16_t v)
{
    if (v & BUF_RXFIFO_CLR) {
        fifo8_reset(&s->rx);
    }
    if (v & BUF_TXFIFO_CLR) {
        fifo8_reset(&s->tx);
    }
    s->buf = v & BUF_MASK;
    if (v & (BUF_RDMA_EN | BUF_XDMA_EN)) {
        k3_i2c_log_once(s, LOGGED_DMA, LOG_UNIMP,
                        "DMA mode (I2C_BUF RDMA_EN/XDMA_EN) is not "
                        "supported on the J784S4 (TRM 12.1.3.1.2): no DMA "
                        "request");
    }
    if (((v >> 8) & 0x3f) + 1u > s->fifo_depth ||
        (v & 0x3f) + 1u > s->fifo_depth) {
        k3_i2c_log_once(s, LOGGED_THR, LOG_GUEST_ERROR,
                        "I2C_BUF threshold above the FIFO depth: the FIFO "
                        "depth is used");
    }
    k3_i2c_run(s);
    if (s->tgt != TGT_NONE) {
        k3_i2c_tgt_kick(s);
    }
}

static uint16_t k3_i2c_bufstat(TIK3I2CState *s)
{
    unsigned depth_code = ctz32(s->fifo_depth / 8);

    return (depth_code << 14) |
           (MIN(fifo8_num_used(&s->rx), 63u) << 8) |
           MIN(k3_i2c_to_write(s), 63u);
}

static uint16_t k3_i2c_reg_read(TIK3I2CState *s, hwaddr reg)
{
    uint16_t v;

    switch (reg) {
    case R_REVNB_LO:
        return s->revnb_lo;
    case R_REVNB_HI:
        return s->revnb_hi;
    case R_SYSC:
        return s->sysc;
    case R_EOI:
        return 0;
    case R_IRQSTATUS_RAW:
    case R_STAT:
        return k3_i2c_raw(s);
    case R_IRQSTATUS:
        /*
         * BB has no enable: it is reported here too.
         *
         * HW-VERIFY(i2c): IRQSTATUS bit 12 reads the bus-busy state unmasked; TI: workbook IRQSTATUS BB "Bus busy enabled status", R, and Table 12-20 has no BB enable; TI Linux 11.02.18 i2c-omap.c omap_i2c_wait_for_bb() polls BB in IRQSTATUS (OMAP_I2C_STAT_REG); check: during a transfer read IRQSTATUS with IRQENABLE 0.
         */
        return ((s->events | s->cond) & s->ie) |
               (k3_i2c_bus_busy(s) ? ST_BB : 0);
    case R_IRQENABLE_SET:
    case R_IRQENABLE_CLR:
    case R_IE:
        return s->ie;
    case R_WE:
        return s->we;
    case R_DMARXENABLE_SET:
    case R_DMARXENABLE_CLR:
        return s->dmarx_en;
    case R_DMATXENABLE_SET:
    case R_DMATXENABLE_CLR:
        return s->dmatx_en;
    case R_DMARXWAKE_EN:
        return s->dmarxwake;
    case R_DMATXWAKE_EN:
        return s->dmatxwake;
    case R_SYSS:
        /*
         * RDONE: set only once I2C_EN is 1 (TRM 12.1.3.3.3).
         *
         * HW-VERIFY(i2c): RDONE reads 0 again whenever I2C_EN is 0, also with no soft reset since; TI: 12.1.3.3.3 note "asserted only after the module is enabled", silent on I2C_EN cleared later; check: set I2C_EN, see RDONE 1, clear I2C_EN, read SYSS.
         */
        return !!(s->con & CON_EN);
    case R_BUF:
        return s->buf;
    case R_CNT:
        return s->cnt;
    case R_DATA:
        if (fifo8_is_empty(&s->rx)) {
            s->events |= ST_AERR;               /* read of an empty FIFO */
            v = 0;
        } else {
            v = fifo8_pop(&s->rx);
        }
        k3_i2c_run(s);
        k3_i2c_update(s);
        if (s->tgt == TGT_RX) {
            k3_i2c_tgt_kick(s);             /* SCL released: room again */
        }
        return v;
    case R_CON:
        return s->con;
    case R_OA:
        return s->oa[0];
    case R_OA1:
    case R_OA2:
    case R_OA3:
        return s->oa[(reg - R_OA1) / 4 + 1];
    case R_SA:
        return s->sa;
    case R_PSC:
        return s->psc;
    case R_SCLL:
        return s->scll;
    case R_SCLH:
        return s->sclh;
    case R_SYSTEST:
        return k3_i2c_read_systest(s);
    case R_BUFSTAT:
        return k3_i2c_bufstat(s);
    case R_ACTOA:
        return s->actoa;
    case R_SBLOCK:
        return s->sblock;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-i2c: read of reserved offset "
                      "0x%02" HWADDR_PRIx "\n", reg);
        return 0;
    }
}

static void k3_i2c_reset(DeviceState *dev);

/*
 * A register write: @v holds the written bits in place, @wmask which bits
 * the access covers (plain registers merge, action registers act on them).
 */
static void k3_i2c_reg_write(TIK3I2CState *s, hwaddr reg, uint16_t v,
                             uint16_t wmask)
{
    uint16_t cur;

#define MERGE(old) (((old) & ~wmask) | (v & wmask))
    switch (reg) {
    case R_REVNB_LO:
    case R_REVNB_HI:
    case R_SYSS:
    case R_BUFSTAT:
    case R_ACTOA:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-i2c: write to read-only "
                      "offset 0x%02" HWADDR_PRIx "\n", reg);
        return;
    case R_SYSC:
        if (v & wmask & SYSC_SRST) {
            /* the module only, not the targets on its bus */
            k3_i2c_reset(DEVICE(s));            /* SYSC back to 1 too */
            return;
        }
        s->sysc = MERGE(s->sysc) & SYSC_MASK;
        if ((s->sysc & SYSC_CLKACTIVITY) ||
            ((s->sysc & SYSC_ENAWAKEUP) && !s->wakeup_capable)) {
            k3_i2c_log_pm(s);
        }
        k3_i2c_update(s);
        return;
    case R_EOI:
        if (v & wmask & 1) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-i2c: I2C_EOI line 1: "
                          "the module has one interrupt line, 0\n");
        }
        break;                                  /* re-evaluate the line */
    case R_IRQSTATUS_RAW:
    case R_IRQSTATUS:
    case R_STAT:
        s->events &= ~(v & wmask & IRQ_MASK);
        break;
    case R_IRQENABLE_SET:
        s->ie |= v & wmask & IRQ_MASK;
        break;
    case R_IRQENABLE_CLR:
        s->ie &= ~(v & wmask & IRQ_MASK);
        break;
    case R_IE:
        s->ie = MERGE(s->ie) & IRQ_MASK;
        break;
    case R_WE:
        s->we = MERGE(s->we) & WAKE_MASK;
        if (s->we && !s->wakeup_capable) {
            k3_i2c_log_pm(s);
        }
        k3_i2c_update(s);
        return;
    case R_DMARXWAKE_EN:
        s->dmarxwake = MERGE(s->dmarxwake) & WAKE_MASK;
        if (s->dmarxwake) {
            k3_i2c_log_pm(s);
        }
        return;
    case R_DMATXWAKE_EN:
        s->dmatxwake = MERGE(s->dmatxwake) & WAKE_MASK;
        if (s->dmatxwake) {
            k3_i2c_log_pm(s);
        }
        return;
    case R_DMARXENABLE_SET:
    case R_DMATXENABLE_SET:
        if (v & wmask & 1) {
            *(reg == R_DMARXENABLE_SET ? &s->dmarx_en : &s->dmatx_en) = 1;
            k3_i2c_log_once(s, LOGGED_DMA, LOG_UNIMP,
                            "DMA mode (I2C_DMARX/TXENABLE_SET) is not "
                            "supported on the J784S4 (TRM 12.1.3.1.2): no "
                            "DMA request");
        }
        return;
    case R_DMARXENABLE_CLR:
    case R_DMATXENABLE_CLR:
        if (v & wmask & 1) {
            *(reg == R_DMARXENABLE_CLR ? &s->dmarx_en : &s->dmatx_en) = 0;
        }
        return;
    case R_BUF:
        k3_i2c_write_buf(s, MERGE(s->buf));
        break;
    case R_CNT:
        s->cnt = MERGE(s->cnt);
        break;
    case R_DATA:
        if (!(wmask & 0xff)) {
            return;                             /* bits 15:8 reserved */
        }
        /*
         * HW-VERIFY(i2c): a DATA write beyond what the access still needs (past DCOUNT) into a TX FIFO with room is stored and raises nothing; AERR only for a write to a full TX FIFO; TI: 12.1.3.3.7.3: draining keeps the host from making more FIFO accesses than the transfer needs, "otherwise" an access error, against 12.1.3.4.1.1.1.6 and the workbook's AERR: a write to a full TX FIFO; check: a 2-byte write with STP, after ARDY a third DATA write, read IRQSTATUS_RAW bit 7 and BUFSTAT.
         */
        if (fifo8_is_full(&s->tx)) {
            s->events |= ST_AERR;               /* write to a full FIFO */
        } else {
            fifo8_push(&s->tx, v & 0xff);
            k3_i2c_run(s);
            if (s->tgt == TGT_TX) {
                k3_i2c_tgt_kick(s);         /* SCL released: a byte to send */
            }
        }
        break;
    case R_CON:
        k3_i2c_write_con(s, MERGE(s->con));
        break;
    case R_OA:
        s->oa[0] = MERGE(s->oa[0]) & OA_MASK;
        return;
    case R_OA1:
    case R_OA2:
    case R_OA3:
        cur = s->oa[(reg - R_OA1) / 4 + 1];
        s->oa[(reg - R_OA1) / 4 + 1] = MERGE(cur) & ADDR_MASK;
        return;
    case R_SA:
        s->sa = MERGE(s->sa) & ADDR_MASK;
        return;
    case R_PSC:
        s->psc = MERGE(s->psc) & 0xff;
        if (s->psc) {
            k3_i2c_log_timing(s);
        }
        return;
    case R_SCLL:
    case R_SCLH:
        if (s->con & CON_EN) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-i2c: I2C_SCLL/SCLH "
                          "changed while I2C_EN is 1 (TRM 12.1.3.3.2.1: "
                          "unpredictable)\n");
        }
        if (reg == R_SCLL) {
            s->scll = MERGE(s->scll);
        } else {
            s->sclh = MERGE(s->sclh);
        }
        if (s->scll || s->sclh) {
            k3_i2c_log_timing(s);
        }
        return;
    case R_SYSTEST:
        k3_i2c_write_systest(s, MERGE(k3_i2c_read_systest(s)));
        break;
    case R_SBLOCK:
        s->sblock = MERGE(s->sblock) & 0xf;
        if (s->tgt_block && !(s->sblock & s->actoa)) {
            s->tgt_block = false;           /* the I2C clock released */
            k3_i2c_tgt_kick(s);
        }
        return;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-i2c: write to reserved "
                      "offset 0x%02" HWADDR_PRIx "\n", reg);
        return;
    }
#undef MERGE
    k3_i2c_update(s);
}

/*
 * HW-VERIFY(i2c): 8- and 32-bit accesses act on the bytes they cover and bits 31:16 read 0; TI: workbook "Length 32", fields to bit 15, silent on narrower or wider accesses; TI Linux and U-Boot use 16-bit accesses, TI's SBL and PDK drivers 32-bit ones (j784s4's run of them, F2, 2026-11-29); check: readl/readb of REVNB_LO and a writeb to SCLL byte 1 on a board.
 *
 * HW-VERIFY(i2c): a 32-bit access to I2C_DATA moves one byte (bits 7:0), as a 16-bit one does, and reads bits 31:8 as 0; TI: sheet 131 I2C_DATA 7:0 DATA "Transmit/Receive data FIFO endpoint", 15:8 and 31:16 reserved, TRM 12.1.3.1 "8-bit-wide data access", silent on what a wider access moves; check: during a 4-byte write store I2C_DATA once with a 32-bit write and read BUFSTAT.TXSTAT (3 to go), and read a byte back with a 32-bit load.
 *
 * The registers are 32 bits wide with bits 31:16 reserved (sheet 131);
 * Linux and U-Boot use 16-bit accesses, TI's SBL and PDK drivers 32-bit
 * ones (QEMU's OMAP I2C refused those: j784s4's F2). A byte access to
 * bits 15:8 of I2C_DATA neither pops nor pushes.
 */
static uint64_t k3_i2c_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3I2CState *s = opaque;
    hwaddr reg = addr & ~3;
    unsigned shift = (addr & 3) * 8;

    uint64_t v;

    if (shift >= 16 || (reg == R_DATA && shift)) {
        return 0;
    }
    v = (k3_i2c_reg_read(s, reg) >> shift) & MAKE_64BIT_MASK(0, size * 8);
    trace_ti_k3_i2c_read(k3_i2c_name(s), addr, size, v);
    return v;
}

static void k3_i2c_write(void *opaque, hwaddr addr, uint64_t value,
                         unsigned size)
{
    TIK3I2CState *s = opaque;
    hwaddr reg = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    uint16_t wmask = (MAKE_64BIT_MASK(0, size * 8) << shift) & 0xffff;

    trace_ti_k3_i2c_write(k3_i2c_name(s), addr, size, value);
    if (!wmask) {
        return;                                 /* bits 31:16 reserved */
    }
    k3_i2c_reg_write(s, reg, (value << shift) & 0xffff, wmask);
}

static const MemoryRegionOps k3_i2c_ops = {
    .read = k3_i2c_read,
    .write = k3_i2c_write,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void k3_i2c_reset(DeviceState *dev)
{
    TIK3I2CState *s = TI_K3_I2C(dev);

    if (s->bb && !s->loopback) {
        i2c_end_transfer(s->bus);
    }
    s->sysc = SYSC_RESET;
    s->events = 0;
    s->ie = 0;
    s->we = 0;
    s->dmarxwake = 0;
    s->dmatxwake = 0;
    s->dmarx_en = 0;
    s->dmatx_en = 0;
    s->buf = 0;
    s->cnt = 0;
    s->con = 0;
    memset(s->oa, 0, sizeof(s->oa));
    s->sa = SA_RESET;
    s->psc = 0;
    s->scll = 0;
    s->sclh = 0;
    s->systest = 0;
    s->sblock = 0;
    fifo8_reset(&s->rx);
    fifo8_reset(&s->tx);
    timer_del(s->timer);
    s->step = STEP_NONE;
    s->pend_start = false;
    s->pend_stop = false;
    s->in_hs = false;
    s->xfer = XFER_NONE;
    s->bb = false;
    s->done = false;
    s->loopback = false;
    s->cur_addr = 0;
    k3_i2c_tgt_end(s, false);
    /* the request is an input: kept; acknowledged again as IDLEMODE says */
    if (s->cs_ack) {
        s->cs_ack = false;
        qemu_set_irq(s->clkstop_ack, 0);
    }
    k3_i2c_update(s);
}

/*
 * Input "arbitration": 1 while another controller transmits on the bus
 * (from its START to its STOP); see k3_i2c_arb_check(). It falls at that
 * controller's STOP: the bus is free (BF) unless this controller holds it.
 *
 * HW-VERIFY(i2c): BF is set at the STOP of another controller's transfer that this controller only saw (lost arbitration or idle); TI: Table 12-20 BF "Bus free", workbook IRQSTATUS_RAW BF, silent on whose STOP; check: on a bus with two controllers, read BF of the idle one after the other's transfer with STP.
 */
static void k3_i2c_arb_in(void *opaque, int n, int level)
{
    TIK3I2CState *s = opaque;
    bool was = s->arb_in;

    s->arb_in = level != 0;
    if (!was && s->arb_in && s->cs_ack) {
        s->events |= ST_STC;            /* its START, the clock stopped */
    }
    if (was && !s->arb_in && !s->bb && s->tgt == TGT_NONE) {
        s->events |= ST_BF;
    }
    k3_i2c_update(s);
}

/*
 * Input "line-held" (n 0: SCL, n 1: SDA): 1 while a device on the bus
 * holds that line low, the stuck bus of TRM 12.1.3.2.2.10's note. The
 * software's bus clear (nine SCL pulses through SYSTEST TMODE 3, then
 * reading SDA back) sees it in SYSTEST; the device releases the line by
 * the input falling.
 *
 * HW-VERIFY(i2c): a held line is shown only in the SYSTEST sense bits (SCL_I/SDA_I in TMODE 3, SCL_I_FUNC/SDA_I_FUNC in functional mode on an idle bus); BB, BF and a transfer started on a held bus are not changed; TI: 12.1.3.2.2.10 note gives the nine clock pulses and the hardware reset, silent on the controller's status while a line is stuck; check: hold SDA low with a resistor to ground, read SYSTEST and IRQSTATUS_RAW, then start a transfer.
 */
static void k3_i2c_line_held_in(void *opaque, int n, int level)
{
    TIK3I2CState *s = opaque;
    uint8_t bit = n ? LINE_HELD_SDA : LINE_HELD_SCL;

    if (level) {
        s->line_held |= bit;
    } else {
        s->line_held &= ~bit;
    }
}

static void k3_i2c_init(Object *obj)
{
    TIK3I2CState *s = TI_K3_I2C(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &k3_i2c_ops, s, TYPE_TI_K3_I2C,
                          TI_K3_I2C_REG_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    qdev_init_gpio_in_named(DEVICE(obj), k3_i2c_clkstop_req_in,
                            "clkstop-req", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->clkstop_ack, "clkstop-ack", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->clkstop_wakeup,
                             "clkstop-wakeup", 1);
    s->bus = i2c_init_bus(DEVICE(obj), NULL);
    qdev_init_gpio_in_named(DEVICE(obj), k3_i2c_arb_in, "arbitration", 1);
    qdev_init_gpio_in_named(DEVICE(obj), k3_i2c_line_held_in, "line-held",
                            2);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, k3_i2c_timer, s);
    s->trace_irq = -1;
}

static void k3_i2c_finalize(Object *obj)
{
    timer_free(TI_K3_I2C(obj)->timer);
}

static void k3_i2c_realize(DeviceState *dev, Error **errp)
{
    TIK3I2CState *s = TI_K3_I2C(dev);

    if (s->fifo_depth != 8 && s->fifo_depth != 16 && s->fifo_depth != 32 &&
        s->fifo_depth != 64) {
        error_setg(errp, "ti-k3-i2c: fifo-depth %u: 8, 16, 32 or 64",
                   s->fifo_depth);
        return;
    }
    if (!s->sys_clk_hz) {
        error_setg(errp, "ti-k3-i2c: sys-clk-hz must not be 0");
        return;
    }
    s->timing = s->bus_timing != ON_OFF_AUTO_OFF;
    fifo8_create(&s->rx, s->fifo_depth);
    fifo8_create(&s->tx, s->fifo_depth);
}

static void k3_i2c_unrealize(DeviceState *dev)
{
    TIK3I2CState *s = TI_K3_I2C(dev);

    fifo8_destroy(&s->rx);
    fifo8_destroy(&s->tx);
    g_clear_pointer(&s->trace_name, g_free);
}

/*
 * Defaults: the J784S4's, sheet 131: REVNB_LO 0x080C, REVNB_HI 0x5040
 * (scheme 1: Linux's i2c-omap takes the OMAP4 register map; rev
 * 0x5040080C is above OMAP_I2C_REV_ON_4430_PLUS, no errata), BUFSTAT
 * FIFODEPTH 2: 32-byte FIFOs (TRM 12.1.3.3.7).
 */
static const Property k3_i2c_properties[] = {
    DEFINE_PROP_UINT16("revnb-lo", TIK3I2CState, revnb_lo, 0x080c),
    DEFINE_PROP_UINT16("revnb-hi", TIK3I2CState, revnb_hi, 0x5040),
    DEFINE_PROP_UINT32("fifo-depth", TIK3I2CState, fifo_depth, 32),
    /* HS (3.4 Mbit/s) mode: I2C0, MCU_I2C0 and WKUP_I2C0 (TRM 5.5.19) */
    DEFINE_PROP_BOOL("hs-capable", TIK3I2CState, hs_capable, true),
    /* the CLKSTOP_WAKEUP output is connected (TRM 5.5.19: WKUP_I2C0) */
    DEFINE_PROP_BOOL("clkstop-wakeup", TIK3I2CState, wakeup_capable, false),
    /* I2Ci_SYS_CLK, the functional clock: 96 MHz (TRM Table 12-17) */
    DEFINE_PROP_UINT32("sys-clk-hz", TIK3I2CState, sys_clk_hz, 96000000),
    /* transfers take bus time (Table 12-16); auto is on */
    DEFINE_PROP_ON_OFF_AUTO("bus-timing", TIK3I2CState, bus_timing,
                            ON_OFF_AUTO_AUTO),
};

static int k3_i2c_post_load(void *opaque, int version_id)
{
    TIK3I2CState *s = opaque;

    if (s->xfer > XFER_RX || s->step > STEP_STOP || s->tgt > TGT_ADDR10 ||
        (s->step != STEP_NONE) != timer_pending(s->timer)) {
        return -EINVAL;
    }
    k3_i2c_update_cond(s);                  /* the GIC keeps the line */
    return 0;
}

static const VMStateDescription vmstate_k3_i2c = {
    .name = TYPE_TI_K3_I2C,
    .version_id = 7,    /* 7: the held lines */
    .minimum_version_id = 3,
    .post_load = k3_i2c_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(sysc, TIK3I2CState),
        VMSTATE_UINT16(events, TIK3I2CState),
        VMSTATE_UINT16(ie, TIK3I2CState),
        VMSTATE_UINT16(we, TIK3I2CState),
        VMSTATE_UINT16(dmarxwake, TIK3I2CState),
        VMSTATE_UINT16(dmatxwake, TIK3I2CState),
        VMSTATE_UINT8(dmarx_en, TIK3I2CState),
        VMSTATE_UINT8(dmatx_en, TIK3I2CState),
        VMSTATE_UINT16(buf, TIK3I2CState),
        VMSTATE_UINT16(cnt, TIK3I2CState),
        VMSTATE_UINT16(con, TIK3I2CState),
        VMSTATE_UINT16_ARRAY(oa, TIK3I2CState, 4),
        VMSTATE_UINT16(sa, TIK3I2CState),
        VMSTATE_UINT16(psc, TIK3I2CState),
        VMSTATE_UINT16(scll, TIK3I2CState),
        VMSTATE_UINT16(sclh, TIK3I2CState),
        VMSTATE_UINT16(systest, TIK3I2CState),
        VMSTATE_UINT16(sblock, TIK3I2CState),
        VMSTATE_FIFO8(rx, TIK3I2CState),
        VMSTATE_FIFO8(tx, TIK3I2CState),
        VMSTATE_UINT8(xfer, TIK3I2CState),
        VMSTATE_BOOL(bb, TIK3I2CState),
        VMSTATE_BOOL(done, TIK3I2CState),
        VMSTATE_BOOL(pend_start, TIK3I2CState),
        VMSTATE_BOOL(pend_stop, TIK3I2CState),
        VMSTATE_BOOL(in_hs, TIK3I2CState),
        VMSTATE_UINT8(step, TIK3I2CState),
        VMSTATE_TIMER_PTR(timer, TIK3I2CState),
        VMSTATE_BOOL(loopback, TIK3I2CState),
        VMSTATE_UINT8(cur_addr, TIK3I2CState),
        VMSTATE_UINT8(tgt, TIK3I2CState),
        VMSTATE_UINT8(actoa, TIK3I2CState),
        VMSTATE_BOOL(tgt_block, TIK3I2CState),
        VMSTATE_BOOL_V(arb_in, TIK3I2CState, 4),
        VMSTATE_BOOL_V(cs_req, TIK3I2CState, 5),
        VMSTATE_BOOL_V(cs_ack, TIK3I2CState, 5),
        VMSTATE_UINT8_V(tgt_cand10, TIK3I2CState, 6),
        VMSTATE_BOOL_V(tgt_ten, TIK3I2CState, 6),
        VMSTATE_UINT8_V(line_held, TIK3I2CState, 7),
        VMSTATE_END_OF_LIST()
    },
};

static void k3_i2c_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "TI K3 (J784S4) I2C controller";
    dc->realize = k3_i2c_realize;
    dc->unrealize = k3_i2c_unrealize;
    dc->vmsd = &vmstate_k3_i2c;
    device_class_set_props(dc, k3_i2c_properties);
    device_class_set_legacy_reset(dc, k3_i2c_reset);
}

static const TypeInfo k3_i2c_info = {
    .name = TYPE_TI_K3_I2C,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3I2CState),
    .instance_init = k3_i2c_init,
    .instance_finalize = k3_i2c_finalize,
    .class_init = k3_i2c_class_init,
};

/*
 * The target port: an I2C device for the controller's target side on
 * another bus. One per controller, not on the controller's own bus.
 */
static void k3_i2c_target_realize(DeviceState *dev, Error **errp)
{
    TIK3I2CTargetState *t = TI_K3_I2C_TARGET(dev);
    BusState *bus = qdev_get_parent_bus(dev);

    if (!t->ctrl) {
        error_setg(errp, "ti-k3-i2c-target: property 'controller' (a "
                   "ti-k3-i2c) is required");
        return;
    }
    if (bus == BUS(t->ctrl->bus)) {
        error_setg(errp, "ti-k3-i2c-target: a controller cannot be a "
                   "target on its own bus");
        return;
    }
    if (t->ctrl->port) {
        error_setg(errp, "ti-k3-i2c-target: the controller has a target "
                   "port already");
        return;
    }
    t->ctrl->port = I2C_SLAVE(dev);
}

static void k3_i2c_target_unrealize(DeviceState *dev)
{
    TIK3I2CTargetState *t = TI_K3_I2C_TARGET(dev);

    if (t->ctrl && t->ctrl->port == I2C_SLAVE(dev)) {
        t->ctrl->port = NULL;
    }
}

static const Property k3_i2c_target_properties[] = {
    DEFINE_PROP_LINK("controller", TIK3I2CTargetState, ctrl, TYPE_TI_K3_I2C,
                     TIK3I2CState *),
};

static void k3_i2c_target_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *sc = I2C_SLAVE_CLASS(klass);

    dc->desc = "TI K3 (J784S4) I2C controller, its target side on a bus";
    dc->realize = k3_i2c_target_realize;
    dc->unrealize = k3_i2c_target_unrealize;
    device_class_set_props(dc, k3_i2c_target_properties);
    sc->match_and_add = k3_i2c_target_match;
    sc->event = k3_i2c_target_event;
    sc->send = k3_i2c_target_send;
    sc->recv = k3_i2c_target_recv;
}

static const TypeInfo k3_i2c_target_info = {
    .name = TYPE_TI_K3_I2C_TARGET,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(TIK3I2CTargetState),
    .class_init = k3_i2c_target_class_init,
};

static void k3_i2c_register_types(void)
{
    type_register_static(&k3_i2c_info);
    type_register_static(&k3_i2c_target_info);
}

type_init(k3_i2c_register_types)

I2CBus *ti_k3_i2c_bus(DeviceState *dev)
{
    return TI_K3_I2C(dev)->bus;
}

/* The module reset (mod_g_rst_n): the controller, not its bus's targets */
void ti_k3_i2c_module_reset(DeviceState *dev)
{
    k3_i2c_reset(dev);
}
