#!/usr/bin/env python3
"""cpu_callers.py <cpu_prof.txt> <libmain.so> <подстрока листа> [--depth N]

Кто вызывает листовую функцию (по подстроке имени/модуля): сводка по ближайшим
вызывающим из libmain.so. Для memcpy/memset и т.п. -- libc.so+...
"""
import collections, subprocess, sys, os
path, lib, leaf = sys.argv[1], sys.argv[2], sys.argv[3]
depth = int(sys.argv[sys.argv.index("--depth") + 1]) if "--depth" in sys.argv else 1
rows = [l.split() for l in open(path) if len(l.split()) > 1]
offs = sorted({p for r in rows for p in r[1:] if "+" not in p and not p.startswith("?")}, key=lambda x: int(x, 16))
ndk = os.path.expanduser("~/toolchains/android-ndk-r27d/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-addr2line")
names = {}
for i in range(0, len(offs), 4000):
    chunk = offs[i:i+4000]
    out = subprocess.run([ndk, "-f", "-C", "-e", lib] + ["0x%x" % (int(o, 16) - 1) for o in chunk], capture_output=True, text=True).stdout.splitlines()
    for j, o in enumerate(chunk):
        names[o] = out[2*j] if 2*j < len(out) else "?"
nm = lambda p: names.get(p, p)
cnt = collections.Counter(); tot = 0
for r in rows:
    if leaf not in nm(r[1]):
        continue
    tot += 1
    callers = []
    for p in r[2:]:
        n = nm(p)
        if "+" in n or n.startswith("?"):  # чужой модуль
            continue
        callers.append(n[:90])
        if len(callers) >= depth:
            break
    cnt[" <- ".join(callers)] += 1
print("всего", tot)
for k, v in cnt.most_common(25):
    print("%5d  %s" % (v, k))
