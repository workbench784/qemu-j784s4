#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# QMP helper of sleep-run.sh: logs every QMP event with its time, and makes
# the wake DELAY seconds after each SUSPEND event:
#   sleep-qmp.py SOCKET LOG none|button|pad DELAY
# While the guest is suspended (SUSPEND .. WAKEUP) it puts a file named by
# QEMU's PID in $TOP/logs/.ninja-slots/suspended/ (when TOP is set), so a
# job watcher reading that folder never counts the guest as hung nor ends it.
import atexit, json, os, signal, socket, struct, sys, time
path, log, wake, delay = sys.argv[1], sys.argv[2], sys.argv[3], float(sys.argv[4])
out = open(log, "a", buffering=1)
t0 = time.time()
def say(s):
    out.write("%8.1f %s\n" % (time.time() - t0, s))
s = None
for _ in range(600):
    try:
        s = socket.socket(socket.AF_UNIX); s.connect(path); break
    except OSError:
        s = None; time.sleep(0.1)
if s is None:
    say("no QMP socket"); sys.exit(1)
qpid = struct.unpack("3i", s.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED,
                                        struct.calcsize("3i")))[0]
top = os.environ.get("TOP")
mdir = os.path.join(top, "logs", ".ninja-slots", "suspended") if top else None
marker = os.path.join(mdir, str(qpid)) if mdir else None
def unmark():
    if marker is None:
        return
    try:
        os.unlink(marker)
    except OSError:
        pass
def mark():
    if marker is None:
        return
    try:
        os.makedirs(mdir, exist_ok=True)
        open(marker, "w").close()
    except OSError as e:
        say("no suspended marker: %s" % e)
atexit.register(unmark)
# sleep-run.sh ends this helper with kill (SIGTERM): leave through atexit
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
# Plain recv() with select(): a makefile() reader that once hits its time-out
# raises "cannot read from timed out object" on every later read, which
# ended this helper silently at its first idle half second.
import select
buf = b""
def cmd(c, **a):
    s.sendall((json.dumps({"execute": c, "arguments": a} if a else
                          {"execute": c}) + "\n").encode())
def lines():
    global buf
    r, _, _ = select.select([s], [], [], 0.5)
    if not r:
        return []
    d = s.recv(65536)
    if not d:
        return None
    buf += d
    *done, buf = buf.split(b"\n")
    return done
cmd("qmp_capabilities")      # the greeting is read (and skipped) below
say("connected")
due = None
while True:
    got = lines()
    if got is None:
        say("QMP closed")
        break
    for line in got:
        try:
            m = json.loads(line)
        except ValueError:
            continue
        if "event" in m:
            say("event %s %s" % (m["event"], json.dumps(m.get("data", {}))))
            if m["event"] == "SUSPEND":
                mark()
                if wake != "none":
                    due = time.time() + delay
            elif m["event"] in ("WAKEUP", "RESET", "SHUTDOWN"):
                unmark()
        elif "error" in m:
            say("error %s" % json.dumps(m["error"]))
    if due and time.time() >= due:
        due = None
        if wake == "button":
            say("wake: system_wakeup (the PMIC's push button)")
            cmd("system_wakeup")
        elif wake == "pad":
            say("wake: /machine/wkup-pad-wake47 level = true")
            cmd("qom-set", path="/machine/wkup-pad-wake47", property="level", value=True)
