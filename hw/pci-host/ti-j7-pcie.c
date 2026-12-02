/*
 * TI J7 PCIe subsystem (Cadence PCIe controller in TI's wrapper):
 * link state, CP_INTD interrupt aggregation, SERDES PLL access gate
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Step 1 of the J784S4 PCIe model: the subsystem as a Root Port with
 * nothing on its link. Sources: TRM SPRUJ52E 12.2.3.3.1.3, 12.2.3.3.4.1 (Tables
 * 12-181 to 12-183), 12.2.3.3.4.6.3, 12.2.3.3.14 (Table 12-189);
 * register workbook J784S4_Registers_Public_20250808 sheet 217_PCIE0;
 * appendix J784S4_Appendix_Public_20250628 sheet 002 (interrupt
 * outputs); TI Linux pci-j721e.c and pcie-cadence-host.c
 * (ti-linux-kernel 11.02.18), the client this step is for.
 *
 * Three windows per instance (PCIEn, n = 0-3):
 * - INTD_CFG (0x02900000 + 0x10000 n, 4 KB), the CP_INTD aggregator:
 *   ENABLE_REG_SYS_0-2 set (W1TS) and ENABLE_CLR_REG_SYS_0-2 clear
 *   (W1TC) one enable mask per word, both read it; STATUS_REG_SYS_0/1
 *   show the controller's level signals (Tables 12-181/12-182, "all
 *   PCIe controller signals being aggregated are of type 'level'");
 *   STATUS_REG_SYS_2 latches the pulse signals of Table 12-183 and takes
 *   a software set (W1TS), STATUS_CLR_REG_SYS_2 clears (W1TC). Each
 *   aggregated output (DOWNSTREAM, FLR, LEGACY, PWR_STATE, DPA, ERROR,
 *   HOT_RESET, LINK_STATE, PTM_VALID) pulses when its enabled status goes
 *   from none to some; USER_CFG EOI_VECTOR 0-3 pulses DOWNSTREAM, FLR,
 *   LEGACY or PWR_STATE again while an enabled level is still asserted
 *   (12.2.3.3.4.1).
 * - USER_CFG (0x02907000 + 0x10000 n, 1 KB): CMD_STATUS
 *   LINK_TRAINING_ENABLE starts the LTSSM; LINKSTATUS shows its state
 *   (LTSSM_STATE, Table 12-189 codes) and LINK_STATUS; RSTCMD
 *   INIT_HOT_RESET holds the LTSSM in Detect.Quiet while 1 and restarts
 *   training when cleared; EOI_VECTOR stored with its effects above.
 * - the controller (DBN_CFG, 0x0D000000 + 0x800000 n, 8 MB): accesses
 *   before the SERDES PLL serving this PCIe is locked end with a bus
 *   error (12.2.3.3.1.3: "will complete with a read/write status error
 *   in CBASS_SLV2"); after it, LM PL_CONFIG_0 (0x100000) shows the LTSSM
 *   state and link status (LS) the user registers show. The Root Port's
 *   type 1 header words that LM registers shape (TI Linux
 *   cdns_pcie_host_init_root_port() programs them): VENDOR_ID_DEVICE_ID
 *   (VID = LM VENDOR_ID_REG VID), REVISION_ID_CLASS_CODE, RC_BAR_0/1
 *   (kind and aperture from LM RC_BAR_CONFIG_REG), the I/O and
 *   prefetchable windows (PCIE_IO_BASE_LIMIT(_UPPER),
 *   PCIE_PREFETCH_BASE_LIMIT/_UPPER/LIMIT_UPPER: present, 32/64-bit, R/W
 *   only as RC_BAR_CONFIG_REG enables them) and the secondary status
 *   bits (W1TC); the same header at +0x200000 is the local-management
 *   view (APB address bit 21) that also writes DID, the class code and
 *   the status bits. The other header words' read-only fields are not
 *   writable there (LOG_UNIMP).
 * - CPTS_CFG (0x02906000 + 0x10000 n, 1 KB), the subsystem's time sync
 *   module (12.2.3.3.10, Table 12-178): a ti-k3-cpts child (the counter,
 *   event FIFO, TS_COMP, TS_SYNC, GENF0, ESTF0, hardware pushes; see
 *   hw/timer/ti-k3-cpts.c) with sheet 217's IDVER 4E8A010Bh, no
 *   TS_CONFIG, one GENF and one ESTF, CONTROL bits 17:16. Its EVNT_PEND
 *   is the PCIE_CPTS_PEND output; its GPIOs are passed through (the SoC
 *   wires GENF0, SYNC, COMP and HW2_TS_PUSH). HW1_TS_PUSH (the PTM local
 *   timer, 12.2.3.3.10) is not driven: no PTM. RCLK: rclk-hz (250 MHz).
 * Every other register of the three windows is left to the SoC's store
 * of TI's reset values (the "fallback", ti-j784s4-unmodelled.c's stub
 * table, logged under -d unimp as before).
 *
 * The link: no PCIe device is attached in this step, so with training
 * enabled and the SERDES PLL locked the LTSSM goes round Detect.Quiet
 * (12 ms, the PCIe Base Specification's Detect.Quiet timeout) and
 * Detect.Active (receiver detection, finds none) and LINKSTATUS
 * LINK_STATUS stays 00b "No receivers detected": TI Linux's
 * j721e_pcie_link_up() is false, cdns_pcie_host_wait_for_link() times
 * out ("PCIe link never came up", dev_dbg) and only the Root Port on bus
 * 0 is scanned. Without the PLL, or with training disabled, the LTSSM
 * stays in Detect.Quiet (CMD_STATUS: "Setting it to 0 forces the LTSSM
 * to stay in the Detect.Quiet state"). The link never comes up, so the
 * controller never raises link_state (LINK_DOWN_RESET_OUT, 12.2.3.3.4.6.3)
 * by itself; software can set any SYS_2 status (W1TS) and so raise each
 * pulse output.
 *
 * Not modelled (step 2 and later): a link partner, link up, the PCI bus
 * behind the outbound ATU, config TLPs, MSI/INTx reception, EP mode,
 * hot reset and the reset limitations (12.2.3.3.2), power states,
 * PTM, the PHY and LOCAL level outputs (stay low), the CPTS, VMAP, the
 * gate on ECC_AGGR1 (a separate model, ti-k3-safety's periph-ecc).
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/pci-host/ti-j7-pcie.h"
#include "migration/vmstate.h"
#include "trace.h"

/* INTD_CFG (sheet 217_PCIE0, PCIE_CORE_PCIE_INTD_CFG_INTD_CFG) */
#define INTD_REVISION           0x000
#define INTD_ENABLE_REG_SYS(k)  (0x100 + 4 * (k))
#define INTD_ENABLE_CLR_SYS(k)  (0x300 + 4 * (k))
#define INTD_STATUS_REG_SYS(k)  (0x500 + 4 * (k))
#define INTD_STATUS_CLR_SYS_2   0x708
#define INTD_INTR_VECTOR        0xa80
#define INTD_REVISION_VALUE     0x6690a200u

