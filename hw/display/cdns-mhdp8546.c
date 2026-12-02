/*
 * Cadence MHDP8546 DisplayPort transmitter (TI J784S4 DSS_EDP0 at
 * 0x0a000000): the APB register file and a stand-in for the internal uCPU
 * that runs Cadence's firmware (cadence/mhdp8546.bin).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers: TI's J784S4 register workbook (SPRUJ52, 20250808) sheet
 *   102 (DSS_EDP0), region DSS_EDP_V2A_CORE_VP_REGS_APB: offsets,
 *   reset values and R/W, R, W fields, generated into
 *   cdns-mhdp8546-regs.c.inc by scripts/ti-mhdp-gen-regs.py. IRAM at
 *   0x10000 and DRAM at 0x20000 (16384 words each, "accessed only during
 *   boot mode to load firmware") are plain RAM here. The window is the
 *   dtb's 0x30a00 ("mhdptx" in k3-j784s4-j742s2-main-common.dtsi); the
 *   sheet's rows from 0x30a00 up are the DPTX PHY (SERDES4's model).
 * - uCPU control, mailbox and status registers: the sheet's text for
 *   APB_CTRL (XT_RESET b0, XT_RUNSTALL b3), MAILBOX_FULL/EMPTY,
 *   MAILBOX0_WR_DATA/RD_DATA, KEEP_ALIVE ("initialized to 0x0 after reset
 *   and incremented by 0x1 with every FW kernel loop"), VER_* ("loaded by
 *   firmware"), MAILBOX_INT_MASK/STATUS (cleared on read), SW_EVENTS0-3
 *   (cleared on read), APB_INT_MASK/STATUS.
 * - The firmware's mailbox protocol and its timing: TI Linux 11.02.18
 *   drivers/gpu/drm/bridge/cadence/cdns-mhdp8546-core.c and -core.h (the
 *   message format opcode, module id, 16-bit big-endian size, payload;
 *   cdns_mhdp_fw_activate, cdns_mhdp_set_firmware_active, the reg/dpcd/hpd
 *   helpers). The firmware itself is Cadence's; TI documents only the
 *   registers. The stand-in answers what that driver sends.
 *
 * Behaviour
 * ---------
 * - The uCPU runs when APB_CTRL XT_RESET and XT_RUNSTALL are both 0. On
 *   release after IRAM was written the stand-in boots: KEEP_ALIVE from 0,
 *   counting on a virtual-clock tick, the version registers 0, firmware in
 *   standby. Stall or reset stops it (KEEP_ALIVE frozen, the mailbox not
 *   served: written bytes wait in the host-to-uCPU FIFO until MAILBOX_FULL).
 * - Messages: GENERAL_MAIN_CONTROL (active / standby, 5-byte reply),
 *   GENERAL_REGISTER_READ, DPTX_WRITE_REGISTER, DPTX_WRITE_FIELD (on this
 *   register file), DPTX_HPD_STATE (0: the EVM model has no DP sink),
 *   DPTX_READ_EVENT (no events), DPTX_READ_DPCD / WRITE_DPCD / GET_EDID
 *   (failed AUX: no sink). Others: LOG_UNIMP, no reply.
 * - Interrupt (GIC SPI 614): APB_INT_STATUS & ~APB_INT_MASK. Without a
 *   sink the firmware reports no SW event; the mailbox interrupt follows
 *   MAILBOX_INT_STATUS.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "hw/display/cdns-mhdp8546.h"
#include "migration/vmstate.h"

typedef struct CdnsMhdpReg {
    uint32_t off;
    uint32_t count;
    uint32_t stride;
    uint32_t reset;
    uint32_t wmask;
    uint32_t womask;
    uint32_t line;
    const char *name;
} CdnsMhdpReg;

#include "cdns-mhdp8546-regs.c.inc"

/* APB offsets (sheet names without _P) */
#define A_APB_CTRL              0x000
#define   APB_XT_RESET          BIT(0)
#define   APB_XT_RUNSTALL       BIT(3)
#define A_MAILBOX_FULL          0x008
#define A_MAILBOX_EMPTY         0x00c
#define A_MAILBOX0_WR_DATA      0x010
#define A_MAILBOX0_RD_DATA      0x014
#define A_KEEP_ALIVE            0x018
#define A_VER_L                 0x01c
#define A_VER_LIB_H             0x028
#define A_MAILBOX_INT_MASK      0x034
#define A_MAILBOX_INT_STATUS    0x038
#define   MB_INT_NOT_EMPTY      BIT(0)
#define   MB_INT_FULL           BIT(1)
#define A_SW_EVENTS0            0x044
#define A_SW_EVENTS3            0x050
#define A_APB_INT_MASK          0x06c
#define A_APB_INT_STATUS        0x070
#define   APB_INT_MAILBOX       BIT(0)
#define   APB_INT_SW_EVENT      BIT(1)
#define A_FW_REG_FIRST          0x800   /* first offset the firmware writes */

