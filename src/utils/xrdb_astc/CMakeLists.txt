find_package(astcenc CONFIG REQUIRED)
find_package(ZLIB REQUIRED)

add_executable(xrdb_astc
    mainCS_CoP.cpp
    dds_to_ktx2.h
    etc2_encode.h
)

target_include_directories(xrdb_astc PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/Externals/gli
    ${LZO_INCLUDE_DIR}
)

target_link_libraries(xrdb_astc PRIVATE
    xrCore
    astcenc::astcenc
    ZLIB::ZLIB
    ${LZO_LIBRARY}
)