/* Valid bits per SYS word (Tables 12-181 to 12-183) */
static const uint32_t intd_mask[3] = { 0x3f, 0x7ffffff, 0xfff };

/* USER_CFG (PCIE_CORE_USER_CFG_USER_CFG) */
#define USER_CMD_STATUS         0x04
#define USER_RSTCMD             0x08
#define USER_LINKSTATUS         0x14
#define USER_EOI_VECTOR         0xc8
#define LINK_TRAINING_ENABLE    BIT(0)
#define INIT_HOT_RESET          BIT(0)

/*
 * DBN_CFG RC_I_RC_PCIE_BASE (sheet 217): LINK_CAP MLW 9:4 fixed by the
 * LANE_COUNT_IN strap input, MLS 3:0 0001b-
 * 0100b for PCIE_GENERATION_SEL 0-3; LINK_CAP_2 SLSV 4:1 0001b, 0011b,
 * 0111b, 1111b for the same strap. On the J784S4 the straps are CTRL_MMR0
 * PCIEn_CTRL GENERATION_SEL and LANE_COUNT (00b 1 lane, 01b 2, 1xb 4).
 */
#define CORE_RC_LINK_CAP        0xcc
#define CORE_RC_LINK_CAP_2      0xec
/* DBN_CFG LM_I_REGF PL_CONFIG_0: LS bit 0, LTSSM 29:24 */
#define CORE_PL_CONFIG_0        0x100000
#define PL_CONFIG_0_LS          BIT(0)
#define PL_CONFIG_0_LTSSM_SHIFT 24
#define PL_CONFIG_0_LTSSM_MASK  (0x3fu << PL_CONFIG_0_LTSSM_SHIFT)

/*
 * DBN_CFG RC_I_RC (the Root Port's type 1 header) and LM_I_REGF words the
 * model owns; CORE_LM_VIEW: the same header through the local-management
 * write view (APB address bit 21, TI Linux CDNS_PCIE_RP_BASE).
 */
#define RC_CFG_SIZE             0x1000
#define CORE_LM_VIEW            0x200000
#define RC_VENDOR_DEVICE        0x000
#define RC_CLASS                0x008
#define RC_BAR(k)               (0x010 + 4 * (k))
#define RC_IO_BASE_LIMIT        0x01c
#define RC_PREF_BASE_LIMIT      0x024
#define RC_PREF_BASE_UPPER      0x028
#define RC_PREF_LIMIT_UPPER     0x02c
#define RC_IO_UPPER             0x030
#define LM_VENDOR_ID            0x100044
#define LM_RC_BAR_CFG           0x100300
#define LM_VENDOR_ID_RESET      0x17cd17cdu
#define LM_RC_BAR_CFG_RESET     0x00002914u
#define LM_RC_BAR_CFG_MASK      0x801fffffu     /* RCBCE, 20:0 */
#define RC_DID_RESET            0x0100
#define RC_BAR0_A_MAX           0x24u           /* 256 GB */
#define BARCFG_PIS              BIT(20)
#define BARCFG_PIE              BIT(19)
#define BARCFG_PMS              BIT(18)
#define BARCFG_PME              BIT(17)
#define SEC_STATUS_BITS         0xf9000000u     /* DPE RSE RMA RTA STA, MPE */
#define IO_ADDR_BITS            0xf0f0u         /* ILR 15:12, IBR 7:4 */
#define IO_32BIT                0x0101u         /* IOBS2, IOBS1 */
/* HW-VERIFY(pcie): with RCBARPME set the low nibble of PMBR and PMLR is read-only and reads 1 when RCBARPMS is set (64-bit), 0 otherwise, the other bits R/W, as a PCI-PCI bridge's prefetchable window; TI: sheet 217 PCIE_PREFETCH_BASE_LIMIT says PMBR 15:0 and PMLR 31:16 are read/write when prefetchable memory is enabled and RC_BAR_CONFIG_REG RCBARPMS sets the "width", the nibble silent (Linux pci_read_bridge_windows() wants the PCI encoding); check: on the EVM after Linux's probe, setpci -s 00:00.0 PREF_MEMORY_BASE.l: low nibbles 1; setpci -s 00:00.0 PREF_MEMORY_BASE.l=0 and read: still 00010001 */
#define PREF_ADDR_BITS          0xfff0fff0u
#define PREF_64BIT              0x00010001u

/* Table 12-189 */
#define LTSSM_DETECT_QUIET      0x00
#define LTSSM_DETECT_ACTIVE     0x01

/* HW-VERIFY(pcie): with link training enabled, the SERDES PLL locked and no device on the link the LTSSM spends 12 ms in Detect.Quiet and 10 us in Detect.Active, round and round, and LINK_STATUS stays 00b; TI: TRM 12.2.3.3.14 gives the state codes only, LINKSTATUS LINK_STATUS 00b "No receivers detected", the times silent (12 ms is the PCIe Base Specification's Detect.Quiet timeout, the Detect.Active time is chosen); check: U-Boot on the EVM with no card in the PCIe0 slot after TI Linux's probe sequence, read 0x02907014 in a loop (md.l 0x02907014 1 repeated): LTSSM_STATE (bits 29:24) reads 00h nearly always and 01h now and then, bits 1:0 read 0 */
#define DETECT_QUIET_NS         (12 * SCALE_MS)
#define DETECT_ACTIVE_NS        (10 * SCALE_US)

/* SYS word and bits of each aggregated output; EOI vector (-1: none) */
static const struct {
    uint8_t sys;
    uint32_t bits;
    int8_t eoi;
} intd_group[TI_J7_PCIE_IRQ_NUM] = {
    [TI_J7_PCIE_IRQ_DOWNSTREAM] = { 0, 0x3f, 0 },
    [TI_J7_PCIE_IRQ_FLR]        = { 1, 0x3fffff, 1 },
    [TI_J7_PCIE_IRQ_LEGACY]     = { 1, 0xf << 22, 2 },
    [TI_J7_PCIE_IRQ_PWR_STATE]  = { 1, BIT(26), 3 },
    [TI_J7_PCIE_IRQ_DPA]        = { 2, 0x3f, -1 },
    [TI_J7_PCIE_IRQ_ERROR]      = { 2, 0x7 << 6, -1 },
    [TI_J7_PCIE_IRQ_HOT_RESET]  = { 2, BIT(9), -1 },
    [TI_J7_PCIE_IRQ_LINK_STATE] = { 2, BIT(10), -1 },
    [TI_J7_PCIE_IRQ_PTM]        = { 2, BIT(11), -1 },
};