#define IRAM_BASE               0x10000
#define DRAM_BASE               0x20000

/* Mailbox protocol (TI Linux cdns-mhdp8546-core.h) */
#define MB_MODULE_ID_DP_TX      0x01
#define MB_MODULE_ID_GENERAL    0x0a
#define GENERAL_MAIN_CONTROL    0x01
#define GENERAL_REGISTER_READ   0x07
#define DPTX_GET_EDID           0x02
#define DPTX_READ_DPCD          0x03
#define DPTX_WRITE_DPCD         0x04
#define DPTX_WRITE_REGISTER     0x06
#define DPTX_WRITE_FIELD        0x08
#define DPTX_READ_EVENT         0x0a
#define DPTX_HPD_STATE          0x11
#define FW_ACTIVE               1

/* HW-VERIFY(dp): the firmware's kernel loop, and so KEEP_ALIVE, ticks every 2 ms, and the first increment comes 100 us after the uCPU is released; TI: sheet DSS_EDP_V2A_CORE_VP_REGS_APB KEEP_ALIVE says only "incremented by 0x1 with every FW kernel loop" (the 2 ms is TI Linux cdns-mhdp8546-core.c's comment "Updated each sched tick (~2ms)", whose poll gives up after 2 ms; the boot time is chosen); check: on the EVM with TI's mhdp8546.bin running (after boot, the DP bridge probed), read 0x0A000018 ten times in a tight loop (devmem2 0x0A000018 w) and 1 s apart: the count per second gives the tick; then write 8 then 0 to 0x0A000000 and read 0x0A000018 at once and after 1 ms */
#define MHDP_TICK_NS            (2 * SCALE_MS)
#define MHDP_BOOT_NS            (100 * SCALE_US)

static uint32_t mhdp_reg_index(hwaddr off)
{
    return off >> 2;
}

static uint32_t mhdp_apb_int_status(CdnsMhdpState *s)
{
    uint32_t v = 0;

    /* HW-VERIFY(dp): APB_INT_STATUS bit 0 is MAILBOX_INT_STATUS & ~MAILBOX_INT_MASK (non-zero) and bit 1 is "any SW_EVENTS0-3 bit set"; TI: sheet APB_INT_STATUS says "further status should be read from MAILBOX_INT_STATUS / SW_EVENTSn" and "cleared automatically", silent on whether MAILBOX_INT_MASK gates bit 0; check: on the EVM with the uCPU running, write 0x3 to 0x0A000034 (MAILBOX_INT_MASK), send 11 01 00 00 (HPD_STATE) byte by byte to 0x0A000010, read 0x0A000070: bit 0 clear means the mask gates it */
    if (s->regs[mhdp_reg_index(A_MAILBOX_INT_STATUS)] &
        ~s->regs[mhdp_reg_index(A_MAILBOX_INT_MASK)] & 3) {
        v |= APB_INT_MAILBOX;
    }
    for (hwaddr a = A_SW_EVENTS0; a <= A_SW_EVENTS3; a += 4) {
        if (s->regs[mhdp_reg_index(a)] & 0xff) {
            v |= APB_INT_SW_EVENT;
        }
    }
    return v;
}

