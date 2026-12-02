/*
 * TI K3 Flash Subsystem (FSS): the general registers and the data regions
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI J784S4 TRM SPRUJ52E 12.3.1 (FSS), Figure 12-135 (FSS0 path
 * through MCU_FSS0_FSAS0), Table 12-208 (memory regions), 12.3.1.3.4.1
 * (boot size), 12.3.1.4.1 (initialisation: ECC region, ECC option, error
 * interrupts), 12.3.1.4.2 (ECC errors); register workbook
 * J784S4_Registers_Public_20250808 sheet 118 MCU_FSS0 (region fss_genregs),
 * sheet 119 MCU_FSS0_FSAS_0 (regions fss_fsas_genregs and
 * fss_fsas_otfa_regs) and sheet 76
 * CTRL_MMR_CFG0_MCU_FSS_CTRL; the interrupt appendix
 * (MCU_FSS0_MISC_0_ECC_INTR_ERR_PEND_OUT_0 to MCU_ESM0 event 30;
 * MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND_OUT_0 to GIC500SS SPI_IN 876, MCU_ESM0
 * event 31 and the R5 VIMs; MCU_FSS0_FSAS_0_OTFA_INTR_ERR_PEND_OUT_0 to
 * GIC500SS SPI_IN 875 and the R5 VIMs).
 *
 * QEMU interface
 * --------------
 * + sysbus MMIO 0: fss_genregs (256 bytes)
 * + sysbus MMIO 1, 2: boot space (region 1) of FSS0 and FSS1, 128 MiB each
 * + sysbus MMIO 3, 4: external memory space (region 0) of FSS0 and FSS1,
 *   4 GiB each
 * + sysbus MMIO 5: fss_fsas_genregs (256 bytes)
 * + sysbus MMIO 6: fss_fsas_otfa_regs (4 KiB; registers 000h-22Fh)
 * + sysbus IRQ 0: the ECC error interrupt of fss_genregs (level)
 * + sysbus IRQ 1: the FSAS ECC error interrupt (level)
 * + sysbus IRQ 2: the FSAS OTFA error interrupt (level)
 * + links "ospi0", "ospi1": the flash controllers (their sysbus MMIO 1 is
 *   the data interface the regions forward to); "hbmc": the HyperBus
 *   controller (ti-k3-hbmc; its sysbus MMIO 1 is the data port FSS0's
 *   regions forward to on the HyperBus path); "ctrlmmr" with property
 *   "fss-ctrl-offset": the control module holding MCU_FSS_CTRL
 * + QOM properties "inject-ecc-error", "inject-fsas-ecc-error" and
 *   "inject-write-error" (write only, for tests): see below
 *
 * Modelled
 * --------
 * - REVISION 68501101h; SYSCONFIG (bits 8, 7, 6, 3, 1, 0 R/W;
 *   FSS_AES_EN_IPCFG reads 0).
 * - HB_OSPI (SYSCONFIG bit 1) "1 select hb path. 0 select ospi path": with
 *   1 the data regions of FSS0 reach the HyperBus controller instead of
 *   OSPI0: region 3 is the HBMC's data port (the machine maps it over
 *   OSPI0's window, disabled while HB_OSPI is 0), regions 0 and 1 forward
 *   to it as they do to OSPI0. With no "hbmc" link they read 0 and log.
 * - The interrupt registers: IRQ_STATUS_RAW (W1S), IRQ_STATUS (raw and
 *   enable, W1C), IRQ_ENABLE_SET / _CLR; the line is high while an enabled
 *   event is pending; a write to IRQ_EOI drops it and raises it again if
 *   one still is ("another interrupt will be triggered if interrupt sources
 *   remain").
 * - ECC region start and size (stored), the ECC and write error captures
 *   ERR_ECC_BLOCK_ADR / ERR_ECC_TYPE / ERR_WRT_TYPE as stacks whose top is
 *   read and popped by a 1 written to the valid bit.
 * - fss_fsas_genregs (sheet 119): the same registers and behaviour (no
 *   REVISION; SYSCONFIG bits 8, 7, 6, 3, 0 R/W), FRAG_ADR and FRAG_CTL
 *   (reset 3) stored, and the ECC write check: with SYSCONFIG ECC_EN and
 *   ECC_RGSIZ not 0 ("0x0 means the size is zero and disabled"), a write
 *   through FSS0's region 0 that touches the ECC region [ECC_RGSTRT,
 *   ECC_RGSTRT + ECC_RGSIZ) in 4 KB steps and is not aligned to a 32-byte
 *   block or not a multiple of 32 bytes (IRQ_STATUS_RAW ECC_WRITE_NONALIGN
 *   "Write is not aligned to 32B boundary or not a multiple of 32B") pushes
 *   ERR_WRT_TYPE (WRT_ERR_ADR for an address off a 32-byte boundary, else
 *   WRT_ERR_BEN; WRT_ERR_ROUTEID the master's Route ID, 0 for an access
 *   that carries none), sets ECC_WRITE_NONALIGN and is not passed on.
 * - Boot space (region 1, Table 12-208): the flash from the boot block
 *   MCU_FSS_CTRL selects (Sx_BOOT_SEG times the boot size of 64 MiB, or
 *   128 MiB with Sx_BOOT_SIZE; S0 for FSS0, S1 for FSS1), read through the
 *   controller's data interface like region 3.
 * - External memory space (region 0): as region 3, through the controller.
 * - fss_fsas_otfa_regs (sheet 119, the on-the-fly AES/MAC engine's
 *   registers): TI's reset values and access per field (REVID 47500100h
 *   and the event counters CSTATUS / IRQADDINFO0/1 / MACCACHEINFO /
 *   RMWRMCNT read-only; SCFG reset 2h; CCFG, the four regions' RGCFG /
 *   RGMACST / RGST / RGSI and their key and IV words stored with their
 *   field masks). ISR / IS / IES / IEC are taken as TI's usual quartet:
 *   ISR the raw events (a 1 written sets), IS raw AND enable (a 1 written
 *   clears the event), IES / IEC the enables (a 1 written sets / clears;
 *   both read the enables); the OTFA line is high while IS is not 0.
 * - The OTFA on FSS0's data path: sheet 119 names region 0 "FSAS data
 *   region0", region 1 "FSAS boot data region1" and region 3 "FSAS bypass
 *   data region3", so writes through regions 0 and 1 pass the OTFA, at
 *   their flash offset. With CCFG MASTER_EN_RD 0 ("Disabled and Bypass
 *   mode active") nothing is checked. With MASTER_EN_RD 1 a region r is
 *   [R_START, R_START + R_SIZE) in 4 KB steps (RGSTr / RGSIr, "start" /
 *   "size of the crypto region in 4KBytes steps"); a write touching a
 *   region whose RGCFGr WRT_PROTECT ("WRT protect") is set raises that
 *   region's ISR WRT_ERR (bit 8 + r, "Write error"), IRQADDINFO0 IRQ_MADDR
 *   ("Master Address which caused the event") takes the write's flash
 *   offset, and the write is not passed on. Reads pass unchanged.
 *
 * Not modelled
 * ------------
 * The OTFA's AES and MAC engine (only what secure boot needs is
 * implemented; no TI boot software, ROM text, U-Boot or Linux programs the
 * OTFA, so TI's boot reads the flash with the OTFA at reset, in bypass): no AES decryption or
 * encryption (AES_MODE, KEY_SIZE, the key and IV words), no MAC check
 * (MAC_MODE, M_START, ERROR_RESP_EN), no MAC cache (CACHE_ENABLE,
 * CACHE_EVICT_MODE, MACCACHEINFO), no write-once-per-key rule (CTR_WKV),
 * no AES core allocation (RD_WRT_OPT); data in a region passes unchanged
 * whatever its modes, so MAC_ERR and CTR_WKV are raised only by a write to
 * ISR. REGION_BV ("a burst transaction crossed a start or end of a
 * region") never comes: QEMU hands the region at most 8 aligned bytes at a
 * time and regions are 4 KB aligned. IRQADDINFO1 (the master's length,
 * sequence, command and tag) reads 0: QEMU's accesses carry none of them.
 * The stall and event counters stay 0 and BUSY / CRYPTO_BUSY read 0: no
 * transaction is ever outstanding when a register is read. CCFG OTFA_WAIT
 * is stored: QEMU cannot hold an access, so none waits.
 * The ECC itself (SYSCONFIG ECC_EN, ECC_DISABLE_ADR, the region): the
 * TRM's "ECC Calculation" section is not in SPRUJ52E, so how data and ECC
 * are packed on the flash and how the address is reformatted is not known;
 * data passes unchanged and ECC errors come only from the injection
 * properties (fss_genregs) or a write to IRQ_STATUS_RAW. DISXIP,
 * OSPI_32B_DISABLE_MODE, OSPI_DDR_DISABLE_MODE, FRAG_ADR / FRAG_CTL (the
 * HyperBus fragmentation): stored. The fss_genregs block has no write
 * check (TI does not say which path its ECC serves).
 * Limit: QEMU hands a CPU's or a DMA's write to the region in accesses of
 * at most 8 bytes, so with the FSAS ECC on every write into its ECC region
 * is reported (on silicon a 32-byte aligned burst or cache-line write-back
 * passes).
 *
 * Injection (tests): "inject-ecc-error" takes a 64-bit value, bits 31:0
 * the address of the 32-byte block (bits 4:0 dropped), bits 37:32 the
 * ERR_ECC_TYPE bits 5:0 (bit 32 SEC, 33 DED, 34 DA0, 35 DA1, 36 MAC, 37
 * ADR): the capture is pushed and ECC_ERROR_2BIT (with DED) or
 * ECC_ERROR_1BIT is raised, in fss_genregs; "inject-fsas-ecc-error" does
 * the same in the FSAS genregs. "inject-write-error" takes ERR_WRT_TYPE
 * bits 13:0 (route ID, bit 12 ADR, bit 13 BEN): pushed, ECC_WRITE_NONALIGN
 * raised.
 *
 * HW-VERIFY(mmc): the FSS error captures are stacks of 4 entries, a capture arriving for a full stack is dropped, and with an empty stack ERR_ECC_BLOCK_ADR, ERR_ECC_TYPE and ERR_WRT_TYPE read 0; TI: sheet 118: the register shows the stack's top entry and a 1 written to it pops that entry, no depth given; check: needs a flash with FSS ECC codes and several corrupted blocks: read them, then pop ERR_ECC_TYPE (0x47000074 bit 31) and count the entries
 * HW-VERIFY(mmc): FSS region 0 (0x4_0000_0000 for FSS0, 0x6_0000_0000 for FSS1) shows the flash through the OSPI controller's data interface exactly as region 3 does; TI: TRM Table 12-208 names both "External Memory Space", 4 GB each, and says nothing on a difference; check: U-Boot prompt on the EVM after sf probe: md.b 0x400000000 0x20 and md.b 0x500000000 0x20 show the same bytes (the start of tiboot3.bin)
 * HW-VERIFY(mmc): in boot space (region 1) an address at or above the boot size (64 MiB unless MCU_FSS_CTRL Sx_BOOT_SIZE is 1) reads 0 and takes no write; TI: TRM 12.3.1.3.4.1 "defaults to 64 MB but can be configured to be 128 MB", the upper half of the 128 MB window is not described; check: on the EVM md.b 0x54000000 0x20 with CTRLMMR_MCU_FSS_CTRL (0x40F040A0) 0
 * HW-VERIFY(mmc): a write to FSS IRQ_EOI of any value drops the ECC error line and raises it again while an enabled event is pending, and the register reads 0; TI: sheet 118: software writes the bit of the interrupt it ends, and the register clears itself one cycle after the write; check: with ECC_ERROR_1BIT set by IRQ_STATUS_RAW (0x47000014) and enabled, write 0x47000010 and watch MCU_ESM0 event 30's raw status
 * HW-VERIFY(mmc): the FSAS IRQ_EOI (0x47010010) acts as the FSS's: any value written drops MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND, which is high again at once while an enabled event is pending, and the register reads 0; TI: sheet 119: a write clears the level interrupt, and another pulse follows if the event is still unserviced, the pulse width not given; check: on an EVM make INTID 876 edge-triggered (GICD_ICFGR54 0x01800CD8 bit 25), set 0x47010014 bit 0 with 0x4701001C bit 0, clear the pending bit (GICD_ICPENDR27 0x018002EC bit 12), write 0 to 0x47010010 and read GICD_ISPENDR27 (0x0180026C) bit 12: set again means a new pulse
 * HW-VERIFY(fss): OTFA ISR / IS / IES / IEC are a set / clear quartet (ISR raw W1S, IS raw AND enable W1C, IES / IEC enable W1S / W1C) and the OTFA line follows IS; TI: sheet 119 gives all four plain "R/W", no text; check: on an EVM write 1h to 47020008h and 47020010h, read 4702000Ch, 47020014h and GIC SPI 875 pending (GICD_ISPENDR27 0x0180026C bit 11), then write 1h to 4702000Ch and read 47020008h
 * HW-VERIFY(fss): with CCFG MASTER_EN_RD 1 a write through FSS0's region 0 or 1 that touches OTFA region r (RGSTr / RGSIr in 4 KB steps, R_SIZE 0 no region) with RGCFGr WRT_PROTECT set is not passed to the flash, sets ISR WRT_ERR bit 8 + r, and IRQADDINFO0 takes the write's flash offset (the latest event's); with MASTER_EN_RD 0 no write is checked; reads are not affected; TI: sheet 119 gives only the field names "WRT protect", "Write error", "Master Address which caused the event" and MASTER_EN_RD 0 "Disabled and Bypass mode active", nothing on what happens to the write or which address is taken; check: on an EVM with an erased scratch OSPI sector at flash offset 100000h write 47020028h = 100h (RGST0), 4702002Ch = 1 (RGSI0), 47020020h = 10h (RGCFG0 WRT_PROTECT0), 47020018h = 80000000h (MASTER_EN_RD), write a word at 4_0010_0004h, then read 47020008h (bit 8 set), 47020220h (100004h) and the flash at 5_0010_0004h (FFFFFFFFh: the write was refused)
 * HW-VERIFY(fss): with CCFG MASTER_EN_RD 1 data passes unchanged, outside every OTFA region (none configured: R_SIZE 0) and in a region whatever its AES_MODE / MAC_MODE (no AES or MAC engine modelled); TI: sheet 119 gives AES_MODE "AES mode" and MAC_MODE "MAC mode" without their encodings, ISR CTR_WKV implies AES mode 0 is a crypto mode, and nothing is said of addresses outside the regions; check: on an EVM with the OTFA at reset (key and IV words 0) write 47020028h = 0, 4702002Ch = 1, 47020018h = 80000000h, then compare the words at 4_0000_0000h and 5_0000_0000h: equal means plain pass-through (as modelled), different means the engine decrypts region 0 with the zero key
 * HW-VERIFY(fss): CCFG OTFA_WAIT does not hold an access: reads and writes through regions 0 and 1 complete with the bit set; TI: CCFG OTFA_WAIT makes the block refuse new transactions while those in flight finish; check: from the A72 under CCS with the R5 idle, write 47020018h = 100h, then read 4_0000_0000h through the debug access port: a stalled or timed-out access means silicon holds it (the model does not), then write 47020018h = 0
 * HW-VERIFY(mmc): the FSAS ECC write check covers writes through FSS0 region 0 (0x4_0000_0000) only, with the ECC region taken as region 0 offsets; a refused write does not reach the flash; an address off a 32-byte boundary is WRT_ERR_ADR, an aligned write shorter than 32 bytes WRT_ERR_BEN; TI: sheet 119 IRQ_STATUS_RAW ECC_WRITE_NONALIGN and ERR_WRT_TYPE WRT_ERR_ADR "non-aligned address" / WRT_ERR_BEN "non-contiguous byte enables", silent on the regions checked, on what happens to the write and on a short aligned write; check: on an EVM with a scratch OSPI sector set 0x47010004 bit 0, 0x47010034 = 1, write a word at 0x4_0000_0104 and at 0x4_0000_0100, read 0x47010078 after each (pop with bit 31) and the flash bytes, then repeat at 0x5_0000_0104 (region 3) and 0x5000_0104 (region 1)
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-fss.h"
#include "hw/misc/ti-k3-routeid.h"
#include "migration/vmstate.h"

#define FSS_REVISION        0x00
#define FSS_SYSCONFIG       0x04
#define FSS_FRAG_ADR        0x08    /* FSAS only */
#define FSS_FRAG_CTL        0x0c    /* FSAS only */
#define FSS_IRQ_EOI         0x10
#define FSS_IRQ_STATUS_RAW  0x14
#define FSS_IRQ_STATUS      0x18
#define FSS_IRQ_ENABLE_SET  0x1c
#define FSS_IRQ_ENABLE_CLR  0x20
#define FSS_ECC_RGSTRT      0x30
#define FSS_ECC_RGSIZ       0x34
#define FSS_ERR_ECC_ADR     0x70
#define FSS_ERR_ECC_TYPE    0x74
#define FSS_ERR_WRT_TYPE    0x78

