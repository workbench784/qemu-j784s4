/*
 * QTest: the j784s4-evm's USB0: the handshakes (ti-k3-usbss) of USBSS_CMN
 * USB3P0SS_W1, the controller's OTGCMD/OTGSTS/OTGSTATE, and the xHC
 * (QEMU's sysbus-xhci at 0x06010000 with TI's layout): capabilities,
 * USBCMD/USBSTS with CNR held until host mode, the xECP list, a device on
 * the USB2 port, a port reset's event and interrupt (GIC SPI 96), the
 * device enumerated over the command and transfer rings, and the
 * controller's resets reaching the xHC. The rest of ti-k3-usbss: the
 * other USBSS_CMN registers (PHY_TEST's BIST, DEVICE_CTRL's wakeup on
 * USB0_IRQ_OUT_7), the OTG block (overrides, OTGIVECT/OTGIEN and OTGIRQ
 * at GIC SPI 120, OTGTMR, SUSP_CTRL), the ASF block (ESM0 124/125),
 * RAMS_INJ_CFG's injections reported to the ASF, and the xHC's Supported
 * Protocol and USB Legacy Support capabilities. Reset values from TI's
 * register workbook J784S4_Registers_Public_20250808 sheet 245_USB0; the
 * sequences are TI's Linux (drivers/usb/cdns3 cdns3-ti.c, drd.c
 * cdns_drd_host_on(), xhci reset/run) as the EVM corpus runs showed them.
 * The rest of USB0 stays the register stub: its neighbours read TI's
 * reset, and polling the modelled registers no longer reaches the
 * unmodelled log.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"
/*
 * QEMU's usb-kbd on the root port's path 1 itself (port 1 USB2): with no
 * port named, QEMU's USB bus puts a full-speed usb-hub on its last free
 * port and the keyboard behind it
 */
#define USB_KBD      " -device usb-kbd,port=1"

#define USBSS0_W1   0x04104004ULL
#define USBSS0_PID  0x04104000ULL
#define USB0        0x06000000ULL
#define OTG_DID     (USB0 + 0x00)
#define OTGCMD      (USB0 + 0x10)
#define OTGSTS      (USB0 + 0x14)
#define OTGSTATE    (USB0 + 0x18)
#define OTGIEN      (USB0 + 0x20)
#define XHCI_CAP    (USB0 + 0x10000)
#define USBCMD      (USB0 + 0x10080)
#define USBSTS      (USB0 + 0x10084)

#define W1_PWRUP_RST_N      0x00000001u
#define OTGCMD_DEV_BUS_REQ  0x00000001u
#define OTGCMD_HOST_BUS_REQ 0x00000002u
#define OTGCMD_OTG_EN       0x00000004u
#define OTGCMD_OTG_DIS      0x00000008u
#define OTGSTS_RESET        0x00000400u
#define OTGSTS_DEV_ACTIVE   0x00000008u
#define OTGSTS_HOST_ACTIVE  0x00000010u
#define OTGSTS_OTG_ENABLED  0x00000020u
#define OTGSTS_XHC_READY    0x04000000u
#define OTGSTS_DEV_READY    0x08000000u
#define OTGSTATE_RESET      0x002d0000u
#define USBSTS_HCH          0x00000001u
#define USBSTS_CNR          0x00000800u
#define USBSTS_SRE          0x00000400u
#define USBSTS_EINT         0x00000008u
#define USBSTS_PCD          0x00000010u
#define CRCR_LO             (USB0 + 0x10098)
#define CRCR_HI             (USB0 + 0x1009c)
#define DCBAAP_LO           (USB0 + 0x100b0)
#define DCBAAP_HI           (USB0 + 0x100b4)
#define CONFIG              (USB0 + 0x100b8)
#define XHCI_DB(n)          (USB0 + 0x13000 + 4 * (n))   /* DBOFF 3000h */
#define PORTSC1             (USB0 + 0x10480)   /* PORTSC1USB2 */
#define PORTSC2             (USB0 + 0x10490)   /* PORTSC1USB3 */
#define XHCI_RT             (USB0 + 0x12000)
#define IMAN0               (XHCI_RT + 0x20)
#define ERSTSZ0             (XHCI_RT + 0x28)
#define ERSTBA0_LO          (XHCI_RT + 0x30)
#define ERSTBA0_HI          (XHCI_RT + 0x34)
#define ERDP0_LO            (XHCI_RT + 0x38)
#define ERDP0_HI            (XHCI_RT + 0x3c)
/*
 * USB0_IRQ_OUT_0 is GIC500 SPI_IN_128 (INTID 128, GIC SPI 96): read as the
 * GIC's input line (the distributor's GICD_ISPENDR holds no level for a
 * level-triggered SPI in QEMU's GICv3, and its Group 0 bits are RAZ to
 * the Non-secure qtest accesses)
 */
#define GIC_PATH            "/machine/soc/gic"
#define USB0_IRQ0_SPI       96
#define USB0_IRQ7_SPI       103     /* SPI_IN_135 */
#define USB0_OTGIRQ_SPI     120     /* SPI_IN_152 */
#define DDR                 0x80000000ULL

/* USBSS_CMN (sheet 245 USB_MMR_MMRVBP_USBSS_CMN_*) */
#define USBSS0_STATIC_CONFIG    0x04104008ULL
#define USBSS0_PHY_TEST         0x0410400cULL
#define USBSS0_DEBUG_CTRL       0x04104010ULL
#define USBSS0_DEBUG_INFO       0x04104014ULL
#define USBSS0_DEBUG_LINK_STATE 0x04104018ULL
#define USBSS0_DEVICE_CTRL      0x0410401cULL
/* the OTG block */
#define OTGIVECT            (USB0 + 0x24)
#define OTGTMR              (USB0 + 0x2c)
#define OVERRIDE            (USB0 + 0x44)
#define SUSP_CTRL           (USB0 + 0x48)
#define DB_ASF_MEM_MASK     (USB0 + 0x8c)
/* the ASF block */
#define ASF_INT_STATUS      (USB0 + 0x100)
#define ASF_INT_RAW         (USB0 + 0x104)
#define ASF_INT_MASK        (USB0 + 0x108)
#define ASF_INT_TEST        (USB0 + 0x10c)
#define ASF_FATAL_SEL       (USB0 + 0x110)
#define ASF_SRAM_CORR       (USB0 + 0x120)
#define ASF_SRAM_UNCORR     (USB0 + 0x124)
#define ASF_SRAM_STATS      (USB0 + 0x128)
#define ASF_TO_STATUS       (USB0 + 0x138)
/* RAMS_INJ_CFG (sheet 245 USB_RAMS_INJ_CFG_*) */
#define INJ                 0x02a10000ULL
#define INJ_SFT_RST         (INJ + 0x08)
#define INJ_BIT1            (INJ + 0x10)
#define INJ_BIT2            (INJ + 0x14)
#define INJ_TRGT            (INJ + 0x18)
#define INJ_CTRL            (INJ + 0x1c)
#define INJ_STATUS          (INJ + 0x20)
/* the xHC's xECP: Supported Protocol, USB Legacy Support */
#define XECP_SUPP_USB2      (XHCI_CAP + 0x8040)
#define XECP_SUPP_USB3      (XHCI_CAP + 0x8060)
#define USBLEGSUP           (XHCI_CAP + 0x8370)
#define USBLEGCTLSTS        (XHCI_CAP + 0x8374)
/* ESM0 raw status: event e in word e / 32 at 400h + 20h each */
#define ESM0                0x00700000ULL
#define ESM_USB0_ASF_NONFATAL 124
#define ESM_USB0_ASF_FATAL    125

static bool esm_raw(QTestState *qts, int ev)
{
    return qtest_readl(qts, ESM0 + 0x400 + (ev / 32) * 0x20) &
           (1u << (ev % 32));
}