static void mhdp_update_irq(CdnsMhdpState *s)
{
    bool level = mhdp_apb_int_status(s) &
                 ~s->regs[mhdp_reg_index(A_APB_INT_MASK)] & 0xf;

    if (level != s->irq_level) {
        s->irq_level = level;
        qemu_set_irq(s->irq, level);
    }
}

/* ---- the uCPU -> host mailbox ---- */

static void mhdp_rx_push(CdnsMhdpState *s, uint8_t b)
{
    if (s->rx_count >= CDNS_MHDP_RX_SIZE) {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: response FIFO full, "
                      "byte dropped\n");
        return;
    }
    if (s->rx_count == 0) {
        s->regs[mhdp_reg_index(A_MAILBOX_INT_STATUS)] |= MB_INT_NOT_EMPTY;
    }
    s->rx[(s->rx_head + s->rx_count) % CDNS_MHDP_RX_SIZE] = b;
    s->rx_count++;
}

static void mhdp_reply(CdnsMhdpState *s, uint8_t op, uint8_t mod,
                       const uint8_t *data, uint16_t len)
{
    mhdp_rx_push(s, op);
    mhdp_rx_push(s, mod);
    mhdp_rx_push(s, len >> 8);
    mhdp_rx_push(s, len & 0xff);
    for (unsigned i = 0; i < len; i++) {
        mhdp_rx_push(s, data[i]);
    }
}

/* ---- the firmware's access to its register file ---- */

/* HW-VERIFY(dp): GENERAL_REGISTER_READ, DPTX_WRITE_REGISTER and DPTX_WRITE_FIELD act on the same register file the host sees over APB, with the sheet's R/W masks, offsets below 0x800 (the uCPU's own control and mailbox registers) left alone, and DPTX_WRITE_FIELD's value taken as already shifted (new = old & ~mask | value & mask, mask = ((1 << bits) - 1) << start); TI: silent (the protocol is Cadence's; the driver's only WRITE_FIELD call, cdns-mhdp8546-core.c l.1776, passes CDNS_DP_VB_ID_INTERLACED = BIT(2) with start 2, bits 1); check: on the EVM with the firmware active send 08 01 00 08 30 68 02 01 00 00 00 04 to 0x0A000010, then read 0x0A003068 (DP_VB_ID stream 0, reset 9): 0xd means the value is pre-shifted, 9 means it is shifted by the firmware */
static uint32_t mhdp_fw_reg_read(CdnsMhdpState *s, uint32_t addr)
{
    if (addr >= sizeof(s->regs) || (addr & 3) ||
        !s->known[mhdp_reg_index(addr)]) {
        return 0;
    }
    return s->regs[mhdp_reg_index(addr)] & ~s->womask[mhdp_reg_index(addr)];
}

static void mhdp_fw_reg_write(CdnsMhdpState *s, uint32_t addr, uint32_t val,
                              uint32_t mask)
{
    uint32_t i = mhdp_reg_index(addr);

    if (addr < A_FW_REG_FIRST || addr >= sizeof(s->regs) || (addr & 3) ||
        !s->known[i]) {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: firmware register write "
                      "0x%x = 0x%x not modelled\n", addr, val);
        return;
    }
    mask &= s->wmask[i];
    s->regs[i] = (s->regs[i] & ~mask) | (val & mask);
}

/* ---- the firmware stand-in ---- */

