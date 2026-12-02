/*
 * TI McSPI (Multichannel Serial Port Interface) controller
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The McSPI of TI's OMAP and K3 SoCs, in the layout the J784S4 has
 * (main_spi0-7, mcu_spi0-2, "ti,am654-mcspi", "ti,omap4-mcspi"): the
 * HL_* identification block at 0x000 and the McSPI registers at 0x100.
 *
 * Sources (public):
 * - TI, J784S4 register workbook J784S4_Registers_Public_20250808.xlsx,
 *   sheet 157 "MCSPI0" (all eleven instances): offsets, fields, access
 *   and reset values (HL_REV 0x40301a0b, HL_HWINFO 0x9 = 64-byte FIFO,
 *   HL_SYSCONFIG 0x8, REVISION 0x2b, SYSCONFIG 0x15, MODULCTRL 0x4,
 *   CHxCONF 0x60000; CHCONF bits 22:21 SPIENSLV exist on channel 0
 *   only, read-only 0 on channels 1-3).
 * - TI, J784S4 TRM SPRUJ52E, 12.1.5 (McSPI) and 5.5.25 (integration):
 *   the modes, the FIFO, the interrupt and DMA events, target mode, the
 *   system test register; on this SoC no target-mode wake-up, no
 *   retention, MCSPI4 without initiator mode and channels 1-3, the
 *   internal links MCSPI3 (initiator) -> MCU_MCSPI1 (target) and
 *   MCU_MCSPI2 (initiator) -> MCSPI4 (target).
 * - Linux (TI ti-linux-kernel 11.02.18) drivers/spi/spi-omap2-mcspi.c and
 *   U-Boot (TI 11.02.18) drivers/spi/omap3_spi.c: what a guest does.
 *
 * Model (choices for him are marked "chosen"):
 * - Word timing in virtual time (TRM 12.1.5.3.3.8, Table 12-35): a word
 *   is loaded into the shift register the moment the TRM's scheduling
 *   rules allow it and ends (EOT, RXS, the bus exchange) after its bits'
 *   SPICLK periods: FCLK / 2^CLKD, or FCLK / (EXTCLK:CLKD + 1) with
 *   CLKG; plus TCS + 0.5 periods before and after the word with
 *   automatic chip select (12.1.5.3.3.7), plus INITDLY's 4/8/16/32
 *   periods before the first word after the enable in single-channel
 *   mode (12.1.5.3.6.5). One shift register: one word at a time, the
 *   enabled channels served round-robin (12.1.5.3.3.2). A word under way
 *   ends even if its channel is disabled meanwhile (Linux's turbo
 *   receive relies on it). Property "bit-timing" (default on); off: a
 *   word ends the moment it starts (for tests of function, not time).
 *   PHA and POL are stored: QEMU's SSI bus has no clock line (-d unimp
 *   once, the SPI mode in the trace ti_mcspi_clock).
 * - Words of 4 to 32 bits (CHCONF.WL + 1; WL 0-2 are reserved and shift
 *   4 bits). On the SSI bus a word goes out as ceil(bits / 8) byte
 *   transfers, most significant byte first, the word right-aligned
 *   (chosen: byte-oriented targets see the bytes they would see on a
 *   real bus for 8/16/24/32-bit words). With CHCONF.SBE the start bit
 *   (SBPOL) is one more bit above the word (chosen, same rule).
 * - Data lines (CHCONF.IS, DPE0, DPE1): the word is sent if a line
 *   transmits (DPE0 or DPE1 clear; 0 is sent otherwise, chosen); it is
 *   received from the line IS selects; if that line is one the McSPI
 *   transmits on, it receives its own word (single-wire loopback,
 *   inferred). QEMU's SSI bus has one line each way, so which pin is
 *   which does not matter otherwise.
 * - Scheduling (TRM 12.1.5.3.3.2-4): a transmit-and-receive word waits
 *   while RX (or the RX FIFO) is full (Rule 3); transmit-only overwrites
 *   RX without RXS or RXn_FULL; receive-only shifts the TX register's
 *   content (the dummy word) whenever RX has room, after one TX write.
 *   TURBO with this the only enabled channel: when RX is full, one more
 *   word is shifted and held in the shift register; reading RX moves it
 *   into RX, also with the channel disabled (TI's turbo receive-only
 *   flow and Linux disable the channel with two words left).
 * - Chip selects: CS n is the SSI_GPIO_CS input of the bus target with
 *   "cs" = n, low while selected (SSI_CS_LOW targets; EPOL decides what
 *   the McSPI calls active, the bus carries "selected", chosen). Single
 *   channel mode (MODULCTRL.SINGLE): CHCONF.FORCE. Multi-channel mode:
 *   on for each word (automatic SPIEN generation). 3-pin mode (PIN34):
 *   SPIEN is not used; the enabled channel's target is selected while
 *   the channel is enabled (chosen: as a target with its select tied
 *   active). System test mode: SYST.SPIEN_n is the line level.
 * - The 64-byte FIFO (HL_HWINFO) for the one channel with FFER and/or
 *   FFEW (none if several channels have them: TRM 12.1.5.3.6), 32 bytes
 *   each way when both; XFERLEVEL AEL/AFL requests (TXn_EMPTY, RXn_FULL
 *   and the DMA lines; no new request until AEL+1 / AFL+1 bytes were
 *   written / read), WCNT with EOW and the halt, WCNT reads back the
 *   word index while the FIFO channel runs. MODULCTRL.MOA: a 32-bit
 *   access moves 4 (WL <= 8 bits) or 2 (WL <= 16) words, the first word
 *   in the low bits (inferred). MODULCTRL.FDAA: the FIFO channel's data
 *   through DAFTX/DAFRX instead of TXn/RXn; otherwise those read 0.
 * - Interrupts TXn_EMPTY, TXn_UNDERFLOW, RXn_FULL, RX0_OVERFLOW, EOW,
 *   the line high while IRQSTATUS & IRQENABLE != 0. IRQSTATUS is write-1-
 *   to-clear (the sheet says R/W1TS; its EOW text, the TRM's interrupt
 *   flow and Linux clear with a 1). WKS is never set: target-mode
 *   wake-up is not supported on this SoC (TRM 5.5.25.1).
 * - DMA request lines (named GPIO outputs "dma-tx"/"dma-rx", 4 each) as
 *   TRM 12.1.5.3.8 and 12.1.5.3.6.1-2 say, with CHCONF.DMAW/DMAR: up at
 *   the request, down when served (TXn written, RXn read), one rising
 *   edge per request (see mcspi_update_dma()). On J784S4 the SoC wires
 *   them to the SPI channels of PDMA_SPI_G0/G1 and MCU_PDMA_MISC_G0/G1
 *   (hw/arm/ti-j784s4.c, ti_j784s4_realize_pdma_cfg()).
 * - Target (peripheral) mode (MODULCTRL.MS, channel 0 only: CHCTRL1-3
 *   writes are dropped, setting MS clears their EN): selected
 *   when the SPIEN input CHCONF0.SPIENSLV names is at its active level
 *   (EPOL) or always in 3-pin mode; the inputs come from the initiator
 *   McSPI linked to it ("link" property of the initiator, set by the
 *   SoC; no SSI master outside the SoC drives a target McSPI). Each word
 *   (ceil(WL/8) bytes, the target's own WL) loads TX0 or the TX FIFO
 *   into the shift register (TX0_UNDERFLOW if nothing new was written
 *   since the last load and something was since the enable; the old
 *   TX0, or with the FIFO the old entry at its read pointer), shifts it
 *   out MSB first and stores the word received in RX0 or the RX FIFO
 *   (RX0_OVERFLOW and an overwrite when full). A select going inactive
 *   in the middle of a word drops it (guest error).
 * - System test mode (MODULCTRL.SYSTEM_TEST): no transfers; SYST.SPIEN_n
 *   drive the select lines (SPIENDIR = 0) or read the link's levels;
 *   SPICLK and SPIDAT[1:0] are levels on the internal link: an output
 *   bit is what the linked McSPI reads in its input bit, an input bit
 *   reads what the linked McSPI drives, 0 on a line nothing drives (the
 *   pins); WAKD is stored (no wake-up on this SoC, -d unimp). SYST.SSB
 *   sets every IRQSTATUS bit and holds them while set, in any mode (see
 *   the HW-VERIFY mark at its write).
 * - Soft reset (SYSCONFIG.SOFTRESET: all but SYSCONFIG; HL_SYSCONFIG's:
 *   all), SYSSTATUS.RESETDONE 1. The power-management fields (SYSCONFIG
 *   CLOCKACTIVITY, ENAWAKEUP, AUTOIDLE; HL_SYSCONFIG FREEEMU) are
 *   stored (-d unimp once): no debug-suspend request reaches the model.
 *   SYSCONFIG.SIDLEMODE and HL_SYSCONFIG.IDLEMODE set how the LPSC's
 *   clock stop request (GPIO in "clkstop-req") is acknowledged (GPIO out
 *   "clkstop-ack"): see mcspi_idle_ok().
 * - 8-, 16- and 32-bit accesses: sub-word writes merge into the stored
 *   register (write-1-to-clear bits and data registers: the bytes
 *   written only), sub-word reads take bytes of the register.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/ssi/ti-mcspi.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "trace.h"

/* HL block */
#define HL_REV                  0x000
#define HL_HWINFO               0x004
#define HL_SYSCONFIG            0x010
#define HL_REV_VAL              0x40301a0b
#define HL_HWINFO_VAL           0x9
#define HL_SYSCONFIG_RESET      0x8
#define HL_SYSCONFIG_SOFTRESET  BIT(0)
#define HL_SYSCONFIG_MASK       0xf
#define HL_SYSCONFIG_IDLEMODE   (3u << 2)

/* McSPI block, offsets from the start of the region */
#define MCSPI_REVISION          0x100
#define MCSPI_SYSCONFIG         0x110
#define MCSPI_SYSSTATUS         0x114
#define MCSPI_IRQSTATUS         0x118
#define MCSPI_IRQENABLE         0x11c
#define MCSPI_WAKEUPENABLE      0x120
#define MCSPI_SYST              0x124
#define MCSPI_MODULCTRL         0x128
#define MCSPI_CH0CONF           0x12c
#define MCSPI_CH_STRIDE         0x14
#define MCSPI_CH_END            (MCSPI_CH0CONF + 4 * MCSPI_CH_STRIDE)
#define MCSPI_XFERLEVEL         0x17c
#define MCSPI_DAFTX             0x180
#define MCSPI_DAFRX             0x1a0

#define CH_CONF                 0x0
#define CH_STAT                 0x4
#define CH_CTRL                 0x8
#define CH_TX                   0xc
#define CH_RX                   0x10

#define REVISION_VAL            0x2b
#define SYSCONFIG_RESET         0x15
#define SYSCONFIG_SOFTRESET     BIT(1)
#define SYSCONFIG_MASK          0x31d
#define IRQ_MASK                0x3777f
#define IRQ_EOW                 BIT(17)
#define IRQ_WKS                 BIT(16)
#define IRQ_TX_EMPTY(n)         BIT(4 * (n))
#define IRQ_TX_UNDERFLOW(n)     BIT(4 * (n) + 1)
#define IRQ_RX_FULL(n)          BIT(4 * (n) + 2)
#define IRQ_RX0_OVERFLOW        BIT(3)

#define SYST_SPIEN(n)           BIT(n)
#define SYST_SPIEN_MASK         0xf
#define SYST_SPIDAT0            BIT(4)
#define SYST_SPIDAT1            BIT(5)
#define SYST_SPICLK             BIT(6)
#define SYST_WAKD               BIT(7)
#define SYST_SPIDATDIR0         BIT(8)
#define SYST_SPIDATDIR1         BIT(9)
#define SYST_SPIENDIR           BIT(10)
#define SYST_SSB                BIT(11)
#define SYST_MASK               0xfff

#define MODULCTRL_RESET         0x4
#define MODULCTRL_MASK          0x1ff
#define MODULCTRL_SINGLE        BIT(0)
#define MODULCTRL_PIN34         BIT(1)
#define MODULCTRL_MS            BIT(2)
#define MODULCTRL_SYSTEM_TEST   BIT(3)
#define MODULCTRL_INITDLY_SHIFT 4
#define MODULCTRL_MOA           BIT(7)
#define MODULCTRL_FDAA          BIT(8)

