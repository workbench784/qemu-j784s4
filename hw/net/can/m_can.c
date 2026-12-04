/*
 * Bosch M_CAN (CAN FD) controller core
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Register map, fields and reset values: TI's J784S4 register workbook
 *   J784S4_Registers_Public_20250808.xlsx, sheet 156 ("155_MCAN0", the
 *   MCAN_CORE_* rows): CREL 0x32380608 (M_CAN 3.2.3, 2018-06-08), ENDN
 *   0x87654321, DBTP 0xA33, CCCR 0x1, NBTP 0x06000A03, TOCC 0xFFFF0000,
 *   TOCV 0xFFFF, PSR 0x707, XIDAM 0x1FFFFFFF, all else 0.
 * - Behaviour: TI TRM SPRUJ52E section 12.4.4 (MCAN), which carries
 *   Bosch's M_CAN user's manual in TI's words: the INIT/CCE write
 *   protection and the registers CCE resets (12.4.4.3.3.1), acceptance
 *   filtering, RX FIFOs (blocking/overwrite), dedicated RX buffers locked
 *   while NDAT is set, TX buffers/FIFO/queue, TX event FIFO, loopback.
 * - What software expects: TI Linux 11.02.18 drivers/net/can/m_can/m_can.c
 *   (CREL decoded as version 32; NISO written and read back in config mode;
 *   CCCR read back at once after a write; TX FIFO + TX event FIFO, RX FIFO0).
 *
 * Model
 * -----
 * Two MMIO regions: registers (M_CAN_REG_SIZE) and the message RAM, a
 * uint32_t array in the device state (migrated with it), 8/16/32-bit
 * access. Two interrupt lines: IR & IE, steered by ILS, gated by ILE.
 * A can-bus client (link property "canbus"); QEMU's can-bus is instant
 * and synchronous, so with timing=instant a transmission completes
 * inside the TXBAR write: TXBRP clears, TXBTO and IR.TC set, the
 * TX event element is written, every other controller on the bus has the
 * frame in its RX FIFO before the write returns; a guest sending as fast
 * as its CPU allows can overrun a receiver no real bus would.
 * timing=bitrate (the default; instant lost 2912 of 10008 frames of a
 * Linux cangen flood, bitrate with -icount none) paces the
 * transmitter: a frame still goes out and
 * completes at once, then the bus is busy for the frame's duration on
 * QEMU_CLOCK_VIRTUAL and the next pending frame waits for it (a timer).
 * Duration (guess, an approximation): classic 47 bits (67 extended) +
 * 8 per data byte at the nominal bit time (NBTP); FD 30 bits (49
 * extended) + 13 trailing bits at the nominal rate, and 8 per byte + 26
 * (DLC, ESI, CRC 17/21 and its stuff count) at the data rate (DBTP) with
 * BRS, else nominal; plus a stuff bit per 8 bits of the stuffed part.
 *
 * Functions (every field of workbook
 * sheet 155; docs/j784s4/blocks/mcan/registers.md has the table)
 * ---------------------------------------------------------------------
 * - Fault confinement: TEC/REC as ISO 11898-1 counts them for the errors
 *   the model can have (ACK errors, when nobody acknowledges: TEC + 8, not
 *   past 128 for an error passive sender; an FD frame at a classic node:
 *   REC + 1, LEC form error); success: TEC - 1, REC - 1; error warning,
 *   passive, bus-off from the counters; the Bus_Off recovery once INIT is
 *   cleared: 129 x 11 nominal bit times, PSR.LEC 5h after each 11
 *   (m_can_boff_timer()); ECR.CEL counts, IR.ELO on its
 *   overflow; ASM freezes the counters. PSR.LEC/DLEC 0 after a good
 *   frame, 7 after a read; RFDF, RBRS, RESI from received FD frames; ACT
 *   idle / receiver / transmitter from the bus times (timing=bitrate).
 * - Timestamp (TSS = 1: TCP + 1 nominal bit times, in FD operation too,
 *   IR.TSW at the wrap; TSS = 2: the wrapper's counter, m_can_tsc()) and the timeout counter (TOCC/TOCV: continuous
 *   or one of the three FIFOs, IR.TOO; TRM 12.4.4.3.5).
 * - Transmit pause (CCCR.TXP: 2 bit times after a frame sent, in the
 *   bitrate pacing), DAR (Tx event ET = 10), clock stop (CSR: INIT and CSA
 *   once the pending requests are done and the bus is idle; the clock stop
 *   request input "clkstop-req": CSR reads 1, INIT and the "clkstop-ack"
 *   output instead of CSA, INIT held while acknowledged; debug "suspend":
 *   no auto-clear on read; "rx-dominant" pulses for a wakeup detector),
 *   TDC (PSR.TDCV
 *   = max(TDCO, TDCF): no transceiver delay), filter event and TX DMA
 *   pulses (GPIO outputs "fe", "tx-dma"), IR.ARA on a reserved register,
 *   IR.MRAF on a message RAM section past the RAM (a Tx buffer element
 *   that does not fit also sets CCCR.ASM: m_can_tx_ram_fail()), IR.BEU
 *   from the ECC
 *   wrapper on the core's read of the message RAM (m_can_ram_ecc_error();
 *   the RAM is a RAM region that the wrapper's aggregator traps while an
 *   injection is armed, the core reading it through an address space).
 *
 * Limits (not modelled)
 * ---------------------
 * - Arbitration only between M_CAN nodes with timing=bitrate that start a
 *   frame at the same virtual time (the bus idle again after a frame, or
 *   requests written while it was busy): the lowest arbitration field
 *   (m_can_arb_field(): standard before extended of the same base ID)
 *   goes first, the others wait for its end (can_bus_arbitration_lost(),
 *   m_can_arb_ready()); a data frame before a remote frame of the same ID.
 *   Two nodes with the same arbitration field start together
 *   (m_can_tie_start()): equal frames go out once, both sent; at the first
 *   differing bit the recessive sender reads a bit error, and its active
 *   error flag destroys the frame for both (TEC + 8 each, both retry),
 *   while its passive error flag lets the other frame go on. Receivers'
 *   REC and LEC are not moved by those error frames; three or more
 *   senders of one field are resolved two at a time.
 * - A receiver whose nominal bit time differs by more than 1 % from an
 *   M_CAN sender's (both timing=bitrate) reads a stuff error, and its
 *   active error flag destroys the frame (m_can_rate_differs()). Likewise
 *   for the data bit time (DBTP) of an FD frame with BRS at an FD receiver:
 *   DLEC = stuff error and IR.PED there, DLEC = Bit1Error and IR.PED at the
 *   sender whose frame an active receiver destroys
 *   (m_can_data_rate_differs()).
 * - No bit timing, bus errors other than the above; no error
 *   frames on QEMU's can-bus (a classic node's error frame for an FD frame
 *   does not reach the sender). Unless force-ack=on, a frame nobody
 *   acknowledged (no other active controller on the bus) is retried by
 *   itself one frame time later (the automatic retransmission;
 *   m_can_frame_ns() at the bit rate, also with timing=instant) until a
 *   receiver acks it or the host cancels it (TXBCR) or sets INIT; with DAR
 *   it is dropped with TXBCF. m_can_set_error_state() is the hook for
 *   injected errors (the can-bus set_error_state callback, which a host
 *   bridge such as can-host-chardev calls); a change of state is told
 *   to the other bus clients (error_state_changed).
 * - Physical-layer settings with no effect on an ideal, frame-level bus:
 *   NBTP/DBTP SJW, CCCR.EFBI (edge filtering), CCCR.PXHD (no frame can
 *   carry a recessive res bit, so PSR.PXE is never set); CCCR.NISO and
 *   TEST.TX = 1 (sample point signal on the TX pin) are stored and logged
 *   under -d unimp. RWD: the RAM answers at once (WDV = WDC, no IR.WDI).
 * - TEST.TX = 2 / 3 (constant dominant / recessive TX pin): no frame of
 *   this node reaches the bus (m_can_tx_pin_forced()). Not modelled: a
 *   node with its pin held recessive still acknowledges the frames it
 *   receives and still answers an FD frame as a classic node.
 * - Debug on CAN (SFID2/EFID2[10:9] != 0, RXF1S.DMS): not supported on the
 *   J784S4 (TRM 12.4.4.1.2, 12.4.4.3.7.4): rejected, logged.
 * - External loopback (TEST.LBCK without MON): TI lists "External (IO)
 *   Loopback mode" as not supported (TRM 12.4.4.1.2); the model does as
 *   Bosch's manual: the frame is received and also sent on the bus.
 * - Bus Monitoring Mode (MON without loopback): TXBRP is held in reset,
 *   TXBAR writes are dropped (TI TRM SPRUJ52E 12.4.4.3.3.6: "In Bus
 *   Monitoring Mode the MCAN_TXBRP register is held in reset state").
 *   Internal loopback (MON with TEST.LBCK) still transmits.
 * - Restricted operation (ASM) without loopback: TX requests stay pending
 *   (guess: the TRM, 12.4.4.3.3.5, says only that the node does not send
 *   data frames).
 * - A controller receives only while INIT = 0 and CCE = 0.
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
#include "hw/net/can/m_can.h"
#include "trace.h"

/* Register word indices */
enum {
    R_CREL = 0x00 / 4, R_ENDN = 0x04 / 4, R_CUST = 0x08 / 4,
    R_DBTP = 0x0c / 4, R_TEST = 0x10 / 4, R_RWD = 0x14 / 4,
    R_CCCR = 0x18 / 4, R_NBTP = 0x1c / 4, R_TSCC = 0x20 / 4,
    R_TSCV = 0x24 / 4, R_TOCC = 0x28 / 4, R_TOCV = 0x2c / 4,
    R_ECR = 0x40 / 4, R_PSR = 0x44 / 4, R_TDCR = 0x48 / 4,
    R_IR = 0x50 / 4, R_IE = 0x54 / 4, R_ILS = 0x58 / 4, R_ILE = 0x5c / 4,
    R_GFC = 0x80 / 4, R_SIDFC = 0x84 / 4, R_XIDFC = 0x88 / 4,
    R_XIDAM = 0x90 / 4, R_HPMS = 0x94 / 4, R_NDAT1 = 0x98 / 4,
    R_NDAT2 = 0x9c / 4, R_RXF0C = 0xa0 / 4, R_RXF0S = 0xa4 / 4,
    R_RXF0A = 0xa8 / 4, R_RXBC = 0xac / 4, R_RXF1C = 0xb0 / 4,
    R_RXF1S = 0xb4 / 4, R_RXF1A = 0xb8 / 4, R_RXESC = 0xbc / 4,
    R_TXBC = 0xc0 / 4, R_TXFQS = 0xc4 / 4, R_TXESC = 0xc8 / 4,
    R_TXBRP = 0xcc / 4, R_TXBAR = 0xd0 / 4, R_TXBCR = 0xd4 / 4,
    R_TXBTO = 0xd8 / 4, R_TXBCF = 0xdc / 4, R_TXBTIE = 0xe0 / 4,
    R_TXBCIE = 0xe4 / 4, R_TXEFC = 0xf0 / 4, R_TXEFS = 0xf4 / 4,
    R_TXEFA = 0xf8 / 4,
};

#define CCCR_INIT   BIT(0)
#define CCCR_CCE    BIT(1)
#define CCCR_ASM    BIT(2)
#define CCCR_CSA    BIT(3)
#define CCCR_CSR    BIT(4)
#define CCCR_MON    BIT(5)
#define CCCR_DAR    BIT(6)
#define CCCR_TEST   BIT(7)
#define CCCR_FDOE   BIT(8)
#define CCCR_BRSE   BIT(9)
#define CCCR_PXHD   BIT(12)
#define CCCR_EFBI   BIT(13)
#define CCCR_TXP    BIT(14)
#define CCCR_NISO   BIT(15)
/*
 * NISO TXP EFBI PXHD BRSE FDOE DAR: writable with INIT = CCE = 1. ASM,
 * MON, TEST: set only then, cleared at any time (Bosch 3.2.x CCCR). Bits
 * 10/11 (UTSU, WMM) are M_CAN 3.3 additions, reserved in 3.2.x: read 0.
 */
#define CCCR_PROT   0xf340
#define CCCR_SETCFG (CCCR_ASM | CCCR_MON | CCCR_TEST)
#define TEST_LBCK   BIT(4)
#define TEST_TX_SH  5
#define TEST_RX     BIT(7)
#define DBTP_TDC    BIT(23)
#define TOCC_ETOC   BIT(0)

#define IR_RF0N     BIT(0)
#define IR_RF0W     BIT(1)
#define IR_RF0F     BIT(2)
#define IR_RF0L     BIT(3)
#define IR_HPM      BIT(8)
#define IR_TC       BIT(9)
#define IR_TCF      BIT(10)
#define IR_TFE      BIT(11)
#define IR_TEFN     BIT(12)
#define IR_TEFW     BIT(13)
#define IR_TEFF     BIT(14)
#define IR_TEFL     BIT(15)
#define IR_TSW      BIT(16)
#define IR_MRAF     BIT(17)
#define IR_TOO      BIT(18)
#define IR_DRX      BIT(19)
#define IR_BEU      BIT(21)
#define IR_ELO      BIT(22)
#define IR_EP       BIT(23)
#define IR_EW       BIT(24)
#define IR_BO       BIT(25)
#define IR_WDI      BIT(26)
#define IR_PEA      BIT(27)
#define IR_PED      BIT(28)
#define IR_ARA      BIT(29)
/*
 * IR: bits 0-19 and 21-29 (workbook sheet 155 MCAN_CORE_IR: 20 reserved).
 * IE and ILS: bits 0-29, bit 20 BECE/BECL "Bit Error Corrected" R/W (sheet
 * l.193, l.225): stored; its IR flag doesn't exist in this revision.
 */
#define IR_MASK     0x3fefffff
#define IE_MASK     0x3fffffff
/* RF1N..RF1L are RF0N..RF0L << 4 */
#define IR_RF(n, bit) ((bit) << (4 * (n)))

#define PSR_LEC_MASK 0x7
#define PSR_LEC_STUFF 1
#define PSR_LEC_FORM 2
#define PSR_LEC_BIT1 4
#define PSR_LEC_BIT0 5
#define PSR_LEC_ACK  3
#define PSR_EP      BIT(5)

/* MCanState.tie besides CAN_BUS_TIE_*; M_CAN_TIE_AFTER: m_can_tie_start() */
#define M_CAN_TIE_NONE  (-2)
#define M_CAN_TIE_AFTER 1
/* senders starting one arbitration field together, besides this node */
#define M_CAN_TIE_MAX   8
#define PSR_EW      BIT(6)
#define PSR_BO      BIT(7)
#define PSR_DLEC    (7 << 8)
#define PSR_RESI    BIT(11)
#define PSR_RBRS    BIT(12)
#define PSR_RFDF    BIT(13)
#define PSR_PXE     BIT(14)
/* RESI, RBRS, RFDF, PXE: cleared on read (TRM 12.4.4.3.3.8.2's list) */
#define PSR_ROR     (PSR_RESI | PSR_RBRS | PSR_RFDF | PSR_PXE)
#define PSR_TDCV_SH 16
#define ECR_RP      BIT(15)
#define ECR_CEL_SH  16

/* functions logged once under -d unimp (MCanState.unimp_logged) */
enum {
    M_CAN_UNIMP_TEST_TX,    /* TEST.TX = 1: sample point on the TX pin */
    M_CAN_UNIMP_NISO,       /* CCCR.NISO: Bosch CAN FD 1.0 CRC format */
    M_CAN_UNIMP_DEBUG_MSG,  /* SFEC/EFEC 111 with ID2[10:9] != 0 */
};

/* Message RAM element bits */
#define EL0_ESI     BIT(31)
#define EL0_XTD     BIT(30)
#define EL0_RTR     BIT(29)
#define EL1_ANMF    BIT(31)
#define EL1_EFC     BIT(23)
#define EL1_FDF     BIT(21)
#define EL1_BRS     BIT(20)

static const uint8_t m_can_data_size[8] = { 8, 12, 16, 20, 24, 32, 48, 64 };

static uint32_t field(uint32_t v, int shift, int len)
{
    return extract32(v, shift, len);
}

static void m_can_unimp(MCanState *s, int what, const char *msg)
{
    if (!(s->unimp_logged & BIT(what))) {
        s->unimp_logged |= BIT(what);
        qemu_log_mask(LOG_UNIMP, "%s: %s\n", DEVICE(s)->canonical_path, msg);
    }
}

/* Reserved word offsets of the register window (workbook sheet 155) */
static bool m_can_reserved(unsigned r)
{
    return (r >= 0x30 / 4 && r <= 0x3c / 4) || r == 0x4c / 4 ||
           (r >= 0x60 / 4 && r <= 0x7c / 4) || r == 0x8c / 4 ||
           r == 0xe8 / 4 || r == 0xec / 4 || r >= 0xfc / 4;
}

/*
 * Bits [shift, shift + len) of the 32 TX buffers. MAKE_64BIT_MASK() shifts
 * by 64 - len, undefined for len 0 (no dedicated buffers, or no FIFO/queue
 * elements: TXBC's reset value); UBSan saw it in ti-mcan-test.
 */
static uint32_t m_can_buf_mask(unsigned shift, unsigned len)
{
    return len ? MAKE_64BIT_MASK(shift, len) : 0;
}

/* ---- message RAM ---- */

/*
 * The core's (Rx/Tx Handler's) message RAM accesses. A section configured
 * past the 4352 words (TRM 12.4.4.3.10.1: "The MCAN module does not check
 * for errors in the Message RAM configuration") can't be served: IR.MRAF
 * ("Message RAM access failure"), a reading (the TRM names only timing
 * failures, which the model's instant RAM never has).
 * HW-VERIFY(mcan): a message RAM section configured past the 4352 words sets IR.MRAF when the core reads or writes there, and the access is dropped; TI: 12.4.4.3.10.1 says the module does not check the Message RAM configuration, IR.MRAF is described for RAM timing failures only; check: set RXF0C.F0SA so the FIFO lies past word 4351, receive a frame, read MCAN_IR bit 17 and the RAM
 */
static uint32_t m_can_ram_rd(MCanState *s, uint32_t off)
{
    uint32_t v;

    off &= ~3u;
    if (s->rx_probe) {
        /* m_can_rx_room(): the stored words, no ECC, no IR.MRAF */
        return off + 4 > s->mram_size ? 0 : ldl_le_p(&s->mram[off / 4]);
    }
    if (off + 4 > s->mram_size) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: message RAM read 0x%x out of "
                      "range (IR.MRAF)\n", DEVICE(s)->canonical_path, off);
        s->regs[R_IR] |= IR_MRAF;
        return 0;
    }
    /* through the RAM's region: an armed ECC injection is met here too */
    s->mram_core_access = true;
    v = address_space_ldl_le(&s->mram_as, off, MEMTXATTRS_UNSPECIFIED, NULL);
    s->mram_core_access = false;
    return v;
}

static void m_can_ram_wr(MCanState *s, uint32_t off, uint32_t v)
{
    off &= ~3u;
    if (off + 4 > s->mram_size) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: message RAM write 0x%x out of "
                      "range (IR.MRAF)\n", DEVICE(s)->canonical_path, off);
        s->regs[R_IR] |= IR_MRAF;
        return;
    }
    address_space_stl_le(&s->mram_as, off, v, MEMTXATTRS_UNSPECIFIED, NULL);
}

/*
 * The host's accesses (MCAN_MSGMEM_RAM_RAM_REG_j, R/W, j = 0..4351) are
 * the RAM region's (mram_ram); these ops serve the rest of the window.
 */
static uint64_t m_can_mram_read(void *opaque, hwaddr addr, unsigned size)
{
    MCanState *s = opaque;

    if (addr + size > s->mram_size) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: message RAM read 0x%x past its "
                      "%u bytes\n", DEVICE(s)->canonical_path,
                      (unsigned)addr, s->mram_size);
        return 0;
    }
    return extract32(s->mram[addr / 4], (addr & 3) * 8, size * 8);
}

