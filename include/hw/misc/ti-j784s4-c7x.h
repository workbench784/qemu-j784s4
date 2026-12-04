/*
 * TI J784S4 C71x DSP as seen from the A72s (no C7x code runs)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_C7X_H
#define HW_MISC_TI_J784S4_C7X_H

#include "hw/core/sysbus.h"
#include "hw/dma/ti-k3-dru.h"
#include "hw/misc/ti-mailbox.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_C7X "ti-j784s4-c7x"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4C7xState, TI_J784S4_C7X)

/*
 * The core's event input from the CLEC: appendix sheet 2 wires
 * C7X_COREPAC(4 + k)_EVENT_OUT_OUT_0..5 to C71SSk_CORE0
 * MSMC_C7X_EVT_IN_0..5, a 6-bit event number; GPIO in "clec-evt" e is
 * event number e (one pulse per event).
 */
#define TI_J784S4_C7X_CLEC_EVTS 64
#define TI_J784S4_C7X_CLEC_EVT  "clec-evt"

/* SPRUJ52E 6.4.2.3.2-6.4.2.3.3; TI's DT reg sizes agree. */
#define TI_J784S4_C7X_L2_SIZE   0x80000  /* 512 KB L2 */
#define TI_J784S4_C7X_L1D_SIZE  0xc000   /* 48 KB L1D */
/* Offsets in the core's 16 MB window (TI DT k3-j784s4-j742s2-main-common) */
#define TI_J784S4_C7X_L2_OFF    0x800000
#define TI_J784S4_C7X_L1D_OFF   0xe00000

/*
 * C71SS MMRs (MSMC1_CFGS0 and the DRU, workbook sheets 30-40), a stub:
 * 0x68800000 + 16 MB k, 3 MB; 2136 register slots (113 registers, their
 * arrays unrolled; hw/misc/ti-j784s4-c7x-regs.c.inc).
 */
#define TI_J784S4_C71SS_MMR_BASE  0x68800000ULL
#define TI_J784S4_C71SS_MMR_SIZE  0x300000
#define TI_J784S4_C71SS_NSLOTS    2136
#define TI_J784S4_C71SS_NROWS     143

/*
 * The C71SS DRU (DRU4-7: hw/dma/ti-k3-dru.c, the model of DRU0 too) at
 * +0x200000 of the MMRs, 32 channels; its MMU and uTLB window (+0xA000 to
 * +0x3FFFF of it) stays in the register file here
 */
#define TI_C7X_DRU_OFF            0x200000
#define TI_C7X_DRU_NCH            32
#define TI_C7X_DRU_MMU_OFF        0xA000
#define TI_C7X_DRU_CHAN_OFF       0x40000

/* Linux omap_remoteproc.h (TI 11.02.18) mailbox words. */
#define TI_C7X_RP_MBOX_READY            0xffffff00U
#define TI_C7X_RP_MBOX_CRASH            0xffffff02U
#define TI_C7X_RP_MBOX_ECHO_REQUEST     0xffffff03U
#define TI_C7X_RP_MBOX_ECHO_REPLY       0xffffff04U
#define TI_C7X_RP_MBOX_SUSPEND_AUTO     0xffffff10U
#define TI_C7X_RP_MBOX_SUSPEND_SYSTEM   0xffffff11U
#define TI_C7X_RP_MBOX_SUSPEND_ACK      0xffffff12U
#define TI_C7X_RP_MBOX_SUSPEND_CANCEL   0xffffff13U
#define TI_C7X_RP_MBOX_SHUTDOWN         0xffffff14U
#define TI_C7X_RP_MBOX_SHUTDOWN_ACK     0xffffff15U

/*
 * The rpmsg stand-in (docs/j784s4/blocks/c7x/model.md): the two endpoints TI's
 * ipc_echo_test firmware announces to Linux, in its order (TI's J784S4
 * IPC page: "creating channel ti.ipc4.ping-pong addr 0xd", "rpmsg_chrdev
 * addr 0xe"); both echo what they get. TI's vision_apps images get
 * their own list (ti_c7x_fws in ti-j784s4-c7x.c).
 */
#define TI_C7X_EPT_PING     13
#define TI_C7X_EPT_CHRDEV   14
#define TI_C7X_MAX_EPTS     32      /* endpoints remembered per boot */