static bool pcie_is_group(int g)
{
    return intd_group[g].bits != 0;
}

static uint32_t pcie_status(TIJ7PcieState *s, unsigned k)
{
    return k < 2 ? s->intd_level[k] : s->intd_status2;
}

static bool pcie_group_on(TIJ7PcieState *s, int g)
{
    unsigned k = intd_group[g].sys;

    return pcie_status(s, k) & s->intd_enable[k] & intd_group[g].bits;
}

static void pcie_pulse(TIJ7PcieState *s, int g)
{
    s->pulses[g]++;
    trace_ti_j7_pcie_pulse(s->index, g);
    qemu_irq_pulse(s->irq[g]);
}

/* HW-VERIFY(pcie): a CP_INTD output pulses once when the enabled status of its group goes from none to some (a new status bit, or an enable set over a pending status), and not again while some stays; TI: TRM 12.2.3.3.4.1 "takes both level and pulse signals ... and produces the aggregated pulse interrupt outputs", the edge rule silent; check: on the EVM (PCIe0 in RC mode, after Linux's probe), with ENABLE_REG_SYS_2 bit 10 set (0x02900108), write 0x400 to STATUS_REG_SYS_2 (0x02900508) twice without clearing: /proc/interrupts j721e-pcie-link-down-irq counts 1, and "LINK DOWN!" is printed once (Linux's handler clears it, so the second write then counts again: write twice with the handler unbound to see one) */
static void pcie_update(TIJ7PcieState *s)
{
    for (int g = 0; g < TI_J7_PCIE_IRQ_NUM; g++) {
        bool on;

        if (!pcie_is_group(g)) {
            continue;
        }
        on = pcie_group_on(s, g);
        if (on && !s->group_active[g]) {
            pcie_pulse(s, g);
        }
        s->group_active[g] = on;
    }
}

static bool pcie_phy_ready(TIJ7PcieState *s)
{
    return !s->serdes_ready || s->serdes_ready(s->opaque, s->index);
}

static uint8_t pcie_ltssm(TIJ7PcieState *s)
{
    int64_t t;

    if (s->train_start < 0 || !pcie_phy_ready(s) ||
        (s->rstcmd & INIT_HOT_RESET)) {
        return LTSSM_DETECT_QUIET;
    }
    t = (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->train_start) %
        (DETECT_QUIET_NS + DETECT_ACTIVE_NS);
    return t < DETECT_QUIET_NS ? LTSSM_DETECT_QUIET : LTSSM_DETECT_ACTIVE;
}

/* LINKSTATUS: LTSSM_STATE 29:24; LINK_STATUS 1:0 00b (no receivers) */
static uint32_t pcie_linkstatus(TIJ7PcieState *s)
{
    return (uint32_t)pcie_ltssm(s) << 24;
}

static MemTxResult pcie_fallback(TIJ7PcieState *s, hwaddr addr, bool write,
                                 uint64_t *value, unsigned size,
                                 MemTxAttrs attrs)
{
    if (s->fallback) {
        return s->fallback(s->opaque, addr, write, value, size, attrs);
    }
    if (!write) {
        *value = 0;
    }
    return MEMTX_OK;
}

/* INTD_CFG */

static MemTxResult pcie_intd_read(void *opaque, hwaddr off, uint64_t *data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;
    unsigned k = (off >> 2) & 3;

    if (size != 4 || (off & 3)) {
        return pcie_fallback(s, s->intd_base + off, false, data, size, attrs);
    }
    switch (off) {
    case INTD_REVISION:
        *data = INTD_REVISION_VALUE;
        break;
    /* HW-VERIFY(pcie): ENABLE_REG_SYS_k and ENABLE_CLR_REG_SYS_k both read the one enable mask that a 1 written to the first sets and a 1 written to the second clears; TI: sheet 217 calls the fields R/W1TS "Enable Set" and R/W1TC "Enable Clear", what a read returns silent (TI Linux j721e_pcie_config_link_irq() reads ENABLE_REG_SYS_2 and writes it back with the link-down bit set); check: on the EVM write 0x400 to 0x02900108, read 0x02900108 and 0x02900308: both 0x400 (with Linux bound, bit 10 is already set); write 0x400 to 0x02900308: both read 0 */
    case INTD_ENABLE_REG_SYS(0) ... INTD_ENABLE_REG_SYS(2):
    case INTD_ENABLE_CLR_SYS(0) ... INTD_ENABLE_CLR_SYS(2):
        *data = s->intd_enable[k];
        break;
    case INTD_STATUS_REG_SYS(0) ... INTD_STATUS_REG_SYS(2):
        *data = pcie_status(s, k);
        break;
    /* HW-VERIFY(pcie): STATUS_CLR_REG_SYS_2 reads the enabled status (STATUS_REG_SYS_2 AND ENABLE_REG_SYS_2) while STATUS_REG_SYS_2 reads the raw status; TI: sheet 217 calls both "Status", R/W1TS and R/W1TC, what a read of the clear word returns silent; check: on the EVM with ENABLE_REG_SYS_2 (0x02900108) bit 10 clear (unbind j721e-pcie first), write 0x800 to 0x02900508 (PTM status, nothing handles it): 0x02900508 reads 0x800, 0x02900708 reads 0 if it is the enabled status, 0x800 if raw */
    case INTD_STATUS_CLR_SYS_2:
        *data = s->intd_status2 & s->intd_enable[2];
        break;
    /* HW-VERIFY(pcie): INTR_VECTOR_REG_SYS reads 0; TI: sheet 217 "Interrupt Vector", R, reset 0, its encoding silent; check: on the EVM set a status (write 0x400 to 0x02900508 with bit 10 enabled) and read 0x02900A80 */
    case INTD_INTR_VECTOR:
        *data = 0;
        break;
    default:
        return pcie_fallback(s, s->intd_base + off, false, data, size, attrs);
    }
    trace_ti_j7_pcie_intd_read(s->index, off, *data);
    return MEMTX_OK;
}

