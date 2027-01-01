package app.stalker.callofpripyat

import android.app.Activity
import android.app.Dialog
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.Rect
import android.graphics.Typeface
import android.view.Gravity
import android.view.View
import android.view.ViewTreeObserver
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.concurrent.Executors

/**
 * Описание релиза в лаунчере: разметка GitHub превращается в текст, а картинки стоят прямо на своих местах.
 * Картинка скачивается, когда до неё долистали (в релизе 29OBT их 11 МБ), и хранится в кэше приложения.
 */
object ReleaseNotes {
    private const val CACHE_LIMIT = 40L * 1024 * 1024
    private const val FILE_LIMIT = 12 * 1024 * 1024

    private val IMAGE = Regex("""!\[([^\]]*)]\((https://[^)\s]+)[^)]*\)|<img\b[^>]*\bsrc="(https://[^"]+)"[^>]*>""")
    private val LINK = Regex("""\[([^\]]+)]\([^)]*\)""")

    private val pool = Executors.newFixedThreadPool(2) { r -> Thread(r, "ReleaseImages").apply { isDaemon = true } }

    sealed class Part {
        class Text(val text: String) : Part()
        class Image(val url: String, val caption: String) : Part()
    }

    fun parse(raw: String): List<Part> {
        val out = ArrayList<Part>()
        val text = StringBuilder()
        var last = ""
        fun line(s: String) {
            val t = clean(s)
            if (t.isEmpty()) return
            if (text.isNotEmpty()) text.append('\n')
            text.append(t)
            last = t
        }
        fun flush() {
            if (text.isNotEmpty()) out.add(Part.Text(text.toString()))
            text.setLength(0)
        }
        for (row in raw.lineSequence()) {
            var from = 0
            for (m in IMAGE.findAll(row)) {
                line(row.substring(from, m.range.first))
                from = m.range.last + 1
                val caption = clean(m.groupValues[1])
                flush()
                // Подпись над картинкой в описании часто уже есть -- второй раз не нужна.
                out.add(Part.Image(m.groupValues[2].ifEmpty { m.groupValues[3] }, if (caption == last) "" else caption))
            }
            line(row.substring(from))
        }
        flush()
        return out
    }

    private fun clean(row: String): String {
        var s = row.trim()
        when {
            s.startsWith("#") -> s = s.trimStart('#').trim()
            s.startsWith("- ") || s.startsWith("* ") -> s = "• " + s.substring(2).trim()
        }
        return LINK.replace(s, "$1").replace("**", "").replace("`", "")
    }

