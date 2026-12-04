/*
 * QTests for the J784S4 UARTs' registers: reset values and access
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every register view of TI's workbook J784S4_Registers_Public_20250808
 * sheet 243_UART0 (one list for the twelve instances), read in the access
 * mode that shows it (TRM SPRUJ52E Table 12-81: operational mode, LCR[7]
 * configuration mode A, LCR = 0xBF mode B, the TCR_TLR submode), on all
 * twelve UARTs: the sheet's reset value. Then per register group the
 * access the sheet gives: R/W bits stored, R bits not written, W1TS bits
 * self-clearing, W1TC, write-only registers, the registers hidden in
 * configuration modes, and the bits that need EFR[4] (ENHANCED_EN).
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

static const uint64_t bases[12] = {
    0x02800000, 0x02810000, 0x02820000, 0x02830000, 0x02840000, 0x02850000,
    0x02860000, 0x02870000, 0x02880000, 0x02890000,
    0x40a00000, 0x42300000,                 /* MCU_UART0, WKUP_UART0 */
};

enum {
    RHR = 0x00, DLL = 0x00, IER = 0x04, DLH = 0x04, IIR = 0x08, FCR = 0x08,
    EFR = 0x08, LCR = 0x0c, MCR = 0x10, XON1 = 0x10, LSR = 0x14,
    XON2 = 0x14, MSR = 0x18, TCR = 0x18, XOFF1 = 0x18, SPR = 0x1c,
    TLR = 0x1c, XOFF2 = 0x1c, MDR1 = 0x20, MDR2 = 0x24, SFLSR = 0x28,
    TXFLL = 0x28, RESUME = 0x2c, TXFLH = 0x2c, SFREGL = 0x30, RXFLL = 0x30,
    SFREGH = 0x34, RXFLH = 0x34, BLR = 0x38, UASR = 0x38, ACREG = 0x3c,
    SCR = 0x40, SSR = 0x44, EBLR = 0x48, MVR = 0x50, SYSC = 0x54,
    SYSS = 0x58, WER = 0x5c, CFPS = 0x60, RXFIFO_LVL = 0x64,
    TXFIFO_LVL = 0x68, IER2 = 0x6c, ISR2 = 0x70, FREQ_SEL = 0x74,
    ABAUD_1ST_CHAR = 0x78, BAUD_2ND_CHAR = 0x7c, MDR3 = 0x80,
    TX_DMA_THRESHOLD = 0x84, MDR4 = 0x88, EFR2 = 0x8c, ECR = 0x90,
    TIMEGUARD = 0x94, TIMEOUTL = 0x98, TIMEOUTH = 0x9c, SCCR = 0xa0,
    ERHR = 0xa4, ETHR = 0xa4, MAR = 0xa8, MMR = 0xac, MBR = 0xb0,
};

#define LCR_CONF_A  0x80
#define LCR_CONF_B  0xbf