static void m_can_mram_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    MCanState *s = opaque;

    if (addr + size > s->mram_size) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: message RAM write 0x%x past its "
                      "%u bytes\n", DEVICE(s)->canonical_path,
                      (unsigned)addr, s->mram_size);
        return;
    }
    s->mram[addr / 4] = deposit32(s->mram[addr / 4], (addr & 3) * 8,
                                  size * 8, val);
}

static const MemoryRegionOps m_can_mram_ops = {
    .read = m_can_mram_read,
    .write = m_can_mram_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* ---- interrupts, state ---- */

static bool m_can_init(MCanState *s)
{
    return s->regs[R_CCCR] & CCCR_INIT;
}

static bool m_can_loopback(MCanState *s)
{
    return (s->regs[R_CCCR] & CCCR_TEST) && (s->regs[R_TEST] & TEST_LBCK);
}

static void m_can_update_irq(MCanState *s)
{
    uint32_t act = s->regs[R_IR] & s->regs[R_IE];
    int l0 = (s->regs[R_ILE] & 1) && (act & ~s->regs[R_ILS]);
    int l1 = (s->regs[R_ILE] & 2) && (act & s->regs[R_ILS]);

    trace_m_can_irq(DEVICE(s)->canonical_path, s->regs[R_IR],
                    s->regs[R_IE], l0, l1);
    qemu_set_irq(s->irq[0], l0);
    qemu_set_irq(s->irq[1], l1);
}

static void m_can_set_ir(MCanState *s, uint32_t bits)
{
    s->regs[R_IR] |= bits & IR_MASK;
}

static uint64_t m_can_cclk(MCanState *s)
{
    return s->cclk_hz ? s->cclk_hz : 80000000;
}

/* nominal bit time in cclk: (NBRP + 1) * (1 + NTSEG1 + 1 + NTSEG2 + 1) */
static uint64_t m_can_nbt(MCanState *s)
{
    uint32_t nbtp = s->regs[R_NBTP];

    return (uint64_t)(field(nbtp, 16, 9) + 1) *
           (3 + field(nbtp, 8, 8) + field(nbtp, 0, 7));
}

/* data phase bit time in cclk: (DBRP + 1) * (1 + DTSEG1 + 1 + DTSEG2 + 1) */
static uint64_t m_can_dbt(MCanState *s)
{
    uint32_t dbtp = s->regs[R_DBTP];

    return (uint64_t)(field(dbtp, 16, 5) + 1) *
           (3 + field(dbtp, 8, 5) + field(dbtp, 4, 4));
}

/*
 * The prescaler the timestamp and timeout counters share (TRM 12.4.4.3.4,
 * 12.4.4.3.5): TSCC.TCP + 1 nominal bit times, in cclk.
 */
static uint64_t m_can_tick_cclk(MCanState *s)
{
    return m_can_nbt(s) * (field(s->regs[R_TSCC], 16, 4) + 1);
}

static int64_t m_can_cclk_ns(MCanState *s, uint64_t cclk)
{
    return muldiv64(cclk, NANOSECONDS_PER_SECOND, m_can_cclk(s));
}

/* internal counter ticks since ts_base_ns (TSS = 1) */
static uint64_t m_can_ts_ticks(MCanState *s)
{
    int64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->ts_base_ns;

    return muldiv64(MAX(ns, 0), m_can_cclk(s), NANOSECONDS_PER_SECOND) /
           m_can_tick_cclk(s);
}

/*
 * The timestamp of a frame (Rx element R1[15:0], Tx event E1[15:0]) and
 * TSCV. "For CAN FD operation mode the MCAN core requires an External
 * Timestamp Counter" (TRM SPRUJ52E 12.4.4.3.4.1): TSS = 2, the wrapper's
 * counter (ti-mcanss.c), stamps FD frames as classic ones. TSS = 1 with
 * CCCR.FDOE keeps counting TCP + 1 nominal bit times (the bit time of
 * the arbitration phase, whatever the data phase's rate):
 * HW-VERIFY(mcan): with CCCR.FDOE = 1 (CAN FD operation) and TSCC.TSS = 1 (internal counter) TSCV keeps counting TSCC.TCP + 1 nominal bit times (NBTP), not data-phase bit times, and FD frames get its value as their Rx and Tx event timestamps; TI: TRM SPRUJ52E 12.4.4.3.4.1 says "For CAN FD operation mode the MCAN core requires an External Timestamp Counter" and 12.4.4.3.4 that the internal counter counts in bit times, silent on what TSS = 1 gives in FD operation; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) in configuration mode (CCCR 0x40528018 = 0x1 then 0x3), CCCR = 0x303 (FDOE, BRSE), NBTP 0x4052801C for 500 kbit/s, DBTP 0x4052800C for 2 Mbit/s, TSCC 0x40528020 = 0x1, CCCR = 0x300; read TSCV 0x40528024, wait 10 ms, read it again: the model is right if it rose by about 5000 (nominal 2 us bits), and an FD frame from a second node is stored with an RXTS between the two readings
 */
static uint16_t m_can_tsc(MCanState *s)
{
    switch (s->regs[R_TSCC] & 3) {
    case 1:
        return m_can_ts_ticks(s);
    case 2:
        return s->ext_ts_fn ? s->ext_ts_fn(s->ext_ts_opaque) : 0;
    default:
        return 0;
    }
}

/*
 * IR.TSW: the Timestamp Counter goes from non-zero to zero other than by
 * a write to MCAN_TSCV (workbook sheet 155 TSCV); the internal counter only
 * (TSS = 1): the external one's
 * rollover is the wrapper's EXT_TS interrupt.
 */
static void m_can_tsw_arm(MCanState *s)
{
    uint64_t next;

    if ((s->regs[R_TSCC] & 3) != 1) {
        timer_del(s->tsw_timer);
        return;
    }
    next = ((m_can_ts_ticks(s) >> 16) + 1) << 16;
    timer_mod(s->tsw_timer, s->ts_base_ns +
              m_can_cclk_ns(s, next * m_can_tick_cclk(s)) + 1);
}

static void m_can_ts_restart(MCanState *s)
{
    s->ts_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    m_can_tsw_arm(s);
}

static void m_can_tsw_timer(void *opaque)
{
    MCanState *s = opaque;

    m_can_set_ir(s, IR_TSW);
    m_can_update_irq(s);
    m_can_tsw_arm(s);
}

/* ---- timeout counter (TRM SPRUJ52E 12.4.4.3.5) ---- */

static uint32_t m_can_toc_now(MCanState *s)
{
    int64_t ns;
    uint64_t ticks;

    if (!s->toc_running) {
        return s->toc_val;
    }
    ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->toc_base_ns;
    ticks = muldiv64(MAX(ns, 0), m_can_cclk(s), NANOSECONDS_PER_SECOND) /
            m_can_tick_cclk(s);
    return ticks >= s->toc_val ? 0 : s->toc_val - ticks;
}

/* (Re)start counting down from @val at now. */
static void m_can_toc_start(MCanState *s, uint32_t val)
{
    s->toc_val = val;
    s->toc_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->toc_running = true;
    timer_mod(s->toc_timer, s->toc_base_ns +
              m_can_cclk_ns(s, (uint64_t)val * m_can_tick_cclk(s)));
}

static void m_can_toc_stop(MCanState *s, uint32_t val)
{
    s->toc_val = val;
    s->toc_running = false;
    timer_del(s->toc_timer);
}

static uint32_t m_can_top(MCanState *s)
{
    return field(s->regs[R_TOCC], 16, 16);
}

/* TOCC.TOS: 0 continuous, 1 TX event FIFO, 2 RX FIFO 0, 3 RX FIFO 1 */
static unsigned m_can_tos(MCanState *s)
{
    return field(s->regs[R_TOCC], 1, 2);
}

static bool m_can_toc_enabled(MCanState *s)
{
    return (s->regs[R_TOCC] & TOCC_ETOC) && !(s->regs[R_CCCR] & CCCR_INIT);
}

static void m_can_toc_timer(void *opaque)
{
    MCanState *s = opaque;

    m_can_set_ir(s, IR_TOO);
    if (m_can_tos(s) == 0 && m_can_toc_enabled(s)) {
        m_can_toc_start(s, m_can_top(s));   /* restarted at once */
    } else {
        m_can_toc_stop(s, 0);               /* stays 0 */
    }
    m_can_update_irq(s);
}

/*
 * The FIFO that controls the counter (tos 1-3) got its first element
 * (fill 0 -> 1): down-counting starts; it went empty: preset to TOP.
 */
static void m_can_toc_fifo(MCanState *s, unsigned tos, unsigned fill)
{
    if (m_can_tos(s) != tos || !(s->regs[R_TOCC] & TOCC_ETOC)) {
        return;
    }
    if (fill == 0) {
        m_can_toc_stop(s, m_can_top(s));
    } else if (fill == 1 && !s->toc_running && m_can_toc_enabled(s) &&
               s->toc_val) {
        m_can_toc_start(s, s->toc_val);
    }
}

/* INIT cleared or set, ETOC or TOS changed: run or freeze the counter */
static void m_can_toc_update(MCanState *s)
{
    if (!m_can_toc_enabled(s)) {
        if (s->toc_running) {
            m_can_toc_stop(s, m_can_toc_now(s));
        }
        return;
    }
    if (m_can_tos(s) == 0 && !s->toc_running) {
        m_can_toc_start(s, s->toc_val ? s->toc_val : m_can_top(s));
    }
}

/*
 * The external timestamp counter (the wrapper's, TSS = 2) wrapped: TSCV
 * then "reflects the external Timestamp Counter value", and a wrap is "a
 * change of the Timestamp Counter value from non-zero to zero not caused by
 * write access" (workbook sheet 155 TSCV): IR.TSW.
 * (The mark is j784s4's, worded before this was modelled: the model now
 * does what it assumes.)
 * HW-VERIFY(mcan): with TSCC.TSS = 2 (external timestamp counter) a rollover of the wrapper's 16-bit counter sets MCAN_IR.TSW (bit 16) in the core as well as MCANSS_IRS bit 0; the model sets only MCANSS_IRS; TI: TRM SPRUJ52E 12.4.4.3.4 says IR.TSW is set when the timestamp counter wraps around, 12.4.4.3.4.1 describes the external counter's own rollover interrupt; neither says whether the external rollover reaches IR.TSW (the test writer's reading, marked not certain); check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards): in configuration mode (CCCR 0x40528018 = 0x1 then 0x3) write TSCC 0x40528020 = 0x2, CCCR = 0x0, clear IR 0x40528050 = 0x00010000, wrapper PRESCALER 0x40520024 = 0x1, CTRL 0x40520004 = 0x48 (EXT_TS_CNTR_EN), wait 1 ms (a rollover every 524 us at 125 MHz), read IR: the reading is right if bit 16 is set
 */
void m_can_ext_ts_wrapped(MCanState *s)
{
    if ((s->regs[R_TSCC] & 3) == 2) {
        m_can_set_ir(s, IR_TSW);
        m_can_update_irq(s);
    }
}

void m_can_set_ext_ts_source(MCanState *s, MCanExtTsFn fn, void *opaque)
{
    s->ext_ts_fn = fn;
    s->ext_ts_opaque = opaque;
}

/* ECR, PSR.EW/EP/BO and IR from a state and counters (rec: 0-128) */
static void m_can_room_freed(MCanState *s);
static void m_can_update_tx_pin(MCanState *s);

static void m_can_error_state(MCanState *s, MCanErrorState st,
                              unsigned tec, unsigned rec)
{
    uint32_t old = s->regs[R_PSR], psr = old & ~(PSR_EW | PSR_EP | PSR_BO);
    uint32_t old_ecr = s->regs[R_ECR];
    uint32_t ecr = s->regs[R_ECR] & 0xff0000;
    bool rp = rec >= 128;

    trace_m_can_error_state(DEVICE(s)->canonical_path, st, tec, rec);
    switch (st) {
    case M_CAN_ERR_BUS_OFF:
        psr |= PSR_BO | PSR_EP | PSR_EW;
        break;
    case M_CAN_ERR_PASSIVE:
        psr |= PSR_EP | PSR_EW;
        break;
    case M_CAN_ERR_WARNING:
        psr |= PSR_EW;
        break;
    default:
        break;
    }
    s->tec = MIN(tec, 256);
    s->rec = MIN(rec, 128);
    ecr |= MIN(tec, 255) | (MIN(rec, 127) << 8) | (rp ? ECR_RP : 0);
    s->regs[R_ECR] = ecr;
    s->regs[R_PSR] = psr;
    if ((old ^ psr) & PSR_EW) {
        m_can_set_ir(s, IR_EW);
    }
    if ((old ^ psr) & PSR_EP) {
        m_can_set_ir(s, IR_EP);
    }
    if ((old ^ psr) & PSR_BO) {
        m_can_set_ir(s, IR_BO);
    }
    if (psr & PSR_BO) {
        s->regs[R_CCCR] |= CCCR_INIT;
        m_can_room_freed(s);    /* bus-off: holds no sender any more */
    }
    m_can_update_irq(s);
    if (((old ^ psr) & (PSR_EW | PSR_EP | PSR_BO) ||
         ((old_ecr ^ ecr) & 0x7fff)) && s->bus_client.bus) {
        can_bus_client_error_state_changed(&s->bus_client,
                                           (CanBusErrorState)st,
                                           MIN(tec, 255), MIN(rec, 255));
    }
    m_can_update_tx_pin(s);     /* Bus_Off set INIT: the pin recessive */
}

void m_can_set_error_state(MCanState *s, MCanErrorState st,
                           uint8_t tec, uint8_t rec)
{
    /* an injected receive error passive state: REC at the passive level */
    if (st >= M_CAN_ERR_PASSIVE && rec >= 127 && tec < 128) {
        rec = 128;
    }
    m_can_error_state(s, st, tec, MIN(rec, 128));
}

/*
 * Fault confinement (ISO 11898-1:2015, the TRM's EML): new counters,
 * state from them (error warning at 96, passive at 128, bus-off past 255).
 * A protocol error that increments a counter increments ECR.CEL, which
 * stops at 255; the next one sets IR.ELO (workbook sheet 155 ECR.CEL). In
 * restricted operation (CCCR.ASM) the counters are frozen, CEL still
 * counts (ECR.TEC note).
 */
static void m_can_counters(MCanState *s, int tec, int rec, bool error)
{
    MCanErrorState st;

    if (error) {
        uint32_t cel = field(s->regs[R_ECR], ECR_CEL_SH, 8);

        if (cel == 255) {
            m_can_set_ir(s, IR_ELO);
        } else {
            s->regs[R_ECR] = deposit32(s->regs[R_ECR], ECR_CEL_SH, 8,
                                       cel + 1);
        }
        if (s->regs[R_CCCR] & CCCR_ASM) {
            return;
        }
    }
    tec = MAX(tec, 0);
    rec = MIN(MAX(rec, 0), 128);
    st = tec > 255 ? M_CAN_ERR_BUS_OFF :
         tec >= 128 || rec >= 128 ? M_CAN_ERR_PASSIVE :
         tec >= 96 || rec >= 96 ? M_CAN_ERR_WARNING : M_CAN_ERR_ACTIVE;
    if (s->regs[R_PSR] & PSR_BO) {
        return;     /* bus-off: only the recovery (INIT cleared) leaves it */
    }
    m_can_error_state(s, st, tec, rec);
}

static void m_can_bus_set_error_state(CanBusClientState *client,
                                      CanBusErrorState st, uint8_t tec,
                                      uint8_t rec)
{
    MCanState *s = container_of(client, MCanState, bus_client);

    m_can_set_error_state(s, (MCanErrorState)st, tec, rec);
}

/*
 * timing=bitrate: bus time of a frame, ns (guess, see the header):
 * classic 47 bits (67 extended) + 8 per data byte, FD 30 (49) + 13
 * nominal and 8 per byte + 26 at the data rate with BRS, a stuff bit per
 * 8; with CCCR.TXP (pause) 2 more nominal bits after a sent frame.
 */
static int64_t m_can_bus_ns(MCanState *s, bool fd, bool brs, bool xtd,
                            unsigned len)
{
    uint64_t nbits, dbits;

    if (fd) {
        nbits = (xtd ? 49 : 30) + 13;
        dbits = 8 * len + 26;
        nbits += (xtd ? 49 : 30) / 8;
        dbits += dbits / 8;
        if (!brs) {
            nbits += dbits;
            dbits = 0;
        }
    } else {
        nbits = (xtd ? 67 : 47) + 8 * len;
        nbits += (nbits - 10) / 8;
        dbits = 0;
    }
    return m_can_cclk_ns(s, nbits * m_can_nbt(s) + dbits * m_can_dbt(s));
}

/* ---- RX ---- */

/*
 * The PSR field a frame transferred without error clears: LEC, or DLEC
 * for an FD frame with BRS ("the next CAN event (error or valid frame) will
 * be shown in the MCAN_PSR[10-8] DLEC field instead of the MCAN_PSR[2-0]
 * LEC field", workbook sheet 155 PSR.LEC note).
 * HW-VERIFY(mcan): an FD frame with BRS transferred without error clears PSR.DLEC only and leaves PSR.LEC as it was (7 after a read); TI: sheet 155 PSR.LEC note says the event is shown in DLEC instead of LEC, PSR.LEC's own text says LEC is cleared by any message transferred without error; check: read PSR, send one FD frame with BRS between two MCANs, read PSR on both: LEC 7 and DLEC 0, or both 0
 */
static uint32_t m_can_lec_ok(bool brs)
{
    return brs ? PSR_DLEC : PSR_LEC_MASK;
}

static void m_can_store_elem(MCanState *s, uint32_t addr, unsigned dsz,
                             uint32_t r0, uint32_t r1,
                             const qemu_can_frame *f, unsigned len)
{
    m_can_ram_wr(s, addr, r0);
    m_can_ram_wr(s, addr + 4, r1);
    for (unsigned i = 0; i < dsz; i += 4) {
        uint32_t w = 0;

        for (unsigned b = 0; b < 4; b++) {
            if (i + b < len) {
                w |= (uint32_t)f->data[i + b] << (8 * b);
            }
        }
        m_can_ram_wr(s, addr + 8 + i, w);
    }
}

/* Returns the index the element went to, or -1 if dropped. */
static int m_can_rx_fifo(MCanState *s, int n, uint32_t r0, uint32_t r1,
                         const qemu_can_frame *f, unsigned len)
{
    uint32_t c = s->regs[n ? R_RXF1C : R_RXF0C];
    unsigned size = field(c, 16, 7), wm = field(c, 24, 7);
    unsigned dsz = m_can_data_size[field(s->regs[R_RXESC], n ? 4 : 0, 3)];
    unsigned esz = 8 + dsz;
    int idx;

    if (size == 0) {
        /* RFnL "also set after write attempt to Rx FIFO n of size zero" */
        m_can_set_ir(s, IR_RF(n, IR_RF0L));
        return -1;
    }
    size = MIN(size, 64);
    if (s->rxf_fill[n] >= size) {
        if (!(c & BIT(31))) {
            m_can_set_ir(s, IR_RF(n, IR_RF0L));
            return -1;
        }
        /* overwrite mode: the oldest element goes */
        s->rxf_get[n] = (s->rxf_get[n] + 1) % size;
        s->rxf_fill[n]--;
    }
    idx = s->rxf_put[n];
    m_can_store_elem(s, (c & 0xfffc) + idx * esz, dsz, r0, r1, f, len);
    s->rxf_put[n] = (idx + 1) % size;
    s->rxf_fill[n]++;
    m_can_set_ir(s, IR_RF(n, IR_RF0N));
    m_can_toc_fifo(s, 2 + n, s->rxf_fill[n]);
    if (wm && s->rxf_fill[n] == wm) {
        m_can_set_ir(s, IR_RF(n, IR_RF0W));
    }
    if (s->rxf_fill[n] == size) {
        m_can_set_ir(s, IR_RF(n, IR_RF0F));
    }
    return idx;
}

static bool m_can_ndat(MCanState *s, unsigned idx)
{
    idx &= 63;
    return s->regs[idx < 32 ? R_NDAT1 : R_NDAT2] & BIT(idx & 31);
}

static int m_can_rx_buffer(MCanState *s, unsigned idx, uint32_t r0,
                           uint32_t r1, const qemu_can_frame *f,
                           unsigned len)
{
    unsigned dsz = m_can_data_size[field(s->regs[R_RXESC], 8, 3)];
    int nd;

    idx &= 63;
    nd = idx < 32 ? R_NDAT1 : R_NDAT2;
    m_can_store_elem(s, (s->regs[R_RXBC] & 0xfffc) + idx * (8 + dsz), dsz,
                     r0, r1, f, len);
    s->regs[nd] |= BIT(idx & 31);
    m_can_set_ir(s, IR_DRX);
    return idx;
}

enum { RX_FIFO0, RX_FIFO1, RX_BUF, RX_REJECT, RX_PRIO_ONLY };

/*
 * Filter event pins (Extension Interface, TRM SPRUJ52E 12.4.4.3.2.2 and
 * Tables 12-374/375): fe = SFID2/EFID2[8:6] of the matching SFEC/EFEC =
 * 111 element; each bit set in it pulses its filter event pin for one
 * MCAN_ICLK period. One pulse per set pin: every pin of the code rises,
 * then every one falls, so a receiver sees the whole code high at once
 * (PDMA Table 10-155 decodes FE2..FE0 as a code: 010/011 channel offset
 * 0 Rx buffer 0/1, 100/101 offset 1, 110/111 offset 2). Each event is
 * a new rising edge; nothing holds the pins until served (TI: "Pulse"
 * trigger type in the PDMA event maps, Tables 10-208/212/215).
 * HW-VERIFY(mcan): the pins of one filter event's code rise and fall in the same ICLK cycle; TI: Tables 12-374/375 give one pulse per set bit of SFID2/EFID2[8:6], silent on the pins' relative timing, Table 10-155 reads them as one code; check: logic analyser or the PDMA_MCAN channel status on a board with a filter element of code 0x3 and code 0x7
 */
static void m_can_filter_event(MCanState *s, unsigned fe)
{
    for (int k = 0; k < 3; k++) {
        if (fe & BIT(k)) {
            qemu_irq_raise(s->fe[k]);
        }
    }
    for (int k = 0; k < 3; k++) {
        if (fe & BIT(k)) {
            qemu_irq_lower(s->fe[k]);
        }
    }
}

/*
 * SFID2/EFID2[10:9] != 0: debug message A/B/C. TI: "Debug feature is not
 * supported" (Tables 12-374/375, 12.4.4.1.2 "Debug DMA"); rejected here.
 * HW-VERIFY(mcan): a frame matching a filter element with SFEC or EFEC = 7 and SFID2 or EFID2 bits 10:9 not 0 (debug message A, B, C) is rejected, stored nowhere, RXF1S.DMS stays 0; TI: Tables 12-374 and 12-375 and 12.4.4.1.2 say the debug feature is not supported, silent on what such an element does; check: program such an element, send the matching frame, read NDAT1/2, RXF0S, RXF1S and IR
 */
static bool m_can_debug_msg(MCanState *s, uint32_t id2)
{
    if (!field(id2, 9, 2)) {
        return false;
    }
    m_can_unimp(s, M_CAN_UNIMP_DEBUG_MSG, "debug message filter (SFID2/EFID2"
                "[10:9] != 0) not supported on this SoC: frame rejected");
    return true;
}

/*
 * Filter one frame. Returns the destination; *fidx the filter index
 * (-1: no match), *buf the RX buffer number, *prio a high-priority match,
 * *fe the filter event pins of an Rx Buffer match (SFID2/EFID2[8:6]),
 * given by the caller once the frame is stored.
 */
static int m_can_filter(MCanState *s, uint32_t id, bool xtd, bool rtr,
                        int *fidx, unsigned *buf, bool *prio, unsigned *fe,
                        bool *ndat_skip)
{
    uint32_t gfc = s->regs[R_GFC];
    unsigned anf;

    *fidx = -1;
    *prio = false;
    *fe = 0;
    *ndat_skip = false;
    if (rtr && (gfc & (xtd ? BIT(0) : BIT(1)))) {
        return RX_REJECT;
    }
    if (!xtd) {
        uint32_t sidfc = s->regs[R_SIDFC];
        unsigned lss = MIN(field(sidfc, 16, 8), 128);

        for (unsigned i = 0; i < lss; i++) {
            uint32_t e = m_can_ram_rd(s, (sidfc & 0xfffc) + i * 4);
            unsigned sft = field(e, 30, 2), sfec = field(e, 27, 3);
            uint32_t id1 = field(e, 16, 11), id2 = field(e, 0, 11);
            bool m;

            if (sfec == 0) {
                continue;
            }
            if (sfec == 7) {
                m = id == id1;
            } else if (sft == 0) {
                m = id >= id1 && id <= id2;
            } else if (sft == 1) {
                m = id == id1 || id == id2;
            } else if (sft == 2) {
                m = (id & id2) == (id1 & id2);
            } else {
                continue;
            }
            if (m && sfec == 7 && !field(id2, 9, 2) &&
                m_can_ndat(s, id2 & 63)) {
                /* an Rx Buffer whose NDAT is set doesn't match (TRM) */
                *ndat_skip = true;
                continue;
            }
            if (!m) {
                continue;
            }
            *fidx = i;
            *buf = id2 & 63;
            if (sfec == 7 && !field(id2, 9, 2)) {
                *fe = field(id2, 6, 3);
            }
            switch (sfec) {
            case 1: return RX_FIFO0;
            case 2: return RX_FIFO1;
            case 3: return RX_REJECT;
            case 4: *prio = true; return RX_PRIO_ONLY;
            case 5: *prio = true; return RX_FIFO0;
            case 6: *prio = true; return RX_FIFO1;
            default:
                return m_can_debug_msg(s, id2) ? RX_REJECT : RX_BUF;
            }
        }
        anf = field(gfc, 4, 2);
    } else {
        uint32_t xidfc = s->regs[R_XIDFC];
        unsigned lse = MIN(field(xidfc, 16, 7), 64);
        uint32_t mid = id & s->regs[R_XIDAM];

        for (unsigned i = 0; i < lse; i++) {
            uint32_t f0 = m_can_ram_rd(s, (xidfc & 0xfffc) + i * 8);
            uint32_t f1 = m_can_ram_rd(s, (xidfc & 0xfffc) + i * 8 + 4);
            unsigned efec = field(f0, 29, 3), eft = field(f1, 30, 2);
            uint32_t id1 = field(f0, 0, 29), id2 = field(f1, 0, 29);
            bool m;

            if (efec == 0) {
                continue;
            }
            if (efec == 7) {
                m = mid == id1;
            } else if (eft == 0) {
                m = mid >= id1 && mid <= id2;
            } else if (eft == 1) {
                m = mid == id1 || mid == id2;
            } else if (eft == 2) {
                m = (mid & id2) == (id1 & id2);
            } else {
                m = id >= id1 && id <= id2;
            }
            if (m && efec == 7 && !field(id2, 9, 2) &&
                m_can_ndat(s, id2 & 63)) {
                *ndat_skip = true;
                continue;
            }
            if (!m) {
                continue;
            }
            *fidx = i;
            *buf = id2 & 63;
            if (efec == 7 && !field(id2, 9, 2)) {
                *fe = field(id2, 6, 3);
            }
            switch (efec) {
            case 1: return RX_FIFO0;
            case 2: return RX_FIFO1;
            case 3: return RX_REJECT;
            case 4: *prio = true; return RX_PRIO_ONLY;
            case 5: *prio = true; return RX_FIFO0;
            case 6: *prio = true; return RX_FIFO1;
            default:
                return m_can_debug_msg(s, id2) ? RX_REJECT : RX_BUF;
            }
        }
        anf = field(gfc, 2, 2);
    }
    return anf == 0 ? RX_FIFO0 : anf == 1 ? RX_FIFO1 : RX_REJECT;
}

/*
 * An FD frame at a classic node (CCCR.FDOE = 0): such a node reads every
 * frame as Classic CAN, so an FD frame makes it send an error frame
 * (TRM 12.4.4.3.3.3). The
 * receiver's side: LEC = form error, IR.PEA, REC + 1.
 * HW-VERIFY(mcan): a classic node (FDOE = 0) that gets an FD frame reads PSR.LEC = 2 (form error) and its REC goes up by 1; TI: 12.4.4.3.3.3 says only that an error frame is transmitted, silent on the error code and the count; check: send an FD frame from one MCAN to another with CCCR.FDOE = 0 and read its PSR and ECR
 */
static void m_can_fd_at_classic(MCanState *s, const qemu_can_frame *f)
{
    s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_FORM;
    m_can_set_ir(s, IR_PEA);
    m_can_counters(s, s->tec, s->rec + 1, true);
    trace_m_can_rx(DEVICE(s)->canonical_path, f->can_id, f->can_dlc,
                   f->flags, "fd-dropped", -1);
    m_can_update_irq(s);
}

/*
 * A frame sent at another nominal bit rate (two M_CAN nodes with
 * timing=bitrate whose nominal bit times, NBTP at their CAN clocks,
 * differ by more than 1 %): the receiver samples the frame at its own
 * bit time, so six equal bits in a row come early, which ISO 11898-1
 * calls a stuff error. The receiver's side: LEC = stuff error, IR.PEA,
 * REC + 1 (frozen in restricted operation, m_can_counters()); the frame
 * is neither stored nor acknowledged there. An error active node's flag
 * destroys the frame for every node (m_can_destroys_frame()). This is
 * the case TI names for restricted operation: software that tries bit
 * rates in turn sees the errors with the node silent, and leaves ASM
 * after a valid frame (TRM 12.4.4.3.3.5).
 * HW-VERIFY(mcan): an MCAN receiving a frame sent at another nominal bit rate reads PSR.LEC = 1 (stuff error), sets IR.PEA and its REC goes up by 1 per frame, and the frame is not stored; TI: 12.4.4.3.3.5 says only that restricted operation suits software that tests different bit rates and leaves ASM after a valid frame, silent on the error code; the 1 % limit is the model's (the real limit depends on the frame's bits, the sample point and SJW); check: two MCANs on a bus, the receiver at 250 kbit/s and the sender at 500 kbit/s, send one frame and read the receiver's PSR, IR and ECR (with CCCR.ASM = 1 too: ECR unchanged, CEL + 1)
 */
static MCanState *m_can_rate_sender(MCanState *s)
{
    CanBusClientState *c;
    MCanState *o;

    if (!s->bitrate_timing || !s->bus_client.bus) {
        return NULL;
    }
    c = can_bus_current_sender(s->bus_client.bus);
    if (!c || c == &s->bus_client || c->info != s->bus_client.info) {
        return NULL;
    }
    o = container_of(c, MCanState, bus_client);
    return o->bitrate_timing ? o : NULL;
}

static bool m_can_rate_differs(MCanState *s)
{
    MCanState *o = m_can_rate_sender(s);
    uint64_t a, b;

    if (!o) {
        return false;
    }
    a = m_can_nbt(s) * m_can_cclk(o);
    b = m_can_nbt(o) * m_can_cclk(s);
    return a * 100 > b * 101 || b * 100 > a * 101;
}

/*
 * The data phase of an FD frame with BRS (TRM 12.4.4.3.3.4: the bit rate
 * switches to DBTP's at the BRS bit and back at the CRC delimiter) at a
 * receiver in CAN FD operation whose data bit time differs by more than
 * 1 % from the M_CAN sender's: an error in the data phase, which TI shows
 * in PSR.DLEC ("Type of last error that occurred in the data phase of a
 * CAN FD format frame with its BRS flag set", sheet 155 PSR) and flags
 * with IR.PED ("Protocol error in data phase detected (MCAN_PSR[10-8]
 * DLEC != 0,7)", sheet 155 IR). The receiver's side: DLEC = stuff error,
 * IR.PED, REC + 1; the sender's (after an active receiver's error flag):
 * DLEC = Bit1Error, IR.PED, TEC + 8 (m_can_tx_one()).
 * HW-VERIFY(mcan): an MCAN in CAN FD operation receiving an FD frame with BRS whose data bit rate differs from its own DBTP (nominal rates equal) reads PSR.DLEC = 1 (stuff error), PSR.LEC unchanged, IR.PED and REC + 1, the frame not stored; the sender reads PSR.DLEC = 4 (Bit1Error), IR.PED and TEC + 8 per try; TI: sheet 155 PSR.DLEC/IR.PED say a data-phase error goes to DLEC and sets PED, silent on which error code a data rate mismatch gives (a CRC error is as likely); the 1 % limit is the model's; check: two MCANs on a bus with CCCR.FDOE = BRSE = 1, equal NBTP, the receiver's DBTP at 1 Mbit/s and the sender's at 2 Mbit/s, send one FD frame with BRS and read both nodes' PSR, IR and ECR
 */
static bool m_can_data_rate_differs(MCanState *s, const qemu_can_frame *f)
{
    MCanState *o;
    uint64_t a, b;

    if (!(f->flags & QEMU_CAN_FRMF_TYPE_FD) ||
        !(f->flags & QEMU_CAN_FRMF_BRS) ||
        !(s->regs[R_CCCR] & CCCR_FDOE)) {
        return false;
    }
    o = m_can_rate_sender(s);
    if (!o) {
        return false;
    }
    a = m_can_dbt(s) * m_can_cclk(o);
    b = m_can_dbt(o) * m_can_cclk(s);
    return a * 100 > b * 101 || b * 100 > a * 101;
}

static void m_can_data_rate_error(MCanState *s, const qemu_can_frame *f,
                                  bool destroys)
{
    if (destroys) {
        m_can_rate_sender(s)->data_phase_destroyed = true;
    }
    s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_DLEC) |
                     (PSR_LEC_STUFF << 8);
    m_can_set_ir(s, IR_PED);
    m_can_counters(s, s->tec, s->rec + 1, true);
    trace_m_can_rx(DEVICE(s)->canonical_path, f->can_id, f->can_dlc,
                   f->flags, "data-rate-mismatch", -1);
    m_can_update_irq(s);
}

