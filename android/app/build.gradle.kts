plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "app.stalker.callofpripyat"
    compileSdk = 35

    defaultConfig {
        applicationId = "app.stalker.callofpripyat"

        // 28 is the floor for the whole port: glob()/globfree(), which xrCore's
        // LocatorAPI needs to enumerate the game's archives, are
        // __INTRODUCED_IN(28) in bionic. See PROGRESS.md.
        minSdk = 28
        targetSdk = 34

        versionCode = 34
        versionName = "1.6.02.002.24 OBT"

        ndk {
            // The port targets one ABI on purpose; see CLAUDE.md.
            abiFilters += (project.findProperty("abi") as String?) ?: "arm64-v8a"
        }
    }

    // NOTE: the native libraries are built by the project's own CMake, not by
    // Gradle. That build takes half an hour and is driven from a POSIX shell
    // (LuaJIT's host tools require it), so wiring it into externalNativeBuild
    // would mean running it again under Gradle for no benefit. Gradle picks up
    // the finished artefacts from jniLibs, which android/stage-libs.sh fills.
    // See PROGRESS.md for the reasoning and the follow-up.
    sourceSets["main"].jniLibs.srcDirs("src/main/jniLibs", "libs-native")

    buildTypes {
        release {
            isMinifyEnabled = false
            // Debuggable on purpose for now: this build exists to get the first
            // frame on screen, and logcat access matters more than hardening.
            isDebuggable = true
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    packaging {
        jniLibs {
            // Let the dynamic loader map the libraries directly from the APK.
            useLegacyPackaging = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.13.1")
    // Установка модов из zip/7z/rar/rar5 (ModInstaller.kt): 7-Zip-JBinding -- jar в libs, .so в libs-native (сборка без сети).
    implementation(fileTree(mapOf("dir" to "libs", "include" to listOf("*.jar"))))
}
