# Аудит кодовой базы OpenXRay перед портом на Android arm64

Ветка: `android-port`
Базовый коммит: `29030f81b` (OpenXRay/xray-16, master)
Дата: 2026-09-03
Код при подготовке этого документа **не изменялся**.

---

## 0. Краткая сводка

Кодовая база оказалась гораздо более подготовленной к порту, чем предполагалось
в исходной постановке задачи. Три вывода, которые меняют план работ:

1. **Слой абстракции платформы уже есть.** `src/Common/Platform.hpp` +
   `Platform{Windows,Linux,BSD,Apple}.inl` — это готовый Win32-шим поверх POSIX.
   Порт сводится к добавлению `PlatformAndroid.inl` и ветки в `Platform.hpp`,
   а не к вычищению Win32 API по всему дереву.
2. **arm64 уже поддерживается апстримом.** Есть `XR_ARCHITECTURE_ARM64`,
   подключён сабмодуль `sse2neon`, все SSE-интринсики закрыты
   архитектурными `#if`. Отдельной работы «переписать SIMD» не требуется.
3. **Шейдеры на GLSL уже написаны.** В `res/gamedata/shaders/gl/` лежат
   444 файла GLSL. Задача не «переписать HLSL → GLSL ES», а
   «адаптировать GLSL 4.10 core → GLSL ES 3.20» — объём работы меньше
   на порядок. Это уточнение к пункту «шейдеры» в CLAUDE.md.

Основная тяжесть порта не в Windows-специфике, а в трёх других местах:
сторонние библиотеки (OpenAL, ogg/vorbis/theora, LZO, jpeg),
кросс-сборка LuaJIT и понижение GL 4.1 core до GL ES 3.2.

---

## 1. Карта модулей

### 1.1. Размер (файлы / строки, `.cpp .h .hpp .inl .c`)

| Модуль | Файлов | Строк | Роль |
|---|---:|---:|---|
| `xrGame` | 2351 | 359 451 | игровая логика — **не трогаем** |
| `utils` | 489 | 124 626 | оффлайн-утилиты и компиляторы уровней — **в порт не входят** |
| `Layers` | 430 | 85 476 | рендереры (см. 1.3) |
| `xrCore` | 186 | 41 274 | платформа, FS, память, потоки, математика |
| `xrEngine` | 157 | 30 751 | устройство, окно, ввод, консоль, видео |
| `xrPhysics` | 157 | 30 019 | обёртка ODE |
| `xrServerEntities` | 112 | 20 704 | сетевые сущности |
| `xrUICore` | 119 | 17 857 | UI |
| `editors` | 208 | 15 696 | редакторы — **в порт не входят** |
| `xrAICore` | 96 | 10 145 | AI |
| `xrCDB` | 24 | 6 168 | коллизии |
| `xrNetServer` | 24 | 6 223 | сеть |
| `xrScriptEngine` | 36 | 5 812 | Lua + luabind |
| `xrSound` | 38 | 5 083 | OpenAL |
| `xrParticles` | 16 | 4 089 | частицы |
| `xrGameSpy` | 26 | 2 166 | мультиплеер GameSpy |
| `Common` | 31 | 6 481 | **слой абстракции платформы** |
| `xrMaterialSystem` | 5 | 719 | материалы |
| `xrCommon` | 15 | 305 | общие типы |
| `xr_3da` | 4 | 165 | точка входа `main()` |

### 1.2. Граф зависимостей

```
                       xrCore  (SDL2, LZO, jpeg, pthread, dl, mimalloc?)
                         |
     +-------------+-----+------+--------------+----------------+
     |             |            |              |                |
  xrCDB        xrNetServer  xrScriptEngine  xrGameSpy      xrMaterialSystem
 (OPCODE)                  (luabind, LuaFix,   (GameSpy)
     |                       LuaJIT/Lua51)
     |                          |
     +------> xrSound <---------+          (OpenAL, ogg, vorbis)
                 |
              xrEngine  (OpenAL, ogg, theora, SDL2, imgui)
                 |
     +-----------+-----------+-----------+
     |           |           |           |
  xrAICore   xrUICore   xrPhysics   xrParticles
                        (ODE)
     |           |           |           |
     +-----------+--- xrGame +-----------+
                        |
                    xr_3da (main)  +  Layers/xrRenderPC_GL
```