static void m_can_rate_error(MCanState *s, const qemu_can_frame *f)
{
    s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_STUFF;
    m_can_set_ir(s, IR_PEA);
    m_can_counters(s, s->tec, s->rec + 1, true);
    trace_m_can_rx(DEVICE(s)->canonical_path, f->can_id, f->can_dlc,
                   f->flags, "rate-mismatch", -1);
    m_can_update_irq(s);
}

/*
 * TEST.TX = 10: "Dominant (0) level at the MCAN TX pin" (workbook sheet
 * 155 TEST.TX), which holds the whole bus dominant; in internal loopback
 * the "TX pin is held recessive" (TRM 12.4.4.3.3.9.1), and while
 * CCCR.INIT is set the TX pin is recessive (TRM 12.4.4.3.3.1), so the
 * dominant level starts when INIT is cleared and stops when software or
 * the hardware (Bus_Off, clock stop, a Message RAM uncorrected error)
 * sets INIT again.
 * HW-VERIFY(mcan): with CCCR.INIT = 1, CCCR.TEST = 1 and TEST.TX = 2 the TX pin is recessive (INIT wins), and goes dominant when INIT is cleared; TI: TRM 12.4.4.3.3.1 says the TX pin is recessive while INIT is set, sheet 155 TEST.TX 2h says dominant at the TX pin, neither says which wins; check: MCAN0 with a second node on the bus: CCCR = 0x83 (INIT, CCE, TEST), TEST = 0x40, read the other node's PSR/ECR (no errors) and this node's TEST.RX (1), then CCCR = 0x80 and read them again (RX 0, the other node errors)
 */
static bool m_can_tx_pin_dominant(MCanState *s)
{
    return !(s->regs[R_CCCR] & CCCR_INIT) &&
           (s->regs[R_CCCR] & CCCR_TEST) &&
           field(s->regs[R_TEST], TEST_TX_SH, 2) == 2 &&
           !(m_can_loopback(s) && (s->regs[R_CCCR] & CCCR_MON));
}

/*
 * The TX pin under software control: MCAN_TEST[6-5] TX = 2h "Dominant (0)
 * level at the MCAN TX pin", 3h "Recessive (1) at the MCAN TX pin"
 * (workbook sheet 155 TEST.TX), "constant dominant or recessive values"
 * (TRM SPRUJ52E 12.4.4.3.3.9); only with TX = 0 is the pin "controlled by
 * the CAN Core". So no frame of this node reaches the bus. Returns 2 or
 * 3, or 0 when the pin is the core's (CCCR.TEST = 0, where MCAN_TEST
 * holds its reset value) or the choice makes no difference to the frames
 * (internal loopback: the pin is held recessive and the frame taken
 * inside, 12.4.4.3.3.9.1). TX = 1 (sample point): see the file comment.
 *
 * What the core itself then meets, TI does not say ("The software control
 * for TX pin interferes with all CAN protocol functions", 12.4.4.3.3.9);
 * the model takes the level the core reads back on its RX pin:
 * - TX = 3: the start of frame it sends dominant is read recessive: a
 *   Bit0Error, TEC + 8 and a retransmission per try, up to Bus_Off (ISO
 *   11898-1:2015 12.1.4.2 rule c), or with CCCR.DAR one try (TXBCF).
 * - TX = 2: its own transceiver echoes the dominant level (TEST.RX reads
 *   0), the bus is never idle, no frame is started: the request stays
 *   pending with no error counted, and goes out when the pin is given
 *   back.
 * - external loopback (TEST.LBCK without MON): the frame is taken inside
 *   as before and transmitted with success, but not sent on the bus.
 * HW-VERIFY(mcan): with CCCR.TEST = 1 and TEST.TX = 3 (TX pin constantly recessive, no loopback) a Tx request is not sent and stays pending: each try reads PSR.LEC = 5 (Bit0Error), sets IR.PEA and adds 8 to TEC, the node reaches Bus_Off after 32 tries, and with CCCR.DAR = 1 the first try sets the buffer's TXBCF bit; TI: sheet 155 TEST.TX 3h "Recessive (1) at the MCAN TX pin" and TRM SPRUJ52E 12.4.4.3.3.9 "it can drive constant dominant or recessive values", "The software control for TX pin interferes with all CAN protocol functions"; silent on what the transmitting core reads and on the fate of the request; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) on a bus with a second node and `candump` there: CCCR 0x40528018 = 0x1, 0x3, 0x83, then 0x80 (TEST, running), TEST 0x40528010 = 0x60, write a Tx buffer and TXBAR 0x405280D0 = 0x1; nothing on the bus is TI's text; then read PSR 0x40528044 (LEC 5, later BO), ECR 0x40528040 (TEC rising by 8), TXBRP 0x405280CC (bit 0 set until Bus_Off): the reading is right if they read so
 * HW-VERIFY(mcan): with CCCR.TEST = 1 and TEST.TX = 2 (TX pin constantly dominant, no loopback) a Tx request of the same node is not started: MCAN_TXBRP stays set, no TXBTO, PSR.LEC and ECR of that node unchanged, and the frame goes out by itself once TEST.TX is written 0 or CCCR.TEST is cleared; TI: sheet 155 TEST.TX 2h "Dominant (0) level at the MCAN TX pin", TRM SPRUJ52E 12.4.4.3.3.9 as above; silent on the node's own requests and error counters (a core that reads its own dominant level may count stuff errors as the other nodes do); check: MCU_MCAN0 as above with CCCR = 0x80, TEST = 0x40, a Tx buffer and TXBAR = 0x1: read TXBRP (bit 0 set), PSR and ECR (the reading is right if LEC stays 7 and the counters 0), then TEST = 0x0: the frame appears on the second node's `candump` and TXBTO 0x405280D8 bit 0 sets
 * HW-VERIFY(mcan): in external loopback (TEST.LBCK = 1, CCCR.MON = 0) with TEST.TX = 2 or 3 a Tx request completes (TXBTO set, the frame in the node's own Rx FIFO) and nothing is sent on the bus; TI: TRM SPRUJ52E 12.4.4.1.2 lists external loopback as not supported, 12.4.4.3.3.9 gives the TX pin a constant level; silent on the two together; check: MCU_MCAN0 as above with CCCR = 0x80, TEST = 0x70, a Tx buffer and TXBAR = 0x1: read TXBTO and RXF0S 0x405280A4 and watch `candump` on the second node (nothing)
 */
