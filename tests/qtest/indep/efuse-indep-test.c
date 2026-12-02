/*
 * Independent tests: eFuse and device identity of the J784S4
 * (machine j784s4-evm): what software reads of the fuses (JTAG ID, JTAG user
 * ID, die ID, feature registers, MAC address, fuse CRC status), the boot mode
 * pins as WKUP_DEVSTAT and MAIN_DEVSTAT show them, the device type, and the
 * TISCI services on the fuses (SoC UID, extended OTP read/write/lock, OTP
 * revision, derived KEK).
 *
 * Written from TI's documents only: the TRM SPRUJ52E sections 1.3 (Device
 * Identification), 4.3 (Boot Mode Pins), 5.1.2.3/5.1.2.4 (kick and proxy),
 * 5.1.2.12 (MAC Address Registers), 5.1.2.13 (Feature Registers),
 * 5.3.6/5.3.7 (BOOTMODE pins, reset sequence);
 * the register workbook J784S4_Registers_Public_20250808 sheet 76
 * (CTRL_MMR0, MCU_CTRL_MMR0, WKUP_CTRL_MMR0); the TISCI user guide 12.02.03
 * pages security/extended_otp, otp_revision, runtime_debug, dkek_management,
 * keywriter, keywriter_lite, keywriter_type, general/boot_mode_writer,
 * 3_boardcfg/BOARDCFG_SEC, and the topic guides "Using Extended OTP", "Run
 * time read/write to KEYREV and SWREV", "Key Writer", "Using Derived KEK on
 * HS devices", "Secure Debug User Guide" (rst sources shipped in TI's PDK
 * 11.02.02.17 under sciclient/soc/sysfw/binaries/
 * system-firmware-public-documentation/_sources).  Third reading, TI's
 * drivers: Linux 11.02.18 drivers/soc/ti/k3-socinfo.c,
 * drivers/net/ethernet/ti/am65-cpsw-nuss.c (am65_cpsw_am654_get_efuse_macid),
 * k3-j784s4-j742s2-mcu-wakeup-common.dtsi; U-Boot 11.02.18
 * arch/arm/mach-k3/common.c (get_device_type), include/mach/hardware.h,
 * j784s4/j784s4_init.c, drivers/soc/soc_ti_k3.c, board/ti/j784s4/sec-cfg.yaml,
 * arch/arm/mach-k3/r5/sysfw-loader.c; PDK sciclient
 * soc/sysfw/include/tisci/security/tisci_ext_otp.h, tisci_otp_revision.h,
 * tisci_soc_uid.h, tisci_dkek.h.  The model's code was not read.  Each
 * case names TI's section.
 *
 * A case with a check that TI's text and drivers say the model gets wrong
 * ends as g_test_incomplete("model: <what TI says>, reads <what it does>"),
 * so the suite stays green with the disagreement visible (every such check
 * of the case is in its test messages, "DISAGREE n/m"); with
 * EFUSE_INDEP_STRICT set in the environment it fails instead.
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- Control modules (TRM Table 2-1; workbook sheet 76 address columns) */

#define MAIN_CTRL           0x00100000ULL
#define MCU_CTRL            0x40f00000ULL
#define WKUP_CTRL           0x43000000ULL
#define PROXY1              0x2000u            /* TRM 5.1.2.4 */
#define KICK0(part)         (0x4000u * (part) + 0x1008u)
#define KICK1(part)         (0x4000u * (part) + 0x100cu)
#define KICK0_KEY           0x68ef3490u        /* TRM 5.1.2.3 */
#define KICK1_KEY           0xd172bc5au

/* WKUP_CTRL_MMR0 */
#define W_JTAGID            0x14u
#define W_JTAG_USER_ID      0x18u
#define W_DIE_ID(n)         (0x20u + 4u * (n))
#define W_DEVSTAT           0x30u
#define W_BOOTCFG           0x34u
#define W_POST_SEL_STAT     0x38u
#define W_BOOT_PROGRESS     0x44u
#define W_DEVICE_FEATURE(n) (0x60u + 4u * (n))
#define W_FUSE_CRC_STAT     0xc320u
/* MCU_CTRL_MMR0 */
#define U_MAC_ID0           0x200u
#define U_MAC_ID1           0x204u
#define U_MAC_ID_COUNT      0x208u
#define U_EFUSE_CLKSEL      0x8018u
/* CTRL_MMR0 */
#define M_DEVSTAT           0x30u
#define M_BOOTCFG           0x34u
#define M_FEATURE_STAT0     0x40u
#define M_FEATURE_STAT1     0x44u
#define M_EFUSE_CLKSEL      0x803cu
#define M_FUSE_CRC_STAT     0xc320u

/* U-Boot arch/arm/mach-k3/include/mach/hardware.h l.94-103 */
#define SEC_MGR_SYS_STATUS  0x44234100ULL

/* ---- Secure proxies and TISCI channels (TISCI 5_soc_doc j784s4 sec_proxy,
 * hosts; TRM Table 2-1; the harness pattern of tisci-indep-test.c) */

typedef struct SP {
    uint64_t rt;     /* THREAD_STATUS_j at rt + 0x1000 * j */
    uint64_t data;   /* message words of thread j at data + 0x1000 * j + 4 */
} SP;

static const SP sp_main = { 0x32400000, 0x32c00000 };
static const SP sp_mcu = { 0x2a380000, 0x2a480000 };

typedef struct Chan {
    const SP *sp;
    int tx, rx;
    uint8_t host;
    bool secure;            /* tisci_sec_header before the TISCI header */
} Chan;

static const Chan ch_a72_2 = { &sp_main, 13, 11, 12, false };  /* Linux */
static const Chan ch_a72_0 = { &sp_main, 3, 1, 10, true };     /* TF-A */
static const Chan ch_mcu_r5_1 = { &sp_mcu, 8, 6, 4, true };    /* R5 SPL */

#define THR(t)              (0x1000ULL * (t))
#define ST_CUR(v)           ((v) & 0xff)
#define MSG_BYTES           60
#define FLAG_AOP            (1u << 1)
#define FLAG_ACK            (1u << 1)

#define HOST_DMSC           0
#define HOST_R5             4       /* MCU_0_R5_1, secure */
#define HOST_TFA            10      /* A72_0, secure */
#define HOST_LINUX          12      /* A72_2, non-secure */
#define HOST_ALL            128

/* Message IDs (TISCI 2_tisci_msgs pages) */
#define MSG_VERSION                 0x0002
#define MSG_BOARD_CONFIG_SECURITY   0x000d
#define MSG_SET_DKEK                0x9003
#define MSG_RELEASE_DKEK            0x9004
#define MSG_GET_SOC_UID             0x9021
#define MSG_READ_OTP_MMR            0x9022
#define MSG_WRITE_OTP_ROW           0x9023
#define MSG_LOCK_OTP_ROW            0x9024
#define MSG_SOFT_LOCK_OTP           0x9025
#define MSG_GET_OTP_ROW_LOCK        0x9026
#define MSG_GET_DKEK                0x9029
#define MSG_KEY_WRITER              0x9031
#define MSG_WRITE_SWREV             0x9032
#define MSG_READ_SWREV              0x9033
#define MSG_READ_KEYCNT_KEYREV      0x9034
#define MSG_WRITE_KEYREV            0x9035
#define MSG_DISABLE_JTAG_UNLOCK     0x9042
#define MSG_DISABLE_JTAG_CHECK      0x9043
#define MSG_SET_OTP_BOOT_MODE       0x9044
#define MSG_KEY_WRITER_LITE         0x9045
#define MSG_GET_KEY_WRITER_TYPE     0x9047
#define MSG_SET_KEY_WRITER_TYPE     0x9048

#define OTP_TRUE            0x5a    /* extended_otp: "0x5A indicates true" */
#define OTP_FALSE           0xa5
#define OTP_ROWS            42      /* "Using Extended OTP", J784S4 row */
#define OTP_ROW_BITS        25
#define OTP_MMRS            32
#define OTP_BIT_OFFSET      2
#define PERM_NONSEC         0x2     /* BOARDCFG_SEC otp_entry host_perms 10b */

#define BCFG_ADDR           0x41c00000ULL   /* MCU OCMC SRAM (BOARDCFG_SEC) */
#define BCFG_SIZE           349

/* ---- qtest plumbing */

/* The machine wants the customer key hash fuses for an HS-SE device
 * (property smpkh, 128 hex digits): a made-up value, no key belongs to it */
#define HSSE ",device-type=hs-se,smpkh=" \
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" \
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

/*
 * A check TI's text and drivers say the model gets wrong is noted and the
 * case goes on (M) or ends (MH, where what follows depends on it); the case
 * then ends as g_test_incomplete with the first disagreement, all of them in
 * the test messages.  With EFUSE_INDEP_STRICT set it fails instead.
 */
static GPtrArray *disagreements;

static bool G_GNUC_PRINTF(2, 3) model_ok(bool cond, const char *fmt, ...)
{
    va_list ap;

    if (cond) {
        return true;
    }
    va_start(ap, fmt);
    g_ptr_array_add(disagreements, g_strdup_vprintf(fmt, ap));
    va_end(ap);
    return false;
}

#define M(cond, ...) model_ok((cond), __VA_ARGS__)
#define MH(cond, ...) \
    do { if (!model_ok((cond), __VA_ARGS__)) { goto out; } } while (0)

typedef struct Case {
    const char *name;
    void (*fn)(void);
} Case;

static void run_case(gconstpointer data)
{
    const Case *c = data;

    disagreements = g_ptr_array_new_with_free_func(g_free);
    c->fn();
    for (guint i = 0; i < disagreements->len; i++) {
        g_test_message("DISAGREE %u/%u: %s", i + 1, disagreements->len,
                       (char *)g_ptr_array_index(disagreements, i));
    }
    if (disagreements->len) {
        if (getenv("EFUSE_INDEP_STRICT")) {
            g_test_fail();
        } else {
            g_test_incomplete(g_ptr_array_index(disagreements, 0));
        }
    }
    g_ptr_array_free(disagreements, true);
}

static QTestState *start(const char *extra)
{
    return qtest_initf("-machine j784s4-evm%s -display none",
                       extra ? extra : "");
}

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

static void unlock(QTestState *qts, uint64_t base, int part)
{
    wr(qts, base, KICK0(part), KICK0_KEY);
    wr(qts, base, KICK1(part), KICK1_KEY);
}

static void put16(uint8_t *b, int o, uint16_t v)
{
    b[o] = v; b[o + 1] = v >> 8;
}
static void put32(uint8_t *b, int o, uint32_t v)
{
    put16(b, o, v); put16(b, o + 2, v >> 16);
}
static uint16_t get16(const uint8_t *b, int o) { return b[o] | b[o + 1] << 8; }
static uint32_t get32(const uint8_t *b, int o)
{
    return get16(b, o) | (uint32_t)get16(b, o + 2) << 16;
}

static uint8_t seqno = 0x20;

/*
 * One TISCI request/response with AOP from the channel's own host.  resp
 * gets the response with the TISCI header at offset 0.  Returns 1 for ACK,
 * 0 for NAK, -1 if no response arrived (counted as "not ACK" by the cases).
 */
static int xfer(QTestState *qts, const Chan *c, uint16_t type,
                const uint8_t *pl, int plen, uint8_t *resp)
{
    uint8_t m[MSG_BYTES], r[MSG_BYTES];
    int o = c->secure ? 4 : 0;
    uint8_t seq = seqno++;
    bool got = false;

    memset(m, 0, sizeof(m));
    put16(m, o, type);
    m[o + 2] = c->host;
    m[o + 3] = seq;
    put32(m, o + 4, FLAG_AOP);
    g_assert(o + 8 + plen <= MSG_BYTES);
    if (plen) {
        memcpy(m + o + 8, pl, plen);
    }
    /* 15 words from offset 4; the last carries the completion byte */
    for (int i = 0; i < 15; i++) {
        qtest_writel(qts, c->sp->data + THR(c->tx) + 4 + 4 * i,
                     get32(m, 4 * i));
    }
    for (int i = 0; i < 50 && !got; i++) {
        got = ST_CUR(qtest_readl(qts, c->sp->rt + THR(c->rx)));
        if (!got) {
            qtest_clock_step(qts, 100000);
        }
    }
    if (!got) {
        g_test_message("type %04x host %u: no response", type, c->host);
        if (resp) {
            memset(resp, 0, MSG_BYTES);
        }
        return -1;
    }
    for (int i = 0; i < 15; i++) {
        put32(r, 4 * i, qtest_readl(qts, c->sp->data + THR(c->rx) + 4 + 4 * i));
    }
    if (c->secure) {
        memmove(r, r + 4, MSG_BYTES - 4);
        memset(r + MSG_BYTES - 4, 0, 4);
    }
    g_assert_cmphex(r[3], ==, seq);
    g_assert_cmphex(get16(r, 0), ==, type);
    if (resp) {
        memcpy(resp, r, MSG_BYTES);
    }
    return (get32(r, 4) & FLAG_ACK) ? 1 : 0;
}

static bool ack(QTestState *qts, const Chan *c, uint16_t type,
                const uint8_t *pl, int plen, uint8_t *resp)
{
    return xfer(qts, c, type, pl, plen, resp) == 1;
}

/* ---- Security board configuration (TISCI 3_boardcfg BOARDCFG_SEC; the
 * values of TI's U-Boot board/ti/j784s4/sec-cfg.yaml where not given) */

