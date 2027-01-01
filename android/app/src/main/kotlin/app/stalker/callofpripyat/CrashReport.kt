package app.stalker.callofpripyat

import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.util.Log
import android.util.TypedValue
import android.view.Gravity
import android.view.ViewGroup
import android.widget.Button
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.File
import java.io.RandomAccessFile
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Окно при вылете игры (27.10): стек вылета, который копируется одной кнопкой.
 *
 * Игра падает в родном коде -- из самого упавшего процесса окно не показать. Поэтому обработчик сигналов движка
 * (xrCore/log.cpp) дописывает отчёт в xr_events.log, кладёт рядом файл crash_pending и ждёт чуть больше секунды;
 * здесь поток-наблюдатель, живущий в том же процессе, видит файл и запускает CrashReportActivity в отдельном процессе
 * (:crash) -- он переживает падение игры. Исключения Java (редкие) идут тем же путём.
 */
object CrashWatcher {
    private const val TAG = "CrashWatcher"
    const val FLAG = "crash_pending"
    const val JAVA_CRASH = "java_crash.txt"
    @Volatile private var started = false

    fun start(activity: Activity, root: File, game: Game) {
        if (started) return
        started = true
        val dir = root
        val flag = File(dir, FLAG)
        runCatching { flag.delete() }
        val app = activity.applicationContext
        Thread {
            while (true) {
                try {
                    Thread.sleep(120)
                } catch (_: InterruptedException) {
                }
                if (flag.exists()) {
                    runCatching { flag.delete() }
                    runCatching {
                        app.startActivity(Intent(app, CrashReportActivity::class.java)
                            .putExtra(CrashReportActivity.EXTRA_GAME, game.id)
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or
                                Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_NO_ANIMATION))
                    }.onFailure { Log.w(TAG, "не удалось открыть окно вылета", it) }
                    break
                }
            }
        }.apply { isDaemon = true; name = "crash-watch" }.start()

        val previous = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, error ->
            runCatching {
                File(dir, JAVA_CRASH).writeText("Поток ${thread.name}\n" + Log.getStackTraceString(error))
                File(dir, FLAG).writeText("1")
                Thread.sleep(900) // наблюдатель успеет открыть окно, прежде чем процесс умрёт
            }
            previous?.uncaughtException(thread, error)
        }
    }

    /** Отчёт: сведения об устройстве, стек вылета и ошибки перед ним из xr_events.log текущего запуска. */
    fun buildReport(context: Context, game: Game = Game.COP): String {
        val out = StringBuilder()
        val version = runCatching { context.packageManager.getPackageInfo(context.packageName, 0).versionName }.getOrNull()
        out.append(game.reportTitle()).append(' ').append(version ?: "?").append(HotFix.label(context)).append('\n')
        out.append("Android ").append(Build.VERSION.RELEASE).append(" (SDK ").append(Build.VERSION.SDK_INT).append("), ")
            .append(Build.MANUFACTURER).append(' ').append(Build.MODEL).append('\n')
        out.append(SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(Date())).append("\n\n")

        val dir = game.root(context)
        val java = File(dir, JAVA_CRASH)
        if (java.isFile && System.currentTimeMillis() - java.lastModified() < 60_000) {
            out.append("--- Исключение Java ---\n").append(java.readText()).append('\n')
        }
        val events = File(dir, "xr_events.log")
        if (events.isFile) {
            val lines = tailLines(events, 3L shl 20)
            var session = lines.indexOfLast { it.startsWith("===== XR_SESSION") }
            if (session < 0) session = 0
            val cur = lines.subList(session, lines.size)
            // Первый вылет этого запуска, а не последний: следом часто падают и другие потоки, и причина оставалась за
            // краем отчёта. Пересказ прошлого запуска (он в начале журнала) сюда не попадает.
            var crash = cur.indexOfFirst { DriverCrashEvidence.OWN_CRASH.containsMatchIn(it) }
            if (crash < 0) crash = cur.indexOfLast { it.contains("FATAL ERROR") }
            if (crash >= 0) {
                val before = ArrayList<String>()
                for (i in maxOf(0, crash - 400) until crash) {
                    val l = cur[i]
                    if (l.contains("FATAL") || l.contains("[error]") || l.contains("[LUA]") || l.contains("SCRIPT RUNTIME ERROR") ||
                        l.contains("Vulkan: FATAL") || l.contains("Expression") || l.contains("Can't open") || l.contains("terminate:"))
                        before.add(l)
                }
                if (before.isNotEmpty()) {
                    out.append("--- Ошибки перед вылетом ---\n")
                    before.takeLast(40).forEach { out.append(it.take(300)).append('\n') }
                    out.append('\n')
                }
                out.append("--- Вылет ---\n")
                for (i in crash until minOf(cur.size, crash + 140)) out.append(cur[i].take(300)).append('\n')
            } else {
                out.append("--- Конец журнала ---\n")
                cur.takeLast(60).forEach { out.append(it.take(300)).append('\n') }
            }
        } else {
            out.append("xr_events.log не найден\n")
        }
        return if (out.length > 40_000) out.substring(0, 40_000) + "\n..." else out.toString()
    }

    private fun tailLines(file: File, maxBytes: Long): List<String> {
        RandomAccessFile(file, "r").use { f ->
            val size = f.length()
            val start = maxOf(0L, size - maxBytes)
            f.seek(start)
            val bytes = ByteArray((size - start).toInt())
            f.readFully(bytes)
            val lines = String(bytes, Charsets.UTF_8).split('\n')
            return if (start > 0) lines.drop(1) else lines
        }
    }
}