static unsigned m_can_tx_pin_forced(MCanState *s)
{
    unsigned tx = field(s->regs[R_TEST], TEST_TX_SH, 2);

    if (!(s->regs[R_CCCR] & CCCR_TEST) || tx < 2 ||
        (m_can_loopback(s) && (s->regs[R_CCCR] & CCCR_MON))) {
        return 0;
    }
    return tx;
}

static void m_can_update_tx_pin(MCanState *s)
{
    if (s->bus_client.bus) {
        can_bus_client_set_dominant(&s->bus_client, m_can_tx_pin_dominant(s));
    }
}

static bool m_can_bus_held(MCanState *s)
{
    return s->bus_client.bus && can_bus_held_dominant(&s->bus_client) &&
           !(m_can_loopback(s) && (s->regs[R_CCCR] & CCCR_MON));
}

/*
 * Another node holds the bus dominant: no node sees the bus idle, so none
 * starts a frame (requests stay pending); each sees a stuff error after
 * six dominant bits and then counts REC + 8 per eight more (ISO
 * 11898-1:2015 12.1.4.2 rules b and f) up to error passive, which the
 * model reaches at once. No transmit errors, so no bus-off.
 * HW-VERIFY(mcan): while another node drives the bus dominant (TEST.TX = 2) an active node reads PSR.LEC = 1 (stuff error), IR.PEA, its REC at the error passive level (ECR.RP = 1, PSR.EP = 1), keeps its Tx requests pending and does not go bus-off; TI: 12.4.4.3.3.9 says only that the TX pin can drive a constant dominant value and that this interferes with all CAN protocol functions, silent on what the other nodes read; check: two MCANs on a bus, set CCCR.TEST and TEST.TX = 2 on one, request a frame on the other, read its PSR, ECR, IR and TXBRP after 10 ms
 */
static void m_can_dominant_error(MCanState *s)
{
    s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_STUFF;
    m_can_set_ir(s, IR_PEA);
    if (s->rec < 128) {
        m_can_counters(s, s->tec, 128, true);
    }
    m_can_update_irq(s);
}

static bool m_can_bus_listening(MCanState *s)
{
    /*
     * loopback: the RX pin is disconnected (TRM 12.4.4.3.3.9.1); Bus_Off
     * (also while it recovers): no part in the bus traffic
     */
    return !(s->regs[R_CCCR] & (CCCR_INIT | CCCR_CCE)) &&
           !(s->regs[R_PSR] & PSR_BO) && !m_can_loopback(s);
}

/*
 * can-bus destroys_frame: an error active classic node answers an FD frame
 * with an active error flag, which destroys the frame for every node; the
 * sender sees a bit error (m_can_tx_one()). Not in restricted operation or
 * bus monitoring ("it does not send dominant bits", TRM 12.4.4.3.3.5,
 * 12.4.4.3.3.6), and an error passive node's flag is recessive.
 */
static bool m_can_destroys_frame(CanBusClientState *client,
                                 const qemu_can_frame *f)
{
    MCanState *s = container_of(client, MCanState, bus_client);

    if (!m_can_bus_listening(s) || (f->can_id & QEMU_CAN_ERR_FLAG) ||
        (s->regs[R_CCCR] & (CCCR_ASM | CCCR_MON)) ||
        (s->regs[R_PSR] & PSR_EP)) {
        return false;
    }
    if (m_can_rate_differs(s)) {
        m_can_rate_error(s, f);
        return true;
    }
    if (m_can_data_rate_differs(s, f)) {
        m_can_data_rate_error(s, f, true);
        return true;
    }
    if (!(f->flags & QEMU_CAN_FRMF_TYPE_FD) ||
        (s->regs[R_CCCR] & CCCR_FDOE)) {
        return false;
    }
    m_can_fd_at_classic(s, f);
    return true;
}

/* One frame into the RX handler; true if this node takes part (ACK). */
static bool m_can_rx_frame(MCanState *s, const qemu_can_frame *f)
{
    static const char *const where[] = {
        "fifo0", "fifo1", "buffer", "reject", "priority"
    };
    bool xtd = f->can_id & QEMU_CAN_EFF_FLAG;
    bool fd = f->flags & QEMU_CAN_FRMF_TYPE_FD;
    bool brs = fd && (f->flags & QEMU_CAN_FRMF_BRS);
    bool rtr = !fd && (f->can_id & QEMU_CAN_RTR_FLAG);
    uint32_t id = f->can_id & (xtd ? QEMU_CAN_EFF_MASK : QEMU_CAN_SFF_MASK);
    unsigned len, dlc, buf = 0;
    uint32_t r0, r1, psr;
    int fidx, dest, idx = -1;
    unsigned fe;
    bool prio, ndat_skip;

    if ((s->regs[R_CCCR] & (CCCR_INIT | CCCR_CCE)) ||
        (s->regs[R_PSR] & PSR_BO)) {
        return false;   /* Bus_Off recovery: neither stored nor acknowledged */
    }
    if (f->can_id & QEMU_CAN_ERR_FLAG) {
        return true;
    }
    if (m_can_rate_differs(s)) {
        /* error passive, restricted or monitoring: the stuff error alone */
        m_can_rate_error(s, f);
        return false;
    }
    if (fd && !(s->regs[R_CCCR] & CCCR_FDOE)) {
        /*
         * A classic node that sends no error frame (error passive, or in
         * restricted operation or bus monitoring, m_can_destroys_frame())
         * still sees the form error; it doesn't acknowledge.
         */
        m_can_fd_at_classic(s, f);
        return false;
    }
    if (m_can_data_rate_differs(s, f)) {
        /* error passive, restricted or monitoring: the data-phase error */
        m_can_data_rate_error(s, f, false);
        return false;
    }
    len = fd ? MIN(f->can_dlc, 64) : MIN(f->can_dlc, 8);
    dlc = fd ? can_len2dlc(len) : len;
    if (fd) {
        len = can_dlc2len(dlc);
    } else if (len == 8) {
        /* a classic DLC 9-15 is stored as received (TRM Table 12-371) */
        dlc += field(f->flags, QEMU_CAN_FRMF_LEN8_DLC_SHIFT, 3);
    }
    if (s->bitrate_timing) {
        /* receiving for the frame's bus time (PSR.ACT = 10) */
        s->rx_busy_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                        m_can_bus_ns(s, fd, brs, xtd, rtr ? 0 : len);
    }
    /*
     * A valid frame: LEC (DLEC for FD with BRS) = 0, no error; RFDF, RBRS,
     * RESI "independent of acceptance filtering" (Bosch's PSR); REC - 1
     * (a REC at the passive level goes back to 127, ISO 11898-1 12.1.4.2
     * rule h: "between 119 and 127").
     */
    psr = s->regs[R_PSR] & ~m_can_lec_ok(brs);
    if (fd) {
        psr = (psr & ~(PSR_RBRS | PSR_RESI)) | PSR_RFDF |
              (brs ? PSR_RBRS : 0) |
              ((f->flags & QEMU_CAN_FRMF_ESI) ? PSR_RESI : 0);
    }
    s->regs[R_PSR] = psr;
    if (s->rec) {
        m_can_counters(s, s->tec, s->rec >= 128 ? 127 : s->rec - 1, false);
    }
    dest = m_can_filter(s, id, xtd, rtr, &fidx, &buf, &prio, &fe,
                        &ndat_skip);
    if (s->regs[R_CCCR] & CCCR_INIT) {
        /*
         * An uncorrected message RAM error met on a filter element
         * (IR.BEU, m_can_ram_ecc_error()) stopped the node: the frame is
         * not stored.
         * HW-VERIFY(mcan): a frame whose acceptance filtering meets an uncorrected message RAM error (IR.BEU, CCCR.INIT set) is not stored, and the model acknowledges it (the core was in Normal operation when it arrived); TI: workbook MCAN_CORE_IR[21] says only that the error sets CCCR.INIT "to avoid transmission of corrupted data", silent on the frame under reception; check: MCAN0 in loopback with a second node, a standard filter at SIDFC.FLSSA, ECC_CTRL 0x02A78014 = 0x1F7 (FORCE_DED, FORCE_N_ROW, ERROR_ONCE) after selecting RAM 0 (ECC_VECTOR 0x02A78008 = 0), send a matching frame from the other node: RXF0S fill level 0 and IR.BEU set means the model is right
         */
        return true;
    }
    r0 = (xtd ? id : id << 18) | (xtd ? EL0_XTD : 0) | (rtr ? EL0_RTR : 0) |
         (fd && (f->flags & QEMU_CAN_FRMF_ESI) ? EL0_ESI : 0);
    r1 = m_can_tsc(s) | (dlc << 16) | (fd ? EL1_FDF : 0) |
         (brs ? EL1_BRS : 0) |
         (fidx < 0 ? EL1_ANMF : (uint32_t)(fidx & 0x7f) << 24);
    switch (dest) {
    case RX_FIFO0:
    case RX_FIFO1:
        idx = m_can_rx_fifo(s, dest, r0, r1, f, len);
        break;
    case RX_BUF:
        idx = m_can_rx_buffer(s, buf, r0, r1, f, len);
        break;
    default:
        break;
    }
    if (prio) {
        /* MSI: 00 no FIFO, 01 message lost, 10 FIFO 0, 11 FIFO 1 */
        unsigned msi = dest == RX_PRIO_ONLY ? 0 : idx < 0 ? 1 : 2 + dest;

        s->regs[R_HPMS] = (xtd ? BIT(15) : 0) | ((fidx & 0x7f) << 8) |
                          (msi << 6) | (idx < 0 ? 0 : idx & 0x3f);
        m_can_set_ir(s, IR_HPM);
    }
    trace_m_can_rx(DEVICE(s)->canonical_path, f->can_id, len, f->flags,
                   where[dest], idx);
    m_can_update_irq(s);
    /*
     * The filter event after the frame is in its Rx Buffer and NDAT is set
     * (12.4.4.3.7.1: "Received frame is stored in Rx Buffer and generation
     * of pulse at filter event pin is performed"): the PDMA copies the
     * buffer on the pulse (10.3.1.2.5.3.2).
     * HW-VERIFY(mcan): the filter event pulse comes after the matching frame is completely stored in its Rx Buffer (NDAT set), and no pulse is given for a frame that is not stored (an element whose Rx Buffer NDAT is set does not match; a debug message A/B/C, SFID2/EFID2[10:9] != 0, is rejected here); TI: 12.4.4.3.2.2 says filters "issue a pulse when a filter match occurs", 12.4.4.3.7.1 lists storing and the pulse as one action, silent on the order and on the debug case; check: on a board, a PDMA_MCAN Rx channel on FE code 0x2 with a one-buffer ping: the copied packet holds the frame just received
     */
    if (dest == RX_BUF && idx >= 0 && fe) {
        m_can_filter_event(s, fe);
    }
    /*
     * Bus Monitoring Mode: the ACK bit "is rerouted internally ... the CAN
     * bus may remain in recessive state" (TRM 12.4.4.3.3.6): no ACK.
     */
    return !(s->regs[R_CCCR] & CCCR_MON);
}

static void m_can_tx_run(MCanState *s);

/* can-bus bus_dominant: another node holds the bus dominant, or lets go */
static void m_can_bus_dominant(CanBusClientState *client, bool held)
{
    MCanState *s = container_of(client, MCanState, bus_client);

    if (held && !m_can_loopback(s)) {
        qemu_irq_pulse(s->rx_dominant);
    }
    if (!held) {
        m_can_tx_run(s);
    } else if (m_can_bus_listening(s)) {
        m_can_dominant_error(s);
    }
}

static bool m_can_can_receive(CanBusClientState *client)
{
    return true;
}

static ssize_t m_can_receive(CanBusClientState *client,
                             const qemu_can_frame *frames, size_t cnt)
{
    MCanState *s = container_of(client, MCanState, bus_client);
    bool ack = false;

    /*
     * Internal loopback: "RX pin is disconnected from the MCAN module" (TRM
     * 12.4.4.3.3.9.1); external loopback likewise (Bosch: "the actual value
     * of the CAN RX input pin is disregarded").
     * HW-VERIFY(mcan): in external loopback (TEST.LBCK = 1, CCCR.MON = 0) frames from other nodes on the bus are not received or acknowledged; TI: 12.4.4.1.2 lists external loopback as not supported, 12.4.4.3.3.9.1 describes internal loopback only; check: put MCAN A in external loopback, send a frame from MCAN B on the same bus, read A's RXF0S and B's PSR.LEC
     */
    if (m_can_loopback(s)) {
        return 0;
    }
    /* the start of frame: dominant on the RX pin (a wakeup event) */
    qemu_irq_pulse(s->rx_dominant);
    if (s->tie_rx_drop && cnt) {
        /*
         * The other sender's frame of a tie (m_can_tie_start()): ours went
         * out with it, or our bit error stopped us; the bus is busy for it.
         */
        bool fd = frames[0].flags & QEMU_CAN_FRMF_TYPE_FD;

        s->tie_rx_drop = false;
        if (s->bitrate_timing) {
            s->rx_busy_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                m_can_bus_ns(s, fd, frames[0].flags & QEMU_CAN_FRMF_BRS,
                             frames[0].can_id & QEMU_CAN_EFF_FLAG,
                             (frames[0].can_id & QEMU_CAN_RTR_FLAG) ? 0 :
                             MIN(frames[0].can_dlc, fd ? 64 : 8));
        }
        return 0;
    }
    for (size_t i = 0; i < cnt; i++) {
        ack |= m_can_rx_frame(s, &frames[i]);
    }
    return ack ? 1 : 0;
}

/*
 * QEMU-only back-pressure (property rx-hold=on; off by default, j784s4's
 * rule: TI's documented SoC behaviour is the default, and holding a
 * peer's frame is a property of the bus, outside the SoC). On a
 * real bus every node acknowledges a valid frame whether or not it has
 * room to store it, and a frame that finds its Rx FIFO full in blocking
 * mode "is rejected and the message lost condition is signalled by
 * MCAN_RXFnS[25] RFnL = 1" (TRM SPRUJ52E 12.4.4.3.7.2.1); a frame for an
 * Rx Buffer whose NDAT is still set "is locked against updates"
 * (12.4.4.3.7.3) and goes on through the filter list. That holds when the
 * reader keeps up with the bus, as an A72 does; a QEMU vCPU under load
 * (MTTCG, j784s4's stress test 2d) can be far slower, and the bus runs
 * at line rate on the virtual clock: 109 210 of 134 500 frames were lost
 * that way. With rx-hold=on a sender asks first (can_bus_frame_held()): while every
 * node that would store the frame is full, it keeps the frame pending in
 * its Tx buffer (TXBRP stays set, no error counted, as a bus where the
 * frame is never started) and tries again when a receiver makes room
 * (RXFnA, NDAT, CCCR written: m_can_rx_room_freed()) or a frame time
 * later. With rx-hold off (the default) the receiver says NONE and
 * frames are lost as on the board.
 *
 * What counts as full: the frame's FIFO in blocking mode at its size, or
 * nothing to store it in because an Rx Buffer that matched still has
 * NDAT set (the frame would be rejected or find a full FIFO). Never full:
 * a node in INIT or CCE (bus-off sets INIT), in loopback, a classic node
 * and an FD frame, a frame its filters reject or only flag (SFEC/EFEC
 * 3 or 4), a FIFO of size 0 (RFnL: holding would never end), a FIFO in
 * overwrite mode (FnOM = 1, it always stores). A held frame is sent
 * anyway after rx-hold-max-ms (0: no limit), so two guests that each
 * wait for their own transmission before reading their FIFO can't stall
 * each other for good; then the full receivers lose it as on the board.
 * HW-VERIFY(mcan): QEMU-only, not hardware, opt-in: with rx-hold=on a frame is held in its sender's Tx buffer (TXBRP set, no TEC change, PSR.LEC unchanged) while every MCAN that would store it has its Rx FIFO full or its Rx Buffer locked by NDAT, so no frame is lost to a slow reader; TI: 12.4.4.3.7.2.1 says the frame is rejected with RFnL set and 12.4.4.3.7.3 that a locked buffer doesn't match, and CAN acknowledgement doesn't depend on storing (ISO 11898-1); check: on a board, two MCANs at 500 kbit/s, the receiver's RXF0C size 3 and nobody reading it, send 4 frames: the 4th leaves the sender (TXBTO set) and the receiver's RXF0S.RF0L sets, which the default (rx-hold off) models
 */
static CanBusRxRoom m_can_rx_room(CanBusClientState *client,
                                  const qemu_can_frame *f)
{
    MCanState *s = container_of(client, MCanState, bus_client);
    bool xtd = f->can_id & QEMU_CAN_EFF_FLAG;
    bool fd = f->flags & QEMU_CAN_FRMF_TYPE_FD;
    bool rtr = !fd && (f->can_id & QEMU_CAN_RTR_FLAG);
    uint32_t id = f->can_id & (xtd ? QEMU_CAN_EFF_MASK : QEMU_CAN_SFF_MASK);
    unsigned buf = 0, fe, size;
    bool prio, ndat_skip;
    uint32_t c;
    int fidx, dest;

    if (!s->rx_hold || !m_can_bus_listening(s) ||
        (f->can_id & QEMU_CAN_ERR_FLAG) ||
        (fd && !(s->regs[R_CCCR] & CCCR_FDOE))) {
        return CAN_BUS_RX_NONE;
    }
    s->rx_probe = true;
    dest = m_can_filter(s, id, xtd, rtr, &fidx, &buf, &prio, &fe,
                        &ndat_skip);
    s->rx_probe = false;
    switch (dest) {
    case RX_FIFO0:
    case RX_FIFO1:
        c = s->regs[dest ? R_RXF1C : R_RXF0C];
        size = MIN(field(c, 16, 7), 64);
        if (size == 0) {
            return ndat_skip ? CAN_BUS_RX_FULL : CAN_BUS_RX_NONE;
        }
        if ((c & BIT(31)) || s->rxf_fill[dest] < size) {
            return CAN_BUS_RX_ROOM;
        }
        return CAN_BUS_RX_FULL;
    case RX_BUF:
        return CAN_BUS_RX_ROOM;
    default:
        return ndat_skip ? CAN_BUS_RX_FULL : CAN_BUS_RX_NONE;
    }
}

