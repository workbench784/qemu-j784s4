/*
 * QTests for the J784S4 main NAVSS INTA (ti-k3-inta) and ring accelerator
 * (ti-k3-ringacc) with the DMSC's RM_IRQ_SET event maps and RM_RING_CFG,
 * on the j784s4-evm machine
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's rm-cfg.yaml (ti-u-boot 11.02.18) for host 12's
 * ranges (VINTs 56+54, global events 56+1024, gp rings 878+128, NAVSS
 * router outputs 16+78), the TRM SPRUJ52E and its register spreadsheet for
 * the registers and resets, TISCI 12.02.03 interrupt_cfg.html for NAVSS
 * router output 17 = INTID 81 = QEMU SPI 49. The TISCI messages are those
 * Linux sends (ti_sci.c ti_sci_manage_irq(), ti_sci_cmd_rm_ring_cfg()):
 * host 12 (A72_2) writes secure proxy thread 13 and reads thread 11.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60

#define AOP                 (1U << 1)
#define ACK                 (1U << 1)
#define RM_IRQ_SET          0x1000
#define RM_IRQ_RELEASE      0x1001
#define RM_RING_CFG         0x1110

#define DEV_NAVSS_INTR      283
#define DEV_RINGACC         315
#define DEV_INTA            321

#define INTA                0x33d00000ULL
#define VINT(v)             (INTA + 0x1000ULL * (v))
#define ENABLE_SET          0x00
#define ENABLE_CLEAR        0x08
#define STATUS_SET          0x10
#define STATUS_CLEAR        0x18
#define STATUSM             0x20

#define RA_RT(r)            (0x3c000000ULL + 0x1000ULL * (r))
#define RA_FIFO(r)          (0x38000000ULL + 0x1000ULL * (r))
#define RT_DB               0x10
#define RT_OCC              0x18
#define RT_INDX             0x1c
#define RT_HWOCC            0x20
#define RT_HWINDX           0x24
#define FIFO_HEAD           0x000
#define FIFO_TAIL           0x200
#define FIFO_PEEK           0x400
#define RA_GCFG             0x31160000ULL
#define RA_PROXY_GCFG       0x31120000ULL

#define RING_MSG            1
#define RING_RING           0
#define RING_CFG_ALL        0x9f
#define RING_CFG_COUNT      0x4

#define DDR                 0x80000000ULL

#define GIC_PATH            "/machine/soc/gic"
/* NAVSS router outputs 17, 18: INTIDs 81, 82, QEMU SPIs 49, 50. */
#define SPI_OUT17           49
#define SPI_OUT18           50

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static bool xfer(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return ldl_le_p(&resp.b[4]) & ACK;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    qtest_irq_intercept_in(qts, GIC_PATH);
    return qts;
}

/* struct ti_sci_msg_req_manage_irq */
static bool manage_irq(QTestState *qts, uint16_t type, uint32_t valid,
                       uint16_t src_id, uint16_t src_index, uint16_t dst_id,
                       uint16_t dst_irq, uint16_t ia_id, uint16_t vint,
                       uint16_t gevt, uint8_t bit)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], src_id);
    stw_le_p(&m.b[14], src_index);
    stw_le_p(&m.b[16], dst_id);
    stw_le_p(&m.b[18], dst_irq);
    stw_le_p(&m.b[20], ia_id);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[26] = bit;
    m.b[27] = 0xff;
    return xfer(qts, &m);
}

/* Linux's two messages: the router's mux, then the event map. */
static bool route_vint(QTestState *qts, uint16_t vint, uint16_t out)
{
    return manage_irq(qts, RM_IRQ_SET, 0x3, DEV_NAVSS_INTR, vint,
                      DEV_NAVSS_INTR, out, 0, 0, 0, 0);
}

static bool event_map(QTestState *qts, uint16_t type, uint16_t src_id,
                      uint16_t ring, uint16_t ia, uint16_t vint,
                      uint16_t gevt, uint8_t bit)
{
    return manage_irq(qts, type, 0x3c, src_id, ring, 0, 0, ia, vint, gevt,
                      bit);
}

/* struct ti_sci_msg_rm_ring_cfg_req */
static bool ring_cfg(QTestState *qts, uint32_t valid, uint16_t nav,
                     uint16_t ring, uint64_t base, uint32_t count,
                     uint8_t mode, uint8_t size)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], nav);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], (uint32_t)base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], count);
    m.b[28] = mode;
    m.b[29] = size;
    return xfer(qts, &m);
}

static uint32_t occ(QTestState *qts, uint32_t ring)
{
    return qtest_readl(qts, RA_RT(ring) + RT_OCC);
}

/* Linux's 8-byte memcpy_toio / memcpy_fromio of an 8-byte element. */
static void push_tail(QTestState *qts, uint32_t ring, uint64_t v)
{
    qtest_writeq(qts, RA_FIFO(ring) + FIFO_TAIL + 0x1f8, v);
}

static uint64_t pop_head(QTestState *qts, uint32_t ring)
{
    return qtest_readq(qts, RA_FIFO(ring) + FIFO_HEAD + 0x1f8);
}

static void test_inta(void)
{
    QTestState *qts = start();

    /* Reset 0. */
    g_assert_cmphex(qtest_readq(qts, VINT(57) + STATUSM), ==, 0);
    g_assert_cmphex(qtest_readq(qts, VINT(255) + ENABLE_SET), ==, 0);

    /* VINT 57 is router input 57; to host 12's output 18. */
    g_assert_true(route_vint(qts, 57, 18));
    g_assert_false(qtest_get_irq(qts, SPI_OUT18));

    /* A status bit alone: STATUS has it, STATUSM not, line low. */
    qtest_writeq(qts, VINT(57) + STATUS_SET, 1ULL << 5);
    g_assert_cmphex(qtest_readq(qts, VINT(57) + STATUS_CLEAR), ==, 1 << 5);
    g_assert_cmphex(qtest_readq(qts, VINT(57) + STATUSM), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_OUT18));

    /* Enabled: STATUSM has it and the GIC line rises. */
    qtest_writeq(qts, VINT(57) + ENABLE_SET, 1ULL << 5);
    g_assert_cmphex(qtest_readq(qts, VINT(57) + STATUSM), ==, 1 << 5);
    g_assert_true(qtest_get_irq(qts, SPI_OUT18));

    /* 4-byte halves: bit 32 by the upper word. */
    qtest_writel(qts, VINT(57) + ENABLE_SET + 4, 1);
    g_assert_cmphex(qtest_readq(qts, VINT(57) + ENABLE_CLEAR), ==,
                    (1ULL << 32) | (1 << 5));
    g_assert_cmphex(qtest_readl(qts, VINT(57) + ENABLE_SET + 4), ==, 1);
    g_assert_cmphex(qtest_readl(qts, VINT(57) + ENABLE_SET), ==, 1 << 5);

    /* STATUSM is read-only; STATUS_CLEAR drops the line. */
    qtest_writeq(qts, VINT(57) + STATUSM, 0);
    g_assert_true(qtest_get_irq(qts, SPI_OUT18));
    qtest_writeq(qts, VINT(57) + STATUS_CLEAR, 1ULL << 5);
    g_assert_cmphex(qtest_readq(qts, VINT(57) + STATUSM), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_OUT18));

    /* Masking a set bit drops it too, unmasking raises it again. */
    qtest_writeq(qts, VINT(57) + STATUS_SET, 1ULL << 32);
    g_assert_true(qtest_get_irq(qts, SPI_OUT18));
    qtest_writeq(qts, VINT(57) + ENABLE_CLEAR, 1ULL << 32);
    g_assert_false(qtest_get_irq(qts, SPI_OUT18));
    qtest_writeq(qts, VINT(57) + ENABLE_SET, 1ULL << 32);
    g_assert_true(qtest_get_irq(qts, SPI_OUT18));

    /* Other VINTs are untouched. */
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUS_SET), ==, 0);
    g_assert_cmphex(qtest_readq(qts, VINT(58) + ENABLE_SET), ==, 0);
    qtest_quit(qts);
}

/*
 * RM_IRQ_SET/RELEASE "OES Register Programming Only" (valid_params 0x10,
 * TISCI 12.02.03 rm/rm_irq.html): the ring's event without an INTA map.
 */
static void test_oes_only(void)
{
    QTestState *qts = start();

    g_assert_true(manage_irq(qts, RM_IRQ_SET, 0x10, 315, 878, 0, 0, 0, 0,
                             56, 0));
    g_assert_false(manage_irq(qts, RM_IRQ_SET, 0x10, 315, 878, 0, 0, 0, 0,
                              57, 0));
    /* the ring has an event: no event map on top */
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 878, 321, 56, 56, 0));
    g_assert_false(manage_irq(qts, RM_IRQ_RELEASE, 0x10, 315, 878, 0, 0, 0,
                              0, 57, 0));
    g_assert_true(manage_irq(qts, RM_IRQ_RELEASE, 0x10, 315, 878, 0, 0, 0,
                             0, 56, 0));
    g_assert_true(event_map(qts, RM_IRQ_SET, 315, 878, 321, 56, 56, 0));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, 315, 878, 321, 56, 56, 0));
    /* not the host's ring, not the host's event, not a source */
    g_assert_false(manage_irq(qts, RM_IRQ_SET, 0x10, 315, 100, 0, 0, 0, 0,
                              56, 0));
    g_assert_false(manage_irq(qts, RM_IRQ_SET, 0x10, 315, 878, 0, 0, 0, 0,
                              55, 0));
    g_assert_false(manage_irq(qts, RM_IRQ_SET, 0x10, 330, 0, 0, 0, 0, 0,
                              56, 0));
    qtest_quit(qts);
}

