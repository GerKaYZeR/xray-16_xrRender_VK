plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

val appVersionCode = 47
val appVersionName = "1.6.02.002.29OBT-HF2"
val repoRoot = rootProject.projectDir.parentFile
val packAssetsDir = layout.buildDirectory.dir("generated/packAssets")
val packId = "${appVersionName.replace(' ', '-')}-$appVersionCode"

android {
    namespace = "app.stalker.callofpripyat"
    compileSdk = 35

    defaultConfig {
        applicationId = "app.stalker.launch"

        // 28 is the floor for the whole port: glob()/globfree(), which xrCore's
        // LocatorAPI needs to enumerate the game's archives, are
        // __INTRODUCED_IN(28) in bionic. See PROGRESS.md.
        minSdk = 28
        targetSdk = 34

        versionCode = appVersionCode
        versionName = appVersionName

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
    sourceSets["main"].assets.srcDirs(
        "src/main/assets",
        packAssetsDir
    )

    androidResources {
        // Бинарные ресурсы и .ltx не сжимаем: их читают напрямую через asset-поток/без лишней распаковки.
        noCompress += listOf("dds", "ktx", "xr", "spv", "ltx")
    }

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
            // Обязательно true для libadrenotools / Turnip: .so должны физически
            // распаковаться в applicationInfo.nativeLibraryDir.
            useLegacyPackaging = true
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

// Полный APK: fsgame.ltx + gamedata (res/gamedata с шейдерами + android/gamedata)
// попадают в assets/pack и распаковываются PackInstaller при первом запуске/обновлении.
val generatePackAssets = tasks.register<Exec>("generatePackAssets") {
    group = "build"
    description = "Packs base fsgame/gamedata and per-game overlays into assets/pack"
    commandLine(
        "python3",
        rootProject.file("tools/make_pack_assets.py").absolutePath,
        packAssetsDir.get().asFile.absolutePath,
        packId,
    )
    inputs.file(rootProject.file("tools/make_pack_assets.py"))
    inputs.file(repoRoot.resolve("res/fsgame.ltx"))
    inputs.dir(repoRoot.resolve("res/gamedata"))
    inputs.dir(repoRoot.resolve("android/gamedata"))
    inputs.dir(rootProject.file("pack"))
    outputs.dir(packAssetsDir)
}

tasks.configureEach {
    if (name.startsWith("merge") && name.endsWith("Assets")) {
        dependsOn(generatePackAssets)
    }
}
