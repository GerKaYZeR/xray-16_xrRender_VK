#!/usr/bin/env python3
"""Правки UI-файлов игры для Android: собрать их из оригиналов «Чистого неба».

ui_overlay.py <папка с оригиналами> <папка правок> <куда писать>

Оригиналы -- выгрузка fs_dump_dir $game_config$ ui\\ (файлы dd_ui~<имя>.xml)
или просто <имя>.xml. Оригиналы GSC в репозиторий не кладём -- только правки:

  <имя>.append.xml  фрагмент, дописывается перед закрывающим тегом корня
                    (узлы, которые код OpenXRay ждёт, а ЧН не имел);
  <имя>.replace     строки «старый текст => новый текст» (одна строка оригинала,
                    без отступов; заменяется первое вхождение);
  <имя>.attrs       строки «узел атрибут=значение ...»: атрибуты первого
                    элемента с таким тегом заменяются (или добавляются).
                    Пустые строки и строки с # пропускаются.

Кодировка -- как у оригинала (cp1251 или объявленная utf-8), переводы строк -- CRLF.
"""
import os
import re
import sys


def encoding_of(raw):
    # Файлы ЧН -- в cp1251, но часть объявляет utf-8 (или начинается с BOM).
    head = raw[:200].lower()
    if raw.startswith(bytes((0xEF, 0xBB, 0xBF))) or b'encoding="utf-8"' in head or b"encoding='utf-8'" in head:
        return "utf-8"
    return "cp1251"


def load_original(src, name):
    for candidate in ("dd_ui~" + name, name):
        p = os.path.join(src, candidate)
        if os.path.exists(p):
            raw = open(p, "rb").read()
            enc = encoding_of(raw)
            return raw.decode(enc), enc
    sys.exit("нет оригинала для " + name)


def apply_append(text, fragment):
    fragment = fragment.replace("\r\n", "\n").replace("\n", "\r\n")
    m = list(re.finditer(r"</\s*([A-Za-z_][\w]*)\s*>\s*$", text))
    if not m:
        sys.exit("не найден корень")
    at = m[-1].start()
    return text[:at] + fragment + text[at:]


def apply_attrs(text, rules):
    for line in rules.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        tag, *pairs = line.split()
        m = re.search(r"<%s(\s[^>]*?)?(/?)>" % re.escape(tag), text)
        if not m:
            sys.exit("нет узла " + tag)
        attrs = m.group(1) or ""
        for pair in pairs:
            key, value = pair.split("=", 1)
            value = value.strip('"')
            if re.search(r'\s%s\s*=\s*"[^"]*"' % re.escape(key), attrs):
                attrs = re.sub(r'(\s%s\s*=\s*)"[^"]*"' % re.escape(key), r'\g<1>"%s"' % value, attrs)
            else:
                attrs += ' %s="%s"' % (key, value)
        text = text[: m.start()] + "<%s%s%s>" % (tag, attrs, m.group(2)) + text[m.end():]
    return text


def apply_replace(text, rules):
    for line in rules.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        old, sep, new = line.partition(" => ")
        if not sep or old not in text:
            sys.exit("замена не найдена: " + line)
        text = text.replace(old, new, 1)
    return text


def main():
    src, patch_dir, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    files = {}
    for name in sorted(os.listdir(patch_dir)):
        for suffix in (".append.xml", ".attrs", ".replace"):
            if name.endswith(suffix):
                files.setdefault(name[: -len(suffix)] + ".xml", []).append((suffix, name))
    for target, patches in sorted(files.items()):
        text, enc = load_original(src, target)
        for suffix, name in patches:
            body = open(os.path.join(patch_dir, name), "rb").read().decode("utf-8")
            if suffix == ".append.xml":
                text = apply_append(text, body)
            elif suffix == ".replace":
                text = apply_replace(text, body)
            else:
                text = apply_attrs(text, body)
        open(os.path.join(out, target), "wb").write(text.encode(enc))
        print("  " + target)


if __name__ == "__main__":
    main()