static void test_event_map_naks(void)
{
    QTestState *qts = start();

    /*
     * Not a modelled INTA or source; the UDMAP (319) is one, but 0x3ff is
     * no channel's event index (ti-k3-adc-test has its ACKs).
     */
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 878, 331, 56, 56, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 319, 0x3ff, 321, 56, 56, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 330, 0, 321, 56, 56, 0));
    /* Ring 100 is no ring of host 12's; 878 + 128 is past its gp rings. */
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 100, 321, 56, 56, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 1006, 321, 56, 56, 0));
    /* VINT outside 56..109, event outside 56..1079, bit past 63. */
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 878, 321, 55, 56, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 878, 321, 110, 56, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 878, 321, 56, 55, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 878, 321, 56, 1080, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 878, 321, 56, 56, 64));
    /* Release of a map that isn't there. */
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, 315, 878, 321, 56, 56, 0));
    /* Map, the same event twice NAKs, release, release again NAKs. */
    g_assert_true(event_map(qts, RM_IRQ_SET, 315, 878, 321, 56, 56, 0));
    /* the map shows in IMAP_56 (0x30940000 + 8 j): REGNUM 16:8 = VINT 56 */
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 56), ==, 56 << 8);
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 879, 321, 57, 56, 1));
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, 315, 878, 321, 56, 56, 1));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, 315, 878, 321, 56, 56, 0));
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, 315, 878, 321, 56, 56, 0));
    /* Ring cfg: no ring accelerator (the MCU INTA), foreign ring, fields. */
    g_assert_false(ring_cfg(qts, RING_CFG_ALL, 331, 96, DDR, 16, RING_MSG, 1));
    g_assert_false(ring_cfg(qts, RING_CFG_ALL, 315, 100, DDR, 16, RING_MSG,
                            1));
    g_assert_false(ring_cfg(qts, 0x100, 315, 878, DDR, 16, RING_MSG, 1));
    g_assert_false(ring_cfg(qts, RING_CFG_ALL, 315, 878, DDR, 16, 3, 1));
    g_assert_false(ring_cfg(qts, RING_CFG_ALL, 315, 878, DDR, 16, RING_MSG,
                            7));
    /* Host 12's TX ring 4 and ultra-high-capacity TX ring 0 are its own. */
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, 315, 4, DDR, 16, RING_MSG, 1));
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, 315, 0, DDR, 16, RING_MSG, 1));
    qtest_quit(qts);
}

/*
 * One event per ring: a second map on a ring NAKs and leaves no INTA map
 * behind; a release names the ring that carries the event, or NAKs and
 * changes nothing. Seen through ring 878's interrupt: its push still
 * raises VINT 56 bit 0 after the refused requests.
 */
static void test_event_map_ring_owner(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 878, DDR, 16,
                           RING_MSG, 1));
    g_assert_true(route_vint(qts, 56, 17));
    qtest_writeq(qts, VINT(56) + ENABLE_SET, 0x7);
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_RINGACC, 878, DEV_INTA, 56,
                            56, 0));
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_RINGACC, 879, DEV_INTA, 56,
                            57, 1));

    /* Ring 878 already sends event 56: a second map (event 58) NAKs. */
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_RINGACC, 878, DEV_INTA, 56,
                             58, 2));
    /* No stale map of event 58: its release NAKs as never mapped. */
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, DEV_RINGACC, 880, DEV_INTA,
                             56, 58, 2));

    /* Release of event 56 naming ring 879 (which sends 57) NAKs. */
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, DEV_RINGACC, 879, DEV_INTA,
                             56, 56, 0));
    /* Ring 880 sends no event at all: NAK too. */
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, DEV_RINGACC, 880, DEV_INTA,
                             56, 56, 0));

    /* Ring 878's event and its INTA map survived: a push raises bit 0. */
    push_tail(qts, 878, 0x55);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUSM), ==, 1);
    g_assert_true(qtest_get_irq(qts, SPI_OUT17));
    g_assert_cmphex(pop_head(qts, 878), ==, 0x55);
    g_assert_false(qtest_get_irq(qts, SPI_OUT17));

    /* The right release works; then the ring takes a new event. */
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_RINGACC, 878, DEV_INTA,
                            56, 56, 0));
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_RINGACC, 878, DEV_INTA, 56,
                            58, 2));
    push_tail(qts, 878, 0x66);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUSM), ==, 1 << 2);
    g_assert_true(qtest_get_irq(qts, SPI_OUT17));
    g_assert_cmphex(pop_head(qts, 878), ==, 0x66);

    /* Ring 879's map was never touched: its own release works. */
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_RINGACC, 879, DEV_INTA,
                            56, 57, 1));
    qtest_quit(qts);
}

static void test_ring_message(void)
{
    QTestState *qts = start();

    /* Identification. */
    g_assert_cmphex(qtest_readl(qts, RA_GCFG), ==, 0x663c0101);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY_GCFG), ==, 0x66349100);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY_GCFG + 4), ==, 0x40);

    /* As Linux for a memcpy completion ring: 878, 16 x 8 bytes, message. */
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 878, DDR, 16,
                           RING_MSG, 1));
    g_assert_cmpuint(occ(qts, 878), ==, 0);
    g_assert_true(route_vint(qts, 56, 17));
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_RINGACC, 878, DEV_INTA, 56,
                            56, 0));
    qtest_writeq(qts, VINT(56) + ENABLE_SET, 1);
    g_assert_false(qtest_get_irq(qts, SPI_OUT17));

    /* Push: OCC 1, the element at the base, the up event, the line. */
    push_tail(qts, 878, 0x1122334455667788ULL);
    g_assert_cmpuint(occ(qts, 878), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_HWOCC), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_HWINDX), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DDR), ==, 0x1122334455667788ULL);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUSM), ==, 1);
    g_assert_true(qtest_get_irq(qts, SPI_OUT17));
    push_tail(qts, 878, 0xaabbccdd00000001ULL);
    g_assert_cmpuint(occ(qts, 878), ==, 2);
    g_assert_cmphex(qtest_readq(qts, DDR + 8), ==, 0xaabbccdd00000001ULL);

    /* Peek keeps it; pops come in order; empty: the down event. */
    g_assert_cmphex(qtest_readq(qts, RA_FIFO(878) + FIFO_PEEK + 0x1f8), ==,
                    0x1122334455667788ULL);
    g_assert_cmpuint(occ(qts, 878), ==, 2);
    g_assert_cmphex(pop_head(qts, 878), ==, 0x1122334455667788ULL);
    g_assert_cmpuint(occ(qts, 878), ==, 1);
    g_assert_true(qtest_get_irq(qts, SPI_OUT17));
    g_assert_cmphex(pop_head(qts, 878), ==, 0xaabbccdd00000001ULL);
    g_assert_cmpuint(occ(qts, 878), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_INDX), ==, 2);
    g_assert_cmphex(qtest_readq(qts, VINT(56) + STATUSM), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_OUT17));
    /* A pop of an empty ring reads 0 and changes nothing. */
    g_assert_cmphex(pop_head(qts, 878), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_INDX), ==, 2);

    /* Reset by a count-only cfg (k3_ringacc_ring_reset_sci()). */
    push_tail(qts, 878, 0x42);
    g_assert_true(qtest_get_irq(qts, SPI_OUT17));
    g_assert_true(ring_cfg(qts, RING_CFG_COUNT, DEV_RINGACC, 878, 0, 16, 0,
                           0));
    g_assert_cmpuint(occ(qts, 878), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_INDX), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_HWINDX), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_OUT17));
    /* The base and mode stayed: a push lands at the base again. */
    push_tail(qts, 878, 0x77);
    g_assert_cmphex(qtest_readq(qts, DDR), ==, 0x77);
    g_assert_true(qtest_get_irq(qts, SPI_OUT17));

    /* Releasing the event map drops the line though the ring is full. */
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_RINGACC, 878, DEV_INTA,
                            56, 56, 0));
    g_assert_false(qtest_get_irq(qts, SPI_OUT17));
    /* Mapping again while non-empty raises it at once. */
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_RINGACC, 878, DEV_INTA, 56,
                            56, 0));
    g_assert_true(qtest_get_irq(qts, SPI_OUT17));
    g_assert_cmphex(pop_head(qts, 878), ==, 0x77);
    g_assert_false(qtest_get_irq(qts, SPI_OUT17));

    /* Full: a push past the count is dropped. */
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 879, DDR + 0x1000,
                           2, RING_MSG, 1));
    push_tail(qts, 879, 1);
    push_tail(qts, 879, 2);
    push_tail(qts, 879, 3);
    g_assert_cmpuint(occ(qts, 879), ==, 2);
    /* Pop from the tail and push at the head. */
    g_assert_cmphex(qtest_readq(qts, RA_FIFO(879) + FIFO_TAIL + 0x1f8), ==, 2);
    qtest_writeq(qts, RA_FIFO(879) + FIFO_HEAD + 0x1f8, 9);
    g_assert_cmphex(pop_head(qts, 879), ==, 9);
    g_assert_cmphex(pop_head(qts, 879), ==, 1);
    g_assert_cmpuint(occ(qts, 879), ==, 0);

    /*
     * 16-byte elements by 4-byte words: every bus access is one operation
     * (TRM 10.2.4.2.2.9): each word is a push of its own element that
     * stores only its bytes at their place, the rest keep their old value;
     * a read pops, returning only the accessed bytes. (Whole elements over
     * 8 bytes go through a proxy, as Linux requires.)
     */
    qtest_memset(qts, DDR + 0x2000, 0xaa, 64);
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 880, DDR + 0x2000,
                           4, RING_MSG, 2));
    qtest_writel(qts, RA_FIFO(880) + FIFO_TAIL + 0x1f0, 0x10);
    g_assert_cmpuint(occ(qts, 880), ==, 1);
    qtest_writel(qts, RA_FIFO(880) + FIFO_TAIL + 0x1fc, 0x13);
    g_assert_cmpuint(occ(qts, 880), ==, 2);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x2000), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x2004), ==, 0xaaaaaaaa);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x2010), ==, 0xaaaaaaaa);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x201c), ==, 0x13);
    g_assert_cmphex(qtest_readq(qts, RA_FIFO(880) + FIFO_HEAD + 0x1f0), ==,
                    0xaaaaaaaa00000010ULL);
    g_assert_cmpuint(occ(qts, 880), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RA_FIFO(880) + FIFO_HEAD + 0x1f8), ==,
                    0x00000013aaaaaaaaULL);
    g_assert_cmpuint(occ(qts, 880), ==, 0);
    /* An access before the element is "more data": ignored, reads 0. */
    qtest_writel(qts, RA_FIFO(880) + FIFO_TAIL + 0x1ec, 0x99);
    g_assert_cmpuint(occ(qts, 880), ==, 0);
    qtest_quit(qts);
}

