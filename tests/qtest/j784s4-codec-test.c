/*
 * QTest: the J784S4 video codecs' host interface (ti-k3-wave521)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The register sequences of TI's Linux wave5 driver (SDK 11.02.18,
 * drivers/media/platform/chips-media/wave5): probe reads +0x1044 and
 * VCPU_CUR_PC (wave5_vdi_init), the software reset over the GDI bus
 * (wave5_vpu_reset), the V-CPU boot with INIT_VPU (wave5_vpu_init), the
 * GET_VPU_INFO query (setup_wave5_properties), SLEEP_VPU and WAKEUP_VPU
 * (wave5_vpu_sleep_wake); TI's sheet 28_CODEC0 for the reset values,
 * TRM Table 2-1 for the windows, TI's dtb for the interrupts, the
 * appendix (sheet 2, 002-interrupts-outputs codec0/codec1) for their
 * destinations.
 * host-regs: the sheet's access per field for the host registers that
 * hold no codec state (debugger, remap, clock mask, user reasons,
 * identity and status registers), the remap enables of VPU_REMAP_CTRL,
 * VCPU_RESTART, and the resets after a system reset.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CODEC0          0x04210000ULL
#define CODEC1          0x04220000ULL

#define PO_CONF         0x00
#define CUR_PC          0x04
#define FIO_CTRL        0x20
#define FIO_DATA        0x24
#define VINT_REASON_CLR 0x34
#define HOST_INT_REQ    0x38
#define VINT_CLEAR      0x3c
#define INT_STS         0x44
#define VINT_ENABLE     0x48
#define VINT_REASON     0x4c
#define RESET_REQ       0x50
#define RESET_STATUS    0x54
#define REMAP_CTRL      0x60
#define REMAP_VADDR     0x64
#define REMAP_PADDR     0x68
#define CORE_START      0x6c
#define BUSY            0x70
#define CONFIG0         0x98
#define COMMAND         0x100
#define QUERY_OPTION    0x104
#define RET_SUCCESS     0x108
#define RET_FAIL        0x10c
#define RET_FW_VERSION  0x118
#define RET_NAME        0x11c
#define RET_STD_DEF1    0x128
#define PRODUCT_NUMBER  0x1044

#define CMD_INIT_VPU    0x1
#define CMD_WAKEUP_VPU  0x2
#define CMD_SLEEP_VPU   0x4
#define CMD_CREATE_INST 0x8
#define CMD_QUERY       0x4000

/* CODEC0's lines (CODEC1's: one more), appendix sheet 2 */
#define GIC_SPI0        182     /* GIC500SS SPI_IN_214, dtb GIC_SPI 182 */
#define LVL_IN0         263     /* MAIN2MCU_LVL_INTRTR0 IN_263 */
#define VIM_IN0         89      /* R5FSS0-2 CORE0/1 INTR_IN_89 */
#define LVL_ROUTER      0x00a10000ULL
#define MUXCNTL(j)      (0x4 + 4 * (j))
#define INT_ENABLE      (1u << 16)

static uint32_t rd(QTestState *q, uint64_t b, uint32_t off)
{
    return qtest_readl(q, b + off);
}

static void wr(QTestState *q, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(q, b + off, v);
}

static uint32_t fio_read(QTestState *q, uint64_t b, uint32_t a)
{
    wr(q, b, FIO_CTRL, a);
    g_assert_cmphex(rd(q, b, FIO_CTRL) & 0x80000000u, ==, 0x80000000u);
    return rd(q, b, FIO_DATA);
}

static void fio_write(QTestState *q, uint64_t b, uint32_t a, uint32_t v)
{
    wr(q, b, FIO_DATA, v);
    wr(q, b, FIO_CTRL, 0x10000 | a);
    g_assert_cmphex(rd(q, b, FIO_CTRL) & 0x80000000u, ==, 0x80000000u);
}

