find_package(Vulkan REQUIRED)

add_library(xrRender_VK)

target_sources(xrRender_VK PRIVATE
    xrRender_VK.cpp
    vk_core.hpp
    vk_core.cpp
    vk_render.hpp
    vk_render.cpp
    vk_stubs.hpp
    vk_compat.hpp
    vk_compat.cpp
    vk_ui.cpp
    vk_font.cpp
    vk_objects.cpp
    vk_texture.hpp
    vk_texture.cpp
)

target_precompile_headers(xrRender_VK PRIVATE 
	stdafx.h
)

target_link_libraries(xrRender_VK PRIVATE 
	xrCore 
	xrEngine 
	xrCDB 
	xrAPI
	xrImGui
)

target_include_directories(xrRender_VK
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${XRAY_SOURCE_DIR}/src"
    "${XRAY_SOURCE_DIR}/src/Include/xrRender"
    "${XRAY_SOURCE_DIR}/Externals"
)

target_link_libraries(xrRender_VK
    PRIVATE
    Vulkan::Vulkan
    xrAPI
    xrCore
    xrEngine
)

target_compile_definitions(xrRender_VK
    PRIVATE
    XRRENDER_VK_EXPORTS
    RENDER_NAMESPACE=render_vk
    PURE_DYNAMIC_CAST
)

set_target_properties(xrRender_VK PROPERTIES
    PREFIX ""
)

if (BUILD_SHARED_LIBS)
    install(TARGETS xrRender_VK LIBRARY
        DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    )
endif()