static char *counts(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                         " 'path': '/machine/soc',"
                         " 'property': 'unmodelled-counts' } }");
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static void check_resets(QTestState *qts)
{
    g_assert_cmphex(qtest_readl(qts, USBSS0_W1), ==, 0x00010000);
    g_assert_cmphex(qtest_readl(qts, OTGCMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET);
    g_assert_cmphex(qtest_readl(qts, OTGSTATE), ==, OTGSTATE_RESET);
    g_assert_cmphex(qtest_readl(qts, USBCMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, 0x00000801);
}

/*
 * What TI's Linux does: cdns3-ti (cdns_ti_reset_and_init_hw()) puts the
 * core in reset, selects MODESTRAP "none" and releases it; drd turns
 * host mode on.
 */
static void linux_host_on(QTestState *qts)
{
    uint32_t w1 = qtest_readl(qts, USBSS0_W1) & ~W1_PWRUP_RST_N;

    qtest_writel(qts, USBSS0_W1, w1);
    w1 = (w1 & ~0x00060000u) | 0x200;
    qtest_writel(qts, USBSS0_W1, w1);
    qtest_writel(qts, USBSS0_W1, w1 | W1_PWRUP_RST_N);
    g_assert_cmphex(qtest_readl(qts, USBSS0_W1), ==, 0x00010201);
    qtest_writel(qts, OTGCMD, OTGCMD_HOST_BUS_REQ | OTGCMD_OTG_DIS);
}

static void test_resets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_resets(qts);
    /* PID (read only) beside W1; the stub still serves the rest of USB0 */
    g_assert_cmphex(qtest_readl(qts, USBSS0_PID), ==, 0x68226900);
    qtest_writel(qts, USBSS0_PID, 0);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PID), ==, 0x68226900);
    g_assert_cmphex(qtest_readl(qts, OTG_DID), ==, 0x0004024e);
    g_assert_cmphex(qtest_readl(qts, XHCI_CAP), ==, 0x01000080);
    /* 64-bit reads: PID and W1; OTGSTS and OTGSTATE */
    g_assert_cmphex(qtest_readq(qts, USBSS0_PID), ==, 0x0001000068226900ULL);
    g_assert_cmphex(qtest_readq(qts, OTGSTS), ==,
                    ((uint64_t)OTGSTATE_RESET << 32) | OTGSTS_RESET);
    /* read-only registers keep their value; W1 keeps its R/W bits only */
    qtest_writel(qts, OTGSTS, 0xffffffff);
    qtest_writel(qts, OTGSTATE, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET);
    g_assert_cmphex(qtest_readl(qts, OTGSTATE), ==, OTGSTATE_RESET);
    qtest_writel(qts, USBSS0_W1, 0xfffffffe);
    g_assert_cmphex(qtest_readl(qts, USBSS0_W1), ==, 0x000f0300);
    qtest_quit(qts);
}

static void test_host_on(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    char *c;

    /* the controller in power-up reset ignores OTGCMD */
    qtest_writel(qts, OTGCMD, OTGCMD_HOST_BUS_REQ | OTGCMD_OTG_DIS);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, 0x00000801);

    linux_host_on(qts);
    /* cdns_drd_host_on()'s poll: XHC_READY at once */
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==,
                    OTGSTS_RESET | OTGSTS_HOST_ACTIVE | OTGSTS_XHC_READY);
    g_assert_cmphex(qtest_readl(qts, OTGSTATE), ==, OTGSTATE_RESET | (4 << 3));
    /* the xHC is ready (CNR 0), halted */
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);

    /* xhci_halt(), xhci_reset(): HCRST completes at once, CNR stays 0 */
    qtest_writel(qts, USBCMD, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS) & USBSTS_HCH, ==, USBSTS_HCH);
    qtest_writel(qts, USBCMD, 0x2);
    g_assert_cmphex(qtest_readl(qts, USBCMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);

    /* xhci_start(): R/S 1, HCH 0; INTE and HSEE kept */
    qtest_writel(qts, USBCMD, 0xd);
    g_assert_cmphex(qtest_readl(qts, USBCMD), ==, 0xd);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, 0);
    /*
     * stop, then save and restore state: CSS/CRS read 0, SSS/RSS 0; a
     * restore with nothing saved reports SRE (QEMU's xHCI)
     */
    qtest_writel(qts, USBCMD, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);
    qtest_writel(qts, USBCMD, 0x100);
    g_assert_cmphex(qtest_readl(qts, USBCMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);
    qtest_writel(qts, USBCMD, 0x200);
    g_assert_cmphex(qtest_readl(qts, USBCMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH | USBSTS_SRE);
    /* SRE is RW1C; HCH and CNR are not */
    qtest_writel(qts, USBSTS, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);

    /* polling the modelled registers reaches no unmodelled region */
    for (int i = 0; i < 100; i++) {
        qtest_readl(qts, OTGSTS);
        qtest_readl(qts, USBSTS);
    }
    c = counts(qts);
    g_assert_null(strstr(c, "usb0 0x6000000"));
    g_assert_null(strstr(c, "usbss0 0x4104000"));
    g_free(c);
    /* while a neighbour still does: the device controller's USB_CONF */
    qtest_writel(qts, USB0 + 0x20000, 0);
    c = counts(qts);
    g_assert_nonnull(strstr(c, "usb0 0x6000000 block log reads 0 writes 1\n"));
    g_free(c);
    qtest_quit(qts);
}

static void test_otgcmd(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint32_t sts;

    linux_host_on(qts);
    /* OTG_EN / OTG_DIS, a *_SET / *_CLR pair (SS_HOST_DISABLED, bit 7) */
    qtest_writel(qts, OTGCMD, OTGCMD_OTG_EN);
    g_assert_true(qtest_readl(qts, OTGSTS) & OTGSTS_OTG_ENABLED);
    qtest_writel(qts, OTGCMD, OTGCMD_OTG_DIS);
    g_assert_false(qtest_readl(qts, OTGSTS) & OTGSTS_OTG_ENABLED);
    qtest_writel(qts, OTGCMD, 1u << 19);
    g_assert_true(qtest_readl(qts, OTGSTS) & (1u << 7));
    qtest_writel(qts, OTGCMD, 1u << 20);
    g_assert_false(qtest_readl(qts, OTGSTS) & (1u << 7));
    /* DEV_SESS_VLD_USE_CLR clears bit 10 (reset 1), _SET sets it */
    qtest_writel(qts, OTGCMD, 1u << 7);
    g_assert_false(qtest_readl(qts, OTGSTS) & (1u << 10));
    qtest_writel(qts, OTGCMD, 1u << 6);
    g_assert_true(qtest_readl(qts, OTGSTS) & (1u << 10));

    /* cdns_drd_host_off(): drops and powers off, H_IDLE, xHC not ready */
    qtest_writel(qts, OTGCMD, 0x1b00);
    sts = qtest_readl(qts, OTGSTS);
    g_assert_false(sts & (OTGSTS_HOST_ACTIVE | OTGSTS_XHC_READY));
    g_assert_cmphex(qtest_readl(qts, OTGSTATE), ==, OTGSTATE_RESET);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, 0x00000801);

    /* cdns_drd_gadget_on(): DEV_READY at once, DEV_MODE */
    qtest_writel(qts, OTGCMD, OTGCMD_DEV_BUS_REQ | OTGCMD_OTG_DIS);
    sts = qtest_readl(qts, OTGSTS);
    g_assert_true(sts & OTGSTS_DEV_READY);
    g_assert_true(sts & OTGSTS_DEV_ACTIVE);
    g_assert_cmphex(qtest_readl(qts, OTGSTATE), ==, OTGSTATE_RESET | 1);
    qtest_writel(qts, OTGCMD, 0x1b00);
    sts = qtest_readl(qts, OTGSTS);
    g_assert_false(sts & (OTGSTS_DEV_ACTIVE | OTGSTS_DEV_READY));
    g_assert_cmphex(qtest_readl(qts, OTGSTATE), ==, OTGSTATE_RESET);

    /* byte accesses reach only their lane: OTGSTS bit 10 in byte 1, a
     * byte write of HOST_BUS_REQ, XHC_READY (bit 26) in byte 3 */
    g_assert_cmphex(qtest_readb(qts, OTGSTS + 1), ==, 0x04);
    qtest_writeb(qts, OTGCMD, OTGCMD_HOST_BUS_REQ);
    g_assert_cmphex(qtest_readb(qts, OTGSTS + 3), ==, 0x04);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);
    qtest_quit(qts);
}

static void test_strap_and_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* MODESTRAP 01 (host) selected: STRAP 010 when the core leaves reset */
    qtest_writel(qts, USBSS0_W1, 0x00030200);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET);
    qtest_writel(qts, USBSS0_W1, 0x00030201);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET | 0x2000);
    qtest_writel(qts, OTGCMD, OTGCMD_HOST_BUS_REQ);
    g_assert_true(qtest_readl(qts, OTGSTS) & OTGSTS_XHC_READY);
    /* PWRUP_RST_N 0: the controller's registers back to their reset */
    qtest_writel(qts, USBSS0_W1, 0x00050200);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, 0x00000801);
    /* MODESTRAP 10 (device): STRAP 100; MODESTRAP_SEL 0: STRAP 000 */
    qtest_writel(qts, USBSS0_W1, 0x00050201);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET | 0x4000);
    qtest_writel(qts, USBSS0_W1, 0x00050001);
    qtest_writel(qts, USBSS0_W1, 0x00050000);
    qtest_writel(qts, USBSS0_W1, 0x00050001);
    g_assert_cmphex(qtest_readl(qts, OTGSTS), ==, OTGSTS_RESET);

    /* a system reset takes all back to TI's reset */
    linux_host_on(qts);
    qtest_writel(qts, USBCMD, 0x1);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    check_resets(qts);
    qtest_quit(qts);
}

