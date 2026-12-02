/*
 * TI K3 HyperBus Memory Controller (HBMC) and an optional HyperRAM on its
 * chip select 0
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI J784S4 TRM SPRUJ52E 12.3.3 (HyperBus Interface): 12.3.3.1.1
 * (two chip selects, linear incrementing reads and writes), 12.3.3.1.2
 * (no wrap or fixed bursts; GPOR "is not used"), 12.3.3.3 (the HBMC's data
 * port and CFG port), 12.3.3.3.1 (the interrupt), 12.3.3.4.1 (MBAR_y
 * address bits 31:24 pick the chip select), Tables 12-222 / 12-223 (the
 * HyperFlash and HyperRAM access sequences: MCR CRT memory or register
 * space, DEVTYPE, CSR RRSTOERR); register workbook
 * J784S4_Registers_Public_20250808 sheet 120 MCU_FSS0_HYPERBUS1P0_0 region
 * hyperbus_core (CSR, IER, ISR, MBAR_j, MCR_j, MTR_j, GPOR, WPR, LBR);
 * Table 12-208 (FSS memory regions: the FSS0 regions carry the HyperBus
 * path when FSS SYSCONFIG HB_OSPI is 1, hw/misc/ti-k3-fss.c).
 *
 * QEMU interface
 * --------------
 * + sysbus MMIO 0: hyperbus_core (256 bytes)
 * + sysbus MMIO 1: the data port (4 GiB; offset = the HBMC's input address
 *   31:0, which the FSS forwards from its regions)
 * + sysbus IRQ 0: MCU_FSS0_HYPERBUS1P0_0_HPB_INTR_OUT_0 (active high level)
 * + GPIO input "hpb-int": the HyperBus memory's INT# (1 = asserted)
 * + property "hyperram-size": a HyperRAM of that many bytes on CS0# (a
 *   power of two, 1 MiB to 256 MiB; 0, the default: no memory, as on TI's
 *   J784S4 EVM, whose device tree has no HBMC node)
 *
 * Modelled
 * --------
 * - The registers' resets and access per field (sheet 120); LPSC 12, the
 *   HyperBus module reset, resets them all (the HyperRAM's array and its
 *   configuration registers are the memory's and are kept).
 * - Chip select decode (12.3.3.4.1 "The HBMC compares the input address
 *   bits [31-24] to the value programmed in the MBAR_y registers"): an
 *   address at or above both bases goes to the chip select with the higher
 *   base, at or above one base to that one; below both it is a decode
 *   error (CSR RDECERR / WDECERR, AXI DECERR: MEMTX_DECODE_ERROR). The
 *   memory sees the offset from its base.
 * - MCR_y CRT (CA-46): 0 the memory array, 1 the HyperRAM's register space
 *   (ID0, ID1, CR0, CR1). MCR_y DEVTYPE and the other MCR fields, MTR_y
 *   (CS# timing, latency): stored; nothing in QEMU is timed.
 * - CSR: the error bits of the latest read and of the latest write; a read
 *   of a chip select with no memory on it stalls (RDSSTALL, AXI SLVERR:
 *   MEMTX_ERROR, data 0); RACT / WACT read 0 (an access completes before
 *   the next register read); RRSTOERR / WRSTOERR stay 0 (a HyperRAM has no
 *   reset feedback: Table 12-223 step 1); RTRSERR / WTRSERR stay 0 (every
 *   QEMU access is a single linear one).
 * - IER / ISR and the line (TRM 12.3.3.3.1): ISR RPCINTS follows INT#; IER
 *   RPCINTE gates it onto the controller's IENOn, IER INTP is its polarity;
 *   the subsystem turns the active-low IENOn into the active-high
 *   HPB_INTR_OUT_0.
 * - LBR LOOPBACK: a write's data is looped back from the write data FIFO
 *   to the read data FIFO and answers the next read; nothing reaches the
 *   memory either way.
 * - GPOR (12.3.3.1.2: not used on this device) and WPR (the WP# pin, which
 *   a HyperRAM does not have): stored.
 *
 * Not modelled: transfer timing, MAXLEN splits, TCR, the FIFOs and their
 * ECC (the HyperBus ECC aggregator is ti-k3-safety's), the HyperRAM's 150
 * us start-up (Table 12-223 step 1), deep power down and the CR0 / CR1
 * settings' effects, HyperFlash (command sets, CFI, RSTO#, INT# sources).
 *
 * HW-VERIFY(mmc): ISR RPCINTS shows the memory's INT# whether or not IER RPCINTE is set, and reads 0 again as soon as INT# is released (no latch, no clear); TI: sheet 120 HYPERBUS_CORE_ISR "displays interrupt from INT# signal of HyperBus memory", R, no clear named; TRM 12.3.3.3.1 calls the interrupt a level; check: on a board with a HyperFlash, leave IER 0, start a sector erase (its INT# asserts per the flash's own interrupt configuration) and read 0x47034008: bit 0 set means status without enable
 * HW-VERIFY(mmc): with IER INTP 1 the IENOn pin is active high, so the subsystem's inversion makes HPB_INTR_OUT_0 high while no enabled interrupt is pending (and low while one is); TI: sheet 120 IER INTP "0 - IENOn signal is active low. 1 - IENOn signal is active high [Reversed mode]" and TRM 12.3.3.3.1 "this active low level interrupt is converted to active high level HyperBus interrupt", silent on INTP 1; check: on an EVM with no HyperBus memory interrupt, write 0x80000000 to 0x47034004 and read GICD_ISPENDR27 (0x01800200 + 4 * 27) bit 10 (INTID 874): set means the inversion is unconditional as modelled
 * HW-VERIFY(mmc): an address at or above both MBAR bases goes to the chip select with the higher base (CS0# on a tie), an address below both is a decode error, and the memory sees the address less its MBAR base; TI: 12.3.3.4.1 "compares the input address bits [31-24] to the value programmed in the MBAR_y registers", Tables 12-222 / 12-223 "the start of the 16 MB address region", silent on the end of a chip select's region and on ties; check: on a board with a HyperRAM on CS0#, MBAR0 0, MBAR1 0x04000000, FSS SYSCONFIG HB_OSPI 1: write 0x5_0100_0000 and read it back (same data: CS0# reaches beyond 16 MB), then set MBAR0 0x01000000 and read 0x5_0000_0000 (CSR 0x47034000 bit 8 RDECERR set)
 * HW-VERIFY(mmc): a read of a chip select with nothing on it ends with CSR RDSSTALL and an AXI SLVERR, data 0, and a write to it ends without an error; TI: sheet 120 CSR RDSSTALL: a HyperBus read whose RDS stays low has stalled and the AXI side answers SLVERR, silent on writes and on an empty chip select; check: on the EVM (no HyperBus memory) set HB_OSPI (0x47000004 bit 1) and read 0x5_0000_0000 from U-Boot: a synchronous abort and CSR (0x47034000) 0x800 mean the model is right
 * HW-VERIFY(mmc): the HBMC addresses the HyperRAM in 16-bit words (byte address / 2), so the register space's ID0, ID1, CR0, CR1 (word addresses 0, 1, 0x800, 0x801) are at byte offsets 0, 2, 0x1000, 0x1002 from the MBAR base, each a little-endian halfword; TI: Table 12-223 steps 9-10: with CRT 1 the device registers are read and written at the offsets from the base address that the device's command summary table gives, no offsets; check: with a HyperRAM on CS0#, MCR0 (0x47034020) CRT bit 5 and DEVTYPE bit 4 set, read the halfwords at 0x5_0000_0000 and 0x5_0000_1000 (the part's ID0 and CR0 reset values)
 * HW-VERIFY(mmc): MCR DEVTYPE changes only bus timing and the access works whatever it says (a HyperRAM answers memory and register space as CRT selects); TI: sheet 120 "Device type for control target", MCR CRT "mapped to CA-46 bit in HyperRAM. When using HyperFlash," (cut off), MTR LTCY "ignored when MCRX.DEVTYPE is 0"; check: with a HyperRAM on CS0#, write and read a word with DEVTYPE 1 and again with DEVTYPE 0 (Table 12-222 writes HyperFlash with zero latency, so the second write may land elsewhere)
 * HW-VERIFY(mmc): with LBR LOOPBACK 1 a write does not reach the memory and the next read returns the last written data (of the read's size), not memory data; TI: sheet 120: AXI write data comes back as RPC-bus read data, looped from the W DAT FIFO to the R DAT FIFO, silent on whether the memory is written or read; check: with a HyperRAM on CS0#, set 0x47034048 to 1, write 0x11223344 to 0x5_0000_0000 and read 0x5_0000_0100 (0x11223344 expected), clear LBR and read 0x5_0000_0000 (its old data if the write did not reach the memory)
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-hbmc.h"
#include "migration/vmstate.h"

#define HBMC_CSR            0x00
#define HBMC_IER            0x04
#define HBMC_ISR            0x08
#define HBMC_MBAR(j)        (0x10 + 4 * (j))
#define HBMC_MCR(j)         (0x20 + 4 * (j))
#define HBMC_MTR(j)         (0x30 + 4 * (j))
#define HBMC_GPOR           0x40
#define HBMC_WPR            0x44
#define HBMC_LBR            0x48

/* sheet 120: the R/W fields and the resets */
#define IER_RW              0x80000001u
#define MBAR_RW             0xff000000u     /* A_MSB; A_LSB reads 0 */
#define MCR_RW              0x87ff0033u
#define MCR_RESET           0x3u            /* WRAPSIZE 32 bytes */
#define MTR_RW              0xffffff0fu
#define MTR_RESET           0x1u            /* LTCY 6 clocks */
#define GPOR_RW             0x3u
#define WPR_RW              0x1u
#define LBR_RW              0x1u