static void mhdp_fw_message(CdnsMhdpState *s)
{
    uint8_t op = s->msg[0], mod = s->msg[1];
    uint16_t size = lduw_be_p(&s->msg[2]);
    const uint8_t *p = &s->msg[4];
    uint8_t r[8];

    if (mod == MB_MODULE_ID_GENERAL && op == GENERAL_MAIN_CONTROL &&
        size >= 1) {
        s->fw_active = p[0] == FW_ACTIVE;
        /* HW-VERIFY(dp): the GENERAL_MAIN_CONTROL reply is the request's header (01 0a 00 01) and one byte, the new state (1 active, 0 standby), and in standby the firmware still answers the mailbox and KEEP_ALIVE counts on; TI: silent (TI Linux cdns_mhdp_set_firmware_active reads 5 bytes and ignores them; the driver sends FW_ACTIVE again only after reloading the firmware); check: on the EVM with the firmware running send 01 0a 00 01 00 to 0x0A000010 and read 0x0A000014 while 0x0A00000C reads 0: the bytes read are the reply; then read 0x0A000018 twice 10 ms apart */
        r[0] = s->fw_active ? 1 : 0;
        mhdp_reply(s, op, mod, r, 1);
    } else if (mod == MB_MODULE_ID_GENERAL && op == GENERAL_REGISTER_READ &&
               size == 4) {
        uint32_t addr = ldl_be_p(p);

        stl_be_p(&r[0], addr);
        stl_be_p(&r[4], mhdp_fw_reg_read(s, addr));
        mhdp_reply(s, op, mod, r, 8);
    } else if (mod == MB_MODULE_ID_DP_TX && op == DPTX_WRITE_REGISTER &&
               size == 6) {
        mhdp_fw_reg_write(s, lduw_be_p(p), ldl_be_p(p + 2), UINT32_MAX);
    } else if (mod == MB_MODULE_ID_DP_TX && op == DPTX_WRITE_FIELD &&
               size == 8) {
        unsigned start = p[2], bits = p[3];
        uint32_t mask;

        if (start >= 32 || bits == 0) {
            mask = 0;
        } else {
            mask = (bits >= 32 ? UINT32_MAX : (1u << bits) - 1) << start;
        }
        mhdp_fw_reg_write(s, lduw_be_p(p), ldl_be_p(p + 4), mask);
    } else if (mod == MB_MODULE_ID_DP_TX &&
               (op == DPTX_HPD_STATE || op == DPTX_READ_EVENT)) {
        /* HW-VERIFY(dp): with no DP sink DPTX_HPD_STATE answers one byte 0 (unplugged) and DPTX_READ_EVENT one byte 0 (no HPD event); TI: silent on the replies (sheet HPD_EVENT_DET resets to HPD_UNPLUGGED_DET_ACLK = 1); the 1-byte payloads are what TI Linux cdns_mhdp_get_hpd_status / cdns_mhdp_read_hpd_event read; check: on the EVM with no DP monitor and the firmware active send 11 01 00 00 to 0x0A000010 and read 5 bytes from 0x0A000014: 11 01 00 01 00; the same with 0a 01 00 00 */
        r[0] = 0;
        mhdp_reply(s, op, mod, r, 1);
    } else if (mod == MB_MODULE_ID_DP_TX &&
               (op == DPTX_READ_DPCD || op == DPTX_WRITE_DPCD ||
                op == DPTX_GET_EDID)) {
        /* HW-VERIFY(dp): with no DP sink an AUX request (DPTX_READ_DPCD, DPTX_WRITE_DPCD, DPTX_GET_EDID) is answered with its header and a size of 0, which TI Linux takes as a failed transfer (cdns_mhdp_mailbox_recv_header size mismatch: -EINVAL); TI: silent (what the firmware returns on an AUX timeout is not documented); check: on the EVM with no DP monitor send 03 01 00 05 00 01 00 00 00 (read DPCD 0, 1 byte) to 0x0A000010 and read 0x0A000014 until 0x0A00000C reads 1: the bytes are the firmware's no-sink reply */
        mhdp_reply(s, op, mod, NULL, 0);
    } else {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: firmware message module "
                      "0x%02x opcode 0x%02x size %u not modelled\n",
                      mod, op, size);
    }
}