/*
 * The xHC's capability registers: TI's layout and sizes (workbook sheet
 * 245_USB0 resets: HCIVERSION_CAPLENGTH 1000080h, HCSPARAMS1 2000840h,
 * DBOFF 3000h, RTSOFF 2000h, PAGESIZE 1h; HCCPARAMS xECP 2000h dwords),
 * and the xECP list from 18000h, where the two Supported Protocol
 * capabilities give the USB2 port as 1 and the USB3 port as 2.
 */
static void test_xhci_caps(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t cap = XHCI_CAP + 0x8000;
    int found = 0;

    g_assert_cmphex(qtest_readl(qts, XHCI_CAP), ==, 0x01000080);
    g_assert_cmphex(qtest_readl(qts, XHCI_CAP + 0x4), ==, 0x02000840);
    g_assert_cmphex(qtest_readl(qts, XHCI_CAP + 0x10) >> 16, ==, 0x2000);
    g_assert_cmphex(qtest_readl(qts, XHCI_CAP + 0x10) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, XHCI_CAP + 0x14), ==, 0x3000);
    g_assert_cmphex(qtest_readl(qts, XHCI_CAP + 0x18), ==, 0x2000);
    g_assert_cmphex(qtest_readl(qts, USB0 + 0x10088), ==, 1);

    for (int i = 0; i < 32; i++) {
        uint32_t hdr = qtest_readl(qts, cap);

        if ((hdr & 0xff) == 2) {
            uint32_t ports = qtest_readl(qts, cap + 8);

            if ((hdr >> 24) == 2) {
                g_assert_cmphex(ports & 0xffff, ==, 0x0101);
            } else {
                g_assert_cmphex(hdr >> 24, ==, 3);
                g_assert_cmphex(ports & 0xffff, ==, 0x0102);
            }
            g_assert_cmphex(qtest_readl(qts, cap + 4), ==, 0x20425355);
            found++;
        }
        if (!((hdr >> 8) & 0xff)) {
            break;
        }
        cap += ((hdr >> 8) & 0xff) * 4;
    }
    g_assert_cmpint(found, ==, 2);
    qtest_quit(qts);
}

/*
 * A high-speed device (usb-kbd) is on the USB2 port 1, none on the USB3
 * port 2. With the event ring of interrupter 0 set up and the xHC run
 * with INTE, a port reset of port 1 completes at once (PRC) and posts a
 * Port Status Change event (TRB type 34, port 1): USBSTS EINT and PCD,
 * IMAN IP, and USB0_IRQ_OUT_0 high at the GIC (INTID 128); clearing IP
 * drops the line. Last, software disables the port with PED.
 */
static void test_xhci_port_event(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS USB_KBD);
    uint64_t erst = DDR + 0x100000, ring = DDR + 0x101000;
    uint32_t trb[4];

    qtest_irq_intercept_in(qts, GIC_PATH);
    linux_host_on(qts);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);
    /* port 1: connected, enabled after reset; port 2: nothing */
    g_assert_cmphex(qtest_readl(qts, PORTSC1) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, PORTSC2) & 1, ==, 0);

    qtest_writel(qts, erst, (uint32_t)ring);
    qtest_writel(qts, erst + 4, ring >> 32);
    qtest_writel(qts, erst + 8, 16);
    qtest_writel(qts, erst + 12, 0);
    qtest_writel(qts, ERSTSZ0, 1);
    qtest_writel(qts, ERDP0_HI, ring >> 32);
    qtest_writel(qts, ERDP0_LO, (uint32_t)ring);
    /* low half first: the high half's write takes the table (xHCI 5.5.2.3.2) */
    qtest_writel(qts, ERSTBA0_LO, (uint32_t)erst);
    qtest_writel(qts, ERSTBA0_HI, erst >> 32);
    qtest_writel(qts, IMAN0, 0x2);                 /* IE */
    qtest_writel(qts, USBCMD, 0x5);                /* R/S, INTE */
    g_assert_cmphex(qtest_readl(qts, USBSTS) & USBSTS_HCH, ==, 0);
    /* clear the change bits the attach left (RW1C, bits 17-23) */
    qtest_writel(qts, PORTSC1, (qtest_readl(qts, PORTSC1) & 0x0e00c3e0) |
                 0x00fe0000);
    qtest_writel(qts, USBSTS, USBSTS_EINT | USBSTS_PCD);
    qtest_writel(qts, IMAN0, 0x3);
    /* skip any event the run posted: take the ring's last TRB */
    for (int i = 0; i < 16; i++) {
        if (!(qtest_readl(qts, ring + 16 * i + 12) & 1)) {
            ring += 16 * i;
            break;
        }
    }
    g_assert_false(qtest_get_irq(qts, USB0_IRQ0_SPI));

    qtest_writel(qts, PORTSC1, (qtest_readl(qts, PORTSC1) & 0x0e00c3e0) |
                 0x10);                            /* PR */
    g_assert_cmphex(qtest_readl(qts, PORTSC1) & 0x00200012, ==,
                    0x00200002);                   /* PRC, PED, PR 0 */
    for (int i = 0; i < 4; i++) {
        trb[i] = qtest_readl(qts, ring + 4 * i);
    }
    g_assert_cmphex(trb[3] & 1, ==, 1);        /* cycle */
    g_assert_cmphex((trb[3] >> 10) & 0x3f, ==, 34);
    g_assert_cmphex(trb[0] >> 24, ==, 1);      /* port 1 */
    g_assert_cmphex(qtest_readl(qts, USBSTS) & (USBSTS_EINT | USBSTS_PCD),
                    ==, USBSTS_EINT | USBSTS_PCD);
    /* USBLEGCTLSTS SMI on Event Interrupt shadows EINT (xHCI 7.1.2) */
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, IMAN0) & 1, ==, 1);
    g_assert_true(qtest_get_irq(qts, USB0_IRQ0_SPI));
    qtest_writel(qts, IMAN0, 0x3);                 /* IP is RW1C */
    g_assert_false(qtest_get_irq(qts, USB0_IRQ0_SPI));
    /* software disables the port (PED 1): PED 0, PLS Polling, no PEC */
    qtest_writel(qts, PORTSC1, (qtest_readl(qts, PORTSC1) & 0x0e00c3e0) |
                 0x2);
    g_assert_cmphex(qtest_readl(qts, PORTSC1) & 0x000401e3, ==,
                    (7u << 5) | 1);
    qtest_quit(qts);
}

/*
 * The xHC's registers below 0x06014000 (capability, operational, port,
 * runtime, doorbell) at their reset, sheet 245_USB0's resets except where
 * QEMU's xHCI keeps its own capability values (HCSPARAMS2: TI 4200054h,
 * HCSPARAMS3: TI 40001h, HCCPARAMS: TI 200073C9h, HCCPARAMS2: TI 8h; the
 * limits in hw/arm/ti-j784s4.c): every named register, the first word of
 * the reserved runs (RSVD_CR_j, RSVDZ_OP_j, RSVDZ_RT_j) and their last.
 */
static const struct {
    uint32_t off, reset;
} xhci_resets[] = {
    { 0x10000, 0x01000080 }, { 0x10004, 0x02000840 },
    { 0x10008, 0x0000000f }, { 0x1000c, 0x00000000 },
    { 0x10010, 0x20007001 }, { 0x10014, 0x00003000 },
    { 0x10018, 0x00002000 }, { 0x1001c, 0x00000000 },
    { 0x10020, 0 }, { 0x1007c, 0 },
    { 0x10080, 0 }, { 0x10084, 0x00000801 }, { 0x10088, 1 },
    { 0x1008c, 0 }, { 0x10090, 0 }, { 0x10094, 0 }, { 0x10098, 0 },
    { 0x1009c, 0 }, { 0x100a0, 0 }, { 0x100a4, 0 }, { 0x100a8, 0 },
    { 0x100ac, 0 }, { 0x100b0, 0 }, { 0x100b4, 0 }, { 0x100b8, 0 },
    { 0x100bc, 0 }, { 0x100c0, 0 }, { 0x1047c, 0 },
    { 0x10480, 0x000002a0 }, { 0x10484, 0 }, { 0x10488, 0 },
    { 0x1048c, 0 }, { 0x10490, 0x000002a0 }, { 0x10494, 0 },
    { 0x10498, 0 }, { 0x1049c, 0 },
    { 0x12000, 0 }, { 0x12004, 0 }, { 0x1201c, 0 },
    { 0x13000, 0 }, { 0x13004, 0 }, { 0x13100, 0 },
};

/*
 * The table's registers, then each interrupter's IMAN, IMOD (FA0h),
 * ERSTSZ, RESERVEDn, ERSTBA and ERDP; USBSTS as given (CNR follows the
 * host mode)
 */
