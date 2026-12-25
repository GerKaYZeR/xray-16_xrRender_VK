package app.stalker.callofpripyat

import android.app.Activity
import android.app.AlertDialog
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.File
import java.nio.charset.Charset
import java.util.Locale

/**
 * Точка входа: экран выбора игры (ТЧ / ЧН / ЗП) на каждом запуске.
 *
 * Сначала проверяем доступ к файлам (StartupAccess), затем показываем выбор игры, общий пул
 * Vulkan-драйверов и результат crash-guard прошлой сессии. При нажатии «Играть» выбранная игра
 * готовится (пак лаунчера в `files/<id>/`, лицензионные архивы из выбранной папки/автопоиска) и
 * запускается в своём процессе (`:soc` / `:cs` / `:cop`). Лаунчер при этом не закрывается --
 * после выхода из игры игрок снова попадает на экран выбора.
 *
 * Вид загрузочного экрана -- как у загрузки Зова Припяти: шрифт Letterica игры (растровый,
 * assets/loading/font.*) и полоса с чёрточками, которая заполняется голубым (assets/loading/bar_*.png).
 */
class LauncherActivity : Activity() {
    private lateinit var status: FontText
    private lateinit var bar: LoadingBar
    private lateinit var detail: FontText
    private lateinit var buttons: LinearLayout
    private lateinit var foundButton: Button

    @Volatile
    private var worker: Thread? = null

    private fun ru(): Boolean = Locale.getDefault().language.let { it == "ru" || it == "uk" || it == "be" }

    private var screen = SCREEN_NONE
    private var selectedGame: Game? = null
    private var awaitingGameReturn = false
    private var guardChecking = false
    private var driverBusy = false
    private val handler = Handler(Looper.getMainLooper())
    private val gameStatusViews = HashMap<Game, TextView>()
    private var driverStatusView: TextView? = null
    private val driverButtons = ArrayList<Button>()

    // Ждём доступа к файлам (StartupAccess): пока его нет, дальше экрана не идём.
    private var waitingAccess = false
    private var leftForAccess = false

    @Volatile
    private var installing = false

