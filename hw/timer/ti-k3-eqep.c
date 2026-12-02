/*
 * TI K3 enhanced quadrature encoder pulse module (EQEP), as on J784S4
 * (EQEP0-2)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: J784S4 TRM SPRUJ52E 12.4.3 and the register workbook
 * J784S4_Registers_Public_20250808, sheet 114_EQEP0. TI's 16-bit
 * registers are packed in pairs into 32-bit words on this SoC (QWDTMR /
 * QWDPRD, QDECCTL / QEPCTL, QCAPCTL / QPOSCTL, QEINT / QFLG, QCLR / QFRC,
 * QEPSTS / QCTMR, QCPRD / QCTMRLAT; low half first); TI's drivers access
 * the halves with 16-bit loads and stores, so 16- and 32-bit accesses are
 * taken.
 *
 * Modelled:
 * - the inputs A, B, index, strobe (GPIO "in" 0-3) with their polarity
 *   (QAP, QBP, QIP, QSP), SWAP and IGATE; the position counter source
 *   (QSRC: quadrature 4x with direction and phase error, direction-count,
 *   up-count, down-count; XCR 2x/1x);
 * - the position counter QPOSCNT (QPEN), its wrap at QPOSMAX/0 with the
 *   overflow and underflow flags, the four reset modes (PCRM: index,
 *   maximum, first index, unit time event), the index latch (QPOSILAT,
 *   QDLF, IEL), the strobe latch (QPOSSLAT, SEL), initialisation from
 *   QPOSINIT by SWI, strobe (SEI) or index (IEI), the first index marker
 *   (FIMF, FIDF) and the position counter error (PCEF, PCE flag);
 * - position compare (PCE): the match flag PCM, the QPOSCMP shadow
 *   (PCSHDW, PCLOAD) and PCR;
 * - the unit timer QUTMR/QUPRD (UTE) with the unit time-out flag and its
 *   latches (QCLM = 1: QPOSLAT, QCTMRLAT, QCPRDLAT); the CPU read of
 *   QPOSCNT latching QCTMR and QCPRD (QCLM = 0);
 * - the watchdog QWDTMR/QWDPRD (WDE) at SYSCLKOUT/64, reset by each QCLK;
 * - the capture unit (CEN): QCTMR at SYSCLKOUT/2^CCPS, the unit position
 *   event every 2^UPPS QCLKs latching QCTMR to QCPRD, COEF and CDEF;
 * - the direction change flag QDC, the eleven event flags with INT_FLG
 *   gating of the interrupt pulse, QCLR (W1TC) and QFRC (W1TS);
 * - QPEN = 0: the latches and status go to their reset values.
 *
 * Not modelled: debug suspend (QEPCTL.FREE_SOFT, stored); the position
 * compare sync output (SOEN, SPSEL, PCPOL, PCSPW: stored; TI 12.4.3.1.2:
 * the index and strobe output function is not pinned out on this SoC);
 * the phase error output to CTRL_MMR0 EQEP_STAT (a CTRL_MMR stub).
 *
 * HW-VERIFY(eqep): the index event marker (PCRM = 0 reset, IEL = 3 latch, the first index) is taken at the rising edge of the (gated) index input, not at the quadrature edge after it; TI: 12.4.3.3.3.1.1 ties the marker to a quadrature edge; check: PCRM = 0, an index pulse between A edges, read QPOSILAT.
 * HW-VERIFY(eqep): PCEF is set when the count latched at the index is neither 0 nor QPOSMAX; TI: 12.4.3.3.3.1.1; check: PCRM = 0, QPOSMAX = 3, two A/B cycles then an index, read QEPSTS.
 * HW-VERIFY(eqep): IGATE = 1 passes the index only while the strobe is high; TI: the field text has the strobe gate the index pin; check: IGATE = 1, strobe low, index pulse, read QPOSILAT.
 * HW-VERIFY(eqep): IEI = 2 initialises on the index rising edge, IEI = 3 on its falling edge; TI: 12.4.3.3.3.3 says "strobe" for IEI = 2, the IEI field says index; check: IEI = 2, index pulse with strobe low, read QPOSCNT.
 * HW-VERIFY(eqep): XCR = 0 counts both edges of A (2x), 1 the rising edge only (1x) in direction-count, up-count and down-count modes; TI: field XCR vs 12.4.3.3.2.1.3; check: up-count, four pulses on A, XCR 0 and 1.
 * HW-VERIFY(eqep): QEPCTL.SWI initialises QPOSCNT on every write that has it set and keeps its value (R/W in TI's sheet); TI: the TRM text calls it self-clearing; check: write QEPCTL with SWI = 1, read QEPCTL.
 * HW-VERIFY(eqep): the unit timer and the watchdog give their event when they reach the period and restart from 0 on the next clock (period+1 clocks); TI: 12.4.3.3.5/12.4.3.3.6 "equals the period"; check: UTE, QUPRD = 1000, count UTO interrupts over a known time.
 * HW-VERIFY(eqep): the capture timer wraps at FFFFh (setting COEF); QCPRD takes QCTMR at each unit position event and QCTMR restarts; TI: 12.4.3.3.4 (sentence cut); check: CEN = 1, slow input, read QCPRD and QEPSTS.
 * HW-VERIFY(eqep): the QPOSCMP shadow is loaded only after a write to it (PCR then set); QPOSCMP reads return the last write; PCM/PCR need PCE = 1; TI: silent; check: PCSHDW = 1, PCLOAD = 0, count through 0 twice, read QFLG after clearing PCR.
 * HW-VERIFY(eqep): QPEN = 0 leaves QFLG and QPOSCNT as they are; TI: 12.4.3.3.8 QPEN text "internal flags and read-only registers"; check: set a flag, QPEN 1 -> 0, read QFLG.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-clock.h"
#include "hw/timer/ti-k3-eqep.h"
#include "migration/vmstate.h"

#define A_QPOSCNT       0x00
#define A_QPOSINIT      0x04
#define A_QPOSMAX       0x08
#define A_QPOSCMP       0x0c
#define A_QPOSILAT      0x10
#define A_QPOSSLAT      0x14
#define A_QPOSLAT       0x18
#define A_QUTMR         0x1c
#define A_QUPRD         0x20
#define A_QWD           0x24
#define A_QDEC_QEP      0x28
#define A_QCAP_QPOS     0x2c
#define A_QINT_EN_FLG   0x30
#define A_QINT_CLR_FRC  0x34
#define A_QEP_STS_CT    0x38
#define A_QC_PRD_TLAT   0x3c
#define A_QCPRDLAT      0x40
#define A_PID           0x5c

#define EQEP_PID        0x44D31903u

/* QDECCTL */
#define QDEC_QSP        (1u << 5)
#define QDEC_QIP        (1u << 6)
#define QDEC_QBP        (1u << 7)
#define QDEC_QAP        (1u << 8)
#define QDEC_IGATE      (1u << 9)
#define QDEC_SWAP       (1u << 10)
#define QDEC_XCR        (1u << 11)
#define QDEC_QSRC_SH    14
#define QDEC_RW         0xffe0u
/* QEPCTL */
#define QEP_WDE         (1u << 0)
#define QEP_UTE         (1u << 1)
#define QEP_QCLM        (1u << 2)
#define QEP_QPEN        (1u << 3)
#define QEP_IEL_SH      4
#define QEP_SEL         (1u << 6)
#define QEP_SWI         (1u << 7)
#define QEP_IEI_SH      8
#define QEP_SEI_SH      10
#define QEP_PCRM_SH     12
/* QCAPCTL */
#define QCAP_UPPS       0x000fu
#define QCAP_CCPS_SH    4
#define QCAP_CEN        (1u << 15)
#define QCAP_RW         0x807fu
/* QPOSCTL */
#define QPOS_PCE        (1u << 12)
#define QPOS_PCLOAD     (1u << 14)
#define QPOS_PCSHDW     (1u << 15)