#define CHCONF_RESET            0x60000
#define CHCONF_MASK             0x3fffffff
#define CHCONF_MASK_CH123       0x3f9fffff  /* SPIENSLV: channel 0 only */
#define CHCONF_PHA              BIT(0)
#define CHCONF_POL              BIT(1)
#define CHCONF_CLKD_SHIFT       2
#define CHCONF_EPOL             BIT(6)
#define CHCONF_WL_SHIFT         7
#define CHCONF_WL_MASK          (0x1f << CHCONF_WL_SHIFT)
#define CHCONF_TRM_SHIFT        12
#define CHCONF_TRM_TXRX         0
#define CHCONF_TRM_RX_ONLY      1
#define CHCONF_TRM_TX_ONLY      2
#define CHCONF_DMAW             BIT(14)
#define CHCONF_DMAR             BIT(15)
#define CHCONF_DPE0             BIT(16)
#define CHCONF_DPE1             BIT(17)
#define CHCONF_IS               BIT(18)
#define CHCONF_TURBO            BIT(19)
#define CHCONF_FORCE            BIT(20)
#define CHCONF_SPIENSLV_SHIFT   21
#define CHCONF_SBE              BIT(23)
#define CHCONF_SBPOL            BIT(24)
#define CHCONF_TCS_SHIFT        25
#define CHCONF_FFEW             BIT(27)
#define CHCONF_FFER             BIT(28)
#define CHCONF_CLKG             BIT(29)

#define CHSTAT_RXS              BIT(0)
#define CHSTAT_TXS              BIT(1)
#define CHSTAT_EOT              BIT(2)
#define CHSTAT_TXFFE            BIT(3)
#define CHSTAT_TXFFF            BIT(4)
#define CHSTAT_RXFFE            BIT(5)
#define CHSTAT_RXFFF            BIT(6)

#define CHCTRL_EN               BIT(0)
#define CHCTRL_MASK             0xff01
#define CHCTRL_EXTCLK_SHIFT     8

#define XFERLEVEL_WCNT(v)       extract32((v), 16, 16)
#define XFERLEVEL_AFL(v)        extract32((v), 8, 8)
#define XFERLEVEL_AEL(v)        extract32((v), 0, 8)

/* unimp_logged / gerr_logged bits */
enum {
    LOG_U_TIMING    = BIT(0),
    LOG_U_PM        = BIT(2),
    LOG_U_SYST      = BIT(3),
    LOG_G_MULTIFIFO = BIT(0),
    LOG_G_INITIATOR = BIT(1),
    LOG_G_FDAA      = BIT(2),
    LOG_G_OVERRUN   = BIT(3),
    LOG_G_PARTIAL   = BIT(4),
    LOG_G_SUBWORD   = BIT(5),
    LOG_G_WL        = BIT(6),
};

static const char *mcspi_name(TIMcSPIState *s)
{
    return s->bus_name ? s->bus_name : "";
}

static void mcspi_unimp_once(TIMcSPIState *s, uint32_t bit, const char *msg)
{
    if (!(s->unimp_logged & bit)) {
        s->unimp_logged |= bit;
        qemu_log_mask(LOG_UNIMP, "ti-mcspi %s: %s\n", mcspi_name(s), msg);
    }
}

static void mcspi_gerr_once(TIMcSPIState *s, uint32_t bit, const char *msg)
{
    if (!(s->gerr_logged & bit)) {
        s->gerr_logged |= bit;
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcspi %s: %s\n", mcspi_name(s),
                      msg);
    }
}

static bool mcspi_target_mode(TIMcSPIState *s)
{
    return s->modulctrl & MODULCTRL_MS;
}

static bool mcspi_systest(TIMcSPIState *s)
{
    return s->modulctrl & MODULCTRL_SYSTEM_TEST;
}

static bool mcspi_master_ok_quiet(TIMcSPIState *s)
{
    return !mcspi_target_mode(s) && !mcspi_systest(s);
}

/* The McSPI drives its own pins as the initiator. */
static bool mcspi_master_ok(TIMcSPIState *s)
{
    if (!mcspi_master_ok_quiet(s)) {
        return false;
    }
    /*
     * HW-VERIFY(mcspi): MCSPI4 with MODULCTRL.MS = 0 shifts nothing and raises no transfer event; TI: TRM 5.5.25.1 "not supported by the integration on this device: ... MCSPI4 External pins and Initiator mode and Channels 1,2,3", silent on what the registers then do; check: on a board put MCSPI4 in controller mode, write TX0 and watch CH0STAT EOT/RXS.
     */
    if (s->target_only) {
        mcspi_gerr_once(s, LOG_G_INITIATOR, "initiator mode is not "
                        "supported on this instance (TRM 5.5.25.1): "
                        "nothing is shifted");
        return false;
    }
    return true;
}

static bool mcspi_ch_enabled(TIMcSPIChannel *c)
{
    return c->chctrl & CHCTRL_EN;
}

static unsigned mcspi_trm(TIMcSPIChannel *c)
{
    return extract32(c->chconf, CHCONF_TRM_SHIFT, 2);
}

static unsigned mcspi_wl(TIMcSPIChannel *c)
{
    unsigned wl = extract32(c->chconf, CHCONF_WL_SHIFT, 5) + 1;

    /*
     * HW-VERIFY(mcspi): WL 0-2 shift 4 bits; TI: sheet 157 CHCONF WL values 0-2 "Reserved", silent on the effect; check: WL 0, send a word and count the SPICLK pulses.
     */
    return MAX(wl, 4);
}

static uint32_t mcspi_wl_mask(unsigned bits)
{
    return bits >= 32 ? UINT32_MAX : (1u << bits) - 1;
}

/* Bytes a word takes in the FIFO (TRM Table 12-38) */
static unsigned mcspi_bpw(TIMcSPIChannel *c)
{
    unsigned wl = mcspi_wl(c);

    return wl <= 8 ? 1 : wl <= 16 ? 2 : 4;
}

/*
 * The channel that uses the FIFO: the one channel with FFER or FFEW set;
 * none if several have them (TRM 12.1.5.3.6: the buffer is not used).
 */
static int mcspi_fifo_ch(TIMcSPIState *s)
{
    int found = -1;

    for (int n = 0; n < TI_MCSPI_NUM_CH; n++) {
        if (s->ch[n].chconf & (CHCONF_FFER | CHCONF_FFEW)) {
            if (found >= 0) {
                mcspi_gerr_once(s, LOG_G_MULTIFIFO, "FIFO enabled on more "
                                "than one channel: the FIFO is not used");
                return -1;
            }
            found = n;
        }
    }
    return found;
}

static bool mcspi_rxfifo_on(TIMcSPIState *s, int n)
{
    return mcspi_fifo_ch(s) == n && (s->ch[n].chconf & CHCONF_FFER);
}

static bool mcspi_txfifo_on(TIMcSPIState *s, int n)
{
    return mcspi_fifo_ch(s) == n && (s->ch[n].chconf & CHCONF_FFEW);
}

/* FIFO bytes for one direction: 64, or 32 when both are used */
static uint32_t mcspi_fifo_dir_bytes(TIMcSPIChannel *c)
{
    bool both = (c->chconf & (CHCONF_FFER | CHCONF_FFEW)) ==
                (CHCONF_FFER | CHCONF_FFEW);

    return both ? TI_MCSPI_FIFO_BYTES / 2 : TI_MCSPI_FIFO_BYTES;
}

static uint32_t mcspi_fifo_cap(TIMcSPIChannel *c)
{
    return mcspi_fifo_dir_bytes(c) / mcspi_bpw(c);
}

static void mcspi_fifo_reset(TIMcSPIState *s)
{
    s->rxfifo_head = 0;
    s->rxfifo_num = 0;
    s->txfifo_head = 0;
    s->txfifo_num = 0;
    s->wcount = 0;
    s->rx_need = 0;
    s->tx_need = 0;
    s->rx_req = false;
    s->tx_req = false;
}

/* The FIFO channel counts words for WCNT; true once WCNT is reached. */
static bool mcspi_halted(TIMcSPIState *s, int n)
{
    uint32_t wcnt = XFERLEVEL_WCNT(s->xferlevel);

    return mcspi_fifo_ch(s) == n && wcnt && s->wcount >= wcnt;
}

/*
 * Idle (TRM 12.1.5.3.9.2): the LPSC's clock stop request is acknowledged
 * as SYSCONFIG.SIDLEMODE says: 0 force-idle at once, whatever the module
 * does; 1 no-idle never; 2 smart-idle (and 3, reserved, as 2) once no
 * interrupt (IRQSTATUS & IRQENABLE), no DMA request and no transfer (a
 * word in the shift register, or selected as a target) is pending. Once
 * acknowledged the interrupt and DMA request lines are held low
 * (12.1.5.3.9.2.1: "de-asserting unconditionally the interrupt and DMA
 * request lines"; IRQSTATUS is left as it is) until the request drops.
 * CLOCKACTIVITY is stored only: clock-activity management is not
 * supported on this device (12.1.5.1.2), so both clocks count.
 *
 * HW-VERIFY(mcspi): the acknowledge, once given, holds until the LPSC removes its request, whatever SIDLEMODE or the module does meanwhile, and in smart-idle mode a pending interrupt, a raised DMA request, a word in the shift register or an active target select delays it; TI: 12.1.5.3.9.2 "acknowledges the shut off ... only when all pending transactions, IRQs, or DMA requests are treated", silent on a SIDLEMODE change or new activity after the acknowledge (with the clocks cut none can come); check: MCSPI0 with LPSC 41 in Enable, SYSCONFIG 0x02100110 = 0x10 (smart-idle), IRQENABLE 0x0210011C = 1 and CH0 enabled so TX0_EMPTY is set: MDCTL_41 0x00400AA4 = 2, PTCMD 0x00400120 = 2, PTSTAT 0x00400128 reads 2 (waiting); write IRQSTATUS 0x02100118 = 0xffffffff after disabling CH0: PTSTAT 0 and MDSTAT_41 0x004008A4 reads 2 in the model
 */
static bool mcspi_idle_mode_ok(TIMcSPIState *s, unsigned mode)
{
    switch (mode) {
    case 0:
        return true;
    case 1:
        return false;
    default:
        return !(s->irqstatus & s->irqenable) && !s->dma_level &&
               !s->busy && !s->t_selected;
    }
}

/*
 * Two idle modes gate the acknowledge, SYSCONFIG.SIDLEMODE and
 * HL_SYSCONFIG.IDLEMODE (sheet 157: the same encoding, force / no / smart
 * / smart wake-up-capable, here as smart: no wake-up path is modelled);
 * both must allow it, so the stricter wins. Both reset to smart-idle.
 *
 * HW-VERIFY(mcspi): the clock stop acknowledge needs both SYSCONFIG.SIDLEMODE and HL_SYSCONFIG.IDLEMODE to allow it (no-idle in either holds it, force-idle acknowledges only when the other is force-idle or its smart-idle conditions hold); TI: sheet 157 gives both fields the same force/no/smart description ("local target's IDLE state follows the system's clock stop requests"), 12.1.5.3.9.2 names only SYSCONFIG.SIDLEMODE, silent on how the two combine; check: MCSPI0 with LPSC 41 in Enable, SYSCONFIG 0x02100110 = 0x5 (force-idle) and HL_SYSCONFIG 0x02100010 = 0x4 (no-idle): MDCTL_41 0x00400AA4 = 2, PTCMD 0x00400120 = 2, PTSTAT 0x00400128 reads 2 in the model (waiting); HL_SYSCONFIG = 0x0 (force): PTSTAT 0, MDSTAT_41 0x004008A4 reads 2
 */
static bool mcspi_idle_ok(TIMcSPIState *s)
{
    return mcspi_idle_mode_ok(s, extract32(s->sysconfig, 3, 2)) &&
           mcspi_idle_mode_ok(s, extract32(s->hl_sysconfig, 2, 2));
}

static void mcspi_update_dma(TIMcSPIState *s);

/* The acknowledge after a change; the caller drives the IRQ line after */
static void mcspi_idle_eval(TIMcSPIState *s)
{
    bool ack = s->cs_req && (s->idle || mcspi_idle_ok(s));

    if (ack == s->idle) {
        return;
    }
    s->idle = ack;
    mcspi_update_dma(s);
    qemu_set_irq(s->clkstop_ack, ack);
}

static void mcspi_update_irq(TIMcSPIState *s)
{
    if (s->syst & SYST_SSB) {
        s->irqstatus = IRQ_MASK;
    }
    mcspi_idle_eval(s);
    qemu_set_irq(s->irq, !s->idle && (s->irqstatus & s->irqenable));
}

/* ---- chip selects ---- */

/* Whether channel n's select is active, as the McSPI drives it. */
static bool mcspi_cs_active(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];

    if (mcspi_target_mode(s) || s->target_only) {
        return false;
    }
    if (s->modulctrl & MODULCTRL_PIN34) {
        return mcspi_ch_enabled(c);
    }
    if (s->modulctrl & MODULCTRL_SINGLE) {
        return c->chconf & CHCONF_FORCE;
    }
    return c->word_cs;
}

