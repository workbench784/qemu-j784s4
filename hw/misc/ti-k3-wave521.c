/*
 * TI K3 video codec (CODEC0/CODEC1, Chips&Media WAVE521CL): the host
 * interface and the V-CPU's boot and query handshakes, no coding
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI's documents: TRM SPRUJ52E 6.6 (Video Accelerator: a 32-bit APB host
 * interface to a V-CPU that runs TI's L1 firmware, V-COREs below it),
 * sheet 28_CODEC0 of the register workbook (the host registers
 * 0x00-0xC0, all reset 0), Table 2-1 (CODEC0_VPU 0x04210000,
 * CODEC1_VPU 0x04220000, 64 KB each), GIC interrupt IDs 214/215
 * (CODEC0/1_VPU_WAVE521CL_INTR_OUT_0; TI's dtb GIC_SPI 182/183).
 * The command and return registers from 0x100 up, the product number
 * at 0x1044, the fast-IO (FIO) bus registers and the command protocol
 * are in no TI document we hold: they are what TI's Linux driver
 * (drivers/media/platform/chips-media/wave5, SDK 11.02.18:
 * wave5-hw.c wave5_vpu_reset(), wave5_vpu_init(), wave5_send_query(),
 * wave5_vpu_sleep_wake(); wave5-vdi.c wave5_vdi_init();
 * wave5-regdefine.h) writes and waits for.
 *
 * What is modelled:
 * - the host registers of sheet 28_CODEC0 as storage with TI's reset 0,
 *   the V-CPU's PC (VCPU_CUR_PC) non-zero while it runs;
 * - VPU_FIO_CTRL_ADDR/VPU_FIO_DATA: reads and writes of the V-CPU's
 *   16-bit fast-IO space done at once (READY set), the bus status
 *   registers there reading idle (no AXI master is modelled);
 * - VPU_RESET_REQ: any block reset stops the V-CPU (PC 0) and clears
 *   the interrupt state; VPU_RESET_STATUS reads 0 (done) at once;
 * - VPU_REMAP_CORE_START = 1: the V-CPU boots and answers the command
 *   in COMMAND (0x100): INIT_VPU or WAKEUP_VPU succeed;
 * - VPU_HOST_INT_REQ = 1 while the V-CPU runs: the command in COMMAND
 *   is answered: QUERY GET_VPU_INFO fills the version and feature
 *   returns, SLEEP_VPU succeeds, every other command (instances,
 *   sequences, pictures) fails with SYSERR_UNKNOWN_CMD: no decode or
 *   encode is modelled;
 * - a completed command sets its bit in VPU_VINT_REASON; an enabled
 *   reason (VPU_VINT_ENABLE) sets VPU_VPU_INT_STS and the interrupt
 *   line; VPU_VINT_CLEAR = 1 and VPU_VINT_REASON_CLR clear them.
 * - the stored host registers keep only the sheet's writable fields
 *   (reserved bits read 0); VPU_REMAP_CTRL bits 30:12 change only with
 *   REMAP_GLOBEN and REMAP_PSIZE only with REMAP_PAGE_SIZE_EN in the
 *   same write (the sheet's field descriptions);
 * - VCPU_RESTART = 1: the V-CPU starts again from its reset vector and
 *   takes COMMAND as at boot, the rest of the state kept.
 * Not modelled: the firmware itself (TI's L1 code is loaded into DDR by
 * the host and never run here), V-COREs, any AXI access and so the remap
 * (VPU_REMAP_*: storage only), the debugger (PDBG_*: storage only), the
 * V-CPU's halt (VPU_HALT_STATUS, VPU_VCPU_STATUS read 0: it never
 * halts), clock gating (VPU_CLK_MASK: storage only), the LPSC gate of
 * the window.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-wave521.h"

/* host registers (sheet 28_CODEC0) */
#define R_PO_CONF           (0x00 / 4)
#define R_VCPU_CUR_PC       (0x04 / 4)
#define R_VCPU_CUR_LR       (0x08 / 4)
#define R_FIO_CTRL_ADDR     (0x20 / 4)
#define R_FIO_DATA          (0x24 / 4)
#define R_VINT_REASON_USR   (0x30 / 4)
#define R_VINT_REASON_CLR   (0x34 / 4)
#define R_HOST_INT_REQ      (0x38 / 4)
#define R_VINT_CLEAR        (0x3c / 4)
#define R_HINT_CLEAR        (0x40 / 4)
#define R_VPU_INT_STS       (0x44 / 4)
#define R_VINT_ENABLE       (0x48 / 4)
#define R_VINT_REASON       (0x4c / 4)
#define R_RESET_REQ         (0x50 / 4)
#define R_RESET_STATUS      (0x54 / 4)
#define R_VCPU_RESTART      (0x58 / 4)
#define R_CLK_MASK          (0x5c / 4)
#define R_REMAP_CTRL        (0x60 / 4)
#define R_REMAP_VADDR       (0x64 / 4)
#define R_REMAP_PADDR       (0x68 / 4)
#define R_REMAP_CORE_START  (0x6c / 4)
#define R_BUSY_STATUS       (0x70 / 4)
#define R_HALT_STATUS       (0x74 / 4)
#define R_VCPU_STATUS       (0x78 / 4)
#define PO_CONF_MASK        0x00000009u /* USE_PO_CONF 3, DEBUGMODE 0 */
#define R_PDBG_STEP_MASK    (0x0c / 4)
#define R_PDBG_CTRL         (0x10 / 4)
#define R_PDBG_IDX_REG      (0x14 / 4)
#define REMAP_CTRL_GLOBEN   (1u << 31)
#define REMAP_CTRL_GLOB     0x7ff0f000u     /* 30:24, AXIID_PROC, REMAP_IDX */
#define REMAP_CTRL_PSIZE_EN (1u << 11)
#define REMAP_CTRL_PSIZE    0x000001ffu
#define R_RET_FIRST         (0x7c / 4)  /* 0x7C-0xC0: read-only, reset 0 */
#define R_RET_LAST          (0xc0 / 4)