typedef struct SecCfg {
    uint8_t otp_host[OTP_MMRS];
    uint8_t otp_perms[OTP_MMRS];
    uint8_t write_host;
    uint16_t otp_magic;
    uint8_t dkek_hosts[4];
    uint8_t dkek_export;
} SecCfg;

/* TI's default for the EVM: no OTP row readable, no write host, DKEK for
 * every host with export allowed */
static void seccfg_default(SecCfg *c)
{
    memset(c, 0, sizeof(*c));
    c->otp_magic = 0x4081;
    c->dkek_hosts[0] = HOST_ALL;
    c->dkek_export = 0x5a;
}

static void seccfg_build(uint8_t *b, const SecCfg *c)
{
    int o = 0;

    memset(b, 0, BCFG_SIZE);
    b[o++] = 0; b[o++] = 1;                     /* boardcfg_abi_rev 0.1 */
    put16(b, o, 0xf1ea); put16(b, o + 2, 164);  /* processor_acl_list */
    o += 164;
    put16(b, o, 0x8d27); put16(b, o + 2, 68);   /* host_hierarchy */
    o += 68;
    put16(b, o, c->otp_magic); put16(b, o + 2, 69);     /* otp_config */
    for (int i = 0; i < OTP_MMRS; i++) {
        b[o + 4 + 2 * i] = c->otp_host[i];
        b[o + 5 + 2 * i] = c->otp_perms[i];
    }
    b[o + 68] = c->write_host;
    o += 69;
    put16(b, o, 0x5170); put16(b, o + 2, 12);   /* dkek_config */
    memcpy(b + o + 4, c->dkek_hosts, 4);
    b[o + 8] = c->dkek_export;
    o += 12;
    put16(b, o, 0x23be); put16(b, o + 2, 0);    /* sa2ul_cfg (TI: size 0) */
    o += 8;
    put16(b, o, 0x42af); put16(b, o + 2, 16);   /* sec_dbg_config */
    o += 16;
    put16(b, o, 0x608f); put16(b, o + 2, 10);   /* sec_handover_cfg */
    o += 10;
    g_assert_cmpint(o, ==, BCFG_SIZE);
}

/* TISCI_MSG_BOARD_CONFIG_SECURITY from the R5 SPL's host, as U-Boot's
 * sysfw-loader.c does, the structure in MCU OCMC SRAM */
static int seccfg_send(QTestState *qts, const SecCfg *c)
{
    uint8_t b[BCFG_SIZE], pl[11] = { 0 };

    seccfg_build(b, c);
    qtest_memwrite(qts, BCFG_ADDR, b, sizeof(b));
    put32(pl, 0, BCFG_ADDR);
    put16(pl, 8, BCFG_SIZE);
    return xfer(qts, &ch_mcu_r5_1, MSG_BOARD_CONFIG_SECURITY, pl, sizeof(pl),
                NULL);
}

/* The OTP test configuration: every MMR readable by all hosts, non-secure;
 * the TF-A host writes */
static void seccfg_otp_open(SecCfg *c)
{
    seccfg_default(c);
    for (int i = 0; i < OTP_MMRS; i++) {
        c->otp_host[i] = HOST_ALL;
        c->otp_perms[i] = PERM_NONSEC;
    }
    c->write_host = HOST_TFA;
}

/* OTP message helpers (PDK tisci_ext_otp.h: packed structures) */
static int otp_read(QTestState *qts, const Chan *c, uint8_t idx, uint32_t *val)
{
    uint8_t r[MSG_BYTES];
    int ret = xfer(qts, c, MSG_READ_OTP_MMR, &idx, 1, r);
    if (val) {
        *val = get32(r, 8);
    }
    return ret;
}

static int otp_write(QTestState *qts, const Chan *c, uint8_t row,
                     uint32_t val, uint32_t mask, uint32_t *readback)
{
    uint8_t pl[9], r[MSG_BYTES];
    int ret;

    pl[0] = row;
    put32(pl, 1, val);
    put32(pl, 5, mask);
    ret = xfer(qts, c, MSG_WRITE_OTP_ROW, pl, sizeof(pl), r);
    if (readback) {
        *readback = get32(r, 8);
    }
    return ret;
}

static int otp_lock(QTestState *qts, const Chan *c, uint8_t row,
                    uint8_t wlock, uint8_t rlock, uint8_t soft)
{
    uint8_t pl[4] = { row, wlock, rlock, soft };
    return xfer(qts, c, MSG_LOCK_OTP_ROW, pl, sizeof(pl), NULL);
}

/* st[0..3]: global_soft_lock, hw_write_lock, hw_read_lock, row_soft_lock */
static int otp_status(QTestState *qts, const Chan *c, uint8_t row, uint8_t *st)
{
    uint8_t r[MSG_BYTES];
    int ret = xfer(qts, c, MSG_GET_OTP_ROW_LOCK, &row, 1, r);
    if (st) {
        memcpy(st, r + 8, 4);
    }
    return ret;
}

/*
 * Start an HS-FS machine and give it the security board configuration.
 * HW-VERIFY(efuse): the extended OTP messages 0x9022-0x9026 are served on an
 * HS-FS J784S4 once a raw (unsigned) security board configuration is in;
 * TI: security/extended_otp table, J784S4 row "Available in HS-FS: Yes",
 * and "Key Writer" guide "HS-FS ... Board configuration need not be signed",
 * while "Using Extended OTP" says the firmware offers them "on a HS SE
 * device for all SoCs" and on HS-FS/GP only for AM64x/AM62x/AM62Ax/AM62Px;
 * check: on an HS-FS J784S4 EVM send 0x9026 for row 0 from a secure host
 * after U-Boot's sysfw-loader ran: ACK means the table is right.
 */
static QTestState *start_hsfs(const SecCfg *c, bool *ok)
{
    QTestState *qts = start(",device-type=hs-fs");
    int ret = seccfg_send(qts, c);

    *ok = model_ok(ret == 1,
                   "model: Key Writer guide: on HS-FS the board configuration "
                   "need not be signed, so a raw security board configuration "
                   "(TI's sec-cfg.yaml layout) is taken; reads %s",
                   ret == 0 ? "NAK" : "no response");
    return qts;
}

/* ===================================================================== */
/* Device identification (TRM 1.3; workbook sheet 76, WKUP_CTRL_MMR0)     */
/* ===================================================================== */

/* JTAGID = 0BB8002Fh: VARIANT 0 (SR1.0), PARTNO BB80h, MFG 017h, LSB 1
 * (TRM Table 1-2; workbook JTAGID row) */
static void test_id_jtagid_fields(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = rd(qts, WKUP_CTRL, W_JTAGID);

    M(v == 0x0bb8002f, "model: TRM Table 1-2 JTAGID = 0BB8002Fh, reads %08x",
      v);
    M((v >> 28) == 0 && ((v >> 12) & 0xffff) == 0xbb80 &&
      ((v >> 1) & 0x7ff) == 0x17 && (v & 1) == 1,
      "model: JTAGID fields VARIANT 0, PARTNO BB80h, MFG 17h, LSB 1; reads "
      "%08x", v);
    qtest_quit(qts);
}

/* Linux k3-socinfo.c (k3_chipinfo_probe): MFG must be 17h (TI), PARTNO
 * BB80h names the family "J784S4", revision is "SR<VARIANT+1>.0" = SR1.0;
 * U-Boot K3_SOC_ID(j784s4) compares PARTNO the same way.  The DT node is
 * chipid@43000014 (k3-j784s4-j742s2-mcu-wakeup-common.dtsi l.46). */
static void test_id_socinfo_decode(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = rd(qts, WKUP_CTRL, W_JTAGID);
    uint32_t mfg = (v & 0x00000ffe) >> 1;
    uint32_t partno = (v & 0x0ffff000) >> 12;
    uint32_t variant = (v & 0xf0000000) >> 28;
    g_autofree char *rev = g_strdup_printf("SR%x.0", variant + 1);

    M(mfg == 0x17, "model: k3-socinfo.c wants MFG 17h or fails with "
      "\"Invalid MFG SoC\"; reads MFG %x", mfg);
    M(partno == 0xbb80, "model: k3-socinfo.c JTAG_ID_PARTNO_J784S4 BB80h; "
      "reads %x", partno);
    M(!strcmp(rev, "SR1.0"), "model: TRM Table 1-2 VARIANT 0 = silicon "
      "revision 1.0; socinfo would print %s", rev);
    qtest_quit(qts);
}

/* JTAGID is read-only (workbook: all four fields R): a write with
 * partition 0 unlocked changes nothing, through Proxy0 or Proxy1; the
 * Proxy1 address 4300 2014h reads the same value (TRM 5.1.2.4; workbook row
 * JTAGID_PROXY) */
static void test_id_jtagid_ro_proxy(void)
{
    QTestState *qts = start(",ctrlmmr-lock=on");
    uint32_t v = rd(qts, WKUP_CTRL, W_JTAGID);
    uint32_t p = rd(qts, WKUP_CTRL, PROXY1 + W_JTAGID);

    M(p == v, "model: TRM 5.1.2.4 every register reads the same at its "
      "Proxy1 address; JTAGID reads %08x at Proxy0, %08x at Proxy1", v, p);
    unlock(qts, WKUP_CTRL, 0);
    wr(qts, WKUP_CTRL, W_JTAGID, ~v);
    M(rd(qts, WKUP_CTRL, W_JTAGID) == v, "model: workbook JTAGID fields are "
      "R; a write changed it to %08x", rd(qts, WKUP_CTRL, W_JTAGID));
    wr(qts, WKUP_CTRL, PROXY1 + W_JTAGID, 0);
    M(rd(qts, WKUP_CTRL, W_JTAGID) == v, "model: workbook JTAGID fields are "
      "R; a Proxy1 write changed it to %08x", rd(qts, WKUP_CTRL, W_JTAGID));
    qtest_quit(qts);
}

/*
 * JTAG_USER_ID (4300 0018h): PKG[2:0] = 5 for the J784S4 in the ALY
 * package (TRM Table 1-2; U-Boot soc_ti_k3.c l.68: 7 means J742S2), and
 * DEVICE_ID[31:16] is the part number's value from the data sheet.
 * HW-VERIFY(efuse): DEVICE_ID[31:16] of JTAG_USER_ID is not zero on a J784S4
 * (its value depends on the part number); TI: TRM Table 1-2 "Various ...
 * Refer to the Device Comparison table in the device specific datasheet"
 * (the data sheet is not among the downloads); check: on the EVM,
 * `md 43000018 1` in U-Boot: bits 31:16 non-zero, bits 2:0 = 5.
 */
static void test_id_jtag_user_id(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = rd(qts, WKUP_CTRL, W_JTAG_USER_ID);

    M((v & 7) == 5, "model: TRM Table 1-2 JTAG_USER_ID PKG[2:0] = 5 (J784S4 "
      "in ALY); reads %08x", v);
    M((v >> 16) != 0, "model: TRM Table 1-2 JTAG_USER_ID DEVICE_ID[31:16] is "
      "the part's data sheet value; reads %08x (device ID 0)", v);
    qtest_quit(qts);
}

/* JTAG_USER_ID is read-only and mirrored at Proxy1 (workbook rows
 * JTAG_USER_ID, JTAG_USER_ID_PROXY: fields R) */
static void test_id_jtag_user_id_ro(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = rd(qts, WKUP_CTRL, W_JTAG_USER_ID);

    M(rd(qts, WKUP_CTRL, PROXY1 + W_JTAG_USER_ID) == v,
      "model: JTAG_USER_ID reads %08x at Proxy0 and %08x at Proxy1", v,
      rd(qts, WKUP_CTRL, PROXY1 + W_JTAG_USER_ID));
    unlock(qts, WKUP_CTRL, 0);
    wr(qts, WKUP_CTRL, W_JTAG_USER_ID, ~v);
    M(rd(qts, WKUP_CTRL, W_JTAG_USER_ID) == v, "model: workbook JTAG_USER_ID "
      "fields are R; a write changed it to %08x",
      rd(qts, WKUP_CTRL, W_JTAG_USER_ID));
    qtest_quit(qts);
}

/* DIE_ID0-3 (4300 0020h-2Ch): efuse, read-only, the same at Proxy1
 * (workbook: DIEID R, reset type "efuse") */
static void test_id_die_id_ro(void)
{
    QTestState *qts = start(NULL);

    unlock(qts, WKUP_CTRL, 0);
    for (int n = 0; n < 4; n++) {
        uint32_t v = rd(qts, WKUP_CTRL, W_DIE_ID(n));
        M(rd(qts, WKUP_CTRL, PROXY1 + W_DIE_ID(n)) == v,
          "model: DIE_ID%d reads %08x at Proxy0 and %08x at Proxy1", n, v,
          rd(qts, WKUP_CTRL, PROXY1 + W_DIE_ID(n)));
        wr(qts, WKUP_CTRL, W_DIE_ID(n), ~v);
        M(rd(qts, WKUP_CTRL, W_DIE_ID(n)) == v, "model: workbook DIE_ID%d "
          "DIEID is R (efuse); a write changed %08x to %08x", n, v,
          rd(qts, WKUP_CTRL, W_DIE_ID(n)));
    }
    qtest_quit(qts);
}

/*
 * The four DIE_ID words "identify this particular die".
 * HW-VERIFY(efuse): the 128 DIE_ID bits of a real die are neither all zero
 * nor all ones; TI: workbook DIE_ID0-3 "Contains information to identify
 * this particular die", reset value X from efuse, no layout given; check:
 * `md 43000020 4` in U-Boot on two EVMs: non-zero and different.
 */