static void mhdp_fw_byte(CdnsMhdpState *s, uint8_t b)
{
    uint16_t size;

    if (s->msg_skip) {
        s->msg_skip--;
        return;
    }
    s->msg[s->msg_len++] = b;
    if (s->msg_len < 4) {
        return;
    }
    size = lduw_be_p(&s->msg[2]);
    if (4 + size > CDNS_MHDP_MSG_MAX) {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: firmware message module "
                      "0x%02x opcode 0x%02x size %u too long, skipped\n",
                      s->msg[1], s->msg[0], size);
        s->msg_skip = size;
        s->msg_len = 0;
        return;
    }
    if (s->msg_len == 4u + size) {
        mhdp_fw_message(s);
        s->msg_len = 0;
    }
}

static void mhdp_fw_drain(CdnsMhdpState *s)
{
    for (uint32_t i = 0; i < s->tx_count; i++) {
        mhdp_fw_byte(s, s->tx[i]);
    }
    s->tx_count = 0;
}

static void mhdp_tick(void *opaque)
{
    CdnsMhdpState *s = opaque;
    uint32_t *ka = &s->regs[mhdp_reg_index(A_KEEP_ALIVE)];

    *ka = (*ka + 1) & 0xff;
    timer_mod(s->tick, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MHDP_TICK_NS);
}

/* HW-VERIFY(dp): the uCPU (and so the stand-in) starts afresh when it is released after IRAM was written while it was held (as TI Linux cdns_mhdp_fw_activate does: APB_CTRL = 8, IRAM copy, APB_CTRL = 0, also on resume), resumes where it was when released without a new IRAM write, and does nothing when IRAM was never written; the version registers (VER_L/H, VER_LIB_L/H) stay 0, which the driver takes as firmware v1.2.17; TI: sheet APB_CTRL says XT_RUNSTALL "stalls the CPU from executing further instructions" and VER_* are "loaded by firmware at the beginning of firmware operation", silent on what TI's mhdp8546.bin writes and on a restart; check: on the EVM after the DP bridge probed read 0x0A00001C, 0x0A000020, 0x0A000024, 0x0A000028 (the real firmware's version); write 8 to 0x0A000000, read 0x0A000018 twice 10 ms apart (frozen), write 0 and read it again (counts on from the frozen value without a new IRAM copy) */
static void mhdp_update_cpu(CdnsMhdpState *s)
{
    uint32_t ctrl = s->regs[mhdp_reg_index(A_APB_CTRL)];
    bool run = !(ctrl & (APB_XT_RESET | APB_XT_RUNSTALL));

    if (ctrl & APB_XT_RESET) {
        s->fw_booted = false;
    }
    if (run == s->running) {
        return;
    }
    s->running = run;
    if (!run) {
        timer_del(s->tick);
        return;
    }
    if (!s->imem_loaded) {
        qemu_log_mask(LOG_GUEST_ERROR, "cdns-mhdp8546: uCPU released with "
                      "no firmware in IRAM\n");
        return;
    }
    if (!s->fw_booted || s->imem_new) {
        s->fw_booted = true;
        s->imem_new = false;
        s->fw_active = false;
        s->msg_len = 0;
        s->msg_skip = 0;
        s->regs[mhdp_reg_index(A_KEEP_ALIVE)] = 0;
        for (hwaddr a = A_VER_L; a <= A_VER_LIB_H; a += 4) {
            s->regs[mhdp_reg_index(a)] = 0;
        }
        timer_mod(s->tick,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MHDP_BOOT_NS);
    } else {
        timer_mod(s->tick,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MHDP_TICK_NS);
    }
    mhdp_fw_drain(s);
}

static bool mhdp_fw_serving(CdnsMhdpState *s)
{
    return s->running && s->fw_booted;
}

/* ---- APB ---- */

