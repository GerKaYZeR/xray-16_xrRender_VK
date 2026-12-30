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
 * маркер разбирается: `ApplicationExitInfo` процесса этой игры и последняя сессия `xr_events.log`.
 *
 * Драйвер виноват, только если сессия шла с кастомным драйвером и его `.so` есть в стеке упавшего
 * потока либо движок сам записал потерю устройства (`Vulkan: FATAL`). Не улики ([DriverCrashEvidence]):
 * SIGKILL (так игра завершает себя сама при обычном выходе), пересказ прошлого вылета в начале нового
 * журнала, список загруженных библиотек в tombstone, падение внутри системного Vulkan.
 *
 * При подтверждённой вине драйвер отключается: чистится распаковка в `filesDir/vk_driver`, SHA-256
 * попадает в чёрный список, выбирается системный Vulkan. Сам архив не удаляется никогда -- его можно
 * снова выбрать в окне драйвера, это снимает SHA с чёрного списка ([DriverPool]).
 */
object DriverCrashGuard {
    private const val TAG = "DriverCrashGuard"
    const val SESSION = "session.json"

    class Result(val game: Game, val driverName: String)

    private class Exit(val reason: Int, val trace: ByteArray?)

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
                if (driverSha.isBlank() || startedAt <= 0L) return null
                if (driverSha in DriverPool.blacklist(context)) return null

                val exit = latestExit(context, game, startedAt)
                val log = DriverCrashEvidence.readLog(readTail(File(root, "xr_events.log"), 5L shl 20), startedAt)
                val trace = exit?.trace?.takeIf { exit.reason == ApplicationExitInfo.REASON_CRASH_NATIVE }
                // Стек из tombstone точнее журнала; журнал -- когда tombstone нет (до Android 12).
                val crashInDriver = trace?.let { DriverCrashEvidence.tombstoneBlamesDriver(it) } ?: log.crashInDriver
                if (!crashInDriver && !log.deviceLost) return null

                DriverPool.disableBad(context, driverSha)
                Log.w(TAG, "driver $driverName ($driverSha) blamed and disabled")
                return Result(game, driverName)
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
                    val bytes = if (e.reason == ApplicationExitInfo.REASON_CRASH_NATIVE) {
                        runCatching { e.traceInputStream?.use { it.readBytes() } }.getOrNull()
                    } else null
                    Exit(e.reason, bytes)
                }
        } catch (_: Throwable) {
            null
        }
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
