/*
 * TI DMSC model: application cores started and stopped over TISCI
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_DMSC_PROC_H
#define HW_MISC_TI_DMSC_PROC_H

#include "hw/misc/ti-dmsc.h"

/* TISCI processor control and status flags of an ARMv8 core */
#define TI_DMSC_ARMV8_CTRL_ACINACTM     0x00000001U
#define TI_DMSC_ARMV8_CTRL_AINACTS      0x00000002U
#define TI_DMSC_ARMV8_CTRL_L2FLUSHREQ   0x00000100U
/* SET_CONFIG config_flags_1 (TF-A ti_sci_protocol.h l.591) */
#define TI_DMSC_ARMV8_CFG_AARCH32       0x00000100U
#define TI_DMSC_ARMV8_STATUS_WFE        0x00000001U
#define TI_DMSC_ARMV8_STATUS_WFI        0x00000002U
#define TI_DMSC_ARMV8_STATUS_L2F_DONE   0x00000010U
#define TI_DMSC_ARMV8_STATUS_STANDBYWFIL2 0x00000020U

/* Core index in the SoC's core table, -1 if @proc_id / @dev_id is none. */
int ti_dmsc_core_by_proc(TIDmscState *s, uint32_t proc_id);
int ti_dmsc_core_by_dev(TIDmscState *s, uint32_t dev_id);
/* Core index of the core with MPIDR affinity @mpidr, -1 if none. */
int ti_dmsc_core_by_mpidr(TIDmscState *s, uint64_t mpidr);

/*
 * The security board configuration's processor access list (TISCI
 * security/PROC_BOOT): whether @host may control processor @proc_id (a
 * host of the SoC's table when the list has no entry for it: "By default,
 * we permit all processors to be controlled by any other Host"), and
 * whether it is its "recovery master".
 */
bool ti_dmsc_proc_permitted(TIDmscState *s, uint8_t proc_id, uint8_t host);
bool ti_dmsc_proc_recovery(TIDmscState *s, uint8_t proc_id, uint8_t host);

/*
 * May @host send @msg for a J784S4 core: its owner, or for a free core a
 * host the processor access list permits. Logs a guest error if not.
 * Always true for the AM64x.
 */
bool ti_dmsc_core_access(TIDmscState *s, int core, uint8_t host,
                         const char *msg);

/*
 * PROC_REQUEST, RELEASE and HANDOVER of a core. False: another host owns
 * it (the caller NAKs). Only the table SoCs check ownership.
 */
bool ti_dmsc_core_request(TIDmscState *s, int core, uint8_t host);
bool ti_dmsc_core_release(TIDmscState *s, int core, uint8_t host);
bool ti_dmsc_core_handover(TIDmscState *s, int core, uint8_t host,
                           uint8_t new_host);
/* SET_CONFIG, SET_CTRL; false: another host owns the core. */
bool ti_dmsc_core_set_config(TIDmscState *s, int core, uint8_t host,
                             uint64_t bootvector, uint32_t set, uint32_t clr);
bool ti_dmsc_core_set_ctrl(TIDmscState *s, int core, uint8_t host,
                           uint32_t set, uint32_t clr);
/* GET_STATUS fields and WAIT_PROC_BOOT_STATUS's current status. */
uint64_t ti_dmsc_core_bootvector(TIDmscState *s, int core);
/*
 * The boot vector the core's next start uses (the compute cluster's
 * DMSC_BOOT RST_VEC registers write it, ti-j7-cc-boot.c).
 */
void ti_dmsc_core_set_bootvector(TIDmscState *s, int core, uint64_t addr);
/* CORE_RESUME: start @core at @addr (AArch64 EL3), its boot vector. */
void ti_dmsc_core_resume(TIDmscState *s, int core, uint64_t addr);
uint32_t ti_dmsc_core_config(TIDmscState *s, int core);
/*
 * Config flags written by the compute cluster's DMSC_BOOT CP_CONFIG
 * AARCH field (ti-j7-cc-boot.c): no owner check, as for the boot vector.
 */
void ti_dmsc_core_update_config(TIDmscState *s, int core, uint32_t set,
                                uint32_t clr);