static void check_xhci_resets(QTestState *qts, uint32_t usbsts)
{
    for (size_t i = 0; i < ARRAY_SIZE(xhci_resets); i++) {
        uint32_t want = xhci_resets[i].off == 0x10084 ? usbsts :
                        xhci_resets[i].reset;

        g_assert_cmphex(qtest_readl(qts, USB0 + xhci_resets[i].off), ==,
                        want);
    }
    for (int n = 0; n < 8; n++) {
        uint64_t ir = XHCI_RT + 0x20 + 0x20 * n;

        for (int k = 0; k < 8; k++) {
            g_assert_cmphex(qtest_readl(qts, ir + 4 * k), ==,
                            k == 1 ? 0x00000fa0 : 0);
        }
    }
}

/*
 * The xHC's registers at TI's resets (above), their access types as
 * sheet 245 gives them, and an HCRST taking them back to their resets:
 * R/W masks (DNCTRL FFFFh, CRCR_LO FFFFFFC1h with the pointer and RCS
 * reading 0 and CRCR_HI reading 0, DCBAAP_LO FFFFFFC0h, CONFIG FFh,
 * IMOD all, ERSTSZ FFFFh, ERSTBA_LO FFFFFFC0h, ERDP_LO FFFFFFF7h, IMAN
 * IE), PORTSC's stored bits (PIC, WCE, WDE, WOE), and the read-only and
 * reserved registers keeping their value on a write. PORTPMSC1USB2/USB3
 * and PORT1HLPMC read 0 and take no write (QEMU's xHCI; a limit).
 */
static void test_xhci_regs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t ro[] = {
        0x10000, 0x10004, 0x10014, 0x10018, 0x10020, 0x10088, 0x1008c,
        0x100a0, 0x100bc, 0x100c0, 0x10488, 0x10498, 0x1049c, 0x12000,
        0x12004, 0x1202c,
    };

    check_xhci_resets(qts, 0x00000801);
    linux_host_on(qts);
    check_xhci_resets(qts, USBSTS_HCH);

    qtest_writel(qts, USB0 + 0x10094, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USB0 + 0x10094), ==, 0x0000ffff);
    qtest_writel(qts, CRCR_LO, 0xffffffc1);
    qtest_writel(qts, CRCR_HI, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, CRCR_LO), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CRCR_HI), ==, 0);
    qtest_writel(qts, DCBAAP_LO, 0xffffffff);
    qtest_writel(qts, DCBAAP_HI, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, DCBAAP_LO), ==, 0xffffffc0);
    g_assert_cmphex(qtest_readl(qts, DCBAAP_HI), ==, 0xffffffff);
    qtest_writel(qts, CONFIG, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, CONFIG), ==, 0xff);
    for (int n = 0; n < 8; n++) {
        uint64_t ir = XHCI_RT + 0x20 + 0x20 * n;

        qtest_writel(qts, ir + 0x00, 0x3);         /* IE; IP RW1C */
        qtest_writel(qts, ir + 0x04, 0xffffffff);
        /* the table's base first: ERSTSZ 0 leaves the ring disabled */
        qtest_writel(qts, ir + 0x10, 0xffffffff);
        qtest_writel(qts, ir + 0x14, 0xffffffff);
        qtest_writel(qts, ir + 0x08, 0xffffffff);
        qtest_writel(qts, ir + 0x18, 0xfffffff7);
        qtest_writel(qts, ir + 0x1c, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, ir + 0x00), ==, 0x2);
        g_assert_cmphex(qtest_readl(qts, ir + 0x04), ==, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, ir + 0x08), ==, 0x0000ffff);
        g_assert_cmphex(qtest_readl(qts, ir + 0x10), ==, 0xffffffc0);
        g_assert_cmphex(qtest_readl(qts, ir + 0x14), ==, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, ir + 0x18), ==, 0xfffffff7);
        g_assert_cmphex(qtest_readl(qts, ir + 0x1c), ==, 0xffffffff);
    }
    /* PORTSC: PIC, WCE, WDE, WOE stored, PP kept, nothing to clear */
    qtest_writel(qts, PORTSC1, 0x0e00c200);
    qtest_writel(qts, PORTSC2, 0x0e00c200);
    g_assert_cmphex(qtest_readl(qts, PORTSC1), ==, 0x0e00c2a0);
    g_assert_cmphex(qtest_readl(qts, PORTSC2), ==, 0x0e00c2a0);
    for (uint32_t off = 0x10484; off <= 0x10494; off += 0x10) {
        qtest_writel(qts, USB0 + off, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, USB0 + off), ==, 0);
    }
    qtest_writel(qts, USB0 + 0x1048c, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USB0 + 0x1048c), ==, 0);
    for (size_t i = 0; i < ARRAY_SIZE(ro); i++) {
        uint32_t v = qtest_readl(qts, USB0 + ro[i]);

        qtest_writel(qts, USB0 + ro[i], ~v);
        g_assert_cmphex(qtest_readl(qts, USB0 + ro[i]), ==, v);
    }
    /* doorbells while halted: no effect, read 0 */
    qtest_writel(qts, XHCI_DB(0), 0);
    qtest_writel(qts, XHCI_DB(1), 1);
    g_assert_cmphex(qtest_readl(qts, XHCI_DB(1)), ==, 0);

    /* HCRST: all back to TI's resets, CNR stays 0 */
    qtest_writel(qts, USBCMD, 0x2);
    check_xhci_resets(qts, USBSTS_HCH);
    qtest_quit(qts);
}

/* TRB types and bits (xHCI 1.x 6.4) */
#define TRB_C               (1u << 0)
#define TRB_IOC             (1u << 5)
#define TRB_IDT             (1u << 6)
#define TRB_TYPE(t)         ((uint32_t)(t) << 10)
#define TRB_TYPE_OF(c)      (((c) >> 10) & 0x3f)
#define TRB_SETUP           2
#define TRB_DATA            3
#define TRB_STATUS          4
#define TRB_ENABLE_SLOT     9
#define TRB_ADDRESS_DEVICE  11
#define TRB_EV_TRANSFER     32
#define TRB_EV_CMD_DONE     33
#define TRB_EV_PORT         34
#define CC_SUCCESS          1

static void put_trb(QTestState *qts, uint64_t a, uint64_t param,
                    uint32_t status, uint32_t control)
{
    qtest_writel(qts, a, (uint32_t)param);
    qtest_writel(qts, a + 4, param >> 32);
    qtest_writel(qts, a + 8, status);
    qtest_writel(qts, a + 12, control | TRB_C);
}

/* the event at index i of the ring: posted (cycle 1), of the given type */
static void get_event(QTestState *qts, uint64_t ring, int i, int type,
                      uint32_t ev[4])
{
    for (int k = 0; k < 4; k++) {
        ev[k] = qtest_readl(qts, ring + 16 * i + 4 * k);
    }
    g_assert_cmphex(ev[3] & TRB_C, ==, TRB_C);
    g_assert_cmpint(TRB_TYPE_OF(ev[3]), ==, type);
}

/*
 * Enumeration as a host driver does it, on rings in DDR reached by the
 * xHC's DMA through the SoC's address space: the high-speed usb-kbd on
 * port 1 reset and enabled, an Enable Slot and an Address Device command
 * (its root hub port 1 in the slot context, EP0 a control endpoint) rung
 * at doorbell 0, then a GET_DESCRIPTOR(DEVICE) control transfer rung at
 * the slot's doorbell (TI's DBOFF 3000h). Each command's completion event
 * reports success, the output device context holds the slot Addressed
 * with its address and EP0 Running, and the 18-byte device descriptor
 * (QEMU's usb-kbd: vendor 0627h) arrives in DDR with a successful
 * transfer event on the Status TRB.
 */
