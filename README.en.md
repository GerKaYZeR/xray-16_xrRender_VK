<div align="center">
  <img src="misc/media/OpenXRayCover.png" alt="OpenXRay" />
  <h1>xrRender_VK</h1>
  <p><a href="README.md">Русский</a> · <b>English</b></p>
</div>

A fork of [OpenXRay](https://github.com/OpenXRay/xray-16), the X-Ray engine for the S.T.A.L.K.E.R. games, with a Vulkan renderer for Android and Linux. This is a fan project and is not affiliated with GSC Game World.

- **Android:** Shadow of Chernobyl (1.0006), Clear Sky (1.5.10) and Call of Pripyat (1.6.02) in one app.
- **Linux:** Call of Pripyat (1.6.02).

No game files are included. You need your own licensed copy.

## Download

| Platform | File | Release |
| :--- | :--- | :--- |
| Android 9+, arm64 | `OpenXrayMobile-1.6.02.002.29OBT-HF2-47-android-arm64.apk` | [1.6.02.002.29OBT-HF2](https://github.com/GerKaYZeR/xray-16_xrRender_VK/releases/tag/v1.6.02.002.29OBT-HF2) |
| Linux, x86_64 | `xray-16-xrRender_VK-1.6.02.002.25-linux-x86_64.tar.gz` | [1.6.02.002.25](https://github.com/GerKaYZeR/xray-16_xrRender_VK/releases/tag/v1.6.02.002.25) |

The prebuilt Linux version does not have `renderer_vk_r1p` and `renderer_vk_r1pf` yet. To use them, build the engine from source.

### Installing on Android

1. Install the APK and allow access to all files.
2. Choose a game. The launcher finds its files or asks you to pick the folder.
3. If the system Vulkan driver works poorly, load a zip archive with another one in the launcher, such as Turnip for Adreno.

Saves, mods and logs are in `STALKER/<game>` in internal storage. Drivers are in `STALKER/drivers`.

### Installing on Linux

Unpack the archive into the game folder, next to `resources` and `levels`, and run `./xr_3da`. Dependencies for Debian and Ubuntu:

```bash
sudo apt install libsdl2-2.0-0 libopenal1 libogg0 libvorbis0a libvorbisfile3 libtheora0 \
    liblzo2-2 libvulkan1 mesa-vulkan-drivers libgl1 libastcenc5d
```

## Renderers

Choose a renderer in Options → Video or with the console command `renderer <name>`.

| Name | Description |
| :--- | :--- |
| `renderer_vk_lite2`, `renderer_vk_lite` | lightweight static lighting for slow devices |
| `renderer_vk_r1` | static lighting |
| `renderer_vk_r1p` | enhanced static lighting: bump mapping, highlights, shadows |
| `renderer_vk_r1pf` | full enhanced static lighting: adds puddles, wet surfaces, reflections, sun shafts, parallax and crevice shading, for powerful devices |
| `renderer_vk_r2a` | object dynamic lighting (PC only) |
| `renderer_vk` | dynamic lighting, R2 (PC only) |
| `renderer_vk3`, `renderer_vk_r3`, `renderer_vk_r4` | enhanced dynamic lighting, R3 and R4 (PC only) |

OpenGL versions are also available on PC: `renderer_r1` … `renderer_r4`.

## What's new in 1.6.02.002.29OBT-HF2

A hotfix for 29OBT that also includes HF1. Install it over the previous version; saves and settings are kept.

**Fixed**

- Shadow of Chernobyl: after moving to another level, tasks were not given or the game closed during a conversation.
- Shadow of Chernobyl: the PDA tabs for tasks, journal, contacts, ranking and encyclopedia were empty. They now show tasks with a map and description, message history, contacts, the top 20 stalkers and articles. Double-tap a task stage to make it the current objective.
- Shadow of Chernobyl: tasks and news had no pictures, and the scroll bars of the PDA map stuck out of its frame.
- Shadow of Chernobyl: nights with static lighting were too bright; they are now as dark as in Clear Sky and Call of Pripyat.
- Multiplayer closed on joining Deathmatch, Team Deathmatch and Artefact Hunt (since 26OBT). The connection copes better with packet loss and short drops. Everyone in a match needs the same version.

**New**

- The full renderer, `renderer_vk_r1pf`, is faster in dry weather thanks to shader, shadow and ray casting changes by Shadow storm. At three spots on a Snapdragon 865 the gain was 24% in Call of Pripyat, 36% in Clear Sky and 38% in Shadow of Chernobyl. There is almost no gain in rain.
- In the enhanced renderers the sun moves across the sky, and shadows and sun rays follow it. Sun movement and SSR reflections have checkboxes in Options → Video → Advanced.
- Launcher: fixes to shaders, scripts and settings can now arrive without a new APK; their signature is checked and a button removes them.
- Launcher: the converter tab turns game and mod textures into KTX2 to save space. It is new and has had little testing.
- Launcher: the changelog shows pictures. The shortcut button under the game card is gone; existing shortcuts still work.

**Known issues**

- Shaders are rebuilt after the update, so the game may freeze for a few seconds the first time it loads. Play for at least half a minute and the pause will not return.
- Shadow of Chernobyl: the binocular view is drawn incorrectly; the frame rate drops near campfires.
- Snapdragon 865 with Turnip: the full renderer occasionally hangs the GPU, see 29OBT below.

## What's new in 1.6.02.002.29OBT-HF1

A hotfix for 29OBT. Install it over the previous version; saves and settings are kept.

**Fixed**

- Shadow of Chernobyl closed at startup if `STALKER/Shadow of Chernobyl` did not hold a second copy of the game archives.
- Mods packed as `.db` archives had no effect because the game's own files overrode them (28OBT and 29OBT).
- The game froze briefly when stalkers appeared nearby. On a Snapdragon 865 the first stalker in Call of Pripyat took 610 ms and now takes 55; in Shadow of Chernobyl it went from 283 to 32.
- Shadow of Chernobyl and Clear Sky: menu windows without a frame and buttons, noise around the save preview, a blank white touch controls window, a misplaced tab.
- Grass, bushes and fallen leaves stayed black in the light of the flashlight, lamps and campfires.
- Litter, leaves and writing on walls and floors had a light outline.
- Fire and smoke near lamps were drawn several times and came out too bright.
- Characters caught lamp light through closed doors.
- The debug menu button ("Отладка") was missing for anyone with a saved button layout. New buttons are now added to it automatically; a button you removed will not come back.
- A damaged video file closed the game; it is now skipped.
- The crash report shows the first cause rather than what followed it.

**New**

- Shading of corners, joints and crevices (ambient occlusion) in the full renderer, `renderer_vk_r1pf`. It has its own slider in Options → Video → Advanced and costs about 1 ms per frame on a Snapdragon 865.
- Parallax: bricks no longer appear doubled at an angle.
- A home screen shortcut for each game, from the button under its card in the launcher.
- For mod authors: the Vulkan renderers can read KTX2 textures (ASTC and ETC2).

**Known issues**

- Shaders are rebuilt after the update, so the game may freeze for a few seconds the first time it loads. Play for at least half a minute and the pause will not return.
- Snapdragon 865 with Turnip: the full renderer occasionally hangs the GPU, see 29OBT below.

## What's new in 1.6.02.002.29OBT

`renderer_vk_r1p` and `renderer_vk_r1pf` are forward renderers with no G-buffer: shadows, relief, highlights, puddles and reflections are computed directly while the world is drawn.

- The enhanced static renderer is now two renderers. The regular one (`renderer_vk_r1p`) keeps relief, highlights and shadows. Puddles, wet surfaces, reflections, sun shafts and parallax are now only in the full one (`renderer_vk_r1pf`). To get them, select the full renderer in Options → Video.
- **Known issue, Snapdragon 865 with Turnip:** the full renderer (`renderer_vk_r1pf`) occasionally hangs the GPU and the game closes; in our tests this took anywhere from 20 seconds to several minutes of play. With the stock Qualcomm driver there were no hangs in two 400-second runs, so on Snapdragon 865 it is the better choice for the full renderer. The fallback is the regular enhanced renderer (`renderer_vk_r1p`): it has not hung for us, but it was only tested briefly.
- **Known issue, menus in Shadow of Chernobyl and Clear Sky:** in Clear Sky, a window opened within the first seconds after the main menu appears may be drawn without its frame, background and buttons. Taps still work; wait 3–4 seconds or restart the game. In Shadow of Chernobyl, the noise in the "Load game" window spills out of the preview screen, which is only cosmetic. Fixed in 1.6.02.002.29OBT-HF1.
- **Known issue, grass and fallen leaves:** at night they stay black in the light of the flashlight, lamps and campfires, in all three games. Fixed in 1.6.02.002.29OBT-HF1.
- **Debug menu** in all three games, so we can hunt bugs together: weather, time of day, god mode, reflections of objects in puddles, and in Call of Pripyat also the emission. It opens with the "Отладка" button at the top of the screen; the menu is in Russian only for now. If you use your own button layout, find it in the bottom row of the equipment wheel or under "Add buttons".
- Lamps cost much less: each one now redraws only what it actually lights. On a Snapdragon 865, near the Clear Sky base with every lamp on, that means 45 FPS instead of 29. "Lamps in frame" in the advanced video settings sets how many lamps are shown; the default is 8 on phones and all of them on PC.
- Up to 10 nearest lamps cast shadows instead of 3. Indoor light no longer leaks through walls near the player.
- Doors, characters and objects are lit by the lamps around them and no longer pick up outdoor light indoors.
- Sun shafts are now available, on phones too. The default is medium: on a Snapdragon 865 that means 26 FPS instead of 31 in Cordon.
- Reflections are more transparent and their strength is adjustable. They no longer jitter while you move.
- Rain streaks on walls are redone as a thin running film of water, like in the original renderer. They stop with the rain, and puddles dry up in 2–3 in-game hours.
- Reflections in puddles and water are now redrawn as you move, like a mirror: they no longer jump or double while running, and distant cranes, buildings and trees show up right away. Stalkers, mutants and items are reflected the same way unless "Screen reflections" is off: this is now a mirror too instead of a search through the frame, and it costs several times less.
- Rings on puddles and streaks on walls appear only while it rains. Wind ripples now work on phones too.
- On phones, dynamic lighting (R2 and above) is no longer in the renderer list: the full enhanced static renderer gives a similar picture without a G-buffer. Nothing changes on PC.
- Water reflections near walls and walkways no longer smear into streaks.
- Rain makes ripples on water, the shoreline is soft, and puddles no longer form under water.
- The full renderer got faster: on Snapdragon 888 the GPU frame takes 17–18 ms instead of 29–30 in the rookie village and 20–23 ms instead of 27 at the stilt house in Clear Sky.
- Fixed a rare crash when moving between levels (caught on Snapdragon 865 with the stock driver).
- Fixed black rectangles above campfires on the stock Snapdragon 865 driver.
- Shadow of Chernobyl: the sky in puddles is no longer half as bright as the real one.
- Shadow of Chernobyl: the icon in news and dialogs no longer shows the whole icon sheet squeezed into one.
- Android: fixed a freeze when taking a screenshot and a black screen after unlocking.
- New in Options → Video → Advanced: lamps in frame, lamp shadows up to 10, lamp light on objects, reflection strength, soft shoreline, sun shafts.

## What's new in 1.6.02.002.28OBT

**`renderer_vk_r1p`**

- Puddles and water reflect the surrounding world, not just the sky. Optional screen-space reflections (SSR) add moving objects only: stalkers, mutants, items. They are off by default.
- Wet walls, metal and objects catch highlights from the sun, lamps and sky, and water trickles down them.
- Puddle distance, world reflections and screen-space reflections can be set in Options → Video → Advanced.
- Light and shadows from the sun, flashlight and lamps behave the same in all three games.

**Upscaling**

- The world can be rendered below screen resolution and upscaled with SGSR 1 or FSR 1, with a sharpness slider.
- Android: render resolution replaces screen resolution in the options, so text and menus stay sharp. An old reduced resolution is converted automatically.

**Launcher**

- New look based on the Clear Sky PDA, with Game, Updates and About tabs.
- A game whose files were not found is shown in black and white.

**Engine**

- Levels load faster: Jupiter on Snapdragon 865 takes 6.5 s instead of 8.4 s.
- Video and audio through ffmpeg: mp4, avi, webm, mp3 and other formats, with a player available to scripts.
- Community fixes for the engine, sound and renderers.

**Fixes**

- Clear Sky: the new game intro showed all frames at once.
- Call of Pripyat: crash on loading when the game's own archives were next to a mod.
- A broken or empty sound file no longer crashes the game.

## What's new in 1.6.02.002.27OBT

- Shadow of Chernobyl: fixed a crash near dogs. The code requested an animation that the game's models don't have. A missing animation is now replaced with a similar one or skipped, and its name is written to the log.
- Shadow of Chernobyl: fixed a crash when opening Options.
- Shadow of Chernobyl: the Cordon map in the PDA no longer shows a white area.
- Shadow of Chernobyl and Clear Sky: `renderer_vk_r1p` now fully works on terrain and buildings. Before, they had no relief, shadows or puddles there, and asphalt ended abruptly where it met grass.
- Shadow of Chernobyl and Clear Sky: the options now work as in Call of Pripyat. Only the ones that work with the selected renderer are shown, and the `renderer_vk_r1p` options are available.
- Android: the touchpad button is now in the main menu, inventory and PDA of all three games. Before, it was only in the inventory and PDA of Call of Pripyat.

## What's new in 1.6.02.002.26OBT

**New renderer: `renderer_vk_r1p`.** Lighting stays static, as in R1, with these additions:

- bump mapping and specular highlights, including from the flashlight and lamps;
- soft transitions between dirt, asphalt and grass;
- shadows from the sun, the flashlight and the three nearest lamps;
- wet surfaces and puddles in the rain;
- parallax mapping at close range.

Shadows, puddles and parallax can be turned off in Options → Video → Advanced.

**Settings and controls**

- Removed options that did nothing on the selected renderer or on phones.
- Surface wetness can be adjusted from `renderer_vk_r2a` up. Before, this required r3.
- Android: the PDA and inventory in Call of Pripyat have a button that turns the screen into a trackpad with a pointer.
- Android: the crash window copies the report and opens GitHub Issues.
- Android: the launcher checks for updates.

**Fixes**

- Black grass in shadow on PC (R1).
- Crash in the Call of Pripyat menu on Adreno after changing the Vulkan driver.

## Performance

**OnePlus 8 Pro** (Snapdragon 865, Turnip driver): Call of Pripyat, Jupiter, rain, 1656×752, same spot.

| Renderer | FPS |
| :--- | ---: |
| `renderer_vk_lite` | 112 |
| `renderer_vk_r1` | 93 |
| `renderer_vk_r1p`, shadows, puddles and parallax off | 57–80 |
| **`renderer_vk_r1p`, all effects, medium parallax** | **47** |
| `renderer_vk_r2a` | 31 |

The renderers were tested one after another, top to bottom, and the phone heated up along the way, so the lower rows were measured in worse conditions than the upper ones.

**Intel UHD 620** (Linux, 1280×800, average of two runs):

| Renderer | FPS |
| :--- | ---: |
| `renderer_vk_lite2` | 156.6 |
| `renderer_vk_lite` | 122.5 |
| `renderer_vk_r1` | 105.7 |
| `renderer_vk_r2a` | 48.9 |
| `renderer_vk` | 44.6 |
| `renderer_r2` (OpenGL) | 36.6 |
| `renderer_vk3` | 36.0 |
| `renderer_vk_r4` | 36.0 |
| `renderer_vk_r3` | 33.2 |
| `renderer_r3` (OpenGL) | 32.7 |

## Building from source

### Linux

```bash
sudo apt install build-essential cmake ninja-build git \
    libsdl2-dev libopenal-dev libjpeg-dev libogg-dev libvorbis-dev \
    libtheora-dev liblzo2-dev libvulkan-dev libgl-dev libastcenc-dev zlib1g-dev

git clone --recursive https://github.com/GerKaYZeR/xray-16_xrRender_VK.git
cd xray-16_xrRender_VK
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target xr_3da xrdb_astc -j"$(nproc)"
```

The result is in `bin/x86_64/Release/`. To run the game, copy `xr_3da`, all `xr*.so` files, `res/fsgame.ltx` and `res/gamedata/` into its folder.

### Android

You need JDK 17, Android SDK 35, NDK r27c, CMake 3.31 or newer, Ninja and Python 3. Set the SDK path in `android/local.properties`. CMake downloads the dependencies during the first build.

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

The APK appears in `android/app/build/outputs/apk/release/`. For a debug build, use `assembleDebug` instead of `assembleRelease`.

### xrdb_astc

This tool converts textures in the game archives to ASTC so that GPUs without BCn support can read them directly. See [its README](src/utils/xrdb_astc/README.md) (in Russian) for how to build and run it.

## Reporting a bug

Open an [issue](https://github.com/GerKaYZeR/xray-16_xrRender_VK/issues) with your device model, the renderer, what you were doing, and the text from the crash window or a log.

## Credits

- **NEVVision**, author of the original xrRender_VK and the mobile build this fork is based on: [MobileStalker](https://mobilestalker.com/).
- [OpenXRay contributors](https://github.com/OpenXRay/xray-16/graphs/contributors), for the engine.
- GSC Game World, for the games and the X-Ray engine.

Terms of use: [License.txt](License.txt).