/* HW-VERIFY(dp): the host-to-uCPU mailbox holds 32 bytes while the uCPU does not take them, and the uCPU-to-host one 1024; a running firmware takes every byte at once (MAILBOX_FULL stays 0); TI: sheet MAILBOX_FULL / MAILBOX_EMPTY give the flags, silent on the depths; check: on the EVM write 8 to 0x0A000000 (stall), then write bytes 0 to 0x0A000010 until 0x0A000008 reads 1: the count is the depth (then write 0xf to 0x0A000000 and reload the firmware) */
static void mhdp_tx_push(CdnsMhdpState *s, uint8_t b)
{
    if (mhdp_fw_serving(s)) {
        mhdp_fw_byte(s, b);
        return;
    }
    if (s->tx_count >= CDNS_MHDP_TX_DEPTH) {
        qemu_log_mask(LOG_GUEST_ERROR, "cdns-mhdp8546: write to a full "
                      "mailbox dropped\n");
        return;
    }
    s->tx[s->tx_count++] = b;
    if (s->tx_count == CDNS_MHDP_TX_DEPTH) {
        s->regs[mhdp_reg_index(A_MAILBOX_INT_STATUS)] |= MB_INT_FULL;
    }
}

static uint64_t mhdp_reg_read(CdnsMhdpState *s, hwaddr off)
{
    uint32_t i = mhdp_reg_index(off);
    uint32_t v;

    switch (off) {
    case A_MAILBOX_FULL:
        return s->tx_count >= CDNS_MHDP_TX_DEPTH;
    case A_MAILBOX_EMPTY:
        return s->rx_count == 0;
    case A_MAILBOX0_RD_DATA:
        if (!s->rx_count) {
            qemu_log_mask(LOG_GUEST_ERROR, "cdns-mhdp8546: read of an empty "
                          "mailbox\n");
            return 0;
        }
        v = s->rx[s->rx_head];
        s->rx_head = (s->rx_head + 1) % CDNS_MHDP_RX_SIZE;
        s->rx_count--;
        return v;
    case A_MAILBOX_INT_STATUS:
    case A_SW_EVENTS0 ... A_SW_EVENTS3:
        if (off & 3) {
            break;
        }
        v = s->regs[i];
        s->regs[i] = 0;
        mhdp_update_irq(s);
        return v;
    case A_APB_INT_STATUS:
        return mhdp_apb_int_status(s);
    }
    if (!s->known[i]) {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: read of 0x%05" HWADDR_PRIx
                      " not modelled\n", off);
        return 0;
    }
    return s->regs[i] & ~s->womask[i];
}

static void mhdp_reg_write(CdnsMhdpState *s, hwaddr off, uint32_t val)
{
    uint32_t i = mhdp_reg_index(off);

    if (!s->known[i]) {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: write 0x%x to 0x%05"
                      HWADDR_PRIx " not modelled\n", val, off);
        return;
    }
    if (!s->wmask[i] && !s->womask[i]) {
        qemu_log_mask(LOG_GUEST_ERROR, "cdns-mhdp8546: write 0x%x to "
                      "read-only 0x%05" HWADDR_PRIx "\n", val, off);
        return;
    }
    s->regs[i] = (s->regs[i] & ~s->wmask[i]) | (val & s->wmask[i]);
    switch (off) {
    case A_APB_CTRL:
        mhdp_update_cpu(s);
        break;
    case A_MAILBOX0_WR_DATA:
        mhdp_tx_push(s, val & 0xff);
        break;
    }
}

