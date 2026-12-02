#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Independent functional check of suspend and wake-up: a black-box probe that runs
# beside a guest booted through TI's own chain (tools/uboot-console-run.sh
# with sleep-indep-suspend*.steps) and says where a suspend/wake cycle stops:
# "no wake" against "wake, then no resume".  It looks only at what the
# machine shows from outside: QMP query-status and events, the monitor's
# "info cpus" / "info registers -a", the SoC's registers read over the qtest
# socket, and (mode gpio) it moves the PMIC's GPIO4 pin, which is SW15's wake
# on TI's EVM (SDK 3.3.2.2.3.1 "Press SW15 push button"; SLVUCI2A 6.2.3
# GPIO4/WKUP1, falling edge).  Written from TI's documents only; the model's
# code was not read.
#
#   python3 -I sleep-indep-wake-probe.py QMP_SOCK QTEST_SOCK REPORT MODE [WAIT_S [SUSP_WAIT_S]]
#     MODE  gpio: 8 s after the suspend (or after SUSP_WAIT_S without one), GPIO4 high then low
#           rtc:  touch nothing, the guest armed the PMIC's RTC alarm
#           qmp:  8 s after the SUSPEND event, QMP system_wakeup
#     WAIT_S  how long to watch after the wake stimulus [60]
#     SUSP_WAIT_S  how long to wait for the suspend after the probe's start [90]
# The guest's QEMU needs: -qmp unix:QMP_SOCK,server=on,wait=off
#                         -qtest unix:QTEST_SOCK,server=on,wait=off
import json
import socket
import sys
import time

qmp_path, qtest_path, report, mode = sys.argv[1:5]
wait_s = float(sys.argv[5]) if len(sys.argv) > 5 else 60.0
susp_wait = float(sys.argv[6]) if len(sys.argv) > 6 else 90.0
out = open(report, "a")
t0 = time.time()


def say(msg):
    out.write("[probe %7.1fs] %s\n" % (time.time() - t0, msg))
    out.flush()


def connect(path, tmo):
    end = time.time() + tmo
    while True:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            s.connect(path)
            return s
        except OSError:
            s.close()
            if time.time() > end:
                raise
            time.sleep(1)


class Qmp:
    def __init__(self, path):
        self.s = connect(path, 600)
        self.buf = b""
        self.events = []
        self._msg(30)                       # greeting
        self.cmd("qmp_capabilities")

    def _msg(self, tmo):
        end = time.time() + tmo
        while b"\n" not in self.buf:
            left = end - time.time()
            if left <= 0:
                return None
            self.s.settimeout(left)
            try:
                d = self.s.recv(65536)
            except socket.timeout:
                return None
            if not d:
                raise EOFError("QMP closed")
            self.buf += d
        line, _, self.buf = self.buf.partition(b"\n")
        return json.loads(line)

    def poll(self, tmo):
        m = self._msg(tmo)
        if m is not None and "event" in m:
            self.events.append(m)
            say("QMP event %s %s" % (m["event"], json.dumps(m.get("data", {}))))
        return m

    def cmd(self, name, **args):
        req = {"execute": name}
        if args:
            req["arguments"] = args
        self.s.sendall(json.dumps(req).encode() + b"\n")
        while True:
            m = self._msg(60)
            if m is None:
                return {"error": "no answer in 60 s"}
            if "event" in m:
                self.events.append(m)
                say("QMP event %s %s" % (m["event"],
                                         json.dumps(m.get("data", {}))))
                continue
            return m

    def hmp(self, line):
        r = self.cmd("human-monitor-command", **{"command-line": line})
        return r.get("return", str(r))

    def status(self):
        r = self.cmd("query-status")
        return r.get("return", {}).get("status", str(r))


class Qtest:
    def __init__(self, path):
        self.s = connect(path, 60)
        self.f = self.s.makefile("rwb", buffering=0)

    def cmd(self, line):
        self.f.write(line.encode() + b"\n")
        while True:
            r = self.f.readline().decode().strip()
            if not r.startswith("IRQ "):
                return r

    def readl(self, addr):
        r = self.cmd("readl 0x%x" % addr)
        return r.split()[1] if r.startswith("OK ") else r


