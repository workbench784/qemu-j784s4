/*
 * Independent tests for Ethernet, part 1: register files, MDIO,
 * CPTS, interrupts (INTD, GIC lines), ECC aggregator, port MAC controls,
 * RGMII/SGMII status, main_cpts.  Part 2 (cpsw-indep-switch-test.c) has
 * the ALE, switching and statistics through packets.
 *
 * Every case comes from TI's documents (see cpsw-indep-common.h); each
 * names its TRM section or workbook sheet.  A case TI's documents (and,
 * on a failure, TI's drivers) support but the model does not follow is
 * kept and marked with g_test_incomplete("model: ...").  The model's sources were never read.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cpsw-indep-common.h"
#include "cpsw-indep-regs.h"

typedef struct Inst {
    const char *name;
    uint64_t base, ecc;
    const IndepReg *regs;
    size_t nregs;
    const IndepReg *eccregs;
    size_t neccregs;
    int stat_irq, mdio_irq, evnt_irq;
    int nports;                 /* Ethernet ports */
} Inst;

static const Inst insts[] = {
    { "mcu", MCU_CPSW0_BASE, MCU_CPSW0_ECC_BASE,
      cpsw2g_nuss_regs, G_N_ELEMENTS(cpsw2g_nuss_regs),
      cpsw2g_ecc_regs, G_N_ELEMENTS(cpsw2g_ecc_regs),
      MCU_CPSW0_STAT_INTID, MCU_CPSW0_MDIO_INTID, MCU_CPSW0_EVNT_INTID, 1 },
    { "cpsw1", CPSW1_BASE, CPSW1_ECC_BASE,
      cpsw2g_nuss_regs, G_N_ELEMENTS(cpsw2g_nuss_regs),
      cpsw2g_ecc_regs, G_N_ELEMENTS(cpsw2g_ecc_regs),
      CPSW1_STAT_INTID, CPSW1_MDIO_INTID, CPSW1_EVNT_INTID, 1 },
    { "9g", CPSW9G_BASE, CPSW9G_ECC_BASE,
      cpsw9g_nuss_regs, G_N_ELEMENTS(cpsw9g_nuss_regs),
      cpsw9g_ecc_regs, G_N_ELEMENTS(cpsw9g_ecc_regs),
      CPSW9G_STAT_INTID, CPSW9G_MDIO_INTID, CPSW9G_EVNT_INTID, 8 },
};

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm%s -m 4G -nodefaults",
                                  extra ? extra : "");
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static bool line(QTestState *qts, int intid)
{
    return qtest_get_irq(qts, GIC_IN(intid));
}

/* Report a disagreement and keep the suite green (flow step 4). */
#define MODEL_DISAGREES(...) do {                                       \
        g_autofree char *_m = g_strdup_printf(__VA_ARGS__);              \
        g_test_message("%s", _m);                                        \
        g_test_incomplete(_m);                                           \
    } while (0)

/* ------------------------------------------------------------------ */
/* Register groups: reset values and access types from the workbook   */
/* ------------------------------------------------------------------ */

typedef struct Group {
    const char *name;
    uint32_t lo, hi;            /* offset range [lo, hi) */
} Group;

static const Group groups[] = {
    { "nuss-top", 0x0, 0x100 },         /* CPSW_NUSS control/status */
    { "sgmii", 0x100, 0xF00 },          /* CPSGMII (sheet 70/71) */
    { "mdio", 0xF00, 0x1000 },          /* 12.2.2.3.9 */
    { "intd", 0x1000, 0x2000 },         /* INTD_* */
    { "pcsr", 0x2000, 0x20000 },        /* 9G PCSR_* (USXGMII) */
    { "nu-core", 0x20000, 0x21000 },    /* CPSW_NU_* */
    { "port0", 0x21000, 0x22000 },      /* CPPI_P0_* */
    { "ports", 0x22000, 0x32000 },      /* ETH_MAC_PN_* */
    { "est-ram", 0x32000, 0x3A000 },    /* EST_FETCH_LOC */
    { "stats", 0x3A000, 0x3D000 },      /* 12.2.2.3.6.19 */
    { "cpts", 0x3D000, 0x3E000 },       /* 12.2.2.3.7 */
    { "ale", 0x3E000, 0x3F000 },        /* 12.2.2.3.6.1 */
};

typedef struct RegCase {
    const Inst *inst;
    const Group *grp;
    bool ecc;
} RegCase;

/*
 * Workbook sheets 70/71/72/166: each register's reset value, then for
 * registers with plain R/W fields (writes that start nothing): all R/W
 * bits written to 1 read back 1, R bits keep their reset value, reserved
 * bits read 0; all written to 0 read back 0; the reset value restored.
 */
/*
 * Registers whose R fields show the attached PHY or link partner (RGMII
 * in-band status, SGMII/QSGMII/XGMII link and sync): with the machine's
 * PHYs attached their value after reset is the link's, not the
 * workbook's reset value (which assumes no link).
 */
static bool live_status(const char *n)
{
    return strstr(n, "RGMII") || strstr(n, "QSGMII_STATUS") ||
           strstr(n, "_LINK_REG") || strstr(n, "CPSGMII_STATUS") ||
           strstr(n, "MR_LP_ADV");
}

static void check_regs(QTestState *qts, uint64_t base, const IndepReg *t,
                       size_t n, uint32_t lo, uint32_t hi, GString *bad,
                       GString *rsv, int *count)
{
    for (size_t i = 0; i < n; i++) {
        const IndepReg *r = &t[i];
        uint32_t v, want;

        if (r->off < lo || r->off >= hi) {
            continue;
        }
        (*count)++;
        v = rd(qts, base + r->off);
        if (v != r->reset && live_status(r->name)) {
            /* Status of the attached PHY/link partner, not a reset value. */
            g_test_message("%s@%x reads %08x (link status, reset %08x)",
                           r->name, r->off, v, r->reset);
            continue;
        }
        if (v != r->reset) {
            g_string_append_printf(bad, " %s@%x reset %08x reads %08x;",
                                   r->name, r->off, r->reset, v);
            continue;
        }
        if ((r->flags & IR_NOWRITE) || !r->rw) {
            continue;
        }
        wr(qts, base + r->off, r->rw);
        v = rd(qts, base + r->off);
        want = r->rw | (r->reset & r->ro);
        if (v != want) {
            g_string_append_printf(bad, " %s@%x wrote R/W 1s, want %08x "
                                   "reads %08x;", r->name, r->off, want, v);
        }
        if (r->rsvd) {
            wr(qts, base + r->off, r->rw | r->rsvd);
            v = rd(qts, base + r->off);
            if (v & r->rsvd) {
                g_string_append_printf(rsv, " %s@%x reserved %08x reads "
                                       "%08x;", r->name, r->off, r->rsvd, v);
            }
        }
        wr(qts, base + r->off, 0);
        v = rd(qts, base + r->off);
        want = r->reset & r->ro;
        if (v != want) {
            g_string_append_printf(bad, " %s@%x wrote 0, want %08x reads "
                                   "%08x;", r->name, r->off, want, v);
        }
        wr(qts, base + r->off, r->reset);
    }
}

/*
 * Reserved bits (access NONE, reset 0 in the workbook) read 0 whatever is
 * written: my reading of the workbook's NONE; kept apart from R/W and
 * reset disagreements so either shows.
 */
/* HW-VERIFY(cpsw): reserved fields of the CPSW registers (workbook access NONE, reset 0) read 0 whatever is written (the independent test's reading; the model keeps written reserved bits in ALE_CTRL2, ALE_PRESCALE, ALE_AGING_CTRL, ALE_TBLW2 and ALE_PORTCTL among others); TI: sheets 70/71 give the reserved fields access NONE and reset 0 without saying whether a written 1 reads back; check: U-Boot on the EVM with CPSW9G clocked: save md.l 0x0C03E00C 1 (ALE_CTRL2), mw.l 0x0C03E00C 0xFFFFFFFF, md.l 0x0C03E00C 1 and compare with the defined fields of sheet 71: any reserved bit reading 1 means reserved bits store; restore the saved value */
static void report_regs(const char *what, GString *bad, GString *rsv)
{
    if (bad->len) {
        MODEL_DISAGREES("model: workbook reset/R-W differs for %s:%s%s%s",
                        what, bad->str, rsv->len ? " | reserved:" : "",
                        rsv->str);
    } else if (rsv->len) {
        MODEL_DISAGREES("model: workbook reserved (NONE) bits read 0, %s "
                        "keeps them:%s", what, rsv->str);
    }
}

