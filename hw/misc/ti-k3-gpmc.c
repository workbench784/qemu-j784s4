/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 General-Purpose Memory Controller (GPMC0 of the J784S4)
 *
 * Sources: J784S4 TRM SPRUJ52E 12.3.4 (12.3.4.1.2 not-supported
 * features, 12.3.4.3.3 power management, 12.3.4.3.4 interrupts (Table
 * 12-230), 12.3.4.3.7.1 chip-select decoding, 12.3.4.3.7.4 error
 * handling, 12.3.4.3.11.2 NAND ready pin, 12.3.4.3.11.3 ECC calculator
 * (Hamming and BCH, wrapping modes), 12.3.4.3.11.4 prefetch and
 * write-posting engine), the register workbook
 * J784S4_Registers_Public_20250808 sheet 127_GPMC0 (offsets, resets,
 * field access) and the appendix J784S4_Appendix_Public_20250628
 * (GPMC0_GPMC_SINTERRUPT_OUT_0: GIC SPI_IN_40, MAIN2MCU_LVL_INTRTR0 input
 * 8, R5FSSx_COREy input 278). Register file at 0x05390000 (1 KB), data
 * window GPMC0_DATA at 0x20000000 (128 MB), TRM Table 2-1.
 *
 * What it does:
 * - The data window decodes the eight chip-selects of GPMC_CONFIG7_j
 *   (CSVALID, BASEADDRESS against A29-A24, MASKADDRESS over A27-A24).
 *   An access that matches no valid chip-select, or two, is not issued:
 *   GPMC_ERR_TYPE ERRORNOTSUPPADD and GPMC_ERR_ADDRESS keep the first
 *   error until ERRORVALID is written 1. An access to a chip-select whose
 *   GPMC_CONFIG1_j monitors its WAIT pin while that pin is active ends,
 *   with TIMEOUTENABLE, in ERRORTIMEOUT.
 * - No memory device is attached (the J784S4 EVM has none on the GPMC):
 *   device read cycles return 0, write cycles go nowhere; both still pass
 *   through the ECC calculator and the engine as TI's text describes.
 *   GPMC_NAND_COMMAND/ADDRESS/DATA_j are command, address and data cycles
 *   on chip-select j, at the device's width (GPMC_CONFIG1_j DEVICESIZE).
 * - ECC calculator (GPMC_ECC_CONFIG/CONTROL/SIZE_CONFIG): every cycle on
 *   ECCCS while ECCENABLE is set feeds it. Hamming: column and row
 *   parities over ECCSIZE0/1 bytes (8 columns) or 16-bit words (16, with
 *   ECC16B), the result into GPMC_ECC_RESULT_<ECCPOINTER - 1>, then the
 *   pointer moves on; after result 9 it stays at 10 and ECCENABLE clears
 *   (12.3.4.3.11.3.1.1). Writing ECCPOINTER 0 or 10-15 clears ECCENABLE.
 *   BCH (t = 4, 8 or 16 over GF(2^13)): the remainder of the message
 *   times x^(13 t) modulo the code's generator, one remainder per sector
 *   in GPMC_BCH_RESULT_0..6_j as a little-endian vector, the nibbles of
 *   the bytes in address order, high nibble first, through the sections
 *   of the wrapping mode ECCWRAPMODE (0-11, sizes ECCSIZE0/1 in nibbles,
 *   ECCTOPSECTOR + 1 sectors of 512 bytes); GPMC_BCH_SWDATA feeds it
 *   directly. ECCCLEAR clears the accumulators and all results and
 *   restarts the sequence.
 * - Prefetch / write-posting engine (GPMC_PREFETCH_*): a 64-byte FIFO
 *   at any address of the ENGINECSSELECTOR chip-select while
 *   ENABLEENGINE is set; STARTENGINE resets the FIFO pointer and runs
 *   TRANSFERCOUNT bytes in device-width cycles, at once as far as the
 *   FIFO allows (prefetch: fills; posting: drains), SYNCHROMODE waits for
 *   the WAITPINSELECTOR edge detection. COUNTVALUE reaching 0 clears
 *   STARTENGINE and logs TERMINALCOUNTSTATUS; FIFOEVENTSTATUS follows the
 *   FIFO level against FIFOTHRESHOLD (level, Table 12-230; not in DMA
 *   mode). An empty FIFO reads its last byte again; a full one takes the
 *   write over its last byte (12.3.4.3.11.4.1).
 * - WAIT0-3 (gpio inputs "wait"): GPMC_STATUS WAITnSTATUS is the pin; a
 *   wait-to-no-wait transition (rising for an active-low pin, falling for
 *   active-high, GPMC_CONFIG WAITnPINPOLARITY) logs
 *   WAITnEDGEDETECTIONSTATUS. The interrupt line is GPMC_IRQSTATUS &
 *   GPMC_IRQENABLE. GPMC_CONFIG WRITEPROTECT drives the gpio output
 *   "wp" (the nWP pin level).
 * - Reset: power-on, the module reset (MAIN PSC LPSC 8, with ELM0) and
 *   GPMC_SYSCONFIG bit 1 return every register to the sheet's reset.
 *
 * Limits: no external bus timing: GPMC_CONFIG1-6_j timing, protocol and
 * clock fields, LIMITEDADDRESS, NANDFORCEPOSTEDWRITE, the engine's
 * arbitration (PFPWENROUNDROBIN, PFPWWEIGHTEDPRIO), access optimisation
 * and IDLEMODE / AUTOIDLE are stored, nothing to drive behind them in an
 * emulation (every cycle completes at once, so the write buffer is
 * always empty: GPMC_STATUS EMPTYWRITEBUFFERSTATUS 1). DMA mode is not
 * supported on this device (TRM 12.3.4.1.2): DMAMODE is stored and only
 * masks the FIFO event, there is no DMA request line.
 *
 * HW-VERIFY(gpmc): GPMC_ECC_RESULT_j sits at 200h + 4h j; TI: sheet 127 gives the offset 260h + 4h j (which is GPMC_BCH_RESULT_0_2) and the instance line 0539 0200h; check: on a board compute a Hamming ECC over 256 written bytes and read 0x05390200 and 0x05390260.
 * HW-VERIFY(gpmc): GPMC_BCH_RESULT_0-3_j at 240h + 10h j and 4-6_j at 300h + 10h j (j = 0-7); TI: the sheet gives j = 0's offset only, the remainders' count from 12.3.4.3.11.3.2.1 (8 sectors); check: on a board run BCH8 over 2 sectors and read 0x05390250.
 * HW-VERIFY(gpmc): Hamming ECCSIZE N counts (N + 1) * 2 bytes, i.e. N + 1 16-bit words with ECC16B; row parity bits of rows the size cannot reach (2^k >= units) read 0; TI: 12.3.4.3.11.3.1.1 "even values from 2 to 512", 12.3.4.3.11.3.1.3 "unused parity bits are set to 0"; check: on a board compute ECC over 24 bytes (ECCSIZE 11) and over 128 words with ECC16B.
 * HW-VERIFY(gpmc): BCH ECCSIZE0/1 are the 8-bit fields 19:12 and 29:22 of the sheet, in nibbles; TI: 12.3.4.3.11.3.2.2.3.1 names them 21-12 and 31-22 (the sheet's reserved R/W bits 21:20 and 31:30 read 3); check: on a board run manual mode with ECCSIZE0 = 104h and compare with 4h.
 * HW-VERIFY(gpmc): manual mode (ECCWRAPMODE 0) processes into sector buffer 0; the BCH sequence, once through, ignores further data until ECCCLEAR or ECCENABLE going 0 to 1 restarts it, ECCENABLE stays set; reserved wrap modes 12-15 run the data sectors only; ECCBCHTSEL 3 is t = 16; TI: silent; check: on a board feed BCH_SWDATA past a manual sequence's end and read BCH_RESULT_0_0 and GPMC_ECC_CONFIG.
 * HW-VERIFY(gpmc): a device cycle narrower than the access (32-bit access to an 8-bit device) is split into device-width cycles, little-endian; an access narrower than the device is one cycle with the other byte lanes 0; TI: 12.3.4.3.7.2.2 and 12.3.4.3.11.1.7 (access size adaptation), silent on the lanes; check: on a board with ECC16B = 0 write one byte to GPMC_NAND_DATA_0 of a 16-bit CS and read GPMC_ECC_RESULT_0 after 2 bytes.
 * HW-VERIFY(gpmc): with no device attached a read cycle returns 0; TI: silent (the pads float or follow the board's pulls); check: on an EVM read 0x20000000 with CS0 at 20h.
 * HW-VERIFY(gpmc): GPMC_ERR_ADDRESS holds the SoC address bits 30:0 of the failing access and ILLEGALMCMD the OCP command (1 write, 2 read); the access itself completes (reads 0, the write is dropped) with no bus error; TI: 12.3.4.3.7.4 ("interrupt generation is handled at interconnect level"), the sheet's field names only; check: on a board read 0x28000000 with only CS0 valid at 0x20000000/16 MB and read 0x05390044/0x05390048.
 * HW-VERIFY(gpmc): a wait-monitored access on an active WAIT pin with TIMEOUTENABLE 0 completes at once (the hardware would stall until the pin goes inactive); TI: 12.3.4.3.11.2 (stalls), 12.3.4.3.7.4 (time-out); check: on a board with WAIT0 held active read the CS with WAITREADMONITORING and the time-out off.
 * HW-VERIFY(gpmc): FIFOTHRESHOLDSTATUS and the FIFO event are set at FIFOPOINTER >= FIFOTHRESHOLD; TI: 12.3.4.3.11.4.3 and the IRQSTATUS field say "at least", the PREFETCH_STATUS field "greater than"; check: on a board prefetch 64 bytes with FIFOTHRESHOLD 64 and read GPMC_PREFETCH_STATUS bit 16.
 * HW-VERIFY(gpmc): the FIFO event is a level re-set while the condition holds (a W1C does not clear it then), in prefetch mode also after completion while bytes remain, in posting mode only while the engine runs; TERMINALCOUNTSTATUS is logged once at the active-to-inactive change; TI: Table 12-230 ("Level"), 12.3.4.3.11.4.3/5; check: on a board clear FIFOEVENTSTATUS with a full FIFO and read it back.
 * HW-VERIFY(gpmc): STARTENGINE with ENABLEENGINE 0 does not start; writes to GPMC_PREFETCH_CONFIG1/2 while STARTENGINE is set are ignored; with SYNCHROMODE the engine starts when the selected WAITnEDGEDETECTIONSTATUS is (or becomes) set; TI: 12.3.4.3.11.4.1 "can be configured only if STARTENGINE is deasserted", 12.3.4.3.11.4.2; check: on a board write PREFETCH_CONFIG2 while running and read it back.
 * HW-VERIFY(gpmc): GPMC_SYSCONFIG bit 1 (sheet: reserved R/W, "1 The module is reset") resets the module and reads 0; GPMC_SYSSTATUS RESETDONE reads 0 from power-on or the module reset until such a reset completes, then 1 (as ELM0); TI: sheet 127 gives RESETDONE reset 0; check: on a board read 0x05390014 after enabling LPSC 8, then after writing 0x05390010 = 2.
 * HW-VERIFY(gpmc): GPMC_CONFIG1_j resets to 0 for every chip-select; TI: the sheet's reset 0h, its DEVICESIZE text "01 for CS1-7" and boot-pin samples for CS0; check: on a board read 0x05390090.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bitops.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-gpmc.h"
#include "migration/vmstate.h"

#define GPMC_REVISION           0x000
#define GPMC_SYSCONFIG          0x010
#define GPMC_SYSSTATUS          0x014
#define GPMC_IRQSTATUS          0x018
#define GPMC_IRQENABLE          0x01c
#define GPMC_TIMEOUT_CONTROL    0x040
#define GPMC_ERR_ADDRESS        0x044
#define GPMC_ERR_TYPE           0x048
#define GPMC_CONFIG             0x050
#define GPMC_STATUS             0x054
#define GPMC_CS_BASE            0x060   /* + 30h j: CONFIG1..7, NAND_* */
#define GPMC_CS_STRIDE          0x030
#define GPMC_CS_NAND_COMMAND    0x01c
#define GPMC_CS_NAND_ADDRESS    0x020
#define GPMC_CS_NAND_DATA       0x024
#define GPMC_PREFETCH_CONFIG1   0x1e0
#define GPMC_PREFETCH_CONFIG2   0x1e4
#define GPMC_PREFETCH_CONTROL   0x1ec
#define GPMC_PREFETCH_STATUS    0x1f0
#define GPMC_ECC_CONFIG         0x1f4
#define GPMC_ECC_CONTROL        0x1f8
#define GPMC_ECC_SIZE_CONFIG    0x1fc
#define GPMC_ECC_RESULT         0x200   /* + 4h j, j = 0-8 */
#define GPMC_BCH_RESULT_LO      0x240   /* RESULT_0..3_j: + 10h j + 4h k */
#define GPMC_BCH_SWDATA         0x2d0
#define GPMC_BCH_RESULT_HI      0x300   /* RESULT_4..6_j */

#define GPMC_REVISION_VAL       0x60
#define GPMC_SYSCONFIG_MASK     0x19
#define GPMC_SYSCONFIG_RESET_BIT 0x2
#define GPMC_IRQ_MASK           0xf03
#define GPMC_IRQ_FIFOEVENT      0x1
#define GPMC_IRQ_TERMINALCOUNT  0x2
#define GPMC_IRQ_WAIT(n)        (0x100u << (n))
#define GPMC_TIMEOUT_RESET      0x1ff0
#define GPMC_TIMEOUT_MASK       0x1ff1
#define GPMC_TIMEOUT_ENABLE     0x1
#define GPMC_ERR_VALID          0x1
#define GPMC_ERR_TIMEOUT        0x4
#define GPMC_ERR_NOTSUPPADD     0x10
#define GPMC_ERR_MCMD_SHIFT     8
#define GPMC_MCMD_WR            1
#define GPMC_MCMD_RD            2
#define GPMC_CONFIG_RESET       0xa00
#define GPMC_CONFIG_MASK        0xf13
#define GPMC_CONFIG_WP          0x10
#define GPMC_STATUS_EMPTYWB     0x1
#define GPMC_PF1_RESET          0x4000
#define GPMC_PF1_MASK           0x7f8f7fbd  /* bit 1 reads 0 */
#define GPMC_PF1_ACCESSMODE     0x1         /* 1 = write posting */
#define GPMC_PF1_DMAMODE        0x4
#define GPMC_PF1_SYNCHROMODE    0x8
#define GPMC_PF1_ENABLEENGINE   0x80
#define GPMC_PF2_MASK           0x3fff
#define GPMC_PFSTAT_THRESHOLD   0x10000
#define GPMC_ECC_CONFIG_RESET   0x1030
#define GPMC_ECC_CONFIG_MASK    0x13fff
#define GPMC_ECC_ENABLE         0x1
#define GPMC_ECC_16B            0x80
#define GPMC_ECC_BCH            0x10000
#define GPMC_ECC_CLEAR          0x100
#define GPMC_ECC_POINTER        0xf
#define GPMC_ECC_SIZE_RESET     0xfffff000
#define GPMC_ECC_SIZE_MASK      0xfffff1ff

/* GPMC_CONFIG1_j fields used by the model */
#define CS1_WAITREADMON         (1u << 22)
#define CS1_WAITWRITEMON        (1u << 21)
#define CS7_CSVALID             0x40

static const uint32_t cs_mask[TI_K3_GPMC_CS_REGS] = {
    0xffef3f13, 0x001f1f8f, 0x771f1fff, 0x1f8fffff, 0x0f1f1f1f,
    0x9f0f0fcf, 0x00000f7f,
};
static const uint32_t cs_reset[TI_K3_GPMC_CS_REGS] = {
    0x00000000, 0x00101001, 0x22060514, 0x10057016, 0x010f1111,
    0x8f070000, 0x00000f00,         /* CONFIG7: F40h for CS0 */
};

/* ---- BCH generators over GF(2^13), x^13 + x^4 + x^3 + x + 1 ---- */

#define GF_M        13
#define GF_N        ((1 << GF_M) - 1)
#define GF_POLY     0x201b
#define BCH_TMAX    16
#define BCH_BITS    (GF_M * BCH_TMAX)

static uint16_t gf_exp[GF_N];
static uint16_t gf_log[GF_N + 1];
/* g(x) - x^(13 t) as a bit vector, for t = 4, 8, 16 */
static uint32_t bch_gen[3][TI_K3_GPMC_BCH_WORDS];

static uint16_t gf_mul(uint16_t a, uint16_t b)
{
    return (a && b) ? gf_exp[(gf_log[a] + gf_log[b]) % GF_N] : 0;
}

/* g(x) = product of (x - alpha^r) over the cyclotomic cosets of 1..2t-1 */
static void bch_gen_init(void)
{
    static const int tsel[3] = { 4, 8, 16 };
    uint32_t x = 1;

    if (gf_exp[1]) {
        return;
    }
    for (int i = 0; i < GF_N; i++) {
        gf_exp[i] = x;
        gf_log[x] = i;
        x <<= 1;
        if (x >> GF_M) {
            x ^= GF_POLY;
        }
    }
    for (int k = 0; k < 3; k++) {
        g_autofree bool *seen = g_new0(bool, GF_N);
        uint16_t g[BCH_BITS + 1] = { 1 };
        int deg = 0;

        for (int i = 1; i < 2 * tsel[k]; i += 2) {
            for (int r = i; !seen[r]; r = (r * 2) % GF_N) {
                uint16_t a = gf_exp[r];

                seen[r] = true;
                /* g *= (x + a) */
                assert(deg < BCH_BITS);
                g[deg + 1] = g[deg];
                for (int j = deg; j > 0; j--) {
                    g[j] = g[j - 1] ^ gf_mul(a, g[j]);
                }
                g[0] = gf_mul(a, g[0]);
                deg++;
            }
        }
        assert(deg == GF_M * tsel[k]);
        for (int j = 0; j < deg; j++) {
            assert(g[j] <= 1);
            if (g[j]) {
                bch_gen[k][j / 32] |= 1u << (j % 32);
            }
        }
    }
}

/* ---- interrupt, pins ---- */

static void gpmc_update_irq(TIK3GpmcState *s)
{
    qemu_set_irq(s->irq, !!(s->irqstatus & s->irqenable & GPMC_IRQ_MASK));
}

static unsigned cs_unit(TIK3GpmcState *s, int cs)
{
    unsigned devsize = extract32(s->cs[cs][0], 12, 2);

    return devsize >= 2 ? 4 : 1u << devsize;
}

static bool wait_active(TIK3GpmcState *s, int pin)
{
    bool level = extract32(s->wait_level, pin, 1);
    bool high = extract32(s->config, 8 + pin, 1);   /* active high */

    return level == high;
}

/* ---- Hamming ---- */

static unsigned ecc_size_units(TIK3GpmcState *s, int result)
{
    bool sel1 = extract32(s->ecc_size_config, result, 1);
    unsigned n = extract32(s->ecc_size_config, sel1 ? 22 : 12, 8);
    unsigned bytes = (n + 1) * 2;

    return (s->ecc_config & GPMC_ECC_16B) ? bytes / 2 : bytes;
}

static int par32(uint32_t v)
{
    return ctpop32(v) & 1;
}

static void ham_unit(TIK3GpmcState *s, uint32_t v)
{
    static const uint32_t col8[3] = { 0xaa, 0xcc, 0xf0 };
    static const uint32_t col16[4] = { 0xaaaa, 0xcccc, 0xf0f0, 0xff00 };
    bool w16 = s->ecc_config & GPMC_ECC_16B;
    const uint32_t *col = w16 ? col16 : col8;
    int ncol = w16 ? 4 : 3;
    uint32_t full = w16 ? 0xffff : 0xff;
    unsigned ptr = s->ecc_control & GPMC_ECC_POINTER;
    unsigned units, used;
    int par, row;

    if (ptr < 1 || ptr > TI_K3_GPMC_HAM_RESULTS) {
        return;
    }
    v &= full;
    par = par32(v);
    for (int k = 0; k < ncol; k++) {
        s->ham_acc ^= (uint32_t)par32(v & col[k]) << (16 + k);
        s->ham_acc ^= (uint32_t)par32(v & ~col[k] & full) << k;
    }
    for (int r = 0; par && ncol + r < 12; r++) {
        row = ncol + r + (((s->ham_count >> r) & 1) ? 16 : 0);
        s->ham_acc ^= 1u << row;
    }
    s->ham_count++;
    units = ecc_size_units(s, ptr - 1);
    if (s->ham_count < units) {
        return;
    }
    /* the result: row parities the size cannot reach read 0 */
    used = units > 1 ? 32 - clz32(units - 1) : 0;    /* row address bits */
    for (int r = used; ncol + r < 12; r++) {
        s->ham_acc &= ~((1u << (ncol + r)) | (1u << (16 + ncol + r)));
    }
    s->ecc_result[ptr - 1] = s->ham_acc;
    s->ham_acc = 0;
    s->ham_count = 0;
    ptr++;
    if (ptr > TI_K3_GPMC_HAM_RESULTS) {
        s->ecc_config &= ~GPMC_ECC_ENABLE;      /* frozen at 10 */
    }
    s->ecc_control = (s->ecc_control & ~GPMC_ECC_POINTER) | ptr;
}

/* ---- BCH ---- */

static int bch_t_index(TIK3GpmcState *s)
{
    unsigned sel = extract32(s->ecc_config, 12, 2);

    return sel >= 2 ? 2 : sel;
}

/*
 * Section @idx of the wrapping mode (12.3.4.3.11.3.2.2.3): its length in
 * nibbles and the sector buffer it feeds (-1: processing off). False past
 * the last section.
 */
static bool bch_section(TIK3GpmcState *s, unsigned idx, unsigned *len,
                        int *buf)
{
    unsigned mode = extract32(s->ecc_config, 8, 4);
    unsigned ns = extract32(s->ecc_config, 4, 3) + 1;
    unsigned size0 = extract32(s->ecc_size_config, 12, 8);
    unsigned size1 = extract32(s->ecc_size_config, 22, 8);
    struct { unsigned len; int buf; } sec[TI_K3_GPMC_BCH_SECTIONS];
    unsigned n = 0;

    if (mode == 0) {
        sec[n].len = size0;
        sec[n++].buf = 0;
        sec[n].len = size1;
        sec[n++].buf = -1;
    } else {
        for (unsigned i = 0; i < ns; i++) {
            sec[n].len = 1024;
            sec[n++].buf = i;
        }
    }
#define SEC(l, b) do { sec[n].len = (l); sec[n].buf = (b); n++; } while (0)
    switch (mode) {
    case 1:
        for (unsigned i = 0; i < ns; i++) {
            SEC(size0, i);
            SEC(size1, -1);
        }
        break;
    case 2:
        for (unsigned i = 0; i < ns; i++) {
            SEC(size0, -1);
            SEC(size1, i);
        }
        break;
    case 3:
    case 4:
        SEC(size0, mode == 3 ? 0 : -1);
        for (unsigned i = 0; i < ns; i++) {
            SEC(size1, i);
        }
        break;
    case 5:
    case 6:
        for (unsigned i = 0; i < ns; i++) {
            SEC(size0, i);
        }
        for (unsigned i = 0; i < ns; i++) {
            SEC(size1, mode == 5 ? (int)i : -1);
        }
        break;
    case 7:
        SEC(size0, 0);
        for (unsigned i = 0; i < ns; i++) {
            SEC(size1, -1);
        }
        break;
    case 8:
    case 9:
        SEC(size0, mode == 8 ? 0 : -1);
        for (unsigned i = 0; i < ns; i++) {
            SEC(1, -1);
            SEC(size1, i);
        }
        break;
    case 10:
        for (unsigned i = 0; i < ns; i++) {
            SEC(size0, i);
            SEC(1, -1);
            SEC(size1, -1);
        }
        break;
    case 11:
        for (unsigned i = 0; i < ns; i++) {
            SEC(size0, i);
        }
        for (unsigned i = 0; i < ns; i++) {
            SEC(1, -1);
            SEC(size1, i);
        }
        break;
    default:
        break;                          /* 0, and 12-15: no spare */
    }
#undef SEC
    assert(n <= TI_K3_GPMC_BCH_SECTIONS);
    if (idx >= n) {
        return false;
    }
    *len = sec[idx].len;
    *buf = sec[idx].buf;
    return true;
}

/* one message bit into sector buffer @buf's divider (LFSR, MSB first) */
static void bch_bit(TIK3GpmcState *s, int buf, int bit)
{
    int k = bch_t_index(s);
    int nb = GF_M * (4 << k);
    uint32_t *r = s->bch[buf];
    int fb = bit ^ extract32(r[(nb - 1) / 32], (nb - 1) % 32, 1);

    for (int w = TI_K3_GPMC_BCH_WORDS - 1; w > 0; w--) {
        r[w] = (r[w] << 1) | (r[w - 1] >> 31);
    }
    r[0] <<= 1;
    for (int w = 0; w < TI_K3_GPMC_BCH_WORDS; w++) {
        int lo = w * 32;

        if (lo >= nb) {
            r[w] = 0;
        } else if (nb - lo < 32) {
            r[w] &= (1u << (nb - lo)) - 1;
        }
        if (fb) {
            r[w] ^= bch_gen[k][w];
        }
    }
}

static void bch_nibble(TIK3GpmcState *s, unsigned nib)
{
    unsigned len = 0;
    int buf = -1;

    while (!s->bch_done) {
        if (!bch_section(s, s->bch_section, &len, &buf)) {
            s->bch_done = true;
            return;
        }
        if (s->bch_nibbles < len) {
            break;
        }
        s->bch_section++;
        s->bch_nibbles = 0;
    }
    if (s->bch_done) {
        return;
    }
    if (buf >= 0) {
        for (int b = 3; b >= 0; b--) {
            bch_bit(s, buf, (nib >> b) & 1);
        }
    }
    if (++s->bch_nibbles == len) {
        s->bch_section++;
        s->bch_nibbles = 0;
        if (!bch_section(s, s->bch_section, &len, &buf)) {
            s->bch_done = true;
        }
    }
}

static void bch_restart(TIK3GpmcState *s)
{
    s->bch_section = 0;
    s->bch_nibbles = 0;
    s->bch_done = false;
}

static void ecc_clear(TIK3GpmcState *s)
{
    s->ham_acc = 0;
    s->ham_count = 0;
    memset(s->ecc_result, 0, sizeof(s->ecc_result));
    memset(s->bch, 0, sizeof(s->bch));
    bch_restart(s);
}

/* the bytes of one device cycle (@n bytes, little-endian in @v) */
static void ecc_feed(TIK3GpmcState *s, uint32_t v, unsigned n)
{
    if (!(s->ecc_config & GPMC_ECC_ENABLE)) {
        return;
    }
    if (s->ecc_config & GPMC_ECC_BCH) {
        for (unsigned i = 0; i < n; i++) {
            uint8_t b = v >> (8 * i);

            bch_nibble(s, b >> 4);
            bch_nibble(s, b & 0xf);
        }
    } else if (s->ecc_config & GPMC_ECC_16B) {
        for (unsigned i = 0; i < MAX(n / 2, 1u); i++) {
            ham_unit(s, (v >> (16 * i)) & 0xffff);
        }
    } else {
        for (unsigned i = 0; i < n; i++) {
            ham_unit(s, (v >> (8 * i)) & 0xff);
        }
    }
}

/*
 * Device cycles on chip-select @cs for an access of @size bytes: split
 * to the device width, each through the ECC calculator when @cs is
 * ECCCS. No device is attached: reads return 0.
 */
static uint32_t gpmc_cycles(TIK3GpmcState *s, int cs, uint32_t val,
                            unsigned size)
{
    unsigned unit = cs_unit(s, cs);
    bool ecc = extract32(s->ecc_config, 1, 3) == (unsigned)cs;

    for (unsigned done = 0; done < size; done += unit) {
        uint32_t v = unit >= 4 ? val >> (8 * done) :
                     (val >> (8 * done)) & ((1u << (8 * unit)) - 1);

        if (ecc) {
            ecc_feed(s, v, unit);
        }
        if (unit >= size) {
            break;
        }
    }
    return 0;
}

/* ---- errors ---- */

static void gpmc_error(TIK3GpmcState *s, uint32_t type, hwaddr addr,
                       bool write)
{
    if (s->err_type & GPMC_ERR_VALID) {
        return;                         /* only the first is kept */
    }
    s->err_address = addr & 0x7fffffff;
    s->err_type = type | GPMC_ERR_VALID |
                  ((write ? GPMC_MCMD_WR : GPMC_MCMD_RD) <<
                   GPMC_ERR_MCMD_SHIFT);
}

/* a host cycle on @cs: false (and the time-out logged) if it cannot run */
static bool gpmc_wait_ok(TIK3GpmcState *s, int cs, hwaddr addr, bool write)
{
    uint32_t c1 = s->cs[cs][0];
    int pin = extract32(c1, 16, 2);

    if (!(c1 & (write ? CS1_WAITWRITEMON : CS1_WAITREADMON)) ||
        !wait_active(s, pin)) {
        return true;
    }
    if (s->timeout_control & GPMC_TIMEOUT_ENABLE) {
        gpmc_error(s, GPMC_ERR_TIMEOUT, addr, write);
        qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: CS%d %s at 0x%" HWADDR_PRIx
                      " timed out on WAIT%d\n", cs, write ? "write" : "read",
                      addr, pin);
        return false;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: CS%d %s at 0x%" HWADDR_PRIx
                  " with WAIT%d active and no time-out: would stall\n", cs,
                  write ? "write" : "read", addr, pin);
    return true;
}

/* ---- prefetch / write-posting engine ---- */

static bool engine_running(TIK3GpmcState *s)
{
    return (s->prefetch_control & 1) && !s->engine_waiting;
}

static bool engine_posting(TIK3GpmcState *s)
{
    return s->prefetch_config1 & GPMC_PF1_ACCESSMODE;
}

static uint32_t fifo_pointer(TIK3GpmcState *s)
{
    return engine_posting(s) ? TI_K3_GPMC_FIFO - s->fifo_count :
                               s->fifo_count;
}

static bool fifo_threshold(TIK3GpmcState *s)
{
    return fifo_pointer(s) >= extract32(s->prefetch_config1, 8, 7);
}

static void engine_events(TIK3GpmcState *s)
{
    bool live = engine_posting(s) ? engine_running(s) :
                (engine_running(s) || s->fifo_count);

    if ((s->prefetch_config1 & GPMC_PF1_ENABLEENGINE) &&
        !(s->prefetch_config1 & GPMC_PF1_DMAMODE) && live &&
        fifo_threshold(s)) {
        s->irqstatus |= GPMC_IRQ_FIFOEVENT;
    }
}

static void engine_run(TIK3GpmcState *s)
{
    int cs = extract32(s->prefetch_config1, 24, 3);
    unsigned unit = MIN(cs_unit(s, cs), 2u);

    if (engine_running(s)) {
        while (s->count_value) {
            unsigned n = MIN(unit, s->count_value);
            uint32_t v = 0;

            if (engine_posting(s)) {
                if (s->fifo_count < n) {
                    break;
                }
                for (unsigned i = 0; i < n; i++) {
                    v |= (uint32_t)s->fifo[i] << (8 * i);
                }
                s->fifo_count -= n;
                memmove(s->fifo, s->fifo + n, s->fifo_count);
                gpmc_cycles(s, cs, v, n);
            } else {
                if (s->fifo_count + n > TI_K3_GPMC_FIFO) {
                    break;
                }
                v = gpmc_cycles(s, cs, 0, n);
                for (unsigned i = 0; i < n; i++) {
                    s->fifo[s->fifo_count++] = v >> (8 * i);
                }
            }
            s->count_value -= n;
        }
        if (!s->count_value) {
            s->prefetch_control = 0;    /* active to inactive */
            s->irqstatus |= GPMC_IRQ_TERMINALCOUNT;
        }
    }
    engine_events(s);
}

static void engine_start(TIK3GpmcState *s)
{
    int pin = extract32(s->prefetch_config1, 4, 2);

    if (!(s->prefetch_config1 & GPMC_PF1_ENABLEENGINE)) {
        qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: STARTENGINE with "
                      "ENABLEENGINE 0 ignored\n");
        return;
    }
    s->fifo_count = 0;
    s->count_value = s->prefetch_config2 & GPMC_PF2_MASK;
    s->prefetch_control = 1;
    s->engine_waiting = !engine_posting(s) &&
                        (s->prefetch_config1 & GPMC_PF1_SYNCHROMODE) &&
                        !(s->irqstatus & GPMC_IRQ_WAIT(pin));
    engine_run(s);
}