static uint32_t rd(QTestState *qts, uint64_t b, unsigned off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, unsigned off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

/* Operational mode, reset values of sheet 243_UART0 */
static const struct {
    unsigned off;
    uint32_t reset;
    const char *name;
} op_regs[] = {
    { IER, 0x00, "IER_UART" }, { IIR, 0x01, "IIR_UART" },
    { LCR, 0x00, "LCR" }, { MCR, 0x00, "MCR" }, { LSR, 0x60, "LSR_UART" },
    { SPR, 0x00, "SPR" }, { MDR1, 0x07, "MDR1" }, { MDR2, 0x00, "MDR2" },
    { SFLSR, 0x00, "SFLSR" }, { RESUME, 0x00, "RESUME" },
    { SFREGL, 0x00, "SFREGL" }, { SFREGH, 0x00, "SFREGH" },
    { BLR, 0x40, "BLR" }, { ACREG, 0x00, "ACREG" }, { SCR, 0x00, "SCR" },
    { SSR, 0x04, "SSR" }, { EBLR, 0x00, "EBLR" },
    { MVR, 0x47424e03, "MVR" }, { SYSC, 0x00, "SYSC" },
    { SYSS, 0x01, "SYSS (RESETDONE once out of reset)" },
    { WER, 0xff, "WER" }, { CFPS, 0x69, "CFPS" },
    { RXFIFO_LVL, 0x00, "RXFIFO_LVL" }, { TXFIFO_LVL, 0x00, "TXFIFO_LVL" },
    { IER2, 0x00, "IER2" }, { ISR2, 0x03, "ISR2" },
    { FREQ_SEL, 0x1a, "FREQ_SEL" }, { ABAUD_1ST_CHAR, 0, "ABAUD_1ST_CHAR" },
    { BAUD_2ND_CHAR, 0, "BAUD_2ND_CHAR" }, { MDR3, 0x00, "MDR3" },
    { TX_DMA_THRESHOLD, 0x00, "TX_DMA_THRESHOLD" }, { MDR4, 0x00, "MDR4" },
    { EFR2, 0x00, "EFR2" }, { ECR, 0x18, "ECR" },
    { TIMEGUARD, 0x00, "TIMEGUARD" }, { TIMEOUTL, 0x00, "TIMEOUTL" },
    { TIMEOUTH, 0x00, "TIMEOUTH" }, { SCCR, 0x07, "SCCR" },
    { ERHR, 0x00, "ERHR" }, { MAR, 0x00, "MAR" }, { MMR, 0x00, "MMR" },
    { MBR, 0x00, "MBR" },
};

/* Every view of the sheet at reset, on all twelve UARTs */
static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int u = 0; u < 12; u++) {
        uint64_t b = bases[u];

        for (int i = 0; i < ARRAY_SIZE(op_regs); i++) {
            uint32_t v = rd(qts, b, op_regs[i].off);

            if (v != op_regs[i].reset) {
                g_test_message("UART %d %s: %#x, sheet %#x", u,
                               op_regs[i].name, v, op_regs[i].reset);
            }
            g_assert_cmphex(v, ==, op_regs[i].reset);
        }
        /*
         * MSR: sheet reset 0h (the four inputs inactive, no change); the
         * EVM drives CTS* active on main_uart8 and mcu_uart0 (board-cts)
         */
        g_assert_cmphex(rd(qts, b, MSR), ==, u == 8 || u == 10 ? 0x10 : 0);
        /* Configuration mode A: DLL, DLH 0; UASR 0; ACREG/EBLR hidden */
        wr(qts, b, LCR, LCR_CONF_A);
        g_assert_cmphex(rd(qts, b, DLL), ==, 0);
        g_assert_cmphex(rd(qts, b, DLH), ==, 0);
        g_assert_cmphex(rd(qts, b, UASR), ==, 0);
        g_assert_cmphex(rd(qts, b, IIR), ==, 0x01);
        g_assert_cmphex(rd(qts, b, MCR), ==, 0);
        g_assert_cmphex(rd(qts, b, LSR), ==, 0x60);
        /* Configuration mode B: EFR, XON1/2, XOFF1/2 */
        wr(qts, b, LCR, LCR_CONF_B);
        g_assert_cmphex(rd(qts, b, EFR), ==, 0);
        g_assert_cmphex(rd(qts, b, XON1), ==, 0);
        g_assert_cmphex(rd(qts, b, XON2), ==, 0);
        g_assert_cmphex(rd(qts, b, XOFF1), ==, 0);
        g_assert_cmphex(rd(qts, b, XOFF2), ==, 0);
        /* TCR_TLR submode: TCR 0Fh, TLR 0 */
        wr(qts, b, EFR, 0x10);
        wr(qts, b, LCR, 0);
        wr(qts, b, MCR, 0x40);
        g_assert_cmphex(rd(qts, b, TCR), ==, 0x0f);
        g_assert_cmphex(rd(qts, b, TLR), ==, 0);
    }
    qtest_quit(qts);
}

