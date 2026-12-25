package app.stalker.callofpripyat

import android.app.Activity
import android.content.ContentProvider
import android.content.ContentValues
import android.content.Intent
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import android.util.Log
import java.io.File
import java.io.FileInputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/**
 * «Отправить логи» (вкладка «Игра», 24.10): журналы игры -- последний openxray_*.log, launcher.log и
 * xr_events.log из папки `/storage/emulated/0/STALKER/<игра>/logs` -- одним zip-архивом в Telegram разработчика (t.me/nxvvision).
 *
 * Прямо в чат отправить нельзя: Telegram принимает файлы только через «Поделиться», чат игрок выбирает сам. Если
 * Telegram установлен, окно «Поделиться» открывается сразу в нём; иначе -- системный выбор приложения.
 */
object LogShare {
    private const val TAG = "LogShare"
    private val TELEGRAMS = listOf("org.telegram.messenger", "org.telegram.messenger.web", "com.radolyn.ayugram",
        "com.exteragram.messenger", "org.thunderdog.challegram", "org.telegram.plus", "uz.unnarsx.cherrygram",
        "org.forkgram.messenger", "nekox.messenger", "tw.nekomimi.nekogram", "org.telegram.messenger.beta")

    /** «Отправить логи»: форма отчёта (ReportActivity) -- описание, фото и видео, журналы игры уходят на сайт. */
    fun send(activity: Activity, game: Game = Game.COP) {
        activity.runOnUiThread {
            try {
                activity.startActivity(Intent(activity, ReportActivity::class.java)
                    .putExtra(ReportActivity.EXTRA_GAME, game.id))
            } catch (e: Exception) {
                Log.w(TAG, "report form failed: $e")
                Thread { shareTelegram(activity, game) }.start()
            }
        }
    }