/* can-bus rx_room_freed: another node made room; a held frame goes now */
static void m_can_rx_room_freed(CanBusClientState *client,
                                CanBusClientState *from)
{
    MCanState *s = container_of(client, MCanState, bus_client);

    if (s->tx_held) {
        /* from the timer, not here: the other node is inside its write */
        timer_mod(s->tx_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    }
}

static void m_can_room_freed(MCanState *s)
{
    if (s->bus_client.bus) {
        can_bus_client_rx_room_freed(&s->bus_client);
    }
}

/* ---- TX ---- */

static unsigned m_can_ndtb(MCanState *s)
{
    return MIN(field(s->regs[R_TXBC], 16, 6), 32);
}

static unsigned m_can_tfqs(MCanState *s)
{
    return MIN(field(s->regs[R_TXBC], 24, 6), 32 - m_can_ndtb(s));
}

static uint32_t m_can_fq_mask(MCanState *s)
{
    return m_can_buf_mask(m_can_ndtb(s), m_can_tfqs(s));
}

static bool m_can_queue_mode(MCanState *s)
{
    return s->regs[R_TXBC] & BIT(30);
}

static uint32_t m_can_txb_addr(MCanState *s, unsigned b)
{
    unsigned dsz = m_can_data_size[s->regs[R_TXESC] & 7];

    return (s->regs[R_TXBC] & 0xfffc) + b * (8 + dsz);
}

/*
 * The Tx Handler's read of Tx buffer b: the whole element (T0, T1 and
 * the TXESC data field) must lie in the 4352-word RAM. A read the RAM
 * cannot serve is TRM 12.4.4.3.3.5's "Tx Handler was not able to read
 * data from the Message RAM in time" (IR.MRAF, sheet 155 IR[17]): the
 * transmission is aborted and the node enters Restricted Operation
 * (CCCR.ASM set by hardware), left only by the host resetting ASM.
 * HW-VERIFY(mcan): a Tx buffer element (T0, T1 and its TXESC.TBDS data field) that does not fit in the 4352-word message RAM is a Tx Handler read failure: on its transmission scan IR.MRAF and CCCR.ASM are set, nothing goes on the bus, its TXBRP bit stays set (TXBTO and TXBCF unchanged) and it is sent only after the host clears ASM; TI: TRM 12.4.4.3.3.5 and sheet 155 IR.MRAF name a Tx Handler read "not in time", which aborts the transmission and sets ASM, and 12.4.4.3.10.1 says the module does not check the Message RAM configuration; neither names a configuration past the RAM nor what happens to the request; check: MCAN0 with a second node: TXBC.TBSA = 0x43F8 (one dedicated buffer, TXESC = 7: its data field from word 4352 on), CCCR = 0, write T0/T1 and TXBAR = 1, read IR (bit 17), CCCR (bit 2), TXBRP and the other node's RXF0S
 */
static bool m_can_tx_ram_fail(MCanState *s, unsigned b)
{
    unsigned dsz = m_can_data_size[s->regs[R_TXESC] & 7];

    return m_can_txb_addr(s, b) + 8 + dsz > s->mram_size;
}

/*
 * Local priority among this node's pending buffers: lowest Message ID first
 * (standard before extended of the same base ID), then the lowest buffer.
 */
static uint64_t m_can_tx_key(MCanState *s, unsigned b)
{
    uint32_t t0 = m_can_ram_rd(s, m_can_txb_addr(s, b));

    if (t0 & EL0_XTD) {
        return ((uint64_t)field(t0, 0, 29) << 1 | 1) << 6 | b;
    }
    return ((uint64_t)field(t0, 18, 11) << 19) << 6 | b;
}

/*
 * The arbitration field of buffer b's frame in bus order (ISO 11898-1),
 * dominant 0, lower wins on the bus: base ID, then RTR (standard) or SRR
 * (extended, recessive), IDE, the 18 extension bits and the extended
 * frame's RTR. So a data frame goes before a remote frame of the same ID,
 * a standard frame before an extended one of the same base ID. A buffer
 * with RTR goes out as a classic remote frame even with FDF
 * (m_can_tx_frame()); FD data frames send RRS dominant.
 */
static uint64_t m_can_arb_field(MCanState *s, unsigned b)
{
    uint32_t t0 = m_can_ram_rd(s, m_can_txb_addr(s, b));
    uint64_t rtr = !!(t0 & EL0_RTR);

    if (t0 & EL0_XTD) {
        return (uint64_t)field(t0, 18, 11) << 20 | 1 << 19 | 1 << 18 |
               (uint64_t)field(t0, 0, 18) << 1 | rtr;
    }
    return (uint64_t)field(t0, 18, 11) << 20 | rtr << 19;
}

static uint32_t m_can_txfqs(MCanState *s)
{
    unsigned ndtb = m_can_ndtb(s), tfqs = m_can_tfqs(s);
    uint32_t pend = s->regs[R_TXBRP] & m_can_fq_mask(s);
    unsigned freel = tfqs - ctpop32(pend), put = 0;

    if (tfqs == 0) {
        return 0;
    }
    if (m_can_queue_mode(s)) {
        for (put = ndtb; put < ndtb + tfqs && (pend & BIT(put)); put++) {
            ;
        }
        /* Bosch: TFFL and TFGI read 0 in queue mode (TXBC.TFQM = 1) */
        return (freel ? 0 : BIT(21)) | (freel ? put << 16 : 0);
    }
    return (freel ? 0 : BIT(21)) | (s->txf_put << 16) | (s->txf_get << 8) |
           freel;
}

/*
 * A Tx Event FIFO element (TRM Table 12-373): E0 the transmitted ID, XTD,
 * RTR and ESI; E1 MM from the buffer, ET 01 (Tx event) or 10
 * ("transmission in spite of cancellation (always set for transmissions
 * in DAR mode)"), FDF, BRS and DLC as transmitted, TXTS.
 */
static void m_can_tx_event(MCanState *s, uint32_t e0, uint32_t e1)
{
    uint32_t c = s->regs[R_TXEFC];
    unsigned size = MIN(field(c, 16, 6), 32), wm = field(c, 24, 6);
    unsigned et = (s->regs[R_CCCR] & CCCR_DAR) ? 2 : 1;

    if (size == 0) {
        /* TEFL: a write to a Tx Event FIFO of size zero sets it as well */
        m_can_set_ir(s, IR_TEFL);
        return;
    }
    if (s->tef_fill >= size) {
        m_can_set_ir(s, IR_TEFL);
        return;
    }
    m_can_ram_wr(s, (c & 0xfffc) + s->tef_put * 8, e0);
    m_can_ram_wr(s, (c & 0xfffc) + s->tef_put * 8 + 4,
                 (e1 & 0xff3f0000) | (et << 22) | m_can_tsc(s));
    s->tef_put = (s->tef_put + 1) % size;
    s->tef_fill++;
    m_can_set_ir(s, IR_TEFN);
    m_can_toc_fifo(s, 1, s->tef_fill);
    if (wm && s->tef_fill == wm) {
        m_can_set_ir(s, IR_TEFW);
    }
    if (s->tef_fill == size) {
        m_can_set_ir(s, IR_TEFF);
    }
}

/*
 * The frame in Tx buffer b as it goes on the bus (TRM Table 12-369 and
 * Table 12-372): FD only with CCCR.FDOE, BRS only with CCCR.BRSE too, a
 * remote frame (RTR) always classic "even if the MCAN_CCCR[8] FDOE bit
 * enables the transmission in CAN FD format"; ESI recessive if the
 * buffer's ESI or the node is error passive.
 */
static void m_can_tx_frame(MCanState *s, unsigned b, qemu_can_frame *f,
                           uint32_t *e0, uint32_t *e1)
{
    uint32_t addr = m_can_txb_addr(s, b), cccr = s->regs[R_CCCR];
    uint32_t t0 = m_can_ram_rd(s, addr), t1 = m_can_ram_rd(s, addr + 4);
    unsigned dsz = m_can_data_size[s->regs[R_TXESC] & 7];
    unsigned dlc = field(t1, 16, 4);
    bool rtr = t0 & EL0_RTR;
    bool fd = (t1 & EL1_FDF) && (cccr & CCCR_FDOE) && !rtr;
    bool xtd = t0 & EL0_XTD;

    memset(f, 0, sizeof(*f));
    f->can_id = xtd ? (field(t0, 0, 29) | QEMU_CAN_EFF_FLAG) :
                      field(t0, 18, 11);
    if (fd) {
        f->flags = QEMU_CAN_FRMF_TYPE_FD;
        if ((t1 & EL1_BRS) && (cccr & CCCR_BRSE)) {
            f->flags |= QEMU_CAN_FRMF_BRS;
        }
        if ((t0 & EL0_ESI) || (s->regs[R_PSR] & PSR_EP)) {
            f->flags |= QEMU_CAN_FRMF_ESI;
        }
        f->can_dlc = can_dlc2len(dlc);
    } else {
        f->can_dlc = MIN(dlc, 8);
        if (dlc > 8) {
            f->flags |= (dlc - 8) << QEMU_CAN_FRMF_LEN8_DLC_SHIFT;
        }
        if (rtr) {
            f->can_id |= QEMU_CAN_RTR_FLAG;
        }
    }
    if (!rtr) {
        for (unsigned i = 0; i < f->can_dlc; i++) {
            /* beyond the element's data field: padding 0xCC (Bosch) */
            f->data[i] = i < dsz ?
                extract32(m_can_ram_rd(s, addr + 8 + (i & ~3u)),
                          (i & 3) * 8, 8) : 0xcc;
        }
    }
    *e0 = (t0 & (EL0_XTD | EL0_RTR | 0x1fffffff)) |
          ((f->flags & QEMU_CAN_FRMF_ESI) ? EL0_ESI : 0);
    *e1 = (t1 & 0xff0f0000) | (fd ? EL1_FDF : 0) |
          ((f->flags & QEMU_CAN_FRMF_BRS) ? EL1_BRS : 0);
}

/* timing=bitrate: bus time of the frame in buffer b, ns */
static int64_t m_can_frame_ns(MCanState *s, unsigned b)
{
    qemu_can_frame f;
    uint32_t e0, e1;

    m_can_tx_frame(s, b, &f, &e0, &e1);
    return m_can_bus_ns(s, f.flags & QEMU_CAN_FRMF_TYPE_FD,
                        f.flags & QEMU_CAN_FRMF_BRS,
                        f.can_id & QEMU_CAN_EFF_FLAG,
                        (f.can_id & QEMU_CAN_RTR_FLAG) ? 0 : f.can_dlc);
}

/*
 * A transmission that failed on the bus: retransmitted (false: it stays
 * pending), or with DAR dropped as cancelled (TRM 12.4.4.3.3.7.1).
 */
static bool m_can_tx_failed(MCanState *s, unsigned b)
{
    if (!(s->regs[R_CCCR] & CCCR_DAR)) {
        return false;
    }
    s->regs[R_TXBRP] &= ~BIT(b);
    s->regs[R_TXBCF] |= BIT(b);
    if (s->regs[R_TXBCIE] & BIT(b)) {
        m_can_set_ir(s, IR_TCF);
    }
    return true;
}

/* Transmit buffer b; false if it stays pending (no ACK). */
static bool m_can_tx_one(MCanState *s, unsigned b)
{
    uint32_t cccr = s->regs[R_CCCR], e0, e1;
    qemu_can_frame f;
    bool fd, brs, acked = false;
    int tie = s->tie;

    s->tie = M_CAN_TIE_NONE;
    m_can_tx_frame(s, b, &f, &e0, &e1);
    if (s->regs[R_CCCR] & CCCR_INIT) {
        /*
         * An uncorrected message RAM error met on the buffer (IR.BEU,
         * m_can_ram_ecc_error()) set INIT so that no corrupted data
         * goes out (workbook MCAN_CORE_IR[21]): not sent.
         * HW-VERIFY(mcan): a Tx buffer whose read meets an uncorrected message RAM error is not sent and its request stays pending (MCAN_TXBRP bit set, no TXBTO, no Tx event); TI: workbook MCAN_CORE_IR[21] BEU (an uncorrected message RAM bit error sets MCAN_CCCR[0] INIT to 1, so no corrupted data is sent), silent on TXBRP; check: MCAN0 on a bus with a second node and candump there: write a frame to Tx buffer 0, select RAM 0 (ECC_VECTOR 0x02A78008 = 0), ECC_CTRL 0x02A78014 = 0x1F7, TXBAR 0x027010D0 = 1: nothing on the bus, MCAN_IR 0x02701050 bit 21 and CCCR bit 0 set, TXBRP 0x027010CC bit 0 still set means the model is right
         */
        return false;
    }
    if (!m_can_loopback(s) && m_can_tx_pin_forced(s) == 3) {
        /*
         * TX pin constantly recessive: the frame's dominant start of frame
         * is read back recessive (m_can_tx_pin_forced()'s comment and
         * HW-VERIFY mark); nothing is sent.
         */
        s->tx_held = false;
        s->tx_held_since = -1;
        s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_BIT0;
        m_can_set_ir(s, IR_PEA);
        m_can_counters(s, s->tec + 8, s->rec, true);
        return m_can_tx_failed(s, b);
    }
    if (!m_can_loopback(s) && s->bus_client.bus && tie < 0 &&
        can_bus_frame_held(&s->bus_client, &f, 1)) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

        if (!s->tx_held || s->tx_held_since < 0) {
            s->tx_held_since = now;
        }
        if (!s->rx_hold_max_ms ||
            now - s->tx_held_since < (int64_t)s->rx_hold_max_ms * SCALE_MS) {
            /* m_can_rx_room(): pending, tried again when room is made */
            if (!s->tx_held) {
                trace_m_can_tx_held(DEVICE(s)->canonical_path, b, f.can_id);
            }
            s->tx_held = true;
            return false;
        }
    }
    s->tx_held = false;
    s->tx_held_since = -1;
    fd = f.flags & QEMU_CAN_FRMF_TYPE_FD;
    brs = f.flags & QEMU_CAN_FRMF_BRS;
    trace_m_can_tx(DEVICE(s)->canonical_path, b, f.can_id, f.can_dlc,
                   f.flags);
    if (tie == CAN_BUS_TIE_BIT1) {
        /*
         * Started together with a frame of the same arbitration field that
         * differs later (m_can_tie_start()): bit error, retransmitted.
         * HW-VERIFY(mcan): two MCANs that start frames of the same identifier with different data together both read PSR.LEC = 4 (Bit1Error) and TEC + 8 per try while the node sending recessive at the first differing bit is error active, both retrying, until that node goes error passive: its passive error flag then lets the other frame complete; TI: silent (TRM SPRUJ52E 12.4.4 does not cover two senders of one identifier; ISO 11898-1 bit error and error flag rules), the sender of the dominant bit may read a stuff error (LEC 1) instead; check: two MCANs and a third node on a bus, the same standard ID with data 11h and 12h requested on both while the third node's frame is on the bus, read PSR and ECR of both after each frame time
         */
        s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_BIT1;
        m_can_set_ir(s, IR_PEA);
        m_can_counters(s, s->tec + 8, s->rec, true);
        return m_can_tx_failed(s, b);
    }
    if (fd && (s->regs[R_DBTP] & DBTP_TDC)) {
        /*
         * PSR.TDCV: the measured TX-to-RX delay (0: no transceiver) plus
         * TDCR.TDCO, the measurement ending no earlier than TDCR.TDCF, at
         * most 127 mtq (TRM 12.4.4.3.3.4.2); a reading of the TRM.
         * HW-VERIFY(mcan): after an FD frame sent with DBTP.TDC = 1, PSR.TDCV reads max(TDCR.TDCO, TDCR.TDCF), at most 127, the measured loop delay taken as 0; TI: 12.4.4.3.3.4.2 gives TDCV as the measured transmitter delay plus TDCO with TDCF as the earliest end of the measurement, the real delay depends on the transceiver; check: send an FD frame with BRS and TDC on a board with a transceiver and read PSR[22:16] for a few TDCO and TDCF values
         */
        uint32_t tdcr = s->regs[R_TDCR];
        uint32_t tdcv = MIN(MAX(field(tdcr, 8, 7), field(tdcr, 0, 7)), 127);

        s->regs[R_PSR] = deposit32(s->regs[R_PSR], PSR_TDCV_SH, 7, tdcv);
    }

    if (m_can_loopback(s)) {
        m_can_rx_frame(s, &f);
        acked = true;
        if (!(cccr & CCCR_MON) && s->bus_client.bus &&
            !m_can_tx_pin_forced(s)) {
            can_bus_client_send(&s->bus_client, &f, 1);
        }
    } else if (tie == CAN_BUS_TIE_SENT || tie == CAN_BUS_TIE_NOACK) {
        /* the other sender put the same frame on the bus with ours */
        acked = tie == CAN_BUS_TIE_SENT;
    } else if (s->bus_client.bus) {
        ssize_t r;

        s->data_phase_destroyed = false;
        r = can_bus_client_send(&s->bus_client, &f, 1);

        acked = r > 0;
        if (r == CAN_BUS_SEND_ERROR_FRAME && s->data_phase_destroyed) {
            /*
             * An FD receiver's error flag in the data phase (a data bit
             * rate it can't follow, m_can_data_rate_differs()): the event
             * goes to DLEC with IR.PED (sheet 155 PSR.LEC note, IR.PED),
             * TEC + 8, retransmitted.
             */
            s->data_phase_destroyed = false;
            s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_DLEC) |
                             (PSR_LEC_BIT1 << 8);
            m_can_set_ir(s, IR_PED);
            m_can_counters(s, s->tec + 8, s->rec, true);
            return m_can_tx_failed(s, b);
        }
        if (r == CAN_BUS_SEND_ERROR_FRAME) {
            /*
             * Another node's error frame destroyed the frame (an FD frame at
             * a classic node, TRM 12.4.4.3.3.3): the transmitter reads
             * dominant where it sent recessive, TEC + 8 (ISO 11898-1:2015
             * 12.1.4.2 rule c), and retransmits.
             * HW-VERIFY(mcan): the sender of an FD frame that a classic node destroys with its error frame reads PSR.LEC = 4 (Bit1Error), TEC + 8 per try, and goes bus-off after 32 tries if the classic node stays error active; TI: 12.4.4.3.3.3 says only that the classic node transmits an error frame, silent on what the sender reads; check: two MCANs on a bus, receiver with CCCR.FDOE = 0, send one FD frame and read the sender's PSR, ECR and TXBRP
             */
            s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_BIT1;
            m_can_set_ir(s, IR_PEA);
            m_can_counters(s, s->tec + 8, s->rec, true);
            return m_can_tx_failed(s, b);
        }
    }
    if (!acked && !s->force_ack && s->no_ack_error) {
        /*
         * ACK error: TEC + 8, except an error passive transmitter's ACK
         * error (ISO 11898-1:2015 12.1.4.2 rule c, exception 1), so TEC
         * stops at 128.
         */
        s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_ACK;
        m_can_set_ir(s, IR_PEA);
        if (s->tec < 128) {
            m_can_counters(s, s->tec + 8, s->rec, true);
        }
        return m_can_tx_failed(s, b);
    }
    /* success: LEC (DLEC with BRS) 0, TEC - 1 */
    s->regs[R_PSR] &= ~m_can_lec_ok(brs);
    if (s->tec) {
        m_can_counters(s, s->tec - 1, s->rec, false);
    }
    s->regs[R_TXBRP] &= ~BIT(b);
    s->regs[R_TXBTO] |= BIT(b);
    if (s->regs[R_TXBTIE] & BIT(b)) {
        m_can_set_ir(s, IR_TC);
    }
    if (m_can_ram_rd(s, m_can_txb_addr(s, b) + 4) & EL1_EFC) {
        m_can_tx_event(s, e0, e1);
    }
    /*
     * TX DMA request k (Extension Interface, TRM SPRUJ52E 12.4.4.3.2.2): a
     * high pulse says a pending message (MCAN_TXBRP) went out; the PDMA then
     * refills Tx Buffer k and writes
     * TXBAR (10.3.1.2.4.4.2). Only buffers 0-2 have one (5.5.22.1). Last,
     * after TXBRP/TXBTO and the Tx event element, which still reads the
     * buffer's EFC and MM: a refill on the pulse can't change them.
     * HW-VERIFY(mcan): TX DMA request k pulses only when Tx Buffer k (0-2) is transmitted successfully (TXBTO set), whether the buffer is a dedicated one or a Tx FIFO/queue element; no pulse on a cancellation (TXBCF) or a DAR failure; TI: 12.4.4.3.2.2 (the pulse marks a pending TXBRP message sent), silent on cancellation, DAR and FIFO/queue elements; check: on a board, PDMA_MCAN Tx channel 0x8000 with two packets queued, cancel buffer 0 by TXBCR: the second packet must not be written into it
     */
    if (b < 3) {
        qemu_irq_pulse(s->tx_dma[b]);
    }
    return true;
}