static void mcspi_target_spien(TIMcSPIState *t, int n, bool level);

/*
 * The target on the internal link, if the link is on (TRM 5.5.25.3:
 * MCU_SPI1_CTRL.SPI1_LINKDIS = 1 puts MCSPI3 and MCU_MCSPI1 on their pins).
 */
static TIMcSPIState *mcspi_link(TIMcSPIState *s)
{
    if (!s->link || (s->link_on && !s->link_on(s->link_on_opaque))) {
        return NULL;
    }
    return s->link;
}

/* Drive the select lines (SSI bus and the internal link) that changed. */
static void mcspi_update_cs(TIMcSPIState *s, bool force)
{
    for (int n = 0; n < TI_MCSPI_NUM_CH; n++) {
        TIMcSPIChannel *c = &s->ch[n];
        bool ssi_level, link_level;
        TIMcSPIState *t = mcspi_link(s);
        DeviceState *dev;

        if (mcspi_systest(s)) {
            bool out = !(s->syst & SYST_SPIENDIR);
            bool lvl = s->syst & SYST_SPIEN(n);

            /* input direction: the McSPI does not drive; idle high */
            ssi_level = out ? lvl : true;
            link_level = out ? lvl : !!(c->chconf & CHCONF_EPOL);
        } else {
            bool active = mcspi_cs_active(s, n);

            ssi_level = !active;
            /* physical level: EPOL = 1 active low, EPOL = 0 active high */
            link_level = active ^ !!(c->chconf & CHCONF_EPOL);
            if (mcspi_target_mode(s) || s->target_only) {
                /* not an initiator: the link sees its idle level */
                link_level = !!(c->chconf & CHCONF_EPOL);
            }
        }
        if (force || ssi_level != c->cs_level) {
            c->cs_level = ssi_level;
            trace_ti_mcspi_cs(mcspi_name(s), n, !ssi_level);
            dev = ssi_get_cs(s->bus, n);
            if (dev) {
                qemu_set_irq(qdev_get_gpio_in_named(dev, SSI_GPIO_CS, 0),
                             ssi_level);
            }
        }
        if (t && (force || link_level != c->link_level)) {
            c->link_level = link_level;
            mcspi_target_spien(t, n, link_level);
        }
    }
}

/* ---- DMA requests ---- */

/*
 * The request lines (TRM 12.1.5.3.8, Table 12-32): "dma-tx" n (DMA write
 * request) and "dma-rx" n (DMA read request) of channel n. Each is a level
 * here, up from the moment its request is asserted until it is served;
 * the PDMA counts its rising edges (Tables 10-207 to 10-221: trigger type
 * Edge), so one request is one rising edge.
 *
 * - Without the FIFO, "dma-rx" n is up while the channel is enabled, DMAR
 *   is set and RXn holds a new word (CHSTAT.RXS); "dma-tx" n while the
 *   channel is enabled, DMAW is set and TXn is empty (TXS). With the FIFO
 *   (12.1.5.3.6.1-2), each AFL + 1 bytes in (AEL + 1 bytes free) is one
 *   request, on the conditions of RXn_FULL (TXn_EMPTY).
 * - Served: a read of RXn (or DAFRX) takes "dma-rx" n down, a write of TXn
 *   (or DAFTX) takes "dma-tx" n down, at once (mcspi_dma_served()). That
 *   access may itself make the next request (the shift register frees TXn
 *   again, the next word arrives, or one word per request with the FIFO):
 *   then the line rises again at the end of the access, a second edge for
 *   the second request.
 * - Down when the channel is disabled, DMAR/DMAW is cleared, in system
 *   test mode, and on channels 1-3 in target mode.
 * - Recomputing the lines changes nothing that has not changed: a read or
 *   write of any other register never moves them (mcspi_update() runs
 *   after every access).
 *
 * HW-VERIFY(mcspi): a DMA request is a level from its assertion until it is served (RXn read / TXn written), seen by the PDMA as one rising edge; TI: TRM SPRUJ52E 12.1.5.3.8 raises the request on its condition and drops it once the read of MCSPI_RX_0/1/2/3 is done, Table 12-32 gives the type "Pulse", Tables 10-207 to 10-221 give the PDMA trigger type "Edge"; silent on the width of the pulse; check: MCSPI0 (0x02100000, `k3conf enable device 376`) with CH0CONF DMAW set and PDMA_SPI_G0 Tx channel 0x8000 paired to a tchan of N words: N words on SPI0_D0 for N requests, and one word only if TX0 is never written (the line held is one event).
 * HW-VERIFY(mcspi): when the access that serves a request makes the next one at once (TX0 written with the shift register free, RX0 read in receive-only mode, or AEL/AFL + 1 one word with words to spare), the request line goes down and up again within that access, a new request; TI: 12.1.5.3.6.1 drops the request on the first read of the receive register and raises none again until software has done the expected number of reads, 12.1.5.3.8, silent on how soon the next request is asserted; check: MCSPI0 with the FIFO, XFERLEVEL AEL 0 (one byte), WL 8, DMAW, PDMA_SPI_G0 tchan of 64 words: all 64 words go out.
 * HW-VERIFY(mcspi): setting DMAW (DMAR) on an enabled channel whose TX register is empty (RX register full) asserts the request at once; TI: 12.1.5.3.8 lets DMAW mask each request on its own, TI Linux 11.02.18 spi-omap2-mcspi.c sets DMAW/DMAR (omap2_mcspi_set_dma_req) after omap2_mcspi_set_enable(spi, 1), so its transfers rely on it; check: TI Linux spidev transfer of 160 bytes or more with dmas in the DT completes.
 * HW-VERIFY(mcspi): the IRQSTATUS events (TXn_EMPTY, RXn_FULL, EOW) are set in DMA mode as without it, and raise the interrupt when enabled; TI: the 12.1.5.3.6.1/2 Notes say the MCSPI_IRQSTATUS bits are not there in DMA mode and the request follows the conditions of the RXx_FULL flag, while Tables 12-49, 12-53 and 12-57 (DMA flows) read TXx_EMPTY and RXx_FULL from IRQSTATUS and TI Linux 11.02.18 omap2_mcspi_txrx_dma() waits for EOW by interrupt; check: MCSPI0 with the FIFO, DMAW set, XFERLEVEL AEL 0, channel enabled: read IRQSTATUS 0x02100118 TX0_EMPTY (bit 0).
 */
static void mcspi_dma_set(TIMcSPIState *s, int n, bool rx, bool on)
{
    uint8_t bit = BIT(n + (rx ? 4 : 0));

    if (!!(s->dma_level & bit) == on) {
        return;
    }
    s->dma_level = on ? s->dma_level | bit : s->dma_level & ~bit;
    trace_ti_mcspi_dma(mcspi_name(s), n, rx ? "rx" : "tx", on);
    qemu_set_irq(rx ? s->dma_rx[n] : s->dma_tx[n], on);
}

/* The request on channel n's line was served: down now (TRM 12.1.5.3.8). */
static void mcspi_dma_served(TIMcSPIState *s, int n, bool rx)
{
    mcspi_dma_set(s, n, rx, false);
}

static void mcspi_update_dma(TIMcSPIState *s)
{
    for (int n = 0; n < TI_MCSPI_NUM_CH; n++) {
        TIMcSPIChannel *c = &s->ch[n];
        bool master = !mcspi_target_mode(s);
        bool wr = false, rd = false;

        if (mcspi_ch_enabled(c) && !mcspi_systest(s) &&
            !(mcspi_target_mode(s) && n != 0)) {
            if (c->chconf & CHCONF_DMAW) {
                if (mcspi_txfifo_on(s, n)) {
                    wr = s->tx_req;
                } else {
                    /* controller receive-only: never after the dummy */
                    wr = !c->tx_full &&
                         !(master && mcspi_trm(c) == CHCONF_TRM_RX_ONLY &&
                           c->rx_started);
                }
            }
            if (c->chconf & CHCONF_DMAR) {
                if (mcspi_rxfifo_on(s, n)) {
                    rd = s->rx_req;
                } else {
                    /* controller transmit-only: no read requests (TRM) */
                    rd = c->rxs &&
                         !(master && mcspi_trm(c) == CHCONF_TRM_TX_ONLY);
                }
            }
        }
        mcspi_dma_set(s, n, false, wr && !s->idle);
        mcspi_dma_set(s, n, true, rd && !s->idle);
    }
}

/*
 * FIFO requests (TRM 12.1.5.3.6.1-2, 12.1.5.3.7.1.1/.3): TXn_EMPTY (and
 * the write request) when AEL + 1 bytes fit, RXn_FULL (and the read
 * request) when AFL + 1 bytes are in; no new one until that many bytes
 * were written or read. With WCNT set, no write request (TXn_EMPTY is
 * set as before) once WCNT words were written: shifted, under way or in
 * the FIFO.
 *
 * HW-VERIFY(mcspi): with the FIFO and MCSPI_XFERLEVEL.WCNT not 0, the McSPI makes no DMA write request once WCNT words have been written to TXn since the channel was enabled (TXn_EMPTY is still set at the AEL point: the implementer's func/fifo-tx writes on past WCNT); TI: TRM SPRUJ52E 12.1.5.3.6.3 "This counter lets the controller stop the transfer correctly after a defined number of MCSPI word transfers", 12.1.5.3.6.2 the request "when the FIFO pointer does not reach this level", silent on a request after the last word; TI Linux 11.02.18 omap2_mcspi_txrx_dma() keeps the PDMA channel running from one transfer to the next, so a request made after the last word would make the PDMA write the next transfer's first word ahead (with a full FIFO, a word lost: seen in TI's Linux spidev with dmas, two DMA transfers of 201 bytes, before this); check: MCSPI0, XFERLEVEL WCNT 4 AEL 0, CH0CONF FFEW + DMAW + transmit-only, PDMA_SPI_G0 thread 0xc600 paired and paused, CH0CTRL 1, four TX0 writes: DEBUG_2 EVENTCNT of 0xc600 (PSILCFG word 0x403 bits 19:16) stays as it was after the fourth write.
 */
static bool mcspi_wcnt_written(TIMcSPIState *s, int n)
{
    uint32_t wcnt = XFERLEVEL_WCNT(s->xferlevel);

    return wcnt && s->wcount + s->txfifo_num +
                   (s->busy && s->busy_ch == n) >= wcnt;
}

static void mcspi_fifo_events(TIMcSPIState *s)
{
    int n = mcspi_fifo_ch(s);
    TIMcSPIChannel *c;
    unsigned bpw;

    if (n < 0 || mcspi_systest(s)) {
        return;
    }
    c = &s->ch[n];
    if (!mcspi_ch_enabled(c) || (mcspi_target_mode(s) && n != 0)) {
        return;
    }
    bpw = mcspi_bpw(c);
    if ((c->chconf & CHCONF_FFEW) && !s->tx_need &&
        !(!mcspi_target_mode(s) && mcspi_trm(c) == CHCONF_TRM_RX_ONLY)) {
        uint32_t free = mcspi_fifo_dir_bytes(c) - s->txfifo_num * bpw;

        if (free >= XFERLEVEL_AEL(s->xferlevel) + 1) {
            s->irqstatus |= IRQ_TX_EMPTY(n);
            s->tx_need = XFERLEVEL_AEL(s->xferlevel) + 1;
            s->tx_req = !mcspi_wcnt_written(s, n);
        }
    }
    if ((c->chconf & CHCONF_FFER) && !s->rx_need &&
        !(!mcspi_target_mode(s) && mcspi_trm(c) == CHCONF_TRM_TX_ONLY)) {
        if (s->rxfifo_num * bpw >= XFERLEVEL_AFL(s->xferlevel) + 1) {
            s->irqstatus |= IRQ_RX_FULL(n);
            s->rx_need = XFERLEVEL_AFL(s->xferlevel) + 1;
            s->rx_req = true;
        }
    }
}

static void mcspi_update(TIMcSPIState *s)
{
    mcspi_fifo_events(s);
    mcspi_update_dma(s);
    mcspi_update_irq(s);
}

/* ---- the shift register, initiator side ---- */

static uint32_t mcspi_target_byte(TIMcSPIState *t, uint32_t in);

/*
 * FCLK periods per SPICLK period (TRM 12.1.5.3.3.8, Table 12-35: 2^CLKD;
 * 12.1.5.3.3.8.1, CLKG: the 12-bit EXTCLK:CLKD + 1).
 */