static MemTxResult pcie_intd_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;
    unsigned k = (off >> 2) & 3;
    uint32_t v = value;

    if (size != 4 || (off & 3)) {
        return pcie_fallback(s, s->intd_base + off, true, &value, size,
                             attrs);
    }
    trace_ti_j7_pcie_intd_write(s->index, off, v);
    switch (off) {
    case INTD_ENABLE_REG_SYS(0) ... INTD_ENABLE_REG_SYS(2):
        s->intd_enable[k] |= v & intd_mask[k];
        break;
    case INTD_ENABLE_CLR_SYS(0) ... INTD_ENABLE_CLR_SYS(2):
        s->intd_enable[k] &= ~v;
        break;
    case INTD_STATUS_REG_SYS(0) ... INTD_STATUS_REG_SYS(1):
        /* R: the controller's levels */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: write to read-only "
                      "INTD STATUS_REG_SYS_%u\n", s->index, k);
        return MEMTX_OK;
    case INTD_STATUS_REG_SYS(2):
        s->intd_status2 |= v & intd_mask[2];
        break;
    case INTD_STATUS_CLR_SYS_2:
        s->intd_status2 &= ~v;
        break;
    case INTD_REVISION:
    case INTD_INTR_VECTOR:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: write to read-only "
                      "INTD register 0x%03" HWADDR_PRIx "\n", s->index, off);
        return MEMTX_OK;
    default:
        return pcie_fallback(s, s->intd_base + off, true, &value, size,
                             attrs);
    }
    pcie_update(s);
    return MEMTX_OK;
}

static const MemoryRegionOps pcie_intd_ops = {
    .read_with_attrs = pcie_intd_read,
    .write_with_attrs = pcie_intd_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

/* USER_CFG */

static MemTxResult pcie_user_read(void *opaque, hwaddr off, uint64_t *data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;

    if (size != 4 || (off & 3)) {
        return pcie_fallback(s, s->user_base + off, false, data, size, attrs);
    }
    switch (off) {
    case USER_CMD_STATUS:
        *data = s->cmd_status;
        break;
    case USER_RSTCMD:
        *data = s->rstcmd;
        break;
    case USER_LINKSTATUS:
        *data = pcie_linkstatus(s);
        break;
    case USER_EOI_VECTOR:
        *data = s->eoi_vector;
        break;
    default:
        return pcie_fallback(s, s->user_base + off, false, data, size, attrs);
    }
    trace_ti_j7_pcie_user_read(s->index, off, *data);
    return MEMTX_OK;
}

static MemTxResult pcie_user_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;
    uint32_t v = value;

    if (size != 4 || (off & 3)) {
        return pcie_fallback(s, s->user_base + off, true, &value, size,
                             attrs);
    }
    trace_ti_j7_pcie_user_write(s->index, off, v);
    switch (off) {
    case USER_CMD_STATUS:
        if ((v & LINK_TRAINING_ENABLE) &&
            !(s->cmd_status & LINK_TRAINING_ENABLE)) {
            s->train_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        } else if (!(v & LINK_TRAINING_ENABLE)) {
            s->train_start = -1;
        }
        s->cmd_status = v & LINK_TRAINING_ENABLE;
        break;
    case USER_RSTCMD:
        /*
         * INIT_HOT_RESET (sheet 217 RSTCMD): the controller keeps the link
         * in hot reset while it is 1 and starts link training again when
         * it goes back to 0. With no link the LTSSM stays in Detect.Quiet
         * while it is 1; its release restarts the Detect cycle (if
         * LINK_TRAINING_ENABLE is set).
         * HW-VERIFY(pcie): with no device on the link, INIT_HOT_RESET = 1 holds the LTSSM in Detect.Quiet and its release restarts Detect at Detect.Quiet; TI: sheet 217 RSTCMD says the controller keeps the link in hot reset while the bit is 1 and initiates link training when it is cleared, silent on a link that is down; check: on an EVM with no card in PCIe slot 0 and LINK_TRAINING_ENABLE set, write 0x02907008 = 1, read LINKSTATUS 0x02907014 a few times (LTSSM 29:24 00h), write 0, read again (00h then 01h after about 12 ms)
         */
        if ((s->rstcmd & INIT_HOT_RESET) && !(v & INIT_HOT_RESET) &&
            (s->cmd_status & LINK_TRAINING_ENABLE)) {
            s->train_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        }
        s->rstcmd = v & INIT_HOT_RESET;
        break;
    case USER_LINKSTATUS:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: write to read-only "
                      "USER_CFG LINKSTATUS\n", s->index);
        break;
    case USER_EOI_VECTOR:
        s->eoi_vector = v & 0xff;
        for (int g = 0; g < TI_J7_PCIE_IRQ_NUM; g++) {
            if (pcie_is_group(g) && intd_group[g].eoi == s->eoi_vector &&
                pcie_group_on(s, g)) {
                pcie_pulse(s, g);
            }
        }
        break;
    default:
        return pcie_fallback(s, s->user_base + off, true, &value, size,
                             attrs);
    }
    return MEMTX_OK;
}

