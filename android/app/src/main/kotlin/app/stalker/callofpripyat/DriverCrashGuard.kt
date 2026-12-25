package app.stalker.callofpripyat

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.os.Build
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.io.RandomAccessFile
import java.util.Locale

/**
 * Сторож битого Vulkan-драйвера.
 *
 * Перед запуском игры лаунчер пишет marker `files/session.json` (игра, корень, активный драйвер и
 * его SHA-256, время старта, процесс, версия). После возврата в лаунчер (или при следующем старте)
 * маркер разбирается: смотрим последнюю сессию `xr_events.log`, `prev_exit_trace.bin`,
 * `android_diag.txt` и `ApplicationExitInfo` процесса этой игры.
 *
 * Драйвер виноват только если сессия шла с кастомным драйвером и есть одновременно признак падения
 * и явный признак Vulkan/рендера (libvulkan/vk_adreno/драйверный .so/Vulkan: FATAL/VK_ERROR/Device
 * lost). Скриптовые/Lua-ошибки, «Cannot open file», Expression, нехватка памяти, ANR и обычный
 * выход без признаков рендера драйвер не винят.
 *
 * При подтверждённой вине: плохой zip удаляется из общего пула, чистятся `filesDir/vk_driver`
 * и метки распаковки, SHA-256 добавляется в чёрный список, выбирается системный Vulkan. Архив из
 * старой папки `gamedata/drivers` не удаляется -- он просто больше не выбирается из-за чёрного
 * списка. Ручной импорт того же архива снимает SHA из чёрного списка ([DriverPool]).
 */
object DriverCrashGuard {
    private const val TAG = "DriverCrashGuard"
    const val SESSION = "session.json"

    class Result(val game: Game, val driverName: String, val deleted: Boolean)

    private data class Exit(
        val timestamp: Long,
        val reason: Int,
        val status: Int,
        val trace: ByteArray?,
    )

    fun sessionFile(context: Context): File = File(Game.appRootOf(context), SESSION)

    private fun versionName(context: Context): String =
        runCatching { context.packageManager.getPackageInfo(context.packageName, 0).versionName }.getOrNull() ?: ""

    /** Пишет маркер игровой сессии перед запуском активити игры. */
    fun beginSession(context: Context, game: Game) {
        try {
            val active = runCatching { DriverPool.resolveActive(context) }.getOrNull()
            val json = JSONObject()
                .put("game", game.id)
                .put("root", game.root(context).absolutePath)
                .put("driverFile", active?.name ?: "")
                .put("driverSha256", active?.sha256 ?: "")
                .put("driverPath", active?.file?.absolutePath ?: "")
                .put("startedAt", System.currentTimeMillis())
                .put("process", game.process)
                .put("version", versionName(context))
            val file = sessionFile(context)
            file.parentFile?.mkdirs()
            val tmp = File(file.parentFile, "$SESSION.tmp")
            tmp.writeText(json.toString())
            file.delete()
            if (!tmp.renameTo(file)) {
                tmp.copyTo(file, overwrite = true)
                tmp.delete()
            }
        } catch (t: Throwable) {
            Log.w(TAG, "cannot write session marker", t)
        }
    }

    /** Убирает маркер (например, при отмене запуска). */
    fun clearSession(context: Context) {
        runCatching { sessionFile(context).delete() }
    }

