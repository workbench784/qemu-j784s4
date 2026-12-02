/*
 * TI K3 DDPA: the debug power-AP request bridge (WKUP_DDPA0)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What this is
 * ------------
 * WKUP_DDPA0 (register workbook J784S4_Registers_Public_20250808 sheet 78,
 * region k3_ddpa at 0x42060000; TRM SPRUJ52E 13.3.7) passes the Power-AP's
 * debug directives (13.3.7.2.1.2 FORCEACTIVE, INHIBITSLEEP; 13.3.7.2.3.2
 * block / assert reset) for 32 power-AP ports to the DMSC firmware, which
 * asks the PSCs for them on 64 PSC ports, and passes the PSC's answers
 * back. Per directive (sheet 78):
 * - DEBUGSS_<kind>_REQ_STAT (R): the level of the power-AP's request
 *   inputs. Here the named GPIO inputs "power-ap-inhibitsleep",
 *   "-forceactive", "-blockreset", "-assertreset" (32 lines each); QEMU
 *   has no Power-AP (no DAP), so the SoC leaves them low.
 * - DEBUGSS_<kind>_REQ_SET (R/W1TS) / _REQ_CLR (R/W1TC): one flag per
 *   port, raised when the port's request level changes ("the values ...
 *   in REQ_STAT and REQ_SET/CLR are different"), set by a 1 written to
 *   REQ_SET, cleared by a 1 written to REQ_CLR; REQ_SET reads the raw
 *   flags, REQ_CLR the flags masked by DDPA_INT_EN_SET/CLR.
 * - DEBUGSS_INHIBITSLEEP/FORCEACTIVE_ACK_SET (R/W1TS) / _ACK_CLR (R/W1TC):
 *   the acknowledgement to the power-AP, the named GPIO outputs
 *   "power-ap-inhibitsleep-ack" / "power-ap-forceactive-ack".
 * - PSC_<kind>_SET_j (R/W1TS) / _CLR_j (R/W1TC), j 0-1: the request to
 *   the PSC; PSC_INHIBITSLEEP/FORCEACTIVE_STAT_j (R): the PSC's ack.
 * - DDPA_INT_EN_SET (R/W1TS) / _CLR (R/W1TC): one enable per port; the
 *   output "intr" (WKUP_DDPA0_DDPA_INTR_OUT_0, appendix sheet 2: to
 *   WKUP_SMS0_COMMON_0 DEBUG_FORCEACTIVE_IN_0) is high while any enabled
 *   flag of any directive is set.
 * - BYPASS_OVERRIDE PORT (bit 0, R/W): the DMSC firmware bypass.
 * - REVISION_REG 6A200100h. Every other register resets to 0h
 *   (rstn_mod_g_rst_n: here the device reset).
 * Not modelled: the PSC side's wires (QEMU's PSCs take no debug
 * request), the SMS input (the DMSC is firmware emulation: "intr" is not
 * connected).
 */
/* HW-VERIFY(ddpa): the PSC acknowledges a PSC_INHIBITSLEEP/FORCEACTIVE request at once, so PSC_<kind>_STAT_j reads PSC_<kind>_SET_j; TI: sheet 78 says STAT_j is the level of the PSC's ack inputs, silent on when the PSC acks; check: on a board with the DMSC firmware idle, write 0x42060164 = 1 (PSC_FORCEACTIVE_SET_0, port 0) and read 0x420601A4 (PSC_FORCEACTIVE_STAT_0): 1 means the model is right (write 0x42060184 = 1 after) */
/* HW-VERIFY(ddpa): with BYPASS_OVERRIDE PORT = 1 power-AP port n's INHIBITSLEEP/FORCEACTIVE/BLOCKRESET/ASSERTRESET request drives PSC port n (word 0) besides PSC_<kind>_SET_0, and the PSC's ack goes back to the power-AP as if ACK_SET were written; TI: sheet 78 says only "Enable/Disable the DMSC firmware bypass", silent on the port map; check: on a board with a debugger, set BYPASS_OVERRIDE, request FORCEACTIVE on a power-AP port with the DMSC firmware not answering, and read PSC_FORCEACTIVE_STAT_0 and the debugger's ack */
/* HW-VERIFY(ddpa): a power-AP request level change on a port raises its REQ_SET flag on both edges; TI: sheet 78 says the flag reads 1 while the port's REQ_STAT and REQ_SET/CLR values differ, silent on what "the value" of REQ_SET/CLR is after the firmware clears the flag; check: on a board with a debugger, set and drop INHIBITSLEEP on one port, clearing REQ_CLR after each change, and read REQ_SET after each */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-k3-ddpa.h"
#include "migration/vmstate.h"

