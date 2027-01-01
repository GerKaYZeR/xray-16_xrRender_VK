package app.stalker.callofpripyat

import android.app.Activity
import android.content.res.ColorStateList
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.View
import android.widget.CheckBox
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import kotlin.concurrent.thread

/**
 * Вкладка «Конвертер»: слева -- что переводить и кнопки, справа -- описание или консоль, под ними шкала, как на экране
 * подготовки игры. Сама работа -- в [Converter]; вкладка только смотрит на него несколько раз в секунду, поэтому лаунчер
 * можно свернуть и открыть заново.
 */
class ConverterTab(
    private val activity: Activity,
    private val ru: Boolean,
    private val confirm: (title: String, message: String, yes: String, action: () -> Unit) -> Unit,
) {
    private val handler = Handler(Looper.getMainLooper())
    private val prefs = activity.getSharedPreferences("converter", Activity.MODE_PRIVATE)
    private val density = activity.resources.displayMetrics.density
    private fun dp(v: Int) = activity.dpi(v.toFloat())
    private fun t(russian: String, english: String) = if (ru) russian else english

    private val chosen = LinkedHashSet<Game>()
    private val gameButtons = HashMap<Game, PdaButton>()
    private val keepBox: CheckBox
    private val gentleBox: CheckBox
    private val startButton: PdaButton
    private val pauseButton: PdaButton
    private val restoreButton: PdaButton
    private val dropButton: PdaButton
    private val originalsText: TextView
    private val rightTitle: TextView
    private val switchButton: PdaButton
    private val about: ScrollView
    private val consoleScroll: ScrollView
    private val console: TextView
    private val status: FontText
    private val bar: LoadingBar
    private val detail: FontText
    private var showConsole = !Converter.consoleEmpty()
    private var seenVersion = -1
    private var wasBusy = false
    private var originals: Map<Game, Long> = emptyMap()
    private var visible = false

    val view: View

    init {
        val root = LinearLayout(activity).apply { orientation = LinearLayout.HORIZONTAL }

        // ---- Слева: игры, галочки, кнопки
        val left = column()
        left.addView(caption(t("ЧТО ПЕРЕВОДИТЬ", "WHAT TO CONVERT")))
        val games = LinearLayout(activity).apply { orientation = LinearLayout.HORIZONTAL }
        for ((i, game) in Game.entries.withIndex()) {
            val short = when (game) {
                Game.SOC -> t("ТЧ", "SoC")
                Game.CS -> t("ЧН", "CS")
                Game.COP -> t("ЗП", "CoP")
            }
            val button = PdaButton(activity, short, style = PdaButton.Style.SECONDARY, textSp = 12f, minHeightDp = 34f, padHDp = 6f)
            button.setOnClickListener {
                if (Converter.busy()) return@setOnClickListener
                if (!chosen.remove(game)) chosen.add(game)
                refresh()
            }
            gameButtons[game] = button
            games.addView(button, LinearLayout.LayoutParams(0, dp(34), 1f).apply { if (i > 0) leftMargin = dp(5) })
        }
        left.addView(games, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(5) })
        // По умолчанию -- все установленные игры.
        chosen.addAll(Game.entries.filter { GameFiles(activity, it.root(activity), it).state() != GameFiles.State.MISSING })

        keepBox = check(t("Хранить оригиналы", "Keep originals"), "keep", true) {}
        left.addView(keepBox, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(4) })
        gentleBox = check(t("Щадящий режим: половина ядер", "Gentle mode: half of the cores"), "gentle", false) { Converter.gentle = it }
        Converter.gentle = gentleBox.isChecked
        left.addView(gentleBox, LinearLayout.LayoutParams(-1, -2))

        originalsText = TextView(activity).apply {
            textSize = 11f
            typeface = Typeface.MONOSPACE
            setTextColor(PdaPalette.CLOCK_TEXT)
        }
        left.addView(originalsText, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(4) })
        val originalRow = LinearLayout(activity).apply { orientation = LinearLayout.HORIZONTAL }
        restoreButton = PdaButton(activity, t("ВЕРНУТЬ", "RESTORE"), style = PdaButton.Style.GHOST, textSp = 10.5f, minHeightDp = 30f, padHDp = 8f)
        restoreButton.setOnClickListener { askRestore() }
        dropButton = PdaButton(activity, t("УДАЛИТЬ", "DELETE"), style = PdaButton.Style.GHOST, textSp = 10.5f, minHeightDp = 30f, padHDp = 8f)
        dropButton.setOnClickListener { askDrop() }
        originalRow.addView(restoreButton, LinearLayout.LayoutParams(0, dp(30), 1f))
        originalRow.addView(dropButton, LinearLayout.LayoutParams(0, dp(30), 1f).apply { leftMargin = dp(5) })
        left.addView(originalRow, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(3) })

        left.addView(View(activity), LinearLayout.LayoutParams(-1, 0, 1f))
        pauseButton = PdaButton(activity, "", style = PdaButton.Style.SECONDARY, textSp = 11f, minHeightDp = 34f)
        pauseButton.setOnClickListener {
            Converter.togglePause()
            refresh()
        }
        left.addView(pauseButton, LinearLayout.LayoutParams(-1, dp(34)).apply { topMargin = dp(6) })
        startButton = PdaButton(activity, "", style = PdaButton.Style.PRIMARY, textSp = 11.5f, minHeightDp = 38f)
        startButton.setOnClickListener { onStart() }
        left.addView(startButton, LinearLayout.LayoutParams(-1, dp(38)).apply { topMargin = dp(6) })
        // На низких экранах колонка прокручивается, на обычных кнопки прижаты к низу.
        root.addView(ScrollView(activity).apply {
            isFillViewport = true
            background = PdaPanelDrawable(activity)
            addView(left)
        }, LinearLayout.LayoutParams(0, -1, 0.34f).apply { rightMargin = dp(6) })

        // ---- Справа: описание или консоль, под ними шкала
        val right = column().apply { background = PdaPanelDrawable(activity) }
        val head = LinearLayout(activity).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        rightTitle = caption("")
        head.addView(rightTitle, LinearLayout.LayoutParams(0, -2, 1f))
        switchButton = PdaButton(activity, "", style = PdaButton.Style.GHOST, textSp = 10.5f, minHeightDp = 28f, padHDp = 10f)
        switchButton.setOnClickListener {
            showConsole = !showConsole
            refresh()
        }
        head.addView(switchButton, LinearLayout.LayoutParams(-2, dp(28)))
        right.addView(head)

        about = ScrollView(activity).apply {
            addView(TextView(activity).apply {
                text = annotation()
                textSize = 12.5f
                setTextColor(PdaPalette.TEXT_BRIGHT)
                setLineSpacing(activity.dpf(2f), 1.05f)
            })
        }
        console = TextView(activity).apply {
            textSize = 10.5f
            typeface = Typeface.MONOSPACE
            setTextColor(PdaPalette.CLOCK_TEXT)
            setPadding(dp(6), dp(4), dp(6), dp(4))
        }
        consoleScroll = ScrollView(activity).apply {
            setBackgroundColor(PdaPalette.LCD_BG)
            isScrollbarFadingEnabled = false
            addView(console)
        }
        right.addView(about, LinearLayout.LayoutParams(-1, 0, 1f).apply { topMargin = dp(4) })
        right.addView(consoleScroll, LinearLayout.LayoutParams(-1, 0, 1f).apply { topMargin = dp(4) })

        val font = BitmapFont(activity)
        status = FontText(activity, font, PdaPalette.TEXT_BRIGHT, 0.72f * density)
        bar = LoadingBar(activity)
        detail = FontText(activity, font, PdaPalette.TEXT_DIM, 0.6f * density)
        right.addView(status, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(8) })
        right.addView(bar, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(5) })
        right.addView(detail, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(5) })
        root.addView(right, LinearLayout.LayoutParams(0, -1, 0.66f))

        view = root
        refresh()
    }

    private fun column() = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(12), dp(10), dp(12), dp(10))
    }

    private fun caption(value: String) = TextView(activity).apply {
        text = value
        textSize = 10f
        typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
        setTextColor(PdaPalette.ACCENT)
    }

    private fun check(label: String, key: String, default: Boolean, changed: (Boolean) -> Unit) = CheckBox(activity).apply {
        text = label
        textSize = 11.5f
        setTextColor(PdaPalette.TEXT_BRIGHT)
        buttonTintList = ColorStateList.valueOf(PdaPalette.ACCENT)
        minHeight = dp(30)
        minimumHeight = dp(30)
        isChecked = prefs.getBoolean(key, default)
        setOnCheckedChangeListener { _, on ->
            prefs.edit().putBoolean(key, on).apply()
            changed(on)
        }
    }

    private fun annotation() = t(
        """
        Конвертер переводит текстуры игры и модов в формат KTX2. Видеочип телефона читает его сам, поэтому игре нужно меньше памяти, а архивы становятся немного легче. Картинка почти не меняется.

        Время. На Snapdragon 865 одна игра занимает от 3 до 11 минут. На слабом телефоне может уйти больше часа.

        Нагрев. Телефон будет горячим: работают все ядра. При ${Converter.HEAT_PAUSE} °C перевод сам встаёт на паузу и продолжает, когда телефон остынет. Поставьте на зарядку и снимите чехол. Слабым телефонам поможет «Щадящий режим»: дольше, но прохладнее.

        Место. С галочкой «Хранить оригиналы» нужно ещё 4-6 ГБ на каждую игру. Без неё хватит 1-2 ГБ, но вернуть прежние текстуры можно будет только заново скопировав игру.

        Остановка. Остановить можно в любой момент, игра останется рабочей. Готовое сохранится, в следующий раз перевод продолжится с того же места. Лаунчер можно свернуть.

        Моды. Переводятся и архивы модов, и отдельные файлы в папке gamedata. Поставили новый мод - запустите ещё раз, переведётся только новое.
        """,
        """
        The converter turns game and mod textures into KTX2. The phone's GPU reads this format directly, so the game needs less memory and the archives get slightly smaller. The picture stays almost the same.

        Time. One game takes 3 to 11 minutes on a Snapdragon 865. A weak phone may need more than an hour.

        Heat. The phone will get hot: all cores are busy. At ${Converter.HEAT_PAUSE} °C the work pauses by itself and resumes once the phone cools down. Keep it on the charger and take the case off. "Gentle mode" helps weak phones: slower but cooler.

        Space. With "Keep originals" you need 4-6 GB more per game. Without it 1-2 GB is enough, but the only way back to the old textures is copying the game again.

        Stopping. You can stop at any moment and the game stays playable. Finished files are kept and the next run continues from there. The launcher can be minimized.

        Mods. Both mod archives and loose files in the gamedata folder are converted. After installing a new mod run it again, only new files will be converted.
        """,
    ).trimIndent()

    private fun onStart() {
        if (Converter.busy()) {
            Converter.stop()
            return
        }
        if (chosen.isEmpty()) return
        val games = Game.entries.filter { it in chosen }
        val keep = keepBox.isChecked
        val begin = {
            showConsole = true
            Converter.start(activity.applicationContext, games, keep)
            refresh()
        }
        if (keep) begin()
        else confirm(
            t("БЕЗ ОРИГИНАЛОВ", "WITHOUT ORIGINALS"),
            t("Старые текстуры будут удалены сразу после перевода. Вернуть их можно будет, только заново скопировав игру.",
                "Old textures are deleted right after conversion. The only way back is copying the game again."),
            t("ПЕРЕВЕСТИ", "CONVERT"), begin,
        )
    }

    private fun withOriginals() = Game.entries.filter { (originals[it] ?: 0L) > 0L && it in chosen }

    private fun askRestore() {
        val game = withOriginals().firstOrNull() ?: return
        confirm(t("ВЕРНУТЬ ОРИГИНАЛЫ", "RESTORE ORIGINALS"),
            game.title(ru) + "\n\n" + t("Переведённые файлы будут заменены прежними.", "Converted files will be replaced with the old ones."),
            t("ВЕРНУТЬ", "RESTORE")) {
            showConsole = true
            Converter.startRestore(activity.applicationContext, game)
            refresh()
        }
    }

    private fun askDrop() {
        val game = withOriginals().firstOrNull() ?: return
        confirm(t("УДАЛИТЬ ОРИГИНАЛЫ", "DELETE ORIGINALS"),
            game.title(ru) + "\n\n" + t("Освободится ${Converter.sizeText(originals[game] ?: 0)}. Сначала убедитесь, что игра работает: вернуть прежние текстуры будет нельзя.",
                "This frees ${Converter.sizeText(originals[game] ?: 0)}. Make sure the game works first: the old textures cannot be restored afterwards."),
            t("УДАЛИТЬ", "DELETE")) {
            thread {
                Converter.dropOriginals(activity.applicationContext, game)
                measureOriginals()
            }
        }
    }

    private fun measureOriginals() {
        thread(name = "converter-originals") {
            val found = Game.entries.associateWith { Converter.originalsSize(activity.applicationContext, it) }
            handler.post {
                originals = found
                refresh()
            }
        }
    }

    private val tick = object : Runnable {
        override fun run() {
            if (!visible) return
            refresh()
            handler.postDelayed(this, 250)
        }
    }

    fun shown() {
        if (visible) return
        visible = true
        measureOriginals()
        handler.post(tick)
    }

    fun hidden() {
        visible = false
        handler.removeCallbacks(tick)
    }

    private fun refresh() {
        val busy = Converter.busy()
        if (wasBusy && !busy) measureOriginals()
        wasBusy = busy
        for ((game, button) in gameButtons) {
            val style = if (game in chosen) PdaButton.Style.PRIMARY else PdaButton.Style.GHOST
            if (button.style != style) {
                button.style = style
                button.invalidate()
            }
            button.isEnabled = !busy
        }
        keepBox.isEnabled = !busy

        val working = Converter.phase == Converter.Phase.WORK || Converter.phase == Converter.Phase.SCAN
        setLabel(startButton, if (busy) t("ОСТАНОВИТЬ", "STOP") else t("ПЕРЕВЕСТИ", "CONVERT"))
        startButton.isEnabled = busy || chosen.isNotEmpty()
        setLabel(pauseButton, if (Converter.userPaused) t("ПРОДОЛЖИТЬ", "RESUME") else t("ПАУЗА", "PAUSE"))
        pauseButton.visibility = if (working) View.VISIBLE else View.GONE

        val saved = withOriginals()
        val row = if (saved.isEmpty() || busy) View.GONE else View.VISIBLE
        originalsText.visibility = row
        (restoreButton.parent as View).visibility = row
        if (row == View.VISIBLE) setText(originalsText,
            t("Оригиналы: ", "Originals: ") + saved.joinToString(", ") { gameButtons[it]!!.label + " " + Converter.sizeText(originals[it] ?: 0) })

        setText(rightTitle, if (showConsole) t("КОНСОЛЬ", "CONSOLE") else t("ЧТО ЭТО ТАКОЕ", "WHAT IS THIS"))
        setLabel(switchButton, if (showConsole) t("ОПИСАНИЕ", "ABOUT") else t("КОНСОЛЬ", "CONSOLE"))
        about.visibility = if (showConsole) View.GONE else View.VISIBLE
        consoleScroll.visibility = if (showConsole) View.VISIBLE else View.GONE
        if (seenVersion != Converter.consoleVersion) {
            seenVersion = Converter.consoleVersion
            // Игрок отмотал консоль вверх -- не дёргаем её вниз.
            val atEnd = consoleScroll.scrollY + consoleScroll.height >= console.height - dp(24)
            console.text = Converter.console()
            if (atEnd) consoleScroll.post { consoleScroll.scrollTo(0, maxOf(0, console.height - consoleScroll.height)) }
        }

        val hold = Converter.holdReason
        val headline = when {
            busy && Converter.userPaused -> t("Пауза", "Paused")
            busy && hold.isNotEmpty() -> t("Пауза: ", "Paused: ") + hold
            else -> Converter.title
        }
        if (status.text != headline) status.text = headline
        if (detail.text != Converter.detail) detail.text = Converter.detail
        if (bar.progress != Converter.progress) bar.progress = Converter.progress
        val shown = if (busy || Converter.result != Converter.Result.NONE) View.VISIBLE else View.GONE
        for (v in listOf(status, bar, detail)) if (v.visibility != shown) v.visibility = shown
    }

    private fun setLabel(button: PdaButton, label: String) {
        if (button.label != label) button.label = label
    }

    private fun setText(view: TextView, value: String) {
        if (view.text.toString() != value) view.text = value
    }
}