/* host access to the engine's FIFO through its chip-select */
static uint32_t fifo_read(TIK3GpmcState *s, unsigned size)
{
    uint32_t v = 0;

    for (unsigned i = 0; i < size; i++) {
        if (s->fifo_count) {
            s->fifo_last = s->fifo[0];
            s->fifo_count--;
            memmove(s->fifo, s->fifo + 1, s->fifo_count);
        }
        v |= s->fifo_last << (8 * i);
    }
    engine_run(s);
    return v;
}

static void fifo_write(TIK3GpmcState *s, uint32_t v, unsigned size)
{
    for (unsigned i = 0; i < size; i++) {
        uint8_t b = v >> (8 * i);

        if (s->fifo_count < TI_K3_GPMC_FIFO) {
            s->fifo[s->fifo_count++] = b;
        } else {
            s->fifo[TI_K3_GPMC_FIFO - 1] = b;   /* full: last overwritten */
        }
    }
    engine_run(s);
}

/* ---- reset ---- */

static void gpmc_reset_regs(TIK3GpmcState *s)
{
    s->sysconfig = 0;
    s->sysstatus = 0;
    s->irqstatus = 0;
    s->irqenable = 0;
    s->timeout_control = GPMC_TIMEOUT_RESET;
    s->err_address = 0;
    s->err_type = 0;
    s->config = GPMC_CONFIG_RESET;
    for (int j = 0; j < TI_K3_GPMC_CS; j++) {
        memcpy(s->cs[j], cs_reset, sizeof(cs_reset));
    }
    s->cs[0][6] |= CS7_CSVALID;
    s->prefetch_config1 = GPMC_PF1_RESET;
    s->prefetch_config2 = 0;
    s->prefetch_control = 0;
    s->ecc_config = GPMC_ECC_CONFIG_RESET;
    s->ecc_control = 0;
    s->ecc_size_config = GPMC_ECC_SIZE_RESET;
    ecc_clear(s);
    memset(s->fifo, 0, sizeof(s->fifo));
    s->fifo_count = 0;
    s->fifo_last = 0;
    s->count_value = 0;
    s->engine_waiting = false;
    qemu_set_irq(s->wp, 0);
}