static const MemoryRegionOps pcie_user_ops = {
    .read_with_attrs = pcie_user_read,
    .write_with_attrs = pcie_user_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

/* The controller (DBN_CFG) */

static bool pcie_core_gated(TIJ7PcieState *s, hwaddr off, bool write)
{
    if (!s->serdes_gate || pcie_phy_ready(s)) {
        return false;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: %s of the controller at "
                  "0x%" HWADDR_PRIx " before the SERDES PLL is locked: "
                  "bus error (TRM 12.2.3.3.1.3)\n", s->index,
                  write ? "write" : "read", s->core_base + off);
    return true;
}

/*
 * The Root Port's type 1 header words and the LM registers that shape them
 * (sheet 217 RC_I_RC, LM_I_REGF; TI Linux cdns_pcie_host_init_root_port()).
 */
static bool pcie_rc_owned(hwaddr w)
{
    switch (w) {
    case RC_VENDOR_DEVICE:
    case RC_CLASS:
    case RC_BAR(0):
    case RC_BAR(1):
    case RC_IO_BASE_LIMIT:
    case RC_PREF_BASE_LIMIT:
    case RC_PREF_BASE_UPPER:
    case RC_PREF_LIMIT_UPPER:
    case RC_IO_UPPER:
    case LM_VENDOR_ID:
    case LM_RC_BAR_CFG:
        return true;
    }
    return false;
}

/*
 * RC BAR k (RC_BAR_0/1) as RC_BAR_CONFIG_REG makes it: RCBARkC the kind
 * (0 disabled, 1 32-bit I/O, 4/5 32-bit memory non-/prefetchable, 6/7 for
 * BAR0 64-bit memory with BAR1 its upper half), RCBARkA the aperture
 * (2^(A + 2) bytes; the address bits below it read 0). Returns false
 * when the BAR is disabled (reads 0, writes ignored).
 */
/* HW-VERIFY(pcie): an RC BAR whose RC_BAR_CONFIG_REG kind is reserved (BAR0 2-3, BAR1 2-3 and 6-7) reads 0 and ignores writes like a disabled one, and a BAR0 aperture code above 24h (256 GB) acts as 24h; TI: sheet 217 RC_BAR_CONFIG_REG lists the codes as "Reserved", what the BAR does then silent; check: on the EVM in U-Boot before PCIe probe (SERDES1 up), mw.l 0x0D100300 0x00000094 (BAR0 kind 2, 64 B), mw.l 0x0D000010 0xffffffff, md.l 0x0D000010 1 */
static bool pcie_rc_bar(TIJ7PcieState *s, int k, uint32_t *val)
{
    uint32_t cfg = s->rc_bar_cfg;
    unsigned c0 = extract32(cfg, 6, 3);
    unsigned a0 = MIN(extract32(cfg, 0, 6), RC_BAR0_A_MAX);
    unsigned c = k ? extract32(cfg, 14, 3) : c0;
    unsigned a = k ? extract32(cfg, 9, 5) : a0;
    uint64_t size = 1ULL << (a + 2);
    uint32_t mask = size >= (1ULL << 32) ? 0 : ~(uint32_t)(size - 1);

    if (k == 1 && (c0 == 6 || c0 == 7)) {
        size = 1ULL << (a0 + 2);
        *val = s->rc_bar[1] &
               (size > (1ULL << 32) ? ~(uint32_t)((size >> 32) - 1) :
                0xffffffffu);
        return true;
    }
    switch (c) {
    case 1:
        *val = (s->rc_bar[k] & mask & ~3u) | 1;
        return true;
    case 4:
    case 5:
        *val = (s->rc_bar[k] & mask & ~0xfu) | (c == 5 ? 8 : 0);
        return true;
    case 6:
    case 7:
        if (k == 0) {
            *val = (s->rc_bar[0] & mask & ~0xfu) | (c == 7 ? 0xc : 4);
            return true;
        }
        break;
    }
    *val = 0;
    return false;
}

static uint32_t pcie_rc_read(TIJ7PcieState *s, hwaddr w)
{
    uint32_t cfg = s->rc_bar_cfg, v;

    switch (w) {
    case RC_VENDOR_DEVICE:
        /* VID: from the LM block's Vendor ID register */
        return s->rc_did << 16 | (s->lm_vendor_id & 0xffff);
    case RC_CLASS:
        return s->rc_class;
    case RC_BAR(0):
    case RC_BAR(1):
        pcie_rc_bar(s, w == RC_BAR(1), &v);
        return v;
    case RC_IO_BASE_LIMIT:
        /* IBR/ILR and IOBS1/2 only with RCBARPIE; IOBS = RCBARPIS */
        v = s->rc_sec_status;
        if (cfg & BARCFG_PIE) {
            v |= (s->rc_io & IO_ADDR_BITS) |
                 ((cfg & BARCFG_PIS) ? IO_32BIT : 0);
        }
        return v;
    case RC_PREF_BASE_LIMIT:
        if (!(cfg & BARCFG_PME)) {
            return 0;
        }
        return (s->rc_pref & PREF_ADDR_BITS) |
               ((cfg & BARCFG_PMS) ? PREF_64BIT : 0);
    case RC_PREF_BASE_UPPER:
    case RC_PREF_LIMIT_UPPER:
        return (cfg & BARCFG_PME) && (cfg & BARCFG_PMS) ?
               s->rc_pref_upper[w == RC_PREF_LIMIT_UPPER] : 0;
    case RC_IO_UPPER:
        return (cfg & BARCFG_PIE) && (cfg & BARCFG_PIS) ? s->rc_io_upper : 0;
    case LM_VENDOR_ID:
        return s->lm_vendor_id;
    case LM_RC_BAR_CFG:
        return s->rc_bar_cfg;
    }
    g_assert_not_reached();
}

#define MERGE(old, v, mask)     (((old) & ~(mask)) | ((v) & (mask)))

/*
 * A write of the bytes in @mask; @lm: through the local-management view
 * (DBN_CFG + 200000h, address bit 21), which also writes the fields TI
 * marks "can be written from the APB bus by setting [21] bit high".
 */
/* HW-VERIFY(pcie): through the local-management view (address bit 21) only the fields TI marks "can be written ... by setting [21] bit high" change (here DID, the class code word, the secondary status bits), the Vendor ID half of VENDOR_ID_DEVICE_ID stays the LM VENDOR_ID_REG copy, and the view reads like the plain config view; TI: sheet 217 RC_I_RC field texts, the read side and the VID half silent (TI Linux cdns_pcie_rp_writew/readw use DBN_CFG + 200000h for both); check: on the EVM after Linux's probe, md.l 0x0D200000 1 equals md.l 0x0D000000 1; mw.w 0x0D200000 0x1234; md.l 0x0D000000 1 still shows VID 104Ch (Linux's LM value) */
static void pcie_rc_write(TIJ7PcieState *s, hwaddr w, uint32_t v,
                          uint32_t mask, bool lm)
{
    uint32_t cfg = s->rc_bar_cfg, old;

    switch (w) {
    case RC_VENDOR_DEVICE:
        if (lm) {
            s->rc_did = MERGE(s->rc_did << 16, v, mask & 0xffff0000u) >> 16;
        }
        break;
    case RC_CLASS:
        if (lm) {
            s->rc_class = MERGE(s->rc_class, v, mask);
        }
        break;
    case RC_BAR(0):
    case RC_BAR(1):
        if (pcie_rc_bar(s, w == RC_BAR(1), &old)) {
            unsigned k = w == RC_BAR(1);

            s->rc_bar[k] = MERGE(s->rc_bar[k], v, mask);
        }
        break;
    case RC_IO_BASE_LIMIT:
        /* the status bits: W1TC, forced through the LM view */
        if (lm) {
            s->rc_sec_status = MERGE(s->rc_sec_status, v,
                                     mask & SEC_STATUS_BITS);
        } else {
            s->rc_sec_status &= ~(v & mask & SEC_STATUS_BITS);
        }
        if (cfg & BARCFG_PIE) {
            s->rc_io = MERGE(s->rc_io, v, mask & IO_ADDR_BITS);
        }
        break;
    case RC_PREF_BASE_LIMIT:
        if (cfg & BARCFG_PME) {
            s->rc_pref = MERGE(s->rc_pref, v, mask & PREF_ADDR_BITS);
        }
        break;
    case RC_PREF_BASE_UPPER:
    case RC_PREF_LIMIT_UPPER:
        if ((cfg & BARCFG_PME) && (cfg & BARCFG_PMS)) {
            unsigned k = w == RC_PREF_LIMIT_UPPER;

            s->rc_pref_upper[k] = MERGE(s->rc_pref_upper[k], v, mask);
        }
        break;
    case RC_IO_UPPER:
        if ((cfg & BARCFG_PIE) && (cfg & BARCFG_PIS)) {
            s->rc_io_upper = MERGE(s->rc_io_upper, v, mask);
        }
        break;
    case LM_VENDOR_ID:
        s->lm_vendor_id = MERGE(s->lm_vendor_id, v, mask);
        break;
    case LM_RC_BAR_CFG:
        s->rc_bar_cfg = MERGE(s->rc_bar_cfg, v, mask & LM_RC_BAR_CFG_MASK);
        break;
    default:
        g_assert_not_reached();
    }
}

/* the RC header offset of a controller access: plain or the LM view */
static hwaddr pcie_core_rc(hwaddr off, bool *lm)
{
    *lm = off >= CORE_LM_VIEW && off < CORE_LM_VIEW + RC_CFG_SIZE;
    return *lm ? off - CORE_LM_VIEW : off;
}

static bool pcie_core_owned(hwaddr off, unsigned size)
{
    return pcie_rc_owned(off & ~3ULL) ||
           (size == 8 && pcie_rc_owned((off & ~3ULL) + 4));
}

/* one 32-bit word of the controller: the model's or the SoC store's */
static uint32_t pcie_core_word(TIJ7PcieState *s, hwaddr w, MemTxAttrs attrs)
{
    uint64_t v = 0;

    if (pcie_rc_owned(w)) {
        return pcie_rc_read(s, w);
    }
    pcie_fallback(s, s->core_base + w, false, &v, 4, attrs);
    return v;
}

/*
 * LINK_CAP / LINK_CAP_2 word @w with value @v: the strap fields from the
 * control module's PCIEn_CTRL as it is at the read.
 * HW-VERIFY(pcie): the controller's LINK_CAP MLS/MLW and LINK_CAP_2 SLSV follow CTRL_MMR0 PCIEn_CTRL GENERATION_SEL and LANE_COUNT as they are at the read (not latched at the controller's reset), and the register Resets 0061AC44h / 0180001Eh are the values for GENERATION_SEL 11b and LANE_COUNT 1xb, so with PCIEn_CTRL at its reset (GENERATION_SEL 10b, LANE_COUNT 00b) LINK_CAP reads 0061AC13h and LINK_CAP_2 0180000Eh; TI: sheet 217 says MLW, MLS and SLSV are hardwired from the LANE_COUNT_IN and PCIE_GENERATION_SEL straps and sheet 76 says PCIEn_CTRL configures the generation support in the capabilities list and the lane count, when the controller samples them is not said; check: on the EVM in U-Boot with PCIe1's SERDES up and before Linux: md.l 0x0D8000CC 1 and md.l 0x0D8000EC 1 (PCIe1 LINK_CAP/LINK_CAP_2) against md.l 0x00104074 1 (PCIE1_CTRL); then mw.l 0x00104074 0x81 (after the partition 1 kick) and read 0x0D8000CC again: MLS 2 and MLW 1 at once means the straps are live
 */
static uint32_t pcie_strap_word(TIJ7PcieState *s, hwaddr w, uint32_t v)
{
    uint32_t ctrl = s->ctrl(s->opaque, s->index);
    unsigned gen = extract32(ctrl, 0, 2), lc = extract32(ctrl, 8, 2);

    if (w == CORE_RC_LINK_CAP) {
        return (v & ~0x3ffu) | (lc == 0 ? 1u : lc == 1 ? 2u : 4u) << 4 |
               (gen + 1);
    }
    return (v & ~0x1eu) | ((2u << gen) - 1) << 1;
}

static MemTxResult pcie_core_read(void *opaque, hwaddr off, uint64_t *data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;
    MemTxResult r;
    bool lm;
    hwaddr rc;

    if (pcie_core_gated(s, off, false)) {
        *data = 0;
        return MEMTX_ERROR;
    }
    rc = pcie_core_rc(off, &lm);
    if (pcie_core_owned(rc, size)) {
        if (size == 8 && !(rc & 7)) {
            *data = pcie_core_word(s, rc, attrs) |
                    (uint64_t)pcie_core_word(s, rc + 4, attrs) << 32;
        } else if ((rc & 3) + size > 4) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: unaligned %u-byte "
                          "read of the controller at 0x%" HWADDR_PRIx "\n",
                          s->index, size, s->core_base + off);
            *data = 0;
        } else {
            *data = extract64(pcie_core_word(s, rc & ~3ULL, attrs),
                              (rc & 3) * 8, size * 8);
        }
        return MEMTX_OK;
    }
    r = pcie_fallback(s, s->core_base + rc, false, data, size, attrs);
    if (r == MEMTX_OK && size == 4 && rc == CORE_PL_CONFIG_0) {
        /* LS 0: link training not complete (step 1: never) */
        *data &= ~(uint64_t)(PL_CONFIG_0_LTSSM_MASK | PL_CONFIG_0_LS);
        *data |= (uint32_t)pcie_ltssm(s) << PL_CONFIG_0_LTSSM_SHIFT;
    }
    for (hwaddr w = rc & ~3ull; r == MEMTX_OK && s->ctrl && w < rc + size;
         w += 4) {
        uint64_t v = 0;
        uint32_t p;

        if ((w != CORE_RC_LINK_CAP && w != CORE_RC_LINK_CAP_2) ||
            pcie_fallback(s, s->core_base + w, false, &v, 4, attrs) !=
            MEMTX_OK) {
            continue;
        }
        p = pcie_strap_word(s, w, v);
        for (unsigned b = 0; b < 4; b++) {
            if (w + b >= rc && w + b < rc + size) {
                *data = deposit64(*data, (w + b - rc) * 8, 8,
                                  extract32(p, b * 8, 8));
            }
        }
    }
    return r;
}

