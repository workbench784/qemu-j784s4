/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: J784S4 R5FSS behaviours of TRM SPRUJ52E 6.3.2.6 to 6.3.2.12
 * (VIM, RAT, memory view) that no other case shows, written from TI's text
 * (TRM 6.3.2 on; QEMU's Arm core takes
 * the exceptions).
 *
 * The VIM and RAT are private to their core (TRM Tables 6-27, 6-72), so the
 * MCU R5FSS0 core 0 runs a small agent under TCG, booted as the R5 boot
 * loader (tiboot3=, a synthetic image): it waits on a mailbox in MCU MSRAM
 * and does one load or store in its own view per command, or unmasks IRQ
 * and FIQ in the CPSR. The cases that look at the VIM's outputs intercept
 * them (sysbus IRQ 0 = the core's IRQ, 1 = its FIQ, hw/intc/ti-k3-vim.c),
 * so the core never takes them; the CPSR keeps IRQ and FIQ masked there.
 *
 * - vec-ram-map (6.3.2.6.4, Figure 6-4): the VIM RAM is the 512 VEC_INT_j
 *   words, interrupt j's vector at base + 4j (base + 7FCh for 511); an
 *   IRQVEC or FIQVEC read fetches the vector of the interrupt it takes.
 * - ecc-sec (6.3.2.6.6): a single-bit error in the vector RAM (forced
 *   through the core's ECC aggregator, RAM ID 27, Table 6-24) is
 *   corrected: the vector load gives the stored vector.
 * - ecc-ded-fiqvec (6.3.2.6.6): on a double-bit error R5FSS_VIM_DEDVEC is
 *   the vector FIQVEC gives too; ACTFIQ keeps the FIQ's number and
 *   priority (the 6.3.2.6.6 note).
 * - ecc-report (6.3.2.6.6): the vector load that meets the forced error is
 *   reported by the core's ECC aggregator: a double-bit error sets
 *   DED_STATUS_REG0 RAM 27 (not the SEC one), whose
 *   uncorrected level reaches MCU_ESM0 (event 33); a single-bit one the
 *   same on the corrected side; nothing at the injection itself.
 * - pulse-again (6.3.2.6.9.1 step 3a): a pulse source cleared at the VIM
 *   can pulse again and the VIM takes it as a new interrupt.
 * - irqvec-mask (6.3.2.6.9.2 steps 1a and 4a): reading IRQVEC masks the
 *   IRQs of equal or lower priority and de-asserts IRQn; a higher one
 *   asserts it again; writing IRQVEC clears the mask and the pending IRQs
 *   are evaluated again.
 * - fiqvec-mask (6.3.2.6.9.4 steps 1a and 4a): the same for FIQVEC/FIQn.
 * - pop-restores-number (6.3.2.6.5): a higher-priority interrupt arriving
 *   while one is active asserts the line and shows in PRIIRQ/PRIFIQ, but
 *   ACTIRQ/ACTFIQ keep the active one until the CPU takes the new one (vector
 *   read); after the new one's vector write (the pop) ACTIRQ/ACTFIQ give the
 *   earlier one's number and priority again, while IRQVEC/FIQVEC give no
 *   vector for it (it masks itself): software reads VEC_INT_j by that number.
 *   For IRQs and for FIQs.
 * - fiq-no-mask (6.3.2.6.9.5): picking the FIQ without an FIQVEC read
 *   (PRIFIQ, FIQGSTS, FIQSTS_j) leaves ACTFIQ invalid and masks nothing.
 * - fiq-before-irq (6.3.2.6.3): FIQs have priority over IRQs: an IRQ of
 *   VIM priority 0 and an FIQ of priority 15, both pending, unmasked in
 *   the CPSR at once: the core takes the FIQ first.
 * - rat-bypass (6.3.2.9): only main memory interface transactions go
 *   through the RAT: enabled regions over the ATCM, the BTCM and the VIM
 *   leave those accesses where they were; a region over 0x60000000 (main
 *   interface) translates.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define SBL_ADDR            0x41c00000
#define MBOX                (SBL_ADDR + 0x400)
#define MB_CMD              0x00
#define MB_ADDR             0x04
#define MB_VAL              0x08
#define MB_RES              0x0c
#define MB_ALIVE            0x10
#define MB_SEQ              0x20
#define MB_IRQ_SEQ          0x24
#define MB_IRQ_VEC          0x28
#define MB_FIQ_SEQ          0x2c
#define MB_FIQ_VEC          0x30
#define ALIVE               0xa11e

enum { CMD_LDR = 1, CMD_STR = 2, CMD_CPSIE_IF = 3 };

/* The MCU R5FSS0 core 0's VIM and RAT, in its own view (TRM 6.3.3, 6.3.4) */
#define VIM                 0x40f80000u
#define VIM_PRIIRQ          0x008
#define VIM_PRIFIQ          0x00c
#define VIM_FIQGSTS         0x014
#define VIM_IRQVEC          0x018
#define VIM_FIQVEC          0x01c
#define VIM_ACTIRQ          0x020
#define VIM_ACTFIQ          0x024
#define VIM_DEDVEC          0x030
#define VIM_RAW(g)          (0x400 + 0x20 * (g))
#define VIM_STS(g)          (0x404 + 0x20 * (g))
#define VIM_EN_SET(g)       (0x408 + 0x20 * (g))
#define VIM_FIQSTS(g)       (0x414 + 0x20 * (g))
#define VIM_INTMAP(g)       (0x418 + 0x20 * (g))
#define VIM_PRI(n)          (0x1000 + 4 * (n))
#define VIM_VEC(n)          (0x2000 + 4 * (n))
#define VALID               (1u << 31)
#define VIM_PATH            "/machine/soc/mcu-r5f0-vim"
#define LINE_IRQ            0
#define LINE_FIQ            1

#define RAT                 0x40f90000u
#define RAT_CTRL(j)         (0x20 + 0x10 * (j))
#define RAT_BASE(j)         (0x24 + 0x10 * (j))
#define RAT_TRANS_L(j)      (0x28 + 0x10 * (j))
#define RAT_TRANS_U(j)      (0x2c + 0x10 * (j))
#define RAT_EN              (1u << 31)

/* MCU R5FSS0 core 0's ECC aggregator (TRM 12.10.6), VIM RAM = RAM ID 27 */
#define MCU_R5_ECC0         0x40080000
#define ECC_RAM_VIM         27
#define ECC_CTRL_BASE       0x07    /* ECC_ENABLE, ECC_CHECK, ENABLE_RMW */
#define ECC_FORCE_SEC       0x08
#define ECC_FORCE_DED       0x10

/* The core's TCMs in the SoC map (TRM Table 2-1) */
#define MCU_C0_ATCM         0x41000000
#define MCU_C0_BTCM         0x41010000
#define DDR_T               0x90000000ULL

#define A_MOVW(rd, v)       (0xe3000000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_MOVT(rd, v)       (0xe3400000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_LDR(rt, rn, off)  (0xe5900000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_STR(rt, rn, off)  (0xe5800000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_DSB               0xf57ff04f
#define A_ERET_IRQ          0xe25ef004      /* subs pc, lr, #4 */

/*
 * The agent (ARM state). r5 = MBOX; the IRQ and FIQ handlers count the
 * order they ran in, acknowledge through IRQVEC/FIQVEC, disable their
 * group (IRQ: group 0, FIQ: group 1) and end with an IRQVEC/FIQVEC write.
 */
#define HANDLER(seq, vec, en_clr) \
        A_MOVW(8, MBOX & 0xffff), A_MOVT(8, MBOX >> 16), \
        A_LDR(9, 8, MB_SEQ), 0xe2899001 /* add r9, r9, #1 */, \
        A_STR(9, 8, MB_SEQ), A_STR(9, 8, seq), \
        A_MOVW(10, VIM & 0xffff), A_MOVT(10, VIM >> 16), \
        A_LDR(11, 10, vec), A_STR(11, 8, (seq) + 4), \
        0xe3e0c000 /* mvn r12, #0 */, A_STR(12, 10, en_clr), \
        A_STR(12, 10, vec), A_DSB, A_ERET_IRQ

#define IRQ_HANDLER         0x60
#define FIQ_HANDLER         0xa0

static const uint32_t agent[] = {
    A_MOVW(5, MBOX & 0xffff), A_MOVT(5, MBOX >> 16),
    A_MOVW(1, ALIVE), A_STR(1, 5, MB_ALIVE),
    A_LDR(1, 5, MB_CMD),                    /* 0x10 loop */
    0xe3510000,                             /* cmp r1, #0 */
    0x0afffffc,                             /* beq loop */
    A_LDR(2, 5, MB_ADDR),
    A_LDR(3, 5, MB_VAL),
    0xe3510001,                             /* cmp r1, #1 */
    0x05923000,                             /* ldreq r3, [r2] */
    0xe3510002,                             /* cmp r1, #2 */
    0x05823000,                             /* streq r3, [r2] */
    0xe3510003,                             /* cmp r1, #3 */
    0x1a000000,                             /* bne 0x40 */
    0xf10800c0,                             /* cpsie if */
    A_STR(3, 5, MB_RES),                    /* 0x40 */
    A_DSB,
    0xe3a01000,                             /* mov r1, #0 */
    A_STR(1, 5, MB_CMD),
    0xeaffffee,                             /* b loop */
    0, 0, 0,                                /* 0x54 */
    HANDLER(MB_IRQ_SEQ, VIM_IRQVEC, 0x40c), /* 0x60: EN_CLR_0 */
    0,                                      /* 0x9c */
    HANDLER(MB_FIQ_SEQ, VIM_FIQVEC, 0x42c), /* 0xa0: EN_CLR_1 */
};

/* A DER element: tag, definite length, content. */
static void der(GByteArray *out, uint8_t tag, const uint8_t *data,
                size_t len)
{
    uint8_t hdr[6] = { tag };
    size_t n = 1;

    if (len < 0x80) {
        hdr[n++] = len;
    } else {
        hdr[n++] = 0x82;
        hdr[n++] = len >> 8;
        hdr[n++] = len;
    }
    g_byte_array_append(out, hdr, n);
    g_byte_array_append(out, data, len);
}

static void der_int(GByteArray *out, uint32_t v)
{
    uint8_t b[5] = { 0, v >> 24, v >> 16, v >> 8, v };

    der(out, 0x02, b, 5);
}

/*
 * A tiboot3.bin holding only TI's ext_boot_info extension with one
 * component, the R5 boot loader (compType 1, bootCore 16), then its bytes
 * (as tests/qtest/j784s4-r5spl-test.c builds it).
 */
static char *write_tiboot3(const uint8_t *sbl, size_t sbl_len)
{
    static const uint8_t oid[] = {
        0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x09
    };
    g_autoptr(GByteArray) comp = g_byte_array_new();
    g_autoptr(GByteArray) info = g_byte_array_new();
    g_autoptr(GByteArray) infoseq = g_byte_array_new();
    g_autoptr(GByteArray) ext = g_byte_array_new();
    g_autoptr(GByteArray) cert = g_byte_array_new();
    g_autoptr(GError) err = NULL;
    char *path;
    int fd;

    der_int(comp, 1);
    der_int(comp, 16);
    der_int(comp, 0);
    der_int(comp, SBL_ADDR);
    der_int(comp, sbl_len);
    der_int(info, sbl_len);
    der_int(info, 1);
    der(info, 0x30, comp->data, comp->len);
    der(infoseq, 0x30, info->data, info->len);
    der(ext, 0x06, oid, sizeof(oid));
    der(ext, 0x04, infoseq->data, infoseq->len);
    der(cert, 0x30, ext->data, ext->len);
    g_byte_array_append(cert, sbl, sbl_len);

    fd = g_file_open_tmp("j784s4-r5f-vim-XXXXXX.bin", &path, &err);
    g_assert_no_error(err);
    g_assert_cmpint(write(fd, cert->data, cert->len), ==, cert->len);
    close(fd);
    return path;
}

static bool wait_word(QTestState *qts, uint64_t at, uint32_t val)
{
    gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

    while (g_get_monotonic_time() < end) {
        if (qtest_readl(qts, at) == val) {
            return true;
        }
        g_usleep(1000);
    }
    return qtest_readl(qts, at) == val;
}

/* The agent up on MCU R5FSS0 core 0; @lines: intercept the VIM's outputs */
static QTestState *start(bool lines)
{
    uint8_t sbl[sizeof(agent)];
    g_autofree char *path = NULL;
    QTestState *qts;

    for (size_t i = 0; i < ARRAY_SIZE(agent); i++) {
        stl_le_p(sbl + 4 * i, agent[i]);
    }
    g_assert_cmpuint(4 * (FIQ_HANDLER / 4 + 15), ==, sizeof(agent));
    path = write_tiboot3(sbl, sizeof(sbl));
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s "
                      "-accel tcg", path);
    unlink(path);
    if (lines) {
        qtest_irq_intercept_out_named(qts, VIM_PATH, "sysbus-irq");
    }
    g_assert_true(wait_word(qts, MBOX + MB_ALIVE, ALIVE));
    return qts;
}

static uint32_t cmd(QTestState *qts, uint32_t c, uint32_t addr, uint32_t val)
{
    qtest_writel(qts, MBOX + MB_ADDR, addr);
    qtest_writel(qts, MBOX + MB_VAL, val);
    qtest_writel(qts, MBOX + MB_CMD, c);
    g_assert_true(wait_word(qts, MBOX + MB_CMD, 0));
    return qtest_readl(qts, MBOX + MB_RES);
}

/* VIM register read / write in the core's view */
static uint32_t vr(QTestState *qts, uint32_t off)
{
    return cmd(qts, CMD_LDR, VIM + off, 0);
}

static void vw(QTestState *qts, uint32_t off, uint32_t v)
{
    cmd(qts, CMD_STR, VIM + off, v);
}

/* Input @n: priority @pri, IRQ or FIQ, enabled, raised in software (RAW) */
static void vim_raise(QTestState *qts, int n, int pri, bool fiq)
{
    int g = n / 32;
    uint32_t bit = 1u << (n % 32);
    uint32_t map = vr(qts, VIM_INTMAP(g));

    vw(qts, VIM_PRI(n), pri);
    vw(qts, VIM_INTMAP(g), fiq ? map | bit : map & ~bit);
    vw(qts, VIM_EN_SET(g), bit);
    vw(qts, VIM_RAW(g), bit);
}

static void vim_clear(QTestState *qts, int n)
{
    vw(qts, VIM_STS(n / 32), 1u << (n % 32));
}

static uint32_t act(int pri, int n)
{
    return VALID | (pri << 16) | n;
}

static void ecc_inject(QTestState *qts, uint32_t row, uint32_t force)
{
    qtest_writel(qts, MCU_R5_ECC0 + 0x08, ECC_RAM_VIM);
    qtest_writel(qts, MCU_R5_ECC0 + 0x18, row);
    qtest_writel(qts, MCU_R5_ECC0 + 0x14, ECC_CTRL_BASE | force);
}

/* TRM 6.3.2.6.4 and Figure 6-4 */
static void test_vec_ram_map(void)
{
    QTestState *qts = start(false);

    vw(qts, VIM_VEC(0), 0x00001000);
    vw(qts, VIM_VEC(510), 0x00007f80);
    vw(qts, VIM_VEC(511), 0x00007fc0);
    /* the words of Figure 6-4: base + 0h and base + 7FCh */
    g_assert_cmphex(vr(qts, 0x2000), ==, 0x00001000);
    g_assert_cmphex(vr(qts, 0x2000 + 0x7fc), ==, 0x00007fc0);
    g_assert_cmphex(vr(qts, 0x2000 + 0x7f8), ==, 0x00007f80);

    vim_raise(qts, 511, 3, false);
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x00007fc0);
    g_assert_cmphex(vr(qts, VIM_ACTIRQ), ==, act(3, 511));
    vim_clear(qts, 511);
    vw(qts, VIM_IRQVEC, 0);

    vim_raise(qts, 0, 3, false);
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x00001000);
    vim_clear(qts, 0);
    vw(qts, VIM_IRQVEC, 0);

    vim_raise(qts, 510, 7, true);
    g_assert_cmphex(vr(qts, VIM_FIQVEC), ==, 0x00007f80);
    g_assert_cmphex(vr(qts, VIM_ACTFIQ), ==, act(7, 510));
    vim_clear(qts, 510);
    vw(qts, VIM_FIQVEC, 0);
    g_assert_false(vr(qts, VIM_ACTFIQ) & VALID);
    qtest_quit(qts);
}

