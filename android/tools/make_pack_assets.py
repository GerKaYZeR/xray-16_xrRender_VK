#!/usr/bin/env python3
"""Собирает assets/pack (общая основа + оверлеи игр) для полного APK (см. PackInstaller.kt).

    make_pack_assets.py <каталог-assets> <id-пакета>

В <каталог-assets>/pack кладутся:

  * base/  -- fsgame.ltx (res/fsgame.ltx) и общие для ТЧ/ЧН/ЗП файлы gamedata
              (один экземпляр шейдеров и ресурсов на всех);
  * cop/   -- оверлей Зова Припяти: res/gamedata + android/gamedata (мобильные
              скрипты, сенсорный интерфейс, текстуры и звуки) за вычетом общего;
  * cs/    -- оверлей Чистого неба (android/pack/cs) и свой fsgame.ltx;
  * soc/   -- оверлей Тени Чернобыля (android/pack/soc: пути config/ вместо
              configs/, свой fsgame.ltx и свои тексты в кодировке игры).

В каждом каталоге пакета лежит manifest.txt: первая строка `id<TAB>метка`,
дальше `путь<TAB>размер<TAB>o` (путь -- относительно корня игры, куда ставится пак).
PackInstaller ставит base, затем оверлей выбранной игры, и только потом пишет
.pack_id в корень игры.

Перекодировка текстов такая же, как в android/tools/push-gamedata.sh и
build_scripts/syncpack.py: configs/text/<язык>/ui_st_*.xml (и config/text/... у ТЧ)
из UTF-8 в cp1251 для rus/ukr и в cp1252 для остальных языков. Служебные файлы
(скрытые, *.log, android/gamedata/ui_overlay) в пакет не попадают.
"""
import hashlib
import os
import shutil
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
GAMES = (
    ("cop", "Зов Припяти"),
    ("cs", "Чистое небо"),
    ("soc", "Тень Чернобыля"),
)
GAMEDATA = "gamedata"
MANIFEST = "manifest.txt"


def convert_text(rel: str, data: bytes) -> bytes:
    parts = rel.split("/")
    # write_tree передаёт путь с префиксом gamedata/ (как он лежит в паке).
    if parts and parts[0] == GAMEDATA:
        parts = parts[1:]
    if (len(parts) >= 4 and parts[0] in ("configs", "config") and parts[1] == "text"
            and parts[3].lower().startswith("ui_st_") and parts[3].endswith(".xml")):
        enc = "cp1251" if parts[2] in ("rus", "ukr") else "cp1252"
        try:
            return data.decode("utf-8").encode(enc, errors="replace")
        except UnicodeDecodeError:
            pass
    return data


class Entry:
    __slots__ = ("src", "convert")

    def __init__(self, src: Path, convert: bool):
        self.src = src
        self.convert = convert


def scan_layer(out, base: Path, *, convert: bool = False, skip_ui: bool = False, map_soc: bool = False) -> None:
    if not base.is_dir():
        return
    for dirpath, dirnames, filenames in os.walk(base):
        current = Path(dirpath)
        rel_dir = current.relative_to(base)
        dirnames[:] = sorted(d for d in dirnames if not d.startswith("."))
        if skip_ui and rel_dir == Path("."):
            dirnames[:] = [d for d in dirnames if d != "ui_overlay"]
        for name in sorted(filenames):
            if name.startswith(".") or name.endswith(".log"):
                continue
            rel = (rel_dir / name).as_posix()
            if map_soc and rel.startswith("configs/"):
                rel = "config/" + rel[len("configs/"):]
            out[rel] = Entry(current / name, convert)


def read_remove(path: Path) -> set:
    if not path.is_file():
        return set()
    out = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            out.add(line)
    return out


_hash_cache = {}
_data_cache = {}


def entry_data(rel: str, e: Entry):
    """Байты после перекодировки (для маленьких текстов) или None для обычного файла."""
    if not e.convert:
        return None
    key = (str(e.src), rel)
    data = _data_cache.get(key)
    if data is None:
        data = convert_text(rel, e.src.read_bytes())
        _data_cache[key] = data
    return data