`xrAPI` — интерфейсный target без исходников (`files=3, lines=8`),
служит для разрыва циклических зависимостей рендера и движка.

### 1.3. Рендереры

| Слой | Файлов | Строк | Судьба на Android |
|---|---:|---:|---|
| `Layers/xrRender` | 294 | 50 807 | общий код обоих рендереров — **берём** |
| `Layers/xrRenderGL` | 22 | 4 464 | GL-бэкенд — **правим под ES** |
| `Layers/xrRenderPC_GL` | 12 | 4 247 | сборка GL-рендерера — **правим под ES** |
| `Layers/xrRenderDX11` | 51 | 12 283 | DX11 — **выкидываем** |
| `Layers/xrRenderPC_R4` | 13 | 3 687 | сборка DX11 — **выкидываем** |
| `Layers/xrRender_R2` | 35 | 9 980 | legacy R2, не в CMake-сборке |

В `src/Layers/CMakeLists.txt` DX11 уже отключён вне Windows:

```cmake
if (WIN32)
    add_subdirectory(xrRenderPC_R4)
endif()
add_subdirectory(xrRenderPC_GL)
```

То есть Linux-конфигурация собирает **только** GL-рендерер — это ровно наша
отправная точка.

Регистрация рендереров **статическая**, не через `dlopen`
(`src/xr_3da/entry_point.cpp`):

```cpp
std::array<RendererModule*, 2> s_render_modules = {
#ifdef XR_PLATFORM_WINDOWS
    xray::render::render_r4::GetRendererModule(),
#endif
    xray::render::render_gl::GetRendererModule(),
};
```

Для Android это удобно: одна `.so`, никакой загрузки плагинов.

---

## 2. Внешние зависимости и их состояние на Android

### 2.1. Сабмодули (в дереве, собираются из исходников)

| Сабмодуль | Версия | Android | Комментарий |
|---|---|---|---|
| `sse2neon` | v1.8.0-228 | **да** | ровно для нашего случая: SSE → NEON на arm64 |
| `sse2rvv` | v0.1.0 | н/д | RISC-V, нам не нужен |
| `luabind` | deboostified | **да** | чистый C++, без платформенной привязки |
| `xrLuaFix` | master | **да** | чистый C |
| `LuaJIT` | v2.1.0-beta3-244 | **условно** | см. раздел 6 |
| `imgui` | v1.92.5-docking | **да** | есть официальные GL ES бэкенды |
| `gli` | 0.8.2 | **да** | header-only |
| `GameSpy` | master | **сомнительно** | Winsock-центричный, сервисы мертвы; кандидат на заглушку |
| `AGS_SDK` | v6.3.0 | **нет** | AMD GPU Services, только Windows/DX; вне Win не подключается |

Не-сабмодульные, лежат в дереве: `Externals/ode` (физика), `Externals/OPCODE`
(коллизии), `Externals/tracy` (профайлер, выключен по умолчанию).
Все три — портируемый C/C++.

### 2.2. Системные библиотеки (`find_package`, только вне Windows)

Из `cmake/XRay.Compiler.GNULike.cmake`:

```cmake
if (NOT WIN32)
    find_package(SDL2 2.0.18 REQUIRED)
    find_package(OpenAL REQUIRED)
    find_package(JPEG)
    find_package(Ogg REQUIRED)
    find_package(Vorbis REQUIRED)
    find_package(Theora REQUIRED)
    find_package(LZO REQUIRED)
    find_package(mimalloc NAMES mimalloc2 mimalloc2.0 mimalloc)
endif()
```