/* QFLG bits (QEINT, QCLR, QFRC alike) */
#define F_INT           (1u << 0)
#define F_PCE           (1u << 1)
#define F_QPE           (1u << 2)
#define F_QDC           (1u << 3)
#define F_WTO           (1u << 4)
#define F_PCU           (1u << 5)
#define F_PCO           (1u << 6)
#define F_PCR           (1u << 7)
#define F_PCM           (1u << 8)
#define F_SEL           (1u << 9)
#define F_IEL           (1u << 10)
#define F_UTO           (1u << 11)
#define F_EVENTS        0x0ffeu

/* QEPSTS */
#define STS_PCEF        (1u << 0)
#define STS_FIMF        (1u << 1)
#define STS_CDEF        (1u << 2)
#define STS_COEF        (1u << 3)
#define STS_QDLF        (1u << 4)
#define STS_QDF         (1u << 5)
#define STS_FIDF        (1u << 6)
#define STS_W1TC        (STS_FIMF | STS_CDEF | STS_COEF)

#define IN_A            1u
#define IN_B            2u
#define IN_I            4u
#define IN_S            8u

static int64_t eqep_now(void)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

static uint16_t eqep_qepctl(TIK3EqepState *s)
{
    return s->dec_ctl >> 16;
}

static uint16_t eqep_qdecctl(TIK3EqepState *s)
{
    return s->dec_ctl & 0xffff;
}