/*
 * Ring resets by configuration (TISCI 12.02.03 rm_ra.html RM_RING_CFG,
 * valid_params; register workbook sheet 201_NAVSS0_RINGACC_0 RING_BA_LO_j "A
 * write to this register will reset the associated ring to clear the
 * occupancies and reset the pointers"): a request
 * with only the address, or only the element size, valid empties the
 * ring (OCC and both indices 0) and keeps the rest of its set-up; so does
 * a write of RING_BA_LO in the ring's CFG region. ORDER_ID alone does not
 * reset it and shows in RING_ORDERID.
 * HW-VERIFY(dma): an RM_RING_CFG with only ADDR_LO (or only SIZE) valid resets the ring as a RING_BA_LO (RING_SIZE) write does; TI: rm_ra.html names the fields only, the reset is the workbook's register text, the firmware's write order silent; check: on an EVM from Linux push 2 elements to a host-12 ring, send RM_RING_CFG (0x1110) valid_params 0x1 with the same base, read RINGRT_OCC (0x3c000018 + ring * 0x1000): 0 means the model is right
 */
#define RA_CFG_878          (0x31080000ULL + 0x100ULL * 878)

static void push_two_878(QTestState *qts)
{
    push_tail(qts, 878, 1);
    push_tail(qts, 878, 2);
    g_assert_cmpuint(occ(qts, 878), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_INDX), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_HWINDX), ==, 2);
}

static void assert_878_empty(QTestState *qts)
{
    g_assert_cmpuint(occ(qts, 878), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_INDX), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(878) + RT_HWINDX), ==, 0);
}

static void test_ring_cfg_resets(void)
{
    QTestState *qts = start();
    Msg m;

    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 878, DDR, 16,
                           RING_MSG, 1));

    /* Address only: emptied; the next push lands at the new base. */
    push_two_878(qts);
    g_assert_true(ring_cfg(qts, 0x1, DEV_RINGACC, 878, DDR + 0x100, 0, 0,
                           0));
    assert_878_empty(qts);
    g_assert_cmphex(qtest_readl(qts, RA_CFG_878 + 0x40), ==,
                    (uint32_t)(DDR + 0x100));
    push_tail(qts, 878, 0x33);
    g_assert_cmphex(qtest_readq(qts, DDR + 0x100), ==, 0x33);

    /* Element size only (8 bytes again): emptied, mode and count kept. */
    push_tail(qts, 878, 0x34);
    g_assert_cmpuint(occ(qts, 878), ==, 2);
    g_assert_true(ring_cfg(qts, 0x10, DEV_RINGACC, 878, 0, 0, 0, 1));
    assert_878_empty(qts);
    g_assert_cmphex(qtest_readl(qts, RA_CFG_878 + 0x48), ==,
                    (RING_MSG << 30) | (1 << 24) | 16);

    /*
     * ORDER_ID only: no reset; RING_ORDERID shows it with REPLACE (bit 4)
     * set (TISCI rm_ra RM_RING_CFG order_id: "When valid, the replace
     * field of the ring's RING_ORDERID register will be set to 1").
     */
    push_two_878(qts);
    m = msg(RM_RING_CFG);
    stl_le_p(&m.b[8], 0x20);
    stw_le_p(&m.b[12], DEV_RINGACC);
    stw_le_p(&m.b[14], 878);
    m.b[30] = 5;
    g_assert_true(xfer(qts, &m));
    g_assert_cmpuint(occ(qts, 878), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RA_CFG_878 + 0x50), ==, 0x15);

    /* A RING_BA_LO write (the same base) resets it like the message. */
    qtest_writel(qts, RA_CFG_878 + 0x40, (uint32_t)(DDR + 0x100));
    assert_878_empty(qts);
    qtest_quit(qts);
}

/*
 * The MCU NAVSS's ring accelerator (TISCI 328, 286 rings at 0x2b800000,
 * FIFOs 0x2b000000), its events into the main INTA (321), as Linux's
 * ringacc for the MCU CPSW would use a GP ring (328/1, host 12: 96+20).
 */
#define DEV_MCU_RINGACC     328
#define MCU_RA_RT(r)        (0x2b800000ULL + 0x1000ULL * (r))
#define MCU_RA_FIFO(r)      (0x2b000000ULL + 0x1000ULL * (r))
#define MCU_RA_GCFG         0x285d0000ULL
#define MCU_RA_PROXY_GCFG   0x28590000ULL
#define MCU_UDMAP_GCFG      0x285c0000ULL

static void test_mcu_ring(void)
{
    QTestState *qts = start();

    /* Identification: sheets 200, 192 and 208. */
    g_assert_cmphex(qtest_readl(qts, MCU_RA_GCFG), ==, 0x663cf100);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_PROXY_GCFG), ==, 0x66349100);
    g_assert_cmphex(qtest_readl(qts, MCU_UDMAP_GCFG), ==, 0x4e5a4a02);
    g_assert_cmphex(qtest_readl(qts, MCU_UDMAP_GCFG + 0x20), ==, 0xb800f);
    g_assert_cmphex(qtest_readl(qts, MCU_UDMAP_GCFG + 0x28), ==, 0xc00030);
    g_assert_cmphex(qtest_readl(qts, MCU_UDMAP_GCFG + 0x2c), ==, 0x8060);

    /* Ring 96, a GP ring of host 12, message mode, 8-byte elements. */
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_MCU_RINGACC, 96, DDR, 16,
                           RING_MSG, 1));
    g_assert_cmpuint(qtest_readl(qts, MCU_RA_RT(96) + RT_OCC), ==, 0);
    g_assert_true(route_vint(qts, 57, 18));
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_MCU_RINGACC, 96, DEV_INTA,
                            57, 60, 3));
    qtest_writeq(qts, VINT(57) + ENABLE_SET, 1ULL << 3);
    g_assert_false(qtest_get_irq(qts, SPI_OUT18));

    /* The MCU ring accelerator traces too (GCFG TRACE_CTL, ring 96, MSG). */
    qtest_writel(qts, MCU_RA_GCFG + 0x10, 0xa0000000 | 96);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_GCFG + 0x10), ==, 0xa0000060);
    /* A push raises bit 3 of VINT 57 and GIC SPI 50 (router output 18). */
    qtest_writeq(qts, MCU_RA_FIFO(96) + FIFO_TAIL + 0x1f8, 0xfeed0096);
    {
        QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                             "{ 'path': '/machine/soc/mcu-ringacc', "
                             "'property': 'trace-last' } }");

        g_assert_cmpstr(qdict_get_str(r, "return"), ==,
                        "00000209 00000060 feed0096 00000000");
        qobject_unref(r);
    }
    qtest_writel(qts, MCU_RA_GCFG + 0x10, 0);
    g_assert_cmpuint(qtest_readl(qts, MCU_RA_RT(96) + RT_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DDR), ==, 0xfeed0096);
    g_assert_cmphex(qtest_readq(qts, VINT(57) + STATUSM), ==, 1ULL << 3);
    g_assert_true(qtest_get_irq(qts, SPI_OUT18));
    /* The main ring accelerator's ring 96 is another ring. */
    g_assert_cmpuint(occ(qts, 96), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MCU_RA_FIFO(96) + FIFO_HEAD + 0x1f8),
                    ==, 0xfeed0096);
    g_assert_cmpuint(qtest_readl(qts, MCU_RA_RT(96) + RT_OCC), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_OUT18));

    /* Not host 12's: an MCU ring outside 328's rows, ring 286 and past. */
    g_assert_false(ring_cfg(qts, RING_CFG_ALL, DEV_MCU_RINGACC, 200, DDR,
                            16, RING_MSG, 1));
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_MCU_RINGACC, 878, DEV_INTA,
                             58, 61, 0));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_MCU_RINGACC, 96,
                            DEV_INTA, 57, 60, 3));
    qtest_quit(qts);
}

/*
 * TI's PDK on MCU1_0 (host 3, MCU_0_R5_0) maps the ring events of both
 * ring accelerators to the MCU INTA 331 (drv/udma/soc/j784s4/udma_soc.c
 * Udma_initDrvHandle(): devIdIa = TISCI_DEV_MCU_NAVSS0_UDMASS_INTA_0 on
 * the MCU R5F cluster 0), with global events of 331's range: host 3's
 * rows of rm-cfg.yaml are MCU rings 208+32, main rings 760+4, 331 VINTs
 * 54+64 and events 16534+256. The rings are set up by CFG writes (RING_CFG
 * has no secondary host), the maps by RM_IRQ_SET for secondary host 3
 * (valid bit 31). A push sets the MCU INTA's bit, nothing in the main
 * INTA's; an event outside an INTA's range NAKs for that INTA.
 */
#define MCU_INTA            0x2a700000ULL
#define MCU_VINT(v)         (MCU_INTA + 0x1000ULL * (v))
#define MCU_RA_CFG_(r)      (0x28440000ULL + 0x100ULL * (r))
#define RA_CFG_(r)          (0x31080000ULL + 0x100ULL * (r))
#define DEV_MCU_INTA        331
#define HOST_MCU_0_R5_0     3

static bool event_map_host(QTestState *qts, uint16_t type, uint16_t src_id,
                           uint16_t ring, uint16_t ia, uint16_t vint,
                           uint16_t gevt, uint8_t bit, uint8_t host)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], 0x8000003c);
    stw_le_p(&m.b[12], src_id);
    stw_le_p(&m.b[14], ring);
    stw_le_p(&m.b[20], ia);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[26] = bit;
    m.b[27] = host;
    return xfer(qts, &m);
}