#define SYSCONFIG_RW        0x1cb
#define FSAS_SYSCONFIG_RW   0x1c9   /* sheet 119: bit 1 reserved */
#define SYSCONFIG_HB_OSPI   BIT(1)
#define SYSCONFIG_ECC_EN    BIT(0)
#define FRAG_CTL_RW         0x3
#define FRAG_CTL_RESET      0x3     /* FRAG_HI, FRAG_LO */
#define IRQ_BITS            0x7
#define IRQ_WRITE_NONALIGN  BIT(2)
#define IRQ_ECC_2BIT        BIT(1)
#define IRQ_ECC_1BIT        BIT(0)
#define ERR_VALID           BIT(31)
#define WRT_ERR_BEN         BIT(13)
#define WRT_ERR_ADR         BIT(12)
#define ECC_BLOCK           32      /* bytes */

static void fss_update_irq(TIK3FssGenRegs *g)
{
    qemu_set_irq(g->irq, !!(g->raw & g->enable));
}

static void fss_update_path(TIK3FssState *s)
{
    bool hb = s->gen.sysconfig & SYSCONFIG_HB_OSPI;

    if (s->dac[0]) {
        memory_region_set_enabled(s->dac[0], !hb);
    }
    if (s->hb_data) {
        memory_region_set_enabled(s->hb_data, hb);
    }
}