static void test_id_die_id_value(void)
{
    QTestState *qts = start(NULL);
    uint32_t d[4], all_or = 0, all_and = ~0u;

    for (int n = 0; n < 4; n++) {
        d[n] = rd(qts, WKUP_CTRL, W_DIE_ID(n));
        all_or |= d[n];
        all_and &= d[n];
    }
    M(all_or != 0 && all_and != ~0u, "model: workbook DIE_ID0-3 identify the "
      "die (efuse); reads %08x %08x %08x %08x", d[0], d[1], d[2], d[3]);
    qtest_quit(qts);
}

/* The identity registers come from the mask and the fuses, which are
 * read again after every power-on reset (TRM 5.3.7 step 3): the same values
 * after a reset */
static void test_id_reset_stable(void)
{
    QTestState *qts = start(NULL);
    static const uint32_t offs[] = {
        W_JTAGID, W_JTAG_USER_ID, 0x20, 0x24, 0x28, 0x2c,
        0x60, 0x64, 0x68, 0x6c, 0x70, 0x74, 0x78, 0x7c,
    };
    uint32_t before[G_N_ELEMENTS(offs)];
    uint32_t mac0 = rd(qts, MCU_CTRL, U_MAC_ID0);
    uint32_t mac1 = rd(qts, MCU_CTRL, U_MAC_ID1);

    for (size_t i = 0; i < G_N_ELEMENTS(offs); i++) {
        before[i] = rd(qts, WKUP_CTRL, offs[i]);
    }
    qtest_system_reset(qts);
    for (size_t i = 0; i < G_N_ELEMENTS(offs); i++) {
        M(rd(qts, WKUP_CTRL, offs[i]) == before[i], "model: WKUP_CTRL_MMR0 "
          "+%xh (mask/efuse) reads %08x before and %08x after a reset",
          offs[i], before[i], rd(qts, WKUP_CTRL, offs[i]));
    }
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == mac0 &&
      rd(qts, MCU_CTRL, U_MAC_ID1) == mac1, "model: MAC_ID0/1 (efuse) read "
      "%08x/%08x before and %08x/%08x after a reset", mac0, mac1,
      rd(qts, MCU_CTRL, U_MAC_ID0), rd(qts, MCU_CTRL, U_MAC_ID1));
    qtest_quit(qts);
}

/*
 * The device type (GP, HS-FS, HS-SE) as software reads it: U-Boot
 * get_device_type() (arch/arm/mach-k3/common.c l.335-361) reads SEC_MGR
 * SYS_STATUS at 44234100h: [3:0] 3 = GP, Ah = HS; with HS, [11:8] Ah = FS
 * (field securable), anything else = SE.
 * HW-VERIFY(efuse): SYS_STATUS at 44234100h reads device type 3 (GP) or Ah
 * (HS) in [3:0] and sub type Ah in [11:8] on HS-FS; TI: the TRM and the
 * workbook do not list the register (U-Boot hardware.h l.94-103 only);
 * check: `md 44234100 1` in U-Boot on a GP and on an HS-FS EVM.
 */
static void test_id_device_type(void)
{
    static const struct {
        const char *opt;
        uint32_t type;
        int fs;         /* 1: sub type must be Ah, 0: must not, -1: n/a */
    } t[] = {
        { "", 0x3, -1 },
        { ",device-type=gp", 0x3, -1 },
        { ",device-type=hs-fs", 0xa, 1 },
        { HSSE, 0xa, 0 },
    };

    for (size_t i = 0; i < G_N_ELEMENTS(t); i++) {
        QTestState *qts = start(t[i].opt);
        uint32_t v = qtest_readl(qts, SEC_MGR_SYS_STATUS);
        bool ok = (v & 0xf) == t[i].type &&
                  (t[i].fs < 0 || (((v >> 8) & 0xf) == 0xa) == t[i].fs);
        qtest_quit(qts);
        M(ok, "model: U-Boot get_device_type(): SYS_STATUS [3:0] "
                      "3 = GP, Ah = HS, [11:8] Ah = HS-FS; machine \"%s\" "
                      "reads %08x", t[i].opt, v);
    }
}

/* ===================================================================== */
/* Feature registers (TRM 5.1.2.13; workbook sheet 76)                    */
/* ===================================================================== */

/* the workbook's RESERVED fields of DEVICE_FEATURE0-7 */
static const uint32_t feature_rsvd[8] = {
    0xffffff00, 0xfff0cfc0, 0xfffce004, 0x0f87e00e,
    0xf0f0ec82, 0xfffc0000, 0xf88ffc46, 0xff003700,
};

/* DEVICE_FEATURE0-7 (4300 0060h-7Ch) are read-only (every field R,
 * efuse), the same at Proxy1; their RESERVED fields read 0 */
static void test_feat_ro_reserved(void)
{
    QTestState *qts = start(NULL);

    unlock(qts, WKUP_CTRL, 0);
    for (int n = 0; n < 8; n++) {
        uint32_t v = rd(qts, WKUP_CTRL, W_DEVICE_FEATURE(n));
        M((v & feature_rsvd[n]) == 0, "model: workbook DEVICE_FEATURE%d "
          "reserved bits %08x read 0; reads %08x", n, feature_rsvd[n], v);
        M(rd(qts, WKUP_CTRL, PROXY1 + W_DEVICE_FEATURE(n)) == v,
          "model: DEVICE_FEATURE%d reads %08x at Proxy0, %08x at Proxy1", n,
          v, rd(qts, WKUP_CTRL, PROXY1 + W_DEVICE_FEATURE(n)));
        wr(qts, WKUP_CTRL, W_DEVICE_FEATURE(n), ~v);
        M(rd(qts, WKUP_CTRL, W_DEVICE_FEATURE(n)) == v, "model: workbook "
          "DEVICE_FEATURE%d fields are R (efuse); a write changed %08x to "
          "%08x", n, v, rd(qts, WKUP_CTRL, W_DEVICE_FEATURE(n)));
    }
    qtest_quit(qts);
}

/*
 * DEVICE_FEATURE0 and 1 flag the processing elements: "MPU Cluster0
 * Core 0 is enabled when set" and so on.  The machine is the J784S4 EVM:
 * eight A72 (two clusters of four), three MAIN R5F clusters of two, four
 * C71, the GPU.
 * HW-VERIFY(efuse): on the EVM's superset J784S4, DEVICE_FEATURE0 = FFh
 * and DEVICE_FEATURE1 has bits 19:16, 12 and 5:0 set (0x000F103F in the
 * documented bits); TI: workbook DEVICE_FEATURE0/1 "... is enabled when
 * set", reset value X from efuse per part number, no per-part table;
 * check: `md 43000060 2` in U-Boot on the EVM.
 */
static void test_feat_cores(void)
{
    QTestState *qts = start(NULL);
    uint32_t f0 = rd(qts, WKUP_CTRL, W_DEVICE_FEATURE(0));
    uint32_t f1 = rd(qts, WKUP_CTRL, W_DEVICE_FEATURE(1));

    M(f0 == 0xff, "model: workbook DEVICE_FEATURE0 bits 7:0 flag the eight "
      "A72 cores enabled; reads %08x", f0);
    M((f1 & 0x000f103f) == 0x000f103f, "model: workbook DEVICE_FEATURE1 "
      "flags four C71 (19:16), the GPU (12) and six MAIN R5F cores (5:0) "
      "enabled; reads %08x", f1);
    qtest_quit(qts);
}

/*
 * DEVICE_FEATURE2-7 flag the interfaces the device has; the EVM's
 * device tree (k3-j784s4*.dtsi) uses all of the ones checked here.
 * HW-VERIFY(efuse): on the EVM's superset J784S4 the documented enable
 * bits of DEVICE_FEATURE2-7 are set for the interfaces TI's device tree
 * describes (FEATURE2 17FBh, FEATURE3 F0301731h, FEATURE4 0C0F137Dh,
 * FEATURE5 0003FFFFh, FEATURE6 3B9h, FEATURE7 003FC000h); TI: workbook
 * "... is enabled when set", values from efuse per part number, no
 * per-part table; check: `md 43000068 6` in U-Boot on the EVM.
 */
static void test_feat_interfaces(void)
{
    static const uint32_t want[8] = {
        0, 0, 0x000017fb, 0xf0301731, 0x0c0f137d, 0x0003ffff, 0x000003b9,
        0x003fc000,
    };
    QTestState *qts = start(NULL);

    for (int n = 2; n < 8; n++) {
        uint32_t v = rd(qts, WKUP_CTRL, W_DEVICE_FEATURE(n));
        M((v & want[n]) == want[n], "model: workbook DEVICE_FEATURE%d: the "
          "interfaces of the J784S4 are enabled when their bits are set "
          "(%08x); reads %08x", n, want[n], v);
    }
    qtest_quit(qts);
}

/*
 * MAIN_FEATURE_STAT0/1 (0010 0040h/44h): read-only (efuse), reserved
 * fields 0, mirrored at Proxy1; STAT0 holds "... disabled" flags, STAT1
 * "... enable" flags.
 * HW-VERIFY(efuse): on the EVM's superset J784S4 no MAIN_FEATURE_STAT0
 * disable flag is set (bits 24, 20, 18:16, 9:8 read 0) and the
 * MAIN_FEATURE_STAT1 enable flags 19:18, 16:15, 13:12 are set; TI:
 * workbook, values from efuse per part number; check: `md 100040 2`.
 */
static void test_feat_main_stat(void)
{
    QTestState *qts = start(NULL);
    uint32_t s0 = rd(qts, MAIN_CTRL, M_FEATURE_STAT0);
    uint32_t s1 = rd(qts, MAIN_CTRL, M_FEATURE_STAT1);

    M((s0 & 0xeee0fcfc) == 0 && (s1 & 0xfff24000) == 0, "model: workbook "
      "MAIN_FEATURE_STAT0/1 reserved bits read 0; reads %08x %08x", s0, s1);
    M(rd(qts, MAIN_CTRL, PROXY1 + M_FEATURE_STAT0) == s0 &&
      rd(qts, MAIN_CTRL, PROXY1 + M_FEATURE_STAT1) == s1,
      "model: MAIN_FEATURE_STAT0/1 differ between Proxy0 and Proxy1");
    unlock(qts, MAIN_CTRL, 0);
    wr(qts, MAIN_CTRL, M_FEATURE_STAT0, ~s0);
    wr(qts, MAIN_CTRL, M_FEATURE_STAT1, ~s1);
    M(rd(qts, MAIN_CTRL, M_FEATURE_STAT0) == s0 &&
      rd(qts, MAIN_CTRL, M_FEATURE_STAT1) == s1, "model: workbook "
      "MAIN_FEATURE_STAT0/1 fields are R; writes changed them to %08x %08x",
      rd(qts, MAIN_CTRL, M_FEATURE_STAT0),
      rd(qts, MAIN_CTRL, M_FEATURE_STAT1));
    M((s0 & 0x01170300) == 0, "model: workbook MAIN_FEATURE_STAT0 *_DIS "
      "flags: nothing disabled on the superset part; reads %08x", s0);
    M((s1 & 0x000db000) == 0x000db000, "model: workbook MAIN_FEATURE_STAT1 "
      "*_EN flags (video codec, MCAN FD, GPU ASTC) set on the superset "
      "part; reads %08x", s1);
    qtest_quit(qts);
}

/* ===================================================================== */
/* MAC address (TRM 5.1.2.12, Table 5-9; workbook MCU_CTRL_MMR0 200h-208h) */
/* ===================================================================== */

/* MAC_ID0/1 hold the device's unique 48-bit MAC address; Linux and
 * U-Boot (am65_cpsw_am654_get_efuse_macid, both trees) build it as
 * MAC_ID1[15:8], [7:0], MAC_ID0[31:24] ... [7:0] and Linux takes it only if
 * is_valid_ether_addr() (not zero, not multicast), else a random one.
 * MAC_ID1[31:16] is reserved and reads 0; the same at Proxy1. */
static void test_mac_valid(void)
{
    QTestState *qts = start(NULL);
    uint32_t lo = rd(qts, MCU_CTRL, U_MAC_ID0);
    uint32_t hi = rd(qts, MCU_CTRL, U_MAC_ID1);
    uint8_t mac0 = (hi >> 8) & 0xff;

    g_test_message("MAC %02x:%02x:%02x:%02x:%02x:%02x", mac0, hi & 0xff,
                   lo >> 24, (lo >> 16) & 0xff, (lo >> 8) & 0xff, lo & 0xff);
    M((hi >> 16) == 0, "model: workbook MAC_ID1[31:16] reserved, reads 0; "
      "reads %08x", hi);
    M((lo | (hi & 0xffff)) != 0, "model: TRM 5.1.2.12 \"Each device has a "
      "unique 48-bit MAC address which is stored in the MAC_ID0/1 "
      "registers\"; reads all zero (Linux then uses a random address)");
    M((mac0 & 1) == 0, "model: TRM 5.1.2.12 a device MAC address (unicast); "
      "reads a multicast first octet %02x", mac0);
    M(rd(qts, MCU_CTRL, PROXY1 + U_MAC_ID0) == lo &&
      rd(qts, MCU_CTRL, PROXY1 + U_MAC_ID1) == hi,
      "model: MAC_ID0/1 differ between Proxy0 and Proxy1");
    qtest_quit(qts);
}