static bool eqep_enabled(TIK3EqepState *s)
{
    return eqep_qepctl(s) & QEP_QPEN;
}

static unsigned eqep_pcrm(TIK3EqepState *s)
{
    return (eqep_qepctl(s) >> QEP_PCRM_SH) & 3;
}

static uint32_t eqep_hz(TIK3EqepState *s)
{
    if (clock_has_source(s->clk)) {
        return MAX(clock_get_hz(s->clk), 1);
    }
    return MAX(s->freq_hz, 1);
}

/*
 * The phase error output (TRM SPRUJ52E 12.4.3.1.1: "EQEP phase error
 * output is also available ... observed by software through the
 * CTRLMMR_EQEP_STAT register"): the level of QFLG PHE (QINT_EN_FLG bit
 * 18, sheet 114), whatever QEINT PHE says.
 * HW-VERIFY(epwm): the EQEPn phase error output that CTRL_MMR0 EQEP_STAT PHASE_ERRn shows is the QPEI_FLG flag (set by the error or by QINT_CLR_FRC QPEI_FRC, cleared by QINT_CLR_FRC QPEI_CLR), not a pulse per error and not gated by QPEI_EN; TI: TRM 12.4.3.1.1 and sheet 76 EQEP_STAT ("eQEPn Phase error status") name the output, not its timing; check: write EQEP0 QINT_CLR_FRC (0x03200034) = 0x00040000 (QPEI_FRC), read CTRL_MMR0 EQEP_STAT 0x001041A0 (model 1), write 0x03200034 = 0x00000004 (QPEI_CLR), read again (model 0)
 */
static void eqep_phase_err_update(TIK3EqepState *s)
{
    qemu_set_irq(s->phase_err, !!(s->qflg & F_QPE));
}

static void eqep_update_irq(TIK3EqepState *s)
{
    eqep_phase_err_update(s);
    if (!(s->qflg & F_INT) && (s->qflg & s->qeint & F_EVENTS)) {
        s->qflg |= F_INT;
        qemu_irq_pulse(s->irq);
    }
}

/* Ticks from @cnt to the match with @prd (a full period if at it now). */
static uint64_t eqep_dist_to(uint32_t cnt, uint32_t prd, uint64_t wrap)
{
    uint64_t e = cnt <= prd ? prd - cnt : wrap - cnt + prd;

    return e ? e : (uint64_t)prd + 1;
}

/*
 * A counter at *@cnt counts @d ticks: on reaching @prd it gives its event
 * and restarts from 0 on the next tick; it wraps at @wrap. True if the
 * event came at least once.
 */
static bool eqep_count_to(uint32_t *cnt, uint64_t d, uint32_t prd,
                          uint64_t wrap)
{
    uint64_t e = eqep_dist_to(*cnt, prd, wrap);

    if (!d) {
        return false;
    }
    if (d < e) {
        /* at the match the next tick restarts from 0 */
        *cnt = *cnt == prd ? d - 1 : (*cnt + d) % wrap;
        return false;
    }
    d -= e;
    *cnt = d == 0 ? prd : (d - 1) % ((uint64_t)prd + 1);
    return true;
}

/* A change of QPOSCNT: position compare and the shadow load. */
static void eqep_pos_changed(TIK3EqepState *s, uint32_t old)
{
    uint16_t qposctl = s->cap_pos >> 16;

    if (!(qposctl & QPOS_PCE) || old == s->poscnt) {
        return;
    }
    if (s->poscnt == s->poscmp) {
        s->qflg |= F_PCM;
    }
    if ((qposctl & QPOS_PCSHDW) && s->poscmp_pending &&
        ((qposctl & QPOS_PCLOAD) ? s->poscnt == s->poscmp
                                 : s->poscnt == 0)) {
        s->poscmp = s->poscmp_sh;
        s->poscmp_pending = false;
        s->qflg |= F_PCR;
    }
}

static void eqep_set_pos(TIK3EqepState *s, uint32_t v)
{
    uint32_t old = s->poscnt;

    s->poscnt = v;
    eqep_pos_changed(s, old);
}