/*
 * CCCR.CSR: INIT and then CSA are set once every pending transfer request
 * is done and the CAN bus is idle (workbook sheet 155 CCCR.CSR). The clock
 * stop request input (from the wrapper:
 * the PSC's request or a graceful debug suspend) takes the same way and
 * is acknowledged on the clock stop acknowledge output instead of CSA
 * (TRM SPRUJ52E 12.4.4.3.3.8: CSA "in case of Software source", the
 * acknowledge signal "in case of PSC source").
 * HW-VERIFY(mcan): a clock stop requested by the PSC (or by a graceful debug suspend) sets CCCR.INIT once the pending Tx requests are done and the bus is idle and asserts only the clock stop acknowledge output: CCCR.CSA stays 0 (CCCR.CSR reads 1 while the request is active); a host write of INIT = 0 while it is acknowledged leaves INIT set; TI: TRM SPRUJ52E 12.4.4.3.3.8 gives the acknowledge "to the PSC (in case of PSC source)" and CSA "(in case of Software source)", says the core "will go and stay Idle" (12.4.4.3.3.8.1); Bosch's M_CAN manual sets CSA with the acknowledge for both sources; check: MCU_MCAN0 (core 0x40528000) with CCCR = 0x0 (running, bus idle), switch its module off over TISCI (device MCU_MCAN0, SET_DEVICE with the module's clock stop) with JTAG attached and read CCCR 0x40528018 before the clock goes: 0x11 (CSR, INIT) is the model, 0x19 (CSA too) is Bosch's
 */
static void m_can_clock_stop_check(MCanState *s)
{
    uint32_t cccr = s->regs[R_CCCR];
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    bool sw = (cccr & CCCR_CSR) && !(cccr & CCCR_CSA);
    bool hw = s->clkstop_req && !s->clkstop_ack;

    if (!sw && !hw) {
        return;
    }
    if (!(cccr & CCCR_INIT) && s->regs[R_TXBRP] &&
        !(cccr & (CCCR_MON | CCCR_ASM))) {
        return;     /* m_can_tx_run() comes back when they are done */
    }
    if (s->bitrate_timing && now < MAX(s->tx_free_ns, s->rx_busy_ns)) {
        timer_mod(s->tx_timer, MAX(s->tx_free_ns, s->rx_busy_ns));
        return;
    }
    s->regs[R_CCCR] |= CCCR_INIT | (sw ? CCCR_CSA : 0);
    m_can_toc_update(s);
    /*
     * INIT set by a clock stop (CSR, the PSC's request or a graceful debug
     * suspend): the TX pin is recessive as for any INIT (TRM 12.4.4.3.3.1),
     * before the acknowledge, and stays so while the acknowledge holds INIT.
     * HW-VERIFY(mcan): a node driving its TX pin dominant by TEST.TX = 2 releases it (recessive) when a clock stop request, from CCCR.CSR, the PSC or a graceful debug suspend, sets CCCR.INIT, keeps it recessive while the clock stop is acknowledged, and drives it dominant again when INIT is cleared (by software or the automatic wakeup) with CCCR.TEST and TEST.TX = 2 still set; its own dominant level does not delay the acknowledge; a debug suspend that is disregarded (MCANSS_CTRL.DBGSUSP_FREE = 1, no clock stop request) leaves the pin as it is; TI: TRM 12.4.4.3.3.8 sets INIT "to prevent any further CAN transfers" and 12.4.4.3.3.1 has the TX pin recessive while INIT is set, neither names the TX pin in power down or suspend; check: MCAN0 with a second node on the bus, CCCR = 0x80 and TEST = 0x40 (the other node counts errors), then set CCCR.CSR: read CCCR (0x99), TEST.RX (1) and that the other node's REC stops rising
     */
    m_can_update_tx_pin(s);
    if (hw) {
        s->clkstop_ack = true;
        qemu_set_irq(s->clkstop_ack_out, 1);
    }
}

/*
 * "clkstop-req" input. Removed: the acknowledge drops at once (TRM
 * 12.4.4.3.3.8: "The MCAN will acknowledge this by resetting the output
 * clock stop acknowledge signal"); INIT stays set until software or the
 * wrapper's automatic wakeup clears it.
 */
static void m_can_clkstop_req_in(void *opaque, int n, int level)
{
    MCanState *s = opaque;

    trace_m_can_clkstop(DEVICE(s)->canonical_path, level, s->clkstop_ack);
    s->clkstop_req = level;
    if (!level && s->clkstop_ack) {
        s->clkstop_ack = false;
        qemu_set_irq(s->clkstop_ack_out, 0);
    }
    m_can_clock_stop_check(s);
    m_can_update_irq(s);
}

/* "suspend" input: debug suspend, auto-clear on read disabled */
static void m_can_suspend_in(void *opaque, int n, int level)
{
    MCanState *s = opaque;

    s->suspend = level;
}

/* the pending request that goes next: lowest ID, the FIFO by its head */
static int m_can_tx_pick(MCanState *s, int *headp)
{
    unsigned ndtb = m_can_ndtb(s), tfqs = m_can_tfqs(s);
    uint32_t fq = m_can_fq_mask(s);
    uint32_t pend = s->regs[R_TXBRP];
    uint64_t best_key = UINT64_MAX;
    int best = -1, head = -1;

    for (unsigned b = 0; b < ndtb + tfqs; b++) {
        bool in_fifo = (fq & BIT(b)) && !m_can_queue_mode(s);

        if (!(pend & BIT(b)) || in_fifo) {
            continue;
        }
        if (m_can_tx_key(s, b) < best_key) {
            best_key = m_can_tx_key(s, b);
            best = b;
        }
    }
    if (!m_can_queue_mode(s) && (pend & fq)) {
        /* FIFO head: first pending from the get index on */
        for (unsigned k = 0; k < tfqs; k++) {
            unsigned b = ndtb + (s->txf_get - ndtb + k) % tfqs;

            if (pend & BIT(b)) {
                head = b;
                break;
            }
        }
        if (head >= 0 && m_can_tx_key(s, head) < best_key) {
            best = head;
        }
    }
    *headp = head;
    return best;
}

/* CanBusClientInfo.arb_ready: the conditions under which m_can_tx_run() sends */
static bool m_can_arb_ready(CanBusClientState *client, int64_t now,
                            uint64_t *key)
{
    MCanState *s = container_of(client, MCanState, bus_client);
    uint32_t cccr = s->regs[R_CCCR];
    int head, best;

    if (!s->bitrate_timing || s->tx_held || m_can_loopback(s) ||
        s->tie != M_CAN_TIE_NONE ||
        (cccr & (CCCR_INIT | CCCR_CCE | CCCR_MON | CCCR_ASM)) ||
        (s->regs[R_PSR] & PSR_BO) || m_can_bus_held(s) ||
        m_can_tx_pin_forced(s) == 2 ||
        now < MAX(s->tx_free_ns, s->rx_busy_ns)) {
        return false;
    }
    best = m_can_tx_pick(s, &head);
    if (best < 0 || m_can_tx_ram_fail(s, best)) {
        return false;
    }
    *key = m_can_arb_field(s, best);
    timer_mod_anticipate(s->tx_timer, now);
    return true;
}

/*
 * A frame as the bus carries it after the arbitration field, dominant 0:
 * FDF (r0/r1), BRS, ESI, DLC, then the data bytes. The first differing bit
 * of two such strings is the first byte memcmp() finds, its highest bit.
 */
static unsigned m_can_tie_key(const qemu_can_frame *f, uint8_t *k)
{
    bool fd = f->flags & QEMU_CAN_FRMF_TYPE_FD;
    unsigned len = fd ? MIN(f->can_dlc, 64) : MIN(f->can_dlc, 8);
    unsigned dlc = fd ? can_len2dlc(len) : len;

    if (!fd && len == 8) {
        dlc += field(f->flags, QEMU_CAN_FRMF_LEN8_DLC_SHIFT, 3);
    }
    k[0] = (fd ? 0x80 : 0) | ((f->flags & QEMU_CAN_FRMF_BRS) ? 0x20 : 0) |
           ((f->flags & QEMU_CAN_FRMF_ESI) ? 0x10 : 0) | dlc;
    if (f->can_id & QEMU_CAN_RTR_FLAG) {
        return 1;
    }
    memcpy(k + 1, f->data, len);
    return 1 + len;
}

/* CanBusClientInfo.tie_frame: the frame m_can_tx_run() is about to send */
static bool m_can_tie_frame(CanBusClientState *client, qemu_can_frame *f,
                            bool *passive)
{
    MCanState *s = container_of(client, MCanState, bus_client);
    uint32_t e0, e1;
    int head, best = m_can_tx_pick(s, &head);

    if (best < 0) {
        return false;
    }
    m_can_tx_frame(s, best, f, &e0, &e1);
    *passive = s->regs[R_PSR] & PSR_EP;
    s->tie_rx_drop = true;
    return true;
}

/* CanBusClientInfo.tie_result: m_can_tx_one() takes it at now */
static void m_can_tie_result(CanBusClientState *client, int result)
{
    MCanState *s = container_of(client, MCanState, bus_client);

    if (result == CAN_BUS_TIE_AGAIN) {
        /* the winners of a tie of three or more (m_can_tie_multi()) */
        s->tie = M_CAN_TIE_NONE;
        s->tie_rx_drop = false;
    } else if (result == CAN_BUS_TIE_BIT1_RX) {
        /* lost; the winners' frame comes later at this time */
        s->tie = CAN_BUS_TIE_BIT1;
        s->tie_rx_drop = true;
    } else {
        s->tie = result;
        s->tie_rx_drop = false;
    }
    timer_mod_anticipate(s->tx_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
}

/*
 * Buffer b and peer's frame start together with the same arbitration
 * field (ISO 11898-1: both go on as transmitters). Equal frames go out
 * once, sent for both. Otherwise at the first differing bit the sender of
 * the recessive bit reads dominant: a bit error. Error active, its error
 * flag destroys the frame and the other sender reads a bit error too;
 * error passive, its flag is recessive and the other frame goes on.
 * Sets this node's outcome (s->tie); returns peer's outcome to give it
 * after our m_can_tx_one() (M_CAN_TIE_AFTER: SENT or NOACK by our ACK),
 * or M_CAN_TIE_NONE when peer has it already.
 */
static int m_can_tie_start(MCanState *s, unsigned b, CanBusClientState *peer)
{
    qemu_can_frame mine, theirs;
    uint8_t km[65], kt[65];
    unsigned lm, lt;
    uint32_t e0, e1;
    bool their_ep;
    int d;

    if (!peer->info->tie_frame(peer, &theirs, &their_ep)) {
        return M_CAN_TIE_NONE;
    }
    m_can_tx_frame(s, b, &mine, &e0, &e1);
    lm = m_can_tie_key(&mine, km);
    lt = m_can_tie_key(&theirs, kt);
    d = memcmp(km, kt, MIN(lm, lt));
    trace_m_can_tie(DEVICE(s)->canonical_path, b, mine.can_id, d);
    if (d == 0) {
        s->tie = CAN_BUS_TIE_SEND;
        return M_CAN_TIE_AFTER;
    }
    if (d < 0) {
        if (their_ep) {
            /* ours goes on; peer keeps ignoring it as a receiver */
            s->tie = CAN_BUS_TIE_SEND;
            return CAN_BUS_TIE_BIT1;
        }
        s->tie = CAN_BUS_TIE_BIT1;
        peer->info->tie_result(peer, CAN_BUS_TIE_BIT1);
        return M_CAN_TIE_NONE;
    }
    s->tie = CAN_BUS_TIE_BIT1;
    if (s->regs[R_PSR] & PSR_EP) {
        s->tie_rx_drop = true;      /* its frame, now going on alone */
        peer->info->tie_result(peer, CAN_BUS_TIE_SEND);
    } else {
        peer->info->tie_result(peer, CAN_BUS_TIE_BIT1);
    }
    return M_CAN_TIE_NONE;
}

/*
 * Buffer b and n >= 2 other senders' frames start together with the same
 * arbitration field: m_can_tie_start() for three or more. At the first
 * bit where the frames still on the bus differ, the senders of the
 * recessive bit read a bit error; one of them error active destroys the
 * frame for all (bit error for every sender); all error passive, they
 * drop out and the others go on to the next difference. The senders left
 * with equal frames send them once. Sets this node's outcome (s->tie) and
 * after[i] for peers[i] as m_can_tie_start() returns it (M_CAN_TIE_NONE
 * when given already).
 * HW-VERIFY(mcan): with three or more MCANs starting frames of one identifier together, each node sending recessive where another sends dominant reads PSR.LEC = 4 (Bit1Error) and TEC + 8; while one of them is error active every sender reads Bit1Error and retries; once all of them are error passive, the senders of equal frames among the rest complete theirs as one frame (TXBTO on each, TEC - 1) and the dropped ones follow; TI: silent (TRM SPRUJ52E 12.4.4 does not cover several senders of one identifier; ISO 11898-1 bit error and error flag rules); check: four MCANs on a bus, the same standard ID with data 11h, 11h and 12h requested on three while the fourth node's frame is on the bus, read PSR, ECR and TXBTO of the three after each frame time
 */
static void m_can_tie_multi(MCanState *s, unsigned b,
                            CanBusClientState **peers, int n, int *after)
{
    qemu_can_frame fr[M_CAN_TIE_MAX + 1];
    uint8_t k[M_CAN_TIE_MAX + 1][65];
    unsigned len[M_CAN_TIE_MAX + 1] = { 0 };
    bool ep[M_CAN_TIE_MAX + 1] = { false }, in[M_CAN_TIE_MAX + 1];
    bool alive[M_CAN_TIE_MAX + 1];
    uint32_t e0, e1;
    int i, a0, nw = 0;

    m_can_tx_frame(s, b, &fr[0], &e0, &e1);
    ep[0] = s->regs[R_PSR] & PSR_EP;
    in[0] = true;
    for (i = 1; i <= n; i++) {
        in[i] = peers[i - 1]->info->tie_frame(peers[i - 1], &fr[i], &ep[i]);
        after[i - 1] = M_CAN_TIE_NONE;
    }
    for (i = 0; i <= n; i++) {
        alive[i] = in[i];
        if (in[i]) {
            len[i] = m_can_tie_key(&fr[i], k[i]);
        }
    }
    for (;;) {
        uint8_t diff = 0, top;
        unsigned j;
        bool active = false;

        for (a0 = 0; !alive[a0]; a0++) {
        }
        /* equal first bytes (FDF, DLC) give equal lengths */
        for (j = 0; j < len[a0]; j++) {
            for (i = 0; i <= n; i++) {
                if (alive[i]) {
                    diff |= k[i][j] ^ k[a0][j];
                }
            }
            if (diff) {
                break;
            }
        }
        trace_m_can_tie(DEVICE(s)->canonical_path, b, fr[0].can_id, diff);
        if (!diff) {
            break;              /* the frames left are equal */
        }
        for (top = 0x80; !(diff & top); top >>= 1) {
        }
        for (i = 0; i <= n; i++) {
            if (alive[i] && (k[i][j] & top) && !ep[i]) {
                active = true;
            }
        }
        if (active) {
            /* an active error flag destroys the frame for every sender */
            s->tie = CAN_BUS_TIE_BIT1;
            for (i = 1; i <= n; i++) {
                if (in[i]) {
                    peers[i - 1]->info->tie_result(peers[i - 1],
                                                   CAN_BUS_TIE_BIT1);
                }
            }
            return;
        }
        for (i = 0; i <= n; i++) {
            if (alive[i] && (k[i][j] & top)) {
                alive[i] = false;   /* passive error flag: drops out */
            }
        }
    }
    if (alive[0]) {
        /* ours goes out for the senders of equal frames */
        s->tie = CAN_BUS_TIE_SEND;
        for (i = 1; i <= n; i++) {
            if (in[i]) {
                after[i - 1] = alive[i] ? M_CAN_TIE_AFTER : CAN_BUS_TIE_BIT1;
            }
        }
        return;
    }
    s->tie = CAN_BUS_TIE_BIT1;
    s->tie_rx_drop = true;          /* the winners' frame, sent next */
    for (i = 1; i <= n; i++) {
        nw += alive[i];
    }
    for (i = 1; i <= n; i++) {
        if (!in[i]) {
            continue;
        }
        peers[i - 1]->info->tie_result(peers[i - 1], !alive[i] ?
                                       CAN_BUS_TIE_BIT1_RX : nw == 1 ?
                                       CAN_BUS_TIE_SEND : CAN_BUS_TIE_AGAIN);
    }
}

static void m_can_tx_run(MCanState *s)
{
    uint32_t cccr = s->regs[R_CCCR];
    unsigned ndtb = m_can_ndtb(s), tfqs = m_can_tfqs(s);
    uint32_t fq = m_can_fq_mask(s);

    if (!s->regs[R_TXBRP]) {
        /* the held frame was cancelled, or INIT/MON dropped it */
        s->tx_held = false;
        s->tx_held_since = -1;
    }

    /* HW-VERIFY(mcan): in Restricted Operation Mode (CCCR.ASM = 1, no loopback) a TXBAR request is neither sent nor cancelled: its MCAN_TXBRP bit stays set, and the frame goes out by itself once ASM is cleared, without a new TXBAR write; the model holds the request and sends it only at its next TX scan; TI: TRM SPRUJ52E 12.4.4.3.3.5 says only that a node in Restricted Operation sends no data and remote frames; silent on what happens to a pending request and on when it is sent after ASM is reset; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) on a bus with a second node and `candump` there: in configuration mode (CCCR 0x40528018 = 0x3) set ASM (CCCR = 0x7), leave it (CCCR = 0x4), write a TX buffer and TXBAR 0x405280D0 = 0x1, read TXBRP 0x405280CC (bit 0 set, nothing on the bus), then CCCR = 0x1, 0x3, 0x0 (ASM cleared): the reading is right if the frame appears on the bus and TXBTO 0x405280D8 bit 0 sets without another TXBAR write */
    if ((cccr & (CCCR_INIT | CCCR_CCE)) || (s->regs[R_PSR] & PSR_BO) ||
        ((cccr & (CCCR_MON | CCCR_ASM)) && !m_can_loopback(s))) {
        s->tie = M_CAN_TIE_NONE;
        return;     /* PSR.BO with INIT 0: Bus_Off recovery, m_can_boff_timer */
    }
    if (m_can_bus_held(s)) {
        /* no bus idle to start a frame in; m_can_bus_dominant() comes back */
        if (s->regs[R_TXBRP]) {
            m_can_dominant_error(s);
        }
        return;
    }
    if (!m_can_loopback(s) && m_can_tx_pin_forced(s) == 2) {
        /* its own pin holds the bus dominant: no frame is started */
        return;
    }
    while (s->regs[R_TXBRP] & (m_can_buf_mask(0, ndtb) | fq)) {
        int head;
        int best = m_can_tx_pick(s, &head);

        if (best >= 0 && m_can_tx_ram_fail(s, best)) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: Tx buffer %d past the "
                          "message RAM (IR.MRAF, CCCR.ASM)\n",
                          DEVICE(s)->canonical_path, best);
            m_can_set_ir(s, IR_MRAF);
            s->regs[R_CCCR] |= CCCR_ASM;    /* the request stays pending */
            break;
        }
        if (best >= 0 && s->bitrate_timing) {
            int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
            int64_t dur;
            bool tied = s->tie != M_CAN_TIE_NONE, ok;
            CanBusClientState *peers[M_CAN_TIE_MAX];
            int after[M_CAN_TIE_MAX], np = 0;

            /* the bus idle: our own frame and pause, and others' frames */
            if (!tied && now < MAX(s->tx_free_ns, s->rx_busy_ns)) {
                timer_mod(s->tx_timer, MAX(s->tx_free_ns, s->rx_busy_ns));
                break;
            }
            /*
             * Arbitration (ISO 11898-1; TRM 12.4.4.3.8.2: requested buffers
             * compete externally with the other nodes' frames): another
             * node starting now with a lower ID goes first; ours waits for
             * the end of its frame (rx_busy_ns, from 1 ns on).
             */
            if (!tied && !m_can_loopback(s) &&
                can_bus_arbitration_lost(&s->bus_client,
                                         m_can_arb_field(s, best), now)) {
                timer_mod(s->tx_timer, now + 1);
                break;
            }
            /* another node starting the same arbitration field with ours */
            if (!tied && !m_can_loopback(s)) {
                np = can_bus_arbitration_ties(&s->bus_client,
                                              m_can_arb_field(s, best), now,
                                              peers, M_CAN_TIE_MAX);
                if (np == 1) {
                    after[0] = m_can_tie_start(s, best, peers[0]);
                } else if (np > 1) {
                    m_can_tie_multi(s, best, peers, np, after);
                }
            }
            /* HW-VERIFY(mcan): a transmission is reported complete (MCAN_TXBRP bit cleared, TXBTO and IR.TC set, TX event written, the frame in the receivers' FIFOs) at the start of its time on the bus, with the bus then held busy for a computed frame time (classic 47 or 67 bits + 8 per data byte, FD 30 or 49 + 13 nominal bits and 8 per byte + 26 at the data rate, one stuff bit per 8); TI: silent as such (TRM SPRUJ52E 12.4.4 sets TXBTO and IR.TC when the transmission has completed, which on a bus is the end of the frame; the durations are the model's approximation of ISO 11898-1 framing); check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) at 500 kbit/s with a second node: from a kernel test module or JTAG write TXBAR 0x405280D0 and poll TXBTO 0x405280D8 with time stamps for an 8-byte classic frame: hardware sets it about 220 to 260 us later (the frame's length with its real stuff bits), the model in the same access; a scope on MCU_MCAN0_TX gives the real frame time to compare with the model's 123 bit times (246 us) */
            dur = m_can_frame_ns(s, best);
            s->tx_free_ns = now + dur;
            ok = m_can_tx_one(s, best);
            for (int i = 0; i < np; i++) {
                if (after[i] != M_CAN_TIE_NONE) {
                    peers[i]->info->tie_result(peers[i],
                                               after[i] != M_CAN_TIE_AFTER ?
                                               after[i] : ok ?
                                               CAN_BUS_TIE_SENT :
                                               CAN_BUS_TIE_NOACK);
                }
            }
            if (!ok) {
                if (s->tx_held) {
                    /* never on the bus: it stays free for the next try */
                    s->tx_free_ns = now;
                }
                /* not acknowledged: retransmitted a frame time later */
                timer_mod(s->tx_timer, now + dur);
                break;
            }
            if (s->regs[R_CCCR] & CCCR_TXP) {
                /* transmit pause: two bit times (TRM 12.4.4.3.8.1) */
                s->tx_free_ns += m_can_cclk_ns(s, 2 * m_can_nbt(s));
            }
        } else if (best < 0) {
            break;
        } else if (!m_can_tx_one(s, best)) {
            timer_mod(s->tx_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      m_can_frame_ns(s, best));
            break;
        }
        if (best == head) {
            s->txf_get = ndtb + (best - ndtb + 1) % tfqs;
            if (!(s->regs[R_TXBRP] & fq)) {
                m_can_set_ir(s, IR_TFE);
            }
        }
    }
    m_can_clock_stop_check(s);
    m_can_update_irq(s);
}

