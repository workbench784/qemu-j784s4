#!/usr/bin/env python3
#
# Boot TI's Linux on j784s4-evm to the shell prompt, with or without the
# MMIO capture, and report the time to the prompt and the capture's
# state (QMP mmio-capture status). For the MMIO capture's tests and
# overhead runs.
#
# Copyright (c) 2026 Vectorfield
#
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Usage: j784s4-capture-boot.py --qemu QEMU --kernel Image --dtb DTB
#            --initrd CPIO --console LOG [--capture FILE] [--blocks LIST]
#            [--format jsonl|bin] [--timeout S] [-- extra QEMU args]
# --input LINE is typed at the prompt, then the run waits for --until
# TEXT on the console (or the timeout).
# Prints one line "prompt S records N bytes B" (or "no prompt") and the
# command line; the console goes to --console.

import argparse
import json
import os
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time

PROMPTS = (b"~ # ", b"/ # ")


def qmp(path, cmds):
    s = socket.socket(socket.AF_UNIX)
    s.connect(path)
    f = s.makefile("rw")
    json.loads(f.readline())
    out = []
    for c in [{"execute": "qmp_capabilities"}] + cmds:
        f.write(json.dumps(c) + "\n")
        f.flush()
        while True:
            r = json.loads(f.readline())
            if "return" in r or "error" in r:
                out.append(r)
                break
    s.close()
    return out[1:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--dtb", required=True)
    ap.add_argument("--initrd", required=True)
    ap.add_argument("--console", required=True)
    ap.add_argument("--capture")
    ap.add_argument("--blocks")
    ap.add_argument("--format")
    ap.add_argument("--timeout", type=float, default=240)
    ap.add_argument("--input", help="a line typed at the prompt")
    ap.add_argument("--until", help="after --input, wait for this text")
    ap.add_argument("extra", nargs="*")
    a = ap.parse_args()

    tmp = tempfile.mkdtemp(prefix="j7cap-")
    sock = os.path.join(tmp, "qmp.sock")
    args = [a.qemu, "-machine", "j784s4-evm", "-m", "2G", "-nographic",
            "-kernel", a.kernel, "-dtb", a.dtb, "-initrd", a.initrd,
            "-append", "console=ttyS2,115200n8 "
            "earlycon=ns16550a,mmio32,0x02880000 rdinit=/init",
            "-qmp", "unix:%s,server=on,wait=off" % sock]
    if a.capture:
        args += ["-global", "ti-j784s4.capture-file=" + a.capture]
        if a.blocks:
            args += ["-global", "ti-j784s4.capture-blocks=" + a.blocks]
        if a.format:
            args += ["-global", "ti-j784s4.capture-format=" + a.format]
    args += a.extra
    print("command:", " ".join(args), flush=True)

    t0 = time.monotonic()
    p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    seen = b""
    prompt = None
    with open(a.console, "wb") as con:
        while time.monotonic() - t0 < a.timeout:
            r, _, _ = select.select([p.stdout], [], [], 1)
            if not r:
                if p.poll() is not None:
                    break
                continue
            chunk = os.read(p.stdout.fileno(), 65536)
            if not chunk:
                break
            con.write(chunk)
            seen = (seen + chunk)[-4096:]
            if prompt is None and any(x in seen for x in PROMPTS):
                prompt = time.monotonic() - t0
                if not a.input:
                    break
                p.stdin.write(a.input.encode() + b"\n")
                p.stdin.flush()
                seen = b""
                continue
            if prompt is not None and a.until and \
                    a.until.encode() in seen:
                break
        status = None
        if p.poll() is None:
            try:
                res = qmp(sock, [{"execute": "mmio-capture",
                                  "arguments": {"action": "flush"}},
                                 {"execute": "quit"}])
                status = res[0].get("return", res[0].get("error"))
            except OSError as e:
                status = "qmp: %s" % e
        try:
            rest, _ = p.communicate(timeout=30)
            con.write(rest)
        except subprocess.TimeoutExpired:
            p.kill()
            p.communicate()
    shutil.rmtree(tmp, ignore_errors=True)
    size = os.path.getsize(a.capture) if a.capture and \
        os.path.exists(a.capture) else 0
    print("prompt %s capture %s bytes %d exit %s" % (
        "%.1f s" % prompt if prompt else "not seen", json.dumps(status), size,
        p.returncode), flush=True)
    sys.exit(0 if prompt else 1)


if __name__ == "__main__":
    main()
