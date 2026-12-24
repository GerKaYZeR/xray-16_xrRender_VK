find_package(astcenc CONFIG REQUIRED)

add_executable(xrdb_astc
    mainCS_CoP.cpp
)

target_include_directories(xrdb_astc PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/Externals/gli
)

target_link_libraries(xrdb_astc PRIVATE
    xrCore
    astcenc::astcenc
)
