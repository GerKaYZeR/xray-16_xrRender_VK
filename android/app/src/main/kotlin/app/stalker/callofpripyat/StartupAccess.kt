package app.stalker.callofpripyat

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.Settings
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Доступ к файлам -- обязателен (решение пользователя 21.10). Журналы, сохранения и моды каждой игры лежат в своей
 * общей папке `/storage/emulated/0/STALKER/<игра>` (Shadow of Chernobyl, Clear Sky, Call of Pripyat), а драйверы
 * Vulkan -- в общей `/storage/emulated/0/STALKER/drivers`; оттуда игрок забирает их любым файловым менеджером.
 * Без доступа журналы писались в закрытую папку приложения, и при вылете на запуске тестер не мог прислать ничего.
 *
 * Экран запуска не идёт дальше, пока доступа нет: окно «Разрешить / Выход». Android 11+ -- страница
 * настроек «Доступ ко всем файлам» (другого способа система не даёт). До 11 -- системный запрос, а после двух
 * отказов (или «больше не спрашивать») -- настройки приложения: запрос система больше не показывает.
 */
object StartupAccess {
    private const val PREFS = "mods"
    private const val KEY_DENIED = "access_denied"
    const val REQUEST = 7302

    /** Общая папка выбранной игры в `/storage/emulated/0/STALKER/<игра>`. */
    fun publicRoot(game: Game): File = game.publicRoot

    fun granted(activity: Activity): Boolean =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) Environment.isExternalStorageManager()
        else activity.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED

    private fun ru(): Boolean = Locale.getDefault().language.let { it == "ru" || it == "uk" || it == "be" }

    /** Окно с объяснением; «Разрешить» ведёт к запросу, «Выход» закрывает лаунчер. */
    fun ask(activity: Activity) {
        val denied = activity.getSharedPreferences(PREFS, Activity.MODE_PRIVATE).getInt(KEY_DENIED, 0)
        val foldersRu = Game.entries.joinToString(", ") { "«STALKER/${it.publicFolder}»" }
        val foldersEn = Game.entries.joinToString(", ") { "\"STALKER/${it.publicFolder}\"" }
        val text = if (ru())
            "Лаунчеру нужен доступ к файлам: в общих папках $foldersRu хранятся журналы, сохранения и моды, " +
                "а в «STALKER/drivers» -- драйверы Vulkan.\n\n" +
                (if (denied > 0) "Без доступа игры не запускаются. " else "") +
                "Нажмите «Разрешить» и включите доступ для приложения."
        else
            "The launcher needs file access: logs, saves and mods are kept in the shared folders $foldersEn, " +
                "and Vulkan drivers in \"STALKER/drivers\".\n\n" +
                (if (denied > 0) "Games do not start without it. " else "") +
                "Tap \"Allow\" and turn the access on for the app."
        AlertDialog.Builder(activity)
            .setTitle(if (ru()) "Доступ к файлам" else "File access")
            .setMessage(text)
            .setCancelable(false)
            .setPositiveButton(if (ru()) "Разрешить" else "Allow") { _, _ -> request(activity) }
            .setNegativeButton(if (ru()) "Выход" else "Exit") { _, _ -> activity.finishAndRemoveTask() }
            .show()
    }

    private fun request(activity: Activity) {
        val prefs = activity.getSharedPreferences(PREFS, Activity.MODE_PRIVATE)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            // Отказ здесь не приходит ответом -- считается по возвращении (denied()).
            try {
                activity.startActivity(Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:${activity.packageName}")))
            } catch (e: Exception) {
                activity.startActivity(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
            }
            return
        }
        val denied = prefs.getInt(KEY_DENIED, 0)
        if (denied >= 2 ||
            (denied > 0 && !activity.shouldShowRequestPermissionRationale(Manifest.permission.WRITE_EXTERNAL_STORAGE))) {
            activity.startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                Uri.parse("package:${activity.packageName}")))
        } else {
            activity.requestPermissions(
                arrayOf(Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE), REQUEST)
        }
    }

    /** Игрок вернулся без доступа -- ещё один отказ. */
    fun denied(activity: Activity) {
        val prefs = activity.getSharedPreferences(PREFS, Activity.MODE_PRIVATE)
        prefs.edit().putInt(KEY_DENIED, prefs.getInt(KEY_DENIED, 0) + 1).apply()
    }

    /** Доступ выдан: сбрасываем счётчик отказов и готовим общие папки игр. */
    fun grantedNow(activity: Activity, game: Game? = null) {
        activity.getSharedPreferences(PREFS, Activity.MODE_PRIVATE).edit().putInt(KEY_DENIED, 0).apply()
        if (game != null) ensureGameFolders(game) else Game.entries.forEach { ensureGameFolders(it) }
    }

    /** Создаёт общие папки выбранной игры (gamedata для модов и logs для журналов). */
    fun ensureGameFolders(game: Game) {
        migrateLegacy(game)
        File(publicRoot(game), "gamedata").mkdirs()
        File(publicRoot(game), "logs").mkdirs()
    }

    /**
     * Переносит данные из старого места в корне памяти (`STALKER <игра>`) в `STALKER/<игра>`.
     * Раньше папки лежали рядом с `STALKER/drivers`; после переезда старые папки не должны
     * оставаться в корне. Конфликты решаем в пользу более свежего файла, а старый лог запуска
     * дописываем перед новым, чтобы не потерять историю.
     */
    private fun migrateLegacy(game: Game) {
        val old = game.legacyPublicRoot
        val dst = game.publicRoot
        if (!old.isDirectory) return
        runCatching {
            dst.parentFile?.mkdirs()
            if (!dst.exists() && old.renameTo(dst)) {
                LauncherLog.write("папка игры перенесена: ${old.name} -> STALKER/${game.publicFolder}")
                return
            }
            mergeMove(old, dst)
            if (old.listFiles()?.isEmpty() != false) old.delete()
            LauncherLog.write("папка игры перенесена: ${old.name} -> STALKER/${game.publicFolder}")
        }.onFailure {
            LauncherLog.write("не удалось перенести ${old.name}: $it")
        }
    }

    private fun mergeMove(src: File, dst: File) {
        if (src.isDirectory) {
            dst.mkdirs()
            src.listFiles()?.forEach { mergeMove(it, File(dst, it.name)) }
            src.delete()
            return
        }
        if (!src.isFile) return
        dst.parentFile?.mkdirs()
        if (!dst.exists()) {
            if (!src.renameTo(dst)) {
                src.copyTo(dst, overwrite = true)
                src.delete()
            }
            return
        }
        if (src.name.equals("launcher.log", ignoreCase = true)) {
            val oldText = runCatching { src.readText() }.getOrNull()
            val newText = runCatching { dst.readText() }.getOrNull()
            if (!oldText.isNullOrEmpty() && newText != null && !newText.contains("===== ЗАПУСК")) {
                dst.writeText(oldText + newText)
                src.delete()
                return
            }
            if (!oldText.isNullOrEmpty() && newText != null && newText.startsWith("===== ЗАПУСК")) {
                dst.writeText(oldText + newText)
                src.delete()
                return
            }
        }
        if (src.lastModified() > dst.lastModified()) {
            dst.delete()
            if (!src.renameTo(dst)) {
                src.copyTo(dst, overwrite = true)
                src.delete()
            }
        } else {
            src.delete()
        }
    }
}

