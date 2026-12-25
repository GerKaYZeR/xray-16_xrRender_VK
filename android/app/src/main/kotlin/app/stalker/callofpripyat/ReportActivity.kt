package app.stalker.callofpripyat

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.OpenableColumns
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.ByteArrayOutputStream
import java.io.File
import java.net.HttpURLConnection
import java.net.URLEncoder
import java.security.SecureRandom
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/**
 * «Отправить логи»: форма отчёта. Игрок пишет, что случилось и при каких обстоятельствах, при желании прикрепляет
 * фото и видео; архив журналов игры идёт вместе с отчётом. Всё уходит на сайт (api/report.php) кусками по 4 МБ,
 * смотреть отчёты -- в админ-панели сайта. Если сайт недоступен -- можно отправить архив через Telegram, как раньше.
 */
class ReportActivity : Activity() {
    private class Attach(val uri: Uri, val name: String, val size: Long)

    /** Игра, к сохранениям и журналам которой относится отчёт (extra из LogShare.send). */
    private val game: Game by lazy {
        Game.byId(intent?.getStringExtra(EXTRA_GAME)) ?: Game.COP
    }

    private val files = ArrayList<Attach>()
    private val saves = ArrayList<File>() // выбранные сохранения игры (до трёх)
    private lateinit var saveList: LinearLayout
    private lateinit var saveBtn: Button
    private lateinit var desc: EditText
    private lateinit var steps: EditText
    private lateinit var contact: EditText
    private lateinit var withLogs: CheckBox
    private lateinit var list: LinearLayout
    private lateinit var addBtn: Button
    private lateinit var sendBtn: Button
    private lateinit var status: TextView
    private lateinit var bar: ProgressBar
    private lateinit var form: LinearLayout
    private lateinit var tgBtn: Button
    @Volatile private var cancelled = false
    @Volatile private var sending = false

