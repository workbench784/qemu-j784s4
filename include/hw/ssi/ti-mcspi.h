/*
 * TI McSPI (Multichannel Serial Port Interface) controller, as on the
 * K3 SoCs (J784S4: main_spi0-7, mcu_spi0-2).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_SSI_TI_MCSPI_H
#define HW_SSI_TI_MCSPI_H

#include "hw/core/sysbus.h"
#include "hw/ssi/ssi.h"
#include "qom/object.h"

#define TYPE_TI_MCSPI "ti-mcspi"
OBJECT_DECLARE_SIMPLE_TYPE(TIMcSPIState, TI_MCSPI)

#define TI_MCSPI_NUM_CH         4
#define TI_MCSPI_MMIO_SIZE      0x400
/* MCSPI_HL_HWINFO FFNBYTE = 4: 64 bytes of FIFO, shared by TX and RX */
#define TI_MCSPI_FIFO_BYTES     64

/*
 * Named GPIO outputs: the DMA request lines (TRM Table 12-32), 4 each,
 * line n for channel n: "dma-tx" n is MCSPI_DMA_WRITE_EVENTn (to the
 * PDMA's "dma-req-tx" input), "dma-rx" n is MCSPI_DMA_READ_EVENTn (to its
 * "dma-req" input). Each rises once per request (the PDMA side is edge
 * triggered, TRM Tables 10-207 to 10-221) and falls when it is served.
 */
#define TI_MCSPI_DMA_TX         "dma-tx"
#define TI_MCSPI_DMA_RX         "dma-rx"
/* the LPSC's clock stop request (in) and the acknowledge (out), levels */
#define TI_MCSPI_CLKSTOP_REQ    "clkstop-req"
#define TI_MCSPI_CLKSTOP_ACK    "clkstop-ack"

typedef struct TIMcSPIChannel {
    uint32_t chconf;
    uint32_t chctrl;
    uint32_t tx;
    uint32_t rx;
    bool rxs;           /* RX register full (no FIFO) */
    bool tx_full;       /* TX register holds a word not yet shifted */
    bool eot;
    bool cs_level;      /* SSI select line level last driven (low = on) */
    bool link_level;    /* SPIEN level last driven on the internal link */
    bool rx_started;    /* receive-only: TX written since the enable */
    bool held;          /* TURBO: a word waits in the shift register */
    uint32_t held_rx;   /* that word */
    bool tx_loaded;     /* TX written since the enable (TXn_UNDERFLOW) */
    bool word_cs;       /* multi-channel mode: select on for this word */
    bool initdly_due;   /* no word started since the enable (INITDLY) */
} TIMcSPIChannel;

struct TIMcSPIState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    qemu_irq dma_tx[TI_MCSPI_NUM_CH];
    qemu_irq dma_rx[TI_MCSPI_NUM_CH];
    SSIBus *bus;

    /* properties */
    char *bus_name;
    TIMcSPIState *link;     /* McSPI in target mode on this one's pins */
    TIMcSPIState *link_from;    /* the initiator whose link this is */
    /* the SoC's link enable (MCU_SPI1_CTRL.SPI1_LINKDIS = 0); none: on */
    bool (*link_on)(void *opaque);
    void *link_on_opaque;
    bool target_only;       /* initiator mode not integrated (MCSPI4) */
    uint32_t fclk_hz;       /* MCSPI_FCLK: the SPICLK rate, the word time */
    bool bit_timing;        /* words take their SPICLK time */

    uint32_t hl_sysconfig;
    uint32_t sysconfig;
    uint32_t irqstatus;
    uint32_t irqenable;
    uint32_t wakeupenable;
    uint32_t syst;
    uint32_t modulctrl;
    uint32_t xferlevel;
    TIMcSPIChannel ch[TI_MCSPI_NUM_CH];

    /* the FIFO, used by the one channel with FFER and/or FFEW set */
    uint32_t rxfifo[TI_MCSPI_FIFO_BYTES];
    uint32_t rxfifo_head;
    uint32_t rxfifo_num;
    uint32_t txfifo[TI_MCSPI_FIFO_BYTES];
    uint32_t txfifo_head;
    uint32_t txfifo_num;
    /* words shifted since the FIFO channel was enabled (WCNT/EOW) */
    uint32_t wcount;
    /* bytes still to be read/written before the next FIFO request */
    uint32_t rx_need;
    uint32_t tx_need;
    bool rx_req;            /* FIFO read request up, until the first read */
    bool tx_req;            /* FIFO write request up, until the first write */
    uint8_t dma_level;      /* as driven: bits 0-3 "dma-tx", 4-7 "dma-rx" */
    /* clock stop handshake (TRM 12.1.5.3.9.2) */
    qemu_irq clkstop_ack;
    bool cs_req;            /* the LPSC's request, as last driven */
    bool idle;              /* acknowledged: IRQ and DMA lines held low */

    /* the shift register, initiator: one word at a time */
    QEMUTimer *shift_timer;
    bool busy;              /* a word is being shifted */
    uint8_t busy_ch;        /* its channel */
    uint8_t last_ch;        /* the channel served last (round-robin) */
    uint32_t shift_out;     /* the word going out */
    int64_t shift_end_ns;   /* when it ends, QEMU_CLOCK_VIRTUAL */

    /* target (peripheral) mode, channel 0 */
    uint8_t spien_in;       /* SPIEN[3:0] input levels from the link */
    bool t_selected;
    uint32_t t_shift_tx;
    uint32_t t_shift_rx;
    uint32_t t_bytes;       /* bytes of the current word shifted */

    uint32_t unimp_logged;  /* bit per -d unimp message given */
    uint32_t gerr_logged;   /* bit per guest-error message given */
    bool rxfifo_flush_logged;   /* not migrated: logs again after */
};

/*
 * The internal link to the "link" target follows @fn (true: linked) from
 * now on; call ti_mcspi_link_changed() when its answer changes.
 */
void ti_mcspi_set_link_gate(TIMcSPIState *s, bool (*fn)(void *opaque),
                            void *opaque);
void ti_mcspi_link_changed(TIMcSPIState *s);

#endif