/* 6.3.2.6.6: single-bit errors corrected; the force reaches the row */
static void test_ecc_sec(void)
{
    QTestState *qts = start(false);

    vw(qts, VIM_VEC(9), 0x00009000);
    vw(qts, VIM_DEDVEC, 0x0000dee0);
    ecc_inject(qts, 9, ECC_FORCE_SEC);
    vim_raise(qts, 9, 4, false);
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x00009000);
    g_assert_cmphex(vr(qts, VIM_ACTIRQ), ==, act(4, 9));
    vim_clear(qts, 9);
    vw(qts, VIM_IRQVEC, 0);
    g_assert_cmphex(vr(qts, VIM_VEC(9)), ==, 0x00009000);
    /* the same row with a double-bit error: the default vector */
    ecc_inject(qts, 9, ECC_FORCE_DED);
    vim_raise(qts, 9, 4, false);
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x0000dee0);
    vim_clear(qts, 9);
    vw(qts, VIM_IRQVEC, 0);
    ecc_inject(qts, 0, 0);
    qtest_quit(qts);
}

/* 6.3.2.6.6: DEDVEC is FIQVEC's vector too; ACTFIQ keeps the FIQ */
static void test_ecc_ded_fiqvec(void)
{
    QTestState *qts = start(false);

    vw(qts, VIM_VEC(41), 0x00004100);
    vw(qts, VIM_DEDVEC, 0x0000ded0);
    ecc_inject(qts, 41, ECC_FORCE_DED);
    vim_raise(qts, 41, 6, true);
    g_assert_cmphex(vr(qts, VIM_FIQVEC), ==, 0x0000ded0);
    g_assert_cmphex(vr(qts, VIM_ACTFIQ), ==, act(6, 41));
    vim_clear(qts, 41);
    vw(qts, VIM_FIQVEC, 0);
    g_assert_false(vr(qts, VIM_ACTFIQ) & VALID);
    /* force off: the stored vector again */
    ecc_inject(qts, 0, 0);
    vim_raise(qts, 41, 6, true);
    g_assert_cmphex(vr(qts, VIM_FIQVEC), ==, 0x00004100);
    vim_clear(qts, 41);
    vw(qts, VIM_FIQVEC, 0);
    qtest_quit(qts);
}