/* The unit time-out event (12.4.3.3.6). */
static void eqep_uto(TIK3EqepState *s)
{
    s->qflg |= F_UTO;
    if (eqep_qepctl(s) & QEP_QCLM) {
        s->poslat = s->poscnt;
        s->qctmrlat = s->qctmr;
        s->qcprdlat = s->qcprd;
    }
    if (eqep_enabled(s) && eqep_pcrm(s) == 3) {
        s->poslat = s->poscnt;
        eqep_set_pos(s, s->qdf ? 0 : s->posmax);
    }
}

/* Bring the unit timer, the watchdog and the capture timer up to @now. */
static void eqep_advance(TIK3EqepState *s, int64_t now)
{
    uint16_t qepctl = eqep_qepctl(s);
    uint16_t qcapctl = s->cap_pos & 0xffff;
    uint64_t k, d;

    if (now <= s->seg_ns) {
        return;
    }
    k = muldiv64(now - s->seg_ns, s->seg_hz, NANOSECONDS_PER_SECOND);
    if (k <= s->done) {
        return;
    }
    d = k - s->done;
    s->done = k;

    if (qcapctl & QCAP_CEN) {
        unsigned ccps = (qcapctl >> QCAP_CCPS_SH) & 7;
        uint64_t t = s->cap_sub + d;
        uint64_t c = t >> ccps;

        s->cap_sub = t & ((1u << ccps) - 1);
        if (c) {
            if (s->qctmr + c > 0xffff) {
                s->qepsts |= STS_COEF;
            }
            s->qctmr = (s->qctmr + c) & 0xffff;
        }
    }
    if (qepctl & QEP_WDE) {
        uint64_t t = s->wd_sub + d;
        uint32_t w = s->wdtmr;

        s->wd_sub = t % 64;
        if (t / 64 && eqep_count_to(&w, t / 64, s->wdprd, 0x10000)) {
            s->qflg |= F_WTO;
        }
        s->wdtmr = w;
    }
    if ((qepctl & QEP_UTE) && eqep_count_to(&s->utmr, d, s->uprd,
                                            0x100000000ULL)) {
        eqep_uto(s);
    }
    eqep_update_irq(s);
}

static void eqep_schedule(TIK3EqepState *s)
{
    uint16_t qepctl = eqep_qepctl(s);
    uint16_t want = s->qeint & ~s->qflg;
    uint64_t d = UINT64_MAX;

    if (s->qflg & F_INT) {
        timer_del(s->timer);
        return;
    }
    if ((qepctl & QEP_UTE) && (want & F_UTO)) {
        d = eqep_dist_to(s->utmr, s->uprd, 0x100000000ULL);
    }
    if ((qepctl & QEP_WDE) && (want & F_WTO)) {
        uint64_t w = eqep_dist_to(s->wdtmr, s->wdprd, 0x10000) * 64 -
                     s->wd_sub;

        d = MIN(d, w);
    }
    if (d == UINT64_MAX) {
        timer_del(s->timer);
        return;
    }
    timer_mod(s->timer, s->seg_ns +
              muldiv64(s->done + d, NANOSECONDS_PER_SECOND, s->seg_hz) + 1);
}

static void eqep_cb(void *opaque)
{
    TIK3EqepState *s = opaque;

    eqep_advance(s, eqep_now());
    eqep_schedule(s);
}

/* The unit position event of the capture unit (12.4.3.3.4). */
static void eqep_upevnt(TIK3EqepState *s)
{
    s->qcprd = s->qctmr;
    s->qctmr = 0;
    if (s->dir_changed) {
        s->qepsts |= STS_CDEF;
    }
    s->dir_changed = false;
}

/* One quadrature clock in direction @fwd. */
static void eqep_qclk(TIK3EqepState *s, bool fwd)
{
    uint16_t qcapctl = s->cap_pos & 0xffff;
    uint32_t old = s->poscnt;

    if (fwd != s->qdf) {
        s->qdf = fwd;
        s->qflg |= F_QDC;
        s->dir_changed = true;
    }
    if (fwd) {
        if (s->poscnt >= s->posmax) {
            s->poscnt = 0;
            s->qflg |= F_PCO;
        } else {
            s->poscnt++;
        }
    } else {
        if (s->poscnt == 0) {
            s->poscnt = s->posmax;
            s->qflg |= F_PCU;
        } else {
            s->poscnt--;
        }
    }
    eqep_pos_changed(s, old);
    s->wdtmr = 0;
    s->wd_sub = 0;
    if (qcapctl & QCAP_CEN) {
        unsigned upps = MIN(qcapctl & QCAP_UPPS, 11);

        if (++s->upps_cnt >= (1u << upps)) {
            s->upps_cnt = 0;
            eqep_upevnt(s);
        }
    }
}

