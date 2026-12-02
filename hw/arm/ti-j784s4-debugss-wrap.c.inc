/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI J784S4 DEBUGSS_WRAP0 (workbook sheet 082-81-debugss-wrap0; TRM
 * SPRUJ52E 13.3, 13.6.1): the debug subsystem's SoC-side windows at
 * 0x4C00000000 (rom_table_0, the DAP's access ports: cfgap, apbap, axiap,
 * pwrap, pview, jtagap, secap, cortex0-8), 0x4C20000000 (rom_table_1,
 * cscti, drm, cstpiu, ctf) and the second copies 0x4C40000000 and
 * 0x4C60000000. Included by ti-j784s4-unmodelled.c.
 *
 * The registers are the generated stub rows (ti-j784s4-stub-regs.c.inc,
 * scripts/ti-j784s4-stub-regs.py with sheet 082): TI's resets, R/W bits
 * stored, read-only words (ROM table entries, ID registers) reading TI's
 * value with writes ignored. Three of TI's rows sit on another row's
 * address and are left out (SHADOWED in the generator).
 * On top of the rows:
 * - the trace port (cstpiu), the funnel (ctf) and the CTI (cscti) are
 *   CoreSight components for cs_access (claim tag; the CTI's application
 *   channels). TI's sheet gives them no component ID (CIDR reads 0), so
 *   cs_scan cannot find them by ID: they are listed here. TI's LSR reset
 *   is 0 (no software lock), so no lock is modelled; LAR reads 0 and a
 *   write to it does nothing (cs_access).
 * - Power-AP (pwrap) SYS_PRECREG: DBGCON [19:16] takes a write only with
 *   DBGCON_WE [20] set in the same write (TRM 13.3.7.3.3); RST_OCCURED
 *   [14] is write-1-to-clear (TRM 13.3.7.3.3.1).
 * - Power-AP CORE_PRECREG0: RST_OCCURED [22] and PWR_LOSS_DET [21] are
 *   write-1-to-clear (TRM 13.3.7.2.1.1, 13.3.7.2.3.1).
 * Not modelled (stub rows, store only): the access ports' transfers
 * (DRW/BDn reach no bus), the Power-AP's power/reset/run control effects
 * (FORCE_ACTIVE, INHIBIT_SLEEP, RESET_MODE, SYS_RST_REQ, BLK_SYS_RST,
 * WIR, EXECUTEACTION) and its status inputs (POWERED, CLOCKED, INRESET:
 * read 0), the sticky bits' set side (no reset or power loss sets them),
 * the DRM's suspend lines, trace capture (TPIU, funnel), JTAG-AP and
 * SEC-AP mailboxes, CTI triggers (no CTM, no trigger inputs).
 */
/* HW-VERIFY(debug): DEBUGSS_WRAP0's CoreSight components (cscti 0x4C20001000, cstpiu 0x4C20004000, ctf 0x4C20005000 and the 0x4C60000000 copies) read 0 in every ID register (PIDR, CIDR, DEVID, DEVTYPE) and LSR, as TI's sheet 082 gives, though Arm's TPIU, funnel and CTI give fixed IDs and LSR 3h (the sheet's own LSR description says 3h from reset); LAR (LOCKACCESS, LAREG) reads 0 and a write to it does nothing (Arm: write-only; the sheet gives R/W, reset 0); claim tags are 4 bits (CLAIMSET 3:0 R/W); the CTI has 8 trigger outputs (CTITRIGOUTSTATUS 7:0) and its CTIGATE reads 0 and takes no write, so CTICHOUTSTATUS stays 0 (Arm's CTIGATE is R/W, reset Fh); TI: sheet 082 resets 0, CTIGATE R 0h, TRM 13.3 silent; check: on a board (firewall 2465 open) read 0x4C20004FB4, 0x4C20004FC8-0x4C20004FFC, 0x4C20005FF0, 0x4C20001FF0, write 5 to 0x4C20004FA0 and read 0x4C20004FA4 (5h); write 0x4C20004FB0 = 5 and read it (0); write 0x4C20001140 = Fh and read it (0) */
/* HW-VERIFY(debug): where TI's sheet 082 puts two registers at one address the model keeps one: rom_table_0 0x8 = ROM_ENTRY2 (3h; ROM_MANUAL_ENTRY0 10h left out), 0x3FC = COMPID0 (Dh; COMPID1-3 10h, 5h, B1h left out), rom_table_1 0x50 = DEBUG_CELL11 (1CB0002h; EXTCSCOMP0 1D00002h left out); TI: sheet 082 offsets, TRM 13.3 silent; check: on a board read 0x4C00000000-0x4C000003FC and 0x4C20000000-0x4C2000007C */
/* HW-VERIFY(debug): the Power-AP's DBGCON guard and sticky bits act on the memory-mapped view (0x4C000023F0 SYS_PRECREG, 0x4C00002300 CORE_PRECREG0) as TRM 13.3.7 describes them for the DAP view; TI: TRM 13.3.7.3.3 (DBGCON with its write enable), 13.3.7.2.1.1/13.3.7.2.3.1 (POWERLOSS, RESETOCCURRED: write 1 clears), sheet 082 gives all as R/W; check: on a board write 0x4C000023F0 = 00090000h (no WE) and read DBGCON 0, write 00190000h and read 9 in 19:16 */