WKUP = 0x43000000
REGS = [
    ("WKUP_DEVSTAT", WKUP + 0x30), ("RESET_SRC_STAT", WKUP + 0x50),
    ("PMCTRL_SYS", WKUP + 0x14080), ("PMCTRL_IO_0", WKUP + 0x14084),
    ("PMCTRL_IO_1", WKUP + 0x14088), ("DEEPSLEEP_CTRL", WKUP + 0x18160),
    ("RST_STAT", WKUP + 0x18178), ("MCU_GEN_WAKE_CTRL", WKUP + 0x18310),
    ("MCU_GEN_WAKE_STAT0", WKUP + 0x18318),
    ("MCU_GEN_WAKE_STAT1", WKUP + 0x1831c),
    ("WKUP_PADCONFIG47", WKUP + 0x1c0bc),
    ("MCU_PSRAM lpm_scratch", 0x40280000),
    ("MSMC 0x70000000 (TF-A text)", 0x70000000),
    ("DDR 0x80000000", 0x80000000),
]


def snapshot(qmp, qt, what):
    say("---- snapshot: %s ----" % what)
    say("query-status: %s" % qmp.status())
    say("info cpus:\n" + qmp.hmp("info cpus").rstrip())
    reg = qmp.hmp("info registers -a")
    keep = [ln for ln in reg.splitlines()
            if ln.startswith("CPU#") or "PC=" in ln or "PSTATE=" in ln
            or ln.startswith("R15=") or "PSR=" in ln]
    say("info registers -a (PC / PSTATE lines):\n" + "\n".join(keep))
    say("registers over qtest: " + ", ".join(
        "%s=%s" % (n, qt.readl(a)) for n, a in REGS))
    for path in ("/machine/pmic-a", "/machine/soc"):
        r = qmp.cmd("qom-list", path=path)
        props = []
        for p in r.get("return", []):
            if p["type"] in ("bool", "uint8", "uint16", "uint32", "uint64",
                             "int", "str", "string"):
                v = qmp.cmd("qom-get", path=path, property=p["name"])
                val = str(v.get("return", "?")).split("\n")[0][:60]
                props.append("%s=%s" % (p["name"], val))
        say("qom %s: %s" % (path, " ".join(props)))


def main():
    say("probe start, mode %s; waiting for QMP at %s" % (mode, qmp_path))
    qmp = Qmp(qmp_path)
    qt = Qtest(qtest_path)
    say("connected; status %s" % qmp.status())
    r = qmp.cmd("qom-list", path="/machine/pmic-a")
    say("qom-list /machine/pmic-a: " + " ".join(
        "%s(%s)" % (p["name"], p["type"]) for p in r.get("return", [])))
    if mode == "gpio":
        # SW15 not pressed: the wake pin idles high (SLVUCI2A 6.2.3 note)
        say("GPIO4 high (idle): " + qt.cmd("set_irq_in /machine/pmic-a gpio 3 1"))
    # wait for the suspend: the SUSPEND event, or the status "suspended"
    t_susp = None
    t_wait = time.time()
    while t_susp is None and time.time() - t_wait < susp_wait:
        m = qmp.poll(2)
        if (m is not None and m.get("event") == "SUSPEND") or \
                qmp.status() == "suspended":
            t_susp = time.time()
    if t_susp is None:
        say("NO SUSPEND: no SUSPEND event and status '%s' %.0f s after the "
            "probe's start: the machine did not enter its low-power state"
            % (qmp.status(), susp_wait))
    else:
        say("SUSPEND seen: the machine entered its low-power state")
    time.sleep(3)
    snapshot(qmp, qt, "before any wake stimulus")
    if mode == "gpio":
        time.sleep(5)
        say("wake stimulus: PMIC GPIO4 falling edge (SW15): " +
            qt.cmd("set_irq_in /machine/pmic-a gpio 3 0"))
    elif mode == "qmp":
        time.sleep(5)
        say("wake stimulus: QMP system_wakeup: %s" % qmp.cmd("system_wakeup"))
    else:
        say("wake stimulus: none from here (the guest's RTC alarm, +20 s)")
    t_stim = time.time()
    last = None
    woke = None
    marks = [5, 30, wait_s]
    while time.time() - t_stim < wait_s + 1:
        qmp.poll(1)
        st = qmp.status()
        if st != last:
            say("query-status now: %s (%.1f s after the stimulus point)"
                % (st, time.time() - t_stim))
            if last is not None and st == "running" and woke is None:
                woke = time.time() - t_stim
            last = st
        if marks and time.time() - t_stim >= marks[0]:
            snapshot(qmp, qt, "%.0f s after the stimulus point" % marks.pop(0))
    names = [e["event"] for e in qmp.events]
    say("events seen in all: %s" % " ".join(names))
    say("VERDICT wake: %s" % (
        "the machine left 'suspended' %.1f s after the stimulus point" % woke
        if woke is not None else
        ("WAKEUP event seen" if "WAKEUP" in names else
         "NO WAKE: status stayed '%s', no WAKEUP event" % last)))
    say("probe end")


try:
    main()
except Exception as e:                      # the guest went away, or a timeout
    say("probe stopped: %r" % (e,))