/* Quadrature states in forward order: 00, 10, 11, 01 (A leads B). */
static const uint8_t quad_idx[4] = { 0, 3, 1, 2 };

static void eqep_decode(TIK3EqepState *s, unsigned old, unsigned now)
{
    unsigned qsrc = eqep_qdecctl(s) >> QDEC_QSRC_SH;
    bool a_edge = (old ^ now) & IN_A;
    bool a_rise = a_edge && (now & IN_A);

    switch (qsrc) {
    case 0: {
        unsigned o = ((old & IN_A) ? 2 : 0) | ((old & IN_B) ? 1 : 0);
        unsigned n = ((now & IN_A) ? 2 : 0) | ((now & IN_B) ? 1 : 0);
        unsigned step = (quad_idx[n] - quad_idx[o]) & 3;

        if (step == 2) {
            s->qflg |= F_QPE;       /* both edges at once */
        } else if (step) {
            eqep_qclk(s, step == 1);
        }
        break;
    }
    default:
        if (!a_edge || ((eqep_qdecctl(s) & QDEC_XCR) && !a_rise)) {
            break;
        }
        eqep_qclk(s, qsrc == 1 ? (now & IN_B) != 0 : qsrc == 2);
        break;
    }
}

static void eqep_index(TIK3EqepState *s, bool rising)
{
    uint16_t qepctl = eqep_qepctl(s);
    unsigned iel = (qepctl >> QEP_IEL_SH) & 3;
    unsigned iei = (qepctl >> QEP_IEI_SH) & 3;
    bool first = false;

    if (rising && !s->first_idx) {
        first = true;
        s->first_idx = true;
        s->qepsts |= STS_FIMF;
        s->qepsts = (s->qepsts & ~STS_FIDF) | (s->qdf ? STS_FIDF : 0);
    }
    switch (eqep_pcrm(s)) {
    case 0:
        if (rising) {
            bool err = s->poscnt != 0 && s->poscnt != s->posmax;

            s->posilat = s->poscnt;
            s->qepsts = (s->qepsts & ~(STS_QDLF | STS_PCEF)) |
                        (s->qdf ? STS_QDLF : 0) | (err ? STS_PCEF : 0);
            if (err) {
                s->qflg |= F_PCE;
            }
            eqep_set_pos(s, s->qdf ? 0 : s->posmax);
        }
        break;
    case 2:
        if (first) {
            eqep_set_pos(s, s->qdf ? 0 : s->posmax);
        }
        /* fall through */
    default:
        if ((iel == 1 && rising) || (iel == 2 && !rising) ||
            (iel == 3 && rising)) {
            s->posilat = s->poscnt;
            s->qepsts = (s->qepsts & ~STS_QDLF) | (s->qdf ? STS_QDLF : 0);
            s->qflg |= F_IEL;
        }
        break;
    }
    if ((iei == 2 && rising) || (iei == 3 && !rising)) {
        eqep_set_pos(s, s->posinit);
    }
}

static void eqep_strobe(TIK3EqepState *s, bool rising)
{
    uint16_t qepctl = eqep_qepctl(s);
    unsigned sei = (qepctl >> QEP_SEI_SH) & 3;
    bool dir_edge = s->qdf ? rising : !rising;

    if ((qepctl & QEP_SEL) ? dir_edge : rising) {
        s->posslat = s->poscnt;
        s->qflg |= F_SEL;
    }
    if ((sei == 2 && rising) || (sei == 3 && dir_edge)) {
        eqep_set_pos(s, s->posinit);
    }
}

/* The inputs after polarity, swap and the index gate. */
static unsigned eqep_eff(TIK3EqepState *s, unsigned pins)
{
    uint16_t dec = eqep_qdecctl(s);
    unsigned a = !!(pins & IN_A) ^ !!(dec & QDEC_QAP);
    unsigned b = !!(pins & IN_B) ^ !!(dec & QDEC_QBP);
    unsigned i = !!(pins & IN_I) ^ !!(dec & QDEC_QIP);
    unsigned st = !!(pins & IN_S) ^ !!(dec & QDEC_QSP);

    if (dec & QDEC_SWAP) {
        unsigned t = a;

        a = b;
        b = t;
    }
    if (dec & QDEC_IGATE) {
        i &= st;
    }
    return (a ? IN_A : 0) | (b ? IN_B : 0) | (i ? IN_I : 0) | (st ? IN_S : 0);
}

