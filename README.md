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