/* command file (TI's Linux wave5-regdefine.h) */
#define R_COMMAND           (0x100 / 4)
#define R_QUERY_OPTION      (0x104 / 4)
#define R_RET_SUCCESS       (0x108 / 4)
#define R_RET_FAIL_REASON   (0x10c / 4)
#define R_RET_FW_VERSION    (0x118 / 4)
#define R_RET_PRODUCT_NAME  (0x11c / 4)
#define R_RET_PRODUCT_VER   (0x120 / 4)
#define R_RET_STD_DEF0      (0x124 / 4)
#define R_RET_STD_DEF1      (0x128 / 4)
#define R_RET_CONF_FEATURE  (0x12c / 4)
#define R_RET_CONF_DATE     (0x130 / 4)
#define R_RET_CONF_REVISION (0x134 / 4)
#define R_RET_CONF_TYPE     (0x138 / 4)
#define R_RET_PRODUCT_ID    (0x13c / 4)
#define R_RET_CUSTOMER_ID   (0x140 / 4)
#define R_RET_QUEUE_STATUS  (0x1e0 / 4)

#define A_PRODUCT_NUMBER    0x1044

#define FIO_CTRL_READY      (1u << 31)
#define FIO_CTRL_WRITE      (1u << 16)
#define FIO_ADDR_MASK       0xffffu

/* FIO addresses (wave5-regdefine.h) whose reads the model answers */
#define FIO_GDI_BUS_STATUS          0x88f4
#define FIO_BACKBONE_STATUS_VCORE0  0x8e14
#define FIO_BACKBONE_STATUS         0xfe14

/* commands (wave5-regdefine.h enum W5_VPU_COMMAND) */
#define CMD_INIT_VPU        0x0001
#define CMD_WAKEUP_VPU      0x0002
#define CMD_SLEEP_VPU       0x0004
#define CMD_QUERY           0x4000
#define QUERY_GET_VPU_INFO  0

/* fail reasons (wave5-vpuerror.h) */
#define SYSERR_UNKNOWN_CMD          0x00002000
#define SYSERR_UNKNOWN_QUERY_OPTION 0x00008000

/*
 * HW-VERIFY(codec): the V-CPU's PC reads 0x100 while TI's firmware runs (any non-zero value: TI's Linux takes PC != 0 as "firmware running", wave5_vpu_is_init()); TI: sheet 28_CODEC0 VCPU_CUR_PC "CUR_PC" R, reset 0, no value; check: on the EVM after Linux probed the codec, devmem2 0x04210004 reads non-zero, 0 after a VPU_RESET_REQ
 */
