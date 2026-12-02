#!/usr/bin/env python3
#
# The strict run of an independent test (tests/qtest/indep/, written from
# TI's documents only): run the test binary unchanged, read its TAP output
# and count every case that reports a disagreement with TI's documents as
# g_test_incomplete ("not ok N <path> # TODO <what>") as a failure, the way
# the tests' own strict switches (BOARD_INDEP_STRICT, CSI_INDEP_STRICT, ...)
# do, but per case: the binary runs to its end, so one disagreement hides no
# other case (BOARD_INDEP_STRICT stops the binary at the first one).  The
# tests' expectations are not touched.
#
# In a normal suite run a TODO case counts as OK, so a green suite shows
# nothing about the behaviour; this run exits 1 when any case is TODO, fails,
# or the binary does not end cleanly, and prints a short report on stdout
# (meson test --verbose shows it):
#   STRICT-TODO|STRICT-FAIL|STRICT-SKIP <case>: <the case's message>  (some)
#   STRICT-NOTOK <test>: todo: <cases>; fail: <cases>; skip: <cases>  (all)
#   STRICT <test>: <n> cases (plan <p>): <ok> ok, <todo> todo, <fail> fail,
#          <skip> skip; exit <rc>; strict pass|strict FAIL
# The registrations are in tests/qtest/meson.build (suites qtest-strict and
# strict-<area>, kept out of the default runs by the suite thorough).
#
# Usage: indep-strict.py <test binary> [<test args, e.g. --tap -k>]
#
# Copyright (c) 2026 the qemu-j784s4 authors
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import re
import subprocess
import sys

DETAIL_LINES = 8      # per kind of non-ok result, the rest by name only
MSG_CHARS = 220

RESULT = re.compile(r'^(not ok|ok)\s+(\d+)\s*(\S*)\s*(.*)$')
PLAN = re.compile(r'^1\.\.(\d+)')


def short(text, n=MSG_CHARS):
    text = ' '.join(text.split())
    return text if len(text) <= n else text[:n - 3] + '...'


def main():
    if len(sys.argv) < 2:
        print('usage: indep-strict.py <test binary> [<args>]')
        return 2
    exe = sys.argv[1]
    name = os.path.basename(exe)
    p = subprocess.run(sys.argv[1:], stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, errors='replace')
    plan = None
    cases = []          # (kind, path, message)
    notes = []          # '# ' lines since the last result
    bail = None
    for line in p.stdout.splitlines():
        m = PLAN.match(line)
        if m:
            plan = int(m.group(1))
            continue
        if line.startswith('Bail out!'):
            bail = line
            continue
        if line.startswith('#'):
            t = line[1:].strip()
            if t and not t.startswith(('Start of ', 'End of ', 'random seed')):
                notes.append(t)
            continue
        m = RESULT.match(line)
        if not m:
            continue
        ok, path, rest = m.group(1) == 'ok', m.group(3), m.group(4)
        directive = ''
        msg = rest
        d = re.match(r'^#\s*(TODO|SKIP)\b\s*(.*)$', rest, re.I)
        if d:
            directive, msg = d.group(1).upper(), d.group(2)
        if directive == 'SKIP':
            kind = 'skip'
        elif directive == 'TODO':
            kind = 'todo'     # incomplete: a disagreement with TI
        elif ok:
            kind = 'ok'
        else:
            kind = 'fail'
        if kind != 'ok' and not msg and notes:
            msg = notes[-1]
        cases.append((kind, path, msg))
        notes = []

    count = {k: sum(1 for c in cases if c[0] == k)
             for k in ('ok', 'todo', 'fail', 'skip')}
    paths = [c[1] for c in cases]
    prefix = os.path.commonpath(paths) if len(paths) > 1 else ''
    if prefix in ('', '/'):
        prefix = ''

    def rel(path):
        return path[len(prefix) + 1:] if prefix and \
            path.startswith(prefix + '/') else path

    for kind in ('skip', 'fail', 'todo'):
        sel = [c for c in cases if c[0] == kind]
        for c in sel[:DETAIL_LINES]:
            print('STRICT-%s %s: %s' % (kind.upper(), c[1], short(c[2])))
        if len(sel) > DETAIL_LINES:
            print('STRICT-%s %s: %d more, named below'
                  % (kind.upper(), name, len(sel) - DETAIL_LINES))
    if p.returncode != 0 or bail:
        for e in (bail or '', *p.stderr.splitlines()[-4:]):
            if e:
                print('STRICT-STDERR %s: %s' % (name, short(e)))
    bad = [(k, [rel(c[1]) for c in cases if c[0] == k])
           for k in ('todo', 'fail', 'skip')]
    bad = [(k, v) for k, v in bad if v]
    if bad:
        print('STRICT-NOTOK %s (under %s): %s' % (
            name, prefix or '/', '; '.join('%s: %s' % (k, ', '.join(v))
                                           for k, v in bad)))
    missing = plan is not None and len(cases) < plan
    good = (p.returncode == 0 and not bail and not missing and
            count['todo'] == 0 and count['fail'] == 0 and len(cases) > 0)
    print('STRICT %s: %d cases (plan %s): %d ok, %d todo, %d fail, %d skip; '
          'exit %d; strict %s' % (name, len(cases),
                                  plan if plan is not None else '?',
                                  count['ok'], count['todo'], count['fail'],
                                  count['skip'], p.returncode,
                                  'pass' if good else 'FAIL'))
    sys.stdout.flush()
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())