static const char *fss_name(TIK3FssGenRegs *g)
{
    return g->fsas ? "ti-k3-fss (FSAS)" : "ti-k3-fss";
}

/* Whether block @g has a register at @addr */
static bool fss_has_reg(TIK3FssGenRegs *g, hwaddr addr)
{
    switch (addr) {
    case FSS_REVISION:
        return !g->fsas;
    case FSS_FRAG_ADR:
    case FSS_FRAG_CTL:
        return g->fsas;
    case FSS_SYSCONFIG:
    case FSS_IRQ_EOI:
    case FSS_IRQ_STATUS_RAW:
    case FSS_IRQ_STATUS:
    case FSS_IRQ_ENABLE_SET:
    case FSS_IRQ_ENABLE_CLR:
    case FSS_ECC_RGSTRT:
    case FSS_ECC_RGSIZ:
    case FSS_ERR_ECC_ADR:
    case FSS_ERR_ECC_TYPE:
    case FSS_ERR_WRT_TYPE:
        return true;
    default:
        return false;
    }
}

static uint64_t fss_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3FssGenRegs *g = opaque;

    if (!fss_has_reg(g, addr)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of offset 0x%"
                      HWADDR_PRIx ": no register\n", fss_name(g), addr);
        return 0;
    }
    switch (addr) {
    case FSS_REVISION:
        return 0x68501101;
    case FSS_SYSCONFIG:
        return g->sysconfig;
    case FSS_FRAG_ADR:
        return g->frag_adr;
    case FSS_FRAG_CTL:
        return g->frag_ctl;
    case FSS_IRQ_STATUS_RAW:
        return g->raw;
    case FSS_IRQ_STATUS:
        return g->raw & g->enable;
    case FSS_IRQ_ENABLE_SET:
    case FSS_IRQ_ENABLE_CLR:
        return g->enable;
    case FSS_ECC_RGSTRT:
        return g->rgstrt;
    case FSS_ECC_RGSIZ:
        return g->rgsiz;
    case FSS_ERR_ECC_ADR:
        return g->ecc_n ? g->ecc_adr[0] : 0;
    case FSS_ERR_ECC_TYPE:
        return g->ecc_n ? ERR_VALID | g->ecc_type[0] : 0;
    case FSS_ERR_WRT_TYPE:
        return g->wrt_n ? ERR_VALID | g->wrt_type[0] : 0;
    default:                            /* IRQ_EOI */
        return 0;
    }
}