/* R/W registers from 0x20: the stored bits are the sheet's R/W fields */
static const struct {
    unsigned off;
    uint8_t mask;
} rw_regs[] = {
    { MDR1, 0xff }, { MDR2, 0xfe }, { EBLR, 0xff }, { WER, 0xff },
    { CFPS, 0xff }, { FREQ_SEL, 0xff }, { TX_DMA_THRESHOLD, 0x3f },
    { MDR4, 0x7f }, { TIMEGUARD, 0xff }, { TIMEOUTL, 0xff },
    { TIMEOUTH, 0xff }, { SCCR, 0xc7 }, { MAR, 0xff }, { MMR, 0xff },
    { MBR, 0xff }, { SPR, 0xff }, { MDR3, 0x1f },
};

static void test_access(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = bases[2];          /* main_uart2, not the console */

    for (int i = 0; i < ARRAY_SIZE(rw_regs); i++) {
        wr(qts, b, rw_regs[i].off, 0xffffffff);
        g_assert_cmphex(rd(qts, b, rw_regs[i].off), ==, rw_regs[i].mask);
        wr(qts, b, rw_regs[i].off, 0);
        g_assert_cmphex(rd(qts, b, rw_regs[i].off), ==, 0);
    }
    wr(qts, b, MDR1, 7);
    /* LSR is read-only */
    wr(qts, b, LSR, 0);
    g_assert_cmphex(rd(qts, b, LSR), ==, 0x60);
    /* Read-only: MVR, SYSS, the FIFO levels, the IrDA status FIFO */
    wr(qts, b, MVR, 0);
    g_assert_cmphex(rd(qts, b, MVR), ==, 0x47424e03);
    wr(qts, b, SYSS, 0);
    g_assert_cmphex(rd(qts, b, SYSS), ==, 1);
    wr(qts, b, RXFIFO_LVL, 5);
    g_assert_cmphex(rd(qts, b, RXFIFO_LVL), ==, 0);
    wr(qts, b, ABAUD_1ST_CHAR, 0xff);
    g_assert_cmphex(rd(qts, b, ABAUD_1ST_CHAR), ==, 0);
    /* TXFLL/TXFLH/RXFLL/RXFLH are write-only: SFLSR... still read 0 */
    wr(qts, b, TXFLL, 0x12);
    wr(qts, b, TXFLH, 0x1f);
    wr(qts, b, RXFLL, 0x34);
    wr(qts, b, RXFLH, 0x0f);
    g_assert_cmphex(rd(qts, b, SFLSR), ==, 0);
    g_assert_cmphex(rd(qts, b, RESUME), ==, 0);
    g_assert_cmphex(rd(qts, b, SFREGL), ==, 0);
    g_assert_cmphex(rd(qts, b, SFREGH), ==, 0);
    /* SCR R/W; SSR: only DMA_COUNTER_RST [2] is R/W */
    wr(qts, b, SCR, 0xff);
    g_assert_cmphex(rd(qts, b, SCR), ==, 0xff);
    wr(qts, b, SCR, 0);
    wr(qts, b, SSR, 0xff);
    g_assert_cmphex(rd(qts, b, SSR), ==, 0x04);
    wr(qts, b, SSR, 0);
    g_assert_cmphex(rd(qts, b, SSR), ==, 0);
    /* BLR: [7] W1TS self-clearing, [6] R/W */
    wr(qts, b, BLR, 0xff);
    g_assert_cmphex(rd(qts, b, BLR), ==, 0x40);
    wr(qts, b, BLR, 0);
    g_assert_cmphex(rd(qts, b, BLR), ==, 0);
    /* ACREG: [3:2] self-clearing, [0] EOT W1TS until a THR write */
    wr(qts, b, ACREG, 0xff);
    g_assert_cmphex(rd(qts, b, ACREG), ==, 0xf3);
    wr(qts, b, ACREG, 0xf2);        /* writing 0 leaves EOT set */
    g_assert_cmphex(rd(qts, b, ACREG), ==, 0xf3);
    wr(qts, b, RHR, 'x');
    g_assert_cmphex(rd(qts, b, ACREG), ==, 0xf2);
    wr(qts, b, ACREG, 0);
    /* Hidden in configuration modes: BLR (UASR there), ACREG, EBLR */
    wr(qts, b, EBLR, 0x5a);
    wr(qts, b, LCR, LCR_CONF_A);
    g_assert_cmphex(rd(qts, b, EBLR), ==, 0);
    g_assert_cmphex(rd(qts, b, BLR), ==, 0);    /* UASR */
    wr(qts, b, EBLR, 0x11);
    wr(qts, b, ACREG, 0x80);
    wr(qts, b, LCR, 0);
    g_assert_cmphex(rd(qts, b, EBLR), ==, 0x5a);
    g_assert_cmphex(rd(qts, b, ACREG), ==, 0);
    /* SYSC: [4:2,0] R/W, [1] SOFTRESET reads 0 */
    wr(qts, b, SYSC, 0x1d);
    g_assert_cmphex(rd(qts, b, SYSC), ==, 0x1d);
    wr(qts, b, SYSC, 0);
    /* IER2 [2:0]; ISR2 W1TC */
    wr(qts, b, IER2, 0xff);
    g_assert_cmphex(rd(qts, b, IER2), ==, 0x07);
    wr(qts, b, IER2, 0);
    wr(qts, b, ISR2, 0x01);
    g_assert_cmphex(rd(qts, b, ISR2), ==, 0x02);
    wr(qts, b, ISR2, 0xfe);
    g_assert_cmphex(rd(qts, b, ISR2), ==, 0x00);
    /* EFR2 R/W (no ISO7816/multi-drop function: logged) */
    wr(qts, b, EFR2, 0x43);
    g_assert_cmphex(rd(qts, b, EFR2), ==, 0x43);
    wr(qts, b, EFR2, 0);
    /* ECR: [4:3] R/W; [5,2:0] W only */
    wr(qts, b, ECR, 0xff);
    g_assert_cmphex(rd(qts, b, ECR), ==, 0x18);
    wr(qts, b, ECR, 0x00);
    g_assert_cmphex(rd(qts, b, ECR), ==, 0x00);
    wr(qts, b, ECR, 0x18);
    /* The rest of the 512-byte region: reserved, RAZ/WI */
    wr(qts, b, 0x1fc, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x1fc), ==, 0);
    g_assert_cmphex(rd(qts, b, 0x0b4), ==, 0);
    qtest_quit(qts);
}