#define VCPU_RUN_PC         0x100

static void wave5_update_irq(TIK3Wave521State *s)
{
    bool on = s->regs[R_VINT_REASON] & s->regs[R_VINT_ENABLE];

    if (on) {
        s->regs[R_VPU_INT_STS] = 1;
    }
    qemu_set_irq(s->irq, s->regs[R_VPU_INT_STS] & 1);
}

static uint32_t wave5_fio_read(TIK3Wave521State *s, uint32_t addr)
{
    switch (addr) {
    case FIO_GDI_BUS_STATUS:
    case FIO_BACKBONE_STATUS_VCORE0:
    case FIO_BACKBONE_STATUS:
        /*
         * HW-VERIFY(codec): the V-CORE/GDI bus status words read 0x00ff1f3f ("no transaction outstanding") at all times, since no AXI master is modelled; TI: silent (the FIO space is in no TI document; the value is what TI's Linux wave5_wait_bus_busy() waits for on a WAVE521C); check: on the EVM with the codec idle, write VPU_FIO_CTRL_ADDR (0x04210020) = 0x88f4, poll bit 31, read VPU_FIO_DATA (0x04210024): 0x00ff1f3f
         */
        return 0x00ff1f3f;
    }
    return s->fio[(addr & FIO_ADDR_MASK) / 4];
}

static void wave5_vcpu_stop(TIK3Wave521State *s)
{
    s->vcpu_running = false;
    s->regs[R_VCPU_CUR_PC] = 0;
    s->regs[R_VCPU_CUR_LR] = 0;
    s->regs[R_VINT_REASON] = 0;
    s->regs[R_VPU_INT_STS] = 0;
    s->regs[R_HOST_INT_REQ] = 0;
    qemu_set_irq(s->irq, 0);
}

/*
 * The V-CPU answers the command in COMMAND: return registers, BUSY_STATUS
 * back to 0 (the host's again), the command's bit in VINT_REASON.
 * HW-VERIFY(codec): every command is answered at once, a completed command sets VPU_VINT_REASON bit log2(command) (the sheet's CMD0-CMD9, CMDE 14 for QUERY) whether it succeeded or not; TI: 6.6.2.3 "the host issues a picture command and gets an interrupt at completion", sheet 28_CODEC0 VINT_REASON fields CMD9-CMD0, CMDE, BSEMPTY, no protocol; check: on the EVM set VPU_VINT_ENABLE (0x04210048) bit 14, send QUERY GET_VPU_INFO, read VPU_VINT_REASON (0x0421004c) and VPU_VPU_INT_STS (0x04210044)
 */
