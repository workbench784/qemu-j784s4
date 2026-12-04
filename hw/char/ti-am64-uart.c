/*
 * TI AM64x UART emulation
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/char/ti-am64-uart.h"
#include "migration/vmstate.h"
#include "hw/core/qdev-properties.h"
#include "qemu/log.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"
#include "trace.h"

/*
 * Log an access to a register slot the model doesn't have, once per slot
 * and direction. The canonical QOM path names the instance (e.g.
 * /machine/soc/main-uart[8]).
 */
static void am64_uart_log_unimp(AM64Uart *au, bool is_write, hwaddr addr,
                                uint64_t value, unsigned size)
{
    uint64_t *logged = is_write ? au->unimp_write_logged
                                : au->unimp_read_logged;
    unsigned slot = (addr >> au->regshift) & 127;
    uint64_t bit = 1ULL << (slot & 63);
    g_autofree char *path = NULL;

    if (logged[slot >> 6] & bit) {
        return;
    }
    logged[slot >> 6] |= bit;
    path = object_get_canonical_path(OBJECT(au));
    if (is_write) {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented write @0x%" HWADDR_PRIx
                      " size %u value 0x%" PRIx64 " ignored (logged once "
                      "per offset)\n", path, addr, size, value);
    } else {
        qemu_log_mask(LOG_UNIMP, "%s: unimplemented read @0x%" HWADDR_PRIx
                      " size %u returns 0 (logged once per offset)\n",
                      path, addr, size);
    }
}

/*
 * TI's UART (property "ti-regs"), from the J784S4 TRM SPRUJ52E 12.1.6 and
 * TI's register workbook J784S4_Registers_Public_20250808, sheet
 * 243_UART0 (every register, field, access and reset value of the 12
 * instances; the table docs/j784s4/blocks/uart/registers.md lists what is
 * done with each).
 * Index = offset / 4; the region is 512 bytes (TRM Table 2-1).
 *
 * Register access modes (TRM Table 12-81): configuration mode B (LCR =
 * 0xBF) turns 0x08 and 0x10-0x1C into EFR, XON1/2, XOFF1/2; configuration
 * mode A (LCR[7] = 1, LCR != 0xBF) and B hide UASR/BLR, ACREG and EBLR;
 * with EFR[4] (ENHANCED_EN) and MCR[6] (TCR_TLR) set, 0x18 and 0x1C are
 * TCR and TLR in every mode. EFR[4] unlocks IER[7:4], FCR[5:4], MCR[6:5].
 *
 * The UART function (MDR1 = 0, 2, 3), done through serial.c's 16550 core
 * and its SerialHooks: FIFO trigger levels (FCR, TLR, SCR[7:6], tables
 * 12-75, 12-76); auto-RTS/auto-CTS (EFR[7:6], TCR; the CTS input is the
 * QOM bool "cts", QEMU's chardev has none); software flow control (EFR[3:0]
 * all eight options, XON-any MCR[5], special character EFR[5]); the XOFF
 * and CTS/RTS/DSR interrupts (IER[7:5], SCR[5]); the wake-up interrupt
 * (SCR[4], SSR[1]) with WER[7]'s TX events; IER2/ISR2 FIFO-empty
 * interrupts and RHR_IT_DIS; the RX
 * timeout from TIMEOUTH:L or 4 x word length + 12 bits, EFR2[6]'s periodic
 * one (erratum i2310's workaround); the DMA request lines (FCR[3],
 * SCR[2:0], TX_DMA_THRESHOLD, SSR[2]); 16x, 13x and FREQ_SEL oversampling
 * for the line speed (MDR1, MDR3[1]); autobaud (MDR1 = 2, UASR); module
 * disable (MDR1 = 7), ECR's TX/RX enable and reset; EFR2 RHR overrun and
 * bit order; word length on the data (LCR[1:0]); RS-485 direction
 * (MDR3[4:3]) and the RTS* pin as a GPIO output; SYSC.SOFTRESET; the
 * LPSC's clock stop request and acknowledge by SYSC.IDLEMODE
 * (ti_uart_clkstop_eval()).
 *
 * The line: with "tx-pacing" (on by default) a character takes its frame
 * time at the line speed, plus TIMEGUARD bit times, before it reaches the
 * chardev or the loopback, and LSR TX_SR_E is 0 meanwhile; with
 * "rx-overrun" (off by default) the far end sends at the line speed without
 * waiting, so a full RX FIFO overruns. The modem inputs CTS, DSR, DCD, RI
 * are QOM bools (inactive at start), MCR[3:0] in loopback; their changes
 * set MSR[3:0].
 *
 * IrDA and CIR (MDR1 = 1, 4, 5, 6; 12.1.6.3.8.3, .4): the IR transmitter
 * with its frame closing (TXFLH:L or the EOT tag), store-and-controlled
 * start, underrun, RESUME, abort and SIP; the IrDA receiver with the
 * status FIFO, frame-length and overrun errors; the CIR receiver with its
 * start on a 1 bit and its stop after EBLR zeros or by ACREG[5]; the
 * IrDA/CIR views of IER, IIR and LSR. There is no IR transceiver: no
 * frame reaches the chardev, the IrDA and CIR receivers get what the
 * transmitter sends in MCR[4] loopback only. Logged once under -d unimp:
 * the IR line, SYSC wake-up and autoidle and WER[6:0] (no wake-up path in
 * this SoC model, Table 12-71), MDR2[3] pulse shaping. Not
 * on this device (TRM 12.1.6.1.4: synchronous, ISO7816, multi-drop,
 * 9-bit): MDR4, SCCR, ERHR/ETHR, MAR/MMR/MBR, EFR2[7,5:2] and ECR[5,0] are
 * kept or ignored per the sheet and logged.
 */
/* 16550 bits that serial.c keeps to itself */
#define TI_UART_LCR_DLAB    0x80
#define TI_UART_FCR_FE      0x01
#define TI_UART_FCR_RFR     0x02
#define TI_UART_FCR_XFR     0x04
#define TI_UART_FCR_DMA     0x08
#define TI_UART_LSR_DR      0x01
#define TI_UART_LSR_OE      0x02
#define TI_UART_LSR_BI      0x10
#define TI_UART_LSR_THRE    0x20
#define TI_UART_LSR_TEMT    0x40
#define TI_UART_LSR_RX_FIFO_STS 0x80
#define TI_UART_LCR_CONF_B  0xbf
#define TI_UART_LCR_BREAK   0x40
#define TI_UART_MCR_RTS     0x02
#define TI_UART_MCR_DTR     0x01
/* The modem inputs, in the order of MSR[7:4] (and of the change bits) */
#define TI_UART_IN_CTS      0x01
#define TI_UART_IN_DSR      0x02
#define TI_UART_IN_RI       0x04
#define TI_UART_IN_DCD      0x08
#define TI_UART_MCR_LOOP    0x10
#define TI_UART_IER_THRI    0x02
#define TI_UART_IER_XOFF    0x20
#define TI_UART_IER_RTS     0x40
#define TI_UART_IER_CTS     0x80
#define TI_UART_IIR_NO_INT  0x01
#define TI_UART_IIR_ID      0x0f
#define TI_UART_IIR_THRI    0x02
#define TI_UART_IIR_CTI     0x0c
#define TI_UART_IIR_XOFF    0x10    /* IT_TYPE 8: XOFF/special character */
#define TI_UART_IIR_MODEM   0x20    /* IT_TYPE 16: CTS, RTS, DSR inactive */
#define TI_UART_EFR_SW_RX   0x03    /* receiver compares XON/XOFF */
#define TI_UART_EFR_SW_TX   0x0c    /* transmit XON/XOFF */
#define TI_UART_EFR_ECB     0x10
#define TI_UART_EFR_SPECIAL 0x20
#define TI_UART_EFR_AUTO_RTS 0x40
#define TI_UART_EFR_AUTO_CTS 0x80
#define TI_UART_MCR_XON_ANY 0x20
#define TI_UART_MCR_TCRTLR  0x40
#define TI_UART_SCR_DMA_CTL 0x01
#define TI_UART_SCR_DMA_MODE 0x06
#define TI_UART_SCR_TX_EMPTY 0x08
#define TI_UART_SCR_WAKE_EN 0x10
#define TI_UART_SCR_DSR_IT  0x20
#define TI_UART_SCR_TX_GRANU1 0x40
#define TI_UART_SCR_RX_GRANU1 0x80
#define TI_UART_SSR_TX_FIFO_FULL 0x01
#define TI_UART_SSR_WAKE_STS 0x02
#define TI_UART_SSR_DMA_COUNTER_RST 0x04
#define TI_UART_WER_TX_WAKEUP_EN 0x80
#define TI_UART_MDR2_UART_PULSE 0x08
#define TI_UART_MDR3_NONDEFAULT_FREQ 0x02
#define TI_UART_MDR3_SET_DMA_TX_THRESHOLD 0x04
#define TI_UART_MDR3_DIR_POL 0x08
#define TI_UART_MDR3_DIR_EN 0x10
#define TI_UART_IER2_RXEMPTY 0x01
#define TI_UART_IER2_TXEMPTY 0x02
#define TI_UART_IER2_RHR_IT_DIS 0x04
#define TI_UART_EFR2_ENDIAN 0x01
#define TI_UART_EFR2_RHR_OVERRUN 0x02
#define TI_UART_EFR2_UNSUPPORTED 0xbc   /* MULTIDROP, C2/C4/C8, BROADCAST */
#define TI_UART_EFR2_TIMEOUT_BEHAVE 0x40
#define TI_UART_ECR_A_MULTIDROP 0x01
#define TI_UART_ECR_RX_RST  0x02
#define TI_UART_ECR_TX_RST  0x04
#define TI_UART_ECR_RX_EN   0x08
#define TI_UART_ECR_TX_EN   0x10
#define TI_UART_ECR_CLEAR_TX_PE 0x20
#define TI_UART_BLR_STS_FIFO_RESET 0x80
#define TI_UART_ACREG_EOT   0x01
#define TI_UART_ACREG_SCTX_EN 0x04
#define TI_UART_ACREG_SEND_SIP 0x08
#define TI_UART_ACREG_ABORT_EN 0x02
#define TI_UART_ACREG_DIS_TX_UNDERRUN 0x10
#define TI_UART_ACREG_DIS_IR_RX 0x20
#define TI_UART_ACREG_SD_MOD 0x40
#define TI_UART_MDR1_SCT    0x20
#define TI_UART_MDR1_FRAME_END_MODE 0x80
#define TI_UART_MDR2_IRTX_UNDERRUN 0x01
/* IIR_IRDA / IER_IRDA bits (IIR_CIR: [0], [1], [3], [5] the same) */
#define TI_UART_IR_RHR      0x01
#define TI_UART_IR_THR      0x02
#define TI_UART_IR_LAST_BYTE 0x04
#define TI_UART_IR_RX_OE    0x08
#define TI_UART_IR_STS_FIFO 0x10
#define TI_UART_IR_TX_STATUS 0x20
#define TI_UART_IR_LINE_STS 0x40
#define TI_UART_IR_EOF      0x80
/* IIR_CIR / IER_CIR [2]: the CIR receiver stopped after EBLR zeros */
#define TI_UART_CIR_RX_STOP 0x04
/* SFLSR: error flags of the oldest frame in the status FIFO */
#define TI_UART_SFLSR_CRC   0x02
#define TI_UART_SFLSR_ABORT 0x04
#define TI_UART_SFLSR_FL    0x08
#define TI_UART_SFLSR_OE    0x10
/* ir_rx_flags only: the frame's address matched neither EFR[1:0] address */
#define TI_UART_IR_RX_NOT_OURS 0x80
#define TI_UART_SYSC_SOFTRESET  0x02
#define TI_UART_SYSS_RESETDONE  0x01

/* MDR1[2:0] MODE_SELECT (TRM Table 12-82) */
enum {
    TI_UART_MODE_16X = 0,
    TI_UART_MODE_SIR = 1,
    TI_UART_MODE_AUTOBAUD = 2,
    TI_UART_MODE_13X = 3,
    TI_UART_MODE_MIR = 4,
    TI_UART_MODE_FIR = 5,
    TI_UART_MODE_CIR = 6,
    TI_UART_MODE_DISABLE = 7,
};

/* Register slots from 0x20 up (offset / 4) */
enum {
    TI_UART_MDR1 = 0x20 >> 2,
    TI_UART_MDR2 = 0x24 >> 2,
    TI_UART_SFLSR = 0x28 >> 2,          /* write: TXFLL */
    TI_UART_RESUME = 0x2c >> 2,         /* write: TXFLH */
    TI_UART_SFREGL = 0x30 >> 2,         /* write: RXFLL */
    TI_UART_SFREGH = 0x34 >> 2,         /* write: RXFLH */
    TI_UART_BLR = 0x38 >> 2,            /* configuration modes: UASR */
    TI_UART_ACREG = 0x3c >> 2,
    TI_UART_SCR = 0x40 >> 2,
    TI_UART_SSR = 0x44 >> 2,
    TI_UART_EBLR = 0x48 >> 2,
    TI_UART_MVR = 0x50 >> 2,
    TI_UART_SYSC = 0x54 >> 2,
    TI_UART_SYSS = 0x58 >> 2,
    TI_UART_WER = 0x5c >> 2,
    TI_UART_CFPS = 0x60 >> 2,
    TI_UART_RXFIFO_LVL = 0x64 >> 2,
    TI_UART_TXFIFO_LVL = 0x68 >> 2,
    TI_UART_IER2 = 0x6c >> 2,
    TI_UART_ISR2 = 0x70 >> 2,
    TI_UART_FREQ_SEL = 0x74 >> 2,
    TI_UART_ABAUD_1ST_CHAR = 0x78 >> 2,
    TI_UART_BAUD_2ND_CHAR = 0x7c >> 2,
    TI_UART_MDR3 = 0x80 >> 2,
    TI_UART_TX_DMA_THRESHOLD = 0x84 >> 2,
    TI_UART_MDR4 = 0x88 >> 2,
    TI_UART_EFR2 = 0x8c >> 2,
    TI_UART_ECR = 0x90 >> 2,
    TI_UART_TIMEGUARD = 0x94 >> 2,
    TI_UART_TIMEOUTL = 0x98 >> 2,
    TI_UART_TIMEOUTH = 0x9c >> 2,
    TI_UART_SCCR = 0xa0 >> 2,
    TI_UART_ERHR = 0xa4 >> 2,           /* write: ETHR */
    TI_UART_MAR = 0xa8 >> 2,
    TI_UART_MMR = 0xac >> 2,
    TI_UART_MBR = 0xb0 >> 2,
};

/* MVR: scheme 1, function 0x742, RTL 9, revision 6.3 (sheet reset value) */
#define TI_UART_MVR_VALUE   0x47424e03
#define TI_UART_FIFO_SIZE   64
#define TI_UART_REGION_SIZE 0x200
#define TI_UART_FW_BAUD     115200

/* Functions logged once each (flow_logged bits) */
enum {
    TI_UART_LOG_IR = 1 << 3,
    TI_UART_LOG_PULSE = 1 << 4,
    TI_UART_LOG_SYSC = 1 << 5,
    TI_UART_LOG_WER = 1 << 6,
    TI_UART_LOG_TIMEGUARD = 1 << 7,
    TI_UART_LOG_MDR4 = 1 << 8,
    TI_UART_LOG_EFR2 = 1 << 9,
    TI_UART_LOG_ECR = 1 << 10,
    TI_UART_LOG_SCCR = 1 << 11,
    TI_UART_LOG_MULTIDROP = 1 << 12,
    TI_UART_LOG_9BIT = 1 << 13,
    TI_UART_LOG_DMA2 = 1 << 14,
};

/*
 * Registers from 0x20 up kept as written: reset value and the bits that
 * are stored (R/W in the sheet). Sheet 243_UART0 per register.
 */
static const struct {
    uint8_t idx, reset, mask;
} ti_uart_plain_regs[] = {
    { TI_UART_MDR1, 0x07, 0xff },
    { TI_UART_MDR2, 0x00, 0xfe },       /* [0] IRTX_UNDERRUN is R */
    { TI_UART_BLR, 0x40, 0x40 },        /* [7] STS_FIFO_RESET self-clears */
    { TI_UART_ACREG, 0x00, 0xf2 },      /* [3:2] W1TS self-clearing, [0] W1TS */
    { TI_UART_SCR, 0x00, 0xff },
    { TI_UART_SSR, TI_UART_SSR_DMA_COUNTER_RST, TI_UART_SSR_DMA_COUNTER_RST },
    { TI_UART_EBLR, 0x00, 0xff },
    { TI_UART_SYSC, 0x00, 0x1d },       /* [1] SOFTRESET reads 0 */
    { TI_UART_WER, 0xff, 0xff },
    { TI_UART_CFPS, 0x69, 0xff },
    { TI_UART_IER2, 0x00, 0x07 },
    { TI_UART_ISR2, 0x03, 0x00 },       /* W1TC */
    { TI_UART_FREQ_SEL, 0x1a, 0xff },
    { TI_UART_MDR3, 0x00, 0x1f },
    { TI_UART_TX_DMA_THRESHOLD, 0x00, 0x3f },
    { TI_UART_MDR4, 0x00, 0x7f },
    { TI_UART_EFR2, 0x00, 0xff },
    { TI_UART_ECR, 0x18, 0x18 },        /* [5,2:0] W, act on write */
    { TI_UART_TIMEGUARD, 0x00, 0xff },
    { TI_UART_TIMEOUTL, 0x00, 0xff },
    { TI_UART_TIMEOUTH, 0x00, 0xff },
    { TI_UART_SCCR, 0x07, 0xc7 },
    { TI_UART_MAR, 0x00, 0xff },
    { TI_UART_MMR, 0x00, 0xff },
    { TI_UART_MBR, 0x00, 0xff },
};

static int ti_uart_plain_reg(unsigned idx)
{
    for (int i = 0; i < ARRAY_SIZE(ti_uart_plain_regs); i++) {
        if (ti_uart_plain_regs[i].idx == idx) {
            return i;
        }
    }
    return -1;
}

static void ti_uart_log_flow(AM64Uart *au, uint32_t bit, const char *what)
{
    g_autofree char *path = NULL;

    if (au->flow_logged & bit) {
        return;
    }
    au->flow_logged |= bit;
    path = object_get_canonical_path(OBJECT(au));
    qemu_log_mask(LOG_UNIMP, "%s: %s not modelled (logged once)\n",
                  path, what);
}

static unsigned ti_uart_mode(AM64Uart *au)
{
    return au->regs[TI_UART_MDR1] & 7;
}

/* IrDA (SIR, MIR, FIR) or CIR: the stub */
static bool ti_uart_ir_mode(AM64Uart *au)
{
    unsigned m = ti_uart_mode(au);

    return m == TI_UART_MODE_SIR || m == TI_UART_MODE_MIR ||
           m == TI_UART_MODE_FIR || m == TI_UART_MODE_CIR;
}

static bool ti_uart_uart_mode(AM64Uart *au)
{
    unsigned m = ti_uart_mode(au);

    return m == TI_UART_MODE_16X || m == TI_UART_MODE_13X ||
           m == TI_UART_MODE_AUTOBAUD;
}

/* The receiver takes bytes off the line (else the chardev keeps them) */
static bool ti_uart_rx_on(AM64Uart *au)
{
    return ti_uart_uart_mode(au) && (au->regs[TI_UART_ECR] & TI_UART_ECR_RX_EN);
}

static bool ti_uart_tx_on(AM64Uart *au)
{
    return ti_uart_uart_mode(au) && (au->regs[TI_UART_ECR] & TI_UART_ECR_TX_EN);
}

/* HW-VERIFY(uart): a write to 0x18 or 0x1C reaches TCR or TLR only in the TCR_TLR submode (EFR[4] and MCR[6]), in every LCR mode; TI: Table 12-81's write column names TCR alone at 0x18 in operational mode; Tables 12-78 to 12-80 and MCR[6] make the submode the condition; check: EFR[4] = 0: write 0x18 in operational mode, then enter the submode and read TCR */
static bool ti_uart_tcrtlr(AM64Uart *au)
{
    return (au->efr & TI_UART_EFR_ECB) && (au->mcr_hi & TI_UART_MCR_TCRTLR);
}

static unsigned ti_uart_word_bits(SerialState *s)
{
    return (s->lcr & 3) + 5;
}

/*
 * LCR[1:0]: 5 to 8 data bits; EFR2[0]: MSB first on the line. In
 * autobaud (MDR1 = 2) LCR[5:0] is not used (TRM 12.1.6.3.8.1.3.4): the
 * length is UASR's, the model's detection gives 8 bits.
 */
static uint8_t ti_uart_line_byte(AM64Uart *au, uint8_t ch)
{
    unsigned n = ti_uart_mode(au) == TI_UART_MODE_AUTOBAUD ? 8 :
                 ti_uart_word_bits(&au->serial);
    uint8_t v = ch & ((1u << n) - 1), r = 0;

    if (!(au->regs[TI_UART_EFR2] & TI_UART_EFR2_ENDIAN)) {
        return v;
    }
    for (unsigned i = 0; i < n; i++) {
        if (v & (1u << i)) {
            r |= 1u << (n - 1 - i);
        }
    }
    return r;
}

/* FIFO trigger levels, TRM SPRUJ52E tables 12-75 (TX) and 12-76 (RX) */
static unsigned ti_uart_rx_trigger(AM64Uart *au)
{
    static const uint8_t fcr_level[4] = { 8, 16, 56, 60 };
    unsigned tlr = au->tlr >> 4, fcr = au->fcr >> 6;

    if (au->regs[TI_UART_SCR] & TI_UART_SCR_RX_GRANU1) {
        /* HW-VERIFY(uart): with SCR[7] RX_TRIG_GRANU1 (or SCR[6] TX_TRIG_GRANU1) set and both the TLR nibble and the FCR trigger bits zero, the UART uses a trigger of 1 character (1 space); TI: TRM SPRUJ52E Tables 12-75 and 12-76 call the all-zero combination unsupported behaviour and give no level; check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000): with devmem2 write LCR 0x0285000C = 0xBF, EFR 0x02850008 = 0x10, LCR = 0x80, DLL 0x02850000 = 0x1A, MCR 0x02850010 = 0x50 (TCR_TLR and loopback), TLR 0x0285001C = 0, LCR = 0x03, FCR 0x02850008 = 0x01, SCR 0x02850040 = 0x80, MDR1 0x02850020 = 0, IER 0x02850004 = 0x01, then one byte to THR 0x02850000 and read IIR 0x02850008: the model is right if IIR reads 0xC4 (RHR interrupt) after the single looped byte */
        /* 1 to 63; all zeros is "unsupported behavior": take 1 */
        return MAX((tlr << 2) | fcr, 1);
    }
    return tlr ? tlr * 4 : fcr_level[fcr];
}