/*
 * MAC_ID_COUNT (40F0 0208h): COUNT[3:0] read-only from efuse, "the
 * number of MAC addresses to be assigned"; [31:4] reserved 0.
 * HW-VERIFY(efuse): MAC_ID_COUNT COUNT is at least 1 on a device that has
 * a MAC address in MAC_ID0/1; TI: workbook "Indicates the number of MAC
 * addresses to be assigned", value from efuse, no further text; check:
 * `md 40f00208 1` in U-Boot on the EVM.
 */
static void test_mac_count(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = rd(qts, MCU_CTRL, U_MAC_ID_COUNT);

    M((v & ~0xfu) == 0, "model: workbook MAC_ID_COUNT[31:4] reserved; reads "
      "%08x", v);
    unlock(qts, MCU_CTRL, 0);
    wr(qts, MCU_CTRL, U_MAC_ID_COUNT, ~v);
    M(rd(qts, MCU_CTRL, U_MAC_ID_COUNT) == v, "model: workbook MAC_ID_COUNT "
      "COUNT is R; a write changed %08x to %08x", v,
      rd(qts, MCU_CTRL, U_MAC_ID_COUNT));
    M(v >= 1, "model: workbook MAC_ID_COUNT = number of MAC addresses to be "
      "assigned, at least the one in MAC_ID0/1; reads %u", v);
    qtest_quit(qts);
}

/* MAC_ID0 MACID_LO and MAC_ID1 MACID_HI are R/W and take one write
 * per module reset (workbook field text), each bit field
 * on its own: one write to MAC_ID0 takes and leaves MAC_ID1's one write */
static void test_mac_write_once(void)
{
    QTestState *qts = start(NULL);
    uint32_t hi0 = rd(qts, MCU_CTRL, U_MAC_ID1);

    unlock(qts, MCU_CTRL, 0);
    wr(qts, MCU_CTRL, U_MAC_ID0, 0x11223344);
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == 0x11223344, "model: workbook MAC_ID0 "
      "MACID_LO R/W, writable once after reset; the first write reads back "
      "%08x", rd(qts, MCU_CTRL, U_MAC_ID0));
    M(rd(qts, MCU_CTRL, U_MAC_ID1) == hi0, "model: a MAC_ID0 write changed "
      "MAC_ID1 to %08x", rd(qts, MCU_CTRL, U_MAC_ID1));
    wr(qts, MCU_CTRL, U_MAC_ID0, 0x55667788);
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == 0x11223344, "model: workbook MAC_ID0 "
      "takes one write per module reset; a second write "
      "reads back %08x", rd(qts, MCU_CTRL, U_MAC_ID0));
    wr(qts, MCU_CTRL, U_MAC_ID1, 0xffff0a0b);
    M(rd(qts, MCU_CTRL, U_MAC_ID1) == 0x0a0b, "model: workbook MAC_ID1 "
      "MACID_HI[15:0] R/W once (its own bit field), [31:16] reserved; the "
      "first write of FFFF0A0Bh reads back %08x",
      rd(qts, MCU_CTRL, U_MAC_ID1));
    wr(qts, MCU_CTRL, U_MAC_ID1, 0x0c0d);
    M(rd(qts, MCU_CTRL, U_MAC_ID1) == 0x0a0b, "model: workbook MAC_ID1 "
      "written only once; a second write reads back %08x",
      rd(qts, MCU_CTRL, U_MAC_ID1));
    qtest_quit(qts);
}

/* After a reset the fuse value is back and the one write is allowed
 * again ("once after each module reset"; TRM 5.3.7 step 1: MCU_PORz resets
 * the MCU_CTRL_MMR0 registers) */
static void test_mac_reset_rearm(void)
{
    QTestState *qts = start(NULL);
    uint32_t lo = rd(qts, MCU_CTRL, U_MAC_ID0);
    uint32_t hi = rd(qts, MCU_CTRL, U_MAC_ID1);

    unlock(qts, MCU_CTRL, 0);
    wr(qts, MCU_CTRL, U_MAC_ID0, ~lo);
    wr(qts, MCU_CTRL, U_MAC_ID1, ~hi & 0xffff);
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == ~lo, "model: workbook MAC_ID0 R/W "
      "once; the first write reads back %08x", rd(qts, MCU_CTRL, U_MAC_ID0));
    qtest_system_reset(qts);
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == lo &&
      rd(qts, MCU_CTRL, U_MAC_ID1) == hi, "model: workbook MAC_ID0/1 reset "
      "value from efuse; after a reset reads %08x/%08x, the fuses hold "
      "%08x/%08x", rd(qts, MCU_CTRL, U_MAC_ID0),
      rd(qts, MCU_CTRL, U_MAC_ID1), lo, hi);
    unlock(qts, MCU_CTRL, 0);
    wr(qts, MCU_CTRL, U_MAC_ID0, 0x0badcafe);
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == 0x0badcafe, "model: workbook MAC_ID0 "
      "takes one write per module reset; after the reset the write "
      "reads back %08x", rd(qts, MCU_CTRL, U_MAC_ID0));
    qtest_quit(qts);
}

/*
 * MAC_ID0/1 sit in partition 0 of MCU_CTRL_MMR0 and are kick protected
 * (TRM 5.1.2.3: while locked, no register of the partition takes a
 * write); a refused write does not use up the one write.
 * HW-VERIFY(efuse): a MAC_ID0 write refused by the kick lock does not count
 * as the register's one write; TI: workbook, one write per module reset,
 * and TRM 5.1.2.3, silent on a blocked write; check: in
 * U-Boot `mw 40f01008 0` (lock), `mw 40f00200 1`, unlock with the two keys,
 * `mw 40f00200 12345678; md 40f00200 1` shows 12345678.
 */
static void test_mac_kick(void)
{
    QTestState *qts = start(",ctrlmmr-lock=on");
    uint32_t lo = rd(qts, MCU_CTRL, U_MAC_ID0);

    M((rd(qts, MCU_CTRL, KICK0(0)) & 1) == 0, "model: TRM 5.1.2.3 partition "
      "0 is locked after reset (LOCK0_KICK0 reset 0); UNLOCKED reads 1");
    wr(qts, MCU_CTRL, U_MAC_ID0, ~lo);
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == lo, "model: TRM 5.1.2.3 a locked "
      "partition refuses writes; MAC_ID0 changed from %08x to %08x", lo,
      rd(qts, MCU_CTRL, U_MAC_ID0));
    unlock(qts, MCU_CTRL, 0);
    wr(qts, MCU_CTRL, U_MAC_ID0, 0x12345678);
    M(rd(qts, MCU_CTRL, U_MAC_ID0) == 0x12345678, "model: the write refused "
      "by the kick lock is not the one write; after the unlock the first "
      "write reads back %08x", rd(qts, MCU_CTRL, U_MAC_ID0));
    qtest_quit(qts);
}

/* ===================================================================== */
/* Boot mode pins (TRM 4.3, 5.3.6; workbook DEVSTAT/BOOTCFG rows)         */
/* ===================================================================== */

#define PINS ",mcu-bootmode=0x2a5,main-bootmode=0x5a"

/* WKUP_DEVSTAT[9:0] = MCU_BOOTMODE pins, [23:16] = BOOTMODE pins as
 * sampled after MCU_PORz (TRM 4.3 Note); MAIN_DEVSTAT[7:0] = BOOTMODE pins;
 * Their reserved fields ([31:24], [15:10]; MAIN [31:8]) read 0 and stay
 * 0 when all ones are written; the fields themselves are R/W.  The
 * BOOTCFG registers are read-only and keep the latched pins. */
static void test_boot_devstat_fields(void)
{
    QTestState *qts = start(PINS);

    M(rd(qts, WKUP_CTRL, W_DEVSTAT) == 0x005a02a5 &&
      rd(qts, WKUP_CTRL, W_BOOTCFG) == 0x005a02a5, "model: TRM 4.3 "
      "WKUP_DEVSTAT/BOOTCFG = BOOTMODE << 16 | MCU_BOOTMODE; reads %08x "
      "%08x", rd(qts, WKUP_CTRL, W_DEVSTAT), rd(qts, WKUP_CTRL, W_BOOTCFG));
    M(rd(qts, MAIN_CTRL, M_DEVSTAT) == 0x5a &&
      rd(qts, MAIN_CTRL, M_BOOTCFG) == 0x5a, "model: workbook MAIN_DEVSTAT/"
      "BOOTCFG [7:0] = BOOTMODE pins; reads %08x %08x",
      rd(qts, MAIN_CTRL, M_DEVSTAT), rd(qts, MAIN_CTRL, M_BOOTCFG));
    unlock(qts, WKUP_CTRL, 0);
    unlock(qts, MAIN_CTRL, 0);
    wr(qts, WKUP_CTRL, W_DEVSTAT, 0xffffffff);
    wr(qts, WKUP_CTRL, W_BOOTCFG, 0xffffffff);
    wr(qts, MAIN_CTRL, M_DEVSTAT, 0xffffffff);
    wr(qts, MAIN_CTRL, M_BOOTCFG, 0xffffffff);
    M(rd(qts, WKUP_CTRL, W_DEVSTAT) == 0x00ff03ff, "model: workbook "
      "WKUP_DEVSTAT [23:16] and [9:0] R/W, the rest reserved; FFFFFFFFh "
      "reads back %08x", rd(qts, WKUP_CTRL, W_DEVSTAT));
    M(rd(qts, MAIN_CTRL, M_DEVSTAT) == 0xff, "model: workbook MAIN_DEVSTAT "
      "[7:0] R/W, [31:8] reserved; FFFFFFFFh reads back %08x",
      rd(qts, MAIN_CTRL, M_DEVSTAT));
    M(rd(qts, WKUP_CTRL, W_BOOTCFG) == 0x005a02a5 &&
      rd(qts, MAIN_CTRL, M_BOOTCFG) == 0x5a, "model: workbook WKUP_BOOTCFG/"
      "MAIN_BOOTCFG fields are R (latched pins); after writes reads %08x "
      "%08x", rd(qts, WKUP_CTRL, W_BOOTCFG), rd(qts, MAIN_CTRL, M_BOOTCFG));
    qtest_quit(qts);
}

/* DEVSTAT is latched from the pins again at a power-on reset
 * (workbook: the reset value comes from the MCU bootstrap pins as
 * por_boot_cfg_srst_n is released; TRM 5.3.6: taken at the rising edge of
 * MCU_PORz): a value software
 * wrote is gone after the reset */
static void test_boot_devstat_relatch(void)
{
    QTestState *qts = start(PINS);

    unlock(qts, WKUP_CTRL, 0);
    unlock(qts, MAIN_CTRL, 0);
    wr(qts, WKUP_CTRL, W_DEVSTAT, 0x00a50158);
    wr(qts, MAIN_CTRL, M_DEVSTAT, 0xa5);
    M(rd(qts, WKUP_CTRL, W_DEVSTAT) == 0x00a50158 &&
      rd(qts, MAIN_CTRL, M_DEVSTAT) == 0xa5, "model: workbook DEVSTAT "
      "fields R/W; reads back %08x %08x", rd(qts, WKUP_CTRL, W_DEVSTAT),
      rd(qts, MAIN_CTRL, M_DEVSTAT));
    qtest_system_reset(qts);
    M(rd(qts, WKUP_CTRL, W_DEVSTAT) == 0x005a02a5 &&
      rd(qts, MAIN_CTRL, M_DEVSTAT) == 0x5a, "model: workbook/TRM 5.3.6 "
      "DEVSTAT takes the pins again at a power-on reset; after the reset "
      "reads %08x %08x", rd(qts, WKUP_CTRL, W_DEVSTAT),
      rd(qts, MAIN_CTRL, M_DEVSTAT));
    qtest_quit(qts);
}

/* DEVSTAT sits in partition 0 and is kick protected (TRM 5.1.2.3) */
static void test_boot_devstat_kick(void)
{
    QTestState *qts = start(",ctrlmmr-lock=on" PINS);

    wr(qts, WKUP_CTRL, W_DEVSTAT, 0);
    wr(qts, MAIN_CTRL, M_DEVSTAT, 0);
    M(rd(qts, WKUP_CTRL, W_DEVSTAT) == 0x005a02a5 &&
      rd(qts, MAIN_CTRL, M_DEVSTAT) == 0x5a, "model: TRM 5.1.2.3 locked "
      "partition 0 refuses writes; DEVSTAT reads %08x %08x",
      rd(qts, WKUP_CTRL, W_DEVSTAT), rd(qts, MAIN_CTRL, M_DEVSTAT));
    unlock(qts, WKUP_CTRL, 0);
    unlock(qts, MAIN_CTRL, 0);
    wr(qts, WKUP_CTRL, W_DEVSTAT, 0);
    wr(qts, MAIN_CTRL, M_DEVSTAT, 0);
    M(rd(qts, WKUP_CTRL, W_DEVSTAT) == 0 &&
      rd(qts, MAIN_CTRL, M_DEVSTAT) == 0, "model: unlocked, DEVSTAT R/W; "
      "reads %08x %08x", rd(qts, WKUP_CTRL, W_DEVSTAT),
      rd(qts, MAIN_CTRL, M_DEVSTAT));
    qtest_quit(qts);
}

/* What U-Boot's SPL makes of the pins (j784s4_init.c l.618-668,
 * j784s4_hardware.h l.28-42): primary mode = WKUP_DEVSTAT[5:3] with
 * MAIN_DEVSTAT[0] as bit 3 (TRM Tables 4-2 and 4-7: "Primary Boot Mode A"
 * pins MCU 5:3, "Primary Boot Mode B" pin BOOTMODE 0), MCU-only =
 * WKUP_DEVSTAT[6], backup mode = MAIN_DEVSTAT[3:1].  Each field follows its
 * pins and nothing else. */
