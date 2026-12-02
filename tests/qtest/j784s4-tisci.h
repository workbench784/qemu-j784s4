/*
 * TISCI requests over the j784s4-evm secure proxy, for qtests
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Thread 13 host-to-firmware, 11 firmware-to-host, host 12 (A72_2), as
 * j784s4-evm-test.c uses them; message layout from ti-dmsc-j784s4-test.c.
 */
#ifndef J784S4_TISCI_H
#define J784S4_TISCI_H

#include "qemu/bswap.h"
#include "libqtest.h"

#define TISCI_SP_TARGET(t)  (0x32c00000ULL + (t) * 0x1000)
#define TISCI_SP_RT(t)      (0x32400000ULL + (t) * 0x1000)
#define TISCI_TX            13
#define TISCI_RX            11
#define TISCI_MSG_BYTES     60
#define TISCI_SET_PARENT    0x0102
#define TISCI_GET_PARENT    0x0103
#define TISCI_SET_FREQ      0x010c
#define TISCI_QUERY_FREQ    0x010d
#define TISCI_GET_FREQ      0x010e

/*
 * Send a request with header flags AOP | @flags, return the response's
 * flags word; @resp gets the rest.
 */
static inline uint32_t tisci_xfer_flags(QTestState *qts, uint8_t *req,
                                        uint8_t *resp, uint32_t flags)
{
    static uint8_t seq;

    req[2] = 12;
    req[3] = ++seq;
    stl_le_p(&req[4], (1U << 1) | flags); /* AOP */
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        qtest_writel(qts, TISCI_SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, TISCI_SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, TISCI_SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        stl_le_p(&resp[4 * i],
                 qtest_readl(qts, TISCI_SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmpuint(resp[3], ==, req[3]);
    return ldl_le_p(&resp[4]);
}

static inline uint32_t tisci_xfer(QTestState *qts, uint8_t *req,
                                  uint8_t *resp)
{
    return tisci_xfer_flags(qts, req, resp, 0);
}

/* SET_DEVICE @state (0 off, 1 retention, 2 on); true on ACK. */
static inline bool tisci_set_device(QTestState *qts, uint32_t dev,
                                    uint8_t state)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], 0x0200);
    stl_le_p(&req[8], dev);
    req[16] = state;
    return tisci_xfer(qts, req, resp) & (1U << 1);
}

/* SET_CLOCK @state (0 unreq, 1 auto, 2 req) with header @flags. */
static inline bool tisci_set_clock(QTestState *qts, uint32_t dev,
                                   uint8_t clk, uint8_t state,
                                   uint32_t flags)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], 0x0100);
    stl_le_p(&req[8], dev);
    req[12] = clk;
    req[13] = state;
    return tisci_xfer_flags(qts, req, resp, flags) & (1U << 1);
}

/* SET_CLOCK_PARENT; true on ACK. */
static inline bool tisci_set_parent(QTestState *qts, uint32_t dev,
                                    uint8_t clk, uint8_t parent)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], TISCI_SET_PARENT);
    stl_le_p(&req[8], dev);
    req[12] = clk;
    req[13] = parent;
    return tisci_xfer(qts, req, resp) & (1U << 1);
}

/*
 * SET_FREQ (or with TISCI_QUERY_FREQ, QUERY_FREQ) of [@min, @max] near
 * @target; true on ACK, *@rate the QUERY_FREQ answer (may be NULL).
 */
static inline bool tisci_freq(QTestState *qts, uint16_t type, uint32_t dev,
                              uint8_t clk, uint64_t min, uint64_t target,
                              uint64_t max, uint64_t *rate)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];
    bool ack;

    stw_le_p(&req[0], type);
    stl_le_p(&req[8], dev);
    stq_le_p(&req[12], min);
    stq_le_p(&req[20], target);
    stq_le_p(&req[28], max);
    req[36] = clk;
    stl_le_p(&req[37], clk);
    ack = tisci_xfer(qts, req, resp) & (1U << 1);
    if (rate) {
        *rate = ldq_le_p(&resp[8]);
    }
    return ack;
}

/* GET_FREQ (asserts the ACK); with TISCI_GET_PARENT, the parent. */
static inline uint64_t tisci_get(QTestState *qts, uint16_t type,
                                 uint32_t dev, uint8_t clk)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], type);
    stl_le_p(&req[8], dev);
    req[12] = clk;
    stl_le_p(&req[13], clk);
    g_assert_true(tisci_xfer(qts, req, resp) & (1U << 1));
    return type == TISCI_GET_FREQ ? ldq_le_p(&resp[8]) : resp[8];
}

#endif