static void fss_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    TIK3FssGenRegs *g = opaque;

    if (!fss_has_reg(g, addr)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of offset 0x%"
                      HWADDR_PRIx ": no register\n", fss_name(g), addr);
        return;
    }
    switch (addr) {
    case FSS_SYSCONFIG:
        g->sysconfig = val & (g->fsas ? FSAS_SYSCONFIG_RW : SYSCONFIG_RW);
        if ((val & SYSCONFIG_ECC_EN) && !g->logged_ecc) {
            g->logged_ecc = true;
            qemu_log_mask(LOG_UNIMP, "%s: SYSCONFIG ECC_EN: the ECC codes "
                          "are not modelled, data passes unchanged%s\n",
                          fss_name(g), g->fsas ? " (the write check is "
                          "modelled)" : "");
        }
        if (!g->fsas) {
            fss_update_path(g->fss);
        }
        break;
    case FSS_FRAG_ADR:
        g->frag_adr = val;
        break;
    case FSS_FRAG_CTL:
        g->frag_ctl = val & FRAG_CTL_RW;
        break;
    case FSS_IRQ_EOI:
        qemu_set_irq(g->irq, 0);
        break;
    case FSS_IRQ_STATUS_RAW:
        g->raw |= val & IRQ_BITS;
        break;
    case FSS_IRQ_STATUS:
        g->raw &= ~(val & IRQ_BITS);
        break;
    case FSS_IRQ_ENABLE_SET:
        g->enable |= val & IRQ_BITS;
        break;
    case FSS_IRQ_ENABLE_CLR:
        g->enable &= ~(val & IRQ_BITS);
        break;
    case FSS_ECC_RGSTRT:
        g->rgstrt = val & 0xfffff;
        break;
    case FSS_ECC_RGSIZ:
        g->rgsiz = val & 0xfffff;
        break;
    case FSS_ERR_ECC_TYPE:
        if ((val & ERR_VALID) && g->ecc_n) {
            g->ecc_n--;
            memmove(g->ecc_adr, g->ecc_adr + 1,
                    g->ecc_n * sizeof(g->ecc_adr[0]));
            memmove(g->ecc_type, g->ecc_type + 1,
                    g->ecc_n * sizeof(g->ecc_type[0]));
        }
        break;
    case FSS_ERR_WRT_TYPE:
        if ((val & ERR_VALID) && g->wrt_n) {
            g->wrt_n--;
            memmove(g->wrt_type, g->wrt_type + 1,
                    g->wrt_n * sizeof(g->wrt_type[0]));
        }
        break;
    default:                            /* REVISION, ERR_ECC_BLOCK_ADR: R */
        break;
    }
    fss_update_irq(g);
}