static uint32_t mcspi_clk_ratio(TIMcSPIChannel *c)
{
    unsigned clkd = extract32(c->chconf, CHCONF_CLKD_SHIFT, 4);

    if (c->chconf & CHCONF_CLKG) {
        return ((extract32(c->chctrl, CHCTRL_EXTCLK_SHIFT, 8) << 4) |
                clkd) + 1;
    }
    /* HW-VERIFY(mcspi): CLKD 13-15 divide by 8192, 16384 and 32768; TI: sheet 157 CHCONF CLKD lists "D 8192, E 16384, F 32768", TRM Table 12-35 says "8192 and higher: Division not supported"; check: CLKD 13, measure SPICLK (6.1 kHz from 50 MHz if it divides). */
    return 1u << clkd;
}

static void mcspi_trace_clock(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t ratio = mcspi_clk_ratio(c);

    trace_ti_mcspi_clock(mcspi_name(s), n, ratio, s->fclk_hz / ratio,
                         extract32(c->chconf, 0, 2));
}

/*
 * The time a word of channel n takes on the bus, in ns: its bits (and the
 * start bit); with automatic chip select (multi-channel mode, 4-pin) the
 * TCS + 0.5 periods between SPIEN and the clock at each end (TRM
 * 12.1.5.3.3.7, Figure 12-39); for the first word after the enable in
 * single-channel mode INITDLY's 4, 8, 16 or 32 periods (12.1.5.3.6.5;
 * sheet 157 MODULCTRL[6:4]: values 5-7 are reserved, taken as no delay).
 */
static uint64_t mcspi_word_ns(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint64_t cycles = mcspi_wl(c) + ((c->chconf & CHCONF_SBE) ? 1 : 0);

    if (!(s->modulctrl & (MODULCTRL_SINGLE | MODULCTRL_PIN34))) {
        cycles += 2 * extract32(c->chconf, CHCONF_TCS_SHIFT, 2) + 1;
    }
    /*
     * HW-VERIFY(mcspi): INITDLY 5-7 give no delay, and the delay is not applied in multi-channel mode; TI: sheet 157 MODULCTRL[6:4] gives 0-4 only, 12.1.5.3.6.5 "meaningful in controller mode and single channel mode"; check: INITDLY 5, scope SPIEN to the first SPICLK edge.
     */
    if (c->initdly_due && (s->modulctrl & MODULCTRL_SINGLE)) {
        unsigned d = extract32(s->modulctrl, MODULCTRL_INITDLY_SHIFT, 3);

        cycles += d >= 1 && d <= 4 ? 2u << d : 0;
    }
    return muldiv64(cycles * mcspi_clk_ratio(c), NANOSECONDS_PER_SECOND,
                    MAX(s->fclk_hz, 1));
}

/*
 * Shift one word on channel n as byte transfers, most significant byte
 * first; returns the word received from the line IS selects.
 */
static uint32_t mcspi_shift_word(TIMcSPIState *s, int n, uint32_t val)
{
    TIMcSPIChannel *c = &s->ch[n];
    unsigned wl = mcspi_wl(c);
    bool sbe = c->chconf & CHCONF_SBE;
    unsigned bits = wl + (sbe ? 1 : 0);
    unsigned nbytes = DIV_ROUND_UP(bits, 8);
    bool rx_line1 = c->chconf & CHCONF_IS;
    bool drive = !(c->chconf & CHCONF_DPE0) || !(c->chconf & CHCONF_DPE1);
    bool loop = !(c->chconf & (rx_line1 ? CHCONF_DPE1 : CHCONF_DPE0));
    uint64_t out = val & mcspi_wl_mask(wl);
    uint64_t rx = 0;
    TIMcSPIState *t = mcspi_link(s);

    if (c->chconf & (CHCONF_PHA | CHCONF_POL)) {
        mcspi_unimp_once(s, LOG_U_TIMING, "clock phase and polarity (PHA, "
                         "POL) are stored: the SSI bus has no clock line");
    }
    if (sbe) {
        out |= (uint64_t)!!(c->chconf & CHCONF_SBPOL) << wl;
    }
    /*
     * HW-VERIFY(mcspi): with DPE0 = DPE1 = 1 (no transmission on either line) the word still takes its time and the peripheral sees 0; with IS on a line the McSPI itself transmits on, it receives its own word; TI: sheet 157 CHCONF IS/DPE0/DPE1 and Figure 12-35 give the lines' roles, silent on both cases; check: DPE0 0, IS 0 on a board with SPIDAT0 open, compare RX with TX.
     */
    if (!drive) {
        out = 0;
    }
    for (int i = nbytes - 1; i >= 0; i--) {
        uint32_t ob = (out >> (8 * i)) & 0xff;
        uint32_t b = ssi_transfer(s->bus, ob);

        if (t) {
            b |= mcspi_target_byte(t, ob);
        }
        rx = (rx << 8) | (loop ? ob : (b & 0xff));
    }
    rx &= mcspi_wl_mask(wl);
    trace_ti_mcspi_word(mcspi_name(s), n, wl, val, rx);
    return rx;
}

/* A word was received on channel n (initiator): store it. */
static void mcspi_receive(TIMcSPIState *s, int n, uint32_t rx)
{
    TIMcSPIChannel *c = &s->ch[n];

    if (mcspi_rxfifo_on(s, n)) {
        uint32_t cap = mcspi_fifo_cap(c);

        if (s->rxfifo_num < cap) {
            s->rxfifo[(s->rxfifo_head + s->rxfifo_num) % cap] = rx;
            s->rxfifo_num++;
        } else {
            mcspi_gerr_once(s, LOG_G_OVERRUN, "RX FIFO overrun");
        }
    } else {
        c->rx = rx;
        c->rxs = true;
        s->irqstatus |= IRQ_RX_FULL(n);
    }
}

static bool mcspi_rx_has_room(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];

    if (mcspi_rxfifo_on(s, n)) {
        return s->rxfifo_num < mcspi_fifo_cap(c);
    }
    return !c->rxs;
}

static void mcspi_word_done(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t wcnt = XFERLEVEL_WCNT(s->xferlevel);

    c->eot = true;
    if (mcspi_fifo_ch(s) == n) {
        s->wcount++;
        if (wcnt && s->wcount == wcnt) {
            s->irqstatus |= IRQ_EOW;
        }
    }
}

/*
 * TURBO applies to channel n: set, and no other channel enabled (TRM
 * 12.1.5.3.3.5.3: with several channels enabled TURBO has no effect).
 *
 * HW-VERIFY(mcspi): turbo mode also works with the RX FIFO: on a receive-only controller channel with MCSPI_CHxCONF.TURBO (bit 19) and FFER (bit 28) set and no other channel enabled, once the RX FIFO is full one more word is clocked in and held in the shift register, and it enters the FIFO at the next MCSPI_RXx read; TI: TRM SPRUJ52E 12.1.5.3.3.5.3 describes turbo mode for the receive register only ('transfers until the shift register and the MCSPI_RX_0/1/2/3 register are full'); silent on TURBO together with the FIFO of 12.1.5.3.6; check: MAIN McSPI0 at 0x02100000, module clock on, SPI0_CLK on a scope (no peripheral needed): MODULCTRL 0x02100128 = 0x00 (controller), XFERLEVEL 0x0210017C = 0, CH0CONF 0x0210012C = 0x100E1390 (FFER, TURBO, receive-only, 8-bit words, CLKD 4), CH0CTRL 0x02100134 = 1, one write of 0 to TX0 0x02100138 if no clock appears, and never read RX0: the model is right if SPICLK stops after 65 words (64 in the FIFO and one held), against 64 with CH0CONF = 0x10061390 (TURBO off), and if 65 reads of RX0 0x0210013C then each find CH0STAT 0x02100130 RXS (bit 0) set
 */
static bool mcspi_turbo(TIMcSPIState *s, int n)
{
    if (!(s->ch[n].chconf & CHCONF_TURBO)) {
        return false;
    }
    for (int i = 0; i < TI_MCSPI_NUM_CH; i++) {
        if (i != n && mcspi_ch_enabled(&s->ch[i])) {
            return false;
        }
    }
    return true;
}

/* The next word to transmit on channel n, if there is one. */
static bool mcspi_tx_pop(TIMcSPIState *s, int n, uint32_t *word)
{
    TIMcSPIChannel *c = &s->ch[n];

    if (mcspi_txfifo_on(s, n)) {
        uint32_t cap = mcspi_fifo_cap(c);

        if (!s->txfifo_num) {
            return false;
        }
        *word = s->txfifo[s->txfifo_head % cap];
        s->txfifo_head = (s->txfifo_head + 1) % cap;
        s->txfifo_num--;
        return true;
    }
    if (!c->tx_full) {
        return false;
    }
    *word = c->tx;
    c->tx_full = false;
    s->irqstatus |= IRQ_TX_EMPTY(n);    /* the TX register emptied */
    return true;
}

static bool mcspi_tx_available(TIMcSPIState *s, int n)
{
    return mcspi_txfifo_on(s, n) ? s->txfifo_num > 0 : s->ch[n].tx_full;
}

/*
 * Whether channel n can be given the shift register now (initiator; TRM
 * 12.1.5.3.3.2 rules 1-3, 12.1.5.3.3.3-4, turbo 12.1.5.3.3.5.3).
 *
 * HW-VERIFY(mcspi): the word is loaded the moment the rules allow it (no FCLK synchronisation delay between the TX write and the first SPICLK edge); TI: 12.1.5.3.3.2 moves the next scheduled channel's freshly written MCSPI_TX into the shift register, silent on the latency; check: scope SPICLK against the TX write.
 * HW-VERIFY(mcspi): a word written to MCSPI_TXx while the channel is disabled is kept and shifted out as soon as the channel is enabled (controller mode, transmit-receive or transmit-only); TI: not established in this pass (TRM SPRUJ52E 12.1.5.3.3.2 describes writes to TX on an enabled channel; reading TX back after a write while disabled is a separate case); check: MCSPI0 (0x02100000; disabled in TI's device tree, so switch the module on first, `k3conf enable device 376`): MODULCTRL 0x02100128 = 0x1, CH0CONF 0x0210012C = 0x000603C0, CH0CTRL 0x02100134 = 0, write TX0 0x02100138 = 0xA5, CH0CTRL = 1, read CH0STAT 0x02100130: the model is right if RXS (bit 0) and EOT (bit 2) are set without another TX0 write (a logic analyser on SPI0_CLK shows the 8 clocks at the enable)
 */
static bool mcspi_ch_ready(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];

    if (!mcspi_ch_enabled(c) || mcspi_halted(s, n)) {
        return false;
    }
    if (mcspi_trm(c) == CHCONF_TRM_RX_ONLY) {
        if (!c->rx_started && !c->tx_full) {
            return false;       /* no dummy word written yet */
        }
        /* TURBO: one more word into the shift register when RX is full */
        return mcspi_rx_has_room(s, n) || (!c->held && mcspi_turbo(s, n));
    }
    if (!mcspi_tx_available(s, n)) {
        return false;
    }
    if (mcspi_trm(c) != CHCONF_TRM_TX_ONLY && !mcspi_rx_has_room(s, n)) {
        /* Rule 3; TURBO lifts it for one word in the shift register */
        return !c->held && mcspi_turbo(s, n);
    }
    return true;
}

/* Load channel n's next word into the shift register: the word starts. */
static void mcspi_word_start(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t word = 0;

    if (mcspi_trm(c) == CHCONF_TRM_RX_ONLY) {
        /* the TX register's content, the dummy word, goes out (TRM) */
        c->tx_full = false;
        c->rx_started = true;
        word = c->tx;
    } else {
        mcspi_tx_pop(s, n, &word);
    }
    c->eot = false;     /* sheet 157 CHSTAT[2]: cleared at the load */
    s->busy = true;
    s->busy_ch = n;
    s->shift_out = word;
    s->shift_end_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      mcspi_word_ns(s, n);
    c->initdly_due = false;
    /*
     * Multi-channel mode (SINGLE 0, 4-pin): SPIEN[n] active for this word
     * only, released at its end, also between back-to-back words of the
     * only enabled channel; FORCE has no effect here (12.1.5.3.3.5.2 Note).
     * The independent test ctrl/multi-no-hold sees it through an n25q128.
     * HW-VERIFY(mcspi): with SINGLE 0 SPIEN[i] goes inactive after every word, also between back-to-back words of one channel and with FORCE 1 written; TI: TRM 12.1.5.3.3.7 "automatic CS generation (the MCSPI_MODULCTRL[0] SINGLE bit set to 0)" with TCS between "CS assertion and first clock edge, or CS removal and last clock edge" (Figure 12-39 shows one word), sheet 157 CHCONF[20] FORCE "Manual SPIEN assertion to keep SPIEN active between SPI words [single channel master mode only]", 12.1.5.3.3.5.2 Note "only when the MCSPI_MODULCTRL[0] SINGLE bit is set to 0x1", TI Linux spi-omap2-mcspi.c omap2_mcspi_prepare_message() takes SINGLE 0 with FORCE 0 only for messages of one-word transfers with a select change after each; none says outright that the line is released between two words of the only enabled channel; check: on the EVM, MCSPI0 with MODULCTRL SINGLE 0, CH0CONF EPOL 1 FORCE 1, send 9Fh 00h 00h 00h to a SPI NOR flash (no ID back) or scope SPIEN0 between the words.
     */
    if (!(s->modulctrl & (MODULCTRL_SINGLE | MODULCTRL_PIN34))) {
        c->word_cs = true;      /* automatic SPIEN, around the word */
        mcspi_update_cs(s, false);
    }
}