static void eqep_in(void *opaque, int n, int level)
{
    TIK3EqepState *s = opaque;
    unsigned pins = level ? s->pins | (1u << n) : s->pins & ~(1u << n);
    unsigned o, e;

    if (pins == s->pins) {
        return;
    }
    eqep_advance(s, eqep_now());
    o = eqep_eff(s, s->pins);
    s->pins = pins;
    e = eqep_eff(s, pins);
    if (eqep_enabled(s)) {
        if ((o ^ e) & (IN_A | IN_B)) {
            eqep_decode(s, o, e);
        }
        if ((o ^ e) & IN_I) {
            eqep_index(s, e & IN_I);
        }
        if ((o ^ e) & IN_S) {
            eqep_strobe(s, e & IN_S);
        }
    }
    eqep_update_irq(s);
    eqep_schedule(s);
}

/* QPEN = 0: latches and status to reset, control registers kept. */
static void eqep_soft_reset(TIK3EqepState *s)
{
    s->posilat = 0;
    s->posslat = 0;
    s->poslat = 0;
    s->qctmrlat = 0;
    s->qcprdlat = 0;
    s->qepsts = 0;
    s->qdf = false;
    s->first_idx = false;
    s->dir_changed = false;
    s->upps_cnt = 0;
}

static uint32_t eqep_read32(TIK3EqepState *s, hwaddr a)
{
    switch (a) {
    case A_QPOSCNT:
        if (!(eqep_qepctl(s) & QEP_QCLM)) {
            s->qctmrlat = s->qctmr;
            s->qcprdlat = s->qcprd;
        }
        return s->poscnt;
    case A_QPOSINIT:
        return s->posinit;
    case A_QPOSMAX:
        return s->posmax;
    case A_QPOSCMP:
        return ((s->cap_pos >> 16) & QPOS_PCSHDW) ? s->poscmp_sh : s->poscmp;
    case A_QPOSILAT:
        return s->posilat;
    case A_QPOSSLAT:
        return s->posslat;
    case A_QPOSLAT:
        return s->poslat;
    case A_QUTMR:
        return s->utmr;
    case A_QUPRD:
        return s->uprd;
    case A_QWD:
        return s->wdtmr | ((uint32_t)s->wdprd << 16);
    case A_QDEC_QEP:
        return s->dec_ctl;
    case A_QCAP_QPOS:
        return s->cap_pos;
    case A_QINT_EN_FLG:
        return s->qeint | ((uint32_t)s->qflg << 16);
    case A_QINT_CLR_FRC:
        return 0;
    case A_QEP_STS_CT:
        return s->qepsts | (s->qdf ? STS_QDF : 0) |
               ((uint32_t)s->qctmr << 16);
    case A_QC_PRD_TLAT:
        return s->qcprd | ((uint32_t)s->qctmrlat << 16);
    case A_QCPRDLAT:
        return s->qcprdlat;
    case A_PID:
        return EQEP_PID;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-eqep: read of reserved "
                      "offset 0x%02" HWADDR_PRIx "\n", a);
        return 0;
    }
}

static uint32_t eqep_merge(uint32_t old, uint32_t v, uint32_t mask)
{
    return (old & ~mask) | (v & mask);
}

