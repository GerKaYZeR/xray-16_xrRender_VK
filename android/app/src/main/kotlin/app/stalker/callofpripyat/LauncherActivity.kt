package app.stalker.callofpripyat

import android.app.Activity
import android.app.AlertDialog
import android.app.Dialog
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
import android.graphics.drawable.ColorDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.TextUtils
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.Window
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.view.animation.DecelerateInterpolator
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.File
import java.nio.charset.Charset
import java.util.Locale

/**
 * Лаунчер 3-в-1 (ТЧ / ЧН / ЗП) в стиле UI классического КПК S.T.A.L.K.E.R. (референс 00310168.jpg).
 * Без аппаратного корпуса: весь экран отдан под сам интерфейс КПК — тёмные панели, стальные рамки,
 * янтарные акценты, нижняя панель вкладок «Игра // Обновления», кнопка драйвера Turnip / PanVK
 * рядом с часами и адаптивный масштаб под любые соотношения сторон.
 */
class LauncherActivity : Activity() {
    private lateinit var status: FontText
    private lateinit var bar: LoadingBar
    private lateinit var detail: FontText
    private lateinit var buttons: LinearLayout
    private lateinit var foundButton: PdaButton

    @Volatile
    private var worker: Thread? = null

    private fun ru(): Boolean = Locale.getDefault().language.let { it == "ru" || it == "uk" || it == "be" }

    private var screen = SCREEN_NONE
    private var activeTab = TAB_GAME
    private var selectedGameIndex = 0
    private var selectedGame: Game? = null
    private var awaitingGameReturn = false
    private var guardChecking = false
    private var driverBusy = false
    private var updateChecking = false
    private var updateCheckedOnce = false
    private var updateResult: SiteLink.UpdateCheckResult? = null
    private var cachedReleases: List<SiteLink.ReleaseEntry> = emptyList()
    private val handler = Handler(Looper.getMainLooper())

    private val gameCards = HashMap<Game, PdaGameCard>()
    private val gameArtworks = HashMap<Game, Bitmap?>()
    private var screenRoot: PdaScreenRoot? = null
    private var tabBar: PdaTabBar? = null
    private var tabContentHost: FrameLayout? = null
    private var gameTabView: View? = null
    private var updatesTabView: View? = null
    private var aboutTabView: View? = null
    private var converterTab: ConverterTab? = null

    // Элементы вкладки «Обновления»
    private var updStatusDot: View? = null
    private var updStatusText: TextView? = null
    private var updProgress: PdaProgressBar? = null
    private var updActionBtn: PdaButton? = null
    private var updChangelogList: LinearLayout? = null

    // Ждём доступа к файлам (StartupAccess).
    private var waitingAccess = false
    private var leftForAccess = false

    // Игра с ярлыка на рабочем столе (GameShortcut): ждёт доступа к файлам и разбора прошлого вылета.
    private var pendingShortcut: Game? = null
    private var pdaDialog: Dialog? = null
    private var updFixText: TextView? = null
    private var updFixBtn: PdaButton? = null

    @Volatile
    private var installing = false