| Библиотека | Обязательна | Android | Что делать |
|---|---|---|---|
| **SDL2** ≥ 2.0.18 | да | **да, официальный бэкенд** | собрать из исходников в дерево, `SDL2main` + `SDLActivity` |
| **OpenAL** | да | **да** (openal-soft, бэкенд OpenSL/AAudio) | собрать openal-soft из исходников |
| **libogg** | да | да | собрать из исходников |
| **libvorbis** | да | да | собрать из исходников |
| **libtheora** | да | да | нужен только для видеовставок; кандидат на заглушку на ранних этапах |
| **LZO** | да | да | маленькая, собирается тривиально |
| **libjpeg** | нет (опц.) | да | можно временно отключить |
| **mimalloc** | нет (опц.) | да | не подключаем на первых этапах, `MEMORY_ALLOCATOR=standard` |
| **glad** | вкомпилен | **пересобрать** | `sdk/include/glad/gl.c` — загрузчик для desktop GL; нужен генерат под GLES 3.2 |

**Это главный объём инфраструктурной работы этапа 2–3:** ни одна из этих
библиотек не приходит с Android NDK, все семь надо втащить в дерево
как подпроекты CMake и научить `find_package`-ветку их находить.

---

## 3. Windows-специфика по всему `src`

Сводка: Windows-специфика **локализована и уже абстрагирована**. Ниже —
разбивка по типам с указанием, что реально требует работы.

### 3.1. Включения Windows-заголовков

Всего 30 файлов вне `utils/mp_gpprof_server` (это заимствованный сторонний
код FastCGI/GameSpy/pthreads-w32, в порт не входит).

| Модуль | Файлов | Файлы |
|---|---:|---|
| `xrCore` | 13 | `FS.cpp`, `FS_internal.h`, `LocatorAPI.{cpp,h}`, `LocatorAPI_defs.cpp`, `LzHuf.cpp`, `FileSystem_borland.cpp` (`io.h`, `direct.h`); `xrDebug.cpp`, `Debug/StackTrace.cpp` (`dbghelp.h`); `xrMemory.cpp` (`Psapi.h`); `xrCore.cpp` (`objbase.h`); `Compression/PPMdType.h`, `XML/tinyxmlparser.cpp` (`windows.h`) |
| `Common` | 2 | `PlatformWindows.inl` (`windows.h`), `Compiler.inl` (`intrin.h`) |
| `editors` | 4 | целиком Windows-only, **в порт не входят** |
| `xrGame` | 2 | `MainMenu.cpp`, `login_manager.cpp` (`shellapi.h`) — **уже под `#ifdef XR_PLATFORM_WINDOWS`** |
| `xrEngine` | 1 | `Text_Console.cpp` (`windowsx.h`) |
| `xrNetServer` | 1 | `NET_Client.cpp` (`WINSOCK2.H`) |
| `xrServerEntities` | 1 | `xrServer_Objects_ALife.cpp` (`shlwapi.h`) |

**Сложность переноса: низкая.** Всё это компилируется на Linux сегодня —
значит включения уже закрыты условной компиляцией либо покрыты шимом
`PlatformLinux.inl`. Для Android дополнительной работы по этому пункту
почти нет.

### 3.2. Слой абстракции: как он устроен

`src/Common/Platform.hpp` определяет `XR_PLATFORM_*` и `XR_ARCHITECTURE_*`,
затем подключает соответствующий `.inl`:

```cpp
#if defined(XR_PLATFORM_WINDOWS)
#include "Common/PlatformWindows.inl"
#elif defined(XR_PLATFORM_LINUX) || defined(XR_PLATFORM_HAIKU)
#include "Common/PlatformLinux.inl"
...
#else
#error Provide Platform.inl file for your platform
#endif
```

`PlatformLinux.inl` (395 строк) — полноценный Win32-шим: `DWORD`, `HANDLE`,
`RECT`, `POINT`, `Sleep()`, `GetLastError()`, `_splitpath()`, `strcpy_s()`,
`_stricmp`, `ZeroMemory`, `S_OK`/`E_FAIL`, `#define __except(X) catch(X)`
и так далее.

> **Ловушка №1.** Android определяет `__linux__`, поэтому `Platform.hpp`
> молча выберет ветку `XR_PLATFORM_LINUX`. Проверку на `__ANDROID__`
> надо ставить **выше** проверки `__linux__`, иначе Android-специфика
> окажется неотличима от Linux.