    private var autoSearched = false
    @Volatile
    private var foundSource: GameFiles.Source? = null
    @Volatile
    private var lastMissing: List<String> = emptyList()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        LauncherLog.open(this)
        if (!StartupAccess.granted(this)) {
            LauncherLog.write("доступа к файлам нет -- спрашиваем")
            waitingAccess = true
            StartupAccess.ask(this)
            return
        }
        onAccessReady()
    }

    private fun onAccessReady() {
        LauncherLog.open(this)
        StartupAccess.grantedNow(this)
        showChooser()
        scheduleCrashGuardCheck(0L)
    }

    override fun onPause() {
        super.onPause()
        if (waitingAccess) leftForAccess = true
    }

    override fun onResume() {
        super.onResume()
        if (waitingAccess && leftForAccess) {
            leftForAccess = false
            accessAnswered(StartupAccess.granted(this))
            return
        }
        if (waitingAccess) return
        if (awaitingGameReturn) {
            awaitingGameReturn = false
            selectedGame = null
            showChooser()
            // Даём системе записать ApplicationExitInfo и движку дописать журнал после выхода из игры.
            scheduleCrashGuardCheck(1800L)
        } else if (screen == SCREEN_CHOOSER) {
            refreshChooserStatuses()
            refreshDriverStatus()
        }
    }

    override fun onDestroy() {
        handler.removeCallbacksAndMessages(null)
        super.onDestroy()
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == StartupAccess.REQUEST && waitingAccess) {
            leftForAccess = false
            accessAnswered(StartupAccess.granted(this))
        }
    }

    private fun accessAnswered(ok: Boolean) {
        if (ok) {
            LauncherLog.write("доступ к файлам выдан")
            waitingAccess = false
            StartupAccess.grantedNow(this)
            LauncherLog.open(this) // переключаем журнал в общие папки игр
            onAccessReady()
        } else {
            LauncherLog.write("доступ к файлам не выдан")
            StartupAccess.denied(this)
            StartupAccess.ask(this)
        }
    }

    // ---------- Crash-guard ----------

    private fun scheduleCrashGuardCheck(delayMs: Long) {
        handler.removeCallbacks(guardRunnable)
        handler.postDelayed(guardRunnable, delayMs)
    }

    private val guardRunnable = Runnable { runCrashGuardCheck() }

    private fun runCrashGuardCheck() {
        if (guardChecking || isFinishing) return
        guardChecking = true
        Thread({
            val result = try { DriverCrashGuard.check(applicationContext) } catch (t: Throwable) { null }
            runOnUiThread {
                guardChecking = false
                if (result != null && !isFinishing) {
                    LauncherLog.write("crash-guard: драйвер ${result.driverName} " +
                        (if (result.deleted) "удалён" else "отключён") + " (${result.game.id})")
                    if (screen == SCREEN_CHOOSER) refreshDriverStatus()
                    showDriverRemovedDialog(result)
                }
            }
        }, "driver-guard").start()
    }

    private fun showDriverRemovedDialog(result: DriverCrashGuard.Result) {
        val ruText = ru()
        val verbRu = if (result.deleted) "удалён" else "отключён"
        val verbEn = if (result.deleted) "was deleted" else "was disabled"
        val msg = if (ruText)
            "Драйвер ${result.driverName} $verbRu: прошлый запуск (${result.game.titleRu}) упал в Vulkan-рендере. " +
                "Сейчас используется системный Vulkan."
        else
            "Driver ${result.driverName} $verbEn: the previous ${result.game.titleEn} session crashed in the Vulkan renderer. " +
                "System Vulkan is now in use."
        AlertDialog.Builder(this)
            .setTitle(if (ruText) "Драйвер отключён" else "Driver disabled")
            .setMessage(msg)
            .setPositiveButton(android.R.string.ok, null)
            .show()
    }

    // ---------- Экран выбора игры ----------

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun showChooser() {
        screen = SCREEN_CHOOSER
        selectedGame = null
        autoSearched = false
        foundSource = null
        lastMissing = emptyList()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        val ruText = ru()
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.rgb(18, 17, 15))
            setPadding(dp(18), dp(18), dp(18), dp(18))
        }
        root.addView(TextView(this).apply {
            text = "S.T.A.L.K.E.R."
            textSize = 25f
            setTextColor(Color.rgb(240, 217, 182))
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
        })
        root.addView(TextView(this).apply {
            text = if (ruText) "Выберите игру" else "Choose a game"
            textSize = 15f
            setTextColor(Color.rgb(180, 170, 150))
            gravity = Gravity.CENTER
            setPadding(0, 0, 0, dp(10))
        })

        gameStatusViews.clear()
        for (game in Game.entries) {
            val card = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                background = GradientDrawable().apply {
                    setColor(Color.rgb(32, 30, 26))
                    setStroke(dp(1), Color.rgb(90, 82, 68))
                    cornerRadius = dp(6).toFloat()
                }
                setPadding(dp(14), dp(10), dp(14), dp(10))
            }
            val col = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
            col.addView(TextView(this).apply {
                text = game.title(ruText)
                textSize = 16f
                setTextColor(Color.rgb(240, 217, 182))
                typeface = Typeface.DEFAULT_BOLD
            })
            val st = TextView(this).apply {
                textSize = 12f
                setTextColor(Color.rgb(160, 160, 160))
                setPadding(0, dp(2), 0, 0)
            }
            col.addView(st)
            gameStatusViews[game] = st
            card.addView(col, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            val play = Button(this).apply {
                text = if (ruText) "Играть" else "Play"
                isAllCaps = false
                textSize = 15f
                setTextColor(Color.rgb(20, 20, 18))
                background = GradientDrawable().apply {
                    setColor(Color.rgb(214, 190, 145))
                    cornerRadius = dp(4).toFloat()
                }
                setPadding(dp(16), dp(5), dp(16), dp(5))
                setOnClickListener { onGameChosen(game) }
            }
            card.addView(play, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                leftMargin = dp(12)
            })
            root.addView(card, LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = dp(7)
            })
        }

        root.addView(TextView(this).apply {
            text = if (ruText) "Драйвер Vulkan" else "Vulkan driver"
            textSize = 15f
            setTextColor(Color.rgb(240, 217, 182))
            setPadding(0, dp(6), 0, dp(1))
        })
        driverStatusView = TextView(this).apply {
            textSize = 12f
            setTextColor(Color.rgb(160, 160, 160))
        }
        root.addView(driverStatusView)
        val drow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        driverButtons.clear()
        fun driverButton(label: String, click: () -> Unit) = Button(this).apply {
            text = label
            isAllCaps = false
            textSize = 13f
            setTextColor(Color.rgb(240, 217, 182))
            background = GradientDrawable().apply {
                setColor(Color.rgb(40, 38, 34))
                setStroke(dp(1), Color.rgb(120, 110, 90))
                cornerRadius = dp(4).toFloat()
            }
            setPadding(dp(14), dp(5), dp(14), dp(5))
            setOnClickListener { click() }
        }
        val upload = driverButton(if (ruText) "Загрузить драйвер" else "Load driver") { pickDriver() }
        val reset = driverButton(if (ruText) "Сбросить" else "Reset") { resetDriver() }
        driverButtons.add(upload)
        driverButtons.add(reset)
        drow.addView(upload, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { rightMargin = dp(10) })
        drow.addView(reset, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        root.addView(drow, LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(6) })
        root.addView(TextView(this).apply {
            text = if (ruText) "Общий пул: /storage/emulated/0/STALKER/drivers"
            else "Shared pool: /storage/emulated/0/STALKER/drivers"
            textSize = 11f
            setTextColor(Color.rgb(120, 120, 120))
            setPadding(0, dp(6), 0, dp(2))
        })
        root.addView(TextView(this).apply {
            text = if (ruText)
                "Сейвы, моды и журналы каждой игры лежат в /storage/emulated/0/STALKER/<игра>."
            else "Saves, mods and logs of each game live in /storage/emulated/0/STALKER/<game>."
            textSize = 11f
            setTextColor(Color.rgb(120, 120, 120))
        })

        setContentView(ScrollView(this).apply {
            isFillViewport = true
            setBackgroundColor(Color.rgb(18, 17, 15))
            addView(root)
        })
        refreshChooserStatuses()
        refreshDriverStatus()
    }

    private fun refreshChooserStatuses() {
        if (screen != SCREEN_CHOOSER) return
        val ruText = ru()
        for ((game, view) in gameStatusViews) {
            val root = game.root(this)
            val state = GameFiles(this, root, game).state()
            val packNeeded = runCatching { PackInstaller(this, root, game).needed() }.getOrDefault(false)
            val base = when (state) {
                GameFiles.State.OK ->
                    if (ruText) "Лицензионные архивы на месте (версия ${game.version})"
                    else "Licensed archives ready (version ${game.version})"
                GameFiles.State.OLD_VERSION ->
                    if (ruText) "Файлы игры устарели: нужна версия ${game.version}"
                    else "Game files are outdated: version ${game.version} required"
                GameFiles.State.MISSING ->
                    if (ruText) "Нужны лицензионные файлы игры версии ${game.version}"
                    else "Licensed game files version ${game.version} required"
            }
            view.text = base + if (packNeeded)
                (if (ruText) "\nДанные лаунчера будут распакованы при запуске" else "\nLauncher data will be unpacked on start")
            else ""
            view.setTextColor(if (state == GameFiles.State.OK) Color.rgb(140, 190, 120) else Color.rgb(190, 160, 110))
        }
    }

    private fun refreshDriverStatus() {
        if (screen != SCREEN_CHOOSER) return
        val ruText = ru()
        val view = driverStatusView ?: return
        val active = runCatching { DriverPool.resolveActive(this) }.getOrNull()
        view.text = when {
            driverBusy -> if (ruText) "Проверка и импорт драйвера..." else "Checking and importing driver..."
            active != null -> if (ruText) "Активен: ${active.name} (общий пул)" else "Active: ${active.name} (shared pool)"
            else -> if (ruText) "Системный Vulkan" else "System Vulkan"
        }
        val enabled = !driverBusy && !installing
        for (b in driverButtons) b.isEnabled = enabled
    }

    private fun onGameChosen(game: Game) {
        if (installing || driverBusy) return
        selectedGame = game
        autoSearched = false
        foundSource = null
        lastMissing = emptyList()
        LauncherLog.write("выбрана игра: ${game.id} (${game.titleRu})")
        StartupAccess.ensureGameFolders(game)
        val root = game.root(this)
        val installer = PackInstaller(this, root, game)
        LauncherLog.write("${game.id}: распаковка нужна: ${installer.needed()}")
        if (!installer.needed()) {
            preLaunchUpdate(game) { checkGameFiles(game) }
            return
        }
        showPackInstall(game, installer)
    }

    private fun showPackInstall(game: Game, installer: PackInstaller) {
        prepareGameScreen()
        status.text = if (ru()) "Подготовка данных игры\nЭто может занять несколько минут"
        else "Preparing game data\nThis may take a few minutes"
        if (installing) {
            status.text = if (ru()) "Распаковка уже идёт" else "Unpacking is already running"
            return
        }
        installing = true
        refreshDriverStatus()
        LauncherLog.write("распаковка ${game.id}: ${installer.bytesToWrite() shr 20} МБ в ${game.root(this)}")
        worker = Thread({
            try {
                var lastName = ""
                installer.install { p ->
                    if (p.name != lastName) {
                        lastName = p.name
                        LauncherLog.write("  ${p.name} (${p.doneBytes shr 20} / ${p.totalBytes shr 20} МБ)")
                    }
                    runOnUiThread {
                        if (screen != SCREEN_LOADING) return@runOnUiThread
                        bar.progress = if (p.totalBytes > 0) p.doneBytes.toFloat() / p.totalBytes else 1f
                        detail.text = "${p.doneBytes shr 20} / ${p.totalBytes shr 20} MB\n${p.name}"
                    }
                }
                LauncherLog.write("распаковка ${game.id} закончена")
                installing = false
                runOnUiThread {
                    if (selectedGame == game) checkGameFiles(game)
                }
            } catch (e: PackInstaller.NoSpaceException) {
                installing = false
                LauncherLog.write("${game.id}: нет места: нужно ${e.needBytes shr 20} МБ, свободно ${e.freeBytes shr 20} МБ")
                val need = (e.needBytes + (1L shl 30) - 1) shr 30
                runOnUiThread {
                    if (screen != SCREEN_LOADING) return@runOnUiThread
                    status.text = if (ru()) "Не хватает места: нужно ещё около $need ГБ свободной памяти.\nОсвободите место и запустите игру снова."
                    else "Not enough storage: about $need GB of free space is needed.\nFree some space and start the game again."
                    bar.progress = 0f
                }
            } catch (e: Exception) {
                installing = false
                LauncherLog.write("${game.id}: ошибка распаковки: ${android.util.Log.getStackTraceString(e)}")
                runOnUiThread {
                    if (screen != SCREEN_LOADING) return@runOnUiThread
                    status.text = (if (ru()) "Не удалось подготовить данные: " else "Could not prepare game data: ") +
                        (e.message ?: e.javaClass.simpleName) +
                        (if (ru()) "\nЗапустите игру снова -- распаковка продолжится." else "\nStart the game again to resume.")
                }
            }
        }, "pack-install").also { it.start() }
    }

    /**
     * Проверка обновления перед запуском игры (12.11). Показываем её только если данные игры уже распакованы и
     * архивы на месте: иначе установка патча поверх удалила бы ещё не распакованные данные из полного APK.
     * Окно -- обычное окно Android; «Позже» откладывает вопрос на сутки.
     */
    private fun preLaunchUpdate(game: Game, next: () -> Unit) {
        if (installing) return
        installing = true
        refreshDriverStatus()
        Thread({
            var show = false
            try {
                if (selectedGame == game && GameFiles(this, game.root(this), game).state() == GameFiles.State.OK)
                    show = SiteLink.checkNow(this, 3000, game)
            } catch (e: Exception) {
                LauncherLog.write("${game.id}: проверка обновления: $e")
            }
            LauncherLog.write("${game.id}: обновление перед запуском: ${if (show) "есть ${SiteLink.updateName}" else "нет"}")
            runOnUiThread {
                installing = false
                if (screen == SCREEN_CHOOSER) refreshDriverStatus()
                if (isFinishing) return@runOnUiThread
                if (selectedGame != game) return@runOnUiThread
                if (show) askUpdate(next) else next()
            }
        }, "prelaunch-update").start()
    }

    /**
     * Окно обновления: весь текст (версия, список изменений, вопрос) лежит в одном прокручиваемом блоке -- если он
     * не помещается в окно, его можно листать пальцем (14.11). Кнопки «Обновить» / «Позже» остаются снизу окна.
     */
    private fun updateView(ruText: Boolean): View {
        val density = resources.displayMetrics.density
        val pad = (24 * density).toInt()
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(pad, pad / 2, pad, pad / 2) }
        fun tv(s: String, sp: Float) = TextView(this).apply { text = s; textSize = sp }
        box.addView(tv(if (ruText) "Вышла новая версия: ${SiteLink.updateName} (${SiteLink.updateSizeMb} МБ)." else
            "A new version is available: ${SiteLink.updateName} (${SiteLink.updateSizeMb} MB).", 16f))
        val notes = SiteLink.updateNotes.trim()
        if (notes.isNotEmpty()) {
            box.addView(tv(if (ruText) "Что изменилось:" else "What's new:", 15f).apply { setPadding(0, pad / 2, 0, pad / 4) })
            box.addView(tv(notes, 14f))
        }
        box.addView(tv(if (ruText) "Патч установится поверх текущей версии, сохранения и данные игры останутся.\n\nОбновить сейчас?" else
            "The patch installs over the current version; saves and game data stay.\n\nUpdate now?", 15f).apply { setPadding(0, pad / 2, 0, 0) })
        return ScrollView(this).apply {
            isScrollbarFadingEnabled = false
            isVerticalScrollBarEnabled = true
            isFocusable = true
            addView(box)
        }
    }

    private fun askUpdate(next: () -> Unit) {
        val ruText = ru()
        AlertDialog.Builder(this)
            .setTitle(if (ruText) "Доступно обновление" else "Update available")
            .setView(updateView(ruText))
            .setCancelable(false)
            .setPositiveButton(if (ruText) "Обновить" else "Update") { _, _ -> downloadUpdate(next) }
            .setNegativeButton(if (ruText) "Позже" else "Later") { _, _ ->
                SiteLink.command(this, "later")
                next()
            }
            .show()
    }

    private fun downloadUpdate(next: () -> Unit) {
        val ruText = ru()
        val density = resources.displayMetrics.density
        val bar = android.widget.ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply { max = 1000 }
        val text = TextView(this).apply { textSize = 15f; setPadding(0, (8 * density).toInt(), 0, 0) }
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            val p = (24 * density).toInt()
            setPadding(p, p / 2, p, 0)
            addView(bar)
            addView(text)
        }
        val dialog = AlertDialog.Builder(this)
            .setTitle(if (ruText) "Обновление" else "Update")
            .setView(box)
            .setCancelable(false)
            .setNegativeButton(if (ruText) "Отмена" else "Cancel", null)
            .setPositiveButton(if (ruText) "Повторить" else "Retry", null)
            .setNeutralButton(if (ruText) "Скачать с Telegram" else "Download from Telegram", null)
            .create()
        var finished = false
        var speedT = 0L
        var speedDone = 0L
        var speed = 0.0
        val handler = Handler(Looper.getMainLooper())
        lateinit var tick: Runnable
        fun leave() {
            if (finished) return
            finished = true
            handler.removeCallbacks(tick)
            try { dialog.dismiss() } catch (_: Exception) {}
            next()
        }
        tick = Runnable {
            if (finished) return@Runnable
            when (SiteLink.updatePhase) {
                "down" -> {
                    dialog.getButton(AlertDialog.BUTTON_POSITIVE)?.visibility = View.GONE
                    dialog.getButton(AlertDialog.BUTTON_NEUTRAL)?.visibility = View.GONE
                    dialog.getButton(AlertDialog.BUTTON_NEGATIVE)?.text = if (ruText) "Отмена" else "Cancel"
                    val t = SiteLink.updateTotal
                    val done = SiteLink.updateDone
                    bar.progress = if (t > 0) (done * 1000 / t).toInt() else 0
                    // Скорость (сглаженная, по отсчётам не чаще раза в секунду) и оставшееся время (14.11).
                    val now = android.os.SystemClock.elapsedRealtime()
                    if (speedT == 0L) { speedT = now; speedDone = done }
                    else if (now - speedT >= 1000) {
                        val inst = (done - speedDone) * 1000.0 / (now - speedT)
                        speed = if (speed <= 0.0) inst else speed * 0.7 + inst * 0.3
                        speedT = now
                        speedDone = done
                    }
                    var line = (if (ruText) "Скачивание: " else "Downloading: ") + (done shr 20) + " / " + (t shr 20) + " " + (if (ruText) "МБ" else "MB")
                    if (speed > 1024.0) {
                        line += "\n" + String.format(Locale.US, "%.1f", speed / 1048576.0) + (if (ruText) " МБ/с" else " MB/s")
                        if (t > done) {
                            val sec = ((t - done) / speed).toLong().coerceAtLeast(1L)
                            val h = sec / 3600
                            val m = (sec % 3600) / 60
                            val s = sec % 60
                            val left = if (ruText) {
                                if (h > 0) "$h ч $m мин" else if (m > 0) "$m мин $s с" else "$s с"
                            } else {
                                if (h > 0) "${h} h ${m} min" else if (m > 0) "${m} min ${s} s" else "${s} s"
                            }
                            line += (if (ruText) ", осталось " else ", left ") + left
                        }
                    }
                    text.text = line
                }
                "inst" -> {
                    bar.progress = 1000
                    text.text = if (ruText) "Патч скачан. Подтвердите установку в окне Android." else "Patch downloaded. Confirm the installation in the Android window."
                    dialog.getButton(AlertDialog.BUTTON_NEGATIVE)?.text = if (ruText) "Не сейчас" else "Not now"
                }
                "pause", "net" -> {
                    // Загрузка не закрывается: встаёт на паузу и ждёт игрока, потом идёт с того же места (15.11).
                    val t = SiteLink.updateTotal
                    val done = SiteLink.updateDone
                    bar.progress = if (t > 0) (done * 1000 / t).toInt() else 0
                    val net = SiteLink.updatePhase == "net"
                    text.text = (if (ruText) {
                        if (net) "Пропало подключение к интернету. Проверьте сеть и нажмите «Повторить», загрузка продолжится с того же места."
                        else "Загрузка приостановлена. Нажмите кнопку «Продолжить», чтобы продолжить загрузку с того же места."
                    } else {
                        if (net) "The internet connection was lost. Check your network and press Retry; the download will continue from the same place."
                        else "The download has stopped. Press Resume to continue from the same place."
                    }) + "\n" + (done shr 20) + " / " + (t shr 20) + " " + (if (ruText) "МБ" else "MB")
                    dialog.getButton(AlertDialog.BUTTON_NEGATIVE)?.text = if (ruText) "Отмена" else "Cancel"
                    dialog.getButton(AlertDialog.BUTTON_NEUTRAL)?.visibility = View.GONE
                    dialog.getButton(AlertDialog.BUTTON_POSITIVE)?.apply {
                        this.text = if (net) (if (ruText) "Повторить" else "Retry") else (if (ruText) "Продолжить" else "Resume")
                        this.visibility = View.VISIBLE
                    }
                }
                "err" -> {
                    // Ошибку не гасим сразу: понятный текст и выбор -- скачать вручную с сайта или из Telegram, либо отмена (15.11).
                    text.text = (if (ruText) "Не удалось обновить.\n" else "Update failed.\n") + SiteLink.errText(ruText) + "\n\n" +
                        (if (ruText) "Скачайте обновление вручную: с сайта mobilestalker.ru или из Telegram-канала."
                         else "Download the update manually from the mobilestalker.ru website or the Telegram channel.")
                    dialog.getButton(AlertDialog.BUTTON_NEGATIVE)?.text = if (ruText) "Отмена" else "Cancel"
                    dialog.getButton(AlertDialog.BUTTON_NEUTRAL)?.visibility = View.VISIBLE
                    dialog.getButton(AlertDialog.BUTTON_POSITIVE)?.apply {
                        this.text = if (ruText) "Скачать с сайта" else "Download from website"
                        this.visibility = View.VISIBLE
                    }
                }
                "none" -> { leave(); return@Runnable }
            }
            handler.postDelayed(tick, 300)
        }
        dialog.show()
        fun openUrl(u: String) {
            try { startActivity(Intent(Intent.ACTION_VIEW, android.net.Uri.parse(u))) } catch (_: Exception) {}
        }
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).apply {
            this.visibility = View.GONE
            setOnClickListener {
                if (SiteLink.updatePhase == "err") {
                    openUrl("https://mobilestalker.ru/download/")
                } else {
                    this.visibility = View.GONE
                    speedT = 0L
                    speed = 0.0
                    SiteLink.command(this@LauncherActivity, "retry")
                }
            }
        }
        dialog.getButton(AlertDialog.BUTTON_NEUTRAL).apply {
            this.visibility = View.GONE
            setOnClickListener { openUrl("https://t.me/stalker_mobile_chat/135360") }
        }
        dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setOnClickListener {
            val ph = SiteLink.updatePhase
            if (ph == "down" || ph == "pause" || ph == "net") SiteLink.command(this, "cancel")
            else if (ph == "err") SiteLink.command(this, "ack")
            else SiteLink.command(this, "later")
            leave()
        }
        SiteLink.command(this, "start")
        handler.post(tick)
    }

    // ---------- Драйвер Vulkan ----------

    @Suppress("DEPRECATION")
    private fun pickDriver() {
        if (driverBusy || installing) return
        LauncherLog.write("нажата «Загрузить драйвер»")
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }
        try {
            startActivityForResult(intent, REQUEST_DRIVER)
        } catch (e: Exception) {
            LauncherLog.write("выбор драйвера не открылся: $e")
            Toast.makeText(this, if (ru()) "Не удалось открыть выбор файла" else "Could not open file picker",
                Toast.LENGTH_LONG).show()
        }
    }

    private fun importDriver(uri: android.net.Uri) {
        if (driverBusy) return
        driverBusy = true
        refreshDriverStatus()
        LauncherLog.write("импорт драйвера: $uri")
        Thread({
            val res = DriverPool.importFromUri(applicationContext, uri)
            runOnUiThread {
                driverBusy = false
                if (isFinishing) return@runOnUiThread
                if (res.ok) {
                    val name = res.active?.name ?: "driver"
                    LauncherLog.write("драйвер установлен: $name (${res.code})")
                    refreshDriverStatus()
                    Toast.makeText(this, if (ru()) "Драйвер установлен: $name" else "Driver installed: $name",
                        Toast.LENGTH_LONG).show()
                } else {
                    LauncherLog.write("ошибка импорта драйвера: ${res.code}: ${res.detail}")
                    refreshDriverStatus()
                    AlertDialog.Builder(this)
                        .setTitle(if (ru()) "Драйвер не установлен" else "Driver not installed")
                        .setMessage(driverErrorText(res))
                        .setPositiveButton(android.R.string.ok, null)
                        .show()
                }
            }
        }, "driver-import").start()
    }

    private fun driverErrorText(res: DriverPool.ImportResult): String {
        val ruText = ru()
        val base = if (ruText) when (res.code) {
            "zip_slip" -> "Архив содержит недопустимые пути файлов."
            "bad_zip" -> "Файл не является корректным zip-архивом."
            "no_arm64" -> "В архиве нет драйвера Vulkan для arm64 (libvulkan .so)."
            "too_big" -> "Архив слишком большой."
            "open", "io" -> "Не удалось сохранить драйвер в общий пул."
            else -> "Не удалось установить драйвер."
        } else when (res.code) {
            "zip_slip" -> "The archive contains unsafe file paths."
            "bad_zip" -> "The file is not a valid zip archive."
            "no_arm64" -> "The archive has no arm64 Vulkan driver (libvulkan .so)."
            "too_big" -> "The archive is too large."
            "open", "io" -> "Could not save the driver to the shared pool."
            else -> "Could not install the driver."
        }
        val detail = res.detail.trim()
        return if (detail.isEmpty()) base else base + "\n(" + detail.take(160) + ")"
    }

    private fun resetDriver() {
        if (driverBusy || installing) return
        DriverPool.resetToSystem(this)
        LauncherLog.write("драйвер сброшен: системный Vulkan")
        refreshDriverStatus()
        Toast.makeText(this, if (ru()) "Выбран системный Vulkan" else "System Vulkan selected", Toast.LENGTH_SHORT).show()
    }

    // ---------- Экран подготовки / файлов игры ----------

    private fun prepareGameScreen() {
        screen = SCREEN_LOADING
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        val density = resources.displayMetrics.density
        val pad = (32 * density).toInt()
        val font = BitmapFont(this)
        val layout = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setBackgroundColor(Color.BLACK)
            setPadding(pad, pad, pad, pad)
        }
        status = FontText(this, font, Color.rgb(240, 217, 182), 1.1f * density)
        bar = LoadingBar(this)
        detail = FontText(this, font, Color.rgb(128, 128, 128), 0.75f * density)
        layout.addView(status, LinearLayout.LayoutParams(-1, -2))
        val barWidth = maxOf((resources.displayMetrics.widthPixels * 0.4f).toInt(), (280 * density).toInt())
        layout.addView(bar, LinearLayout.LayoutParams(barWidth, -2).apply {
            topMargin = (24 * density).toInt()
        })
        layout.addView(detail, LinearLayout.LayoutParams(-1, -2).apply { topMargin = (12 * density).toInt() })
        buttons = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            visibility = View.GONE
        }
        layout.addView(buttons, LinearLayout.LayoutParams(-2, -2).apply { topMargin = (28 * density).toInt() })
        // Низкий экран в альбомной ориентации: подробности и кнопки не помещались, и «Обзор» оставалась за краем.
        val scroll = ScrollView(this).apply {
            setBackgroundColor(Color.BLACK)
            isFillViewport = true
            addView(layout, android.widget.FrameLayout.LayoutParams(-1, -2))
        }
        setContentView(scroll)
    }

    private fun showLoadingScreen() {
        prepareGameScreen()
        buttons.visibility = View.GONE
        bar.visibility = View.VISIBLE
        bar.progress = 0f
        detail.text = ""
    }

    private fun gameButton(label: String, onClick: () -> Unit) = Button(this).apply {
        text = label
        isAllCaps = false
        textSize = 18f
        setTextColor(Color.rgb(240, 217, 182))
        background = GradientDrawable().apply {
            setColor(Color.rgb(40, 38, 34))
            setStroke((2 * resources.displayMetrics.density).toInt(), Color.rgb(120, 110, 90))
            cornerRadius = 4 * resources.displayMetrics.density
        }
        val padH = (28 * resources.displayMetrics.density).toInt()
        val padV = (10 * resources.displayMetrics.density).toInt()
        setPadding(padH, padV, padH, padV)
        setOnClickListener { onClick() }
    }

    /**
     * Есть ли лицензионные архивы игры нужной версии. Патч без вшитых архивов раньше запускал движок, и тот падал;
     * теперь игрок видит, какие файлы нужны, и может выбрать папку с игрой («Обзор») или выйти.
     */
    private fun checkGameFiles(game: Game) {
        val files = GameFiles(this, game.root(this), game)
        val state = files.state()
        LauncherLog.write("архивы игры ${game.id}: $state")
        if (state == GameFiles.State.OK) {
            launchGame(game)
            return
        }
        askForGame(files, state, picked = false)
    }

    private fun askForGame(files: GameFiles, state: GameFiles.State, picked: Boolean) {
        prepareGameScreen()
        screen = SCREEN_FILES
        selectedGame = files.game
        val ruText = ru()
        val title = files.title(ruText)
        status.text = when {
            state == GameFiles.State.OLD_VERSION && ruText ->
                "Найдены файлы игры $title версии ниже ${files.version}.\nНужна версия ${files.version} -- обновите игру " +
                    "и выберите папку с новой версией."
            state == GameFiles.State.OLD_VERSION ->
                "The $title files found are older than version ${files.version}.\nVersion ${files.version} is required -- " +
                    "update the game and choose the folder with the new version."
            picked && ruText -> "В выбранной папке нет файлов игры $title.\nВыберите папку, где установлена игра версии ${files.version}."
            picked -> "The chosen folder has no $title files.\nChoose the folder where version ${files.version} is installed."
            ruText -> "Игре требуются лицензионные файлы игры $title версии ${files.version}.\n" +
                "Нажмите «Обзор» и выберите папку с установленной игрой."
            else -> "The game needs the licensed files of $title, version ${files.version}.\n" +
                "Press «Browse» and choose the folder where the game is installed."
        }
        val missing = if (picked) lastMissing else files.missingInResources()
        detail.text = files.folderHint(ruText) + when {
            state == GameFiles.State.OLD_VERSION -> (if (ruText) "\nНе хватает: " else "\nMissing: ") + files.patchHint()
            missing.isNotEmpty() && missing.size <= 8 -> (if (ruText) "\nНе хватает: " else "\nMissing: ") + missing.joinToString(", ")
            missing.isNotEmpty() -> (if (ruText) "\nНе хватает файлов: " else "\nMissing files: ") + missing.size
            else -> ""
        }
        bar.visibility = View.GONE
        buttons.removeAllViews()
        val margin = (12 * resources.displayMetrics.density).toInt()
        foundButton = gameButton("") { foundSource?.let { src -> copyFrom(files.game) { _ -> src } } }
        val showFound = foundSource != null
        foundButton.visibility = if (showFound) View.VISIBLE else View.GONE
        if (showFound) foundButton.text = if (ruText) "Копировать из найденной" else "Copy found game"
        buttons.addView(foundButton, LinearLayout.LayoutParams(-2, -2).apply { setMargins(margin, 0, margin, 0) })
        buttons.addView(gameButton(if (ruText) "Обзор" else "Browse") { browseForGame(files.game) },
            LinearLayout.LayoutParams(-2, -2).apply { setMargins(margin, 0, margin, 0) })
        buttons.addView(gameButton(if (ruText) "Назад" else "Back") {
            selectedGame = null
            showChooser()
        }, LinearLayout.LayoutParams(-2, -2).apply { setMargins(margin, 0, margin, 0) })
        buttons.visibility = View.VISIBLE
        if (!picked && !autoSearched) searchInstalled(files)
    }

    /**
     * Автопоиск установленной игры в памяти телефона и на карте: у части телефонов системный выбор папки не открывается
     * или игроки не знают, где лежит игра, а доступ ко всем файлам лаунчер уже имеет.
     */
    private fun searchInstalled(files: GameFiles) {
        autoSearched = true
        val game = files.game
        Thread({
            val found = try {
                files.findInstalled()
            } catch (e: Exception) {
                LauncherLog.write("автопоиск ${game.id}: ошибка $e")
                null
            }
            LauncherLog.write("автопоиск ${game.id}: ${found?.let { "${it.reader.label}: ${it.state}, архивов ${it.files.size}" } ?: "ничего"}")
            if (found == null) return@Thread
            if (found.state != GameFiles.State.OK) {
                lastMissing = found.missing
                return@Thread
            }
            foundSource = found
            runOnUiThread {
                if (selectedGame != game || screen != SCREEN_FILES) return@runOnUiThread
                foundButton.text = if (ru()) "Копировать из найденной" else "Copy found game"
                foundButton.visibility = View.VISIBLE
                detail.text = (if (ru()) "Найдена игра: " else "Game found: ") + found.label + "\n" + detail.text
            }
        }, "game-files-search").start()
    }

    @Suppress("DEPRECATION")
    private fun browseForGame(game: Game) {
        LauncherLog.write("${game.id}: нажата «Обзор»")
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).apply {
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_PREFIX_URI_PERMISSION)
        }
        // На части телефонов (урезанные прошивки, ТВ-приставки) системного выбора папки нет: раньше нажатие молча
        // ничего не делало. Тогда -- свой выбор папки по обычным файлам. Заранее resolveActivity не спрашиваем: с Android 11
        // он возвращает null и там, где выбор есть (приложение не видит чужие окна без <queries>).
        try {
            startActivityForResult(intent, REQUEST_TREE)
        } catch (e: ActivityNotFoundException) {
            LauncherLog.write("выбор папки не открылся: $e -- свой")
            browseInApp(Environment.getExternalStorageDirectory(), game)
        } catch (e: Exception) {
            LauncherLog.write("выбор папки: $e")
            browseInApp(Environment.getExternalStorageDirectory(), game)
        }
    }

    /** Свой выбор папки (запасной): список подпапок с переходом вглубь и «Выбрать эту папку». */
    private fun browseInApp(dir: File, game: Game) {
        val folders = GameFiles.listSafe(dir.absolutePath).filter { it.dir && !it.name.startsWith(".") }
            .sortedBy { it.name.lowercase(Locale.ROOT) }.map { File(it.key) }
        val parent = dir.parentFile?.takeIf { it.canRead() }
        val names = ArrayList<String>()
        val targets = ArrayList<File?>()
        if (parent != null) { names.add(".."); targets.add(parent) }
        for (f in folders) { names.add(f.name); targets.add(f) }
        val ruText = ru()
        AlertDialog.Builder(this)
            .setTitle(dir.absolutePath)
            .setItems(names.toTypedArray()) { _, which -> browseInApp(targets[which]!!, game) }
            .setPositiveButton(if (ruText) "Выбрать эту папку" else "Choose this folder") { _, _ ->
                LauncherLog.write("выбрана папка: ${dir.absolutePath}")
                copyFrom(game) { files -> files.scanFolder(dir) }
            }
            .setNegativeButton(if (ruText) "Отмена" else "Cancel", null)
            .show()
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQUEST_DRIVER) {
            val uri = if (resultCode == RESULT_OK) data?.data else null
            if (uri == null) {
                LauncherLog.write("драйвер не выбран (код $resultCode)")
                return
            }
            importDriver(uri)
            return
        }
        if (requestCode != REQUEST_TREE) return
        val game = selectedGame ?: return
        val tree = data?.data
        if (resultCode != RESULT_OK || tree == null) {
            // Раньше при отмене и при пустом ответе экран не менялся -- казалось, что кнопка ничего не делает.
            LauncherLog.write("папка не выбрана (код $resultCode)")
            if (::detail.isInitialized)
                detail.text = (if (ru()) "Папка не выбрана. Нажмите «Обзор» и выберите папку с игрой.\n"
                else "No folder was chosen. Press «Browse» and choose the game folder.\n") + detail.text
            return
        }
        LauncherLog.write("выбрана папка: $tree")
        copyFrom(game) { files -> files.scanTree(this, tree) }
    }

    private fun copyFrom(game: Game, find: (GameFiles) -> GameFiles.Source) {
        if (installing) return
        installing = true
        showLoadingScreen()
        status.text = if (ru()) "Поиск файлов игры..." else "Looking for the game files..."
        LauncherLog.write("${game.id}: поиск файлов игры")
        worker = Thread({
            val app = applicationContext
            val files = GameFiles(app, game.root(app), game)
            try {
                val source = find(files)
                LauncherLog.write("${game.id}: в папке: ${source.state}, архивов ${source.files.size}, ${source.totalBytes shr 20} МБ")
                if (source.state != GameFiles.State.OK) {
                    lastMissing = source.missing
                    LauncherLog.write("${game.id}: не хватает: ${source.missing.joinToString(", ")}")
                    installing = false
                    runOnUiThread {
                        if (selectedGame == game) askForGame(files, source.state, picked = true)
                    }
                    return@Thread
                }
                runOnUiThread {
                    if (screen == SCREEN_LOADING) {
                        status.text = if (ru()) "Копирование файлов игры\nЭто может занять несколько минут"
                        else "Copying the game files\nThis may take a few minutes"
                    }
                }
                var lastName = ""
                files.copy(source) { p ->
                    if (p.name != lastName) {
                        lastName = p.name
                        LauncherLog.write("  ${p.name} (${p.doneBytes shr 20} / ${p.totalBytes shr 20} МБ)")
                    }
                    runOnUiThread {
                        if (screen != SCREEN_LOADING) return@runOnUiThread
                        bar.progress = if (p.totalBytes > 0) p.doneBytes.toFloat() / p.totalBytes else 1f
                        detail.text = "${p.doneBytes shr 20} / ${p.totalBytes shr 20} MB\n${p.name}"
                    }
                }
                installing = false
                LauncherLog.write("${game.id}: копирование закончено")
                runOnUiThread { if (selectedGame == game) checkGameFiles(game) }
            } catch (e: GameFiles.NoSpaceException) {
                installing = false
                LauncherLog.write("${game.id}: нет места: нужно ${e.needBytes shr 20} МБ, свободно ${e.freeBytes shr 20} МБ")
                val need = (e.needBytes + (1L shl 30) - 1) shr 30
                runOnUiThread {
                    if (selectedGame == game) {
                        askForGame(files, GameFiles.State.MISSING, picked = false)
                        status.text = if (ru()) "Не хватает места: нужно около $need ГБ свободной памяти.\nОсвободите место и нажмите «Обзор» снова."
                        else "Not enough storage: about $need GB of free space is needed.\nFree some space and press «Browse» again."
                    }
                }
            } catch (e: Exception) {
                installing = false
                LauncherLog.write("${game.id}: ошибка копирования: ${android.util.Log.getStackTraceString(e)}")
                runOnUiThread {
                    if (selectedGame == game) {
                        askForGame(files, GameFiles.State.MISSING, picked = false)
                        status.text = (if (ru()) "Не удалось скопировать файлы: " else "Could not copy the files: ") +
                            (e.message ?: e.javaClass.simpleName)
                    }
                }
            }
        }, "game-files-copy").also { it.start() }
    }

    private fun launchGame(game: Game) {
        LauncherLog.write("запуск игры ${game.id}")
        // xrMPE убран из приложения (3.12): флаг, оставшийся от прежних сборок, стираем, чтобы режим не включился.
        File(game.root(this), "xrmpe_on").delete()
        DriverCrashGuard.beginSession(this, game)
        awaitingGameReturn = true
        // Лаунчер остаётся в back stack: после выхода из игры игрок снова попадает на этот экран.
        showChooser()
        try {
            startActivity(Intent(this, game.activityClass))
        } catch (e: Exception) {
            awaitingGameReturn = false
            DriverCrashGuard.clearSession(this)
            LauncherLog.write("не удалось запустить ${game.id}: $e")
            showChooser()
            AlertDialog.Builder(this)
                .setTitle(if (ru()) "Не удалось запустить игру" else "Could not start the game")
                .setMessage(e.message ?: e.javaClass.simpleName)
                .setPositiveButton(android.R.string.ok, null)
                .show()
        }
    }

    // Пока идёт распаковка/копирование, «Назад» не закрывает окно; с экрана файлов или ошибки возвращает к выбору.
    @Deprecated("Deprecated in Java")
    @Suppress("DEPRECATION")
    override fun onBackPressed() {
        if (installing) return
        if (screen == SCREEN_CHOOSER) {
            super.onBackPressed()
        } else {
            selectedGame = null
            showChooser()
        }
    }

    companion object {
        private const val SCREEN_NONE = 0
        private const val SCREEN_CHOOSER = 1
        private const val SCREEN_LOADING = 2
        private const val SCREEN_FILES = 3
        private const val REQUEST_TREE = 4107
        private const val REQUEST_DRIVER = 4108
    }
}