static void pcie_core_word_write(TIJ7PcieState *s, hwaddr w, uint32_t v,
                                 bool lm, MemTxAttrs attrs)
{
    uint64_t v64 = v;

    if (pcie_rc_owned(w)) {
        pcie_rc_write(s, w, v, 0xffffffffu, lm);
    } else {
        pcie_fallback(s, s->core_base + w, true, &v64, 4, attrs);
    }
}

static MemTxResult pcie_core_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;
    unsigned shift;
    bool lm;
    hwaddr rc;

    if (pcie_core_gated(s, off, true)) {
        return MEMTX_ERROR;
    }
    rc = pcie_core_rc(off, &lm);
    if (!pcie_core_owned(rc, size)) {
        if (lm) {
            qemu_log_mask(LOG_UNIMP, "ti-j7-pcie%u: local-management write "
                          "of RC 0x%03" HWADDR_PRIx ": its read-only fields "
                          "are not modelled (the R/W ones are written)\n",
                          s->index, rc);
        }
        return pcie_fallback(s, s->core_base + rc, true, &value, size, attrs);
    }
    if (size == 8 && !(rc & 7)) {
        pcie_core_word_write(s, rc, value, lm, attrs);
        pcie_core_word_write(s, rc + 4, value >> 32, lm, attrs);
    } else if ((rc & 3) + size > 4) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: unaligned %u-byte "
                      "write of the controller at 0x%" HWADDR_PRIx "\n",
                      s->index, size, s->core_base + off);
    } else {
        shift = (rc & 3) * 8;
        pcie_rc_write(s, rc & ~3ULL, value << shift,
                      MAKE_64BIT_MASK(shift, size * 8), lm);
    }
    return MEMTX_OK;
}

