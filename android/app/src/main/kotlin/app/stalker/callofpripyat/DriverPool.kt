package app.stalker.callofpripyat

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.InputStream
import java.security.MessageDigest
import java.util.Locale
import java.util.zip.ZipEntry
import java.util.zip.ZipFile

/**
 * Общий пул Vulkan-драйверов (Turnip / adrenotools) в `/storage/emulated/0/STALKER/drivers/`.
 *
 * Активный драйвер хранится в настройках (`driver_active`), а не выбирается «самым свежим» zip:
 *  - `system`          -- системный Vulkan;
 *  - `pool:<имя>`      -- файл из общего пула;
 *  - `legacy:<путь>`   -- старый zip из `STALKER/<игра>/gamedata/drivers/` (и прежнего места
 *                         `STALKER <игра>/gamedata/drivers/`; подхватывается автоматически, только
 *                         если активный драйвер ещё ни разу не выбирали).
 * Пул один на все игры. Импорт из SAF проверяет содержимое, архитектуру `.so` (arm64 ELF),
 * защищён от zip-slip, дедуплицирует по SHA-256, пишет через `.part` + атомарное переименование
 * и не затирает чужой файл с тем же именем. Удалённый crash-guard'ом плохой архив попадает в
 * чёрный список по SHA-256; ручной выбор того же архива снимает его из чёрного списка.
 */
object DriverPool {
    private const val TAG = "DriverPool"
    const val PREFS = "vk_driver_auto"
    const val KEY_ACTIVE = "driver_active"
    private const val KEY_ACTIVE_SHA = "driver_active_sha"
    private const val KEY_ACTIVE_STAMP = "driver_active_stamp"
    const val KEY_BLACKLIST = "driver_blacklist"
    const val KEY_STAMP = "zip_stamp"
    const val KEY_SO_REL = "so_rel"
    const val ACTIVE_SYSTEM = "system"
    private const val PREFIX_POOL = "pool:"
    private const val PREFIX_LEGACY = "legacy:"
    private const val MAX_ZIP_BYTES = 256L shl 20
    private const val MAX_UNPACKED_BYTES = 512L shl 20
    private const val MAX_ENTRIES = 4096

    class Active(val file: File, val sha256: String) {
        val name: String get() = file.name
    }

    class ImportResult(
        val ok: Boolean,
        val code: String = "",
        val detail: String = "",
        val active: Active? = null,
    )

    private fun prefs(context: Context) =
        context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun blacklist(context: Context): Set<String> =
        HashSet(prefs(context).getStringSet(KEY_BLACKLIST, emptySet()) ?: emptySet())

    fun addBlacklist(context: Context, sha: String) {
        if (sha.isBlank()) return
        val set = HashSet(blacklist(context))
        set.add(sha.lowercase(Locale.ROOT))
        prefs(context).edit().putStringSet(KEY_BLACKLIST, set).apply()
    }

    fun removeBlacklist(context: Context, sha: String) {
        if (sha.isBlank()) return
        val set = HashSet(blacklist(context))
        if (set.remove(sha.lowercase(Locale.ROOT))) {
            prefs(context).edit().putStringSet(KEY_BLACKLIST, set).apply()
        }
    }

    fun poolDir(): File = Game.driverPool().apply { mkdirs() }

    fun legacyDirs(): List<File> = Game.entries.flatMap {
        listOf(
            File(it.publicRoot, "gamedata/drivers"),
            File(it.legacyPublicRoot, "gamedata/drivers"),
        )
    }.distinct()

    private fun zipsIn(dir: File): List<File> {
        if (!dir.isDirectory) return emptyList()
        return GameFiles.listSafe(dir.absolutePath)
            .filter { !it.dir && it.name.endsWith(".zip", ignoreCase = true) }
            .map { File(it.key) }
    }

    fun poolZips(): List<File> = zipsIn(poolDir())

    private fun stampOf(f: File): String = "${f.name}|${f.length()}|${f.lastModified()}"

