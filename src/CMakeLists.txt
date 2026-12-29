add_compile_definitions(
    $<$<CONFIG:ReleaseMasterGold>:MASTER_GOLD>
    $<$<NOT:$<BOOL:${BUILD_SHARED_LIBS}>>:XRAY_STATIC_BUILD>
    $<$<CONFIG:ReleaseMasterGold>:XRAY_EXCEPTIONS=0>
    $<$<NOT:$<CONFIG:ReleaseMasterGold>>:XRAY_EXCEPTIONS=1>
)

add_compile_options(${XRAY_ENABLE_WARNINGS})

if (ANDROID)
    # Modules are enabled one at a time as they get ported, in dependency
    # order. Anything not listed here still needs work -- see PROGRESS.md.
    add_subdirectory(utils)             # xrMiscMath
    add_subdirectory(Layers)            # xrAPI only; the renderer is stage 5
    add_subdirectory(xrCore)
    add_subdirectory(xrCDB)
    add_subdirectory(xrMaterialSystem)
    add_subdirectory(xrNetServer)
    add_subdirectory(xrScriptEngine)
    add_subdirectory(xrSound)
    add_subdirectory(xrEngine)
    add_subdirectory(xrAICore)
    add_subdirectory(xrUICore)
    add_subdirectory(xrParticles)
    add_subdirectory(xrPhysics)
    add_subdirectory(xrGameSpy)
    add_subdirectory(xrGame)
    add_subdirectory(xrMedia)
    add_subdirectory(xr_3da)
    return()
endif()

add_subdirectory(utils)
add_subdirectory(Layers)
add_subdirectory(xr_3da)
add_subdirectory(xrAICore)
add_subdirectory(xrUICore)
add_subdirectory(xrCDB)
add_subdirectory(xrCore)
add_subdirectory(xrEngine)
add_subdirectory(xrGame)
add_subdirectory(xrGameSpy)
add_subdirectory(xrMaterialSystem)
add_subdirectory(xrMedia)
add_subdirectory(xrNetServer)
add_subdirectory(xrParticles)
add_subdirectory(xrPhysics)
add_subdirectory(xrScriptEngine)
add_subdirectory(xrSound)
add_subdirectory(utils/xrdb_astc)