static const MemoryRegionOps fss_ops = {
    .read = fss_read,
    .write = fss_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ---- fss_fsas_otfa_regs (sheet 119) ---- */

#define OTFA_REVID          0x000
#define OTFA_SCFG           0x004
#define OTFA_ISR            0x008
#define OTFA_IS             0x00c
#define OTFA_IES            0x010
#define OTFA_IEC            0x014
#define OTFA_CCFG           0x018
#define OTFA_CSTATUS        0x01c
#define OTFA_REGION0        0x020   /* four regions, 80h apart */
#define OTFA_REGION_SIZE    0x080
#define OTFA_IRQADDINFO0    0x220
#define OTFA_IRQADDINFO1    0x224
#define OTFA_MACCACHEINFO   0x228
#define OTFA_RMWRMCNT       0x22c
#define OTFA_END            0x230

#define OTFA_REVID_VALUE    0x47500100
#define OTFA_SCFG_RESET     0x2     /* IDLE_MODE */
#define OTFA_IRQ_BITS       0xffff  /* MAC_ERR, WRT_ERR, REGION_BV, CTR_WKV */
#define OTFA_CCFG_MASTER_EN BIT(31)

/* R/W bits of the stored word at @off (0: read-only or no register) */
static uint32_t otfa_rw_mask(hwaddr off)
{
    switch (off) {
    case OTFA_SCFG:
        return 0x3;                     /* IDLE_MODE */
    case OTFA_CCFG:
        return 0x8000037f;              /* MASTER_EN_RD, ERROR_RESP_EN,
                                         * OTFA_WAIT, CACHE_*, KEY_SIZE,
                                         * RD_WRT_OPT */
    case OTFA_REVID:
    case OTFA_CSTATUS:                  /* BUSY R; stall counts W1TC */
    case OTFA_IRQADDINFO0:
    case OTFA_IRQADDINFO1:
    case OTFA_MACCACHEINFO:
    case OTFA_RMWRMCNT:
        return 0;
    }
    if (off >= OTFA_REGION0 && off < OTFA_IRQADDINFO0) {
        switch ((off - OTFA_REGION0) % OTFA_REGION_SIZE) {
        case 0x0:                       /* RGCFGr: WRT_PROTECT, MAC_MODE,
                                         * AES_MODE */
            return 0x1f;
        case 0x4:                       /* RGMACSTr M_START */
        case 0x8:                       /* RGSTr R_START */
        case 0xc:                       /* RGSIr R_SIZE */
            return 0xfffff;
        default:                        /* RKEYEr, RKEYEPr, RKEYAr,
                                         * RKEYAPr, RIVr */
            return 0xffffffff;
        }
    }
    return 0;
}

static void otfa_update_irq(TIK3FssOtfa *o)
{
    qemu_set_irq(o->irq, !!(o->isr & o->ien));
}

static uint64_t otfa_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3FssOtfa *o = opaque;

    switch (addr) {
    case OTFA_ISR:
        return o->isr;
    case OTFA_IS:
        return o->isr & o->ien;
    case OTFA_IES:
    case OTFA_IEC:
        return o->ien;
    }
    if (addr >= OTFA_END) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-fss (OTFA): read of offset 0x%"
                      HWADDR_PRIx ": no register\n", addr);
        return 0;
    }
    return o->regs[addr / 4];
}

static void otfa_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    TIK3FssOtfa *o = opaque;
    uint32_t mask;

    switch (addr) {
    case OTFA_ISR:
        o->isr |= val & OTFA_IRQ_BITS;
        break;
    case OTFA_IS:
        o->isr &= ~(val & OTFA_IRQ_BITS);
        break;
    case OTFA_IES:
        o->ien |= val & OTFA_IRQ_BITS;
        break;
    case OTFA_IEC:
        o->ien &= ~(val & OTFA_IRQ_BITS);
        break;
    default:
        if (addr >= OTFA_END) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-fss (OTFA): write of "
                          "offset 0x%" HWADDR_PRIx ": no register\n", addr);
            return;
        }
        mask = otfa_rw_mask(addr);      /* R bits keep their value */
        o->regs[addr / 4] = (o->regs[addr / 4] & ~mask) | (val & mask);
        if (addr == OTFA_CCFG && (val & OTFA_CCFG_MASTER_EN) &&
            !o->logged_crypto) {
            o->logged_crypto = true;
            qemu_log_mask(LOG_UNIMP, "ti-k3-fss (OTFA): CCFG MASTER_EN_RD: "
                          "no AES or MAC engine, data passes unchanged (the "
                          "region write protection is modelled)\n");
        }
        break;
    }
    otfa_update_irq(o);
}