### 3.3. SEH (`__try` / `__except`)

| Модуль | Файлов | Где |
|---|---:|---|
| `Common` | 3 | `Platform{Linux,BSD,Apple}.inl` — **это шим**: `#define __except(X) catch(X)` |
| `xrCore` | 5 | `xrDebug.cpp` (`UnhandledFilter`, `SetUnhandledExceptionFilter`), `_math.cpp`, `Threading/ThreadUtil.cpp`, `string_concatenations.cpp` |
| `xrEngine` | 1 | `xr_object_list.cpp` (3 блока `__try/__except`) |
| `xrNetServer` | 1 | `NET_Client.cpp` |
| `xr_3da` | 1 | `entry_point.cpp` — под `#if defined(XR_PLATFORM_WINDOWS)`, у не-Windows своя ветка на `try/catch` |
| `utils` | 2 | не в порте |

**Сложность: низкая.** Механизм подмены SEH на C++-исключения уже работает.
Для Android наследуется как есть из Linux-варианта.

> **Ловушка №2.** `-fno-exceptions` в конфигурации `ReleaseMasterGold`
> (`XRAY_EXCEPTIONS=0`) сломает эту подмену. На Android надо собирать
> конфигурацию с включёнными исключениями, минимум до этапа 6.

### 3.4. Inline-ассемблер

- `Common/Compiler.inl` — `DEBUG_BREAK` через `__asm__ volatile`.
  **Ветка для ARM64 уже есть:** `.inst 0xd4200000` (это `brk #0`).
- `Layers/xrRender/SkeletonXSkinXW_SSE.cpp` — MSVC-синтаксис `__asm movaps`,
  весь файл под `#if defined(XR_PLATFORM_WINDOWS) && defined(XR_ARCHITECTURE_X86)`.
  Парный `SkeletonXSkinXW_CPP.cpp` под
  `#if !defined(XR_PLATFORM_WINDOWS) || !defined(XR_ARCHITECTURE_X86)`
  даёт портируемую реализацию.
- `Layers/xrRender/ResourceManager.cpp:153` — `__asm int 3` в комментарии.

**Сложность: нулевая.** Ничего делать не нужно.

### 3.5. `__declspec`

Встречается **только** в `Common/Compiler.inl` (5 вхождений), полностью
абстрагирован:

```cpp
#define XR_EXPORT __attribute__ ((visibility("default")))   // GCC/Clang
#define XR_EXPORT __declspec(dllexport)                     // MSVC
```

Плюс `NO_INLINE`, `FORCE_INLINE`, `ALIGN`, `XR_NOVTABLE`, `XR_ASSUME`.

**Сложность: нулевая.**

### 3.6. Разделители путей и регистр имён файлов

Уже решено ради Linux-порта, в `PlatformLinux.inl`:

```cpp
inline void convert_path_separators(char* path) { while (char* sep = strchr(path, '\\')) *sep = '/'; }
inline void restore_path_separators(char* path) { while (char* sep = strchr(path, '/'))  *sep = '\\'; }
#define xr_fs_strlwr(str)   do_nothing(str)
#define xr_fs_nostrlwr(str) xr_strlwr(str)
```