    /**
     * Как закончились последние запуски -- со слов самой системы (Android 11+, ApplicationExitInfo), на момент отправки
     * отчёта: если игру убили без записи о вылете (нехватка памяти, kill -9, «не отвечает»), журнал просто обрывается, и
     * причину знает только система (18.11). Кладётся в архив отдельным файлом, не дожидаясь следующего запуска игры.
     */
    private fun exitSummary(activity: Activity, lastLog: File?, game: Game): String {
        val sb = StringBuilder()
        val fmt = SimpleDateFormat("dd.MM.yyyy HH:mm:ss", Locale.ROOT)
        if (lastLog != null)
            sb.append("Последняя запись журнала ${lastLog.name}: ").append(fmt.format(Date(lastLog.lastModified()))).append('\n')
        sb.append("Сформировано: ").append(fmt.format(Date())).append('\n')
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.R) {
            sb.append("ApplicationExitInfo недоступен (Android ниже 11)\n")
            return sb.toString()
        }
        try {
            val am = activity.getSystemService(Activity.ACTIVITY_SERVICE) as android.app.ActivityManager
            val process = game.processName(activity)
            val exits = am.getHistoricalProcessExitReasons(activity.packageName, 0, 24)
                .filter { it.processName == process }
            if (exits.isEmpty()) sb.append("Система не хранит записей о завершении процесса игры\n")
            for (e in exits.take(8)) {
                val reason = when (e.reason) {
                    android.app.ApplicationExitInfo.REASON_LOW_MEMORY -> "нехватка памяти (система закрыла игру)"
                    android.app.ApplicationExitInfo.REASON_CRASH_NATIVE -> "падение в нативном коде"
                    android.app.ApplicationExitInfo.REASON_CRASH -> "падение (Java)"
                    android.app.ApplicationExitInfo.REASON_ANR -> "игра не отвечала (ANR)"
                    android.app.ApplicationExitInfo.REASON_SIGNALED -> "убита сигналом ${e.status}"
                    android.app.ApplicationExitInfo.REASON_EXIT_SELF -> "вышла сама (код ${e.status})"
                    android.app.ApplicationExitInfo.REASON_USER_REQUESTED -> "закрыта пользователем"
                    android.app.ApplicationExitInfo.REASON_USER_STOPPED -> "остановлена пользователем"
                    android.app.ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE -> "слишком много ресурсов"
                    android.app.ApplicationExitInfo.REASON_FREEZER -> "заморожена системой"
                    android.app.ApplicationExitInfo.REASON_DEPENDENCY_DIED -> "умер зависимый процесс"
                    android.app.ApplicationExitInfo.REASON_OTHER -> "другое"
                    android.app.ApplicationExitInfo.REASON_PERMISSION_CHANGE -> "изменены разрешения"
                    android.app.ApplicationExitInfo.REASON_INITIALIZATION_FAILURE -> "ошибка запуска"
                    else -> "причина ${e.reason}"
                }
                sb.append(fmt.format(Date(e.timestamp))).append(" -- ").append(reason)
                    .append("; pss ").append(e.pss shr 10).append(" МБ, rss ").append(e.rss shr 10)
                    .append(" МБ, важность ").append(e.importance)
                    .append("; описание: ").append(e.description ?: "-").append('\n')
                if (e.reason == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE ||
                    e.reason == android.app.ApplicationExitInfo.REASON_ANR) {
                    try {
                        val bytes = e.traceInputStream?.use { it.readBytes() } ?: continue
                        val cur = StringBuilder()
                        var n = 0
                        for (b in bytes) {
                            val c = b.toInt() and 0xff
                            if (c in 0x20..0x7e) cur.append(c.toChar())
                            else {
                                if (cur.length >= 6 && n < 40 &&
                                    (cur.contains("libmain") || cur.contains("abort") || cur.contains("signal") ||
                                        cur.contains("libvulkan") || cur.contains("Abort"))) {
                                    sb.append("    ").append(cur.take(200)).append('\n'); n++
                                }
                                cur.setLength(0)
                            }
                        }
                    } catch (_: Exception) {}
                }
            }
        } catch (ex: Exception) {
            sb.append("Не удалось прочитать ApplicationExitInfo: ").append(ex).append('\n')
        }
        return sb.toString()
    }

    /** Системный журнал самой игры (своих процессов, разрешений не нужно): сообщения abort и libc, драйвер, Java. */
    private fun addLogcat(out: ZipOutputStream) {
        val p = ProcessBuilder("logcat", "-d", "-t", "4000", "-v", "threadtime").redirectErrorStream(true).start()
        try {
            out.putNextEntry(ZipEntry("logcat.txt"))
            p.inputStream.use { it.copyTo(out, 1 shl 16) }
            out.closeEntry()
        } finally {
            p.destroy()
        }
    }

    /** Полный след двух последних падений в нативном коде или зависаний от системы (tombstone -- protobuf, ANR -- текст). */
    private fun addExitTraces(activity: Activity, out: ZipOutputStream, game: Game) {
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.R) return
        val am = activity.getSystemService(Activity.ACTIVITY_SERVICE) as android.app.ActivityManager
        val process = game.processName(activity)
        var n = 0
        for (e in am.getHistoricalProcessExitReasons(activity.packageName, 0, 24).filter { it.processName == process }) {
            val native = e.reason == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE
            if (!native && e.reason != android.app.ApplicationExitInfo.REASON_ANR) continue
            val bytes = e.traceInputStream?.use { it.readBytes() } ?: continue
            if (bytes.size > 4 shl 20) continue
            val stamp = SimpleDateFormat("MMdd_HHmmss", Locale.ROOT).format(Date(e.timestamp))
            out.putNextEntry(ZipEntry(if (native) "tombstone_$stamp.pb" else "anr_$stamp.txt"))
            out.write(bytes)
            out.closeEntry()
            if (++n == 2) break
        }
    }

    /** Архив журналов игры (последний openxray_*.log, launcher.log, xr_events.log); null, если журналов нет. */
    fun buildZip(activity: Activity, game: Game = Game.COP): File? {
        val logs = File(StartupAccess.publicRoot(game), "logs")
        val all = logs.listFiles()?.filter { it.isFile } ?: emptyList()
        val picked = ArrayList<File>()
        all.filter { it.name.startsWith("openxray") && it.name.endsWith(".log") }.maxByOrNull { it.lastModified() }
            ?.let { picked.add(it) }
        all.firstOrNull { it.name == "launcher.log" }?.let { picked.add(it) }
        all.firstOrNull { it.name == "xr_events.log" }?.let { picked.add(it) }
        if (picked.isEmpty()) return null
        val stamp = SimpleDateFormat("yyyy-MM-dd_HH-mm", Locale.ROOT).format(Date())
        val dir = File(activity.cacheDir, "logs_report").apply { mkdirs() }
        dir.listFiles()?.forEach { it.delete() }
        val zip = File(dir, "logs_${game.id}_${activity.packageName.substringAfterLast('.')}_$stamp.zip")
        ZipOutputStream(zip.outputStream().buffered(1 shl 16)).use { out ->
            for (f in picked) {
                out.putNextEntry(ZipEntry(f.name))
                FileInputStream(f).use { it.copyTo(out, 1 shl 16) }
                out.closeEntry()
            }
            runCatching { addLogcat(out) }.onFailure { Log.w(TAG, "logcat failed: $it") }
            runCatching { addExitTraces(activity, out, game) }.onFailure { Log.w(TAG, "traces failed: $it") }
            try {
                out.putNextEntry(ZipEntry("exit_reasons.txt"))
                out.write(exitSummary(activity, picked.firstOrNull { it.name.startsWith("openxray") }, game).toByteArray(Charsets.UTF_8))
                out.closeEntry()
            } catch (e: Exception) {
                Log.w(TAG, "exit_reasons failed: $e")
            }
        }
        return zip
    }

    /** Прежний способ: архив журналов -- в Telegram разработчика через «Поделиться» (запасной, если сайт недоступен). */
    fun shareTelegram(activity: Activity, game: Game = Game.COP) {
        try {
            val logs = File(StartupAccess.publicRoot(game), "logs")
            val all = logs.listFiles()?.filter { it.isFile } ?: emptyList()
            val picked = ArrayList<File>()
            all.filter { it.name.startsWith("openxray") && it.name.endsWith(".log") }.maxByOrNull { it.lastModified() }
                ?.let { picked.add(it) }
            all.firstOrNull { it.name == "launcher.log" }?.let { picked.add(it) }
            all.firstOrNull { it.name == "xr_events.log" }?.let { picked.add(it) }
            if (picked.isEmpty()) {
                Log.w(TAG, "no logs in $logs")
                return
            }
            val stamp = SimpleDateFormat("yyyy-MM-dd_HH-mm", Locale.ROOT).format(Date())
            val dir = File(activity.cacheDir, "logs_share").apply { mkdirs() }
            dir.listFiles()?.forEach { it.delete() }
            val zip = File(dir, "logs_${game.id}_${activity.packageName.substringAfterLast('.')}_$stamp.zip")
            ZipOutputStream(zip.outputStream().buffered(1 shl 16)).use { out ->
                for (f in picked) {
                    out.putNextEntry(ZipEntry(f.name))
                    FileInputStream(f).use { it.copyTo(out, 1 shl 16) }
                    out.closeEntry()
                }
            }
            val uri = Uri.parse("content://${activity.packageName}.logs/${zip.name}")
            val ru = Locale.getDefault().language.let { it == "ru" || it == "uk" || it == "be" }
            val intent = Intent(Intent.ACTION_SEND).apply {
                type = "application/zip"
                putExtra(Intent.EXTRA_STREAM, uri)
                putExtra(Intent.EXTRA_TEXT, (if (ru) "Логи для @nxvvision: " else "Logs for @nxvvision: ") +
                    activity.applicationInfo.loadLabel(activity.packageManager))
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            val telegram = TELEGRAMS.firstOrNull {
                try {
                    activity.packageManager.getPackageInfo(it, 0)
                    true
                } catch (e: Exception) {
                    false
                }
            }
            activity.runOnUiThread {
                try {
                    if (telegram != null)
                        activity.startActivity(Intent(intent).setPackage(telegram))
                    else
                        activity.startActivity(Intent.createChooser(intent, "t.me/nxvvision"))
                } catch (e: Exception) {
                    Log.w(TAG, "share failed: $e")
                    activity.startActivity(Intent.createChooser(intent, "t.me/nxvvision"))
                }
            }
        } catch (e: Exception) {
            Log.w(TAG, "sendLogs failed: $e")
        }
    }
}

/** Отдаёт архив журналов из кэша приложения тому, кому его передали (только чтение, только по выданному праву). */
class LogsProvider : ContentProvider() {
    private fun file(uri: Uri): File? {
        val ctx = context ?: return null
        val name = uri.lastPathSegment ?: return null
        if (name.contains('/') || name.contains("..")) return null
        return File(File(ctx.cacheDir, "logs_share"), name).takeIf { it.isFile }
    }

    override fun onCreate() = true
    override fun getType(uri: Uri) = "application/zip"
    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor? =
        file(uri)?.let { ParcelFileDescriptor.open(it, ParcelFileDescriptor.MODE_READ_ONLY) }

    override fun query(uri: Uri, projection: Array<out String>?, selection: String?, selectionArgs: Array<out String>?,
        sortOrder: String?): Cursor? {
        val f = file(uri) ?: return null
        val c = MatrixCursor(arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE))
        c.addRow(arrayOf<Any>(f.name, f.length()))
        return c
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?) = 0
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<out String>?) = 0
}
