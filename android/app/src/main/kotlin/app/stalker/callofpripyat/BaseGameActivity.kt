package app.stalker.callofpripyat

import android.Manifest
import android.content.Intent
import android.content.pm.ActivityInfo
import android.content.pm.PackageManager
import android.net.Uri
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.provider.Settings
import android.util.Log
import android.view.View
import android.view.WindowManager
import android.view.WindowInsets
import android.view.WindowInsetsController
import org.libsdl.app.SDLActivity
import java.io.File

/**
 * Entry point for the Android port.
 *
 * Everything the engine needs at startup is decided here: which native
 * libraries to load, and where the game's resources live. The engine itself is
 * unchanged -- it receives the resource root the same way it would on a desktop
 * command line.
 */
abstract class BaseGameActivity : SDLActivity() {

    /** Игра, которую обслуживает этот процесс (:soc / :cs / :cop). */
    abstract val game: Game

    /**
     * Отдаём клавишу «назад» игре.
     *
     * SDL treats back as a system button: without SDL_ANDROID_TRAP_BACK_BUTTON
     * it finishes the activity, and with the hint set it swallows the press
     * entirely -- onBackPressed returns and nothing reaches the engine either
     * way. On a device with no keyboard that means there is no way to open the
     * pause menu, and so no way to save, to change a setting mid-game or to
     * return to the main menu.
     *
     * So the press is handed to SDL by hand. It arrives as AC_BACK, which the
     * engine already turns into Escape -- close what is open, and bring up the
     * menu when nothing is, which is what the platform's back gesture is
     * expected to do.
     */
    @Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")
    override fun onBackPressed() {
        // Нажатие и отпускание в один миг попадали в один кадр движка, и то, что смотрит на «клавиша зажата»,
        // нажатия не видело -- «Назад» срабатывал через раз (бетатестеры 22.10). Отпускаем через 80 мс; каждое
        // пришедшее «Назад» пишем в журнал -- видно, дошёл ли жест до игры.
        diag("«Назад» (жест или кнопка)")
        onNativeKeyDown(android.view.KeyEvent.KEYCODE_BACK)
        window.decorView.postDelayed({ onNativeKeyUp(android.view.KeyEvent.KEYCODE_BACK) }, 80)
    }