Точки применения (около 25 мест): `xrCore/FS.cpp`, `FS_internal.h`,
`file_stream_reader.cpp`, `LocatorAPI.cpp`, `FileSystem.cpp`, `crc32.cpp`.
Внутренний разделитель движка — `_DELIMITER` (`\`), при обращении
к реальной ФС конвертируется в `/`.

**Сложность: низкая, но требует проверки.** На Android регистр имён
файлов зависит от ФС: внутреннее хранилище (`ext4`/`f2fs`) регистрозависимо,
внешнее через `sdcardfs`/FUSE — нет. Поведение `xr_fs_strlwr` надо
проверить на реальных ресурсах Clear Sky.

### 3.7. Динамическая загрузка модулей

`xrCore/ModuleLookup.cpp` — `dlopen`/`dlsym` для Linux/BSD,
`SDL_LoadObject` для остальных, расширение выбирается по платформе:

```cpp
#ifdef XR_PLATFORM_WINDOWS
    buf += ".dll";
#elif defined(XR_PLATFORM_APPLE)
    buf += ".dylib";
#elif defined(XR_PLATFORM_POSIX)
    buf += ".so";
#endif
```

Рендереры через него **не грузятся** (см. 1.3), а `XRAY_STATIC_BUILD`
уже поддержан в `xrCore/xrCore.h` и `xrEngine/Engine.h`.

**Сложность: низкая.** На Android собираем всё статически в одну `.so`.

### 3.8. Разрешение корня ресурсов

`xrCore/xrCore.cpp:199-211`, `xrCore/LocatorAPI.cpp:844`:
`GetModuleFileName` на Windows, иначе `SDL_GetBasePath()` с откатом
на `SDL_GetPrefPath("GSC Game World", "S.T.A.L.K.E.R. - Clear Sky")`.
Конфиг ФС — `fs.ltx` (`LocatorAPI.cpp:30`).

**Сложность: средняя.** `SDL_GetBasePath()` на Android возвращает `NULL`,
а `SDL_GetPrefPath()` — внутреннее хранилище приложения, куда десятки
гигабайт ресурсов Clear Sky класть нельзя. Нужна Android-ветка, принимающая
путь снаружи (через JNI из Kotlin-оболочки), как и предписано CLAUDE.md.

---

## 4. DirectX

### 4.1. Где он есть

| Модуль | Файлов с D3D-символами | Судьба |
|---|---:|---|
| `Layers/xrRenderDX11` | 19 | **исключаем из сборки** |
| `Layers/xrRenderPC_R4` | 1 | **исключаем** (уже `if (WIN32)`) |
| `Layers/xrRender_R2` | 3 | не в CMake-сборке |
| `Layers/xrRender` | 7 | общий код — **разбираем поштучно** |
| `Layers/xrRenderGL` | 5 | GL-бэкенд с D3D-именованием — **косметика** |
| `Common` | 3 | `d3d9compat.hpp`, `_d3d_extensions.h`, `NvMender2003` |
| `xrCore` | 2 | в основном типы и `HRESULT` |

### 4.2. Характер зависимости

Настоящих включений DX-заголовков (`d3d11.h`, `dxgi.h`, `d3dcompiler.h`)
всего 5 файлов, и все — в DX11-слое, `NvMender2003` и `xrCore/Debug`.

Гораздо шире распространено **DirectX-именование в API, который на самом
деле уже реализован поверх OpenGL**: `D3DXRenderBase`, `dxDebugRender`,
`dxFontRender`, `dxUIRender`, `D3DUtils`, `tss_def`, а также
`Common/d3d9compat.hpp` (21 КБ) — заголовок совместимости, дающий
`D3DFMT_*`, `D3DVERTEXELEMENT9` и прочие типы **без самого DirectX**.
Формат вершинных деклараций X-Ray хранит на диске в виде
`D3DVERTEXELEMENT9`, поэтому эти типы нужны и в GL-сборке — это
не зависимость от DirectX, а формат данных.

**Сложность: низкая для сборки, нулевая для функциональности.**
Выключаем `xrRenderPC_R4` / `xrRenderDX11` (уже выключены вне Windows),
`d3d9compat.hpp` оставляем как есть. Массового переписывания не требуется.

### 4.3. Шейдеры

- `res/gamedata/shaders/gl/` — **444 файла** (199 `.ps`, 87 `.vs`, 101 `.h`,
  57 `.s`), уже на GLSL. Именно они используются GL-рендерером.
- `res/gamedata/shaders/r1` (68), `r2` (5), `r3` (8) — HLSL для DX-путей,
  на Android не нужны.
- Директива версии не в файлах, а вставляется на лету:
  `src/Layers/xrRenderPC_GL/rgl_shaders.cpp:227` → `options.add("#version 410")`.

Что конкретно придётся править под GLSL ES 3.20 — перечислено в 5.2.

---

## 5. OpenGL: с 4.1 core на ES 3.2

### 5.1. Текущее состояние

`src/Layers/xrRenderGL/glHW.cpp:183-197`:

```cpp
SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
```

Загрузчик — `glad` (`sdk/include/glad/gl.c`), сгенерированный под desktop GL.
GLEW не используется вовсе.

Хорошая новость: рендерер построен на **separate shader objects /
program pipelines** (`glGenProgramPipelines`, `glUseProgramStages`,
`glProgramUniform`) — всё это входит в ядро GL ES **3.1**, переносится
без изменений.

### 5.2. Что в GL ES отсутствует

| Вызов / конструкция | Вхождений | Статус в ES 3.2 | Замена |
|---|---:|---|---|
| `glPolygonMode` | 3 | **нет** | только wireframe-отладка, заглушить |
| `glDrawBuffer` (ед. ч.) | 1 | **нет** | `glDrawBuffers(1, &buf)` |
| `glMapBuffer` | 1 | **нет** | `glMapBufferRange` (уже используется рядом, 2 места) |
| `glTexImage2DMultisample` | 1 | **нет** | `glTexStorage2DMultisample` |
| `SDL_GL_CONTEXT_PROFILE_CORE` | 1 | — | `SDL_GL_CONTEXT_PROFILE_ES`, версия 3.2 |
| `#version 410` | 1 | — | `#version 320 es` + квалификаторы точности |
| `sample` (интерполяция) | ~18 | ядро ES 3.2 | оставить, но проверить на железе |
| `gl_SampleMask` | 8 | ядро ES 3.2 | оставить; MSAA-варианты шейдеров разумно отключить |
| `layout(location = ...) out` | ~130 | ядро ES 3.0 | оставить |

**Сложность: средняя.** Список отсутствующих вызовов короткий и закрытый —
это самая приятная новость аудита. Основной риск не в API, а в
производительности и в поведении драйверов Mali/Adreno на
deferred-рендере X-Ray (G-buffer, MSAA, чтение глубины).

### 5.3. Ввод

`src/xrEngine/xr_input.cpp` обрабатывает `SDL_MOUSE*`, `SDL_KEY*`,
`SDL_CONTROLLER*`, `SDL_WINDOWEVENT`. **События `SDL_FINGER*` не
обрабатываются вообще** — сенсорный ввод придётся добавлять с нуля
(этап 7, как и запланировано).

Инициализируются только `SDL_INIT_VIDEO` и `SDL_INIT_GAMECONTROLLER`.

---

## 6. Lua / LuaJIT под arm64

`Externals/LuaJIT-proj/CMakeLists.txt` определяет целевую архитектуру,
прогоняя **целевой** компилятор через `lj_arch.h` (строка 141):

```cmake
COMMAND ${CMAKE_C_COMPILER} ${CCOPTIONS} -E lj_arch.h -dM
```

`LJ_TARGET_ARM64` → `TARGET_LJARCH = "arm64"` (строки 156-160). То есть
arm64 распознаётся корректно.

Кросс-сборка **в принципе предусмотрена**: `minilua` и `buildvm` собираются
отдельными вложенными вызовами CMake в `HostBuildTools/{minilua,buildvm}`
(строки 329-385), без передачи `CMAKE_TOOLCHAIN_FILE` — значит, хостовым
компилятором. Это ровно то, что нужно.

Проблемные места:

1. **Строка 221:** `# TODO: add HOST_SYS != TARGET_SYS code (lines 354-372 in Makefile)` —
   расхождение хостовой и целевой ОС не обработано. Именно наш случай.
2. **Строки 331, 363:** `set(MINILUA_FILE ".../minilua")` — без `.exe`.
   На Windows-хосте путь не найдётся.
3. **Строки 45-49:** `execute_process(COMMAND make clean ...)` — требует
   `make` на хосте.
4. **Строка 18:** `set(LUAJIT_DIR ${CMAKE_SOURCE_DIR}/Externals/LuaJIT/src)` —
   привязка к `CMAKE_SOURCE_DIR` сломается, если Gradle подсунет CMake
   другой корень.
5. **W^X на Android.** JIT требует анонимных отображений `PROT_EXEC`.
   Для собственного кода приложения это разрешено, но поведение
   отличается между вендорами и версиями Android.

**Сложность: высокая.** Фолбэк уже есть в дереве: `XRAY_USE_LUAJIT=OFF`
переключает на `find_package(Lua51 REQUIRED)`. Прагматичный план —
начинать со сборки с `LUAJIT_DISABLE_JIT=ON` (LuaJIT как чистый
интерпретатор: убирает риск W^X, оставляет совместимость по API и FFI),
а к JIT возвращаться после первого запуска.

---

## 7. Предположения о 32-битности и размерах типов

Проверено: `sizeof(void*) == 4`, `(u32)` от указателей, `typedef long DWORD`,
`_WIN64`, `LONG_PTR`.

**Ничего проблемного не найдено.** Разрядность абстрагирована честно:

```cpp
// Common/PlatformLinux.inl
#if defined(XR_ARCHITECTURE_X64) || defined(XR_ARCHITECTURE_ARM64) || defined(XR_ARCHITECTURE_E2K)
typedef int64_t  INT_PTR;
typedef uint64_t UINT_PTR;
typedef int64_t  LONG_PTR;
#else
typedef int          INT_PTR;
typedef unsigned int UINT_PTR;
typedef long         LONG_PTR;
#endif
```

Все 20 мест с архитектурными `#if` (`xrCore/_bitwise.h`,
`xrCore/LocatorAPI.h`, `xrCore/Threading/Task.hpp`, `xrCore/xrCore.cpp`,
`xrCDB/*`, `xrParticles/*`, `Layers/xrRender/*`) **уже перечисляют
`XR_ARCHITECTURE_ARM64` явно**. Единственные оставшиеся x86-only места —
`xrCore/Debug/StackTrace.cpp:25,221` (разбор стека на Windows/x86)
и `SkeletonXSkinXW_SSE.cpp` (см. 3.4).

SSE-интринсики закрыты через `sse2neon` во всех 9 файлах, например:

```cpp
#if defined(XR_ARCHITECTURE_X86) || defined(XR_ARCHITECTURE_X64) || ...
#include <xmmintrin.h>
#elif defined(XR_ARCHITECTURE_ARM) || defined(XR_ARCHITECTURE_ARM64)
#include "sse2neon/sse2neon.h"
#endif
```

**Сложность: нулевая.**

---

## 8. bionic против glibc

Отдельная проверка на то, чего нет в Android libc и что не покрывается
Linux-портом.

> **Уточнено по итогам этапа 2 (2026-09-04).** Две строки этой таблицы были
> неточны, обе выявились только при реальной сборке. Ключевой урок: в bionic
> недостаточно проверять наличие заголовка — функции в нём объявляются
> условно, по `__ANDROID_API__`.

| API | Где | Статус в bionic |
|---|---|---|
| **`glob()`, `globfree()`** | `xrCore/LocatorAPI.cpp:704,777` | **при аудите пропущено.** `<glob.h>` есть, `glob_t` объявлена всегда, но сами функции — `__INTRODUCED_IN(28)`. На API 21 сборка падает с `use of undeclared identifier 'glob'`. Причина выбора `minSdk` = 28 |
| `execinfo.h`, `backtrace()` | `xrCore/Debug/StackTrace.cpp:10` | **уточнено:** с NDK r27 заголовок есть, но функции объявлены только с API 33, поэтому `__has_include` **недостаточно** — проверку пришлось дополнить уровнем API |
| `sys/ptrace.h` | `xrCore/xrDebug.cpp:29` | есть; уже под `__has_include` |
| `sys/sysinfo.h`, `get_nprocs` | `xrCore/xrMemory.cpp:8` | есть с API 23 |
| `getpwuid`, `pwd.h` | `xrCore/xrCore.cpp:246`, `xrGame/ui/UICDkey.cpp:239` | есть, но домашнего каталога у Android-приложения нет — нужна ветка |
| `__cxa_demangle` | `xrCore/Debug/StackTrace.cpp:287` | есть в libc++ из NDK |
| `pthread_setname_np` | `xrCore/Threading/ThreadUtil.cpp:10-28` | есть (2 аргумента), уже разветвлено по платформам |
| `newlocale`, `isalpha_l` | `PlatformLinux.inl:393` | есть с API 21 |
| `strupr` | `PlatformLinux.inl` → `SDL_strupr` | берётся из SDL, не из libc — **ок** |
| `itoa` | `PlatformLinux.inl` → `SDL_itoa` | берётся из SDL — **ок** |

> **Ловушка №3.** `src/xrCore/CMakeLists.txt` линкует `pthread` и `dl`
> явно. В Android NDK отдельной `libpthread` не существует (всё в libc),
> а `-ldl` допустим. Строку с `pthread` придётся закрыть проверкой платформы.

**Сложность: низкая.** Отдельного внимания требует только `getpwuid`
и линковка `pthread`.

---

## 9. Итоговая группировка по сложности переноса

### Тривиально (работа уже сделана апстримом)

- `__declspec`, inline-ассемблер, `DEBUG_BREAK` — абстрагированы в `Compiler.inl`
- SSE → NEON — сабмодуль `sse2neon`, все 9 файлов размечены
- 64-битность, `INT_PTR`/`LONG_PTR` — корректны для arm64
- SEH → `try/catch` — механизм в `Platform*.inl`
- Отключение DX11 — уже `if (WIN32)` в `Layers/CMakeLists.txt`
- Разделители путей и регистр — `convert_path_separators` / `xr_fs_strlwr`

### Низкая сложность

- `PlatformAndroid.inl` на базе `PlatformLinux.inl` + ветка в `Platform.hpp`
  (с проверкой `__ANDROID__` **до** `__linux__`)
- Линковка: убрать `pthread`, оставить `dl`
- Заглушки для `getpwuid`, `Text_Console`, backtrace
- Отключение `xrGameSpy` и мультиплеера
- Отсутствующие GL-вызовы: `glPolygonMode`, `glDrawBuffer`, `glMapBuffer`,
  `glTexImage2DMultisample` — 6 вхождений суммарно

### Средняя сложность

- Втащить в дерево 7 сторонних библиотек (SDL2, openal-soft, ogg, vorbis,
  theora, LZO, jpeg) как CMake-подпроекты
- Перегенерировать `glad` под GL ES 3.2, переключить контекст SDL на ES
- GLSL 4.10 → GLSL ES 3.20: инъекция `#version 320 es`, квалификаторы
  точности, ревизия 444 шейдеров
- Разрешение корня ресурсов: путь снаружи через JNI вместо `SDL_GetBasePath`
- Gradle-обёртка, Kotlin-Activity, `SDLActivity`, разрешения на хранилище
- Сенсорный ввод: `SDL_FINGER*` в `xr_input.cpp` с нуля

### Высокая сложность или риск

- **Кросс-сборка LuaJIT** — незакрытый `HOST_SYS != TARGET_SYS`,
  `.exe`-суффиксы, зависимость от `make`, W^X на Android
- **Производительность deferred-рендера** на мобильных GPU — архитектурный
  риск, не решается точечными правками
- **Память**: Clear Sky рассчитан на десктопные объёмы; лимиты
  Android-процесса могут потребовать урезания настроек качества
- `ReleaseMasterGold` собирается с `XRAY_EXCEPTIONS=0`, что несовместимо
  с шимом `__except` → `catch`

---

## 10. Уточнения к CLAUDE.md по итогам аудита

Три пункта плана стоит скорректировать:

1. «шейдеры переписываем с HLSL на GLSL ES» → **GLSL 4.10 → GLSL ES 3.20**.
   HLSL→GLSL уже сделан в апстриме (444 файла в `res/gamedata/shaders/gl/`).
2. Этап 2 «сборка xrCore под arm64» упирается не в код `xrCore`, а в
   **отсутствие семи системных библиотек**. Это надо решить до, а не после.
3. Стоит явно зафиксировать, что **сборка ведётся не с Windows-хоста**.
   Кросс-сборка LuaJIT (`.exe`-суффиксы, `make clean`) и вложенные
   host-сборки CMake рассчитаны на POSIX-хост. WSL2 или Linux-машина.