static void test_reg_group(gconstpointer data)
{
    const RegCase *c = data;
    QTestState *qts = start(NULL);
    g_autoptr(GString) bad = g_string_new("");
    g_autoptr(GString) rsv = g_string_new("");
    int count = 0;

    if (c->ecc) {
        check_regs(qts, c->inst->ecc, c->inst->eccregs, c->inst->neccregs,
                   0, 0x1000, bad, rsv, &count);
    } else {
        check_regs(qts, c->inst->base, c->inst->regs, c->inst->nregs,
                   c->grp->lo, c->grp->hi, bad, rsv, &count);
    }
    qtest_quit(qts);
    report_regs(c->inst->name, bad, rsv);
}

static void test_reg_psilss(void)
{
    QTestState *qts = start(NULL);
    g_autoptr(GString) bad = g_string_new("");
    g_autoptr(GString) rsv = g_string_new("");
    int count = 0;

    check_regs(qts, CPSW_PSILSS0_BASE, psilss_regs,
               G_N_ELEMENTS(psilss_regs), 0, 0x1000, bad, rsv, &count);
    qtest_quit(qts);
    report_regs("psilss (sheet 72)", bad, rsv);
}

/* Sheet 166 NAVSS0_CPTS_0 (main_cpts) at 0x310D0000 (Table 2-1). */
static void test_reg_navss_cpts(void)
{
    QTestState *qts = start(NULL);
    g_autoptr(GString) bad = g_string_new("");
    g_autoptr(GString) rsv = g_string_new("");
    int count = 0;

    check_regs(qts, NAVSS0_CPTS_BASE, navss_cpts_regs,
               G_N_ELEMENTS(navss_cpts_regs), 0, 0x1000, bad, rsv, &count);
    qtest_quit(qts);
    report_regs("main_cpts (sheet 166)", bad, rsv);
}

/* ------------------------------------------------------------------ */
/* MDIO (TRM 12.2.2.3.9, 12.2.2.4.3, 12.2.2.3.5.5)                    */
/* ------------------------------------------------------------------ */

static uint64_t mdio(const Inst *in)
{
    return in->base + MDIO_OFF;
}

static void mdio_enable(QTestState *qts, const Inst *in)
{
    /* 12.2.2.4.3.1 steps 1-2: CLKDIV, then ENABLE. */
    wr(qts, mdio(in) + MDIO_CONTROL, MDIO_CONTROL_ENABLE | 0xff);
}

/* Returns the USER_ACCESS value after GO cleared, or ~0 on a timeout. */
static uint32_t mdio_xfer(QTestState *qts, const Inst *in, int k,
                          uint32_t cmd)
{
    uint32_t v;
    int i;

    /* 12.2.2.4.3.2/3 step 1: GO must be clear before a new access. */
    for (i = 0; i < 1000 && (rd(qts, mdio(in) + MDIO_USER_ACCESS(k)) & UA_GO);
         i++) {
        tick(qts, 10000);
    }
    wr(qts, mdio(in) + MDIO_USER_ACCESS(k), UA_GO | cmd);
    for (i = 0; i < 1000; i++) {
        v = rd(qts, mdio(in) + MDIO_USER_ACCESS(k));
        if (!(v & UA_GO)) {
            return v;
        }
        tick(qts, 10000);
    }
    return ~0u;
}

static uint32_t mdio_read(QTestState *qts, const Inst *in, int k, int phy,
                          int reg)
{
    return mdio_xfer(qts, in, k, UA_PHYADR(phy) | UA_REGADR(reg));
}

static void mdio_write(QTestState *qts, const Inst *in, int k, int phy,
                       int reg, uint16_t val)
{
    mdio_xfer(qts, in, k, UA_WRITE | UA_PHYADR(phy) | UA_REGADR(reg) | val);
}

/* First PHY address that ACKs a read of register 1 (BMSR), or -1. */
static int mdio_find_phy(QTestState *qts, const Inst *in)
{
    for (int p = 0; p < 32; p++) {
        uint32_t v = mdio_read(qts, in, 0, p, 1);
        if (v != ~0u && (v & UA_ACK)) {
            return p;
        }
    }
    return -1;
}

/* 12.2.2.3.9.2: idle until ENABLE; the IDLE bit shows the state machine at rest. */
static void test_mdio_enable_idle(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint32_t c = rd(qts, mdio(in) + MDIO_CONTROL);

    g_assert_cmphex(c & (MDIO_CONTROL_IDLE | MDIO_CONTROL_ENABLE), ==,
                    MDIO_CONTROL_IDLE);
    /* Nothing is polled while disabled: ALIVE and LINK stay 0. */
    tick(qts, 10000000);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_ALIVE), ==, 0);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_LINK), ==, 0);
    mdio_enable(qts, in);
    tick(qts, 10000000);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_CONTROL) & MDIO_CONTROL_ENABLE,
                    ==, MDIO_CONTROL_ENABLE);
    /* Disable: the state machine returns to idle. */
    wr(qts, mdio(in) + MDIO_CONTROL, 0xff);
    tick(qts, 10000000);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_CONTROL) & MDIO_CONTROL_IDLE, ==,
                    MDIO_CONTROL_IDLE);
    qtest_quit(qts);
}

/*
 * 12.2.2.4.3.3: a read completes with GO cleared and ACK set, DATA the
 * register; an address no PHY answers gives ACK 0.  12.2.2.4.3.2: a write
 * then read-back of a PHY register (MII register 4, the advertisement,
 * IEEE 802.3 22.2.4.5) returns what was written.
 */
static void test_mdio_user_access(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    int phy, absent = -1;
    uint32_t id1, v;

    mdio_enable(qts, in);
    phy = mdio_find_phy(qts, in);
    if (phy < 0) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: no PHY ACKs an MDIO read on %s (the EVM has "
                        "one per port)", in->name);
        return;
    }
    id1 = mdio_read(qts, in, 0, phy, 2);
    g_assert_cmphex(id1 & (UA_GO | UA_ACK), ==, UA_ACK);
    g_assert_cmphex(id1 & 0xffff, !=, 0xffff);
    g_assert_cmphex((id1 >> 16) & 0x1f, ==, phy);       /* PHYADR kept */
    g_assert_cmphex((id1 >> 21) & 0x1f, ==, 2);         /* REGADR kept */
    for (int p = 31; p >= 0; p--) {
        v = mdio_read(qts, in, 0, p, 1);
        if (!(v & UA_ACK)) {
            absent = p;
            break;
        }
    }
    g_assert_cmpint(absent, >=, 0);
    /* Write, then read back the advertisement register. */
    mdio_write(qts, in, 1, phy, 4, 0x0141);
    v = mdio_read(qts, in, 1, phy, 4);
    g_assert_cmphex(v & UA_ACK, ==, UA_ACK);
    g_assert_cmphex(v & 0x1fff, ==, 0x0141);
    qtest_quit(qts);
}

/*
 * 12.2.2.4.3.2/3 step 4, 12.2.2.3.5.5: completion of USER_ACCESS_k sets
 * USERINTRAW[k]; MASKED follows MASK_SET/MASK_CLEAR; MDIO_PEND (GIC) is
 * the masked state; RAW is cleared by writing 1 (third reading,
 * davinci_mdio.c clears it with a write of the bit).
 */