/* 6.3.2.6.6: "Control and reporting are done by the R5FSS ECC aggregator" */
#define ECC_SEC_STATUS0     0x040
#define ECC_DED_STATUS0     0x140
#define ECC_SEC_EN_SET0     0x080
#define ECC_DED_EN_SET0     0x180
#define MCU_ESM0_RAW1       0x40800420u     /* events 32-63 */

static void test_ecc_report(void)
{
    QTestState *qts = start(false);
    uint32_t b27 = 1u << ECC_RAM_VIM;

    qtest_writel(qts, MCU_R5_ECC0 + ECC_DED_EN_SET0, b27);
    qtest_writel(qts, MCU_R5_ECC0 + ECC_SEC_EN_SET0, b27);
    vw(qts, VIM_VEC(10), 0x00001000);
    vw(qts, VIM_DEDVEC, 0x0000dee0);
    ecc_inject(qts, 10, ECC_FORCE_DED);
    /* armed, no load yet: nothing logged */
    g_assert_cmphex(qtest_readl(qts, MCU_R5_ECC0 + ECC_DED_STATUS0), ==, 0);
    vim_raise(qts, 10, 4, false);
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x0000dee0);
    g_assert_cmphex(qtest_readl(qts, MCU_R5_ECC0 + ECC_DED_STATUS0) & b27,
                    ==, b27);
    g_assert_cmphex(qtest_readl(qts, MCU_R5_ECC0 + ECC_SEC_STATUS0) & b27,
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW1) & 2, ==, 2);
    vim_clear(qts, 10);
    vw(qts, VIM_IRQVEC, 0);
    /* a single-bit error: the corrected side */
    ecc_inject(qts, 10, ECC_FORCE_SEC);
    vim_raise(qts, 10, 4, false);
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x00001000);
    g_assert_cmphex(qtest_readl(qts, MCU_R5_ECC0 + ECC_SEC_STATUS0) & b27,
                    ==, b27);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW1) & 1, ==, 1);
    vim_clear(qts, 10);
    vw(qts, VIM_IRQVEC, 0);
    ecc_inject(qts, 0, 0);
    qtest_quit(qts);
}

