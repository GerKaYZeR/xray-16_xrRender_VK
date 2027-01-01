#!/usr/bin/env python3
"""Правки без нового APK: шейдеры, скрипты, настройки, меню, тексты (см. HotFix.kt).

    make_hotfix.py <выпущенный.apk> <номер> <куда> [--key ключ.pem] [--date ГГГГ-ММ-ДД] [--empty]

Собирает данные игры из текущих исходников так же, как полная сборка (make_pack_assets.py), сравнивает с тем, что лежит
в выпущенном APK, и кладёт в архив всю разницу. Сравнение всегда с APK, поэтому правки накопительные: игроку нужен только
последний архив, сколько бы он ни пропустил.

Получаются два файла, оба -- в релиз этой версии (v<версия>):

    hotfix-<код>-<номер>.zip   файлы правок, имя внутри -- sha256
    hotfix-<код>.txt           подписанный список; лаунчер читает его первым

Сначала выкладывать архив, потом список (gh release upload --clobber). Номер каждый раз больше прежнего: меньший или
тот же лаунчер не возьмёт. Отозвать правки у всех: --empty со следующим номером -- файлы вернутся к выпущенным.

Движок так не обновить. Если шейдер или скрипт требует новой команды или константы движка, на старом APK он сломается:
такие правки -- только с новым APK. Скрипт предупреждает, если с выпуска менялись исходники движка.

Закрытый ключ хранится вне репозитория (~/.config/openxray-mobile/hotfix_key.pem), открытый -- в HotFix.kt.
"""
import argparse
import base64
import datetime
import hashlib
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
GAMES = ("cop", "cs", "soc")
KEY = Path.home() / ".config/openxray-mobile/hotfix_key.pem"


def die(text: str):
    print(f"ОШИБКА: {text}", file=sys.stderr)
    raise SystemExit(1)


def merged(layers: dict) -> dict:
    """{игра: {путь: данные}} -- что в итоге окажется в папке игры: основа, поверх неё слой игры."""
    return {g: {**layers["base"], **layers[g]} for g in GAMES}


def read_apk(apk: Path):
    layers = {name: {} for name in ("base",) + GAMES}
    with zipfile.ZipFile(apk) as z:
        pack_id = z.read("assets/pack/base/manifest.txt").decode("utf-8").split("\n", 1)[0].split("\t")[1]
        for i in z.infolist():
            m = re.fullmatch(r"assets/pack/(base|cop|cs|soc)/(.+)", i.filename)
            if m and m[2] != "manifest.txt" and not i.is_dir():
                layers[m[1]][m[2]] = z.read(i)
    m = re.fullmatch(r"(.+)-(\d+)-[0-9a-f]{8}", pack_id) or re.fullmatch(r"(.+)-(\d+)", pack_id)
    if not m:
        die(f"не понимаю метку пакета {pack_id}")
    return m[1], int(m[2]), merged(layers)


def read_tree():
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([sys.executable, str(REPO / "android/tools/make_pack_assets.py"), tmp, "hotfix"],
                       check=True, stdout=subprocess.DEVNULL)
        pack = Path(tmp) / "pack"
        layers = {}
        for name in ("base",) + GAMES:
            root = pack / name
            layers[name] = {p.relative_to(root).as_posix(): p.read_bytes()
                            for p in root.rglob("*") if p.is_file() and p != root / "manifest.txt"}
        return merged(layers)


def main() -> int:
    a = argparse.ArgumentParser()
    a.add_argument("apk", type=Path)
    a.add_argument("number", type=int)
    a.add_argument("out", type=Path)
    a.add_argument("--key", type=Path, default=KEY)
    a.add_argument("--date", default=datetime.date.today().isoformat())
    a.add_argument("--empty", action="store_true")
    o = a.parse_args()
    if o.number < 1:
        die("номер начинается с 1")
    if not o.key.is_file():
        die(f"нет ключа {o.key}")

    name, code, old = read_apk(o.apk)
    new = old if o.empty else read_tree()
    files, lines = {}, {}
    for g in GAMES:
        for path in sorted(set(old[g]) | set(new[g])):
            data = new[g].get(path)
            if data == old[g].get(path):
                continue
            if data is None:
                line = ("-", path)
            else:
                sha = hashlib.sha256(data).hexdigest()
                files[sha] = data
                line = ("+", path, str(len(data)), sha)
            lines.setdefault(line, []).append(g)
    if not lines and not o.empty:
        die("файлы совпадают с выпущенным APK, выкладывать нечего")

    o.out.mkdir(parents=True, exist_ok=True)
    zip_path = o.out / f"hotfix-{code}-{o.number}.zip"
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for sha in sorted(files):
            z.writestr(zipfile.ZipInfo(sha, (2027, 1, 1, 0, 0, 0)), files[sha], zipfile.ZIP_DEFLATED, 9)
    zipped = zip_path.read_bytes()

    text = [f"hotfix\t{code}\t{o.number}\t{o.date}", f"zip\t{len(zipped)}\t{hashlib.sha256(zipped).hexdigest()}"]
    text += ["\t".join((line[0], ",".join(games)) + line[1:]) for line, games in lines.items()]
    body = ("\n".join(text) + "\n").encode("utf-8")
    sig = subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(o.key)], input=body, capture_output=True, check=True).stdout
    list_path = o.out / f"hotfix-{code}.txt"
    list_path.write_bytes(b"sig\t" + base64.b64encode(sig) + b"\n" + body)

    print(f"{name} (код {code}), правки {o.number}: файлов {len(files)}, архив {len(zipped) / 1024:.0f} КБ")
    for line, games in lines.items():
        print(f"  {line[0]} {line[1]}  [{', '.join(games)}]")
    tag = f"v{name}"
    r = subprocess.run(["git", "-C", str(REPO), "diff", "--stat", tag, "--", "src", "Externals"], capture_output=True, text=True)
    if r.returncode != 0:
        print(f"! тега {tag} нет, менялся ли движок -- не проверено")
    elif r.stdout.strip():
        print(f"! с {tag} менялся движок ({r.stdout.strip().splitlines()[-1].strip()}): убедитесь, что правки работают и на старом")
    print(f"\ngh release upload {tag} {zip_path} --clobber && gh release upload {tag} {list_path} --clobber")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
