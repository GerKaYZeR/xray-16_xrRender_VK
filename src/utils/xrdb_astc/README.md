# xrdb_astc

Утилита для перепаковки архивов X-Ray (`.db` / `.xdb`) и конвертации текстур BCn (BC1–BC5) в ASTC KTX1. Внутри архива или на диске результат остаётся с расширением `.dds` — движок читает KTX1 по сигнатуре.

## Что умеет

- **Архив** (`.db`, `.xdb`): перепаковывает контейнер, заменяя подходящие DDS-записи на ASTC KTX1 (4x4 / 6x6 / 8x8 в зависимости от пути текстуры). Остальные записи переносятся без изменений.
- **Одиночный `.dds`**: конвертирует BCn-текстуру в ASTC KTX1.
- **Каталог**: рекурсивно обрабатывает найденные `.dds` и архивы `.db` / `.xdb`, сохраняя относительные пути в выходном каталоге. Разархивированные DDS конвертируются, архивы перепаковываются в выходной каталог; исходные файлы и контейнеры не изменяются.
- Неподдерживаемые, пропускаемые по пресету (например, `lmap#`, `_mask`, `ed\`) и уже готовые файлы копируются как есть.

## Использование

```bash
xrdb_astc <входной_файл_или_каталог> <выходной_каталог>
```

Примеры:

```bash
# один архив -> <output>/mp_bath.db
xrdb_astc mp_bath.db /tmp/xrdb_out

# один DDS -> <output>/test_ui.dds (внутри ASTC KTX1)
xrdb_astc textures/ui/test_ui.dds /tmp/xrdb_out

# каталог с DDS и/или архивами (рекурсивно)
xrdb_astc /path/to/extracted /tmp/xrdb_out
```

Для каталога в конце выводится сводка по DDS: `DDS: converted N, skipped N, failed N`.

## Сборка под ПК (Linux)

Нужны настроенная сборка OpenXRay и установленный `libastcenc` с заголовками (на Debian/Ubuntu — пакет `libastcenc-dev`).

```bash
sudo apt install build-essential cmake libastcenc-dev

# из корня репозитория; если build/ уже сконфигурирован, достаточно последней команды
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target xrdb_astc -j"$(nproc)"
```

Готовый бинарник:

```text
bin/x86_64/Release/xrdb_astc
```

Цель `xrdb_astc` добавляется в desktop-ветке `src/CMakeLists.txt` и ищет `astcenc` через `find_package(astcenc CONFIG REQUIRED)`.

## Сборка под Android (arm64)

Нужен Android NDK (проверено на r27c) и выставленный `ANDROID_NDK_HOME`. Полная сборка движка не требуется: скрипт собирает standalone-бинарник, используя исходники `Externals/astcenc` и минимальные заглушки движка из `android_shim/`.

```bash
export ANDROID_NDK_HOME="$HOME/android-sdk/ndk/r27c"
bash src/utils/xrdb_astc/build_android.sh
```

Скрипт:

- компилирует `astcenc` с NEON под `aarch64`;
- берёт `minilzo` из кэша Android-зависимостей (`$XRAY_ANDROID_DEPS_DIR/lzo-src` или `~/.cache/openxray-android-deps/lzo-src`); если кэша нет — скачивает `lzo-2.10` с проверкой SHA-256;
- линкует `libstdc++` статически, поэтому на устройстве не нужны `libSDL2.so` и `libc++_shared.so`.

Результат:

```text
build-android-tools/xrdb_astc/xrdb_astc
```

Можно переопределить каталог сборки через `XRDB_ASTC_BUILD_DIR`, уровень API — через `ANDROID_API` (по умолчанию 29), исходники astcenc — через `ASTCENC_DIR`.

### Запуск на устройстве

```bash
adb push build-android-tools/xrdb_astc/xrdb_astc /data/local/tmp/xrdb_astc
adb shell chmod 755 /data/local/tmp/xrdb_astc

# пример: обработать каталог с DDS/архивами на устройстве
adb shell /data/local/tmp/xrdb_astc /data/local/tmp/xrdb_in /data/local/tmp/xrdb_out
```