static void pulse(QTestState *qts, int n)
{
    qtest_set_irq_in(qts, VIM_PATH, NULL, n, 1);
    qtest_set_irq_in(qts, VIM_PATH, NULL, n, 0);
}

/* 6.3.2.6.9.1 step 3a: a pulse after the clears is a new interrupt */
static void test_pulse_again(void)
{
    QTestState *qts = start(true);

    vw(qts, VIM_VEC(7), 0x00000700);
    vw(qts, VIM_PRI(7), 4);
    vw(qts, VIM_EN_SET(0), 1u << 7);
    g_assert_false(qtest_get_irq(qts, LINE_IRQ));
    pulse(qts, 7);
    g_assert_cmphex(vr(qts, VIM_RAW(0)), ==, 1u << 7);
    g_assert_true(qtest_get_irq(qts, LINE_IRQ));
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x00000700);
    g_assert_false(qtest_get_irq(qts, LINE_IRQ));
    vim_clear(qts, 7);                      /* status, then the source */
    vw(qts, VIM_IRQVEC, 0);
    g_assert_cmphex(vr(qts, VIM_RAW(0)), ==, 0);
    g_assert_false(qtest_get_irq(qts, LINE_IRQ));
    pulse(qts, 7);                          /* the source pulses again */
    g_assert_cmphex(vr(qts, VIM_RAW(0)), ==, 1u << 7);
    g_assert_true(qtest_get_irq(qts, LINE_IRQ));
    g_assert_cmphex(vr(qts, VIM_PRIIRQ), ==, act(4, 7));
    g_assert_cmphex(vr(qts, VIM_IRQVEC), ==, 0x00000700);
    g_assert_cmphex(vr(qts, VIM_ACTIRQ), ==, act(4, 7));
    vim_clear(qts, 7);
    vw(qts, VIM_IRQVEC, 0);
    g_assert_false(qtest_get_irq(qts, LINE_IRQ));
    qtest_quit(qts);
}