static void cfg_ring(QTestState *qts, uint64_t cfg, uint64_t base)
{
    qtest_writel(qts, cfg + 0x40, (uint32_t)base);
    qtest_writel(qts, cfg + 0x44, base >> 32);
    /* message mode, 8-byte elements, 16 of them */
    qtest_writel(qts, cfg + 0x48, (1U << 30) | (1 << 24) | 16);
}

static void test_ring_mcu_inta(void)
{
    QTestState *qts = start();

    cfg_ring(qts, MCU_RA_CFG_(208), DDR);
    cfg_ring(qts, RA_CFG_(760), DDR + 0x1000);

    /* MCU ring 208 -> 331 VINT 54 bit 0, event 16534 */
    g_assert_true(event_map_host(qts, RM_IRQ_SET, DEV_MCU_RINGACC, 208,
                                 DEV_MCU_INTA, 54, 16534, 0,
                                 HOST_MCU_0_R5_0));
    g_assert_cmphex(qtest_readl(qts, MCU_RA_CFG_(208) + 0x4c), ==, 16534);
    /* main ring 760 -> 331 VINT 54 bit 1, event 16535 */
    g_assert_true(event_map_host(qts, RM_IRQ_SET, DEV_RINGACC, 760,
                                 DEV_MCU_INTA, 54, 16535, 1,
                                 HOST_MCU_0_R5_0));
    qtest_writeq(qts, MCU_VINT(54) + ENABLE_SET, 3);
    g_assert_cmphex(qtest_readq(qts, MCU_VINT(54) + STATUS_SET), ==, 0);

    qtest_writeq(qts, MCU_RA_FIFO(208) + FIFO_TAIL + 0x1f8, 0xfeed0208);
    g_assert_cmpuint(qtest_readl(qts, MCU_RA_RT(208) + RT_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MCU_VINT(54) + STATUSM), ==, 1);
    push_tail(qts, 760, 0xfeed0760);
    g_assert_cmpuint(occ(qts, 760), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MCU_VINT(54) + STATUSM), ==, 3);
    /* nothing in the main INTA's VINT 54 */
    g_assert_cmphex(qtest_readq(qts, VINT(54) + STATUS_SET), ==, 0);

    /* pops: the down events clear the bits */
    g_assert_cmphex(qtest_readq(qts, MCU_RA_FIFO(208) + FIFO_HEAD + 0x1f8),
                    ==, 0xfeed0208);
    g_assert_cmphex(qtest_readq(qts, MCU_VINT(54) + STATUSM), ==, 2);
    g_assert_cmphex(pop_head(qts, 760), ==, 0xfeed0760);
    g_assert_cmphex(qtest_readq(qts, MCU_VINT(54) + STATUSM), ==, 0);

    /* 16536 is no event of the main INTA's: NAK for 321 */
    g_assert_false(event_map_host(qts, RM_IRQ_SET, DEV_MCU_RINGACC, 209,
                                  DEV_INTA, 54, 16536, 2,
                                  HOST_MCU_0_R5_0));
    g_assert_cmphex(qtest_readl(qts, MCU_RA_CFG_(209) + 0x4c), ==, 0xffff);

    g_assert_true(event_map_host(qts, RM_IRQ_RELEASE, DEV_MCU_RINGACC, 208,
                                 DEV_MCU_INTA, 54, 16534, 0,
                                 HOST_MCU_0_R5_0));
    g_assert_cmphex(qtest_readl(qts, MCU_RA_CFG_(208) + 0x4c), ==, 0xffff);
    qtest_quit(qts);
}

static void test_ring_doorbell(void)
{
    QTestState *qts = start();

    /* Ring mode, 4 x 8 bytes; Linux writes +n and -n as 32-bit values. */
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 881, DDR, 4,
                           RING_RING, 1));
    g_assert_true(route_vint(qts, 60, 20));
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_RINGACC, 881, DEV_INTA, 60,
                            100, 7));
    qtest_writeq(qts, VINT(60) + ENABLE_SET, 1ULL << 7);
    /* Output 20: INTID 84, SPI 52. */
    g_assert_false(qtest_get_irq(qts, 52));

    qtest_writel(qts, RA_RT(881) + RT_DB, 3);
    g_assert_cmpuint(occ(qts, 881), ==, 3);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(881) + RT_INDX), ==, 3);
    g_assert_true(qtest_get_irq(qts, 52));
    qtest_writel(qts, RA_RT(881) + RT_DB, (uint32_t)-2);
    g_assert_cmpuint(occ(qts, 881), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(881) + RT_INDX), ==, 1);
    g_assert_true(qtest_get_irq(qts, 52));
    /* Below 0 or above the count: ignored. */
    qtest_writel(qts, RA_RT(881) + RT_DB, (uint32_t)-2);
    g_assert_cmpuint(occ(qts, 881), ==, 1);
    qtest_writel(qts, RA_RT(881) + RT_DB, 4);
    g_assert_cmpuint(occ(qts, 881), ==, 1);
    qtest_writel(qts, RA_RT(881) + RT_DB, (uint32_t)-1);
    g_assert_cmpuint(occ(qts, 881), ==, 0);
    g_assert_false(qtest_get_irq(qts, 52));
    /*
     * The bus side of a ring-mode ring (TRM Table 10-121, 10.2.4.2.2.4/5):
     * a tail write pushes and a head read pops at HWINDX; INDX stays with
     * the doorbells; head writes are not supported in ring mode.
     */
    push_tail(qts, 881, 5);
    g_assert_cmpuint(occ(qts, 881), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(881) + RT_HWINDX), ==, 1);
    /* INDX is the doorbells' (3, -2, -1: 2) */
    g_assert_cmpuint(qtest_readl(qts, RA_RT(881) + RT_INDX), ==, 2);
    g_assert_cmphex(qtest_readq(qts, DDR), ==, 5);
    g_assert_true(qtest_get_irq(qts, 52));
    qtest_writeq(qts, RA_FIFO(881) + FIFO_HEAD + 0x1f8, 6);
    g_assert_cmpuint(occ(qts, 881), ==, 1);
    qtest_writeq(qts, DDR + 8, 0x77);
    g_assert_cmphex(pop_head(qts, 881), ==, 0x77);
    g_assert_cmpuint(occ(qts, 881), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RA_RT(881) + RT_HWINDX), ==, 2);
    g_assert_false(qtest_get_irq(qts, 52));
    /* A doorbell on a message-mode ring is ignored. */
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 882, DDR, 4,
                           RING_MSG, 1));
    qtest_writel(qts, RA_RT(882) + RT_DB, 1);
    g_assert_cmpuint(occ(qts, 882), ==, 0);
    qtest_quit(qts);
}

/*
 * The ring accelerator's CFG region (0x100 per ring: BA_LO 0x40,
 * BA_HI, SIZE, EVENT, ORDERID), GCFG (TRACE_CTL 0x10, OVRFLOW 0x20,
 * ERROR_EVT 0x40, ERROR_LOG 0x44), the proxy GCFG GLB_EVT, the proxy
 * target (0x1000 per proxy: CTL, STATUS, DATA at 0x200) and the proxy
 * buffer (register workbook sheets 192, 193, 200, 201).
 */
#define RA_CFG(r)           (0x31080000ULL + 0x100ULL * (r))
#define RA_PROXY(p)         (0x33000000ULL + 0x1000ULL * (p))
#define RA_PROXY_BUF        0x31130000ULL
#define MCU_RA_CFG(r)       (0x28440000ULL + 0x100ULL * (r))
#define MCU_RA_PROXY_BUF    0x285a0000ULL