    /**
     * Разбор оставшегося маркера. Возвращает Result, если виноват драйвер (и уже приняты меры),
     * иначе null (маркер в любом случае удаляется).
     */
    fun check(context: Context): Result? {
        synchronized(this) {
            val file = sessionFile(context)
            if (!file.isFile) return null
            try {
                val json = JSONObject(file.readText())
                val game = Game.byId(json.optString("game")) ?: return null
                val root = game.root(context)
                val startedAt = json.optLong("startedAt", 0L)
                val driverSha = json.optString("driverSha256", "").lowercase(Locale.ROOT)
                val driverName = json.optString("driverFile", "").ifBlank { "Vulkan driver" }
                val driverPath = json.optString("driverPath", "")
                if (driverSha.isBlank() || startedAt <= 0L) return null
                if (driverSha in DriverPool.blacklist(context)) return null

                val exit = latestExit(context, game, startedAt)
                val nativeCrash = exit?.let {
                    it.reason == ApplicationExitInfo.REASON_CRASH_NATIVE ||
                        it.reason == ApplicationExitInfo.REASON_CRASH ||
                        it.reason == ApplicationExitInfo.REASON_SIGNALED
                } ?: false
                val anr = exit?.reason == ApplicationExitInfo.REASON_ANR
                val cleanExit = exit != null && (exit.reason == ApplicationExitInfo.REASON_USER_REQUESTED ||
                    exit.reason == ApplicationExitInfo.REASON_USER_STOPPED ||
                    exit.reason == ApplicationExitInfo.REASON_EXIT_SELF ||
                    exit.reason == ApplicationExitInfo.REASON_LOW_MEMORY)

                val events = readEventLog(File(root, "xr_events.log"), startedAt)
                val logCrashed = events.hasCrash
                val crashEvent = nativeCrash || logCrashed ||
                    (!cleanExit && events.crashBlockVulkanEvidence)

                var vulkanEvidence = events.vulkanError

                // Tombstone из ApplicationExitInfo текущей упавшей сессии.
                if (exit != null && exit.trace != null && (nativeCrash || anr)) {
                    if (nativeCrash && traceHasVulkan(exit.trace)) vulkanEvidence = true
                }
                // Файлы, оставленные reportPreviousExit/движком в корне игры.
                if (nativeCrash || (exit == null && logCrashed)) {
                    val traceFile = File(root, "prev_exit_trace.bin")
                    if (traceFile.isFile && traceFile.lastModified() >= startedAt - 5000 &&
                        traceHasVulkan(traceFile.readBytes())) {
                        vulkanEvidence = true
                    }
                    val diagFile = File(root, "android_diag.txt")
                    if (diagFile.isFile && diagFile.lastModified() >= startedAt - 5000 &&
                        textHasVulkanError(readTail(diagFile, 1L shl 20))) {
                        vulkanEvidence = true
                    }
                }

                if (!crashEvent || !vulkanEvidence) return null

                val activeFile = when {
                    driverPath.isNotBlank() -> File(driverPath)
                    else -> DriverPool.poolZips().firstOrNull { it.name == driverName }
                }
                val deleted = if (activeFile != null) {
                    DriverPool.discardBad(context, DriverPool.Active(activeFile, driverSha))
                } else {
                    DriverPool.discardBad(context, DriverPool.Active(File(driverName), driverSha))
                }
                Log.w(TAG, "driver $driverName ($driverSha) blamed and disabled, deleted=$deleted")
                return Result(game, driverName, deleted)
            } catch (t: Throwable) {
                Log.w(TAG, "session check failed: $t")
                return null
            } finally {
                runCatching { file.delete() }
            }
        }
    }

    private fun latestExit(context: Context, game: Game, startedAt: Long): Exit? {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return null
        return try {
            val am = context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            val process = game.processName(context)
            am.getHistoricalProcessExitReasons(context.packageName, 0, 10)
                .filter { it.processName == process && it.timestamp >= startedAt - 3000 }
                .maxByOrNull { it.timestamp }
                ?.let { e ->
                    val bytes = if (e.reason == ApplicationExitInfo.REASON_CRASH_NATIVE ||
                        e.reason == ApplicationExitInfo.REASON_CRASH ||
                        e.reason == ApplicationExitInfo.REASON_ANR) {
                        runCatching { e.traceInputStream?.use { it.readBytes() } }.getOrNull()
                    } else null
                    Exit(e.timestamp, e.reason, e.status, bytes)
                }
        } catch (_: Throwable) {
            null
        }
    }

    private class EventInfo(val hasCrash: Boolean, val vulkanError: Boolean, val crashBlockVulkanEvidence: Boolean)

    private fun readEventLog(file: File, startedAt: Long): EventInfo {
        if (!file.isFile) return EventInfo(false, false, false)
        if (file.lastModified() < startedAt - 10_000) return EventInfo(false, false, false)
        val lines = readTail(file, 3L shl 20).split('\n')
        var session = lines.indexOfLast { it.trimStart().startsWith("===== XR_SESSION") }
        if (session < 0) session = 0
        val cur = lines.subList(session, lines.size)
        var crashIdx = cur.indexOfLast { it.contains("ВЫЛЕТ") }
        if (crashIdx < 0) crashIdx = cur.indexOfLast { it.contains("FATAL ERROR", ignoreCase = true) }
        val hasCrash = crashIdx >= 0
        var vulkanError = false
        for (line in cur) {
            if (lineVulkanError(line)) {
                vulkanError = true
                break
            }
        }
        val block = if (crashIdx >= 0) cur.subList(crashIdx, cur.size) else emptyList()
        val blockLocal = block.any { lineVulkanCrashEvidence(it) }
        if (blockLocal) vulkanError = true
        return EventInfo(hasCrash, vulkanError, blockLocal)
    }