#define IER_INTP            BIT(31)
#define IER_RPCINTE         BIT(0)
#define ISR_RPCINTS         BIT(0)
#define MCR_CRT             BIT(5)
#define LBR_LOOPBACK        BIT(0)

/* CSR: the latest write's bits (26:16) and the latest read's (11:0) */
#define CSR_WDECERR         BIT(24)
#define CSR_RDSSTALL        BIT(11)
#define CSR_RDECERR         BIT(8)
#define CSR_WRITE_BITS      0x07ff0000u
#define CSR_READ_BITS       0x00000fffu

/*
 * The HyperRAM's register space (word addresses) and its reset values.
 * HW-VERIFY(mmc): the HyperRAM on CS0# reads ID0 = (row address bits - 1) << 8 | (9 - 1) << 4 | 1 (512 columns of 16 bits, manufacturer 1), ID1 0 (a HyperRAM), CR0 8F1Fh and CR1 FFC1h after power-up, CR0 / CR1 keep any 16-bit value written and ID0 / ID1 take no write, other register addresses read 0; TI: silent (no HyperRAM on TI's J784S4 EVM, no part named; the values are a 64 Mb HyperBus HyperRAM's as its maker's data sheet gives them, not in downloads/); check: needs a board with a HyperRAM: with MCR0 CRT and DEVTYPE set read the halfwords at MBAR0 base + 0, 2, 0x1000, 0x1002
 */