static void wave5_command(TIK3Wave521State *s)
{
    uint32_t cmd = s->regs[R_COMMAND];
    bool ok = true;
    uint32_t reason = 0;

    switch (cmd) {
    case CMD_INIT_VPU:
    case CMD_WAKEUP_VPU:
    case CMD_SLEEP_VPU:
        break;
    case CMD_QUERY:
        if (s->regs[R_QUERY_OPTION] != QUERY_GET_VPU_INFO) {
            qemu_log_mask(LOG_UNIMP, "%s: QUERY option %u: no codec "
                          "instance is modelled\n", s->path,
                          s->regs[R_QUERY_OPTION]);
            ok = false;
            reason = SYSERR_UNKNOWN_QUERY_OPTION;
            break;
        }
        /*
         * HW-VERIFY(codec): GET_VPU_INFO returns firmware version fw-version (property, default 1), product name "WAVE", product version, configuration date, revision and type 0, STD_DEF0 and CONF_FEATURE 0 (no backbone, no 10-bit encode), STD_DEF1 0xf (H.264 and HEVC decode and encode); TI: 6.6.2.1 lists HEVC Main and H.264 encode and decode (no 10-bit), sheet 28_CODEC0 RET_VCPU_CONFIG1 has AVC_DEC_EN 3, HEVC_DEC_EN 2, AVC_ENC_EN 1, HEVC_ENC_EN 0, the other values are the firmware's and in no TI document; check: on the EVM dmesg's "wave5-dec ... Firmware Revision:" and registers 0x04210118-0x04210140 after a GET_VPU_INFO
         */
        s->regs[R_RET_FW_VERSION] = s->fw_version;
        s->regs[R_RET_PRODUCT_NAME] = 0x57415645; /* "WAVE" */
        s->regs[R_RET_PRODUCT_VER] = 0;
        s->regs[R_RET_STD_DEF0] = 0;
        s->regs[R_RET_STD_DEF1] = 0xf;
        s->regs[R_RET_CONF_FEATURE] = 0;
        s->regs[R_RET_CONF_DATE] = 0;
        s->regs[R_RET_CONF_REVISION] = 0;
        s->regs[R_RET_CONF_TYPE] = 0;
        s->regs[R_RET_PRODUCT_ID] = s->product_code;
        s->regs[R_RET_CUSTOMER_ID] = 0;
        break;
    default:
        /*
         * HW-VERIFY(codec): instance, sequence and picture commands fail with RET_SUCCESS 0, RET_FAIL_REASON SYSERR_UNKNOWN_CMD (0x2000): the model has no codec; TI: silent; check: not a hardware property (real firmware decodes); a stand-in only
         */
        qemu_log_mask(LOG_UNIMP, "%s: command 0x%x: no decode or encode "
                      "is modelled\n", s->path, cmd);
        ok = false;
        reason = SYSERR_UNKNOWN_CMD;
        break;
    }
    s->regs[R_RET_SUCCESS] = ok;
    s->regs[R_RET_FAIL_REASON] = reason;
    s->regs[R_RET_QUEUE_STATUS] = 0;
    s->regs[R_HOST_INT_REQ] = 0;
    s->regs[R_BUSY_STATUS] = 0;
    if (cmd && is_power_of_2(cmd) && cmd <= 0x8000) {
        s->regs[R_VINT_REASON] |= cmd;
    }
    wave5_update_irq(s);
}

static uint64_t wave5_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3Wave521State *s = opaque;

    if (addr == A_PRODUCT_NUMBER) {
        /*
         * HW-VERIFY(codec): +0x1044 reads the product code 0x521c (property product-code) from reset; TI: silent (the sheet ends at 0xC0); the value is TI's Linux WAVE521C_CODE (wave5-vpuconfig.h), the first register wave5 reads; check: on the EVM devmem2 0x04211044 (CODEC0) and 0x04221044 (CODEC1) read 0x0000521c
         */
        return s->product_code;
    }
    if (addr >= TI_K3_WAVE521_NREGS * 4) {
        qemu_log_mask(LOG_UNIMP, "%s: read of unmodelled 0x%" HWADDR_PRIx
                      "\n", s->path, addr);
        return 0;
    }
    return s->regs[addr / 4];
}