/*
 * R206-R209, 6.3.2.6.9.2 (IRQ) and 6.3.2.6.9.4 (FIQ), steps 1a and 4a:
 * the vector read masks equal and lower priorities and de-asserts the
 * line, a higher one asserts it again; the vector write ends the mask and
 * the pending ones are evaluated again. The other line stays low.
 */
static void vec_mask(bool fiq)
{
    QTestState *qts = start(true);
    int line = fiq ? LINE_FIQ : LINE_IRQ, other = fiq ? LINE_IRQ : LINE_FIQ;
    uint32_t vec = fiq ? VIM_FIQVEC : VIM_IRQVEC;
    uint32_t pri = fiq ? VIM_PRIFIQ : VIM_PRIIRQ;
    uint32_t actr = fiq ? VIM_ACTFIQ : VIM_ACTIRQ;

    for (int n = 20; n < 24; n++) {
        vw(qts, VIM_VEC(n), 0x100 * n);
    }
    vim_raise(qts, 20, 8, fiq);
    g_assert_true(qtest_get_irq(qts, line));
    g_assert_cmphex(vr(qts, vec), ==, 0x1400);         /* 20 active */
    g_assert_cmphex(vr(qts, actr), ==, act(8, 20));
    g_assert_false(qtest_get_irq(qts, line));          /* de-asserted */
    vim_clear(qts, 20);
    vim_raise(qts, 21, 8, fiq);                         /* equal: masked */
    vim_raise(qts, 23, 12, fiq);                        /* lower: masked */
    g_assert_cmphex(vr(qts, VIM_STS(0)), ==, (1u << 21) | (1u << 23));
    g_assert_false(qtest_get_irq(qts, line));
    vim_raise(qts, 22, 2, fiq);                         /* higher */
    g_assert_true(qtest_get_irq(qts, line));
    g_assert_cmphex(vr(qts, pri), ==, act(2, 22));
    g_assert_cmphex(vr(qts, vec), ==, 0x1600);         /* nested */
    g_assert_cmphex(vr(qts, actr), ==, act(2, 22));
    g_assert_false(qtest_get_irq(qts, line));
    vim_clear(qts, 22);
    vw(qts, vec, 0);                                    /* end of 22 */
    g_assert_cmphex(vr(qts, actr), ==, act(8, 20));
    vw(qts, vec, 0);                                    /* end of 20 */
    g_assert_false(vr(qts, actr) & VALID);
    g_assert_true(qtest_get_irq(qts, line));           /* evaluated again */
    g_assert_cmphex(vr(qts, pri), ==, act(8, 21));
    g_assert_cmphex(vr(qts, vec), ==, 0x1500);
    vim_clear(qts, 21);
    vw(qts, vec, 0);
    g_assert_cmphex(vr(qts, pri), ==, act(12, 23));
    vim_clear(qts, 23);
    g_assert_false(qtest_get_irq(qts, line));
    g_assert_false(qtest_get_irq(qts, other));
    qtest_quit(qts);
}