/* wave5_vpu_reset(SW_RESET_ON_BOOT) on a part with no backbone */
static void linux_reset(QTestState *q, uint64_t b)
{
    wr(q, b, BUSY, 0);
    g_assert_cmphex(rd(q, b, CONFIG0), ==, 0);
    fio_write(q, b, 0x88f0, 0x100);
    g_assert_cmphex(fio_read(q, b, 0x88f4), ==, 0x00ff1f3f);
    wr(q, b, RESET_REQ, 0x3fffffff);
    g_assert_cmphex(rd(q, b, RESET_STATUS), ==, 0);
    wr(q, b, RESET_REQ, 0);
    fio_write(q, b, 0x88f0, 0);
}

/* wave5_vpu_init()'s remap and start with a command */
static void boot(QTestState *q, uint64_t b, uint32_t cmd)
{
    wr(q, b, PO_CONF, 0);
    for (int i = 0; i < 2; i++) {
        wr(q, b, REMAP_CTRL, 0x80000000u | (i << 12) | 0x800 | 0x100);
        wr(q, b, REMAP_VADDR, i * 0x100000);
        wr(q, b, REMAP_PADDR, 0x90000000u + i * 0x100000);
    }
    wr(q, b, BUSY, 1);
    wr(q, b, COMMAND, cmd);
    wr(q, b, CORE_START, 1);
}

static void command(QTestState *q, uint64_t b, uint32_t cmd)
{
    wr(q, b, BUSY, 1);
    wr(q, b, COMMAND, cmd);
    wr(q, b, HOST_INT_REQ, 1);
}

static void test_resets(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t base[] = { CODEC0, CODEC1 };

    for (int i = 0; i < 2; i++) {
        /* sheet 28_CODEC0: every register 0h at reset */
        for (uint32_t off = 0; off <= 0xc0; off += 4) {
            g_assert_cmphex(rd(q, base[i], off), ==, 0);
        }
        g_assert_cmphex(rd(q, base[i], PRODUCT_NUMBER), ==, 0x521c);
    }
    qtest_quit(q);
}

static void test_linux_probe(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t base[] = { CODEC0, CODEC1 };

    for (int i = 0; i < 2; i++) {
        uint64_t b = base[i];

        /* wave5_vdi_init: firmware not running, clear the command file */
        g_assert_cmphex(rd(q, b, CUR_PC), ==, 0);
        for (int j = 0; j < 64; j++) {
            wr(q, b, 0x100 + 4 * j, 0);
        }
        linux_reset(q, b);
        boot(q, b, CMD_INIT_VPU);
        g_assert_cmphex(rd(q, b, BUSY), ==, 0);
        g_assert_cmphex(rd(q, b, RET_SUCCESS), ==, 1);
        g_assert_cmphex(rd(q, b, CUR_PC), !=, 0);

        wr(q, b, QUERY_OPTION, 0);
        command(q, b, CMD_QUERY);
        g_assert_cmphex(rd(q, b, BUSY), ==, 0);
        g_assert_cmphex(rd(q, b, RET_SUCCESS), ==, 1);
        g_assert_cmphex(rd(q, b, RET_NAME), ==, 0x57415645);
        g_assert_cmphex(rd(q, b, RET_FW_VERSION), !=, 0);
        /* H.264 and HEVC decode and encode (sheet RET_VCPU_CONFIG1 bits) */
        g_assert_cmphex(rd(q, b, RET_STD_DEF1), ==, 0xf);

        /* the end of probe: sleep; runtime resume: wake up */
        command(q, b, CMD_SLEEP_VPU);
        g_assert_cmphex(rd(q, b, BUSY), ==, 0);
        g_assert_cmphex(rd(q, b, RET_SUCCESS), ==, 1);
        boot(q, b, CMD_WAKEUP_VPU);
        g_assert_cmphex(rd(q, b, BUSY), ==, 0);
        g_assert_cmphex(rd(q, b, RET_SUCCESS), ==, 1);
    }
    qtest_quit(q);
}

static void test_not_running(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    /* no V-CPU: a host command is never taken */
    command(q, CODEC0, CMD_QUERY);
    g_assert_cmphex(rd(q, CODEC0, BUSY), ==, 1);
    g_assert_cmphex(rd(q, CODEC0, HOST_INT_REQ), ==, 1);
    /* a V-CPU reset after boot stops it again */
    boot(q, CODEC0, CMD_INIT_VPU);
    g_assert_cmphex(rd(q, CODEC0, CUR_PC), !=, 0);
    g_assert_cmphex(rd(q, CODEC0, HOST_INT_REQ), ==, 0);
    wr(q, CODEC0, RESET_REQ, 0x3fffffff);
    g_assert_cmphex(rd(q, CODEC0, RESET_STATUS), ==, 0);
    g_assert_cmphex(rd(q, CODEC0, CUR_PC), ==, 0);
    command(q, CODEC0, CMD_QUERY);
    g_assert_cmphex(rd(q, CODEC0, BUSY), ==, 1);
    qtest_quit(q);
}

