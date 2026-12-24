add_executable(xrAndroidProbe)

target_sources(xrAndroidProbe PRIVATE
    main.cpp
)

target_include_directories(xrAndroidProbe
    PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/Externals/LuaJIT/src"
)

target_link_libraries(xrAndroidProbe
    PRIVATE
    xrCore
    xrLuaJIT
    log        # __android_log_* -- pulled in by liblog for on-device logging
)