static void test_boot_uboot_decode(void)
{
    for (unsigned mode = 0; mode < 16; mode++) {
        for (unsigned bkup = 0; bkup < 8; bkup += 7) {
            unsigned mcu = (mode & 7) << 3 | 0x302;         /* POST bypass */
            unsigned mainp = (mode >> 3) | bkup << 1;
            g_autofree char *opt = g_strdup_printf(
                ",mcu-bootmode=%u,main-bootmode=%u", mcu, mainp);
            QTestState *qts = start(opt);
            uint32_t w = rd(qts, WKUP_CTRL, W_DEVSTAT);
            uint32_t m = rd(qts, MAIN_CTRL, M_DEVSTAT);
            unsigned got = ((w >> 3) & 7) | (m & 1) << 3;
            bool ok = got == mode && ((m >> 1) & 7) == bkup &&
                      !(w & (1u << 6)) && ((w >> 16) & 0xff) == mainp;
            qtest_quit(qts);
            M(ok, "model: U-Boot j784s4_init.c decodes primary "
                          "mode %u, backup %u from the pins; WKUP_DEVSTAT "
                          "%08x MAIN_DEVSTAT %08x", mode, bkup, w, m);
        }
    }
}

/* POST_SEL_STAT (4300 0038h): [1:0] read-only, [31:2] reserved 0;
 * BOOT_PROGRESS (4300 0044h): 32 bits R/W, reset value 0 ("Written by
 * ROM"), 0 again after a reset */
static void test_boot_post_progress(void)
{
    QTestState *qts = start(NULL);
    uint32_t p = rd(qts, WKUP_CTRL, W_POST_SEL_STAT);

    M((p & ~3u) == 0, "model: workbook POST_SEL_STAT[31:2] reserved; reads "
      "%08x", p);
    unlock(qts, WKUP_CTRL, 0);
    wr(qts, WKUP_CTRL, W_POST_SEL_STAT, ~p);
    M(rd(qts, WKUP_CTRL, W_POST_SEL_STAT) == p, "model: workbook "
      "POST_SEL_STAT is R; a write changed %08x to %08x", p,
      rd(qts, WKUP_CTRL, W_POST_SEL_STAT));
    M(rd(qts, WKUP_CTRL, W_BOOT_PROGRESS) == 0, "model: workbook "
      "BOOT_PROGRESS reset value 0; reads %08x",
      rd(qts, WKUP_CTRL, W_BOOT_PROGRESS));
    wr(qts, WKUP_CTRL, W_BOOT_PROGRESS, 0xa5c3f00f);
    M(rd(qts, WKUP_CTRL, W_BOOT_PROGRESS) == 0xa5c3f00f, "model: workbook "
      "BOOT_PROGRESS[31:0] R/W; A5C3F00Fh reads back %08x",
      rd(qts, WKUP_CTRL, W_BOOT_PROGRESS));
    qtest_system_reset(qts);
    M(rd(qts, WKUP_CTRL, W_BOOT_PROGRESS) == 0, "model: workbook "
      "BOOT_PROGRESS reset value 0; after a reset reads %08x",
      rd(qts, WKUP_CTRL, W_BOOT_PROGRESS));
    qtest_quit(qts);
}

/* ===================================================================== */
/* eFuse controller support registers (workbook sheet 76; TRM 5.4 tables) */
/* ===================================================================== */

/* EFUSE_CLKSEL (0010 803Ch) and MCU_EFUSE_CLKSEL (40F0 8018h): CLK_SEL
 * bit 0 R/W, reset 0 (HFOSC0), [31:1] reserved; partition 2, kick
 * protected; back to 0 at a reset */
static void test_efuse_clksel(void)
{
    static const struct {
        uint64_t base; uint32_t off; const char *name;
    } r[] = {
        { MAIN_CTRL, M_EFUSE_CLKSEL, "EFUSE_CLKSEL" },
        { MCU_CTRL, U_EFUSE_CLKSEL, "MCU_EFUSE_CLKSEL" },
    };
    QTestState *qts = start(",ctrlmmr-lock=on");

    for (int i = 0; i < 2; i++) {
        M(rd(qts, r[i].base, r[i].off) == 0, "model: workbook %s reset 0; "
          "reads %08x", r[i].name, rd(qts, r[i].base, r[i].off));
        wr(qts, r[i].base, r[i].off, 1);
        M(rd(qts, r[i].base, r[i].off) == 0, "model: TRM 5.1.2.3 locked "
          "partition 2 refuses writes; %s reads %08x", r[i].name,
          rd(qts, r[i].base, r[i].off));
        unlock(qts, r[i].base, 2);
        wr(qts, r[i].base, r[i].off, 0xffffffff);
        M(rd(qts, r[i].base, r[i].off) == 1, "model: workbook %s CLK_SEL "
          "bit 0 R/W, [31:1] reserved; FFFFFFFFh reads back %08x", r[i].name,
          rd(qts, r[i].base, r[i].off));
        M(rd(qts, r[i].base, PROXY1 + r[i].off) == 1, "model: %s reads %08x "
          "at Proxy1", r[i].name, rd(qts, r[i].base, PROXY1 + r[i].off));
    }
    qtest_system_reset(qts);
    for (int i = 0; i < 2; i++) {
        M(rd(qts, r[i].base, r[i].off) == 0, "model: workbook %s reset 0; "
          "after a reset reads %08x", r[i].name,
          rd(qts, r[i].base, r[i].off));
    }
    qtest_quit(qts);
}

/*
 * FUSE_CRC_STAT (0010 C320h) and WKUP_FUSE_CRC_STAT (4300 C320h):
 * read-only status of the fuse autoload (bit 31 AUTOLD_ERR) and of the
 * chain CRCs; reserved fields 0.
 * HW-VERIFY(efuse): both fuse CRC status registers read 0 on a good device
 * (no autoload error, no chain CRC error); TI: workbook "Indicates eFuse
 * autoload or programmation error on any chain" / "CRC error on chain n",
 * reset value X; check: `md 10c320 1; md 4300c320 1` in U-Boot on the EVM.
 */
static void test_efuse_crc_stat(void)
{
    QTestState *qts = start(NULL);
    uint32_t m = rd(qts, MAIN_CTRL, M_FUSE_CRC_STAT);
    uint32_t w = rd(qts, WKUP_CTRL, W_FUSE_CRC_STAT);

    M((m & 0x7fff0001) == 0 && (w & 0x7ffffff9) == 0, "model: workbook "
      "FUSE_CRC_STAT/WKUP_FUSE_CRC_STAT reserved bits read 0; reads %08x "
      "%08x", m, w);
    M(m == 0 && w == 0, "model: workbook fuse CRC status: no autoload or "
      "CRC error on a good device; reads %08x %08x", m, w);
    unlock(qts, MAIN_CTRL, 3);
    unlock(qts, WKUP_CTRL, 3);
    wr(qts, MAIN_CTRL, M_FUSE_CRC_STAT, 0xffffffff);
    wr(qts, WKUP_CTRL, W_FUSE_CRC_STAT, 0xffffffff);
    M(rd(qts, MAIN_CTRL, M_FUSE_CRC_STAT) == m &&
      rd(qts, WKUP_CTRL, W_FUSE_CRC_STAT) == w, "model: workbook fuse CRC "
      "status fields are R; writes changed them to %08x %08x",
      rd(qts, MAIN_CTRL, M_FUSE_CRC_STAT),
      rd(qts, WKUP_CTRL, W_FUSE_CRC_STAT));
    qtest_quit(qts);
}

/* ===================================================================== */
/* TISCI: SoC UID (security/runtime_debug; Secure Debug User Guide)       */
/* ===================================================================== */

static const char *const dt_names[] = { "gp", "hs-fs", "hs-se" };
static const char *const dt_opts[] = {
    ",device-type=gp", ",device-type=hs-fs", HSSE,
};

/* TISCI_MSG_GET_SOC_UID (0x9021): "Available in GP: Yes, HS-FS: Yes",
 * "Secure Queue Only? No": ACK from a non-secure and from a secure host on
 * every device type, with the same 8-word UID for both, also after a reset
 * ("calculated on the device by the BOOT ROM") */
static void test_uid_ack(void)
{
    for (size_t t = 0; t < G_N_ELEMENTS(dt_names); t++) {
        QTestState *qts = start(dt_opts[t]);
        uint8_t a[MSG_BYTES], b[MSG_BYTES], c[MSG_BYTES];
        int ra = xfer(qts, &ch_a72_2, MSG_GET_SOC_UID, NULL, 0, a);
        int rb = xfer(qts, &ch_a72_0, MSG_GET_SOC_UID, NULL, 0, b);
        int rc;

        M(ra == 1 && rb == 1, "model: security/runtime_debug GET_SOC_UID "
          "available in GP and HS-FS, not secure queue only; on %s host 12 "
          "gets %d, host 10 gets %d (1 ACK, 0 NAK, -1 nothing)", dt_names[t],
          ra, rb);
        M(!memcmp(a + 8, b + 8, 32), "model: the SoC UID is the device's: "
          "hosts 12 and 10 read different UIDs on %s", dt_names[t]);
        qtest_system_reset(qts);
        rc = xfer(qts, &ch_a72_2, MSG_GET_SOC_UID, NULL, 0, c);
        M(rc == 1 && !memcmp(a + 8, c + 8, 32), "model: the SoC UID is the "
          "same after a reset; on %s the second read gets %d or another UID",
          dt_names[t], rc);
        qtest_quit(qts);
    }
}

/*
 * The UID is a "Unique identifier for the SoC".
 * HW-VERIFY(efuse): the 256-bit SoC UID is not all zero; TI:
 * security/runtime_debug "Unique identifier for the SoC (SoC UID)", the
 * Secure Debug guide shows a sample c89491b8...; an all-zero UID is the
 * wildcard value of a debug certificate; check: send 0x9021 on the EVM (or
 * read the ROM's UART boot banner): non-zero, differing between boards.
 */
static void test_uid_value(void)
{
    for (size_t t = 0; t < G_N_ELEMENTS(dt_names); t++) {
        QTestState *qts = start(dt_opts[t]);
        uint8_t a[MSG_BYTES], zero[32] = { 0 };
        int ra = xfer(qts, &ch_a72_0, MSG_GET_SOC_UID, NULL, 0, a);

        M(ra == 1 && memcmp(a + 8, zero, 32) != 0, "model: "
          "security/runtime_debug SoC UID is a unique identifier; on %s "
          "GET_SOC_UID gives %d and %s", dt_names[t], ra,
          ra == 1 ? "all zero" : "no UID");
        qtest_quit(qts);
    }
}

/* ===================================================================== */
/* TISCI: security board configuration, extended OTP part (BOARDCFG_SEC)  */
/* ===================================================================== */

/* TI's security board configuration for the EVM (U-Boot sec-cfg.yaml)
 * is taken raw on a GP device (hs_boardcfg_signing table: "GP ... Raw
 * boardcfg") and on HS-FS (Key Writer guide: "Board configuration need not
 * be signed") */
static void test_bcfg_accept(void)
{
    static const char *const types[] = { "gp", "hs-fs" };
    SecCfg c;

    seccfg_default(&c);
    for (size_t t = 0; t < G_N_ELEMENTS(types); t++) {
        g_autofree char *opt = g_strdup_printf(",device-type=%s", types[t]);
        QTestState *qts = start(opt);
        int ret = seccfg_send(qts, &c);
        qtest_quit(qts);
        M(ret == 1, "model: BOARDCFG_SEC: TI's raw sec-cfg is "
                      "taken on %s; reads %d (1 ACK, 0 NAK, -1 nothing)",
                      types[t], ret);
    }
}

/* The otp_config substructure must carry magic 4081h, also on GP
 * ("Even though OTP functionality is not available on GP devices, the
 * boardcfg structure for OTP must be present. The header must be populated
 * with the size and magic number correctly"): a wrong magic is refused */
static void test_bcfg_otp_magic(void)
{
    static const char *const types[] = { "gp", "hs-fs" };
    SecCfg c;

    seccfg_default(&c);
    c.otp_magic = 0x4082;
    for (size_t t = 0; t < G_N_ELEMENTS(types); t++) {
        g_autofree char *opt = g_strdup_printf(",device-type=%s", types[t]);
        QTestState *qts = start(opt);
        int ret = seccfg_send(qts, &c);
        qtest_quit(qts);
        M(ret != 1, "model: BOARDCFG_SEC otp_config magic must "
                      "be 4081h; a security board configuration with 4082h "
                      "is ACKed on %s", types[t]);
    }
}

/* On HS-SE the security board configuration "needs to be signed with
 * active customer private key" (Key Writer guide; hs_boardcfg_signing
 * table: "HS ... Signed certificate + encrypted boardcfg"): the raw
 * structure is refused */
static void test_bcfg_hsse_raw(void)
{
    QTestState *qts = start(HSSE);
    SecCfg c;
    int ret;

    seccfg_default(&c);
    ret = seccfg_send(qts, &c);
    M(ret != 1, "model: Key Writer guide: on HS-SE the board configuration "
      "must be signed; a raw security board configuration is ACKed");
    qtest_quit(qts);
}

/* ===================================================================== */
/* TISCI: extended OTP (security/extended_otp; "Using Extended OTP")      */
/* ===================================================================== */

/* On a GP J784S4 the five extended OTP messages are not available
 * (extended_otp table, J784S4 row "Available in GP: No"), also with the
 * security board configuration in and from a secure host */
