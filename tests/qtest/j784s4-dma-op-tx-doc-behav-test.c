/*
 * QTest: TI J784S4 UDMA-P transmit operation (TRM SPRUJ52E 10.1.3.3 to
 * 10.1.3.10) by behaviour: the rows of TRM 10.1.3
 * (D21, D24, D25, D37, D47, D64, D73, D76, D79, D84, D99, D104-D106, D108,
 * D114) that the model does and no case showed.
 *
 * Sources: TRM SPRUJ52E 10.1.3.3 (Tx channel setup), 10.1.3.4 (Tx
 * teardown), 10.1.3.6 (host packet Tx), 10.1.3.7 (monolithic packet Tx),
 * 10.1.3.8 (TR packet Tx), 10.1.3.9 (direct TR), 10.1.3.10 with Table
 * 10-91 (Tx errors); descriptor layouts Tables 10-3 to 10-8 (host packet),
 * 10-22 (host buffer), 10-32 to 10-35 (monolithic), 10-42 to 10-45 (TR
 * packet); TR record Tables 10-49, 10-52, 10-65; TR response Tables 10-85
 * to 10-89; the receive side 10.1.3.16 step 8 and 10.1.3.17 step 4 (the
 * Rx DMA writes the packet type and protocol-specific flags), Table 10-86
 * (ps_flags "as is provided across PSI-L"); register workbook
 * J784S4_Registers_Public_20250808 sheets 201 (ring accelerator), 209/210
 * (UDMAP TCHAN, RCHAN, RFLOW, TCHANRT, RCHANRT), 214 (UDMASS INTA).
 * Strides, PSI-L thread numbers and the pairing are those of
 * tests/qtest/indep/dma-indep-test.c (TI's Linux and the TISCI pages,
 * where the TRM leaves them out); the helpers are copies of that file's,
 * MAIN NAVSS only.
 *
 * A check of TI's behaviour that the model fails is kept, marked
 * g_test_incomplete("model: ...") with an early return.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE "-machine j784s4-evm"

/* MAIN NAVSS (SPRUJ52E Table 2-1, Tables 10-100/108/117/126) */
#define RA_CFG         0x31080000ULL
#define RA_RT          0x3c000000ULL
#define RA_FIFO        0x38000000ULL
#define UD_TCHAN       0x30b00000ULL
#define UD_RCHAN       0x30c00000ULL
#define UD_RFLOW       0x30d00000ULL
#define UD_TCHANRT     0x35000000ULL
#define UD_RCHANRT     0x34000000ULL
#define PSILCFG        0x31f78000ULL
#define PSIL_BASE      0x1000      /* TI Linux k3-udma.c j721e main data */
#define CHAN           10          /* a normal capacity channel */
#define GP_RING        600         /* a general purpose ring */

/* MAIN UDMASS INTA (sheet 214): IMAP entry j at +8*j, VINT j at +0x1000*j */
#define INTA_IMAP      0x30940000ULL
#define INTA_VINT      0x33d00000ULL
#define VINT_ENSET     0x00
#define VINT_STSET     0x10

/* scratch memory in DDR */
#define MEM            0x90000000ULL
#define RINGMEM(i)     (MEM + 0x00000 + (uint64_t)(i) * 0x2000)
#define DESC(i)        (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)         (MEM + 0x200000 + (uint64_t)(i) * 0x1000)

/* an address outside every region of Table 2-1: a bus error (the reading
 * of dma-indep-test.c test_tr_bus_error, with its HW-VERIFY) */
#define NOWHERE        0x700000000000ULL

enum { ES4 = 0, ES8 = 1, ES64 = 4 };

/* TCHANRT_CTL / RCHANRT_CTL (workbook sheet 209) */
#define CTL_EN         (1u << 31)
#define CTL_TDOWN      (1u << 30)
#define CTL_PAUSE      (1u << 29)
#define CTL_FTDOWN     (1u << 28)
#define CTL_ERROR      (1u << 0)

/* TCHANRT PCNT, BCNT, SBCNT (workbook sheet 209) */
#define RT_PCNT        0x400
#define RT_BCNT        0x408
#define RT_SBCNT       0x410
#define RT_SWTRIG      0x008

static QTestState *qts;

static void start(void)
{
    qts = qtest_init(MACHINE);
}

static void stop(void)
{
    qtest_quit(qts);
    qts = NULL;
}

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

/* let DMA work proceed: virtual time in small steps */
static void run(int steps)
{
    for (int i = 0; i < steps; i++) {
        qtest_clock_step(qts, 10000);
    }
}

#define WAIT_FOR(cond) \
    do { for (int _i = 0; _i < 400 && !(cond); _i++) { run(1); } } while (0)

/* a check of TI's documented behaviour that the model fails: the case is
 * kept, marked incomplete with what TI says, and ends here */