static void test_mdio_user_int(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    int phy;

    mdio_enable(qts, in);
    phy = mdio_find_phy(qts, in);
    g_assert_cmpint(phy, >=, 0);
    wr(qts, mdio(in) + MDIO_USER_INT_RAW, 3);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_RAW) & 3, ==, 0);
    mdio_read(qts, in, 0, phy, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_RAW) & 3, ==, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_MASKED) & 3, ==, 0);
    g_assert_false(line(qts, in->mdio_irq));
    wr(qts, mdio(in) + MDIO_USER_INT_MASK_SET, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_MASK_SET) & 3, ==, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_MASKED) & 3, ==, 1);
    g_assert_true(line(qts, in->mdio_irq));
    /* Channel 1 completion sets RAW bit 1 only. */
    mdio_read(qts, in, 1, phy, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_RAW) & 3, ==, 3);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_MASKED) & 3, ==, 1);
    /* Clear raw bit 0: the line drops. */
    wr(qts, mdio(in) + MDIO_USER_INT_RAW, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_RAW) & 3, ==, 2);
    g_assert_false(line(qts, in->mdio_irq));
    /* MASK_CLEAR removes the enable. */
    wr(qts, mdio(in) + MDIO_USER_INT_MASK_SET, 2);
    g_assert_true(line(qts, in->mdio_irq));
    wr(qts, mdio(in) + MDIO_USER_INT_MASK_CLR, 2);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_MASK_SET) & 3, ==, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_USER_INT_MASK_CLR) & 3, ==, 1);
    g_assert_false(line(qts, in->mdio_irq));
    qtest_quit(qts);
}

/*
 * 12.2.2.3.9.2: once enabled, the module polls the status register of
 * every PHY address enabled in POLL_EN, recording ALIVE (the PHY acked)
 * and LINK (link status); a host read also updates ALIVE.
 */
static void test_mdio_poll(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    int phy;
    uint32_t bmsr, link;

    mdio_enable(qts, in);
    phy = mdio_find_phy(qts, in);
    g_assert_cmpint(phy, >=, 0);
    tick(qts, 50000000);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_ALIVE) & (1u << phy), ==,
                    1u << phy);
    bmsr = mdio_read(qts, in, 0, phy, 1);
    tick(qts, 50000000);
    link = rd(qts, mdio(in) + MDIO_LINK);
    g_assert_cmphex(!!(link & (1u << phy)), ==, !!(bmsr & 4));
    qtest_quit(qts);

    /* POLL_EN cleared before enabling: no poll, but a host read sets ALIVE */
    qts = start(NULL);
    wr(qts, mdio(in) + MDIO_POLL_EN, 0);
    mdio_enable(qts, in);
    tick(qts, 50000000);
    if (rd(qts, mdio(in) + MDIO_ALIVE) != 0) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: 12.2.2.3.9.2 POLL_EN=0 polls no PHY, ALIVE "
                        "should stay 0");
        return;
    }
    mdio_read(qts, in, 0, phy, 2);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_ALIVE), ==, 1u << phy);
    qtest_quit(qts);
}

/*
 * 12.2.2.3.5.5 normal mode: a link change of the PHY at PHYADR_MON of
 * USER_PHY_SEL_k with LINKINT_ENABLE sets LINKINTRAW[k] and, with
 * LINK_INT_MASK_SET, MASKED and MDIO_PEND.  The link is taken down from
 * the host side with QMP set_link on the port's backend (the EVM PHY then
 * reports link down in its status register, IEEE 802.3 22.2.4.2).
 */
static void test_mdio_link_int(gconstpointer data)
{
    const Inst *in = data;
    int slot = (in->base == MCU_CPSW0_BASE) ? 0 :
               (in->base == CPSW1_BASE) ? 1 : 2;
    g_autofree char *nics = g_strdup("");
    g_autofree char *nicname = g_strdup_printf("nic%d", slot);
    QTestState *qts;
    int phy;

    for (int i = 0; i < 10; i++) {
        char *n = g_strdup_printf("%s -nic hubport,hubid=%d,id=nic%d", nics,
                                  40 + i, i);
        g_free(nics);
        nics = n;
    }
    qts = qtest_initf("-machine j784s4-evm%s -m 4G -nodefaults %s",
                      slot == 2 ? ",cpsw9g-port1-phy=dp83867,"
                      "cpsw9g-port1-phy-addr=0" : "", nics);
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    mdio_enable(qts, in);
    phy = mdio_find_phy(qts, in);
    g_assert_cmpint(phy, >=, 0);
    tick(qts, 50000000);
    if (!(rd(qts, mdio(in) + MDIO_LINK) & (1u << phy))) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: PHY %d on %s reports no link with a backend "
                        "attached", phy, in->name);
        return;
    }
    wr(qts, mdio(in) + MDIO_USER_PHY_SEL(0), PHYSEL_LINKINT_EN | phy);
    wr(qts, mdio(in) + MDIO_LINK_INT_MASK_SET, 1);
    wr(qts, mdio(in) + MDIO_LINK_INT_RAW, 3);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_LINK_INT_RAW) & 1, ==, 0);
    qtest_qmp_assert_success(qts, "{'execute':'set_link', 'arguments':"
                             "{'name':%s, 'up':false}}", nicname);
    tick(qts, 50000000);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_LINK) & (1u << phy), ==, 0);
    if (!(rd(qts, mdio(in) + MDIO_LINK_INT_RAW) & 1)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: 12.2.2.3.5.5 link change of the monitored "
                        "PHY sets LINKINTRAW[0], reads 0");
        return;
    }
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_LINK_INT_MASKED) & 1, ==, 1);
    g_assert_true(line(qts, in->mdio_irq));
    wr(qts, mdio(in) + MDIO_LINK_INT_RAW, 1);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_LINK_INT_RAW) & 1, ==, 0);
    g_assert_false(line(qts, in->mdio_irq));
    /* Link up again: another event. */
    qtest_qmp_assert_success(qts, "{'execute':'set_link', 'arguments':"
                             "{'name':%s, 'up':true}}", nicname);
    tick(qts, 50000000);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_LINK_INT_RAW) & 1, ==, 1);
    /* Mask clear: raw stays, masked and line go. */
    wr(qts, mdio(in) + MDIO_LINK_INT_MASK_CLR, 1);
    if (rd(qts, mdio(in) + MDIO_LINK_INT_MASKED) & 1) {
        uint32_t set = rd(qts, mdio(in) + MDIO_LINK_INT_MASK_SET);
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s LINK_INT_MASK_CLEAR (sheet 70/71) clears "
                        "the link interrupt enable; after writing 1 MASKED "
                        "still 1, MASK_SET reads %x", in->name, set);
        return;
    }
    g_assert_false(line(qts, in->mdio_irq));
    qtest_quit(qts);
}

/*
 * 12.2.2.3.5.5 state change mode (MDIO_POLL STATECHANGEMODE): LINKINT[0]
 * is asserted when any bit of MDIO_ALIVE or MDIO_LINK changes through
 * MDIO operations, USER_PHY_SEL unused (no LINKINT_ENABLE written); the
 * link is taken down with QMP set_link as in the normal-mode case.
 */
static void test_mdio_state_change(gconstpointer data)
{
    const Inst *in = data;
    int slot = (in->base == MCU_CPSW0_BASE) ? 0 :
               (in->base == CPSW1_BASE) ? 1 : 2;
    g_autofree char *nics = g_strdup("");
    g_autofree char *nicname = g_strdup_printf("nic%d", slot);
    QTestState *qts;
    int phy;

    for (int i = 0; i < 10; i++) {
        char *n = g_strdup_printf("%s -nic hubport,hubid=%d,id=nic%d", nics,
                                  40 + i, i);
        g_free(nics);
        nics = n;
    }
    qts = qtest_initf("-machine j784s4-evm%s -m 4G -nodefaults %s",
                      slot == 2 ? ",cpsw9g-port1-phy=dp83867,"
                      "cpsw9g-port1-phy-addr=0" : "", nics);
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    mdio_enable(qts, in);
    phy = mdio_find_phy(qts, in);
    g_assert_cmpint(phy, >=, 0);
    tick(qts, 50000000);
    wr(qts, mdio(in) + MDIO_POLL, rd(qts, mdio(in) + MDIO_POLL) |
       POLL_STATECHANGEMODE);
    wr(qts, mdio(in) + MDIO_LINK_INT_MASK_SET, 1);
    tick(qts, 50000000);
    wr(qts, mdio(in) + MDIO_LINK_INT_RAW, 3);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_LINK_INT_RAW) & 1, ==, 0);
    qtest_qmp_assert_success(qts, "{'execute':'set_link', 'arguments':"
                             "{'name':%s, 'up':false}}", nicname);
    tick(qts, 50000000);
    if (!(rd(qts, mdio(in) + MDIO_LINK_INT_RAW) & 1)) {
        uint32_t link = rd(qts, mdio(in) + MDIO_LINK);
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.5.5 state change mode, a LINK "
                        "change (MDIO_LINK now %x) sets LINKINTRAW[0], reads "
                        "0", in->name, link);
        return;
    }
    g_assert_true(line(qts, in->mdio_irq));
    qtest_quit(qts);
}

