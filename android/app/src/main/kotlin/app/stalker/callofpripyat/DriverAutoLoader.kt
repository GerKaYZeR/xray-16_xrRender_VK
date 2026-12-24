package app.stalker.callofpripyat

import android.content.Context
import android.os.Environment
import android.system.Os
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.util.zip.ZipInputStream

object DriverAutoLoader {
    private const val TAG = "vk_adreno"
    private const val PREFS = "vk_driver_auto"
    private const val KEY_STAMP = "zip_stamp"
    private const val KEY_SO_REL = "so_rel"
    private const val EXTRACT_DIR = "vk_driver"

    // Для CS/SoC меняется только имя папки ("STALKER Clear Sky" и т.д.)
    fun apply(context: Context, gameDirName: String = "STALKER Call of Pripyat") {
        val tmpDir = File(context.cacheDir, "vk_tmp").apply { mkdirs() }.absolutePath
        Os.setenv("XR_VK_HOOK_DIR", context.applicationInfo.nativeLibraryDir, true)
        Os.setenv("XR_VK_TMP_DIR", tmpDir, true)

        try {
            val driversDir = File(
                Environment.getExternalStorageDirectory(),
                "$gameDirName/gamedata/drivers"
            )
            val zips = driversDir.listFiles { f ->
                f.isFile && f.extension.equals("zip", ignoreCase = true)
            }
            if (zips == null || zips.isEmpty()) {
                Log.i(TAG, "no zip in ${driversDir.absolutePath} -> system Vulkan")
                clearCustom(context)
                return
            }

            // Берём самый свежий .zip (подойдёт и turnip*.zip, и любой другой)
            val zip = zips.maxByOrNull { it.lastModified() }!!
            val stamp = "${zip.name}|${zip.length()}|${zip.lastModified()}"
            val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            val destDir = File(context.filesDir, EXTRACT_DIR)

            val savedStamp = prefs.getString(KEY_STAMP, null)
            val savedRel = prefs.getString(KEY_SO_REL, null)
            if (stamp == savedStamp && savedRel != null) {
                val cachedSo = File(destDir, savedRel)
                if (cachedSo.isFile) {
                    setDriverEnv(cachedSo)
                    Log.i(TAG, "reusing cached ${zip.name} -> ${cachedSo.absolutePath}")
                    return
                }
            }

            // Перераспаковка нового или изменённого архива
            destDir.deleteRecursively()
            destDir.mkdirs()
            val destCanonical = destDir.canonicalPath + File.separator

            zip.inputStream().use { input ->
                ZipInputStream(input).use { zis ->
                    while (true) {
                        val entry = zis.nextEntry ?: break
                        if (entry.name.startsWith("__MACOSX/")) {
                            zis.closeEntry()
                            continue
                        }
                        val outFile = File(destDir, entry.name)
                        if (!outFile.canonicalPath.startsWith(destCanonical)) {
                            throw SecurityException("Zip slip: ${entry.name}")
                        }
                        if (entry.isDirectory) {
                            outFile.mkdirs()
                        } else {
                            outFile.parentFile?.mkdirs()
                            FileOutputStream(outFile).use { out -> zis.copyTo(out) }
                        }
                        zis.closeEntry()
                    }
                }
            }

            val soFile = findLibraryFile(destDir, destCanonical)
                ?: throw IllegalStateException("в ${zip.name} нет .so")

            // Права 0555 (чтение + exec) на все .so внутри (важно для Android 14+)
            destDir.walkTopDown()
                .filter { it.isFile && it.extension.equals("so", ignoreCase = true) }
                .forEach { Os.chmod(it.absolutePath, "555".toInt(8)) }

            val relPath = soFile.canonicalPath.removePrefix(destCanonical)
            prefs.edit()
                .putString(KEY_STAMP, stamp)
                .putString(KEY_SO_REL, relPath)
                .apply()

            setDriverEnv(soFile)
            Log.i(TAG, "extracted ${zip.name} -> ${soFile.absolutePath}")
        } catch (t: Throwable) {
            Log.w(TAG, "auto-load failed, falling back to system Vulkan", t)
            clearCustom(context)
        }
    }

    private fun findLibraryFile(destDir: File, destCanonical: String): File? {
        // 1) Если есть meta.json — берём libraryName (даже если архив с подпапкой)
        val metaFile = destDir.walkTopDown().firstOrNull {
            it.isFile && it.name.equals("meta.json", ignoreCase = true)
        }
        if (metaFile != null) {
            runCatching {
                val libName = JSONObject(metaFile.readText()).optString("libraryName").trim()
                if (libName.isNotEmpty()) {
                    val candidate = File(metaFile.parentFile, libName)
                    if (candidate.canonicalPath.startsWith(destCanonical) && candidate.isFile) {
                        return candidate
                    }
                }
            }
        }
        // 2) Иначе просто первый попавшийся *.so
        return destDir.walkTopDown().firstOrNull {
            it.isFile && it.extension.equals("so", ignoreCase = true)
        }
    }

    private fun setDriverEnv(soFile: File) {
        Os.setenv("XR_VK_DRIVER_DIR", soFile.parentFile!!.absolutePath + "/", true)
        Os.setenv("XR_VK_DRIVER_SO", soFile.name, true)
    }

    private fun clearCustom(context: Context) {
        Os.unsetenv("XR_VK_DRIVER_DIR")
        Os.unsetenv("XR_VK_DRIVER_SO")
        File(context.filesDir, EXTRACT_DIR).deleteRecursively()
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().clear().apply()
    }
}