/* Spaces in the TX FIFO at which the THR interrupt comes */
static unsigned ti_uart_tx_trigger(AM64Uart *au)
{
    static const uint8_t fcr_level[4] = { 8, 16, 32, 56 };
    unsigned tlr = au->tlr & 0xf, fcr = (au->fcr >> 4) & 3;

    if (au->regs[TI_UART_SCR] & TI_UART_SCR_TX_GRANU1) {
        return MAX((tlr << 2) | fcr, 1);
    }
    return tlr ? tlr * 4 : fcr_level[fcr];
}

static unsigned ti_uart_rx_level(SerialState *s)
{
    if (s->fcr & TI_UART_FCR_FE) {
        return fifo8_num_used(&s->recv_fifo);
    }
    return !!(s->lsr & TI_UART_LSR_DR);
}

static unsigned ti_uart_tx_level(SerialState *s)
{
    if (s->fcr & TI_UART_FCR_FE) {
        return fifo8_num_used(&s->xmit_fifo);
    }
    return !(s->lsr & TI_UART_LSR_THRE);
}

/*
 * IrDA and CIR interrupts (TRM SPRUJ52E Tables 12-73 and 12-74): one bit
 * per source, no priority. RHR and THR as in UART mode; IrDA: the last
 * byte of a frame at RHR, RX overrun (latched until RESUME is read), the
 * status FIFO at its trigger level (MDR2[2:1]: 1, 4, 7, 8 entries), a
 * frame with a CRC, abort or frame-length error in the status FIFO, TX
 * status and received EOF (latched); CIR (sheet 243_UART0 UART_IIR_CIR):
 * RHR and THR, the receiver's stop after EBLR zeros and RX overrun
 * (latched), TX status.
 */
static const uint8_t ti_uart_sts_trig[4] = { 1, 4, 7, 8 };

static bool ti_uart_irda_mode(AM64Uart *au)
{
    return ti_uart_ir_mode(au) && ti_uart_mode(au) != TI_UART_MODE_CIR;
}

/* HW-VERIFY(uart): IER[7:4] (IER_IRDA EOF, LINE_STS, TX_STATUS, STS_FIFO_TRIG; IER_CIR TX_STATUS) are writable in IrDA and CIR modes without EFR[4] ENHANCED_EN; TI: sheet 243_UART0 UART_IER_IRDA/UART_IER_CIR give the fields as R/W and say nothing of EFR[4], which UART_EFR[4] names for IER[7:4] in general; check: EFR = 0, MDR1 = 1, write IER = F0h and read it back (F0h?) */
static uint8_t ti_uart_ir_ier(AM64Uart *au)
{
    return (au->serial.ier & 0x0f) | au->ier_hi;
}

/* Status FIFO entry: frame length [11:0], SFLSR[4:1] in [15:12] */
static uint8_t ti_uart_sts_flags(uint16_t e)
{
    return (e >> 12) << 1;
}

static uint16_t ti_uart_sts_top(AM64Uart *au)
{
    return au->ir_sts_num ? au->ir_sts[au->ir_sts_rd] : 0;
}

static bool ti_uart_sts_error(AM64Uart *au)
{
    for (unsigned i = 0; i < au->ir_sts_num; i++) {
        if (ti_uart_sts_flags(au->ir_sts[(au->ir_sts_rd + i) & 7]) &
            (TI_UART_SFLSR_CRC | TI_UART_SFLSR_ABORT | TI_UART_SFLSR_FL)) {
            return true;
        }
    }
    return false;
}

/* IIR_IRDA / IIR_CIR before IER */
static uint8_t ti_uart_ir_iir(AM64Uart *au)
{
    SerialState *s = &au->serial;
    unsigned lvl = ti_uart_rx_level(s);
    uint8_t v = s->thr_ipending ? TI_UART_IR_THR : 0;

    if ((s->fcr & TI_UART_FCR_FE) ? lvl >= s->recv_fifo_itl : lvl) {
        v |= TI_UART_IR_RHR;
    }
    if (!ti_uart_irda_mode(au)) {
        return v | (au->ir_pend & (TI_UART_CIR_RX_STOP | TI_UART_IR_RX_OE |
                                   TI_UART_IR_TX_STATUS));
    }
    if (lvl && (au->ir_rx_tags & 1)) {
        v |= TI_UART_IR_LAST_BYTE;
    }
    if (au->ir_sts_num >=
        ti_uart_sts_trig[(au->regs[TI_UART_MDR2] >> 1) & 3]) {
        v |= TI_UART_IR_STS_FIFO;
    }
    if (ti_uart_sts_error(au)) {
        v |= TI_UART_IR_LINE_STS;
    }
    return v | (au->ir_pend & (TI_UART_IR_RX_OE | TI_UART_IR_TX_STATUS |
                               TI_UART_IR_EOF));
}

/*
 * The interrupt line: serial.c's (the UART mode interrupts of Table
 * 12-72, with TI's two lowest from ti_uart_hook_low_iir()), or in IrDA and
 * CIR modes those above, ORed with the wake-up interrupt (SCR[4], SSR[1]:
 * "The IIR register is not modified when it occurs") and the IER2/ISR2
 * FIFO-empty interrupts.
 */
/* HW-VERIFY(uart): MCR[3]'s forcing of the IRQ outputs to inactive in loopback means the 16C750's OUT pins, not the module interrupt, which stays active in loopback; TI: sheet 243_UART0 UART_MCR[3] CD_STS_CH text, silent on which outputs; check: MCR = 10h, IER = 02h with THR empty: is the interrupt line high? */
/*
 * The clock stop handshake (TRM SPRUJ52E 12.1.6.3.4, sheet 244 SYSC.IDLEMODE
 * "power management req/ack control"): the LPSC's request is acknowledged
 * at once in force-idle (0), never in no-idle (1), and in smart-idle (2;
 * 3, reserved, as 2) once the module has nothing under way: the transmit
 * FIFO and shift register empty (LSR TX_SR_E) and no received data waiting
 * (LSR RX_FIFO_E clear). The acknowledge holds until the request drops.
 *
 * HW-VERIFY(uart): in smart-idle (SYSC.IDLEMODE 2) the clock stop acknowledge waits for an empty transmitter (LSR[6] TX_SR_E 1) and an empty receiver (LSR[0] 0), and once given holds until the request drops; force-idle acknowledges at once, no-idle never; TI: sheet 244 UART_SYSC IDLEMODE "acknowledgement to an idle request is given based in the internal activity of the module", 12.1.6.3.4.4 Table 12-71 lists the idle modes without the activity that delays it; check: UART2 (0x02820000) with LPSC 44 in Enable, SYSC 0x02820054 = 0x10, MCR 0x02820010 = 0x10 (loopback), MDR1 0x02820020 = 0, one THR write: MDCTL_44 0x00400AB0 = 2, PTCMD 0x00400120 = 2, PTSTAT 0x00400128 reads 2 (model) until RHR 0x02820000 is read, then MDSTAT_44 0x004008B0 reads 2
 */
static void ti_uart_clkstop_eval(AM64Uart *au)
{
    uint8_t lsr = au->serial.lsr;
    bool ack;

    if (!au->cs_req) {
        ack = false;
    } else if (au->cs_ack) {
        ack = true;
    } else {
        switch ((au->regs[TI_UART_SYSC] >> 3) & 3) {
        case 0:
            ack = true;
            break;
        case 1:
            ack = false;
            break;
        default:
            ack = (lsr & TI_UART_LSR_TEMT) && !(lsr & TI_UART_LSR_DR);
            break;
        }
    }
    if (ack != au->cs_ack) {
        au->cs_ack = ack;
        qemu_set_irq(au->clkstop_ack, ack);
    }
}

/* The LPSC's clock stop request, a level */
static void ti_uart_clkstop_req_in(void *opaque, int n, int level)
{
    AM64Uart *au = opaque;

    au->cs_req = level;
    ti_uart_clkstop_eval(au);
}

static void ti_uart_dma_map(AM64Uart *au, unsigned *tx_line,
                            unsigned *rx_line);

/*
 * WER[7] EVENT_7_TX_WAKEUP_EN (TRM SPRUJ52E 12.1.6.3.5.1.2): "Wake-up can
 * also occur if the WER[7] TX_WAKEUP_EN is set to 1 and one of the
 * following events occurs": the THR interrupt enabled and occurring
 * (omitted if a TX DMA request is enabled), the TX DMA request enabled and
 * occurring, TX_STATUS_IT enabled and occurring (IrDA and CIR modes). The
 * event is the wake-up interrupt of SCR[4]: SSR[1] and the interrupt line,
 * cleared only by SCR[4] = 0.
 */
/* HW-VERIFY(uart): WER[7] TX_WAKEUP_EN counts in the IrDA and CIR modes too (TX_STATUS_IT and the THR interrupt wake as in UART mode); TI: 12.1.6.3.5.1.2 names TX_STATUS_IT "(IrDA and CIR modes)" as a WER[7] event, while Tables 12-84 and 12-85 list only UART_WER[6-4] as used by the IrDA and CIR functions; check: MAIN UART5 (0x02850000) in SIR (MDR1 0x02850020 = 1), TXFLL 0x02850028 = 1, SCR 0x02850040 = 0x10, WER 0x0285005C = 0x80, IER 0x02850004 = 0x20: write one byte to THR, wait 1 ms, read SSR 0x02850044 (bit 1 set by the model) */
static bool ti_uart_tx_wake_cond(AM64Uart *au)
{
    SerialState *s = &au->serial;
    unsigned tx_line, rx_line;

    ti_uart_dma_map(au, &tx_line, &rx_line);
    if (tx_line < 2) {
        return au->dma_tx;
    }
    if (ti_uart_ir_mode(au)) {
        return ti_uart_ir_iir(au) & ti_uart_ir_ier(au) &
               (TI_UART_IR_THR | TI_UART_IR_TX_STATUS);
    }
    return s->thr_ipending && (s->ier & TI_UART_IER_THRI);
}

/* HW-VERIFY(uart): the WER[7] TX wake-up sets SSR[1] (the SCR[4] wake-up interrupt) on the rising edge of the TX event only, while SCR[4] and WER[7] are both 1; an event already pending when SCR[4] or WER[7] is set does not wake; WER[6:0] do not gate the RX, CTS* and DSR* wake-up of SCR[4]; TI: 12.1.6.3.5.1.2 says wake-up "can also occur if the WER[7] TX_WAKEUP_EN is set to 1 and one of the following events occurs", SSR[1] names RX, CTS* and DSR* only, Table 12-71 says wake-up sources enable is not available on this device, sheet 243_UART0 UART_WER gives [6:0] as system wake-up enables; check: MAIN UART5 (0x02850000) with MDR1 0x02850020 = 0, IER 0x02850004 = 0, SCR 0x02850040 = 0x10, WER 0x0285005C = 0x80: write IER = 0x02 and read SSR 0x02850044 (bit 1 set by the model); then SCR = 0, WER = 0, SCR = 0x10, IER = 0, IER = 0x02: SSR bit 1 stays 0 in the model */
/* returns true when SSR[1] was set */
static bool ti_uart_tx_wake_eval(AM64Uart *au)
{
    bool cond = ti_uart_tx_wake_cond(au);
    bool set = false;

    if (cond && !au->tx_wake &&
        (au->regs[TI_UART_SCR] & TI_UART_SCR_WAKE_EN) &&
        (au->regs[TI_UART_WER] & TI_UART_WER_TX_WAKEUP_EN) &&
        !(au->regs[TI_UART_SSR] & TI_UART_SSR_WAKE_STS)) {
        au->regs[TI_UART_SSR] |= TI_UART_SSR_WAKE_STS;
        set = true;
    }
    au->tx_wake = cond;
    return set;
}

static void ti_uart_update_line(AM64Uart *au)
{
    bool level;

    ti_uart_clkstop_eval(au);
    ti_uart_tx_wake_eval(au);

    if (ti_uart_ir_mode(au)) {
        level = ti_uart_ir_iir(au) & ti_uart_ir_ier(au);
    } else {
        level = au->core_level;
    }
    if ((au->regs[TI_UART_SCR] & TI_UART_SCR_WAKE_EN) &&
        (au->regs[TI_UART_SSR] & TI_UART_SSR_WAKE_STS)) {
        level = true;
    }
    if (au->regs[TI_UART_IER2] & au->regs[TI_UART_ISR2] & 3) {
        level = true;
    }
    qemu_set_irq(au->irq, level);
}

static void ti_uart_irq_update(AM64Uart *au)
{
    serial_update_irq(&au->serial);     /* calls ti_uart_core_irq() */
}

static void ti_uart_modem_update(AM64Uart *au);

static void ti_uart_core_irq(void *opaque, int n, int level)
{
    AM64Uart *au = opaque;
    SerialState *s = &au->serial;

    au->core_level = level;
    if (s->poll_msl >= 0 && !(s->mcr & TI_UART_MCR_LOOP) &&
        (s->msr >> 4) != au->modem_in) {
        /* serial.c polled a chardev's modem lines into MSR */
        ti_uart_modem_update(au);
    }
    ti_uart_update_line(au);
}

/* An RX or TX FIFO became empty: ISR2's latches (W1TC) */
/* HW-VERIFY(uart): ISR2[1:0] are latches set at the moment the TX or RX FIFO becomes empty (not levels); TI: sheet 243_UART0 UART_ISR2 says interrupt pending, W1TC, reset 3h, silent on the set condition; check: ISR2 = 3 written with both FIFOs empty and idle: read it back (0 = latch, 3 = level) */
static void ti_uart_fifo_empty(AM64Uart *au, uint8_t bits)
{
    if ((au->regs[TI_UART_ISR2] & bits) != bits) {
        au->regs[TI_UART_ISR2] |= bits;
        ti_uart_update_line(au);
    }
}

/*
 * DMA requests (TRM 12.1.6.3.6.4). Mode from FCR[3] (SCR[0] = 0) or
 * SCR[2:1]: 1 = REQ[0] TX and REQ[1] RX, 2 = REQ[0] RX, 3 = REQ[0] TX.
 * TX: asserted while the TX FIFO is below the threshold (64 - TX trigger,
 * or TX_DMA_THRESHOLD with MDR3[2] if it plus the trigger fits in 64), and
 * deasserted once the TX trigger's number of bytes is written, then
 * compared again. RX: asserted when the RX FIFO reaches its trigger,
 * deasserted once that many bytes are read. FIFO off: one character each
 * (THR empty, RHR full).
 */
/* HW-VERIFY(uart): a DMA request that is deasserted (its trigger's number of bytes written or read) and asserted again by the next level compare drops for a moment, a zero-time low pulse in the model, so an edge-triggered DMA event sees a new edge for each burst; TI: 12.1.6.3.6.4.2 says the request "is deasserted" and "is again asserted if the FIFO can receive the number of bytes defined by the UART_TLR register", silent on how long it stays low; FIFO off: one request per character (12.1.6.3.6.4); check: a main UART in DMA mode 1 (SCR 0x40 = 0x01 | 0x02, FCR with TX trigger 8) on a PDMA X-Y channel, transfer 64 bytes: the board is right for the model if the channel's event count is 8 */
/*
 * The DMA mode (SCR[2:1] when SCR[0] is set, else FCR[3]) maps the TX and
 * RX requests onto UART_nDMA_REQ[0] and [1] (12.1.6.3.6.4.1); 2 = no line.
 */
static void ti_uart_dma_map(AM64Uart *au, unsigned *tx_line,
                            unsigned *rx_line)
{
    uint8_t scr = au->regs[TI_UART_SCR];
    unsigned mode = (scr & TI_UART_SCR_DMA_CTL)
                    ? (scr & TI_UART_SCR_DMA_MODE) >> 1
                    : !!(au->fcr & TI_UART_FCR_DMA);

    *tx_line = *rx_line = 2;
    switch (mode) {
    case 1:
        *tx_line = 0;
        *rx_line = 1;
        break;
    case 2:
        *rx_line = 0;
        break;
    case 3:
        *tx_line = 0;
        break;
    }
}

/* the two lines' levels for the requests as they stand, bit i = line i */
static uint8_t ti_uart_dma_levels(AM64Uart *au)
{
    unsigned tx_line, rx_line;
    uint8_t levels = 0;

    ti_uart_dma_map(au, &tx_line, &rx_line);
    if (au->dma_tx && tx_line < 2) {
        levels |= 1u << tx_line;
    }
    if (au->dma_rx && rx_line < 2) {
        levels |= 1u << rx_line;
    }
    return levels;
}

static void ti_uart_update_dma(AM64Uart *au)
{
    SerialState *s = &au->serial;
    unsigned tx_line, rx_line;
    uint8_t levels, drops = 0;
    unsigned tx_trig = 1, rx_trig = 1, tx_thr = 1;
    bool tx_cond, rx_cond, tx_drop = false, rx_drop = false;

    if (s->fcr & TI_UART_FCR_FE) {
        unsigned reg = au->regs[TI_UART_TX_DMA_THRESHOLD];

        tx_trig = ti_uart_tx_trigger(au);
        tx_thr = 64 - MIN(tx_trig, 64);
        if ((au->regs[TI_UART_MDR3] & TI_UART_MDR3_SET_DMA_TX_THRESHOLD) &&
            reg + tx_trig <= TI_UART_FIFO_SIZE) {
            tx_thr = reg;
        }
        tx_cond = ti_uart_tx_level(s) < tx_thr;
        rx_trig = ti_uart_rx_trigger(au);
        rx_cond = ti_uart_rx_level(s) >= rx_trig;
    } else {
        /* single character transfers: THR empty, RHR full */
        tx_cond = !!(s->lsr & TI_UART_LSR_THRE);
        rx_cond = !!(s->lsr & TI_UART_LSR_DR);
    }
    /*
     * A request stays asserted until its trigger's number of bytes has
     * gone (12.1.6.3.6.4.2), then is deasserted and the level compared
     * again; with the FIFO off the one character (dma_*_cnt counts it).
     */
    if (au->dma_tx && au->dma_tx_cnt >= tx_trig) {
        au->dma_tx = false;
        tx_drop = true;
    }
    if (!au->dma_tx && tx_cond) {
        au->dma_tx = true;
        au->dma_tx_cnt = 0;
    } else if (au->dma_tx && !(s->fcr & TI_UART_FCR_FE) && !tx_cond) {
        au->dma_tx = false;         /* FIFO off: THR taken by the CPU */
    }
    if (au->dma_rx && au->dma_rx_cnt >= rx_trig) {
        au->dma_rx = false;
        rx_drop = true;
    }
    if (!au->dma_rx && rx_cond) {
        au->dma_rx = true;
        au->dma_rx_cnt = 0;
    } else if (au->dma_rx && !(s->fcr & TI_UART_FCR_FE) && !rx_cond) {
        au->dma_rx = false;         /* FIFO off: RHR read by the CPU */
    }
    ti_uart_dma_map(au, &tx_line, &rx_line);
    if (tx_drop && tx_line < 2) {
        drops |= 1u << tx_line;
        au->tx_wake = false;    /* dropped: asserting again is an event */
    }
    if (rx_drop && rx_line < 2) {
        drops |= 1u << rx_line;
    }
    levels = ti_uart_dma_levels(au);
    /*
     * Drive a line only when its level changes, or for the low pulse of a
     * request dropped and asserted again: a line no mode maps (DMA mode 0,
     * or REQ[1] in modes 2 and 3) is left alone, as is a request that
     * stays up across register accesses.
     */
    for (unsigned i = 0; i < 2; i++) {
        bool level = levels & (1u << i);
        bool was = au->dma_level & (1u << i);

        if (level && was && (drops & (1u << i))) {
            trace_ti_uart_dma_req(au, i, 0);    /* deasserted, then again */
            qemu_set_irq(au->dma_req[i], 0);
            was = false;
        }
        if (level != was) {
            trace_ti_uart_dma_req(au, i, level);
            qemu_set_irq(au->dma_req[i], level);
        }
    }
    au->dma_level = levels;
    if (ti_uart_tx_wake_eval(au)) {
        ti_uart_update_line(au);        /* the TX DMA request woke it */
    }
}

/*
 * The modem inputs CTS*, DSR*, RI*, DCD* (true = active, pin low). In
 * loopback they are MCR[1], MCR[0], MCR[2], MCR[3] (sheet 243_UART0 MSR,
 * "or MCR[1] in loop back" and so on); else the chardev's, when it has
 * modem lines (a host serial port: serial.c polls them into MSR), or the
 * QOM bools.
 */
static uint8_t ti_uart_modem_lines(AM64Uart *au)
{
    SerialState *s = &au->serial;

    if (s->mcr & TI_UART_MCR_LOOP) {
        return ((s->mcr >> 1) & 1) | ((s->mcr & 1) << 1) | (s->mcr & 0x0c);
    }
    if (s->poll_msl >= 0) {
        return (s->msr >> 4) & (au->modem_full ? 0xf : TI_UART_IN_CTS);
    }
    if (!au->modem_full) {
        /* no DSR*, DCD*, RI* pins (TRM 12.1.6.1.1): they read inactive */
        return au->cts ? TI_UART_IN_CTS : 0;
    }
    return (au->cts ? TI_UART_IN_CTS : 0) | (au->dsr ? TI_UART_IN_DSR : 0) |
           (au->ri ? TI_UART_IN_RI : 0) | (au->dcd ? TI_UART_IN_DCD : 0);
}

/*
 * An input may have changed: MSR[7:4], the change bits MSR[3:0] (RI_STS
 * only for RI* going high, "low to high"), the modem status interrupt
 * through them (serial.c), the CTS and DSR interrupts on a change from
 * active to inactive (Table 12-72, IER[7], SCR[5]), a wake-up event on a
 * falling edge of the CTS* or DSR* pin (SCR[4]), and auto-CTS.
 */