#define HRAM_ID0            0x000
#define HRAM_ID1            0x001
#define HRAM_CR0            0x800
#define HRAM_CR1            0x801
#define HRAM_CR0_RESET      0x8f1f
#define HRAM_CR1_RESET      0xffc1

static void hbmc_update_irq(TIK3HbmcState *s)
{
    bool active = (s->ier & IER_RPCINTE) && s->mem_int;

    /* IENOn is active low unless INTP; HPB_INTR_OUT_0 is its inverse */
    qemu_set_irq(s->irq, (s->ier & IER_INTP) ? !active : active);
}

static void hbmc_mem_int(void *opaque, int n, int level)
{
    TIK3HbmcState *s = opaque;

    s->mem_int = level;
    hbmc_update_irq(s);
}

/* ---- the CFG port: hyperbus_core ---- */

static uint32_t *hbmc_reg(TIK3HbmcState *s, hwaddr a, uint32_t *rw)
{
    switch (a) {
    case HBMC_CSR:
        *rw = 0;
        return &s->csr;
    case HBMC_IER:
        *rw = IER_RW;
        return &s->ier;
    case HBMC_MBAR(0):
    case HBMC_MBAR(1):
        *rw = MBAR_RW;
        return &s->mbar[(a - HBMC_MBAR(0)) / 4];
    case HBMC_MCR(0):
    case HBMC_MCR(1):
        *rw = MCR_RW;
        return &s->mcr[(a - HBMC_MCR(0)) / 4];
    case HBMC_MTR(0):
    case HBMC_MTR(1):
        *rw = MTR_RW;
        return &s->mtr[(a - HBMC_MTR(0)) / 4];
    case HBMC_GPOR:
        *rw = GPOR_RW;
        return &s->gpor;
    case HBMC_WPR:
        *rw = WPR_RW;
        return &s->wpr;
    case HBMC_LBR:
        *rw = LBR_RW;
        return &s->lbr;
    default:
        return NULL;
    }
}

