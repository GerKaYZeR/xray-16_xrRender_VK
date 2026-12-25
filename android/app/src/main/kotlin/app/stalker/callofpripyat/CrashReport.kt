package app.stalker.callofpripyat

import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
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
        out.append(game.reportTitle()).append(' ').append(version ?: "?").append('\n')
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
            var crash = cur.indexOfLast { it.contains("ВЫЛЕТ") }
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
            "Tap Copy and send the text to the developer (@NXVVision) with a note on what you were doing.",
            "Copy", "Send logs", "Close", "Copied"),
        "ru" to listOf("Игра закрылась из-за ошибки",
            "Нажмите «Скопировать» и отправьте текст разработчику (@NXVVision) с описанием, что вы делали.",
            "Скопировать", "Отправить логи", "Закрыть", "Скопировано"),
        "uk" to listOf("Гра закрилася через помилку",
            "Натисніть «Скопіювати» і надішліть текст розробнику (@NXVVision) з описом, що ви робили.",
            "Скопіювати", "Надіслати логи", "Закрити", "Скопійовано"),
        "be" to listOf("Гульня закрылася з-за памылкі",
            "Націсніце «Скапіяваць» і адпраўце тэкст распрацоўшчыку (@NXVVision) з апісаннем, што вы рабілі.",
            "Скапіяваць", "Адправіць логі", "Закрыць", "Скапіравана"),
        "de" to listOf("Das Spiel wurde wegen eines Fehlers beendet",
            "Tippen Sie auf „Kopieren“ und senden Sie den Text an den Entwickler (@NXVVision) mit einer Beschreibung, was Sie getan haben.",
            "Kopieren", "Logs senden", "Schließen", "Kopiert"),
        "fr" to listOf("Le jeu s'est arrêté à cause d'une erreur",
            "Appuyez sur « Copier » et envoyez le texte au développeur (@NXVVision) en précisant ce que vous faisiez.",
            "Copier", "Envoyer les logs", "Fermer", "Copié"),
        "it" to listOf("Il gioco si è chiuso a causa di un errore",
            "Tocca «Copia» e invia il testo allo sviluppatore (@NXVVision) descrivendo cosa stavi facendo.",
            "Copia", "Invia i log", "Chiudi", "Copiato"),
        "es" to listOf("El juego se cerró por un error",
            "Pulsa «Copiar» y envía el texto al desarrollador (@NXVVision) indicando qué estabas haciendo.",
            "Copiar", "Enviar registros", "Cerrar", "Copiado"),
        "pl" to listOf("Gra zamknęła się z powodu błędu",
            "Naciśnij „Kopiuj” i wyślij tekst deweloperowi (@NXVVision) z opisem tego, co robiłeś.",
            "Kopiuj", "Wyślij logi", "Zamknij", "Skopiowano"),
        "cs" to listOf("Hra se ukončila kvůli chybě",
            "Klepněte na „Kopírovat“ a pošlete text vývojáři (@NXVVision) s popisem, co jste dělali.",
            "Kopírovat", "Odeslat logy", "Zavřít", "Zkopírováno"),
    )
    private val lang: String get() = Locale.getDefault().language.let { if (it == "cz") "cs" else it }
    private fun pick(i: Int) = (all[lang] ?: all.getValue("en"))[i]
    val title get() = pick(0)
    val hint get() = pick(1)
    val copy get() = pick(2)
    val send get() = pick(3)
    val close get() = pick(4)
    val copied get() = pick(5)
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
        button(CrashTexts.copy) {
            val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("crash", report))
            Toast.makeText(this, CrashTexts.copied, Toast.LENGTH_SHORT).show()
        }
        button(CrashTexts.send) { runCatching { LogShare.send(this, game) } }
        button(CrashTexts.close) { finishAndRemoveTask() }
        root.addView(row)
        setContentView(root)
    }

    companion object {
        const val EXTRA_GAME = "game"
    }
}
