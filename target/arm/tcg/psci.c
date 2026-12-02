/*
 * Copyright (C) 2014 - Linaro
 * Author: Rob Herring <rob.herring@linaro.org>
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "cpu.h"
#include "helper.h"
#include "kvm-consts.h"
#include "qemu/main-loop.h"
#include "system/runstate.h"
#include "internals.h"
#include "arm-powerctl.h"
#include "target/arm/multiprocessing.h"
#include "target/arm/trace.h"

bool arm_is_psci_call(ARMCPU *cpu, int excp_type)
{
    /*
     * Return true if the exception type matches the configured PSCI conduit.
     * This is called before the SMC/HVC instruction is executed, to decide
     * whether we should treat it as a PSCI call or with the architecturally
     * defined behaviour for an SMC or HVC (which might be UNDEF or trap
     * to EL2 or to EL3).
     */

    switch (excp_type) {
    case EXCP_HVC:
        if (cpu->psci_conduit != QEMU_PSCI_CONDUIT_HVC) {
            return false;
        }
        break;
    case EXCP_SMC:
        if (cpu->psci_conduit != QEMU_PSCI_CONDUIT_SMC) {
            return false;
        }
        break;
    default:
        return false;
    }

    return true;
}

/*
 * PSCI SYSTEM_SUSPEND (ARM DEN 0022D.b 5.20), offered only on a machine
 * that registered wakeup support (qemu_register_wakeup_support()): the
 * calling core powers off and the machine is suspended
 * (qemu_system_suspend_request(): the suspend notifiers run, the run
 * state is "suspended"); on the wakeup (qemu_system_wakeup_request(), or
 * QMP system_wakeup), after the machine's wakeup hook, the core starts at
 * the entry point with the context id in x0, as a CPU_ON would start it.
 * All other cores with a PSCI conduit must be off (else DENIED).
 */
static struct {
    bool pending;
    uint64_t mpidr, entry, context_id;
    int target_el;
    bool target_aarch64;
    Notifier wakeup;
} psci_suspend;

static void psci_system_wakeup(Notifier *n, void *data)
{
    int ret;

    if (!psci_suspend.pending) {
        return;
    }
    psci_suspend.pending = false;
    ret = arm_set_cpu_on(psci_suspend.mpidr, psci_suspend.entry,
                         psci_suspend.context_id, psci_suspend.target_el,
                         psci_suspend.target_aarch64);
    trace_arm_psci_system_resume(psci_suspend.mpidr, psci_suspend.entry,
                                 ret);
}

static int32_t psci_system_suspend(ARMCPU *cpu, uint64_t entry,
                                   uint64_t context_id)
{
    CPUARMState *env = &cpu->env;
    CPUState *cs;

    CPU_FOREACH(cs) {
        ARMCPU *other = ARM_CPU(cs);

        if (other != cpu && other->psci_conduit != QEMU_PSCI_CONDUIT_DISABLED
            && other->power_state != PSCI_OFF) {
            return QEMU_PSCI_RET_DENIED;
        }
    }
    if (!psci_suspend.wakeup.notify) {
        psci_suspend.wakeup.notify = psci_system_wakeup;
        qemu_register_wakeup_notifier(&psci_suspend.wakeup);
    }
    psci_suspend.target_el = arm_feature(env, ARM_FEATURE_EL2) ? 2 : 1;
    psci_suspend.target_aarch64 = arm_el_is_aa64(env,
                                                 psci_suspend.target_el);
    psci_suspend.mpidr = arm_cpu_mp_affinity(cpu);
    psci_suspend.entry = entry;
    psci_suspend.context_id = context_id;
    psci_suspend.pending = true;
    qemu_system_suspend_request();
    return QEMU_PSCI_RET_SUCCESS;
}

