# Сетевой модуль отдельно от движка: библиотека dp8 и проверка.
# В самой игре файл не участвует: там те же исходники собирает ../CMakeLists.txt.
#   cmake -S src/xrNetServer/dplay8 -B build-net && cmake --build build-net && ctest --test-dir build-net
cmake_minimum_required(VERSION 3.16)
project(dp8 CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

if (WIN32)
    message(FATAL_ERROR "dp8: сокеты пока только POSIX (Linux, Android). Под Windows сам протокол есть в системе: dpnet.dll.")
endif()

find_package(Threads REQUIRED)

add_library(dp8 STATIC dp8.cpp dp8.h)
target_compile_definitions(dp8 PRIVATE DP8_STANDALONE)
target_include_directories(dp8 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(dp8 PUBLIC Threads::Threads)

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    add_executable(dp8_test tests/dp8_test.cpp)
    target_link_libraries(dp8_test PRIVATE dp8)
    add_test(NAME dp8 COMMAND dp8_test 6)
endif()