/* The word in the shift register ends: the bus exchange and its result. */
static void mcspi_word_end(TIMcSPIState *s)
{
    int n = s->busy_ch;
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t rx = mcspi_shift_word(s, n, s->shift_out);

    if (c->word_cs) {
        c->word_cs = false;
        mcspi_update_cs(s, false);
    }
    s->busy = false;
    s->last_ch = n;
    if (mcspi_trm(c) == CHCONF_TRM_TX_ONLY) {
        c->rx = rx;     /* overwritten; no RXS, no RXn_FULL (TRM) */
    } else if (mcspi_rx_has_room(s, n)) {
        mcspi_receive(s, n, rx);
    } else {
        /* TURBO: the word stays in the shift register until RX is read */
        c->held_rx = rx;
        c->held = true;
        trace_ti_mcspi_turbo_hold(mcspi_name(s), n, rx);
    }
    mcspi_word_done(s, n);
}

/*
 * The arbiter (initiator): with the shift register free, the next enabled
 * channel in the rotation that meets the rules gets it.
 *
 * HW-VERIFY(mcspi): in controller mode TXn_UNDERFLOW is raised for an enabled transmitting channel whose TX register (or FIFO) is empty, and was loaded since its enable, when the arbiter passes it over and gives the shift register to another channel; never while no other channel is scheduled (so not with one channel enabled); TI: 12.1.5.3.3.2 rule 2 raises TXx_UNDERFLOW for a channel whose MCSPI_TX is empty at the moment it gets the shift register, and moves on to the next enabled channel that has data to send; 12.1.5.3.7.1.2 calls the event a warning that does no harm in controller mode; silent on a channel idling alone; check: one channel enabled in controller mode, send one word, wait, read IRQSTATUS TX0_UNDERFLOW.
 */
static void mcspi_schedule(TIMcSPIState *s)
{
    while (!s->busy && mcspi_master_ok_quiet(s)) {
        int pick = -1;

        for (int i = 1; i <= TI_MCSPI_NUM_CH; i++) {
            int n = (s->last_ch + i) % TI_MCSPI_NUM_CH;

            if (mcspi_ch_ready(s, n)) {
                pick = n;
                break;
            }
        }
        if (pick < 0 || !mcspi_master_ok(s)) {
            return;
        }
        for (int i = 1; i <= TI_MCSPI_NUM_CH; i++) {
            int n = (s->last_ch + i) % TI_MCSPI_NUM_CH;
            TIMcSPIChannel *c = &s->ch[n];

            if (n == pick) {
                break;
            }
            if (mcspi_ch_enabled(c) && !mcspi_halted(s, n) &&
                mcspi_trm(c) != CHCONF_TRM_RX_ONLY && c->tx_loaded &&
                !mcspi_tx_available(s, n)) {
                s->irqstatus |= IRQ_TX_UNDERFLOW(n);
            }
        }
        mcspi_word_start(s, pick);
        if (s->bit_timing) {
            timer_mod(s->shift_timer, s->shift_end_ns);
            return;
        }
        mcspi_word_end(s);
    }
}

static void mcspi_shift_timer(void *opaque)
{
    TIMcSPIState *s = opaque;

    if (!s->busy) {
        return;
    }
    mcspi_word_end(s);
    mcspi_update(s);
    mcspi_schedule(s);
    mcspi_update(s);
}

/* ---- target (peripheral) side ---- */

static bool mcspi_target_selected(TIMcSPIState *t)
{
    TIMcSPIChannel *c = &t->ch[0];
    unsigned slv = extract32(c->chconf, CHCONF_SPIENSLV_SHIFT, 2);
    bool active_level = !(c->chconf & CHCONF_EPOL);

    if (!mcspi_target_mode(t) || mcspi_systest(t) || !mcspi_ch_enabled(c)) {
        return false;
    }
    if (t->modulctrl & MODULCTRL_PIN34) {
        return true;
    }
    if (t->link_from && !mcspi_link(t->link_from)) {
        return false;   /* on its pins: nothing drives SPIEN in QEMU */
    }
    return !!(t->spien_in & BIT(slv)) == active_level;
}

static void mcspi_target_update_select(TIMcSPIState *t)
{
    bool sel = mcspi_target_selected(t);

    if (sel == t->t_selected) {
        return;
    }
    t->t_selected = sel;
    /*
     * HW-VERIFY(mcspi): a word cut short by SPIEN going inactive is dropped whole (nothing reaches RX0, no event); TI: 12.1.5.3.4.1 gives SPIEN as the word's frame in 4-pin target mode, silent on a short frame; check: an initiator that releases SPIEN after 4 of 8 bits, then read the target's CH0STAT and RX0.
     */
    if (t->t_bytes) {
        mcspi_gerr_once(t, LOG_G_PARTIAL, "target: select went inactive "
                        "inside a word: the partial word is dropped");
    }
    t->t_bytes = 0;
    t->t_shift_rx = 0;
}

/* The link's SPIEN[n] input of a target McSPI changed. */
static void mcspi_target_spien(TIMcSPIState *t, int n, bool level)
{
    t->spien_in = deposit32(t->spien_in, n, 1, level);
    mcspi_target_update_select(t);
}

static void mcspi_target_load(TIMcSPIState *t)
{
    TIMcSPIChannel *c = &t->ch[0];
    uint32_t word;

    if (!mcspi_tx_pop(t, 0, &word)) {
        /* nothing new: the old content goes out (TRM 12.1.5.3.4) */
        if (c->tx_loaded) {
            t->irqstatus |= IRQ_TX_UNDERFLOW(0);
        }
        if (mcspi_txfifo_on(t, 0)) {
            /*
             * TRM 12.1.5.3.7.2.2: with the FIFO, the word sent on an
             * underflow is old FIFO content, not the last word written:
             * the entry at the read pointer, which stays where it is.
             *
             * HW-VERIFY(mcspi): the word a peripheral sends on a TX FIFO underflow is the entry at the FIFO read pointer (the word written one FIFO-depth earlier, or 0 if that entry was never written since power-on), and the read pointer does not move; TI: 12.1.5.3.7.2.2 says the word sent is stale FIFO content (a word sent before, or a dummy after a FIFO reset) rather than the newest word written, silent on which entry and on the dummy value; check: MCU_MCSPI1 as peripheral with FFEW, WL 8, write 0x11..0x14, let the controller clock 5 words, compare the 5th with 0x11 and with 0x14.
             */
            word = t->txfifo[t->txfifo_head % mcspi_fifo_cap(c)];
        } else {
            word = c->tx;
        }
    }
    t->t_shift_tx = word;
    c->eot = false;
}

static void mcspi_target_receive(TIMcSPIState *t, uint32_t rx)
{
    TIMcSPIChannel *c = &t->ch[0];

    if (mcspi_rxfifo_on(t, 0)) {
        uint32_t cap = mcspi_fifo_cap(c);

        if (t->rxfifo_num < cap) {
            t->rxfifo[(t->rxfifo_head + t->rxfifo_num) % cap] = rx;
            t->rxfifo_num++;
        } else {
            /*
             * HW-VERIFY(mcspi): a target's word arriving with the RX FIFO full replaces the newest entry; TI: 12.1.5.3.7.2.4 "the MCSPI_RX register is always overwritten", with the FIFO silent on which entry; check: overflow a target FIFO with a counting pattern and read it back.
             */
            t->rxfifo[(t->rxfifo_head + cap - 1) % cap] = rx;
            t->irqstatus |= IRQ_RX0_OVERFLOW;
        }
    } else {
        if (c->rxs) {
            t->irqstatus |= IRQ_RX0_OVERFLOW;
        }
        c->rx = rx;
        c->rxs = true;
        t->irqstatus |= IRQ_RX_FULL(0);
    }
}

/* One byte from the linked initiator; returns the target's byte. */
static uint32_t mcspi_target_byte(TIMcSPIState *t, uint32_t in)
{
    TIMcSPIChannel *c = &t->ch[0];
    unsigned wl, nbytes;
    bool drive, loop;
    uint32_t out;

    if (!t->t_selected || mcspi_halted(t, 0)) {
        return 0;
    }
    wl = mcspi_wl(c);
    nbytes = DIV_ROUND_UP(wl, 8);
    drive = !(c->chconf & CHCONF_DPE0) || !(c->chconf & CHCONF_DPE1);
    loop = !(c->chconf & ((c->chconf & CHCONF_IS) ? CHCONF_DPE1
                                                  : CHCONF_DPE0));
    if (t->t_bytes == 0) {
        mcspi_target_load(t);
    }
    out = drive ? (t->t_shift_tx & mcspi_wl_mask(wl)) >>
                  (8 * (nbytes - 1 - t->t_bytes)) & 0xff : 0;
    t->t_shift_rx = (t->t_shift_rx << 8) | (loop ? out : (in & 0xff));
    if (++t->t_bytes == nbytes) {
        uint32_t rx = t->t_shift_rx & mcspi_wl_mask(wl);

        trace_ti_mcspi_target_word(mcspi_name(t), wl, t->t_shift_tx, rx);
        mcspi_target_receive(t, rx);
        mcspi_word_done(t, 0);
        t->t_bytes = 0;
        t->t_shift_rx = 0;
    }
    mcspi_update(t);
    return out;
}

/* ---- register access ---- */

static uint32_t mcspi_fifo_rx_pop(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t cap = mcspi_fifo_cap(c);
    uint32_t val;

    if (!s->rxfifo_num) {
        return 0;
    }
    val = s->rxfifo[s->rxfifo_head % cap];
    s->rxfifo_head = (s->rxfifo_head + 1) % cap;
    s->rxfifo_num--;
    s->rx_need -= MIN(s->rx_need, mcspi_bpw(c));
    s->rx_req = false;
    return val;
}

/* After an RX read on channel n: the held word, then more words. */
static void mcspi_after_rx_read(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];

    if (c->held && mcspi_rx_has_room(s, n)) {
        c->held = false;
        mcspi_receive(s, n, c->held_rx);
    }
    mcspi_schedule(s);
}

/*
 * Words per access with MODULCTRL.MOA (TRM 12.1.5.3.6.4), else 1.
 *
 * HW-VERIFY(mcspi): the first word of a multiple-word access is in the low bits of the 32-bit value; TI: 12.1.5.3.6.4 gives 4 or 2 words per access, silent on their order; check: MOA, 8-bit words, write TX 04030201h and look at the first byte on the bus.
 */
static unsigned mcspi_moa_words(TIMcSPIState *s, int n, unsigned size)
{
    TIMcSPIChannel *c = &s->ch[n];
    unsigned wl = mcspi_wl(c);

    if (!(s->modulctrl & MODULCTRL_MOA) || mcspi_fifo_ch(s) != n ||
        wl > 16) {
        return 1;
    }
    if (size != 4) {
        mcspi_gerr_once(s, LOG_G_SUBWORD, "MOA needs 32-bit accesses to "
                        "the FIFO data registers");
        return 1;
    }
    return wl <= 8 ? 4 : 2;
}

static uint32_t mcspi_read_rx(TIMcSPIState *s, int n, unsigned size,
                              bool daf)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t val = 0;

    if (mcspi_target_mode(s) && n != 0) {
        return c->rx;   /* not used: "has no effect" (TRM 12.1.5.3.4.1) */
    }
    if (mcspi_rxfifo_on(s, n)) {
        unsigned k = mcspi_moa_words(s, n, size), bpw = mcspi_bpw(c);

        if ((s->modulctrl & MODULCTRL_FDAA) && !daf) {
            mcspi_gerr_once(s, LOG_G_FDAA, "FDAA set: the FIFO channel's "
                            "data are in DAFTX/DAFRX, RXn/TXn not used");
            return 0;
        }
        for (unsigned i = 0; i < k; i++) {
            val |= mcspi_fifo_rx_pop(s, n) << (8 * bpw * i);
        }
    } else {
        val = c->rx;
        c->rxs = false;
    }
    mcspi_dma_served(s, n, true);
    mcspi_after_rx_read(s, n);
    return val;
}