void arm_handle_psci_call(ARMCPU *cpu)
{
    /*
     * This function partially implements the logic for dispatching Power State
     * Coordination Interface (PSCI) calls (as described in ARM DEN 0022D.b),
     * to the extent required for bringing up and taking down secondary cores,
     * and for handling reset and poweroff requests.
     * Additional information about the calling convention used is available in
     * the document 'SMC Calling Convention' (ARM DEN 0028)
     */
    CPUARMState *env = &cpu->env;
    uint64_t param[4];
    uint64_t context_id, mpidr;
    uint64_t entry;
    int32_t ret = 0;
    int i;

    for (i = 0; i < 4; i++) {
        /*
         * All PSCI functions take explicit 32-bit or native int sized
         * arguments so we can simply zero-extend all arguments regardless
         * of which exact function we are about to call.
         */
        param[i] = is_a64(env) ? env->xregs[i] : env->regs[i];
    }
    trace_arm_psci_call(param[0], param[1], param[2], param[3],
                        arm_cpu_mp_affinity(cpu));

    if ((param[0] & QEMU_PSCI_0_2_64BIT) && !is_a64(env)) {
        ret = QEMU_PSCI_RET_NOT_SUPPORTED;
        goto err;
    }

    switch (param[0]) {
        CPUState *target_cpu_state;
        ARMCPU *target_cpu;

    case QEMU_PSCI_0_2_FN_PSCI_VERSION:
        ret = QEMU_PSCI_VERSION_1_1;
        break;
    case QEMU_PSCI_0_2_FN_MIGRATE_INFO_TYPE:
        ret = QEMU_PSCI_0_2_RET_TOS_MIGRATION_NOT_REQUIRED; /* No trusted OS */
        break;
    case QEMU_PSCI_0_2_FN_AFFINITY_INFO:
    case QEMU_PSCI_0_2_FN64_AFFINITY_INFO:
        mpidr = param[1];

        switch (param[2]) {
        case 0:
            target_cpu_state = arm_get_cpu_by_id(mpidr);
            if (!target_cpu_state) {
                ret = QEMU_PSCI_RET_INVALID_PARAMS;
                break;
            }
            target_cpu = ARM_CPU(target_cpu_state);

            g_assert(bql_locked());
            ret = target_cpu->power_state;
            break;
        default:
            /* Everything above affinity level 0 is always on. */
            ret = 0;
        }
        break;
    case QEMU_PSCI_0_2_FN_SYSTEM_RESET:
        if (cpu->psci_system_reset) {
            /* the board's firmware reset (ARMCPU psci_system_reset) */
            cpu->psci_system_reset(cpu->psci_system_reset_opaque);
        } else {
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
        /* QEMU reset and shutdown are async requests, but PSCI
         * mandates that we never return from the reset/shutdown
         * call, so power the CPU off now so it doesn't execute
         * anything further.
         */
        goto cpu_off;
    case QEMU_PSCI_0_2_FN_SYSTEM_OFF:
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        goto cpu_off;
    case QEMU_PSCI_0_1_FN_CPU_ON:
    case QEMU_PSCI_0_2_FN_CPU_ON:
    case QEMU_PSCI_0_2_FN64_CPU_ON:
    {
        /* The PSCI spec mandates that newly brought up CPUs start
         * in the highest exception level which exists and is enabled
         * on the calling CPU. Since the QEMU PSCI implementation is
         * acting as a "fake EL3" or "fake EL2" firmware, this for us
         * means that we want to start at the highest NS exception level
         * that we are providing to the guest.
         * The execution mode should be that which is currently in use
         * by the same exception level on the calling CPU.
         * The CPU should be started with the context_id value
         * in x0 (if AArch64) or r0 (if AArch32).
         */
        int target_el = arm_feature(env, ARM_FEATURE_EL2) ? 2 : 1;
        bool target_aarch64 = arm_el_is_aa64(env, target_el);

        mpidr = param[1];
        entry = param[2];
        context_id = param[3];
        ret = arm_set_cpu_on(mpidr, entry, context_id,
                             target_el, target_aarch64);
        break;
    }
    case QEMU_PSCI_0_1_FN_CPU_OFF:
    case QEMU_PSCI_0_2_FN_CPU_OFF:
        goto cpu_off;
    case QEMU_PSCI_1_0_FN_SYSTEM_SUSPEND:
    case QEMU_PSCI_1_0_FN64_SYSTEM_SUSPEND:
        if (!qemu_wakeup_suspend_enabled()) {
            ret = QEMU_PSCI_RET_NOT_SUPPORTED;
            break;
        }
        ret = psci_system_suspend(cpu, param[1], param[2]);
        if (ret == QEMU_PSCI_RET_SUCCESS) {
            goto cpu_off;
        }
        break;
    case QEMU_PSCI_0_1_FN_CPU_SUSPEND:
    case QEMU_PSCI_0_2_FN_CPU_SUSPEND:
    case QEMU_PSCI_0_2_FN64_CPU_SUSPEND:
        if (cpu->psci_k3_bl31 && (param[1] & 0x00010000) &&
            extract32(param[1], 24, 2) <= 2) {
            /*
             * TI's K3 TF-A: k3_validate_power_state() (plat/ti/k3/common/
             * k3_psci.c, v2.13 e0c4d3903b and v2.16.0) accepts a power-down
             * state of level 0-2 without filling req_state, and
             * psci_cpu_suspend() (lib/psci/psci_main.c) then stops in
             * ERROR("Invalid target power level for suspend operation"),
             * panic(): the core never returns and never runs the entry.
             */
            /* HW-VERIFY(sleep): PSCI CPU_SUSPEND with a power-down power_state (bit 16) of level 0-2 never returns on the J784S4 with TI's BL31: the calling core is stopped in EL3's panic and is modelled as a core powered off for good (AFFINITY_INFO then says OFF, which a panicked core on a board would not); TI: silent (no CPU idle state is documented, the dts has no idle-states); TF-A plat/ti/k3/common/k3_psci.c k3_validate_power_state and lib/psci/psci_main.c psci_cpu_suspend, and the SDK's BL31 binary (a -dirty build), give the panic; check: on an EVM with TI's SDK, from a kernel module or U-Boot smc call 0xC4000001 with x1 = 0x00010000 and a valid entry: the UART shows "Invalid target power level for suspend operation" and a PANIC line, the core does not come back */
            qemu_log_mask(LOG_GUEST_ERROR, "psci: CPU_SUSPEND power-down "
                          "state 0x%" PRIx64 ": TI's BL31 panics here "
                          "(Invalid target power level), core stopped\n",
                          (uint64_t)param[1]);
            goto cpu_off;
        }
        /* Affinity levels are not supported in QEMU */
        if (param[1] & 0xfffe0000) {
            ret = QEMU_PSCI_RET_INVALID_PARAMS;
            break;
        }
        /* Powerdown is not supported, we always go into WFI */
        if (is_a64(env)) {
            env->xregs[0] = 0;
        } else {
            env->regs[0] = 0;
        }
        HELPER(wfi)(env, 4);
        break;
    case QEMU_PSCI_1_0_FN_PSCI_FEATURES:
        switch (param[1]) {
        case QEMU_PSCI_0_2_FN_PSCI_VERSION:
        case QEMU_PSCI_0_2_FN_MIGRATE_INFO_TYPE:
        case QEMU_PSCI_0_2_FN_AFFINITY_INFO:
        case QEMU_PSCI_0_2_FN64_AFFINITY_INFO:
        case QEMU_PSCI_0_2_FN_SYSTEM_RESET:
        case QEMU_PSCI_0_2_FN_SYSTEM_OFF:
        case QEMU_PSCI_0_1_FN_CPU_ON:
        case QEMU_PSCI_0_2_FN_CPU_ON:
        case QEMU_PSCI_0_2_FN64_CPU_ON:
        case QEMU_PSCI_0_1_FN_CPU_OFF:
        case QEMU_PSCI_0_2_FN_CPU_OFF:
        case QEMU_PSCI_0_1_FN_CPU_SUSPEND:
        case QEMU_PSCI_0_2_FN_CPU_SUSPEND:
        case QEMU_PSCI_0_2_FN64_CPU_SUSPEND:
        case QEMU_PSCI_1_0_FN_PSCI_FEATURES:
            if (!(param[1] & QEMU_PSCI_0_2_64BIT) || is_a64(env)) {
                ret = 0;
                break;
            }
            ret = QEMU_PSCI_RET_NOT_SUPPORTED;
            break;
        case QEMU_PSCI_1_0_FN_SYSTEM_SUSPEND:
        case QEMU_PSCI_1_0_FN64_SYSTEM_SUSPEND:
            if (qemu_wakeup_suspend_enabled() &&
                (!(param[1] & QEMU_PSCI_0_2_64BIT) || is_a64(env))) {
                ret = 0;
                break;
            }
            /* fallthrough */
        case QEMU_PSCI_0_1_FN_MIGRATE:
        case QEMU_PSCI_0_2_FN_MIGRATE:
        default:
            ret = QEMU_PSCI_RET_NOT_SUPPORTED;
            break;
        }
        break;
    case QEMU_PSCI_0_1_FN_MIGRATE:
    case QEMU_PSCI_0_2_FN_MIGRATE:
    default:
        ret = QEMU_PSCI_RET_NOT_SUPPORTED;
        break;
    }

err:
    if (is_a64(env)) {
        env->xregs[0] = ret;
    } else {
        env->regs[0] = ret;
    }
    return;

cpu_off:
    ret = arm_set_cpu_off(arm_cpu_mp_affinity(cpu));
    /* notreached */
    /* sanity check in case something failed */
    assert(ret == QEMU_ARM_POWERCTL_RET_SUCCESS);
}