static const MemoryRegionOps otfa_ops = {
    .read = otfa_read,
    .write = otfa_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void otfa_reset(TIK3FssOtfa *o)
{
    memset(o->regs, 0, sizeof(o->regs));
    o->regs[OTFA_REVID / 4] = OTFA_REVID_VALUE;
    o->regs[OTFA_SCFG / 4] = OTFA_SCFG_RESET;
    o->isr = 0;
    o->ien = 0;
    otfa_update_irq(o);
}

/* A write error capture (ERR_WRT_TYPE bits 13:0) and its event */
static void fss_push_wrt(TIK3FssGenRegs *g, uint32_t type)
{
    if (g->wrt_n < TI_K3_FSS_ERR_STACK) {
        g->wrt_type[g->wrt_n++] = type & 0x3fff;
    }
    g->raw |= IRQ_WRITE_NONALIGN;
    fss_update_irq(g);
}

/*
 * The FSAS's ECC write check on a write of @size bytes at offset @off of
 * FSS0's region 0: with ECC_EN and an ECC region of non-zero size that the
 * write touches, a write not aligned to a 32-byte block or not a multiple
 * of 32 bytes is captured and refused (true).
 */
static bool fsas_write_refused(TIK3FssState *s, hwaddr off, unsigned size,
                               MemTxAttrs attrs)
{
    TIK3FssGenRegs *g = &s->fsas;
    /* sheet 119 R_SIZE: 1 is 4 KB, 0xF_FFFF is 4 GB */
    uint64_t pages = g->rgsiz == 0xfffff ? 1u << 20 : g->rgsiz;
    uint64_t start = (uint64_t)g->rgstrt << 12;
    uint64_t end = start + (pages << 12);
    uint16_t rid = 0;

    if (!(g->sysconfig & SYSCONFIG_ECC_EN) || !g->rgsiz ||
        off + size <= start || off >= end) {
        return false;
    }
    if (!(off % ECC_BLOCK) && !(size % ECC_BLOCK)) {
        return false;
    }
    ti_k3_routeid_get(attrs, &rid);
    fss_push_wrt(g, (off % ECC_BLOCK ? WRT_ERR_ADR : WRT_ERR_BEN) | rid);
    return true;
}

#define OTFA_REGIONS        4
#define OTFA_RGCFG_WRT_PROTECT BIT(4)
#define OTFA_ISR_WRT_ERR(r) BIT(8 + (r))

/*
 * The OTFA's write protection on a write of @size bytes at flash offset
 * @off of FSS0 (regions 0 and 1): with CCFG MASTER_EN_RD, every region of
 * non-zero size that the write touches and whose RGCFG WRT_PROTECT is set
 * raises its WRT_ERR event; IRQADDINFO0 takes the offset and the write is
 * refused (true).
 */
static bool otfa_write_refused(TIK3FssOtfa *o, hwaddr off, unsigned size)
{
    uint32_t ev = 0;

    if (!(o->regs[OTFA_CCFG / 4] & OTFA_CCFG_MASTER_EN)) {
        return false;
    }
    for (int r = 0; r < OTFA_REGIONS; r++) {
        hwaddr rg = OTFA_REGION0 + r * OTFA_REGION_SIZE;
        uint64_t start = (uint64_t)o->regs[(rg + 0x8) / 4] << 12;  /* RGST */
        uint64_t len = (uint64_t)o->regs[(rg + 0xc) / 4] << 12;    /* RGSI */

        if ((o->regs[rg / 4] & OTFA_RGCFG_WRT_PROTECT) &&
            off < start + len && off + size > start) {
            ev |= OTFA_ISR_WRT_ERR(r);
        }
    }
    if (!ev) {
        return false;
    }
    o->isr |= ev;
    o->regs[OTFA_IRQADDINFO0 / 4] = off;
    otfa_update_irq(o);
    return true;
}

/*
 * The power gate of the data paths (TRM SPRUJ52E 12.3.1.4.3: software
 * enables the interface's LPSC before FSS transactions use it, and
 * transactions to a powered-down interface are blocked; Table 5-13: OSPI0
 * WKUP_PSC0 LPSC 10, OSPI1 11, HyperBus 12, all in PD 0). With the
 * machine's psc-gate the data windows of path @k check the LPSC of the
 * interface the path serves (FSS0: OSPI0, or HyperBus with HB_OSPI 1;
 * FSS1: OSPI1), as hw/arm/ti-j784s4-psc-gate.c does for the register
 * windows: "log" passes the access and logs the first one, "on" also
 * blocks it. The FSS itself is in LPSC 0 (always on) and is not gated.
 * HW-VERIFY(psc): a read through an FSS data window (region 0 or boot space) whose interface's LPSC is not Enable or whose PD is off returns 0 and a write is dropped, the flash untouched (psc-gate=on); TI: 12.3.1.4.3 "transactions to a powered-down interface" are blocked, what a blocked access returns is not given (as for the register windows); check: on an EVM at the U-Boot prompt, after sf probe, put WKUP_PSC0 LPSC 10 in SwRstDisable (mw.l 0x42000a28 0; mw.l 0x42000120 1) and md.l 0x50000000 4: 0, a hang or a data abort
 */
static bool fss_path_powered(TIK3FssState *s, int k, bool hb, bool wr,
                             hwaddr off)
{
    unsigned lpsc, state;
    bool pd_on;

    if (!s->psc || !s->psc_gate) {
        return true;
    }
    lpsc = hb ? s->lpsc_hb : s->lpsc_ospi[k];
    state = ti_k3_psc_module_state(s->psc, lpsc);
    pd_on = ti_k3_psc_domain_on(s->psc, ti_k3_psc_lpsc_domain(s->psc, lpsc));
    if (state == 3 && pd_on) {
        return true;
    }
    if (!s->logged_gate[k]) {
        s->logged_gate[k] = true;
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-fss: FSS%d data %s at flash "
                      "offset 0x%" HWADDR_PRIx " while %s's LPSC %u is in "
                      "state %u, PD %s%s\n", k, wr ? "write" : "read", off,
                      hb ? "HyperBus" : (k ? "OSPI1" : "OSPI0"), lpsc,
                      state, pd_on ? "on" : "off",
                      s->psc_gate >= 2 ? " (read 0, write dropped)" : "");
    }
    return s->psc_gate < 2;
}

/* A data region access of path @k at flash offset @off */
static MemTxResult fss_forward(TIK3FssState *s, int k, hwaddr off,
                               uint64_t *data, unsigned size, bool wr,
                               MemTxAttrs attrs)
{
    MemOp op = size_memop(size) | MO_LE;
    MemoryRegion *mr = s->dac[k];
    bool hb = k == 0 && (s->gen.sysconfig & SYSCONFIG_HB_OSPI);

    if (hb) {
        mr = s->hb_data;
    }
    if (!fss_path_powered(s, k, hb, wr, off)) {
        if (!wr) {
            *data = 0;
        }
        return MEMTX_OK;
    }
    if (!mr) {
        if (!s->logged_hb) {
            s->logged_hb = true;
            qemu_log_mask(LOG_UNIMP, "ti-k3-fss: FSS%d data access with the "
                          "HyperBus path selected and no HyperBus "
                          "controller (or no controller)\n", k);
        }
        if (!wr) {
            *data = 0;
        }
        return MEMTX_OK;
    }
    return wr ? memory_region_dispatch_write(mr, off, *data, op, attrs)
              : memory_region_dispatch_read(mr, off, data, op, attrs);
}

/* Boot space: the boot block MCU_FSS_CTRL selects for path @k */
static bool fss_boot_offset(TIK3FssState *s, int k, hwaddr *addr)
{
    uint32_t ctrl = 0, seg;
    uint64_t bsize;

    if (s->ctrlmmr) {
        ti_k3_ctrlmmr_rw_get(s->ctrlmmr, s->fss_ctrl_offset, &ctrl);
    }
    ctrl >>= 16 * k;
    bsize = (ctrl & BIT(8)) ? 128 * MiB : 64 * MiB;
    seg = ctrl & ((ctrl & BIT(8)) ? 0x1f : 0x3f);
    if (*addr >= bsize) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-fss: FSS%d boot space access "
                      "at 0x%" HWADDR_PRIx " above the boot size\n", k,
                      *addr);
        return false;
    }
    *addr += seg * bsize;
    return true;
}