static const MemoryRegionOps pcie_core_ops = {
    .read_with_attrs = pcie_core_read,
    .write_with_attrs = pcie_core_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

/* CPTS_CFG: the ti-k3-cpts child's registers */

/* HW-VERIFY(pcie): the PCIe CPTS FIFO holds 16 events and its RCLK runs at 250 MHz; TI: sheet 217 has no TS_CONFIG register (no FIFO depth), TRM 12.2.3.3.10 says RCLK comes from CTRLMMR_PCIEn_CLKSEL CPTS_CLKSEL (first parent MAIN_PLL3 HSDIVOUT1, 250 MHz in TISCI's default) and in RP mode must be the SERDES PIPE clock, the rate silent; check: on the EVM with CPTS_EN set (0x02906004 bit 0), write TS_PUSH (0x0290600C = 1) 20 times without popping: count the events EVENT_POP (0x02906030) pops before INTSTAT_RAW (0x02906020) reads 0; and read two TS_PUSH stamps 1 s apart (sleep 1 in U-Boot): their difference is the RCLK rate */
#define PCIE_CPTS_FIFO_DEPTH    16
#define PCIE_CPTS_RCLK_HZ       250000000

static uint32_t pcie_cpts_word(TIJ7PcieState *s, hwaddr off)
{
    uint64_t v;

    /* reserved words read 0 */
    return ti_k3_cpts_reg_read(&s->cpts, off, &v) ? v : 0;
}

static MemTxResult pcie_cpts_read(void *opaque, hwaddr off, uint64_t *data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;

    if (size == 8 && !(off & 7)) {
        *data = pcie_cpts_word(s, off) |
                (uint64_t)pcie_cpts_word(s, off + 4) << 32;
        return MEMTX_OK;
    }
    if ((off & 3) + size > 4) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: unaligned %u-byte CPTS "
                      "read at 0x%03" HWADDR_PRIx "\n", s->index, size, off);
        *data = 0;
        return MEMTX_OK;
    }
    /* a narrower read sees the bytes of the 32-bit register */
    *data = extract64(pcie_cpts_word(s, off & ~3ULL), (off & 3) * 8,
                      size * 8);
    return MEMTX_OK;
}

static void pcie_cpts_write_word(TIJ7PcieState *s, hwaddr off, uint32_t v)
{
    if (!ti_k3_cpts_reg_write(&s->cpts, off, v)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: write to reserved CPTS "
                      "offset 0x%03" HWADDR_PRIx "\n", s->index, off);
    }
}

static MemTxResult pcie_cpts_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size, MemTxAttrs attrs)
{
    TIJ7PcieState *s = opaque;

    if (size == 8 && !(off & 7)) {
        pcie_cpts_write_word(s, off, value);
        pcie_cpts_write_word(s, off + 4, value >> 32);
        return MEMTX_OK;
    }
    if (size == 4 && !(off & 3)) {
        pcie_cpts_write_word(s, off, value);
        return MEMTX_OK;
    }
    /* HW-VERIFY(pcie): a CPTS write narrower than 32 bits (or unaligned) is dropped; TI: sheet 217 gives 32-bit registers only, sub-word writes silent; check: on the EVM write 0xff as a byte to INT_ENABLE (mw.b 0x02906028 0xff) and read it (md.l 0x02906028 1): 0 means dropped */
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-pcie%u: %u-byte CPTS write at "
                  "0x%03" HWADDR_PRIx " dropped (32-bit registers)\n",
                  s->index, size, off);
    return MEMTX_OK;
}