/**
 * Журнал экрана запуска: распаковка, ошибки и падения Java до старта движка -- в «<общая папка игры>/logs/launcher.log»
 * (без доступа -- рядом с данными приложения). Пишем в logs всех трёх игр: лаунчер общий, а отчёт игрока должен
 * содержать журнал запуска выбранной им игры. Один файл на десять последних запусков (22.10): запуски разделены
 * строкой «===== ЗАПУСК ...», отдельных launcher.prev*.log больше нет.
 */
object LauncherLog {
    private var files: List<File> = emptyList()
    private var publicMode: Boolean? = null
    private var handlerInstalled = false
    private val stamp = SimpleDateFormat("dd.MM HH:mm:ss.SSS", Locale.US)
    private const val MARK = "===== ЗАПУСК"
    private const val KEEP = 10

    fun open(activity: Activity) {
        val granted = StartupAccess.granted(activity)
        if (files.isNotEmpty() && publicMode == granted) return
        val targets = if (granted) {
            Game.entries.map { File(StartupAccess.publicRoot(it), "logs/launcher.log") }
        } else {
            listOf(File(Game.appRootOf(activity), "launcher.log"))
        }
        val prepared = ArrayList<File>()
        for (f in targets) {
            runCatching {
                f.parentFile?.mkdirs()
                f.parentFile?.listFiles()?.filter { it.name.startsWith("launcher.prev") }?.forEach { it.delete() }
                if (f.isFile) {
                    val parts = f.readText().split(Regex("(?m)(?=^$MARK)")).filter { it.isNotBlank() }
                    f.writeText(parts.takeLast(KEEP - 1).joinToString(""))
                }
                f.appendText("$MARK ${SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())} =====\n")
                prepared.add(f)
            }
        }
        synchronized(this) {
            files = prepared
            publicMode = granted
        }
        write("запуск: ${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT}), " +
            "${Build.HARDWARE} ${soc()}, ${activity.packageName}")
        if (!handlerInstalled) {
            handlerInstalled = true
            // Падение Java до старта движка (распаковка, нехватка памяти) -- в журнал, потом как обычно.
            val previous = Thread.getDefaultUncaughtExceptionHandler()
            Thread.setDefaultUncaughtExceptionHandler { t, e ->
                write("ПАДЕНИЕ (поток ${t.name}): ${android.util.Log.getStackTraceString(e)}")
                previous?.uncaughtException(t, e)
            }
        }
    }

    @Synchronized
    fun write(text: String) {
        val line = "${stamp.format(Date())} $text\n"
        for (f in files) runCatching { f.appendText(line) }
    }

    private fun soc(): String =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}" else ""
}

/** Все *.log из корня выбранной игры (xr_events.log и прочие) -- в «<общая папка игры>/logs» (21.10). */
fun copyAppLogsToPublic(activity: Activity, from: File, game: Game) {
    if (!StartupAccess.granted(activity)) return
    val to = File(StartupAccess.publicRoot(game), "logs")
    runCatching {
        to.mkdirs()
        // До 22.10 журналы прошлых запусков лежали отдельными файлами; теперь всё в xr_events.log и launcher.log.
        val legacy = Regex("^(xr_events|launcher)\\.prev\\d*\\.log$", RegexOption.IGNORE_CASE)
        listOf(from, to).forEach { d -> d.listFiles()?.filter { legacy.matches(it.name) }?.forEach { it.delete() } }
        // launcher*.log в папке приложения -- запуски без доступа; в общей папке свой, новее. Копируем только
        // то, что новее копии: старый файл приложения затирал свежий журнал (21.10).
        from.listFiles()?.filter {
            it.isFile && it.name.endsWith(".log", ignoreCase = true) && !it.name.startsWith("launcher")
        }?.forEach { f ->
            val dst = File(to, f.name)
            if (!dst.exists() || dst.lastModified() < f.lastModified())
                f.copyTo(dst, overwrite = true)
        }
    }
}