struct TIJ784S4C7xState {
    SysBusDevice parent_obj;
    MemoryRegion l2;    /* sysbus MMIO 0 */
    MemoryRegion l1d;   /* sysbus MMIO 1 */
    MemoryRegion mmr;   /* sysbus MMIO 2: C71SS MMR stub */
    uint64_t regs[TI_J784S4_C71SS_NSLOTS];
    bool row_logged[TI_J784S4_C71SS_NROWS];  /* -d unimp once per row */
    bool msmc_irq_logged;
    uint8_t core;       /* "core": 0-3, C71SS0-3 */
    TIMailboxState *mbox;
    int to_c7x;         /* queue the A72 writes (TI DT ti,mbox-tx) */
    int to_a72;         /* queue the A72 reads (TI DT ti,mbox-rx) */
    uint32_t kicks;     /* vring kicks seen, dropped */
    uint32_t shutdowns; /* SHUTDOWN answered */
    bool kick_logged;
    /* rpmsg stand-in ("rpmsg", default on) */
    bool rpmsg;
    uint64_t rsc;       /* resource table found (0: none yet), a cache */
    uint8_t announced;  /* name-service messages sent this boot, 0-4 */
    uint16_t rx_used;   /* the used index last written to Linux's rx ring */
    uint32_t echoes;    /* messages echoed */
    uint64_t rsc_end;   /* end of the carveout the table was found in */
    uint8_t fw;         /* the firmware recognised (ti_c7x_fws index) */
    uint8_t unimp_logged; /* endpoints with a not-modelled message logged */
    /* the mock link ("mock": chardev id; migration blocked when set) */
    char *mock;
    bool mock_ready;    /* VDEV_READY sent for this boot */
    GQueue *pending;    /* messages from the mock waiting for rx buffers */
    bool rsc_logged;
    /* the core as TISCI left it (SET_DEVICE of its device; migrated) */
    bool running;       /* on: it reads its mailbox queue */
    uint64_t bootvector;
    /*
     * The endpoints announced to Linux's name service in this boot, by
     * the stand-in or a mock (migrated): told to a mock that attaches
     * while the core runs. "silent": a mock left during this boot after
     * announcing; until the core's next boot nothing answers (as a C7x
     * whose IPC task stopped): Linux's messages are taken and dropped.
     */
    uint8_t neps;
    uint32_t ep_addr[TI_C7X_MAX_EPTS];
    uint8_t ep_owner[TI_C7X_MAX_EPTS];      /* 1 stand-in, 2 mock */
    uint8_t ep_name[TI_C7X_MAX_EPTS * 32];
    bool silent;
    bool silent_logged;
    uint32_t ctrl_wait; /* a control word the mock has to answer (CTRL) */
    /*
     * The firmware's behaviours (docs/j784s4/blocks/c7x/model.md "What an A72
     * application can rely on"): "fw" auto | echo-test | vision-apps |
     * none, "shutdown" auto | ack | none, "suspend" auto | ack | cancel |
     * none (parsed at realize into the *_mode fields), "echo-reply".
     */
    char *fw_prop, *shutdown_prop, *suspend_prop;
    uint8_t fw_mode, shutdown_mode, suspend_mode;
    bool echo_reply;
    /* vision_apps remote service (endpoint 21) */
    uint32_t rs_tx_ept;     /* "remote-service-tx-ept": the TX endpoint */
    bool rs_test;           /* "remote-service-test": answer TI's test */
    uint32_t rs_linux_ept;  /* HANDSHAKE_CONFIRM's status, stored */
    /* the firmware stopped (SHUTDOWN acknowledged): reads no word */
    bool halted;
    /* "crashed" (run time, qom-set) and "crash-word" (RP_MBOX_CRASH) */
    bool crashed;
    bool crash_word;
    /* "mock-migrate": migrate QEMU's side of the mock link */
    bool mock_migrate;
    bool mock_claimed;      /* the client claimed the core (migrated) */
    bool mock_rel_pending;  /* the destination owes the released path */
    VMChangeStateEntry *vmse;
    /* the C71SS DRU (child "dru", its own vmstate) over the MMRs */
    TIK3DruState dru;
    MemoryRegion dru_regs;  /* alias: DRU, SET, QUEUE (+0x0-+0x9FFF) */
    MemoryRegion dru_chan;  /* alias: CHNRT to CAUSE (+0x40000-+0xFFFFF) */
    /*
     * MSMC_C7X_EVT_IN_0..5 (GPIO in "clec-evt", one line per 6-bit event
     * number): the events the CLEC sent the core, counted (read-only
     * properties "clec-events", "clec-last-event"; "clec-event-count[k]")
     */
    uint32_t clec_events;
    uint32_t clec_last_evt;
    uint32_t clec_evt_count[TI_J784S4_C7X_CLEC_EVTS];
};

/* Wire the stand-in to its mailbox queues (TI DT mboxes, ti,mbox-rx/tx). */
void ti_j784s4_c7x_connect(TIJ784S4C7xState *s, TIMailboxState *mbox,
                           int to_c7x, int to_a72);

/* TISCI SET_DEVICE of the core's device: for the mock link's STATE. */
void ti_j784s4_c7x_dev_state(void *opaque, bool on, uint64_t bootvector);

/* TISCI GET_STATUS status_flags_1 of the core (ti-dmsc-proc.c hook). */
uint32_t ti_j784s4_c7x_status(void *opaque);

/*
 * The C71SS DRU's PSI-L global event (DRU_CHOES0_j EVT_NUM): @fn is the
 * SoC's event fabric (ti_k3_dru_set_event_route()).
 */
void ti_j784s4_c7x_set_dru_event(TIJ784S4C7xState *s,
                                 void (*fn)(void *opaque, uint32_t gevt),
                                 void *opaque);


#endif