#define DDPA_REVISION           0x000
#define DDPA_REVISION_VALUE     0x6a200100u
/*
 * DEBUGSS_<kind> at ddpa_dbg_base[k]: STAT, REQ_SET +0x10, REQ_CLR +0x20,
 * then for INHIBITSLEEP / FORCEACTIVE ACK_SET +0x30, ACK_CLR +0x40
 */
static const hwaddr ddpa_dbg_base[TI_K3_DDPA_KINDS] = {
    0x004, 0x054, 0x0a4, 0x0d4,
};
#define DDPA_DBG_END            0x104
/*
 * PSC_<kind> at ddpa_psc_base[k]: SET_j +4 j, CLR_j +0x20 + 4 j, then for
 * INHIBITSLEEP / FORCEACTIVE STAT_j +0x40 + 4 j
 */
static const hwaddr ddpa_psc_base[TI_K3_DDPA_KINDS] = {
    0x104, 0x164, 0x1c4, 0x204,
};
#define DDPA_PSC_END            0x244

#define DDPA_BYPASS_OVERRIDE    0x244
#define DDPA_INT_EN_SET         0x248
#define DDPA_INT_EN_CLR         0x258

/* the directive whose block in @base holds @addr (bases ascending) */
static int ddpa_kind(const hwaddr *base, hwaddr addr)
{
    int k = TI_K3_DDPA_KINDS - 1;

    while (k > 0 && addr < base[k]) {
        k--;
    }
    return k;
}

static const char *const ddpa_in_name[TI_K3_DDPA_KINDS] = {
    "power-ap-inhibitsleep", "power-ap-forceactive",
    "power-ap-blockreset", "power-ap-assertreset",
};

static const char *const ddpa_ack_name[TI_K3_DDPA_ACK_KINDS] = {
    "power-ap-inhibitsleep-ack", "power-ap-forceactive-ack",
};

/* what PSC port word @j of directive @k is asked for */
static uint32_t ddpa_psc_req(TIK3DdpaState *s, int k, int j)
{
    uint32_t v = s->psc[k][j];

    if ((s->bypass & 1) && j == 0) {
        v |= s->ap_req[k];
    }
    return v;
}

/* the PSC's ack of word @j of directive @k: it answers at once */
static uint32_t ddpa_psc_ack(TIK3DdpaState *s, int k, int j)
{
    return ddpa_psc_req(s, k, j);
}

static uint32_t ddpa_ap_ack(TIK3DdpaState *s, int k)
{
    uint32_t v = s->ack[k];

    if (s->bypass & 1) {
        v |= ddpa_psc_ack(s, k, 0);
    }
    return v;
}

static void ddpa_update(TIK3DdpaState *s)
{
    bool irq = false;

    for (int k = 0; k < TI_K3_DDPA_KINDS; k++) {
        irq |= (s->flag[k] & s->int_en) != 0;
    }
    qemu_set_irq(s->intr, irq);
    for (int k = 0; k < TI_K3_DDPA_ACK_KINDS; k++) {
        uint32_t a = ddpa_ap_ack(s, k);

        for (int p = 0; p < TI_K3_DDPA_AP_PORTS; p++) {
            qemu_set_irq(s->ap_ack[k][p], (a >> p) & 1);
        }
    }
}

static void ddpa_ap_req_in(TIK3DdpaState *s, int k, int port, int level)
{
    uint32_t old = s->ap_req[k];

    s->ap_req[k] = deposit32(old, port, 1, level != 0);
    s->flag[k] |= old ^ s->ap_req[k];
    ddpa_update(s);
}

