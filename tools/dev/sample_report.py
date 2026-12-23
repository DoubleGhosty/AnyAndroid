#!/usr/bin/env python3
"""Report of tools/dev/sample.cpp's samples: self and inclusive share per function.

  sample_report.py <samples.txt> <exe> [image base, default 140000000] [lines, default 45]

Samples whose leaf is a wait (NtWaitFor..., NtReadFile...) are dropped: what is left is CPU
time. A leaf outside the exe (ntdll, ucrtbase) is counted under its name in brackets, and
listed with its first caller in the exe. Needs addr2line (MSYS2 UCRT64) and an exe with
debug information (RelWithDebInfo).
"""
import subprocess, sys, collections

samples_path, exe = sys.argv[1], sys.argv[2]
base = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x140000000
idle = ("NtWaitFor", "ZwWaitFor", "NtDelayExecution", "NtRemoveIoCompletion", "NtReadFile", "ZwRemoveIo")
rows = []
for line in open(samples_path):
    p = line.split()
    if len(p) < 3:
        continue
    ext = p[2]
    if any(ext.startswith(x) for x in idle):
        continue
    rows.append((ext, [int(x, 16) for x in p[3:]]))
addrs = sorted({a for _, st in rows for a in st})
names = {}
B = 4000
for i in range(0, len(addrs), B):
    chunk = addrs[i:i + B]
    out = subprocess.run(["addr2line", "-f", "-C", "-e", exe] + [hex(a + base) for a in chunk],
                         capture_output=True, text=True).stdout.splitlines()
    for j, a in enumerate(chunk):
        names[a] = out[2 * j] if 2 * j < len(out) else "?"
N = len(rows)
self_c = collections.Counter()
incl = collections.Counter()
ext_c = collections.Counter()
for ext, st in rows:
    fn = [names[a] for a in st]
    leaf = fn[0] if fn else "?"
    if ext != "-":
        ext_c[ext + " <- " + leaf[:80]] += 1
        self_c["[" + ext + "]"] += 1
    else:
        self_c[leaf] += 1
    for n in set(fn):
        incl[n] += 1
def short(s, n=150):
    return s if len(s) <= n else s[:n] + "…"
print("busy samples", N)
print("== self ==")
for n, c in self_c.most_common(int(sys.argv[4]) if len(sys.argv) > 4 else 45):
    print(f"{100*c/N:5.1f}% {c:6d} {short(n)}")
print("== external leaf (callers) ==")
for n, c in ext_c.most_common(15):
    print(f"{100*c/N:5.1f}% {c:6d} {short(n)}")
print("== inclusive ==")
for n, c in incl.most_common(60):
    print(f"{100*c/N:5.1f}% {c:6d} {short(n)}")