static uint64_t mhdp_read(void *opaque, hwaddr off, unsigned size)
{
    CdnsMhdpState *s = opaque;
    uint64_t v;

    if (off >= IRAM_BASE && off < DRAM_BASE + CDNS_MHDP_RAM_SIZE) {
        uint8_t *ram = off < DRAM_BASE ? s->iram : s->dram;

        if (s->fw_mem_block) {
            qemu_log_mask(LOG_GUEST_ERROR, "cdns-mhdp8546: read of 0x%05"
                          HWADDR_PRIx " blocked (DPTX_IPCFG secure block)\n",
                          off);
            return 0;
        }
        return ldn_le_p(ram + (off & (CDNS_MHDP_RAM_SIZE - 1)), size);
    }
    if (off >= sizeof(s->regs) || size != 4 || (off & 3)) {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: read of 0x%05" HWADDR_PRIx
                      " (size %u) not modelled\n", off, size);
        return 0;
    }
    v = mhdp_reg_read(s, off);
    mhdp_update_irq(s);
    return v;
}

static void mhdp_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    CdnsMhdpState *s = opaque;

    if (off >= IRAM_BASE && off < DRAM_BASE + CDNS_MHDP_RAM_SIZE) {
        uint8_t *ram = off < DRAM_BASE ? s->iram : s->dram;

        if (s->fw_mem_block) {
            qemu_log_mask(LOG_GUEST_ERROR, "cdns-mhdp8546: write to 0x%05"
                          HWADDR_PRIx " blocked (DPTX_IPCFG secure block)\n",
                          off);
            return;
        }
        stn_le_p(ram + (off & (CDNS_MHDP_RAM_SIZE - 1)), size, val);
        if (off < DRAM_BASE) {
            s->imem_loaded = true;
            if (!s->running) {
                s->imem_new = true;
            }
        }
        return;
    }
    if (off >= sizeof(s->regs) || size != 4 || (off & 3)) {
        qemu_log_mask(LOG_UNIMP, "cdns-mhdp8546: write 0x%" PRIx64 " to "
                      "0x%05" HWADDR_PRIx " (size %u) not modelled\n",
                      val, off, size);
        return;
    }
    mhdp_reg_write(s, off, val);
    mhdp_update_irq(s);
}

/*
 * HW-VERIFY(dp): with TI's wrapper DPTX_IPCFG APB_SECURE_REG_BLOCK_EN set, APB reads of IRAM/DRAM (0x10000-0x2FFFF) return 0 and writes are dropped, the other APB registers stay open; TI: sheet 102 DPTX_IPCFG "only Mailbox and non-secure APB region accesses are permitted via APB", which regions besides the uCPU firmware memories count as secure, and whether a blocked access errors, is not stated; check: on the EVM write 1 to 0x04F40004, read 0x0A010000 (0 if blocked) and 0x0A0000A0 (CDNS_DID 8546h)
 * Set by ti-j784s4-edp from the wrapper's register (and its migration).
 */
void cdns_mhdp8546_set_fw_mem_block(CdnsMhdpState *s, bool block)
{
    s->fw_mem_block = block;
}

static const MemoryRegionOps mhdp_ops = {
    .read = mhdp_read,
    .write = mhdp_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* readl/writel on the registers; memcpy_toio may use 1..8 on the RAMs */
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 8 },
};

/* ---- QOM ---- */

/* HW-VERIFY(dp): IRAM and DRAM read back what was written and are cleared by a device reset; register offsets the sheet lists without a base (the clock meter, audio and PIF blocks) and gaps read 0 and drop writes; the video interface and stream blocks sit where TI Linux puts them (CDNS_SOURCE_VIDEO_IF(s) = 0xb00 + 0x20 s, CDNS_DPTX_STREAM(s) = 0x3000 + 0x80 s, 4 each); TI: sheet IRAM_REG_P_j / DRAM_REG_P_j "accessed only during boot mode to load firmware", the formula blocks given as offsets only; check: on the EVM read 0x0A000B00 (BND_HSYNC2VSYNC, reset 0x2000) and 0x0A003010 (MSA_MISC stream 0, reset 0x20000), and 0x0A010000 after the firmware was loaded (the first IRAM word of mhdp8546.bin, or 0 if IRAM is not readable) */
static void mhdp_reset_hold(Object *obj, ResetType type)
{
    CdnsMhdpState *s = CDNS_MHDP8546(obj);

    timer_del(s->tick);
    memcpy(s->regs, s->reset, sizeof(s->regs));
    memset(s->iram, 0, sizeof(s->iram));
    memset(s->dram, 0, sizeof(s->dram));
    s->tx_count = s->rx_head = s->rx_count = 0;
    s->msg_len = s->msg_skip = 0;
    s->imem_loaded = s->imem_new = s->fw_booted = false;
    s->running = s->fw_active = false;
    s->irq_level = false;
    qemu_set_irq(s->irq, 0);
}

