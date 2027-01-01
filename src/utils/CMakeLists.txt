add_subdirectory(xrMiscMath)

if (ANDROID)
    # Console probe used to validate the port on real hardware (stage 4).
    #add_subdirectory(xrAndroidProbe)
endif()

# Modding SDK: PC only, never part of a normal engine or APK build.
if (XRAY_BUILD_SDK)
    add_subdirectory(xrSdk)
endif()
