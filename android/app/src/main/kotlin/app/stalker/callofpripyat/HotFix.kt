package app.stalker.callofpripyat

import android.content.Context
import android.net.ConnectivityManager
import android.os.StatFs
import android.util.Base64
import java.io.File
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.security.KeyFactory
import java.security.MessageDigest
import java.security.Signature
import java.security.spec.X509EncodedKeySpec
import java.util.concurrent.atomic.AtomicBoolean
import java.util.zip.ZipFile

/**
 * Правки без нового APK: шейдеры, скрипты, настройки, меню и тексты. Движок так не обновить.
 *
 * В релизе этой версии на GitHub лежат `hotfix-<код>.txt` (подписанный список) и архив `hotfix-<код>-<номер>.zip`.
 * Правки накопительные: архив содержит всё, чем файлы отличаются от выпущенного APK, поэтому нужен только последний.
 * Собирает их android/tools/make_hotfix.py.
 *
 * Игрока ни о чём не спрашиваем: [check] качает в фоне, пока открыт лаунчер, а [PackInstaller.applyHotfix] раскладывает
 * файлы перед стартом игры. Список подписан ключом порта (открытый -- ниже), суммы файлов -- в списке: чужой, битый или
 * недокачанный архив не ставится. Убрать и вернуть правки можно на вкладке «Обновления».
 *
 * На диске: files/hotfix/<код>-<номер>/{manifest.txt, files/<sha256>}; папка появляется, только когда готова целиком.
 */
object HotFix {
    private const val PUBKEY = "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEywI+8+FFa6NjgIxAorhb3IFypQI6JWriGBTJHjbaPZHYM4vte+nUV4Bslzw0CJ0qO6joHorQ+3qT9W9CykH5tQ=="
    private const val MAX_LIST = 4L shl 20
    private const val MAX_TOTAL = 256L shl 20
    private const val MAX_METERED = 20L shl 20 // по мобильной сети молча качаем только небольшое
    private const val PERIOD_MS = 15L * 60 * 1000

    /** Правка одного файла игры; [sha] == null -- файл убрать. */
    class Change(val path: String, val size: Long, val sha: String?)

    class Layer(
        val code: Long,
        val number: Int,
        val date: String,
        val zipSize: Long,
        val zipSha: String,
        private val changes: Map<String, List<Change>>,
        private val dir: File?,
    ) {
        val id: String get() = "$code-$number"
        fun changes(game: Game): List<Change> = changes[game.id].orEmpty()
        fun file(c: Change): File = File(dir, "files/${c.sha}")
        /** Все файлы архива без повторов: сумма -> размер. */
        fun files(): Map<String, Long> =
            changes.values.flatten().filter { it.sha != null }.associate { it.sha!! to it.size }
    }

    /** Раскладка файлов и замена папки с правками не должны пересечься. */
    val lock = Any()
    private val busy = AtomicBoolean(false)

    private fun home(c: Context) = File(c.filesDir, "hotfix")
    private fun prefs(c: Context) = c.getSharedPreferences("hotfix", Context.MODE_PRIVATE)

    /** Загруженные правки для установленного APK (в том числе убранные игроком) или null. */
    fun loaded(c: Context): Layer? {
        val code = runCatching { SiteLink.installedCode(c) }.getOrNull() ?: return null
        val dir = home(c).listFiles { f -> f.isDirectory && f.name.matches(Regex("$code-\\d+")) }
            ?.maxByOrNull { it.name.substringAfter('-').toIntOrNull() ?: 0 } ?: return null
        return runCatching { parse(File(dir, "manifest.txt").readText(), dir) }.getOrNull()?.takeIf { it.code == code }
    }

    /** Правки, которые надо держать в папках игр: последние загруженные, если игрок их не убрал. */
    fun active(c: Context): Layer? = loaded(c)?.takeIf { !isOff(c, it) }

    fun isOff(c: Context, l: Layer): Boolean = prefs(c).getString("off", null) == l.id

    /** Убрать или вернуть правки. Убираются только эти: следующие, с исправлением, придут как обычно. */
    fun setOff(c: Context, l: Layer, off: Boolean) {
        prefs(c).edit().apply { if (off) putString("off", l.id) else remove("off") }.apply()
        LauncherLog.write("правки ${l.id}: ${if (off) "убраны игроком" else "возвращены"}")
    }