/* ---- the data window ---- */

/* chip-select of SoC address @a: -1 none, -2 overlapping */
static int gpmc_decode(TIK3GpmcState *s, hwaddr a)
{
    unsigned hi = extract64(a, 24, 6);
    int found = -1;

    for (int j = 0; j < TI_K3_GPMC_CS; j++) {
        uint32_t c7 = s->cs[j][6];
        unsigned m = 0x30 | extract32(c7, 8, 4);

        if (!(c7 & CS7_CSVALID) || (hi & m) != (extract32(c7, 0, 6) & m)) {
            continue;
        }
        if (found >= 0) {
            return -2;
        }
        found = j;
    }
    return found;
}

static int data_target(TIK3GpmcState *s, hwaddr a, bool write)
{
    int cs = gpmc_decode(s, a);

    if (cs < 0) {
        gpmc_error(s, GPMC_ERR_NOTSUPPADD, a, write);
        qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: GPMC0_DATA %s at 0x%"
                      HWADDR_PRIx " %s: not issued (ERRORNOTSUPPADD)\n",
                      write ? "write" : "read", a,
                      cs == -2 ? "decodes to two chip-selects" :
                      "is in no valid chip-select");
    }
    return cs;
}

static bool engine_owns(TIK3GpmcState *s, int cs)
{
    return (s->prefetch_config1 & GPMC_PF1_ENABLEENGINE) &&
           extract32(s->prefetch_config1, 24, 3) == (unsigned)cs;
}