uint32_t ti_dmsc_core_ctrl(TIDmscState *s, int core);
uint32_t ti_dmsc_core_status(TIDmscState *s, int core);
/* @core's vCPU runs (not powered off). */
bool ti_dmsc_core_running(TIDmscState *s, int core);
/* What @core's LPSC follows: 1 on, 0 off, -1 as it is (a put pending). */
int ti_dmsc_core_lpsc_want(TIDmscState *s, int core);
/* ti-dmsc.c: @core's LPSC to ti_dmsc_core_lpsc_want(), if it differs. */
void ti_dmsc_psc_follow_core(TIDmscState *s, int core);
/* The device is a processor (A72 core, R5F core, C7x). */
bool ti_dmsc_dev_is_proc(TIDmscState *s, uint32_t dev_id);
/* SET_DEVICE of a core's device id: @state is TISCI's software state. */
void ti_dmsc_core_set_device(TIDmscState *s, int core, uint8_t state);

/*
 * A processor message for a processor the model has no core for (R5F,
 * C7x, HSM): one LOG_UNIMP line per processor and message type.
 */
void ti_dmsc_proc_log_unimp(TIDmscState *s, uint16_t msg_type,
                            const char *msg_name,
                            uint8_t proc_id, const char *proc_name);

/*
 * R5F processors without a CPU (J784S4): index in the SoC's R5 table, -1
 * if @proc_id is none (or MCU R5FSS0 core 0 with "mcu-r5f0-cpu").
 * Ownership and stored flags as for a core, see ti-dmsc-proc.c; false: the
 * host may not (logged, the caller NAKs).
 */
#define TI_DMSC_R5_CTRL_CORE_HALT       0x00000001U
/* MCU R5F only (TISCI PROC_BOOT, "ARM R5" control_flags_1) */
#define TI_DMSC_R5_CTRL_R5_LPSC         0x00000002U
#define TI_DMSC_R5_CTRL_R5_RESET        0x00000004U
/* config_flags_1_clear only: "Generic Processor Flags" */
#define TI_DMSC_CFG_GEN_IGN_BOOTVECTOR  0x10000000U
/* status_flags_1 of an R5 */
#define TI_DMSC_R5_STATUS_WFE           0x00000001U
#define TI_DMSC_R5_STATUS_WFI           0x00000002U
#define TI_DMSC_R5_STATUS_CLK_GATED     0x00000004U
/* SET_CONFIG config_flags_1 of an R5 (TI Linux ti_k3_r5_remoteproc.c). */
#define TI_DMSC_R5_CFG_DBG_EN           0x00000001U
#define TI_DMSC_R5_CFG_DBG_NIDEN        0x00000002U
#define TI_DMSC_R5_CFG_LOCKSTEP         0x00000100U
#define TI_DMSC_R5_CFG_TEINIT           0x00000200U
#define TI_DMSC_R5_CFG_NMFI_EN          0x00000400U
#define TI_DMSC_R5_CFG_TCM_RSTBASE      0x00000800U
#define TI_DMSC_R5_CFG_BTCM_EN          0x00001000U
#define TI_DMSC_R5_CFG_ATCM_EN          0x00002000U
#define TI_DMSC_R5_CFG_MEM_INIT_DIS     0x00004000U
#define TI_DMSC_R5_CFG_SINGLE_CORE      0x00008000U
int ti_dmsc_r5_by_proc(TIDmscState *s, uint32_t proc_id);
/*
 * An R5 CPU's device went from off to ON (SET_DEVICE): its TCMs are
 * zeroed (the "r5-tcm-init" GPIO out, line @r5) unless MEM_INIT_DIS is set.
 */
void ti_dmsc_r5_power_on(TIDmscState *s, int r5);
bool ti_dmsc_r5_access(TIDmscState *s, int r5, uint8_t host, const char *msg);
bool ti_dmsc_r5_request(TIDmscState *s, int r5, uint8_t host);
bool ti_dmsc_r5_release(TIDmscState *s, int r5, uint8_t host);
bool ti_dmsc_r5_handover(TIDmscState *s, int r5, uint8_t host,
                         uint8_t new_host);
bool ti_dmsc_r5_order_ok(TIDmscState *s, uint32_t dev_id, uint8_t state);
bool ti_dmsc_r5_lrst_order_ok(TIDmscState *s, uint32_t dev_id,
                              uint32_t resets);
bool ti_dmsc_r5_set_config(TIDmscState *s, int r5, uint8_t host,
                           uint64_t bootvector, uint32_t set, uint32_t clr);
bool ti_dmsc_r5_set_ctrl(TIDmscState *s, int r5, uint8_t host,
                         uint32_t set, uint32_t clr);
