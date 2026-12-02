#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Copyright (c) 2026 Vectorfield

"""Generate the J784S4 resource-management table for QEMU's TI DMSC model.

Writes hw/misc/ti-dmsc-j784s4-rm.c: the resource ranges TI's device manager
firmware gives host 12 (A72_2, where Linux runs), the R5 hosts that have
rows (3 and 5: the non-secure contexts of MCU R5FSS0 cores 0 and 1; 35, 37,
40, 42, 45, 47: those of the six MAIN R5F cores, where TI's ipc_echo_test
runs) and HOST_ID_ALL (128), as TI's
resource board configuration assigns them.

Input, only parsed (never executed), no network access:

  - U-Boot's board/ti/j784s4/rm-cfg.yaml from TI's ti-u-boot, tag
    11.02.18 (the U-Boot of Processor SDK 11.02), SHA-256
    a6a30b6da0b89214ab3fb0ba91090963ad2943736f574ad9be60aa2d65e6e66f.
    Only its resasg_entries list is read: start_resource, num_resource,
    type (the TISCI unique type, (device id & 0x3ff) << 6 | subtype) and
    host_id.  The parser knows only that file's flat layout; it is not a
    YAML parser and fails on anything else.

Run it with the Python interpreter in isolated mode, from the QEMU tree:

  python3 -I scripts/ti-dmsc-gen-rm.py RM_CFG_YAML \\
      -o hw/misc/ti-dmsc-j784s4-rm.c [--report]

With the input above the output is byte-identical to the committed file.
The C header, footer and the provenance notes are templates in this
script; keep them in step with it.
"""

import argparse
import hashlib
import sys
from collections import defaultdict

HOSTS = (3, 5, 12, 35, 37, 40, 42, 45, 47, 128)  # MCU R5s, A72_2, MAIN R5s, ALL

# Devices whose ranges the model holds back (a NAK), with the reason; the
# rows stay in the table.  A modelling choice: answering them lets
# Linux's ring accelerator, UDMA, BCDMA and
# INTA drivers probe against zero registers.  The model answers the
# main NAVSS ring accelerator (315), its INTA (321) and its UDMAP (319),
# the MCU NAVSS ring accelerator (328) and UDMAP (329), which
# QEMU models, and the BCDMA CSI (281), a register stub.
NAK_DEVS = [
    (310, 'NAVSS0_MODSS_INTA_0'),
    (311, 'NAVSS0_MODSS_INTA_1'),
    (312, 'NAVSS0_PROXY_0'),
    (327, 'MCU_NAVSS0_PROXY0'),
    (331, 'MCU_NAVSS0_UDMASS_INTA_0'),
]

KEYS = ('start_resource', 'num_resource', 'type', 'host_id', 'reserved')


def parse(path):
    """Return (entries, declared byte size) of rm-cfg.yaml's resasg_entries."""
    with open(path, encoding='utf-8') as f:
        lines = f.read().split('\n')
    size = None
    start = None
    for n, line in enumerate(lines):
        s = line.strip()
        if s.startswith('resasg_entries_size:'):
            size = int(s.split(':', 1)[1].strip(), 0)
        if s == 'resasg_entries:':
            start = n + 1
            break
    if start is None or size is None:
        sys.exit('rm-cfg: no resasg_entries or resasg_entries_size')
    ents = []
    cur = None
    for n, line in enumerate(lines[start:], start + 1):
        s = line.split('#', 1)[0].strip()
        if not s:
            continue
        if s.startswith('-'):
            cur = {}
            ents.append(cur)
            s = s[1:].strip()
            if not s:
                continue
        if cur is None or ':' not in s:
            sys.exit('rm-cfg line %d: unexpected %r' % (n, line))
        k, v = (x.strip() for x in s.split(':', 1))
        if k not in KEYS or k in cur:
            sys.exit('rm-cfg line %d: unexpected key %r' % (n, k))
        cur[k] = int(v, 0)
    for e in ents:
        if sorted(e) != sorted(KEYS):
            sys.exit('rm-cfg: incomplete entry %r' % e)
    if len(ents) * 8 != size:
        sys.exit('rm-cfg: %d entries, resasg_entries_size %d' %
                 (len(ents), size))
    return ents


def select(ents):
    """The rows of HOSTS, sorted by (type, host, start). Rows of 0
    resources assign nothing and are left out (rm-cfg.yaml has one, 315/4
    of host 45)."""
    rows = sorted((e['type'], e['host_id'], e['start_resource'],
                   e['num_resource'])
                  for e in ents
                  if e['host_id'] in HOSTS and e['num_resource'])
    per = defaultdict(list)
    for t, h, st, num in rows:
        if t > 0xffff or st > 0xffff or num > 0xffff or num == 0:
            sys.exit('rm-cfg: row out of range %r' % ((t, h, st, num),))
        per[(t, h)].append((st, num))
    for k, v in per.items():
        if len(v) > 2:
            sys.exit('rm-cfg: more than two ranges for %r' % (k,))
        if len(v) == 2 and v[0][0] + v[0][1] > v[1][0]:
            sys.exit('rm-cfg: overlapping ranges for %r' % (k,))
    return rows


def emit(rows, digest):
    out = [C_HEAD.replace('@SHA256@', digest)]
    out.append('static const TIDmscRmRange j784s4_rm_ranges[] = {\n')
    for t, h, st, num in rows:
        out.append('    { 0x%04x, %3u, %5u, %4u }, /* %u/%u */\n' %
                   (t, h, st, num, t >> 6, t & 0x3f))
    out.append('};\n\n')
    out.append('static const uint16_t j784s4_rm_nak_devs[] = {\n')
    for d, name in NAK_DEVS:
        out.append('    %u, /* %s */\n' % (d, name))
    out.append('};\n')
    out.append(C_FOOT)
    return ''.join(out)