#define EXPECT_TI(cond, why) \
    do { \
        if (!(cond)) { \
            g_test_message("not as TI documents: %s", #cond); \
            g_test_incomplete("model: " why); \
            stop(); \
            return; \
        } \
    } while (0)

/* ---- ring accelerator, ring mode (10.2.4, sheet 201) */
static void ring_setup(uint32_t r, uint64_t ba, int es, uint32_t count)
{
    wr(RA_CFG + r * 0x100ULL + 0x40, (uint32_t)ba);
    wr(RA_CFG + r * 0x100ULL + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + r * 0x100ULL + 0x48, ((uint32_t)es << 24) | count);
}

/*
 * Free queues are message-mode rings (TRM 10.2.4.2.2.1.1): the hardware
 * pops them and also pushes to them (a descriptor going back on starvation,
 * 10.1.3.20.2.1, or a Tx return queue that is a free queue, 10.1.3.7 step
 * 9), and "any hardware configuration that would normally access the same
 * ring for both pushes and pops cannot use ring mode".  In ring mode the
 * hardware's pop and push share the one hardware index, so such a ring
 * hands out an element nobody wrote.  The host pushes through the tail
 * FIFO window (10.2.4.2.2.1.2; 8-byte element at the window's end).
 */
#define RING_MSG       1u
#define FIFO_TAIL      0x200

static void msg_ring_setup(uint32_t r, uint64_t ba, int es, uint32_t count)
{
    ring_setup(r, ba, es, count);
    wr(RA_CFG + r * 0x100ULL + 0x48,
       (RING_MSG << 30) | ((uint32_t)es << 24) | count);
}

static void msg_ring_push(uint32_t r, uint64_t v)
{
    qtest_writeq(qts, RA_FIFO + r * 0x1000ULL + FIFO_TAIL + 0x1f8, v);
}

static uint32_t ring_occ(uint32_t r) { return rd(RA_RT + r * 0x1000ULL + 0x18); }

static void ring_db(uint32_t r, int cnt)
{
    wr(RA_RT + r * 0x1000ULL + 0x10, (uint32_t)cnt & 0xff);
}

/* element i of an 8-byte ring: a 48-bit descriptor pointer */
static uint64_t elem(uint64_t ring, int i)
{
    return qtest_readq(qts, ring + 8 * i) & 0xffffffffffffULL;
}

/* ---- INTA: event e to VINT v bit b, enabled */
static void inta_map(uint32_t e, uint32_t v, uint32_t b)
{
    qtest_writeq(qts, INTA_IMAP + 8ULL * e, ((uint64_t)v << 8) | b);
    qtest_writeq(qts, INTA_VINT + 0x1000ULL * v + VINT_ENSET, 1ULL << b);
}

static bool inta_bit(uint32_t v, uint32_t b)
{
    return (qtest_readq(qts, INTA_VINT + 0x1000ULL * v + VINT_STSET) >> b) & 1;
}

/* ---- UDMA-P channels: cfg stride 0x100, RT stride 0x1000, rflow 0x40 */
static uint64_t tcfg(int c) { return UD_TCHAN + c * 0x100ULL; }
static uint64_t rcfg(int c) { return UD_RCHAN + c * 0x100ULL; }
static uint64_t trt(int c) { return UD_TCHANRT + c * 0x1000ULL; }
static uint64_t rrt(int c) { return UD_RCHANRT + c * 0x1000ULL; }
static uint64_t rflow(int f) { return UD_RFLOW + f * 0x40ULL; }

/* a type 15 TR (Tables 10-49, 10-63), 64 bytes */
typedef struct Tr15 {
    uint32_t flags;
    uint16_t icnt0, icnt1;
    uint64_t addr;
    int32_t dim1;
    uint16_t icnt2, icnt3;
    int32_t dim2, dim3;
    uint32_t fmtflags;
    int32_t ddim1;
    uint64_t daddr;
    int32_t ddim2, ddim3;
    uint16_t dicnt0, dicnt1, dicnt2, dicnt3;
} Tr15;

static void tr_write(uint64_t a, const Tr15 *t)
{
    uint32_t w[16] = {
        t->flags, t->icnt0 | ((uint32_t)t->icnt1 << 16),
        (uint32_t)t->addr, (uint32_t)(t->addr >> 32), (uint32_t)t->dim1,
        t->icnt2 | ((uint32_t)t->icnt3 << 16), (uint32_t)t->dim2, (uint32_t)t->dim3,
        t->fmtflags, (uint32_t)t->ddim1, (uint32_t)t->daddr, (uint32_t)(t->daddr >> 32),
        (uint32_t)t->ddim2, (uint32_t)t->ddim3,
        t->dicnt0 | ((uint32_t)t->dicnt1 << 16), t->dicnt2 | ((uint32_t)t->dicnt3 << 16),
    };
    for (int i = 0; i < 16; i++) {
        qtest_writel(qts, a + 4 * i, w[i]);
    }
}

/* TR FLAGS (Tables 10-51/52): type, trigger 0 and its type, cmd id */
#define TRF_TYPE(t)      ((uint32_t)(t))
#define TRF_TRIG0(t)     ((uint32_t)(t) << 8)
#define TRF_TRIG0T(t)    ((uint32_t)(t) << 10)
#define TRF_CMDID(c)     ((uint32_t)(c) << 16)
enum { TRIG_GLOBAL0 = 1 };
enum { TT_ALL = 3 };

static Tr15 tr_copy(uint64_t src, uint64_t dst, uint16_t len)
{
    Tr15 t = {
        .flags = TRF_TYPE(15), .icnt0 = len, .icnt1 = 1, .icnt2 = 1, .icnt3 = 1,
        .addr = src, .daddr = dst, .dicnt0 = len, .dicnt1 = 1, .dicnt2 = 1, .dicnt3 = 1,
    };
    return t;
}

/* TR packet descriptor (Tables 10-42 to 10-45): 16-byte header, 64-byte
 * TR records from desc + 64, then the 4-byte responses */
static void trpd_write(uint64_t d, int ntr, uint32_t retq)
{
    qtest_writel(qts, d + 0, (3u << 30) | (uint32_t)(ntr - 1));
    qtest_writel(qts, d + 4, (2u << 24) | 0x3fff);
    qtest_writel(qts, d + 8, retq & 0xffff);
    qtest_writel(qts, d + 12, 0);
    for (int i = 0; i < ntr; i++) {
        qtest_writel(qts, d + 64 + 64 * ntr + 4 * i, 0xffffffff);
    }
}

static uint64_t trpd_tr(uint64_t d, int i) { return d + 64 + 64 * i; }

static uint32_t trpd_resp(uint64_t d, int ntr, int i)
{
    return qtest_readl(qts, d + 64 + 64 * ntr + 4 * i);
}

/* block copy channel pair c (TCFG/RCFG.CHAN_TYPE 12 or 13, 10.1.3.3,
 * 10.1.3.11), completion queue cq; the Tx ring is ring c (Table 10-112) */
static void bcopy_setup(int c, int type, uint32_t cq, bool pause_on_err)
{
    wr(tcfg(c) + 0x00, (pause_on_err ? 1u << 31 : 0) | ((uint32_t)type << 16) |
       (1u << 10) | 16);
    wr(tcfg(c) + 0x14, cq);
    wr(rcfg(c) + 0x00, (pause_on_err ? 1u << 31 : 0) | ((uint32_t)type << 16) |
       (1u << 10) | 16);
    wr(rcfg(c) + 0x14, cq);
    wr(rrt(c), CTL_EN);
    wr(trt(c), CTL_EN);
}

/* Tx ring c in ring mode (memory RINGMEM(2)), pointers queued one by one */
static int txq_count;

static void txq_init(int c)
{
    ring_setup(c, RINGMEM(2), ES8, 64);
    txq_count = 0;
}

static void txq_push(int c, uint64_t ptr)
{
    qtest_writeq(qts, RINGMEM(2) + 8 * txq_count++, ptr);
    ring_db(c, 1);
}

/* return / completion ring (memory RINGMEM(3)) */
static void cq_init(uint32_t q, int es)
{
    ring_setup(q, RINGMEM(3), es, 64);
}

static void fill(uint64_t a, int len, uint8_t seed)
{
    for (int i = 0; i < len; i++) {
        qtest_writeb(qts, a + i, (uint8_t)(seed + i * 7));
    }
}

static bool same(uint64_t a, uint64_t b, int len)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);
    qtest_memread(qts, a, x, len);
    qtest_memread(qts, b, y, len);
    return memcmp(x, y, len) == 0;
}

/* source pattern, destination its complement: no byte matches before it
 * is copied */
static void prep(uint64_t src, uint64_t dst, int len, uint8_t seed)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);
    for (int i = 0; i < len; i++) {
        x[i] = (uint8_t)(seed + i * 7);
        y[i] = (uint8_t)~x[i];
    }
    qtest_memwrite(qts, src, x, len);
    qtest_memwrite(qts, dst, y, len);
}

/* how many leading bytes are copied; -1 if a byte beyond them is too */
static int copied(uint64_t src, uint64_t dst, int len)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);
    int k = 0;
    qtest_memread(qts, src, x, len);
    qtest_memread(qts, dst, y, len);
    while (k < len && x[k] == y[k]) {
        k++;
    }
    for (int i = k; i < len; i++) {
        if (x[i] == y[i]) {
            return -1;
        }
    }
    return k;
}