static void test_ring_regs(void)
{
    QTestState *qts = start();
    const uint64_t base = DDR + 0x123000;

    /* resets */
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x48), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x4c), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x50), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_CFG(285) + 0x4c), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x20), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x40), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x44), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_GCFG + 0x40), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY_GCFG + 0x14), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_PROXY_GCFG + 0x14), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(63) + 0x0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(63) + 0x4), ==, 0);
    /* GCFG R/W fields; ERROR_LOG and REVISION read-only */
    qtest_writel(qts, RA_GCFG + 0x10, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x10), ==, 0xe000ffff);
    qtest_writel(qts, RA_GCFG + 0x20, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x20), ==, 0xffff);
    qtest_writel(qts, RA_GCFG + 0x40, 0x12345);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x40), ==, 0x2345);
    qtest_writel(qts, RA_GCFG + 0x44, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RA_GCFG + 0x44), ==, 0);
    qtest_writel(qts, RA_PROXY_GCFG + 0x14, 0x10042);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY_GCFG + 0x14), ==, 0x42);
    qtest_writel(qts, RA_PROXY_GCFG + 0x4, 0);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY_GCFG + 0x4), ==, 0x40);

    /* TISCI's RM_RING_CFG shows in CFG */
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 878, base, 16,
                           RING_MSG, 1));
    g_assert_cmphex(qtest_readl(qts, RA_CFG(878) + 0x40), ==,
                    (uint32_t)base);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(878) + 0x44), ==, base >> 32);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(878) + 0x48), ==,
                    (1U << 30) | (1 << 24) | 16);

    /* CFG writes configure a ring as the firmware would: ring 900 */
    qtest_writel(qts, RA_CFG(900) + 0x40, (uint32_t)base + 0x1000);
    qtest_writel(qts, RA_CFG(900) + 0x44, 0xffff0000 | (base >> 32));
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x44), ==, base >> 32);
    qtest_writel(qts, RA_CFG(900) + 0x48, (1U << 30) | (1 << 24) | 4);
    qtest_writel(qts, RA_CFG(900) + 0x50, 0xff);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x50), ==, 0x1f);
    push_tail(qts, 900, 0x1122334455667788ULL);
    g_assert_cmpuint(occ(qts, 900), ==, 1);
    g_assert_cmphex(qtest_readq(qts, base + 0x1000), ==,
                    0x1122334455667788ULL);
    /* RING_SIZE rewritten: the ring resets */
    qtest_writel(qts, RA_CFG(900) + 0x48, (1U << 30) | (1 << 24) | 4);
    g_assert_cmpuint(occ(qts, 900), ==, 0);
    /* QM mode is refused, the ring keeps its configuration */
    qtest_writel(qts, RA_CFG(900) + 0x48, (3U << 30) | (1 << 24) | 4);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x48), ==,
                    (1U << 30) | (1 << 24) | 4);
    qtest_writel(qts, RA_CFG(900) + 0x4c, 0x1234);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(900) + 0x4c), ==, 0x1234);
    qtest_writel(qts, RA_CFG(900) + 0x4c, 0xffff);

    /* Proxy 5 on ring 900: tail push, peek head, head pop (8-byte) */
    qtest_writel(qts, RA_PROXY(5) + 0x0, 0xff03ffff);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(5) + 0x0), ==, 0x0703ffff);
    qtest_writel(qts, RA_PROXY(5) + 0x0, (1 << 24) | (1 << 16) | 900);
    qtest_writeq(qts, RA_PROXY(5) + 0x200 + 0x1f8, 0xaaaa5555ULL);
    qtest_writeq(qts, RA_PROXY(5) + 0x200 + 0x1f8, 0xbbbb6666ULL);
    g_assert_cmpuint(occ(qts, 900), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(5) + 0x4), ==, 0);
    qtest_writel(qts, RA_PROXY(5) + 0x0, (1 << 24) | (2 << 16) | 900);
    g_assert_cmphex(qtest_readq(qts, RA_PROXY(5) + 0x200 + 0x1f8), ==,
                    0xaaaa5555ULL);
    g_assert_cmpuint(occ(qts, 900), ==, 2);
    qtest_writel(qts, RA_PROXY(5) + 0x0, (1 << 24) | (0 << 16) | 900);
    g_assert_cmphex(qtest_readq(qts, RA_PROXY(5) + 0x200 + 0x1f8), ==,
                    0xaaaa5555ULL);
    g_assert_cmpuint(occ(qts, 900), ==, 1);
    /* tail mode read pops the tail */
    qtest_writel(qts, RA_PROXY(5) + 0x0, (1 << 24) | (1 << 16) | 900);
    g_assert_cmphex(qtest_readq(qts, RA_PROXY(5) + 0x200 + 0x1f8), ==,
                    0xbbbb6666ULL);
    g_assert_cmpuint(occ(qts, 900), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(5) + 0x4), ==, 0);
    /*
     * Not proxy errors (TRM 10.2.5.2.9 lists target, direction, offset and
     * size errors only): an empty pop reads 0s; a 16-byte proxy element
     * into an 8-byte ring is the ring's "more data" case, which an 8-byte
     * ring takes for QM compatibility, dropping the first 8 bytes
     * (10.2.4.2.2.9).
     */
    g_assert_cmphex(qtest_readq(qts, RA_PROXY(5) + 0x200 + 0x1f8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(5) + 0x4), ==, 0);
    qtest_writel(qts, RA_PROXY(5) + 0x0, (2 << 24) | (1 << 16) | 900);
    qtest_writeq(qts, RA_PROXY(5) + 0x200 + 0x1f0, 0xdead);
    qtest_writeq(qts, RA_PROXY(5) + 0x200 + 0x1f8, 1);
    g_assert_cmpuint(occ(qts, 900), ==, 1);
    /* at HWINDX 1 */
    g_assert_cmphex(qtest_readq(qts, base + 0x1008), ==, 1);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(5) + 0x4), ==, 0);
    g_assert_cmphex(pop_head(qts, 900), ==, 1);
    /* errors: peek tail, no such queue, a read in the middle of a write */
    qtest_writel(qts, RA_PROXY(5) + 0x0, (1 << 24) | (3 << 16) | 900);
    qtest_readq(qts, RA_PROXY(5) + 0x200 + 0x1f8);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(5) + 0x4), ==, 0x80000000);
    qtest_writel(qts, RA_PROXY(5) + 0x4, 0);
    qtest_writel(qts, RA_PROXY(6) + 0x0, (1 << 24) | 0xffff);
    qtest_writeq(qts, RA_PROXY(6) + 0x200 + 0x1f8, 1);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(6) + 0x4), ==, 0x80000000);
    qtest_writel(qts, RA_PROXY(6) + 0x4, 0);
    qtest_writel(qts, RA_PROXY(6) + 0x0, (2 << 24) | (1 << 16) | 900);
    qtest_writeq(qts, RA_PROXY(6) + 0x200 + 0x1f0, 2);
    qtest_readq(qts, RA_PROXY(6) + 0x200 + 0x1f8);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY(6) + 0x4), ==, 0x80000000);
    /* error mode: data accesses are ignored until ERROR is cleared */
    qtest_writeq(qts, RA_PROXY(6) + 0x200 + 0x1f8, 3);
    g_assert_cmpuint(occ(qts, 900), ==, 0);
    qtest_writel(qts, RA_PROXY(6) + 0x4, 0);
    qtest_writeq(qts, RA_PROXY(6) + 0x200 + 0x1f8, 4);
    g_assert_cmpuint(occ(qts, 900), ==, 1);
    g_assert_cmphex(pop_head(qts, 900), ==, 4);

    /* proxy buffer: stored words */
    qtest_writel(qts, RA_PROXY_BUF + 0x3ffc, 0xcafef00d);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY_BUF + 0x3ffc), ==, 0xcafef00d);
    g_assert_cmphex(qtest_readl(qts, RA_PROXY_BUF), ==, 0);
    qtest_writel(qts, MCU_RA_PROXY_BUF + 0x10, 7);
    g_assert_cmphex(qtest_readl(qts, MCU_RA_PROXY_BUF + 0x10), ==, 7);

    /* monitors (0x1000 each) and PROXY_EVT_REG_j: resets, stored fields */
    g_assert_cmphex(qtest_readl(qts, 0x32000000ULL + 31 * 0x1000), ==,
                    0xffff0000);
    g_assert_cmphex(qtest_readl(qts, 0x2a280000ULL), ==, 0xffff0000);
    qtest_writel(qts, 0x32000000ULL + 0x1000, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x32000000ULL + 0x1000), ==, 0xffff0f07);
    qtest_writel(qts, 0x32000000ULL + 0x1004, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x32000000ULL + 0x1004), ==, 0xffff);
    qtest_writel(qts, 0x32000000ULL + 0x100c, 0x89abcdef);
    g_assert_cmphex(qtest_readl(qts, 0x32000000ULL + 0x100c), ==, 0x89abcdef);
    g_assert_cmphex(qtest_readl(qts, 0x33400000ULL + 63 * 0x1000), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, 0x2a580000ULL), ==, 0xffff);
    qtest_writel(qts, 0x33400000ULL + 0x2000, 0x12345);
    g_assert_cmphex(qtest_readl(qts, 0x33400000ULL + 0x2000), ==, 0x2345);
    qtest_quit(qts);
}

/*
 * The PSI-L configuration proxies and the PSI-L subsystem MMRs
 * (sheets 194-197), stubs.
 */
#define PSILCFG             0x31f78000ULL
#define MCU_PSILCFG         0x2a268000ULL
#define PSILSS              0x31170000ULL
#define MCU_PSILSS          0x285e0000ULL

static void test_psil_pdma_regs(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x0), ==, 0x66c00100);
    g_assert_cmphex(qtest_readl(qts, MCU_PSILCFG + 0x0), ==, 0x66c00100);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x10), ==, 0x400);
    for (uint32_t o = 0x100; o <= 0x140; o += (o == 0x108 ? 0x38 : 4)) {
        g_assert_cmphex(qtest_readl(qts, PSILCFG + o), ==, 0);
    }
    /*
     * a write then a read of word 0x400 of PDMA_USART_G0's source thread
     * 0x4700 (STATIC_TR: BURST, ACC32, X 26:24, Y 11:0 are stored, TRM
     * Table 10-166), all bytes, then byte 0 only
     */
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | 0x400);
    qtest_writel(qts, PSILCFG + 0x108, 0x12345678);
    qtest_writel(qts, PSILCFG + 0x100, (1U << 31) | 0x4700);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100), ==, 0x4700);
    qtest_writel(qts, PSILCFG + 0x104, (0x1U << 28) | 0x400);
    qtest_writel(qts, PSILCFG + 0x108, 0xffffffff);
    qtest_writel(qts, PSILCFG + 0x100, (1U << 31) | 0x4700);
    qtest_writel(qts, PSILCFG + 0x100, (3U << 30) | 0x4700);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100), ==,
                    (1U << 30) | 0x4700);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x140), ==, 0x020006ff);
    /* a UDMAP channel thread answers; it has no register at 0x400 */
    qtest_writel(qts, PSILCFG + 0x100, (3U << 30) | 0x1000);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100), ==,
                    (1U << 30) | 0x1000);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x140), ==, 0);
    /* no endpoint: timeout */
    qtest_writel(qts, PSILCFG + 0x100, (3U << 30) | 0x0f00);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100), ==,
                    (1U << 30) | (1U << 29) | 0x0f00);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x10), ==, 0x80000400);
    /* MCU: its UDMAP's thread 0x6000 answers */
    qtest_writel(qts, MCU_PSILCFG + 0x100, (3U << 30) | 0x6000);
    g_assert_cmphex(qtest_readl(qts, MCU_PSILCFG + 0x100), ==,
                    (1U << 30) | 0x6000);

    g_assert_cmphex(qtest_readl(qts, PSILSS + 0x0), ==, 0x66c4c900);
    g_assert_cmphex(qtest_readl(qts, PSILSS + 0x4), ==, 0x1e);
    g_assert_cmphex(qtest_readl(qts, PSILSS + 0x10), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, PSILSS + 0x20), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSILSS + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_PSILSS + 0x0), ==, 0x66c4b900);
    g_assert_cmphex(qtest_readl(qts, MCU_PSILSS + 0x4), ==, 0x15);
    g_assert_cmphex(qtest_readl(qts, 0x03400000ULL), ==, 0x66c49100);
    g_assert_cmphex(qtest_readl(qts, 0x03404004ULL), ==, 5);
    g_assert_cmphex(qtest_readl(qts, 0x03408000ULL), ==, 0x66c45900);
    g_assert_cmphex(qtest_readl(qts, 0x03410004ULL), ==, 6);
    g_assert_cmphex(qtest_readl(qts, 0x0341c010ULL), ==, 0xffff);
    qtest_writel(qts, PSILSS + 0x10, 0x12345);
    g_assert_cmphex(qtest_readl(qts, PSILSS + 0x10), ==, 0x2345);
    qtest_writel(qts, PSILSS + 0x4, 0);
    g_assert_cmphex(qtest_readl(qts, PSILSS + 0x4), ==, 0x1e);

    /* the PDMA5-7 register windows: tests/qtest/ti-k3-pdma-test.c */
    qtest_quit(qts);
}

