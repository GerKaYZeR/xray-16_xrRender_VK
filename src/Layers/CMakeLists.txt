add_subdirectory(xrAPI)

if (ANDROID)
    add_subdirectory(xrRenderPC_GL)
    add_subdirectory(xrRenderPC_VK)
    add_subdirectory(xrRenderPC_R1)
    return()
endif()

if (WIN32)
    add_subdirectory(xrRenderPC_R4)
endif()

add_subdirectory(xrRenderPC_GL)
add_subdirectory(xrRenderPC_VK)
add_subdirectory(xrRenderPC_R1)