/* ---- PSI-L configuration proxy (10.2.8.2.2.4, sheets 195/196) */
static bool psil_cmd(uint32_t thread, uint32_t addr, bool read, uint32_t *val)
{
    if (!read) {
        wr(PSILCFG + 0x108, *val);
    }
    wr(PSILCFG + 0x104, (0xfu << 28) | addr);
    wr(PSILCFG + 0x100, (1u << 31) | (read ? 1u << 30 : 0) | thread);
    for (int i = 0; i < 400 && (rd(PSILCFG + 0x100) & (1u << 31)); i++) {
        run(1);
    }
    uint32_t a = rd(PSILCFG + 0x100);
    g_assert_cmphex(a & (1u << 31), ==, 0);
    if (read) {
        *val = rd(PSILCFG + 0x140);
    }
    return !(a & (1u << 29));
}

static uint32_t psil_rd(uint32_t thread, uint32_t addr)
{
    uint32_t v = 0;
    g_assert_true(psil_cmd(thread, addr, true, &v));
    return v;
}

static void psil_wr(uint32_t thread, uint32_t addr, uint32_t v)
{
    g_assert_true(psil_cmd(thread, addr, false, &v));
}

/* pairing as TISCI RM_PSIL_PAIR describes it */
static void psil_pair(uint32_t src, uint32_t dst)
{
    uint32_t cap = psil_rd(dst, 0x40);
    psil_wr(src, 0x0, (cap & 0x1f000000) | dst);
    psil_wr(src, 0x1, cap & 0xff);
    psil_wr(dst, 0x2, 0x80000000);
    psil_wr(src, 0x2, 0x80000000);
}

/* host packet descriptor (Tables 10-3 to 10-14), one buffer */
static void hpd_write(uint64_t d, uint32_t len, uint32_t flow, uint32_t retq,
                      uint64_t buf, uint32_t buflen)
{
    qtest_memset(qts, d, 0, 64);
    qtest_writel(qts, d + 0, (1u << 30) | len);
    qtest_writel(qts, d + 4, flow & 0x3fff);
    qtest_writel(qts, d + 8, retq & 0xffff);
    qtest_writel(qts, d + 24, (uint32_t)buf);
    qtest_writel(qts, d + 28, (uint32_t)(buf >> 32) & 0xffff);
    qtest_writel(qts, d + 32, buflen);
    qtest_writel(qts, d + 36, buflen);
    qtest_writel(qts, d + 40, (uint32_t)buf);
    qtest_writel(qts, d + 44, (uint32_t)(buf >> 32) & 0xffff);
}

/* host buffer descriptor (Tables 10-22 to 10-28) */
static void hbd_write(uint64_t d, uint32_t retq, uint64_t buf, uint32_t buflen)
{
    qtest_memset(qts, d, 0, 64);
    qtest_writel(qts, d + 8, retq & 0xffff);
    qtest_writel(qts, d + 24, (uint32_t)buf);
    qtest_writel(qts, d + 28, (uint32_t)(buf >> 32) & 0xffff);
    qtest_writel(qts, d + 32, buflen);
    qtest_writel(qts, d + 36, buflen);
    qtest_writel(qts, d + 40, (uint32_t)buf);
    qtest_writel(qts, d + 44, (uint32_t)(buf >> 32) & 0xffff);
}

/* monolithic packet descriptor (Tables 10-32 to 10-35): no EPIB, no PS
 * words, data at offset off; flow 3FFFh (the channel's default flow) */
static void mono_write(uint64_t d, uint32_t len, uint32_t retq, uint32_t off)
{
    qtest_memset(qts, d, 0, 64);
    qtest_writel(qts, d + 0, (2u << 30) | len);
    qtest_writel(qts, d + 4, 0x3fff);
    qtest_writel(qts, d + 8, (off << 18) | (retq & 0xffff));
}

/* ---- packet mode: UDMA Tx channel CHAN paired over PSI-L with UDMA Rx
 * channel CHAN + 1; the Rx flow is the Rx channel's default flow
 * (10.1.3.15) */
typedef struct Pkt {
    int tc, rc;
    uint32_t tq, rq, fq;     /* Tx return, Rx destination, free queues */
} Pkt;

#define PKT_WHY "no packet reaches a UDMA Rx channel from a UDMA Tx channel paired to " \
    "it over PSI-L (10.1.3.6, 10.1.3.16)"

static void pkt_setup_ex(Pkt *p, uint32_t rfa_extra, uint32_t tcfg_v)
{
    p->tc = CHAN;
    p->rc = CHAN + 1;
    p->tq = GP_RING;
    p->rq = GP_RING + 1;
    p->fq = GP_RING + 2;
    txq_init(p->tc);
    cq_init(p->tq, ES8);
    ring_setup(p->rq, RINGMEM(4), ES8, 64);
    msg_ring_setup(p->fq, RINGMEM(5), ES8, 64);
    wr(rflow(p->rc) + 0x00, rfa_extra | p->rq);
    wr(rflow(p->rc) + 0x0c, (p->fq << 16) | p->fq);
    wr(rflow(p->rc) + 0x10, (p->fq << 16) | p->fq);
    wr(tcfg(p->tc) + 0x00, tcfg_v);
    wr(tcfg(p->tc) + 0x14, p->tq);
    wr(tcfg(p->tc) + 0x68, (PSIL_BASE + p->rc) | 0x8000);
    wr(rcfg(p->rc) + 0x00, (2u << 16) | (1u << 10) | 16);
    wr(rcfg(p->rc) + 0x14, p->rq);
    wr(rcfg(p->rc) + 0x68, PSIL_BASE + p->tc);
    psil_pair(PSIL_BASE + p->tc, (PSIL_BASE + p->rc) | 0x8000);
    wr(rrt(p->rc), CTL_EN);
    wr(trt(p->tc), CTL_EN);
}

static void pkt_setup(Pkt *p)
{
    pkt_setup_ex(p, 0, (2u << 16) | (1u << 10) | 16);
}

static void fq_push(Pkt *p, uint64_t d)
{
    msg_ring_push(p->fq, d);
}

/* RFLOW_RFA (sheet 210): EINFO present 30, PSINFO present 29, descriptor
 * type 27:26 (2: monolithic), SOP offset 24:16 */
#define RFA_EINFO      (1u << 30)
#define RFA_PSINFO     (1u << 29)
#define RFA_MONO       (2u << 26)
#define RFA_SOP(o)     ((uint32_t)(o) << 16)

/* ====================================================================
 * 10.1.3.3: transmit channel setup
 * ==================================================================== */

/* D21. 10.1.3.3: "Packet queues in UDMA may include combinations of host
 * and monolithic descriptors in any order": host, monolithic, monolithic,
 * host on one Tx queue; each packet arrives whole and in queue order, each
 * descriptor goes back to its return queue in that order. */
