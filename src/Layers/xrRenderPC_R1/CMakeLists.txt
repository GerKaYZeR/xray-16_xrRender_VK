# «Статическое освещение» -- мобильный аналог r1 с ПК (только Android).
# Код R1 из истории репозитория (удалён из апстрима вместе с DX9 в 7082931be)
# поверх того же слоя Vulkan, что у xrRenderPC_VK: USE_OGL + USE_VK, общий код
# собран с RENDER == R_R1. Шейдеры -- gl_r1 (GLSL ES по образцу shaders/r1).
# Библиотека glslang (xrGlslang) заводится в xrRenderPC_VK.

add_library(xrRender_VK_R1)

target_sources(xrRender_VK_R1 PRIVATE
    FStaticRender.cpp
    FStaticRender.h
    FStaticRender_Blenders.cpp
    FStaticRender_Loader.cpp
    FStaticRender_RenderTarget.cpp
    FStaticRender_RenderTarget.h
    FStaticRender_Shaders.cpp
    FStaticRender_Types.h
    GlowManager.cpp
    GlowManager.h
    LightPPA.cpp
    LightPPA.h
    LightProjector.cpp
    LightProjector.h
    LightShadows.cpp
    LightShadows.h
    R1_GrassLight.cpp
    R1_GrassLight.h
    R1P_LampCut.cpp
    R1P_LampCut.h
    R1P_LightShadow.cpp
    R1P_Reflection.cpp
    R1P_Shore.cpp
    R1P_SunShafts.cpp
    R1P_SunShadow.cpp
    stdafx.cpp
    stdafx.h
    xrRender_R1.cpp
    vk_test_hw.cpp
    ../xrRender/Animation.cpp
    ../xrRender/Animation.h
    ../xrRender/AnimationKeyCalculate.h
    ../xrRender/Blender_CLSID.h
    ../xrRender/Blender.cpp
    ../xrRender/Blender.h
    ../xrRender/Blender_Recorder.cpp
    ../xrRender/Blender_Recorder.h
    ../xrRender/Blender_Recorder_R2.cpp
    ../xrRender/Blender_Recorder_StandartBinding.cpp
    ../xrRender/BufferUtils.h
    ../xrRender/ColorMapManager.cpp
    ../xrRender/ColorMapManager.h
    ../xrRender/D3DUtils.cpp
    ../xrRender/D3DUtils.h
    ../xrRender/D3DXRenderBase.cpp
    ../xrRender/D3DXRenderBase.h
    ../xrRender/DetailFormat.h
    ../xrRender/DetailManager_CACHE.cpp
    ../xrRender/DetailManager.cpp
    ../xrRender/DetailManager_Decompress.cpp
    ../xrRender/DetailManager_soft.cpp
    ../xrRender/DetailManager.h
    ../xrRender/DetailManager_VS.cpp
    ../xrRender/DetailModel.cpp
    ../xrRender/DetailModel.h
    ../xrRender/du_box.cpp
    ../xrRender/du_box.h
    ../xrRender/du_cone.cpp
    ../xrRender/du_cone.h
    ../xrRender/du_cylinder.cpp
    ../xrRender/du_cylinder.h
    ../xrRender/du_sphere.cpp
    ../xrRender/du_sphere.h
    ../xrRender/du_sphere_part.cpp
    ../xrRender/du_sphere_part.h
    ../xrRender/dxDebugRender.cpp
    ../xrRender/dxDebugRender.h
    ../xrRender/dxEnvironmentRender.cpp
    ../xrRender/dxEnvironmentRender.h
    ../xrRender/dxFontRender.cpp
    ../xrRender/dxFontRender.h
    ../xrRender/dxImGuiRender.cpp
    ../xrRender/dxImGuiRender.h
    ../xrRender/dxLensFlareRender.cpp
    ../xrRender/dxLensFlareRender.h
    ../xrRender/dxObjectSpaceRender.cpp
    ../xrRender/dxObjectSpaceRender.h
    ../xrRender/dxParticleCustom.cpp
    ../xrRender/dxParticleCustom.h
    ../xrRender/dxRainRender.cpp
    ../xrRender/dxRainRender.h
    ../xrRender/dxRenderFactory.cpp
    ../xrRender/dxRenderFactory.h
    ../xrRender/dxStatGraphRender.cpp
    ../xrRender/dxStatGraphRender.h
    ../xrRender/dxThunderboltDescRender.cpp
    ../xrRender/dxThunderboltDescRender.h
    ../xrRender/dxThunderboltRender.cpp
    ../xrRender/dxThunderboltRender.h
    ../xrRender/dxUIRender.cpp
    ../xrRender/dxUIRender.h
    ../xrRender/dxUISequenceVideoItem.cpp
    ../xrRender/dxUISequenceVideoItem.h
    ../xrRender/dxUIShader.cpp
    ../xrRender/dxUIShader.h
    ../xrRender/dxWallMarkArray.cpp
    ../xrRender/dxWallMarkArray.h
    ../xrRender/ETextureParams.cpp
    ../xrRender/ETextureParams.h
    ../xrRender/FBasicVisual.cpp
    ../xrRender/FBasicVisual.h
    ../xrRender/FHierrarhyVisual.cpp
    ../xrRender/FHierrarhyVisual.h
    ../xrRender/FLOD.cpp
    ../xrRender/FLOD.h
    ../xrRender/FProgressive.cpp
    ../xrRender/FProgressive.h
    ../xrRender/FSkinned.cpp
    ../xrRender/FSkinned.h
    ../xrRender/FSkinnedTypes.h
    ../xrRender/FTreeVisual.cpp
    ../xrRender/FTreeVisual.h
    ../xrRender/FVF.h
    ../xrRender/FVisual.cpp
    ../xrRender/FVisual.h
    ../xrRender/HOM.cpp
    ../xrRender/HOM.h
    ../xrRender/HWCaps.h
    ../xrRender/IRenderDetailModel.h
    ../xrRender/KinematicAnimatedDefs.h
    ../xrRender/KinematicsAddBoneTransform.hpp
    ../xrRender/light.cpp
    ../xrRender/Light_DB.cpp
    ../xrRender/Light_DB.h
    ../xrRender/light.h
    ../xrRender/Light_Package.cpp
    ../xrRender/Light_Package.h
    ../xrRender/LightTrack.cpp
    ../xrRender/LightTrack.h
    ../xrRender/ModelPool.cpp
    ../xrRender/ModelPool.h
    ../xrRender/NvTriStrip.cpp
    ../xrRender/NvTriStrip.h
    ../xrRender/NvTriStripObjects.cpp
    ../xrRender/NvTriStripObjects.h
    ../xrRender/occRasterizer_core.cpp
    ../xrRender/occRasterizer.cpp
    ../xrRender/occRasterizer.h
    ../xrRender/ParticleBake.cpp
    ../xrRender/ParticleBake.h
    ../xrRender/ParticleEffect.cpp
    ../xrRender/ParticleEffectDef.cpp
    ../xrRender/ParticleEffectDef.h
    ../xrRender/ParticleEffect.h
    ../xrRender/ParticleGroup.cpp
    ../xrRender/ParticleGroup.h
    ../xrRender/PSLibrary.cpp
    ../xrRender/PSLibrary.h
    ../xrRender/QueryHelper.h
    ../xrRender/R_Backend.cpp
    ../xrRender/R_Backend_DBG.cpp
    ../xrRender/R_Backend.h
    ../xrRender/R_Backend_hemi.cpp
    ../xrRender/R_Backend_hemi.h
    ../xrRender/R_Backend_Runtime.cpp
    ../xrRender/R_Backend_Runtime.h
    ../xrRender/R_Backend_tree.cpp
    ../xrRender/R_Backend_tree.h
    ../xrRender/R_Backend_xform.cpp
    ../xrRender/R_Backend_xform.h
    ../xrRender/r_constants_cache.h
    ../xrRender/r_constants.cpp
    ../xrRender/r_constants.h
    ../xrRender/r__dsgraph_build.cpp
    ../xrRender/r__dsgraph_render.cpp
    ../xrRender/r__dsgraph_render_lods.cpp
    ../xrRender/r__dsgraph_types.h
    ../xrRender/R_DStreams.cpp
    ../xrRender/R_DStreams.h
    ../xrRender/ResourceManager.cpp
    ../xrRender/ResourceManager.h
    ../xrRender/ResourceManager_Loader.cpp
    ../xrRender/ResourceManager_Reset.cpp
    ../xrRender/ResourceManager_Resources.cpp
    ../xrRender/r__occlusion.cpp
    ../xrRender/r__occlusion.h
    ../xrRender/r__pixel_calculator.cpp
    ../xrRender/r__pixel_calculator.h
    ../xrRender/r__sector.cpp
    ../xrRender/r__sector.h
    ../xrRender/r__sector_detect.cpp
    ../xrRender/r__sector_traversal.cpp
    ../xrRender/r__sync_point.cpp
    ../xrRender/r__sync_point.h
    ../xrRender/Shader.cpp
    ../xrRender/Shader.h
    ../xrRender/ShaderResourceTraits.h
    ../xrRender/SH_Atomic.cpp
    ../xrRender/SH_Atomic.h
    ../xrRender/SH_Constant.cpp
    ../xrRender/SH_Constant.h
    ../xrRender/SH_Matrix.cpp
    ../xrRender/SH_Matrix.h
    ../xrRender/SH_RT.h
    ../xrRender/SH_Texture.h
    ../xrRender/SkeletonAnimated.cpp
    ../xrRender/SkeletonAnimated.h
    ../xrRender/SkeletonCustom.cpp
    ../xrRender/SkeletonCustom.h
    ../xrRender/SkeletonRigid.cpp
    ../xrRender/SkeletonX.cpp
    ../xrRender/SkeletonX.h
    ../xrRender/SkeletonXSkinXW.h
    ../xrRender/SkeletonXSkinXW_CPP.cpp
    ../xrRender/SkeletonXSkinXW_SSE.cpp
    ../xrRender/SkeletonXVertRender.h
    ../xrRender/TextureDescrManager.cpp
    ../xrRender/TextureDescrManager.h
    ../xrRender/tss_def.cpp
    ../xrRender/tss_def.h
    ../xrRender/tss.h
    ../xrRender/VertexCache.cpp
    ../xrRender/VertexCache.h
    ../xrRender/WallmarksEngine.cpp
    ../xrRender/WallmarksEngine.h
    ../xrRender/xr_effgamma.cpp
    ../xrRender/xr_effgamma.h
    ../xrRender/xrRender_console.cpp
    ../xrRender/xrRender_console.h
    ../xrRender/xrStripify.cpp
    ../xrRender/xrStripify.h
    ../xrRenderGL/Blender_Recorder_GL.cpp
    ../xrRenderVK/CommonTypes.h
    ../xrRenderVK/vkCompat.h
    ../xrRenderVK/vkResources.cpp
    ../xrRenderVK/vkResources.h
    ../xrRenderVK/vkShaders.cpp
    ../xrRenderVK/vkMemory.cpp
    ../xrRenderVK/vkMemory.h
    ../xrRenderVK/vkTextureUtils.cpp
    ../xrRenderVK/vkTextureUtils.h
    ../xrRenderVK/vkBufferUtils.cpp
    ../xrRenderGL/glDetailManager_VS.cpp
    ../xrRenderGL/glHWCaps.cpp
    ../xrRenderVK/vkBackend.cpp
    ../xrRenderVK/vkBackend.h
    ../xrRenderVK/vkGpuDebug.cpp
    ../xrRenderVK/vkGpuDebug.h
    ../xrRenderVK/vkHW.cpp
    ../xrRenderVK/vkHW.h
    ../xrRenderVK/vk_adreno.cpp
    ../xrRenderVK/vk_adreno.h
    ../xrRenderVK/vkR_Backend_Runtime.h
    ../xrRenderVK/vkr_constants.cpp
    ../xrRenderVK/vkr_constants_cache.h
    ../xrRenderVK/vkr_screenshot.cpp
    ../xrRenderGL/glr_screenshot.h
    ../xrRenderGL/glResourceManager_Resources.cpp
    ../xrRenderGL/glResourceManager_Scripting.cpp
    ../xrRenderVK/vkSH_RT.cpp
    ../xrRenderVK/vkSH_Texture.cpp
    ../xrRenderVK/vkState.cpp
    ../xrRenderVK/vkState.h
    ../xrRenderVK/Ktx2.cpp
    ../xrRenderVK/Ktx2.h
    ../xrRenderVK/vkTexture.cpp
    ../../Include/xrRender/animation_blend.h
    ../../Include/xrRender/animation_motion.h
    ../../Include/xrRender/DebugRender.h
    ../../Include/xrRender/DebugShader.h
    ../../Include/xrRender/DrawUtils.h
    ../../Include/xrRender/EnvironmentRender.h
    ../../Include/xrRender/FactoryPtr.h
    ../../Include/xrRender/FontRender.h
    ../../Include/xrRender/KinematicsAnimated.h
    ../../Include/xrRender/Kinematics.h
    ../../Include/xrRender/LensFlareRender.h
    ../../Include/xrRender/ObjectSpaceRender.h
    ../../Include/xrRender/ParticleCustom.h
    ../../Include/xrRender/particles_systems_library_interface.hpp
    ../../Include/xrRender/RainRender.h
    ../../Include/xrRender/RenderDetailModel.h
    ../../Include/xrRender/RenderFactory.h
    ../../Include/xrRender/RenderVisual.h
    ../../Include/xrRender/StatGraphRender.h
    ../../Include/xrRender/ThunderboltDescRender.h
    ../../Include/xrRender/ThunderboltRender.h
    ../../Include/xrRender/UIRender.h
    ../../Include/xrRender/UISequenceVideoItem.h
    ../../Include/xrRender/UIShader.h
    ../../Include/xrRender/WallMarkArray.h
    ../../utils/xrLC_Light/R_light.h
    ../xrRender/blenders/BlenderDefault.cpp
    ../xrRender/blenders/BlenderDefault.h
    ../xrRender/blenders/Blender_Blur.cpp
    ../xrRender/blenders/Blender_Blur.h
    ../xrRender/blenders/Blender_BmmD.cpp
    ../xrRender/blenders/Blender_BmmD.h
    ../xrRender/blenders/Blender_Editor_Selection.cpp
    ../xrRender/blenders/Blender_Editor_Selection.h
    ../xrRender/blenders/Blender_Editor_Wire.cpp
    ../xrRender/blenders/Blender_Editor_Wire.h
    ../xrRender/blenders/Blender_LaEmB.cpp
    ../xrRender/blenders/Blender_LaEmB.h
    "../xrRender/blenders/Blender_Lm(EbB).cpp"
    "../xrRender/blenders/Blender_Lm(EbB).h"
    ../xrRender/blenders/Blender_Model.cpp
    ../xrRender/blenders/Blender_Model.h
    ../xrRender/blenders/Blender_Model_EbB.cpp
    ../xrRender/blenders/Blender_Model_EbB.h
    ../xrRender/blenders/Blender_Particle.cpp
    ../xrRender/blenders/Blender_Particle.h
    ../xrRender/blenders/Blender_Screen_GRAY.cpp
    ../xrRender/blenders/Blender_Screen_GRAY.h
    ../xrRender/blenders/Blender_Screen_SET.cpp
    ../xrRender/blenders/Blender_Screen_SET.h
    ../xrRender/blenders/Blender_Shadow_Texture.cpp
    ../xrRender/blenders/Blender_Shadow_Texture.h
    ../xrRender/blenders/Blender_Shadow_World.cpp
    ../xrRender/blenders/Blender_Shadow_World.h
    ../xrRender/blenders/Blender_Vertex.cpp
    ../xrRender/blenders/Blender_Vertex.h
    ../xrRender/blenders/Blender_Vertex_aref.cpp
    ../xrRender/blenders/Blender_Vertex_aref.h
    ../xrRender/blenders/Blender_default_aref.cpp
    ../xrRender/blenders/Blender_default_aref.h
    ../xrRender/blenders/Blender_detail_still.cpp
    ../xrRender/blenders/Blender_detail_still.h
    ../xrRender/blenders/Blender_tree.cpp
    ../xrRender/blenders/Blender_tree.h
    ../xrRender/blenders/blender_light.cpp
    ../xrRender/blenders/blender_light.h
)