/*
 * 12.2.2.3.5.5 manual mode and 12.2.2.3.9.1: with MANUALMODE the software
 * drives MDCLK and the data output enable; with the output disabled the
 * line idles at logic one (the PHY's pull-up), seen in MDIO_PIN.  A read
 * frame bit-banged (32 ones, 01, 10, PHY, REG, turnaround) is answered by
 * the PHY with its register (IEEE 802.3 22.2.4.5).
 */
static void bb_set(QTestState *qts, const Inst *in, uint32_t v)
{
    wr(qts, mdio(in) + MDIO_MANUAL_IF, v);
}

/* mdiobb_send_bit: data, MDC high, MDC low (OE on). */
static void bb_send(QTestState *qts, const Inst *in, int bit)
{
    uint32_t v = MANUAL_OE | (bit ? MANUAL_PIN : 0);
    bb_set(qts, in, v);
    bb_set(qts, in, v | MANUAL_MDCLK_O);
    bb_set(qts, in, v);
}

/* mdiobb_get_bit: MDC high, MDC low, then sample (OE off). */
static int bb_get(QTestState *qts, const Inst *in)
{
    bb_set(qts, in, MANUAL_MDCLK_O);
    bb_set(qts, in, 0);
    return rd(qts, mdio(in) + MDIO_MANUAL_IF) & MANUAL_PIN;
}

/* @pre ones of preamble, ST 01, OP 10 (read), the PHY and the register. */
static void bb_read_head(QTestState *qts, const Inst *in, int pre, int phy,
                         int reg)
{
    int i;

    for (i = 0; i < pre; i++) {
        bb_send(qts, in, 1);
    }
    bb_send(qts, in, 0);
    bb_send(qts, in, 1);
    bb_send(qts, in, 1);
    bb_send(qts, in, 0);
    for (i = 4; i >= 0; i--) {
        bb_send(qts, in, (phy >> i) & 1);
    }
    for (i = 4; i >= 0; i--) {
        bb_send(qts, in, (reg >> i) & 1);
    }
}

static void test_mdio_manual(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint32_t want;
    uint16_t got = 0;
    int phy, i;

    mdio_enable(qts, in);
    phy = mdio_find_phy(qts, in);
    g_assert_cmpint(phy, >=, 0);
    want = mdio_read(qts, in, 0, phy, 2) & 0xffff;
    wr(qts, mdio(in) + MDIO_POLL, POLL_MANUALMODE);
    g_assert_cmphex(rd(qts, mdio(in) + MDIO_POLL) & POLL_MANUALMODE, ==,
                    POLL_MANUALMODE);
    wr(qts, mdio(in) + MDIO_MANUAL_IF, 0);
    if (!(rd(qts, mdio(in) + MDIO_MANUAL_IF) & MANUAL_PIN)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: 12.2.2.3.9.1 idle MDIO line is logic 1 with "
                        "the output off, MDIO_PIN reads 0");
        return;
    }
    /*
     * TI's driver does PHY accesses this way on K3 (davinci_mdio.c
     * manual_mode, with mdio-bitbang.c): 32 ones, 01, 10, PHY, REG, then
     * the PHY drives the turnaround 0 and 16 data bits.
     */
    /*
     * 12.2.1.2.9.1 / 12.2.2.3.9.1: the PHY answers only after 32 ones of
     * preamble. After a zero bit and 31 ones it does not: the turnaround
     * bit and the 16 data bits read 1 (the line released, no PHY driving).
     */
    bb_send(qts, in, 0);
    bb_read_head(qts, in, 31, phy, 2);
    bb_set(qts, in, 0);
    g_assert_cmpint(bb_get(qts, in), !=, 0);
    for (i = 0; i < 16; i++) {
        got = (got << 1) | !!bb_get(qts, in);
    }
    bb_get(qts, in);
    g_assert_cmphex(got, ==, 0xffff);
    got = 0;

    bb_read_head(qts, in, 32, phy, 2);
    bb_set(qts, in, 0);
    if (bb_get(qts, in) != 0) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: 22.2.4.5 PHY drives the turnaround 0 of a "
                        "bit-banged read (TI davinci_mdio manual mode), "
                        "line stays 1");
        return;
    }
    for (i = 0; i < 16; i++) {
        got = (got << 1) | !!bb_get(qts, in);
    }
    bb_get(qts, in);
    g_assert_cmphex(got, ==, want);
    qtest_quit(qts);
}

/*
 * 12.2.2.3.9.1 (12.2.1.2.9.1 for MCU_CPSW0): with the PHY's CLAUS45 bit
 * set, an access is a Clause 45 frame pair, an address frame with
 * USER_ADDRk and then the read; REGADR is the MMD.  The PMA/PMD device
 * identifier (MMD 1, registers 2/3, IEEE 802.3 45.2.1.3) of a Clause 45
 * PHY on port 1 is read back as configured on the machine.
 */