static void test_xhci_enumerate(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS USB_KBD);
    uint64_t erst = DDR + 0x100000, ring = DDR + 0x101000;
    uint64_t dcbaa = DDR + 0x102000, cmd = DDR + 0x103000;
    uint64_t ictx = DDR + 0x104000, octx = DDR + 0x105000;
    uint64_t ep0 = DDR + 0x106000, buf = DDR + 0x107000;
    uint32_t ev[4], slot;

    linux_host_on(qts);
    qtest_writel(qts, CONFIG, 64);                 /* MaxSlotsEn */
    qtest_writel(qts, DCBAAP_LO, (uint32_t)dcbaa);
    qtest_writel(qts, DCBAAP_HI, dcbaa >> 32);
    qtest_writel(qts, CRCR_LO, (uint32_t)cmd | 1); /* RCS 1 */
    qtest_writel(qts, CRCR_HI, cmd >> 32);
    qtest_writel(qts, erst, (uint32_t)ring);
    qtest_writel(qts, erst + 4, ring >> 32);
    qtest_writel(qts, erst + 8, 16);
    qtest_writel(qts, erst + 12, 0);
    qtest_writel(qts, ERSTSZ0, 1);
    qtest_writel(qts, ERDP0_HI, ring >> 32);
    qtest_writel(qts, ERDP0_LO, (uint32_t)ring);
    qtest_writel(qts, ERSTBA0_LO, (uint32_t)erst);
    qtest_writel(qts, ERSTBA0_HI, erst >> 32);
    qtest_writel(qts, USBCMD, 0x1);                /* R/S */

    /* port 1: high speed (PORTSC speed 3), reset -> enabled, U0 */
    g_assert_cmphex((qtest_readl(qts, PORTSC1) >> 10) & 0xf, ==, 3);
    qtest_writel(qts, PORTSC1, (qtest_readl(qts, PORTSC1) & 0x0e00c3e0) |
                 0x10);
    g_assert_cmphex(qtest_readl(qts, PORTSC1) & 0x1e3, ==, 0x003);
    get_event(qts, ring, 0, TRB_EV_PORT, ev);
    g_assert_cmphex(ev[0] >> 24, ==, 1);

    /* Enable Slot */
    put_trb(qts, cmd, 0, 0, TRB_TYPE(TRB_ENABLE_SLOT));
    qtest_writel(qts, XHCI_DB(0), 0);
    get_event(qts, ring, 1, TRB_EV_CMD_DONE, ev);
    g_assert_cmphex(ev[0], ==, (uint32_t)cmd);
    g_assert_cmphex(ev[2] >> 24, ==, CC_SUCCESS);
    slot = ev[3] >> 24;
    g_assert_cmpint(slot, >=, 1);
    g_assert_cmpint(slot, <=, 64);

    /* Address Device: input control A0|A1, slot and EP0 contexts */
    qtest_writel(qts, dcbaa + 8 * slot, (uint32_t)octx);
    qtest_writel(qts, dcbaa + 8 * slot + 4, octx >> 32);
    qtest_writel(qts, ictx + 0x00, 0);
    qtest_writel(qts, ictx + 0x04, 0x3);
    qtest_writel(qts, ictx + 0x20, (1u << 27) | (3u << 20)); /* 1 entry, HS */
    qtest_writel(qts, ictx + 0x24, 1u << 16);                /* port 1 */
    qtest_writel(qts, ictx + 0x44, (64u << 16) | (4u << 3) | (3u << 1));
    qtest_writel(qts, ictx + 0x48, (uint32_t)ep0 | 1);       /* DCS 1 */
    qtest_writel(qts, ictx + 0x4c, ep0 >> 32);
    qtest_writel(qts, ictx + 0x50, 8);
    put_trb(qts, cmd + 16, ictx, 0,
            (slot << 24) | TRB_TYPE(TRB_ADDRESS_DEVICE));
    qtest_writel(qts, XHCI_DB(0), 0);
    get_event(qts, ring, 2, TRB_EV_CMD_DONE, ev);
    g_assert_cmphex(ev[0], ==, (uint32_t)(cmd + 16));
    g_assert_cmphex(ev[2] >> 24, ==, CC_SUCCESS);
    g_assert_cmpint(ev[3] >> 24, ==, slot);
    /* slot state Addressed (2), USB device address; EP0 state Running */
    g_assert_cmphex(qtest_readl(qts, octx + 0x0c) >> 27, ==, 2);
    g_assert_cmphex(qtest_readl(qts, octx + 0x0c) & 0xff, ==, slot);
    g_assert_cmphex(qtest_readl(qts, octx + 0x20) & 0x7, ==, 1);

    /* GET_DESCRIPTOR(DEVICE, 18): Setup (IN data), Data IN, Status OUT */
    put_trb(qts, ep0, 0x0012000001000680ULL, 8,
            (3u << 16) | TRB_IDT | TRB_TYPE(TRB_SETUP));
    put_trb(qts, ep0 + 16, buf, 18, (1u << 16) | TRB_TYPE(TRB_DATA));
    put_trb(qts, ep0 + 32, 0, 0, TRB_IOC | TRB_TYPE(TRB_STATUS));
    qtest_writel(qts, XHCI_DB(slot), 1);           /* EP0, DCI 1 */
    get_event(qts, ring, 3, TRB_EV_TRANSFER, ev);
    g_assert_cmphex(ev[0], ==, (uint32_t)(ep0 + 32));
    g_assert_cmphex(ev[2] >> 24, ==, CC_SUCCESS);
    g_assert_cmpint(ev[3] >> 24, ==, slot);
    g_assert_cmpint((ev[3] >> 16) & 0x1f, ==, 1);
    /* bLength 18, bDescriptorType DEVICE, idVendor 0627h */
    g_assert_cmphex(qtest_readl(qts, buf) & 0xffff, ==, 0x0112);
    g_assert_cmphex(qtest_readl(qts, buf + 8) & 0xffff, ==, 0x0627);
    qtest_quit(qts);
}

/*
 * The controller's resets reach the whole xHC: PWRUP_RST_N 1 -> 0 and
 * OTGCMD HOST_POWER_OFF ("Power Down CDNSXHCI") put its operational
 * registers back to their reset (DCBAAP, CRCR, USBCMD 0) and CNR to 1
 * until host mode is on again; an HCRST resets them and keeps CNR 0.
 */
static void test_xhci_resets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    linux_host_on(qts);
    qtest_writel(qts, DCBAAP_LO, 0x80200000);
    g_assert_cmphex(qtest_readl(qts, DCBAAP_LO), ==, 0x80200000);
    qtest_writel(qts, USBCMD, 0x2);                /* HCRST */
    g_assert_cmphex(qtest_readl(qts, DCBAAP_LO), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);

    qtest_writel(qts, DCBAAP_LO, 0x80200000);
    qtest_writel(qts, USBCMD, 0x1);
    qtest_writel(qts, OTGCMD, 0x1200);             /* HOST_BUS_DROP, OFF */
    g_assert_cmphex(qtest_readl(qts, DCBAAP_LO), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBCMD), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, 0x00000801);

    qtest_writel(qts, OTGCMD, OTGCMD_HOST_BUS_REQ);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);
    qtest_writel(qts, DCBAAP_LO, 0x80200000);
    qtest_writel(qts, USBSS0_W1, 0x00010200);      /* PWRUP_RST_N 0 */
    g_assert_cmphex(qtest_readl(qts, DCBAAP_LO), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, 0x00000801);
    qtest_quit(qts);
}

/*
 * USBSS_CMN beyond PID and W1 (sheet 245 resets and access): STATIC_CONFIG
 * and DEBUG_CTRL store their R/W bits, DEBUG_INFO and DEBUG_LINK_STATE
 * read 0; PHY_TEST's BIST runs when BIST_ON goes 1 with BIST_MODE_EN
 * (with error injection it reports an error); DEVICE_CTRL DEV_WAKEUP
 * holds irq_intr[7], USB0_IRQ_OUT_7 (GIC SPI 103), high. Their Reset
 * Source is the LPSC's (sync_preset_n), not PWRUP_RST_N.
 */
static void test_cmn_regs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_in(qts, GIC_PATH);
    g_assert_cmphex(qtest_readl(qts, USBSS0_STATIC_CONFIG), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEBUG_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEBUG_INFO), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEBUG_LINK_STATE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEVICE_CTRL), ==, 0);
    qtest_writel(qts, USBSS0_STATIC_CONFIG, 0xffffffff);
    qtest_writel(qts, USBSS0_DEBUG_CTRL, 0xffffffff);
    qtest_writel(qts, USBSS0_DEBUG_INFO, 0xffffffff);
    qtest_writel(qts, USBSS0_DEBUG_LINK_STATE, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USBSS0_STATIC_CONFIG), ==, 0x1ff);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEBUG_CTRL), ==, 0x1f);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEBUG_INFO), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEBUG_LINK_STATE), ==, 0);

    /* BIST_MODE and BIST_MODE_EN, then BIST_ON: complete, no error */
    qtest_writel(qts, USBSS0_PHY_TEST, 0x00020020);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0x00020020);
    qtest_writel(qts, USBSS0_PHY_TEST, 0x00020060);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0x000200e0);
    /* with error injection (BIST_MODE_SEL bit 2): an error, count 1 */
    qtest_writel(qts, USBSS0_PHY_TEST, 0x00020028);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0x000200a8);
    qtest_writel(qts, USBSS0_PHY_TEST, 0x00020068);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0x000203e8);
    /* no BIST without BIST_MODE_EN: the last results stay */
    qtest_writel(qts, USBSS0_PHY_TEST, 0);
    qtest_writel(qts, USBSS0_PHY_TEST, 0x40);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0x3c0);

    /* DEV_WAKEUP: irq_intr[7] */
    g_assert_false(qtest_get_irq(qts, USB0_IRQ7_SPI));
    qtest_writel(qts, USBSS0_DEVICE_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEVICE_CTRL), ==, 1);
    g_assert_true(qtest_get_irq(qts, USB0_IRQ7_SPI));
    qtest_writel(qts, USBSS0_DEVICE_CTRL, 0);
    g_assert_false(qtest_get_irq(qts, USB0_IRQ7_SPI));

    /* PWRUP_RST_N 1 -> 0 keeps them, the system reset does not */
    qtest_writel(qts, USBSS0_W1, 0x00010001);
    qtest_writel(qts, USBSS0_W1, 0x00010000);
    g_assert_cmphex(qtest_readl(qts, USBSS0_STATIC_CONFIG), ==, 0x1ff);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0x3c0);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, USBSS0_STATIC_CONFIG), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, USBSS0_PHY_TEST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USBSS0_DEBUG_CTRL), ==, 0);
    qtest_quit(qts);
}

