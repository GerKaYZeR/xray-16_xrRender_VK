#!/bin/bash
# Файлы мобильного интерфейса (android/gamedata) -> на устройство.
#
# Скрипты меню самой игры больше не правятся копиями: движок дописывает в них
# вызовы mobile_adapt.script при загрузке (xrScriptEngine/script_engine.cpp),
# так что мобильное работает и с оригинальными скриптами, и с модами.
#
# Usage: push-touch-options.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HERE/../gamedata"
DEV=/storage/emulated/0/Android/data/app.stalker.callofpripyat/files/gamedata
TMP="$(mktemp -d)"

# Тексты хранятся в UTF-8; игра читает байты как есть: кириллица -- cp1251,
# латинские языки (шрифты _west) -- cp1252.
LANGS=$(ls "$ROOT/configs/text")
for lang in $LANGS; do
    case $lang in rus|ukr) cp=cp1251 ;; *) cp=cp1252 ;; esac
    mkdir -p "$TMP/text/$lang"
    iconv -f utf-8 -t $cp "$ROOT/configs/text/$lang/ui_st_touch.xml" > "$TMP/text/$lang/ui_st_touch.xml"
    adb shell mkdir -p "$DEV/configs/text/$lang"
done

adb shell mkdir -p "$DEV/scripts" "$DEV/configs/ui"
# Прежние правленые копии скриптов меню -- убрать, иначе они заслоняют и
# оригиналы игры, и моды.
adb shell rm -f "$DEV/scripts/ui_main_menu.script" "$DEV/scripts/ui_mp_main.script" \
    "$DEV/scripts/ui_mm_opt_main.script" "$DEV/scripts/ui_mm_opt_gameplay.script" \
    "$DEV/scripts/ui_mm_opt_controls.script"
adb push "$ROOT"/scripts/*.script "$DEV/scripts/"
adb push "$ROOT/configs/ui/ui_mm_opt_touch.xml" "$ROOT/configs/ui/ui_mm_opt_touch_16.xml" "$DEV/configs/ui/"
for lang in $LANGS; do
    adb push "$TMP/text/$lang/ui_st_touch.xml" "$DEV/configs/text/$lang/"
done

rm -rf "$TMP"
echo done