    private fun ru(): Boolean = Locale.getDefault().language.let { it == "ru" || it == "uk" || it == "be" }
    private fun t(r: String, e: String) = if (ru()) r else e
    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setTheme(android.R.style.Theme_DeviceDefault)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        val pad = dp(16)
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(pad, pad, pad, pad)
        }
        fun label(s: String) = TextView(this).apply { text = s; textSize = 14f; setTextColor(Color.LTGRAY); setPadding(0, dp(12), 0, dp(2)) }
        fun edit(hint: String, lines: Int) = EditText(this).apply {
            this.hint = hint
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE or InputType.TYPE_TEXT_FLAG_CAP_SENTENCES
            minLines = lines
            gravity = Gravity.TOP or Gravity.START
            textSize = 16f
        }
        root.addView(TextView(this).apply {
            text = t("Отправить отчёт разработчику", "Send a report to the developer")
            textSize = 20f
            setTextColor(Color.WHITE)
        })
        root.addView(TextView(this).apply {
            text = t("Журналы игры уйдут на сайт вместе с описанием. В них нет личных данных: только технические записи игры.",
                "The game logs are sent to the site together with your description. They contain no personal data, only technical game records.")
            textSize = 13f; setTextColor(Color.GRAY); setPadding(0, dp(4), 0, 0)
        })
        form = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        form.addView(label(t("Что случилось", "What happened")))
        desc = edit(t("Например: игра вылетает при загрузке сохранения", "For example: the game crashes when loading a save"), 3)
        form.addView(desc)
        form.addView(label(t("При каких обстоятельствах", "Under what circumstances")))
        steps = edit(t("Что вы делали перед этим, в каком месте игры", "What you did before it, where in the game"), 3)
        form.addView(steps)
        form.addView(label(t("Как с вами связаться (необязательно)", "How to contact you (optional)")))
        contact = edit(t("Telegram, почта", "Telegram, e-mail"), 1)
        contact.inputType = InputType.TYPE_CLASS_TEXT
        form.addView(contact)
        withLogs = CheckBox(this).apply { text = t("Приложить журналы игры", "Attach the game logs"); isChecked = true }
        form.addView(withLogs)
        list = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        form.addView(list)
        addBtn = Button(this).apply {
            text = t("Прикрепить фото или видео", "Attach a photo or video")
            isAllCaps = false
            setOnClickListener { pick() }
        }
        form.addView(addBtn)
        saveList = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        form.addView(saveList)
        saveBtn = Button(this).apply {
            text = t("Приложить сохранения игры (до 3)", "Attach game saves (up to 3)")
            isAllCaps = false
            setOnClickListener { pickSaves() }
        }
        form.addView(saveBtn)
        root.addView(form)
        bar = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply { max = 1000; visibility = View.GONE }
        root.addView(bar, LinearLayout.LayoutParams(-1, -2).apply { topMargin = dp(12) })
        status = TextView(this).apply { textSize = 15f; setTextColor(Color.WHITE); setPadding(0, dp(8), 0, 0) }
        root.addView(status)
        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.END; setPadding(0, dp(12), 0, 0) }
        tgBtn = Button(this).apply {
            text = t("Через Telegram", "Via Telegram"); isAllCaps = false; visibility = View.GONE
            setOnClickListener { Thread { LogShare.shareTelegram(this@ReportActivity, game) }.start() }
        }
        val cancel = Button(this).apply {
            text = t("Отмена", "Cancel"); isAllCaps = false
            setOnClickListener { cancelled = true; if (!sending) finish() }
        }
        sendBtn = Button(this).apply {
            text = t("Отправить", "Send"); isAllCaps = false
            setOnClickListener { startSend() }
        }
        row.addView(tgBtn); row.addView(cancel); row.addView(sendBtn)
        root.addView(row)
        setContentView(ScrollView(this).apply { isFillViewport = true; addView(root) })
    }

    // ---- вложения ----

    private fun pick() {
        if (files.size >= 5) { status.text = t("Не больше пяти файлов.", "No more than five files."); return }
        val i = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
            putExtra(Intent.EXTRA_MIME_TYPES, arrayOf("image/*", "video/*"))
            putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        }
        try {
            @Suppress("DEPRECATION")
            startActivityForResult(i, 77)
        } catch (e: Exception) {
            status.text = t("Не удалось открыть выбор файлов.", "Could not open the file picker.")
        }
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != 77 || resultCode != RESULT_OK || data == null) return
        val uris = ArrayList<Uri>()
        data.data?.let { uris.add(it) }
        data.clipData?.let { for (k in 0 until it.itemCount) uris.add(it.getItemAt(k).uri) }
        for (u in uris) {
            if (files.size >= 5) break
            var name = "file"
            var size = -1L
            try {
                contentResolver.query(u, null, null, null, null)?.use { c ->
                    if (c.moveToFirst()) {
                        c.getColumnIndex(OpenableColumns.DISPLAY_NAME).takeIf { it >= 0 }?.let { name = c.getString(it) ?: name }
                        c.getColumnIndex(OpenableColumns.SIZE).takeIf { it >= 0 }?.let { size = c.getLong(it) }
                    }
                }
            } catch (_: Exception) {
            }
            if (size > 200L shl 20) { status.text = t("Файл «$name» больше 200 МБ.", "\"$name\" is larger than 200 MB."); continue }
            files.add(Attach(u, name, size))
        }
        redraw()
    }

    private fun redraw() {
        list.removeAllViews()
        for (f in files) {
            val r = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
            r.addView(TextView(this).apply {
                text = f.name + if (f.size > 0) "  (" + (f.size shr 10).let { if (it > 1024) "${it shr 10} MB" else "$it KB" } + ")" else ""
                textSize = 14f; setTextColor(Color.WHITE)
            }, LinearLayout.LayoutParams(0, -2, 1f))
            r.addView(Button(this).apply {
                text = "✕"; setOnClickListener { files.remove(f); redraw() }
            })
            list.addView(r)
        }
    }

    // ---- сохранения игры ----

    private class SaveInfo(val main: File) {
        val stem: String = main.name.substringBeforeLast('.')
        override fun toString(): String {
            val d = SimpleDateFormat("dd.MM.yyyy HH:mm", Locale.ROOT).format(Date(main.lastModified()))
            val kb = main.length() shr 10
            return stem + "\n" + d + "  (" + (if (kb > 1024) "${kb shr 10} MB" else "$kb KB") + ")"
        }
    }

    /** Сохранения из общей папки игры: основной файл .scop (или старый .sav), новые сверху. */
    private fun listSaves(): List<SaveInfo> {
        val dir = File(StartupAccess.publicRoot(game), "savedgames")
        val all = dir.listFiles()?.filter { it.isFile && (it.name.endsWith(".scop", true) || it.name.endsWith(".sav", true)) } ?: emptyList()
        return all.sortedByDescending { it.lastModified() }.map { SaveInfo(it) }
    }

    /** Файлы одного сохранения: основной, снимок .dds, .weather и всё, что начинается с его имени через точку. */
    private fun saveParts(main: File): List<File> {
        val stem = main.name.substringBeforeLast('.')
        return (main.parentFile?.listFiles() ?: emptyArray()).filter { it.isFile && (it.name == main.name || it.name.startsWith("$stem.")) }
    }

    private fun pickSaves() {
        val all = listSaves()
        if (all.isEmpty()) {
            status.text = t("Сохранений не найдено (папка savedgames в данных игры).", "No saves found (the savedgames folder in the game data).")
            return
        }
        val items = all.map { it.toString() }.toTypedArray()
        val checked = BooleanArray(all.size) { i -> saves.any { it.name == all[i].main.name } }
        val picked = HashSet<Int>().apply { for (i in all.indices) if (checked[i]) add(i) }
        AlertDialog.Builder(this)
            .setTitle(t("Выберите до трёх сохранений", "Pick up to three saves"))
            .setMultiChoiceItems(items, checked) { dlg, which, on ->
                if (on) {
                    if (picked.size >= 3) {
                        (dlg as AlertDialog).listView.setItemChecked(which, false)
                        Toast.makeText(this, t("Не больше трёх.", "No more than three."), Toast.LENGTH_SHORT).show()
                    } else picked.add(which)
                } else picked.remove(which)
            }
            .setPositiveButton(t("Готово", "Done")) { _, _ ->
                saves.clear()
                for (i in picked.sorted()) saves.add(all[i].main)
                redrawSaves()
            }
            .setNegativeButton(t("Отмена", "Cancel"), null)
            .show()
    }

    private fun redrawSaves() {
        saveList.removeAllViews()
        for (f in saves) {
            val r = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
            r.addView(TextView(this).apply {
                text = t("Сохранение: ", "Save: ") + f.name.substringBeforeLast('.')
                textSize = 14f; setTextColor(Color.WHITE)
            }, LinearLayout.LayoutParams(0, -2, 1f))
            r.addView(Button(this).apply {
                text = "✕"; setOnClickListener { saves.remove(f); redrawSaves() }
            })
            saveList.addView(r)
        }
    }

    /** Один архив на сохранение: все его файлы (в папке кэша приложения). */
    private fun zipSave(main: File): File {
        val dir = File(cacheDir, "report_saves").apply { mkdirs() }
        val safe = main.name.substringBeforeLast('.').replace(Regex("[^A-Za-z0-9._-]+"), "_").take(40).ifEmpty { "save" }
        val zip = File(dir, "save_$safe.zip")
        ZipOutputStream(zip.outputStream().buffered(1 shl 16)).use { out ->
            for (p in saveParts(main)) {
                out.putNextEntry(ZipEntry(p.name))
                p.inputStream().use { it.copyTo(out, 1 shl 16) }
                out.closeEntry()
            }
        }
        return zip
    }

    // ---- отправка ----

    private fun startSend() {
        if (sending) return
        val d = desc.text.toString().trim()
        if (d.isEmpty()) { status.text = t("Опишите, что случилось.", "Describe what happened."); desc.requestFocus(); return }
        sending = true
        cancelled = false
        sendBtn.isEnabled = false
        addBtn.isEnabled = false
        saveBtn.isEnabled = false
        form.alpha = 0.5f
        tgBtn.visibility = View.GONE
        bar.visibility = View.VISIBLE
        bar.progress = 0
        status.text = t("Подготовка...", "Preparing...")
        val st = steps.text.toString().trim()
        val ct = contact.text.toString().trim()
        val logs = withLogs.isChecked
        Thread({
            val result = try { upload(d, st, ct, logs) } catch (e: Exception) { "error: ${e.message}" }
            runOnUiThread {
                sending = false
                bar.visibility = View.GONE
                form.alpha = 1f
                sendBtn.isEnabled = true
                addBtn.isEnabled = true
                saveBtn.isEnabled = true
                if (result == "ok") {
                    status.text = t("Отчёт отправлен. Спасибо!", "Report sent. Thank you!")
                    sendBtn.visibility = View.GONE
                    addBtn.visibility = View.GONE
                    saveBtn.visibility = View.GONE
                    tgBtn.visibility = View.GONE
                    window.decorView.postDelayed({ if (!isFinishing) finish() }, 2500)
                } else if (result == "cancelled") {
                    status.text = t("Отправка отменена.", "Sending cancelled.")
                } else {
                    status.text = t("Не удалось отправить: ", "Could not send: ") + result.removePrefix("error: ") +
                        t("\nПроверьте интернет и повторите, либо отправьте архив через Telegram.", "\nCheck your connection and retry, or send the archive via Telegram.")
                    tgBtn.visibility = View.VISIBLE
                }
            }
        }, "report-upload").start()
    }

    private fun progress(done: Long, total: Long, what: String) {
        runOnUiThread {
            bar.progress = if (total > 0) (done * 1000 / total).toInt() else 0
            status.text = what
        }
    }

    private fun upload(d: String, st: String, ct: String, logs: Boolean): String {
        val dev = (Build.MANUFACTURER + " " + Build.MODEL).trim()
        val zip: File? = if (logs) LogShare.buildZip(this, game) else null
        val items = ArrayList<Triple<String, String, Long>>() // вид, имя, размер
        if (zip != null) items.add(Triple("logs", zip.name, zip.length()))
        progress(0, 1, t("Упаковка сохранений...", "Packing saves..."))
        val saveZips = saves.toList().map { zipSave(it) }
        for (z in saveZips) items.add(Triple("save", z.name, z.length()))
        for (f in files) items.add(Triple("media", f.name, if (f.size > 0) f.size else 0L))
        var total = items.sumOf { it.third }.coerceAtLeast(1L)
        var done = 0L

        val begin = SiteLink.post("/api/report.php") { c ->
            form(c, mapOf("a" to "begin", "g" to game.id, "v" to SiteLink.installedCode(this).toString(),
                "vn" to SiteLink.installedName(this), "dev" to dev, "os" to Build.VERSION.RELEASE, "lang" to Locale.getDefault().language,
                "desc" to d, "steps" to st, "contact" to ct))
        } ?: return "error: " + t("сайт не отвечает", "the site does not respond")
        val bj = org.json.JSONObject(begin)
        if (!bj.optBoolean("ok")) return "error: " + bj.optString("error")
        val rid = bj.getString("rid")
        val tok = bj.getString("tok")
        val fid = SecureRandom().nextInt().toString(16)

        fun sendFile(kind: String, name: String, open: () -> java.io.InputStream, knownSize: Long): String? {
            val chunk = 4 shl 20
            open().use { input ->
                val buf = ByteArray(chunk)
                var index = 0
                val n = if (knownSize > 0) ((knownSize + chunk - 1) / chunk).toInt() else 1
                var nTotal = n
                while (true) {
                    if (cancelled) return "cancelled"
                    var got = 0
                    while (got < chunk) {
                        val r = input.read(buf, got, chunk - got)
                        if (r < 0) break
                        got += r
                    }
                    if (got <= 0 && index > 0) break
                    if (knownSize <= 0) nTotal = index + 1 // размер неизвестен: считаем по факту (файл ≤ куска)
                    var ok = false
                    for (attempt in 0 until 3) {
                        val resp = SiteLink.post("/api/report.php") { c ->
                            multipart(c, mapOf("a" to "file", "rid" to rid, "tok" to tok, "name" to name, "kind" to kind, "fid" to fid,
                                "i" to index.toString(), "n" to nTotal.toString()), "chunk", "chunk.bin", buf, got)
                        }
                        if (resp != null && org.json.JSONObject(resp).optBoolean("ok")) { ok = true; break }
                        if (cancelled) return "cancelled"
                    }
                    if (!ok) return "error: " + t("обрыв при отправке файла «$name»", "connection lost while sending \"$name\"")
                    done += got
                    progress(done, total, t("Отправка: ", "Sending: ") + name + "  " + (done * 100 / total) + "%")
                    index++
                    if (got < chunk) break
                    if (index >= nTotal) break
                }
            }
            return null
        }

        if (zip != null) {
            sendFile("logs", zip.name, { zip.inputStream() }, zip.length())?.let { return it }
        }
        for (z in saveZips) {
            sendFile("save", z.name, { z.inputStream() }, z.length())?.let { return it }
        }
        for (f in files) {
            var size = f.size
            var open: () -> java.io.InputStream = { contentResolver.openInputStream(f.uri)!! }
            if (size <= 0) {
                // размер неизвестен: копируем в кэш, чтобы знать число кусков
                val tmp = File(cacheDir, "report_" + System.nanoTime())
                contentResolver.openInputStream(f.uri)!!.use { i -> tmp.outputStream().use { o -> i.copyTo(o) } }
                size = tmp.length()
                total += size
                open = { tmp.inputStream() }
            }
            sendFile("media", f.name, open, size)?.let { return it }
        }
        val end = SiteLink.post("/api/report.php") { c -> form(c, mapOf("a" to "end", "rid" to rid, "tok" to tok)) }
        return if (end != null && org.json.JSONObject(end).optBoolean("ok")) "ok" else "error: " + t("отчёт не закрылся", "the report was not closed")
    }

    private fun form(c: HttpURLConnection, m: Map<String, String>) {
        val body = m.entries.joinToString("&") { URLEncoder.encode(it.key, "UTF-8") + "=" + URLEncoder.encode(it.value, "UTF-8") }.toByteArray()
        c.setRequestProperty("Content-Type", "application/x-www-form-urlencoded")
        c.setFixedLengthStreamingMode(body.size)
        c.outputStream.use { it.write(body) }
    }

    private fun multipart(c: HttpURLConnection, m: Map<String, String>, field: String, fname: String, data: ByteArray, len: Int) {
        val b = "----sm" + System.nanoTime()
        val head = ByteArrayOutputStream()
        for ((k, v) in m) head.write(("--$b\r\nContent-Disposition: form-data; name=\"$k\"\r\n\r\n$v\r\n").toByteArray())
        head.write(("--$b\r\nContent-Disposition: form-data; name=\"$field\"; filename=\"$fname\"\r\nContent-Type: application/octet-stream\r\n\r\n").toByteArray())
        val tail = "\r\n--$b--\r\n".toByteArray()
        c.setRequestProperty("Content-Type", "multipart/form-data; boundary=$b")
        c.setFixedLengthStreamingMode(head.size() + len + tail.size)
        c.outputStream.use { o -> o.write(head.toByteArray()); o.write(data, 0, len); o.write(tail) }
    }

    companion object {
        const val EXTRA_GAME = "game"
    }
}