uint64_t ti_dmsc_r5_bootvector(TIDmscState *s, int r5);
uint32_t ti_dmsc_r5_config(TIDmscState *s, int r5);
uint32_t ti_dmsc_r5_ctrl(TIDmscState *s, int r5);
/*
 * An R5 entry that is a CPU: run it or stop it as its device state, local
 * reset and CORE_HALT now say. Call after SET_DEVICE, SET_DEVICE_RESETS
 * of the R5's device and SET_CTRL. ti_dmsc_r5_by_dev(): the entry of a
 * device id, -1 if none.
 */
int ti_dmsc_r5_by_dev(TIDmscState *s, uint32_t dev_id);
void ti_dmsc_r5_update(TIDmscState *s, int r5);
/*
 * Whether an R5 entry's device is powered: for a MAIN R5F its LPSC in
 * Enable (the DM writes PSC0 itself), for an MCU R5F its TISCI state.
 * ti_dmsc_r5_lpsc(): the SoC's hook for the PSC0 "lpsc-on" output of a
 * MAIN R5F core's LPSC (a register write powered it on or off).
 * ti_dmsc_dev_psc_enabled() (ti-dmsc.c): 1 while every LPSC of the device
 * is in Enable (the domain is not looked at), 0 if not, -1 if not driven
 * here.
 */
bool ti_dmsc_r5_dev_on(TIDmscState *s, int r5);
void ti_dmsc_r5_lpsc(TIDmscState *s, uint32_t dev_id, bool on);
/*
 * After TISCI SET_DEVICE / SET_DEVICE_RESETS of R5 entry r5 (-1: none),
 * was_on its ti_dmsc_r5_dev_on() before: the power-on of an R5 whose
 * power is not its PSC's (an MCU R5F), then the run state.
 */
void ti_dmsc_r5_tisci_power(TIDmscState *s, int r5, bool was_on);
int ti_dmsc_dev_psc_enabled(TIDmscState *s, uint16_t id);
/* GET_STATUS flags of an R5 entry: WFI when its CPU is halted in WFI. */
uint32_t ti_dmsc_r5_status(TIDmscState *s, int r5);
void ti_dmsc_r5_realize(TIDmscState *s);
/*
 * Lockstep per R5F cluster (cluster c = R5 table entries 2c
 * and 2c + 1: 0 MCU R5FSS0, 1-3 MAIN R5FSS0-2). "r5-lockstep-en" is the
 * eFuse (bit per cluster): LOCKSTEP_PERMITTED, CLSTR0_CFG LOCKSTEP_EN, and
 * the start value of the cluster's LOCKSTEP bit. ti_dmsc_r5_proc_flags()
 * adds the cluster's LOCKSTEP (config) and LOCKSTEP_PERMITTED (status)
 * to a GET_STATUS answer of any R5 processor.
 */
#define TI_DMSC_R5_STATUS_LOCKSTEP_PERMITTED 0x00000100U
#define TI_DMSC_R5_CLUSTERS             4
void ti_dmsc_r5_proc_flags(TIDmscState *s, uint8_t proc_id,
                           uint32_t *config, uint32_t *status);
/* The SEC_MMR window, at 0x45a40000 (0x11000); in ti_dmsc_init(). */
#define TI_DMSC_R5_SECMMR_BASE          ((uint64_t)0x45a40000)
#define TI_DMSC_R5_SECMMR_SIZE          0x11000ULL
/* SEC_MMR0_DBG_CTRL 0x45944000 (16 KB), MCU_SEC_MMR0_DBG_CTRL 0x45950000 */
#define TI_DMSC_R5_SECMMR_DBG_BASE      ((uint64_t)0x45944000)
#define TI_DMSC_R5_SECMMR_DBG_SIZE      0xd000ULL
/*
 * The SoC's hook for an R5 entry's boot vector (the exception vector
 * bootstrap, TRM SPRUJ52E 6.3.2.9): called at each change and after a
 * reset or an incoming migration.
 */
void ti_dmsc_set_r5_bootvec_hook(TIDmscState *s,
                                 void (*fn)(void *opaque, int r5,
                                            uint64_t bootvector),
                                 void *opaque);
/* True: SET_CTRL R5_LPSC = 0 holds the LPSC of R5 device @dev_id off. */
bool ti_dmsc_r5_lpsc_off(TIDmscState *s, uint32_t dev_id);
/* ti-dmsc.c: a device's LPSCs follow its state again (R5_LPSC changed). */
void ti_dmsc_dev_refresh(TIDmscState *s, uint16_t id);
void ti_dmsc_r5_init_secmmr(TIDmscState *s);
void ti_dmsc_r5_reset(TIDmscState *s);
void ti_dmsc_r5_main_reset(TIDmscState *s);
extern const VMStateDescription vmstate_ti_dmsc_r5;