    /** Описание целиком: строки и картинки столбиком. */
    fun view(activity: Activity, raw: String, textSp: Float): LinearLayout {
        val density = activity.resources.displayMetrics.density
        fun dp(v: Int) = (v * density + 0.5f).toInt()
        fun label(s: String, dim: Boolean) = TextView(activity).apply {
            text = s
            textSize = if (dim) textSp - 1f else textSp
            typeface = Typeface.MONOSPACE
            setTextColor(if (dim) PdaPalette.TEXT_DIM else PdaPalette.CLOCK_TEXT)
            setLineSpacing(1.5f * density, 1.05f)
        }
        return LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            for (part in parse(raw)) {
                when (part) {
                    is Part.Text -> addView(label(part.text, false))
                    is Part.Image -> {
                        addView(Picture(activity, part.url), LinearLayout.LayoutParams(-1, -2).apply {
                            topMargin = dp(4)
                            bottomMargin = dp(if (part.caption.isEmpty()) 8 else 2)
                        })
                        if (part.caption.isNotEmpty())
                            addView(label(part.caption, true), LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(8) })
                    }
                }
            }
        }
    }

    private fun cached(context: Context, url: String): File {
        val name = MessageDigest.getInstance("SHA-256").digest(url.toByteArray()).joinToString("") { "%02x".format(it) }
        return File(File(context.cacheDir, "release_images").apply { mkdirs() }, name)
    }

    private fun download(url: String, to: File): Boolean {
        val part = File(to.path + "." + Thread.currentThread().id)
        return try {
            val conn = (URL(url).openConnection() as HttpURLConnection).apply {
                connectTimeout = 8000
                readTimeout = 15000
                setRequestProperty("User-Agent", "StalkerMobile")
            }
            var total = 0
            if (conn.responseCode == 200) {
                conn.inputStream.use { input ->
                    part.outputStream().use { output ->
                        val buf = ByteArray(64 * 1024)
                        while (true) {
                            val n = input.read(buf)
                            if (n < 0) break
                            total += n
                            if (total > FILE_LIMIT) throw java.io.IOException("слишком большая картинка")
                            output.write(buf, 0, n)
                        }
                    }
                }
            }
            conn.disconnect()
            total > 0 && part.renameTo(to)
        } catch (_: Exception) {
            false
        } finally {
            part.delete()
        }
    }

    /** Старые картинки уходят, когда кэш перерос предел. */
    private fun trim(dir: File) {
        val files = dir.listFiles()?.sortedByDescending { it.lastModified() } ?: return
        var sum = 0L
        for (f in files) {
            sum += f.length()
            if (sum > CACHE_LIMIT) f.delete()
        }
    }

    private fun decode(file: File, width: Int): Bitmap? {
        val o = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(file.path, o)
        if (o.outWidth <= 0) return null
        o.inJustDecodeBounds = false
        o.inSampleSize = 1
        while (o.outWidth / (o.inSampleSize * 2) >= width) o.inSampleSize *= 2
        o.inPreferredConfig = Bitmap.Config.RGB_565
        return try { BitmapFactory.decodeFile(file.path, o) } catch (_: OutOfMemoryError) { null }
    }

    private class Picture(private val activity: Activity, private val url: String) : FrameLayout(activity) {
        private enum class State { IDLE, LOADING, READY, FAILED }

        private val image = ImageView(activity).apply { scaleType = ImageView.ScaleType.CENTER_CROP }
        private val note = TextView(activity).apply {
            textSize = 10f
            typeface = Typeface.MONOSPACE
            gravity = Gravity.CENTER
            setTextColor(PdaPalette.TEXT_DIM)
        }
        private val ru = java.util.Locale.getDefault().language in setOf("ru", "uk", "be")
        private var state = State.IDLE
        private var ratio = 9f / 16f
        private val rect = Rect()
        private val watch = ViewTreeObserver.OnPreDrawListener { loadIfSeen(); true }

        init {
            setBackgroundColor(Color.rgb(11, 13, 14))
            addView(image, LayoutParams(-1, -1))
            addView(note, LayoutParams(-1, -1))
            setOnClickListener {
                when (state) {
                    State.READY -> showFull()
                    State.FAILED -> { state = State.IDLE; loadIfSeen() }
                    else -> {}
                }
            }
        }

        override fun onMeasure(widthSpec: Int, heightSpec: Int) {
            val w = MeasureSpec.getSize(widthSpec)
            super.onMeasure(MeasureSpec.makeMeasureSpec(w, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec((w * ratio).toInt(), MeasureSpec.EXACTLY))
        }

        override fun onAttachedToWindow() {
            super.onAttachedToWindow()
            viewTreeObserver.addOnPreDrawListener(watch)
        }

        override fun onDetachedFromWindow() {
            viewTreeObserver.removeOnPreDrawListener(watch)
            drop()
            super.onDetachedFromWindow()
        }

        // Игра поверх лаунчера: картинки память не держат, при возврате читаются из кэша.
        override fun onWindowVisibilityChanged(visibility: Int) {
            super.onWindowVisibilityChanged(visibility)
            if (visibility != View.VISIBLE) drop()
        }

        private fun drop() {
            image.setImageDrawable(null)
            if (state == State.READY) state = State.IDLE
        }

        private fun loadIfSeen() {
            if (state != State.IDLE || width == 0 || !isShown || !getGlobalVisibleRect(rect)) return
            state = State.LOADING
            note.text = if (ru) "загрузка картинки..." else "loading the picture..."
            val w = width
            pool.execute {
                val file = cached(activity, url)
                val fresh = !file.exists()
                var bmp = if (fresh) null else decode(file, w)
                if (bmp == null && download(url, file)) {
                    bmp = decode(file, w)
                    if (fresh) trim(file.parentFile!!)
                }
                file.setLastModified(System.currentTimeMillis())
                val ready = bmp
                post {
                    if (ready != null && isAttachedToWindow) {
                        state = State.READY
                        note.text = ""
                        image.setImageBitmap(ready)
                        val r = ready.height.toFloat() / ready.width
                        if (kotlin.math.abs(r - ratio) > 0.005f) { ratio = r; requestLayout() }
                    } else {
                        state = if (ready != null) State.IDLE else State.FAILED
                        note.text = if (ru) "картинка не загрузилась, нажмите ещё раз" else "the picture did not load, tap to retry"
                    }
                }
            }
        }

        private fun showFull() {
            val m = activity.resources.displayMetrics
            val bmp = decode(cached(activity, url), maxOf(m.widthPixels, m.heightPixels)) ?: return
            val dlg = Dialog(activity, android.R.style.Theme_Black_NoTitleBar_Fullscreen)
            @Suppress("DEPRECATION")
            dlg.window?.decorView?.systemUiVisibility = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            dlg.setContentView(ImageView(activity).apply {
                setBackgroundColor(Color.BLACK)
                scaleType = ImageView.ScaleType.FIT_CENTER
                setImageBitmap(bmp)
                setOnClickListener { dlg.dismiss() }
            })
            dlg.show()
        }
    }
}