static void eqep_write32(TIK3EqepState *s, hwaddr a, uint32_t v,
                         uint32_t mask)
{
    uint32_t old;

    v &= mask;
    switch (a) {
    case A_QPOSCNT:
        s->poscnt = eqep_merge(s->poscnt, v, mask);
        break;
    case A_QPOSINIT:
        s->posinit = eqep_merge(s->posinit, v, mask);
        break;
    case A_QPOSMAX:
        s->posmax = eqep_merge(s->posmax, v, mask);
        break;
    case A_QPOSCMP:
        if ((s->cap_pos >> 16) & QPOS_PCSHDW) {
            s->poscmp_sh = eqep_merge(s->poscmp_sh, v, mask);
            s->poscmp_pending = true;
        } else {
            s->poscmp = eqep_merge(s->poscmp, v, mask);
            s->poscmp_sh = s->poscmp;
        }
        break;
    case A_QUTMR:
        s->utmr = eqep_merge(s->utmr, v, mask);
        break;
    case A_QUPRD:
        s->uprd = eqep_merge(s->uprd, v, mask);
        break;
    case A_QWD:
        if (mask & 0xffff) {
            s->wdtmr = eqep_merge(s->wdtmr, v, mask) & 0xffff;
            s->wd_sub = 0;
        }
        if (mask & 0xffff0000u) {
            s->wdprd = eqep_merge((uint32_t)s->wdprd << 16, v, mask) >> 16;
        }
        break;
    case A_QDEC_QEP:
        old = s->dec_ctl;
        s->dec_ctl = eqep_merge(old, v, mask & ((0xffffu << 16) | QDEC_RW));
        if ((mask & 0xffff0000u) && !eqep_enabled(s)) {
            eqep_soft_reset(s);
        }
        if ((mask & 0xffff0000u) && (v & (QEP_SWI << 16))) {
            eqep_set_pos(s, s->posinit);
        }
        break;
    case A_QCAP_QPOS:
        old = s->cap_pos;
        s->cap_pos = eqep_merge(old, v, mask & (0xffff0000u | QCAP_RW));
        if ((old ^ s->cap_pos) & (7u << QCAP_CCPS_SH)) {
            s->cap_sub = 0;
        }
        if ((old ^ s->cap_pos) & QCAP_UPPS) {
            s->upps_cnt = 0;
        }
        break;
    case A_QINT_EN_FLG:
        s->qeint = eqep_merge(s->qeint, v, mask & F_EVENTS);
        break;
    case A_QINT_CLR_FRC:
        s->qflg &= ~(v & 0x0fff);
        s->qflg |= (v >> 16) & F_EVENTS;
        break;
    case A_QEP_STS_CT:
        s->qepsts &= ~(v & STS_W1TC);
        if (mask & 0xffff0000u) {
            s->qctmr = eqep_merge((uint32_t)s->qctmr << 16, v, mask) >> 16;
        }
        break;
    case A_QC_PRD_TLAT:
        if (mask & 0xffff) {
            s->qcprd = eqep_merge(s->qcprd, v, mask) & 0xffff;
        }
        break;
    case A_QPOSILAT:
    case A_QPOSSLAT:
    case A_QPOSLAT:
    case A_QCPRDLAT:
    case A_PID:
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-eqep: write of reserved "
                      "offset 0x%02" HWADDR_PRIx "\n", a);
        return;
    }
    eqep_update_irq(s);
    eqep_schedule(s);
}

static uint64_t eqep_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3EqepState *s = opaque;
    uint32_t w;

    eqep_advance(s, eqep_now());
    w = eqep_read32(s, addr & ~3ULL);
    return size == 4 ? w : extract32(w, (addr & 3) * 8, size * 8);
}

static void eqep_write(void *opaque, hwaddr addr, uint64_t val,
                       unsigned size)
{
    TIK3EqepState *s = opaque;
    unsigned sh = (addr & 3) * 8;

    eqep_advance(s, eqep_now());
    if (size == 4) {
        eqep_write32(s, addr, val, 0xffffffffu);
    } else {
        /*
         * HW-VERIFY(eqep): 8-bit accesses read and write their byte lane of the 32-bit word like the 16-bit halves TI's driver uses; TI: sheet 114 gives 32-bit words, drivers/counter/ti-eqep.c uses 16-bit accesses at 0x24-0x40; check: writeb 0x12 to EQEP0+0x05 (QPOSINIT byte 1), read QPOSINIT = 0x1200.
         */
        eqep_write32(s, addr & ~3ULL, (uint32_t)val << sh,
                     (uint32_t)MAKE_64BIT_MASK(sh, size * 8));
    }
}