/** Растровый шрифт игры: атлас белых букв с прозрачностью (assets/loading/font.png) и координаты букв (font.ini, cp1251). */
private class BitmapFont(context: Context) {
    val atlas: Bitmap
    val height: Int
    private val glyphs = arrayOfNulls<IntArray>(256)
    private val cp1251: Charset = Charset.forName("windows-1251")
    private var correction = -1f

    init {
        atlas = context.assets.open("loading/font.png").use { BitmapFactory.decodeStream(it) }
        var h = 24
        context.assets.open("loading/font.ini").bufferedReader(Charsets.ISO_8859_1).forEachLine { line ->
            val eq = line.indexOf('=')
            if (eq < 0) return@forEachLine
            val key = line.substring(0, eq).trim()
            val value = line.substring(eq + 1).trim()
            when {
                key == "value" -> correction = value.toFloatOrNull() ?: correction
                key == "height" -> h = value.toIntOrNull() ?: h
                key.length == 3 && key.all { it.isDigit() } -> {
                    val p = value.split(',').mapNotNull { it.trim().toIntOrNull() }
                    if (p.size >= 4) glyphs[key.toInt()] = intArrayOf(p[0], p[1], p[2], p[3])
                }
            }
        }
        height = h
    }

    private fun code(ch: Char): Int = String(charArrayOf(ch)).toByteArray(cp1251)[0].toInt() and 0xFF