/*
 * EFR[4] ENHANCED_EN: makes IER bits 4-7, FCR bits 4-5 and MCR bits 5-7
 * writable; MCR[7] is reserved in the sheet (fields 6:0).
 */
static void test_enhanced_en(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = bases[2];

    wr(qts, b, IER, 0xff);
    g_assert_cmphex(rd(qts, b, IER), ==, 0x0f);
    wr(qts, b, MCR, 0xff);
    g_assert_cmphex(rd(qts, b, MCR), ==, 0x1f);
    wr(qts, b, LCR, LCR_CONF_B);
    wr(qts, b, EFR, 0x10);
    wr(qts, b, LCR, 0);
    wr(qts, b, IER, 0xff);
    g_assert_cmphex(rd(qts, b, IER), ==, 0xff);
    wr(qts, b, MCR, 0xff);
    g_assert_cmphex(rd(qts, b, MCR), ==, 0x7f);
    wr(qts, b, IER, 0);
    wr(qts, b, MCR, 0);
    /* EFR, XON/XOFF only in mode B; in mode A 0x10 is MCR */
    wr(qts, b, LCR, LCR_CONF_B);
    wr(qts, b, XON1, 0x11);
    wr(qts, b, XON2, 0x22);
    wr(qts, b, XOFF1, 0x33);
    wr(qts, b, XOFF2, 0x44);
    wr(qts, b, LCR, LCR_CONF_A);
    g_assert_cmphex(rd(qts, b, MCR), ==, 0);
    g_assert_cmphex(rd(qts, b, LSR), ==, 0x60);
    wr(qts, b, LCR, LCR_CONF_B);
    g_assert_cmphex(rd(qts, b, XON1), ==, 0x11);
    g_assert_cmphex(rd(qts, b, XON2), ==, 0x22);
    g_assert_cmphex(rd(qts, b, XOFF1), ==, 0x33);
    g_assert_cmphex(rd(qts, b, XOFF2), ==, 0x44);
    g_assert_cmphex(rd(qts, b, EFR), ==, 0x10);
    qtest_quit(qts);
}

