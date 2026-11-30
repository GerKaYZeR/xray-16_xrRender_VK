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

# OXR_VK

Experimental fork of [OpenXRay](https://github.com/OpenXRay/xray-16) implementing a native **Vulkan 1.1** rendering backend (`xrRender_VK` / `renderer_rvk`) for the X-Ray 1.6.02 engine on Linux (`x86_64` and `aarch64`).

## Overview

The goal of this project is to build a clean-sheet, modular Vulkan renderer directly inside OpenXRay's `RendererModule` plugin architecture, bypassing legacy DirectX-to-OpenGL/Vulkan translation layers. Development progresses incrementally from swapchain presentation and 2D UI rendering toward a full deferred shading and SSAO pipeline.

### Verified Hardware & Drivers
* **Desktop (`x86_64`):** NVIDIA GeForce RTX 5060 (proprietary Linux driver, Vulkan 1.1+)
* **Mobile / ARM64 (`aarch64`):** Qualcomm Adreno 6xx 7xx via Mesa Turnip (`textureCompressionBC` supported)

## Roadmap & Status

* [x] Modular `xrRender_VK` shared library target and `renderer_rvk` mode registration
* [x] SDL2 window lifecycle, `VkSurfaceKHR`, and `VkSwapchainKHR` initialization
* [x] Core engine and `xrGame` startup factory hooks (`IRenderFactory`, `CStatGraph`, `IUIRender`, `IFontRender`)
* [x] Basic `VkRenderPass`, graphics pipeline, and 2D primitive/quad rendering
* [ ] Native `.dds` texture loader (`BC1` / `BC2` / `BC3` direct upload to `VkImage`) and descriptor set binding
* [ ] Full 2D UI, bitmap font, and console rendering
* [ ] SPIR-V shader pipeline and 3D world geometry pass
* [ ] Deferred lighting, shadow mapping, and SSAO

## Building on Linux

Clone the repository with submodules and build with CMake:

```bash

git clone --recursive -b xrender-vk [https://github.com/GerKaYZeR/xray-16_xrRender_VK.git](https://github.com/GerKaYZeR/xray-16_xrRender_VK.git)
cd xray-16_xrRender_VK
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)
```

Running with renderer_rvk

Set the renderer mode in user.ltx (or via the engine console):

renderer renderer_rvk

To test the renderer loop in isolation without loading xrGame:

./xr_3da --nogame

Upstream & License

Based on OpenXRay, an improved open-source version of the X-Ray Engine by GSC Game World.

    Source code: Licensed under the original OpenXRay / GSC Game World non-commercial license terms (see License.txt).

    Game assets: Requires a legal copy of S.T.A.L.K.E.R.: Call of Pripyat (1.6.02).


## Thanks
* [GSC Game World](https://gsc-game.com/) – for creating S.T.A.L.K.E.R. and supporting the community.
* Loxotron – for making the engine sources available.
* [All the OpenXRay contributors](https://github.com/OpenXRay/xray-16/graphs/contributors) – for making the project what it is:
  * The OpenXRay team:
    * [nitrocaster](https://github.com/nitrocaster) – original project founder and former project leader (2014-2018).
    * [Kaffeine](https://github.com/Kaffeine) – initial work on the Linux port, refactoring, polishing.
    * [CrossVR](https://github.com/CrossVR) (Armada651) – creation of the OpenGL renderer, work on the build system, other project maintenance work.
    * [andrew-boyarshin](https://github.com/andrew-boyarshin) – work on the build system.
    * [CasualDev242](https://github.com/CasualDev242) (Swartz27) – work on renderer features.
    * [awdavies](https://github.com/awdavies) – project maintenance work.
    * [Xottab_DUTY](https://github.com/Xottab-DUTY) – former project leader (2018-2026), gathering a new team, creation of the community (GitHub, Discord, VK), defining project guiding principles and goals, working on many areas of tasks (core, renderering, AI, gameplay, UI), SOC/CS/COC support.
    * [intorr](https://github.com/intorr) – work on the project quality, memory leaks, refactoring and optimizations.
    * [eagleivg](https://github.com/eagleivg) – main part of the work on Linux port.
    * [q4a](https://github.com/q4a) – main part of the work on Linux port.
    * [SkyLoader](https://github.com/SkyLoaderr) – OpenGL renderer improvements, stabilization and polishing, other project work.
    * [qweasdd136963](https://github.com/qweasdd136963) – supporting the [OXR_COC](https://github.com/qweasdd136963/OXR_CoC) project (Call of Chernobyl port to latest OpenXRay), other project work on new features, refactoring and bug fixing.
    * [JohnDoe_71Rus](https://github.com/johndoe71rus) – our regular tester.
    * [Chip_exe](https://github.com/007exe) – work on Linux port, maintaining AUR package, our regular tester.
    * [a1batross](https://github.com/a1batross) – work on Linux port.
    * [The Sin!](https://github.com/FreeZoneMods) – new features, refactoring, bug fixing polishing.
    * [Zegeri](https://github.com/Zegeri) – work on Linux port, code quality, fixes, polishing.
    * [drug007](https://github.com/drug007) – work on Linux port.
    * [vTurbine](https://github.com/vTurbine) – work on renderer multithreading, improvements and refactoring.
    * [Zigatun](https://github.com/Zigatun) – work on ARM port.
    * [Masterkatze](https://github.com/Masterkatze) – work on the build system, bug fixing.
    * [Chugunov Roman](https://github.com/ChugunovRoman) – work on [porting Call of Chernobyl to latest OpenXRay](https://github.com/ChugunovRoman/xray-16), extending functionality for modmakers.
    * [yohjimane](https://github.com/yohjimane) – lead developer (2026-current), work on introducing many new features, fixing original engine bugs
  * Other contributors:
    * [alexgdi](https://github.com/alexgdi) – work on organizing project infrastructure, external dependencies.
    * [Shoker](https://github.com/ShokerStlk) – contributing new features, bug fixing.
    * [Alundaio](https://github.com/revolucas) – useful new features, bug fixes and optimizations.
    * [NeoAnomaly](https://github.com/NeoAnomaly) – help with debug functionality on Windows.
    * [RainbowZerg](https://github.com/RainbowZerg) – work on the renderer features, bug fixing.
    * [FozeSt](https://github.com/FozeSt) – help with some fixes and features.
    * [justtails](https://github.com/justtails) (mrnotbadguy) – work on gamepads support and bug fixing.
    * [devnexen](https://github.com/devnexen) – work on FreeBSD support and portability.
    * [vamit611](https://github.com/vamit611) – work on code quality and bug fixes.
    * [ZeeWanderer](https://github.com/ZeeWanderer) – work on the build system.
    * [GeorgeIvlev](https://github.com/GeorgeIvlev) – work on the build system, bug fixing.
    * [r-a-sattarov](https://github.com/r-a-sattarov) – work on portability and E2K support.
    * [TmLev](https://github.com/TmLev) – work on code quality and Docker support.
    * [Plotja](https://github.com/Plotja) – work on new gameplay features, bug fixes, portability, polishing.
    * [jjdredd](https://github.com/jjdredd) – work on various useful features.
    * [dimhotepus](https://github.com/dimhotepus) – work on code quality.
    * [HeapRaid](https://github.com/HeapRaid) – work on renderer cleanup, code quality, portability.
    * [OPNA2608](https://github.com/OPNA2608) – maintaining NixOS package, work on portability.
    * [kosumosu](https://github.com/kosumosu) – work on portability, including E2K support, and renderer features.
    * [Graff46](https://github.com/Graff46) – work on various scripting features.
    * [vertver](https://github.com/vertver) – work on macOS support.
    * [Lnd-stoL](https://github.com/Lnd-stoL) – work on macOS support.
    * [GermanAizek](https://github.com/GermanAizek) – work on code quality, finding and fixing vanilla bugs.
    * [dasehak](https://github.com/dasehak) – work on FreeBSD support, finding and fixing vanilla bugs.
    * [Hrust](https://github.com/Hrusteckiy) – work various features, including UI, CS/SOC support and bug fixes.
    * [johncurley](https://github.com/johncurley) – work on EFX, bugs and portability.
    * [v2v3v4](https://github.com/v2v3v4) – work on physics, useful help with the engine and showing sexy screenshots and videos about his X-Ray fork, but refusing to send pull requests :D
    * [Neloreck](https://github.com/Neloreck) – work on extending Lua scripting features.
    * [sobkas](https://github.com/sobkas) – work on code quality and bug fixing.
    * [AMS21](https://github.com/AMS21) – work on CMake, code quality, and project standards and infrastructure.
    * [olefirenque](https://github.com/olefirenque) – work on multithreading and code optimization.
    * [tsmp](https://github.com/tsmp) – work on performance and code optimization.
  * Individuals, whose work was used, merged or imported:
    * [Im-Dex](https://github.com/Im-dex/xray-162) – x64 support, work on the engine.
    * [tamlin-mike](https://github.com/tamlin-mike) – work on the build system.
    * [Vincent](https://github.com/0xBADEAFFE) – work on the Linux port.
    * [abramcumner](https://github.com/abramcumner) – useful fixes and additions.
    * [Morrey](https://github.com/morrey) (nouverbe, [viventaje](https://github.com/viventaje)) – work on DX12 renderer, Clear Sky support and his Return to Clear Sky mod.
    * [avoitishin](https://github.com/avoitishin) – work on scripting features expansion, other improvements and fixes.
  * Financial supporters:
    * [nitrocaster](https://github.com/nitrocaster), Lukas Friedrich, Luke Jones, NekoIt, Igor Polyakov,
    * Incognito, PJ, RazDva, astral jellybean, Kirill Reprintsev,
    * [John Curley](https://github.com/johncurley), The ParaziT, [clayne](https://github.com/clayne), [sobkas](https://github.com/sobkas), MANfromMOON,
    * Valevicor, Nac, Midiy, Vadim Balashov, Jacob Arms,
    * CatWMuttonChops, Reed777, Interpreter_, nexusasx10, [Egor Olefirenko](https://github.com/olefirenque),
    * Igor Zharenko, SLF, Dmitriy Terletskiy, Alex Brodskiy, Neizvestniy Chelovek,
    * LinuxNerd, [tyabus](https://github.com/tyabus), [Sevenfortyseven](https://github.com/Sevenfortyseven), 777yur0k, ItzVladik,
    * @psistore, @forealdo25, Tech Racoon
* Particular projects and their contributors:
  * [Oxygen](https://github.com/xrOxygen) – for being our friends and giving tips and help with new features, optimizations, bug fixes, etc.
  * [Shoker Weapon Mod](https://github.com/ShokerStlk/xray-16-SWM) – for first introducing 3D (PiP) scopes and implementing new features to overall improve the weaponry of the game.
  * [OGSR](https://github.com/OGSR/OGSR-Engine) – for amazing work on Shadow of Chernobyl.
  * [Call of Chernobyl](https://github.com/revolucas/CoC-Xray) – for useful new features, bug fixes and optimizations.
    * [Anomaly](https://www.moddb.com/mods/stalker-anomaly) – for pushing the boundaries, adding new features and enhancing player experience.
  * [Lost Alpha](https://www.moddb.com/mods/lost-alpha) – for their effort on restoring the old game concept.
    * Lost Alpha DC – for continuing work on Lost Alpha and mastering it.
  * [Living Zone](https://vk.com/projektx) – for pushing the limits of our engine past the edge.
  * [OpenXRay Gunslinger](https://www.moddb.com/mods/openxray-gunslinger) – for introducing new fascinating features and enhancing the game experience with players-approved weapon pack on top of OpenXRay.
  * [IX-Ray](https://github.com/ixray-team) – for being at the edge of technology.
* Companies:
  * [CoderGears](https://www.cppdepend.com) – thanks for providing a [free Pro Licence for CppDepend](https://www.cppdepend.com/cppdependfoross), an amazing and powerful tool for C and C++. <br>
    [![CppDepend logo](https://www.cppdepend.com/images/cppdependlogo.png)](https://www.cppdepend.com)
  * [PVS-Studio LLC](https://pvs-studio.com/pvs-studio/?utm_source=website&utm_medium=github&utm_campaign=open_source) – thanks for proving us a [free licence](https://pvs-studio.ru/ru/order/open-source-license/?utm_source=website&utm_medium=github&utm_campaign=open_source) for PVS-Studio, a static analyzer for C, C++, C#, and Java code.

If your work is being used in our project and you are not mentioned here or in the [contributors page](https://github.com/OpenXRay/xray-16/graphs/contributors), please, write to us and we will add you. Or send us a pull request with you added to this list ;)