private object CrashTexts {
    // Язык системы (не язык игры): окно вылета -- на языке телефона, как у всех частей.
    private val all = mapOf(
        "en" to listOf("The game stopped because of an error",
            "Tap “GitHub Issue”: the report is copied and the page for a new issue opens. Paste the text there and describe what you were doing.",
            "Copy", "Close", "Copied"),
        "ru" to listOf("Игра закрылась из-за ошибки",
            "Нажмите «GitHub Issue»: отчёт скопируется и откроется страница новой заявки. Вставьте туда текст и опишите, что вы делали.",
            "Скопировать", "Закрыть", "Скопировано"),
        "uk" to listOf("Гра закрилася через помилку",
            "Натисніть «GitHub Issue»: звіт скопіюється і відкриється сторінка нової заявки. Вставте туди текст і опишіть, що ви робили.",
            "Скопіювати", "Закрити", "Скопійовано"),
        "be" to listOf("Гульня закрылася з-за памылкі",
            "Націсніце «GitHub Issue»: справаздача скапіюецца і адкрыецца старонка новай заяўкі. Устаўце туды тэкст і апішыце, што вы рабілі.",
            "Скапіяваць", "Закрыць", "Скапіравана"),
        "de" to listOf("Das Spiel wurde wegen eines Fehlers beendet",
            "Tippen Sie auf „GitHub Issue“: Der Bericht wird kopiert und die Seite für ein neues Issue geöffnet. Fügen Sie den Text dort ein und beschreiben Sie, was Sie getan haben.",
            "Kopieren", "Schließen", "Kopiert"),
        "fr" to listOf("Le jeu s'est arrêté à cause d'une erreur",
            "Appuyez sur « GitHub Issue » : le rapport est copié et la page d'un nouveau ticket s'ouvre. Collez-y le texte et précisez ce que vous faisiez.",
            "Copier", "Fermer", "Copié"),
        "it" to listOf("Il gioco si è chiuso a causa di un errore",
            "Tocca «GitHub Issue»: il rapporto viene copiato e si apre la pagina di una nuova segnalazione. Incolla lì il testo e descrivi cosa stavi facendo.",
            "Copia", "Chiudi", "Copiato"),
        "es" to listOf("El juego se cerró por un error",
            "Pulsa «GitHub Issue»: el informe se copia y se abre la página de una nueva incidencia. Pega allí el texto e indica qué estabas haciendo.",
            "Copiar", "Cerrar", "Copiado"),
        "pl" to listOf("Gra zamknęła się z powodu błędu",
            "Naciśnij „GitHub Issue”: raport zostanie skopiowany i otworzy się strona nowego zgłoszenia. Wklej tam tekst i opisz, co robiłeś.",
            "Kopiuj", "Zamknij", "Skopiowano"),
        "cs" to listOf("Hra se ukončila kvůli chybě",
            "Klepněte na „GitHub Issue“: zpráva se zkopíruje a otevře se stránka nového hlášení. Vložte tam text a popište, co jste dělali.",
            "Kopírovat", "Zavřít", "Zkopírováno"),
    )
    private val lang: String get() = Locale.getDefault().language.let { if (it == "cz") "cs" else it }
    private fun pick(i: Int) = (all[lang] ?: all.getValue("en"))[i]
    val title get() = pick(0)
    val hint get() = pick(1)
    val copy get() = pick(2)
    val close get() = pick(3)
    val copied get() = pick(4)
}