/* SYSC.SOFTRESET: "functionally equivalent to hardware reset" */
static void test_softreset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = bases[2];

    wr(qts, b, LCR, LCR_CONF_A);
    wr(qts, b, DLL, 26);
    wr(qts, b, LCR, LCR_CONF_B);
    wr(qts, b, EFR, 0xd0);
    wr(qts, b, XON1, 0x11);
    wr(qts, b, LCR, 0x03);
    wr(qts, b, MDR1, 0);
    wr(qts, b, SCR, 0xc8);
    wr(qts, b, WER, 0x7f);
    wr(qts, b, ECR, 0);
    wr(qts, b, ISR2, 3);
    wr(qts, b, SPR, 0x5a);
    wr(qts, b, FCR, 0x01);
    g_assert_cmphex(rd(qts, b, IIR) & 0xc0, ==, 0xc0);

    wr(qts, b, SYSC, 0x02);
    g_assert_cmphex(rd(qts, b, SYSC), ==, 0);
    g_assert_cmphex(rd(qts, b, SYSS), ==, 1);
    g_assert_cmphex(rd(qts, b, LCR), ==, 0);
    g_assert_cmphex(rd(qts, b, MDR1), ==, 7);
    g_assert_cmphex(rd(qts, b, SCR), ==, 0);
    g_assert_cmphex(rd(qts, b, WER), ==, 0xff);
    g_assert_cmphex(rd(qts, b, ECR), ==, 0x18);
    g_assert_cmphex(rd(qts, b, ISR2), ==, 3);
    g_assert_cmphex(rd(qts, b, SPR), ==, 0);
    g_assert_cmphex(rd(qts, b, IIR), ==, 0x01);
    g_assert_cmphex(rd(qts, b, MCR), ==, 0);
    wr(qts, b, LCR, LCR_CONF_B);
    g_assert_cmphex(rd(qts, b, EFR), ==, 0);
    g_assert_cmphex(rd(qts, b, XON1), ==, 0);
    g_assert_cmphex(rd(qts, b, DLL), ==, 0);
    qtest_quit(qts);
}

/*
 * WER[7] EVENT_7_TX_WAKEUP_EN (TRM SPRUJ52E 12.1.6.3.5.1.2): with the
 * wake-up interrupt on (SCR[4]), an enabled THR interrupt that occurs, or
 * a TX DMA request that occurs, sets SSR[1] RX_CTS_DSR_WAKE_UP_STS, which
 * only SCR[4] = 0 clears; WER[7] = 0 masks the TX events. On every UART.
 * The model's reading (rising edges only): HW-VERIFY in ti-am64-uart.c.
 */
static void wer_tx_wakeup_one(QTestState *qts, uint64_t b)
{
    wr(qts, b, LCR, LCR_CONF_A);
    wr(qts, b, DLL, 26);
    wr(qts, b, LCR, 0x03);
    wr(qts, b, MDR1, 0);
    g_assert_cmphex(rd(qts, b, WER), ==, 0xff);

    /* WER[7] = 1: the THR interrupt enabled with THR empty wakes */
    wr(qts, b, SCR, 0x10);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
    wr(qts, b, IER, 0x02);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 2);
    wr(qts, b, IER, 0x00);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 2);    /* latched */
    wr(qts, b, SCR, 0x00);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);    /* SCR[4] = 0 clears */

    /* WER[7] = 0: the same THR interrupt does not wake */
    wr(qts, b, WER, 0x7f);
    wr(qts, b, SCR, 0x10);
    wr(qts, b, IER, 0x02);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
    g_assert_cmphex(rd(qts, b, IIR) & 0x3f, ==, 0x02);  /* THR, read clears */
    wr(qts, b, RHR, 0x55);                              /* THR */
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);

    /* WER[7] = 1 again: the next THR interrupt that occurs wakes */
    wr(qts, b, WER, 0xff);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);    /* already pending */
    g_assert_cmphex(rd(qts, b, IIR) & 0x3f, ==, 0x02);
    wr(qts, b, RHR, 0x55);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 2);
    wr(qts, b, IER, 0x00);
    wr(qts, b, SCR, 0x00);

    /* TX DMA (SCR[2:1] = 3, REQ[0] TX): the request occurring wakes */
    wr(qts, b, SCR, 0x07);
    wr(qts, b, SCR, 0x17);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);    /* already asserted */
    wr(qts, b, RHR, 0x55);                          /* request taken */
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 2);    /* and asserted again */
    wr(qts, b, SCR, 0x07);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
    wr(qts, b, WER, 0x7f);
    wr(qts, b, SCR, 0x17);
    wr(qts, b, RHR, 0x55);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);    /* masked */
    wr(qts, b, SCR, 0x00);
    wr(qts, b, WER, 0xff);
}