typedef struct FssRegion {
    TIK3FssState *s;
    int k;
    bool boot;
} FssRegion;

static MemTxResult fss_data_read(void *opaque, hwaddr addr, uint64_t *data,
                                 unsigned size, MemTxAttrs attrs)
{
    FssRegion *r = opaque;

    *data = 0;
    if (r->boot && !fss_boot_offset(r->s, r->k, &addr)) {
        return MEMTX_OK;
    }
    return fss_forward(r->s, r->k, addr, data, size, false, attrs);
}

static MemTxResult fss_data_write(void *opaque, hwaddr addr, uint64_t data,
                                  unsigned size, MemTxAttrs attrs)
{
    FssRegion *r = opaque;

    if (r->boot && !fss_boot_offset(r->s, r->k, &addr)) {
        return MEMTX_OK;
    }
    /* FSS0's regions 0 and 1 pass the OTFA, then the ECC check (region 0) */
    if (r->k == 0 && otfa_write_refused(&r->s->otfa, addr, size)) {
        return MEMTX_OK;
    }
    if (!r->boot && r->k == 0 && fsas_write_refused(r->s, addr, size, attrs)) {
        return MEMTX_OK;
    }
    return fss_forward(r->s, r->k, addr, &data, size, true, attrs);
}

static const MemoryRegionOps fss_data_ops = {
    .read_with_attrs = fss_data_read,
    .write_with_attrs = fss_data_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 8 },
};

/* An ECC error capture (see "Injection" above) and its event */
static void fss_push_ecc(TIK3FssGenRegs *g, uint64_t val)
{
    if (g->ecc_n < TI_K3_FSS_ERR_STACK) {
        g->ecc_adr[g->ecc_n] = (uint32_t)val & ~0x1fu;
        g->ecc_type[g->ecc_n] = (val >> 32) & 0x3f;
        g->ecc_n++;
    }
    g->raw |= (val >> 32) & 2 ? IRQ_ECC_2BIT : IRQ_ECC_1BIT;
    fss_update_irq(g);
}

static void fss_inject_ecc(Object *obj, Visitor *v, const char *name,
                           void *opaque, Error **errp)
{
    uint64_t val;

    if (!visit_type_uint64(v, name, &val, errp)) {
        return;
    }
    fss_push_ecc(&TI_K3_FSS(obj)->gen, val);
}

static void fss_inject_fsas_ecc(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    uint64_t val;

    if (!visit_type_uint64(v, name, &val, errp)) {
        return;
    }
    fss_push_ecc(&TI_K3_FSS(obj)->fsas, val);
}

static void fss_inject_wrt(Object *obj, Visitor *v, const char *name,
                           void *opaque, Error **errp)
{
    uint32_t val;

    if (!visit_type_uint32(v, name, &val, errp)) {
        return;
    }
    fss_push_wrt(&TI_K3_FSS(obj)->gen, val);
}

static void fss_gen_reset(TIK3FssGenRegs *g)
{
    g->sysconfig = 0;
    g->raw = 0;
    g->enable = 0;
    g->rgstrt = 0;
    g->rgsiz = 0;
    g->frag_adr = 0;
    g->frag_ctl = g->fsas ? FRAG_CTL_RESET : 0;
    g->ecc_n = 0;
    g->wrt_n = 0;
    memset(g->ecc_adr, 0, sizeof(g->ecc_adr));
    memset(g->ecc_type, 0, sizeof(g->ecc_type));
    memset(g->wrt_type, 0, sizeof(g->wrt_type));
    fss_update_irq(g);
}

static void fss_reset_hold(Object *obj, ResetType type)
{
    TIK3FssState *s = TI_K3_FSS(obj);

    fss_gen_reset(&s->gen);
    fss_gen_reset(&s->fsas);
    otfa_reset(&s->otfa);
    fss_update_path(s);
    s->logged_gate[0] = s->logged_gate[1] = false;
}

static int fss_post_load(void *opaque, int version_id)
{
    TIK3FssState *s = opaque;

    if (s->gen.ecc_n > TI_K3_FSS_ERR_STACK ||
        s->gen.wrt_n > TI_K3_FSS_ERR_STACK ||
        s->fsas.ecc_n > TI_K3_FSS_ERR_STACK ||
        s->fsas.wrt_n > TI_K3_FSS_ERR_STACK) {
        return -EINVAL;
    }
    fss_update_path(s);
    return 0;
}