static void mcspi_write_tx(TIMcSPIState *s, int n, uint32_t val,
                           unsigned size, bool daf)
{
    TIMcSPIChannel *c = &s->ch[n];

    if (mcspi_target_mode(s) && n != 0) {
        /* In target mode only channel 0's registers take writes
         * (TRM 12.1.5.3.4.1 Note) */
        return;
    }
    if (mcspi_txfifo_on(s, n)) {
        unsigned k = mcspi_moa_words(s, n, size), bpw = mcspi_bpw(c);
        uint32_t cap = mcspi_fifo_cap(c);

        if ((s->modulctrl & MODULCTRL_FDAA) && !daf) {
            mcspi_gerr_once(s, LOG_G_FDAA, "FDAA set: the FIFO channel's "
                            "data are in DAFTX/DAFRX, RXn/TXn not used");
            return;
        }
        for (unsigned i = 0; i < k; i++) {
            uint32_t w = k == 1 ? val :
                         extract32(val, 8 * bpw * i, 8 * bpw);

            if (s->txfifo_num < cap) {
                s->txfifo[(s->txfifo_head + s->txfifo_num) % cap] = w;
                s->txfifo_num++;
            } else {
                mcspi_gerr_once(s, LOG_G_OVERRUN, "TX FIFO overrun");
            }
            s->tx_need -= MIN(s->tx_need, bpw);
        }
        s->tx_req = false;
        c->tx = val;
        c->tx_loaded = true;
        mcspi_dma_served(s, n, false);
        mcspi_schedule(s);
        return;
    }
    c->tx = val;
    c->tx_loaded = true;
    mcspi_dma_served(s, n, false);
    /*
     * Controller receive-only: the dummy word that starts reception (TRM
     * 12.1.5.3.3.4: one write is enough for any number of words). Linux
     * writes it after enabling the channel; written before, it starts
     * the channel's reception at the enable.
     */
    c->tx_full = true;
    mcspi_schedule(s);
}

static uint32_t mcspi_chstat(TIMcSPIState *s, int n)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t v = 0;

    if (mcspi_rxfifo_on(s, n)) {
        if (s->rxfifo_num) {
            v |= CHSTAT_RXS;
        } else {
            v |= CHSTAT_RXFFE;
        }
        if (s->rxfifo_num == mcspi_fifo_cap(c)) {
            v |= CHSTAT_RXFFF;
        }
    } else if (c->rxs) {
        v |= CHSTAT_RXS;
    }
    if (mcspi_txfifo_on(s, n)) {
        if (!s->txfifo_num) {
            v |= CHSTAT_TXFFE;
        }
        if (s->txfifo_num == mcspi_fifo_cap(c)) {
            v |= CHSTAT_TXFFF;
        }
        if (mcspi_ch_enabled(c) && s->txfifo_num < mcspi_fifo_cap(c)) {
            v |= CHSTAT_TXS;
        }
    } else if (mcspi_ch_enabled(c) && !c->tx_full) {
        v |= CHSTAT_TXS;
    }
    if (c->eot) {
        v |= CHSTAT_EOT;
    }
    return v;
}

static void mcspi_soft_reset(TIMcSPIState *s)
{
    s->irqstatus = 0;
    s->irqenable = 0;
    s->wakeupenable = 0;
    s->syst = 0;
    s->modulctrl = MODULCTRL_RESET;
    s->xferlevel = 0;
    for (int n = 0; n < TI_MCSPI_NUM_CH; n++) {
        TIMcSPIChannel *c = &s->ch[n];

        c->chconf = CHCONF_RESET;
        c->chctrl = 0;
        c->tx = 0;
        c->rx = 0;
        c->rxs = false;
        c->tx_full = false;
        c->eot = false;
        c->held = false;
        c->held_rx = 0;
        c->rx_started = false;
        c->tx_loaded = false;
        c->word_cs = false;
        c->initdly_due = false;
    }
    timer_del(s->shift_timer);
    s->busy = false;
    s->busy_ch = 0;
    s->last_ch = TI_MCSPI_NUM_CH - 1;   /* the rotation starts at 0 */
    s->shift_out = 0;
    s->shift_end_ns = 0;
    mcspi_fifo_reset(s);
    s->t_bytes = 0;
    s->t_shift_rx = 0;
    s->t_shift_tx = 0;
    s->unimp_logged = 0;
    s->gerr_logged = 0;
    s->rxfifo_flush_logged = false;
    mcspi_update_cs(s, false);
    mcspi_target_update_select(s);
    mcspi_update(s);
}

static void mcspi_log_pm(TIMcSPIState *s)
{
    mcspi_unimp_once(s, LOG_U_PM, "wake-up, autoidle, clock-activity and "
                     "HL_SYSCONFIG.FREEEMU settings are stored: no "
                     "debug-suspend request reaches the model");
}

static uint32_t mcspi_xferlevel_read(TIMcSPIState *s)
{
    int n = mcspi_fifo_ch(s);

    /* Reading back gives the index of the word being transferred now */
    if (n >= 0 && mcspi_ch_enabled(&s->ch[n]) && s->wcount) {
        return deposit32(s->xferlevel, 16, 16, s->wcount);
    }
    return s->xferlevel;
}

/* The McSPI at the other end of the internal link, if the link is on. */
static TIMcSPIState *mcspi_peer(TIMcSPIState *s)
{
    if (s->link) {
        return mcspi_link(s);
    }
    return s->link_from && mcspi_link(s->link_from) == s ? s->link_from : NULL;
}

/*
 * The line levels a McSPI in system test mode puts on the internal link
 * (sheet 157 MCSPI_SYST): the SYST bits whose direction is output; the
 * same bit positions, 0 where it does not drive.
 */
static uint32_t mcspi_syst_out(TIMcSPIState *s)
{
    uint32_t v = 0;

    if (!s || !mcspi_systest(s)) {
        return 0;
    }
    if (!(s->syst & SYST_SPIENDIR)) {
        v |= s->syst & (SYST_SPIEN_MASK | SYST_SPICLK);
    }
    if (!(s->syst & SYST_SPIDATDIR0)) {
        v |= s->syst & SYST_SPIDAT0;
    }
    if (!(s->syst & SYST_SPIDATDIR1)) {
        v |= s->syst & SYST_SPIDAT1;
    }
    return v;
}

/* The SYST bits whose direction is input, for the value @syst. */
static uint32_t mcspi_syst_in_mask(uint32_t syst)
{
    return ((syst & SYST_SPIENDIR) ? SYST_SPIEN_MASK | SYST_SPICLK : 0) |
           ((syst & SYST_SPIDATDIR0) ? SYST_SPIDAT0 : 0) |
           ((syst & SYST_SPIDATDIR1) ? SYST_SPIDAT1 : 0);
}

/*
 * SYST read: a line bit whose direction is input "returns the value on
 * the line": what the McSPI on the internal link drives there in system
 * test mode (SPICLK, SPIDAT[0], SPIDAT[1] wire to wire; a target's SPIEN
 * inputs also see the initiator's functional select levels), 0 for a line
 * nothing drives (the pins: nothing is connected to them in QEMU).
 */
static uint32_t mcspi_syst_read(TIMcSPIState *s)
{
    uint32_t in = mcspi_syst_in_mask(s->syst);
    uint32_t lines = mcspi_syst_out(mcspi_peer(s));

    if (s->link_from && mcspi_peer(s)) {
        lines = (lines & ~SYST_SPIEN_MASK) | (s->spien_in & SYST_SPIEN_MASK);
    }
    return (s->syst & ~in) | (lines & in);
}

/*
 * The DAF registers' channel: FDAA set and the FIFO channel enabled.
 *
 * HW-VERIFY(mcspi): DAFRX gives the FIFO's data when the channel has FFER (the receive FIFO); TI: sheet 157 MCSPI_DAFRX applies only with MCSPI_MODULCTRL[FDAA] = 1 and exactly one enabled channel having MCSPI_CH[i]CONF[FFEW] set, FFEW there read as a slip for FFER; check: FDAA, FFER only, receive, read DAFRX.
 */
static int mcspi_daf_ch(TIMcSPIState *s, uint32_t dir)
{
    int n = mcspi_fifo_ch(s);

    if (!(s->modulctrl & MODULCTRL_FDAA) || n < 0 ||
        !mcspi_ch_enabled(&s->ch[n]) || !(s->ch[n].chconf & dir)) {
        return -1;
    }
    return n;
}

static uint32_t ti_mcspi_read32(TIMcSPIState *s, hwaddr addr, unsigned size)
{
    uint32_t val = 0;
    int n;

    switch (addr) {
    case HL_REV:
        val = HL_REV_VAL;
        break;
    case HL_HWINFO:
        val = HL_HWINFO_VAL;
        break;
    case HL_SYSCONFIG:
        val = s->hl_sysconfig;
        break;
    case MCSPI_REVISION:
        val = REVISION_VAL;
        break;
    case MCSPI_SYSCONFIG:
        val = s->sysconfig;
        break;
    case MCSPI_SYSSTATUS:
        /* HW-VERIFY(mcspi): MCSPI_SYSSTATUS.RESETDONE reads 1 at every read: a SYSCONFIG.SOFTRESET or HL_SYSCONFIG.SOFTRESET is complete, with SOFTRESET reading 0, by the next register access; TI: workbook sheet MCSPI0 SYSCONFIG[1] and SYSSTATUS[0]: RESETDONE reads 1 when the reset is done, no duration given (U-Boot omap3_spi.c polls it); check: MCSPI0 (0x02100000; disabled in TI's device tree, so switch the module on first, `k3conf enable device 376`): with JTAG or a small program write SYSCONFIG 0x02100110 = 0x2 and read SYSSTATUS 0x02100114 in the next bus access: the model is right if bit 0 already reads 1 (a 0 seen first only means software must poll, as U-Boot does) */
        val = 1;    /* RESETDONE: reset is instantaneous */
        break;
    case MCSPI_IRQSTATUS:
        val = s->irqstatus;
        break;
    case MCSPI_IRQENABLE:
        val = s->irqenable;
        break;
    case MCSPI_WAKEUPENABLE:
        val = s->wakeupenable;
        break;
    case MCSPI_SYST:
        val = mcspi_syst_read(s);
        break;
    case MCSPI_MODULCTRL:
        val = s->modulctrl;
        break;
    case MCSPI_CH0CONF ... MCSPI_CH_END - 1: {
        TIMcSPIChannel *c;

        n = (addr - MCSPI_CH0CONF) / MCSPI_CH_STRIDE;
        c = &s->ch[n];
        switch ((addr - MCSPI_CH0CONF) % MCSPI_CH_STRIDE) {
        case CH_CONF:
            val = c->chconf;
            break;
        case CH_STAT:
            val = mcspi_chstat(s, n);
            break;
        case CH_CTRL:
            val = c->chctrl;
            break;
        case CH_TX:
            val = c->tx;
            break;
        case CH_RX:
            val = mcspi_read_rx(s, n, size, false);
            break;
        }
        break;
    }
    case MCSPI_XFERLEVEL:
        val = mcspi_xferlevel_read(s);
        break;
    case MCSPI_DAFTX:
        n = mcspi_daf_ch(s, CHCONF_FFEW);
        val = n >= 0 ? s->ch[n].tx : 0;
        break;
    case MCSPI_DAFRX:
        n = mcspi_daf_ch(s, CHCONF_FFER);
        val = n >= 0 ? mcspi_read_rx(s, n, size, true) : 0;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcspi: read of reserved offset "
                      "0x%" HWADDR_PRIx "\n", addr);
        break;
    }
    return val;
}

static uint64_t ti_mcspi_read(void *opaque, hwaddr addr, unsigned size)
{
    TIMcSPIState *s = opaque;
    unsigned shift = (addr & 3) * 8;
    uint32_t val = ti_mcspi_read32(s, addr & ~3ULL, size);

    mcspi_update(s);
    val >>= shift;
    if (size < 4) {
        val &= (1u << (8 * size)) - 1;
    }
    trace_ti_mcspi_read(mcspi_name(s), addr, val);
    return val;
}