/* HW-VERIFY(uart): in loopback the CTS and DSR interrupts and auto-CTS follow MCR[1] and MCR[0] as MSR does, and switching MCR[4] sets the change bits of the inputs that differ; TI: sheet 243_UART0 MSR gives loopback for MSR[7:0] only; Table 12-72 and 12.1.6.3.8.1.3.2 speak of the pins; check: MCR = 12h then 10h with IER[7] = 1 and read IIR (20h?); EFR[7] = 1, MCR = 10h, write THR and see whether it loops back */
static void ti_uart_modem_update(AM64Uart *au)
{
    SerialState *s = &au->serial;
    uint8_t new = ti_uart_modem_lines(au), old = au->modem_in;
    uint8_t delta = new ^ old, rose = new & ~old, fell = old & ~new;

    if ((s->msr >> 4) != new) {
        s->msr = (s->msr & 0x0f) | (new << 4);
    }
    if (!delta) {
        return;
    }
    au->modem_in = new;
    s->msr |= (delta & ~TI_UART_IN_RI) | (fell & TI_UART_IN_RI);
    if ((fell & TI_UART_IN_CTS) && (au->ier_hi & TI_UART_IER_CTS)) {
        au->modem_pending |= TI_UART_IER_CTS;
    }
    if ((fell & TI_UART_IN_DSR) &&
        (au->regs[TI_UART_SCR] & TI_UART_SCR_DSR_IT)) {
        au->modem_pending |= TI_UART_SCR_DSR_IT;
    }
    /* HW-VERIFY(uart): the wake-up event (SCR[4], SSR[1]) comes from the RX, CTS* and DSR* pins only, not from MCR[1:0] in loopback; TI: 12.1.6.3.5.1.2 says falling edge of pins RX, CTS* or DSR*, silent on loopback; check: SCR[4] = 1, MCR 10h then 12h, read SSR[1] */
    if ((rose & (TI_UART_IN_CTS | TI_UART_IN_DSR)) &&
        !(s->mcr & TI_UART_MCR_LOOP) &&
        (au->regs[TI_UART_SCR] & TI_UART_SCR_WAKE_EN)) {
        au->regs[TI_UART_SSR] |= TI_UART_SSR_WAKE_STS;
    }
    if ((rose & TI_UART_IN_CTS) && au->tx_bh) {
        qemu_bh_schedule(au->tx_bh);        /* auto-CTS */
    }
    ti_uart_irq_update(au);
}

/*
 * The DTR* pin (TRM Table 12-68 note 7, sheet 243_UART0 UART_MCR[0]):
 * active (low) with MCR[0] = 1, inactive (high) with MCR[0] = 0, so also
 * after a module reset (MCR reset 0h). Only the MAIN domain instances
 * have the pin (12.1.6.1.1); on the others the line is left unconnected.
 */
/* HW-VERIFY(uart): DTR* is inactive (high) in loopback (MCR[4] = 1) whatever MCR[0] is, as TI says for RTS*; TI: Table 12-68 note 4 says RTS* becomes inactive in loopback mode, note 7 and sheet 243_UART0 UART_MCR[0] say only that MCR[0] = 1 activates DTR*, silent on loopback; check: MAIN UART0 with DTR pinned out, MCR 0x02800010 = 0x01 (DTR* low on a scope), then MCR = 0x11: the model is right if DTR* goes high */
/*
 * The IrDA transceiver's SD/MODE output (TRM SPRUJ52E 12.1.6.2, Table 12-70
 * note 3; sheet 243_UART0 UART_ACREG[6] SD_MOD): high while SD_MOD = 0,
 * low while SD_MOD = 1. The pin is the instance's "sd" GPIO out
 * (true = high), driven again on every ACREG write and at reset.
 */
/* HW-VERIFY(uart): the SD pin follows ACREG[6] in every MDR1 mode, not only in IrDA; TI: sheet 243_UART0 UART_ACREG[6] (0: SD high, 1: SD low) and Table 12-70 list SD with the IrDA pins, silent on the UART and CIR modes; check: MDR1 = 0, ACREG = 40h, measure the SD/MODE pin (low?) */
static void ti_uart_update_sd(AM64Uart *au)
{
    qemu_set_irq(au->sd_pin,
                 !(au->regs[TI_UART_ACREG] & TI_UART_ACREG_SD_MOD));
}

static void ti_uart_update_dtr(AM64Uart *au)
{
    SerialState *s = &au->serial;
    bool high = ti_uart_ir_mode(au) || (s->mcr & TI_UART_MCR_LOOP) ||
                !(s->mcr & TI_UART_MCR_DTR);

    if (high != au->dtr_level) {
        au->dtr_level = high;
        qemu_set_irq(au->dtr_pin, high);
    }
}

/*
 * The RS-485 direction (TRM 12.1.6.3.8.2.1): transmit while the TX FIFO or
 * the TX shift register holds data, and for "a guard band delay counter
 * of 3 bit clock cycles after the TX shift register is going empty"
 * before the turn to receive, so that the stop bit gets through the
 * transceiver. Kept whatever MDR3[4] is, so that setting DIR_EN with the
 * transmitter idle turns no guard on.
 */
/* HW-VERIFY(uart): the RS-485 guard band is 3 bit periods of the line (3 x 16 baud clocks in 16x mode), counted from TX_SR_E (after any TIMEGUARD idle), not 3 cycles of the 16x baud clock; TI: 12.1.6.3.8.2.1 says "3 bit clock cycles after the TX shift register is going empty", and Figure 12-66 is labelled "TIMEGUARD = 3" (TIMEGUARD counts transmitter bit periods, sheet 243_UART0); check: scope RTS* and TX of MAIN UART5 at 9600 baud with MDR3 = 18h (DIR_EN, DIR_POL 1), one THR write: the model is right if RTS* falls about 312 us after the end of the stop bit (20 us if baud clocks) */
static bool ti_uart_dir_tx(AM64Uart *au)
{
    SerialState *s = &au->serial;
    int64_t now;

    if (!au->dir_timer) {
        return !(s->lsr & TI_UART_LSR_TEMT);
    }
    if (!(s->lsr & TI_UART_LSR_TEMT)) {
        if (au->dir_guard_end >= 0) {
            au->dir_guard_end = -1;
            timer_del(au->dir_timer);
        }
        return true;
    }
    now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (au->dir_guard_end < 0) {
        au->dir_guard_end = now + 3 * au->bit_ns;
        timer_mod(au->dir_timer, au->dir_guard_end);
    }
    return now < au->dir_guard_end;
}

/*
 * The RTS* pin (TRM Table 12-68 note 4): inactive (high) in loopback;
 * with MDR3[4] the RS-485 direction (DIR_POL 0: low while transmitting,
 * high while receiving; the transmitter is busy until TEMT); with
 * auto-RTS the receiver threshold logic, deasserted a delay after the
 * HALT level is reached (ti_uart_rts_delay_ns()); else MCR[1]. A change
 * from active to inactive raises the RTS interrupt (IER[6]). The IrDA and
 * CIR functions do not use MCR (TRM 12.1.6.3.7.2.2, 12.1.6.3.7.2.3): in
 * those modes MCR[1] RTS and MCR[0] DTR keep their value but leave the
 * RTS* and DTR* pins inactive (high); back in a UART mode they apply again.
 */
/* HW-VERIFY(uart): in IrDA and CIR modes (MDR1 = 1, 4, 5, 6) the RTS* and DTR* outputs stay inactive (high) whatever MCR[1:0] hold, and MCR keeps its value for the return to a UART mode; TI: 12.1.6.3.7.2.2 and 12.1.6.3.7.2.3 say the IrDA and CIR functions do not use MCR (Tables 12-84, 12-85 list no MCR), silent on the pins; check: MAIN UART5 (0x02850000) with MDR1 0x02850020 = 0, MCR 0x02850010 = 03h (RTS* and DTR* low on a scope), then MDR1 = 6: the model is right if both pins go high, and low again with MDR1 = 0 */
static void ti_uart_update_rts(AM64Uart *au)
{
    SerialState *s = &au->serial;
    uint8_t mdr3 = au->regs[TI_UART_MDR3];
    bool tx = ti_uart_dir_tx(au);
    bool high;

    if (s->mcr & TI_UART_MCR_LOOP) {
        high = true;
    } else if (mdr3 & TI_UART_MDR3_DIR_EN) {
        high = (mdr3 & TI_UART_MDR3_DIR_POL) ? tx : !tx;
    } else if (au->efr & TI_UART_EFR_AUTO_RTS) {
        high = au->rx_halted &&
               qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >= au->rts_halt_end;
    } else {
        high = ti_uart_ir_mode(au) || !(s->mcr & TI_UART_MCR_RTS);
    }
    ti_uart_update_dtr(au);
    if (high == au->rts_level) {
        return;
    }
    au->rts_level = high;
    qemu_set_irq(au->rts_pin, high);
    if (high && !ti_uart_ir_mode(au) && (au->ier_hi & TI_UART_IER_RTS)) {
        au->modem_pending |= TI_UART_IER_RTS;
        ti_uart_irq_update(au);
    }
}

static void ti_uart_dir_timer(void *opaque)
{
    ti_uart_update_rts(opaque);
}

static uint64_t ti_uart_frame_ns(AM64Uart *au);

/*
 * Auto-RTS (TRM 12.1.6.3.6.1.2): the RTS* output goes inactive a delay
 * after the RX FIFO reaches RX_FIFO_TRIG_HALT, [4 + 16 x (1 + CHAR_LENGTH
 * + parity + stop - 0.5)] baud clocks + 4 FCLK: the character frame less
 * half a bit (16 baud clocks a bit in 16x mode), 4 baud clocks (DLH:DLL
 * FCLK periods each) and 4 FCLK periods. So the far end may start one
 * more character before it sees RTS* go (12.1.6.3.8.1.3.2).
 */
/* HW-VERIFY(uart): in 13x mode and with MDR3[1] NONDEFAULT_FREQ the auto-RTS deassert delay is the frame less half a bit, plus 4 baud clocks and 4 FCLK, the 16 of TI's formula being the samples per bit of 16x mode; TI: 12.1.6.3.6.1.2 gives Delay = [4 + 16 x (1 + CHAR_LENGTH + Parity + Stop - 0.5)] x Baud_rate + 4 x FCLK and names no other oversampling; check: MAIN UART5 (0x02850000) in 13x mode (MDR1 = 3) at 9600 baud, auto-RTS with TCR HALT 8, scope RX and RTS*: the model is right if RTS* rises 9.5 bit times plus 4 baud clocks after the start bit of the 8th character, not 16 x 9.5 baud clocks */
static uint64_t ti_uart_rts_delay_ns(AM64Uart *au)
{
    SerialState *s = &au->serial;
    uint64_t fclk = (uint64_t)au->fclk16 * 16;
    uint64_t clk_ns = s->divider ?
                      muldiv64(s->divider, NANOSECONDS_PER_SECOND, fclk) :
                      au->bit_ns / 16;

    return ti_uart_frame_ns(au) - au->bit_ns / 2 + 4 * clk_ns +
           muldiv64(4, NANOSECONDS_PER_SECOND, fclk);
}

static void ti_uart_rts_timer(void *opaque)
{
    ti_uart_update_rts(opaque);
}

/*
 * A character's frame time on the line: start bit, CHAR_LENGTH data bits,
 * the parity bit, the stop bits. Sheet 243_UART0 UART_LCR[2] NB_STOP = 1
 * is 1.5 stop bits with a 5-bit word and 2 with 6, 7 or 8 bits (also TRM
 * 12.1.6.1.1, "Stop-bit: 1, 1.5, 2 bit"); serial.c counts 2 for every
 * word length, so half a bit comes off here.
 */
static uint64_t ti_uart_frame_ns(AM64Uart *au)
{
    SerialState *s = &au->serial;
    uint64_t ns = s->char_transmit_time;

    if ((s->lcr & 0x07) == 0x04 &&          /* NB_STOP, 5-bit word */
        ti_uart_mode(au) != TI_UART_MODE_AUTOBAUD) {
        unsigned bits = 1 + 5 + 2 + !!(s->lcr & 0x08);

        ns -= ns / (2 * bits);
    }
    return ns;
}

/* serial.c resets its trigger to the 16550's 1/4/8/14 on each FCR write */
static void ti_uart_update_itl(AM64Uart *au)
{
    au->serial.recv_fifo_itl = ti_uart_rx_trigger(au);
    ti_uart_irq_update(au);
}

/*
 * The line speed (TRM 12.1.6.3.8.1.2): FCLK / (oversampling x divisor),
 * oversampling 16 (MDR1 = 0, 2), 13 (MDR1 = 3) or, with MDR3[1]
 * NONDEFAULT_FREQ, FREQ_SEL samples per bit (MDR4[5:3] its upper bits).
 * serial.c's baudbase is FCLK / oversampling. The RX timeout (12.1.6.3.8.
 * 1.3.7.1): TIMEOUTH:L baud clocks if not zero, else 4 x the word length
 * + 12 bits.
 */
/* HW-VERIFY(uart): TIMEOUTH:L counts bit times of the line (one baud clock = one bit period), as TIMEGUARD's does; TI: sheet 243_UART0 UART_TIMEOUTL/H say custom timeout period in baud clocks, unit not defined (TIMEGUARD: baud clocks [transmitter bit period]); check: TIMEOUTH:L = 0100h at 9600 baud, one character in the RX FIFO: time the time-out interrupt (26.7 ms if bit times, 1.7 ms if 16x clocks) */
static void ti_uart_update_baud(AM64Uart *au)
{
    SerialState *s = &au->serial;
    uint64_t fclk = (uint64_t)au->fclk16 * 16;
    unsigned ovs = ti_uart_mode(au) == TI_UART_MODE_13X ? 13 : 16;
    uint64_t bits = au->regs[TI_UART_TIMEOUTL] |
                    (au->regs[TI_UART_TIMEOUTH] << 8);
    uint64_t bit_ns;

    /* HW-VERIFY(uart): with MDR3[1] NONDEFAULT_FREQ a bit lasts FREQ_SEL x divisor functional clock periods, FREQ_SEL taking the place of the 16 (or 13) of 12.1.6.3.8.1.2's divisor formula; TI: sheet 243_UART0 UART_FREQ_SEL says it sets the samples per bit if a non-default frequency is used (set before MDR3[1], 6 or more), no formula given; check: MAIN UART5 (0x02850000) at DLL 0x1A, MDR1 0x02850020 = 0, FREQ_SEL 0x02850074 = 8, MDR3 0x02850080 = 0x02, send 'U' to a USB serial adapter: the model is right if it arrives at 230400 baud */
    if (au->regs[TI_UART_MDR3] & TI_UART_MDR3_NONDEFAULT_FREQ) {
        ovs = au->regs[TI_UART_FREQ_SEL] |
              ((au->regs[TI_UART_MDR4] & 0x38) << 5);
        ovs = MAX(ovs, 1);
    }
    s->baudbase = fclk / ovs;
    serial_update_parameters(s);
    if (ti_uart_mode(au) == TI_UART_MODE_AUTOBAUD) {
        /*
         * Autobaud (TRM 12.1.6.3.8.1.3.4): DLL, DLH and LCR[5:0] are not
         * used; reception and transmission take UASR's settings, the
         * model's detection (ti_uart_autobaud()): 115.2 kbaud in 16x
         * (48 MHz / 16 / 26), 8 data bits, no parity, 1 stop bit.
         */
        uint64_t abdiv = (au->fclk16 + 57600) / 115200;

        bit_ns = muldiv64(MAX(abdiv, 1), NANOSECONDS_PER_SECOND,
                          au->fclk16);
        s->char_transmit_time = 10 * bit_ns;
        au->bit_ns = bit_ns;
        s->rx_timeout_ns = MAX((bits ? bits : 4 * 8 + 12) * bit_ns, 1000);
        return;
    }
    if (!bits) {
        bits = 4 * ti_uart_word_bits(s) + 12;
    }
    if (s->divider && s->baudbase) {
        bit_ns = muldiv64(s->divider, NANOSECONDS_PER_SECOND, s->baudbase);
    } else {
        /* HW-VERIFY(uart): with DLH:DLL = 0 in a UART mode the line runs at 3500 baud (QEMU's 16550 core); TI: 12.1.6.3.8.1.2 gives the divisor formula and no word on a divisor of 0 (sheet 243_UART0 DLL/DLH reset 0h); check: MDR1 = 0 with the divisor 0, write THR, watch LSR[6] and the TX pin (the baud clock may not run at all) */
        bit_ns = NANOSECONDS_PER_SECOND / 3500;     /* serial.c's 0 */
    }
    au->bit_ns = bit_ns;
    s->rx_timeout_ns = MAX(bits * bit_ns, 1000);
}

/*
 * The THR interrupt is a level (SPRUJ52E table 12-72). With SCR[3]
 * TX_EMPTY it comes when the TX FIFO is empty, which serial.c does; else
 * as long as the TX FIFO has at least the TX trigger level of spaces.
 */
static void ti_uart_thr_level(AM64Uart *au)
{
    SerialState *s = &au->serial;

    if (!(s->fcr & TI_UART_FCR_FE) ||
        (au->regs[TI_UART_SCR] & TI_UART_SCR_TX_EMPTY) || s->thr_ipending) {
        return;
    }
    if (fifo8_num_free(&s->xmit_fifo) >= ti_uart_tx_trigger(au)) {
        s->thr_ipending = 1;
        ti_uart_irq_update(au);
    }
}

/*
 * SCR[3] changed: the THR interrupt's condition again from the start.
 * TX_EMPTY 1: "THE THR INTERRUPT IS GENERATED WHEN TX FIFO AND TX SHIFT
 * REGISTER ARE EMPTY" (sheet 243_UART0 UART_SCR).
 */
/* HW-VERIFY(uart): with the FIFO off, SCR[3] = 1 makes the THR interrupt wait for the shift register too; TI: sheet 243_UART0 SCR[3] names the TX FIFO and the shift register, silent on FCR[0] = 0; check: FCR = 0, SCR = 08h, IER = 02h at 300 baud: write THR and time the interrupt against the character on the TX pin */
static void ti_uart_thr_recompute(AM64Uart *au)
{
    SerialState *s = &au->serial;

    s->thr_irq_temt = au->regs[TI_UART_SCR] & TI_UART_SCR_TX_EMPTY;
    if (s->thr_irq_temt) {
        s->thr_ipending = !!(s->lsr & TI_UART_LSR_TEMT);
    } else if (!(s->fcr & TI_UART_FCR_FE)) {
        s->thr_ipending = !!(s->lsr & TI_UART_LSR_THRE);
    } else {
        s->thr_ipending = fifo8_num_free(&s->xmit_fifo) >=
                          ti_uart_tx_trigger(au);
    }
    ti_uart_irq_update(au);
}

/*
 * EFR[3:2]: XOFF (or XON) "follows the same protocol as transmission of an
 * ordinary byte" (12.1.6.3.8.1.3.3.2), sent here ahead of the TX FIFO.
 * "Two XOFF1 characters are transmitted" for EFR[3:2] = 2, so two XOFF2
 * for 1; for 3 the pair XOFF1, XOFF2 or XON1, XON2 (TRM SPRUJ52E Table
 * 12-88 note 1: "transmitted/received sequentially with XON1/XOFF1
 * followed by XON2/XOFF2"). A chardev that pushes back
 * drops them; in loopback they are not looped (not modelled).
 */
static void ti_uart_send_flow(AM64Uart *au, uint8_t efr, bool xon)
{
    SerialState *s = &au->serial;
    uint8_t c1 = xon ? au->xon1 : au->xoff1;
    uint8_t c2 = xon ? au->xon2 : au->xoff2;
    uint8_t buf[2];

    switch ((efr & TI_UART_EFR_SW_TX) >> 2) {
    case 0:
        return;
    case 1:
        /* HW-VERIFY(uart): with EFR[3:2] = 1 (transmit XON2/XOFF2) the UART sends two XOFF2 characters at the TCR halt level and two XON2 at the restore level, as it does with XOFF1/XON1 for EFR[3:2] = 2; TI: TRM SPRUJ52E 12.1.6.3.8.1.3.3.2 says 'Two XOFF1 characters are transmitted' for the XOFF1 case and is silent on the count for XOFF2/XON2; check: wire the TX and RX pins of a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) to a USB serial adapter; FIFO on (FCR 0x02850008 = 0x01), in mode B (LCR 0x0285000C = 0xBF) XOFF2 0x0285001C = 0x13, XON2 0x02850014 = 0x11, EFR 0x02850008 = 0x14, then MCR[6] = 1 and TCR 0x02850018 = 0x12 (halt 8, restore 4); send 8 bytes from the adapter without reading RHR and count the 0x13 bytes that come back: the model is right if exactly two arrive, and two 0x11 after RHR is read down to 4 */
        buf[0] = buf[1] = c2;
        break;
    case 2:
        buf[0] = buf[1] = c1;
        break;
    default:
        /* HW-VERIFY(uart): with EFR[3:2] = 3 (transmit XON1, XON2: XOFF1, XOFF2) the UART sends one XOFF1 followed by one XOFF2 (two characters in all) at the TCR halt level and one XON1 followed by one XON2 at the restore level; TI: TRM SPRUJ52E Table 12-88 note 1 says the characters 'must be transmitted/received sequentially with XON1/XOFF1 followed by XON2/XOFF2' and 12.1.6.3.8.1.3.3.2 gives a count ('Two XOFF1 characters are transmitted') only for the XOFF1 case, so whether the pair goes out once or twice is not stated; check: wire the TX and RX pins of a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) to a USB serial adapter; FIFO on (FCR 0x02850008 = 0x01), in mode B (LCR 0x0285000C = 0xBF) XON1 0x02850010 = 0x11, XON2 0x02850014 = 0x12, XOFF1 0x02850018 = 0x13, XOFF2 0x0285001C = 0x14, EFR 0x02850008 = 0x1C, then MCR[6] = 1 and TCR 0x02850018 = 0x12 (halt 8, restore 4); send 8 bytes from the adapter without reading RHR and look at the bytes that come back: the model is right if exactly 0x13 0x14 arrive (not 0x13 0x14 0x13 0x14, and not two of each), and 0x11 0x12 after RHR is read down to 4 */
        buf[0] = c1;
        buf[1] = c2;
        break;
    }
    buf[0] = ti_uart_line_byte(au, buf[0]);
    buf[1] = ti_uart_line_byte(au, buf[1]);
    if (!(s->mcr & TI_UART_MCR_LOOP)) {
        /* HW-VERIFY(uart): an XOFF or XON character generated by EFR[3:2] software flow control goes out ahead of the bytes still waiting in the TX FIFO, and is not looped back to the receiver in MCR[4] loopback; TI: TRM SPRUJ52E 12.1.6.3.8.1.3.3.2 says the character 'follows the same protocol as transmission of an ordinary byte' and is silent on its place relative to queued data and on loopback; check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) wired to a USB serial adapter at 300 baud (DLL/DLH = 10000), EFR[3:2] = 2 with XOFF1 = 0x13 and TCR halt 8: write 32 bytes to THR 0x02850000, then send 8 bytes from the adapter: the model is right if the two 0x13 bytes arrive at the adapter before the rest of the 32 queued bytes (after at most the character in the shift register) */
        qemu_chr_fe_write(&s->chr, buf, 2);
    }
}