static const MemoryRegionOps eqep_ops = {
    .read = eqep_read,
    .write = eqep_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.unaligned = false,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void eqep_reset_hold(Object *obj, ResetType type)
{
    TIK3EqepState *s = TI_K3_EQEP(obj);

    timer_del(s->timer);
    s->poscnt = 0;
    s->posinit = 0;
    s->posmax = 0;
    s->poscmp = 0;
    s->poscmp_sh = 0;
    s->poscmp_pending = false;
    s->utmr = 0;
    s->uprd = 0;
    s->wdtmr = 0;
    s->wdprd = 0;
    s->dec_ctl = 0;
    s->cap_pos = 0;
    s->qeint = 0;
    s->qflg = 0;
    s->qctmr = 0;
    s->qcprd = 0;
    eqep_soft_reset(s);
    s->seg_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->seg_hz = eqep_hz(s);
    s->done = 0;
    s->wd_sub = 0;
    s->cap_sub = 0;
}

static void eqep_reset_exit(Object *obj, ResetType type)
{
    eqep_phase_err_update(TI_K3_EQEP(obj));
}

static void eqep_clk_update(void *opaque, ClockEvent event)
{
    TIK3EqepState *s = opaque;
    int64_t now = eqep_now();

    eqep_advance(s, now);
    s->seg_ns = now;
    s->seg_hz = eqep_hz(s);
    s->done = 0;
    eqep_schedule(s);
}

static void eqep_init(Object *obj)
{
    TIK3EqepState *s = TI_K3_EQEP(obj);
    DeviceState *dev = DEVICE(obj);

    s->clk = qdev_init_clock_in(dev, "clk", eqep_clk_update, s,
                                ClockUpdate);
    memory_region_init_io(&s->iomem, obj, &eqep_ops, s, TYPE_TI_K3_EQEP,
                          TI_K3_EQEP_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in_named(dev, eqep_in, TI_K3_EQEP_IN, TI_K3_EQEP_IN_NUM);
    qdev_init_gpio_out_named(dev, &s->phase_err, TI_K3_EQEP_PHASE_ERR, 1);
}

static void eqep_realize(DeviceState *dev, Error **errp)
{
    TIK3EqepState *s = TI_K3_EQEP(dev);

    if (!clock_has_source(s->clk) && s->freq_hz == 0) {
        error_setg(errp, "%s: clock-frequency must be non-zero",
                   TYPE_TI_K3_EQEP);
        return;
    }
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, eqep_cb, s);
}

static void eqep_unrealize(DeviceState *dev)
{
    TIK3EqepState *s = TI_K3_EQEP(dev);

    timer_free(s->timer);
}

static const VMStateDescription vmstate_eqep = {
    .name = TYPE_TI_K3_EQEP,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, TIK3EqepState),
        VMSTATE_UINT32(poscnt, TIK3EqepState),
        VMSTATE_UINT32(posinit, TIK3EqepState),
        VMSTATE_UINT32(posmax, TIK3EqepState),
        VMSTATE_UINT32(poscmp, TIK3EqepState),
        VMSTATE_UINT32(poscmp_sh, TIK3EqepState),
        VMSTATE_BOOL(poscmp_pending, TIK3EqepState),
        VMSTATE_UINT32(posilat, TIK3EqepState),
        VMSTATE_UINT32(posslat, TIK3EqepState),
        VMSTATE_UINT32(poslat, TIK3EqepState),
        VMSTATE_UINT32(utmr, TIK3EqepState),
        VMSTATE_UINT32(uprd, TIK3EqepState),
        VMSTATE_UINT16(wdtmr, TIK3EqepState),
        VMSTATE_UINT16(wdprd, TIK3EqepState),
        VMSTATE_UINT32(dec_ctl, TIK3EqepState),
        VMSTATE_UINT32(cap_pos, TIK3EqepState),
        VMSTATE_UINT16(qeint, TIK3EqepState),
        VMSTATE_UINT16(qflg, TIK3EqepState),
        VMSTATE_UINT16(qepsts, TIK3EqepState),
        VMSTATE_UINT16(qctmr, TIK3EqepState),
        VMSTATE_UINT16(qcprd, TIK3EqepState),
        VMSTATE_UINT16(qctmrlat, TIK3EqepState),
        VMSTATE_UINT16(qcprdlat, TIK3EqepState),
        VMSTATE_INT64(seg_ns, TIK3EqepState),
        VMSTATE_UINT32(seg_hz, TIK3EqepState),
        VMSTATE_UINT64(done, TIK3EqepState),
        VMSTATE_UINT32(wd_sub, TIK3EqepState),
        VMSTATE_UINT32(cap_sub, TIK3EqepState),
        VMSTATE_UINT8(pins, TIK3EqepState),
        VMSTATE_BOOL(qdf, TIK3EqepState),
        VMSTATE_BOOL(first_idx, TIK3EqepState),
        VMSTATE_BOOL(dir_changed, TIK3EqepState),
        VMSTATE_UINT16(upps_cnt, TIK3EqepState),
        VMSTATE_CLOCK(clk, TIK3EqepState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property eqep_properties[] = {
    /* the module clock in Hz when "clk" is unconnected */
    DEFINE_PROP_UINT32("clock-frequency", TIK3EqepState, freq_hz,
                       125000000),
};

static void eqep_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 enhanced quadrature encoder pulse (EQEP)";
    dc->realize = eqep_realize;
    dc->unrealize = eqep_unrealize;
    dc->vmsd = &vmstate_eqep;
    rc->phases.hold = eqep_reset_hold;
    rc->phases.exit = eqep_reset_exit;
    device_class_set_props(dc, eqep_properties);
}

static const TypeInfo eqep_types[] = {
    {
        .name = TYPE_TI_K3_EQEP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3EqepState),
        .instance_init = eqep_init,
        .class_init = eqep_class_init,
    },
};

DEFINE_TYPES(eqep_types)