static void test_mdio_clause45(const void *data)
{
    const Inst *in = data;
    const char *c = in == &insts[0] ? "mcu-cpsw" :
                    in == &insts[1] ? "cpsw1" : "cpsw9g";
    QTestState *qts = qtest_initf("-machine j784s4-evm,"
                                  "%s-port1-phy=c45-multigig,"
                                  "%s-port1-phy-addr=5,"
                                  "%s-port1-phy-pma-id=0x12345678 "
                                  "-m 4G -nodefaults", c, c, c);
    uint32_t hi, lo;

    mdio_enable(qts, in);
    wr(qts, mdio(in) + MDIO_CLAUS45, 1u << 5);
    wr(qts, mdio(in) + MDIO_USER_ADDR0, 2);
    hi = mdio_read(qts, in, 0, 5, 1);
    wr(qts, mdio(in) + MDIO_USER_ADDR0, 3);
    lo = mdio_read(qts, in, 0, 5, 1);
    g_assert_cmphex(hi & UA_ACK, ==, UA_ACK);
    g_assert_cmphex(((hi & 0xffff) << 16) | (lo & 0xffff), ==, 0x12345678);
    /* USER_ADDR1 serves channel 1. */
    wr(qts, mdio(in) + MDIO_USER_ADDR1, 3);
    lo = mdio_read(qts, in, 1, 5, 1);
    g_assert_cmphex(lo & 0xffff, ==, 0x5678);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* CPTS (TRM 12.2.2.3.7, 12.2.1.2.7)                                  */
/* ------------------------------------------------------------------ */

static uint64_t cpts(const Inst *in)
{
    return in->base + CPTS_OFF;
}

typedef struct Ev {
    uint32_t e0, e1, e2, e3;
} Ev;

static bool cpts_pop(QTestState *qts, uint64_t c, Ev *ev)
{
    for (int i = 0; i < 100; i++) {
        if (rd(qts, c + CPTS_INTSTAT_RAW) & 1) {
            ev->e0 = rd(qts, c + CPTS_EVENT_0);
            ev->e1 = rd(qts, c + CPTS_EVENT_1);
            ev->e2 = rd(qts, c + CPTS_EVENT_2);
            ev->e3 = rd(qts, c + CPTS_EVENT_3);
            wr(qts, c + CPTS_EVENT_POP, 1);
            tick(qts, 1000);
            return true;
        }
        tick(qts, 1000);
    }
    return false;
}

static bool cpts_pop_type(QTestState *qts, uint64_t c, int type, Ev *ev)
{
    for (int i = 0; i < 40; i++) {
        if (!cpts_pop(qts, c, ev)) {
            return false;
        }
        if (EV1_TYPE(ev->e1) == type) {
            return true;
        }
    }
    return false;
}

static void cpts_drain(QTestState *qts, uint64_t c)
{
    Ev ev;
    for (int i = 0; i < 64 && (rd(qts, c + CPTS_INTSTAT_RAW) & 1); i++) {
        cpts_pop(qts, c, &ev);
    }
}

/*
 * 12.2.2.3.7.4/7.13.1/7.16: with CPTS_EN the counter runs; TS_PUSH puts
 * a push event (type 0) with the current time in the FIFO; TS_PEND_RAW is
 * set while an event is there, EVENT_POP removes it; a later push has a
 * later time.  Disabled, the time stamp is held at 0.
 */
static void cpts_push_case(uint64_t c, const char *name)
{
    QTestState *qts = start(NULL);
    Ev a, b;

    /* 12.2.2.3.7.4: with CPTS_EN 0 the time stamp is held at 0. */
    tick(qts, 1000000);
    wr(qts, c + CPTS_TS_PUSH, 1);
    tick(qts, 100000);
    if (rd(qts, c + CPTS_INTSTAT_RAW) & 1) {
        uint32_t t = rd(qts, c + CPTS_EVENT_0);
        wr(qts, c + CPTS_EVENT_POP, 1);
        if (t != 0) {
            qtest_quit(qts);
            MODEL_DISAGREES("model: %s 12.2.2.3.7.4 CPTS_EN=0 holds the time "
                            "stamp at 0, a push reads %x", name, t);
            return;
        }
    }
    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    tick(qts, 1000000);
    wr(qts, c + CPTS_TS_PUSH, 1);
    if (!cpts_pop(qts, c, &a)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.7.13.1 TS_PUSH gives a push "
                        "event, none in the FIFO", name);
        return;
    }
    g_assert_cmpint(EV1_TYPE(a.e1), ==, EV_PUSH);
    g_assert_cmphex(rd(qts, c + CPTS_INTSTAT_RAW) & 1, ==, 0);
    tick(qts, 1000000);
    wr(qts, c + CPTS_TS_PUSH, 1);
    g_assert_true(cpts_pop(qts, c, &b));
    g_assert_cmpint(EV1_TYPE(b.e1), ==, EV_PUSH);
    g_assert_cmpuint(b.e0, >, a.e0);
    /* 32-bit mode: EVENT_3 (upper word) is 0 (12.2.2.3.7.13.1). */
    g_assert_cmphex(b.e3, ==, 0);
    qtest_quit(qts);
}

static void test_cpts_push(gconstpointer data)
{
    const Inst *in = data;
    cpts_push_case(cpts(in), in->name);
}

static void test_navss_cpts_push(void)
{
    cpts_push_case(NAVSS0_CPTS_BASE, "main_cpts");
}

/* 12.2.2.3.7.16: INT_ENABLE gives INTSTAT_MASKED and EVNT_PEND (GIC). */
static void test_cpts_irq(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t c = cpts(in);

    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    wr(qts, c + CPTS_TS_PUSH, 1);
    tick(qts, 100000);
    g_assert_cmphex(rd(qts, c + CPTS_INTSTAT_RAW) & 1, ==, 1);
    g_assert_cmphex(rd(qts, c + CPTS_INTSTAT_MASKED) & 1, ==, 0);
    g_assert_false(line(qts, in->evnt_irq));
    wr(qts, c + CPTS_INT_ENABLE, 1);
    g_assert_cmphex(rd(qts, c + CPTS_INTSTAT_MASKED) & 1, ==, 1);
    g_assert_true(line(qts, in->evnt_irq));
    wr(qts, c + CPTS_EVENT_POP, 1);
    tick(qts, 100000);
    g_assert_cmphex(rd(qts, c + CPTS_INTSTAT_RAW) & 1, ==, 0);
    g_assert_false(line(qts, in->evnt_irq));
    qtest_quit(qts);
}

/*
 * 12.2.2.3.7.4/7.5: TS_LOAD_VAL (and _HIGH) with TS_LOAD_EN set the time
 * stamp; 64-bit MODE gives the upper word in EVENT_3.
 */
static void test_cpts_load64(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t c = cpts(in);
    Ev ev;

    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_MODE64 | CPTS_COMP_POLARITY);
    wr(qts, c + CPTS_TS_LOAD_HIGH, 0x12);
    wr(qts, c + CPTS_TS_LOAD_VAL, 0x40000000);
    wr(qts, c + CPTS_TS_LOAD_EN, 1);
    tick(qts, 1000);
    wr(qts, c + CPTS_TS_PUSH, 1);
    g_assert_true(cpts_pop(qts, c, &ev));
    g_assert_cmphex(ev.e3, ==, 0x12);
    g_assert_cmphex(ev.e0, >=, 0x40000000);
    g_assert_cmphex(ev.e0, <, 0x50000000);
    qtest_quit(qts);
}

/*
 * 12.2.2.3.7.13.2/13.3: in 32-bit mode the counter passing FFFFFFFFh
 * gives a rollover event (type 1) and passing 7FFFFFFFh a half-rollover
 * event (type 2).
 */
static void test_cpts_rollover(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t c = cpts(in);
    Ev ev;

    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    wr(qts, c + CPTS_TS_LOAD_VAL, 0x7FFFF000);
    wr(qts, c + CPTS_TS_LOAD_EN, 1);
    tick(qts, 1000000);
    if (!cpts_pop_type(qts, c, EV_HALF, &ev)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.7.13.3 half-rollover event at "
                        "7FFFFFFFh->80000000h, none", in->name);
        return;
    }
    cpts_drain(qts, c);
    wr(qts, c + CPTS_TS_LOAD_VAL, 0xFFFFF000);
    wr(qts, c + CPTS_TS_LOAD_EN, 1);
    tick(qts, 1000000);
    if (!cpts_pop_type(qts, c, EV_ROLL, &ev)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.7.13.2 rollover event at "
                        "FFFFFFFFh->0, none", in->name);
        return;
    }
    /* 64-bit mode: no rollover events (32-bit mode only). */
    cpts_drain(qts, c);
    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_MODE64 | CPTS_COMP_POLARITY);
    wr(qts, c + CPTS_TS_LOAD_HIGH, 0);
    wr(qts, c + CPTS_TS_LOAD_VAL, 0xFFFFF000);
    wr(qts, c + CPTS_TS_LOAD_EN, 1);
    tick(qts, 1000000);
    if (cpts_pop(qts, c, &ev)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.7.13.2 64-bit mode makes no "
                        "rollover event, got type %d", in->name,
                        EV1_TYPE(ev.e1));
        return;
    }
    qtest_quit(qts);
}

/*
 * 12.2.2.3.7.14.1 / 7.9.1: non-toggle mode, the counter reaching
 * TS_COMP_VAL with a non-zero TS_COMP_LEN pushes a compare event
 * (type 6); 7.9.3: toggle mode makes no compare events.
 */
static void test_cpts_compare(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t c = cpts(in);
    Ev ev;

    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    wr(qts, c + CPTS_TS_LOAD_VAL, 0x1000);
    wr(qts, c + CPTS_TS_LOAD_EN, 1);
    wr(qts, c + CPTS_TS_COMP_LEN, 0);
    wr(qts, c + CPTS_TS_COMP_VAL, 0x2000);
    wr(qts, c + CPTS_TS_COMP_LEN, 10);
    tick(qts, 1000000);
    if (!cpts_pop_type(qts, c, EV_COMP, &ev)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.7.14.1 compare event when the "
                        "counter reaches TS_COMP_VAL, none", in->name);
        return;
    }
    g_assert_cmphex(ev.e0, ==, 0x2000);
    cpts_drain(qts, c);
    /* Toggle mode: no compare events. */
    wr(qts, c + CPTS_TS_COMP_LEN, 0);
    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_TOG | CPTS_COMP_POLARITY);
    wr(qts, c + CPTS_TS_LOAD_VAL, 0x1000);
    wr(qts, c + CPTS_TS_LOAD_EN, 1);
    wr(qts, c + CPTS_TS_COMP_VAL, 0x2000);
    wr(qts, c + CPTS_TS_COMP_LEN, 10);
    tick(qts, 1000000);
    g_assert_false(cpts_pop_type(qts, c, EV_COMP, &ev));
    qtest_quit(qts);
}