/*
 * The OTG and ASF blocks' registers (sheet 245 ..._USBDRD_REGISTER_BLOCK_*,
 * ..._ASF_REGISTER_BLOCK_*): TI's reset, what reads back after writing all
 * ones (R/W bits stored, R and W bits and the reserved words not, R/W1TC
 * bits cleared), the holes between them reading 0; the controller's reset
 * (PWRUP_RST_N 1 -> 0) brings TI's values back. Not written here:
 * OVERRIDE, ASF_INT_TEST (their effects are tested below), SUSP_CTRL.
 */
static const struct {
    uint32_t off, reset, ones;
} otg_asf_regs[] = {
    { 0x000, 0x0004024e, 0x0004024e },  /* CDNS_DID */
    { 0x004, 0x00000200, 0x00000200 },  /* CDNS_RID */
    { 0x008, 0x1102002b, 0x1102002b },  /* OTGCAPABILITY */
    { 0x00c, 0, 0 }, { 0x01c, 0, 0 },   /* holes */
    { 0x020, 0x00000000, 0xffffffff },  /* OTGIEN */
    { 0x024, 0x00000000, 0x00000000 },  /* OTGIVECT, R/W1TC */
    { 0x028, 0x00200000, 0xffff0000 },  /* CLK_FREQ */
    { 0x02c, 0x00000000, 0x00000000 },  /* OTGTMR, W */
    { 0x030, 0, 0 }, { 0x03c, 0, 0 },   /* holes */
    { 0x040, 0x00000000, 0x00000001 },  /* OTGSIMULATE */
    { 0x04c, 0x00000e00, 0x01001f0f },  /* PHYRST_CFG */
    { 0x050, 0x00000000, 0x00000000 },  /* OTGANASTS, R */
    { 0x054, 0x00000000, 0x00000000 },  /* ADP_RAMP_TIME, R */
    { 0x058, 0x00000000, 0x001f3fff },  /* OTGCTRL1 */
    { 0x05c, 0x0420c8af, 0xffffffff },  /* OTGCTRL2 */
    { 0x060, 0x800a000a, 0x83ff03ff },  /* VBUSVALID_DBNC_CFG */
    { 0x064, 0x800a0100, 0x83ff03ff },  /* SESSVALID_DBNC_CFG */
    { 0x068, 0x800a000a, 0x83ff03ff },  /* IDDIG_DBNC_CFG */
    { 0x06c, 0, 0 }, { 0x088, 0, 0 },   /* holes */
    { 0x08c, 0xffffffff, 0xffffffff },  /* DB_ASF_MEM_MASK */
    { 0x090, 0, 0 }, { 0x0fc, 0, 0 },   /* holes */
    { 0x100, 0x00000000, 0x00000000 },  /* ASF_INT_STATUS, R/W1TC */
    { 0x104, 0x00000000, 0x00000000 },  /* ASF_INT_RAW_STATUS, R/W1TC */
    { 0x108, 0x00000013, 0x00000013 },  /* ASF_INT_MASK */
    { 0x110, 0x00000013, 0x00000013 },  /* ASF_FATAL_NONFATAL_SELECT */
    { 0x114, 0, 0 }, { 0x118, 0, 0 }, { 0x11c, 0, 0 },  /* RSVD_6-8_ASF */
    { 0x120, 0x00000000, 0x00000000 },  /* ASF_SRAM_CORR_FAULT_STATUS, R */
    { 0x124, 0x00000000, 0x00000000 },  /* ASF_SRAM_UNCORR_FAULT_STATUS, R */
    { 0x128, 0x00000000, 0x00000000 },  /* ASF_SRAM_FAULT_STATS */
    { 0x12c, 0, 0 },                    /* RSVD_12_ASF */
    { 0x130, 0x00000000, 0x8000ffff },  /* ASF_TRANS_TO_CTRL */
    { 0x134, 0xffffffff, 0xffffffff },  /* ASF_TRANS_TO_FAULT_MASK */
    { 0x138, 0x00000000, 0x00000000 },  /* ASF_TRANS_TO_FAULT_STATUS */
    { 0x13c, 0, 0 }, { 0x140, 0, 0 }, { 0x144, 0, 0 },  /* RSVD_16-18_ASF */
};

static void check_otg_asf_resets(QTestState *qts)
{
    for (int i = 0; i < ARRAY_SIZE(otg_asf_regs); i++) {
        g_assert_cmphex(qtest_readl(qts, USB0 + otg_asf_regs[i].off), ==,
                        otg_asf_regs[i].reset);
    }
    g_assert_cmphex(qtest_readl(qts, OVERRIDE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SUSP_CTRL), ==, 0x00080310);
}

static void test_otg_regs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_otg_asf_resets(qts);
    /* SUSP_CTRL takes writes while the controller is in power-up reset */
    qtest_writel(qts, SUSP_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SUSP_CTRL), ==, 0x000fffff);
    linux_host_on(qts);
    g_assert_cmphex(qtest_readl(qts, SUSP_CTRL), ==, 0x000fffff);
    /* and not once it is out of reset */
    qtest_writel(qts, SUSP_CTRL, 0x00080310);
    g_assert_cmphex(qtest_readl(qts, SUSP_CTRL), ==, 0x000fffff);

    for (int i = 0; i < ARRAY_SIZE(otg_asf_regs); i++) {
        qtest_writel(qts, USB0 + otg_asf_regs[i].off, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, USB0 + otg_asf_regs[i].off), ==,
                        otg_asf_regs[i].ones);
    }
    /* the controller's reset (PWRUP_RST_N 1 -> 0) */
    qtest_writel(qts, USBSS0_W1, 0x00010200);
    check_otg_asf_resets(qts);
    qtest_quit(qts);
}

/*
 * OTGSTS ID_VALUE / VBUS_VALID / SESSION_VALID from OVERRIDE's IDDIG and
 * SESS_VLD overrides, the change events they latch in OTGIVECT (R/W1TC),
 * OTGIRQ (GIC SPI 120) while OTGIVECT & OTGIEN, the overcurrent event from
 * OVERRIDE (active low, DRIVE_VBUS_SFR auto-cleared) and from USB3P0SS_W1
 * OVERCURRENT_N (TRM 12.2.4.3.3), and the controller's reset.
 */
static void test_otg_events(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_in(qts, GIC_PATH);
    linux_host_on(qts);
    g_assert_cmphex(qtest_readl(qts, OTGSTS) & 7, ==, 0);
    qtest_writel(qts, OTGIEN, 0xffffffff);
    g_assert_false(qtest_get_irq(qts, USB0_OTGIRQ_SPI));

    /* iddig overridden to 1 (IDDIG_SEL, IDDIG_SFR; IDPULLUP): ID_CHANGE */
    qtest_writel(qts, OVERRIDE, 0x00000301);
    g_assert_cmphex(qtest_readl(qts, OTGSTS) & 7, ==, 1);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0x1);
    g_assert_true(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    qtest_writel(qts, OTGIVECT, 0x1);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    g_assert_false(qtest_get_irq(qts, USB0_OTGIRQ_SPI));

    /* vbusvalid / sessvalid overridden to 1, then 0: rise, then fall */
    qtest_writel(qts, OVERRIDE, 0x00000f01);
    g_assert_cmphex(qtest_readl(qts, OTGSTS) & 7, ==, 7);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0x14);
    qtest_writel(qts, OVERRIDE, 0x00000701);
    g_assert_cmphex(qtest_readl(qts, OTGSTS) & 7, ==, 1);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0x3c);
    /* OTGIEN gates the line, not OTGIVECT */
    qtest_writel(qts, OTGIEN, 0x00000001);
    g_assert_false(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    qtest_writel(qts, OTGIEN, 0x00000004);
    g_assert_true(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    qtest_writel(qts, OTGIVECT, 0xffffffff);
    g_assert_false(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    qtest_writel(qts, OTGIEN, 0xffffffff);

    /* overcurrent from OVERRIDE: OVERCURRENT_SEL with SFR 1 is none */
    qtest_writel(qts, OVERRIDE, 0x00003060);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0x1);   /* ID back 0 */
    qtest_writel(qts, OTGIVECT, 0xffffffff);
    qtest_writel(qts, OVERRIDE, 0x00001060);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 1u << 13);
    g_assert_cmphex(qtest_readl(qts, OVERRIDE), ==, 0x00001020);
    qtest_writel(qts, OTGIVECT, 0xffffffff);
    /* its end raises nothing */
    qtest_writel(qts, OVERRIDE, 0);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);

    /* USB3P0SS_W1: OVERCURRENT_SEL, then OVERCURRENT_N 0 */
    qtest_writel(qts, USBSS0_W1, 0x00010301);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    qtest_writel(qts, USBSS0_W1, 0x00000301);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 1u << 13);
    g_assert_true(qtest_get_irq(qts, USB0_OTGIRQ_SPI));

    /* the controller's reset: OTGIVECT, OTGIEN, OVERRIDE 0, line low */
    qtest_writel(qts, USBSS0_W1, 0x00010200);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, OTGIEN), ==, 0);
    g_assert_false(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    qtest_quit(qts);
}