static void test_wer_tx_wakeup(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (unsigned i = 0; i < ARRAY_SIZE(bases); i++) {
        wer_tx_wakeup_one(qts, bases[i]);
    }
    qtest_quit(qts);

    /* the wake-up interrupt drives the UART's line with IER = 0 */
    qts = qtest_init(MACHINE_ARGS);
    qtest_irq_intercept_out_named(qts, "/machine/soc/main-uart[2]",
                                  "sysbus-irq");
    wr(qts, bases[2], LCR, LCR_CONF_A);
    wr(qts, bases[2], DLL, 26);
    wr(qts, bases[2], LCR, 0x03);
    wr(qts, bases[2], MDR1, 0);
    /*
     * The TX DMA request asserts first (SCR[4] = 0): enabling the wake-up
     * with the request already asserted is no event (the edge reading of
     * the HW-VERIFY line in ti-am64-uart.c), so the line stays low.
     */
    wr(qts, bases[2], SCR, 0x07);
    wr(qts, bases[2], SCR, 0x17);
    g_assert_cmphex(rd(qts, bases[2], SSR) & 2, ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, bases[2], RHR, 0x55);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(rd(qts, bases[2], SSR) & 2, ==, 2);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, bases[2], IIR) & 0x3f, ==, 0x01);  /* not in IIR */
    wr(qts, bases[2], SCR, 0x07);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * WER[7] TX wake-up, the two cases left (TRM SPRUJ52E 12.1.6.3.5.1.2):
 * the THR interrupt is no wake-up event while the TX DMA request is
 * enabled ("omitted if TX DMA request is enabled"), and in IrDA and CIR
 * modes TX_STATUS_IT, enabled and occurring, is one. Here in CIR mode
 * (MDR1 = 6), IER_CIR[5] alone, so the THR interrupt plays no part.
 */
static void test_wer_tx_wakeup_dma_ir(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = bases[2];

    wr(qts, b, LCR, LCR_CONF_A);
    wr(qts, b, DLL, 26);
    wr(qts, b, LCR, 0x03);
    wr(qts, b, MDR1, 0);

    /* TX DMA on (SCR[2:1] = 3) and its request asserted: no edge */
    wr(qts, b, SCR, 0x07);
    wr(qts, b, SCR, 0x17);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
    /* the THR interrupt enabled with THR empty: omitted, no wake-up */
    wr(qts, b, IER, 0x02);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
    wr(qts, b, IER, 0x00);
    wr(qts, b, SCR, 0x00);

    /* CIR: MDR1 = 7, the divisor, FIFOs on, then MDR1 = 6 */
    wr(qts, b, MDR1, 7);
    wr(qts, b, LCR, LCR_CONF_A);
    wr(qts, b, DLL, 26);
    wr(qts, b, DLH, 0);
    wr(qts, b, LCR, 0x03);
    wr(qts, b, FCR, 0x07);
    wr(qts, b, MDR1, 6);
    wr(qts, b, SCR, 0x10);
    wr(qts, b, IER, 0x20);                          /* TX_STATUS_IT only */
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
    wr(qts, b, RHR, 0x55);                          /* THR: a frame */
    qtest_clock_step(qts, 100 * 1000 * 1000);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 2);    /* TX status woke */
    g_assert_cmphex(rd(qts, b, IIR), ==, 0x20);     /* read clears */
    wr(qts, b, SCR, 0x00);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);

    /* WER[7] = 0: the next frame's TX status does not wake */
    wr(qts, b, WER, 0x7f);
    wr(qts, b, SCR, 0x10);
    wr(qts, b, RHR, 0x55);
    qtest_clock_step(qts, 100 * 1000 * 1000);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
    g_assert_cmphex(rd(qts, b, IIR), ==, 0x20);     /* it did occur */

    /* WER[7] = 1 again: the one after does */
    wr(qts, b, WER, 0xff);
    wr(qts, b, RHR, 0x55);
    qtest_clock_step(qts, 100 * 1000 * 1000);
    g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 2);
    qtest_quit(qts);
}