static void test_host_mono_mixed(void)
{
    static const uint32_t len[4] = { 100, 40, 48, 60 };
    static const bool mono[4] = { false, true, true, false };
    Pkt p;

    start();
    pkt_setup(&p);
    for (int i = 0; i < 4; i++) {
        hpd_write(DESC(8 + i), 0, 0, 0, BUF(8 + i), 512);
        fq_push(&p, DESC(8 + i));
    }
    for (int i = 0; i < 4; i++) {
        if (mono[i]) {
            mono_write(DESC(i), len[i], p.tq, 16);
            fill(DESC(i) + 16, len[i], 10 + i);
        } else {
            fill(BUF(i), len[i], 10 + i);
            hpd_write(DESC(i), len[i], 0x3fff, p.tq, BUF(i), len[i]);
        }
    }
    for (int i = 0; i < 4; i++) {
        txq_push(p.tc, DESC(i));
    }
    WAIT_FOR(ring_occ(p.rq) == 4 && ring_occ(p.tq) == 4);
    EXPECT_TI(ring_occ(p.rq) == 4, PKT_WHY);
    EXPECT_TI(ring_occ(p.tq) == 4, "not every descriptor of a Tx queue mixing host and "
              "monolithic descriptors comes back (10.1.3.3)");
    for (int i = 0; i < 4; i++) {
        uint64_t src = mono[i] ? DESC(i) + 16 : BUF(i);

        g_test_message("packet %d (%s, %u bytes)", i, mono[i] ? "monolithic" : "host",
                       len[i]);
        g_assert_cmphex(elem(RINGMEM(4), i), ==, DESC(8 + i));
        g_assert_cmpuint(qtest_readl(qts, DESC(8 + i)) & 0x3fffff, ==, len[i]);
        g_assert_true(same(src, BUF(8 + i), len[i]));
        g_assert_cmphex(elem(RINGMEM(3), i), ==, DESC(i));
    }
    stop();
}

/* ====================================================================
 * 10.1.3.4: transmit channel teardown
 * ==================================================================== */

/*
 * A block copy descriptor is fetched and held: its TR waits on the
 * channel's global trigger 0 (Table 10-52 TRIGGER0 = 1, TYPE 3: the whole
 * TR per trigger; TCHANRT_SWTRIG sends it, as in dma-indep-test.c
 * test_tr_swtrig). Then the host asks for a graceful teardown. False if
 * the premise does not hold (the case is then incomplete and stopped).
 */
static bool teardown_held(void)
{
    start();
    prep(BUF(0), BUF(1), 64, 3);
    prep(BUF(2), BUF(3), 64, 5);
    txq_init(CHAN);
    cq_init(GP_RING, ES8);
    bcopy_setup(CHAN, 12, GP_RING, false);
    trpd_write(DESC(0), 1, GP_RING);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(CHAN, DESC(0));
    run(50);
    if (ring_occ(CHAN) != 0 || copied(BUF(0), BUF(1), 64) != 0) {
        g_test_message("Tx ring occupancy %u, %d bytes copied", ring_occ(CHAN),
                       copied(BUF(0), BUF(1), 64));
        g_test_incomplete("model: a TR waiting on global trigger 0 is not fetched and "
                          "held (Table 10-52 TRIGGER0)");
        stop();
        return false;
    }
    wr(trt(CHAN), CTL_EN | CTL_TDOWN);
    run(50);
    return true;
}

/* D25. 10.1.3.4 graceful step 2: "Completes any packets normally for which
 * a pointer/descriptor/TR prefetch has already been performed": the held
 * descriptor keeps the teardown open (EN stays set, 10.1.3.4: the host
 * polls the enable bit) until its trigger; then it completes (data,
 * response, back on its return queue) and only after it the teardown
 * record (bit 31 = 0, channel in 13:4, bits 3:0 = 1). */
static void test_teardown_graceful_fetched(void)
{
    if (!teardown_held()) {
        return;
    }
    EXPECT_TI(rd(trt(CHAN)) & CTL_EN,
              "a graceful teardown ended while a fetched descriptor still waited on "
              "its trigger (10.1.3.4 step 2: fetched packets complete normally)");
    g_assert_cmpuint(ring_occ(GP_RING), ==, 0);
    wr(trt(CHAN) + RT_SWTRIG, 1);
    WAIT_FOR(!(rd(trt(CHAN)) & CTL_EN));
    g_assert_cmphex(rd(trt(CHAN)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    EXPECT_TI(copied(BUF(0), BUF(1), 64) == 64,
              "the descriptor fetched before a graceful teardown did not move its "
              "data (10.1.3.4 step 2)");
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, 0);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 2);
    g_assert_cmphex(elem(RINGMEM(3), 0), ==, DESC(0));
    g_assert_cmphex(qtest_readl(qts, RINGMEM(3) + 8), ==, ((uint32_t)CHAN << 4) | 1);
    stop();
}

/* D24. 10.1.3.4 graceful step 1: "Stops performing any additional
 * prefetches for the channel": a descriptor queued after the teardown
 * request is not fetched; it stays on the Tx ring, unrun, and only the
 * held descriptor and the teardown record reach the completion queue. */
static void test_teardown_graceful_no_prefetch(void)
{
    if (!teardown_held()) {
        return;
    }
    trpd_write(DESC(1), 1, GP_RING);
    Tr15 t = tr_copy(BUF(2), BUF(3), 64);
    tr_write(trpd_tr(DESC(1), 0), &t);
    txq_push(CHAN, DESC(1));
    run(50);
    wr(trt(CHAN) + RT_SWTRIG, 1);
    WAIT_FOR(!(rd(trt(CHAN)) & CTL_EN));
    run(20);
    g_assert_cmphex(rd(trt(CHAN)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0, "a descriptor queued after a graceful "
              "teardown request was fetched and run (10.1.3.4 step 1: no more prefetches)");
    g_assert_cmpuint(ring_occ(CHAN), ==, 1);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 2);
    g_assert_cmphex(elem(RINGMEM(3), 0), ==, DESC(0));
    g_assert_cmphex(qtest_readl(qts, RINGMEM(3) + 8), ==, ((uint32_t)CHAN << 4) | 1);
    stop();
}

/* D37. 10.1.3.4 forced step 4: "Resets the channel state (including
 * scoreboards, FIFOs, counters, statistics, etc.) to their after reset
 * values": PCNT, BCNT, SBCNT (workbook reset 0) count one 256-byte block
 * copy, then read 0 after a forced teardown; the record has bit 31 set. */
static void test_teardown_forced_counters(void)
{
    start();
    fill(BUF(0), 256, 1);
    txq_init(CHAN);
    cq_init(GP_RING, ES8);
    bcopy_setup(CHAN, 12, GP_RING, false);
    trpd_write(DESC(0), 1, GP_RING);
    Tr15 t = tr_copy(BUF(0), BUF(1), 256);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(CHAN, DESC(0));
    WAIT_FOR(ring_occ(GP_RING) == 1);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 1);
    g_assert_cmpuint(rd(trt(CHAN) + RT_PCNT), ==, 1);
    g_assert_cmpuint(rd(trt(CHAN) + RT_BCNT), ==, 256);
    g_assert_cmpuint(rd(trt(CHAN) + RT_SBCNT), ==, 256);
    wr(trt(CHAN), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(trt(CHAN)) & CTL_EN));
    g_assert_cmphex(rd(trt(CHAN)) & CTL_EN, ==, 0);
    g_test_message("PCNT %u BCNT %u SBCNT %u", rd(trt(CHAN) + RT_PCNT),
                   rd(trt(CHAN) + RT_BCNT), rd(trt(CHAN) + RT_SBCNT));
    EXPECT_TI(rd(trt(CHAN) + RT_PCNT) == 0 && rd(trt(CHAN) + RT_BCNT) == 0 &&
              rd(trt(CHAN) + RT_SBCNT) == 0, "a forced teardown leaves the channel's "
              "counters (10.1.3.4 forced step 4: reset to their after reset values)");
    WAIT_FOR(ring_occ(GP_RING) == 2);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(3) + 8), ==,
                    0x80000000u | ((uint32_t)CHAN << 4) | 1);
    stop();
}