/*
 * The receiver threshold logic: halted when the RX FIFO reaches TCR[3:0]
 * x 4 bytes, going again when it is down to TCR[7:4] x 4. Only with the
 * FIFO on and auto-RTS or EFR[3:2] set.
 */
static void ti_uart_loop_kick(AM64Uart *au);

static void ti_uart_rx_flow(AM64Uart *au)
{
    SerialState *s = &au->serial;
    unsigned halt = (au->tcr & 0xf) * 4, start = (au->tcr >> 4) * 4;
    unsigned lvl = ti_uart_rx_level(s);
    bool on = (s->fcr & TI_UART_FCR_FE) &&
              (au->efr & (TI_UART_EFR_AUTO_RTS | TI_UART_EFR_SW_TX));

    if (on && !au->rx_halted && lvl >= halt) {
        au->rx_halted = true;
        if (au->rts_timer) {
            au->rts_halt_end = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                               ti_uart_rts_delay_ns(au);
            timer_mod(au->rts_timer, au->rts_halt_end);
        }
        if (au->efr & TI_UART_EFR_SW_TX) {
            ti_uart_send_flow(au, au->efr, false);
            au->xoff_sent = true;
        }
    } else if (au->rx_halted && (!on || lvl <= start)) {
        au->rx_halted = false;
        au->rts_halt_end = 0;
        if (au->rts_timer) {
            timer_del(au->rts_timer);
        }
        if (au->xoff_sent) {
            ti_uart_send_flow(au, au->efr, true);
            au->xoff_sent = false;
        }
        qemu_chr_fe_accept_input(&s->chr);
    }
    ti_uart_loop_kick(au);
    ti_uart_update_rts(au);
}

static int ti_uart_hook_can_receive(void *opaque, int can)
{
    AM64Uart *au = opaque;
    SerialState *s = &au->serial;
    unsigned halt = (au->tcr & 0xf) * 4, lvl = ti_uart_rx_level(s);

    if (au->rx_overrun) {
        /*
         * A line that doesn't wait: one character per character time,
         * taken whatever the receiver's state (lost with the receiver
         * off, an overrun when the FIFO or RHR is full). With auto-RTS
         * the far end is taken to honour RTS*.
         */
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL_RT);

        if (now < au->rx_next) {
            timer_mod(au->rx_timer, au->rx_next);
            return 0;
        }
        if (ti_uart_rx_on(au) && (s->fcr & TI_UART_FCR_FE) &&
            (au->efr & TI_UART_EFR_AUTO_RTS)) {
            ti_uart_rx_flow(au);
            if (au->rx_halted || lvl >= halt) {
                return 0;
            }
        }
        return 1;
    }
    if (!ti_uart_rx_on(au)) {
        return 0;               /* receiver off: the chardev keeps it */
    }
    if (!(s->fcr & TI_UART_FCR_FE)) {
        /* EFR2[1]: the next character overwrites RHR (and sets OE) */
        if (au->regs[TI_UART_EFR2] & TI_UART_EFR2_RHR_OVERRUN) {
            return 1;
        }
        return can;
    }
    /*
     * serial.c offers (trigger - level) bytes below the trigger and 1
     * above it, but 0 at exactly the trigger ("<="), so its FIFO never
     * passes the trigger and stops until the guest reads. TI's FIFO goes
     * on filling up to 64 bytes (or the auto-RTS halt level).
     */
    if (fifo8_is_full(&s->recv_fifo)) {
        can = 0;
    } else if (lvl < s->recv_fifo_itl) {
        can = s->recv_fifo_itl - lvl;
    } else {
        can = 1;
    }
    if (!(au->efr & TI_UART_EFR_AUTO_RTS)) {
        return can;
    }
    ti_uart_rx_flow(au);
    if (au->rx_halted || lvl >= halt) {
        return 0;               /* RTS inactive */
    }
    return MIN(can, (int)(halt - lvl));
}

static void ti_uart_tx_resume(AM64Uart *au)
{
    au->tx_xoff = false;
    au->xoff_pending = false;
    qemu_bh_schedule(au->tx_bh);
}

/*
 * Receive errors by character (TRM 12.1.6.3.8.1.3.5): LSR[4:2] (BI, FE,
 * PE) are those of the character at the top of the RX FIFO, the next one
 * RHR returns, and move on with each RHR read; LSR[7] RX_FIFO_STS is set
 * while any character in the RX FIFO has an error. rx_err[] holds the
 * error bits by the slot of serial.c's recv_fifo the character sits in,
 * 0 for a slot not in use (cleared when RHR pops it, and at every RX
 * reset). With the FIFO off, brk_pending is BI of the character in RBR.
 * Only BI ever arises: a chardev (and the loopback) carries whole bytes,
 * so no framing or parity error is received.
 */
static uint8_t *ti_uart_rx_err_slot(AM64Uart *au, unsigned i)
{
    Fifo8 *f = &au->serial.recv_fifo;

    QEMU_BUILD_BUG_ON(sizeof(au->rx_err) != TI_UART_FIFO_SIZE);
    return &au->rx_err[(f->head + i) % f->capacity];
}

/* LSR[4:2] flags of the character the next read returns */
static uint8_t ti_uart_rx_top_err(AM64Uart *au)
{
    SerialState *s = &au->serial;

    if (!(s->fcr & TI_UART_FCR_FE)) {
        return au->brk_pending ? TI_UART_LSR_BI : 0;
    }
    return fifo8_is_empty(&s->recv_fifo) ? 0 : *ti_uart_rx_err_slot(au, 0);
}

/* LSR[7] RX_FIFO_STS: an error in any character of the RX FIFO */
static bool ti_uart_rx_any_err(AM64Uart *au)
{
    SerialState *s = &au->serial;
    unsigned i, n = fifo8_num_used(&s->recv_fifo);

    if (!(s->fcr & TI_UART_FCR_FE)) {
        return au->brk_pending;
    }
    for (i = 0; i < n; i++) {
        if (*ti_uart_rx_err_slot(au, i)) {
            return true;
        }
    }
    return false;
}

/*
 * serial.c's LSR[4] stands for RX_FIFO_STS here: the line status
 * interrupt comes from it (12.1.6.3.5.1.1: RX_FIFO_STS generates the
 * receiver line status interrupt; Table 12-72: BI is reset by reading
 * RHR). True if it changed.
 */
static bool ti_uart_rx_err_sync(AM64Uart *au)
{
    SerialState *s = &au->serial;
    uint8_t old = s->lsr;

    if (ti_uart_rx_any_err(au)) {
        s->lsr |= TI_UART_LSR_BI;
    } else {
        s->lsr &= ~TI_UART_LSR_BI;
    }
    return s->lsr != old;
}

/* Tag the character the receiver is about to store with its errors */
static void ti_uart_rx_tag(AM64Uart *au, uint8_t err)
{
    SerialState *s = &au->serial;

    if (s->fcr & TI_UART_FCR_FE) {
        if (!fifo8_is_full(&s->recv_fifo)) {
            *ti_uart_rx_err_slot(au, fifo8_num_used(&s->recv_fifo)) = err;
        }
    } else if (!(s->lsr & TI_UART_LSR_DR) || !s->rbr_keep) {
        au->brk_pending = err & TI_UART_LSR_BI;     /* it goes to RBR */
    }
}

/* A byte the receiver stores ahead of the one serial.c is taking */
/* HW-VERIFY(uart): after an RX FIFO overrun reception goes on as soon as the FIFO has been read out, without an RX FIFO reset (FCR[1]) and without a read of UART_RESUME; TI: TRM SPRUJ52E 12.1.6.3.8.1.3.6 asks for an RX FIFO reset and a RESUME read after an overrun; the case follows TI Linux 8250_port.c serial8250_rx_chars(), which does neither; check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) in loopback (MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x01, MDR1 0x02850020 = 0): write 66 bytes to THR 0x02850000 without reading RHR, read LSR 0x02850014 (bit 1 OE set), read RHR 64 times, write one more byte: the case is right if LSR[0] is set again and RHR returns that byte */
static void ti_uart_rx_store(AM64Uart *au, uint8_t ch, uint8_t err)
{
    SerialState *s = &au->serial;

    ti_uart_rx_tag(au, err);
    if (s->fcr & TI_UART_FCR_FE) {
        if (fifo8_is_full(&s->recv_fifo)) {
            trace_serial_rx_overrun(s, fifo8_num_used(&s->recv_fifo));
            s->lsr |= TI_UART_LSR_OE;
        } else {
            fifo8_push(&s->recv_fifo, ch);
        }
    } else {
        if (s->lsr & TI_UART_LSR_DR) {
            trace_serial_rx_overrun(s, 1);
            s->lsr |= TI_UART_LSR_OE;
            if (!s->rbr_keep) {
                s->rbr = ch;
            }
        } else {
            s->rbr = ch;
        }
    }
    s->lsr |= TI_UART_LSR_DR;
    ti_uart_rx_err_sync(au);
}

static void ti_uart_rx_push(AM64Uart *au, uint8_t ch)
{
    ti_uart_rx_store(au, ch, 0);
}

/*
 * A break sent in MCR[4] loopback (TRM 12.1.6.3.8.1.3.7.2: LCR[6]
 * BREAK_EN pulls TX low; sheet 243_UART0 UART_MCR[4]: TX is looped back
 * to RX internally) reaches this receiver as a break: LSR[4] BI with a
 * zero character in the RX FIFO, the line status interrupt (Table
 * 12-72), as a break from the line does (serial.c's CHR_EVENT_BREAK).
 */
/* HW-VERIFY(uart): in loopback the receiver sees a break as soon as LCR[6] BREAK_EN is set, one zero character with LSR[4] BI per 0-to-1 change of BREAK_EN, with no wait of a word time; TI: 12.1.6.3.8.1.3.7.2 says TX is pulled low while BREAK_EN is 1 and MCR[4] loops TX to RX, silent on when the receiver flags the break and how many characters it stores; check: a main UART that is not the console (MAIN UART5 at 0x02850000): MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x07, MDR1 0x02850020 = 0, LCR 0x0285000C = 0x43, wait 1 ms, LCR = 0x03, then read LSR 0x02850014 (0x11 with BI expected) and RXFIFO_LVL 0x02850064 (1 expected) */
static bool ti_uart_break_taken(AM64Uart *au);

static void ti_uart_loop_break(AM64Uart *au)
{
    if (!ti_uart_break_taken(au)) {
        return;
    }
    ti_uart_rx_store(au, 0, TI_UART_LSR_BI);
    ti_uart_irq_update(au);
    ti_uart_update_dma(au);
}

/*
 * Autobaud (MDR1 = 2, TRM 12.1.6.3.8.1.3.4): "AT" or "at", then the data
 * up to and including <CR>, go to the RX FIFO; "A/" or "a/" too; other
 * bytes are not stored. The first AT sets UASR. QEMU's chardev carries
 * bytes, not bit times, so the speed found is the one it stands for: 115.2
 * kbaud, 8 bits, no parity (a modelling choice). MDR1 = 7 resets
 * the detection.
 */
enum { AB_IDLE, AB_GOT_A, AB_GOT_a, AB_DATA };

/*
 * Whether the receiver takes a break (from the line or the loopback): only
 * in a UART mode with the receiver on (Table 12-82, ECR RX_EN; TRM
 * 12.1.6.3.8.1.3.7.2: the break condition applies to UART modes only), and
 * in autobaud not while it acquires the AT ("a line break during the
 * acquisition of the sequence AT is not recognized", 12.1.6.3.8.1.3.4).
 */
static bool ti_uart_break_taken(AM64Uart *au)
{
    return ti_uart_uart_mode(au) && ti_uart_rx_on(au) &&
           (ti_uart_mode(au) != TI_UART_MODE_AUTOBAUD ||
            au->ab_state == AB_DATA);
}

/* serial.c then stores a zero character (RBR, and the FIFO if room) */
static bool ti_uart_hook_rx_break(void *opaque)
{
    AM64Uart *au = opaque;

    if (!ti_uart_break_taken(au)) {
        return false;
    }
    ti_uart_rx_tag(au, TI_UART_LSR_BI);
    if (!(au->serial.fcr & TI_UART_FCR_FE)) {
        au->brk_pending = true;     /* serial.c writes RBR in any case */
    }
    return true;
}

static bool ti_uart_autobaud(AM64Uart *au, uint8_t ch)
{
    switch (au->ab_state) {
    case AB_DATA:
        if (ch == '\r') {
            au->ab_state = AB_IDLE;
        }
        return true;
    case AB_GOT_A:
    case AB_GOT_a:
        if (ch == (au->ab_state == AB_GOT_A ? 'T' : 't') || ch == '/') {
            ti_uart_rx_push(au, au->ab_state == AB_GOT_A ? 'A' : 'a');
            if (ch == '/') {
                au->ab_state = AB_IDLE;
            } else {
                au->ab_state = AB_DATA;
                if (!au->uasr) {
                    au->uasr = 0x20 | 0x01;     /* 8 bits, 115200 */
                }
            }
            return true;
        }
        /* fall through */
    default:
        au->ab_state = ch == 'A' ? AB_GOT_A : ch == 'a' ? AB_GOT_a : AB_IDLE;
        return false;
    }
}

/*
 * The received byte: word length and bit order, then the wake-up event,
 * autobaud, and software flow control (EFR[1:0], 12.1.6.3.8.1.3.3.1):
 * XON/XOFF are not stored; with EFR[1:0] = 3 XON1+XON2 and XOFF1+XOFF2
 * must come one after the other, and an XON1/XOFF1 not followed by its
 * second goes to the RX FIFO. Special character (EFR[5], with EFR[1:0] =
 * 0 or 2): a byte equal to XOFF2 is stored and raises the XOFF interrupt.
 */
static bool ti_uart_hook_rx_char(void *opaque, uint8_t *pch)
{
    AM64Uart *au = opaque;
    SerialState *s = &au->serial;
    uint8_t sw = au->efr & TI_UART_EFR_SW_RX, xon, xoff, ch;
    bool special;

    ch = *pch = ti_uart_line_byte(au, *pch);
    /* SCR[4]: a start bit is a falling edge of RX */
    if (au->regs[TI_UART_SCR] & TI_UART_SCR_WAKE_EN) {
        au->regs[TI_UART_SSR] |= TI_UART_SSR_WAKE_STS;
        ti_uart_update_line(au);
    }
    if (au->rx_overrun && !(s->mcr & TI_UART_MCR_LOOP)) {
        au->rx_next = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL_RT) +
                      ti_uart_frame_ns(au);
        /* HW-VERIFY(uart): a character that arrives while the receiver is off (MDR1 = 7 or ECR RX_EN = 0) is lost, and sets no status; TI: Table 12-82 MDR1 = 7 Disable, 12.1.6.3.3.1 ECR, silent on a character under way; check: send a character with MDR1 = 7, then MDR1 = 0 and read LSR */
        if (!ti_uart_rx_on(au)) {
            return false;       /* nobody listens: the character is lost */
        }
    }
    if (ti_uart_mode(au) == TI_UART_MODE_AUTOBAUD &&
        !ti_uart_autobaud(au, ch)) {
        return false;
    }
    special = (au->efr & TI_UART_EFR_SPECIAL) && (sw == 0 || sw == 2) &&
              ch == au->xoff2;
    /*
     * XON-any (MCR[5], TRM 12.1.6.3.8.1.3.3): once an XOFF halted the
     * transmitter, any character resumes it and is stored in the RX FIFO,
     * even a software flow character (the note there); the special
     * character does not resume it (handled below: stored, XOFF interrupt).
     */
    /* HW-VERIFY(uart): with XON-any (MCR[5]) a received XOFF1/XOFF2 while the transmitter is already halted by XOFF is the XON-any character too: it resumes transmission and is stored, like XON1/XON2 and any other character; TI: 12.1.6.3.8.1.3.3 says operation resumes after receiving any character after the XOFF and that the XON-any character is written into the RX FIFO even if it is a software flow character, silent on a second XOFF; check: a main UART that is not the console (MAIN UART5 at 0x02850000) wired to a USB serial adapter, EFR[1:0] = 2 (XON1 11h, XOFF1 13h) with EFR[4], MCR = 20h, FIFO on: send 13h, write 'a' to THR (held), send 13h again: the model is right if 'a' arrives and RXFIFO_LVL 0x02850064 reads 1 (the second 13h stored) */
    if (sw && au->tx_xoff && (au->mcr_hi & TI_UART_MCR_XON_ANY) &&
        !special) {
        if (au->seq_held >= 0) {
            ti_uart_rx_push(au, au->seq_held);
            au->seq_held = -1;
        }
        ti_uart_tx_resume(au);
        ti_uart_irq_update(au);
        return true;
    }
    if (sw == 3) {
        if (au->seq_held >= 0) {
            uint8_t held = au->seq_held;

            au->seq_held = -1;
            if (held == au->xoff1 && ch == au->xoff2) {
                au->tx_xoff = true;
                au->xoff_pending = true;
                ti_uart_irq_update(au);
                return false;
            }
            if (held == au->xon1 && ch == au->xon2) {
                if (au->tx_xoff) {
                    ti_uart_tx_resume(au);
                }
                ti_uart_irq_update(au);
                return false;
            }
            ti_uart_rx_push(au, held);
        }
        if (ch == au->xoff1 || ch == au->xon1) {
            au->seq_held = ch;
            return false;
        }
        return true;
    }
    switch (sw) {
    case 1:
        xon = au->xon2;
        xoff = au->xoff2;
        break;
    case 2:
        xon = au->xon1;
        xoff = au->xoff1;
        break;
    default:
        if (special) {
            au->spec_pending = true;
            ti_uart_irq_update(au);
        }
        return true;
    }
    if (ch == xoff) {
        au->tx_xoff = true;
        au->xoff_pending = true;
        ti_uart_irq_update(au);
        return false;
    }
    if (ch == xon) {
        if (au->tx_xoff) {
            ti_uart_tx_resume(au);
            ti_uart_irq_update(au);
        }
        return false;
    }
    if (special) {
        /* "it does not halt transmission", nor resume it (XON-any) */
        au->spec_pending = true;
        ti_uart_irq_update(au);
        return true;
    }
    return true;
}

/* A byte serial.c stores: with the FIFO off, one that replaces RBR */
static bool ti_uart_hook_rx_keep(void *opaque, uint8_t *pch)
{
    if (!ti_uart_hook_rx_char(opaque, pch)) {
        return false;
    }
    ti_uart_rx_tag(opaque, 0);
    return true;
}

static void ti_uart_hook_rx_changed(void *opaque)
{
    AM64Uart *au = opaque;

    ti_uart_rx_err_sync(au);
    ti_uart_rx_flow(au);
    ti_uart_update_dma(au);
}

/*
 * MCR[4] loopback is the one line whose far end is this UART's own
 * transmitter. With "rx-overrun" off (the default) a QEMU line waits for
 * the guest (ti_uart_hook_can_receive()), and so does the loopback here:
 * with the FIFO on, the next character stays in the TX FIFO while the RX
 * FIFO is full, and goes once the guest has read one out. Without that, a
 * vCPU that serves the RX trigger interrupt later than (64 - trigger)
 * character times against the line's pace (TI's serialcheck -m d at
 * 115200 baud and up, 8250_omap with RX trigger 48) loses the 65th
 * character in flight, silently, since omap8250_irq() reads LSR, and so
 * clears OE, before serial8250_handle_irq(). With the FIFO off a second
 * character still overruns RHR (12.1.6.3.6), and with "rx-overrun" on the
 * loopback overruns as a wire would.
 */
/* HW-VERIFY(uart): in MCR[4] loopback with the FIFO on, the transmitter holds its next character while the RX FIFO is full, so no loopback character is lost (a choice for QEMU's guest speed; property rx-overrun=on gives the overrun); TI: sheet 243_UART0 UART_MCR[4] LOOPBACK_EN says the transmit output is looped back to the receive input internally, and 12.1.6.3.8.1.3.6 says a character that finds the RX FIFO full is lost with LSR[1] RX_OE, silent on loopback; check: a main UART that is not the console, module clock on (MAIN UART5 at 0x02850000): MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x01, MDR1 0x02850020 = 0, write 64 bytes to THR 0x02850000, wait 10 ms, write 2 more, wait 10 ms: on the board LSR 0x02850014 bit 1 is set and RXFIFO_LVL 0x02850064 is 64 (the model holds the 66th instead and sets no OE) */
static bool ti_uart_loop_full(AM64Uart *au)
{
    SerialState *s = &au->serial;

    return !au->rx_overrun && (s->mcr & TI_UART_MCR_LOOP) &&
           (s->fcr & TI_UART_FCR_FE) && ti_uart_rx_on(au) &&
           fifo8_is_full(&s->recv_fifo);
}