static void mcspi_write_chconf(TIMcSPIState *s, int n, uint32_t val)
{
    TIMcSPIChannel *c = &s->ch[n];
    uint32_t mask = n ? CHCONF_MASK_CH123 : CHCONF_MASK;
    int fifo_before = mcspi_fifo_ch(s);
    uint32_t diff = (val ^ c->chconf) & mask;
    bool had_words = mcspi_rxfifo_on(s, n) && s->rxfifo_num;

    /*
     * The FIFO's capacity in words follows WL and FFEW: words already in
     * it would be read back garbled, so a change of either with words in
     * the RX FIFO flushes it (chosen). The pointers reset when the FIFO
     * configuration changes (TRM 12.1.5.3.6).
     *
     * HW-VERIFY(mcspi): a change of MCSPI_CHxCONF.WL or FFEW on the channel that owns the RX FIFO, with words still in the FIFO, empties the FIFO (the words are lost); TI: silent (TRM SPRUJ52E 12.1.5.3.6 describes the FIFO and its reset on channel enable, not a word length change with data in it); check: MCSPI0 (0x02100000; disabled in TI's device tree, so switch the module on first, `k3conf enable device 376`): MODULCTRL 0x02100128 = 0x1, XFERLEVEL 0x0210017C = 0, CH0CONF 0x0210012C = 0x100613C0 (receive-only, FFER, 8 bits), CH0CTRL 0x02100134 = 1, one dummy write to TX0 0x02100138, wait until CH0STAT 0x02100130 shows RXFFF (bit 6), CH0CTRL = 0, CH0CONF = 0x100617C0 (16 bits), read CH0STAT: the model is right if RXFFE (bit 5) reads 1; if words are still there, read RX0 0x0210013C to see how the hardware returns them
     */
    if (had_words && (diff & (CHCONF_WL_MASK | CHCONF_FFEW)) &&
        !s->rxfifo_flush_logged) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: channel %d: CHCONF's WL "
                      "or FFEW changed with %u words in the RX FIFO: "
                      "FIFO flushed\n", __func__, n, s->rxfifo_num);
        s->rxfifo_flush_logged = true;
    }
    c->chconf = (c->chconf & ~mask) | (val & mask);
    if (extract32(c->chconf, CHCONF_WL_SHIFT, 5) < 3) {
        mcspi_gerr_once(s, LOG_G_WL, "CHCONF.WL 0-2 is reserved: 4-bit "
                        "words are used");
    }
    if ((diff & (CHCONF_FFER | CHCONF_FFEW)) ||
        mcspi_fifo_ch(s) != fifo_before) {
        mcspi_fifo_reset(s);
    } else if ((diff & CHCONF_WL_MASK) && mcspi_fifo_ch(s) == n) {
        s->rxfifo_head = 0;
        s->rxfifo_num = 0;
        s->txfifo_head = 0;
        s->txfifo_num = 0;
    }
    mcspi_update_cs(s, false);
    mcspi_target_update_select(s);
    mcspi_schedule(s);
}

static void mcspi_write_chctrl(TIMcSPIState *s, int n, uint32_t val)
{
    TIMcSPIChannel *c = &s->ch[n];
    bool was = mcspi_ch_enabled(c);

    c->chctrl = val & CHCTRL_MASK;
    if (!was && mcspi_ch_enabled(c)) {
        /*
         * HW-VERIFY(mcspi): enabling a channel (MCSPI_CHxCTRL.EN 0 to 1) clears CHxSTAT.RXS and EOT, so a received word left unread in MCSPI_RXx before the channel was disabled is gone; TI: not established in this pass (TRM SPRUJ52E 12.1.5.3.6 has the FIFO pointers reset when the channel is enabled; nothing found for the RX register without the FIFO); check: MCSPI0 (0x02100000; disabled in TI's device tree, so switch the module on first, `k3conf enable device 376`): MODULCTRL 0x02100128 = 0x1, CH0CONF 0x0210012C = 0x000603C0, CH0CTRL 0x02100134 = 1, write TX0 0x02100138 = 0xA5, read CH0STAT 0x02100130 (RXS bit 0 set), do not read RX0, CH0CTRL = 0, CH0CTRL = 1, read CH0STAT: the model is right if RXS reads 0
         */
        c->rxs = false;
        c->eot = false;
        c->held = false;
        c->rx_started = false;
        c->tx_loaded = false;
        c->initdly_due = true;
        if (mcspi_fifo_ch(s) == n) {
            mcspi_fifo_reset(s);   /* TRM: pointers reset at the enable */
        }
        /* TRM: enabling raises TXn_EMPTY, but not in controller RX-only */
        if (mcspi_target_mode(s) || mcspi_trm(c) != CHCONF_TRM_RX_ONLY) {
            if (!mcspi_txfifo_on(s, n)) {
                s->irqstatus |= IRQ_TX_EMPTY(n);
            }
        }
        if (n == 0) {
            s->t_bytes = 0;
            s->t_shift_rx = 0;
        }
        mcspi_trace_clock(s, n);
        mcspi_update_cs(s, false);
        mcspi_target_update_select(s);
        mcspi_fifo_events(s);
        mcspi_schedule(s);
    } else if (was && !mcspi_ch_enabled(c)) {
        mcspi_update_cs(s, false);
        mcspi_target_update_select(s);
    }
}

static void ti_mcspi_write32(TIMcSPIState *s, hwaddr addr, uint32_t val,
                             unsigned size)
{
    int n;

    switch (addr) {
    case HL_SYSCONFIG:
        if (val & HL_SYSCONFIG_SOFTRESET) {
            /*
             * The whole module, HL_SYSCONFIG and SYSCONFIG too, to the
             * reset values: the write's other bits are lost.
             *
             * HW-VERIFY(mcspi): HL_SYSCONFIG.SOFTRESET resets SYSCONFIG and HL_SYSCONFIG too; TI: sheet 157 HL_SYSCONFIG[0] "Software reset [Optional]", 12.1.5.3.2 names only SYSCONFIG.SOFTRESET ("all but SYSCONFIG"); check: write SYSCONFIG 308h, HL_SYSCONFIG 5h, read both back.
             */
            mcspi_soft_reset(s);
            s->sysconfig = SYSCONFIG_RESET;
            s->hl_sysconfig = HL_SYSCONFIG_RESET;
            break;
        }
        s->hl_sysconfig = val & HL_SYSCONFIG_MASK;
        if (s->hl_sysconfig & ~HL_SYSCONFIG_IDLEMODE) {
            mcspi_log_pm(s);
        }
        break;
    case MCSPI_SYSCONFIG:
        /* SOFTRESET resets everything but SYSCONFIG itself (TRM) */
        if (val & SYSCONFIG_SOFTRESET) {
            mcspi_soft_reset(s);
        }
        s->sysconfig = val & SYSCONFIG_MASK;
        if (s->sysconfig != SYSCONFIG_RESET) {
            mcspi_log_pm(s);
        }
        break;
    case MCSPI_IRQSTATUS:
        /* HW-VERIFY(mcspi): MCSPI_IRQSTATUS bits are write-1-to-clear: writing 1 to a set bit clears it and writing 0 leaves it; TI: TRM SPRUJ52E 12.1.5.3.7.3 step 3 and 12.1.5.3.7.4 say the status is cleared by writing 1, while the register workbook sheet MCSPI0 marks the bits R/W1TS (write 1 to set); the model follows the TRM text and TI Linux spi-omap2-mcspi.c (clears EOW by writing it); check: MCSPI0 (0x02100000; disabled in TI's device tree, so switch the module on first, `k3conf enable device 376`): devmem2 writes MODULCTRL 0x02100128 = 0x1, CH0CONF 0x0210012C = 0x000603C0, CH0CTRL 0x02100134 = 0x1, read IRQSTATUS 0x02100118 (bit 0 TX0_EMPTY set), write 0x0 and read (still set), write 0x1 and read: the model is right if bit 0 then reads 0 */
        /* Status bits clear only while SSB is 0 */
        if (!(s->syst & SYST_SSB)) {
            s->irqstatus &= ~(val & IRQ_MASK);
        }
        break;
    case MCSPI_IRQENABLE:
        s->irqenable = val & IRQ_MASK;
        break;
    case MCSPI_WAKEUPENABLE:
        s->wakeupenable = val & 1;
        break;
    case MCSPI_SYST: {
        /* HW-VERIFY(mcspi): a SYST line bit whose direction bit is input in the value being written keeps its stored value (the direction written in the same access applies), and the line bits read the lines in any mode; TI: sheet 157 MCSPI_SYST SPIDAT_n/SPICLK/SPIEN_n: with the direction input, the bit reads the line and ignores writes; silent on a direction change in the same write and on MODULCTRL.SYSTEM_TEST = 0; check: write SYST 330h (both data directions input, both data bits 1), then 030h, read back 030h or 000h. */
        uint32_t in = mcspi_syst_in_mask(val);

        s->syst = ((val & ~in) | (s->syst & in)) & SYST_MASK;
        /*
         * HW-VERIFY(mcspi): SYST.SSB sets and holds every IRQSTATUS bit whether or not MODULCTRL.SYSTEM_TEST is set; TI: sheet 157 MCSPI_SYST[11]: a 1 written sets every status bit, with no condition given, while the register's own text puts it to use in system test (SYSTEST) mode: silent on SSB outside that mode; check: with SYSTEM_TEST 0 write SYST 800h and read IRQSTATUS (0003777Fh if so).
         */
        if (mcspi_systest(s)) {
            if (s->syst & SYST_WAKD) {
                mcspi_unimp_once(s, LOG_U_SYST, "system test: SWAKEUP "
                                 "(SYST.WAKD) is stored: this SoC does not "
                                 "connect the wake-up (TRM 5.5.25.1)");
            }
            mcspi_update_cs(s, false);
        }
        break;
    }
    case MCSPI_MODULCTRL:
        s->modulctrl = val & MODULCTRL_MASK;
        if (mcspi_target_mode(s)) {
            /*
             * Only channel 0 can be enabled in peripheral mode (TRM
             * 12.1.5.3.4.1).
             *
             * HW-VERIFY(mcspi): setting MODULCTRL.MS with channel 1, 2 or 3 enabled (EN = 1, set in controller mode) disables it: CHxCTRL.EN reads 0 and stays 0 when MS goes back to 0; TI: 12.1.5.3.4.1 "Only channel 0 can be enabled in peripheral mode" and its Note (writes to channels 1-3 have no effect), silent on a channel enabled before MS was set; check: MCSPI0 with MS 0, CH1CTRL = 1, MODULCTRL = 0x4, read CH1CTRL, MODULCTRL = 0, read CH1CTRL again.
             */
            for (n = 1; n < TI_MCSPI_NUM_CH; n++) {
                s->ch[n].chctrl &= ~CHCTRL_EN;
            }
        }
        mcspi_update_cs(s, false);
        mcspi_target_update_select(s);
        mcspi_schedule(s);
        break;
    case MCSPI_CH0CONF ... MCSPI_CH_END - 1:
        n = (addr - MCSPI_CH0CONF) / MCSPI_CH_STRIDE;
        switch ((addr - MCSPI_CH0CONF) % MCSPI_CH_STRIDE) {
        case CH_CONF:
            mcspi_write_chconf(s, n, val);
            break;
        case CH_CTRL:
            if (mcspi_target_mode(s) && n != 0) {
                /*
                 * "Only channel 0 can be enabled in peripheral mode";
                 * "writing to a channel register other than channel 0
                 * has no effect" (TRM 12.1.5.3.4.1 and its Note,
                 * 12.1.5.4.1.1.8.1): EN stays 0, no TXn_EMPTY.
                 */
                break;
            }
            mcspi_write_chctrl(s, n, val);
            break;
        case CH_TX:
            mcspi_write_tx(s, n, val, size, false);
            break;
        default:
            qemu_log_mask(LOG_GUEST_ERROR, "ti-mcspi: write to read-only "
                          "offset 0x%" HWADDR_PRIx "\n", addr);
            break;
        }
        break;
    case MCSPI_XFERLEVEL:
        s->xferlevel = val;
        /*
         * TRM 12.1.5.3.7.1.4 (controller), 12.1.5.3.7.2.5 (peripheral):
         * after EOW the FIFO channel stays halted until WCNT is loaded
         * again or the channel is enabled again: loading it restarts the
         * word count.
         */
        /* HW-VERIFY(mcspi): every MCSPI_XFERLEVEL write restarts the word count of the FIFO channel (WCNT words more before the next EOW and halt), whether or not the WCNT value changes, also while words are still under way; TI: TRM SPRUJ52E 12.1.5.3.7.1.4 and 12.1.5.3.7.2.5 say the halted channel waits until WCNT is reloaded or the channel re-enabled, silent on a write that keeps the value or comes before the halt; check: MCSPI0 (0x02100000, module on with `k3conf enable device 376`), single controller, XFERLEVEL 0x0210017C = 0x00020000 (WCNT 2), CH0CONF 0x0210012C = 0x180603C0 (FFER, FFEW, 8 bits), CH0CTRL 0x02100134 = 1, three writes of TX0 0x02100138: CH0STAT 0x02100130 bit 3 TXFFE reads 0 (one word waits); write XFERLEVEL = 0x00020000 again: the model is right if TXFFE then reads 1 */
        s->wcount = 0;
        mcspi_fifo_events(s);
        mcspi_schedule(s);
        break;
    case MCSPI_DAFTX:
        n = mcspi_daf_ch(s, CHCONF_FFEW);
        if (n >= 0) {
            mcspi_write_tx(s, n, val, size, true);
        }
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcspi: write to reserved or "
                      "read-only offset 0x%" HWADDR_PRIx "\n", addr);
        break;
    }
}