    private var autoSearched = false
    @Volatile
    private var foundSource: GameFiles.Source? = null
    @Volatile
    private var lastMissing: List<String> = emptyList()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Не при восстановлении: интент тот же, а игрок ярлык второй раз не нажимал.
        if (savedInstanceState == null) pendingShortcut = GameShortcut.gameFrom(intent)
        if (pendingShortcut != null && !isTaskRoot) {
            // Лаунчер открывали не со значка, и Android положил новый экран поверх открытой игры. Возвращаем её.
            finish()
            return
        }
        applyFullscreen()
        LauncherLog.open(this)
        if (!StartupAccess.granted(this)) {
            LauncherLog.write("доступа к файлам нет -- спрашиваем")
            waitingAccess = true
            StartupAccess.ask(this)
            return
        }
        onAccessReady()
    }

    override fun onNewIntent(intent: Intent?) {
        super.onNewIntent(intent)
        // Запуск -- из onResume: там же разбирается возврат из прошлой игры.
        pendingShortcut = GameShortcut.gameFrom(intent)
    }

    private fun applyFullscreen() {
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false)
            // Не window.insetsController: до setContentView у окна ещё нет DecorView, и он падает с NPE.
            window.decorView.windowInsetsController?.let {
                it.hide(WindowInsets.Type.statusBars() or WindowInsets.Type.navigationBars())
                it.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = (
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    or View.SYSTEM_UI_FLAG_FULLSCREEN
                    or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    or View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                )
        }
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) applyFullscreen()
    }

    private fun onAccessReady() {
        LauncherLog.open(this)
        StartupAccess.grantedNow(this)
        cachedReleases = SiteLink.getCachedReleases(this)
        showChooser()
        HotFix.check(this)
        scheduleCrashGuardCheck(0L)
    }

    override fun onPause() {
        super.onPause()
        if (waitingAccess) leftForAccess = true
    }

    override fun onResume() {
        super.onResume()
        applyFullscreen()
        if (waitingAccess && leftForAccess) {
            leftForAccess = false
            accessAnswered(StartupAccess.granted(this))
            return
        }
        if (waitingAccess) return
        val returned = awaitingGameReturn
        if (awaitingGameReturn) {
            awaitingGameReturn = false
            selectedGame = null
            showChooser()
            scheduleCrashGuardCheck(1800L)
        } else if (screen == SCREEN_CHOOSER) {
            refreshChooserStatuses()
            refreshDriverStatus()
        }
        if (pendingShortcut != null && !returned) scheduleCrashGuardCheck(0L)
    }

    override fun onDestroy() {
        handler.removeCallbacksAndMessages(null)
        converterTab?.hidden()
        for (bmp in gameArtworks.values) {
            runCatching { bmp?.recycle() }
        }
        gameArtworks.clear()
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
            LauncherLog.open(this)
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
            val result = try { DriverCrashGuard.check(applicationContext) } catch (_: Throwable) { null }
            runOnUiThread {
                guardChecking = false
                if (result != null && !isFinishing) {
                    LauncherLog.write(
                        "crash-guard: драйвер ${result.driverName} отключён (${result.game.id})",
                    )
                    if (screen == SCREEN_CHOOSER) refreshDriverStatus()
                    showDriverRemovedDialog(result)
                } else {
                    openPendingShortcut()
                }
            }
        }, "driver-guard").start()
    }

    /**
     * Игра с ярлыка идёт тем же путём, что и касание карточки. Только после разбора прошлой сессии:
     * launchGame пишет новый маркер и стёр бы улики против драйвера.
     */
    private fun openPendingShortcut() {
        val game = pendingShortcut ?: return
        if (isFinishing) return
        pendingShortcut = null
        if (installing || driverBusy || pdaDialog?.isShowing == true) {
            LauncherLog.write("ярлык ${game.id}: лаунчер занят, игру не запускаем")
            return
        }
        LauncherLog.write("открыто с ярлыка: ${game.id}")
        selectedGameIndex = game.ordinal
        activeTab = TAB_GAME
        if (screen == SCREEN_CHOOSER) {
            switchTab(TAB_GAME, animate = false)
            syncCardSelection()
        } else {
            showChooser()
        }
        onGameChosen(game)
    }

    private fun showDriverRemovedDialog(result: DriverCrashGuard.Result) {
        val ruText = ru()
        val msg = if (ruText) {
            "${result.driverName} отключён (${result.game.titleRu}).\nVulkan → System."
        } else {
            "${result.driverName} was disabled (${result.game.titleEn}).\nVulkan → System."
        }
        showPdaMessageDialog(
            title = if (ruText) "ДРАЙВЕР ОТКЛЮЧЁН" else "DRIVER DISABLED",
            message = msg,
            accentColor = PdaPalette.RED,
            onClose = { openPendingShortcut() },
        )
    }

    // ---------- Общие вспомогательные ----------

    private fun dp(v: Int): Int = dpi(v.toFloat())

    private fun artworkFor(game: Game): Bitmap? {
        if (gameArtworks.containsKey(game)) return gameArtworks[game]
        val resId = when (game) {
            Game.SOC -> R.drawable.ic_game_soc
            Game.CS -> R.drawable.ic_game_cs
            Game.COP -> R.drawable.ic_game_cop
        }
        val bmp = runCatching { BitmapFactory.decodeResource(resources, resId) }.getOrNull()
        gameArtworks[game] = bmp
        return bmp
    }

    private fun installedVersionLabel(): String {
        val name = SiteLink.installedName(this).ifEmpty { "—" }
        val code = runCatching { SiteLink.installedCode(this) }.getOrDefault(0L)
        return if (code > 0L) "$name (#$code)" else name
    }

    private fun openUrl(u: String) {
        try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(u)))
        } catch (_: Exception) {
            Toast.makeText(this, if (ru()) "Не удалось открыть ссылку" else "Could not open link", Toast.LENGTH_SHORT).show()
        }
    }

    private fun createPdaDialog(title: String, accentColor: Int = PdaPalette.ACCENT, maxWidthDp: Float = 460f): Pair<Dialog, LinearLayout> {
        val dlg = Dialog(this)
        pdaDialog = dlg
        dlg.requestWindowFeature(Window.FEATURE_NO_TITLE)
        dlg.window?.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))

        val card = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = PdaPanelDrawable(
                this@LauncherActivity,
                topColor = Color.rgb(28, 29, 32),
                botColor = Color.rgb(17, 18, 20),
                borderColor = PdaPalette.BORDER_BRIGHT,
            )
        }
        val hdr = PdaHeaderBar(this).apply {
            this.title = title
            this.badgeColor = accentColor
        }
        card.addView(hdr, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(34)))

        val body = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(14), dp(12), dp(14), dp(12))
        }
        card.addView(body, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))

        dlg.setContentView(card)
        dlg.setOnShowListener {
            val dm = resources.displayMetrics
            val w = minOf((dm.widthPixels * 0.84f).toInt(), dpi(maxWidthDp))
            dlg.window?.setLayout(w, WindowManager.LayoutParams.WRAP_CONTENT)
        }
        return dlg to body
    }

    private fun showPdaMessageDialog(
        title: String,
        message: String,
        accentColor: Int = PdaPalette.ACCENT,
        onClose: (() -> Unit)? = null,
    ) {
        val (dlg, body) = createPdaDialog(title, accentColor, maxWidthDp = 420f)
        if (onClose != null) dlg.setOnDismissListener { onClose() }
        body.addView(TextView(this).apply {
            text = message
            textSize = 13f
            setTextColor(PdaPalette.TEXT_BRIGHT)
            typeface = Typeface.MONOSPACE
            setLineSpacing(dpf(2f), 1.05f)
        })
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
            setPadding(0, dp(12), 0, 0)
        }
        row.addView(PdaButton(this, "OK", PdaIcon.CHECK, PdaButton.Style.PRIMARY, minWidthDp = 88f, minHeightDp = 34f).apply {
            setOnClickListener { dlg.dismiss() }
        })
        body.addView(row)
        dlg.show()
    }

    private fun showPdaConfirm(title: String, message: String, yes: String, action: () -> Unit) {
        val (dlg, body) = createPdaDialog(title, PdaPalette.WARN, maxWidthDp = 420f)
        body.addView(TextView(this).apply {
            text = message
            textSize = 13f
            setTextColor(PdaPalette.TEXT_BRIGHT)
            setLineSpacing(dpf(2f), 1.05f)
        })
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
            setPadding(0, dp(12), 0, 0)
        }
        row.addView(pdaActionButton(if (ru()) "ОТМЕНА" else "CANCEL", PdaIcon.NONE, PdaButton.Style.SECONDARY) { dlg.dismiss() })
        row.addView(pdaActionButton(yes, PdaIcon.NONE, PdaButton.Style.PRIMARY) {
            dlg.dismiss()
            action()
        }, LinearLayout.LayoutParams(-2, -2).apply { leftMargin = dp(8) })
        body.addView(row)
        dlg.show()
    }

    // ---------- Главный экран лаунчера (UI КПК) ----------

    private fun showChooser() {
        screen = SCREEN_CHOOSER
        selectedGame = null
        autoSearched = false
        foundSource = null
        lastMissing = emptyList()
        val ruText = ru()

        val root = PdaScreenRoot(this)
        screenRoot = root

        val shell = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
        }

        // Верхняя полоса: подпись, вкладки и драйвер Turnip / PanVK
        val tbar = PdaTabBar(this).apply {
            tabs = if (ruText) listOf("Игра", "Обновления", "Конвертер", "О порте") else listOf("Game", "Updates", "Converter", "About")
            driverLabel = "Turnip / PanVK"
            onTabSelected = { idx -> switchTab(idx, animate = true) }
            onDriverClick = { showDriverDialog() }
        }
        tbar.prefix = "FFD@32-45"
        tabBar = tbar
        val barHeight = (resources.displayMetrics.heightPixels / resources.displayMetrics.density * 0.115f)
            .coerceIn(38f, 48f)
        shell.addView(tbar, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dpi(barHeight)))

        // Центральный контейнер вкладок
        val contentHost = FrameLayout(this)
        tabContentHost = contentHost
        shell.addView(
            contentHost,
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f).apply {
                topMargin = dp(5)
            },
        )

        val gView = buildGameTab()
        val uView = buildUpdatesTab(ruText)
        gameTabView = gView
        updatesTabView = uView
        val aView = buildAboutTab(ruText)
        aboutTabView = aView
        converterTab?.hidden()
        val conv = ConverterTab(this, ruText) { title, message, yes, action -> showPdaConfirm(title, message, yes, action) }
        converterTab = conv
        contentHost.addView(gView, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        contentHost.addView(uView, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        contentHost.addView(conv.view, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        contentHost.addView(aView, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))

        root.setScreenContent(shell)
        setContentView(root)

        switchTab(activeTab, animate = false)
        refreshChooserStatuses()
        refreshDriverStatus()
        refreshUpdatesUi()
        root.playBootSweep()
    }

    private fun switchTab(tab: Int, animate: Boolean) {
        val target = tab.coerceIn(TAB_GAME, TAB_ABOUT)
        val prev = activeTab
        activeTab = target
        tabBar?.activeTab = target
        tabBar?.title = SiteLink.installedName(this)

        val views = listOf(gameTabView ?: return, updatesTabView ?: return, converterTab?.view ?: return, aboutTabView ?: return)
        val incoming = views[target]
        for (v in views) {
            if (v !== incoming) {
                v.animate().cancel()
                v.visibility = View.GONE
            }
        }

        if (!animate || prev == target) {
            incoming.visibility = View.VISIBLE
            incoming.alpha = 1f
            incoming.translationX = 0f
        } else {
            val dir = if (target > prev) 1f else -1f
            val shift = dpf(18f)
            incoming.animate().cancel()
            incoming.visibility = View.VISIBLE
            incoming.alpha = 0f
            incoming.translationX = dir * shift
            incoming.animate()
                .alpha(1f)
                .translationX(0f)
                .setDuration(190L)
                .setInterpolator(DecelerateInterpolator())
                .start()
        }

        if (target == TAB_CONVERTER) converterTab?.shown() else converterTab?.hidden()
        if (target == TAB_UPDATES && !updateCheckedOnce && !updateChecking) {
            checkUpdatesFromGitHub()
        }
    }

    /** Вкладка «Игра»: выбор кампании 3-в-1 через иконки 1:1. */
    private fun buildGameTab(): View {
        val panel = FrameLayout(this).apply {
            background = PdaPanelDrawable(this@LauncherActivity)
            setPadding(dp(8), dp(8), dp(8), dp(8))
        }
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
        }
        gameCards.clear()
        val ruText = ru()
        val canPin = GameShortcut.supported(this)
        val games = Game.entries
        for (i in games.indices) {
            val game = games[i]
            val card = PdaGameCard(this, game, artworkFor(game)).apply {
                selectedState = (i == selectedGameIndex)
                setOnClickListener {
                    selectedGameIndex = i
                    syncCardSelection()
                    onGameChosen(game)
                }
            }
            gameCards[game] = card
            val lp = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1f).apply {
                if (i > 0) leftMargin = dp(6)
            }
            if (!canPin) {
                row.addView(card, lp)
                continue
            }
            val column = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                gravity = Gravity.CENTER_HORIZONTAL
            }
            column.addView(card, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
            column.addView(PdaButton(
                this,
                label = if (ruText) "ЯРЛЫК НА РАБОЧИЙ СТОЛ" else "ADD TO HOME SCREEN",
                style = PdaButton.Style.GHOST,
                textSp = 10.5f,
                minHeightDp = 32f,
                padHDp = 10f,
            ).apply {
                // Фокуса у кнопок КПК не видно, а выбор карточки с геймпада ведёт onKeyDown: пусть не перехватывает.
                isFocusable = false
                setOnClickListener { pinShortcut(game) }
            }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(32)).apply { topMargin = dp(4) })
            row.addView(column, lp)
        }
        panel.addView(row, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        return panel
    }

    private fun pinShortcut(game: Game) {
        if (GameShortcut.pin(this, game, artworkFor(game), ru())) return
        Toast.makeText(this, if (ru()) "Не удалось создать ярлык" else "Could not create shortcut", Toast.LENGTH_SHORT).show()
    }

    private fun syncCardSelection() {
        val games = Game.entries
        for (i in games.indices) {
            gameCards[games[i]]?.selectedState = (i == selectedGameIndex)
        }
    }

    /** Вкладка «Обновления»: двухколоночная вёрстка КПК (слева статус + кнопка, справа чейнджлог из GitHub). */
    private fun buildUpdatesTab(ruText: Boolean): View {
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
        }

        // Левая колонка: версия, статус, прогресс, кнопка проверки/обновления
        val left = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = PdaPanelDrawable(this@LauncherActivity)
            setPadding(dp(12), dp(12), dp(12), dp(12))
        }

        left.addView(TextView(this).apply {
            text = if (ruText) "ВЕРСИЯ" else "VERSION"
            textSize = 10f
            typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setTextColor(PdaPalette.TEXT_DIM)
        })
        left.addView(TextView(this).apply {
            text = installedVersionLabel()
            textSize = 12.5f
            typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setTextColor(PdaPalette.TEXT_BRIGHT)
            setPadding(0, dp(2), 0, dp(10))
            maxLines = 2
            ellipsize = TextUtils.TruncateAt.END
        })

        // Строка статуса с цветным LED
        val stRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, 0, 0, dp(8))
        }
        val dot = View(this).apply {
            background = android.graphics.drawable.GradientDrawable().apply {
                shape = android.graphics.drawable.GradientDrawable.OVAL
                setColor(PdaPalette.TEXT_DIM)
            }
        }
        updStatusDot = dot
        stRow.addView(dot, LinearLayout.LayoutParams(dp(8), dp(8)).apply { rightMargin = dp(7) })
        val stTxt = TextView(this).apply {
            textSize = 11.5f
            typeface = Typeface.MONOSPACE
            setTextColor(PdaPalette.CLOCK_TEXT)
            maxLines = 2
        }
        updStatusText = stTxt
        stRow.addView(stTxt, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        left.addView(stRow)

        val prog = PdaProgressBar(this).apply {
            visibility = View.INVISIBLE
        }
        updProgress = prog
        left.addView(prog, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(11)).apply {
            bottomMargin = dp(10)
        })

        // Правки без нового APK: строка и кнопка видны, только когда правки есть
        val fixText = TextView(this).apply {
            textSize = 11f
            typeface = Typeface.MONOSPACE
            setTextColor(PdaPalette.CLOCK_TEXT)
            maxLines = 2
        }
        updFixText = fixText
        left.addView(fixText)
        val fixBtn = PdaButton(this, style = PdaButton.Style.GHOST, textSp = 10.5f, minHeightDp = 30f, padHDp = 8f).apply {
            setOnClickListener {
                HotFix.loaded(this@LauncherActivity)?.let { HotFix.setOff(this@LauncherActivity, it, !HotFix.isOff(this@LauncherActivity, it)) }
                refreshFixUi()
            }
        }
        updFixBtn = fixBtn
        left.addView(fixBtn, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(30)).apply { topMargin = dp(4) })
        refreshFixUi()

        // Заполнитель, чтобы кнопки всегда были аккуратно прижаты к низу колонки
        left.addView(View(this), LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))

        val actionBtn = PdaButton(
            this,
            label = if (ruText) "ПРОВЕРИТЬ" else "CHECK",
            icon = PdaIcon.REFRESH,
            style = PdaButton.Style.PRIMARY,
            textSp = 11.5f,
            minHeightDp = 38f,
        ).apply {
            setOnClickListener { onUpdateActionClick() }
        }
        updActionBtn = actionBtn
        left.addView(actionBtn, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(38)).apply {
            bottomMargin = dp(7)
        })

        val ghBtn = PdaButton(
            this,
            label = "GitHub",
            icon = PdaIcon.GITHUB,
            style = PdaButton.Style.SECONDARY,
            textSp = 11f,
            minHeightDp = 34f,
        ).apply {
            setOnClickListener { openUrl(SiteLink.RELEASES_URL) }
        }
        left.addView(ghBtn, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(34)))

        root.addView(left, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 0.34f).apply {
            rightMargin = dp(6)
        })

        // Правая колонка: прокручиваемый Changelog из GitHub
        val right = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = PdaPanelDrawable(this@LauncherActivity)
            setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        right.addView(TextView(this).apply {
            text = "CHANGELOG"
            textSize = 10f
            typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setTextColor(PdaPalette.ACCENT)
            setPadding(dp(2), 0, 0, dp(6))
        })

        val clList = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
        }
        updChangelogList = clList
        val scroll = ScrollView(this).apply {
            isVerticalScrollBarEnabled = true
            isScrollbarFadingEnabled = false
            addView(clList, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT))
        }
        right.addView(scroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))

        root.addView(right, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 0.66f))
        return root
    }

    /** Вкладка «О порте»: слева разработчики со ссылками, справа -- благодарность тестерам. */
    private fun buildAboutTab(ruText: Boolean): View {
        val root = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }

        fun text(value: String, size: Float, color: Int, bold: Boolean = false, top: Int = 0) = TextView(this).apply {
            text = value
            textSize = size
            setTextColor(color)
            typeface = Typeface.create(Typeface.SANS_SERIF, if (bold) Typeface.BOLD else Typeface.NORMAL)
            setLineSpacing(dpf(2f), 1f)
            setPadding(0, dp(top), 0, 0)
        }
        fun column(weight: Float, gap: Int): LinearLayout {
            val body = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(dp(14), dp(10), dp(14), dp(12))
            }
            val scroll = ScrollView(this).apply {
                background = PdaPanelDrawable(this@LauncherActivity)
                addView(body, FrameLayout.LayoutParams(-1, -2))
            }
            root.addView(scroll, LinearLayout.LayoutParams(0, -1, weight).apply { rightMargin = dp(gap) })
            return body
        }
        fun link(label: String, icon: PdaIcon, url: String) =
            PdaButton(this, label, icon, PdaButton.Style.SECONDARY, textSp = 13f, minHeightDp = 38f).apply {
                setOnClickListener { openUrl(url) }
            }

        val left = column(0.56f, 6)
        left.addView(text(if (ruText) "РАЗРАБОТЧИКИ" else "DEVELOPERS", 13f, PdaPalette.ACCENT, bold = true))
        fun developer(role: String, vararg links: PdaButton) {
            left.addView(text(role, 13f, PdaPalette.TEXT_BRIGHT, top = 10))
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                setPadding(0, dp(4), 0, 0)
            }
            for (b in links) row.addView(b, LinearLayout.LayoutParams(-2, -2).apply { rightMargin = dp(6) })
            left.addView(row)
        }
        developer(
            if (ruText) "Рендер Vulkan и идея" else "Vulkan renderer and the idea",
            link("@NXVVision", PdaIcon.EXTERNAL, "https://t.me/NXVVision"),
        )
        developer(
            if (ruText) "Оптимизация и правки движка" else "Optimization and engine fixes",
            link("@Storm911_1", PdaIcon.EXTERNAL, "https://t.me/Storm911_1"),
        )
        developer(
            if (ruText) "Оптимизация и правки движка" else "Optimization and engine fixes",
            link("GerKaYZeR", PdaIcon.GITHUB, "https://github.com/GerKaYZeR/xray-16_xrRender_VK"),
        )

        left.addView(text(if (ruText) "КАНАЛ ПРОЕКТА" else "PROJECT CHANNEL", 13f, PdaPalette.ACCENT, bold = true, top = 14))
        left.addView(
            link("Mobile S.T.A.L.K.E.R.", PdaIcon.EXTERNAL, "https://t.me/mobile_stalker"),
            LinearLayout.LayoutParams(-2, -2).apply { topMargin = dp(6) },
        )

        val right = column(0.44f, 0)
        right.addView(text(if (ruText) "ОТДЕЛЬНАЯ БЛАГОДАРНОСТЬ ТЕСТЕРАМ" else "SPECIAL THANKS TO THE TESTERS", 13f, PdaPalette.ACCENT, bold = true))
        right.addView(text(TESTERS.joinToString(", "), 13f, PdaPalette.TEXT_BRIGHT, top = 8))
        return root
    }

    private fun refreshChooserStatuses() {
        if (screen != SCREEN_CHOOSER) return
        val ruText = ru()
        for ((game, card) in gameCards) {
            val root = game.root(this)
            val state = GameFiles(this, root, game).state()
            val packNeeded = runCatching { PackInstaller(this, root, game).needed() }.getOrDefault(false)
            when {
                state == GameFiles.State.OK && !packNeeded -> {
                    card.badgeState = PdaGameCard.BadgeState.READY
                    card.badgeLabel = "OK"
                }
                state == GameFiles.State.OK && packNeeded -> {
                    card.badgeState = PdaGameCard.BadgeState.PACK_NEEDED
                    card.badgeLabel = if (ruText) "ПАК" else "PACK"
                }
                else -> {
                    card.badgeState = PdaGameCard.BadgeState.MISSING
                    card.badgeLabel = if (ruText) "ФАЙЛЫ" else "FILES"
                }
            }
        }
    }

    private fun refreshDriverStatus() {
        if (screen != SCREEN_CHOOSER) return
        val tbar = tabBar ?: return
        val active = runCatching { DriverPool.resolveActive(this) }.getOrNull()
        tbar.driverLabel = "Turnip / PanVK"
        tbar.driverDotColor = when {
            driverBusy -> PdaPalette.WARN
            active != null -> PdaPalette.GREEN
            else -> PdaPalette.TEXT_DIM
        }
    }

    // ---------- Обновления и Changelog (GitHub) ----------

    private fun onUpdateActionClick() {
        if (updateChecking || installing) return
        val res = updateResult
        if (res != null && res.status == SiteLink.CheckStatus.UPDATE_AVAILABLE && SiteLink.updatePhase == "avail") {
            askUpdate { refreshUpdatesUi() }
        } else {
            checkUpdatesFromGitHub()
        }
    }

    private fun refreshFixUi() {
        val l = HotFix.loaded(this)
        val ruText = ru()
        val off = l != null && HotFix.isOff(this, l)
        updFixText?.apply {
            visibility = if (l == null) View.GONE else View.VISIBLE
            text = when {
                l == null -> ""
                off -> if (ruText) "Правки ${l.number} убраны" else "Fixes ${l.number} removed"
                else -> if (ruText) "Правки ${l.number} от ${l.date}" else "Fixes ${l.number}, ${l.date}"
            }
        }
        updFixBtn?.apply {
            visibility = if (l == null) View.GONE else View.VISIBLE
            label = if (off) (if (ruText) "ВЕРНУТЬ ПРАВКИ" else "RESTORE FIXES") else (if (ruText) "УБРАТЬ ПРАВКИ" else "REMOVE FIXES")
        }
    }

    private fun checkUpdatesFromGitHub() {
        if (updateChecking) return
        HotFix.check(this, force = true) { runOnUiThread { if (!isFinishing) refreshFixUi() } }
        updateChecking = true
        updateCheckedOnce = true
        refreshUpdatesUi()
        Thread({
            val res = try {
                SiteLink.checkUpdatesAndChangelog(applicationContext, timeoutMs = 8000)
            } catch (_: Exception) {
                SiteLink.UpdateCheckResult(SiteLink.CheckStatus.ERROR, cachedReleases)
            }
            runOnUiThread {
                updateChecking = false
                updateResult = res
                if (res.releases.isNotEmpty()) cachedReleases = res.releases
                if (isFinishing) return@runOnUiThread
                refreshUpdatesUi()
            }
        }, "github-updates").start()
    }

    private fun refreshUpdatesUi() {
        val ruText = ru()
        val hasAvail = updateResult?.status == SiteLink.CheckStatus.UPDATE_AVAILABLE && SiteLink.updatePhase == "avail"
        tabBar?.updateDotVisible = hasAvail

        val dot = updStatusDot
        val stTxt = updStatusText
        val prog = updProgress
        val btn = updActionBtn

        val (dotCol, labelText) = when {
            updateChecking -> Pair(PdaPalette.CYAN, if (ruText) "Проверка GitHub..." else "Checking GitHub...")
            hasAvail -> {
                val nm = updateResult?.updateName.orEmpty()
                val mb = updateResult?.updateSizeMb ?: 0L
                val sz = if (mb > 0L) " ($mb MB)" else ""
                Pair(PdaPalette.GREEN, (if (ruText) "Доступно: " else "Available: ") + nm + sz)
            }
            updateResult?.status == SiteLink.CheckStatus.UP_TO_DATE ->
                Pair(PdaPalette.GREEN, if (ruText) "Актуальная версия" else "Up to date")
            updateResult?.status == SiteLink.CheckStatus.NO_NETWORK ->
                Pair(PdaPalette.WARN, if (ruText) "Нет сети" else "No network")
            updateResult?.status == SiteLink.CheckStatus.ERROR ->
                Pair(PdaPalette.RED, if (ruText) "Ошибка GitHub" else "GitHub error")
            else ->
                Pair(PdaPalette.TEXT_DIM, if (ruText) "Нажмите «Проверить»" else "Tap Check")
        }

        (dot?.background as? android.graphics.drawable.GradientDrawable)?.setColor(dotCol)
        stTxt?.text = labelText
        stTxt?.setTextColor(if (dotCol == PdaPalette.TEXT_DIM) PdaPalette.CLOCK_TEXT else PdaPalette.TEXT_BRIGHT)

        prog?.let {
            if (updateChecking) {
                it.visibility = View.VISIBLE
                it.accentColor = PdaPalette.CYAN
                it.indeterminate = true
            } else {
                it.indeterminate = false
                it.visibility = View.INVISIBLE
            }
        }

        btn?.let {
            it.busy = updateChecking
            it.isEnabled = !updateChecking && !installing
            if (hasAvail) {
                it.label = if (ruText) "ОБНОВИТЬ" else "UPDATE"
                it.icon = PdaIcon.DOWNLOAD
                it.style = PdaButton.Style.PRIMARY
                it.shimmer = true
            } else {
                it.label = if (ruText) "ПРОВЕРИТЬ" else "CHECK"
                it.icon = PdaIcon.REFRESH
                it.style = if (updateResult == null) PdaButton.Style.PRIMARY else PdaButton.Style.SECONDARY
                it.shimmer = false
            }
        }

        renderChangelog(ruText)
    }

    private fun renderChangelog(ruText: Boolean) {
        val list = updChangelogList ?: return
        list.removeAllViews()
        val items = cachedReleases
        if (items.isEmpty()) {
            list.addView(TextView(this).apply {
                text = when {
                    updateChecking -> if (ruText) "Загрузка..." else "Loading..."
                    updateResult?.status == SiteLink.CheckStatus.NO_NETWORK -> if (ruText) "Нет сети" else "No network"
                    else -> "—"
                }
                textSize = 12f
                typeface = Typeface.MONOSPACE
                setTextColor(PdaPalette.TEXT_DIM)
                setPadding(dp(4), dp(8), dp(4), dp(8))
            })
            return
        }

        for (i in items.indices) {
            val rel = items[i]
            val isTop = i == 0
            val card = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                background = PdaPanelDrawable(
                    this@LauncherActivity,
                    topColor = if (isTop) Color.rgb(30, 32, 31) else Color.rgb(21, 24, 26),
                    botColor = Color.rgb(15, 17, 19),
                    borderColor = if (isTop) PdaPalette.ACCENT else PdaPalette.BORDER_DIM,
                )
                setPadding(dp(10), dp(7), dp(10), dp(8))
                setOnClickListener { openUrl(rel.url) }
            }

            val topRow = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            topRow.addView(TextView(this).apply {
                text = rel.name.ifEmpty { rel.tag }
                textSize = 11.5f
                typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
                setTextColor(if (isTop) PdaPalette.ACCENT else PdaPalette.TEXT_BRIGHT)
                maxLines = 1
                ellipsize = TextUtils.TruncateAt.END
            }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            if (rel.date.isNotEmpty()) {
                topRow.addView(TextView(this).apply {
                    text = rel.date
                    textSize = 9.5f
                    typeface = Typeface.MONOSPACE
                    setTextColor(PdaPalette.TEXT_DIM)
                    setPadding(dp(8), 0, 0, 0)
                })
            }
            card.addView(topRow)

            if (rel.body.isNotBlank()) {
                card.addView(ReleaseNotes.view(this, rel.body, 10.5f).apply { setPadding(0, dp(4), 0, 0) })
            }

            list.addView(card, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = dp(6)
            })
        }
    }

    // ---------- Драйвер Vulkan (Turnip / PanVK) ----------

    private fun showDriverDialog() {
        if (driverBusy || installing) return
        val ruText = ru()
        val active = runCatching { DriverPool.resolveActive(this) }.getOrNull()
        val poolFiles = runCatching { DriverPool.poolZips().sortedByDescending { it.lastModified() } }.getOrDefault(emptyList())

        val (dlg, body) = createPdaDialog("TURNIP / PANVK", if (active != null) PdaPalette.GREEN else PdaPalette.ACCENT, maxWidthDp = 470f)

        // Текущий активный драйвер
        val curRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = PdaPanelDrawable(
                this@LauncherActivity,
                topColor = Color.rgb(20, 23, 25),
                botColor = Color.rgb(15, 17, 19),
                borderColor = if (active != null) PdaPalette.GREEN else PdaPalette.BORDER,
            )
            setPadding(dp(10), dp(8), dp(10), dp(8))
        }
        val led = View(this).apply {
            background = android.graphics.drawable.GradientDrawable().apply {
                shape = android.graphics.drawable.GradientDrawable.OVAL
                setColor(if (active != null) PdaPalette.GREEN else PdaPalette.TEXT_DIM)
            }
        }
        curRow.addView(led, LinearLayout.LayoutParams(dp(8), dp(8)).apply { rightMargin = dp(8) })
        curRow.addView(TextView(this).apply {
            text = active?.name ?: "System Vulkan"
            textSize = 12f
            typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setTextColor(PdaPalette.TEXT_BRIGHT)
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.MIDDLE
        }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        body.addView(curRow, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
            bottomMargin = dp(10)
        })

        // Быстрый выбор уже скачанных zip из STALKER/drivers
        if (poolFiles.isNotEmpty()) {
            val poolBox = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
            val scroll = ScrollView(this)
            for (f in poolFiles.take(8)) {
                val isCur = active?.file?.absolutePath == f.absolutePath
                val item = PdaButton(
                    this,
                    label = f.name,
                    icon = if (isCur) PdaIcon.CHECK else PdaIcon.DRIVER,
                    style = if (isCur) PdaButton.Style.PRIMARY else PdaButton.Style.GHOST,
                    textSp = 10.5f,
                    minHeightDp = 32f,
                ).apply {
                    dotColor = if (isCur) PdaPalette.GREEN else 0
                    setOnClickListener {
                        dlg.dismiss()
                        activatePoolDriver(f)
                    }
                }
                poolBox.addView(item, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(32)).apply {
                    bottomMargin = dp(4)
                })
            }
            scroll.addView(poolBox)
            val maxH = minOf(dp(118), poolFiles.size * dp(36))
            body.addView(scroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, maxH).apply {
                bottomMargin = dp(8)
            })
        }

        // Основные кнопки: Импорт .zip и Сброс
        val mainRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
        }
        mainRow.addView(PdaButton(
            this,
            label = if (ruText) "ЗАГРУЗИТЬ .ZIP" else "LOAD .ZIP",
            icon = PdaIcon.FOLDER,
            style = PdaButton.Style.PRIMARY,
            textSp = 11f,
            minHeightDp = 36f,
        ).apply {
            setOnClickListener {
                dlg.dismiss()
                pickDriver()
            }
        }, LinearLayout.LayoutParams(0, dp(36), 1f).apply { rightMargin = dp(6) })

        mainRow.addView(PdaButton(
            this,
            label = if (ruText) "СБРОСИТЬ" else "RESET",
            icon = PdaIcon.RESET,
            style = PdaButton.Style.SECONDARY,
            textSp = 11f,
            minHeightDp = 36f,
        ).apply {
            isEnabled = active != null
            setOnClickListener {
                dlg.dismiss()
                resetDriver()
            }
        }, LinearLayout.LayoutParams(0, dp(36), 0.75f))
        body.addView(mainRow, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
            bottomMargin = dp(8)
        })

        // Ссылки на релизы Turnip (Adreno) и PanVK (Mali)
        val linkRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
        }
        linkRow.addView(PdaButton(
            this,
            label = "Turnip",
            icon = PdaIcon.EXTERNAL,
            style = PdaButton.Style.GHOST,
            textSp = 10.5f,
            minHeightDp = 32f,
        ).apply {
            setOnClickListener { openUrl(TURNIP_RELEASES_URL) }
        }, LinearLayout.LayoutParams(0, dp(32), 1f).apply { rightMargin = dp(6) })

        linkRow.addView(PdaButton(
            this,
            label = "PanVK",
            icon = PdaIcon.EXTERNAL,
            style = PdaButton.Style.GHOST,
            textSp = 10.5f,
            minHeightDp = 32f,
        ).apply {
            setOnClickListener { openUrl(PANVK_RELEASES_URL) }
        }, LinearLayout.LayoutParams(0, dp(32), 1f).apply { rightMargin = dp(6) })

        linkRow.addView(PdaButton(
            this,
            label = if (ruText) "ЗАКРЫТЬ" else "CLOSE",
            style = PdaButton.Style.GHOST,
            textSp = 10.5f,
            minHeightDp = 32f,
        ).apply {
            setOnClickListener { dlg.dismiss() }
        }, LinearLayout.LayoutParams(0, dp(32), 0.85f))

        body.addView(linkRow)
        dlg.show()
    }

    private fun activatePoolDriver(file: File) {
        if (driverBusy) return
        driverBusy = true
        refreshDriverStatus()
        Thread({
            val res = DriverPool.activatePoolFile(applicationContext, file)
            runOnUiThread {
                driverBusy = false
                if (isFinishing) return@runOnUiThread
                refreshDriverStatus()
                if (res.ok) {
                    val name = res.active?.name ?: file.name
                    Toast.makeText(this, name, Toast.LENGTH_SHORT).show()
                } else {
                    showPdaMessageDialog(
                        title = if (ru()) "ДРАЙВЕР НЕ УСТАНОВЛЕН" else "DRIVER ERROR",
                        message = driverErrorText(res),
                        accentColor = PdaPalette.RED,
                    )
                }
            }
        }, "driver-pool-select").start()
    }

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
            Toast.makeText(
                this,
                if (ru()) "Не удалось открыть выбор файла" else "Could not open file picker",
                Toast.LENGTH_LONG,
            ).show()
        }
    }

    private fun importDriver(uri: Uri) {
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
                    Toast.makeText(this, name, Toast.LENGTH_SHORT).show()
                } else {
                    LauncherLog.write("ошибка импорта драйвера: ${res.code}: ${res.detail}")
                    refreshDriverStatus()
                    showPdaMessageDialog(
                        title = if (ru()) "ДРАЙВЕР НЕ УСТАНОВЛЕН" else "DRIVER NOT INSTALLED",
                        message = driverErrorText(res),
                        accentColor = PdaPalette.RED,
                    )
                }
            }
        }, "driver-import").start()
    }

    private fun driverErrorText(res: DriverPool.ImportResult): String {
        val ruText = ru()
        val base = if (ruText) when (res.code) {
            "zip_slip" -> "Недопустимые пути в архиве."
            "bad_zip" -> "Некорректный zip-архив."
            "no_arm64" -> "Нет arm64 Vulkan .so."
            "too_big" -> "Архив слишком большой."
            "open", "io" -> "Ошибка записи в STALKER/drivers."
            else -> "Ошибка установки драйвера."
        } else when (res.code) {
            "zip_slip" -> "Unsafe paths in archive."
            "bad_zip" -> "Invalid zip archive."
            "no_arm64" -> "No arm64 Vulkan .so found."
            "too_big" -> "Archive is too large."
            "open", "io" -> "Could not write to STALKER/drivers."
            else -> "Driver install failed."
        }
        val d = res.detail.trim()
        return if (d.isEmpty()) base else "$base\n(${d.take(140)})"
    }

    private fun resetDriver() {
        if (driverBusy || installing) return
        DriverPool.resetToSystem(this)
        LauncherLog.write("драйвер сброшен: системный Vulkan")
        refreshDriverStatus()
        Toast.makeText(this, "System Vulkan", Toast.LENGTH_SHORT).show()
    }

    // ---------- Подготовка игры и запуск ----------

    private fun onGameChosen(game: Game) {
        if (installing || driverBusy) return
        if (Converter.busy()) {
            // Перевод меняет архивы и занимает все ядра: играть при нём нельзя.
            pendingShortcut = null
            showPdaConfirm(
                if (ru()) "ИДЁТ ПЕРЕВОД ТЕКСТУР" else "CONVERTING TEXTURES",
                if (ru()) "Играть можно будет, когда конвертер закончит. Его можно и остановить: готовое сохранится."
                else "You can play once the converter is done. You can also stop it: finished files are kept.",
                if (ru()) "КОНВЕРТЕР" else "CONVERTER",
            ) { switchTab(TAB_CONVERTER, animate = true) }
            return
        }
        Converter.recover(this, game)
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
        prepareGameScreen(if (ru()) "ПОДГОТОВКА" else "PREPARING")
        status.text = if (ru()) "Подготовка данных игры" else "Preparing game data"
        if (installing) return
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
                runOnUiThread { if (selectedGame == game) checkGameFiles(game) }
            } catch (e: PackInstaller.NoSpaceException) {
                installing = false
                val need = (e.needBytes + (1L shl 30) - 1) shr 30
                runOnUiThread {
                    if (screen != SCREEN_LOADING) return@runOnUiThread
                    status.text = if (ru()) "Нужно ещё ~$need ГБ свободной памяти" else "~$need GB more free space required"
                    bar.progress = 0f
                }
            } catch (e: Exception) {
                installing = false
                LauncherLog.write("${game.id}: ошибка распаковки: ${android.util.Log.getStackTraceString(e)}")
                runOnUiThread {
                    if (screen != SCREEN_LOADING) return@runOnUiThread
                    status.text = (if (ru()) "Ошибка: " else "Error: ") + (e.message ?: e.javaClass.simpleName)
                }
            }
        }, "pack-install").also { it.start() }
    }

    private fun preLaunchUpdate(game: Game, next: () -> Unit) {
        if (installing) return
        installing = true
        refreshDriverStatus()
        Thread({
            var show = false
            applyHotfix(game)
            try {
                if (selectedGame == game && GameFiles(this, game.root(this), game).state() == GameFiles.State.OK) {
                    show = SiteLink.checkNow(this, 3000, game)
                }
            } catch (e: Exception) {
                LauncherLog.write("${game.id}: проверка обновления: $e")
            }
            LauncherLog.write("${game.id}: обновление перед запуском: ${if (show) "есть ${SiteLink.updateName}" else "нет"}")
            runOnUiThread {
                installing = false
                if (screen == SCREEN_CHOOSER) refreshDriverStatus()
                if (isFinishing || selectedGame != game) return@runOnUiThread
                if (show) askUpdate(next) else next()
            }
        }, "prelaunch-update").start()
    }

    /** Правки без нового APK: молча, перед стартом. Открытой игре файлы не меняем -- встанут в следующий раз. */
    private fun applyHotfix(game: Game) {
        try {
            val am = getSystemService(ACTIVITY_SERVICE) as android.app.ActivityManager
            if (am.runningAppProcesses.orEmpty().any { it.processName == "$packageName:${game.id}" }) return
            synchronized(HotFix.lock) {
                val n = PackInstaller(this, game.root(this), game).applyHotfix()
                if (n > 0) LauncherLog.write("${game.id}: файлов изменено правками: $n${HotFix.label(this)}")
            }
        } catch (e: Exception) {
            LauncherLog.write("${game.id}: правки не встали: $e")
        }
    }

    private fun askUpdate(next: () -> Unit) {
        val ruText = ru()
        val (dlg, body) = createPdaDialog(
            title = if (ruText) "ДОСТУПНО ОБНОВЛЕНИЕ" else "UPDATE AVAILABLE",
            accentColor = PdaPalette.GREEN,
            maxWidthDp = 480f,
        )
        dlg.setCancelable(false)

        body.addView(TextView(this).apply {
            text = "${SiteLink.updateName}  (${SiteLink.updateSizeMb} MB)"
            textSize = 13f
            typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setTextColor(PdaPalette.ACCENT)
            setPadding(0, 0, 0, dp(6))
        })

        val notes = SiteLink.updateNotes
        if (notes.isNotBlank()) {
            val scroll = ScrollView(this).apply {
                isScrollbarFadingEnabled = false
                background = PdaPanelDrawable(this@LauncherActivity, borderColor = PdaPalette.BORDER_DIM)
                setPadding(dp(8), dp(6), dp(8), dp(6))
            }
            scroll.addView(ReleaseNotes.view(this, notes, 11f))
            val maxNotesH = (resources.displayMetrics.heightPixels * 0.36f).toInt()
            body.addView(scroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, minOf(dp(140), maxNotesH)).apply {
                bottomMargin = dp(10)
            })
        }

        val btnRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
        }
        btnRow.addView(PdaButton(
            this,
            label = if (ruText) "ПОЗЖЕ" else "LATER",
            style = PdaButton.Style.SECONDARY,
            textSp = 11.5f,
            minHeightDp = 34f,
        ).apply {
            setOnClickListener {
                dlg.dismiss()
                SiteLink.command(this@LauncherActivity, "later")
                next()
            }
        }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(34)).apply { rightMargin = dp(8) })

        btnRow.addView(PdaButton(
            this,
            label = if (ruText) "ОБНОВИТЬ" else "UPDATE",
            icon = PdaIcon.DOWNLOAD,
            style = PdaButton.Style.PRIMARY,
            textSp = 11.5f,
            minHeightDp = 34f,
        ).apply {
            shimmer = true
            setOnClickListener {
                dlg.dismiss()
                downloadUpdate(next)
            }
        }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(34)))

        body.addView(btnRow)
        dlg.show()
    }

    private fun downloadUpdate(next: () -> Unit) {
        val ruText = ru()
        val (dlg, body) = createPdaDialog(
            title = if (ruText) "ОБНОВЛЕНИЕ" else "UPDATE",
            accentColor = PdaPalette.CYAN,
            maxWidthDp = 460f,
        )
        dlg.setCancelable(false)

        val pbar = PdaProgressBar(this).apply { accentColor = PdaPalette.CYAN }
        val text = TextView(this).apply {
            textSize = 12f
            typeface = Typeface.MONOSPACE
            setTextColor(PdaPalette.TEXT_BRIGHT)
            setPadding(0, dp(8), 0, dp(10))
        }
        body.addView(pbar, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(12)))
        body.addView(text)

        val btnRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
        }
        val negBtn = PdaButton(this, if (ruText) "ОТМЕНА" else "CANCEL", style = PdaButton.Style.SECONDARY, textSp = 11f, minHeightDp = 34f)
        val posBtn = PdaButton(this, if (ruText) "ПОВТОРИТЬ" else "RETRY", style = PdaButton.Style.PRIMARY, textSp = 11f, minHeightDp = 34f).apply {
            visibility = View.GONE
        }
        btnRow.addView(negBtn, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(34)).apply { rightMargin = dp(8) })
        btnRow.addView(posBtn, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(34)))
        body.addView(btnRow)

        var finished = false
        var speedT = 0L
        var speedDone = 0L
        var speed = 0.0
        val tickHandler = Handler(Looper.getMainLooper())
        lateinit var tick: Runnable
        fun leave() {
            if (finished) return
            finished = true
            tickHandler.removeCallbacks(tick)
            try { dlg.dismiss() } catch (_: Exception) {}
            next()
        }
        tick = Runnable {
            if (finished) return@Runnable
            when (SiteLink.updatePhase) {
                "down" -> {
                    posBtn.visibility = View.GONE
                    negBtn.label = if (ruText) "ОТМЕНА" else "CANCEL"
                    val t = SiteLink.updateTotal
                    val done = SiteLink.updateDone
                    pbar.accentColor = PdaPalette.CYAN
                    pbar.progress = if (t > 0) done.toFloat() / t else 0f
                    val now = SystemClock.elapsedRealtime()
                    if (speedT == 0L) {
                        speedT = now; speedDone = done
                    } else if (now - speedT >= 1000) {
                        val inst = (done - speedDone) * 1000.0 / (now - speedT)
                        speed = if (speed <= 0.0) inst else speed * 0.7 + inst * 0.3
                        speedT = now; speedDone = done
                    }
                    var line = "${done shr 20} / ${t shr 20} MB"
                    if (speed > 1024.0) {
                        line += "  ·  " + String.format(Locale.US, "%.1f", speed / 1048576.0) + " MB/s"
                        if (t > done) {
                            val sec = ((t - done) / speed).toLong().coerceAtLeast(1L)
                            val m = sec / 60
                            val s = sec % 60
                            line += if (m > 0) "  ·  ${m}m ${s}s" else "  ·  ${s}s"
                        }
                    }
                    text.text = line
                }
                "inst" -> {
                    pbar.accentColor = PdaPalette.GREEN
                    pbar.progress = 1f
                    text.text = if (ruText) "Подтвердите установку в Android" else "Confirm installation"
                    negBtn.label = if (ruText) "ПОЗЖЕ" else "LATER"
                }
                "pause", "net" -> {
                    val t = SiteLink.updateTotal
                    val done = SiteLink.updateDone
                    pbar.accentColor = PdaPalette.ACCENT
                    pbar.progress = if (t > 0) done.toFloat() / t else 0f
                    val net = SiteLink.updatePhase == "net"
                    text.text = (if (net) (if (ruText) "Нет сети" else "Network lost")
                    else (if (ruText) "Пауза" else "Paused")) + "  ·  ${done shr 20} / ${t shr 20} MB"
                    negBtn.label = if (ruText) "ОТМЕНА" else "CANCEL"
                    posBtn.label = if (net) (if (ruText) "ПОВТОРИТЬ" else "RETRY") else (if (ruText) "ПРОДОЛЖИТЬ" else "RESUME")
                    posBtn.visibility = View.VISIBLE
                }
                "err" -> {
                    pbar.accentColor = PdaPalette.RED
                    text.text = SiteLink.errText(ruText)
                    negBtn.label = if (ruText) "ОТМЕНА" else "CANCEL"
                    posBtn.label = "GitHub"
                    posBtn.icon = PdaIcon.EXTERNAL
                    posBtn.visibility = View.VISIBLE
                }
                "none" -> {
                    leave(); return@Runnable
                }
            }
            tickHandler.postDelayed(tick, 300)
        }

        posBtn.setOnClickListener {
            if (SiteLink.updatePhase == "err") {
                openUrl(SiteLink.RELEASES_URL)
            } else {
                posBtn.visibility = View.GONE
                speedT = 0L; speed = 0.0
                SiteLink.command(this, "retry")
            }
        }
        negBtn.setOnClickListener {
            val ph = SiteLink.updatePhase
            if (ph == "down" || ph == "pause" || ph == "net") SiteLink.command(this, "cancel")
            else if (ph == "err") SiteLink.command(this, "ack")
            else SiteLink.command(this, "later")
            leave()
        }

        dlg.show()
        SiteLink.command(this, "start")
        tickHandler.post(tick)
    }

    // ---------- Экран подготовки / файлов игры (в UI КПК) ----------

    private fun prepareGameScreen(headerTitle: String = if (ru()) "ПОДГОТОВКА" else "LOADING") {
        screen = SCREEN_LOADING
        val density = resources.displayMetrics.density
        val font = BitmapFont(this)

        val root = PdaScreenRoot(this)
        screenRoot = root
        val shell = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }

        shell.addView(
            PdaHeaderBar(this).apply {
                title = headerTitle
                badgeText = selectedGame?.version ?: ""
                badgeColor = PdaPalette.ACCENT
            },
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(36)),
        )

        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            background = PdaPanelDrawable(this@LauncherActivity)
            setPadding(dp(20), dp(18), dp(20), dp(18))
        }

        status = FontText(this, font, PdaPalette.TEXT_BRIGHT, 0.95f * density)
        bar = LoadingBar(this)
        detail = FontText(this, font, PdaPalette.TEXT_DIM, 0.68f * density)

        panel.addView(status, LinearLayout.LayoutParams(-1, -2))
        val barWidth = maxOf((resources.displayMetrics.widthPixels * 0.45f).toInt(), dp(260))
        panel.addView(bar, LinearLayout.LayoutParams(barWidth, -2).apply { topMargin = dp(20) })
        panel.addView(detail, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(10) })

        buttons = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            visibility = View.GONE
        }
        panel.addView(buttons, LinearLayout.LayoutParams(-2, -2).apply { topMargin = dp(22) })

        val scroll = ScrollView(this).apply {
            isFillViewport = true
            addView(panel, FrameLayout.LayoutParams(-1, -2))
        }
        shell.addView(scroll, LinearLayout.LayoutParams(-1, 0, 1f).apply { topMargin = dp(5) })

        root.setScreenContent(shell)
        setContentView(root)
    }

    private fun showLoadingScreen() {
        prepareGameScreen(if (ru()) "КОПИРОВАНИЕ" else "COPYING")
        buttons.visibility = View.GONE
        bar.visibility = View.VISIBLE
        bar.progress = 0f
        detail.text = ""
    }

    private fun pdaActionButton(label: String, icon: PdaIcon, style: PdaButton.Style, onClick: () -> Unit) =
        PdaButton(this, label, icon, style, textSp = 12f, minWidthDp = 104f, minHeightDp = 38f).apply {
            setOnClickListener { onClick() }
        }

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
        val ruText = ru()
        prepareGameScreen(files.title(ruText))
        screen = SCREEN_FILES
        selectedGame = files.game

        status.text = when {
            state == GameFiles.State.OLD_VERSION && ruText -> "Нужна версия ${files.version}"
            state == GameFiles.State.OLD_VERSION -> "Version ${files.version} required"
            picked && ruText -> "Файлы не найдены (${files.version})"
            picked -> "Files not found (${files.version})"
            ruText -> "Укажите папку с игрой (${files.version})"
            else -> "Select game folder (${files.version})"
        }
        val missing = if (picked) lastMissing else files.missingInResources()
        detail.text = when {
            state == GameFiles.State.OLD_VERSION -> (if (ruText) "Не хватает: " else "Missing: ") + files.patchHint()
            missing.isNotEmpty() && missing.size <= 6 -> (if (ruText) "Не хватает: " else "Missing: ") + missing.joinToString(", ")
            missing.isNotEmpty() -> (if (ruText) "Не хватает файлов: " else "Missing files: ") + missing.size
            else -> files.folderHint(ruText)
        }
        bar.visibility = View.GONE
        buttons.removeAllViews()
        val m = dp(6)
        foundButton = pdaActionButton(
            if (ruText) "КОПИРОВАТЬ" else "COPY FOUND",
            PdaIcon.DOWNLOAD,
            PdaButton.Style.PRIMARY,
        ) { foundSource?.let { src -> copyFrom(files.game) { _ -> src } } }
        val showFound = foundSource != null
        foundButton.visibility = if (showFound) View.VISIBLE else View.GONE

        buttons.addView(foundButton, LinearLayout.LayoutParams(-2, -2).apply { setMargins(m, 0, m, 0) })
        buttons.addView(
            pdaActionButton(if (ruText) "ОБЗОР" else "BROWSE", PdaIcon.FOLDER, PdaButton.Style.PRIMARY) { browseForGame(files.game) },
            LinearLayout.LayoutParams(-2, -2).apply { setMargins(m, 0, m, 0) },
        )
        buttons.addView(
            pdaActionButton(if (ruText) "НАЗАД" else "BACK", PdaIcon.BACK, PdaButton.Style.SECONDARY) {
                selectedGame = null
                showChooser()
            },
            LinearLayout.LayoutParams(-2, -2).apply { setMargins(m, 0, m, 0) },
        )
        buttons.visibility = View.VISIBLE
        if (!picked && !autoSearched) searchInstalled(files)
    }

    private fun searchInstalled(files: GameFiles) {
        autoSearched = true
        val game = files.game
        Thread({
            val found = try { files.findInstalled() } catch (e: Exception) {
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
                foundButton.visibility = View.VISIBLE
                foundButton.shimmer = true
                detail.text = (if (ru()) "Найдено: " else "Found: ") + found.label + "\n" + detail.text
            }
        }, "game-files-search").start()
    }

    @Suppress("DEPRECATION")
    private fun browseForGame(game: Game) {
        LauncherLog.write("${game.id}: нажата «Обзор»")
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).apply {
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_PREFIX_URI_PERMISSION)
        }
        try {
            startActivityForResult(intent, REQUEST_TREE)
        } catch (_: ActivityNotFoundException) {
            browseInApp(Environment.getExternalStorageDirectory(), game)
        } catch (_: Exception) {
            browseInApp(Environment.getExternalStorageDirectory(), game)
        }
    }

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
            .setPositiveButton(if (ruText) "Выбрать" else "Choose") { _, _ ->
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
            LauncherLog.write("папка не выбрана (код $resultCode)")
            return
        }
        LauncherLog.write("выбрана папка: $tree")
        copyFrom(game) { files -> files.scanTree(this, tree) }
    }

    private fun copyFrom(game: Game, find: (GameFiles) -> GameFiles.Source) {
        if (installing) return
        installing = true
        showLoadingScreen()
        status.text = if (ru()) "Поиск файлов..." else "Scanning..."
        worker = Thread({
            val app = applicationContext
            val files = GameFiles(app, game.root(app), game)
            try {
                val source = find(files)
                if (source.state != GameFiles.State.OK) {
                    lastMissing = source.missing
                    installing = false
                    runOnUiThread { if (selectedGame == game) askForGame(files, source.state, picked = true) }
                    return@Thread
                }
                runOnUiThread {
                    if (screen == SCREEN_LOADING) {
                        status.text = if (ru()) "Копирование..." else "Copying..."
                    }
                }
                files.copy(source) { p ->
                    runOnUiThread {
                        if (screen != SCREEN_LOADING) return@runOnUiThread
                        bar.progress = if (p.totalBytes > 0) p.doneBytes.toFloat() / p.totalBytes else 1f
                        detail.text = "${p.doneBytes shr 20} / ${p.totalBytes shr 20} MB\n${p.name}"
                    }
                }
                installing = false
                runOnUiThread { if (selectedGame == game) checkGameFiles(game) }
            } catch (e: GameFiles.NoSpaceException) {
                installing = false
                val need = (e.needBytes + (1L shl 30) - 1) shr 30
                runOnUiThread {
                    if (selectedGame == game) {
                        askForGame(files, GameFiles.State.MISSING, picked = false)
                        status.text = if (ru()) "Нужно ~$need ГБ" else "~$need GB required"
                    }
                }
            } catch (e: Exception) {
                installing = false
                runOnUiThread {
                    if (selectedGame == game) {
                        askForGame(files, GameFiles.State.MISSING, picked = false)
                        status.text = e.message ?: e.javaClass.simpleName
                    }
                }
            }
        }, "game-files-copy").also { it.start() }
    }

    private fun launchGame(game: Game) {
        LauncherLog.write("запуск игры ${game.id}, ${installedVersionLabel()}${HotFix.label(this)}")
        File(game.root(this), "xrmpe_on").delete()
        DriverCrashGuard.beginSession(this, game)
        awaitingGameReturn = true
        showChooser()
        try {
            startActivity(Intent(this, game.activityClass))
        } catch (e: Exception) {
            awaitingGameReturn = false
            DriverCrashGuard.clearSession(this)
            LauncherLog.write("не удалось запустить ${game.id}: $e")
            showChooser()
            showPdaMessageDialog(
                title = if (ru()) "ОШИБКА ЗАПУСКА" else "LAUNCH FAILED",
                message = e.message ?: e.javaClass.simpleName,
                accentColor = PdaPalette.RED,
            )
        }
    }

    // Поддержка геймпада / клавиатуры в лаунчере
    override fun onKeyDown(keyCode: Int, event: KeyEvent?): Boolean {
        if (screen == SCREEN_CHOOSER && !installing) {
            when (keyCode) {
                KeyEvent.KEYCODE_DPAD_LEFT -> {
                    if (activeTab == TAB_GAME) {
                        selectedGameIndex = (selectedGameIndex - 1 + Game.entries.size) % Game.entries.size
                        syncCardSelection()
                    } else {
                        switchTab(TAB_GAME, animate = true)
                    }
                    return true
                }
                KeyEvent.KEYCODE_DPAD_RIGHT -> {
                    if (activeTab == TAB_GAME) {
                        selectedGameIndex = (selectedGameIndex + 1) % Game.entries.size
                        syncCardSelection()
                    }
                    return true
                }
                KeyEvent.KEYCODE_BUTTON_L1 -> {
                    switchTab(TAB_GAME, animate = true)
                    return true
                }
                KeyEvent.KEYCODE_BUTTON_R1 -> {
                    switchTab(TAB_UPDATES, animate = true)
                    return true
                }
                KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_BUTTON_A -> {
                    if (activeTab == TAB_GAME) onGameChosen(Game.entries[selectedGameIndex])
                    else if (activeTab == TAB_UPDATES) onUpdateActionClick()
                    return true
                }
            }
        }
        return super.onKeyDown(keyCode, event)
    }

    @Deprecated("Deprecated in Java")
    @Suppress("DEPRECATION")
    override fun onBackPressed() {
        if (installing) return
        when {
            screen != SCREEN_CHOOSER -> {
                selectedGame = null
                showChooser()
            }
            activeTab != TAB_GAME -> switchTab(TAB_GAME, animate = true)
            else -> super.onBackPressed()
        }
    }

    companion object {
        private const val SCREEN_NONE = 0
        private const val SCREEN_CHOOSER = 1
        private const val SCREEN_LOADING = 2
        private const val SCREEN_FILES = 3
        private const val TAB_GAME = 0
        private const val TAB_UPDATES = 1
        private const val TAB_CONVERTER = 2
        private const val TAB_ABOUT = 3

        /** Участники закрытого теста -- тот же список, что в титрах игр (android/tools/gen_credits.py). */
        private val TESTERS = listOf(
            "A B [as]", "Carpp", "Crusher Crafts", "Cyberfan228", "DistraickTheEnd", "elf_elder", "ezio", "Fatik", "LOSTEREST",
            "Mamkinsunok99", "Man-Gosling", "Morphusss", "seven", "Unknownpaa", "Vadislav17", "VeLeS",
            "Бисквит official", "Жека бдбд", "Максим Мефаев", "Нафаня", "Никита.А", "Элин",
        )
        private const val REQUEST_TREE = 4107
        private const val REQUEST_DRIVER = 4108
        private const val TURNIP_RELEASES_URL = "https://github.com/The412Banner/Banners-Turnip/releases"
        private const val PANVK_RELEASES_URL = "https://github.com/zenithblue-oss/panvk-kbase-android/releases"
    }
}

/** Растровый шрифт игры: атлас белых букв с прозрачностью (assets/loading/font.png) и координаты букв (font.ini, cp1251). */
internal class BitmapFont(context: Context) {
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

/** Текст шрифтом игры: по центру, с переносом по словам. */
internal class FontText(context: Context, private val font: BitmapFont, color: Int, private val scale: Float) :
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
            while (line.length > 1 && font.width(line, scale) > width) line = line.substring(1)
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
internal class LoadingBar(context: Context) : View(context) {
    private val track: Bitmap = context.assets.open("loading/bar_track.png").use { BitmapFactory.decodeStream(it) }
    private val fill: Bitmap = context.assets.open("loading/bar_fill.png").use { BitmapFactory.decodeStream(it) }
    private val paint = Paint()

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