static void test_irqvec_mask(void)
{
    vec_mask(false);
}

static void test_fiqvec_mask(void)
{
    vec_mask(true);
}

/* 6.3.2.6.5: the pop restores the number, not the vector */
static void pop_case(QTestState *qts, bool fiq)
{
    uint32_t vec = fiq ? VIM_FIQVEC : VIM_IRQVEC;
    uint32_t actr = fiq ? VIM_ACTFIQ : VIM_ACTIRQ;
    uint32_t prir = fiq ? VIM_PRIFIQ : VIM_PRIIRQ;
    int line = fiq ? LINE_FIQ : LINE_IRQ;
    int lo = fiq ? 45 : 33, hi = fiq ? 78 : 70;
    uint32_t lo_vec = 0x00330000u + 4 * lo, hi_vec = 0x00770000u + 4 * hi;

    vw(qts, VIM_VEC(lo), lo_vec);
    vw(qts, VIM_VEC(hi), hi_vec);
    vim_raise(qts, lo, 9, fiq);
    g_assert_true(qtest_get_irq(qts, line));
    g_assert_cmphex(vr(qts, vec), ==, lo_vec);          /* lo taken */
    g_assert_cmphex(vr(qts, actr), ==, act(9, lo));
    g_assert_false(qtest_get_irq(qts, line));

    /* hi pending, the line up; ACT keeps lo until hi is taken */
    vim_raise(qts, hi, 5, fiq);
    g_assert_true(qtest_get_irq(qts, line));
    g_assert_cmphex(vr(qts, prir), ==, act(5, hi));
    g_assert_cmphex(vr(qts, actr), ==, act(9, lo));
    g_assert_cmphex(vr(qts, actr), ==, act(9, lo));     /* reads change none */
    g_assert_cmphex(vr(qts, vec), ==, hi_vec);          /* hi taken */
    g_assert_cmphex(vr(qts, actr), ==, act(5, hi));
    g_assert_false(qtest_get_irq(qts, line));

    /* end of hi: the pop gives back lo's number and priority */
    vim_clear(qts, hi);
    vw(qts, vec, 0);
    g_assert_cmphex(vr(qts, actr), ==, act(9, lo));
    /* no vector for lo again (it masks itself); VEC_INT_j by number */
    g_assert_cmphex(vr(qts, vec), ==, 0);
    g_assert_cmphex(vr(qts, actr), ==, act(9, lo));
    g_assert_cmphex(vr(qts, VIM_VEC(vr(qts, actr) & 0x3ff)), ==, lo_vec);

    vim_clear(qts, lo);
    vw(qts, vec, 0);
    g_assert_false(vr(qts, actr) & VALID);
    g_assert_false(qtest_get_irq(qts, line));
}