    /** Ширина кисти буквы с поправкой; 0 -- буквы в шрифте нет. */
    fun advance(ch: Char): Float {
        val g = glyphs[code(ch)] ?: return 0f
        return if (g[2] > g[0]) g[2] - g[0] + correction else 0f
    }

    fun width(text: String, scale: Float): Float = text.sumOf { advance(it).toDouble() }.toFloat() * scale

    fun draw(canvas: Canvas, text: String, x0: Float, y: Float, scale: Float, paint: Paint) {
        var x = x0
        val src = Rect()
        val dst = RectF()
        for (ch in text) {
            val g = glyphs[code(ch)] ?: continue
            if (g[2] <= g[0]) continue
            src.set(g[0], g[1], g[2], g[3])
            dst.set(x, y, x + (g[2] - g[0]) * scale, y + (g[3] - g[1]) * scale)
            canvas.drawBitmap(atlas, src, dst, paint)
            x += (g[2] - g[0] + correction) * scale
        }
    }
}

/** Текст шрифтом игры: по центру, с переносом по словам; не вошедшее в строку начало длинного слова срезается. */
private class FontText(context: Context, private val font: BitmapFont, color: Int, private val scale: Float) :
    View(context) {
    private val paint = Paint(Paint.FILTER_BITMAP_FLAG).apply {
        colorFilter = PorterDuffColorFilter(color, PorterDuff.Mode.SRC_IN)
    }
    private var lines: List<String> = emptyList()
    private var wrappedFor = -1

    var text: String = ""
        set(value) {
            field = value
            wrappedFor = -1
            requestLayout()
            invalidate()
        }

    private fun lineHeight(): Float = font.height * scale * 1.15f

    private fun wrap(width: Float): List<String> {
        val out = ArrayList<String>()
        for (paragraph in text.split('\n')) {
            var line = ""
            for (word in paragraph.split(' ')) {
                val candidate = if (line.isEmpty()) word else "$line $word"
                if (line.isNotEmpty() && font.width(candidate, scale) > width) {
                    out.add(line)
                    line = word
                } else {
                    line = candidate
                }
            }
            while (line.length > 1 && font.width(line, scale) > width) line = line.substring(1) // путь файла: оставляем конец
            out.add(line)
        }
        return out
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        lines = wrap(width.toFloat())
        wrappedFor = width
        setMeasuredDimension(width, (lines.size * lineHeight()).toInt() + 1)
    }

    override fun onDraw(canvas: Canvas) {
        if (wrappedFor != width) {
            lines = wrap(width.toFloat())
            wrappedFor = width
        }
        var y = 0f
        for (line in lines) {
            font.draw(canvas, line, (width - font.width(line, scale)) / 2f, y, scale, paint)
            y += lineHeight()
        }
    }
}

/** Полоса загрузки Зова Припяти: тёмная, с чёрточками; пройденная часть -- голубые чёрточки. */
private class LoadingBar(context: Context) : View(context) {
    private val track: Bitmap = context.assets.open("loading/bar_track.png").use { BitmapFactory.decodeStream(it) }
    private val fill: Bitmap = context.assets.open("loading/bar_fill.png").use { BitmapFactory.decodeStream(it) }
    private val paint = Paint() // без сглаживания: чёрточки остаются чёткими

    var progress: Float = 0f
        set(value) {
            field = value.coerceIn(0f, 1f)
            invalidate()
        }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        setMeasuredDimension(width, maxOf(width * track.height / track.width, 6))
    }

    override fun onDraw(canvas: Canvas) {
        canvas.drawBitmap(track, null, Rect(0, 0, width, height), paint)
        val done = (fill.width * progress).toInt()
        if (done > 0) {
            canvas.drawBitmap(fill, Rect(0, 0, done, fill.height), Rect(0, 0, (width * progress).toInt(), height), paint)
        }
    }
}
