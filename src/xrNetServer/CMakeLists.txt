add_library(xrNetServer)

target_sources(xrNetServer PRIVATE
    guids.cpp
    ip_filter.cpp
    ip_filter.h
    NET_AuthCheck.cpp
    NET_AuthCheck.h
    #NET_Client.cpp
    #NET_Client.h
    NET_Common.cpp
    NET_Common.h
    NET_Compressor.cpp
    NET_Compressor.h
    NET_Log.cpp
    NET_Log.h
    NET_Messages.h
    NET_PlayersMonitor.h
    #NET_Server.cpp
    #NET_Server.h
    NET_Shared.h
    stdafx.cpp
    stdafx.h
    empty/NET_Client.cpp
    empty/NET_Client.h
    empty/NET_Server.cpp
    empty/NET_Server.h
)

# DirectPlay 8 по сети без Windows -- совместим с ПК-сервером и ПК-клиентом. Телефоны и ПК с Linux.
if (UNIX)
    target_sources(xrNetServer PRIVATE
        dplay8/dp8.cpp
        dplay8/dp8.h
        dplay8/dp8_xray.h
    )

    # xrMPE: GameNetworkingSockets 1.4.1 (+ protobuf, OpenSSL) под arm64: ${XR_GNS_ROOT}/{include,lib}.
    # Собирается скриптом android/tools/build_gns.sh; без него сборка идёт без xrMPE-транспорта.
    if (XR_GNS_ROOT AND EXISTS "${XR_GNS_ROOT}/lib/libGameNetworkingSockets_s.a")
        target_sources(xrNetServer PRIVATE dplay8/gns.cpp dplay8/gns.h empty/xrmpe_desc.h)
        target_compile_definitions(xrNetServer PUBLIC XR_GNS=1 STEAMNETWORKINGSOCKETS_STATIC_LINK=1)
        target_include_directories(xrNetServer PRIVATE "${XR_GNS_ROOT}/include" "${XR_GNS_ROOT}/include/GameNetworkingSockets")
        target_link_libraries(xrNetServer PUBLIC
            "${XR_GNS_ROOT}/lib/libGameNetworkingSockets_s.a"
            "${XR_GNS_ROOT}/lib/libprotobuf.a"
            "${XR_GNS_ROOT}/lib/libssl.a"
            "${XR_GNS_ROOT}/lib/libcrypto.a")
    endif()
endif()

target_include_directories(xrNetServer
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/src"
)

target_link_libraries(xrNetServer
    PRIVATE
    xrCore
)

target_compile_definitions(xrNetServer
    PRIVATE
    XR_NETSERVER_EXPORTS
)

set_target_properties(xrNetServer PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrNetServer
    PRIVATE
    stdafx.h
)

if (BUILD_SHARED_LIBS)
    install(TARGETS xrNetServer LIBRARY
        DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    )
endif()