def entry_hash(rel: str, e: Entry) -> str:
    key = (str(e.src), e.convert, rel if e.convert else "")
    h = _hash_cache.get(key)
    if h is not None:
        return h
    if e.convert:
        h = hashlib.sha256(entry_data(rel, e)).hexdigest()
    else:
        digest = hashlib.sha256()
        with e.src.open("rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                digest.update(chunk)
        h = digest.hexdigest()
    _hash_cache[key] = h
    return h


def entry_size(rel: str, e: Entry) -> int:
    data = entry_data(rel, e)
    return len(data) if data is not None else e.src.stat().st_size


def write_tree(pack_dir: Path, entries: dict) -> list:
    if pack_dir.exists():
        shutil.rmtree(pack_dir)
    pack_dir.mkdir(parents=True)
    files = []
    for rel in sorted(entries):
        e = entries[rel]
        out = pack_dir / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        data = entry_data(rel, e)
        if data is not None:
            out.write_bytes(data)
        else:
            shutil.copyfile(e.src, out)
        files.append((rel, out.stat().st_size))
    return files


def write_manifest(pack_dir: Path, pack_id: str, files: list) -> None:
    lines = [f"id\t{pack_id}"]
    lines += [f"{rel}\t{size}\to" for rel, size in files]
    (pack_dir / MANIFEST).write_text("\n".join(lines) + "\n", encoding="utf-8")


def build_entries(fsgame: Path, gamedata: dict, *, include_fsgame: bool, fsgame_override: Path = None) -> dict:
    entries = {}
    if include_fsgame:
        entries["fsgame.ltx"] = Entry(fsgame_override or fsgame, False)
    for rel, e in gamedata.items():
        entries[f"{GAMEDATA}/{rel}"] = e
    return entries


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} <assets-dir> <pack-id>", file=sys.stderr)
        return 2

    assets_dir = Path(sys.argv[1]).resolve()
    pack_id = sys.argv[2]
    pack_root = assets_dir / "pack"
    if pack_root.exists():
        shutil.rmtree(pack_root)
    pack_root.mkdir(parents=True)

    fsgame_src = REPO / "res" / "fsgame.ltx"
    if not fsgame_src.is_file():
        print(f"ERROR: missing {fsgame_src}", file=sys.stderr)
        return 1

    # ---- Логические деревья gamedata каждой игры (путь в игре -> источник) ----
    cop = {}
    scan_layer(cop, REPO / "res" / GAMEDATA)
    scan_layer(cop, REPO / "android" / GAMEDATA, convert=True, skip_ui=True)

    cs = dict(cop)
    for rel in read_remove(REPO / "android" / "pack" / "cs" / "remove.txt"):
        cs.pop(rel, None)
    scan_layer(cs, REPO / "android" / "pack" / "cs" / GAMEDATA)

    soc = {("config/" + rel[len("configs/"):] if rel.startswith("configs/") else rel): e
           for rel, e in cop.items()}
    for rel in read_remove(REPO / "android" / "pack" / "soc" / "remove.txt"):
        soc.pop(rel, None)
    scan_layer(soc, REPO / "android" / "pack" / "soc" / GAMEDATA)

    trees = {"cop": cop, "cs": cs, "soc": soc}
    hashes = {}
    for gid, tree in trees.items():
        hashes[gid] = {rel: entry_hash(rel, e) for rel, e in tree.items()}

    # ---- Общая основа: одинаковая во всех трёх играх ----
    base_rels = {rel for rel, h in hashes["cop"].items()
                 if hashes["cs"].get(rel) == h and hashes["soc"].get(rel) == h}
    base_gamedata = {rel: cop[rel] for rel in base_rels}
    base_files = write_tree(pack_root / "base", build_entries(fsgame_src, base_gamedata, include_fsgame=True))
    write_manifest(pack_root / "base", pack_id, base_files)

    # ---- Оверлеи игр: всё, чего нет в основе или что отличается от неё ----
    for gid, title in GAMES:
        tree = trees[gid]
        overlay = {rel: e for rel, e in tree.items() if rel not in base_rels}
        fsgame_override = None
        if gid != "cop":
            ov_fsgame = REPO / "android" / "pack" / gid / "fsgame.ltx"
            if ov_fsgame.is_file():
                fsgame_override = ov_fsgame
        files = write_tree(pack_root / gid, build_entries(
            fsgame_src, overlay, include_fsgame=fsgame_override is not None, fsgame_override=fsgame_override))
        write_manifest(pack_root / gid, f"{pack_id}-{gid}", files)
        print(f"assets/pack/{gid} ({title}): {len(files)} files, "
              f"{sum(s for _, s in files) / (1 << 20):.1f} MiB")

    base_total = sum(s for _, s in base_files)
    print(f"assets/pack/base: {len(base_files)} files ({base_total / (1 << 20):.1f} MiB), id={pack_id}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