/*
 * The PDMAs' PSI-L thread registers (TRM SPRUJ52E 10.3.1.3, Tables 10-158
 * and 10-186), through the MAIN NAVSS's configuration proxy: every PDMA of
 * the SoC answers (Tables 5-71, 10-141 to 10-144; Linux k3-psil-j784s4.c),
 * the thread past each does not.
 */
static bool pdma_cmd(QTestState *qts, uint32_t thread, uint32_t addr,
                     bool read, uint32_t *val)
{
    uint32_t a;

    if (!read) {
        qtest_writel(qts, PSILCFG + 0x108, *val);
    }
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | addr);
    qtest_writel(qts, PSILCFG + 0x100,
                 (1U << 31) | (read ? 1U << 30 : 0) | thread);
    a = qtest_readl(qts, PSILCFG + 0x100);
    g_assert_cmphex(a >> 31, ==, 0);
    if (read) {
        *val = qtest_readl(qts, PSILCFG + 0x140);
    }
    return !(a & (1U << 29));
}

static uint32_t pdma_rd(QTestState *qts, uint32_t thread, uint32_t addr)
{
    uint32_t v = 0;

    g_assert_true(pdma_cmd(qts, thread, addr, true, &v));
    return v;
}

static void pdma_wr(QTestState *qts, uint32_t thread, uint32_t addr,
                    uint32_t v)
{
    g_assert_true(pdma_cmd(qts, thread, addr, false, &v));
}

static void test_pdma_thread_regs(void)
{
    static const struct {
        uint32_t first, src, dst;
    } pdma[] = {
        { 0x4300, 3, 0 }, { 0x4304, 2, 0 }, { 0x4400, 5, 5 },
        { 0x4600, 16, 16 }, { 0x4620, 16, 16 }, { 0x4700, 2, 2 },
        { 0x4702, 2, 2 }, { 0x4704, 6, 6 }, { 0x470a, 54, 54 },
        { 0x7100, 7, 7 }, { 0x7200, 8, 8 }, { 0x7300, 4, 4 },
        { 0x7400, 4, 0 },
    };
    /* threads right past a PDMA's that no endpoint has */
    static const uint32_t none[] = {
        0x4303, 0x4306, 0x4405, 0xc405, 0x4610, 0x4630, 0x4740, 0xc740,
        0x7107, 0xf107, 0x7208, 0x7304, 0x7404, 0xf400, 0xc300, 0xc304,
    };
    QTestState *qts = start();
    const uint32_t S = 0x4601, D = 0xc601;      /* PDMA_SPI_G0 channel 1 */
    uint32_t v = 0;

    for (int i = 0; i < ARRAY_SIZE(pdma); i++) {
        uint32_t last = pdma[i].first + pdma[i].src - 1;

        g_assert_cmphex(pdma_rd(qts, pdma[i].first, 0x408), ==, 0);
        g_assert_cmphex(pdma_rd(qts, last, 0x400), ==, 0);
        g_assert_cmphex(pdma_rd(qts, last, 0x406), ==, 0x76543210);
        g_assert_cmphex(pdma_rd(qts, last, 0x407), ==, 0xfedcba98);
        if (pdma[i].dst) {
            last = (pdma[i].first + pdma[i].dst - 1) | 0x8000;
            g_assert_cmphex(pdma_rd(qts, pdma[i].first | 0x8000, 0x40), ==,
                            0x02000007);
            g_assert_cmphex(pdma_rd(qts, last, 0x40), ==, 0x02000007);
            g_assert_cmphex(pdma_rd(qts, last, 0x406), ==, 0x76543210);
        }
    }
    for (int i = 0; i < ARRAY_SIZE(none); i++) {
        g_assert_false(pdma_cmd(qts, none[i], 0x2, true, &v));
    }

    /* source thread: STATIC_TR_Z, the AASRC registers, the state registers */
    g_assert_cmphex(pdma_rd(qts, S, 0x40), ==, 0);     /* destination only */
    pdma_wr(qts, S, 0x401, 0xffffffff);
    g_assert_cmphex(pdma_rd(qts, S, 0x401), ==, 0x80000fff);
    pdma_wr(qts, S, 0x405, 0xffffffff);                /* DMAREQRESET: 0 */
    g_assert_cmphex(pdma_rd(qts, S, 0x405), ==, 0x80ffffff);
    pdma_wr(qts, S, 0x406, 0x01234567);
    pdma_wr(qts, S, 0x407, 0x89abcdef);
    g_assert_cmphex(pdma_rd(qts, S, 0x406), ==, 0x01234567);
    g_assert_cmphex(pdma_rd(qts, S, 0x407), ==, 0x89abcdef);
    for (uint32_t a = 0x402; a <= 0x40f; a += (a == 0x403 ? 0xc : 1)) {
        pdma_wr(qts, S, a, 0xffffffff);                /* 402, 403, 40f */
        g_assert_cmphex(pdma_rd(qts, S, a), ==, 0);
    }
    g_assert_cmphex(pdma_rd(qts, S, 0x404), ==, 0);
    pdma_wr(qts, S, 0x404, 1);                         /* write to decrement */
    g_assert_cmphex(pdma_rd(qts, S, 0x404), ==, 0xffffffff);
    pdma_wr(qts, S, 0x404, 0xffffffff);
    g_assert_cmphex(pdma_rd(qts, S, 0x404), ==, 0);
    pdma_wr(qts, S, 0x409, 0xffffffff);                /* no such register */
    g_assert_cmphex(pdma_rd(qts, S, 0x409), ==, 0);

    /*
     * RT_ENABLE: ENABLE only with the global enable; PAUSE, FREE R/W; IDLE
     * while globally enabled and stopped; TDOWN: ENABLE clears, TDOWN stays
     */
    pdma_wr(qts, S, 0x408, 0xffffffff);
    g_assert_cmphex(pdma_rd(qts, S, 0x408), ==, 0x60000001);
    pdma_wr(qts, S, 0x408, 0);
    pdma_wr(qts, S, 0x2, 0x80000000);
    g_assert_cmphex(pdma_rd(qts, S, 0x408), ==, 0x2);
    g_assert_cmphex(pdma_rd(qts, S, 0x403), ==, 0x18000000);  /* SPACE */
    pdma_wr(qts, S, 0x408, 0x80000000);
    g_assert_cmphex(pdma_rd(qts, S, 0x408), ==, 0x80000000);
    pdma_wr(qts, S, 0x408, 0xa0000001);
    g_assert_cmphex(pdma_rd(qts, S, 0x408), ==, 0xa0000003);
    g_assert_cmphex(pdma_rd(qts, S, 0x403), ==, 0x38000000);  /* PAUSE */
    pdma_wr(qts, S, 0x408, 0xc0000000);
    g_assert_cmphex(pdma_rd(qts, S, 0x408), ==, 0x40000002);
    pdma_wr(qts, S, 0x408, 0x80000000);
    g_assert_cmphex(pdma_rd(qts, S, 0x408), ==, 0x80000000);

    /* a one-to-zero transition of the global ENABLE resets the channel */
    pdma_wr(qts, S, 0x400, 0xffffffff);
    g_assert_cmphex(pdma_rd(qts, S, 0x400), ==, 0xc7000fff);
    pdma_wr(qts, S, 0x2, 0);
    g_assert_cmphex(pdma_rd(qts, S, 0x400), ==, 0);
    g_assert_cmphex(pdma_rd(qts, S, 0x401), ==, 0);
    g_assert_cmphex(pdma_rd(qts, S, 0x405), ==, 0);
    g_assert_cmphex(pdma_rd(qts, S, 0x406), ==, 0x76543210);
    g_assert_cmphex(pdma_rd(qts, S, 0x407), ==, 0xfedcba98);
    g_assert_cmphex(pdma_rd(qts, S, 0x408), ==, 0);

    /* destination thread: no 0x401 / 0x40f, FLUSH R/W, TDOWN */
    pdma_wr(qts, D, 0x401, 0xffffffff);
    g_assert_cmphex(pdma_rd(qts, D, 0x401), ==, 0);
    g_assert_cmphex(pdma_rd(qts, D, 0x40f), ==, 0);
    pdma_wr(qts, D, 0x400, 0xffffffff);
    g_assert_cmphex(pdma_rd(qts, D, 0x400), ==, 0xc7000fff);
    pdma_wr(qts, D, 0x408, 0x80000000);
    g_assert_cmphex(pdma_rd(qts, D, 0x408), ==, 0);
    pdma_wr(qts, D, 0x2, 0x80000000);
    pdma_wr(qts, D, 0x408, 0xffffffff & ~(1U << 30));
    g_assert_cmphex(pdma_rd(qts, D, 0x408), ==, 0xb0000001);
    g_assert_cmphex(pdma_rd(qts, D, 0x403), ==, 0x60000000);  /* FLUSH, PAUSE */
    pdma_wr(qts, D, 0x408, 0xc0000000);
    g_assert_cmphex(pdma_rd(qts, D, 0x408), ==, 0x40000002);
    /* the neighbour channels kept their reset state */
    g_assert_cmphex(pdma_rd(qts, D + 1, 0x400), ==, 0);
    g_assert_cmphex(pdma_rd(qts, S - 1, 0x408), ==, 0);

    /* a system reset: the registers at their reset values */
    pdma_wr(qts, S, 0x400, 0x83000010);
    qtest_system_reset(qts);
    g_assert_cmphex(pdma_rd(qts, S, 0x400), ==, 0);
    g_assert_cmphex(pdma_rd(qts, D, 0x400), ==, 0);
    g_assert_cmphex(pdma_rd(qts, D, 0x408), ==, 0);
    qtest_quit(qts);
}