/*
 * WER[7] TX wake-up by the TX DMA request (TRM SPRUJ52E 12.1.6.3.5.1.2):
 * the request occurring is the event, seen here as a real rising edge
 * of the instance's "dma-req" 0 after a low phase. FIFO on, DMA mode 3
 * (REQ[0] TX), MDR3[2] with TX_DMA_THRESHOLD 4: the request is up only
 * while the TX FIFO holds fewer than 4 bytes (12.1.6.3.6.4.2). Eight
 * bytes with the transmitter held (ECR[4] = 0) take it down, which is
 * no wake-up; the transmitter draining the FIFO raises it again, which
 * is one with WER[7] = 1 and none with WER[7] = 0.
 */
static void test_wer_tx_wakeup_dma_edge(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = bases[2];

    qtest_irq_intercept_out_named(qts, "/machine/soc/main-uart[2]",
                                  "dma-req");
    wr(qts, b, LCR, LCR_CONF_A);
    wr(qts, b, DLL, 26);
    wr(qts, b, LCR, 0x03);
    wr(qts, b, MDR1, 0);
    wr(qts, b, FCR, 0x01);                          /* FIFO on, TX trig 8 */
    wr(qts, b, MDR3, 0x04);
    wr(qts, b, TX_DMA_THRESHOLD, 4);
    g_assert_cmphex(rd(qts, b, WER), ==, 0xff);

    for (unsigned pass = 0; pass < 2; pass++) {
        unsigned raises;

        wr(qts, b, SCR, 0x07);                      /* request up: empty */
        g_assert_true(qtest_get_irq(qts, 0));
        wr(qts, b, SCR, 0x17);
        g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);    /* already up */
        wr(qts, b, ECR, 0x08);                      /* transmitter held */
        for (unsigned i = 0; i < 8; i++) {
            wr(qts, b, RHR, 0x30 + i);
        }
        g_assert_cmpuint(rd(qts, b, TXFIFO_LVL), ==, 8);
        g_assert_false(qtest_get_irq(qts, 0));      /* 8 >= 4: down */
        g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);    /* falling: none */
        raises = qtest_get_irq_raises(qts, 0);
        wr(qts, b, ECR, 0x18);                      /* drains: below 4 */
        qtest_clock_step(qts, 10 * 1000 * 1000);
        g_assert_true(qtest_get_irq(qts, 0));
        g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, raises + 1);
        /* pass 0: WER[7] = 1, the edge woke; pass 1: WER[7] = 0, masked */
        g_assert_cmphex(rd(qts, b, SSR) & 2, ==, pass ? 0 : 2);
        wr(qts, b, SCR, 0x00);
        g_assert_cmphex(rd(qts, b, SSR) & 2, ==, 0);
        wr(qts, b, WER, 0x7f);
    }
    qtest_quit(qts);
}

/*
 * A -kernel boot skips TI's firmware: the console UART (serial_hd(0),
 * main_uart8 on the EVM) comes out of reset as TF-A/U-Boot leave it (16x
 * mode, 8N1, 115200 baud from 48 MHz: divisor 26), the others as the
 * sheet says. Under qtest no CPU runs the image.
 */