static void test_no_codec(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    boot(q, CODEC0, CMD_INIT_VPU);
    command(q, CODEC0, CMD_CREATE_INST);
    g_assert_cmphex(rd(q, CODEC0, BUSY), ==, 0);
    g_assert_cmphex(rd(q, CODEC0, RET_SUCCESS), ==, 0);
    g_assert_cmphex(rd(q, CODEC0, RET_FAIL), ==, 0x2000);
    wr(q, CODEC0, QUERY_OPTION, 2);     /* GET_RESULT */
    command(q, CODEC0, CMD_QUERY);
    g_assert_cmphex(rd(q, CODEC0, RET_SUCCESS), ==, 0);
    g_assert_cmphex(rd(q, CODEC0, RET_FAIL), ==, 0x8000);
    qtest_quit(q);
}

static void test_interrupt(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_out_named(q, "/machine/soc/codec1", "sysbus-irq");
    boot(q, CODEC1, CMD_INIT_VPU);
    /* INIT_VPU's reason is set but not enabled: no interrupt */
    g_assert_cmphex(rd(q, CODEC1, VINT_REASON), ==, 0x1);
    g_assert_cmphex(rd(q, CODEC1, INT_STS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, CODEC1, VINT_REASON_CLR, 0x1);
    g_assert_cmphex(rd(q, CODEC1, VINT_REASON), ==, 0);

    wr(q, CODEC1, VINT_ENABLE, 1u << 14);
    wr(q, CODEC1, QUERY_OPTION, 0);
    command(q, CODEC1, CMD_QUERY);
    g_assert_cmphex(rd(q, CODEC1, VINT_REASON), ==, 0x4000);
    g_assert_cmphex(rd(q, CODEC1, INT_STS), ==, 1);
    g_assert_true(qtest_get_irq(q, 0));
    /* wave5_vpu_handle_irq: clear the reason, then the interrupt */
    wr(q, CODEC1, VINT_REASON_CLR, 0x4000);
    wr(q, CODEC1, VINT_CLEAR, 1);
    g_assert_cmphex(rd(q, CODEC1, INT_STS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* boot with INIT_VPU, enable the QUERY reason, send GET_VPU_INFO */
static void irq_on(QTestState *q, uint64_t b)
{
    boot(q, b, CMD_INIT_VPU);
    wr(q, b, VINT_ENABLE, 1u << 14);
    wr(q, b, QUERY_OPTION, 0);
    command(q, b, CMD_QUERY);
}

static void irq_off(QTestState *q, uint64_t b)
{
    wr(q, b, VINT_REASON_CLR, 0x4000);
    wr(q, b, VINT_CLEAR, 1);
}

/*
 * CODEC0/1_VPU_WAVE521CL_INTR_OUT_0 reach every destination the
 * appendix gives: the GIC (SPI 182/183), MAIN2MCU_LVL_INTRTR0 IN_263/264
 * (routed to output 5 here), the MAIN R5 cores' VIM input 89/90 (R5FSS0
 * core 0 watched for CODEC0, R5FSS2 core 1 for CODEC1). One intercepted
 * device per qtest run.
 */
static void test_interrupt_routes(void)
{
    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? CODEC1 : CODEC0;
        QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

        qtest_irq_intercept_in(q, "/machine/soc/gic");
        irq_on(q, b);
        g_assert_true(qtest_get_irq(q, GIC_SPI0 + i));
        g_assert_false(qtest_get_irq(q, GIC_SPI0 + 1 - i));
        irq_off(q, b);
        g_assert_false(qtest_get_irq(q, GIC_SPI0 + i));
        qtest_quit(q);

        q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
        qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
        qtest_writel(q, LVL_ROUTER + MUXCNTL(5), INT_ENABLE | (LVL_IN0 + i));
        g_assert_false(qtest_get_irq(q, 5));
        irq_on(q, b);
        g_assert_true(qtest_get_irq(q, 5));
        irq_off(q, b);
        g_assert_false(qtest_get_irq(q, 5));
        qtest_quit(q);

        q = qtest_init("-machine j784s4-evm,offscope-alarm=off,r5f=all");
        qtest_irq_intercept_in(q, i ? "/machine/soc/main-r5f2-1-vim"
                                    : "/machine/soc/main-r5f0-0-vim");
        irq_on(q, b);
        g_assert_true(qtest_get_irq(q, VIM_IN0 + i));
        g_assert_false(qtest_get_irq(q, VIM_IN0 + 1 - i));
        irq_off(q, b);
        g_assert_false(qtest_get_irq(q, VIM_IN0 + i));
        qtest_quit(q);
    }
}

static void test_fio(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    g_assert_cmphex(rd(q, CODEC0, FIO_CTRL), ==, 0);
    fio_write(q, CODEC0, 0xfe0c, 0x12345678);
    g_assert_cmphex(fio_read(q, CODEC0, 0xfe0c), ==, 0x12345678);
    g_assert_cmphex(fio_read(q, CODEC0, 0xfe14), ==, 0x00ff1f3f);
    g_assert_cmphex(fio_read(q, CODEC1, 0xfe0c), ==, 0);
    qtest_quit(q);
}

static void test_tda4vp88(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                               "part=tda4vp88");

    /* one codec, CODEC0 (HW-VERIFY(bus) in ti-j784s4.c) */
    g_assert_cmphex(rd(q, CODEC0, PRODUCT_NUMBER), ==, 0x521c);
    g_assert_cmphex(rd(q, CODEC1, PRODUCT_NUMBER), ==, 0);
    qtest_quit(q);
}

/* sheet 28_CODEC0: written all-ones, what each register then reads */
static const struct { uint32_t off, ones; } host_regs[] = {
    { 0x00, 0x9 },              /* VPU_PO_CONF: USE_PO_CONF, DEBUGMODE */
    { 0x08, 0 },                /* VCPU_CUR_LR: R */
    { 0x0c, 0x1 },              /* VPU_PDBG_STEP_MASK */
    { 0x10, 0xf },              /* VPU_PDBG_CTRL */
    { 0x14, 0x3ff },            /* VPU_PDBG_IDX_REG */
    { 0x18, 0xffffffff },       /* VPU_PDBG_WDATA_REG */
    { 0x1c, 0xffffffff },       /* VPU_PDBG_RDATA_REG */
    { 0x30, 0xe7ff },           /* VPU_VINT_REASON_USR */
    { 0x40, 0x1 },              /* VPU_HINT_CLEAR */
    { 0x58, 0 },                /* VCPU_RESTART: W only (0 written below) */
    { 0x5c, 0x07ffffff },       /* VPU_CLK_MASK */
    { 0x60, 0xfff0f9ff },       /* VPU_REMAP_CTRL: not ENDIAN, 10:9 */
    { 0x64, 0xfffff000 },       /* VPU_REMAP_VADDR */
    { 0x68, 0xfffff000 },       /* VPU_REMAP_PADDR */
    { 0x74, 0 },                /* VPU_HALT_STATUS: R */
    { 0x78, 0 },                /* VPU_VCPU_STATUS: R */
    { 0x7c, 0 }, { 0x80, 0 },   /* RSVD, RET_FIO_STATUS */
    { 0x90, 0 }, { 0x94, 0 }, { 0x98, 0 }, { 0x9c, 0 },
    { 0xa0, 0 }, { 0xa4, 0 }, { 0xa8, 0 }, { 0xac, 0 },
    { 0xb0, 0 }, { 0xb4, 0 }, { 0xb8, 0 }, { 0xbc, 0 },
    { 0xc0, 0 },                /* RET_* identity, VPU_RET_VCORE_PRESET */
};

static void test_host_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t base[] = { CODEC0, CODEC1 };

    for (int i = 0; i < 2; i++) {
        uint64_t b = base[i];

        for (int j = 0; j < ARRAY_SIZE(host_regs); j++) {
            if (host_regs[j].off != 0x58) {
                wr(q, b, host_regs[j].off, 0xffffffff);
            }
        }
        for (int j = 0; j < ARRAY_SIZE(host_regs); j++) {
            g_assert_cmphex(rd(q, b, host_regs[j].off), ==, host_regs[j].ones);
        }
        /* nothing of this starts the V-CPU */
        g_assert_cmphex(rd(q, b, CUR_PC), ==, 0);

        /* REMAP_CTRL: 30:12 only with REMAP_GLOBEN, PSIZE only with EN */
        wr(q, b, REMAP_CTRL, 0x80000000u);
        g_assert_cmphex(rd(q, b, REMAP_CTRL), ==, 0x800001ffu);
        wr(q, b, REMAP_CTRL, 0x00000800u);
        g_assert_cmphex(rd(q, b, REMAP_CTRL), ==, 0x00000800u);
        wr(q, b, REMAP_CTRL, 0x7ff0f1ffu);
        g_assert_cmphex(rd(q, b, REMAP_CTRL), ==, 0);
        wr(q, b, REMAP_CTRL, 0x80001900u);   /* TI's Linux: index 1 */
        g_assert_cmphex(rd(q, b, REMAP_CTRL), ==, 0x80001900u);
        wr(q, b, REMAP_CTRL, 0x00000000u);
        g_assert_cmphex(rd(q, b, REMAP_CTRL), ==, 0x00001100u);
    }

    /* VCPU_RESTART: the V-CPU starts and takes COMMAND, state kept */
    wr(q, CODEC0, VINT_ENABLE, 0x2);
    wr(q, CODEC0, BUSY, 1);
    wr(q, CODEC0, COMMAND, CMD_WAKEUP_VPU);
    wr(q, CODEC0, 0x58, 1);
    g_assert_cmphex(rd(q, CODEC0, 0x58), ==, 0);
    g_assert_cmphex(rd(q, CODEC0, CUR_PC), !=, 0);
    g_assert_cmphex(rd(q, CODEC0, BUSY), ==, 0);
    g_assert_cmphex(rd(q, CODEC0, RET_SUCCESS), ==, 1);
    g_assert_cmphex(rd(q, CODEC0, VINT_REASON), ==, CMD_WAKEUP_VPU);
    g_assert_cmphex(rd(q, CODEC0, INT_STS), ==, 1);
    g_assert_cmphex(rd(q, CODEC0, REMAP_CTRL), ==, 0x00001100u);
    g_assert_cmphex(rd(q, CODEC0, 0x30), ==, 0xe7ff);
    g_assert_cmphex(rd(q, CODEC0, 0x5c), ==, 0x07ffffff);
    /* a restart while it runs: COMMAND taken again */
    wr(q, CODEC0, BUSY, 1);
    wr(q, CODEC0, 0x58, 1);
    g_assert_cmphex(rd(q, CODEC0, BUSY), ==, 0);
    /* 0 written: nothing */
    wr(q, CODEC1, BUSY, 1);
    wr(q, CODEC1, 0x58, 0);
    g_assert_cmphex(rd(q, CODEC1, CUR_PC), ==, 0);
    g_assert_cmphex(rd(q, CODEC1, BUSY), ==, 1);

    /* the sheet's resets (all 0h) */
    qtest_system_reset(q);
    for (int i = 0; i < 2; i++) {
        for (uint32_t off = 0; off <= 0xc0; off += 4) {
            g_assert_cmphex(rd(q, base[i], off), ==, 0);
        }
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-codec/resets", test_resets);
    qtest_add_func("/j784s4-codec/linux-probe", test_linux_probe);
    qtest_add_func("/j784s4-codec/not-running", test_not_running);
    qtest_add_func("/j784s4-codec/no-codec", test_no_codec);
    qtest_add_func("/j784s4-codec/interrupt", test_interrupt);
    qtest_add_func("/j784s4-codec/interrupt-routes", test_interrupt_routes);
    qtest_add_func("/j784s4-codec/fio", test_fio);
    qtest_add_func("/j784s4-codec/host-regs", test_host_regs);
    qtest_add_func("/j784s4-codec/tda4vp88", test_tda4vp88);
    return g_test_run();
}