/*
 * One PSI-L configuration network (TRM 5.5.26.2.2: "The configuration
 * proxy in each subsystem can configure any endpoint in the map on either
 * subsystem"): the MCU proxy reaches a MAIN PDMA thread and a MAIN UDMAP
 * channel thread, the MAIN proxy an MCU UDMAP channel thread; a thread in
 * neither NAVSS still times out.
 */
static uint32_t cfg_xfer(QTestState *qts, uint64_t proxy, uint16_t thread,
                         uint16_t addr, bool wr, uint32_t val, bool *tout)
{
    uint32_t a;

    qtest_writel(qts, proxy + 0x104, (0xfU << 28) | addr);
    qtest_writel(qts, proxy + 0x108, val);
    qtest_writel(qts, proxy + 0x100, (wr ? 2U << 30 : 3U << 30) | thread);
    a = qtest_readl(qts, proxy + 0x100);
    g_assert_false(a & (1U << 31));
    *tout = a & (1U << 29);
    return qtest_readl(qts, proxy + 0x140);
}

static void test_psil_cross_navss(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    bool to;

    cfg_xfer(qts, MCU_PSILCFG, 0x4700, 0x400, true, 0xffffffff, &to);
    g_assert_false(to);
    g_assert_cmphex(cfg_xfer(qts, MCU_PSILCFG, 0x4700, 0x400, false, 0, &to),
                    ==, 0xc7000fff);
    g_assert_false(to);
    g_assert_cmphex(cfg_xfer(qts, PSILCFG, 0x4700, 0x400, false, 0, &to),
                    ==, 0xc7000fff);
    g_assert_false(to);
    /* a MAIN UDMAP Rx channel thread's capabilities from the MCU proxy */
    g_assert_cmphex(cfg_xfer(qts, MCU_PSILCFG, 0x9000, 0x40, false, 0, &to),
                    ==, 0x02000007);
    g_assert_false(to);
    /* an MCU UDMAP Tx channel thread's pairing register from MAIN */
    cfg_xfer(qts, PSILCFG, 0x6000, 0x0, true, 0x0200e000, &to);
    g_assert_false(to);
    g_assert_cmphex(cfg_xfer(qts, MCU_PSILCFG, 0x6000, 0x0, false, 0, &to),
                    ==, 0x0200e000);
    g_assert_false(to);
    cfg_xfer(qts, PSILCFG, 0x6000, 0x0, true, 0, &to);
    /* no thread anywhere */
    cfg_xfer(qts, MCU_PSILCFG, 0x0f00, 0x0, false, 0, &to);
    g_assert_true(to);
    g_assert_cmphex(qtest_readl(qts, MCU_PSILCFG + 0x10) >> 31, ==, 1);
    qtest_quit(qts);
}

/*
 * A ring monitor's event (src_index 1024 + monitor; TI PDK udma_event.c
 * adds TISCI_RINGACC0_MON_IRQ_SRC_IDX_START, 1024): host 12 holds
 * monitors 0-2 of NAVSS0_RINGACC_0 (TI's rm-cfg); TI's ETHFW maps its
 * monitor 13 so. The INTA map is made and undone; another host's monitor
 * and the error OES (2048) are no sources of host 12's.
 */
static void test_ring_monitor_event(void)
{
    QTestState *qts = start();

    g_assert_true(event_map(qts, RM_IRQ_SET, 315, 1024 + 1, 321, 56, 56, 0));
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 56), ==, 56 << 8);
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 1024 + 1, 321, 56, 56,
                             0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 1024 + 3, 321, 57, 57, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, 315, 2048, 321, 57, 57, 0));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, 315, 1024 + 1, 321, 56, 56,
                            0));
    g_assert_cmphex(qtest_readq(qts, 0x30940000 + 8 * 56), ==, 0);
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, 315, 1024 + 1, 321, 56,
                             56, 0));
    qtest_quit(qts);
}

/*
 * Ring tracing (TRM 10.2.4.2.5.7, Tables 10-122 to 10-124; GCFG TRACE_CTL
 * 31 EN, 30 ALL_QUEUES, 29 MSG, 15:0 QUEUE): the message each push, pop
 * and peek makes, read back through the device's "trace-last" and
 * "trace-count" properties (TI's trace goes to the debug subsystem).
 */
#define RA_PATH             "/machine/soc/main-ringacc"
#define TRACE_CTL           (RA_GCFG + 0x10)

static char *trace_last(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': 'trace-last' } }",
                         RA_PATH);
    char *v = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return v;
}

static uint32_t trace_count(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': 'trace-count' } }",
                         RA_PATH);
    uint32_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static void assert_trace(QTestState *qts, uint32_t count, const char *want)
{
    g_autofree char *got = trace_last(qts);

    g_assert_cmpuint(trace_count(qts), ==, count);
    g_assert_cmpstr(got, ==, want);
}

static void test_ring_trace(void)
{
    QTestState *qts = start();

    /* Reset 0: off; the register's fields, reserved 28:16 read 0. */
    g_assert_cmphex(qtest_readl(qts, TRACE_CTL), ==, 0);
    qtest_writel(qts, TRACE_CTL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, TRACE_CTL), ==, 0xe000ffff);
    qtest_writel(qts, TRACE_CTL, 0);

    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 878, DDR, 16,
                           RING_MSG, 1));
    g_assert_true(ring_cfg(qts, RING_CFG_ALL, DEV_RINGACC, 879, DDR + 0x1000,
                           16, RING_MSG, 1));

    /* EN clear: nothing traced. */
    push_tail(qts, 878, 0x1111);
    pop_head(qts, 878);
    assert_trace(qts, 0, "");

    /* EN, queue 878, no MSG: header (msgtype 15:9, 0x009) and queue word. */
    qtest_writel(qts, TRACE_CTL, 0x80000000 | 878);
    push_tail(qts, 878, 0x1122334455667788ULL);
    assert_trace(qts, 1, "00000209 0000036e");
    /* Another queue is not traced while ALL_QUEUES is clear. */
    push_tail(qts, 879, 0x99);
    assert_trace(qts, 1, "00000209 0000036e");
    /* Push to head: word 2 bit 31. */
    qtest_writeq(qts, RA_FIFO(878) + FIFO_HEAD + 0x1f8, 0x55);
    assert_trace(qts, 2, "00000209 8000036e");
    /* Peek (msgtype 3), pop (2). */
    g_assert_cmphex(qtest_readq(qts, RA_FIFO(878) + FIFO_PEEK + 0x1f8), ==,
                    0x55);
    assert_trace(qts, 3, "00000609 0000036e");
    pop_head(qts, 878);
    assert_trace(qts, 4, "00000409 0000036e");
    pop_head(qts, 878);
    assert_trace(qts, 5, "00000409 0000036e");
    /* Empty pop and empty peek: word 2 bit 31. */
    pop_head(qts, 878);
    assert_trace(qts, 6, "00000409 8000036e");
    qtest_readq(qts, RA_FIFO(878) + FIFO_PEEK + 0x1f8);
    assert_trace(qts, 7, "00000609 8000036e");

    /* MSG: the message data follows, low word first. */
    qtest_writel(qts, TRACE_CTL, 0xa0000000 | 878);
    push_tail(qts, 878, 0xaabbccdd00112233ULL);
    assert_trace(qts, 8, "00000209 0000036e 00112233 aabbccdd");
    pop_head(qts, 878);
    assert_trace(qts, 9, "00000409 0000036e 00112233 aabbccdd");

    /* ALL_QUEUES: ring 879's pop is traced, QUEUE ignored. */
    qtest_writel(qts, TRACE_CTL, 0xc0000000 | 878);
    g_assert_cmphex(pop_head(qts, 879), ==, 0x99);
    assert_trace(qts, 10, "00000409 0000036f");

    /* Off again; the device reset clears TRACE_CTL. */
    qtest_writel(qts, TRACE_CTL, 0);
    push_tail(qts, 878, 1);
    assert_trace(qts, 10, "00000409 0000036f");
    qtest_writel(qts, TRACE_CTL, 0x80000000);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, TRACE_CTL), ==, 0);
    qtest_quit(qts);
}

/*
 * NAVSS0_TIMERMGR_0/1 (317, 318) as event sources whose OES the host
 * programs: TI's RM lists both in evt_rt_srcs and has no OES handler for
 * them (PDK rm_pm_hal rm_irq.c irq_vint_map()), so the map lands in the
 * INTA (IMAP, the VINT's enable bit) and no OES_EVENTIDX_j is written;
 * TI's PDK UDMA driver sends a DRU channel's TR event map with src_id 317
 * and src_index 0 (udma_soc.c devIdDummyEvtSrc, udma_event.c
 * l.1073-1080). Several events share the source, the host's ranges still
 * hold; RELEASE removes the map.
 */
#define DEV_TIMERMGR0       317
#define DEV_TIMERMGR1       318
#define IMAP(e)             (0x30940000ULL + 8ULL * (e))
#define TM0_OES(n)          (0x30f00000ULL + 4ULL * (n))