static uint64_t hbmc_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3HbmcState *s = opaque;
    hwaddr a = addr & ~3;
    unsigned sh = (addr & 3) * 8;
    uint32_t rw, v;
    uint32_t *r;

    if (a == HBMC_ISR) {
        v = s->mem_int ? ISR_RPCINTS : 0;
        return extract64(v, sh, size * 8);
    }
    r = hbmc_reg(s, a, &rw);
    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-hbmc: read of reserved offset "
                      "0x%" HWADDR_PRIx "\n", addr);
        return 0;
    }
    return extract64(*r, sh, size * 8);
}

static void hbmc_write(void *opaque, hwaddr addr, uint64_t val,
                       unsigned size)
{
    TIK3HbmcState *s = opaque;
    hwaddr a = addr & ~3;
    unsigned sh = (addr & 3) * 8;
    uint32_t mask = MAKE_64BIT_MASK(sh, size * 8);
    uint32_t rw;
    uint32_t *r;

    if (a == HBMC_ISR) {
        return;                                 /* R */
    }
    r = hbmc_reg(s, a, &rw);
    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-hbmc: write 0x%" PRIx64
                      " to reserved offset 0x%" HWADDR_PRIx "\n", val, addr);
        return;
    }
    mask &= rw;
    *r = (*r & ~mask) | ((uint32_t)(val << sh) & mask);
    if (a == HBMC_IER) {
        hbmc_update_irq(s);
    }
}