/*
 * C7x processors (J784S4 C71SS0-3, processor ids 0x30-0x33, TI's TISCI
 * J784S4 processors page; TISCI PROC_BOOT.html "C7x DSP" flags). No C7x
 * code runs: the processor's owner, boot vector and config flags are
 * stored and read back by GET_STATUS, whose status is always WFI.
 * ti_dmsc_c7x_by_proc(): the core 0-3 of a processor id, -1 if none (a
 * SoC without a processor table has none).
 */
#define TI_DMSC_C7X_CFG_L2_PIPELINE_LAT 0x0000000fU /* 1 to 5 */
#define TI_DMSC_C7X_CFG_L2_ACCESS_LAT   0x000000f0U /* 2 to 5 */
#define TI_DMSC_C7X_STATUS_WFE          0x00000001U
#define TI_DMSC_C7X_STATUS_WFI          0x00000002U
int ti_dmsc_c7x_by_proc(TIDmscState *s, uint32_t proc_id);
/*
 * SET_DEVICE of a C7x's device (TI DT ti,sci-dev-id 30, 33, 37, 40 for
 * C71SS0-3): ti_dmsc_c7x_dev_state() is called by the SET_DEVICE handler
 * and tells the hook the SoC set with ti_dmsc_set_c7x_hook(). Where the
 * DMSC drives the core's PSC0 LPSC (74, 76, 89, 91), the core is on
 * exactly while that LPSC is in Enable, whoever moved it: a SET_DEVICE
 * or SET_DEVICE_RESETS of any device on the LPSC (the C71SS, its CORE0,
 * its MMA, its RTI), or a PSC register write and GO
 * (ti_dmsc_c7x_psc_sync(), from every PSC change).
 */
void ti_dmsc_set_c7x_hook(TIDmscState *s, int c,
                          void (*fn)(void *opaque, bool on,
                                     uint64_t bootvector),
                          void *opaque);
void ti_dmsc_c7x_dev_state(TIDmscState *s, uint32_t dev_id, uint8_t state);
void ti_dmsc_c7x_psc_sync(TIDmscState *s);
/*
 * The C7x model's status flags for GET_STATUS (WFI unless its firmware
 * is modelled as crashed); without a hook GET_STATUS reads WFI.
 */
void ti_dmsc_set_c7x_status_hook(TIDmscState *s, int c,
                                 uint32_t (*fn)(void *opaque), void *opaque);
bool ti_dmsc_c7x_access(TIDmscState *s, int c, uint8_t host, const char *msg);
bool ti_dmsc_c7x_request(TIDmscState *s, int c, uint8_t host);
bool ti_dmsc_c7x_release(TIDmscState *s, int c, uint8_t host);
bool ti_dmsc_c7x_handover(TIDmscState *s, int c, uint8_t host,
                          uint8_t new_host);
bool ti_dmsc_c7x_set_config(TIDmscState *s, int c, uint8_t host,
                            uint64_t bootvector, uint32_t set, uint32_t clr);
bool ti_dmsc_c7x_set_ctrl(TIDmscState *s, int c, uint8_t host,
                          uint32_t set, uint32_t clr);
uint64_t ti_dmsc_c7x_bootvector(TIDmscState *s, int c);
/*
 * The C7x's boot vector and L2 latency flags as the compute cluster's
 * DMSC_BOOT RST_VEC_LO/HI_CPn0 and CP_CONFIGn (n = 4 + c) write them
 * (ti-j7-cc-boot.c): no owner check, no TISCI range check.
 */
void ti_dmsc_c7x_set_bootvector(TIDmscState *s, int c, uint64_t vec);
void ti_dmsc_c7x_update_config(TIDmscState *s, int c, uint32_t set,
                               uint32_t clr);
uint32_t ti_dmsc_c7x_config(TIDmscState *s, int c);
uint32_t ti_dmsc_c7x_status(TIDmscState *s, int c);
void ti_dmsc_c7x_reset(TIDmscState *s);
/* PROC_AUTH_BOOT's Boot extension applied as a SET_CONFIG; false: refused */
bool ti_dmsc_proc_cert_boot(TIDmscState *s, uint8_t host, uint32_t proc_id,
                            uint64_t vec, uint32_t set, uint32_t clr);

void ti_dmsc_cores_realize(TIDmscState *s);
void ti_dmsc_cores_reset(TIDmscState *s);
void ti_dmsc_cores_finalize(TIDmscState *s);
extern const VMStateDescription vmstate_ti_dmsc_cores;

#endif /* HW_MISC_TI_DMSC_PROC_H */