static uint64_t gpmc_data_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3GpmcState *s = opaque;
    hwaddr a = s->data_base + addr;
    int cs = data_target(s, a, false);
    uint32_t v = 0;

    if (cs < 0) {
        /* logged */
    } else if (engine_owns(s, cs)) {
        if (engine_posting(s)) {
            qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: read of the posting "
                          "FIFO at 0x%" HWADDR_PRIx "\n", a);
        } else {
            v = fifo_read(s, size);
        }
    } else if (gpmc_wait_ok(s, cs, a, false)) {
        v = gpmc_cycles(s, cs, 0, size);
    }
    gpmc_update_irq(s);
    return v;
}

static void gpmc_data_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    TIK3GpmcState *s = opaque;
    hwaddr a = s->data_base + addr;
    int cs = data_target(s, a, true);

    if (cs < 0) {
        /* logged */
    } else if (engine_owns(s, cs)) {
        if (engine_posting(s)) {
            fifo_write(s, val, size);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: write to the prefetch "
                          "FIFO at 0x%" HWADDR_PRIx " dropped\n", a);
        }
    } else if (gpmc_wait_ok(s, cs, a, true)) {
        gpmc_cycles(s, cs, val, size);
    }
    gpmc_update_irq(s);
}

static const MemoryRegionOps gpmc_data_ops = {
    .read = gpmc_data_read,
    .write = gpmc_data_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* ---- the register file ---- */

/* chip-select register: @j, @k (0-6 CONFIG1-7, 7-9 NAND_*) */
static bool cs_decode(hwaddr off, int *j, int *k)
{
    if (off < GPMC_CS_BASE ||
        off >= GPMC_CS_BASE + TI_K3_GPMC_CS * GPMC_CS_STRIDE) {
        return false;
    }
    *j = (off - GPMC_CS_BASE) / GPMC_CS_STRIDE;
    *k = ((off - GPMC_CS_BASE) % GPMC_CS_STRIDE) / 4;
    return *k <= 9;
}

/* GPMC_BCH_RESULT_k_j: buffer @j, word @k */
static bool bch_decode(hwaddr off, int *j, int *k)
{
    if (off >= GPMC_BCH_RESULT_LO && off < GPMC_BCH_RESULT_LO + 0x80) {
        *j = (off - GPMC_BCH_RESULT_LO) / 0x10;
        *k = ((off - GPMC_BCH_RESULT_LO) % 0x10) / 4;
        return true;
    }
    if (off >= GPMC_BCH_RESULT_HI && off < GPMC_BCH_RESULT_HI + 0x80) {
        *j = (off - GPMC_BCH_RESULT_HI) / 0x10;
        *k = 4 + ((off - GPMC_BCH_RESULT_HI) % 0x10) / 4;
        return *k < TI_K3_GPMC_BCH_WORDS;
    }
    return false;
}

static uint32_t gpmc_read32(TIK3GpmcState *s, hwaddr off, bool *ok)
{
    int j, k;

    *ok = true;
    switch (off) {
    case GPMC_REVISION:
        return GPMC_REVISION_VAL;
    case GPMC_SYSCONFIG:
        return s->sysconfig;
    case GPMC_SYSSTATUS:
        return s->sysstatus;
    case GPMC_IRQSTATUS:
        return s->irqstatus;
    case GPMC_IRQENABLE:
        return s->irqenable;
    case GPMC_TIMEOUT_CONTROL:
        return s->timeout_control;
    case GPMC_ERR_ADDRESS:
        return s->err_address;
    case GPMC_ERR_TYPE:
        return s->err_type;
    case GPMC_CONFIG:
        return s->config;
    case GPMC_STATUS:
        return GPMC_STATUS_EMPTYWB | (s->wait_level << 8);
    case GPMC_PREFETCH_CONFIG1:
        return s->prefetch_config1;
    case GPMC_PREFETCH_CONFIG2:
        return s->prefetch_config2;
    case GPMC_PREFETCH_CONTROL:
        return s->prefetch_control;
    case GPMC_PREFETCH_STATUS:
        return (fifo_pointer(s) << 24) |
               (fifo_threshold(s) ? GPMC_PFSTAT_THRESHOLD : 0) |
               s->count_value;
    case GPMC_ECC_CONFIG:
        return s->ecc_config;
    case GPMC_ECC_CONTROL:
        return s->ecc_control;
    case GPMC_ECC_SIZE_CONFIG:
        return s->ecc_size_config;
    case GPMC_BCH_SWDATA:
        return 0;                       /* write-only */
    }
    if (off >= GPMC_ECC_RESULT &&
        off < GPMC_ECC_RESULT + 4 * TI_K3_GPMC_HAM_RESULTS) {
        return s->ecc_result[(off - GPMC_ECC_RESULT) / 4];
    }
    if (bch_decode(off, &j, &k)) {
        return k == 6 ? s->bch[j][k] & 0xffff : s->bch[j][k];
    }
    if (cs_decode(off, &j, &k) && k < TI_K3_GPMC_CS_REGS) {
        return s->cs[j][k];
    }
    *ok = false;
    return 0;
}

static void gpmc_write32(TIK3GpmcState *s, hwaddr off, uint32_t val,
                         uint32_t w1)
{
    bool was_enabled;
    int j, k;

    switch (off) {
    case GPMC_SYSCONFIG:
        if (val & GPMC_SYSCONFIG_RESET_BIT) {
            gpmc_reset_regs(s);
            s->sysstatus = 1;           /* RESETDONE */
        } else {
            s->sysconfig = val & GPMC_SYSCONFIG_MASK;
        }
        break;
    case GPMC_IRQSTATUS:
        s->irqstatus &= ~(w1 & GPMC_IRQ_MASK);
        engine_events(s);               /* the FIFO event is a level */
        break;
    case GPMC_IRQENABLE:
        s->irqenable = val & GPMC_IRQ_MASK;
        break;
    case GPMC_TIMEOUT_CONTROL:
        s->timeout_control = val & GPMC_TIMEOUT_MASK;
        break;
    case GPMC_ERR_TYPE:
        s->err_type &= ~(w1 & GPMC_ERR_VALID);
        break;
    case GPMC_CONFIG:
        s->config = val & GPMC_CONFIG_MASK;
        qemu_set_irq(s->wp, !!(s->config & GPMC_CONFIG_WP));
        break;
    case GPMC_PREFETCH_CONFIG1:
    case GPMC_PREFETCH_CONFIG2:
        if (s->prefetch_control & 1) {
            qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: prefetch configuration "
                          "written while STARTENGINE is set: ignored\n");
        } else if (off == GPMC_PREFETCH_CONFIG1) {
            s->prefetch_config1 = val & GPMC_PF1_MASK;
        } else {
            s->prefetch_config2 = val & GPMC_PF2_MASK;
        }
        break;
    case GPMC_PREFETCH_CONTROL:
        if (val & 1) {
            engine_start(s);
        } else {
            s->prefetch_control = 0;
            s->engine_waiting = false;
        }
        break;
    case GPMC_ECC_CONFIG:
        was_enabled = s->ecc_config & GPMC_ECC_ENABLE;
        s->ecc_config = val & GPMC_ECC_CONFIG_MASK;
        if (!was_enabled && (s->ecc_config & GPMC_ECC_ENABLE)) {
            bch_restart(s);             /* on the next access */
        }
        break;
    case GPMC_ECC_CONTROL:
        s->ecc_control = val & GPMC_ECC_POINTER;
        if (s->ecc_control < 1 ||
            s->ecc_control > TI_K3_GPMC_HAM_RESULTS) {
            s->ecc_config &= ~GPMC_ECC_ENABLE;
        }
        if (w1 & GPMC_ECC_CLEAR) {
            ecc_clear(s);
        }
        break;
    case GPMC_ECC_SIZE_CONFIG:
        s->ecc_size_config = val & GPMC_ECC_SIZE_MASK;
        break;
    case GPMC_BCH_SWDATA:
        if ((s->ecc_config & (GPMC_ECC_ENABLE | GPMC_ECC_BCH)) ==
            (GPMC_ECC_ENABLE | GPMC_ECC_BCH)) {
            ecc_feed(s, val & 0xffff,
                     (s->ecc_config & GPMC_ECC_16B) ? 2 : 1);
        }
        break;
    case GPMC_REVISION:
    case GPMC_SYSSTATUS:
    case GPMC_ERR_ADDRESS:
    case GPMC_STATUS:
    case GPMC_PREFETCH_STATUS:
        break;                          /* read-only */
    default:
        if (cs_decode(off, &j, &k) && k < TI_K3_GPMC_CS_REGS) {
            s->cs[j][k] = val & cs_mask[k];
        } else if (!(off >= GPMC_ECC_RESULT &&
                     off < GPMC_ECC_RESULT + 4 * TI_K3_GPMC_HAM_RESULTS) &&
                   !bch_decode(off, &j, &k)) {
            qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: write to unknown "
                          "offset 0x%03" HWADDR_PRIx "\n", off);
        }
        break;
    }
    gpmc_update_irq(s);
}

