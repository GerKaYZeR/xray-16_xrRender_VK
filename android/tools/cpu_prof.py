#!/usr/bin/env python3
"""Разбор cpu_prof.txt (console cpu_sample): плоский и включающий профиль по функциям.

cpu_prof.py <cpu_prof.txt> <libmain.so без strip> [--top N] [--tid ПОТОК]

Строка файла: поток, затем смещения стека (первое -- где был процессор). Смещения --
в libmain.so; чужие модули -- «имя+смещение». Символы берёт llvm-addr2line.
"""
import collections
import subprocess
import sys
import os

def main():
    path, lib = sys.argv[1], sys.argv[2]
    top = 40
    only_tid = None
    if "--top" in sys.argv:
        top = int(sys.argv[sys.argv.index("--top") + 1])
    if "--tid" in sys.argv:
        only_tid = sys.argv[sys.argv.index("--tid") + 1]
    rows = []
    offs = set()
    for line in open(path):
        parts = line.split()
        if len(parts) < 2:
            continue
        rows.append(parts)
        for p in parts[1:]:
            if "+" not in p and not p.startswith("?"):
                offs.add(p)
    offs = sorted(offs, key=lambda x: int(x, 16))
    ndk = os.path.expanduser("~/toolchains/android-ndk-r27d/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-addr2line")
    names = {}
    # пачками: -f -C -i не нужен, одна функция на адрес (адрес возврата -1 -- внутри вызова)
    for i in range(0, len(offs), 4000):
        chunk = offs[i:i + 4000]
        # для кадров выше листа pc -- адрес возврата; вычитаем 1
        args = [ndk, "-f", "-C", "-e", lib] + ["0x%x" % (int(o, 16) - 1) for o in chunk]
        out = subprocess.run(args, capture_output=True, text=True).stdout.splitlines()
        for j, o in enumerate(chunk):
            fn = out[2 * j] if 2 * j < len(out) else "?"
            names[o] = fn
    def nm(p):
        if p in names:
            return names[p]
        return p
    flat = collections.Counter()
    incl = collections.Counter()
    thr = collections.Counter()
    total = 0
    for r in rows:
        if only_tid and r[0] != only_tid:
            continue
        total += 1
        thr[r[0]] += 1
        flat[nm(r[1])] += 1
        seen = set()
        for p in r[1:]:
            n = nm(p)
            if n not in seen:
                seen.add(n)
                incl[n] += 1
    print("выборок", total, " потоки:", dict(thr.most_common(10)))
    print("--- по листу (self)")
    for n, c in flat.most_common(top):
        print("%6.2f%% %6d  %s" % (100.0 * c / total, c, n[:150]))
    print("--- включающий")
    for n, c in incl.most_common(top):
        print("%6.2f%% %6d  %s" % (100.0 * c / total, c, n[:150]))

main()