class CrashReportActivity : Activity() {
    private val game: Game by lazy {
        Game.byId(intent?.getStringExtra(EXTRA_GAME)) ?: Game.COP
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setFinishOnTouchOutside(false)
        val report = runCatching { CrashWatcher.buildReport(this, game) }.getOrElse { "Report failed: $it" }
        val dp = resources.displayMetrics.density
        val pad = (14 * dp).toInt()

        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.parseColor("#1b1b1b"))
            setPadding(pad, pad, pad, pad)
        }
        // Заголовок: зелёный жук (значок BugTrap из оригинальной игры) и зелёный текст.
        val head = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        val bugId = resources.getIdentifier("ic_bug", "drawable", packageName)
        if (bugId != 0) {
            val size = (36 * dp).toInt()
            head.addView(ImageView(this).apply { setImageResource(bugId) }, LinearLayout.LayoutParams(size, size).apply { rightMargin = (10 * dp).toInt() })
        }
        head.addView(TextView(this).apply {
            text = CrashTexts.title
            setTextColor(Color.parseColor("#5cd65c"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
            typeface = Typeface.DEFAULT_BOLD
        })
        root.addView(head)
        root.addView(TextView(this).apply {
            text = CrashTexts.hint
            setTextColor(Color.parseColor("#cccccc"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setPadding(0, (4 * dp).toInt(), 0, (8 * dp).toInt())
        })
        val body = TextView(this).apply {
            text = report
            setTextColor(Color.parseColor("#e0e0e0"))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
            typeface = Typeface.MONOSPACE
            setTextIsSelectable(true)
        }
        root.addView(ScrollView(this).apply { addView(body) }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))

        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.END }
        fun button(label: String, onClick: () -> Unit) = Button(this).apply {
            text = label
            isAllCaps = false
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setOnClickListener { onClick() }
        }.also { row.addView(it, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)) }
        fun copyReport() {
            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("crash", report))
            Toast.makeText(this, CrashTexts.copied, Toast.LENGTH_SHORT).show()
        }
        button(CrashTexts.copy) { copyReport() }
        // Отчёт идёт через буфер обмена, а не в адресе: он длинный, и в адресной строке ему не место.
        button("GitHub Issue") {
            copyReport()
            runCatching { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(ISSUE_URL))) }
                .onFailure { Toast.makeText(this, ISSUE_URL, Toast.LENGTH_LONG).show() }
        }
        button(CrashTexts.close) { finishAndRemoveTask() }
        root.addView(row)
        setContentView(root)
    }

    companion object {
        const val EXTRA_GAME = "game"
        private const val ISSUE_URL = "https://github.com/GerKaYZeR/xray-16_xrRender_VK/issues/new"
    }
}