static void test_pop_restores_number(void)
{
    QTestState *qts = start(true);

    pop_case(qts, false);
    pop_case(qts, true);
    qtest_quit(qts);
}

/* 6.3.2.6.9.5: no FIQVEC read, no hardware priority masking */
static void test_fiq_no_mask(void)
{
    QTestState *qts = start(true);

    vim_raise(qts, 41, 12, true);
    vim_raise(qts, 42, 12, true);
    g_assert_true(qtest_get_irq(qts, LINE_FIQ));
    g_assert_cmphex(vr(qts, VIM_PRIFIQ), ==, act(12, 41));
    g_assert_cmphex(vr(qts, VIM_FIQGSTS), ==, 1u << 1);
    g_assert_cmphex(vr(qts, VIM_FIQSTS(1)), ==, (1u << 9) | (1u << 10));
    g_assert_cmphex(vr(qts, VIM_PRIFIQ), ==, act(12, 41));
    g_assert_false(vr(qts, VIM_ACTFIQ) & VALID);
    g_assert_true(qtest_get_irq(qts, LINE_FIQ));
    vim_clear(qts, 41);                         /* serviced, no FIQVEC */
    g_assert_cmphex(vr(qts, VIM_PRIFIQ), ==, act(12, 42));
    g_assert_true(qtest_get_irq(qts, LINE_FIQ));
    g_assert_false(vr(qts, VIM_ACTFIQ) & VALID);
    vim_clear(qts, 42);
    g_assert_false(qtest_get_irq(qts, LINE_FIQ));
    g_assert_false(vr(qts, VIM_PRIFIQ) & VALID);
    qtest_quit(qts);
}

/*
 * 6.3.2.6.3: FIQs before IRQs. Vectors in the ATCM at 0 (enabled there
 * at the boot loader's start): 0x18 and 0x1c load the handler addresses
 * from 0x38 and 0x3c.
 */
static void test_fiq_before_irq(void)
{
    QTestState *qts = start(false);

    qtest_writel(qts, MCU_C0_ATCM + 0x18, 0xe59ff018);  /* ldr pc, [pc, #24] */
    qtest_writel(qts, MCU_C0_ATCM + 0x1c, 0xe59ff018);
    qtest_writel(qts, MCU_C0_ATCM + 0x38, SBL_ADDR + IRQ_HANDLER);
    qtest_writel(qts, MCU_C0_ATCM + 0x3c, SBL_ADDR + FIQ_HANDLER);
    vw(qts, VIM_VEC(5), 0x00000500);
    vw(qts, VIM_VEC(40), 0x00004000);
    vim_raise(qts, 5, 0, false);                /* IRQ, VIM priority 0 */
    vim_raise(qts, 40, 15, true);               /* FIQ, VIM priority 15 */
    g_assert_cmphex(qtest_readl(qts, MBOX + MB_SEQ), ==, 0);
    cmd(qts, CMD_CPSIE_IF, 0, 0);
    g_assert_true(wait_word(qts, MBOX + MB_SEQ, 2));
    g_assert_cmpuint(qtest_readl(qts, MBOX + MB_FIQ_SEQ), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, MBOX + MB_IRQ_SEQ), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MBOX + MB_FIQ_VEC), ==, 0x00004000);
    g_assert_cmphex(qtest_readl(qts, MBOX + MB_IRQ_VEC), ==, 0x00000500);
    qtest_quit(qts);
}

