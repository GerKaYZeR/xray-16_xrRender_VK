<div align="center">
  <p>
    <a href="https://github.com/OpenXRay">
      <img src="misc/media/OpenXRayCover.png" alt="Open for everyone" />
    </a>
  </p>
</div>

<h1 align="center">
  OpenXRay
</h1>

**OpenXRay** is an improved version of the X-Ray Engine, the game engine used in the world-famous S.T.A.L.K.E.R. game series by GSC Game World.

This is a fan-made project not affiliated with GSC Game World in any way.
However, they know about many community projects, including this, and support S.T.A.L.K.E.R. community efforts to make the game better.


If your work is being used in our project and you are not mentioned here or in the [contributors page](https://github.com/OpenXRay/xray-16/graphs/contributors), please, write to us and we will add you. Or send us a pull request with you added to this list ;)

## Скачать

Готовые сборки лежат в [Releases](https://github.com/GerKaYZeR/xray-16_xrRender_VK/releases/latest):

- **Android (arm64):** `OpenXrayMobile-1.6.02.002.25CBT-40-android-arm64.apk`
  - Единый APK **OpenXrayMobile** (`app.stalker.launch`) с выбором игры: «Тень Чернобыля» (1.0006), «Чистое небо» (1.5.10), «Зов Припяти» (1.6.02). Требования: Android 9+ (arm64) и лицензионные архивы выбранной игры.
  - В APK входят движок, интерфейс и `gamedata` порта (общая основа + оверлеи игр: шейдеры, скрипты, конфиги, UI). Лицензионные архивы игры (`.db`) в APK не входят: при первом запуске лаунчер найдёт установленную игру в памяти/на карте или попросит выбрать папку и скопирует архивы в `Android/data/app.stalker.launch/files/<soc|cs|cop>/`.
  - Сохранения, моды и логи каждой игры лежат в `/storage/emulated/0/STALKER/<игра>` (`Shadow of Chernobyl`, `Clear Sky`, `Call of Pripyat`), общий пул Vulkan-драйверов — в `/storage/emulated/0/STALKER/drivers`. Драйвер загружается zip-архивом в приложении; при его отсутствии или отключении используется системный Vulkan.
- **PC (Linux x86_64):** `xray-16-xrRender_VK-1.6.02.002.25-linux-x86_64.tar.gz`
  - В архиве: `xr_3da`, все `xr*.so`, исправленные `gamedata`, `fsgame.ltx`, утилита `xrdb_astc` и краткий `README.txt`.
  - Нужна лицензионная CoP 1.6.02. Распакуйте архив в папку с игрой (рядом с `resources`, `levels`, `patches`) или скопируйте содержимое архива туда.
  - Зависимости для Debian/Ubuntu: `sudo apt install libsdl2-2.0-0 libopenal1 libogg0 libvorbis0a libvorbisfile3 libtheora0 liblzo2-2 libvulkan1 mesa-vulkan-drivers libgl1 libastcenc5d`.
  - Запуск из папки игры: `./xr_3da`. Рендер выбирается в консоли командой `renderer <имя>` или в `user.ltx`: `renderer_vk_lite2`, `renderer_vk_lite`, `renderer_vk_r1`, `renderer_vk_r1p`, `renderer_vk`, `renderer_vk_r2a`, `renderer_vk_r3`, `renderer_vk_r4`, `renderer_vk3`, а также OpenGL-режимы `renderer_r1`…`renderer_r4`.
- **xrdb_astc (Android arm64):** `xrdb_astc-android-arm64` — консольная утилита для конвертации BCn DDS в ASTC KTX1 внутри `.db`/`.xdb` и распакованных `.dds`; запуск через `adb` (см. ниже).

## Что нового в 1.6.02.002.26OBT

**Улучшенное статическое освещение (`renderer_vk_r1p`)** — новый рендер на Vulkan. Свет остаётся статическим, как в R1, а добавлено то, чего не хватало рядом с R2:

- рельеф поверхностей (bump) и блики, в том числе от фонаря и ламп;
- земля, асфальт и трава смешиваются по маске уровня вместе с рельефом, поэтому стыки между ними мягкие;
- тени от солнца, от фонаря и от трёх ближайших ламп;
- мокрые поверхности и лужи в дождь;
- объёмный рельеф (параллакс) вблизи.

Каждая возможность, кроме рельефа и смешивания земли, отключается в «Опции → Видео → Расширенные».

**Настройки и управление**

- Из настроек убраны пункты, которые ничего не меняли на выбранном рендере или на телефоне.
- Настройки намокания поверхностей доступны с `renderer_vk_r2a`, раньше они были видны только с r3.
- Android: в КПК и инвентаре «Зова Припяти» появилась кнопка, которая переключает касание на тачпад со стрелкой и обратно.
- Android: окно ошибки копирует отчёт и открывает [GitHub Issues](https://github.com/GerKaYZeR/xray-16_xrRender_VK/issues).
- Android: обновления проверяет лаунчер по релизам на GitHub, окна обновления внутри игры убраны.

**Исправления**

- Чёрная трава в тени на ПК (R1).
- Вылет в меню «Зова Припяти» на Adreno после смены Vulkan-драйвера.

### FPS нового рендера

OnePlus 8 Pro (Snapdragon 865, Adreno 650, драйвер Turnip), «Зов Припяти», Юпитер, дождь, 1656×752, предел FPS снят. Одно и то же сохранение и место, по 30 секунд на рендер:

| Рендер | FPS | Кадр, мс |
| :--- | ---: | ---: |
| `renderer_vk_lite` | 112 | 8,9 |
| `renderer_vk_r1` | 93 | 10,8 |
| `renderer_vk_r1p`, тени, лужи и параллакс выключены | 57–80 | 12,5–17,6 |
| **`renderer_vk_r1p`, все эффекты, параллакс средний** | **47** | **21,5** |
| `renderer_vk_r2a` | 31 | 31,9 |

Рендеры шли подряд, сверху вниз, и телефон за это время нагрелся (батарея с 42 до 46 °C). Поэтому нижние строки сняты в худших условиях, чем верхние, а у R1P без эффектов FPS за время замера упал с 80 до 57. На холодном телефоне числа выше.

## Сборка из исходников

### ПК (Linux x86_64)

Зависимости сборки (Debian/Ubuntu):

```bash
sudo apt install build-essential cmake ninja-build git \
    libsdl2-dev libopenal-dev libjpeg-dev libogg-dev libvorbis-dev \
    libtheora-dev liblzo2-dev libvulkan-dev libgl-dev libastcenc-dev
```

```bash
git clone --recursive https://github.com/GerKaYZeR/xray-16_xrRender_VK.git
cd xray-16_xrRender_VK

# если репозиторий уже склонирован без подмодулей
git submodule update --init --recursive

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target xr_3da xrdb_astc -j"$(nproc)"
```

Результат — в `bin/x86_64/Release/` (`xr_3da`, все `xr*.so`, `xrdb_astc`). Для запуска из своей папки с CoP скопируйте туда `xr_3da`, `xr*.so`, `res/fsgame.ltx` и `res/gamedata/` (либо возьмите готовый PC-архив из Releases).

### Android (arm64)

Что нужно:

- JDK 17;
- Android SDK с платформой 35 (`compileSdk = 35`) и build-tools;
- Android NDK **r27c** (проверено на нём);
- CMake 3.31.x (или CMake 4.x — `android/configure.sh` выставляет совместимую политику) и Ninja;
- Python 3;
- на первую сборку — интернет: CMake скачает SDL2, LZO, OpenAL, Ogg, Vorbis и Theora в `~/.cache/openxray-android-deps`.

```bash
export ANDROID_HOME="$HOME/android-sdk"
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/r27c"

# при необходимости поправьте путь sdk.dir в android/local.properties
bash android/configure.sh          # конфигурация build-android/
ninja -C build-android             # нативная сборка (libmain.so, SDL2, OpenAL, хуки libadrenotools)
bash android/prepare.sh            # копирует и стрипает .so в android/app/src/main/jniLibs
cd android
./gradlew assembleRelease          # APK: app/build/outputs/apk/release/app-release.apk
```

Версия задаётся в `android/app/build.gradle.kts` (`appVersionCode` и `appVersionName`). Если Gradle уже всё закэшировал, можно собирать офлайн: `./gradlew --offline clean assembleRelease`. При старом каталоге `android/app/build` помогает `clean`, иначе возможна ошибка `Duplicate resources`.

### Утилита xrdb_astc

`xrdb_astc` собирается в составе ПК-сборки (цель `xrdb_astc` выше) либо отдельно под Android без сборки движка:

```bash
export ANDROID_NDK_HOME="$HOME/android-sdk/ndk/r27c"
bash src/utils/xrdb_astc/build_android.sh
# результат: build-android-tools/xrdb_astc/xrdb_astc
```

Подробное описание утилиты и её аргументов — в [`src/utils/xrdb_astc/README.md`](src/utils/xrdb_astc/README.md).

## xrRender_VK (Android / Linux / Desktop & Intel UHD 620 Fixes)

### Credits & Download
Huge thanks to **NEVVision** for creating the original **xrRender_VK** base implementation for OpenXRay.  
You can download the original mobile build and support the project at **[MobileStalker](https://mobilestalker.com/)**.

This repository builds upon that Vulkan renderer work with stability fixes, renderer selection corrections, and desktop/iGPU testing.

### Recent Fixes
- **Particles fallback (`FStaticRender.cpp`):** extended Android `model_CreateParticles` fallback to `USE_OGL`/`USE_VK` — fixes crashes on `renderer_vk_r1`, `renderer_vk_lite`, and `renderer_vk_lite2`.
- **Renderer ID collision (`xr_ioc_cmd.cpp`):** fixed `ccc_renderer` overwriting `renderer_vk` and `renderer_vk_r3` with OpenGL renderers due to overlapping numeric IDs. Now stores and logs the actual renderer name and initializes the real Vulkan swapchain.

### Benchmarks (Intel UHD 620, 1280×800 windowed, avg of 2 runs)
| Renderer | Avg FPS |
| :--- | ---: |
| `renderer_vk_lite2` | **156.6** |
| `renderer_vk_lite` | **122.5** |
| `renderer_vk_r1` | **105.7** |
| `renderer_vk_r2a` | 48.9 |
| `renderer_vk` | 44.6 |
| `renderer_r2` | 36.6 |
| `renderer_vk3` | 36.0 |
| `renderer_vk_r4` | 36.0 |
| `renderer_vk_r3` | 33.2 |
| `renderer_r3` | 32.7 |

