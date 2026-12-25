package app.stalker.callofpripyat

import android.content.Context
import android.system.Os
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.util.zip.ZipInputStream

/**
 * Распаковывает активный драйвер из общего пула ([DriverPool]) в `filesDir/vk_driver` и отдаёт
 * нативному коду через переменные окружения `XR_VK_DRIVER_DIR`/`XR_VK_DRIVER_SO`.
 *
 * Активный архив выбирается по настройке `driver_active` (а не «самый свежий» zip); при отсутствии
 * активного/валидного драйвера используется системный Vulkan. Кэш распаковки привязан к пути,
 * размеру, mtime и SHA-256 архива, поэтому подмена файла с тем же именем не оставит старую распаковку.
 * Из `.so` предпочитается arm64 ELF (в том числе указанный в `meta.json`), а не первый попавшийся.
 */
object DriverAutoLoader {
    private const val TAG = "vk_adreno"
    private const val EXTRACT_DIR = "vk_driver"
    private const val MAX_UNPACKED_BYTES = 512L shl 20

    fun apply(context: Context, game: Game = Game.COP) {
        val tmpDir = File(context.cacheDir, "vk_tmp").apply { mkdirs() }.absolutePath
        Os.setenv("XR_VK_HOOK_DIR", context.applicationInfo.nativeLibraryDir, true)
        Os.setenv("XR_VK_TMP_DIR", tmpDir, true)

        try {
            val active = DriverPool.resolveActive(context)
            if (active == null) {
                Log.i(TAG, "no active driver for ${game.id} -> system Vulkan")
                useSystem(context, dropActive = false)
                return
            }
            val zip = active.file
            val prefs = context.getSharedPreferences(DriverPool.PREFS, Context.MODE_PRIVATE)
            val stamp = "${zip.absolutePath}|${zip.name}|${zip.length()}|${zip.lastModified()}|${active.sha256}"
            val destDir = File(context.filesDir, EXTRACT_DIR)

            val savedRel = prefs.getString(DriverPool.KEY_SO_REL, null)
            if (prefs.getString(DriverPool.KEY_STAMP, null) == stamp && savedRel != null) {
                val cachedSo = File(destDir, savedRel)
                if (cachedSo.isFile) {
                    setDriverEnv(cachedSo)
                    Log.i(TAG, "reusing cached ${zip.name} -> ${cachedSo.absolutePath}")
                    return
                }
            }

            // Перераспаковка нового или изменённого архива.
            destDir.deleteRecursively()
            destDir.mkdirs()
            val destCanonical = destDir.canonicalPath + File.separator
            var written = 0L
            val buf = ByteArray(1 shl 16)
            zip.inputStream().use { input ->
                ZipInputStream(input).use { zis ->
                    while (true) {
                        val entry = zis.nextEntry ?: break
                        val name = entry.name.replace('\\', '/')
                        if (name.startsWith("__MACOSX/") || name.startsWith("__MACOSX\\")) {
                            zis.closeEntry()
                            continue
                        }
                        val outFile = File(destDir, name)
                        if (!outFile.canonicalPath.startsWith(destCanonical)) {
                            throw SecurityException("Zip slip: ${entry.name}")
                        }
                        if (entry.isDirectory) {
                            outFile.mkdirs()
                        } else {
                            outFile.parentFile?.mkdirs()
                            FileOutputStream(outFile).use { out ->
                                while (true) {
                                    val n = zis.read(buf)
                                    if (n < 0) break
                                    written += n
                                    if (written > MAX_UNPACKED_BYTES) throw IllegalStateException("zip слишком большой")
                                    out.write(buf, 0, n)
                                }
                            }
                        }
                        zis.closeEntry()
                    }
                }
            }

            val soFile = findLibraryFile(destDir, destCanonical)
                ?: throw IllegalStateException("в ${zip.name} нет .so")

            // Права 0555 (чтение + exec) на все .so внутри (важно для Android 14+).
            destDir.walkTopDown()
                .filter { it.isFile && it.extension.equals("so", ignoreCase = true) }
                .forEach { Os.chmod(it.absolutePath, "555".toInt(8)) }

            val relPath = soFile.canonicalPath.removePrefix(destCanonical)
            prefs.edit()
                .putString(DriverPool.KEY_STAMP, stamp)
                .putString(DriverPool.KEY_SO_REL, relPath)
                .apply()

            setDriverEnv(soFile)
            Log.i(TAG, "extracted ${zip.name} -> ${soFile.absolutePath}")
        } catch (t: Throwable) {
            Log.w(TAG, "auto-load failed, falling back to system Vulkan", t)
            useSystem(context, dropActive = true)
        }
    }

    private fun findLibraryFile(destDir: File, destCanonical: String): File? {
        val soFiles = destDir.walkTopDown()
            .filter { it.isFile && it.extension.equals("so", ignoreCase = true) && it.canonicalPath.startsWith(destCanonical) }
            .toList()

        // 1) meta.json -> libraryName, если он указывает на arm64 .so (или хотя бы существует).
        val metaFile = destDir.walkTopDown().firstOrNull {
            it.isFile && it.name.equals("meta.json", ignoreCase = true)
        }
        var metaCandidate: File? = null
        if (metaFile != null) {
            runCatching {
                val libName = JSONObject(metaFile.readText()).optString("libraryName").trim()
                if (libName.isNotEmpty()) {
                    val direct = File(metaFile.parentFile, libName)
                    val byName = soFiles.firstOrNull { it.name == libName || it.name.endsWith(libName.replace('\\', '/')) }
                    val candidate = listOfNotNull(direct.takeIf { it.isFile }, byName)
                        .map { it.canonicalFile }
                        .firstOrNull { it.canonicalPath.startsWith(destCanonical) }
                    if (candidate != null) {
                        if (DriverPool.isArm64ElfFile(candidate)) return candidate
                        metaCandidate = candidate
                    }
                }
            }
        }
        // 2) Предпочитаем arm64 ELF; при равенстве -- путь с arm64-v8a/arm64.
        val arm64 = soFiles.filter { DriverPool.isArm64ElfFile(it) }
        if (arm64.isNotEmpty()) {
            return arm64.sortedWith(
                compareByDescending<File> { it.absolutePath.contains("arm64", ignoreCase = true) }
                    .thenBy { it.absolutePath }
            ).first()
        }
        // 3) Иначе meta.json или первый .so (совместимость со старыми архивами).
        return metaCandidate ?: soFiles.firstOrNull()
    }

    private fun setDriverEnv(soFile: File) {
        Os.setenv("XR_VK_DRIVER_DIR", soFile.parentFile!!.absolutePath + "/", true)
        Os.setenv("XR_VK_DRIVER_SO", soFile.name, true)
    }

    private fun useSystem(context: Context, dropActive: Boolean) {
        Os.unsetenv("XR_VK_DRIVER_DIR")
        Os.unsetenv("XR_VK_DRIVER_SO")
        if (dropActive) {
            DriverPool.resetToSystem(context)
        } else {
            DriverPool.clearExtractionCache(context)
        }
    }
}