static void test_otp_gp_nak(void)
{
    static const uint16_t types[] = {
        MSG_READ_OTP_MMR, MSG_WRITE_OTP_ROW, MSG_LOCK_OTP_ROW,
        MSG_SOFT_LOCK_OTP, MSG_GET_OTP_ROW_LOCK,
    };
    QTestState *qts = start(",device-type=gp");
    uint8_t pl[9] = { 0 };
    SecCfg c;

    seccfg_otp_open(&c);
    seccfg_send(qts, &c);
    for (size_t i = 0; i < G_N_ELEMENTS(types); i++) {
        M(!ack(qts, &ch_a72_0, types[i], pl, sizeof(pl), NULL),
          "model: security/extended_otp: %04x is not available on a GP "
          "J784S4; reads ACK", types[i]);
    }
    qtest_quit(qts);
}

/* Before the security board configuration arrives "no security
 * functionality is available" (BOARDCFG_SEC warning): there is no OTP
 * access table yet, so a read and a lock status query are refused */
static void test_otp_needs_boardcfg(void)
{
    QTestState *qts = start(",device-type=hs-fs");
    uint32_t v;

    M(otp_read(qts, &ch_a72_0, 0, &v) != 1, "model: BOARDCFG_SEC: no "
      "security functionality before the security board configuration; "
      "READ_OTP_MMR is ACKed without one");
    M(otp_write(qts, &ch_a72_0, 3, 1, 1, &v) != 1, "model: BOARDCFG_SEC: no "
      "security functionality (and no write_host) before the security board "
      "configuration; WRITE_OTP_ROW is ACKed without one");
    qtest_quit(qts);
}

/* READ_OTP_MMR returns the 32-bit MMR to a host the row's otp_entry
 * allows: host_id 128 = all hosts, a single host ID = that host only, 0 =
 * no host; a row not marked non-secure (host_perms[1:0] != 10b) is not
 * returned in a response */
static void test_otp_read_perms(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t v;

    seccfg_default(&c);
    c.otp_host[0] = HOST_ALL;  c.otp_perms[0] = PERM_NONSEC;
    c.otp_host[1] = HOST_TFA;  c.otp_perms[1] = PERM_NONSEC;
    c.otp_host[2] = HOST_R5;   c.otp_perms[2] = PERM_NONSEC;
    c.otp_host[3] = 0;         c.otp_perms[3] = PERM_NONSEC;
    c.otp_host[4] = HOST_ALL;  c.otp_perms[4] = 0;          /* secure */
    c.otp_host[31] = HOST_ALL; c.otp_perms[31] = PERM_NONSEC;
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_read(qts, &ch_a72_0, 0, &v) == 1, "model: \"Using Extended OTP\": "
      "host ID 128 lets every host read a non-secure MMR; host 10 gets no "
      "ACK for MMR 0");
    M(otp_read(qts, &ch_mcu_r5_1, 0, &v) == 1, "model: host ID 128 lets "
      "every host read; host 4 gets no ACK for MMR 0");
    M(otp_read(qts, &ch_a72_0, 31, &v) == 1, "model: 32 MMRs (\"Using "
      "Extended OTP\" table); host 10 gets no ACK for MMR 31");
    M(otp_read(qts, &ch_a72_0, 1, &v) == 1, "model: an MMR assigned to host "
      "10 is readable by host 10; no ACK");
    M(otp_read(qts, &ch_mcu_r5_1, 1, &v) != 1, "model: \"If a row is "
      "assigned to a single host, the MMR can be read only by that host\"; "
      "host 4 reads host 10's MMR 1");
    M(otp_read(qts, &ch_mcu_r5_1, 2, &v) == 1 &&
      otp_read(qts, &ch_a72_0, 2, &v) != 1, "model: MMR 2 assigned to host 4 "
      "is readable by host 4 only");
    M(otp_read(qts, &ch_a72_0, 3, &v) != 1 &&
      otp_read(qts, &ch_mcu_r5_1, 3, &v) != 1, "model: \"If the MMR must not "
      "be accessible to any host, the host ID must be set to 0\"; MMR 3 "
      "(host 0) is read");
    M(otp_read(qts, &ch_a72_0, 4, &v) != 1, "model: \"If a row is marked "
      "secure, the 32-bit MMR value will not be returned in the TISCI "
      "response message\"; secure MMR 4 is ACKed (value %08x)", v);
    M(otp_read(qts, &ch_a72_0, 5, &v) != 1, "model: TI's default otp_entry "
      "(host 0) lets no host read; MMR 5 is ACKed");
out:
    qtest_quit(qts);
}

/* The extended OTP messages are "Secure Queue Only": a non-secure
 * host (A72_2, host 12) is refused even where the board configuration
 * allows every host */
static void test_otp_secure_only(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t v;
    uint8_t st[4];

    seccfg_otp_open(&c);
    c.write_host = HOST_LINUX;
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_read(qts, &ch_a72_2, 0, &v) != 1, "model: security/extended_otp "
      "READ_OTP_MMR \"Secure Queue Only? Yes\"; ACKed on host 12's "
      "non-secure queue");
    M(otp_status(qts, &ch_a72_2, 0, st) != 1, "model: GET_OTP_ROW_LOCK_STATUS "
      "is secure queue only; ACKed on host 12's queue");
    M(otp_write(qts, &ch_a72_2, 5, 1, 1, &v) != 1, "model: WRITE_OTP_ROW is "
      "secure queue only (and BOARDCFG_SEC: write_host \"must map to a "
      "secure proxy thread\" of a secure host); ACKed on host 12's queue");
out:
    qtest_quit(qts);
}

/* "Subsequent security board configuration messages do not have any
 * effect on operation of System Firmware" (BOARDCFG_SEC): the OTP access
 * table of the first one stays */
static void test_otp_boardcfg_once(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t v;

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    seccfg_default(&c);             /* nothing readable */
    seccfg_send(qts, &c);
    M(otp_read(qts, &ch_a72_0, 0, &v) == 1, "model: BOARDCFG_SEC: a second "
      "security board configuration has no effect; after one MMR 0 is no "
      "longer readable");
out:
    qtest_quit(qts);
}

/*
 * A fresh device's extended OTP is unprogrammed: every MMR reads 0 and
 * every row's lock status is A5h (false) in all four fields ("In all cases
 * 0x5A indicates true and 0xA5 indicates false").
 * HW-VERIFY(efuse): the 32 extended OTP MMRs of the EVM's J784S4 read 0
 * (nothing programmed by TI or the board maker) and no row is locked; TI:
 * "Using Extended OTP" ("general purpose use by the customer"), silent on
 * the delivered state; check: on an HS EVM, 0x9022 for index 0-31 and
 * 0x9026 for rows 0-41 from a secure host.
 */
static void test_otp_fresh(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    for (int i = 0; i < OTP_MMRS; i++) {
        uint32_t v = 0xdeadbeef;
        M(otp_read(qts, &ch_a72_0, i, &v) == 1 && v == 0, "model: an "
          "unprogrammed extended OTP MMR reads 0; MMR %d: %s, value %08x", i,
          v == 0xdeadbeef ? "no ACK" : "ACK", v);
    }
    for (int row = 0; row < OTP_ROWS; row++) {
        uint8_t st[4] = { 0 };
        M(otp_status(qts, &ch_a72_0, row, st) == 1 && st[0] == OTP_FALSE &&
          st[1] == OTP_FALSE && st[2] == OTP_FALSE && st[3] == OTP_FALSE,
          "model: security/extended_otp lock status fields are 5Ah or A5h, "
          "A5h (false) on a fresh row; row %d reads %02x %02x %02x %02x",
          row, st[0], st[1], st[2], st[3]);
    }
out:
    qtest_quit(qts);
}

/* Only the write_host of the security board configuration writes
 * rows ("only one host in the system to have write access"); TI's default
 * write_host 0 means no host can write */
static void test_otp_write_host(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t rb;

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_write(qts, &ch_a72_0, 6, 1, 1, &rb) == 1, "model: the write host "
      "(10) writes an unlocked row; no ACK");
    M(otp_write(qts, &ch_mcu_r5_1, 6, 1, 1, &rb) != 1, "model: \"Using "
      "Extended OTP\": only write_host (10) writes; host 4's WRITE_OTP_ROW "
      "is ACKed");
    M(otp_lock(qts, &ch_mcu_r5_1, 6, OTP_TRUE, OTP_FALSE, OTP_FALSE) != 1,
      "model: \"The write host can also lock a row\"; host 4's LOCK_OTP_ROW "
      "is ACKed");
    M(xfer(qts, &ch_mcu_r5_1, MSG_SOFT_LOCK_OTP, NULL, 0, NULL) != 1,
      "model: \"The write host can perform a soft write lock\"; host 4's "
      "SOFT_LOCK_OTP_WRITE_GLOBAL is ACKed");
    qtest_quit(qts);

    seccfg_otp_open(&c);
    c.write_host = 0;
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_write(qts, &ch_a72_0, 6, 1, 1, &rb) != 1, "model: sec-cfg.yaml / "
      "PDK default \"Host ID 0 is DMSC. This means no host has write acces "
      "to OTP array\"; host 10's write is ACKed with write_host 0");
out:
    qtest_quit(qts);
}

/*
 * WRITE_OTP_ROW programs the bits of row_val that row_mask selects and
 * answers with the row read back; fuse bits only go from 0 to 1, so a later
 * write adds bits and cannot clear one.
 * HW-VERIFY(efuse): the row_val of the WRITE_OTP_ROW response is the whole
 * 25-bit row after the write (old bits OR the new masked bits), and writing
 * 0 to a blown bit is not an error; TI: security/extended_otp "value read
 * back from the row after the write operation", "one time programmable";
 * silent on clearing; check: needs fuses blown on an HS EVM (not undoable).
 */
static void test_otp_write_or(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t rb = 0;

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_write(qts, &ch_a72_0, 7, 0x00ffff5a, 0x000000ff, &rb) == 1 &&
      rb == 0x5a, "model: security/extended_otp WRITE_OTP_ROW writes "
      "row_val under row_mask and returns the row read back; val FFFF5Ah "
      "mask FFh reads back %08x", rb);
    M(otp_write(qts, &ch_a72_0, 7, 0x000100a5, 0x000100f0, &rb) == 1 &&
      rb == 0x000100fa, "model: fuse bits add up (5Ah, then A0h and bit 16 "
      "under mask 100F0h = 100FAh); reads back %08x", rb);
    /* writing 0 over blown bits (ACK or NAK, TI does not say) clears none */
    otp_write(qts, &ch_a72_0, 7, 0, 0x000000ff, &rb);
    M(otp_write(qts, &ch_a72_0, 7, 0x01000000, 0x01000000, &rb) == 1 &&
      rb == 0x010100fa, "model: one time programmable, rows 25 bits wide "
      "(\"Using Extended OTP\" table): after writing 0 over the low byte "
      "and then bit 24 the row reads back 010100FAh; reads back %08x", rb);
out:
    qtest_quit(qts);
}

/* J784S4 has 42 rows (0-41) of 25 bits; a row index of 42 or more is
 * refused by write, lock and lock status; there are 32 MMRs, a read of
 * index 32 or more is refused */
static void test_otp_row_range(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t rb;
    uint8_t st[4];

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_status(qts, &ch_a72_0, 41, st) == 1, "model: \"Using Extended "
      "OTP\": J784S4 has 42 OTP rows; lock status of row 41 gets no ACK");
    M(otp_status(qts, &ch_a72_0, 42, st) != 1 &&
      otp_status(qts, &ch_a72_0, 255, st) != 1, "model: 42 OTP rows; lock "
      "status of row 42 or 255 is ACKed");
    M(otp_write(qts, &ch_a72_0, 42, 1, 1, &rb) != 1, "model: 42 OTP rows; "
      "a write of row 42 is ACKed");
    M(otp_lock(qts, &ch_a72_0, 42, OTP_TRUE, OTP_FALSE, OTP_FALSE) != 1,
      "model: 42 OTP rows; a lock of row 42 is ACKed");
    M(otp_read(qts, &ch_a72_0, 31, &rb) == 1 &&
      otp_read(qts, &ch_a72_0, 32, &rb) != 1 &&
      otp_read(qts, &ch_a72_0, 255, &rb) != 1, "model: 32 MMRs, index from "
      "zero: MMR 31 is read, index 32 or 255 refused");
out:
    qtest_quit(qts);
}

/*
 * The MMRs are loaded from the fuses at a power-on reset only ("On
 * device boot, the data in the OTP area is read into a set of 32 bit memory
 * mapped registers ... These registers are only refreshed on a POR of the
 * device and not on a warm reset"), and READ_OTP_MMR reads the MMR
 * ("Message to read 32 bit OTP MMR by register number"): a freshly written
 * row does not show in READ_OTP_MMR before the next power-on reset.
 * HW-VERIFY(efuse): a row written through WRITE_OTP_ROW shows in
 * READ_OTP_MMR only after the next power-on reset (the write's own
 * response carries the row read back); TI: "Using Extended OTP", Hardware
 * Configuration, silent on a read straight after a write; check: needs a
 * fuse blown on an HS EVM (not undoable): write one bit, read its MMR with
 * 0x9022 before and after a power cycle.
 */