static void wave5_write(void *opaque, hwaddr addr, uint64_t val64,
                        unsigned size)
{
    TIK3Wave521State *s = opaque;
    uint32_t val = val64;
    unsigned r = addr / 4;

    if (addr >= TI_K3_WAVE521_NREGS * 4) {
        qemu_log_mask(LOG_UNIMP, "%s: write of unmodelled 0x%" HWADDR_PRIx
                      " = 0x%x\n", s->path, addr, val);
        return;
    }
    switch (r) {
    case R_VCPU_CUR_PC:
    case R_VCPU_CUR_LR:
    case R_VPU_INT_STS:
    case R_RESET_STATUS:
    case R_HALT_STATUS:
    case R_VCPU_STATUS:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to read-only 0x%"
                      HWADDR_PRIx "\n", s->path, addr);
        return;
    case R_FIO_CTRL_ADDR: {
        uint32_t fa = val & FIO_ADDR_MASK;

        /*
         * HW-VERIFY(codec): a fast-IO access completes at once (READY, bit 31, set on the next read) and a written word reads back; TI: sheet 28_CODEC0 VPU_FIO_CTRL_ADDR READY 31 R, RW_FLAG 16 W, FIO_ADDR 15:0 W, no timing; check: on the EVM write 0x04210024 = x, 0x04210020 = 0x1fe0c, then 0x04210020 = 0xfe0c and read 0x04210024
         */
        if (val & FIO_CTRL_WRITE) {
            s->fio[fa / 4] = s->regs[R_FIO_DATA];
        } else {
            s->regs[R_FIO_DATA] = wave5_fio_read(s, fa);
        }
        s->regs[r] = FIO_CTRL_READY | (val & (FIO_CTRL_WRITE | FIO_ADDR_MASK));
        return;
    }
    case R_VINT_REASON_CLR:
        s->regs[R_VINT_REASON] &= ~val;
        s->regs[r] = val;
        wave5_update_irq(s);
        return;
    case R_VINT_CLEAR:
        if (val & 1) {
            s->regs[R_VPU_INT_STS] = 0;
        }
        wave5_update_irq(s);
        return;
    case R_VINT_ENABLE:
    case R_VINT_REASON:
        s->regs[r] = val;
        wave5_update_irq(s);
        return;
    case R_HOST_INT_REQ:
        s->regs[r] = val & 1;
        if ((val & 1) && s->vcpu_running) {
            wave5_command(s);
        }
        return;
    case R_RESET_REQ:
        s->regs[r] = val & 0x07ff0f0f;
        /*
         * HW-VERIFY(codec): any V-CPU or V-CORE block reset in VPU_RESET_REQ stops the V-CPU (PC 0, interrupt state cleared) and completes at once (VPU_RESET_STATUS reads 0, as TI's Linux wave5_vpu_reset() waits for); TI: sheet 28_CODEC0 RESET_REQ VCRST 26, VBRST 25, VARST 24, ARST 19:16, BRST 11:8, CRST 3:0, RESET_STATUS the same bits R, no sequence; check: on the EVM write 0x04210050 = 0x3fffffff, read 0x04210054 and 0x04210004
         */
        if (s->regs[r]) {
            wave5_vcpu_stop(s);
        }
        return;
    case R_VCPU_RESTART:
        /*
         * HW-VERIFY(codec): VCPU_RESTART = 1 starts the V-CPU at its reset vector at once (PC as at boot) and it takes COMMAND as at boot; the remap, interrupt and other host registers are kept ("without clearing H/W logic"); the field is write-only and reads 0; TI: sheet 28_CODEC0 VCPU_RESTART_FIELD 0 W, reset 0 ("restarts V-CPU from the reset vector without clearing H/W logic"), nothing on what the V-CPU then does; check: on the EVM after Linux probed CODEC0, write COMMAND (0x04210100) = 0x2 (WAKEUP_VPU), BUSY (0x04210070) = 1, then 0x04210058 = 1: BUSY back to 0, 0x04210004 non-zero, 0x04210058 reads 0
         */
        if (val & 1) {
            s->vcpu_running = true;
            s->regs[R_VCPU_CUR_PC] = VCPU_RUN_PC;
            wave5_command(s);
        }
        return;
    case R_PO_CONF:
        s->regs[r] = val & PO_CONF_MASK;
        return;
    case R_PDBG_STEP_MASK:
    case R_HINT_CLEAR:
        s->regs[r] = val & 1;
        return;
    case R_PDBG_CTRL:
        s->regs[r] = val & 0xf;
        return;
    case R_PDBG_IDX_REG:
        s->regs[r] = val & 0x3ff;
        return;
    case R_VINT_REASON_USR:
        s->regs[r] = val & 0xe7ff;  /* BSEMPTY, CMDE, CMDD, REL_SRC, CMD9-0 */
        return;
    case R_CLK_MASK:
        s->regs[r] = val & 0x07ffffff;
        return;
    case R_REMAP_VADDR:
    case R_REMAP_PADDR:
        s->regs[r] = val & 0xfffff000u;
        return;
    case R_REMAP_CTRL:
        /*
         * HW-VERIFY(codec): bits 30:12 but ENDIAN (AXIID_PROC, REMAP_IDX, 30:24) change only in a write with REMAP_GLOBEN (bit 31) set and REMAP_PSIZE only with REMAP_PAGE_SIZE_EN (bit 11) set; both enable bits read back as written (TI's Linux writes them, the sheet gives REMAP_GLOBEN as R); ENDIAN 19:16 and 10:9 read 0; TI: sheet 28_CODEC0 VPU_REMAP_CTRL field descriptions (REMAP_GLOBEN 1 to change bits 30:12, REMAP_PAGE_SIZE_EN 1 to change REMAP_PSIZE), ENDIAN R 0h; check: on the EVM write 0x04210060 = 0x00001100 then read (0 expected), then 0x80001900 (0x80001900 expected)
         */
        {
            uint32_t v = s->regs[r] & (REMAP_CTRL_GLOB | REMAP_CTRL_PSIZE);

            if (val & REMAP_CTRL_GLOBEN) {
                v = (v & ~REMAP_CTRL_GLOB) | (val & REMAP_CTRL_GLOB);
            }
            if (val & REMAP_CTRL_PSIZE_EN) {
                v = (v & ~REMAP_CTRL_PSIZE) | (val & REMAP_CTRL_PSIZE);
            }
            s->regs[r] = v | (val & (REMAP_CTRL_GLOBEN | REMAP_CTRL_PSIZE_EN));
        }
        return;
    case R_REMAP_CORE_START:
        s->regs[r] = val & 1;
        if (val & 1) {
            /* the V-CPU boots from the remapped code and takes COMMAND */
            s->vcpu_running = true;
            s->regs[R_VCPU_CUR_PC] = VCPU_RUN_PC;
            wave5_command(s);
        }
        return;
    }
    if (r >= R_RET_FIRST && r <= R_RET_LAST) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to read-only 0x%"
                      HWADDR_PRIx "\n", s->path, addr);
        return;
    }
    s->regs[r] = val;
}