static bool ti_uart_hook_tx_stopped(void *opaque)
{
    AM64Uart *au = opaque;

    if (ti_uart_loop_full(au)) {
        au->loop_held = true;
        return true;
    }
    return !ti_uart_tx_on(au) || au->tx_xoff ||
           ((au->efr & TI_UART_EFR_AUTO_CTS) &&
            !(ti_uart_modem_lines(au) & TI_UART_IN_CTS));
}

/* The held loopback character goes once the RX FIFO has room, or MCR[4] is 0 */
static void ti_uart_loop_kick(AM64Uart *au)
{
    if (au->loop_held && !ti_uart_loop_full(au)) {
        au->loop_held = false;
        if (au->tx_bh) {
            qemu_bh_schedule(au->tx_bh);
        }
    }
}

static void ti_uart_hook_tx_popped(void *opaque)
{
    AM64Uart *au = opaque;

    ti_uart_thr_level(au);
    if (au->serial.lsr & TI_UART_LSR_THRE) {
        ti_uart_fifo_empty(au, 2);
    }
    ti_uart_update_dma(au);
    ti_uart_update_rts(au);
}

static void ti_uart_hook_tx_done(void *opaque)
{
    ti_uart_update_rts(opaque);
}

/*
 * The transmitter's pace (TRM 12.1.6.3.8.1.1, .2: one bit per 16, 13 or
 * FREQ_SEL baud clocks; Table 12-86: LSR[6] TX_SR_E is 1 only with "the
 * transmitter hold (TX FIFO) and shift registers ... empty"): a character
 * takes start + data + parity + stop bits, then TIMEGUARD bit times of
 * idle line ("the amount of idle baud clocks [transmitter bit period] to
 * insert between transmitted bytes", sheet 243_UART0; "acts like a long
 * stop bit", 12.1.6.3.8.3.3.11).
 */
/* HW-VERIFY(uart): the TIMEGUARD idle time also follows the last character before LSR[6] TX_SR_E sets and the RS-485 direction turns; TI: 12.1.6.3.8.3.3.11 says between transmitted bytes, like a long stop bit, silent on the last one; check: TIMEGUARD = 255 at 300 baud, write one character and time LSR[6] against the TX pin */
/* HW-VERIFY(uart): a character takes the loopback or the TX pin by MCR[4] as it is at the end of its frame, so clearing MCR[4] sends the character under way and the rest of the TX FIFO out on the pin, none into RX, and nothing is lost or flagged (TI's serialcheck.sh clears TIOCM_LOOP with its tail still queued); TI: sheet 243_UART0 UART_MCR[4] LOOPBACK_EN says the transmit output is looped back to the receive input internally, silent on a character under way when it changes; check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) wired to a USB serial adapter at 9600 baud: MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x01, MDR1 0x02850020 = 0, write 20 bytes to THR 0x02850000, clear MCR to 0x00 after about 5 ms: the model is right if RXFIFO_LVL 0x02850064 plus the bytes at the adapter make 20, with no broken character at either end */
static uint64_t ti_uart_hook_tx_time(void *opaque, uint64_t *guard_ns)
{
    AM64Uart *au = opaque;

    if (!au->tx_pacing) {
        return 0;
    }
    *guard_ns = au->regs[TI_UART_TIMEGUARD] * au->bit_ns;
    return ti_uart_frame_ns(au);
}

static void ti_uart_rx_timer(void *opaque)
{
    AM64Uart *au = opaque;

    qemu_chr_fe_accept_input(&au->serial.chr);
}

/* IER2[2] RHR_IT_DIS: "Disables the RHR interrupt" (not the timeout) */
static bool ti_uart_hook_rhr_it_masked(void *opaque)
{
    AM64Uart *au = opaque;

    return au->regs[TI_UART_IER2] & TI_UART_IER2_RHR_IT_DIS;
}

/*
 * Priorities 5 and 6 of Table 12-72: XOFF received / special character
 * (IER[5]), then CTS*, RTS* (IER[7:6]) or DSR* (SCR[5]) going inactive
 * (ti_uart_modem_update(), ti_uart_update_rts()).
 */
static uint8_t ti_uart_hook_low_iir(void *opaque)
{
    AM64Uart *au = opaque;

    if ((au->ier_hi & TI_UART_IER_XOFF) &&
        (au->xoff_pending || au->spec_pending)) {
        return TI_UART_IIR_XOFF;
    }
    if (au->modem_pending) {
        return TI_UART_IIR_MODEM;
    }
    return TI_UART_IIR_NO_INT;
}

static void ti_uart_regs_reset(AM64Uart *au);

/* At the end of serial.c's reset (its order against ours is not fixed) */
static void ti_uart_hook_reset(void *opaque)
{
    AM64Uart *au = opaque;
    SerialState *s = &au->serial;

    /* Sheet 243_UART0: DLL, DLH and MCR reset to 0 (serial.c: 12, OUT2) */
    s->divider = 0;
    s->mcr = 0;
    /*
     * MSR resets to 0 in the sheet: the four inputs inactive, no change
     * bits (serial.c: CTS, DSR, DCD active).
     */
    /* HW-VERIFY(uart): MSR reads 00h after reset on every instance (the modem inputs inactive), pins unconnected or not pinned out; TI: sheet 243_UART0 UART_MSR reset 0h; 12.1.6.2 says only the MAIN instance has DCD, RI, DTR, DSR, silent on how unconnected inputs are tied; check: read MSR on main_uart8 and mcu_uart0 of an EVM after reset */
    if (s->poll_msl < 0) {
        s->msr = ti_uart_modem_lines(au) << 4;
    }
    au->modem_in = s->msr >> 4;
    s->thr_irq_temt = false;
    s->rbr_keep = true;
    if (au->fw_console && !au->in_soft_reset) {
        /*
         * TI's firmware on the console (TF-A's console_16550_core_init
         * with TI_16550_MDR_QUIRK, U-Boot's ns16550_init): DTR and RTS,
         * 8N1, the divisor for 115200 baud, MDR1 = 0 (below).
         */
        s->lcr = 0x03;
        s->mcr = 0x03;
        s->divider = (au->fclk16 + TI_UART_FW_BAUD / 2) / TI_UART_FW_BAUD;
    }
    ti_uart_update_baud(au);
}

static const SerialHooks ti_uart_hooks = {
    .can_receive = ti_uart_hook_can_receive,
    .rx_char = ti_uart_hook_rx_keep,
    .rx_changed = ti_uart_hook_rx_changed,
    .rx_break = ti_uart_hook_rx_break,
    .tx_stopped = ti_uart_hook_tx_stopped,
    .tx_popped = ti_uart_hook_tx_popped,
    .tx_time = ti_uart_hook_tx_time,
    .tx_done = ti_uart_hook_tx_done,
    .rhr_it_masked = ti_uart_hook_rhr_it_masked,
    .low_iir = ti_uart_hook_low_iir,
    .reset = ti_uart_hook_reset,
};

static void ti_uart_tx_bh(void *opaque)
{
    AM64Uart *au = opaque;

    if (!ti_uart_hook_tx_stopped(au)) {
        serial_tx_kick(&au->serial);
    }
    ti_uart_update_rts(au);
}

static void ti_uart_efr_write(AM64Uart *au, uint8_t val)
{
    uint8_t old = au->efr;

    au->efr = val;
    /*
     * Turning software flow control off once an XOFF has gone out makes
     * the module send XON by itself
     */
    if (au->xoff_sent && !(val & TI_UART_EFR_SW_TX)) {
        ti_uart_send_flow(au, old, true);
        au->xoff_sent = false;
    }
    if (!(val & TI_UART_EFR_SW_RX)) {
        if (au->tx_xoff) {
            ti_uart_tx_resume(au);
        }
        au->xoff_pending = false;
    }
    if ((val & TI_UART_EFR_SW_RX) != TI_UART_EFR_SW_RX && au->seq_held >= 0) {
        ti_uart_rx_push(au, au->seq_held);
        au->seq_held = -1;
    }
    if ((old & TI_UART_EFR_AUTO_CTS) && !(val & TI_UART_EFR_AUTO_CTS)) {
        qemu_bh_schedule(au->tx_bh);
    }
    ti_uart_rx_flow(au);
    ti_uart_irq_update(au);
    qemu_chr_fe_accept_input(&au->serial.chr);
}

/*
 * EFR2[6] TIMEOUT_BEHAVE: the RX timeout counter runs with the FIFO empty
 * too and "will generate periodic interrupts if the RX line remains idle";
 * an IIR read clears it (12.1.6.3.8.1.3.7.1). Period: the timeout above.
 * In default mode serial.c's timeout runs after the last byte received or
 * read, with the same period (rx_timeout_ns).
 */
/* HW-VERIFY(uart): with EFR2[6] the periodic RX time-out's period is the RX time-out itself (TIMEOUTH:L, or 4 x word + 12 bits); TI: 12.1.6.3.8.1.3.7.1 says periodic interrupts if the RX line remains idle, period not given; check: EFR2 = 40h with an idle line and an empty FIFO: time two time-out interrupts */
static void ti_uart_timeout_arm(AM64Uart *au)
{
    timer_mod(au->timeout_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              au->serial.rx_timeout_ns);
}

static void ti_uart_timeout_cb(void *opaque)
{
    AM64Uart *au = opaque;

    au->serial.timeout_ipending = 1;
    ti_uart_irq_update(au);
    ti_uart_timeout_arm(au);
}

static void ti_uart_efr2_write(AM64Uart *au)
{
    /*
     * EFR2[1] RHR_OVERRUN, FIFO off: 0 "data in RHR is not overwritten",
     * 1 the new character overwrites it (sheet 243_UART0 UART_EFR2).
     */
    au->serial.rbr_keep = !(au->regs[TI_UART_EFR2] &
                            TI_UART_EFR2_RHR_OVERRUN);
    if (au->regs[TI_UART_EFR2] & TI_UART_EFR2_TIMEOUT_BEHAVE) {
        if (!timer_pending(au->timeout_timer)) {
            ti_uart_timeout_arm(au);
        }
    } else {
        timer_del(au->timeout_timer);
    }
    if (au->regs[TI_UART_EFR2] & TI_UART_EFR2_UNSUPPORTED) {
        ti_uart_log_flow(au, TI_UART_LOG_EFR2, "EFR2 multi-drop and ISO7816 "
                         "pins (not supported on this device, TRM "
                         "12.1.6.1.4)");
    }
}

/* Receiver and transmitter reset (FCR[1], FCR[2], ECR[1], ECR[2]) */
static void ti_uart_rx_reset(AM64Uart *au)
{
    SerialState *s = &au->serial;

    s->lsr &= ~(TI_UART_LSR_DR | TI_UART_LSR_BI);
    timer_del(s->fifo_timeout_timer);
    s->timeout_ipending = 0;
    fifo8_reset(&s->recv_fifo);
    au->ir_rx_tags = 0;
    au->ir_lsr_last_ack = false;
    au->brk_pending = false;
    memset(au->rx_err, 0, sizeof(au->rx_err));
    au->seq_held = -1;
    if (au->regs[TI_UART_SSR] & TI_UART_SSR_DMA_COUNTER_RST) {
        au->dma_rx_cnt = 0;
        au->dma_rx = false;
    }
    ti_uart_fifo_empty(au, 1);
    ti_uart_rx_flow(au);
}

static void ti_uart_tx_reset(AM64Uart *au)
{
    SerialState *s = &au->serial;

    s->lsr |= TI_UART_LSR_THRE;
    s->thr_ipending = !s->thr_irq_temt || (s->lsr & TI_UART_LSR_TEMT);
    fifo8_reset(&s->xmit_fifo);
    au->ir_tx_tags = 0;
    if (au->regs[TI_UART_SSR] & TI_UART_SSR_DMA_COUNTER_RST) {
        au->dma_tx_cnt = 0;
        au->dma_tx = false;
    }
    ti_uart_fifo_empty(au, 2);
    qemu_bh_schedule(au->tx_bh);    /* TEMT, as serial_tx_kick() does */
}

/*
 * The IR transmitter (TRM SPRUJ52E 12.1.6.3.8.3.3, 12.1.6.3.8.4.2.2). With
 * MDR1[5] SCT = 0 a frame starts as soon as THR has data, with SCT = 1
 * when ACREG[2] SCTX_EN is written. An IrDA frame closes by its length
 * (MDR1[7] = 0: TXFLH:TXFLL bytes) or at the byte written after ACREG[0]
 * EOT (MDR1[7] = 1); the TX FIFO running empty before that is an
 * underrun: the frame is closed with a wrong CRC, MDR2[0] is set and the
 * transmitter halts until UART_RESUME is read (with ACREG[4]
 * DIS_TX_UNDERRUN it waits for more data instead). The end of each frame
 * raises TX status (IIR[5]); MDR2[0] tells an underrun from a success.
 * A CIR frame is what the TX FIFO holds, sent without gaps (Figure
 * 12-68). The bytes take their time on the IR line, then go nowhere (no
 * IR transceiver in QEMU) or, IrDA in MCR[4] loopback, to the receiver.
 */
/* HW-VERIFY(uart): IR line time per byte: SIR 10 bits (start, 8 data, stop) at 16 clocks of FCLK/(DLH:DLL) each, MIR 8 bits at 41.5 clocks, FIR 2 us (8 bits at 4 Mbps), CIR 8 bits of 16 clocks (no gaps); before a frame's first byte SIR sends EBLR BOF/xBOFs (0 = 256) and MIR 2 + EBLR start flags, after its last byte SIR/MIR 3 and FIR 6 bytes of CRC and stop flag (the +3/+6 of UART_RXFLL); bit stuffing and 4PPM coding not timed; a divisor of 0 counts as 1; TI: 12.1.6.3.8.3.1-2 (Table 12-89 baud multiples), sheet 243_UART0 UART_EBLR and UART_RXFLL, silent on the line time as such; check: SIR at 115.2 kbps (DLL = 1Ah), EBLR = 1, TXFLL = 4, IER = 20h: write 4 bytes to THR and time the TX status interrupt (8 byte times = 694 us expected) */
static uint64_t ti_uart_ir_byte_ns(AM64Uart *au, bool first, bool last)
{
    uint64_t fclk = (uint64_t)au->fclk16 * 16;
    uint64_t div = MAX(au->serial.divider, 1);
    unsigned eblr = au->regs[TI_UART_EBLR];
    uint64_t clocks;
    unsigned n = 1;

    switch (ti_uart_mode(au)) {
    case TI_UART_MODE_SIR:
        clocks = div * 16 * 10;
        n += (first ? (eblr ? eblr : 256) : 0) + (last ? 3 : 0);
        break;
    case TI_UART_MODE_MIR:
        clocks = div * 83 * 4;      /* 8 bits of 41.5 clocks */
        n += (first ? 2 + eblr : 0) + (last ? 3 : 0);
        break;
    case TI_UART_MODE_FIR:
        return 2000 * (n + (last ? 6 : 0));
    default:                        /* CIR */
        clocks = div * 16 * 8;
        break;
    }
    if (!fclk) {
        return 1000 * n;
    }
    return muldiv64(clocks, NANOSECONDS_PER_SECOND, fclk) * n;
}

/* Nothing in the shift register and THR/TX FIFO empty: LSR TX_SR_E */
static void ti_uart_ir_tx_idle(AM64Uart *au)
{
    SerialState *s = &au->serial;

    if (au->ir_tx_busy || !(s->lsr & TI_UART_LSR_THRE)) {
        return;
    }
    s->lsr |= TI_UART_LSR_TEMT;
    if (s->thr_irq_temt && !s->thr_ipending) {
        s->thr_ipending = 1;
    }
}

/*
 * The IrDA receiver (12.1.6.3.8.3.3.2, .6, .8, .9): the frames of MCR[4]
 * loopback, while ACREG[5] DIS_IR_RX is 0 and no overrun halts it. Data
 * bytes go to the RX FIFO, the last one tagged (LSR[5], IIR[2]); at the
 * end of the frame its length and errors go to the status FIFO and EOF
 * (IIR[7]) is raised. A frame longer than RXFLH:RXFLL (less 3 bytes of
 * CRC and stop flag, 6 in FIR) is cut there with FRAME_TOO_LONG; a byte
 * that finds the RX FIFO full is an overrun (SFLSR[4], IIR[3]).
 */
/* HW-VERIFY(uart): in IrDA modes MCR[4] loopback takes each transmitted frame into the IrDA receiver (data bytes to the RX FIFO, then the frame's status entry), although the receiver is otherwise off while transmitting; a frame closed by underrun arrives with a CRC error, an aborted one with ABORT; CIR is looped back as well (ti_uart_cir_rx_byte()); TI: sheet 243_UART0 UART_MCR[4] loops the transmit output to the receive input without naming a mode, 12.1.6.3.8.3.3.2 disables the IR receiver while transmitting, Table 12-84 shows no MCR in IrDA mode while Tables 12-108/12-110 write MCR in SIR and MIR; check: SIR, MCR = 10h, TXFLL = 2: write 2 bytes to THR and read SFLSR, SFREGL and RHR */
/* HW-VERIFY(uart): the status FIFO's frame length (SFREGH:SFREGL) counts the data bytes the frame put into the RX FIFO, without CRC and flags; a ninth frame's status, with the status FIFO full, is lost; an empty status FIFO reads 0 at SFLSR, SFREGL and SFREGH; TI: 12.1.6.3.8.3.3.9 says length and error bits are written for each frame, eight entries, silent on what the length counts and on a full FIFO; check: SIR loopback, TXFLL = 5: SFREGL after one frame (5?), then nine frames without reading the status FIFO */
/* HW-VERIFY(uart): RXFLH:RXFLL = 0 sets no receive length limit; bytes beyond the limit are dropped and the frame's status entry, written at its end, carries FRAME_TOO_LONG; an RX overrun drops the rest of the frame and halts the receiver until UART_RESUME is read; TI: sheet 243_UART0 UART_RXFLL (n + 3, n + 6), UART_LSR_IRDA[4] (reception stops until the next start flag), UART_RESUME (clears the flags that halt reception after an overrun), Tables 12-107/12-109 receive with RXFL left at its reset value 0; check: SIR loopback, RXFLL = 5: send a frame of 4 bytes and read SFLSR (08h?) and RXFIFO_LVL (2?) */
/*
 * IR address checking (12.1.6.3.8.3.3.3): with EFR[0] the frames for
 * XON1_ADDR1, with EFR[1] those for XON2_ADDR2, with both either address;
 * EFR[1:0] = 0 takes every frame. The address is the frame's first byte.
 */
/* HW-VERIFY(uart): the address compared is the first byte of the received frame, it goes to the RX FIFO with the data when it matches, and a frame for another device leaves nothing at all (no RX FIFO bytes, no status FIFO entry, no EOF interrupt); TI: 12.1.6.3.8.3.3.3 says only frames intended for the device are written to the RX FIFO and is silent on which byte holds the address, whether it is stored and on the status FIFO; check: SIR, MCR = 10h, TXFLL = 2, in mode B XON1 = 41h and EFR = 01h: send 41h 78h, then 43h 78h; read RXFIFO_LVL (2?), SFREGL and SFLSR twice (one entry?) */
static bool ti_uart_ir_addr_ok(AM64Uart *au, uint8_t ch)
{
    unsigned chk = au->efr & TI_UART_EFR_SW_RX;

    return !chk || ((chk & 1) && ch == au->xon1) ||
           ((chk & 2) && ch == au->xon2);
}

static void ti_uart_ir_rx_byte(AM64Uart *au, uint8_t ch)
{
    SerialState *s = &au->serial;
    unsigned rxfl = au->ir_wo[2] | ((au->ir_wo[3] & 0x0f) << 8);
    unsigned trailer = ti_uart_mode(au) == TI_UART_MODE_FIR ? 6 : 3;
    bool fifo = s->fcr & TI_UART_FCR_FE;

    if (!au->ir_rx_open) {
        if (!(s->mcr & TI_UART_MCR_LOOP) || au->ir_rx_halt ||
            (au->regs[TI_UART_ACREG] & TI_UART_ACREG_DIS_IR_RX)) {
            return;
        }
        au->ir_rx_open = true;
        au->ir_rx_drop = false;
        au->ir_rx_cnt = 0;
        au->ir_rx_flags = 0;
        if (!ti_uart_ir_addr_ok(au, ch)) {
            au->ir_rx_flags = TI_UART_IR_RX_NOT_OURS;
            au->ir_rx_drop = true;
        }
    }
    if (au->ir_rx_drop) {
        return;
    }
    if (rxfl && au->ir_rx_cnt + 1 + trailer > rxfl) {
        au->ir_rx_flags |= TI_UART_SFLSR_FL;
        au->ir_rx_drop = true;
        return;
    }
    if (fifo ? fifo8_is_full(&s->recv_fifo) : (s->lsr & TI_UART_LSR_DR)) {
        au->ir_rx_flags |= TI_UART_SFLSR_OE;
        au->ir_pend |= TI_UART_IR_RX_OE;
        au->ir_rx_halt = true;
        au->ir_rx_drop = true;
        return;
    }
    if (fifo) {
        /* an IrDA character carries no LSR line errors of its own */
        *ti_uart_rx_err_slot(au, fifo8_num_used(&s->recv_fifo)) = 0;
        fifo8_push(&s->recv_fifo, ch);
    } else {
        s->rbr = ch;
    }
    s->lsr |= TI_UART_LSR_DR;
    au->ir_rx_cnt = MIN(au->ir_rx_cnt + 1, 0xfff);
}

/* The frame being received ends (@flags: CRC or ABORT from the sender) */
static void ti_uart_ir_rx_end(AM64Uart *au, uint8_t flags)
{
    unsigned lvl = ti_uart_rx_level(&au->serial);

    if (!au->ir_rx_open) {
        return;
    }
    au->ir_rx_open = false;
    if (au->ir_rx_flags & TI_UART_IR_RX_NOT_OURS) {
        return;                     /* another device's frame: no trace */
    }
    if (au->ir_rx_cnt && lvl) {
        /* the newest byte in the RX FIFO is this frame's last */
        au->ir_rx_tags |= 1ULL << (lvl - 1);
    }
    if (au->ir_sts_num < 8) {
        au->ir_sts[(au->ir_sts_rd + au->ir_sts_num) & 7] =
            au->ir_rx_cnt | (((au->ir_rx_flags | flags) >> 1) << 12);
        au->ir_sts_num++;
    }
    au->ir_pend |= TI_UART_IR_EOF;
}

