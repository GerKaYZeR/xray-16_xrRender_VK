#!/usr/bin/env python3
"""Собирает assets/pack для полного APK (см. PackInstaller.kt).

    make_pack_assets.py <каталог-assets> <id-пакета>

В <каталог-assets>/pack кладутся:

  * fsgame.ltx          -- из res/fsgame.ltx;
  * gamedata/           -- res/gamedata (шейдеры gl/gl_r1/r1/r2/r3, скрипты,
                           конфиги OpenXRay), поверх которой накладывается
                           android/gamedata (мобильные скрипты, сенсорный
                           интерфейс, текстуры и звуки);
  * manifest.txt        -- список файлов для PackInstaller: первая строка
                           `id<TAB>id пакета`, дальше `путь<TAB>размер<TAB>o`.

Перекодировка текстов такая же, как в android/tools/push-gamedata.sh и
build_scripts/syncpack.py: configs/text/<язык>/ui_st_*.xml из UTF-8 в cp1251
для rus/ukr и в cp1252 для остальных языков. Служебные файлы (скрытые,
*.log, android/gamedata/ui_overlay) в пакет не попадают.
"""
import os
import shutil
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SKIP_TOP_DIRS = {"ui_overlay"}


def convert_text(rel: str, data: bytes) -> bytes:
    parts = rel.split("/")
    if (len(parts) >= 4 and parts[0] == "configs" and parts[1] == "text"
            and parts[3].startswith("ui_st_") and parts[3].endswith(".xml")):
        enc = "cp1251" if parts[2] in ("rus", "ukr") else "cp1252"
        try:
            return data.decode("utf-8").encode(enc, errors="replace")
        except UnicodeDecodeError:
            pass
    return data


def copy_tree(src: Path, dst: Path, overlay: bool) -> None:
    for dirpath, dirnames, filenames in os.walk(src):
        current = Path(dirpath)
        rel_dir = current.relative_to(src)
        dirnames[:] = sorted(d for d in dirnames if not d.startswith("."))
        if overlay and rel_dir == Path("."):
            dirnames[:] = [d for d in dirnames if d not in SKIP_TOP_DIRS]
        for name in sorted(filenames):
            if name.startswith(".") or name.endswith(".log"):
                continue
            rel = (rel_dir / name).as_posix()
            out = dst / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            data = (current / name).read_bytes()
            if overlay:
                data = convert_text(rel, data)
            out.write_bytes(data)


def main() -> int:
    if len(sys.argv) != 3:
        print(f"usage: {sys.argv[0]} <assets-dir> <pack-id>", file=sys.stderr)
        return 2

    assets_dir = Path(sys.argv[1]).resolve()
    pack_id = sys.argv[2]
    pack_dir = assets_dir / "pack"
    if pack_dir.exists():
        shutil.rmtree(pack_dir)
    gamedata = pack_dir / "gamedata"
    gamedata.mkdir(parents=True)

    # База -- res/gamedata: там шейдеры, которых нет в архивах игры 2008 года.
    copy_tree(REPO / "res" / "gamedata", gamedata, overlay=False)
    # Мобильный слой поверх базы (перезаписывает совпадающие файлы).
    copy_tree(REPO / "android" / "gamedata", gamedata, overlay=True)

    fsgame_src = REPO / "res" / "fsgame.ltx"
    if not fsgame_src.is_file():
        print(f"ERROR: missing {fsgame_src}", file=sys.stderr)
        return 1
    shutil.copyfile(fsgame_src, pack_dir / "fsgame.ltx")

    files = []
    for dirpath, dirnames, filenames in os.walk(pack_dir):
        dirnames.sort()
        for name in sorted(filenames):
            full = Path(dirpath) / name
            rel = full.relative_to(pack_dir).as_posix()
            files.append((rel, full.stat().st_size))
    files.sort()

    lines = [f"id\t{pack_id}"]
    lines += [f"{rel}\t{size}\to" for rel, size in files]
    (pack_dir / "manifest.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    shaders = sum(1 for rel, _ in files if rel.startswith("gamedata/shaders/"))
    total = sum(size for _, size in files)
    print(f"assets/pack: {len(files)} files ({total / (1 << 20):.1f} MiB), "
          f"shaders={shaders}, id={pack_id}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