static void ddpa_in_inhibitsleep(void *opaque, int n, int level)
{
    ddpa_ap_req_in(opaque, TI_K3_DDPA_INHIBITSLEEP, n, level);
}

static void ddpa_in_forceactive(void *opaque, int n, int level)
{
    ddpa_ap_req_in(opaque, TI_K3_DDPA_FORCEACTIVE, n, level);
}

static void ddpa_in_blockreset(void *opaque, int n, int level)
{
    ddpa_ap_req_in(opaque, TI_K3_DDPA_BLOCKRESET, n, level);
}

static void ddpa_in_assertreset(void *opaque, int n, int level)
{
    ddpa_ap_req_in(opaque, TI_K3_DDPA_ASSERTRESET, n, level);
}

static uint64_t ti_k3_ddpa_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3DdpaState *s = opaque;

    if (addr == DDPA_REVISION) {
        return DDPA_REVISION_VALUE;
    }
    if (addr >= ddpa_dbg_base[0] && addr < DDPA_DBG_END) {
        int k = ddpa_kind(ddpa_dbg_base, addr);
        hwaddr r = addr - ddpa_dbg_base[k];

        switch (r) {
        case 0x00:
            return s->ap_req[k];
        case 0x10:
            return s->flag[k];
        case 0x20:
            return s->flag[k] & s->int_en;
        case 0x30:
        case 0x40:
            if (k < TI_K3_DDPA_ACK_KINDS) {
                return s->ack[k];
            }
            break;
        }
    } else if (addr >= ddpa_psc_base[0] && addr < DDPA_PSC_END) {
        int k = ddpa_kind(ddpa_psc_base, addr);
        hwaddr r = addr - ddpa_psc_base[k];
        int j = (r & 0x1f) / 4;

        if (j < TI_K3_DDPA_PSC_WORDS) {
            if (r < 0x40) {
                return s->psc[k][j];
            }
            if (k < TI_K3_DDPA_ACK_KINDS) {
                return ddpa_psc_ack(s, k, j);
            }
        }
    } else {
        switch (addr) {
        case DDPA_BYPASS_OVERRIDE:
            return s->bypass;
        case DDPA_INT_EN_SET:
        case DDPA_INT_EN_CLR:
            return s->int_en;
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                  HWADDR_PRIx "\n", TYPE_TI_K3_DDPA, addr);
    return 0;
}

static void ti_k3_ddpa_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    TIK3DdpaState *s = opaque;
    uint32_t v = val;

    if (addr >= ddpa_dbg_base[0] && addr < DDPA_DBG_END) {
        int k = ddpa_kind(ddpa_dbg_base, addr);
        hwaddr r = addr - ddpa_dbg_base[k];

        switch (r) {
        case 0x00:
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write to read-only "
                          "DEBUGSS REQ_STAT 0x%" HWADDR_PRIx "\n",
                          TYPE_TI_K3_DDPA, addr);
            return;
        case 0x10:
            s->flag[k] |= v;
            goto done;
        case 0x20:
            s->flag[k] &= ~v;
            goto done;
        case 0x30:
            if (k < TI_K3_DDPA_ACK_KINDS) {
                s->ack[k] |= v;
                goto done;
            }
            break;
        case 0x40:
            if (k < TI_K3_DDPA_ACK_KINDS) {
                s->ack[k] &= ~v;
                goto done;
            }
            break;
        }
    } else if (addr >= ddpa_psc_base[0] && addr < DDPA_PSC_END) {
        int k = ddpa_kind(ddpa_psc_base, addr);
        hwaddr r = addr - ddpa_psc_base[k];
        int j = (r & 0x1f) / 4;

        if (j < TI_K3_DDPA_PSC_WORDS) {
            if (r < 0x20) {
                s->psc[k][j] |= v;
                goto done;
            }
            if (r < 0x40) {
                s->psc[k][j] &= ~v;
                goto done;
            }
            if (k < TI_K3_DDPA_ACK_KINDS) {
                qemu_log_mask(LOG_GUEST_ERROR, "%s: write to read-only "
                              "PSC STAT 0x%" HWADDR_PRIx "\n",
                              TYPE_TI_K3_DDPA, addr);
                return;
            }
        }
    } else {
        switch (addr) {
        case DDPA_REVISION:
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write to read-only "
                          "REVISION_REG\n", TYPE_TI_K3_DDPA);
            return;
        case DDPA_BYPASS_OVERRIDE:
            s->bypass = v & 1;
            goto done;
        case DDPA_INT_EN_SET:
            s->int_en |= v;
            goto done;
        case DDPA_INT_EN_CLR:
            s->int_en &= ~v;
            goto done;
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08x to reserved offset 0x%"
                  HWADDR_PRIx "\n", TYPE_TI_K3_DDPA, v, addr);
    return;