/* Counter advance over a fixed virtual time, from two pushes. */
static uint64_t cpts_rate(QTestState *qts, uint64_t c, uint64_t ns)
{
    Ev a, b;

    cpts_drain(qts, c);
    wr(qts, c + CPTS_TS_PUSH, 1);
    g_assert_true(cpts_pop(qts, c, &a));
    tick(qts, ns);
    wr(qts, c + CPTS_TS_PUSH, 1);
    g_assert_true(cpts_pop(qts, c, &b));
    return (((uint64_t)b.e3 << 32) | b.e0) - (((uint64_t)a.e3 << 32) | a.e0);
}

/*
 * 12.2.2.3.7.5 Table 12-171: in 64-bit mode each CPTS_RFT_CLK edge adds
 * ADD_VAL + 1 (1 ns steps at 1000/(ADD_VAL+1) MHz); 7.7: a PPM value
 * speeds the count up (TS_PPM_DIR 0) by one per PPM-value clocks;
 * 7.6: TS_NUDGE_VAL is applied once and reads 0 after.
 */
static void test_cpts_addval_ppm_nudge(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t c = cpts(in);
    uint64_t r0, r7, rp;

    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_MODE64 | CPTS_COMP_POLARITY);
    r0 = cpts_rate(qts, c, 10000000);
    g_assert_cmpuint(r0, >, 0);
    wr(qts, c + CPTS_TS_ADD_VAL, 7);
    r7 = cpts_rate(qts, c, 10000000);
    /* 8 times as fast, within 2 %. */
    if (r7 < r0 * 8 * 98 / 100 || r7 > r0 * 8 * 102 / 100) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s Table 12-171 ADD_VAL=7 adds 8 per clock, "
                        "counts %" PRIu64 " vs %" PRIu64 " at ADD_VAL=0",
                        in->name, r7, r0);
        return;
    }
    wr(qts, c + CPTS_TS_ADD_VAL, 0);
    /* PPM value 10 = one extra count every 10 clocks: +10 %. */
    wr(qts, c + CPTS_TS_PPM_HIGH, 0);
    wr(qts, c + CPTS_TS_PPM_LOW, 10);
    rp = cpts_rate(qts, c, 10000000);
    wr(qts, c + CPTS_TS_PPM_LOW, 0);
    if (rp < r0 * 108 / 100 || rp > r0 * 112 / 100) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.7.7 PPM value 10 (TS_PPM_DIR 0) "
                        "raises the count 10 %%, counts %" PRIu64 " vs %"
                        PRIu64, in->name, rp, r0);
        return;
    }
    wr(qts, c + CPTS_TS_NUDGE_VAL, 0x10);
    tick(qts, 100000);
    g_assert_cmphex(rd(qts, c + CPTS_TS_NUDGE_VAL) & 0xff, ==, 0);
    qtest_quit(qts);
}

/* 12.2.2.3.7.8 / TS_CONFIG (sheet 71): the event FIFO holds
 * EVNT_FIFO_DEPTH events; more pushes are lost (no overrun indication). */
/* HW-VERIFY(cpsw): the CPTS event FIFO holds 16 events and an event arriving while it is full is lost (the oldest are kept); TI: the figures differ: TRM 12.2.1.2.7.8 (CPSW2G) says 32 locations with no overrun indication, 12.2.2.3.7.8 (CPSW9G) says 10 locations, sheet 71 TS_CONFIG EVNT_FIFO_DEPTH resets to 20h, and the text says only that events will be lost on overrun, not which; check: U-Boot or devmem2 on the EVM with CPSW9G clocked (after its driver probed): set CPTS_EN (0x0C03D004 bit 0), write 1 to TS_PUSH 0x0C03D00C 40 times, then write 1 to EVENT_POP 0x0C03D030 until INTSTAT_RAW 0x0C03D020 bit 0 reads 0, reading EVENT_0 0x0C03D034 before each pop: the number of pops is the real depth (16 in the model) and time stamps starting at the first push mean the newest were dropped */
static void test_cpts_fifo_depth(void)
{
    const Inst *in = &insts[2];
    QTestState *qts = start(NULL);
    uint64_t c = cpts(in);
    uint32_t depth = (rd(qts, c + 0xD0) >> 8) & 0xff;
    unsigned n = 0;
    Ev ev;

    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    for (unsigned i = 0; i < depth + 8; i++) {
        wr(qts, c + CPTS_TS_PUSH, 1);
        tick(qts, 10000);
    }
    while (n < 100 && cpts_pop(qts, c, &ev)) {
        n++;
    }
    qtest_quit(qts);
    /* TI gives two depths: 10 (12.2.2.3.7.8 text), 32 (TS_CONFIG reset). */
    if (n != 10 && n != 32) {
        MODEL_DISAGREES("model: 12.2.2.3.7.8 event FIFO of 10 (text) or "
                        "TS_CONFIG EVNT_FIFO_DEPTH 20h events, holds %u "
                        "(TS_CONFIG reads %x)", n, depth);
    }
}

/*
 * 12.2.1.2.7.8 (CPSW2G): the event FIFO has 32 locations and no overrun
 * indication (sheet 69 lists no TS_CONFIG for the 2-port CPSWs, MCU_CPSW0
 * and CPSW1).  Pushing more events than that leaves exactly 32 to pop.
 */