    fun hashFile(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        FileInputStream(file).use { input ->
            val buf = ByteArray(1 shl 20)
            while (true) {
                val n = input.read(buf)
                if (n < 0) break
                digest.update(buf, 0, n)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }

    private fun isBlacklisted(context: Context, file: File): Boolean {
        val set = blacklist(context)
        if (set.isEmpty()) return false
        return runCatching { hashFile(file) in set }.getOrDefault(true)
    }

    /** Активный драйвер; при первом запуске подхватывает старый zip из gamedata/drivers. */
    fun resolveActive(context: Context): Active? {
        val p = prefs(context)
        val raw = p.getString(KEY_ACTIVE, null)
        if (raw == ACTIVE_SYSTEM) return null
        if (raw == null) {
            val candidates = (poolZips() + legacyDirs().flatMap { zipsIn(it) })
                .sortedByDescending { it.lastModified() }
            for (f in candidates) {
                val sha = runCatching { hashFile(f) }.getOrNull() ?: continue
                if (sha in blacklist(context)) continue
                setActive(context, f, sha)
                Log.i(TAG, "legacy/fallback active driver: ${f.absolutePath}")
                return Active(f, sha)
            }
            return null
        }
        val file = when {
            raw.startsWith(PREFIX_POOL) -> File(poolDir(), raw.removePrefix(PREFIX_POOL))
            raw.startsWith(PREFIX_LEGACY) -> File(raw.removePrefix(PREFIX_LEGACY))
            else -> File(raw)
        }
        if (!file.isFile) return null
        val stamp = stampOf(file)
        var sha = p.getString(KEY_ACTIVE_SHA, null)
        if (sha == null || p.getString(KEY_ACTIVE_STAMP, null) != stamp) {
            sha = runCatching { hashFile(file) }.getOrNull() ?: return null
            p.edit().putString(KEY_ACTIVE_SHA, sha).putString(KEY_ACTIVE_STAMP, stamp).apply()
        }
        if (sha in blacklist(context)) return null
        return Active(file, sha)
    }

    private fun activeValue(file: File): String {
        val pool = runCatching { poolDir().canonicalPath }.getOrNull()
        val parent = runCatching { file.parentFile?.canonicalPath }.getOrNull()
        return if (parent != null && parent == pool) PREFIX_POOL + file.name
        else PREFIX_LEGACY + file.absolutePath
    }

    private fun setActive(context: Context, file: File, sha: String) {
        prefs(context).edit()
            .putString(KEY_ACTIVE, activeValue(file))
            .putString(KEY_ACTIVE_SHA, sha.lowercase(Locale.ROOT))
            .putString(KEY_ACTIVE_STAMP, stampOf(file))
            .apply()
    }

    /** Статус для лаунчера: имя активного архива или null (системный Vulkan). */
    fun activeName(context: Context): String? = resolveActive(context)?.name

    /** Почистить только распакованный кэш драйвера, не трогая выбор и чёрный список. */
    fun clearExtractionCache(context: Context) {
        File(context.filesDir, "vk_driver").deleteRecursively()
        prefs(context).edit().remove(KEY_STAMP).remove(KEY_SO_REL).apply()
    }

    /** «Сбросить»: вернуть системный Vulkan, кэш и метки распаковки очистить; zip в пуле оставить. */
    fun resetToSystem(context: Context) {
        prefs(context).edit()
            .putString(KEY_ACTIVE, ACTIVE_SYSTEM)
            .remove(KEY_ACTIVE_SHA)
            .remove(KEY_ACTIVE_STAMP)
            .remove(KEY_STAMP)
            .remove(KEY_SO_REL)
            .apply()
        File(context.filesDir, "vk_driver").deleteRecursively()
    }

    /** Crash-guard: удалить именно плохой архив (если он в пуле), вернуть систему и внести SHA в чёрный список. */
    fun discardBad(context: Context, active: Active): Boolean {
        val sha = active.sha256.lowercase(Locale.ROOT)
        var deleted = false
        val pool = runCatching { poolDir().canonicalFile }.getOrNull()
        val file = runCatching { active.file.canonicalFile }.getOrNull()
        val allowed = HashSet<String>()
        // Удаляем только из своего пула; архив из старой папки (fallback) не трогаем --
        // его SHA-256 попадёт в чёрный список, и автозагрузчик больше его не подхватит.
        pool?.let { allowed.add(it.absolutePath) }
        val inAllowed = file != null && file.parentFile != null && file.parentFile!!.absolutePath in allowed
        if (inAllowed && file!!.isFile && runCatching { hashFile(file) }.getOrNull() == sha) {
            deleted = file.delete()
        }
        prefs(context).edit()
            .putString(KEY_ACTIVE, ACTIVE_SYSTEM)
            .remove(KEY_ACTIVE_SHA)
            .remove(KEY_ACTIVE_STAMP)
            .remove(KEY_STAMP)
            .remove(KEY_SO_REL)
            .apply()
        File(context.filesDir, "vk_driver").deleteRecursively()
        addBlacklist(context, sha)
        return deleted
    }

    private fun cleanName(raw: String?): String {
        var n = (raw ?: "driver.zip").substringAfterLast('/').substringAfterLast('\\')
        n = n.replace(Regex("""[\\/:*?"<>|\x00-\x1f]"""), "_").trim().trim('.')
        if (n.isEmpty()) n = "driver.zip"
        n = n.take(120)
        if (!n.lowercase(Locale.ROOT).endsWith(".zip")) n += ".zip"
        return n
    }

    private fun uniqueTarget(pool: File, name: String): File {
        val first = File(pool, name)
        if (!first.exists()) return first
        val base = name.removeSuffix(".zip")
        var n = 2
        while (true) {
            val f = File(pool, "$base ($n).zip")
            if (!f.exists()) return f
            n++
        }
    }

    internal fun isElfArm64(bytes: ByteArray): Boolean {
        if (bytes.size < 20) return false
        if (bytes[0].toInt() and 0xff != 0x7f || bytes[1].toInt() != 'E'.code ||
            bytes[2].toInt() != 'L'.code || bytes[3].toInt() != 'F'.code) return false
        if (bytes[4].toInt() and 0xff != 2) return false // ELFCLASS64
        if (bytes[5].toInt() and 0xff != 1) return false // little-endian
        val machine = (bytes[18].toInt() and 0xff) or ((bytes[19].toInt() and 0xff) shl 8)
        return machine == 183 // EM_AARCH64
    }

    internal fun isArm64ElfFile(file: File): Boolean {
        return try {
            val head = ByteArray(20)
            FileInputStream(file).use { inp ->
                var got = 0
                while (got < head.size) {
                    val n = inp.read(head, got, head.size - got)
                    if (n < 0) break
                    got += n
                }
                got >= head.size && isElfArm64(head)
            }
        } catch (_: Exception) {
            false
        }
    }

    /** Проверка zip: целостность, защита от zip-slip, разумные размеры, наличие arm64 .so. */
    private fun validateZip(file: File): Pair<String?, String> {
        return try {
            ZipFile(file).use { zip ->
                var count = 0
                var total = 0L
                var soCount = 0
                var arm64 = 0
                val soNames = HashMap<String, Boolean>()
                var metaName: String? = null
                val entries = zip.entries()
                while (entries.hasMoreElements()) {
                    val e: ZipEntry = entries.nextElement()
                    if (++count > MAX_ENTRIES) return Pair("bad_zip", "too many entries")
                    val name = e.name.replace('\\', '/')
                    if (name.isEmpty()) return Pair("zip_slip", "empty name")
                    if (name.startsWith("/") || Regex("^[A-Za-z]:").containsMatchIn(name) ||
                        name.split('/').any { it == ".." }) {
                        return Pair("zip_slip", name)
                    }
                    if (e.isDirectory) continue
                    if (e.size > 0) total += e.size
                    if (total > MAX_UNPACKED_BYTES) return Pair("too_big", "unpacked > limit")
                    val lower = name.lowercase(Locale.ROOT)
                    if (lower == "meta.json" || lower.endsWith("/meta.json")) {
                        if (metaName == null) metaName = name
                    }
                    if (lower.endsWith(".so")) {
                        soCount++
                        val head = ByteArray(20)
                        var got = 0
                        zip.getInputStream(e).use { inp ->
                            while (got < head.size) {
                                val n = inp.read(head, got, head.size - got)
                                if (n < 0) break
                                got += n
                            }
                        }
                        val ok = got >= 20 && isElfArm64(head)
                        soNames[name.removePrefix("./")] = ok
                        if (ok) arm64++
                    }
                }
                if (soCount == 0) return Pair("no_arm64", "no .so")
                if (arm64 == 0) return Pair("no_arm64", "no arm64 .so")
                // meta.json читаем, чтобы убедиться, что он не битый; предпочтение ему отдаётся при распаковке.
                if (metaName != null) {
                    runCatching {
                        val e = zip.getEntry(metaName!!)
                        if (e != null && e.size in 0..(64L shl 10)) {
                            zip.getInputStream(e).use { inp ->
                                val txt = inp.readBytes().toString(Charsets.UTF_8)
                                JSONObject(txt).optString("libraryName")
                            }
                        }
                    }
                }
                Pair(null, "")
            }
        } catch (t: Throwable) {
            Pair("bad_zip", t.javaClass.simpleName + ": " + (t.message ?: ""))
        }
    }

    /**
     * Импорт драйвера из SAF в общий пул (вызывать в фоновом потоке).
     * Файл копируется в `<пул>/<имя>.zip.part`, проверяется, затем атомарно переименовывается.
     */
    fun importFromUri(context: Context, uri: Uri): ImportResult {
        var part: File? = null
        try {
            val pool = poolDir()
            var display: String? = null
            runCatching {
                context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                    if (c.moveToFirst()) {
                        val idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                        if (idx >= 0) display = c.getString(idx)
                    }
                }
            }
            val name = cleanName(display)
            val tmp = File(pool, "$name.part")
            part = tmp
            tmp.delete()
            val input = context.contentResolver.openInputStream(uri)
                ?: return ImportResult(false, "open", "cannot open stream")
            val digest = MessageDigest.getInstance("SHA-256")
            var bytes = 0L
            input.use { inp ->
                FileOutputStream(tmp).use { out ->
                    val buf = ByteArray(1 shl 20)
                    while (true) {
                        val n = inp.read(buf)
                        if (n < 0) break
                        bytes += n
                        if (bytes > MAX_ZIP_BYTES) return ImportResult(false, "too_big", "zip > 256 MB")
                        digest.update(buf, 0, n)
                        out.write(buf, 0, n)
                    }
                }
            }
            if (bytes == 0L) return ImportResult(false, "bad_zip", "empty file")
            val sha = digest.digest().joinToString("") { "%02x".format(it) }
            val (err, detail) = validateZip(tmp)
            if (err != null) return ImportResult(false, err, detail)

            // Ручной выбор того же архива -- осознанное «попробовать ещё раз».
            removeBlacklist(context, sha)

            // Дедупликация по SHA-256 среди файлов пула.
            for (existing in poolZips()) {
                if (existing.length() != bytes) continue
                if (runCatching { hashFile(existing) }.getOrNull() == sha) {
                    tmp.delete()
                    part = null
                    setActive(context, existing, sha)
                    clearExtractionCache(context)
                    return ImportResult(true, "existing", active = Active(existing, sha))
                }
            }
            val target = uniqueTarget(pool, name)
            if (!tmp.renameTo(target)) {
                return ImportResult(false, "io", "cannot rename")
            }
            part = null
            setActive(context, target, sha)
            clearExtractionCache(context)
            return ImportResult(true, "added", active = Active(target, sha))
        } catch (t: Throwable) {
            Log.w(TAG, "import failed", t)
            return ImportResult(false, "io", t.message ?: t.javaClass.simpleName)
        } finally {
            runCatching { part?.delete() }
        }
    }
}