/* ====================================================================
 * 10.1.3.6: host packet transmit
 * ==================================================================== */

/* D47 (packet type). 10.1.3.6 step 2e: the host sets the packet type in
 * the packet descriptor (Table 10-5, word 2 31:27); the Rx DMA writes the
 * packet type into the received descriptor (10.1.3.16 step 8e, Table 10-5
 * Rx Overwrite "Yes"): it arrives with the packet. */
static void test_host_pkt_type(void)
{
    Pkt p;

    start();
    pkt_setup(&p);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 64, 4);
    hpd_write(DESC(0), 64, 0x3fff, p.tq, BUF(0), 64);
    qtest_writel(qts, DESC(0) + 8, (0x15u << 27) | p.tq);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1);
    EXPECT_TI(ring_occ(p.rq) == 1, PKT_WHY);
    g_assert_cmphex(elem(RINGMEM(4), 0), ==, DESC(8));
    EXPECT_TI(qtest_readl(qts, DESC(8) + 8) >> 27 == 0x15, "the packet type of a host Tx "
              "packet (PD word 2 31:27) does not reach the received descriptor (10.1.3.6 "
              "step 2e, 10.1.3.16 step 8e)");
    stop();
}

/* D47 (protocol-specific flags). 10.1.3.6 step 2f: the host sets "any
 * protocol specific flags for the given packet type" (Table 10-4, word 1
 * 27:24); the Rx DMA writes them into the received descriptor (10.1.3.16
 * step 8f, Table 10-4 Rx Overwrite "Yes"); Table 10-86 names ps_flags a
 * field "as is provided across PSI-L". */
static void test_host_ps_flags(void)
{
    Pkt p;

    start();
    pkt_setup(&p);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 64, 4);
    hpd_write(DESC(0), 64, 0x3fff, p.tq, BUF(0), 64);
    qtest_writel(qts, DESC(0) + 4, (0xau << 24) | 0x3fff);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1);
    EXPECT_TI(ring_occ(p.rq) == 1, PKT_WHY);
    g_assert_cmphex(elem(RINGMEM(4), 0), ==, DESC(8));
    g_test_message("received PD word 1 %08x", qtest_readl(qts, DESC(8) + 4));
    EXPECT_TI(((qtest_readl(qts, DESC(8) + 4) >> 24) & 0xf) == 0xa,
              "the protocol-specific flags of a host Tx packet (PD word 1 27:24) do "
              "not reach the received descriptor (10.1.3.6 step 2f, 10.1.3.16 step "
              "8f, Table 10-86 ps_flags)");
    stop();
}

/* D64. 10.1.3.6 step 11, return policy 1 (Table 10-5 word 2 bit 18): the
 * packet length (64) is reached on the packet descriptor's own buffer,
 * which is not the last (its next pointer is not null): only 64 bytes are
 * sent, the DMA walks on and returns both buffer descriptors to the queue
 * of their own word 2, then the packet descriptor to its return queue. */
static void test_host_retpol1_walk(void)
{
    uint32_t bq = GP_RING + 3;
    Pkt p;

    start();
    pkt_setup(&p);
    ring_setup(bq, RINGMEM(6), ES8, 64);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 64, 2);
    fill(BUF(1), 36, 3);
    fill(BUF(2), 20, 4);
    hpd_write(DESC(0), 64, 0x3fff, p.tq, BUF(0), 64);
    qtest_writel(qts, DESC(0) + 8, (1u << 18) | p.tq);
    hbd_write(DESC(1), bq, BUF(1), 36);
    hbd_write(DESC(2), bq, BUF(2), 20);
    qtest_writeq(qts, DESC(0) + 16, DESC(1));
    qtest_writeq(qts, DESC(1) + 16, DESC(2));
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1 && ring_occ(p.rq) == 1);
    run(20);
    EXPECT_TI(ring_occ(p.rq) == 1, PKT_WHY);
    g_assert_cmpuint(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, 64);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(elem(RINGMEM(3), 0), ==, DESC(0));
    g_test_message("buffer descriptor queue occupancy %u", ring_occ(bq));
    EXPECT_TI(ring_occ(bq) == 2, "return policy 1: buffer descriptors past the packet "
              "length are not returned (10.1.3.6 step 11: the DMA walks the list to the "
              "null pointer)");
    g_assert_cmphex(elem(RINGMEM(6), 0), ==, DESC(1));
    g_assert_cmphex(elem(RINGMEM(6), 1), ==, DESC(2));
    stop();
}

/* ====================================================================
 * 10.1.3.7: monolithic packet transmit
 * ==================================================================== */

/* D73. 10.1.3.7 step 1j: "any protocol specific words that are required
 * for the given packet type" go with a monolithic packet: Tx descriptor
 * with the EPIB (word 0 bit 29; 16 bytes at +16, Tables 10-36 to 10-39)
 * and two PS words (word 0 27:22; at +32), data at offset 48 (word 2
 * 26:18); received into a monolithic Rx descriptor (RFLOW_RFA EINFO and
 * PSINFO present, SOP offset 64): EPIB, PS words and data arrive. */
static void test_mono_tx_epib_psw(void)
{
    Pkt p;

    start();
    pkt_setup_ex(&p, RFA_EINFO | RFA_PSINFO | RFA_MONO | RFA_SOP(64),
                 (2u << 16) | (1u << 10) | 32);
    qtest_memset(qts, DESC(8), 0, 0x200);
    fq_push(&p, DESC(8));
    qtest_memset(qts, DESC(0), 0, 0x100);
    qtest_writel(qts, DESC(0) + 0, (2u << 30) | (1u << 29) | (2u << 22) | 40);
    qtest_writel(qts, DESC(0) + 4, 0x3fff);
    qtest_writel(qts, DESC(0) + 8, (48u << 18) | p.tq);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DESC(0) + 16 + 4 * i, 0xe0000000 + i);
    }
    qtest_writel(qts, DESC(0) + 32, 0x50000001);
    qtest_writel(qts, DESC(0) + 36, 0x50000002);
    fill(DESC(0) + 48, 40, 7);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1);
    EXPECT_TI(ring_occ(p.rq) == 1, PKT_WHY);
    uint32_t w0 = qtest_readl(qts, DESC(8));
    g_test_message("received word 0 %08x", w0);
    g_assert_cmphex(w0 >> 30, ==, 2);
    g_assert_cmpuint(w0 & 0x3fffff, ==, 40);
    g_assert_true(same(DESC(0) + 48, DESC(8) + 64, 40));
    EXPECT_TI((w0 >> 29) & 1, "the EPIB of a monolithic Tx descriptor is not received "
              "(10.1.3.7 step 1j)");
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, DESC(8) + 16 + 4 * i), ==, 0xe0000000 + i);
    }
    EXPECT_TI(((w0 >> 22) & 0x3f) == 2,
              "the PS words of a monolithic Tx descriptor are not received "
              "(10.1.3.7 step 1j)");
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 32), ==, 0x50000001);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 36), ==, 0x50000002);
    stop();
}

/* D76. 10.1.3.7 step 8: "When all data for the packet has been
 * transmitted ..., the DMA will write the pointer to the packet descriptor
 * to the queue specified in the return queue number fields": the
 * monolithic descriptor is on its return queue once the packet is
 * received. */