done:
    ddpa_update(s);
}

static const MemoryRegionOps ti_k3_ddpa_ops = {
    .read = ti_k3_ddpa_read,
    .write = ti_k3_ddpa_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void ti_k3_ddpa_reset_hold(Object *obj, ResetType type)
{
    TIK3DdpaState *s = TI_K3_DDPA(obj);

    /* the power-AP input levels are the inputs' own: they stay */
    memset(s->flag, 0, sizeof(s->flag));
    memset(s->ack, 0, sizeof(s->ack));
    memset(s->psc, 0, sizeof(s->psc));
    s->bypass = 0;
    s->int_en = 0;
    ddpa_update(s);
}

static void ti_k3_ddpa_init(Object *obj)
{
    TIK3DdpaState *s = TI_K3_DDPA(obj);
    DeviceState *dev = DEVICE(obj);
    static const qemu_irq_handler in[TI_K3_DDPA_KINDS] = {
        ddpa_in_inhibitsleep, ddpa_in_forceactive,
        ddpa_in_blockreset, ddpa_in_assertreset,
    };

    memory_region_init_io(&s->mmio, obj, &ti_k3_ddpa_ops, s,
                          TYPE_TI_K3_DDPA, TI_K3_DDPA_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    qdev_init_gpio_out_named(dev, &s->intr, "intr", 1);
    for (int k = 0; k < TI_K3_DDPA_KINDS; k++) {
        qdev_init_gpio_in_named(dev, in[k], ddpa_in_name[k],
                                TI_K3_DDPA_AP_PORTS);
    }
    for (int k = 0; k < TI_K3_DDPA_ACK_KINDS; k++) {
        qdev_init_gpio_out_named(dev, s->ap_ack[k], ddpa_ack_name[k],
                                 TI_K3_DDPA_AP_PORTS);
    }
}

static const VMStateDescription vmstate_ti_k3_ddpa = {
    .name = TYPE_TI_K3_DDPA,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(ap_req, TIK3DdpaState, TI_K3_DDPA_KINDS),
        VMSTATE_UINT32_ARRAY(flag, TIK3DdpaState, TI_K3_DDPA_KINDS),
        VMSTATE_UINT32_ARRAY(ack, TIK3DdpaState, TI_K3_DDPA_ACK_KINDS),
        VMSTATE_UINT32_2DARRAY(psc, TIK3DdpaState, TI_K3_DDPA_KINDS,
                               TI_K3_DDPA_PSC_WORDS),
        VMSTATE_UINT32(bypass, TIK3DdpaState),
        VMSTATE_UINT32(int_en, TIK3DdpaState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_ddpa_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->desc = "TI K3 DDPA (debug power-AP request bridge)";
    dc->vmsd = &vmstate_ti_k3_ddpa;
    rc->phases.hold = ti_k3_ddpa_reset_hold;
}

static const TypeInfo ti_k3_ddpa_info = {
    .name = TYPE_TI_K3_DDPA,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3DdpaState),
    .instance_init = ti_k3_ddpa_init,
    .class_init = ti_k3_ddpa_class_init,
};

static void ti_k3_ddpa_register(void)
{
    type_register_static(&ti_k3_ddpa_info);
}
type_init(ti_k3_ddpa_register)