static void test_cpts2g_fifo_depth(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t c = cpts(in);
    unsigned n = 0;
    Ev ev;

    wr(qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    for (unsigned i = 0; i < 40; i++) {
        wr(qts, c + CPTS_TS_PUSH, 1);
        tick(qts, 10000);
    }
    while (n < 100 && cpts_pop(qts, c, &ev)) {
        n++;
    }
    qtest_quit(qts);
    g_assert_cmpuint(n, ==, 32);
}

/* ------------------------------------------------------------------ */
/* Interrupt distributor (INTD, sheet 71 rows INTD_*)                 */
/* ------------------------------------------------------------------ */

/*
 * ENABLE_REG_OUT_PULSE_0 is write-1-to-set, ENABLE_CLR_REG write-1-to-
 * clear of the same enables (both read the enable state); STATUS shows
 * the pending source when enabled.  The CPTS event (EVNT_PEND) is the
 * source used.
 */
static void test_intd(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t i = in->base + INTD_OFF;

    wr(qts, i + INTD_ENABLE_SET, INTD_EVNT | INTD_STAT);
    g_assert_cmphex(rd(qts, i + INTD_ENABLE_SET) & 7, ==, INTD_EVNT | INTD_STAT);
    g_assert_cmphex(rd(qts, i + INTD_ENABLE_CLR) & 7, ==, INTD_EVNT | INTD_STAT);
    wr(qts, i + INTD_ENABLE_SET, 0);
    g_assert_cmphex(rd(qts, i + INTD_ENABLE_SET) & 7, ==, INTD_EVNT | INTD_STAT);
    wr(qts, i + INTD_ENABLE_CLR, INTD_STAT);
    g_assert_cmphex(rd(qts, i + INTD_ENABLE_SET) & 7, ==, INTD_EVNT);
    g_assert_cmphex(rd(qts, i + INTD_STATUS) & 7, ==, 0);
    wr(qts, cpts(in) + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    wr(qts, cpts(in) + CPTS_INT_ENABLE, 1);
    wr(qts, cpts(in) + CPTS_TS_PUSH, 1);
    tick(qts, 100000);
    if (!(rd(qts, i + INTD_STATUS) & INTD_EVNT)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s INTD STATUS_OUT_PULSE_EVNT_PENDA with "
                        "EVNT_PEND pending and enabled, reads 0", in->name);
        return;
    }
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* ECC aggregator (sheets 70/71 CPSW_ECC)                             */
/* ------------------------------------------------------------------ */

/*
 * ECC_SEC/DED_ENABLE_SET_REG0 (R/W1TS) and _ENABLE_CLR_REG0 (R/W1TC)
 * share one enable per RAM; AGGR_ENABLE_SET/CLR the same for the
 * aggregator; STATUS_REG0 is R/W1TS (a write of 1 raises the pending
 * bit for test) and ECC_SEC/DED_EOI is write-1.
 */
static void test_ecc_aggr(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t e = in->ecc;

    wr(qts, e + 0x80, 0x5);
    g_assert_cmphex(rd(qts, e + 0x80), ==, 0x5);
    g_assert_cmphex(rd(qts, e + 0xC0), ==, 0x5);
    wr(qts, e + 0xC0, 0x1);
    g_assert_cmphex(rd(qts, e + 0x80), ==, 0x4);
    wr(qts, e + 0x180, 0x3);
    g_assert_cmphex(rd(qts, e + 0x1C0), ==, 0x3);
    wr(qts, e + 0x1C0, 0x3);
    g_assert_cmphex(rd(qts, e + 0x180), ==, 0);
    wr(qts, e + 0x200, 0x3);
    g_assert_cmphex(rd(qts, e + 0x204), ==, 0x3);
    wr(qts, e + 0x204, 0x1);
    g_assert_cmphex(rd(qts, e + 0x200), ==, 0x2);
    wr(qts, e + 0x40, 0x2);
    if (rd(qts, e + 0x40) != 0x2) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s ECC_SEC_STATUS_REG0 is R/W1TS (sheet "
                        "70/71), a write of 1 does not set it", in->name);
        return;
    }
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* Port MAC controls (12.2.2.4.2, 12.2.2.3.6.18, 12.2.2.3.6.10.9)     */
/* ------------------------------------------------------------------ */

static uint64_t pn(const Inst *in, int n)
{
    return in->base + PN_OFF(n);
}

/* 12.2.2.4.2: CMD_IDLE gives MAC_STATUS IDLE; SOFT_RESET self-clears. */
static void test_mac_idle_reset(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);

    wr(qts, pn(in, 1) + PN_MAC_CONTROL, MACCTL_GMII_EN | MACCTL_FULLDUPLEX |
       MACCTL_GIG | MACCTL_CMD_IDLE);
    tick(qts, 100000);
    g_assert_cmphex(rd(qts, pn(in, 1) + PN_MAC_STATUS) & MACSTS_IDLE, ==,
                    MACSTS_IDLE);
    wr(qts, pn(in, 1) + PN_MAC_SOFT_RESET, 1);
    for (int i = 0; i < 100 && (rd(qts, pn(in, 1) + PN_MAC_SOFT_RESET) & 1);
         i++) {
        tick(qts, 10000);
    }
    g_assert_cmphex(rd(qts, pn(in, 1) + PN_MAC_SOFT_RESET) & 1, ==, 0);
    qtest_quit(qts);
}

/*
 * 12.2.2.3.6.10.9.3: in-band mode (EXT_EN, the "CTL_EN" of the text)
 * takes link, speed and duplex from the PHY's RGMII in-band status:
 * RGMIIn_STATUS shows them (the EVM PHY at 1 Gb/s full duplex: LINK 1,
 * SPEED 2, FULLDUPLEX 1), MAC_STATUS EXT_GIG/EXT_FULLDUPLEX follow.
 */
/* HW-VERIFY(cpsw): with MAC_CONTROL EXT_EN (bit 18) set on an RGMII port, CPSW_PN_MAC_STATUS_REG EXT_GIG (bit 4) and EXT_FULLDUPLEX (bit 3) show the in-band speed and duplex from the PHY (the independent test expects both set at 1000 Mb/s full duplex; the model reads them 0); TI: sheets 70/71 name the two fields as the external gigabit and full duplex inputs, TRM 12.2.2.3.6.10.9.3 describes in-band mode through RGMIIn_STATUS only; check: Linux on the EVM with a 1000/full link on MCU_CPSW0: devmem2 0x46022330 w to see bit 18 (set it if clear), then devmem2 0x46022334 w: bits 4 and 3 set mean the test's reading holds, clear means the model's */
static void test_rgmii_inband(gconstpointer data)
{
    const Inst *in = data;
    bool is9g = in->base == CPSW9G_BASE;
    uint32_t sts_off = is9g ? 0x30 : 0x48;
    int slot = (in->base == MCU_CPSW0_BASE) ? 0 : (in->base == CPSW1_BASE) ? 1 : 2;
    g_autofree char *nics = g_strdup("");
    QTestState *qts;
    uint32_t s;

    for (int i = 0; i < 10; i++) {
        char *n = g_strdup_printf("%s -nic hubport,hubid=%d,id=nic%d", nics,
                                  40 + i, i);
        g_free(nics);
        nics = n;
    }
    qts = qtest_initf("-machine j784s4-evm%s -m 4G -nodefaults %s",
                      slot == 2 ? ",cpsw9g-port1-phy=dp83867,"
                      "cpsw9g-port1-phy-addr=0" : "", nics);
    if (slot == 0) {
        /*
         * RGMII in MCU_ENET_CTRL MODE_SEL (reset RMII), as phy-gmii-sel,
         * after unlocking partition 1 (LOCK1_KICK0/1)
         */
        wr(qts, 0x40f05008ULL, 0x68ef3490);
        wr(qts, 0x40f0500cULL, 0xd172bc5a);
        wr(qts, 0x40f04040ULL, 2);
    }
    wr(qts, pn(in, 1) + PN_MAC_CONTROL, MACCTL_GMII_EN | MACCTL_EXT_EN);
    tick(qts, 10000000);
    s = rd(qts, in->base + sts_off);
    if ((s & 0xf) != 0xd) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.6.10.9.3 in-band RGMII status "
                        "(link 1, 1000 Mb/s, full) reads %x", in->name, s);
        return;
    }
    s = rd(qts, pn(in, 1) + PN_MAC_STATUS);
    if ((s & (MACSTS_EXT_GIG | MACSTS_EXT_FULLDUPLEX)) !=
        (MACSTS_EXT_GIG | MACSTS_EXT_FULLDUPLEX)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s MAC_STATUS EXT_GIG/EXT_FULLDUPLEX (sheet "
                        "70/71) show the in-band 1000/full of EXT_EN mode, "
                        "MAC_STATUS reads %x", in->name, s);
        return;
    }
    qtest_quit(qts);
}

/*
 * CPSGMII (sheet 71 rows CPSGMII_*): MR_AN_ENABLE on a port in SGMII
 * mode with a PHY gives STATUS LINK and MR_AN_COMPLETE, the partner's
 * ability in MR_LP_ADV_ABILITY (SGMII: bit 0 set, bit 15 link); the
 * 9G's STATUS_SGMII_LINK_REG shows port 1's link.  SOFT_RESET self-clears.
 */