#define DBGW_SETS           2           /* the _0 (0x4C00/0x4C20) and _1 sets */
#define DBGW_SET_STRIDE     0x40000000ULL   /* 0x4C00.. -> 0x4C40.. */
#define DBGW_AP_BASE        0x4c00000000ULL
#define DBGW_CS_BASE        0x4c20000000ULL
#define DBGW_PWRAP          0x2300
#define DBGW_CORE_PRECREG0  (DBGW_PWRAP + 0x00)
#define DBGW_SYS_PRECREG    (DBGW_PWRAP + 0xf0)
#define DBGW_SYS_DBGCON     (0xfu << 16)
#define DBGW_SYS_DBGCON_WE  (1u << 20)
#define DBGW_SYS_RSTOCC     (1u << 14)
#define DBGW_CORE_W1C       ((1u << 22) | (1u << 21))

/* the CoreSight components of sheet 082 with no ID for cs_scan */
static void dbgw_cs_add(GArray *a)
{
    static const struct {
        hwaddr off;
        bool cti;
    } blk[] = {
        { 0x1000, true },               /* cscti */
        { 0x4000, false },              /* cstpiu */
        { 0x5000, false },              /* ctf */
    };

    for (int set = 0; set < DBGW_SETS; set++) {
        for (size_t i = 0; i < ARRAY_SIZE(blk); i++) {
            hwaddr b = DBGW_CS_BASE + set * DBGW_SET_STRIDE + blk[i].off;
            int k = stub_find(b + CS_CLAIMSET);
            TIJ784S4CsComp c = { .base = b, .cls = 9 };

            if (k < 0 || stub_find(b + CS_CLAIMCLR) < 0) {
                continue;               /* the sheet's rows are not there */
            }
            c.claim_mask = stub_regs[k].rw;
            if (blk[i].cti) {
                k = stub_find(b + CTI_APPSET);
                c.cti = k >= 0;
                c.ch_mask = k >= 0 ? stub_regs[k].rw : 0;   /* APPSET 3:0 */
                c.ntrig = 8;            /* CTITRIGOUTSTATUS 7:0 */
            }
            g_array_append_val(a, c);
        }
    }
}

/*
 * The Power-AP's guarded and write-1-to-clear bits for a write within
 * one word (any byte lanes); false if the stub row answers as it is.
 */
static bool dbgw_access(TIJ784S4Unmodelled *s, hwaddr addr, bool write,
                        uint64_t *value, unsigned size, int *sr)
{
    hwaddr wa = addr & ~(hwaddr)3, off = wa;
    unsigned sh = (addr & 3) * 8;
    uint32_t *w, v, m, rw, nv;
    int k;

    if (!write || !size || (addr & 3) + size > 4) {
        return false;
    }
    if (off >= DBGW_AP_BASE + DBGW_SET_STRIDE) {
        off -= DBGW_SET_STRIDE;         /* the _1 set */
    }
    if (off != DBGW_AP_BASE + DBGW_SYS_PRECREG &&
        off != DBGW_AP_BASE + DBGW_CORE_PRECREG0) {
        return false;
    }
    off -= DBGW_AP_BASE;
    k = stub_find(wa);
    w = stub_word(s, wa);
    if (k < 0 || !w) {
        return false;
    }
    *sr = k;
    m = MAKE_64BIT_MASK(sh, size * 8);  /* the lanes written */
    v = (uint32_t)(*value << sh) & m;
    rw = stub_regs[k].rw & m;
    if (off == DBGW_SYS_PRECREG) {
        if (!(v & DBGW_SYS_DBGCON_WE)) {
            rw &= ~DBGW_SYS_DBGCON;     /* DBGCON keeps its value */
        }
        rw &= ~DBGW_SYS_RSTOCC;
        nv = (*w & ~rw) | (v & rw);
        nv &= ~(v & DBGW_SYS_RSTOCC);   /* write 1 clears */
    } else {
        rw &= ~DBGW_CORE_W1C;
        nv = (*w & ~rw) | (v & rw);
        nv &= ~(v & DBGW_CORE_W1C);
    }
    *w = nv;
    return true;
}