static const MemoryRegionOps pcie_cpts_ops = {
    .read_with_attrs = pcie_cpts_read,
    .write_with_attrs = pcie_cpts_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

/* EVNT_PEND -> PCIE_CPTS_PEND (level) */
static void pcie_cpts_irq(void *opaque, int n, int level)
{
    TIJ7PcieState *s = opaque;

    qemu_set_irq(s->irq[TI_J7_PCIE_IRQ_CPTS], level);
}

/* the controller's level inputs to INTD SYS_0/1: none driven in step 1 */
static void pcie_reset_hold(Object *obj, ResetType type)
{
    TIJ7PcieState *s = TI_J7_PCIE(obj);

    memset(s->intd_enable, 0, sizeof(s->intd_enable));
    memset(s->intd_level, 0, sizeof(s->intd_level));
    s->intd_status2 = 0;
    memset(s->group_active, 0, sizeof(s->group_active));
    s->cmd_status = 0;
    s->rstcmd = 0;
    s->eoi_vector = 0;
    s->train_start = -1;
    s->lm_vendor_id = LM_VENDOR_ID_RESET;
    s->rc_bar_cfg = LM_RC_BAR_CFG_RESET;
    s->rc_did = RC_DID_RESET;
    s->rc_class = 0;
    memset(s->rc_bar, 0, sizeof(s->rc_bar));
    s->rc_io = 0;
    s->rc_sec_status = 0;
    s->rc_pref = 0;
    memset(s->rc_pref_upper, 0, sizeof(s->rc_pref_upper));
    s->rc_io_upper = 0;
}

static const char *const pcie_irq_names[TI_J7_PCIE_IRQ_NUM] = {
    "legacy", "downstream", "flr", "phy", "local", "error", "link-state",
    "pwr-state", "ptm", "hot-reset", "cpts", "dpa",
};

static void pcie_init(Object *obj)
{
    TIJ7PcieState *s = TI_J7_PCIE(obj);

    for (int i = 0; i < TI_J7_PCIE_IRQ_NUM; i++) {
        g_autofree char *name = g_strdup_printf("pulse-count-%s",
                                                pcie_irq_names[i]);

        object_property_add_uint32_ptr(obj, name, &s->pulses[i],
                                       OBJ_PROP_FLAG_READ);
    }
    object_initialize_child(obj, "cpts", &s->cpts, TYPE_TI_K3_CPTS);
}

static void pcie_realize(DeviceState *dev, Error **errp)
{
    TIJ7PcieState *s = TI_J7_PCIE(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    g_autofree char *intd = g_strdup_printf("pcie%u-intd", s->index);
    g_autofree char *user = g_strdup_printf("pcie%u-user", s->index);
    g_autofree char *core = g_strdup_printf("pcie%u-core", s->index);
    g_autofree char *cpts = g_strdup_printf("pcie%u-cpts", s->index);
    DeviceState *cd = DEVICE(&s->cpts);

    /* sheet 217 CPTS_CFG: IDVER 4E8A010Bh, no TS_CONFIG, GENF0, ESTF0 */
    qdev_prop_set_uint32(cd, "idver", 0x4e8a010b);
    qdev_prop_set_uint32(cd, "ts-config", 0);
    qdev_prop_set_uint32(cd, "num-genf", 1);
    qdev_prop_set_uint32(cd, "num-estf", 1);
    qdev_prop_set_uint32(cd, "fifo-depth", PCIE_CPTS_FIFO_DEPTH);
    qdev_prop_set_bit(cd, "genf-clr", true);
    qdev_prop_set_uint64(cd, "rclk-hz", PCIE_CPTS_RCLK_HZ);
    if (!sysbus_realize(SYS_BUS_DEVICE(cd), errp)) {
        return;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(cd), 0,
                       qemu_allocate_irq(pcie_cpts_irq, s, 0));
    qdev_pass_gpios(cd, dev, "hw-ts-push");
    qdev_pass_gpios(cd, dev, "genf");
    qdev_pass_gpios(cd, dev, "estf");
    qdev_pass_gpios(cd, dev, "ts-comp");
    qdev_pass_gpios(cd, dev, "ts-sync");

    memory_region_init_io(&s->intd_mr, OBJECT(s), &pcie_intd_ops, s, intd,
                          TI_J7_PCIE_INTD_SIZE);
    memory_region_init_io(&s->user_mr, OBJECT(s), &pcie_user_ops, s, user,
                          TI_J7_PCIE_USER_SIZE);
    memory_region_init_io(&s->core_mr, OBJECT(s), &pcie_core_ops, s, core,
                          TI_J7_PCIE_CORE_SIZE);
    sysbus_init_mmio(sbd, &s->intd_mr);
    sysbus_init_mmio(sbd, &s->user_mr);
    sysbus_init_mmio(sbd, &s->core_mr);
    memory_region_init_io(&s->cpts_mr, OBJECT(s), &pcie_cpts_ops, s, cpts,
                          TI_J7_PCIE_CPTS_SIZE);
    sysbus_init_mmio(sbd, &s->cpts_mr);
    for (int i = 0; i < TI_J7_PCIE_IRQ_NUM; i++) {
        sysbus_init_irq(sbd, &s->irq[i]);
    }
}

static const VMStateDescription vmstate_ti_j7_pcie = {
    .name = TYPE_TI_J7_PCIE,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(intd_enable, TIJ7PcieState, 3),
        VMSTATE_UINT32_ARRAY(intd_level, TIJ7PcieState, 2),
        VMSTATE_UINT32(intd_status2, TIJ7PcieState),
        VMSTATE_BOOL_ARRAY(group_active, TIJ7PcieState, TI_J7_PCIE_IRQ_NUM),
        VMSTATE_UINT32(cmd_status, TIJ7PcieState),
        VMSTATE_UINT32(rstcmd, TIJ7PcieState),
        VMSTATE_UINT32(eoi_vector, TIJ7PcieState),
        VMSTATE_INT64(train_start, TIJ7PcieState),
        VMSTATE_UINT32(lm_vendor_id, TIJ7PcieState),
        VMSTATE_UINT32(rc_bar_cfg, TIJ7PcieState),
        VMSTATE_UINT32(rc_did, TIJ7PcieState),
        VMSTATE_UINT32(rc_class, TIJ7PcieState),
        VMSTATE_UINT32_ARRAY(rc_bar, TIJ7PcieState, 2),
        VMSTATE_UINT32(rc_io, TIJ7PcieState),
        VMSTATE_UINT32(rc_sec_status, TIJ7PcieState),
        VMSTATE_UINT32(rc_pref, TIJ7PcieState),
        VMSTATE_UINT32_ARRAY(rc_pref_upper, TIJ7PcieState, 2),
        VMSTATE_UINT32(rc_io_upper, TIJ7PcieState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property pcie_properties[] = {
    DEFINE_PROP_UINT32("index", TIJ7PcieState, index, 0),
    DEFINE_PROP_UINT64("intd-base", TIJ7PcieState, intd_base, 0),
    DEFINE_PROP_UINT64("user-base", TIJ7PcieState, user_base, 0),
    DEFINE_PROP_UINT64("core-base", TIJ7PcieState, core_base, 0),
    DEFINE_PROP_BOOL("serdes-gate", TIJ7PcieState, serdes_gate, true),
};

static void pcie_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI J7 PCIe subsystem (link state, CP_INTD, SERDES gate, "
               "CPTS)";
    dc->realize = pcie_realize;
    dc->vmsd = &vmstate_ti_j7_pcie;
    rc->phases.hold = pcie_reset_hold;
    device_class_set_props(dc, pcie_properties);
}

static const TypeInfo pcie_info = {
    .name = TYPE_TI_J7_PCIE,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ7PcieState),
    .instance_init = pcie_init,
    .class_init = pcie_class_init,
};

static void pcie_register_types(void)
{
    type_register_static(&pcie_info);
}

type_init(pcie_register_types)