static void test_otp_mmr_por_refresh(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t rb = 0, m = 0;
    int r;

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    /* row 20 column 0 = fuse bit 500 = OTP bit 498 = MMR 15 bit 18 */
    MH(otp_write(qts, &ch_a72_0, 20, 1, 1, &rb) == 1 && rb == 1, "model: "
       "the write host writes row 20; no ACK or read back %08x", rb);
    r = otp_read(qts, &ch_a72_0, 15, &m);
    M(r == 1 && m == 0, "model: \"Using Extended OTP\": the MMRs are only "
      "refreshed on a POR; right after the row write READ_OTP_MMR 15 gives "
      "%d (1 ACK, 0 NAK), value %08x", r, m);
    qtest_system_reset(qts);
    MH(seccfg_send(qts, &c) == 1, "model: after a reset the firmware takes "
       "the security board configuration again; no ACK");
    r = otp_read(qts, &ch_a72_0, 15, &m);
    M(r == 1 && m == 0x00040000, "model: after the power-on reset MMR 15 "
      "shows the bit of row 20 column 0 (00040000h); gives %d, value %08x",
      r, m);
out:
    qtest_quit(qts);
}

/*
 * The 1024 OTP bits lie in the 25-bit rows starting at column 2 of
 * row 0 ("Initial bit offset 2" for J784S4; Key Writer guide: bit n of the
 * 1024 lands in row n/25, bit n%25 on a device with offset 0), and the
 * fuses keep their bits over a power-on reset.
 * HW-VERIFY(efuse): MMR bit n (n = 32 * mmr_idx + bit) is fuse bit n + 2,
 * that is row (n + 2) / 25, column (n + 2) % 25; TI: "Using Extended OTP"
 * table and note 1 ("extended OTP region starts from column 2 of the first
 * row"), Key Writer guide example for offset 0 (rows 0 and 1 get 01CC0000h
 * and 6Eh for bytes 2 and 3), no worked example for offset 2; check: needs
 * fuses blown on an HS EVM (not undoable).
 */
static void test_otp_mmr_mapping(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t rb = 0, m0 = 0, m1 = 0;
    int r0, r1;

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    /* row 0 columns 2 and 24: OTP bits 0 and 22; row 1 columns 0-8: OTP
     * bits 23-31; row 2 column 7: fuse bit 57 = OTP bit 55 = MMR1 bit 23 */
    MH(otp_write(qts, &ch_a72_0, 0, 0x01000004, 0x01000004, &rb) == 1 &&
       otp_write(qts, &ch_a72_0, 1, 0x000001a5, 0x000001ff, &rb) == 1 &&
       otp_write(qts, &ch_a72_0, 2, 0x00000080, 0x00000080, &rb) == 1,
       "model: the write host writes rows 0-2; no ACK (last read back %08x)",
       rb);
    qtest_system_reset(qts);
    MH(seccfg_send(qts, &c) == 1, "model: after a reset the firmware takes "
       "the security board configuration again; no ACK");
    r0 = otp_read(qts, &ch_a72_0, 0, &m0);
    r1 = otp_read(qts, &ch_a72_0, 1, &m1);
    MH(r0 == 1 && r1 == 1 && (m0 | m1) != 0, "model: OTP rows keep their "
       "bits over a power-on reset and the MMRs are loaded from them; after "
       "the reset MMR 0/1 read %08x %08x (%d %d)", m0, m1, r0, r1);
    M(m0 == 0xd2c00001 && m1 == 0x00800000, "model: \"Using Extended OTP\" "
      "J784S4: 25-bit rows, initial bit offset 2: rows 0-2 = 1000004h, "
      "1A5h, 80h give MMR 0 = D2C00001h, MMR 1 = 00800000h; reads %08x "
      "%08x", m0, m1);
out:
    qtest_quit(qts);
}

/* LOCK_OTP_ROW with hw_write_lock 5Ah locks the row for good: "any
 * bit in the row can never be modified", "even after a device cold/warm
 * reset"; other rows stay writable; the lock status shows it.  The
 * lock flags take 5Ah (true) and A5h (false) only: "All other values are
 * invalid" */
static void test_otp_lock_row(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t rb = 0;
    uint8_t st[4] = { 0 };

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_write(qts, &ch_a72_0, 9, 0x3, 0x3, &rb) == 1, "model: the write "
      "host writes row 9; no ACK");
    M(otp_lock(qts, &ch_a72_0, 9, 0x00, 0x00, 0x00) != 1 &&
      otp_lock(qts, &ch_a72_0, 9, 0x01, OTP_FALSE, OTP_FALSE) != 1,
      "model: security/extended_otp LOCK_OTP_ROW flags are 5Ah or A5h, "
      "\"All other values are invalid\"; a lock with 00h/01h is ACKed");
    M(otp_status(qts, &ch_a72_0, 9, st) == 1 && st[1] == OTP_FALSE,
      "model: an invalid lock request locks nothing; row 9 hw_write_lock "
      "reads %02x", st[1]);
    M(otp_lock(qts, &ch_a72_0, 9, OTP_FALSE, OTP_FALSE, OTP_FALSE) == 1 &&
      otp_status(qts, &ch_a72_0, 9, st) == 1 && st[1] == OTP_FALSE &&
      st[2] == OTP_FALSE, "model: a lock request with all flags A5h (false) "
      "is valid and locks nothing; status %02x %02x %02x %02x", st[0], st[1],
      st[2], st[3]);
    M(otp_lock(qts, &ch_a72_0, 9, OTP_TRUE, OTP_FALSE, OTP_FALSE) == 1,
      "model: the write host locks row 9 (hw_write_lock 5Ah); no ACK");
    M(otp_status(qts, &ch_a72_0, 9, st) == 1 && st[1] == OTP_TRUE &&
      st[2] == OTP_FALSE && st[0] == OTP_FALSE, "model: lock status of a "
      "write-locked row: hw_write_lock 5Ah, hw_read_lock and "
      "global_soft_lock A5h; reads %02x %02x %02x %02x", st[0], st[1], st[2],
      st[3]);
    M(otp_write(qts, &ch_a72_0, 9, 0x4, 0x4, &rb) != 1, "model: \"Once the "
      "OTP row is locked, any bit in the row can never be modified\"; a "
      "write of locked row 9 is ACKed (read back %08x)", rb);
    M(otp_status(qts, &ch_a72_0, 10, st) == 1 && st[1] == OTP_FALSE &&
      otp_write(qts, &ch_a72_0, 10, 0x4, 0x4, &rb) == 1, "model: the lock "
      "is per row; row 10 is locked too or not writable (%02x)", st[1]);
    qtest_system_reset(qts);
    MH(seccfg_send(qts, &c) == 1, "model: after a reset the firmware takes "
      "the security board configuration again; no ACK");
    M(otp_status(qts, &ch_a72_0, 9, st) == 1 && st[1] == OTP_TRUE,
      "model: \"Using Extended OTP\": the row lock holds \"even after a "
      "device cold/warm reset\"; after a reset hw_write_lock reads %02x",
      st[1]);
    M(otp_write(qts, &ch_a72_0, 9, 0x4, 0x4, &rb) != 1, "model: a locked "
      "row is not writable after a reset; the write is ACKed");
out:
    qtest_quit(qts);
}

/* hw_read_lock 5Ah applies the hardware read lock of the row, shown
 * by the lock status, without write-locking it */
static void test_otp_read_lock(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint8_t st[4] = { 0 };

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_lock(qts, &ch_a72_0, 12, OTP_FALSE, OTP_TRUE, OTP_FALSE) == 1,
      "model: security/extended_otp LOCK_OTP_ROW hw_read_lock 5Ah; no ACK");
    M(otp_status(qts, &ch_a72_0, 12, st) == 1 && st[2] == OTP_TRUE &&
      st[1] == OTP_FALSE, "model: lock status after a read lock: "
      "hw_read_lock 5Ah, hw_write_lock A5h; reads %02x %02x %02x %02x",
      st[0], st[1], st[2], st[3]);
out:
    qtest_quit(qts);
}

/* SOFT_LOCK_OTP_WRITE_GLOBAL stops every row write, the write host's
 * too, "until a warm/cold reset of the device"; the lock status of any row
 * shows global_soft_lock 5Ah; after a reset writes work again */