    // Android 13+: жест «Назад» приходит через OnBackInvokedCallback. На Samsung S26 (Android 17) старый
    // onBackPressed не вызывался, и жест не доходил до игры (23.10); в манифесте у этой activity --
    // enableOnBackInvokedCallback. На старых системах работает onBackPressed выше.
    private fun registerBackCallback() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return
        onBackInvokedDispatcher.registerOnBackInvokedCallback(
            android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT
        ) {
            @Suppress("DEPRECATION")
            onBackPressed()
        }
    }

    // Файл раскладки сенсорного управления (23.10): «Сохранить файл раскладки» / «Загрузить файл раскладки» в
    // редакторе. Движок пишет переносимую раскладку во временный файл и просит выбрать, куда её сохранить; при
    // загрузке выбранный файл копируется во временный (.part, затем переименование), и движок его подхватывает.
    private var layoutExportFrom: String? = null
    private var layoutImportTo: String? = null

    @Suppress("unused") // зовёт движок (xr_input_touch.cpp)
    fun touchLayoutExport(path: String) {
        runOnUiThread {
            layoutExportFrom = path
            val intent = Intent(Intent.ACTION_CREATE_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("application/octet-stream")
                .putExtra(Intent.EXTRA_TITLE, "stalker_touch_layout.ltx")
            try {
                @Suppress("DEPRECATION")
                startActivityForResult(intent, REQUEST_LAYOUT_EXPORT)
            } catch (e: Exception) {
                diag("файл раскладки: нет окна выбора ($e)")
            }
        }
    }

    @Suppress("unused") // зовёт движок (xr_input_touch.cpp)
    fun touchLayoutImport(path: String) {
        runOnUiThread {
            layoutImportTo = path
            val intent = Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE)
                .setType("*/*")
            try {
                @Suppress("DEPRECATION")
                startActivityForResult(intent, REQUEST_LAYOUT_IMPORT)
            } catch (e: Exception) {
                diag("файл раскладки: нет окна выбора ($e)")
            }
        }
    }

    @Deprecated("startActivityForResult")
    @Suppress("DEPRECATION")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQUEST_MOD_ARCHIVE || requestCode == REQUEST_MOD_FOLDER) {
            onModPicked(requestCode, resultCode, data)
            return
        }
        val uri = data?.data
        if (requestCode != REQUEST_LAYOUT_EXPORT && requestCode != REQUEST_LAYOUT_IMPORT)
            return
        if (resultCode != RESULT_OK || uri == null) {
            diag("файл раскладки: выбор отменён")
            return
        }
        try {
            if (requestCode == REQUEST_LAYOUT_EXPORT) {
                val from = File(layoutExportFrom ?: return)
                contentResolver.openOutputStream(uri, "wt")?.use { out -> from.inputStream().use { it.copyTo(out) } }
                diag("файл раскладки сохранён: $uri")
            } else {
                val to = File(layoutImportTo ?: return)
                val part = File(to.path + ".part")
                contentResolver.openInputStream(uri)?.use { input -> part.outputStream().use { input.copyTo(it) } }
                to.delete()
                part.renameTo(to)
                diag("файл раскладки загружен: $uri")
            }
        } catch (e: Exception) {
            diag("файл раскладки: ошибка ($e)")
        }
    }

    // Миниатюра в «недавних»: на телефоне (панель портретная) кадр отдаётся уже повёрнутым под панель (vkHW,
    // предповорот -- без него поворачивал бы видеочип каждый кадр), а снимок для «недавних» система берёт из
    // буфера без поворота: обрезанная половина игры и чёрный прямоугольник (S26, 23.10). На таких экранах снимок
    // выключаем -- в «недавних» карточка с иконкой; у планшета с альбомной панелью снимок верный и остаётся.
    private fun updateRecentsScreenshot() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return
        val rotation = display?.rotation ?: return
        val rotated = rotation == android.view.Surface.ROTATION_90 || rotation == android.view.Surface.ROTATION_270
        setRecentsScreenshotEnabled(!rotated)
    }

    // Диагностика для журнала игры (20.10, Infinix Hot 50: снимки экрана не делаются, игра закрывается
    // системой без записи о вылете). Строки дописываются в android_diag.txt рядом с данными игры, движок
    // переносит их в свой журнал (android_poll_diag в AndroidOverride.cpp).
    private fun diag(text: String) {
        try {
            val dir = resourceRoot().apply { mkdirs() }
            val stamp = java.text.SimpleDateFormat("HH:mm:ss", java.util.Locale.US).format(java.util.Date())
            File(dir, "android_diag.txt").appendText("$stamp $text\n")
        } catch (e: Exception) {
            Log.w(TAG, "diag: $e")
        }
    }

    // Как закончился прошлый запуск -- со слов самой системы (Android 11+, ApplicationExitInfo): нехватка памяти,
    // падение в нативном коде (и тогда -- строки из tombstone: библиотека, функция, сообщение), kill -9, «не
    // отвечает» и т.д. Записи, уже попавшие в журнал, отмечаются в настройках и второй раз не пишутся (20.10).
    private fun reportPreviousExit() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        try {
            val am = getSystemService(ACTIVITY_SERVICE) as android.app.ActivityManager
            val prefs = getSharedPreferences("diag", MODE_PRIVATE)
            val key = "last_exit_ts_${game.id}"
            val seen = prefs.getLong(key, 0L)
            val process = game.processName(this)
            val exits = am.getHistoricalProcessExitReasons(packageName, 0, 20)
                .filter { it.processName == process && it.timestamp > seen }
            if (exits.isEmpty()) return
            prefs.edit().putLong(key, exits.maxOf { it.timestamp }).apply()
            val stampFmt = java.text.SimpleDateFormat("dd.MM HH:mm:ss", java.util.Locale.US)
            for (e in exits.sortedBy { it.timestamp }) {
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
                diag("прошлый выход ${stampFmt.format(java.util.Date(e.timestamp))}: $reason; " +
                    "pss ${e.pss shr 10} МБ, rss ${e.rss shr 10} МБ, важность ${e.importance}; " +
                    "описание: ${e.description ?: "-"}")
                // Для нативного падения (Android 12+) -- tombstone в protobuf; читаемые строки из него: имена
                // библиотек и функций стека, сообщение abort.
                if (e.reason == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE ||
                    e.reason == android.app.ApplicationExitInfo.REASON_ANR) {
                    val bytes = e.traceInputStream?.use { it.readBytes() } ?: continue
                    File(resourceRoot().apply { mkdirs() }, "prev_exit_trace.bin").writeBytes(bytes)
                    val strings = ArrayList<String>()
                    val sb = StringBuilder()
                    for (b in bytes) {
                        val c = b.toInt() and 0xff
                        if (c in 0x20..0x7e) sb.append(c.toChar())
                        else {
                            if (sb.length >= 6) strings.add(sb.toString())
                            sb.setLength(0)
                        }
                    }
                    // Только то, что говорит о самом падении: наш код, драйвер видеочипа, сигнал, сообщение abort.
                    // Системные потоки (binder, looper, art) есть в каждом tombstone и ничего не дают.
                    val system = listOf("libbinder", "libutils", "libart", "libandroid_runtime", "libsigchain",
                        "PoolThread", "Looper", "nativePollOnce", "pthread_start", "start_thread", "thread_trampoline")
                    val useful = strings.filter { s ->
                        system.none { s.contains(it) } && (s.contains("libmain") || s.contains("libSDL2") ||
                            s.contains("libopenal") || s.contains("vulkan", true) || s.contains("mali", true) ||
                            s.contains("adreno", true) || s.contains("GLES") || s.contains("SIG") ||
                            s.contains("abort", true) || s.contains("Fatal") || s.contains("FATAL") ||
                            s.contains("Expression") || s.contains("Description"))
                    }.distinct().take(60)
                    diag("след прошлого падения (${bytes.size} байт, строк ${useful.size}):")
                    for (s in useful) diag("  ${s.take(200)}")
                    try {
                        for (line in decodeTombstone(bytes)) diag("  $line")
                    } catch (t: Throwable) {
                        diag("  tombstone: разбор не удался ($t)")
                    }
                }
            }
        } catch (t: Throwable) {
            diag("прошлый выход: не прочитать ($t)")
        }
    }

    // Минимальный разбор tombstone (protobuf, Android 12+): сигнал, адрес сбоя, причины (GWP-ASan, scudo), сообщение
    // abort и кадры стека упавшего потока с относительными адресами -- по ним addr2line даёт функцию точно.
    private class Pb(val b: ByteArray, var p: Int = 0, val end: Int = b.size) {
        fun more() = p < end
        fun varint(): Long {
            var r = 0L
            var s = 0
            while (true) {
                val c = b[p++].toInt() and 0xff
                r = r or ((c and 0x7f).toLong() shl s)
                if (c and 0x80 == 0) break
                s += 7
            }
            return r
        }
        fun tag(): Int = varint().toInt()
        fun sub(): Pb {
            val n = varint().toInt()
            val s = Pb(b, p, p + n)
            p += n
            return s
        }
        fun str(): String {
            val n = varint().toInt()
            val s = String(b, p, n, Charsets.UTF_8)
            p += n
            return s
        }
        fun skip(w: Int) {
            when (w) {
                0 -> varint()
                1 -> p += 8
                2 -> { val n = varint().toInt(); p += n }
                5 -> p += 4
                else -> throw IllegalStateException("wire $w")
            }
        }
    }

    private fun decodeTombstone(bytes: ByteArray): List<String> {
        val out = ArrayList<String>()
        val r = Pb(bytes)
        var tid = -1L
        val threads = ArrayList<Pair<Long, Pb>>()
        while (r.more()) {
            val t = r.tag()
            val f = t ushr 3
            val w = t and 7
            when {
                f == 6 && w == 0 -> tid = r.varint()
                f == 10 && w == 2 -> {
                    val s = r.sub()
                    var name = ""
                    var codeName = ""
                    var addr = 0L
                    while (s.more()) {
                        val st = s.tag()
                        when {
                            (st ushr 3) == 2 && (st and 7) == 2 -> name = s.str()
                            (st ushr 3) == 4 && (st and 7) == 2 -> codeName = s.str()
                            (st ushr 3) == 9 && (st and 7) == 0 -> addr = s.varint()
                            else -> s.skip(st and 7)
                        }
                    }
                    out.add("сигнал $name ($codeName), адрес 0x${java.lang.Long.toHexString(addr)}")
                }
                f == 14 && w == 2 -> out.add("abort: ${r.str().take(300)}")
                f == 15 && w == 2 -> {
                    val s = r.sub()
                    while (s.more()) {
                        val st = s.tag()
                        if ((st ushr 3) == 1 && (st and 7) == 2) out.add("причина: ${s.str().take(300)}")
                        else s.skip(st and 7)
                    }
                }
                f == 16 && w == 2 -> {
                    val e = r.sub()
                    var key = 0L
                    var value: Pb? = null
                    while (e.more()) {
                        val st = e.tag()
                        when {
                            (st ushr 3) == 1 && (st and 7) == 0 -> key = e.varint()
                            (st ushr 3) == 2 && (st and 7) == 2 -> value = e.sub()
                            else -> e.skip(st and 7)
                        }
                    }
                    if (value != null) threads.add(Pair(key, value))
                }
                else -> r.skip(w)
            }
        }
        for ((key, th) in threads) {
            var name = ""
            val frames = ArrayList<String>()
            var ours = false
            while (th.more()) {
                val st = th.tag()
                val f = st ushr 3
                val w = st and 7
                if (f == 2 && w == 2) name = th.str()
                else if (f == 4 && w == 2) {
                    val fr = th.sub()
                    var rel = 0L
                    var fn = ""
                    var fo = 0L
                    var file = ""
                    var bid = ""
                    while (fr.more()) {
                        val ft = fr.tag()
                        when {
                            (ft ushr 3) == 1 && (ft and 7) == 0 -> rel = fr.varint()
                            (ft ushr 3) == 4 && (ft and 7) == 2 -> fn = fr.str()
                            (ft ushr 3) == 5 && (ft and 7) == 0 -> fo = fr.varint()
                            (ft ushr 3) == 6 && (ft and 7) == 2 -> file = fr.str()
                            (ft ushr 3) == 8 && (ft and 7) == 2 -> bid = fr.str()
                            else -> fr.skip(ft and 7)
                        }
                    }
                    if (file.contains("libmain")) ours = true
                    val base = file.substringAfterLast('/')
                    frames.add("#${frames.size} $base+0x${java.lang.Long.toHexString(rel)}" +
                        (if (fn.isNotEmpty()) " ($fn+$fo)" else "") + (if (bid.isNotEmpty() && frames.isEmpty()) " [$bid]" else ""))
                } else th.skip(w)
            }
            if (key == tid || ours) {
                out.add("поток ${key} ${name}${if (key == tid) " (упал)" else ""}:")
                for (fr in frames.take(if (key == tid) 24 else 10)) out.add("  $fr")
            }
        }
        return out
    }

    private fun memoryState(): String = try {
        val am = getSystemService(ACTIVITY_SERVICE) as android.app.ActivityManager
        val mi = android.app.ActivityManager.MemoryInfo()
        am.getMemoryInfo(mi)
        "доступно ${mi.availMem shr 20} МБ из ${mi.totalMem shr 20}, порог ${mi.threshold shr 20} МБ, мало памяти=${mi.lowMemory}"
    } catch (e: Exception) {
        "память: $e"
    }

    /**
     * Esc с физической клавиатуры приходит как KEYCODE_BACK (раскладка
     * клавиатуры отдаёт Esc как «назад»). SDL по общему пути принимает такое
     * нажатие за кнопку контроллера (у клавиатуры есть источник DPAD) и до
     * движка оно не доходит. Нажатие «назад» отдаём в SDL как клавишу сами --
     * то же, что делает onBackPressed для жеста.
     */
    override fun dispatchKeyEvent(event: android.view.KeyEvent): Boolean {
        if (event.keyCode == android.view.KeyEvent.KEYCODE_VOLUME_DOWN ||
            event.keyCode == android.view.KeyEvent.KEYCODE_VOLUME_UP ||
            event.keyCode == android.view.KeyEvent.KEYCODE_SYSRQ
        ) {
            diag("клавиша ${android.view.KeyEvent.keyCodeToString(event.keyCode)} " +
                (if (event.action == android.view.KeyEvent.ACTION_DOWN) "нажата" else "отпущена") + " (передаётся системе)")
        }
        if (event.keyCode == android.view.KeyEvent.KEYCODE_BACK &&
            event.deviceId >= 0 &&
            (event.source and android.view.InputDevice.SOURCE_KEYBOARD) == android.view.InputDevice.SOURCE_KEYBOARD
        ) {
            when (event.action) {
                android.view.KeyEvent.ACTION_DOWN -> if (event.repeatCount == 0) onNativeKeyDown(event.keyCode)
                android.view.KeyEvent.ACTION_UP -> onNativeKeyUp(event.keyCode)
            }
            return true
        }
        return super.dispatchKeyEvent(event)
    }

    /**
     * Loaded in order, and the last name is the one SDLActivity looks up
     * SDL_main in -- hence "main", which is what src/xr_3da builds as
     * libmain.so on Android.
     *
     * openal must come before main: the engine links against it, and Android's
     * loader resolves dependencies by soname without searching the APK.
     */
    override fun getLibraries(): Array<String> = arrayOf(
        "SDL2",
        "openal",
        "main",
    )

    /**
     * The engine cannot discover its resource root by itself on Android:
     * SDL_GetBasePath() returns null and SDL_GetPrefPath() needs a JVM
     * attached, so it is handed in explicitly. entry_point.cpp turns this into
     * the XRAY_APP_PATH environment variable that xrCore reads.
     */
    override fun getArguments(): Array<String> = arrayOf(
        "-xrpath", resourceRoot().absolutePath,

        // Режим игры передаётся явно (-soc / -cs / -cop), чтобы
        // openxray.ltx [compatibility] game_mode из мода не мог его подменить.
        game.engineFlag,

        // Skip the intro movie. Video playback does work now that libtheora
        // is built for Android, so this is a convenience rather than a
        // limitation -- it saves half a minute on every start while the port
        // is still being worked on. Drop the flag to watch it.
        "-nointro",

        // Окно-заставка движка (картинка из ресурсов Windows) на Android ни к чему: второе окно SDL
        // здесь не поддерживает.
        "-nosplash",

        // Рендер здесь не задаётся.
        //
        // A -r2 or -r3 on the command line locks the choice and refuses every
        // later attempt to change it -- including the one the options dialog
        // makes -- so forcing it here took the setting away from the player.
        // Which renderer to use is a judgement about how the game should look
        // and how fast it should run, and that is theirs to make.
    )

    /**
     * App-private external storage: no runtime permission needed, survives app
     * updates, and reachable over adb for pushing the game data:
     *
     *   adb push fsgame.ltx /sdcard/Android/data/app.stalker.launch/files/cop/
     *
     * The licensed game archives are several gigabytes. They stay out of the
     * APK and are copied by the launcher from a game installation on the device.
     */
    private fun resourceRoot(): File = game.root(this)

    /**
     * Имя устройства, как его назвал владелец («Об устройстве» -> имя), для
     * имён файлов сохранений. Кириллица остаётся кириллицей: движок сам
     * переведёт UTF-8 в windows-1251 (Utf8ToCp1251). Выбрасывается то, что в
     * имени файла недопустимо или чего шрифты игры не нарисуют.
     */
    private fun deviceName(): String {
        val candidates = listOf(
            runCatching { Settings.Global.getString(contentResolver, Settings.Global.DEVICE_NAME) }.getOrNull(),
            runCatching { Settings.Secure.getString(contentResolver, "bluetooth_name") }.getOrNull(),
            Build.MODEL,
        )
        for (raw in candidates) {
            val name = sanitizeName(raw ?: continue)
            if (name.isNotEmpty()) return name
        }
        return "Stalker"
    }

    private fun isTabletDevice(): Boolean {
        val characteristics = runCatching {
            val p = Runtime.getRuntime().exec(arrayOf("getprop", "ro.build.characteristics"))
            p.inputStream.bufferedReader().use { it.readText() }.trim()
        }.getOrDefault("")
        if (characteristics.isNotEmpty())
            return characteristics.split(",").any { it.trim() == "tablet" }
        // Свойства нет -- решает сама система по классу экрана.
        val size = resources.configuration.screenLayout and android.content.res.Configuration.SCREENLAYOUT_SIZE_MASK
        return size >= android.content.res.Configuration.SCREENLAYOUT_SIZE_LARGE
    }

    private fun sanitizeName(raw: String): String {
        val out = StringBuilder()
        for (c in raw) {
            when {
                c in 'A'..'Z' || c in 'a'..'z' || c in '0'..'9' -> out.append(c)
                c in '\u0410'..'\u044F' || c == '\u0401' || c == '\u0451' -> out.append(c)
                c == '\u0404' || c == '\u0454' || c == '\u0406' || c == '\u0456' -> out.append(c)
                c == '\u0407' || c == '\u0457' || c == '\u0490' || c == '\u0491' -> out.append(c)
                c == ' ' || c == '-' || c == '_' || c == '(' || c == ')' || c == '+' || c == '!' -> out.append(c)
                c.isWhitespace() -> out.append(' ')
            }
        }
        return out.toString().replace(Regex(" +"), " ").trim().take(40)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        val root = resourceRoot()
        if (!root.exists()) {
            root.mkdirs()
        }

        reportPreviousExit()
        // Журналы прошлого запуска (xr_events.log и др.) -- в общую папку выбранной игры, пока движок их не переименовал (21.10).
        copyAppLogsToPublic(this, root, game)
        // Общая папка игрока: gamedata (моды) и logs.
        StartupAccess.ensureGameFolders(game)

        // Say plainly whether the data is there. Without this, a missing
        // fsgame.ltx surfaces much later as an engine-level fatal error whose
        // cause is not obvious from the message.
        val descriptor = File(root, "fsgame.ltx")
        if (descriptor.isFile) {
            Log.i(TAG, "Game resources found at ${root.absolutePath}")
        } else {
            Log.w(TAG, "No fsgame.ltx under ${root.absolutePath} -- the engine will fail to mount its file system")
        }

        // Имя игрока в движке -- имя устройства из настроек Android (решение
        // пользователя 28.09): им подписаны сохранения («POCO Pad M1 -
        // autosave»). Без этого движок брал системное имя пользователя
        // приложения, вроде «u0_a274». Переменная ставится до загрузки
        // libmain -- xrCore читает её при запуске.
        try {
            // Тип устройства -- как его назвал производитель системы
            // (ro.build.characteristics: «tablet» у планшетов), без догадок по плотности.
            val tablet = isTabletDevice()
            android.system.Os.setenv("XR_DEVICE_TABLET", if (tablet) "1" else "0", true)
            android.system.Os.setenv("XR_DEVICE_NAME", deviceName(), true)
            // Player folder in shared storage (mods, saves, user.ltx, touch
            // layout). xrCore reads it instead of a path written into the code.
            android.system.Os.setenv("XR_USER_ROOT", modsRoot().absolutePath, true)
            // Живая консоль (android_cmd.txt) -- только отлаживаемой сборке или по файлу live_console.
            val debuggable = (applicationInfo.flags and android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0
            val marker = File(root, "live_console").isFile
            android.system.Os.setenv("XR_LIVE_CONSOLE", if (debuggable || marker) "1" else "0", true)
        } catch (e: Exception) {
            Log.w(TAG, "Could not publish the device name: $e")
        }

        hideCutout = readHideCutout()
        DriverAutoLoader.apply(this, game)
        super.onCreate(savedInstanceState)
        SiteLink.check(this, game) // обновление с сайта: окно рисует игра в главном меню (update_poll / update_cmd)
        CrashWatcher.start(this, root, game)
        registerBackCallback()
        updateRecentsScreenshot()
        diag("запуск: ${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE}, " +
            "окно защищено=${(window.attributes.flags and android.view.WindowManager.LayoutParams.FLAG_SECURE) != 0}; ${memoryState()}")
        try {
            startForegroundService(android.content.Intent(this, game.keepAliveServiceClass))
        } catch (e: Exception) {
            Log.w(TAG, "Keep-alive service did not start: $e")
        }

        if (hasModsAccess()) {
            ensureModsFolder()
        }
    }

    // --- Сеть --------------------------------------------------------------

    private var multicastLock: WifiManager.MulticastLock? = null
    private var wifiLock: WifiManager.WifiLock? = null

    /**
     * Держим, пока игра на экране. Список серверов в локальной сети -- это
     * широковещательный запрос: без MulticastLock Wi-Fi телефона отбрасывает
     * такие пакеты, и сервер на телефоне не отвечает; в режиме энергосбережения
     * они ещё и теряются между пробуждениями. Блокировка низкой задержки
     * (Android 10+) заодно ровняет пинг в игре.
     */
    private fun acquireNetworkLocks() {
        val wifi = applicationContext.getSystemService(WIFI_SERVICE) as? WifiManager ?: return
        if (multicastLock == null) {
            multicastLock = wifi.createMulticastLock("openxray-lan").apply { setReferenceCounted(false) }
        }
        if (wifiLock == null) {
            @Suppress("DEPRECATION")
            val mode = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q)
                WifiManager.WIFI_MODE_FULL_LOW_LATENCY else WifiManager.WIFI_MODE_FULL_HIGH_PERF
            wifiLock = wifi.createWifiLock(mode, "openxray-game").apply { setReferenceCounted(false) }
        }
        try {
            multicastLock?.acquire()
            wifiLock?.acquire()
        } catch (e: RuntimeException) {
            Log.w(TAG, "Wi-Fi locks: ${e.message}")
        }
    }

    private fun releaseNetworkLocks() {
        try {
            multicastLock?.takeIf { it.isHeld }?.release()
            wifiLock?.takeIf { it.isHeld }?.release()
        } catch (e: RuntimeException) {
            Log.w(TAG, "Wi-Fi locks: ${e.message}")
        }
    }

    /**
     * Система просит вернуть память: сообщаем движку (SDL_APP_LOWMEMORY), он собирает мусор скриптов и отдаёт
     * свободные страницы. onLowMemory SDL зовёт только в крайнем случае, а уровни TRIM_MEMORY_RUNNING_*
     * приходят заметно раньше -- пока игру ещё не начали снимать.
     */
    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        diag("система просит освободить память, уровень $level; ${memoryState()}")
        if (level == TRIM_MEMORY_RUNNING_LOW || level == TRIM_MEMORY_RUNNING_CRITICAL) {
            onLowMemory()
        }
    }

    // --- Звуковой фокус -------------------------------------------------------

    @Volatile
    private var audioFocusLost = false
    private var focusRequest: android.media.AudioFocusRequest? = null

    /** Движок опрашивает раз в полсекунды (JNI): звонок или другой плеер забрал звук -- пауза. */
    fun isAudioFocusLost(): Boolean = audioFocusLost

    /**
     * Активность реально на экране: возобновлена, в фокусе и с готовой поверхностью. Движок опрашивает раз в
     * полсекунды (JNI) и сверяет со своим флагом активности: на Redmi Note 13 Pro+ после FOCUS_GAINED приходило
     * MINIMIZED без RESTORED, игра считала себя свёрнутой и не рисовала (чёрный экран при играющей музыке).
     */
    fun isForeground(): Boolean = try {
        mIsResumedCalled && mHasFocus && (mSurface?.mIsSurfaceReady == true)
    } catch (e: Throwable) {
        false
    }

    /** Сторож чёрного экрана (движок, JNI): запустить игру заново и убить текущий процесс. */
    fun restartProcess() {
        try {
            val launch = packageManager.getLaunchIntentForPackage(packageName)
            if (launch != null) {
                launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
                startActivity(launch)
            }
        } catch (e: Throwable) {
            diag("перезапуск не удался: $e")
        }
        android.os.Process.killProcess(android.os.Process.myPid())
    }

    private fun requestAudioFocus() {
        val audio = getSystemService(AUDIO_SERVICE) as? android.media.AudioManager ?: return
        val request = focusRequest ?: android.media.AudioFocusRequest.Builder(android.media.AudioManager.AUDIOFOCUS_GAIN)
            .setAudioAttributes(
                android.media.AudioAttributes.Builder()
                    .setUsage(android.media.AudioAttributes.USAGE_GAME)
                    .setContentType(android.media.AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build()
            )
            .setOnAudioFocusChangeListener { change ->
                // Насовсем фокус забирает плеер, включённый игроком поверх игры: игра звучит вместе с его
                // музыкой, а не молчит до сворачивания (бетатестер, 22.10). Глушим только на время -- звонок.
                audioFocusLost = when (change) {
                    android.media.AudioManager.AUDIOFOCUS_GAIN,
                    android.media.AudioManager.AUDIOFOCUS_LOSS -> false
                    android.media.AudioManager.AUDIOFOCUS_LOSS_TRANSIENT -> true
                    else -> audioFocusLost // «приглушить» игре незачем
                }
            }
            .build()
            .also { focusRequest = it }
        // Музыка игрока уже играет -- фокус не просим: иначе система остановит его плеер.
        if (audio.isMusicActive) {
            audioFocusLost = false
            return
        }
        audioFocusLost = audio.requestAudioFocus(request) == android.media.AudioManager.AUDIOFOCUS_REQUEST_FAILED
    }

    private fun abandonAudioFocus() {
        val audio = getSystemService(AUDIO_SERVICE) as? android.media.AudioManager ?: return
        focusRequest?.let { audio.abandonAudioFocusRequest(it) }
        audioFocusLost = false
    }

    /**
     * Процесс обязан умереть вместе с активностью. SDL после onDestroy может запустить SDL_main
     * в том же процессе заново (новое окно, смена языка или размера шрифта, возврат из кэша), а
     * все глобальные объекты движка остались прежними -- второй запуск падает или зависает.
     */
    override fun onDestroy() {
        super.onDestroy()
        if (isFinishing || !isChangingConfigurations) {
            android.os.Process.killProcess(android.os.Process.myPid())
        }
    }

    private val thermalGuard by lazy { ThermalGuard(this) }

    override fun onPause() {
        SiteLink.pause()
        thermalGuard.stop()
        copyAppLogsToPublic(this, resourceRoot(), game)
        releaseNetworkLocks()
        abandonAudioFocus()
        super.onPause()
    }

    override fun onResume() {
        super.onResume()
        SiteLink.resume(this, game)
        thermalGuard.start()
        acquireNetworkLocks()
        requestAudioFocus()
        // Вернулись с экрана настроек -- папку создаём сразу, моды
        // подключатся со следующего запуска (движок читает файлы при старте).
        if (hasModsAccess()) {
            ensureModsFolder()
        }
    }

    // --- Моды -------------------------------------------------------------

    /**
     * Выход из игры (вызывается из игры через JNI, команда quit).
     *
     * Сначала задача уходит на задний план -- система играет ту же анимацию,
     * что и на жест «домой» (окно сворачивается в ярлык), -- и только когда
     * она доиграла, процесс завершается и задача убирается из недавних.
     * Движок к этому моменту уже записал настройки и журнал.
     */
    // --- Поле ввода над клавиатурой (ImeOverlay.kt) ------------------------
    // Методы зовёт движок (line_edit_control.cpp) через JNI.

    private val imeOverlay by lazy { ImeOverlay(this) }

    fun imeShow(text: String) = imeOverlay.show(text)

    @Suppress("unused") // зовёт движок (line_edit_control.cpp): касание открытой консоли
    fun imeShowIfHidden(text: String) = imeOverlay.showIfHidden(text)

    fun imeHide() = imeOverlay.hide()

    fun imeTakeText(): String? = imeOverlay.takeText()

    /** Поворот экрана 0..3 (Surface.ROTATION_*) для гироскопа: SDL при запуске в перевёрнутой альбомной отдаёт устаревшее значение. */
    @Suppress("unused", "DEPRECATION") // зовёт движок (xr_input_touch.cpp, touch_display_rotation)
    fun displayRotation(): Int = try {
        if (Build.VERSION.SDK_INT >= 30) (display?.rotation ?: 0) else windowManager.defaultDisplay.rotation
    } catch (e: Throwable) {
        -1
    }

    fun exitAnimated() {
        runOnUiThread {
            // Лаунчер остаётся в back stack: закрываем только игру, не всю задачу. Когда процесс игры
            // завершится, система вернёт игрока на экран выбора игры.
            finish()
            window.decorView.postDelayed({
                android.os.Process.killProcess(android.os.Process.myPid())
            }, EXIT_ANIMATION_MS)
        }
    }

    /** Папка игрока выбранной игры (сейвы, логи, моды, user.ltx) в корне общей памяти. */
    private fun modsRoot(): File = game.publicRoot

    /** Вызывается и из игры через JNI. */
    fun hasModsAccess(): Boolean =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            Environment.isExternalStorageManager()
        } else {
            checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
        }

    private fun ensureModsFolder() {
        val gamedata = File(modsRoot(), "gamedata")
        if (!gamedata.isDirectory && !gamedata.mkdirs()) {
            Log.w(TAG, "Could not create ${gamedata.absolutePath}")
        }
    }

    /**
     * Вызывается из игры (переключатель «Моды», вкладка «Игра») через JNI.
     *
     * Android 11+: «Доступ ко всем файлам» выдаётся только на экране настроек --
     * его и открываем. Android 10: обычный запрос разрешения; после двух отказов
     * (или «больше не спрашивать») система окно уже не покажет -- открываем
     * страницу приложения в настройках.
     */
    // --- Установка и удаление модов (кнопки «Установить мод» и «Удалить моды», вкладка «Игра») -----------------------------
    // Окна -- внутри игры (ui_mod_install.script): игра командой mods_inst_cmd шлёт сюда слово, а каждый кадр спрашивает
    // состояние (mods_inst_poll -> modStatus()). Системным остаётся только окно выбора файла (Android не даёт другого).

    fun modStatus(): String = ModUi.status()

    /** Состояние обновления с сайта (update_poll -> updateStatus()). */
    fun updateStatus(): String = SiteLink.status()

    /** Команды окна обновления (update_cmd): start, cancel, later, ack. */
    @Suppress("unused")
    fun updateCommand(cmd: String) {
        SiteLink.command(this, cmd)
    }

    /** Окно с сайта для главного меню (notice_poll -> noticeStatus()). */
    fun noticeStatus(): String = SiteLink.noticeStatus()

    /** Команды окна с сайта (notice_cmd): shown, url N. */
    @Suppress("unused")
    fun noticeCommand(cmd: String) {
        SiteLink.noticeCommand(this, cmd)
    }

    private fun modFail(code: String, detail: String = "") {
        ModUi.text = code; ModUi.detail = detail; ModUi.phase = "error"
    }

    /** Зовёт игра (mods_inst_cmd): pick_archive, pick_folder, replace, cancel, ack, delete. */
    @Suppress("unused")
    fun modCommand(cmd: String) {
        when (cmd) {
            "pick_archive", "pick_folder" -> {
                if (ModUi.active()) return
                if (!hasModsAccess()) { modFail("noaccess"); return }
                ModUi.begin("pick")
                runOnUiThread {
                    try {
                        if (cmd == "pick_archive") {
                            val intent = Intent(Intent.ACTION_OPEN_DOCUMENT)
                                .addCategory(Intent.CATEGORY_OPENABLE)
                                .setType("*/*")
                            @Suppress("DEPRECATION")
                            startActivityForResult(intent, REQUEST_MOD_ARCHIVE)
                        } else {
                            @Suppress("DEPRECATION")
                            startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQUEST_MOD_FOLDER)
                        }
                    } catch (e: Exception) {
                        diag("установка мода: нет окна выбора ($e)")
                        modFail("fail", e.javaClass.simpleName)
                    }
                }
            }
            "replace" -> {
                val job = ModUi.job
                if (ModUi.phase != "conflict" || job == null) return
                ModUi.phase = "install"
                runModThread { ModInstaller.install(this, job, modsRoot()) }
            }
            "delete" -> {
                if (ModUi.active()) return
                if (!hasModsAccess()) { modFail("noaccess"); return }
                ModUi.begin("delete")
                runModThread {
                    val n = ModInstaller.deleteMods(modsRoot())
                    if (n >= 0) {
                        diag("удаление модов: файлов $n")
                        ModUi.done = n
                        ModUi.phase = "deleted"
                    }
                }
            }
            "cancel" -> {
                ModUi.cancel = true
                val p = ModUi.phase
                // Фоновые фазы сами заметят флаг; остальные закрываем сразу.
                if (p != "copy" && p != "scan" && p != "install" && p != "finish" && p != "delete" && p != "count") ModUi.reset()
            }
            "ack" -> if (!ModUi.active()) ModUi.reset()
        }
    }

    /** Фоновая работа с окном состояния: ошибка или отмена становятся состоянием «error»/«idle», игра их увидит. */
    private fun runModThread(body: () -> Unit) {
        ModUi.cancel = false
        Thread {
            try {
                body()
                if (ModUi.phase == "install" || ModUi.phase == "finish") {
                    val job = ModUi.job
                    ModUi.report = job?.report
                    diag("установка мода: файлов ${job?.report?.files}, архивов ${job?.report?.archives}")
                    job?.tmp?.delete()
                    ModUi.phase = "done"
                }
            } catch (e: ModInstaller.Failure) {
                if (e.code == "cancel") {
                    ModUi.job?.tmp?.delete() // временная копия архива -- в папке модов ничего не изменено
                    ModUi.reset()
                } else modFail(e.code, e.detail)
            } catch (e: Throwable) {
                diag("установка мода: $e")
                modFail("fail", e.message ?: e.javaClass.simpleName)
            }
        }.start()
    }

    private fun onModPicked(requestCode: Int, resultCode: Int, data: Intent?) {
        val uri = if (resultCode == RESULT_OK) data?.data else null
        if (uri == null) {
            ModUi.reset() // окно выбора закрыли ничего не выбрав
            return
        }
        val tree = requestCode == REQUEST_MOD_FOLDER
        ModUi.phase = if (tree) "scan" else "copy"
        runModThread {
            val dest = modsRoot()
            dest.mkdirs()
            val job = if (tree) ModInstaller.analyzeTree(this, uri, dest) else ModInstaller.analyzeArchive(this, uri, dest)
            ModUi.job = job
            ModUi.report = job.report
            if (job.conflicts.isNotEmpty()) {
                ModUi.total = job.conflicts.size
                ModUi.detail = job.conflicts.take(4).joinToString(";") { it.substringAfterLast('/') }
                ModUi.phase = "conflict"
            } else {
                ModUi.phase = "install"
                ModInstaller.install(this, job, dest)
            }
        }
    }

    /** «Отправить логи» (вкладка «Игра»): вызывается из игры через JNI (android_send_logs). */
    fun sendLogs() {
        Thread { LogShare.send(this, game) }.start()
    }

    fun requestModsAccess() {
        runOnUiThread {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                val intent = Intent(
                    Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:$packageName")
                )
                try {
                    startActivity(intent)
                } catch (e: Exception) {
                    startActivity(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
                }
                return@runOnUiThread
            }

            val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
            val denied = prefs.getInt(KEY_DENIED, 0)
            if (denied >= 2 ||
                (denied > 0 && !shouldShowRequestPermissionRationale(Manifest.permission.WRITE_EXTERNAL_STORAGE))
            ) {
                startActivity(
                    Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName"))
                )
            } else {
                requestPermissions(
                    arrayOf(Manifest.permission.READ_EXTERNAL_STORAGE, Manifest.permission.WRITE_EXTERNAL_STORAGE),
                    REQUEST_STORAGE
                )
            }
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode != REQUEST_STORAGE) {
            return
        }
        val prefs = getSharedPreferences(PREFS, MODE_PRIVATE)
        if (hasModsAccess()) {
            prefs.edit().putInt(KEY_DENIED, 0).apply()
            ensureModsFolder()
        } else {
            prefs.edit().putInt(KEY_DENIED, prefs.getInt(KEY_DENIED, 0) + 1).apply()
        }
    }

    /**
     * Keep the game horizontal, whatever SDL works out for itself.
     *
     * SDL calls this once it knows the window size, and whatever it decides
     * lands in setRequestedOrientation -- which overrides the manifest. Left
     * alone it derives the orientation from the window's proportions, so a
     * window that is briefly taller than it is wide would turn the game
     * upright. The engine's interface, the HUD and the on-screen controls are
     * all laid out for a wide screen, so that is never what is wanted.
     *
     * Both landscape directions stay allowed: end for end is still horizontal.
     */
    override fun setOrientationBis(w: Int, h: Int, resizable: Boolean, hint: String) {
        requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            updateRecentsScreenshot()
            hideSystemBars()
            excludeEdgeGestures()
            window.decorView.removeCallbacks(keepBarsHidden)
            if (isHuaweiFamily()) window.decorView.postDelayed(keepBarsHidden, 1000L)
        } else {
            window.decorView.removeCallbacks(keepBarsHidden)
        }
    }

    // Свайп от края экрана (стик, обзор) система понимала как жест «Назад», и игра уходила в фон -- для игрока
    // это «вылет при свайпе» (Redmi 13C, 21.10). Android 10+ даёт исключить из жестов до 200 dp по высоте на
    // каждый край: берём нижнюю часть левого края (стик) и середину правого (обзор, кнопки).
    private fun excludeEdgeGestures() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return
        val view = window.decorView
        view.post {
            val w = view.width
            val h = view.height
            if (w <= 0 || h <= 0) return@post
            val d = resources.displayMetrics.density
            val edge = (48 * d).toInt()
            val tall = minOf((200 * d).toInt(), h)
            val left = android.graphics.Rect(0, h - tall, edge, h)
            val right = android.graphics.Rect(w - edge, h - tall, w, h) // середина правого края -- жест «Назад» (S26, 25.10)
            view.systemGestureExclusionRects = listOf(left, right)
        }
    }

    /**
     * Take the whole screen: no status bar, no navigation bar.
     *
     * The theme starts the window fullscreen, but that only holds until
     * something brings the bars back -- a swipe from an edge, or returning from
     * another app. Immersive mode is what makes them go away again on their
     * own, so this runs on every focus gain rather than once at startup.
     *
     * The engine lays its interface out over the full surface it was given.
     * Leaving the system bars on top of that costs pixels the game has already
     * drawn into, and on this device the action bar sat over the sky.
     */
    // SDL прячет показанные панели старыми флагами (IMMERSIVE_STICKY), а они возвращают поведение «панели по свайпу»;
    // после него ставим своё.
    @Suppress("DEPRECATION", "OVERRIDE_DEPRECATION")
    override fun onSystemUiVisibilityChange(visibility: Int) {
        super.onSystemUiVisibilityChange(visibility)
        window.decorView.removeCallbacks(rehideBars)
        // Huawei/Honor (HarmonyOS): шторка появляется по свайпу снизу и сама не уходит -- прячем сразу и потом каждую секунду.
        window.decorView.postDelayed(rehideBars, if (isHuaweiFamily()) 50L else 2200L)
    }

    private val rehideBars = Runnable { hideSystemBars() }

    private val keepBarsHidden = object : Runnable {
        override fun run() {
            if (!isHuaweiFamily()) return
            hideSystemBars()
            window.decorView.postDelayed(this, 400L)
        }
    }

    // «Скрыть вырез фронтальной камеры» (настройка touch_hide_cutout в user.ltx, по умолчанию выключена): игра не
    // залезает под вырез, полоса с камерой остаётся чёрной, картинка немного сжимается. Читается при запуске.
    private var hideCutout = false

    private fun readHideCutout(): Boolean = try {
        File(modsRoot(), "user.ltx").useLines { lines ->
            lines.any { it.trim().replace(Regex("\\s+"), " ") == "touch_hide_cutout 1" }
        }
    } catch (e: Exception) {
        false
    }

    // Huawei и Honor (HarmonyOS): новый способ скрытия панелей их оболочка не соблюдает, и снизу оставалась полоса
    // жестов/шторка. Игры вроде PUBG, Minecraft и Roblox прячут её старыми флагами вида.
    private fun isHuaweiFamily(): Boolean {
        val m = (Build.MANUFACTURER + " " + Build.BRAND).lowercase()
        return m.contains("huawei") || m.contains("honor") || m.contains("harmony")
    }

    private fun hideSystemBars() {
        // Рисуем и под вырезом фронтальной камеры (22.10): тема задаёт это при старте, но после смены режима
        // окна SDL или возврата в игру атрибут надо выставить заново.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            val attrs = window.attributes
            val mode = if (hideCutout)
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER
            else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R)
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
            else
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            if (attrs.layoutInDisplayCutoutMode != mode) {
                attrs.layoutInDisplayCutoutMode = mode
                window.attributes = attrs
            }
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false)
            window.insetsController?.let { controller ->
                controller.hide(WindowInsets.Type.systemBars())
                // Android 12+: BEHAVIOR_DEFAULT -- при жестовой навигации системные жесты («Назад») работают и со
                // скрытыми панелями. С SHOW_TRANSIENT_BARS_BY_SWIPE свайп от края сначала только показывал панели, и
                // «Назад» проходил лишь при выдвинутой шторке (S26, 23.10). Показанные панели прячем снова
                // (onSystemUiVisibilityChange ниже).
                controller.systemBarsBehavior = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && !isHuaweiFamily())
                    WindowInsetsController.BEHAVIOR_DEFAULT
                else
                    WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
            if (isHuaweiFamily()) {
                // Как у игр, которые прячут нижнюю полосу на HarmonyOS: окно на весь экран без ограничений, прозрачные
                // панели без «защитной» подложки (25.10, третье обращение бетатестера).
                // SDL при создании окна игры ставит FORCE_NOT_FULLSCREEN (COMMAND_CHANGE_WINDOW_STYLE, окно без «полного
                // экрана»), и у HarmonyOS этот флаг сильнее остальных: панели появлялись при запуске игры и не уходили, пока
                // шла распаковка (без SDL) -- были скрыты (бетатестер, 25.10). Снимаем его каждый раз перед скрытием.
                @Suppress("DEPRECATION")
                window.clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN)
                @Suppress("DEPRECATION")
                window.addFlags(
                    WindowManager.LayoutParams.FLAG_FULLSCREEN
                        or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                        or WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                )
                window.statusBarColor = android.graphics.Color.TRANSPARENT
                window.navigationBarColor = android.graphics.Color.TRANSPARENT
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                    window.isNavigationBarContrastEnforced = false
                    window.isStatusBarContrastEnforced = false
                }
                @Suppress("DEPRECATION")
                window.decorView.systemUiVisibility = (
                    View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        or View.SYSTEM_UI_FLAG_FULLSCREEN
                        or View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    )
            }
        } else {
            // Android 10 и ниже: флаги вида не все оболочки соблюдают -- у Huawei (EMUI 10, MatePad BAH4)
            // строка состояния оставалась поверх игры, а картинка уезжала вниз на её высоту (бетатестер,
            // 22.10). FLAG_FULLSCREEN окна убирает строку состояния везде.
            // SDL ставит FORCE_NOT_FULLSCREEN при создании окна игры (см. ветку выше): без снятия панели возвращаются.
            @Suppress("DEPRECATION")
            window.clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN)
            @Suppress("DEPRECATION")
            window.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN)
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = (
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    or View.SYSTEM_UI_FLAG_FULLSCREEN
                    or View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                )
        }
    }

    private companion object {
        const val TAG = "OpenXRay"
        const val REQUEST_LAYOUT_EXPORT = 4101
        const val REQUEST_LAYOUT_IMPORT = 4102
        const val REQUEST_MOD_ARCHIVE = 4103
        const val REQUEST_MOD_FOLDER = 4104
        const val PREFS = "mods"
        const val KEY_DENIED = "access_denied"
        const val REQUEST_STORAGE = 7301

        /** Сколько ждать после сворачивания: системная анимация «домой» короче. */
        const val EXIT_ANIMATION_MS = 450L
    }
}