static void test_timermgr_source(void)
{
    QTestState *qts = start();

    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_INTA, 60,
                            100, 0));
    g_assert_cmphex(qtest_readq(qts, IMAP(100)), ==, 60 << 8);
    g_assert_cmphex(qtest_readq(qts, VINT(60) + ENABLE_SET), ==, 1);
    /* a second DRU channel's event on the same source and index */
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_INTA, 60,
                            101, 1));
    g_assert_cmphex(qtest_readq(qts, IMAP(101)), ==, (60 << 8) | 1);
    g_assert_cmphex(qtest_readq(qts, VINT(60) + ENABLE_SET), ==, 3);
    /* the same event twice; outside the host's VINTs, events; bit 64 */
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_INTA,
                             61, 100, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_INTA,
                             55, 102, 0));
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_INTA,
                             60, 55, 2));
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_INTA,
                             60, 102, 64));
    /* the MCU INTA's events are not host 12's */
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_MCU_INTA,
                             60, 16406, 2));
    /*
     * the OES-only form: TI's RM checks global_event and writes no OES
     * (the host programs TIMERMGR's OES_EVENTIDX_j itself)
     */
    g_assert_true(manage_irq(qts, RM_IRQ_SET, 0x10, DEV_TIMERMGR0, 3, 0, 0,
                             0, 0, 102, 0));
    g_assert_cmphex(qtest_readl(qts, TM0_OES(3)), ==, 0xffff);
    g_assert_true(manage_irq(qts, RM_IRQ_RELEASE, 0x10, DEV_TIMERMGR0, 3, 0,
                             0, 0, 0, 102, 0));
    /* an event outside the host's: NAK */
    g_assert_false(manage_irq(qts, RM_IRQ_SET, 0x10, DEV_TIMERMGR0, 3, 0, 0,
                              0, 0, 55, 0));
    /* TIMERMGR_1 alike (evt_rt_srcs), any src_index */
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR1, 5, DEV_INTA, 61,
                            102, 3));
    g_assert_cmphex(qtest_readq(qts, IMAP(102)), ==, (61 << 8) | 3);

    /* RELEASE: a map that is not so NAKs; the right one clears it */
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, DEV_TIMERMGR0, 0, DEV_INTA,
                             60, 100, 1));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_TIMERMGR0, 0, DEV_INTA,
                            60, 100, 0));
    g_assert_cmphex(qtest_readq(qts, VINT(60) + ENABLE_SET), ==, 2);
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, DEV_TIMERMGR0, 0, DEV_INTA,
                             60, 100, 0));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_TIMERMGR0, 0, DEV_INTA,
                            60, 101, 1));
    g_assert_cmphex(qtest_readq(qts, VINT(60) + ENABLE_SET), ==, 0);
    /* event 100 is free again */
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 0, DEV_INTA, 62,
                            100, 4));
    g_assert_cmphex(qtest_readq(qts, IMAP(100)), ==, (62 << 8) | 4);
    /* a device that is no event source still NAKs */
    g_assert_false(event_map(qts, RM_IRQ_SET, 316, 0, DEV_INTA, 63, 103, 0));
    qtest_quit(qts);
}

/*
 * The Timer Manager's OES path end to end: the host maps the event in
 * NAVSS0_MODSS_INTA_0 (310) through TISCI with src_id 317 (TI's RM makes
 * the INTA map only, rm_irq.c irq_vint_map()), writes OES_EVENTIDX_j
 * itself (TRM 11.2.2.6), and an expiring timer sets the VINT status bit
 * (TRM 10.2.7.1.3: MODSS_INTA0 takes TIMER_MGR0's events); a disable
 * sends the event down (11.2.2.5). TIMERMGR_1 goes to MODSS_INTA_1.
 */
#define DEV_MODSS_INTA0     310
#define DEV_MODSS_INTA1     311
#define MODSS0_VINT(v)      (0x33c00000ULL + 0x1000ULL * (v))
#define MODSS1_VINT(v)      (0x33c40000ULL + 0x1000ULL * (v))
#define TM_CFG(i)           (0x30e80000ULL + 0x1000ULL * (i))
#define TM_OES(i, n)        (0x30f00000ULL + 0x1000ULL * (i) + 4ULL * (n))
#define TM_TIMERS(i)        (0x32200000ULL + 0x40000ULL * (i))
#define TM_SETUP(i, n)      (TM_TIMERS(i) + 0x1000ULL * ((n) >> 4) + \
                             0x100ULL * ((n) & 15))
#define TM_CONTROL(i, n)    (TM_SETUP(i, n) + 4)
#define TM_TICK_NS          5   /* 200 MHz EON_TICK_EVT */

static void test_timermgr_oes_route(void)
{
    QTestState *qts = start();

    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR0, 7,
                            DEV_MODSS_INTA0, 2, 20480 + 9, 5));
    /* the firmware left the OES alone */
    g_assert_cmphex(qtest_readl(qts, TM_OES(0, 7)), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, MODSS0_VINT(2) + ENABLE_SET), ==,
                    1 << 5);
    qtest_writel(qts, TM_OES(0, 7), 20480 + 9);
    qtest_writel(qts, TM_SETUP(0, 7), 10);
    qtest_writel(qts, TM_CONTROL(0, 7), 1);
    qtest_writel(qts, TM_CFG(0) + 4, 0x7ff);
    qtest_clock_step(qts, 10 * TM_TICK_NS);
    g_assert_cmphex(qtest_readq(qts, MODSS0_VINT(2) + STATUS_SET), ==, 0);
    qtest_clock_step(qts, TM_TICK_NS);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 7)), ==, 5);
    g_assert_cmphex(qtest_readq(qts, MODSS0_VINT(2) + STATUS_SET), ==,
                    1 << 5);
    /* disable: event down clears the bit */
    qtest_writel(qts, TM_CONTROL(0, 7), 0);
    g_assert_cmphex(qtest_readq(qts, MODSS0_VINT(2) + STATUS_SET), ==, 0);

    /* an AUTO_RESET timer sends its event every period */
    qtest_writel(qts, TM_SETUP(0, 7), 20);
    qtest_writel(qts, TM_CONTROL(0, 7), 0x103);
    for (int i = 0; i < 3; i++) {
        qtest_clock_step(qts, 21 * TM_TICK_NS);
        g_assert_cmphex(qtest_readq(qts, MODSS0_VINT(2) + STATUS_SET), ==,
                        1 << 5);
        qtest_writeq(qts, MODSS0_VINT(2) + STATUS_CLEAR, 1 << 5);
        g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 7)), ==, 0x105);
    }
    /* a touch clears the expiry and the event */
    qtest_clock_step(qts, 21 * TM_TICK_NS);
    qtest_writel(qts, TM_CONTROL(0, 7), 0x103);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 7)), ==, 0x101);
    g_assert_cmphex(qtest_readq(qts, MODSS0_VINT(2) + STATUS_SET), ==, 0);

    /* TIMERMGR_1 reaches MODSS_INTA_1 only */
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR1, 0,
                            DEV_MODSS_INTA1, 4, 22528 + 1, 0));
    qtest_writel(qts, TM_OES(1, 0), 22528 + 1);
    qtest_writel(qts, TM_SETUP(1, 0), 0);
    qtest_writel(qts, TM_CONTROL(1, 0), 1);
    qtest_writel(qts, TM_CFG(1) + 4, 0x7ff);
    qtest_clock_step(qts, TM_TICK_NS);
    g_assert_cmphex(qtest_readq(qts, MODSS1_VINT(4) + STATUS_SET), ==, 1);
    /* an event number of another INTA's range goes nowhere */
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_TIMERMGR1, 1, DEV_INTA, 60,
                            100, 0));
    qtest_writel(qts, TM_OES(1, 1), 100);
    qtest_writel(qts, TM_SETUP(1, 1), 0);
    qtest_writel(qts, TM_CONTROL(1, 1), 1);
    qtest_clock_step(qts, TM_TICK_NS);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(1, 1)), ==, 5);
    g_assert_cmphex(qtest_readq(qts, VINT(60) + STATUS_SET), ==, 0);
    /* RELEASE leaves the OES as the host wrote it */
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_TIMERMGR1, 0,
                            DEV_MODSS_INTA1, 4, 22528 + 1, 0));
    g_assert_cmphex(qtest_readl(qts, TM_OES(1, 0)), ==, 22528 + 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-navss/psil-cross-navss", test_psil_cross_navss);
    qtest_add_func("/ti-k3-navss/inta", test_inta);
    qtest_add_func("/ti-k3-navss/event-map-naks", test_event_map_naks);
    qtest_add_func("/ti-k3-navss/oes-only", test_oes_only);
    qtest_add_func("/ti-k3-navss/ring-monitor-event",
                   test_ring_monitor_event);
    qtest_add_func("/ti-k3-navss/event-map-ring-owner",
                   test_event_map_ring_owner);
    qtest_add_func("/ti-k3-navss/timermgr-event-source",
                   test_timermgr_source);
    qtest_add_func("/ti-k3-navss/timermgr-oes-route",
                   test_timermgr_oes_route);
    qtest_add_func("/ti-k3-navss/ring-message", test_ring_message);
    qtest_add_func("/ti-k3-navss/ring-cfg-resets", test_ring_cfg_resets);
    qtest_add_func("/ti-k3-navss/ring-doorbell", test_ring_doorbell);
    qtest_add_func("/ti-k3-navss/mcu-ring", test_mcu_ring);
    qtest_add_func("/ti-k3-navss/ring-mcu-inta", test_ring_mcu_inta);
    qtest_add_func("/ti-k3-navss/ring-regs", test_ring_regs);
    qtest_add_func("/ti-k3-navss/ring-trace", test_ring_trace);
    qtest_add_func("/ti-k3-navss/psil-pdma-regs", test_psil_pdma_regs);
    qtest_add_func("/ti-k3-navss/pdma-thread-regs", test_pdma_thread_regs);
    return g_test_run();
}