/* GPMC_NAND_COMMAND/ADDRESS/DATA_j: cycles on chip-select @j */
static bool nand_port(hwaddr addr, int *j, int *k)
{
    return cs_decode(addr & ~3ULL, j, k) && *k >= TI_K3_GPMC_CS_REGS;
}

static uint64_t gpmc_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3GpmcState *s = opaque;
    uint32_t v;
    bool ok;
    int j, k;

    if (nand_port(addr, &j, &k)) {
        if (k != GPMC_CS_NAND_DATA / 4) {
            return 0;                   /* command, address: write-only */
        }
        v = gpmc_wait_ok(s, j, s->cfg.addr + addr, false) ?
            gpmc_cycles(s, j, 0, size) : 0;
        gpmc_update_irq(s);
        return v;
    }
    v = gpmc_read32(s, addr & ~3ULL, &ok);
    if (!ok) {
        qemu_log_mask(LOG_GUEST_ERROR, "gpmc0: read from unknown "
                      "offset 0x%03" HWADDR_PRIx "\n", addr);
    }
    return extract32(v, (addr & 3) * 8, size * 8);
}

static void gpmc_write(void *opaque, hwaddr addr, uint64_t val,
                       unsigned size)
{
    TIK3GpmcState *s = opaque;
    hwaddr off = addr & ~3ULL;
    int sh = (addr & 3) * 8;
    uint32_t mask = (size == 4) ? 0xffffffffu : ((1u << (size * 8)) - 1) << sh;
    uint32_t w = ((uint32_t)val << sh) & mask;
    uint32_t old;
    bool ok;
    int j, k;

    if (nand_port(addr, &j, &k)) {
        if (gpmc_wait_ok(s, j, s->cfg.addr + addr, true)) {
            gpmc_cycles(s, j, val, size);
        }
        gpmc_update_irq(s);
        return;
    }
    old = gpmc_read32(s, off, &ok);
    /* sub-word writes merge; W1C bits of the other bytes write 0 */
    gpmc_write32(s, off, (old & ~mask) | w, w);
}