def main():
    ap = argparse.ArgumentParser(
        description='Generate hw/misc/ti-dmsc-j784s4-rm.c from TI\'s '
        'rm-cfg.yaml (ti-u-boot 11.02.18).')
    ap.add_argument('rm_cfg', help='board/ti/j784s4/rm-cfg.yaml')
    ap.add_argument('-o', '--output', required=True,
                    help='C file to write (hw/misc/ti-dmsc-j784s4-rm.c)')
    ap.add_argument('--report', action='store_true',
                    help='print counts to stdout')
    args = ap.parse_args()

    with open(args.rm_cfg, 'rb') as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    ents = parse(args.rm_cfg)
    rows = select(ents)
    with open(args.output, 'w', encoding='utf-8', newline='\n') as f:
        f.write(emit(rows, digest))
    if args.report:
        print('rm-cfg.yaml sha256 %s' % digest)
        print('entries %d, rows per host %s' %
              (len(ents), ', '.join('%d: %d' % (h, sum(1 for r in rows
                                                       if r[1] == h))
                                    for h in HOSTS)))
        nak = {d for d, _ in NAK_DEVS}
        for t, h, st, num in rows:
            print('  %3u/%-2u host %3u  %5u+%-4u%s' %
                  (t >> 6, t & 0x3f, h, st, num,
                   '  (NAKed)' if t >> 6 in nak else ''))


# --- templates

C_HEAD = '''/*
 * TI DMSC model: J784S4 resource management ranges
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * Generated by scripts/ti-dmsc-gen-rm.py from TI's resource board
 * configuration for the J784S4, board/ti/j784s4/rm-cfg.yaml of TI's
 * ti-u-boot at tag 11.02.18 (the U-Boot of Processor SDK 11.02;
 * GPL-2.0+, Copyright (C) 2022-2025 Texas Instruments Incorporated), used
 * as data only, SHA-256
 * @SHA256@.
 * Read with TI's TISCI documentation 12.02.03 (BOARDCFG_RM.html,
 * resasg_types.html: unique type = (device id & 0x3ff) << 6 | subtype).
 * The device manager firmware Linux talks to uses rm-cfg.yaml (U-Boot's
 * k3-binman.dtsi builds the DM configuration from it; tifs-rm-cfg.yaml is
 * the TIFS one).
 *
 * What is in the table, and what is inferred
 * ------------------------------------------
 *  - Every row of host 12 (A72_2, Linux's host), of the MCU R5 hosts 3
 *    and 5 (MCU_0_R5_0 and MCU_0_R5_2, the non-secure contexts of MCU
 *    R5FSS0 cores 0 and 1: their IR_OUTPUT rows are main NAVSS router
 *    outputs 400-403 and 404-407), of the MAIN R5 hosts
 *    35, 37, 40, 42, 45, 47 (the non-secure contexts of the six MAIN R5F
 *    cores, TI's ipc_echo_test; their secure contexts have no rows) and
 *    of HOST_ID_ALL (128), as { unique type, host, start, num }, sorted by
 *    type, host, start. The other hosts' rows are left out: QEMU runs
 *    none of them.
 *  - Where a host has two rows of one type, the lower start is the first
 *    range of the answer and the other the second (TISCI doesn't say which
 *    comes first; inferred from the configuration being sorted).
 *  - A host with no row of a type gets a NAK (the firmware's answer is not
 *    documented; Linux treats a NAK and an empty range alike).
 *  - j784s4_rm_nak_devs: devices whose ranges the model holds back (a
 *    NAK) although the rows are here, a modelling choice: the proxies
 *    and the interrupt aggregators other than the main NAVSS UDMASS
 *    INTA (321). Answering them lets Linux's DMA and INTA drivers
 *    probe against registers QEMU doesn't model yet. The hold-back is
 *    for the A72 hosts only (j784s4_rm_nak_hosts: A72_0..7, 10-17, and
 *    A72_8, 30); the R5F hosts get their rows, as the firmware gives
 *    them: TI's PDK UDMA driver on the MAIN R5Fs (vision_apps, ETHFW
 *    11.02) asks the NAVSS0_PROXY_0 range at Udma_init and configures a
 *    proxy of it; held back, it took one outside its rows, RM_PROXY_CFG
 *    was NAKed ("proxy not the host's") and Udma_init failed. The main ring
 *    accelerator (315), INTA (321) and UDMAP (319), and the MCU ring
 *    accelerator (328) and UDMAP (329) are answered: QEMU models them;
 *    so is the BCDMA CSI (281), a register stub whose TISCI side is in
 *    hw/misc/ti-dmsc-navss.c.
 */

#include "qemu/osdep.h"
#include "hw/misc/ti-dmsc-soc.h"

'''

C_FOOT = '''
static const uint8_t j784s4_rm_nak_hosts[] = {
    10, 11, 12, 13, 14, 15, 16, 17, 30, /* A72_0 .. A72_7, A72_8 */
};

const TIDmscRmTable ti_dmsc_j784s4_rm = {
    .ranges = j784s4_rm_ranges,
    .num_ranges = ARRAY_SIZE(j784s4_rm_ranges),
    .nak_devs = j784s4_rm_nak_devs,
    .num_nak_devs = ARRAY_SIZE(j784s4_rm_nak_devs),
    .nak_hosts = j784s4_rm_nak_hosts,
    .num_nak_hosts = ARRAY_SIZE(j784s4_rm_nak_hosts),
};
'''

if __name__ == '__main__':
    main()