static void m_can_tx_timer(void *opaque)
{
    MCanState *s = opaque;

    m_can_tx_run(s);
    if (s->regs[R_CCCR] & CCCR_INIT) {
        m_can_clock_stop_check(s);   /* tx_run() returns early in INIT */
        m_can_update_irq(s);
    }
}

/*
 * Bus_Off recovery. Going Bus_Off sets CCCR.INIT (TRM SPRUJ52E
 * 12.4.4.3.3.1); once software clears it the node waits for a sequence
 * of 11 consecutive recessive bits (Bus_Idle, 12.4.4.3.3.1) and then the
 * recovery sequence, PSR.LEC 5h (Bit0Error) "is set each time a sequence
 * of 11 recessive bits has been monitored" so that the CPU can follow the
 * recovery (workbook sheet 155 PSR.LEC). The number of sequences is ISO
 * 11898-1's (the TRM's standard, 12.4.4.1): 128 after the first Bus_Idle,
 * 129 in all. At the end the node is error active with TEC = REC = 0
 * (ISO 11898-1), PSR.BO clears (IR.BO) and the Tx handler takes up the
 * pending requests. While it recovers the node neither sends, receives
 * nor acknowledges.
 * HW-VERIFY(mcan): a Bus_Off node whose CCCR.INIT is cleared keeps PSR.BO, its TXBRP requests and its ECR counters for 129 x 11 nominal bit times on an idle bus, PSR.LEC reading 5h after each 11 bits (7h after a PSR read until the next), then reads PSR.BO = 0, IR.BO = 1, ECR TEC = REC = 0 and sends its pending frame; frames of other nodes during the recovery are neither received nor acknowledged by it and do not lengthen it; setting INIT during the recovery stops it and clearing INIT starts it again from the first sequence; TI: workbook 155 PSR.LEC 5h (set during Bus_Off recovery after each run of 11 recessive bits seen), TRM 12.4.4.3.3.1 (INIT set on Bus_Off, EML counters unchanged by INIT, Bus_Idle after INIT is cleared); silent on the number of sequences (ISO 11898-1's 128 plus the Bus_Idle taken), on the counters during the recovery, on traffic during it and on INIT set during it; check: MCU_MCAN0 at 500 kbit/s with a second node set to CCCR.FDOE = 0, send an FD frame until PSR.BO (0x40528044 bit 7) sets, set the second node to FDOE = 1, clear INIT (CCCR 0x40528018) and poll PSR and TXBRP (0x405280CC) with time stamps: BO should clear about 2.84 ms later (1419 bits of 2 us), the frame then sent
 */
#define M_CAN_BOFF_SEQS 129

static void m_can_boff_arm(MCanState *s)
{
    timer_mod(s->boff_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              m_can_cclk_ns(s, 11 * m_can_nbt(s)));
}

static void m_can_boff_timer(void *opaque)
{
    MCanState *s = opaque;

    if (!(s->regs[R_PSR] & PSR_BO) || (s->regs[R_CCCR] & CCCR_INIT)) {
        s->boff_seq = 0;    /* recovered otherwise (injected), or INIT set */
        return;
    }
    s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_LEC_MASK) | PSR_LEC_BIT0;
    if (++s->boff_seq < M_CAN_BOFF_SEQS) {
        m_can_boff_arm(s);
        return;
    }
    s->boff_seq = 0;
    m_can_set_error_state(s, M_CAN_ERR_ACTIVE, 0, 0);
    m_can_tx_run(s);
}

/* Bus Monitoring Mode (MON, no loopback): TXBRP held in reset (TRM) */
static bool m_can_bus_monitoring(MCanState *s)
{
    return (s->regs[R_CCCR] & CCCR_MON) && !m_can_loopback(s);
}

static void m_can_txbar(MCanState *s, uint32_t v)
{
    unsigned ndtb = m_can_ndtb(s), tfqs = m_can_tfqs(s);
    uint32_t fq = m_can_fq_mask(s);

    if (m_can_bus_monitoring(s)) {
        return;
    }
    v &= m_can_buf_mask(0, ndtb + tfqs) & ~s->regs[R_TXBRP];
    if (!m_can_queue_mode(s)) {
        for (unsigned b = ndtb; b < ndtb + tfqs; b++) {
            if (v & fq & BIT(b)) {
                s->txf_put = ndtb + (b - ndtb + 1) % tfqs;
            }
        }
    }
    s->regs[R_TXBTO] &= ~v;
    s->regs[R_TXBCF] &= ~v;
    s->regs[R_TXBRP] |= v;
    m_can_tx_run(s);
}

static void m_can_txbcr(MCanState *s, uint32_t v)
{
    unsigned ndtb = m_can_ndtb(s), tfqs = m_can_tfqs(s);
    uint32_t fq = m_can_fq_mask(s);

    v &= s->regs[R_TXBRP];
    s->regs[R_TXBRP] &= ~v;
    s->regs[R_TXBCF] |= v;
    if (v & s->regs[R_TXBCIE]) {
        m_can_set_ir(s, IR_TCF);
    }
    if (!m_can_queue_mode(s) && tfqs && (v & BIT(s->txf_get) & fq)) {
        /*
         * Cancelling the request of the Tx Buffer at the Get Index moves
         * the Get Index on to the next buffer with a pending request (TRM
         * 12.4.4.3.8.3); none pending: the put index (FIFO empty).
         */
        unsigned g = s->txf_put;

        for (unsigned k = 1; k < tfqs; k++) {
            unsigned b = ndtb + (s->txf_get - ndtb + k) % tfqs;

            if (s->regs[R_TXBRP] & BIT(b)) {
                g = b;
                break;
            }
        }
        s->txf_get = g;
        if (!(s->regs[R_TXBRP] & fq)) {
            m_can_set_ir(s, IR_TFE);
        }
    }
    m_can_clock_stop_check(s);
    m_can_update_irq(s);
}

/* ---- register access ---- */

static void m_can_cce_reset(MCanState *s)
{
    s->regs[R_HPMS] = 0;
    s->regs[R_TXBRP] = 0;
    s->regs[R_TXBTO] = 0;
    s->regs[R_TXBCF] = 0;
    memset(s->rxf_put, 0, sizeof(s->rxf_put));
    memset(s->rxf_get, 0, sizeof(s->rxf_get));
    memset(s->rxf_fill, 0, sizeof(s->rxf_fill));
    s->txf_put = s->txf_get = m_can_ndtb(s);
    s->tef_put = s->tef_get = s->tef_fill = 0;
    /* setting CCE loads TOC from TOP (TRM 12.4.4.3.3.1) */
    m_can_toc_stop(s, m_can_top(s));
}

static void m_can_write_cccr(MCanState *s, uint32_t v)
{
    uint32_t old = s->regs[R_CCCR], nv = old;
    bool prot = (old & (CCCR_INIT | CCCR_CCE)) == (CCCR_INIT | CCCR_CCE);

    if (s->clkstop_ack) {
        v |= CCCR_INIT;     /* clock stopped: the core stays idle */
    }
    if (prot) {
        nv = (nv & ~CCCR_PROT) | (v & CCCR_PROT);
        nv |= v & CCCR_SETCFG;
    }
    nv &= ~(~v & CCCR_SETCFG);
    /*
     * CSR: a request; INIT and then CSA follow once the pending requests
     * are done and the bus is idle (m_can_clock_stop_check()). Clearing
     * CSR clears CSA; INIT stays until software clears it (TRM
     * 12.4.4.3.3.8). While CSA is set INIT stays set.
     */
    if (v & CCCR_CSR) {
        nv |= CCCR_CSR;
    } else {
        nv &= ~(CCCR_CSR | CCCR_CSA);
    }
    if (nv & CCCR_CSA) {
        nv |= CCCR_INIT;
    } else {
        nv = (nv & ~CCCR_INIT) | (v & CCCR_INIT);
    }
    /* CCE only while INIT = 1, cleared with INIT */
    if ((old & CCCR_INIT) && (nv & CCCR_INIT)) {
        nv = (nv & ~CCCR_CCE) | (v & CCCR_CCE);
    } else {
        nv &= ~CCCR_CCE;
    }
    s->regs[R_CCCR] = nv;
    if (!(nv & CCCR_TEST)) {
        s->regs[R_TEST] = 0;    /* TEST goes back to its reset values */
    }
    m_can_update_tx_pin(s);
    if ((nv & CCCR_NISO) && !(old & CCCR_NISO)) {
        m_can_unimp(s, M_CAN_UNIMP_NISO, "CCCR.NISO (Bosch CAN FD 1.0 CRC): "
                    "frames still reach ISO receivers, the bus carries no "
                    "CRC");
    }
    if (!(old & CCCR_CCE) && (nv & CCCR_CCE)) {
        m_can_cce_reset(s);
    }
    if (!(old & CCCR_INIT) && (nv & CCCR_INIT)) {
        /* setting MCAN_CCCR[0] INIT clears TDCV */
        s->regs[R_PSR] = deposit32(s->regs[R_PSR], PSR_TDCV_SH, 7, 0);
        m_can_toc_update(s);
        /* a Bus_Off recovery under way stops (the mark at m_can_boff_arm) */
        timer_del(s->boff_timer);
        s->boff_seq = 0;
    }
    if ((old & CCCR_INIT) && !(nv & CCCR_INIT)) {
        if (s->regs[R_PSR] & PSR_BO) {
            /* Bus_Off recovery: 129 x 11 recessive bits (m_can_boff_timer) */
            s->boff_seq = 0;
            m_can_boff_arm(s);
        }
        m_can_ts_restart(s);
        m_can_toc_update(s);
        m_can_tx_run(s);
    }
    if ((old & ~nv & (CCCR_ASM | CCCR_MON)) && !(old & CCCR_INIT) &&
        !(nv & CCCR_INIT)) {
        /*
         * Restricted operation left (ASM "can be reset by the Host CPU at
         * any time"): the Tx Handler takes up the pending requests.
         * (The mark is j784s4's, worded before this was modelled: the
         * model now does what it assumes.)
         * HW-VERIFY(mcan): in Restricted Operation Mode (CCCR.ASM = 1, no loopback) a TXBAR request is neither sent nor cancelled: its MCAN_TXBRP bit stays set, and the frame goes out by itself once ASM is cleared, without a new TXBAR write; the model holds the request and sends it only at its next TX scan; TI: TRM SPRUJ52E 12.4.4.3.3.5 says only that a node in Restricted Operation sends no data and remote frames; silent on what happens to a pending request and on when it is sent after ASM is reset; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) on a bus with a second node and `candump` there: in configuration mode (CCCR 0x40528018 = 0x3) set ASM (CCCR = 0x7), leave it (CCCR = 0x4), write a TX buffer and TXBAR 0x405280D0 = 0x1, read TXBRP 0x405280CC (bit 0 set, nothing on the bus), then CCCR = 0x1, 0x3, 0x0 (ASM cleared): the reading is right if the frame appears on the bus and TXBTO 0x405280D8 bit 0 sets without another TXBAR write
         */
        m_can_tx_run(s);
    }
    if ((old & ~nv & CCCR_TEST) && !(old & CCCR_INIT) && !(nv & CCCR_INIT)) {
        /* TEST "cleared at any time": the TX pin is the core's again */
        m_can_tx_run(s);
    }
    m_can_clock_stop_check(s);
}

static void m_can_fifo_ack(uint8_t *get, uint8_t *fill, unsigned size,
                           unsigned ai)
{
    unsigned n;

    if (size == 0 || ai >= size || *fill == 0) {
        return;
    }
    n = (ai + size - *get) % size + 1;
    if (n > *fill) {
        return;
    }
    *fill -= n;
    *get = (ai + 1) % size;
}

static uint64_t m_can_read(void *opaque, hwaddr addr, unsigned size)
{
    MCanState *s = opaque;
    unsigned r = addr / 4;
    uint32_t v;

    switch (r) {
    case R_TEST:
        /*
         * RX: the pin, recessive on an idle virtual bus, dominant while
         * TEST.TX drives the TX pin dominant (the transceiver's echo); in
         * internal loopback the TX pin is held recessive (TRM 12.4.4.3.3.9).
         * With CCCR.TEST = 0 the register reads its reset value, RX too.
         * HW-VERIFY(mcan): TEST.RX reads 0 while CCCR.TEST = 0 (the register at its reset value 0h) and follows the RX pin (1 on an idle bus) only with CCCR.TEST = 1; TI: sheet 155 CCCR.TEST "0h Normal operation. The MCAN_TEST register holds reset values" and TEST reset 0h, but TEST.RX "monitors the actual value of the MCAN RX pin" with no condition; check: read MCAN_TEST after reset and in normal operation on an idle bus with CCCR.TEST = 0, then with CCCR.TEST = 1
         */
        v = s->regs[R_TEST];
        if ((s->regs[R_CCCR] & CCCR_TEST) && !m_can_tx_pin_dominant(s)) {
            v |= TEST_RX;   /* also TEST.TX = 2 with INIT set: recessive */
        }
        if (m_can_bus_held(s)) {
            v &= ~TEST_RX;      /* another node holds the bus dominant */
        }
        break;
    case R_RWD:
        /*
         * WDV: reloaded with WDC when the message RAM answers (Bosch), and
         * the model's RAM answers at once: WDV = WDC, IR.WDI never set.
         * HW-VERIFY(mcan): RWD.WDV reads the value of RWD.WDC while the message RAM is idle (the counter reloaded after the last access, also before any access); TI: sheet 155 RWD.WDV "Actual Message RAM Watchdog Counter Value" and WDC "Start value", silent on the idle value; check: write RWD.WDC = 55h in configuration mode and read RWD back, before and after a message RAM access by the core
         */
        v = s->regs[R_RWD] | (s->regs[R_RWD] & 0xff) << 8;
        break;
    case R_TSCV:
        v = m_can_tsc(s);
        break;
    case R_TOCV:
        v = m_can_toc_now(s);
        break;
    case R_CCCR:
        /* CSR "is read as 1" while the clock stop request is active */
        v = s->regs[R_CCCR] | (s->clkstop_req ? CCCR_CSR : 0);
        break;
    case R_ECR:
        v = s->regs[R_ECR];
        /*
         * CEL cleared on read, not during debug suspend (TRM 12.4.4.3.3.8.2:
         * "During suspend mode the auto-clear feature is disabled").
         */
        if (!s->suspend) {
            s->regs[R_ECR] &= ~0xff0000;
        }
        break;
    case R_PSR: {
        /* ACT: 00 synchronizing (INIT), 01 idle, 10 receiver, 11 transmitter */
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        unsigned act = m_can_init(s) ? 0 :
                       s->bitrate_timing && now < s->tx_free_ns ? 3 :
                       s->bitrate_timing && now < s->rx_busy_ns ? 2 : 1;

        if (act && m_can_bus_held(s)) {
            act = 0;    /* no 11 recessive bits to synchronize on */
        }
        v = s->regs[R_PSR] | act << 3;
        /*
         * LEC, DLEC: 7 ("no change") after a read; the ROR bits cleared;
         * neither during debug suspend (TRM 12.4.4.3.3.8.2)
         */
        if (!s->suspend) {
            s->regs[R_PSR] = (s->regs[R_PSR] & ~PSR_ROR) | PSR_LEC_MASK |
                             PSR_DLEC;
        }
        break;
    }
    case R_RXF0S:
    case R_RXF1S: {
        int n = r == R_RXF1S;
        unsigned fs = MIN(field(s->regs[n ? R_RXF1C : R_RXF0C], 16, 7), 64);

        /* RXF1S.DMS (31:30) reads 0: debug on CAN not supported (TRM) */
        v = ((s->regs[R_IR] & IR_RF(n, IR_RF0L)) ? BIT(25) : 0) |
            (fs && s->rxf_fill[n] >= fs ? BIT(24) : 0) |
            (s->rxf_put[n] << 16) | (s->rxf_get[n] << 8) | s->rxf_fill[n];
        break;
    }
    case R_TXFQS:
        v = m_can_txfqs(s);
        break;
    case R_TXEFS: {
        unsigned es = MIN(field(s->regs[R_TXEFC], 16, 6), 32);

        v = ((s->regs[R_IR] & IR_TEFL) ? BIT(25) : 0) |
            (es && s->tef_fill >= es ? BIT(24) : 0) |
            (s->tef_put << 16) | (s->tef_get << 8) | s->tef_fill;
        break;
    }
    case R_TXBAR:
    case R_TXBCR:
        v = 0;
        break;
    default:
        if (m_can_reserved(r)) {
            /* IR.ARA: "Access to Reserved Address" */
            m_can_set_ir(s, IR_ARA);
            m_can_update_irq(s);
            v = 0;
        } else {
            v = s->regs[r];
        }
        break;
    }
    trace_m_can_reg_read(DEVICE(s)->canonical_path, addr, v);
    return v;
}