    /** « + правки 3» для журналов и отчётов: по ним видно, на каких файлах играли. */
    fun label(c: Context): String = runCatching { active(c)?.let { " + правки ${it.number}" } }.getOrNull().orEmpty()

    /** Путь из списка: только данные игры, без выхода из её папки. */
    private fun validPath(p: String): Boolean =
        p == "fsgame.ltx" || (p.startsWith("gamedata/") && p.length < 240 && '\\' !in p &&
            p.split('/').none { it.isEmpty() || it == "." || it == ".." })

    private val SHA = Regex("[0-9a-f]{64}")

    /**
     * Строки списка через табуляцию: `hotfix код номер дата`, `zip размер sha256`,
     * `+ игры путь размер sha256`, `- игры путь` (игры -- через запятую).
     */
    private fun parse(text: String, dir: File?): Layer {
        var head: List<String>? = null
        var zipSize = 0L
        var zipSha = ""
        val changes = HashMap<String, ArrayList<Change>>()
        for (line in text.lineSequence()) {
            val p = line.split('\t')
            when (p[0]) {
                "hotfix" -> head = p
                "zip" -> { zipSize = p[1].toLong(); zipSha = p[2] }
                "+", "-" -> {
                    val add = p[0] == "+"
                    require(validPath(p[2])) { "путь ${p[2]}" }
                    if (add) require(SHA.matches(p[4]) && p[3].toLong() >= 0) { "строка ${p[2]}" }
                    val ch = Change(p[2], if (add) p[3].toLong() else 0L, if (add) p[4] else null)
                    for (g in p[1].split(',')) changes.getOrPut(g) { ArrayList() }.add(ch)
                }
            }
        }
        val h = requireNotNull(head) { "нет заголовка" }
        return Layer(h[1].toLong(), h[2].toInt(), h[3], zipSize, zipSha, changes, dir)
    }

    /** Список с GitHub: первая строка -- `sig<TAB>подпись`, подписано всё, что после неё. */
    private fun verified(raw: ByteArray): String? {
        val nl = raw.indexOf('\n'.code.toByte())
        if (nl < 0) return null
        val first = String(raw, 0, nl, Charsets.US_ASCII)
        if (!first.startsWith("sig\t")) return null
        val key = KeyFactory.getInstance("EC").generatePublic(X509EncodedKeySpec(Base64.decode(PUBKEY, Base64.DEFAULT)))
        val v = Signature.getInstance("SHA256withECDSA")
        v.initVerify(key)
        v.update(raw, nl + 1, raw.size - nl - 1)
        if (!v.verify(Base64.decode(first.substring(4), Base64.DEFAULT))) return null
        return String(raw, nl + 1, raw.size - nl - 1, Charsets.UTF_8)
    }

    /**
     * Узнать и скачать правки в фоне. [force] -- игрок сам нажал «Проверить». [done] вызывается из фонового потока,
     * когда проверка закончена (true -- появились новые).
     */
    fun check(c: Context, force: Boolean = false, done: ((Boolean) -> Unit)? = null) {
        val app = c.applicationContext
        val now = System.currentTimeMillis()
        if (!force && now - prefs(app).getLong("checked", 0L) in 0 until PERIOD_MS) return
        if (!busy.compareAndSet(false, true)) return
        Thread({
            var fresh = false
            try {
                fresh = update(app)
            } catch (e: Exception) {
                LauncherLog.write("правки: не загрузились: $e")
            } finally {
                busy.set(false)
            }
            done?.invoke(fresh)
        }, "hotfix").start()
    }