static void mhdp_realize(DeviceState *dev, Error **errp)
{
    CdnsMhdpState *s = CDNS_MHDP8546(dev);

    for (unsigned r = 0; r < ARRAY_SIZE(cdns_mhdp_regs); r++) {
        const CdnsMhdpReg *e = &cdns_mhdp_regs[r];

        for (uint32_t n = 0; n < e->count; n++) {
            uint32_t i = mhdp_reg_index(e->off + n * e->stride);

            assert(i < CDNS_MHDP_REG_WORDS);
            s->known[i] = true;
            s->reset[i] = e->reset;
            s->wmask[i] = e->wmask;
            s->womask[i] = e->womask;
        }
    }
    s->tick = timer_new_ns(QEMU_CLOCK_VIRTUAL, mhdp_tick, s);
}

static void mhdp_init(Object *obj)
{
    CdnsMhdpState *s = CDNS_MHDP8546(obj);

    memory_region_init_io(&s->iomem, obj, &mhdp_ops, s, TYPE_CDNS_MHDP8546,
                          CDNS_MHDP_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static const VMStateDescription vmstate_mhdp = {
    .name = TYPE_CDNS_MHDP8546,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, CdnsMhdpState, CDNS_MHDP_REG_WORDS),
        VMSTATE_UINT8_ARRAY(iram, CdnsMhdpState, CDNS_MHDP_RAM_SIZE),
        VMSTATE_UINT8_ARRAY(dram, CdnsMhdpState, CDNS_MHDP_RAM_SIZE),
        VMSTATE_UINT8_ARRAY(tx, CdnsMhdpState, CDNS_MHDP_TX_DEPTH),
        VMSTATE_UINT32(tx_count, CdnsMhdpState),
        VMSTATE_UINT8_ARRAY(rx, CdnsMhdpState, CDNS_MHDP_RX_SIZE),
        VMSTATE_UINT32(rx_head, CdnsMhdpState),
        VMSTATE_UINT32(rx_count, CdnsMhdpState),
        VMSTATE_UINT8_ARRAY(msg, CdnsMhdpState, CDNS_MHDP_MSG_MAX),
        VMSTATE_UINT32(msg_len, CdnsMhdpState),
        VMSTATE_UINT32(msg_skip, CdnsMhdpState),
        VMSTATE_BOOL(imem_loaded, CdnsMhdpState),
        VMSTATE_BOOL(imem_new, CdnsMhdpState),
        VMSTATE_BOOL(fw_booted, CdnsMhdpState),
        VMSTATE_BOOL(running, CdnsMhdpState),
        VMSTATE_BOOL(fw_active, CdnsMhdpState),
        VMSTATE_BOOL(irq_level, CdnsMhdpState),
        VMSTATE_TIMER_PTR(tick, CdnsMhdpState),
        VMSTATE_END_OF_LIST()
    }
};

static void mhdp_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = mhdp_realize;
    dc->vmsd = &vmstate_mhdp;
    dc->desc = "Cadence MHDP8546 DisplayPort TX (APB, firmware stand-in)";
    rc->phases.hold = mhdp_reset_hold;
}

static const TypeInfo mhdp_types[] = {
    {
        .name = TYPE_CDNS_MHDP8546,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(CdnsMhdpState),
        .instance_init = mhdp_init,
        .class_init = mhdp_class_init,
    },
};

DEFINE_TYPES(mhdp_types)