static const MemoryRegionOps gpmc_ops = {
    .read = gpmc_read,
    .write = gpmc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* WAIT0-3 pins */
static void gpmc_wait_in(void *opaque, int n, int level)
{
    TIK3GpmcState *s = opaque;
    bool old = extract32(s->wait_level, n, 1);
    bool high = extract32(s->config, 8 + n, 1);

    level = !!level;
    if (old == level) {
        return;
    }
    s->wait_level = deposit32(s->wait_level, n, 1, level);
    /* wait to no-wait: rising when active low, falling when active high */
    if (level != high) {
        s->irqstatus |= GPMC_IRQ_WAIT(n);
        if (s->engine_waiting &&
            extract32(s->prefetch_config1, 4, 2) == (unsigned)n) {
            s->engine_waiting = false;
            engine_run(s);
        }
    }
    gpmc_update_irq(s);
}

static void gpmc_reset_hold(Object *obj, ResetType type)
{
    TIK3GpmcState *s = TI_K3_GPMC(obj);

    gpmc_reset_regs(s);
    gpmc_update_irq(s);
}

static void gpmc_init(Object *obj)
{
    TIK3GpmcState *s = TI_K3_GPMC(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    bch_gen_init();
    memory_region_init_io(&s->cfg, obj, &gpmc_ops, s, "gpmc0",
                          TI_K3_GPMC_CFG_SIZE);
    memory_region_init_io(&s->data, obj, &gpmc_data_ops, s, "gpmc0-data",
                          TI_K3_GPMC_DATA_SIZE);
    sysbus_init_mmio(sbd, &s->cfg);
    sysbus_init_mmio(sbd, &s->data);
    sysbus_init_irq(sbd, &s->irq);
    qdev_init_gpio_in_named(DEVICE(obj), gpmc_wait_in, "wait",
                            TI_K3_GPMC_WAIT_PINS);
    qdev_init_gpio_out_named(DEVICE(obj), &s->wp, "wp", 1);
}

static const Property gpmc_properties[] = {
    DEFINE_PROP_UINT64("data-base", TIK3GpmcState, data_base, 0x20000000),
};

static const VMStateDescription vmstate_gpmc = {
    .name = TYPE_TI_K3_GPMC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(sysconfig, TIK3GpmcState),
        VMSTATE_UINT32(sysstatus, TIK3GpmcState),
        VMSTATE_UINT32(irqstatus, TIK3GpmcState),
        VMSTATE_UINT32(irqenable, TIK3GpmcState),
        VMSTATE_UINT32(timeout_control, TIK3GpmcState),
        VMSTATE_UINT32(err_address, TIK3GpmcState),
        VMSTATE_UINT32(err_type, TIK3GpmcState),
        VMSTATE_UINT32(config, TIK3GpmcState),
        VMSTATE_UINT32_2DARRAY(cs, TIK3GpmcState, TI_K3_GPMC_CS,
                               TI_K3_GPMC_CS_REGS),
        VMSTATE_UINT32(prefetch_config1, TIK3GpmcState),
        VMSTATE_UINT32(prefetch_config2, TIK3GpmcState),
        VMSTATE_UINT32(prefetch_control, TIK3GpmcState),
        VMSTATE_UINT32(ecc_config, TIK3GpmcState),
        VMSTATE_UINT32(ecc_control, TIK3GpmcState),
        VMSTATE_UINT32(ecc_size_config, TIK3GpmcState),
        VMSTATE_UINT32_ARRAY(ecc_result, TIK3GpmcState,
                             TI_K3_GPMC_HAM_RESULTS),
        VMSTATE_UINT32_2DARRAY(bch, TIK3GpmcState, TI_K3_GPMC_BCH_BUFS,
                               TI_K3_GPMC_BCH_WORDS),
        VMSTATE_UINT32(wait_level, TIK3GpmcState),
        VMSTATE_UINT32(ham_count, TIK3GpmcState),
        VMSTATE_UINT32(ham_acc, TIK3GpmcState),
        VMSTATE_UINT32(bch_section, TIK3GpmcState),
        VMSTATE_UINT32(bch_nibbles, TIK3GpmcState),
        VMSTATE_BOOL(bch_done, TIK3GpmcState),
        VMSTATE_UINT8_ARRAY(fifo, TIK3GpmcState, TI_K3_GPMC_FIFO),
        VMSTATE_UINT32(fifo_count, TIK3GpmcState),
        VMSTATE_UINT32(fifo_last, TIK3GpmcState),
        VMSTATE_UINT32(count_value, TIK3GpmcState),
        VMSTATE_BOOL(engine_waiting, TIK3GpmcState),
        VMSTATE_END_OF_LIST()
    },
};

static void gpmc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 General-Purpose Memory Controller";
    dc->vmsd = &vmstate_gpmc;
    device_class_set_props(dc, gpmc_properties);
    rc->phases.hold = gpmc_reset_hold;
}

static const TypeInfo gpmc_info = {
    .name = TYPE_TI_K3_GPMC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3GpmcState),
    .instance_init = gpmc_init,
    .class_init = gpmc_class_init,
};

static void gpmc_register_types(void)
{
    type_register_static(&gpmc_info);
}

type_init(gpmc_register_types)