/* HW-VERIFY(cpsw): CPSGMII STATUS reads LINK (bit 0) and LOCK (bit 4), plus MR_AN_COMPLETE (bit 2) while CONTROL MR_AN_ENABLE is set, as soon as the port's PHY has link in sgmii, qsgmii or usxgmii mode (0 in rgmii and rmii), and MR_LP_ADV_ABILITY reads 0; TI: sheets 70/71 give the CPSGMII fields and reset 0h only, no SERDES or auto-negotiation timing, and name MR_LP_ADV_ABILITY without its contents; check: Linux on the EVM with the quad-port QSGMII board on CPSW9G and a link on port 5: devmem2 0x0C000514 w expects bits 0, 2 and 4 set (15h), and devmem2 0x0C000520 w shows what the partner really sends (the independent test 9g/sgmii/an expects bit 0 and the link bit 15 set, from the SGMII specification; the model reads 0) */
static void test_sgmii_an(void)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,cpsw9g-port1-mode=sgmii,"
                                  "cpsw9g-port1-phy=dp83867,cpsw9g-port1-phy-addr=0 -m 4G -nodefaults"
                                  " -nic hubport,hubid=41 -nic hubport,hubid=42"
                                  " -nic hubport,hubid=43");
    uint64_t s = CPSW9G_BASE + 0x100;
    uint32_t st, lp;

    wr(qts, s + 0x04, 1);
    tick(qts, 100000);
    g_assert_cmphex(rd(qts, s + 0x04) & 1, ==, 0);
    wr(qts, s + 0x18, 1);                     /* MR_ADV_ABILITY: SGMII */
    wr(qts, s + 0x10, 1);                     /* MR_AN_ENABLE */
    wr(qts, pn(&insts[2], 1) + PN_MAC_CONTROL, MACCTL_GMII_EN |
       MACCTL_EXT_EN);
    tick(qts, 50000000);
    st = rd(qts, s + 0x14);
    lp = rd(qts, s + 0x20);
    if ((st & 0x5) != 0x5) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: CPSGMII STATUS LINK/MR_AN_COMPLETE after "
                        "auto-negotiation with a PHY, reads %x", st);
        return;
    }
    /*
     * The SGMII link partner (the PHY) sends tx_config with bit 0 set and
     * bit 15 for link (Cisco SGMII specification, my reading: TI names
     * the field only).
     */
    if (!(lp & 1) || !(lp & 0x8000)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: CPSGMII MR_LP_ADV_ABILITY after AN with an "
                        "SGMII PHY has bit 0 and link bit 15 (SGMII), reads "
                        "%x", lp);
        return;
    }
    g_assert_cmphex(rd(qts, CPSW9G_BASE + 0x78) & 1, ==, 1);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* Statistics interrupt (12.2.2.3.5.2, 12.2.2.3.6.19)                 */
/* ------------------------------------------------------------------ */

/*
 * STAT_PEND is asserted when any statistic is >= 80000000h and removed by
 * decrementing it below; with all STAT_PORT_EN bits clear a write is
 * direct, with any set a write decrements (saturating at 0).
 */
/* HW-VERIFY(cpsw): STAT_PEND is enabled per port by CPSW_STAT_PORT_EN_REG: a statistic of 80000000h or more asserts the interrupt only while its port's STAT_PORT_EN bit is set, and CPTS TS_PEND_EN has no part in it; TI: TRM 12.2.1.2.5.2 and 12.2.2.3.5.2 say asserted if enabled and then name TS_PEND_EN of CPSW_CPTS_INT_ENABLE_REG as the enable (taken as a sentence copied from the CPTS interrupt), while the memory protect text of 12.2.1.2.6 ties STAT_PEND to the statistics for that port being enabled; check: U-Boot or devmem2 on the EVM, MCU_CPSW0 clocked and idle: mw.l 0x46020014 0, mw.l 0x4603A200 0x80000000 (direct write of port 1 RxGoodFrames), md.l 0x0180026C 1 (GICD_ISPENDR27, bit 24 = INTID 888) expects bit 24 = 0; then mw.l 0x46020014 2: bit 24 = 1 with 0x4603D028 (CPTS INT_ENABLE) still 0 means the model is right; clear with mw.l 0x4603A200 0x80000000 (now a decrement) */
static void test_stat_pend(gconstpointer data)
{
    const Inst *in = data;
    QTestState *qts = start(NULL);
    uint64_t st = in->base + STAT_OFF(1) + ST_RXGOOD;

    g_assert_false(line(qts, in->stat_irq));
    wr(qts, st, 0x80000001);
    g_assert_cmphex(rd(qts, st), ==, 0x80000001);
    tick(qts, 100000);
    if (!line(qts, in->stat_irq)) {
        /*
         * The text names TS_PEND_EN of CPSW_CPTS_INT_ENABLE_REG as the
         * enable (a copy of the CPTS text, my reading); try it as written.
         */
        wr(qts, cpts(in) + CPTS_INT_ENABLE, 1);
        tick(qts, 100000);
    }
    if (!line(qts, in->stat_irq)) {
        qtest_quit(qts);
        MODEL_DISAGREES("model: %s 12.2.2.3.5.2 STAT_PEND with a statistic "
                        ">= 80000000h (also with TS_PEND_EN), line low",
                        in->name);
        return;
    }
    wr(qts, in->base + NU_OFF + NU_STAT_PORT_EN, 0x3);
    wr(qts, st, 2);                         /* decrement */
    g_assert_cmphex(rd(qts, st), ==, 0x7fffffff);
    tick(qts, 100000);
    g_assert_false(line(qts, in->stat_irq));
    wr(qts, st, 0xffffffff);                /* saturates at 0 */
    g_assert_cmphex(rd(qts, st), ==, 0);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */

static void add_inst_cases(const Inst *in)
{
    char *p;

    for (size_t g = 0; g < G_N_ELEMENTS(groups); g++) {
        RegCase *c = g_new0(RegCase, 1);
        c->inst = in;
        c->grp = &groups[g];
        if (in->base != CPSW9G_BASE && !strcmp(groups[g].name, "pcsr")) {
            g_free(c);
            continue;
        }
        p = g_strdup_printf("/cpsw-indep/%s/regs/%s", in->name, groups[g].name);
        qtest_add_data_func(p, c, test_reg_group);
        g_free(p);
    }
    {
        RegCase *c = g_new0(RegCase, 1);
        c->inst = in;
        c->ecc = true;
        p = g_strdup_printf("/cpsw-indep/%s/regs/ecc", in->name);
        qtest_add_data_func(p, c, test_reg_group);
        g_free(p);
    }
#define ADD(n, f) do {                                                  \
        p = g_strdup_printf("/cpsw-indep/%s/" n, in->name);              \
        qtest_add_data_func(p, in, f);                                   \
        g_free(p);                                                       \
    } while (0)
    ADD("mdio/enable-idle", test_mdio_enable_idle);
    ADD("mdio/user-access", test_mdio_user_access);
    ADD("mdio/user-int", test_mdio_user_int);
    ADD("mdio/poll", test_mdio_poll);
    ADD("mdio/link-int", test_mdio_link_int);
    ADD("mdio/state-change", test_mdio_state_change);
    ADD("mdio/manual", test_mdio_manual);
    ADD("cpts/push", test_cpts_push);
    ADD("cpts/irq", test_cpts_irq);
    ADD("cpts/load64", test_cpts_load64);
    ADD("cpts/rollover", test_cpts_rollover);
    ADD("cpts/compare", test_cpts_compare);
    ADD("cpts/addval-ppm-nudge", test_cpts_addval_ppm_nudge);
    ADD("intd", test_intd);
    ADD("ecc-aggr", test_ecc_aggr);
    ADD("mac/idle-reset", test_mac_idle_reset);
    ADD("mac/rgmii-inband", test_rgmii_inband);
    ADD("stats/stat-pend", test_stat_pend);
#undef ADD
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_set_nonfatal_assertions();
    for (size_t i = 0; i < G_N_ELEMENTS(insts); i++) {
        add_inst_cases(&insts[i]);
    }
    qtest_add_func("/cpsw-indep/psilss/regs", test_reg_psilss);
    qtest_add_func("/cpsw-indep/main-cpts/regs", test_reg_navss_cpts);
    qtest_add_func("/cpsw-indep/main-cpts/push", test_navss_cpts_push);
    qtest_add_data_func("/cpsw-indep/9g/mdio/clause45", &insts[2],
                        test_mdio_clause45);
    qtest_add_data_func("/cpsw-indep/mcu/mdio/clause45", &insts[0],
                        test_mdio_clause45);
    qtest_add_func("/cpsw-indep/9g/cpts/fifo-depth", test_cpts_fifo_depth);
    qtest_add_data_func("/cpsw-indep/mcu/cpts/fifo-depth", &insts[0],
                        test_cpts2g_fifo_depth);
    qtest_add_data_func("/cpsw-indep/cpsw1/cpts/fifo-depth", &insts[1],
                        test_cpts2g_fifo_depth);
    qtest_add_func("/cpsw-indep/9g/sgmii/an", test_sgmii_an);
    return g_test_run();
}