/*
 * OTGTMR: TIMER_WRITE latches value and units, TIMER_START counts once to
 * OTGIVECT.TIMER_TMOUT_INT (OTGIRQ with OTGIEN), ITC_EN keeps it out of
 * OTGIVECT, TIMER_STOP stops it (and wins over a START in the same write);
 * ignored in power-up reset, stopped by the controller's reset.
 */
static void test_otg_timer(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_in(qts, GIC_PATH);
    qtest_writel(qts, OTGTMR, 0x000c0001);      /* in reset: ignored */
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);

    linux_host_on(qts);
    qtest_writel(qts, OTGIEN, 1u << 18);
    /* WRITE and START, 1 ms units, 5: not after 4 ms, after 5 */
    qtest_writel(qts, OTGTMR, 0x000d0005);
    g_assert_cmphex(qtest_readl(qts, OTGTMR), ==, 0);
    qtest_clock_step(qts, 4000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    g_assert_false(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 1u << 18);
    g_assert_true(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    qtest_writel(qts, OTGIVECT, 1u << 18);
    g_assert_false(qtest_get_irq(qts, USB0_OTGIRQ_SPI));
    /* once */
    qtest_clock_step(qts, 10000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    /* START alone: the latched 5 ms again */
    qtest_writel(qts, OTGTMR, 0x00080000);
    qtest_clock_step(qts, 5000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 1u << 18);
    qtest_writel(qts, OTGIVECT, 1u << 18);
    /* 100 us units, 3 */
    qtest_writel(qts, OTGTMR, 0x000c0003);
    qtest_clock_step(qts, 299000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 1u << 18);
    qtest_writel(qts, OTGIVECT, 1u << 18);
    /* ITC_EN: the timeout is not requested in OTGIVECT */
    qtest_writel(qts, OTGTMR, 0x800d0001);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    /* STOP; STOP with START */
    qtest_writel(qts, OTGTMR, 0x000d0002);
    qtest_clock_step(qts, 1000000);
    qtest_writel(qts, OTGTMR, 0x00100000);
    qtest_clock_step(qts, 5000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    qtest_writel(qts, OTGTMR, 0x001d0001);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    /* the controller's reset stops a running timer */
    qtest_writel(qts, OTGTMR, 0x000d0001);
    qtest_writel(qts, USBSS0_W1, 0x00010200);
    qtest_writel(qts, USBSS0_W1, 0x00010201);
    qtest_writel(qts, OTGIEN, 1u << 18);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qtest_readl(qts, OTGIVECT), ==, 0);
    qtest_quit(qts);
}

/*
 * The ASF block: INT_TEST raises events in INT_RAW_STATUS, and in
 * INT_STATUS as INT_MASK lets them (all masked at reset); a write to
 * either clears both; FATAL_NONFATAL_SELECT sends a pending event to
 * ASF_INT_FATAL (ESM0 event 125, its reset) or ASF_INT_NONFATAL (124).
 */
static void test_asf(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    linux_host_on(qts);
    qtest_writel(qts, ASF_INT_TEST, 0x13);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_TEST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_RAW), ==, 0x13);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_STATUS), ==, 0);
    g_assert_false(esm_raw(qts, ESM_USB0_ASF_NONFATAL));
    g_assert_false(esm_raw(qts, ESM_USB0_ASF_FATAL));
    qtest_writel(qts, ASF_INT_RAW, 0x13);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_RAW), ==, 0);

    /* unmasked, fatal: ESM0 event 125 */
    qtest_writel(qts, ASF_INT_MASK, 0);
    qtest_writel(qts, ASF_INT_TEST, 0x1);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_STATUS), ==, 0x1);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_RAW), ==, 0x1);
    g_assert_true(esm_raw(qts, ESM_USB0_ASF_FATAL));
    g_assert_false(esm_raw(qts, ESM_USB0_ASF_NONFATAL));
    qtest_writel(qts, ASF_INT_STATUS, 0x1);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_RAW), ==, 0);

    /* non-fatal: ESM0 event 124 */
    qtest_writel(qts, ASF_FATAL_SEL, 0);
    qtest_writel(qts, ASF_INT_TEST, 0x10);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_STATUS), ==, 0x10);
    g_assert_true(esm_raw(qts, ESM_USB0_ASF_NONFATAL));
    /* no transaction ever times out; the status is R/W1TC */
    qtest_writel(qts, ASF_TO_STATUS, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, ASF_TO_STATUS), ==, 0);

    qtest_writel(qts, USBSS0_W1, 0x00010200);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_MASK), ==, 0x13);
    g_assert_cmphex(qtest_readl(qts, ASF_FATAL_SEL), ==, 0x13);
    qtest_quit(qts);
}

/*
 * RAMS_INJ_CFG (sheet 245 USB_RAMS_INJ_CFG_*): PID, INFO (30 targets) read
 * only; BIT1/BIT2 16 bits; TRGT up to the target count; ONEBIT / TWOBIT
 * inject into the target TRGT selects, CTRL.DONE and STATUS.ARMED for that
 * target; the error reported to the ASF as an SRAM correctable /
 * uncorrectable fault of that memory, if DB_ASF_MEM_MASK enables it and
 * the controller is out of reset; SFT_RST's key.
 */
static void test_rams_inj(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, INJ), ==, 0x60000001);
    g_assert_cmphex(qtest_readl(qts, INJ + 4), ==, 0x1e);
    g_assert_cmphex(qtest_readl(qts, INJ_SFT_RST), ==, 0);
    for (uint64_t a = INJ_BIT1; a <= INJ_STATUS; a += 4) {
        g_assert_cmphex(qtest_readl(qts, a), ==, 0);
    }
    qtest_writel(qts, INJ, 0);
    qtest_writel(qts, INJ + 4, 0);
    g_assert_cmphex(qtest_readl(qts, INJ), ==, 0x60000001);
    g_assert_cmphex(qtest_readl(qts, INJ + 4), ==, 0x1e);
    qtest_writel(qts, INJ_BIT1, 0xffffffff);
    qtest_writel(qts, INJ_BIT2, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, INJ_BIT1), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, INJ_BIT2), ==, 0xffff);
    qtest_writel(qts, INJ_TRGT, 0x1e);
    g_assert_cmphex(qtest_readl(qts, INJ_TRGT), ==, 0x1e);
    qtest_writel(qts, INJ_TRGT, 0x1f);
    g_assert_cmphex(qtest_readl(qts, INJ_TRGT), ==, 0x1e);
    qtest_writel(qts, INJ_TRGT, 5);

    /* the controller in power-up reset: the injection completes, no report */
    qtest_writel(qts, INJ_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, INJ_CTRL), ==, 0x505);
    g_assert_cmphex(qtest_readl(qts, INJ_STATUS), ==, 0x4);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_STATS), ==, 0);
    qtest_writel(qts, INJ_CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, INJ_CTRL), ==, 0x500);
    g_assert_cmphex(qtest_readl(qts, INJ_STATUS), ==, 0);

    linux_host_on(qts);
    qtest_writel(qts, ASF_INT_MASK, 0x10);      /* SRAM errors unmasked */
    qtest_writel(qts, ASF_FATAL_SEL, 0);
    /* a 1-bit error into memory 5: correctable, ESM0 event 124 */
    qtest_writel(qts, INJ_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_CORR), ==, 0x05000000);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_STATS), ==, 0x00000001);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_RAW), ==, 0x1);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_STATUS), ==, 0x1);
    g_assert_true(esm_raw(qts, ESM_USB0_ASF_NONFATAL));
    /* DONE and ARMED are the selected target's */
    qtest_writel(qts, INJ_TRGT, 6);
    g_assert_cmphex(qtest_readl(qts, INJ_CTRL), ==, 0x601);
    g_assert_cmphex(qtest_readl(qts, INJ_STATUS), ==, 0);
    qtest_writel(qts, INJ_TRGT, 5);
    g_assert_cmphex(qtest_readl(qts, INJ_CTRL), ==, 0x505);
    /* ONEBIT kept 1: no new injection */
    qtest_writel(qts, INJ_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_STATS), ==, 0x00000001);
    /* a 2-bit error into memory 7: uncorrectable */
    qtest_writel(qts, INJ_CTRL, 0);
    qtest_writel(qts, INJ_TRGT, 7);
    qtest_writel(qts, INJ_CTRL, 2);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_UNCORR), ==, 0x07000000);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_CORR), ==, 0x05000000);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_STATS), ==, 0x00010001);
    g_assert_cmphex(qtest_readl(qts, ASF_INT_RAW), ==, 0x3);
    /* memory 8's check disabled in DB_ASF_MEM_MASK: nothing reported */
    qtest_writel(qts, INJ_CTRL, 0);
    qtest_writel(qts, INJ_TRGT, 8);
    qtest_writel(qts, DB_ASF_MEM_MASK, ~(1u << 8));
    qtest_writel(qts, INJ_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, INJ_CTRL), ==, 0x805);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_STATS), ==, 0x00010001);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_CORR), ==, 0x05000000);
    /* any write clears the statistics */
    qtest_writel(qts, ASF_SRAM_STATS, 0);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_STATS), ==, 0);
    /* SFT_RST: the key 1010b resets the block, other values nothing */
    qtest_writel(qts, INJ_SFT_RST, 0x5);
    g_assert_cmphex(qtest_readl(qts, INJ_TRGT), ==, 8);
    qtest_writel(qts, INJ_SFT_RST, 0xa);
    g_assert_cmphex(qtest_readl(qts, INJ_SFT_RST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INJ_TRGT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INJ_BIT1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INJ_CTRL), ==, 0);
    /* the controller's reset clears the ASF's fault records */
    qtest_writel(qts, USBSS0_W1, 0x00010200);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_CORR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ASF_SRAM_UNCORR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DB_ASF_MEM_MASK), ==, 0xffffffff);
    qtest_quit(qts);
}