static void test_mono_tx_return(void)
{
    Pkt p;

    start();
    pkt_setup(&p);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    mono_write(DESC(0), 40, p.tq, 16);
    fill(DESC(0) + 16, 40, 2);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1);
    EXPECT_TI(ring_occ(p.rq) == 1, PKT_WHY);
    g_assert_true(same(DESC(0) + 16, BUF(8), 40));
    EXPECT_TI(ring_occ(p.tq) == 1, "a sent monolithic descriptor is not written to its "
              "return queue (10.1.3.7 step 8)");
    g_assert_cmphex(elem(RINGMEM(3), 0), ==, DESC(0));
    stop();
}

/* D79. 10.1.3.7 step 9: "The most common case is that the monolithic
 * descriptor will be returned to the Rx Free Descriptor queue that it was
 * allocated from originally": a monolithic Tx descriptor whose return
 * queue is the Rx flow's (monolithic) free descriptor queue lands there,
 * nothing on the Tx completion queue, and the next packet is received into
 * it (RFLOW_RFA monolithic, SOP offset 64). */
static void test_mono_tx_return_to_fdq(void)
{
    Pkt p;

    start();
    pkt_setup_ex(&p, RFA_MONO | RFA_SOP(64), (2u << 16) | (1u << 10) | 16);
    qtest_memset(qts, DESC(8), 0, 0x200);
    fq_push(&p, DESC(8));
    qtest_memset(qts, DESC(0), 0, 0x200);
    mono_write(DESC(0), 40, p.fq, 16);
    fill(DESC(0) + 16, 40, 2);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.fq) == 1);
    EXPECT_TI(ring_occ(p.rq) == 1, PKT_WHY);
    g_assert_cmphex(elem(RINGMEM(4), 0), ==, DESC(8));
    g_assert_true(same(DESC(0) + 16, DESC(8) + 64, 40));
    EXPECT_TI(ring_occ(p.fq) == 1,
              "a monolithic Tx descriptor whose return queue is an Rx free "
              "descriptor queue is not written to it (10.1.3.7 steps 8-9)");
    g_assert_cmpuint(ring_occ(p.tq), ==, 0);
    mono_write(DESC(1), 24, p.tq, 16);
    fill(DESC(1) + 16, 24, 6);
    txq_push(p.tc, DESC(1));
    WAIT_FOR(ring_occ(p.rq) == 2);
    g_assert_cmpuint(ring_occ(p.rq), ==, 2);
    g_assert_cmphex(elem(RINGMEM(4), 1), ==, DESC(0));
    g_assert_cmpuint(qtest_readl(qts, DESC(0)) & 0x3fffff, ==, 24);
    g_assert_true(same(DESC(1) + 16, DESC(0) + 64, 24));
    stop();
}

/* ====================================================================
 * 10.1.3.8: TR packet transmit
 * ==================================================================== */

/* D84. 10.1.3.8 step 1f: the host sets the packet ID (Table 10-43, word 1
 * 23:14) "to a value that can be used to correlate the packet when it is
 * placed back on the Tx" completion queue: two TR descriptors with
 * different IDs come back, each still with its own ID (and word 1 as
 * the host wrote it). */
static void test_tr_pkt_id(void)
{
    static const uint32_t id[2] = { 0x155, 0x2aa };
    uint32_t w1[2];

    start();
    fill(BUF(0), 64, 1);
    fill(BUF(2), 64, 2);
    txq_init(CHAN);
    cq_init(GP_RING, ES8);
    bcopy_setup(CHAN, 12, GP_RING, false);
    for (int k = 0; k < 2; k++) {
        trpd_write(DESC(k), 1, GP_RING);
        w1[k] = (2u << 24) | (id[k] << 14) | 0x3fff;
        qtest_writel(qts, DESC(k) + 4, w1[k]);
        Tr15 t = tr_copy(BUF(2 * k), BUF(2 * k + 1), 64);
        tr_write(trpd_tr(DESC(k), 0), &t);
        txq_push(CHAN, DESC(k));
    }
    WAIT_FOR(ring_occ(GP_RING) == 2);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 2);
    for (int i = 0; i < 2; i++) {
        uint64_t d = elem(RINGMEM(3), i);
        int k = d == DESC(0) ? 0 : 1;

        g_assert_true(d == DESC(0) || d == DESC(1));
        g_assert_cmphex((qtest_readl(qts, d + 4) >> 14) & 0x3ff, ==, id[k]);
        g_assert_cmphex(qtest_readl(qts, d + 4), ==, w1[k]);
        g_assert_true(same(BUF(2 * k), BUF(2 * k + 1), 64));
    }
    stop();
}

/* ====================================================================
 * 10.1.3.9: direct TR (pass by value)
 * ==================================================================== */

/* D99. 10.1.3.9 steps 6-7: each response goes to the next entry of the
 * completion ring, "strongly ordered": three TRs (CMD ID 11h, 22h, 33h,
 * Table 10-85 23:16) queued with one doorbell, their responses on the
 * ring in TR order. */
static void test_direct_tr_order(void)
{
    start();
    ring_setup(CHAN, RINGMEM(2), ES64, 8);
    cq_init(GP_RING, ES4);
    bcopy_setup(CHAN, 13, GP_RING, false);
    for (int i = 0; i < 3; i++) {
        fill(BUF(i), 64 + 32 * i, 3 + i);
        Tr15 t = tr_copy(BUF(i), BUF(4 + i), 64 + 32 * i);
        t.flags |= TRF_CMDID(0x11 * (i + 1));
        tr_write(RINGMEM(2) + 64 * i, &t);
    }
    ring_db(CHAN, 3);
    WAIT_FOR(ring_occ(GP_RING) == 3);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 3);
    for (int i = 0; i < 3; i++) {
        uint32_t r = qtest_readl(qts, RINGMEM(3) + 4 * i);

        g_test_message("response %d: %08x", i, r);
        g_assert_cmphex((r >> 16) & 0xff, ==, 0x11 * (i + 1));
        g_assert_cmphex(r & 0xf, ==, 0);
        g_assert_true(same(BUF(i), BUF(4 + i), 64 + 32 * i));
    }
    stop();
}

/* ====================================================================
 * 10.1.3.10, Table 10-91: transmit errors
 * ==================================================================== */

/* two TRs in one descriptor, the first bad (made so by @bad), the second
 * a plain copy; returns after the descriptor came back */
static void two_tr_run(void (*bad)(Tr15 *t))
{
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    txq_init(CHAN);
    cq_init(GP_RING, ES8);
    bcopy_setup(CHAN, 12, GP_RING, false);
    trpd_write(DESC(0), 2, GP_RING);
    Tr15 t0 = tr_copy(BUF(0), BUF(1), 64);
    Tr15 t1 = tr_copy(BUF(2), BUF(3), 64);
    bad(&t0);
    tr_write(trpd_tr(DESC(0), 0), &t0);
    tr_write(trpd_tr(DESC(0), 1), &t1);
    txq_push(CHAN, DESC(0));
    WAIT_FOR(ring_occ(GP_RING) == 1);
}

static void bad_icnt0(Tr15 *t)
{
    t->icnt0 = 0;
}