static const MemoryRegionOps hbmc_ops = {
    .read = hbmc_read,
    .write = hbmc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.unaligned = false,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* ---- the data port ---- */

/* The chip select for input address @addr (-1: none) and its offset */
static int hbmc_decode(TIK3HbmcState *s, hwaddr addr, hwaddr *off)
{
    int cs = -1;

    for (int j = 0; j < TI_K3_HBMC_CS; j++) {
        uint32_t base = s->mbar[j] & MBAR_RW;

        if (addr >= base && (cs < 0 || base > (s->mbar[cs] & MBAR_RW))) {
            cs = j;
        }
    }
    if (cs >= 0) {
        *off = addr - (s->mbar[cs] & MBAR_RW);
    }
    return cs;
}

static bool hbmc_has_memory(TIK3HbmcState *s, int cs)
{
    return cs == 0 && s->ram_size;
}

/* A byte of the HyperRAM's register space (byte offset @off) */
static uint8_t hram_reg_byte(TIK3HbmcState *s, hwaddr off)
{
    uint16_t v;

    switch (off >> 1) {
    case HRAM_ID0:
        /* rows: the size over 512 columns of 2 bytes */
        v = (ctz64(s->ram_size) - 10 - 1) << 8 | (9 - 1) << 4 | 1;
        break;
    case HRAM_ID1:
        v = 0;
        break;
    case HRAM_CR0:
        v = s->cr0;
        break;
    case HRAM_CR1:
        v = s->cr1;
        break;
    default:
        v = 0;
        break;
    }
    return (off & 1) ? v >> 8 : v & 0xff;
}

static void hram_reg_write_byte(TIK3HbmcState *s, hwaddr off, uint8_t b)
{
    uint16_t *r;

    switch (off >> 1) {
    case HRAM_CR0:
        r = &s->cr0;
        break;
    case HRAM_CR1:
        r = &s->cr1;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-hbmc: HyperRAM register "
                      "write at word 0x%" HWADDR_PRIx " ignored\n", off >> 1);
        return;
    }
    if (off & 1) {
        *r = (*r & 0x00ff) | b << 8;
    } else {
        *r = (*r & 0xff00) | b;
    }
}

static MemTxResult hbmc_data_read(void *opaque, hwaddr addr, uint64_t *data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIK3HbmcState *s = opaque;
    hwaddr off;
    int cs;

    *data = 0;
    s->csr &= ~CSR_READ_BITS;
    if (s->lbr & LBR_LOOPBACK) {
        *data = extract64(s->loop_data, 0, size * 8);
        return MEMTX_OK;
    }
    cs = hbmc_decode(s, addr, &off);
    if (cs < 0) {
        s->csr |= CSR_RDECERR;
        return MEMTX_DECODE_ERROR;
    }
    if (!hbmc_has_memory(s, cs)) {
        s->csr |= CSR_RDSSTALL;
        return MEMTX_ERROR;
    }
    if (s->mcr[cs] & MCR_CRT) {
        for (unsigned i = 0; i < size; i++) {
            *data |= (uint64_t)hram_reg_byte(s, off + i) << (8 * i);
        }
    } else {
        const uint8_t *p = memory_region_get_ram_ptr(&s->ram);

        /* the array's address bits above its size are not decoded */
        for (unsigned i = 0; i < size; i++) {
            *data |= (uint64_t)p[(off + i) & (s->ram_size - 1)] << (8 * i);
        }
    }
    return MEMTX_OK;
}

static MemTxResult hbmc_data_write(void *opaque, hwaddr addr, uint64_t data,
                                   unsigned size, MemTxAttrs attrs)
{
    TIK3HbmcState *s = opaque;
    hwaddr off;
    int cs;

    s->csr &= ~CSR_WRITE_BITS;
    if (s->lbr & LBR_LOOPBACK) {
        s->loop_data = data;
        return MEMTX_OK;
    }
    cs = hbmc_decode(s, addr, &off);
    if (cs < 0) {
        s->csr |= CSR_WDECERR;
        return MEMTX_DECODE_ERROR;
    }
    if (!hbmc_has_memory(s, cs)) {
        return MEMTX_OK;
    }
    if (s->mcr[cs] & MCR_CRT) {
        for (unsigned i = 0; i < size; i++) {
            hram_reg_write_byte(s, off + i, data >> (8 * i));
        }
    } else {
        uint8_t *p = memory_region_get_ram_ptr(&s->ram);

        for (unsigned i = 0; i < size; i++) {
            hwaddr a = (off + i) & (s->ram_size - 1);

            p[a] = data >> (8 * i);
            memory_region_set_dirty(&s->ram, a, 1);
        }
    }
    return MEMTX_OK;
}