/*
 * The xHC's Supported Protocol capabilities with their PSI dwords (sheet
 * 245 resets, read only): the high-speed usb-kbd on port 1 reports in
 * PORTSC the PSIV of the USB2 capability's 480 Mb/s dword. USB Legacy
 * Support: the OS and BIOS semaphores, SMI on OS Ownership Change set by
 * a change of the OS one (R/W1TC), the SMI enables; an HCRST keeps them,
 * the controller's reset does not.
 */
static void test_xecp(void)
{
    static const uint32_t supp[] = {
        0x02000802, 0x20425355, 0x30190101, 0x00000000,
        0x000c0021, 0x05dc0012, 0x01e00023, 0x00000000,
        0x03000802, 0x20425355, 0x10000102, 0x00000000,
        0x00050134,
    };
    QTestState *qts = qtest_init(MACHINE_ARGS USB_KBD);
    uint32_t speed;
    int psic, hs = 0;

    for (int i = 0; i < ARRAY_SIZE(supp); i++) {
        g_assert_cmphex(qtest_readl(qts, XECP_SUPP_USB2 + 4 * i), ==, supp[i]);
        qtest_writel(qts, XECP_SUPP_USB2 + 4 * i, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, XECP_SUPP_USB2 + 4 * i), ==, supp[i]);
    }
    g_assert_cmphex(qtest_readl(qts, XECP_SUPP_USB3 + 8) & 0xffff, ==, 0x0102);

    linux_host_on(qts);
    speed = (qtest_readl(qts, PORTSC1) >> 10) & 0xf;
    psic = qtest_readl(qts, XECP_SUPP_USB2 + 8) >> 28;
    for (int i = 0; i < psic; i++) {
        uint32_t psi = qtest_readl(qts, XECP_SUPP_USB2 + 0x10 + 4 * i);

        if ((psi & 0xf) == speed) {
            g_assert_cmphex(psi >> 16, ==, 480);        /* PSIM */
            g_assert_cmphex((psi >> 4) & 3, ==, 2);     /* PSIE: Mb/s */
            hs++;
        }
    }
    g_assert_cmpint(hs, ==, 1);

    g_assert_cmphex(qtest_readl(qts, USBLEGSUP), ==, 1);
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 0);
    qtest_writel(qts, USBLEGSUP, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USBLEGSUP), ==, 0x01010001);
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 1u << 29);
    qtest_writel(qts, USBLEGCTLSTS, 1u << 29);
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 0);
    qtest_writel(qts, USBLEGSUP, 0x01000000);   /* OS semaphore kept 1 */
    g_assert_cmphex(qtest_readl(qts, USBLEGSUP), ==, 0x01000001);
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 0);
    qtest_writel(qts, USBLEGCTLSTS, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 0x0000e011);
    qtest_writel(qts, USBCMD, 0x2);             /* HCRST */
    g_assert_cmphex(qtest_readl(qts, USBLEGSUP), ==, 0x01000001);
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 0x0000e011);
    qtest_writel(qts, USBSS0_W1, 0x00010200);
    g_assert_cmphex(qtest_readl(qts, USBLEGSUP), ==, 1);
    g_assert_cmphex(qtest_readl(qts, USBLEGCTLSTS), ==, 0);
    qtest_quit(qts);
}

/*
 * USB0 off and on again through its LPSC (MAIN PSC0 LPSC_USB_0 = 20 in
 * PD 0, TRM 5.2.2 Table 5-11): SwRstDisable gives the module reset
 * (rst_mod_g_rst_n, 5.3.2), which per TRM 12.2.4.3.2 also asserts
 * pwrup_rst_n: USBSS_CMN, the controller's registers and the xHC are back
 * at their reset, and TI's Linux sequence brings host mode back.
 */
#define MAIN_PSC            0x00400000ULL
#define PSC_PTCMD           (MAIN_PSC + 0x120)
#define PSC_MDSTAT(n)       (MAIN_PSC + 0x800 + 4 * (n))
#define PSC_MDCTL(n)        (MAIN_PSC + 0xa00 + 4 * (n))
#define USB0_LPSC           20
#define USB0_PD             0

static void usb0_lpsc_go(QTestState *qts, uint32_t state)
{
    qtest_writel(qts, PSC_MDCTL(USB0_LPSC), state);
    qtest_writel(qts, PSC_PTCMD, 1u << USB0_PD);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(USB0_LPSC)) & 0x3f, ==,
                    state);
}

static void test_lpsc_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_writel(qts, MAIN_PSC + 0x300 + 4 * USB0_PD, 1);   /* PDCTL on */
    usb0_lpsc_go(qts, 3);
    qtest_writel(qts, USBSS0_STATIC_CONFIG, 0x81);
    linux_host_on(qts);
    qtest_writel(qts, DCBAAP_LO, 0x80200000);
    qtest_writel(qts, OTGIEN, 0x1);
    g_assert_cmphex(qtest_readl(qts, OTGSTS) & OTGSTS_XHC_READY, ==,
                    OTGSTS_XHC_READY);

    /* Enable -> SwRstDisable: the module reset */
    usb0_lpsc_go(qts, 0);
    check_resets(qts);
    g_assert_cmphex(qtest_readl(qts, USBSS0_STATIC_CONFIG), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, OTGIEN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DCBAAP_LO), ==, 0);

    /* on again: host mode comes back as at boot */
    usb0_lpsc_go(qts, 3);
    check_resets(qts);
    linux_host_on(qts);
    g_assert_cmphex(qtest_readl(qts, USBSTS), ==, USBSTS_HCH);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-usb/resets", test_resets);
    qtest_add_func("/j784s4-usb/host-on", test_host_on);
    qtest_add_func("/j784s4-usb/otgcmd", test_otgcmd);
    qtest_add_func("/j784s4-usb/strap-and-reset", test_strap_and_reset);
    qtest_add_func("/j784s4-usb/xhci-caps", test_xhci_caps);
    qtest_add_func("/j784s4-usb/xhci-regs", test_xhci_regs);
    qtest_add_func("/j784s4-usb/xhci-port-event", test_xhci_port_event);
    qtest_add_func("/j784s4-usb/xhci-enumerate", test_xhci_enumerate);
    qtest_add_func("/j784s4-usb/xhci-resets", test_xhci_resets);
    qtest_add_func("/j784s4-usb/cmn-regs", test_cmn_regs);
    qtest_add_func("/j784s4-usb/otg-regs", test_otg_regs);
    qtest_add_func("/j784s4-usb/otg-events", test_otg_events);
    qtest_add_func("/j784s4-usb/otg-timer", test_otg_timer);
    qtest_add_func("/j784s4-usb/asf", test_asf);
    qtest_add_func("/j784s4-usb/rams-inj", test_rams_inj);
    qtest_add_func("/j784s4-usb/xecp", test_xecp);
    qtest_add_func("/j784s4-usb/lpsc-reset", test_lpsc_reset);
    return g_test_run();
}