    /**
     * Явный признак падения в Vulkan/драйвере в строке стека/журнала. Простое упоминание
     * `libvulkan.so` (он есть в списке загруженных библиотек любого tombstone) или слова
     * «Vulkan» в обычной строке движка доказательством не считается.
     */
    private fun lineVulkanCrashEvidence(line: String): Boolean {
        if (lineVulkanError(line)) return true
        val l = line.lowercase(Locale.ROOT)
        if (listOf("files/vk_driver/", "vulkan.adreno", "vk_adreno", "adrenotools", "turnip", "freedreno")
                .any { l.contains(it) }) return true
        val frame = l.contains(" pc ") || l.trimStart().startsWith("pc ") ||
            l.trimStart().startsWith("#") || l.trimStart().startsWith("@")
        if (frame && (l.contains("vulkan") || l.contains("vk::") || Regex("\\bvk[a-z]").containsMatchIn(l)))
            return true
        return false
    }

    private fun lineVulkanError(line: String): Boolean {
        val l = line.lowercase(Locale.ROOT)
        if (l.contains("vulkan: fatal") || l.contains("vk_error") || l.contains("device lost") ||
            l.contains("device_lost") || l.contains("vulkan error")) return true
        if (listOf("vkcreateinstance", "vkcreatedevice", "vkcreateswapchain", "vkqueuesubmit", "vkwaitforfences")
                .any { l.contains(it) }) return true
        val driver = listOf("adrenotools", "vk_adreno", "turnip", "freedreno", "libvulkan")
        val err = listOf("fatal", "error", "fail", "exception", "crash", "вылет", "не удалось", "lost", "abort")
        return driver.any { l.contains(it) } && err.any { l.contains(it) }
    }

    private fun textHasVulkanError(text: String): Boolean =
        text.lineSequence().any { lineVulkanCrashEvidence(it) }

    private fun traceHasVulkan(bytes: ByteArray): Boolean {
        val text = printableStrings(bytes).joinToString("\n").lowercase(Locale.ROOT)
        if (text.isEmpty()) return false
        // В tombstone перечислены ВСЕ загруженные библиотеки, включая системный libvulkan.so,
        // поэтому одного его имени недостаточно. Ищем либо распакованный кастомный драйвер,
        // либо функции Vulkan API / символы рендера в стеке, либо текст ошибки Vulkan.
        val explicit = listOf("files/vk_driver/", "vulkan.adreno", "vk_adreno", "adrenotools",
            "turnip", "freedreno", "vulkan: fatal", "vk_error", "device lost", "device_lost",
            "vulkan error", "vkcreate", "vkdestroy", "vkqueue", "vkalloc", "vkbind",
            "vkmap", "vkwait", "vkbegin", "vkend", "vkcmd", "vksubmit", "vkpresent",
            "vk::", "anv_")
        return explicit.any { text.contains(it) }
    }

    private fun printableStrings(bytes: ByteArray): List<String> {
        val out = ArrayList<String>()
        val sb = StringBuilder()
        for (b in bytes) {
            val c = b.toInt() and 0xff
            if (c in 0x20..0x7e) {
                sb.append(c.toChar())
            } else {
                if (sb.length >= 6) out.add(sb.toString())
                sb.setLength(0)
            }
        }
        if (sb.length >= 6) out.add(sb.toString())
        return out
    }

    private fun readTail(file: File, maxBytes: Long): String {
        return try {
            RandomAccessFile(file, "r").use { f ->
                val size = f.length()
                val start = maxOf(0L, size - maxBytes)
                f.seek(start)
                val bytes = ByteArray((size - start).toInt())
                f.readFully(bytes)
                String(bytes, Charsets.UTF_8)
            }
        } catch (_: Throwable) {
            ""
        }
    }
}