static const MemoryRegionOps hbmc_data_ops = {
    .read_with_attrs = hbmc_data_read,
    .write_with_attrs = hbmc_data_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8,
               .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8,
              .unaligned = true },
};

/* ---- the device ---- */

static void hbmc_reset_hold(Object *obj, ResetType type)
{
    TIK3HbmcState *s = TI_K3_HBMC(obj);

    s->csr = 0;
    s->ier = 0;
    for (int j = 0; j < TI_K3_HBMC_CS; j++) {
        s->mbar[j] = 0;
        s->mcr[j] = MCR_RESET;
        s->mtr[j] = MTR_RESET;
    }
    s->gpor = 0;
    s->wpr = 0;
    s->lbr = 0;
    s->loop_data = 0;
    /* INT#, the HyperRAM's array and CR0 / CR1 are the memory's */
    hbmc_update_irq(s);
}

static void hbmc_realize(DeviceState *dev, Error **errp)
{
    TIK3HbmcState *s = TI_K3_HBMC(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    if (s->ram_size &&
        (!is_power_of_2(s->ram_size) || s->ram_size < 1 * MiB ||
         s->ram_size > 256 * MiB)) {
        error_setg(errp, "ti-k3-hbmc: hyperram-size must be 0 or a power of "
                   "two from 1 MiB to 256 MiB");
        return;
    }
    if (s->ram_size &&
        !memory_region_init_ram(&s->ram, OBJECT(dev),
                                "ti-k3-hbmc.hyperram", s->ram_size, errp)) {
        return;
    }
    s->cr0 = HRAM_CR0_RESET;
    s->cr1 = HRAM_CR1_RESET;
    memory_region_init_io(&s->mmio, OBJECT(dev), &hbmc_ops, s,
                          TYPE_TI_K3_HBMC, TI_K3_HBMC_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->mmio);
    memory_region_init_io(&s->data, OBJECT(dev), &hbmc_data_ops, s,
                          TYPE_TI_K3_HBMC ".data", 4 * GiB);
    sysbus_init_mmio(sbd, &s->data);
    sysbus_init_irq(sbd, &s->irq);
    qdev_init_gpio_in_named(dev, hbmc_mem_int, "hpb-int", 1);
}

static const VMStateDescription vmstate_hbmc = {
    .name = TYPE_TI_K3_HBMC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(csr, TIK3HbmcState),
        VMSTATE_UINT32(ier, TIK3HbmcState),
        VMSTATE_UINT32_ARRAY(mbar, TIK3HbmcState, TI_K3_HBMC_CS),
        VMSTATE_UINT32_ARRAY(mcr, TIK3HbmcState, TI_K3_HBMC_CS),
        VMSTATE_UINT32_ARRAY(mtr, TIK3HbmcState, TI_K3_HBMC_CS),
        VMSTATE_UINT32(gpor, TIK3HbmcState),
        VMSTATE_UINT32(wpr, TIK3HbmcState),
        VMSTATE_UINT32(lbr, TIK3HbmcState),
        VMSTATE_BOOL(mem_int, TIK3HbmcState),
        VMSTATE_UINT64(loop_data, TIK3HbmcState),
        VMSTATE_UINT16(cr0, TIK3HbmcState),
        VMSTATE_UINT16(cr1, TIK3HbmcState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property hbmc_props[] = {
    DEFINE_PROP_SIZE("hyperram-size", TIK3HbmcState, ram_size, 0),
};

static void hbmc_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = hbmc_realize;
    dc->vmsd = &vmstate_hbmc;
    rc->phases.hold = hbmc_reset_hold;
    device_class_set_props(dc, hbmc_props);
}

static const TypeInfo hbmc_info = {
    .name = TYPE_TI_K3_HBMC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3HbmcState),
    .class_init = hbmc_class_init,
};

static void hbmc_register(void)
{
    type_register_static(&hbmc_info);
}

type_init(hbmc_register)