    private fun update(app: Context): Boolean {
        val code = SiteLink.installedCode(app)
        // Остаются только последние правки этой версии APK. Убираем здесь, а не сразу после загрузки новых: прежние файлы
        // в это время может дочитывать распаковка.
        val current = loaded(app)
        synchronized(lock) {
            home(app).listFiles()?.filter { it.name != current?.id }?.forEach { it.deleteRecursively() }
        }
        // Проверка без выпуска: файл hotfix_test в папке приложения с путём к папке вместо GitHub. Подпись нужна всё равно.
        val test = runCatching { File(app.getExternalFilesDir(null), "hotfix_test").readText().trim() }.getOrNull()
        val base = if (test != null && test.startsWith("/")) test.trimEnd('/')
            else "${SiteLink.RELEASES_URL}/download/v${SiteLink.installedName(app).trim()}"

        val raw = open("$base/hotfix-$code.txt") { it.readAtMost(MAX_LIST) }
        prefs(app).edit().putLong("checked", System.currentTimeMillis()).apply()
        if (raw == null) return false
        val text = verified(raw)
        if (text == null) {
            LauncherLog.write("правки: подпись списка не сошлась, не ставим")
            return false
        }
        val l = parse(text, null)
        // Номер только растёт: старый список, подсунутый вместо нового, правки не откатит.
        if (l.code != code || l.number <= (current?.number ?: 0)) return false
        val files = l.files()
        val total = files.values.sum()
        if (total > MAX_TOTAL || l.zipSize > MAX_TOTAL) return false
        val net = app.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        if (l.zipSize > MAX_METERED && net.isActiveNetworkMetered) {
            LauncherLog.write("правки ${l.id}: ${l.zipSize shr 20} МБ, ждём Wi-Fi")
            return false
        }
        if (StatFs(app.filesDir.absolutePath).availableBytes < total * 2 + l.zipSize + (64L shl 20)) {
            LauncherLog.write("правки ${l.id}: мало места")
            return false
        }

        val tmp = File(home(app), "${l.id}.tmp")
        tmp.deleteRecursively()
        val out = File(tmp, "files").apply { mkdirs() }
        val zip = File(tmp, "part.zip")
        try {
            if (files.isNotEmpty()) {
                val sum = open("$base/hotfix-${l.id}.zip") { i ->
                    zip.outputStream().use { o -> copy(i, o, l.zipSize) }
                }
                if (sum != l.zipSha) {
                    LauncherLog.write("правки ${l.id}: архив битый или недокачан, попробуем в другой раз")
                    return false
                }
                ZipFile(zip).use { z ->
                    for ((sha, size) in files) {
                        val e = z.getEntry(sha) ?: throw java.io.IOException("в архиве нет $sha")
                        val got = z.getInputStream(e).use { i -> File(out, sha).outputStream().use { o -> copy(i, o, size) } }
                        if (got != sha) throw java.io.IOException("сумма $sha")
                    }
                }
                zip.delete()
            }
            File(tmp, "manifest.txt").writeText(text)
            synchronized(lock) {
                val ready = File(home(app), l.id)
                ready.deleteRecursively()
                if (!tmp.renameTo(ready)) throw java.io.IOException("rename")
            }
        } finally {
            tmp.deleteRecursively()
        }
        LauncherLog.write("правки ${l.id} от ${l.date}: загружены, файлов ${files.size}; встанут при запуске игры")
        return true
    }

    private fun <T> open(url: String, use: (InputStream) -> T): T? {
        if (url.startsWith("/")) return File(url).takeIf { it.isFile }?.inputStream()?.use(use) // проба, см. hotfix_test
        val conn = URL(url).openConnection() as HttpURLConnection
        conn.connectTimeout = 7000
        conn.readTimeout = 15000
        conn.instanceFollowRedirects = true
        conn.setRequestProperty("User-Agent", "StalkerMobile")
        try {
            return if (conn.responseCode == 200) conn.inputStream.use(use) else null
        } finally {
            conn.disconnect()
        }
    }

    private fun InputStream.readAtMost(limit: Long): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        copy(this, out, limit)
        return out.toByteArray()
    }

    /** Копирует не больше [limit] байт (лишнее -- ошибка) и возвращает sha256. */
    private fun copy(i: InputStream, o: java.io.OutputStream, limit: Long): String {
        val md = MessageDigest.getInstance("SHA-256")
        val buf = ByteArray(64 shl 10)
        var left = limit
        while (true) {
            val n = i.read(buf)
            if (n < 0) break
            left -= n
            if (left < 0) throw java.io.IOException("файл больше заявленного")
            md.update(buf, 0, n)
            o.write(buf, 0, n)
        }
        return md.digest().joinToString("") { "%02x".format(it) }
    }
}