static const MemoryRegionOps wave5_ops = {
    .read = wave5_read,
    .write = wave5_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void wave5_reset_hold(Object *obj, ResetType type)
{
    TIK3Wave521State *s = TI_K3_WAVE521(obj);

    /*
     * HW-VERIFY(codec): the identity registers 0x7C-0xC0 (RET_PRODUCT_NAME, RET_VCPU_CONFIG0/1, RET_CONF_*, RET_VCOREn_CFG, VPU_RET_VCORE_PRESET) read TI's reset value 0 at all times, so TI's Linux finds no backbone (RET_VPU_CONFIG0 bit 16 clear) and uses the GDI bus path; TI: sheet 28_CODEC0 gives 0h for each (and puts RET_VCPU_CONFIG0 and CONFIG1 both at 0x98; TI's Linux has CONFIG1 at 0x9C), TRM Figure 6-46 draws a Backbone; check: on the EVM devmem2 0x04210098, 0x0421009c, 0x042100c0 before and after Linux probes the codec
     */
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->fio, 0, sizeof(s->fio));
    s->vcpu_running = false;
}

static void wave5_reset_exit(Object *obj, ResetType type)
{
    TIK3Wave521State *s = TI_K3_WAVE521(obj);

    qemu_set_irq(s->irq, 0);
}

static void wave5_init(Object *obj)
{
    TIK3Wave521State *s = TI_K3_WAVE521(obj);

    memory_region_init_io(&s->mmio, obj, &wave5_ops, s, TYPE_TI_K3_WAVE521,
                          TI_K3_WAVE521_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
}

static void wave5_realize(DeviceState *dev, Error **errp)
{
    TIK3Wave521State *s = TI_K3_WAVE521(dev);

    s->path = object_get_canonical_path(OBJECT(dev));
}

static void wave5_finalize(Object *obj)
{
    TIK3Wave521State *s = TI_K3_WAVE521(obj);

    g_free(s->path);
}

static const VMStateDescription vmstate_wave5 = {
    .name = TYPE_TI_K3_WAVE521,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIK3Wave521State, TI_K3_WAVE521_NREGS),
        VMSTATE_UINT32_ARRAY(fio, TIK3Wave521State, TI_K3_WAVE521_FIO_WORDS),
        VMSTATE_BOOL(vcpu_running, TIK3Wave521State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property wave5_properties[] = {
    DEFINE_PROP_UINT32("product-code", TIK3Wave521State, product_code,
                       0x521c),
    DEFINE_PROP_UINT32("fw-version", TIK3Wave521State, fw_version, 1),
};

static void wave5_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 video codec (WAVE521CL) host interface";
    dc->realize = wave5_realize;
    dc->vmsd = &vmstate_wave5;
    rc->phases.hold = wave5_reset_hold;
    rc->phases.exit = wave5_reset_exit;
    device_class_set_props(dc, wave5_properties);
}

static const TypeInfo wave5_info = {
    .name = TYPE_TI_K3_WAVE521,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3Wave521State),
    .instance_init = wave5_init,
    .instance_finalize = wave5_finalize,
    .class_init = wave5_class_init,
};

static void wave5_register_types(void)
{
    type_register_static(&wave5_info);
}

type_init(wave5_register_types)