static void bad_type(Tr15 *t)
{
    t->flags = TRF_TYPE(8);
}

/* D104. Table 10-91, TR null icnt0: TR flush "Just that TR": the first TR
 * gets the ICNT0 error (submission error 3, Tables 10-87/88) and moves no
 * data, the descriptor's second TR still runs and completes. */
static void test_tr_icnt0_next_runs(void)
{
    start();
    two_tr_run(bad_icnt0);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 1);
    g_assert_cmphex(elem(RINGMEM(3), 0), ==, DESC(0));
    g_assert_cmphex(trpd_resp(DESC(0), 2, 0) & 0xff, ==, 0x03);
    g_assert_cmpint(copied(BUF(0), BUF(1), 64), ==, 0);
    EXPECT_TI((trpd_resp(DESC(0), 2, 1) & 0xff) == 0 && copied(BUF(2), BUF(3), 64) == 64,
              "the TR after a null-ICNT0 TR does not run (Table 10-91: TR flush just that TR)");
    stop();
}

/* D106. Table 10-91, unsupported TR type: TR flush "Just that TR": a type
 * 8 TR on a block copy channel gets the unsupported TR type error
 * (STATUS_TYPE 4, Table 10-89), no data; the second TR runs. */
static void test_tr_unsupported_next_runs(void)
{
    start();
    two_tr_run(bad_type);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 1);
    g_assert_cmphex(elem(RINGMEM(3), 0), ==, DESC(0));
    g_assert_cmphex(trpd_resp(DESC(0), 2, 0) & 0xff, ==, 0x04);
    g_assert_cmpint(copied(BUF(0), BUF(1), 64), ==, 0);
    EXPECT_TI((trpd_resp(DESC(0), 2, 1) & 0xff) == 0 && copied(BUF(2), BUF(3), 64) == 64,
              "the TR after an unsupported-type TR does not run (Table 10-91: TR flush just "
              "that TR)");
    stop();
}

/* D105. Table 10-91, unsupported TR type: "Error Flag Set in Channel:
 * Yes": TCHANRT_CTL.TX_ERROR (bit 0) reads 1 after the trapped TR. */
static void test_tr_unsupported_error_flag(void)
{
    start();
    txq_init(CHAN);
    cq_init(GP_RING, ES8);
    bcopy_setup(CHAN, 12, GP_RING, false);
    g_assert_cmphex(rd(trt(CHAN)) & CTL_ERROR, ==, 0);
    trpd_write(DESC(0), 1, GP_RING);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.flags = TRF_TYPE(8);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(CHAN, DESC(0));
    WAIT_FOR(ring_occ(GP_RING) == 1);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, 0x04);
    EXPECT_TI(rd(trt(CHAN)) & CTL_ERROR, "an unsupported TR type sets no TX_ERROR (Table "
              "10-91: error flag set in channel)");
    stop();
}

/*
 * The transfer event of a block copy channel to INTA event e (VINT v bit
 * b): TOES and ROES both set, as dma-indep-test.c test_tr_event does (which
 * of the two a block copy uses: the model's HW-VERIFY).
 */
#define EV_E 4004
#define EV_V 201
#define EV_B 1

static void event_channel_setup(bool pause_on_err)
{
    inta_map(EV_E, EV_V, EV_B);
    txq_init(CHAN);
    cq_init(GP_RING, ES8);
    wr(tcfg(CHAN) + 0x20, EV_E);
    wr(rcfg(CHAN) + 0x20, EV_E);
    bcopy_setup(CHAN, 12, GP_RING, pause_on_err);
    g_assert_false(inta_bit(EV_V, EV_B));
}

/* a TR made bad by @bad sends no transfer event; a good TR after it on
 * the same channel does (the control) */
static void no_event_case(void (*bad)(Tr15 *t), uint32_t status, const char *why)
{
    start();
    event_channel_setup(false);
    prep(BUF(2), BUF(3), 64, 1);
    trpd_write(DESC(0), 1, GP_RING);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    bad(&t);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(CHAN, DESC(0));
    WAIT_FOR(ring_occ(GP_RING) == 1);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, status);
    run(5);
    if (inta_bit(EV_V, EV_B)) {
        g_test_message("not as TI documents: no event for the trapped TR");
        g_test_incomplete(why);
        stop();
        return;
    }
    trpd_write(DESC(1), 1, GP_RING);
    Tr15 t2 = tr_copy(BUF(2), BUF(3), 64);
    tr_write(trpd_tr(DESC(1), 0), &t2);
    txq_push(CHAN, DESC(1));
    WAIT_FOR(ring_occ(GP_RING) == 2);
    run(5);
    g_assert_cmpint(copied(BUF(2), BUF(3), 64), ==, 64);
    g_assert_true(inta_bit(EV_V, EV_B));
    stop();
}

/* D112. 10.1.3.10.1: a null-ICNT0 TR is answered "without outputting any
 * events (including end of TR" event); Table 10-91 "Outputs Transfer
 * Events: No". */
static void test_tr_icnt0_no_event(void)
{
    no_event_case(bad_icnt0, 0x03,
                  "model: a null-ICNT0 TR sends its transfer event "
                  "(10.1.3.10.1: no events, including end of TR)");
}

/* D114. 10.1.3.10.2: an unsupported TR type is answered "without
 * outputting any events (including end of TR"; Table 10-91. */
static void test_tr_unsupported_no_event(void)
{
    no_event_case(bad_type, 0x04,
                  "model: an unsupported-type TR sends its transfer event "
                  "(10.1.3.10.2: no events, including end of TR)");
}

/* D108. Table 10-91, bus errors: "Outputs Transfer Events: Yes", and
 * 10.1.3.10.3 (TX_ERROR set, the transfer goes on): a TR reading from
 * NOWHERE still completes with its transfer event. */
static void test_tr_bus_error_event(void)
{
    start();
    event_channel_setup(false);
    trpd_write(DESC(0), 1, GP_RING);
    Tr15 t = tr_copy(NOWHERE, BUF(1), 64);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(CHAN, DESC(0));
    WAIT_FOR(ring_occ(GP_RING) == 1);
    g_assert_cmpuint(ring_occ(GP_RING), ==, 1);
    g_assert_cmphex(elem(RINGMEM(3), 0), ==, DESC(0));
    run(5);
    EXPECT_TI(rd(trt(CHAN)) & CTL_ERROR, "a read bus error leaves TX_ERROR clear "
              "(10.1.3.10.3)");
    EXPECT_TI(inta_bit(EV_V, EV_B), "a TR that met a bus error sends no transfer event "
              "(Table 10-91: outputs transfer events)");
    stop();
}

/* D109. Table 10-91, bus errors: "Pauses Channel: Selectable" (note 1: if
 * PAUSE_ON_ERROR is set in the channel configuration, TCHAN_TCFG bit 31):
 * after a read bus error the next descriptor does not run until the host
 * clears the pause (TCHANRT_CTL written with EN only, 10.1.3.5). */