static void m_can_write(void *opaque, hwaddr addr, uint64_t val,
                        unsigned size)
{
    MCanState *s = opaque;
    unsigned r = addr / 4;
    uint32_t v = val;
    bool prot = (s->regs[R_CCCR] & (CCCR_INIT | CCCR_CCE)) ==
                (CCCR_INIT | CCCR_CCE);
    uint32_t pmask = 0;

    trace_m_can_reg_write(DEVICE(s)->canonical_path, addr, v);
    switch (r) {
    case R_CCCR:
        m_can_write_cccr(s, v);
        if (m_can_bus_monitoring(s)) {
            s->regs[R_TXBRP] = 0;
        }
        m_can_update_irq(s);
        /* INIT, CCE, MON, ASM, FDOE change what this node holds */
        m_can_room_freed(s);
        return;
    case R_TEST:
        if (s->regs[R_CCCR] & CCCR_TEST) {
            s->regs[R_TEST] = v & 0x70;
            if (field(v, TEST_TX_SH, 2) == 1) {
                m_can_unimp(s, M_CAN_UNIMP_TEST_TX, "TEST.TX = 1 (sample "
                            "point signal on the TX pin): no effect, frames "
                            "still go out");
            }
            m_can_update_tx_pin(s);
            /* the TX pin given back to the core: held requests go out */
            m_can_tx_run(s);
        }
        if (m_can_bus_monitoring(s)) {
            s->regs[R_TXBRP] = 0;
        }
        return;
    case R_TSCV:
        /* resets the internal counter; "TSS = 2h ... a write has no impact" */
        if ((s->regs[R_TSCC] & 3) != 2) {
            m_can_ts_restart(s);
        }
        return;
    case R_TOCV:
        /* continuous mode: preset to TOP; FIFO modes: no effect */
        if (m_can_tos(s) == 0) {
            if (m_can_toc_enabled(s)) {
                m_can_toc_start(s, m_can_top(s));
            } else {
                m_can_toc_stop(s, m_can_top(s));
            }
        }
        return;
    case R_IR:
        s->regs[R_IR] &= ~v;
        m_can_update_irq(s);
        return;
    case R_IE:
    case R_ILS:
        s->regs[r] = v & IE_MASK;
        m_can_update_irq(s);
        return;
    case R_ILE:
        s->regs[r] = v & 3;
        m_can_update_irq(s);
        return;
    case R_NDAT1:
    case R_NDAT2:
        s->regs[r] &= ~v;
        if (v) {
            m_can_room_freed(s);
        }
        return;
    case R_RXF0A:
    case R_RXF1A: {
        int n = r == R_RXF1A;
        unsigned fs = MIN(field(s->regs[n ? R_RXF1C : R_RXF0C], 16, 7), 64);

        s->regs[r] = v & 0x3f;
        m_can_fifo_ack(&s->rxf_get[n], &s->rxf_fill[n], fs, v & 0x3f);
        if (!s->rxf_fill[n]) {
            m_can_toc_fifo(s, 2 + n, 0);
        }
        m_can_room_freed(s);
        return;
    }
    case R_TXEFA:
        s->regs[r] = v & 0x1f;
        m_can_fifo_ack(&s->tef_get, &s->tef_fill,
                       MIN(field(s->regs[R_TXEFC], 16, 6), 32), v & 0x1f);
        if (!s->tef_fill) {
            m_can_toc_fifo(s, 1, 0);
        }
        return;
    case R_TXBAR:
        if (!(s->regs[R_CCCR] & CCCR_CCE)) {
            m_can_txbar(s, v);
        }
        return;
    case R_TXBCR:
        if (!(s->regs[R_CCCR] & CCCR_CCE)) {
            m_can_txbcr(s, v);
        }
        return;
    case R_TXBTIE:
    case R_TXBCIE:
        s->regs[r] = v;
        return;
    /* protected: INIT = 1 and CCE = 1 */
    case R_DBTP:  pmask = 0x009f1fff; break;
    case R_RWD:   pmask = 0xff; break;
    case R_NBTP:  pmask = 0xffffff7f; break;
    case R_TSCC:  pmask = 0x000f0003; break;
    case R_TOCC:  pmask = 0xffff0007; break;
    case R_TDCR:  pmask = 0x7f7f; break;
    case R_GFC:   pmask = 0x3f; break;
    case R_SIDFC: pmask = 0x00fffffc; break;
    case R_XIDFC: pmask = 0x007ffffc; break;
    case R_XIDAM: pmask = 0x1fffffff; break;
    case R_RXF0C:
    case R_RXF1C: pmask = 0xff7ffffc; break;
    case R_RXBC:  pmask = 0xfffc; break;
    case R_RXESC: pmask = 0x777; break;
    case R_TXBC:  pmask = 0x7f3ffffc; break;
    case R_TXESC: pmask = 0x7; break;
    case R_TXEFC: pmask = 0x3f3ffffc; break;
    default:
        if (m_can_reserved(r)) {
            m_can_set_ir(s, IR_ARA);
            m_can_update_irq(s);
        }
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08x to read-only or "
                      "reserved 0x%03x\n", DEVICE(s)->canonical_path, v,
                      (unsigned)addr);
        return;
    }
    if (!prot) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08x to 0x%03x ignored: "
                      "CCCR.INIT and CCE not both set\n",
                      DEVICE(s)->canonical_path, v, (unsigned)addr);
        return;
    }
    s->regs[r] = v & pmask;
    if (r == R_TXBC) {
        s->txf_put = s->txf_get = m_can_ndtb(s);
    }
    if (r == R_TSCC || r == R_NBTP) {
        m_can_tsw_arm(s);
    }
    if (r == R_TOCC) {
        /*
         * "The Timeout Counter value ... is preset to the value configured
         * by the MCAN_TOCC[31-16] TOP field when the CCE bit is set" (TRM
         * 12.4.4.3.3.1), and TOCC is written with CCE set: the counter
         * follows the new TOP.
         * HW-VERIFY(mcan): a write to TOCC in configuration mode (CCE = 1) presets TOCV to the new TOP at once, so the counter starts from it when INIT is cleared; TI: 12.4.4.3.3.1 says TOC is preset to TOP when CCE is set, 12.4.4.3.5 that an empty FIFO presets it, silent on a TOP written after CCE was set; check: set CCE, write TOCC.TOP = 100h, read TOCV, then clear INIT with ETOC = 1 in continuous mode and read TOCV again
         */
        m_can_toc_stop(s, m_can_top(s));
    }
}

void m_can_clear_init(MCanState *s)
{
    m_can_write(s, R_CCCR * 4, m_can_read(s, R_CCCR * 4, 4) & ~CCCR_INIT, 4);
}

static const MemoryRegionOps m_can_ops = {
    .read = m_can_read,
    .write = m_can_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void m_can_ram_uncorrected_error(MCanState *s)
{
    m_can_set_ir(s, IR_BEU);
    if (!(s->regs[R_CCCR] & CCCR_INIT)) {
        s->regs[R_CCCR] |= CCCR_INIT;
        s->regs[R_PSR] = deposit32(s->regs[R_PSR], PSR_TDCV_SH, 7, 0);
        m_can_toc_update(s);
    }
    m_can_update_irq(s);
    m_can_update_tx_pin(s);
}

/*
 * HW-VERIFY(mcan): only the core's own reads of the message RAM (Rx/Tx handler: filter elements, Tx buffers) give IR.BEU and CCCR.INIT on an uncorrected ECC error; a host CPU read of the same row through the MSGMEM window gets the bad data and the aggregator's DED status but no IR.BEU; TI: workbook MCAN_CORE_IR[21] BEU (an uncorrected bit error in the message RAM, signalled by an input from the RAM's parity/ECC logic), silent on whose read drives that input; check: MCAN0 (core 0x02701000, MSGMEM 0x02708000, ECC aggregator 0x02A78000) with CCCR.INIT = 0: write ECC_VECTOR 0x02A78008 = 0, ECC_CTRL 0x02A78014 = 0x1F7 (FORCE_DED, FORCE_N_ROW, ERROR_ONCE with the reset 0x187), read 0x02708000 from the CPU, then MCAN_IR 0x02701050 bit 21 (0: the model is right) and DED_STATUS 0x02A78140 bit 0 (1)
 */
void m_can_ram_ecc_error(MCanState *s, bool ded)
{
    if (ded && s->mram_core_access) {
        m_can_ram_uncorrected_error(s);
    }
}

int m_can_connect_to_bus(MCanState *s, CanBusState *bus)
{
    static CanBusClientInfo info = {
        .can_receive = m_can_can_receive,
        .receive = m_can_receive,
        .set_error_state = m_can_bus_set_error_state,
        .destroys_frame = m_can_destroys_frame,
        .bus_dominant = m_can_bus_dominant,
        .rx_room = m_can_rx_room,
        .rx_room_freed = m_can_rx_room_freed,
        .arb_ready = m_can_arb_ready,
        .tie_frame = m_can_tie_frame,
        .tie_result = m_can_tie_result,
    };

    s->bus_client.info = &info;
    s->bus_client.fd_mode = true;
    return can_bus_insert_client(bus, &s->bus_client);
}

static void m_can_reset_hold(Object *obj, ResetType type)
{
    MCanState *s = M_CAN(obj);

    memset(s->regs, 0, sizeof(s->regs));
    s->regs[R_CREL] = s->crel;
    s->regs[R_ENDN] = 0x87654321;
    s->regs[R_DBTP] = 0xa33;
    s->regs[R_CCCR] = CCCR_INIT;
    s->regs[R_NBTP] = 0x06000a03;
    s->regs[R_TOCC] = 0xffff0000;
    s->regs[R_TOCV] = 0xffff;
    s->regs[R_PSR] = 0x707;
    s->regs[R_XIDAM] = 0x1fffffff;
    memset(s->mram, 0, s->mram_words * 4);
    memset(s->rxf_put, 0, sizeof(s->rxf_put));
    memset(s->rxf_get, 0, sizeof(s->rxf_get));
    memset(s->rxf_fill, 0, sizeof(s->rxf_fill));
    s->txf_put = s->txf_get = 0;
    s->tef_put = s->tef_get = s->tef_fill = 0;
    s->ts_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->tx_free_ns = 0;
    s->rx_busy_ns = 0;
    s->tie = M_CAN_TIE_NONE;
    s->tie_rx_drop = false;
    s->tec = s->rec = 0;
    s->tx_held = false;
    s->tx_held_since = -1;
    s->bus_client.drives_dominant = false;
    s->toc_val = 0xffff;
    s->toc_running = false;
    s->toc_base_ns = 0;
    timer_del(s->tx_timer);
    timer_del(s->tsw_timer);
    timer_del(s->toc_timer);
    timer_del(s->boff_timer);
    s->boff_seq = 0;
    qemu_set_irq(s->irq[0], 0);
    qemu_set_irq(s->irq[1], 0);
    m_can_room_freed(s);    /* INIT: this node holds nobody any more */
    /*
     * The acknowledge drops with the reset; a request still on its input
     * (an input, not reset) is acknowledged again at once (INIT, idle).
     */
    if (s->clkstop_ack) {
        s->clkstop_ack = false;
        qemu_set_irq(s->clkstop_ack_out, 0);
    }
    m_can_clock_stop_check(s);
}

static void m_can_realize(DeviceState *dev, Error **errp)
{
    MCanState *s = M_CAN(dev);

    if (s->timing && strcmp(s->timing, "instant") &&
        strcmp(s->timing, "bitrate")) {
        error_setg(errp, "m_can: timing '%s' not supported (instant or "
                   "bitrate)", s->timing);
        return;
    }
    s->bitrate_timing = !s->timing || !strcmp(s->timing, "bitrate");
    if (!s->mram_size || s->mram_size % 4 || s->mram_size > 0x10000) {
        error_setg(errp, "m_can: mram-size must be 4..65536, a multiple "
                   "of 4");
        return;
    }
    s->mram_words = s->mram_size / 4;
    /* no RAM migration of its own: vmstate_m_can carries the words */
    if (!memory_region_init_ram_flags_nomigrate(&s->mram_ram, OBJECT(s),
                                                "m_can.mram-ram",
                                                s->mram_size, 0, errp)) {
        return;
    }
    s->mram = memory_region_get_ram_ptr(&s->mram_ram);
    address_space_init(&s->mram_as, &s->mram_ram, "m_can.mram");
    s->tx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, m_can_tx_timer, s);
    s->tsw_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, m_can_tsw_timer, s);
    s->toc_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, m_can_toc_timer, s);
    s->boff_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, m_can_boff_timer, s);
    memory_region_init_io(&s->iomem, OBJECT(s), &m_can_ops, s, "m_can",
                          M_CAN_REG_SIZE);
    memory_region_init_io(&s->mram_mr, OBJECT(s), &m_can_mram_ops, s,
                          "m_can.mram", pow2ceil(s->mram_size));
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    memory_region_add_subregion(&s->mram_mr, 0, &s->mram_ram);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mram_mr);
    if (s->canbus && m_can_connect_to_bus(s, s->canbus) < 0) {
        error_setg(errp, "m_can: can't connect to the can-bus");
        return;
    }
}

static void m_can_unrealize(DeviceState *dev)
{
    MCanState *s = M_CAN(dev);

    if (s->bus_client.bus) {
        can_bus_remove_client(&s->bus_client);
    }
    address_space_destroy(&s->mram_as);
    timer_free(s->tx_timer);
    timer_free(s->tsw_timer);
    timer_free(s->toc_timer);
    timer_free(s->boff_timer);
}

static void m_can_instance_init(Object *obj)
{
    MCanState *s = M_CAN(obj);

    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq[0]);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq[1]);
    qdev_init_gpio_out_named(DEVICE(obj), s->fe, "fe", 3);
    qdev_init_gpio_out_named(DEVICE(obj), s->tx_dma, "tx-dma", 3);
    qdev_init_gpio_out_named(DEVICE(obj), &s->clkstop_ack_out, "clkstop-ack",
                             1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->rx_dominant, "rx-dominant", 1);
    qdev_init_gpio_in_named(DEVICE(obj), m_can_clkstop_req_in, "clkstop-req",
                            1);
    qdev_init_gpio_in_named(DEVICE(obj), m_can_suspend_in, "suspend", 1);
}

/* A version 1 stream: the counters from ECR, the timeout counter stopped */
static int m_can_post_load(void *opaque, int version_id)
{
    MCanState *s = opaque;

    if (version_id < 2) {
        s->tec = field(s->regs[R_ECR], 0, 8);
        s->rec = (s->regs[R_ECR] & ECR_RP) ? 128 : field(s->regs[R_ECR], 8, 7);
        s->toc_val = s->regs[R_TOCV] & 0xffff;
        s->toc_running = false;
    }
    s->bus_client.drives_dominant = m_can_tx_pin_dominant(s);
    /*
     * Back-pressure is recomputed: a held frame's retry is the migrated
     * tx_timer, which asks the receivers again (their FIFO fill levels
     * and NDAT came with them); rx-hold-max-ms counts from that try.
     */
    s->tx_held = false;
    s->tx_held_since = -1;
    return 0;
}

static const VMStateDescription vmstate_m_can = {
    .name = TYPE_M_CAN,
    .version_id = 4,
    .minimum_version_id = 1,
    .post_load = m_can_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, MCanState, M_CAN_NUM_REGS),
        VMSTATE_VARRAY_UINT32(mram, MCanState, mram_words, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_UINT8(txf_put, MCanState),
        VMSTATE_UINT8(txf_get, MCanState),
        VMSTATE_UINT8(tef_put, MCanState),
        VMSTATE_UINT8(tef_get, MCanState),
        VMSTATE_UINT8(tef_fill, MCanState),
        VMSTATE_UINT8_ARRAY(rxf_put, MCanState, 2),
        VMSTATE_UINT8_ARRAY(rxf_get, MCanState, 2),
        VMSTATE_UINT8_ARRAY(rxf_fill, MCanState, 2),
        VMSTATE_INT64(ts_base_ns, MCanState),
        VMSTATE_INT64(tx_free_ns, MCanState),
        VMSTATE_TIMER_PTR(tx_timer, MCanState),
        VMSTATE_INT64_V(rx_busy_ns, MCanState, 2),
        VMSTATE_TIMER_PTR_V(tsw_timer, MCanState, 2),
        VMSTATE_TIMER_PTR_V(toc_timer, MCanState, 2),
        VMSTATE_INT64_V(toc_base_ns, MCanState, 2),
        VMSTATE_UINT32_V(toc_val, MCanState, 2),
        VMSTATE_BOOL_V(toc_running, MCanState, 2),
        VMSTATE_UINT16_V(tec, MCanState, 2),
        VMSTATE_UINT16_V(rec, MCanState, 2),
        VMSTATE_TIMER_PTR_V(boff_timer, MCanState, 3),
        VMSTATE_UINT8_V(boff_seq, MCanState, 3),
        VMSTATE_BOOL_V(clkstop_req, MCanState, 4),
        VMSTATE_BOOL_V(clkstop_ack, MCanState, 4),
        VMSTATE_BOOL_V(suspend, MCanState, 4),
        VMSTATE_END_OF_LIST()
    },
};

static const Property m_can_properties[] = {
    DEFINE_PROP_LINK("canbus", MCanState, canbus, TYPE_CAN_BUS,
                     CanBusState *),
    DEFINE_PROP_UINT32("crel", MCanState, crel, 0x32380608),
    DEFINE_PROP_UINT32("mram-size", MCanState, mram_size,
                       M_CAN_MRAM_DEFAULT),
    DEFINE_PROP_UINT32("cclk-hz", MCanState, cclk_hz, 80000000),
    /*
     * Who acknowledges: another running node on the same can-bus, or a
     * client connected to a can-host-chardev bridge. With nobody, as on a
     * board with nothing plugged in, a frame ends in an ACK error and is
     * retransmitted (TRM 12.4.4.3.3.7; PSR.LEC 3h). force-ack=on makes
     * such a frame count as sent (a convenience, not hardware). The older
     * no-ack-error (now on by default) is kept for command lines that
     * name it: off means the same as force-ack=on.
     */
    DEFINE_PROP_BOOL("force-ack", MCanState, force_ack, false),
    DEFINE_PROP_BOOL("no-ack-error", MCanState, no_ack_error, true),
    DEFINE_PROP_STRING("timing", MCanState, timing),
    /*
     * QEMU-only back-pressure (m_can_rx_room()), a property of the bus,
     * outside the SoC, so opt-in: off (default), a full Rx FIFO loses the
     * frame with RFnL as on the board (TRM 12.4.4.3.7.2.1); on, a sender
     * holds a frame while every node that would store it is full, so a
     * slow vCPU loses none. rx-hold-max-ms: how long a frame is held at
     * most (0: no limit).
     */
    DEFINE_PROP_BOOL("rx-hold", MCanState, rx_hold, false),
    DEFINE_PROP_UINT32("rx-hold-max-ms", MCanState, rx_hold_max_ms, 10000),
};

static void m_can_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = m_can_realize;
    dc->unrealize = m_can_unrealize;
    dc->vmsd = &vmstate_m_can;
    rc->phases.hold = m_can_reset_hold;
    device_class_set_props(dc, m_can_properties);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
}

static const TypeInfo m_can_info = {
    .name = TYPE_M_CAN,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(MCanState),
    .instance_init = m_can_instance_init,
    .class_init = m_can_class_init,
};

static void m_can_register_types(void)
{
    type_register_static(&m_can_info);
}

type_init(m_can_register_types)
