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
 * Доступ к файлам -- обязателен (решение пользователя 21.10). Журналы, сохранения и моды лежат в общей папке
 * «STALKER Call of Pripyat», откуда игрок забирает их любым файловым менеджером; без доступа журналы писались в закрытую
 * папку приложения, и при вылете на запуске (Snapdragon 855, ЗП) тестер не мог прислать ничего.
 *
 * Экран запуска не идёт дальше, пока доступа нет: окно «Разрешить / Выход». Android 11+ -- страница
 * настроек «Доступ ко всем файлам» (другого способа система не даёт). До 11 -- системный запрос, а после двух
 * отказов (или «больше не спрашивать») -- настройки приложения: запрос система больше не показывает.
 */
object StartupAccess {
    const val FOLDER = "STALKER Call of Pripyat"
    private const val PREFS = "mods"
    private const val KEY_DENIED = "access_denied"
    const val REQUEST = 7302

    fun publicRoot(): File = File(Environment.getExternalStorageDirectory(), FOLDER)

    fun granted(activity: Activity): Boolean =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) Environment.isExternalStorageManager()
        else activity.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED

    private fun ru(): Boolean = Locale.getDefault().language.let { it == "ru" || it == "uk" || it == "be" }

    /** Окно с объяснением; «Разрешить» ведёт к запросу, «Выход» закрывает игру. */
    fun ask(activity: Activity) {
        val denied = activity.getSharedPreferences(PREFS, Activity.MODE_PRIVATE).getInt(KEY_DENIED, 0)
        val text = if (ru())
            "Игре нужен доступ к файлам: в папке «$FOLDER» хранятся журналы, сохранения и моды.\n\n" +
                (if (denied > 0) "Без доступа игра не запускается. " else "") +
                "Нажмите «Разрешить» и включите доступ для игры."
        else
            "The game needs file access: logs, saves and mods are kept in the \"$FOLDER\" folder.\n\n" +
                (if (denied > 0) "The game does not start without it. " else "") +
                "Tap \"Allow\" and turn the access on for the game."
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

    fun grantedNow(activity: Activity) {
        activity.getSharedPreferences(PREFS, Activity.MODE_PRIVATE).edit().putInt(KEY_DENIED, 0).apply()
        File(publicRoot(), "gamedata").mkdirs()
        File(publicRoot(), "logs").mkdirs()
    }
}

/**
 * Журнал экрана запуска: распаковка, ошибки и падения Java до старта движка -- в «<общая папка>/logs/launcher.log»
 * (без доступа -- рядом с данными приложения). Один файл на десять последних запусков (22.10): запуски
 * разделены строкой «===== ЗАПУСК ...», отдельных launcher.prev*.log больше нет.
 */
object LauncherLog {
    private var file: File? = null
    private val stamp = SimpleDateFormat("dd.MM HH:mm:ss.SSS", Locale.US)
    private const val MARK = "===== ЗАПУСК"
    private const val KEEP = 10

    fun open(activity: Activity) {
        if (file != null) return
        val dir = if (StartupAccess.granted(activity)) File(StartupAccess.publicRoot(), "logs")
        else (activity.getExternalFilesDir(null) ?: activity.filesDir)
        runCatching {
            dir.mkdirs()
            dir.listFiles()?.filter { it.name.startsWith("launcher.prev") }?.forEach { it.delete() }
            val f = File(dir, "launcher.log")
            if (f.isFile) {
                val parts = f.readText().split(Regex("(?m)(?=^$MARK)")).filter { it.isNotBlank() }
                f.writeText(parts.takeLast(KEEP - 1).joinToString(""))
            }
            f.appendText("$MARK ${SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())} =====\n")
            file = f
        }
        write("запуск: ${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT}), " +
            "${Build.HARDWARE} ${soc()}, ${activity.packageName}")
        // Падение Java до старта движка (распаковка, нехватка памяти) -- в журнал, потом как обычно.
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { t, e ->
            write("ПАДЕНИЕ (поток ${t.name}): ${android.util.Log.getStackTraceString(e)}")
            previous?.uncaughtException(t, e)
        }
    }

    @Synchronized
    fun write(text: String) {
        val f = file ?: return
        runCatching { f.appendText("${stamp.format(Date())} $text\n") }
    }

    private fun soc(): String =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}" else ""
}

/** Все *.log из папки данных приложения (xr_events.log и прочие) -- в «<общая папка>/logs» (21.10). */
fun copyAppLogsToPublic(activity: Activity) {
    if (!StartupAccess.granted(activity)) return
    val from = activity.getExternalFilesDir(null) ?: return
    val to = File(StartupAccess.publicRoot(), "logs")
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