/* The stored value a sub-word write merges into (no side effects). */
static bool mcspi_merge_base(TIMcSPIState *s, hwaddr addr, uint32_t *v)
{
    switch (addr) {
    case HL_SYSCONFIG:
        *v = s->hl_sysconfig;
        return true;
    case MCSPI_SYSCONFIG:
        *v = s->sysconfig;
        return true;
    case MCSPI_IRQENABLE:
        *v = s->irqenable;
        return true;
    case MCSPI_WAKEUPENABLE:
        *v = s->wakeupenable;
        return true;
    case MCSPI_SYST:
        *v = s->syst;
        return true;
    case MCSPI_MODULCTRL:
        *v = s->modulctrl;
        return true;
    case MCSPI_XFERLEVEL:
        *v = s->xferlevel;
        return true;
    case MCSPI_CH0CONF ... MCSPI_CH_END - 1: {
        int n = (addr - MCSPI_CH0CONF) / MCSPI_CH_STRIDE;

        switch ((addr - MCSPI_CH0CONF) % MCSPI_CH_STRIDE) {
        case CH_CONF:
            *v = s->ch[n].chconf;
            return true;
        case CH_CTRL:
            *v = s->ch[n].chctrl;
            return true;
        }
        return false;
    }
    }
    return false;   /* W1C, data and read-only registers: bytes as given */
}

static void ti_mcspi_write(void *opaque, hwaddr addr, uint64_t val64,
                           unsigned size)
{
    TIMcSPIState *s = opaque;
    hwaddr reg = addr & ~3ULL;
    unsigned shift = (addr & 3) * 8;
    uint32_t val = val64;

    trace_ti_mcspi_write(mcspi_name(s), addr, val);
    if (size < 4) {
        uint32_t mask = ((1u << (8 * size)) - 1) << shift;
        uint32_t base;

        val = (val << shift) & mask;
        if (mcspi_merge_base(s, reg, &base)) {
            val |= base & ~mask;
        } else if (shift && (reg == MCSPI_DAFTX ||
                             ((reg >= MCSPI_CH0CONF && reg < MCSPI_CH_END) &&
                              (reg - MCSPI_CH0CONF) % MCSPI_CH_STRIDE ==
                              CH_TX))) {
            mcspi_gerr_once(s, LOG_G_SUBWORD, "sub-word write to a TX data "
                            "register not at its offset 0: ignored");
            return;
        }
    }
    ti_mcspi_write32(s, reg, val, size);
    mcspi_update(s);
}

static const MemoryRegionOps ti_mcspi_ops = {
    .read = ti_mcspi_read,
    .write = ti_mcspi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ti_mcspi_reset_hold(Object *obj, ResetType type)
{
    TIMcSPIState *s = TI_MCSPI(obj);

    s->hl_sysconfig = HL_SYSCONFIG_RESET;
    s->sysconfig = SYSCONFIG_RESET;
    s->spien_in = 0;
    s->t_selected = false;
    s->dma_level = 0;
    for (int n = 0; n < TI_MCSPI_NUM_CH; n++) {
        qemu_set_irq(s->dma_tx[n], 0);
        qemu_set_irq(s->dma_rx[n], 0);
    }
    /* the request is an input: kept; acknowledged again as SIDLEMODE says */
    s->idle = false;
    qemu_set_irq(s->clkstop_ack, 0);
    mcspi_soft_reset(s);
    /* drive every chip select line to "inactive", on the bus and link */
    mcspi_update_cs(s, true);
}

void ti_mcspi_set_link_gate(TIMcSPIState *s, bool (*fn)(void *opaque),
                            void *opaque)
{
    s->link_on = fn;
    s->link_on_opaque = opaque;
}

/* The link went on or off: the target sees the select levels or none. */
void ti_mcspi_link_changed(TIMcSPIState *s)
{
    if (!s->link) {
        return;
    }
    mcspi_update_cs(s, true);
    mcspi_target_update_select(s->link);
    mcspi_update(s->link);
}

/* The LPSC's clock stop request (TRM 12.1.5.3.9.2), a level */
static void mcspi_clkstop_req_in(void *opaque, int n, int level)
{
    TIMcSPIState *s = opaque;

    s->cs_req = level;
    if (!level) {
        /* the request removed: the acknowledge and the lines come back */
        s->idle = false;
        qemu_set_irq(s->clkstop_ack, 0);
    }
    mcspi_update(s);
}

static void ti_mcspi_realize(DeviceState *dev, Error **errp)
{
    TIMcSPIState *s = TI_MCSPI(dev);

    if (s->link == s) {
        error_setg(errp, "ti-mcspi: a controller cannot be its own link");
        return;
    }
    if (s->link) {
        s->link->link_from = s;
    }
    s->shift_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mcspi_shift_timer, s);
    s->bus = ssi_create_bus(dev, s->bus_name);
    memory_region_init_io(&s->iomem, OBJECT(s), &ti_mcspi_ops, s,
                          TYPE_TI_MCSPI, TI_MCSPI_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq);
    qdev_init_gpio_out_named(dev, s->dma_tx, TI_MCSPI_DMA_TX,
                             TI_MCSPI_NUM_CH);
    qdev_init_gpio_out_named(dev, s->dma_rx, TI_MCSPI_DMA_RX,
                             TI_MCSPI_NUM_CH);
    qdev_init_gpio_in_named(dev, mcspi_clkstop_req_in, TI_MCSPI_CLKSTOP_REQ,
                            1);
    qdev_init_gpio_out_named(dev, &s->clkstop_ack, TI_MCSPI_CLKSTOP_ACK, 1);
}

static const VMStateDescription vmstate_ti_mcspi_ch = {
    .name = "ti-mcspi-channel",
    .version_id = 4,
    .minimum_version_id = 4,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(chconf, TIMcSPIChannel),
        VMSTATE_UINT32(chctrl, TIMcSPIChannel),
        VMSTATE_UINT32(tx, TIMcSPIChannel),
        VMSTATE_UINT32(rx, TIMcSPIChannel),
        VMSTATE_BOOL(rxs, TIMcSPIChannel),
        VMSTATE_BOOL(tx_full, TIMcSPIChannel),
        VMSTATE_BOOL(eot, TIMcSPIChannel),
        VMSTATE_BOOL(cs_level, TIMcSPIChannel),
        VMSTATE_BOOL(link_level, TIMcSPIChannel),
        VMSTATE_BOOL(rx_started, TIMcSPIChannel),
        VMSTATE_BOOL(held, TIMcSPIChannel),
        VMSTATE_UINT32(held_rx, TIMcSPIChannel),
        VMSTATE_BOOL(tx_loaded, TIMcSPIChannel),
        VMSTATE_BOOL(word_cs, TIMcSPIChannel),
        VMSTATE_BOOL(initdly_due, TIMcSPIChannel),
        VMSTATE_END_OF_LIST()
    }
};

/* An incoming stream must not leave a FIFO beyond its array. */
static int ti_mcspi_post_load(void *opaque, int version_id)
{
    TIMcSPIState *s = opaque;

    if (s->rxfifo_head >= TI_MCSPI_FIFO_BYTES ||
        s->rxfifo_num > TI_MCSPI_FIFO_BYTES ||
        s->txfifo_head >= TI_MCSPI_FIFO_BYTES ||
        s->txfifo_num > TI_MCSPI_FIFO_BYTES || s->t_bytes > 4 ||
        s->busy_ch >= TI_MCSPI_NUM_CH || s->last_ch >= TI_MCSPI_NUM_CH) {
        return -EINVAL;
    }
    return 0;
}

static const VMStateDescription vmstate_ti_mcspi = {
    .name = TYPE_TI_MCSPI,
    .version_id = 5,    /* 4: the word under way, the rotation; 5: idle */
    .minimum_version_id = 5,
    .post_load = ti_mcspi_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(hl_sysconfig, TIMcSPIState),
        VMSTATE_UINT32(sysconfig, TIMcSPIState),
        VMSTATE_BOOL(cs_req, TIMcSPIState),
        VMSTATE_BOOL(idle, TIMcSPIState),
        VMSTATE_UINT32(irqstatus, TIMcSPIState),
        VMSTATE_UINT32(irqenable, TIMcSPIState),
        VMSTATE_UINT32(wakeupenable, TIMcSPIState),
        VMSTATE_UINT32(syst, TIMcSPIState),
        VMSTATE_UINT32(modulctrl, TIMcSPIState),
        VMSTATE_UINT32(xferlevel, TIMcSPIState),
        VMSTATE_STRUCT_ARRAY(ch, TIMcSPIState, TI_MCSPI_NUM_CH, 4,
                             vmstate_ti_mcspi_ch, TIMcSPIChannel),
        VMSTATE_UINT32_ARRAY(rxfifo, TIMcSPIState, TI_MCSPI_FIFO_BYTES),
        VMSTATE_UINT32(rxfifo_head, TIMcSPIState),
        VMSTATE_UINT32(rxfifo_num, TIMcSPIState),
        VMSTATE_UINT32_ARRAY(txfifo, TIMcSPIState, TI_MCSPI_FIFO_BYTES),
        VMSTATE_UINT32(txfifo_head, TIMcSPIState),
        VMSTATE_UINT32(txfifo_num, TIMcSPIState),
        VMSTATE_UINT32(wcount, TIMcSPIState),
        VMSTATE_UINT32(rx_need, TIMcSPIState),
        VMSTATE_UINT32(tx_need, TIMcSPIState),
        VMSTATE_BOOL(rx_req, TIMcSPIState),
        VMSTATE_BOOL(tx_req, TIMcSPIState),
        VMSTATE_UINT8(dma_level, TIMcSPIState),
        VMSTATE_UINT8(spien_in, TIMcSPIState),
        VMSTATE_BOOL(t_selected, TIMcSPIState),
        VMSTATE_UINT32(t_shift_tx, TIMcSPIState),
        VMSTATE_UINT32(t_shift_rx, TIMcSPIState),
        VMSTATE_UINT32(t_bytes, TIMcSPIState),
        VMSTATE_UINT32(unimp_logged, TIMcSPIState),
        VMSTATE_UINT32(gerr_logged, TIMcSPIState),
        VMSTATE_BOOL(busy, TIMcSPIState),
        VMSTATE_UINT8(busy_ch, TIMcSPIState),
        VMSTATE_UINT8(last_ch, TIMcSPIState),
        VMSTATE_UINT32(shift_out, TIMcSPIState),
        VMSTATE_INT64(shift_end_ns, TIMcSPIState),
        VMSTATE_TIMER_PTR(shift_timer, TIMcSPIState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property ti_mcspi_properties[] = {
    /* QOM name of the SSI bus, for -device <target>,bus=<name>,cs=N */
    DEFINE_PROP_STRING("bus-name", TIMcSPIState, bus_name),
    /* a McSPI wired to this one's pins as a target (the SoC's links) */
    DEFINE_PROP_LINK("link", TIMcSPIState, link, TYPE_TI_MCSPI,
                     TIMcSPIState *),
    DEFINE_PROP_BOOL("target-only", TIMcSPIState, target_only, false),
    DEFINE_PROP_UINT32("fclk-hz", TIMcSPIState, fclk_hz, 50000000),
    /* off: a word ends the moment it starts (no SPICLK time) */
    DEFINE_PROP_BOOL("bit-timing", TIMcSPIState, bit_timing, true),
};

static void ti_mcspi_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = ti_mcspi_realize;
    dc->vmsd = &vmstate_ti_mcspi;
    dc->desc = "TI McSPI controller";
    device_class_set_props(dc, ti_mcspi_properties);
    rc->phases.hold = ti_mcspi_reset_hold;
}

static const TypeInfo ti_mcspi_types[] = {
    {
        .name = TYPE_TI_MCSPI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIMcSPIState),
        .class_init = ti_mcspi_class_init,
    },
};

DEFINE_TYPES(ti_mcspi_types)