static void test_fw_console(void)
{
    g_autofree char *img = NULL;
    QTestState *qts;
    int fd = g_file_open_tmp("j784s4-uart-XXXXXX", &img, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, "\0\0\0\0\0\0\0\0", 8), ==, 8);
    close(fd);
    qts = qtest_initf(MACHINE_ARGS ",bare-kernel=on -kernel %s", img);
    g_assert_cmphex(rd(qts, bases[8], MDR1), ==, 0);
    g_assert_cmphex(rd(qts, bases[8], LCR), ==, 0x03);
    g_assert_cmphex(rd(qts, bases[8], MCR), ==, 0x03);
    wr(qts, bases[8], LCR, LCR_CONF_A);
    g_assert_cmphex(rd(qts, bases[8], DLL), ==, 26);
    g_assert_cmphex(rd(qts, bases[8], DLH), ==, 0);
    wr(qts, bases[8], LCR, 0x03);
    g_assert_cmphex(rd(qts, bases[2], MDR1), ==, 7);
    g_assert_cmphex(rd(qts, bases[10], MDR1), ==, 7);
    /* SOFTRESET is the chip's reset: no firmware values */
    wr(qts, bases[8], SYSC, 0x02);
    g_assert_cmphex(rd(qts, bases[8], MDR1), ==, 7);
    g_assert_cmphex(rd(qts, bases[8], LCR), ==, 0);
    /* a system reset runs the stand-in again */
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, bases[8], MDR1), ==, 0);
    qtest_quit(qts);
    unlink(img);
}

/* MSR of all twelve UARTs after reset: 10h where CTS* is active, else 0 */
static void check_board_cts(const char *args, unsigned mask)
{
    QTestState *qts = qtest_init(args);

    for (int u = 0; u < 12; u++) {
        g_assert_cmphex(rd(qts, bases[u], MSR), ==,
                        mask & (1u << u) ? 0x10 : 0);
        /* no change bit, and SYSC.SOFTRESET keeps the pin's level */
        wr(qts, bases[u], SYSC, 0x02);
        g_assert_cmphex(rd(qts, bases[u], MSR), ==,
                        mask & (1u << u) ? 0x10 : 0);
    }
    qtest_quit(qts);
}

/*
 * The level on each UART's CTS* pin is the board's (machine property
 * uart-cts, bits 0-9 main_uart0-9, 10 mcu_uart0, 11 wkup_uart0). TI's
 * device trees mux CTSn/RTSn for main_uart8 and mcu_uart0 on the EVM
 * (k3-j784s4-j742s2-evm-common.dtsi) and for wkup_uart0 on the SK-AM69
 * (k3-am69-sk.dts); a board file can say otherwise (uart-cts=0: none).
 */
static void test_board_cts(void)
{
    check_board_cts("-machine j784s4-evm", (1 << 8) | (1 << 10));
    check_board_cts("-machine am69-sk", 1 << 11);
    check_board_cts("-machine j784s4-evm,uart-cts=0", 0);
    check_board_cts("-machine j784s4-evm,uart-cts=16", 1 << 4);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-uart-regs/reset", test_reset);
    qtest_add_func("/j784s4-uart-regs/access", test_access);
    qtest_add_func("/j784s4-uart-regs/enhanced-en", test_enhanced_en);
    qtest_add_func("/j784s4-uart-regs/softreset", test_softreset);
    qtest_add_func("/j784s4-uart-regs/fw-console", test_fw_console);
    qtest_add_func("/j784s4-uart-regs/board-cts", test_board_cts);
    qtest_add_func("/j784s4-uart-regs/wer-tx-wakeup", test_wer_tx_wakeup);
    qtest_add_func("/j784s4-uart-regs/wer-tx-wakeup-dma-ir",
                   test_wer_tx_wakeup_dma_ir);
    qtest_add_func("/j784s4-uart-regs/wer-tx-wakeup-dma-edge",
                   test_wer_tx_wakeup_dma_edge);
    return g_test_run();
}