static void rat_region(QTestState *qts, int j, uint32_t base, uint64_t to)
{
    cmd(qts, CMD_STR, RAT + RAT_BASE(j), base);
    cmd(qts, CMD_STR, RAT + RAT_TRANS_L(j), (uint32_t)to);
    cmd(qts, CMD_STR, RAT + RAT_TRANS_U(j), to >> 32);
    cmd(qts, CMD_STR, RAT + RAT_CTRL(j), RAT_EN | 12);     /* 4 KiB */
}

/* 6.3.2.9: TCM and peripheral interface accesses bypass the RAT */
static void test_rat_bypass(void)
{
    QTestState *qts = start(false);

    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DDR_T + 0x1000 * i + 0x100, 0x5a5a0000 + i);
    }
    rat_region(qts, 0, 0x00000000, DDR_T);              /* ATCM at 0 */
    rat_region(qts, 1, MCU_C0_BTCM, DDR_T + 0x1000);    /* BTCM */
    rat_region(qts, 2, VIM, DDR_T + 0x2000);            /* VIM */
    rat_region(qts, 3, 0x60000000, DDR_T + 0x3000);     /* main interface */

    cmd(qts, CMD_STR, 0x00000100, 0xa7c00001);
    g_assert_cmphex(qtest_readl(qts, MCU_C0_ATCM + 0x100), ==, 0xa7c00001);
    g_assert_cmphex(qtest_readl(qts, DDR_T + 0x100), ==, 0x5a5a0000);
    g_assert_cmphex(cmd(qts, CMD_LDR, 0x00000100, 0), ==, 0xa7c00001);

    cmd(qts, CMD_STR, MCU_C0_BTCM + 0x100, 0xb7c00001);
    g_assert_cmphex(qtest_readl(qts, MCU_C0_BTCM + 0x100), ==, 0xb7c00001);
    g_assert_cmphex(qtest_readl(qts, DDR_T + 0x1100), ==, 0x5a5a0001);

    /* VIM PID (TRM 6.3.3.1, 6090_0001h); DEDVEC written in the VIM */
    qtest_writel(qts, DDR_T + 0x2030, 0x5a5a00ff);
    g_assert_cmphex(cmd(qts, CMD_LDR, VIM, 0), ==, 0x60900001);
    cmd(qts, CMD_STR, VIM + VIM_DEDVEC, 0x5a5a1234);
    g_assert_cmphex(cmd(qts, CMD_LDR, VIM + VIM_DEDVEC, 0), ==, 0x5a5a1234);
    g_assert_cmphex(qtest_readl(qts, DDR_T + 0x2030), ==, 0x5a5a00ff);
    g_assert_cmphex(qtest_readl(qts, DDR_T + 0x2100), ==, 0x5a5a0002);

    cmd(qts, CMD_STR, 0x60000100, 0xd0e00003);
    g_assert_cmphex(qtest_readl(qts, DDR_T + 0x3100), ==, 0xd0e00003);
    g_assert_cmphex(cmd(qts, CMD_LDR, 0x60000100, 0), ==, 0xd0e00003);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (!qtest_has_accel("tcg")) {
        return 0;
    }
    qtest_add_func("/j784s4-r5f-vim-doc-behav/vec-ram-map", test_vec_ram_map);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/ecc-sec", test_ecc_sec);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/ecc-ded-fiqvec",
                   test_ecc_ded_fiqvec);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/ecc-report", test_ecc_report);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/pulse-again", test_pulse_again);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/irqvec-mask", test_irqvec_mask);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/fiqvec-mask", test_fiqvec_mask);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/pop-restores-number",
                   test_pop_restores_number);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/fiq-no-mask", test_fiq_no_mask);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/fiq-before-irq",
                   test_fiq_before_irq);
    qtest_add_func("/j784s4-r5f-vim-doc-behav/rat-bypass", test_rat_bypass);
    return g_test_run();
}