static void fss_realize(DeviceState *dev, Error **errp)
{
    TIK3FssState *s = TI_K3_FSS(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    static const char * const bname[] = { "ti-k3-fss.boot0",
                                          "ti-k3-fss.boot1" };
    static const char * const ename[] = { "ti-k3-fss.region0-0",
                                          "ti-k3-fss.region0-1" };

    s->gen.fss = s;
    s->fsas.fss = s;
    s->fsas.fsas = true;
    memory_region_init_io(&s->mmio, OBJECT(s), &fss_ops, &s->gen,
                          TYPE_TI_K3_FSS, 0x100);
    sysbus_init_mmio(sbd, &s->mmio);
    for (int k = 0; k < TI_K3_FSS_PATHS; k++) {
        if (s->ospi[k]) {
            s->dac[k] = sysbus_mmio_get_region(SYS_BUS_DEVICE(s->ospi[k]), 1);
        }
    }
    if (s->hbmc) {
        s->hb_data = sysbus_mmio_get_region(SYS_BUS_DEVICE(s->hbmc), 1);
    }
    for (int k = 0; k < TI_K3_FSS_PATHS; k++) {
        FssRegion *r = g_new0(FssRegion, 1);

        r->s = s;
        r->k = k;
        r->boot = true;
        memory_region_init_io(&s->boot[k], OBJECT(s), &fss_data_ops, r,
                              bname[k], 128 * MiB);
        sysbus_init_mmio(sbd, &s->boot[k]);
    }
    for (int k = 0; k < TI_K3_FSS_PATHS; k++) {
        FssRegion *r = g_new0(FssRegion, 1);

        r->s = s;
        r->k = k;
        memory_region_init_io(&s->ext[k], OBJECT(s), &fss_data_ops, r,
                              ename[k], 4 * GiB);
        sysbus_init_mmio(sbd, &s->ext[k]);
    }
    memory_region_init_io(&s->fsas_mmio, OBJECT(s), &fss_ops, &s->fsas,
                          TYPE_TI_K3_FSS ".fsas", 0x100);
    sysbus_init_mmio(sbd, &s->fsas_mmio);
    memory_region_init_io(&s->otfa_mmio, OBJECT(s), &otfa_ops, &s->otfa,
                          TYPE_TI_K3_FSS ".otfa", 0x1000);
    sysbus_init_mmio(sbd, &s->otfa_mmio);
    sysbus_init_irq(sbd, &s->gen.irq);
    sysbus_init_irq(sbd, &s->fsas.irq);
    sysbus_init_irq(sbd, &s->otfa.irq);
}

static const VMStateDescription vmstate_fss = {
    .name = TYPE_TI_K3_FSS,
    .version_id = 3,
    .minimum_version_id = 1,
    .post_load = fss_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(gen.sysconfig, TIK3FssState),
        VMSTATE_UINT32(gen.raw, TIK3FssState),
        VMSTATE_UINT32(gen.enable, TIK3FssState),
        VMSTATE_UINT32(gen.rgstrt, TIK3FssState),
        VMSTATE_UINT32(gen.rgsiz, TIK3FssState),
        VMSTATE_UINT32_ARRAY(gen.ecc_adr, TIK3FssState, TI_K3_FSS_ERR_STACK),
        VMSTATE_UINT32_ARRAY(gen.ecc_type, TIK3FssState, TI_K3_FSS_ERR_STACK),
        VMSTATE_UINT32_ARRAY(gen.wrt_type, TIK3FssState, TI_K3_FSS_ERR_STACK),
        VMSTATE_UINT8(gen.ecc_n, TIK3FssState),
        VMSTATE_UINT8(gen.wrt_n, TIK3FssState),
        /* version 2: the FSAS genregs */
        VMSTATE_UINT32_V(fsas.sysconfig, TIK3FssState, 2),
        VMSTATE_UINT32_V(fsas.raw, TIK3FssState, 2),
        VMSTATE_UINT32_V(fsas.enable, TIK3FssState, 2),
        VMSTATE_UINT32_V(fsas.rgstrt, TIK3FssState, 2),
        VMSTATE_UINT32_V(fsas.rgsiz, TIK3FssState, 2),
        VMSTATE_UINT32_V(fsas.frag_adr, TIK3FssState, 2),
        VMSTATE_UINT32_V(fsas.frag_ctl, TIK3FssState, 2),
        VMSTATE_UINT32_ARRAY_V(fsas.ecc_adr, TIK3FssState,
                               TI_K3_FSS_ERR_STACK, 2),
        VMSTATE_UINT32_ARRAY_V(fsas.ecc_type, TIK3FssState,
                               TI_K3_FSS_ERR_STACK, 2),
        VMSTATE_UINT32_ARRAY_V(fsas.wrt_type, TIK3FssState,
                               TI_K3_FSS_ERR_STACK, 2),
        VMSTATE_UINT8_V(fsas.ecc_n, TIK3FssState, 2),
        VMSTATE_UINT8_V(fsas.wrt_n, TIK3FssState, 2),
        /* version 3: the OTFA registers */
        VMSTATE_UINT32_ARRAY_V(otfa.regs, TIK3FssState,
                               TI_K3_FSS_OTFA_WORDS, 3),
        VMSTATE_UINT32_V(otfa.isr, TIK3FssState, 3),
        VMSTATE_UINT32_V(otfa.ien, TIK3FssState, 3),
        VMSTATE_END_OF_LIST()
    },
};

static const Property fss_props[] = {
    DEFINE_PROP_LINK("ospi0", TIK3FssState, ospi[0], TYPE_DEVICE,
                     DeviceState *),
    DEFINE_PROP_LINK("ospi1", TIK3FssState, ospi[1], TYPE_DEVICE,
                     DeviceState *),
    DEFINE_PROP_LINK("hbmc", TIK3FssState, hbmc, TYPE_DEVICE,
                     DeviceState *),
    DEFINE_PROP_LINK("ctrlmmr", TIK3FssState, ctrlmmr, TYPE_TI_K3_CTRLMMR,
                     TIK3CtrlMmrState *),
    DEFINE_PROP_UINT32("fss-ctrl-offset", TIK3FssState, fss_ctrl_offset,
                       0x40a0),
    DEFINE_PROP_LINK("psc", TIK3FssState, psc, TYPE_TI_K3_PSC,
                     TIK3PscState *),
    DEFINE_PROP_UINT8("psc-gate", TIK3FssState, psc_gate, 0),
    DEFINE_PROP_UINT8("lpsc-ospi0", TIK3FssState, lpsc_ospi[0], 10),
    DEFINE_PROP_UINT8("lpsc-ospi1", TIK3FssState, lpsc_ospi[1], 11),
    DEFINE_PROP_UINT8("lpsc-hyperbus", TIK3FssState, lpsc_hb, 12),
};

static void fss_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = fss_realize;
    dc->vmsd = &vmstate_fss;
    rc->phases.hold = fss_reset_hold;
    device_class_set_props(dc, fss_props);
    object_class_property_add(oc, "inject-ecc-error", "uint64", NULL,
                              NULL, fss_inject_ecc, NULL, NULL);
    object_class_property_add(oc, "inject-write-error", "uint32", NULL,
                              NULL, fss_inject_wrt, NULL, NULL);
    object_class_property_add(oc, "inject-fsas-ecc-error", "uint64", NULL,
                              NULL, fss_inject_fsas_ecc, NULL, NULL);
}

static const TypeInfo fss_info = {
    .name = TYPE_TI_K3_FSS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3FssState),
    .class_init = fss_class_init,
};

static void fss_register(void)
{
    type_register_static(&fss_info);
}

type_init(fss_register)