target_include_directories(xrRender_VK_R1
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/src/Layers/xrRender"
    "${CMAKE_SOURCE_DIR}/src/Include/xrRender"
    "${CMAKE_SOURCE_DIR}/sdk/include"
    "${CMAKE_SOURCE_DIR}/sdk/include/DirectXMesh"
    "${CMAKE_SOURCE_DIR}/Externals"
    "${CMAKE_SOURCE_DIR}/Externals/gli"
    "${CMAKE_SOURCE_DIR}/Externals/gli/external"
)

# Сжатие уровней KTX2; в NDK zlib входит в систему.
find_package(ZLIB REQUIRED)

target_link_libraries(xrRender_VK_R1
    PRIVATE
    ZLIB::ZLIB
    volk
    xrAPI
    xrCDB
    xrCore
    xrEngine
    xrMaterialSystem
    xrParticles
    xrScriptEngine
    xrImGui

    # Загрузчик Vulkan из NDK.
    xrGlslang
)

target_compile_definitions(xrRender_VK_R1 PRIVATE VK_NO_PROTOTYPES)
if (XRAY_GPU_DEBUG)
    target_compile_definitions(xrRender_VK_R1 PRIVATE XR_GPU_DEBUG)
endif()
if (ANDROID AND CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    target_link_libraries(xrRender_VK_R1 PRIVATE adrenotools)
    target_compile_definitions(xrRender_VK_R1 PRIVATE VK_USE_PLATFORM_ANDROID_KHR)
endif()

target_compile_definitions(xrRender_VK_R1
    PRIVATE
    XRRENDER_VK_R1_EXPORTS
    USE_OGL
    USE_VK
    RENDER_NAMESPACE=render_vk_r1
    PURE_DYNAMIC_CAST
)

set_target_properties(xrRender_VK_R1 PROPERTIES
    PREFIX ""
)

if (BUILD_SHARED_LIBS AND UNIX)
    # На Linux оба рендерера (xrRender_VK и xrRender_VK_R1) линкуют статические volk/glslang/ImGui
    # и экспортируют одинаковые символы (volkInitialize и т.п.). Так как xrRender_VK.so грузится
    # раньше, вызов volkInitialize() из R1-модуля попадал в копию из xrRender_VK, указатели
    # Vulkan в R1 оставались пустыми, проверка xrRender_test_hw() падала, и режимы R1
    # (renderer_vk_r1 / lite / lite2 / r1p) вообще не попадали в список рендереров.
    # -Bsymbolic привязывает ссылки внутри .so к собственным определениям.
    target_link_options(xrRender_VK_R1 PRIVATE -Wl,-Bsymbolic)
endif()

target_precompile_headers(xrRender_VK_R1
    PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:stdafx.h>
)

if (BUILD_SHARED_LIBS)
    install(TARGETS xrRender_VK_R1 LIBRARY
        DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    )
endif()

# Android (28.10): с -fno-strict-aliasing -ffp-contract=off для всего движка (25.10) НПС и двери в помещениях ЗП стали светлее (сверка 28.10: патч ad -- темнее). Слой рендера собирается как прежде.
if (ANDROID)
    target_compile_options(xrRender_VK_R1 PRIVATE -fstrict-aliasing -ffp-contract=on)
endif()

# Android (28.10, исправление): расчёт костей и скининг скелета (кости трупов и НПС) -- с -fno-strict-aliasing -ffp-contract=off, как физика
# (25.10: иначе кости улетают и трупы растягиваются в длинные палки). Остальной слой рендера -- со строгими флагами (светлые НПС).
if (ANDROID)
    file(GLOB XR_SKINNING_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../xrRender/Skeleton*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../xrRender/FSkinned*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/../xrRender/Kinematics*.cpp")
    get_filename_component(XR_RENDER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../xrRender" ABSOLUTE)
    set(XR_SKINNING_ABS "")
    foreach(f ${XR_SKINNING_SOURCES})
        get_filename_component(fa "${f}" ABSOLUTE)
        list(APPEND XR_SKINNING_ABS "${fa}")
    endforeach()
    set_source_files_properties(${XR_SKINNING_ABS} PROPERTIES COMPILE_OPTIONS "-fno-strict-aliasing;-ffp-contract=off")
endif()