/*
 * The CIR receiver (TRM SPRUJ52E 12.1.6.3.8.4.2.3, Figure 12-68; sheet
 * 243_UART0 UART_EBLR, UART_LSR_CIR, UART_IIR_CIR): the bits of MCR[4]
 * loopback, one per 16T as the transmitter sends them. Reception starts
 * at a 1 (auto start detect), each 8 bits from there make a character in
 * the RX FIFO, and with EBLR != 0 it stops after EBLR consecutive 0 bits:
 * LSR_CIR[5] RX_STOP and IIR_CIR[2] RX_STOP_IT; the next 1 starts it
 * again. ACREG[5] DIS_IR_RX stops it without an interrupt, until cleared.
 * A character that finds the RX FIFO full is lost: IIR_CIR[3] RX_OE_IT,
 * and the receiver halts until UART_RESUME is read, as in IrDA.
 */
/* HW-VERIFY(uart): in CIR mode MCR[4] loopback takes the transmitted bits into the CIR receiver, least significant bit of each TX FIFO byte first (the order they leave the shift register); reception starts at the first 1 bit, which becomes bit 0 of the first received character; a full 8 bits go to the RX FIFO before the EBLR stop check, the bits of an unfinished character are lost at a stop; MDR2[6] IRRXINVERT and MDR3[0] DISABLE_CIR_RX_DEMOD do not change looped bits (no pin, no carrier); IIR_CIR[2] RX_STOP_IT is cleared by an IIR read; TI: 12.1.6.3.8.4.2.3 (stop after the EBLR count, re-enabled when a 1 is detected), sheet 243_UART0 UART_EBLR (consecutive zeros), UART_LSR_CIR[5] (cleared on a single LSR read), UART_MCR[4] (loopback, no mode named), silent on the bit order, the character alignment and on the reset of IIR_CIR[2] (Table 12-74 lists bits 0, 2, 3 blank); check: CIR (MDR1 = 6), MCR = 10h, EBLR = 8, FCR = 01h: write 81h, 00h, 00h to THR, wait 0.1 ms, read RXFIFO_LVL (2?), RHR (81h, 00h?), LSR (A1h then 81h?) and with IER = 04h IIR (04h?) */
static void ti_uart_cir_rx_byte(AM64Uart *au, uint8_t ch)
{
    SerialState *s = &au->serial;
    unsigned eblr = au->regs[TI_UART_EBLR];
    bool fifo = s->fcr & TI_UART_FCR_FE;

    if (!(s->mcr & TI_UART_MCR_LOOP)) {
        return;
    }
    if (au->regs[TI_UART_ACREG] & TI_UART_ACREG_DIS_IR_RX) {
        au->cir_rx_on = false;
        return;
    }
    for (unsigned i = 0; i < 8; i++) {
        bool bit = (ch >> i) & 1;

        if (au->ir_rx_halt) {
            return;
        }
        if (!au->cir_rx_on) {
            if (!bit) {
                continue;
            }
            au->cir_rx_on = true;
            au->cir_acc = au->cir_nbits = au->cir_zeros = 0;
        }
        au->cir_acc |= bit << au->cir_nbits;
        if (++au->cir_nbits == 8) {
            if (fifo ? fifo8_is_full(&s->recv_fifo) :
                       (s->lsr & TI_UART_LSR_DR)) {
                au->ir_pend |= TI_UART_IR_RX_OE;
                au->ir_rx_halt = true;
                au->cir_rx_on = false;
                return;
            }
            if (fifo) {
                *ti_uart_rx_err_slot(au, fifo8_num_used(&s->recv_fifo)) = 0;
                fifo8_push(&s->recv_fifo, au->cir_acc);
            } else {
                s->rbr = au->cir_acc;
            }
            s->lsr |= TI_UART_LSR_DR;
            au->cir_acc = au->cir_nbits = 0;
        }
        au->cir_zeros = bit ? 0 : MIN(au->cir_zeros + 1, 255);
        if (eblr && au->cir_zeros >= eblr) {
            au->cir_rx_on = false;
            au->cir_lsr_stop = true;
            au->ir_pend |= TI_UART_CIR_RX_STOP;
        }
    }
}

static void ti_uart_ir_frame_end(AM64Uart *au, bool underrun)
{
    au->ir_tx_open = false;
    au->ir_tx_cnt = 0;
    au->ir_sct_go = false;
    au->ir_sip = false;
    au->ir_pend |= TI_UART_IR_TX_STATUS;
    if (ti_uart_irda_mode(au)) {
        au->regs[TI_UART_MDR2] &= ~TI_UART_MDR2_IRTX_UNDERRUN;
        if (underrun) {
            au->regs[TI_UART_MDR2] |= TI_UART_MDR2_IRTX_UNDERRUN;
            au->ir_tx_halt = true;
        }
        ti_uart_ir_rx_end(au, underrun ? TI_UART_SFLSR_CRC : 0);
    }
}

/* HW-VERIFY(uart): a write of ACREG[1] ABORT_EN from 0 to 1 aborts the IrDA frame under way after the byte in the shift register (7Dh C1h, no CRC, no stop flag: the loopback receiver gets the frame with ABORT); no TX status interrupt follows; with MDR1[5] SCT = 1 and data in the TX FIFO the next frame starts without SCTX_EN; with no frame under way the write does nothing; TI: sheet 243_UART0 UART_ACREG[1] and 12.1.6.3.8.3.4.1 (abort sequence, and the caution that with SCT a new transfer starts with the TX FIFO's data), silent on TX status and on a write without a frame; check: SIR, MDR1 = 21h, TXFLL = 8, IER = 20h: write 4 bytes, ACREG = 04h, then ACREG = 02h during the second byte; read IIR and, in loopback, SFLSR (04h?) */
static void ti_uart_ir_abort(AM64Uart *au)
{
    au->ir_abort = false;
    au->ir_tx_open = false;
    au->ir_tx_cnt = 0;
    au->ir_tx_last = false;
    au->ir_sip = false;
    ti_uart_ir_rx_end(au, TI_UART_SFLSR_ABORT);
    au->ir_sct_go = !(au->serial.lsr & TI_UART_LSR_THRE);
}

/* HW-VERIFY(uart): with MDR1[7] = 0 and TXFLH:TXFLL = 0 no frame closes by length, so every frame ends in an underrun (or waits, with ACREG[4]); TI: sheet 243_UART0 UART_TXFLL/TXFLH and 12.1.6.3.8.3.3.4 (end flags when the bytes sent equal the frame length), silent on 0; check: SIR, TXFLL = TXFLH = 0, IER = 20h: write one byte and read MDR2 after the TX status interrupt (01h?) */
static void ti_uart_ir_tx_start(AM64Uart *au)
{
    SerialState *s = &au->serial;
    unsigned txfl = au->ir_wo[0] | ((au->ir_wo[1] & 0x1f) << 8);
    bool first, tag;

    if (!ti_uart_ir_mode(au) || au->ir_tx_busy || au->ir_tx_halt ||
        (s->lsr & TI_UART_LSR_THRE)) {
        return;
    }
    /* CIR uses MDR1[3:0] only (Table 12-85): no store-and-controlled */
    if (!au->ir_tx_open && ti_uart_irda_mode(au) &&
        (au->regs[TI_UART_MDR1] & TI_UART_MDR1_SCT) && !au->ir_sct_go) {
        return;                     /* store and controlled: SCTX_EN */
    }
    if (s->fcr & TI_UART_FCR_FE) {
        au->ir_tsr = fifo8_pop(&s->xmit_fifo);
        if (fifo8_is_empty(&s->xmit_fifo)) {
            s->lsr |= TI_UART_LSR_THRE;
        }
    } else {
        au->ir_tsr = s->thr;
        s->lsr |= TI_UART_LSR_THRE;
    }
    tag = au->ir_tx_tags & 1;
    au->ir_tx_tags >>= 1;
    first = !au->ir_tx_open;
    au->ir_tx_open = true;
    au->ir_tx_cnt = MIN(au->ir_tx_cnt + 1, 0x2000);
    if (!ti_uart_irda_mode(au)) {
        au->ir_tx_last = false;     /* CIR: the TX FIFO's end */
    } else if (au->regs[TI_UART_MDR1] & TI_UART_MDR1_FRAME_END_MODE) {
        au->ir_tx_last = tag;
    } else {
        au->ir_tx_last = au->ir_tx_cnt == txfl;
    }
    au->ir_tx_busy = true;
    timer_mod(au->ir_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              ti_uart_ir_byte_ns(au, first, au->ir_tx_last));
    if ((s->lsr & TI_UART_LSR_THRE) && !s->thr_ipending &&
        !s->thr_irq_temt) {
        s->thr_ipending = 1;
    }
    ti_uart_thr_level(au);
    if (s->lsr & TI_UART_LSR_THRE) {
        ti_uart_fifo_empty(au, 2);
    }
    ti_uart_update_dma(au);
}

/* The byte in the IR shift register has taken its time on the line */
static void ti_uart_ir_timer(void *opaque)
{
    AM64Uart *au = opaque;
    SerialState *s = &au->serial;
    bool empty = s->lsr & TI_UART_LSR_THRE;

    au->ir_tx_busy = false;
    if (!ti_uart_ir_mode(au)) {
        return;
    }
    if (ti_uart_irda_mode(au)) {
        ti_uart_ir_rx_byte(au, au->ir_tsr);
    } else {
        ti_uart_cir_rx_byte(au, au->ir_tsr);
    }
    if (au->ir_abort) {
        ti_uart_ir_abort(au);
    } else if (!ti_uart_irda_mode(au)) {
        if (empty) {
            ti_uart_ir_frame_end(au, false);
        }
    } else if (au->ir_tx_last) {
        ti_uart_ir_frame_end(au, false);
    } else if (empty && !(au->regs[TI_UART_ACREG] &
                          TI_UART_ACREG_DIS_TX_UNDERRUN)) {
        ti_uart_ir_frame_end(au, true);
    }
    ti_uart_ir_tx_start(au);
    ti_uart_ir_tx_idle(au);
    ti_uart_update_dma(au);
    ti_uart_irq_update(au);
}

/* HW-VERIFY(uart): reading UART_RESUME alone restarts a transmitter halted by an underrun (what is left in the TX FIFO then goes out as the next frame) and a receiver halted by an overrun, clears MDR2[0] and the TX status and RX overrun interrupts; TI: 12.1.6.3.8.3.3.7 asks for a TX FIFO reset and a RESUME read before the next frame, sheet 243_UART0 UART_RESUME (resumes the halted operation) and UART_MDR2[0] (reset by the RESUME read), Table 12-73 (TX status: RESUME or IIR read; RX overrun: RESUME read), silent on a RESUME read without the FIFO reset; check: SIR, TXFLL = 4: write 2 bytes (underrun), write 2 more, read RESUME without an FCR TX reset and watch the TX pin */
static void ti_uart_ir_resume(AM64Uart *au)
{
    au->ir_tx_halt = false;
    au->ir_rx_halt = false;
    au->regs[TI_UART_MDR2] &= ~TI_UART_MDR2_IRTX_UNDERRUN;
    au->ir_pend &= ~(TI_UART_IR_TX_STATUS | TI_UART_IR_RX_OE);
    ti_uart_ir_tx_start(au);
    ti_uart_ir_tx_idle(au);
    ti_uart_irq_update(au);
}

/* HW-VERIFY(uart): IrDA and CIR data bytes are sent with all 8 bits (LCR[1:0] word length and EFR2[0] bit order not applied); TI: Tables 12-107/12-108 speak of 7-bit words and 2 stop bits for SIR while writing LCR = 00h, sheet 243_UART0 UART_LCR silent on IR modes; check: SIR loopback with LCR = 00h: send FFh and read RHR (FFh or 1Fh?) */
static void ti_uart_ir_thr_write(AM64Uart *au, uint8_t val, bool eot)
{
    SerialState *s = &au->serial;
    unsigned lvl;

    if ((s->fcr & TI_UART_FCR_FE) && fifo8_is_full(&s->xmit_fifo)) {
        au->ir_tx_tags >>= 1;       /* serial.c drops the oldest byte */
    }
    if (au->dma_tx) {
        au->dma_tx_cnt++;
    }
    serial_io_ops.write(s, 0, val, 1);
    lvl = ti_uart_tx_level(s);
    if (eot && lvl) {
        /* 12.1.6.3.8.3.3.4: the tag bit of that character in the TX FIFO */
        au->ir_tx_tags |= 1ULL << (lvl - 1);
    }
    ti_uart_ir_tx_start(au);
    ti_uart_thr_level(au);
    ti_uart_update_dma(au);
    ti_uart_irq_update(au);
}

/* HW-VERIFY(uart): ACREG[3] SEND_SIP reads 1 from its write until the end of the MIR or FIR frame under way, and 0 at once when no frame is under way or in SIR and CIR modes (the SIP goes out at once); TI: sheet 243_UART0 UART_ACREG[3] (sent at the end of the transmission, cleared at the end of the SIP), 12.1.6.3.8.3.5, silent on a write while idle; check: MIR, idle: ACREG = 08h and read ACREG (00h?) */
static void ti_uart_acreg_write(AM64Uart *au, uint8_t old, uint8_t val)
{
    unsigned mode = ti_uart_mode(au);

    if (!ti_uart_ir_mode(au)) {
        return;
    }
    if ((val & TI_UART_ACREG_ABORT_EN) && !(old & TI_UART_ACREG_ABORT_EN) &&
        ti_uart_irda_mode(au) && au->ir_tx_open) {
        if (au->ir_tx_busy) {
            au->ir_abort = true;
        } else {
            ti_uart_ir_abort(au);
        }
    }
    if ((val & TI_UART_ACREG_SEND_SIP) && au->ir_tx_open &&
        (mode == TI_UART_MODE_MIR || mode == TI_UART_MODE_FIR)) {
        au->ir_sip = true;
    }
    if ((val & TI_UART_ACREG_SCTX_EN) && ti_uart_irda_mode(au) &&
        (au->regs[TI_UART_MDR1] & TI_UART_MDR1_SCT)) {
        au->ir_sct_go = true;
    }
    ti_uart_ir_tx_start(au);
    ti_uart_ir_tx_idle(au);
    ti_uart_irq_update(au);
}

/* SFREGL, SFREGH: the top entry's length; SFLSR: its errors, and pop */
static uint8_t ti_uart_sts_read(AM64Uart *au, unsigned idx)
{
    uint16_t e = ti_uart_sts_top(au);

    if (idx == TI_UART_SFREGL) {
        return e & 0xff;
    }
    if (idx == TI_UART_SFREGH) {
        return (e >> 8) & 0x0f;
    }
    if (au->ir_sts_num) {
        au->ir_sts_rd = (au->ir_sts_rd + 1) & 7;
        au->ir_sts_num--;
        ti_uart_update_line(au);
    }
    return ti_uart_sts_flags(e);
}

/* A new MDR1 mode: no frame under way in either direction */
static void ti_uart_ir_line_reset(AM64Uart *au)
{
    if (au->ir_timer) {
        timer_del(au->ir_timer);
    }
    au->ir_tx_busy = au->ir_tx_open = au->ir_tx_last = false;
    au->ir_sct_go = au->ir_abort = au->ir_sip = false;
    au->ir_tx_cnt = 0;
    au->ir_rx_open = au->ir_rx_drop = false;
    au->cir_rx_on = au->cir_lsr_stop = false;
    au->cir_acc = au->cir_nbits = au->cir_zeros = 0;
    au->ir_pend &= ~TI_UART_CIR_RX_STOP;
}

/* Device reset: also the status FIFO, the halts and the latches */
static void ti_uart_ir_reset(AM64Uart *au)
{
    ti_uart_ir_line_reset(au);
    au->ir_tx_tags = au->ir_rx_tags = 0;
    au->ir_rx_cnt = 0;
    memset(au->ir_sts, 0, sizeof(au->ir_sts));
    au->ir_sts_rd = au->ir_sts_num = 0;
    au->ir_rx_flags = au->ir_tsr = au->ir_pend = 0;
    au->ir_tx_halt = au->ir_rx_halt = au->ir_lsr_last_ack = false;
}

static void ti_uart_soft_reset(AM64Uart *au)
{
    /* "functionally equivalent to hardware reset" (12.1.6.3.3) */
    au->in_soft_reset = true;
    device_cold_reset(DEVICE(&au->serial));
    ti_uart_regs_reset(au);
    au->in_soft_reset = false;
}

void am64_uart_module_reset(AM64Uart *au)
{
    ti_uart_soft_reset(au);
}

/*
 * MDR1 MODE_SELECT (TRM 12.1.6.3.7.2: effective in operational mode,
 * LCR[7] = 0; Table 12-82): 7 disables the UART, 0/2/3 the UART modes.
 */
/* HW-VERIFY(uart): an MDR1 MODE_SELECT write made in configuration mode A or B (LCR[7] = 1) takes effect at once, as one made in operational mode; TI: 12.1.6.3.7.2 says MODE_SELECT is effective in operational mode, silent on a write while LCR[7] = 1; check: MAIN UART5 (0x02850000) in loopback (MCR 0x02850010 = 0x10), FCR 0x02850008 = 0x01, LCR 0x0285000C = 0x80, DLL 0x02850000 = 0x1A, MDR1 0x02850020 = 0 while LCR stays 0x80, then MDR1 = 7 still in mode A, LCR = 0x03 and one THR write: the model is right if RXFIFO_LVL 0x02850064 stays 0 (the disable took effect in mode A) */
static void ti_uart_mdr1_write(AM64Uart *au, uint8_t old)
{
    SerialState *s = &au->serial;
    unsigned mode = ti_uart_mode(au);

    if ((old & 7) == mode) {
        return;
    }
    if (mode == TI_UART_MODE_DISABLE) {
        au->ab_state = AB_IDLE;
        au->uasr = 0;
    }
    ti_uart_ir_line_reset(au);
    if (ti_uart_ir_mode(au)) {
        ti_uart_log_flow(au, TI_UART_LOG_IR, "IrDA/CIR line (MDR1 "
                         "MODE_SELECT 1, 4, 5, 6: no IR transceiver; IR "
                         "frames reach only the MCR[4] loopback)");
        /* what waits in the TX FIFO goes out as IR */
        ti_uart_ir_tx_start(au);
        ti_uart_ir_tx_idle(au);
    }
    ti_uart_update_baud(au);
    if (ti_uart_tx_on(au)) {
        qemu_bh_schedule(au->tx_bh);
    }
    if (ti_uart_rx_on(au)) {
        qemu_chr_fe_accept_input(&s->chr);
    }
    ti_uart_irq_update(au);
    ti_uart_update_rts(au);      /* MCR[1:0] unused in IR modes */
}

/*
 * LSR: the read clears OE (12.1.6.3.8.1.3.5); LSR[4:2] are the top
 * character's errors and LSR[7] RX_FIFO_STS is set while the RX FIFO
 * holds one (ti_uart_rx_top_err()); the read leaves both, RHR moves them.
 */
static uint64_t ti_uart_lsr_read(AM64Uart *au)
{
    SerialState *s = &au->serial;
    uint8_t lsr;

    lsr = serial_io_ops.read(s, 5, 1);  /* serial.c clears OE and its BI */
    lsr &= ~(TI_UART_LSR_BI | TI_UART_LSR_RX_FIFO_STS);
    lsr |= ti_uart_rx_top_err(au);
    if (ti_uart_rx_any_err(au)) {
        lsr |= TI_UART_LSR_RX_FIFO_STS;
    }
    if (ti_uart_rx_err_sync(au)) {
        ti_uart_irq_update(au);
    }
    if (ti_uart_ir_mode(au)) {
        /*
         * LSR_IRDA (reset 83h) / LSR_CIR (81h): THR_EMPTY, RX FIFO empty
         * (bit 0 is 1 when empty, as the reset values show); IrDA: the
         * status FIFO full and empty, the last byte of a frame at RHR
         * (cleared by this read), the errors of the frame at the top of
         * the status FIFO (12.1.6.3.8.3.3.6); CIR: RX_STOP after the
         * receiver's EBLR stop, cleared by this read.
         */
        /* HW-VERIFY(uart): LSR_IRDA[5] RX_LAST_BYTE is 1 while the next byte at RHR is the last of a frame, until one LSR read has shown it; TI: sheet 243_UART0 UART_LSR_IRDA[5] (set when the last byte is available to be read, cleared on a single read of LSR), silent on whether earlier bytes of the frame must be read first; check: SIR loopback, TXFLL = 2: send a frame, read LSR (A0h set?), RHR, LSR (20h?), LSR (00h?) */
        /* HW-VERIFY(uart): LSR in IrDA mode bit 0 RX_FIFO_E reads 1 with the RX FIFO empty; TI: sheet 243_UART0 UART_LSR_IRDA reset 83h, while the field text reads the other way round; check: MDR1 = 1 after reset, read LSR (83h?) */
        uint8_t v = ((lsr & TI_UART_LSR_THRE) ? 0x80 : 0) |
                    !(lsr & TI_UART_LSR_DR);

        if (ti_uart_irda_mode(au)) {
            v |= au->ir_sts_num == 8 ? 0x40 : 0;
            v |= au->ir_sts_num ? 0 : 0x02;
            v |= (ti_uart_sts_flags(ti_uart_sts_top(au)) & 0x0e) << 1;
            if ((lsr & TI_UART_LSR_DR) && (au->ir_rx_tags & 1) &&
                !au->ir_lsr_last_ack) {
                v |= 0x20;
                au->ir_lsr_last_ack = true;
            }
        } else if (au->cir_lsr_stop) {
            v |= 0x20;
            au->cir_lsr_stop = false;
        }
        return v;
    }
    return lsr;
}