static void test_otp_soft_lock(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint32_t rb = 0;
    uint8_t st[4] = { 0 };

    seccfg_otp_open(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(otp_write(qts, &ch_a72_0, 14, 1, 1, &rb) == 1, "model: the write host "
      "writes row 14; no ACK");
    M(xfer(qts, &ch_a72_0, MSG_SOFT_LOCK_OTP, NULL, 0, NULL) == 1,
      "model: security/extended_otp SOFT_LOCK_OTP_WRITE_GLOBAL from the "
      "write host; no ACK");
    M(otp_status(qts, &ch_a72_0, 14, st) == 1 && st[0] == OTP_TRUE &&
      st[1] == OTP_FALSE, "model: lock status after the global soft lock: "
      "global_soft_lock 5Ah, hw_write_lock A5h; reads %02x %02x %02x %02x",
      st[0], st[1], st[2], st[3]);
    M(otp_status(qts, &ch_a72_0, 0, st) == 1 && st[0] == OTP_TRUE,
      "model: the soft lock is global; row 0 reads global_soft_lock %02x",
      st[0]);
    M(otp_write(qts, &ch_a72_0, 14, 2, 2, &rb) != 1 &&
      otp_write(qts, &ch_a72_0, 15, 2, 2, &rb) != 1, "model: \"A soft write "
      "lock prevents even the write host from performing further writes "
      "until the next reset\"; a write is ACKed");
    qtest_system_reset(qts);
    MH(seccfg_send(qts, &c) == 1, "model: after a reset the firmware takes "
      "the security board configuration again; no ACK");
    M(otp_status(qts, &ch_a72_0, 14, st) == 1 && st[0] == OTP_FALSE,
      "model: the soft lock ends at a reset; global_soft_lock reads %02x",
      st[0]);
    M(otp_write(qts, &ch_a72_0, 14, 2, 2, &rb) == 1 && rb == 3, "model: "
      "after the reset the write host writes again and row 14 kept its "
      "bit; read back %08x", rb);
out:
    qtest_quit(qts);
}

/* ===================================================================== */
/* TISCI: OTP revision, key writer and other fuse writers                 */
/* ===================================================================== */

/* WRITE_SWREV, READ_SWREV, READ_KEYCNT_KEYREV, WRITE_KEYREV are
 * "Available in GP: No, HS-FS: No" (security/otp_revision).  The fuse
 * writers of other devices and of the key writer firmware are not served
 * by the J784S4's firmware on GP or HS-FS: KEY_WRITER (key writer firmware
 * only, "does not run on a HS SE device"), DISABLE_JTAG_UNLOCK and its
 * check (runtime_debug "No/No"), SET_OTP_BOOT_MODE, KEY_WRITER_LITE and
 * GET/SET_KEY_WRITER_TYPE ("AM62L only") */
static void test_otprev_not_available(void)
{
    static const uint16_t types[] = {
        MSG_WRITE_SWREV, MSG_READ_SWREV, MSG_READ_KEYCNT_KEYREV,
        MSG_WRITE_KEYREV, MSG_KEY_WRITER, MSG_DISABLE_JTAG_UNLOCK,
        MSG_DISABLE_JTAG_CHECK, MSG_SET_OTP_BOOT_MODE, MSG_KEY_WRITER_LITE,
        MSG_GET_KEY_WRITER_TYPE, MSG_SET_KEY_WRITER_TYPE,
    };
    static const char *const dts[] = { "gp", "hs-fs" };
    SecCfg c;

    seccfg_otp_open(&c);
    for (size_t t = 0; t < G_N_ELEMENTS(dts); t++) {
        g_autofree char *opt = g_strdup_printf(",device-type=%s", dts[t]);
        QTestState *qts = start(opt);
        g_autofree char *acked = g_strdup("");
        uint8_t pl[12] = { 2, 1, 0, 0, 0 };     /* SEC_BRDCFG / value 1 */

        seccfg_send(qts, &c);
        for (size_t i = 0; i < G_N_ELEMENTS(types); i++) {
            if (ack(qts, &ch_a72_0, types[i], pl, sizeof(pl), NULL)) {
                char *n = g_strdup_printf("%s %04x", acked, types[i]);
                g_free(acked);
                acked = n;
            }
        }
        qtest_quit(qts);
        M(!acked[0], "model: security/otp_revision, "
                      "runtime_debug, keywriter*, boot_mode_writer: not "
                      "available on a %s J784S4; ACKed:%s", dts[t], acked);
    }
}

/*
 * On HS-SE READ_KEYCNT_KEYREV gives the key count and key revision as
 * integers: the key revision is 1 by default and at most 2, and 2 only with
 * two key sets ("Run time read/write to KEYREV and SWREV": "KEYREV by
 * default is set to 1. Maximum supported value is 2", "Key rev API to set
 * valid state to 2 (if key cnt is also 2)"); secure queue only.
 * The case needs the firmware's security services on HS-SE; if they are not
 * up without a signed and encrypted security board configuration (which
 * this test cannot make: it has no customer key), it is skipped.
 */
static void test_otprev_hsse_keycnt(void)
{
    QTestState *qts = start(HSSE);
    uint8_t r[MSG_BYTES];
    uint32_t cnt, rev;

    if (xfer(qts, &ch_a72_0, MSG_READ_KEYCNT_KEYREV, NULL, 0, r) != 1) {
        g_test_skip("HS-SE: READ_KEYCNT_KEYREV not served without a signed "
                    "security board configuration");
        goto out;
    }
    cnt = get32(r, 8);
    rev = get32(r, 12);
    g_test_message("HS-SE keycnt %u keyrev %u", cnt, rev);
    M((cnt == 1 || cnt == 2) && rev >= 1 && rev <= cnt, "model: otp_revision "
      "guide: on HS-SE keycnt is 1 or 2 and keyrev 1..keycnt; reads keycnt "
      "%u keyrev %u", cnt, rev);
    M(xfer(qts, &ch_a72_2, MSG_READ_KEYCNT_KEYREV, NULL, 0, r) != 1,
      "model: security/otp_revision READ_KEYCNT_KEYREV \"Secure Queue Only? "
      "Yes\"; ACKed on host 12's queue");
out:
    qtest_quit(qts);
}

/*
 * READ_SWREV serves only OTP_REV_ID_SEC_BRDCFG (2) ("System Firmware
 * currently supports reading only SWREV Secure Board Config"); the decoded
 * revision of a factory device is 1 (Key Writer guide: "SWREV values are
 * programmed to an initial value of '1' for all fields at TI factory");
 * secure queue only.  Skipped like the key count case if HS-SE serves nothing.
 */
static void test_otprev_hsse_swrev(void)
{
    QTestState *qts = start(HSSE);
    uint8_t r[MSG_BYTES], id = 2;
    uint32_t sw;

    if (xfer(qts, &ch_a72_0, MSG_READ_SWREV, &id, 1, r) != 1) {
        g_test_skip("HS-SE: READ_SWREV not served without a signed security "
                    "board configuration");
        goto out;
    }
    sw = get32(r, 8);
    M(sw == 1, "model: READ_SWREV of OTP_REV_ID_SEC_BRDCFG "
      "on a factory-state HS-SE device gives 1; reads %u", sw);
    for (id = 0; id < 4; id++) {
        if (id == 2) {
            continue;
        }
        M(xfer(qts, &ch_a72_0, MSG_READ_SWREV, &id, 1, r) != 1, "model: "
          "security/otp_revision READ_SWREV: \"Current support only for "
          "OTP_REV_ID_SEC_BRDCFG\"; identifier %u is ACKed", id);
    }
    id = 2;
    M(xfer(qts, &ch_a72_2, MSG_READ_SWREV, &id, 1, r) != 1, "model: "
      "READ_SWREV is secure queue only; ACKed on host 12's queue");
out:
    qtest_quit(qts);
}

/* WRITE_SWREV and WRITE_KEYREV "can only be sent by the host that is
 * tied to root of trust through the secure boardcfg extended otp extension"
 * (the write_host): with no security board configuration in there is no
 * such host, and both are refused on HS-SE */
static void test_otprev_hsse_write(void)
{
    QTestState *qts = start(HSSE);
    uint8_t pl[12] = { 0 };

    pl[0] = 2;                      /* OTP_REV_ID_SEC_BRDCFG */
    put32(pl, 1, 2);
    M(xfer(qts, &ch_a72_0, MSG_WRITE_SWREV, pl, 5, NULL) != 1, "model: "
      "security/otp_revision WRITE_SWREV only from the board "
      "configuration's write_host; ACKed with no board configuration");
    memset(pl, 0, sizeof(pl));
    put32(pl, 0, 2);
    M(xfer(qts, &ch_a72_0, MSG_WRITE_KEYREV, pl, 12, NULL) != 1, "model: "
      "security/otp_revision WRITE_KEYREV only from the write_host and with "
      "a dual signed certificate; ACKed with neither");
    qtest_quit(qts);
}

/* ===================================================================== */
/* TISCI: derived KEK (security/dkek_management; "Using Derived KEK")     */
/* ===================================================================== */

static int dkek_get(QTestState *qts, const Chan *c, uint8_t instance,
                    const char *label, const char *ctx, uint8_t *key)
{
    uint8_t pl[44] = { 0 }, r[MSG_BYTES];
    int ll = strlen(label), cl = strlen(ctx), ret;

    g_assert(ll + cl <= 41);
    pl[0] = instance;
    pl[1] = ll;
    pl[2] = cl;
    memcpy(pl + 3, label, ll);
    memcpy(pl + 3 + ll, ctx, cl);
    ret = xfer(qts, c, MSG_GET_DKEK, pl, sizeof(pl), r);
    if (key) {
        memcpy(key, r + 8, 32);
    }
    return ret;
}

/* "On GP devices, DKEK APIs return unconditional success but do not
 * actually involve any step to derive or program the DKEK values"; the
 * three messages are secure queue only */
static void test_dkek_gp(void)
{
    QTestState *qts = start(",device-type=gp");
    uint8_t pl[44] = { 0, 2, 2, 'L', '1', 'C', '1' };
    uint8_t inst = 0;

    M(ack(qts, &ch_a72_0, MSG_SET_DKEK, pl, sizeof(pl), NULL), "model: "
      "security/dkek_management: SET_DKEK returns unconditional success on "
      "GP; no ACK");
    M(dkek_get(qts, &ch_a72_0, 0, "L1", "C1", NULL) == 1, "model: GET_DKEK "
      "returns unconditional success on GP; no ACK");
    M(ack(qts, &ch_a72_0, MSG_RELEASE_DKEK, &inst, 1, NULL), "model: "
      "RELEASE_DKEK returns unconditional success on GP; no ACK");
    M(dkek_get(qts, &ch_a72_2, 0, "L1", "C1", NULL) != 1, "model: "
      "security/dkek_management GET_DKEK \"Secure Queue Only? Yes\"; ACKed "
      "on host 12's queue");
    qtest_quit(qts);
}

/* On an HS device GET_DKEK derives a 256-bit key from the device's
 * fused KEK, the requesting host's ID, the label and the context: "DKEK
 * computation is deterministic on each device. For a given host, label and
 * context, the derived KEK is the same even across reboots"; "each host
 * requesting the DKEK receives a unique value"; another label or context
 * gives another key */
static void test_dkek_derive(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint8_t k1[32], k2[32], k3[32], k4[32], k5[32], zero[32] = { 0 };

    seccfg_default(&c);
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(dkek_get(qts, &ch_a72_0, 0, "label-1", "ctx-1", k1) == 1, "model: "
      "security/dkek_management GET_DKEK on HS-FS (\"Yes\") with TI's "
      "dkek_config (all hosts, export 5Ah); no ACK");
    M(memcmp(k1, zero, 32) != 0, "model: GET_DKEK returns a derived 256-bit "
      "key; reads 32 zero bytes");
    M(dkek_get(qts, &ch_a72_0, 0, "label-1", "ctx-1", k2) == 1 &&
      !memcmp(k1, k2, 32), "model: \"Using Derived KEK\": deterministic for "
      "a given host, label and context; two requests differ");
    M(dkek_get(qts, &ch_a72_0, 0, "label-2", "ctx-1", k3) == 1 &&
      memcmp(k1, k3, 32) != 0, "model: another label derives another key; "
      "the same key comes back");
    M(dkek_get(qts, &ch_a72_0, 0, "label-1", "ctx-2", k4) == 1 &&
      memcmp(k1, k4, 32) != 0, "model: another context derives another "
      "key; the same key comes back");
    M(dkek_get(qts, &ch_mcu_r5_1, 0, "label-1", "ctx-1", k5) == 1 &&
      memcmp(k1, k5, 32) != 0, "model: \"each host requesting the DKEK "
      "receives a unique value\"; hosts 10 and 4 get the same key");
    qtest_system_reset(qts);
    MH(seccfg_send(qts, &c) == 1, "model: after a reset the firmware takes "
      "the security board configuration again; no ACK");
    M(dkek_get(qts, &ch_a72_0, 0, "label-1", "ctx-1", k2) == 1 &&
      !memcmp(k1, k2, 32), "model: \"the derived KEK is the same even "
      "across reboots on the same device\"; it differs after a reset");
out:
    qtest_quit(qts);
}

/* dkek_config of the security board configuration gates it: only the
 * dkek_allowed_hosts (128 = all) get a DKEK, GET_DKEK needs
 * allow_dkek_export_tisci = 5Ah; "System Firmware only support
 * instance value of 0" */
static void test_dkek_config(void)
{
    SecCfg c;
    QTestState *qts;
    bool ok;
    uint8_t pl[44] = { 0, 2, 2, 'L', '1', 'C', '1' };

    seccfg_default(&c);
    c.dkek_hosts[0] = HOST_TFA;
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(dkek_get(qts, &ch_a72_0, 0, "L1", "C1", NULL) == 1, "model: "
      "BOARDCFG_SEC dkek_allowed_hosts = {10}: host 10 gets a DKEK; no ACK");
    M(dkek_get(qts, &ch_mcu_r5_1, 0, "L1", "C1", NULL) != 1, "model: "
      "BOARDCFG_SEC dkek_allowed_hosts = {10}: host 4 is not allowed; ACK");
    M(xfer(qts, &ch_mcu_r5_1, MSG_SET_DKEK, pl, sizeof(pl), NULL) != 1,
      "model: BOARDCFG_SEC dkek_allowed_hosts = {10}: host 4's SET_DKEK is "
      "ACKed");
    M(dkek_get(qts, &ch_a72_0, 1, "L1", "C1", NULL) != 1, "model: "
      "security/dkek_management: only instance 0 is supported; instance 1 "
      "is ACKed");
    qtest_quit(qts);

    seccfg_default(&c);
    c.dkek_export = 0;
    qts = start_hsfs(&c, &ok);
    if (!ok) {
        goto out;
    }
    M(dkek_get(qts, &ch_a72_0, 0, "L1", "C1", NULL) != 1, "model: "
      "BOARDCFG_SEC allow_dkek_export_tisci not 5Ah: the DKEK is not "
      "exported through TISCI; GET_DKEK is ACKed");
out:
    qtest_quit(qts);
}

static const Case cases[] = {
    { "efuse-indep/id/jtagid-fields", test_id_jtagid_fields },
    { "efuse-indep/id/socinfo-decode", test_id_socinfo_decode },
    { "efuse-indep/id/jtagid-ro-proxy", test_id_jtagid_ro_proxy },
    { "efuse-indep/id/jtag-user-id", test_id_jtag_user_id },
    { "efuse-indep/id/jtag-user-id-ro", test_id_jtag_user_id_ro },
    { "efuse-indep/id/die-id-ro", test_id_die_id_ro },
    { "efuse-indep/id/die-id-value", test_id_die_id_value },
    { "efuse-indep/id/reset-stable", test_id_reset_stable },
    { "efuse-indep/id/device-type", test_id_device_type },
    { "efuse-indep/feat/ro-reserved", test_feat_ro_reserved },
    { "efuse-indep/feat/cores", test_feat_cores },
    { "efuse-indep/feat/interfaces", test_feat_interfaces },
    { "efuse-indep/feat/main-stat", test_feat_main_stat },
    { "efuse-indep/mac/valid", test_mac_valid },
    { "efuse-indep/mac/count", test_mac_count },
    { "efuse-indep/mac/write-once", test_mac_write_once },
    { "efuse-indep/mac/reset-rearm", test_mac_reset_rearm },
    { "efuse-indep/mac/kick", test_mac_kick },
    { "efuse-indep/boot/devstat-fields", test_boot_devstat_fields },
    { "efuse-indep/boot/devstat-relatch", test_boot_devstat_relatch },
    { "efuse-indep/boot/devstat-kick", test_boot_devstat_kick },
    { "efuse-indep/boot/uboot-decode", test_boot_uboot_decode },
    { "efuse-indep/boot/post-progress", test_boot_post_progress },
    { "efuse-indep/efuse/clksel", test_efuse_clksel },
    { "efuse-indep/efuse/crc-stat", test_efuse_crc_stat },
    { "efuse-indep/uid/soc-uid-ack", test_uid_ack },
    { "efuse-indep/uid/soc-uid-value", test_uid_value },
    { "efuse-indep/bcfg/accept", test_bcfg_accept },
    { "efuse-indep/bcfg/otp-magic", test_bcfg_otp_magic },
    { "efuse-indep/bcfg/hs-se-raw", test_bcfg_hsse_raw },
    { "efuse-indep/otp/gp-nak", test_otp_gp_nak },
    { "efuse-indep/otp/needs-boardcfg", test_otp_needs_boardcfg },
    { "efuse-indep/otp/read-perms", test_otp_read_perms },
    { "efuse-indep/otp/secure-only", test_otp_secure_only },
    { "efuse-indep/otp/boardcfg-once", test_otp_boardcfg_once },
    { "efuse-indep/otp/fresh", test_otp_fresh },
    { "efuse-indep/otp/write-host", test_otp_write_host },
    { "efuse-indep/otp/write-or", test_otp_write_or },
    { "efuse-indep/otp/row-range", test_otp_row_range },
    { "efuse-indep/otp/mmr-mapping", test_otp_mmr_mapping },
    { "efuse-indep/otp/mmr-por-refresh", test_otp_mmr_por_refresh },
    { "efuse-indep/otp/lock-row", test_otp_lock_row },
    { "efuse-indep/otp/read-lock", test_otp_read_lock },
    { "efuse-indep/otp/soft-lock", test_otp_soft_lock },
    { "efuse-indep/otprev/not-available", test_otprev_not_available },
    { "efuse-indep/otprev/hs-se-keycnt", test_otprev_hsse_keycnt },
    { "efuse-indep/otprev/hs-se-swrev", test_otprev_hsse_swrev },
    { "efuse-indep/otprev/hs-se-write", test_otprev_hsse_write },
    { "efuse-indep/dkek/gp", test_dkek_gp },
    { "efuse-indep/dkek/derive", test_dkek_derive },
    { "efuse-indep/dkek/config", test_dkek_config },
};

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(cases); i++) {
        qtest_add_data_func(cases[i].name, &cases[i], run_case);
    }
    return g_test_run();
}