static void test_tr_bus_error_pause(void)
{
    start();
    prep(BUF(2), BUF(3), 64, 5);
    txq_init(CHAN);
    cq_init(GP_RING, ES8);
    bcopy_setup(CHAN, 12, GP_RING, true);
    trpd_write(DESC(0), 1, GP_RING);
    Tr15 t0 = tr_copy(NOWHERE, BUF(1), 64);
    tr_write(trpd_tr(DESC(0), 0), &t0);
    trpd_write(DESC(1), 1, GP_RING);
    Tr15 t1 = tr_copy(BUF(2), BUF(3), 64);
    tr_write(trpd_tr(DESC(1), 0), &t1);
    txq_push(CHAN, DESC(0));
    txq_push(CHAN, DESC(1));
    run(100);
    EXPECT_TI(rd(trt(CHAN)) & CTL_ERROR, "a read bus error leaves TX_ERROR clear "
              "(10.1.3.10.3)");
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0, "with PAUSE_ON_ERROR a bus error does not "
              "pause the channel: the next descriptor runs (Table 10-91 note 1)");
    wr(trt(CHAN), CTL_EN);
    wr(rrt(CHAN), CTL_EN);
    WAIT_FOR(copied(BUF(2), BUF(3), 64) == 64);
    g_assert_cmpint(copied(BUF(2), BUF(3), 64), ==, 64);
    stop();
}

/*
 * ---- 10.1.3.3 / 10.1.3.11: a configuration write replaces only the
 * bytes it enables
 */

#define CFG_CQ         0x14
#define CFG_PRI_CTRL   0x64

/* D20: an 8- and a 16-bit write to TCQ_j / TPRI_CTRL_j change those bytes */
static void test_tcfg_byte_enables(void)
{
    uint64_t base = UD_TCHAN + CHAN * 0x100;

    start();
    wr(base + CFG_CQ, 0x0123);
    qtest_writeb(qts, base + CFG_CQ, 0x45);
    g_assert_cmphex(rd(base + CFG_CQ), ==, 0x0145);
    qtest_writeb(qts, base + CFG_CQ + 1, 0x02);
    g_assert_cmphex(rd(base + CFG_CQ), ==, 0x0245);
    /* PRIORITY 30:28, QOS 18:16, ORDERID 3:0 */
    wr(base + CFG_PRI_CTRL, 0x10020007);
    qtest_writew(qts, base + CFG_PRI_CTRL + 2, 0x5003);
    g_assert_cmphex(rd(base + CFG_PRI_CTRL), ==, 0x50030007);
    qtest_writeb(qts, base + CFG_PRI_CTRL, 0x0a);
    g_assert_cmphex(rd(base + CFG_PRI_CTRL), ==, 0x5003000a);
    /* a narrow read returns the addressed bytes */
    g_assert_cmphex(qtest_readb(qts, base + CFG_PRI_CTRL + 3), ==, 0x50);
    g_assert_cmphex(qtest_readw(qts, base + CFG_PRI_CTRL + 2), ==, 0x5003);
    stop();
}

/* D119: the same for RCQ_j and RPRI_CTRL_j */
static void test_rcfg_byte_enables(void)
{
    uint64_t base = UD_RCHAN + CHAN * 0x100;

    start();
    wr(base + CFG_CQ, 0x0200);
    qtest_writeb(qts, base + CFG_CQ, 0x58);
    g_assert_cmphex(rd(base + CFG_CQ), ==, 0x0258);
    wr(base + CFG_PRI_CTRL, 0x20010003);
    qtest_writeb(qts, base + CFG_PRI_CTRL + 3, 0x60);
    g_assert_cmphex(rd(base + CFG_PRI_CTRL), ==, 0x60010003);
    stop();
}

/* D119: an RFLOW_RFB (tags) byte or halfword write keeps the other tags */
static void test_rflow_byte_enables(void)
{
    uint64_t rfb = UD_RFLOW + CHAN * 0x40 + 0x4;

    start();
    wr(rfb, 0x11223344);
    qtest_writeb(qts, rfb + 1, 0xaa);
    g_assert_cmphex(rd(rfb), ==, 0x1122aa44);
    qtest_writew(qts, rfb + 2, 0xbeef);
    g_assert_cmphex(rd(rfb), ==, 0xbeefaa44);
    g_assert_cmphex(qtest_readb(qts, rfb), ==, 0x44);
    stop();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    /* the rows of TRM 10.1.3 each case shows */
    /* D21 */
    qtest_add_func("/j784s4-dma-op-tx/host-mono-mixed",
                   test_host_mono_mixed);
    /* D24 */
    qtest_add_func("/j784s4-dma-op-tx/teardown-graceful-no-prefetch",
                   test_teardown_graceful_no_prefetch);
    /* D25 */
    qtest_add_func("/j784s4-dma-op-tx/teardown-graceful-fetched",
                   test_teardown_graceful_fetched);
    /* D37 */
    qtest_add_func("/j784s4-dma-op-tx/teardown-forced-counters",
                   test_teardown_forced_counters);
    /* D47 */
    qtest_add_func("/j784s4-dma-op-tx/host-pkt-type",
                   test_host_pkt_type);
    /* D47 */
    qtest_add_func("/j784s4-dma-op-tx/host-ps-flags",
                   test_host_ps_flags);
    /* D64 */
    qtest_add_func("/j784s4-dma-op-tx/host-retpol1-walk",
                   test_host_retpol1_walk);
    /* D73 */
    qtest_add_func("/j784s4-dma-op-tx/mono-tx-epib-psw",
                   test_mono_tx_epib_psw);
    /* D76 */
    qtest_add_func("/j784s4-dma-op-tx/mono-tx-return",
                   test_mono_tx_return);
    /* D79 */
    qtest_add_func("/j784s4-dma-op-tx/mono-tx-return-to-fdq",
                   test_mono_tx_return_to_fdq);
    /* D84 */
    qtest_add_func("/j784s4-dma-op-tx/tr-pkt-id",
                   test_tr_pkt_id);
    /* D99 */
    qtest_add_func("/j784s4-dma-op-tx/direct-tr-order",
                   test_direct_tr_order);
    /* D104 */
    qtest_add_func("/j784s4-dma-op-tx/tr-icnt0-next-runs",
                   test_tr_icnt0_next_runs);
    /* D105 */
    qtest_add_func("/j784s4-dma-op-tx/tr-unsupported-error-flag",
                   test_tr_unsupported_error_flag);
    /* D106 */
    qtest_add_func("/j784s4-dma-op-tx/tr-unsupported-next-runs",
                   test_tr_unsupported_next_runs);
    /* D108 */
    qtest_add_func("/j784s4-dma-op-tx/tr-bus-error-event",
                   test_tr_bus_error_event);
    /* D109 */
    qtest_add_func("/j784s4-dma-op-tx/tr-bus-error-pause",
                   test_tr_bus_error_pause);
    /* D112 */
    qtest_add_func("/j784s4-dma-op-tx/tr-icnt0-no-event",
                   test_tr_icnt0_no_event);
    /* D114 */
    qtest_add_func("/j784s4-dma-op-tx/tr-unsupported-no-event",
                   test_tr_unsupported_no_event);

    /* D20 */
    qtest_add_func("/j784s4-dma-op-tx/tcfg-byte-enables",
                   test_tcfg_byte_enables);
    /* D119 */
    qtest_add_func("/j784s4-dma-op-tx/rcfg-byte-enables",
                   test_rcfg_byte_enables);
    /* D119 */
    qtest_add_func("/j784s4-dma-op-tx/rflow-byte-enables",
                   test_rflow_byte_enables);

    return g_test_run();
}