/* A TI-bank read; false if the access is the 16550 core's */
static bool ti_uart_read(AM64Uart *au, unsigned idx, uint64_t *val)
{
    SerialState *s = &au->serial;
    bool conf_b = s->lcr == TI_UART_LCR_CONF_B;
    bool conf = s->lcr & TI_UART_LCR_DLAB;
    int i;

    switch (idx) {
    case 0:
        if (conf) {
            return false;
        }
        /* HW-VERIFY(uart): in CIR mode (MDR1 = 6) the operational-mode read of offset 0 is no register, it gives 0 and takes nothing from the RX FIFO; TI: Table 12-85 (12.1.6.3.7.2.3) has no register at the operational-mode read of 0x000 and only UART_THR for the write, while 12.1.6.3.8.4.2.3 has received CIR data go to the RX FIFO and sheet 243_UART0 UART_IER_CIR and UART_IIR_CIR keep an RHR interrupt, with no word on how that data is read; check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) in loopback: LCR 0x0285000C = 0x80, DLL 0x02850000 = 0x1A, LCR = 0x03, MDR1 0x02850020 = 0, MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x01, write 0x5A to THR 0x02850000, then MDR1 = 6 and read 0x02850000 and RXFIFO_LVL 0x02850064: the model is right if the read gives 0 and the level stays 1 (0x5A with the level at 0 means RHR is there in CIR mode) */
        if (ti_uart_mode(au) == TI_UART_MODE_CIR) {
            *val = 0;               /* Table 12-85: no RHR in CIR mode */
            return true;
        }
        if (au->dma_rx && ti_uart_rx_level(s)) {
            au->dma_rx_cnt++;
        }
        if (ti_uart_rx_level(s)) {
            /* the IrDA last-byte tags move with the RX FIFO */
            au->ir_rx_tags >>= 1;
            au->ir_lsr_last_ack = false;
        }
        if (s->fcr & TI_UART_FCR_FE) {
            if (!fifo8_is_empty(&s->recv_fifo)) {
                *ti_uart_rx_err_slot(au, 0) = 0;    /* popped below */
            }
        } else {
            au->brk_pending = false;
        }
        *val = serial_io_ops.read(s, 0, 1);
        ti_uart_rx_err_sync(au);    /* the next character's errors */
        if (!ti_uart_rx_level(s)) {
            ti_uart_fifo_empty(au, 1);
        }
        ti_uart_rx_flow(au);        /* below the restore level? */
        ti_uart_update_dma(au);
        ti_uart_irq_update(au);
        return true;
    case 1:
        if (conf) {
            return false;
        }
        *val = serial_io_ops.read(s, 1, 1) | au->ier_hi;
        return true;
    case 2:
        if (conf_b) {
            *val = au->efr;
            return true;
        }
        /*
         * IIR. TI's THR interrupt is a level: "Write to the UART_THR until
         * the interrupt condition disappears" (SPRUJ52E table 12-72), not
         * cleared by an IIR read as on a 16550, so the read leaves it.
         * Linux's 8250_omap reads IIR a second time after an RX timeout
         * with RX_LVL 0 (erratum i2310): on the 16550 core that read ate a
         * THR interrupt raised meanwhile by start_tx on another CPU, and
         * the console's output stopped for good. The read clears the
         * special character and CTS/RTS/DSR interrupts and EFR2[6]'s
         * periodic timeout.
         */
        /* HW-VERIFY(uart): reading UART_IIR does not clear a pending THR interrupt: IIR reads C2h again on the next read and the line stays high until THR is written or IER[1] is cleared; TI: TRM SPRUJ52E Table 12-72 gives 'Write to the UART_THR until the interrupt condition disappears' as the THR interrupt's reset method and does not say outright that an IIR read leaves it pending (a 16550 clears it on the read); check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000): devmem2 writes LCR 0x0285000C = 0x03, MDR1 0x02850020 = 0, FCR 0x02850008 = 0x01, IER 0x02850004 = 0x02, then read IIR 0x02850008 twice: the model is right if both reads give 0xC2 */
        *val = s->iir;
        trace_serial_read(idx, *val);
        if (ti_uart_ir_mode(au)) {
            /*
             * IIR_IRDA / IIR_CIR: the read clears TX status and received
             * EOF (Tables 12-73, 12-74)
             */
            /* HW-VERIFY(uart): IIR_IRDA and IIR_CIR show only the sources enabled in IER, and a read clears the TX status and EOF latches whether shown or not; TI: sheet 243_UART0 UART_IIR_IRDA/UART_IIR_CIR (interrupt active bits) and Tables 12-73/12-74 (reset by an IIR read), silent on disabled sources; check: SIR, IER = 0, end a frame, read IIR (00h or 20h?), set IER = 20h and read IIR again */
            *val = ti_uart_ir_iir(au) & ti_uart_ir_ier(au);
            au->ir_pend &= ~(TI_UART_IR_TX_STATUS | TI_UART_IR_EOF |
                             TI_UART_CIR_RX_STOP);
            ti_uart_update_line(au);
            return true;
        }
        switch (*val & 0x3f) {
        case TI_UART_IIR_CTI:
            if (au->regs[TI_UART_EFR2] & TI_UART_EFR2_TIMEOUT_BEHAVE) {
                s->timeout_ipending = 0;
                ti_uart_irq_update(au);
            }
            break;
        case TI_UART_IIR_XOFF:
            au->spec_pending = false;
            ti_uart_irq_update(au);
            break;
        case TI_UART_IIR_MODEM:
            au->modem_pending = 0;
            ti_uart_irq_update(au);
            break;
        }
        return true;
    case 4:
        *val = conf_b ? au->xon1 : serial_io_ops.read(s, 4, 1) | au->mcr_hi;
        return true;
    case 5:
        if (conf_b) {
            *val = au->xon2;
        } else {
            *val = ti_uart_lsr_read(au);
        }
        return true;
    case 6:
    case 7:
        if (ti_uart_tcrtlr(au)) {
            *val = idx == 6 ? au->tcr : au->tlr;
        } else if (conf_b) {
            *val = idx == 6 ? au->xoff1 : au->xoff2;
        } else if (idx == 6) {
            /* MSR: the change bits are "Cleared on a read" */
            if (!(s->mcr & TI_UART_MCR_LOOP) && s->poll_msl >= 0) {
                return false;       /* serial.c polls the chardev's lines */
            }
            ti_uart_modem_update(au);
            *val = s->msr;
            trace_serial_read(idx, *val);
            if (s->msr & 0x0f) {
                s->msr &= 0xf0;
                ti_uart_irq_update(au);
            }
        } else {
            return false;
        }
        return true;
    case TI_UART_SFLSR:
    case TI_UART_SFREGL:
    case TI_UART_SFREGH:
        *val = ti_uart_sts_read(au, idx);   /* the IrDA status FIFO */
        return true;
    case TI_UART_RESUME:
        /* a read restarts TX or RX and returns 0 */
        ti_uart_ir_resume(au);
        *val = 0;
        return true;
    case TI_UART_BLR:
        *val = conf ? au->uasr : au->regs[idx];
        return true;
    case TI_UART_ACREG:
    case TI_UART_EBLR:
        *val = conf ? 0 : au->regs[idx];   /* operational mode only */
        if (!conf && idx == TI_UART_ACREG && au->ir_sip) {
            *val |= TI_UART_ACREG_SEND_SIP;
        }
        return true;
    case TI_UART_SSR:
        *val = au->regs[idx];
        if ((s->fcr & TI_UART_FCR_FE) ? fifo8_is_full(&s->xmit_fifo)
                                      : !(s->lsr & TI_UART_LSR_THRE)) {
            *val |= TI_UART_SSR_TX_FIFO_FULL;
        }
        return true;
    case TI_UART_MVR:
        *val = TI_UART_MVR_VALUE;
        return true;
    case TI_UART_SYSS:
        /* HW-VERIFY(uart): UART_SYSS reads RESETDONE = 1 at every read, with no time in which it reads 0 after a reset; TI: register workbook sheet 244 gives SYSS reset value 0 and TRM SPRUJ52E 12.1.6.3.3 has RESETDONE go to 1 when the reset is done, with no duration; check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000): devmem2 0x02850058 reads 1; with JTAG write SYSC 0x02850054 = 0x02 (SOFTRESET, clears the UART's setup) and read SYSS 0x02850058 in the next access: the model is right if no read shows 0 */
        *val = TI_UART_SYSS_RESETDONE;  /* the reset completes at once */
        return true;
    case TI_UART_RXFIFO_LVL:
        /* HW-VERIFY(uart): with the FIFOs disabled (FCR[0] = 0) UART_RXFIFO_LVL reads 1 while RHR holds a character and UART_TXFIFO_LVL reads 1 while THR holds one, else 0; TI: not established in this pass (workbook sheet 244 lists RXFIFO_LVL and TXFIFO_LVL as the FIFO levels; the model's own choice for the 1-byte holding registers); check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) in loopback: LCR 0x0285000C = 0x80, DLL 0x02850000 = 0x1A, LCR = 0x03, MDR1 0x02850020 = 0, MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x00, write one byte to THR 0x02850000 and read RXFIFO_LVL 0x02850064: the model is right if it reads 1, and 0 after RHR is read */
        *val = ti_uart_rx_level(s);
        return true;
    case TI_UART_TXFIFO_LVL:
        *val = ti_uart_tx_level(s);
        return true;
    case TI_UART_ABAUD_1ST_CHAR:
    case TI_UART_BAUD_2ND_CHAR:
        *val = 0;                   /* "Unused", no fields */
        return true;
    case TI_UART_ERHR:
        ti_uart_log_flow(au, TI_UART_LOG_9BIT, "ERHR/ETHR 9-bit mode (not "
                         "supported on this device, TRM 12.1.6.1.4)");
        *val = 0;
        return true;
    }
    i = ti_uart_plain_reg(idx);
    if (i < 0) {
        return false;
    }
    *val = au->regs[idx];
    return true;
}

/* HW-VERIFY(uart): a THR write into a full TX FIFO drops the oldest character (QEMU's 16550 core); TI: 12.1.6.3.6 gives SSR[0] TX_FIFO_FULL to avoid it, silent on what an overflow does; check: hold the transmitter (ECR TX_EN = 0), write 65 characters 1..65, release and see which 64 come out */
static void ti_uart_thr_write(AM64Uart *au, uint8_t val)
{
    SerialState *s = &au->serial;
    bool eot = au->regs[TI_UART_ACREG] & TI_UART_ACREG_EOT;

    au->regs[TI_UART_ACREG] &= ~TI_UART_ACREG_EOT;
    if (ti_uart_ir_mode(au)) {
        ti_uart_ir_thr_write(au, val, eot);
        return;
    }
    if (au->dma_tx) {
        au->dma_tx_cnt++;
    }
    serial_io_ops.write(s, 0, ti_uart_line_byte(au, val), 1);
    ti_uart_thr_level(au);
    ti_uart_update_dma(au);
    ti_uart_update_rts(au);
}

static void ti_uart_ecr_write(AM64Uart *au, uint8_t val)
{
    uint8_t old = au->regs[TI_UART_ECR];

    au->regs[TI_UART_ECR] = val & (TI_UART_ECR_TX_EN | TI_UART_ECR_RX_EN);
    if (val & TI_UART_ECR_RX_RST) {
        ti_uart_rx_reset(au);
    }
    if (val & TI_UART_ECR_TX_RST) {
        ti_uart_tx_reset(au);
    }
    if (val & (TI_UART_ECR_A_MULTIDROP | TI_UART_ECR_CLEAR_TX_PE)) {
        ti_uart_log_flow(au, TI_UART_LOG_ECR, "ECR A_MULTIDROP/CLEAR_TX_PE "
                         "(multi-drop and ISO7816 are not supported on this "
                         "device, TRM 12.1.6.1.4)");
    }
    if ((val & ~old) & TI_UART_ECR_TX_EN) {
        qemu_bh_schedule(au->tx_bh);
    }
    if ((val & ~old) & TI_UART_ECR_RX_EN) {
        qemu_chr_fe_accept_input(&au->serial.chr);
    }
    ti_uart_irq_update(au);
}

/* A TI-bank write; false if the access is the 16550 core's */
static bool ti_uart_write(AM64Uart *au, unsigned idx, uint8_t val)
{
    SerialState *s = &au->serial;
    bool conf_b = s->lcr == TI_UART_LCR_CONF_B;
    bool conf = s->lcr & TI_UART_LCR_DLAB;
    bool ecb = au->efr & TI_UART_EFR_ECB;
    uint8_t old;
    int i;

    switch (idx) {
    case 0:
        if (conf) {
            serial_io_ops.write(s, 0, val, 1);
            ti_uart_update_baud(au);
            return true;
        }
        ti_uart_thr_write(au, val);
        return true;
    case 1:
        if (conf) {
            serial_io_ops.write(s, 1, val, 1);
            ti_uart_update_baud(au);
            return true;
        }
        if (ecb || ti_uart_ir_mode(au)) {
            /* IrDA/CIR: IER_IRDA[7:4], IER_CIR[7:4] (see ti_uart_ir_ier) */
            au->ier_hi = val & 0xf0;
            /*
             * IER[4] is sleep mode, which Linux's 8250 sets on idle ports:
             * the model has no clocks to stop and wakes on the same
             * events, so nothing differs that a guest could see.
             */
        }
        serial_io_ops.write(s, 1, val, 1);
        ti_uart_irq_update(au);
        return true;
    case 2:
        if (conf_b) {
            ti_uart_efr_write(au, val);
            return true;
        }
        /* FCR: TX trigger FCR[5:4] is TI's and needs EFR[4] */
        /* HW-VERIFY(uart): FCR[3:0] (FIFO_EN, the FIFO clears, DMA_MODE) take effect with the baud clock running (DLL/DLH not 0), as with it stopped; TI: sheet 243_UART0 UART_FCR says FCR[3:0] can be changed only when the baud clock is not running (DLL and DLH cleared to 0), while TI Linux 8250_omap.c omap8250_restore_regs() writes FCR with the divisor set; check: MAIN UART5 (0x02850000) at 115200 (DLL 0x1A), MDR1 0x02850020 = 0, loopback MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x01 written with the divisor set, two THR writes: the model is right if RXFIFO_LVL 0x02850064 reads 2 and LSR[1] 0 (the FIFO came on) */
        au->fcr = ecb ? val : (val & ~0x30) | (au->fcr & 0x30);
        if ((val ^ s->fcr) & TI_UART_FCR_FE) {
            val |= TI_UART_FCR_RFR | TI_UART_FCR_XFR;
        }
        serial_io_ops.write(s, 2, val, 1);
        if (val & TI_UART_FCR_RFR) {
            ti_uart_rx_reset(au);
        }
        if (val & TI_UART_FCR_XFR) {
            ti_uart_tx_reset(au);
        }
        ti_uart_update_itl(au);
        ti_uart_thr_level(au);
        ti_uart_update_dma(au);
        return true;
    case 3:
        old = s->lcr;
        serial_io_ops.write(s, 3, val, 1);
        ti_uart_update_baud(au);
        if ((val & ~old & TI_UART_LCR_BREAK) &&
            (s->mcr & TI_UART_MCR_LOOP)) {
            ti_uart_loop_break(au);
        }
        return true;
    case 4:
        if (conf_b) {
            au->xon1 = val;
            return true;
        }
        if (ecb) {
            au->mcr_hi = val & 0x60;    /* MCR[7] is reserved */
        }
        serial_io_ops.write(s, 4, val, 1);
        ti_uart_update_rts(au);
        ti_uart_modem_update(au);       /* loopback: MCR[3:0] are the inputs */
        ti_uart_loop_kick(au);
        return true;
    case 5:
        if (!conf_b) {
            return true;            /* LSR is read-only */
        }
        au->xon2 = val;
        return true;
    case 6:
    case 7:
        if (ti_uart_tcrtlr(au)) {
            *(idx == 6 ? &au->tcr : &au->tlr) = val;
            ti_uart_update_itl(au);
            ti_uart_thr_level(au);
            ti_uart_rx_flow(au);
            ti_uart_update_dma(au);
            qemu_chr_fe_accept_input(&s->chr);
        } else if (conf_b) {
            *(idx == 6 ? &au->xoff1 : &au->xoff2) = val;
        } else {
            return false;
        }
        return true;
    case TI_UART_SFLSR:
    case TI_UART_RESUME:
    case TI_UART_SFREGL:
    case TI_UART_SFREGH:
        /*
         * TXFLL, TXFLH: the transmit frame length (13 bits); RXFLL,
         * RXFLH: the maximum receive frame length (12 bits). Write-only.
         */
        au->ir_wo[idx - TI_UART_SFLSR] = val & (idx & 1 ? 0x1f : 0xff);
        if (idx == TI_UART_SFREGH) {
            au->ir_wo[3] &= 0x0f;
        }
        return true;
    case TI_UART_BLR:
    case TI_UART_ACREG:
    case TI_UART_EBLR:
        if (conf) {
            return true;            /* not there in configuration modes */
        }
        break;
    case TI_UART_ISR2:
        au->regs[idx] &= ~val;      /* W1TC */
        ti_uart_update_line(au);
        return true;
    case TI_UART_ECR:
        ti_uart_ecr_write(au, val);
        return true;
    case TI_UART_ERHR:
        ti_uart_log_flow(au, TI_UART_LOG_9BIT, "ERHR/ETHR 9-bit mode (not "
                         "supported on this device, TRM 12.1.6.1.4)");
        return true;
    case TI_UART_MVR:
    case TI_UART_SYSS:
    case TI_UART_RXFIFO_LVL:
    case TI_UART_TXFIFO_LVL:
    case TI_UART_ABAUD_1ST_CHAR:
    case TI_UART_BAUD_2ND_CHAR:
        return true;                /* read-only or unused */
    }
    i = ti_uart_plain_reg(idx);
    if (i < 0) {
        return false;
    }
    if (idx == TI_UART_SYSC && (val & TI_UART_SYSC_SOFTRESET)) {
        ti_uart_soft_reset(au);
        return true;
    }
    old = au->regs[idx];
    au->regs[idx] = val & ti_uart_plain_regs[i].mask;
    switch (idx) {
    case TI_UART_MDR1:
        ti_uart_mdr1_write(au, old);
        break;
    case TI_UART_MDR2:
        /* [0] IRTX_UNDERRUN is the transmitter's, read-only */
        au->regs[idx] |= old & TI_UART_MDR2_IRTX_UNDERRUN;
        ti_uart_update_line(au);    /* [2:1] the status FIFO trigger */
        if (val & TI_UART_MDR2_UART_PULSE) {
            ti_uart_log_flow(au, TI_UART_LOG_PULSE, "MDR2[3] UART pulse "
                             "shaping (SIR free format)");
        }
        break;
    case TI_UART_SCR:
        if (!(val & TI_UART_SCR_WAKE_EN)) {
            /* SSR wake status clears only by SCR[4] to 0 */
            au->regs[TI_UART_SSR] &= ~TI_UART_SSR_WAKE_STS;
        }
        if ((val & TI_UART_SCR_DMA_CTL) &&
            (val & TI_UART_SCR_DMA_MODE) == 4) {
            /* HW-VERIFY(uart): DMA mode 2 (SCR[2:1] = 2) works as its field says, REQ[0] serving RX; TI: 12.1.6.1.4 lists DMA mode 2 as not supported on this device, while sheet 243_UART0 SCR and 12.1.6.3.6.4.1 use it; check: SCR = 05h, fill the RX FIFO to its trigger and watch USART_x_EVT0 */
            ti_uart_log_flow(au, TI_UART_LOG_DMA2, "DMA mode 2 (listed as "
                             "not supported in TRM 12.1.6.1.4; REQ[0] "
                             "serves RX as the field says)");
        }
        ti_uart_update_itl(au);
        if ((val ^ old) & TI_UART_SCR_TX_EMPTY) {
            ti_uart_thr_recompute(au);
        }
        ti_uart_thr_level(au);
        ti_uart_update_dma(au);
        ti_uart_update_line(au);
        break;
    case TI_UART_SYSC:
        ti_uart_clkstop_eval(au);
        if (val & 0x05) {
            ti_uart_log_flow(au, TI_UART_LOG_SYSC, "SYSC autoidle and "
                             "wake-up (no wake-up path in this SoC "
                             "model)");
        }
        break;
    case TI_UART_WER:
        if (val != old) {
            ti_uart_log_flow(au, TI_UART_LOG_WER, "WER[6:0] system "
                             "wake-up events (wake-up sources enable not "
                             "available, TRM Table 12-71)");
        }
        ti_uart_update_line(au);        /* [7]: the TX wake-up */
        break;
    case TI_UART_IER2:
        ti_uart_irq_update(au);
        ti_uart_update_line(au);
        break;
    case TI_UART_BLR:
    case TI_UART_ACREG:
        /*
         * BLR[7], ACREG[3:2]: W1TS, self-clearing (not stored). ACREG[0]
         * EOT_EN: W1TS, cleared by the next THR write.
         */
        if (idx == TI_UART_ACREG) {
            au->regs[idx] |= (old | val) & TI_UART_ACREG_EOT;
            ti_uart_update_sd(au);
            ti_uart_acreg_write(au, old, val);
        } else if (val & TI_UART_BLR_STS_FIFO_RESET) {
            au->ir_sts_rd = au->ir_sts_num = 0;
            ti_uart_update_line(au);
        }
        break;
    case TI_UART_FREQ_SEL:
    case TI_UART_MDR3:
    case TI_UART_TIMEOUTL:
    case TI_UART_TIMEOUTH:
        ti_uart_update_baud(au);
        ti_uart_update_dma(au);
        ti_uart_update_rts(au);
        break;
    case TI_UART_TX_DMA_THRESHOLD:
        ti_uart_update_dma(au);
        break;
    case TI_UART_MDR4:
        if (val & 0x47) {
            ti_uart_log_flow(au, TI_UART_LOG_MDR4, "MDR4 synchronous, "
                             "ISO7816 and 9-bit modes (not supported on "
                             "this device, TRM 12.1.6.1.4)");
        }
        ti_uart_update_baud(au);
        break;
    case TI_UART_EFR2:
        ti_uart_efr2_write(au);
        qemu_chr_fe_accept_input(&s->chr);
        break;
    case TI_UART_TIMEGUARD:
        if (val && !au->tx_pacing) {
            ti_uart_log_flow(au, TI_UART_LOG_TIMEGUARD, "TIMEGUARD (the "
                             "transmitter has no bit timing with "
                             "tx-pacing=off)");
        }
        break;
    case TI_UART_SCCR:
        if (val != old) {
            ti_uart_log_flow(au, TI_UART_LOG_SCCR, "SCCR ISO7816 (not "
                             "supported on this device, TRM 12.1.6.1.4)");
        }
        break;
    case TI_UART_MAR:
    case TI_UART_MMR:
    case TI_UART_MBR:
        ti_uart_log_flow(au, TI_UART_LOG_MULTIDROP, "multi-drop address "
                         "match (not supported on this device, TRM "
                         "12.1.6.1.4)");
        break;
    }
    return true;
}

