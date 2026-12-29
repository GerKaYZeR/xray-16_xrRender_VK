<div align="center">
  <img src="misc/media/OpenXRayCover.png" alt="OpenXRay" />
  <h1>xrRender_VK</h1>
  <p><b>Русский</b> · <a href="README.en.md">English</a></p>
</div>

Форк [OpenXRay](https://github.com/OpenXRay/xray-16), движка X-Ray для игр S.T.A.L.K.E.R., с рендером на Vulkan для Android и Linux. Любительский проект, не связан с GSC Game World.

- **Android:** «Тень Чернобыля» (1.0006), «Чистое небо» (1.5.10) и «Зов Припяти» (1.6.02) в одном приложении.
- **Linux:** «Зов Припяти» (1.6.02).

Файлов игр здесь нет, нужна своя лицензионная копия.

## Скачать

| Платформа | Файл | Релиз |
| :--- | :--- | :--- |
| Android 9+, arm64 | `OpenXrayMobile-1.6.02.002.27OBT-43-android-arm64.apk` | [1.6.02.002.27OBT](https://github.com/GerKaYZeR/xray-16_xrRender_VK/releases/tag/v1.6.02.002.27OBT) |
| Linux, x86_64 | `xray-16-xrRender_VK-1.6.02.002.25-linux-x86_64.tar.gz` | [1.6.02.002.25](https://github.com/GerKaYZeR/xray-16_xrRender_VK/releases/tag/v1.6.02.002.25) |

В готовой сборке для Linux ещё нет рендера `renderer_vk_r1p`, для него соберите движок из исходников.

### Установка на Android

1. Установите APK и разрешите доступ ко всем файлам.
2. Выберите игру. Лаунчер найдёт её файлы сам или попросит указать папку.
3. Если системный драйвер Vulkan работает плохо, загрузите в лаунчере zip-архив с другим, например Turnip для Adreno.

Сохранения, моды и логи лежат в `STALKER/<игра>` во внутренней памяти, драйверы — в `STALKER/drivers`.

### Установка на Linux

Распакуйте архив в папку с игрой, рядом с `resources` и `levels`, и запустите `./xr_3da`. Зависимости для Debian и Ubuntu:

```bash
sudo apt install libsdl2-2.0-0 libopenal1 libogg0 libvorbis0a libvorbisfile3 libtheora0 \
    liblzo2-2 libvulkan1 mesa-vulkan-drivers libgl1 libastcenc5d
```

## Рендеры

Рендер выбирается в «Опции → Видео» или командой консоли `renderer <имя>`.

| Имя | Что это |
| :--- | :--- |
| `renderer_vk_lite2`, `renderer_vk_lite` | облегчённое статическое освещение для слабых устройств |
| `renderer_vk_r1` | статическое освещение |
| `renderer_vk_r1p` | улучшенное статическое освещение: рельеф, тени, лужи |
| `renderer_vk_r2a` | объектное динамическое освещение |
| `renderer_vk` | динамическое освещение (R2) |
| `renderer_vk3`, `renderer_vk_r3`, `renderer_vk_r4` | улучшенное динамическое освещение (R3 и R4) |

На ПК есть и варианты для OpenGL: `renderer_r1` … `renderer_r4`.

## Что нового в 1.6.02.002.27OBT

- «Тень Чернобыля»: исправлен вылет рядом с собаками. Код просил анимацию, которой нет в моделях игры. Теперь вместо отсутствующей анимации берётся похожая или она пропускается, а её имя пишется в лог.
- «Тень Чернобыля»: исправлен вылет при открытии «Опций».
- «Тень Чернобыля»: карта Кордона в КПК больше не показывает белое поле.
- «Тень Чернобыля» и «Чистое небо»: `renderer_vk_r1p` теперь полностью работает на рельефе и зданиях. Раньше там не было рельефа, теней и луж, а асфальт резко обрывался на границе с травой.
- «Тень Чернобыля» и «Чистое небо»: настройки устроены как в «Зове Припяти». Видны только те, что работают с выбранным рендером, есть настройки `renderer_vk_r1p`.
- Android: кнопка тачпада есть в главном меню, инвентаре и КПК всех трёх игр. Раньше она была только в инвентаре и КПК «Зова Припяти».

## Что нового в 1.6.02.002.26OBT

**Новый рендер `renderer_vk_r1p`.** Свет остаётся статическим, как в R1, и к нему добавлены:

- рельеф поверхностей и блики, в том числе от фонаря и ламп;
- мягкие переходы между землёй, асфальтом и травой;
- тени от солнца, фонаря и трёх ближайших ламп;
- мокрые поверхности и лужи в дождь;
- объёмный рельеф вблизи (параллакс).

Тени, лужи и параллакс отключаются в «Опции → Видео → Расширенные».

**Настройки и управление**

- Убраны пункты, которые ничего не меняли на выбранном рендере или на телефоне.
- Намокание поверхностей настраивается начиная с `renderer_vk_r2a`, раньше — только с r3.
- Android: в КПК и инвентаре «Зова Припяти» есть кнопка, которая превращает экран в тачпад со стрелкой.
- Android: окно ошибки копирует отчёт и открывает GitHub Issues.
- Android: обновления проверяет лаунчер.

**Исправления**

- Чёрная трава в тени на ПК (R1).
- Вылет в меню «Зова Припяти» на Adreno после смены драйвера Vulkan.

## Производительность

**OnePlus 8 Pro** (Snapdragon 865, драйвер Turnip): «Зов Припяти», Юпитер, дождь, 1656×752, одно и то же место.

| Рендер | FPS |
| :--- | ---: |
| `renderer_vk_lite` | 112 |
| `renderer_vk_r1` | 93 |
| `renderer_vk_r1p`, тени, лужи и параллакс выключены | 57–80 |
| **`renderer_vk_r1p`, все эффекты, параллакс средний** | **47** |
| `renderer_vk_r2a` | 31 |

Рендеры шли подряд, сверху вниз, и телефон успел нагреться: нижние строки сняты в худших условиях, чем верхние.

**Intel UHD 620** (Linux, 1280×800, среднее за два прогона):

| Рендер | FPS |
| :--- | ---: |
| `renderer_vk_lite2` | 156,6 |
| `renderer_vk_lite` | 122,5 |
| `renderer_vk_r1` | 105,7 |
| `renderer_vk_r2a` | 48,9 |
| `renderer_vk` | 44,6 |
| `renderer_r2` (OpenGL) | 36,6 |
| `renderer_vk3` | 36,0 |
| `renderer_vk_r4` | 36,0 |
| `renderer_vk_r3` | 33,2 |
| `renderer_r3` (OpenGL) | 32,7 |

## Сборка из исходников

### Linux

```bash
sudo apt install build-essential cmake ninja-build git \
    libsdl2-dev libopenal-dev libjpeg-dev libogg-dev libvorbis-dev \
    libtheora-dev liblzo2-dev libvulkan-dev libgl-dev libastcenc-dev

git clone --recursive https://github.com/GerKaYZeR/xray-16_xrRender_VK.git
cd xray-16_xrRender_VK
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target xr_3da xrdb_astc -j"$(nproc)"
```

Результат лежит в `bin/x86_64/Release/`. Чтобы запустить игру, скопируйте в её папку `xr_3da`, все `xr*.so`, `res/fsgame.ltx` и `res/gamedata/`.

### Android

Нужны JDK 17, Android SDK 35, NDK r27c, CMake 3.31 или новее, Ninja и Python 3. Путь к SDK укажите в `android/local.properties`. При первой сборке CMake скачает зависимости из интернета.

```bash
export ANDROID_HOME="$HOME/android-sdk"
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/r27c"

bash android/configure.sh
ninja -C build-android
bash android/prepare.sh
cd android
./gradlew assembleRelease
```

APK появится в `android/app/build/outputs/apk/release/`. Для отладочной сборки вместо `assembleRelease` используйте `assembleDebug`.

### xrdb_astc

Утилита перекодирует текстуры в архивах игры в ASTC, чтобы видеочипы без поддержки BCn читали их напрямую. Как её собрать и запустить, описано в [её README](src/utils/xrdb_astc/README.md).

## Сообщить об ошибке

Создайте заявку в [Issues](https://github.com/GerKaYZeR/xray-16_xrRender_VK/issues): модель устройства, рендер, что вы делали и текст из окна ошибки или лог.

## Благодарности

- **NEVVision** — автор исходного xrRender_VK и мобильной сборки, на которых основан этот форк: [MobileStalker](https://mobilestalker.com/).
- [Участники OpenXRay](https://github.com/OpenXRay/xray-16/graphs/contributors) — движок.
- GSC Game World — игры и движок X-Ray.

Условия использования: [License.txt](License.txt).