static uint64_t am64_uart_read(void *opaque, hwaddr addr, unsigned size)
{
    AM64Uart *au = AM64_UART(opaque);
    uint64_t val;

    if (au->ti_regs && addr < TI_UART_REGION_SIZE &&
        ti_uart_read(au, addr >> au->regshift, &val)) {
        return val;
    }
    if (addr >= (8 << au->regshift)) {
        am64_uart_log_unimp(au, false, addr, 0, size);
        return 0;
    }

    return serial_io_ops.read(&au->serial, addr >> au->regshift, 1);
}

static void am64_uart_write(void *opaque, hwaddr addr,
                            uint64_t value, unsigned size)
{
    AM64Uart *au = AM64_UART(opaque);

    if (au->ti_regs && addr < TI_UART_REGION_SIZE &&
        ti_uart_write(au, addr >> au->regshift, value)) {
        return;
    }
    if (addr >= (8 << au->regshift)) {
        am64_uart_log_unimp(au, true, addr, value, size);
        return;
    }
    value &= 255;

    serial_io_ops.write(&au->serial, addr >> au->regshift, value, 1);
}

/*
 * Registers are byte-wide and little-endian.  Offsets outside the 16550
 * window that "ti-regs" does not cover (or all of them without it) are
 * RAZ/WI and logged as LOG_UNIMP (once per offset and direction).
 */
static const MemoryRegionOps am64_uart_ops = {
    .read = am64_uart_read,
    .write = am64_uart_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.max_access_size = 8,
    .impl.max_access_size = 8,
};

static void ti_uart_regs_reset(AM64Uart *au)
{
    au->efr = 0;
    au->xon1 = au->xon2 = au->xoff1 = au->xoff2 = 0;
    au->tcr = 0x0f;
    au->tlr = 0;
    au->mcr_hi = 0;
    au->ier_hi = 0;
    au->fcr = 0;
    memset(au->regs, 0, sizeof(au->regs));
    for (int i = 0; i < ARRAY_SIZE(ti_uart_plain_regs); i++) {
        au->regs[ti_uart_plain_regs[i].idx] = ti_uart_plain_regs[i].reset;
    }
    if (au->fw_console && !au->in_soft_reset) {
        au->regs[TI_UART_MDR1] = TI_UART_MODE_16X;
    }
    memset(au->ir_wo, 0, sizeof(au->ir_wo));
    ti_uart_ir_reset(au);
    au->rx_halted = au->xoff_sent = au->tx_xoff = au->loop_held = false;
    au->xoff_pending = au->spec_pending = false;
    au->modem_pending = 0;
    au->seq_held = -1;
    au->ab_state = AB_IDLE;
    au->uasr = 0;
    au->dma_tx = au->dma_rx = false;
    au->dma_tx_cnt = au->dma_rx_cnt = 0;
    au->brk_pending = false;
    memset(au->rx_err, 0, sizeof(au->rx_err));
    au->rx_next = 0;
    if (au->timeout_timer) {
        timer_del(au->timeout_timer);
        timer_del(au->rx_timer);
        timer_del(au->dir_timer);
        timer_del(au->rts_timer);
    }
    au->dir_guard_end = 0;
    au->tx_wake = false;
    /* the request is an input: kept; acknowledged again as IDLEMODE says */
    if (au->cs_ack) {
        au->cs_ack = false;
        qemu_set_irq(au->clkstop_ack, 0);
    }
    au->rts_halt_end = 0;
    ti_uart_hook_reset(au);
    ti_uart_update_rts(au);
    ti_uart_update_sd(au);
    ti_uart_update_dma(au);
    ti_uart_irq_update(au);
    ti_uart_clkstop_eval(au);
}

static void am64_uart_realize(DeviceState *dev, Error **errp)
{
    AM64Uart *au = AM64_UART(dev);
    SerialState *s = &au->serial;

    if (au->ti_regs &&
        !object_property_set_uint(OBJECT(s), "fifo-size", TI_UART_FIFO_SIZE,
                                  errp)) {
        return;
    }
    if (!qdev_realize(DEVICE(s), NULL, errp)) {
        return;
    }

    if (au->ti_regs) {
        au->fclk16 = s->baudbase;
        s->hooks = &ti_uart_hooks;
        s->hooks_opaque = au;
        au->timeout_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                         ti_uart_timeout_cb, au);
        au->rx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL_RT,
                                    ti_uart_rx_timer, au);
        au->ir_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                    ti_uart_ir_timer, au);
        au->dir_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     ti_uart_dir_timer, au);
        au->rts_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     ti_uart_rts_timer, au);
        au->tx_bh = qemu_bh_new_guarded(ti_uart_tx_bh, au,
                                        &dev->mem_reentrancy_guard);
        qemu_init_irq_child(OBJECT(au), "core-irq", &au->core_irq,
                            ti_uart_core_irq, au, 0);
        s->irq = &au->core_irq;
        sysbus_init_irq(SYS_BUS_DEVICE(au), &au->irq);
        qdev_init_gpio_out_named(dev, au->dma_req, "dma-req", 2);
        qdev_init_gpio_out_named(dev, &au->rts_pin, "rts-n", 1);
        qdev_init_gpio_out_named(dev, &au->sd_pin, "sd", 1);
        au->rts_level = true;
        if (au->modem_full) {
            /* DTR* only where the SoC pins it out (TRM 12.1.6.1.1) */
            qdev_init_gpio_out_named(dev, &au->dtr_pin, "dtr-n", 1);
        }
        au->dtr_level = true;
        qdev_init_gpio_in_named(dev, ti_uart_clkstop_req_in, "clkstop-req",
                                1);
        qdev_init_gpio_out_named(dev, &au->clkstop_ack, "clkstop-ack", 1);
    } else {
        sysbus_init_irq(SYS_BUS_DEVICE(au), &au->serial.irq);
    }
    /*
     * Name the region after the instance's QOM child name (main-uart[8],
     * mcu-uart0, ...) so that info mtree tells the UARTs apart; they were
     * all "serial".
     */
    memory_region_init_io(&s->io, OBJECT(dev), &am64_uart_ops, au,
                          object_get_canonical_path_component(OBJECT(dev)),
                          au->ti_regs ? TI_UART_REGION_SIZE
                                      : 64 << au->regshift);
    sysbus_init_mmio(SYS_BUS_DEVICE(au), &s->io);
}

static void am64_uart_reset(DeviceState *dev)
{
    AM64Uart *au = AM64_UART(dev);

    if (au->ti_regs) {
        ti_uart_regs_reset(au);
    }
}

/*
 * The modem inputs CTS*, DSR*, DCD*, RI* as QOM bools (true = active):
 * QEMU's chardevs have none, but for a host serial port.
 */
static void am64_uart_modem_set(AM64Uart *au, bool *line, bool value)
{
    *line = value;
    if (au->ti_regs && au->tx_bh) {
        ti_uart_modem_update(au);
        ti_uart_update_line(au);
    }
}

#define AM64_UART_MODEM_PROP(name)                                          \
static bool am64_uart_get_##name(Object *obj, Error **errp)                 \
{                                                                           \
    return AM64_UART(obj)->name;                                            \
}                                                                           \
static void am64_uart_set_##name(Object *obj, bool value, Error **errp)     \
{                                                                           \
    AM64Uart *au = AM64_UART(obj);                                          \
                                                                            \
    am64_uart_modem_set(au, &au->name, value);                              \
}

AM64_UART_MODEM_PROP(cts)
AM64_UART_MODEM_PROP(dsr)
AM64_UART_MODEM_PROP(dcd)
AM64_UART_MODEM_PROP(ri)

static bool am64_uart_ti_regs_needed(void *opaque)
{
    return AM64_UART(opaque)->ti_regs;
}

static const VMStateDescription vmstate_am64_uart_ti_regs = {
    .name = "ti-am64-uart/ti-regs",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = am64_uart_ti_regs_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(efr, AM64Uart),
        VMSTATE_UINT8(xon1, AM64Uart),
        VMSTATE_UINT8(xon2, AM64Uart),
        VMSTATE_UINT8(xoff1, AM64Uart),
        VMSTATE_UINT8(xoff2, AM64Uart),
        VMSTATE_UINT8(tcr, AM64Uart),
        VMSTATE_UINT8(tlr, AM64Uart),
        VMSTATE_UINT8(mcr_hi, AM64Uart),
        VMSTATE_UINT8(ier_hi, AM64Uart),
        VMSTATE_UINT8_ARRAY(regs, AM64Uart, 64),
        VMSTATE_END_OF_LIST()
    }
};

static int am64_uart_ti_flow_post_load(void *opaque, int version_id)
{
    AM64Uart *au = AM64_UART(opaque);

    /* serial.c's post_load put back the 16550's trigger for FCR */
    au->serial.recv_fifo_itl = ti_uart_rx_trigger(au);
    return 0;
}

static const VMStateDescription vmstate_am64_uart_ti_flow = {
    .name = "ti-am64-uart/ti-flow",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = am64_uart_ti_regs_needed,
    .post_load = am64_uart_ti_flow_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(fcr, AM64Uart),
        VMSTATE_BOOL(rx_halted, AM64Uart),
        VMSTATE_BOOL(xoff_sent, AM64Uart),
        VMSTATE_BOOL(tx_xoff, AM64Uart),
        VMSTATE_TIMER_PTR(timeout_timer, AM64Uart),
        VMSTATE_END_OF_LIST()
    }
};

static int am64_uart_ti_ext_post_load(void *opaque, int version_id)
{
    AM64Uart *au = AM64_UART(opaque);
    bool tx_wake;

    /* serial.c's baudbase is the property's; MDR1/MDR3 may change it */
    ti_uart_update_baud(au);
    au->serial.thr_irq_temt = au->regs[TI_UART_SCR] & TI_UART_SCR_TX_EMPTY;
    au->serial.rbr_keep = !(au->regs[TI_UART_EFR2] &
                            TI_UART_EFR2_RHR_OVERRUN);
    if (version_id < 2) {
        au->modem_in = au->serial.msr >> 4;
    }
    if (version_id < 3 && (au->serial.fcr & TI_UART_FCR_FE)) {
        /* v2 kept one BI for the FIFO: give it to the top character */
        bool brk = au->brk_pending ||
                   (au->serial.lsr & TI_UART_LSR_BI);

        au->brk_pending = false;
        if (brk && !fifo8_is_empty(&au->serial.recv_fifo)) {
            *ti_uart_rx_err_slot(au, 0) = TI_UART_LSR_BI;
        }
    } else if (version_id < 3 && (au->serial.lsr & TI_UART_LSR_BI)) {
        au->brk_pending = true;
    }
    ti_uart_rx_err_sync(au);
    au->rx_next = 0;
    /* the scheduled end of the paced phase under way (not migrated) */
    au->serial.tx_due = timer_pending(au->serial.tx_timer) ?
                        timer_expire_time_ns(au->serial.tx_timer) : 0;
    /* the RS-485 guard band under way is not migrated: it ends at once */
    timer_del(au->dir_timer);
    au->dir_guard_end = (au->serial.lsr & TI_UART_LSR_TEMT) ? 0 : -1;
    /* nor the auto-RTS deassert delay: RTS* keeps its migrated level */
    timer_del(au->rts_timer);
    au->rts_halt_end = 0;
    qemu_set_irq(au->rts_pin, au->rts_level);
    au->dtr_level = (au->serial.mcr & TI_UART_MCR_LOOP) ||
                    !(au->serial.mcr & TI_UART_MCR_DTR);
    qemu_set_irq(au->dtr_pin, au->dtr_level);
    /*
     * The TX wake-up's last-seen event (tx_wake, v4) stays as migrated: the
     * line update here sees IrDA/CIR state (ir_pend's TX_STATUS) that the
     * ti-ir subsection loads only after this one, and would overwrite it
     * with the destination's, so the next update saw a new edge and set
     * SSR[1] though nothing changed. A v1-v3 stream takes the event as it
     * stands now (UART mode), so no edge comes from the load either.
     */
    tx_wake = version_id >= 4 ? au->tx_wake : ti_uart_tx_wake_cond(au);
    au->tx_wake = tx_wake;
    ti_uart_update_line(au);
    au->tx_wake = tx_wake;
    return 0;
}

static const VMStateDescription vmstate_am64_uart_ti_ext = {
    .name = "ti-am64-uart/ti-ext",
    .version_id = 4,
    .minimum_version_id = 1,
    .needed = am64_uart_ti_regs_needed,
    .post_load = am64_uart_ti_ext_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(core_level, AM64Uart),
        VMSTATE_BOOL(xoff_pending, AM64Uart),
        VMSTATE_BOOL(spec_pending, AM64Uart),
        VMSTATE_UINT8(modem_pending, AM64Uart),
        VMSTATE_INT16(seq_held, AM64Uart),
        VMSTATE_UINT8(ab_state, AM64Uart),
        VMSTATE_UINT8(uasr, AM64Uart),
        VMSTATE_UINT8_ARRAY(ir_wo, AM64Uart, 4),
        VMSTATE_BOOL(dma_tx, AM64Uart),
        VMSTATE_BOOL(dma_rx, AM64Uart),
        VMSTATE_UINT8(dma_tx_cnt, AM64Uart),
        VMSTATE_UINT8(dma_rx_cnt, AM64Uart),
        VMSTATE_BOOL(rts_level, AM64Uart),
        VMSTATE_BOOL(dsr_active, AM64Uart),
        VMSTATE_BOOL(brk_pending, AM64Uart),
        VMSTATE_BOOL(cts, AM64Uart),
        VMSTATE_BOOL_V(dsr, AM64Uart, 2),
        VMSTATE_BOOL_V(dcd, AM64Uart, 2),
        VMSTATE_BOOL_V(ri, AM64Uart, 2),
        VMSTATE_UINT8_V(modem_in, AM64Uart, 2),
        VMSTATE_UINT8_V(serial.tsr, AM64Uart, 2),
        VMSTATE_UINT8_V(serial.tx_phase, AM64Uart, 2),
        VMSTATE_TIMER_PTR_V(serial.tx_timer, AM64Uart, 2),
        VMSTATE_UINT8_ARRAY_V(rx_err, AM64Uart, 64, 3),
        VMSTATE_BOOL_V(tx_wake, AM64Uart, 4),
        VMSTATE_END_OF_LIST()
    }
};

/* The IR state, when it is not the reset state (a UART-mode stream) */
static bool am64_uart_ti_ir_needed(void *opaque)
{
    AM64Uart *au = AM64_UART(opaque);

    return au->ti_regs &&
           (ti_uart_ir_mode(au) || au->ir_sts_num || au->ir_pend ||
            au->ir_tx_halt || au->ir_rx_halt || au->ir_tx_tags ||
            au->ir_rx_tags || (au->regs[TI_UART_MDR2] &
                               TI_UART_MDR2_IRTX_UNDERRUN));
}

static const VMStateDescription vmstate_am64_uart_ti_ir = {
    .name = "ti-am64-uart/ti-ir",
    .version_id = 2,
    .minimum_version_id = 1,
    .needed = am64_uart_ti_ir_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(ir_timer, AM64Uart),
        VMSTATE_UINT64(ir_tx_tags, AM64Uart),
        VMSTATE_UINT64(ir_rx_tags, AM64Uart),
        VMSTATE_UINT16(ir_tx_cnt, AM64Uart),
        VMSTATE_UINT16(ir_rx_cnt, AM64Uart),
        VMSTATE_UINT16_ARRAY(ir_sts, AM64Uart, 8),
        VMSTATE_UINT8(ir_sts_rd, AM64Uart),
        VMSTATE_UINT8(ir_sts_num, AM64Uart),
        VMSTATE_UINT8(ir_rx_flags, AM64Uart),
        VMSTATE_UINT8(ir_tsr, AM64Uart),
        VMSTATE_UINT8(ir_pend, AM64Uart),
        VMSTATE_BOOL(ir_tx_busy, AM64Uart),
        VMSTATE_BOOL(ir_tx_open, AM64Uart),
        VMSTATE_BOOL(ir_tx_last, AM64Uart),
        VMSTATE_BOOL(ir_tx_halt, AM64Uart),
        VMSTATE_BOOL(ir_sct_go, AM64Uart),
        VMSTATE_BOOL(ir_abort, AM64Uart),
        VMSTATE_BOOL(ir_sip, AM64Uart),
        VMSTATE_BOOL(ir_rx_open, AM64Uart),
        VMSTATE_BOOL(ir_rx_drop, AM64Uart),
        VMSTATE_BOOL(ir_rx_halt, AM64Uart),
        VMSTATE_BOOL(ir_lsr_last_ack, AM64Uart),
        VMSTATE_BOOL_V(cir_rx_on, AM64Uart, 2),
        VMSTATE_BOOL_V(cir_lsr_stop, AM64Uart, 2),
        VMSTATE_UINT8_V(cir_acc, AM64Uart, 2),
        VMSTATE_UINT8_V(cir_nbits, AM64Uart, 2),
        VMSTATE_UINT8_V(cir_zeros, AM64Uart, 2),
        VMSTATE_END_OF_LIST()
    }
};

static int am64_uart_post_load(void *opaque, int version_id)
{
    AM64Uart *au = AM64_UART(opaque);

    /*
     * After the subsections: the DMA lines' levels follow from dma_tx and
     * dma_rx (ti-ext), SCR (ti-regs) and FCR (ti-flow), so they are not
     * migrated; set without signalling, the far end has its own state.
     */
    if (au->ti_regs) {
        au->dma_level = ti_uart_dma_levels(au);
    }
    /*
     * A held loopback character (loop_held, not migrated): ask the
     * transmitter again. Here, after every subsection, not in ti-flow's
     * post_load: an in-process loadvm reads the snapshot through the block
     * layer, whose buffer refills run pending bottom halves, so a tx_bh
     * scheduled between ti-flow and ti-ext could run on the reset values of
     * tsr, tx_phase and core_level, which ti-ext then overwrites, leaving a
     * THR interrupt pending with its line low.
     */
    if (au->tx_bh) {
        qemu_bh_schedule(au->tx_bh);
    }
    return 0;
}

static const VMStateDescription vmstate_am64_uart_clkstop = {
    .name = "ti-am64-uart/clkstop",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = am64_uart_ti_regs_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(cs_req, AM64Uart),
        VMSTATE_BOOL(cs_ack, AM64Uart),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_am64_uart = {
    .name = "ti-am64-uart",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = am64_uart_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(serial, AM64Uart, 0, vmstate_serial, SerialState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_am64_uart_ti_regs,
        &vmstate_am64_uart_ti_flow,
        &vmstate_am64_uart_ti_ext,
        &vmstate_am64_uart_ti_ir,
        &vmstate_am64_uart_clkstop,
        NULL
    }
};

static void am64_uart_instance_init(Object *o)
{
    AM64Uart *au = AM64_UART(o);

    object_initialize_child(o, "serial", &au->serial, TYPE_SERIAL);

    qdev_alias_all_properties(DEVICE(&au->serial), o);
    au->seq_held = -1;
}

static const Property am64_uart_properties[] = {
    /* AM64x has adjacent 16550 registers four bytes apart. */
    DEFINE_PROP_UINT8("regshift", AM64Uart, regshift, 2),
    /* TI's register bank and 64-byte FIFOs (J784S4); off for the AM64x */
    DEFINE_PROP_BOOL("ti-regs", AM64Uart, ti_regs, false),
    /* Reset as TI's firmware leaves the console (a -kernel boot) */
    DEFINE_PROP_BOOL("fw-console", AM64Uart, fw_console, false),
    /*
     * With ti-regs: a character takes its time on the line (TX_SR_E,
     * TIMEGUARD); off: the transmitter sends at once
     */
    DEFINE_PROP_BOOL("tx-pacing", AM64Uart, tx_pacing, true),
    /*
     * With ti-regs: the far end sends at the line speed and doesn't wait,
     * so the receiver can overrun; off: the chardev waits for the receiver
     */
    DEFINE_PROP_BOOL("rx-overrun", AM64Uart, rx_overrun, false),
    /*
     * The extended modem signals DSR*, DCD*, RI* (inputs) and DTR* (the
     * "dtr-n" output); off on the instances that have CTS* and RTS* only
     */
    DEFINE_PROP_BOOL("modem-full", AM64Uart, modem_full, true),
};

static void am64_uart_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    device_class_set_props(dc, am64_uart_properties);
    dc->realize = am64_uart_realize;
    dc->vmsd = &vmstate_am64_uart;
    device_class_set_legacy_reset(dc, am64_uart_reset);
    object_class_property_add_bool(oc, "cts", am64_uart_get_cts,
                                   am64_uart_set_cts);
    object_class_property_set_description(oc, "cts",
        "CTS* input active (MSR[4], auto-CTS, the CTS interrupt); the "
        "chardev has none, inactive unless set true");
    object_class_property_add_bool(oc, "dsr", am64_uart_get_dsr,
                                   am64_uart_set_dsr);
    object_class_property_set_description(oc, "dsr",
        "DSR* input active (MSR[5]); inactive unless set true");
    object_class_property_add_bool(oc, "dcd", am64_uart_get_dcd,
                                   am64_uart_set_dcd);
    object_class_property_set_description(oc, "dcd",
        "DCD* input active (MSR[7]); inactive unless set true");
    object_class_property_add_bool(oc, "ri", am64_uart_get_ri,
                                   am64_uart_set_ri);
    object_class_property_set_description(oc, "ri",
        "RI* input active (MSR[6]); inactive unless set true");
}

static const TypeInfo types[] = {
    {
        .name = TYPE_AM64_UART,
        .parent = TYPE_SYS_BUS_DEVICE,
        .class_init = am64_uart_class_init,
        .instance_init = am64_uart_instance_init,
        .instance_size = sizeof(AM64Uart),
    },
};

DEFINE_TYPES(types)
