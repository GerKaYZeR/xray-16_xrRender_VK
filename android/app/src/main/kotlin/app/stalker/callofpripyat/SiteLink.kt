package app.stalker.callofpripyat

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageInstaller
import android.net.ConnectivityManager
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.util.Base64
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.nio.charset.Charset
import java.security.KeyFactory
import java.security.SecureRandom
import java.security.Signature
import java.security.spec.X509EncodedKeySpec
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Связь с сайтом mobilestalker.ru: сигнал «играет сейчас», обновление игры, окна для главного меню, отчёты.
 *
 * На сайт уходит только случайный идентификатор установки (не связан с человеком и устройством) и ключ игры.
 * Подробности -- в политике конфиденциальности на сайте. Сигнал отключается флагом `sitelink_ping` в
 * SharedPreferences "sitelink" (по умолчанию включено).
 *
 * Канал связи. Сначала https, при неудаче -- http (у части игроков не из России https к хостингу не открывается:
 * провайдер или VPN обрывает соединение). Ответы про версию и окна подписаны ключом сайта (ECDSA P-256), открытый
 * ключ зашит ниже: подменить их по дороге нельзя, так что канал значения не имеет. Установку обновления проверяет
 * сам Android: патч должен быть подписан тем же ключом, что и установленная игра.
 *
 * Обновление: [check] / [checkNow] спрашивают сайт о новой версии. Перед запуском игры окно показывает лаунчер
 * (LauncherActivity.preLaunchUpdate, обычное окно Android), в главном меню -- игра (ui_mobile_notice.script) через
 * [status] (консоль: update_poll -> update_state) и [command] (update_cmd): start / cancel / later / ack.
 * Окна с сайта (админ-панель): [noticeStatus] (notice_poll -> notice_state) и [noticeCommand] (notice_cmd).
 * Проверка окна без повышения версии на сайте: пустой файл `update_test` в папке игры
 * (Android/data/<пакет>/files/) -- тогда любая версия с сайта считается новой.
 */
object SiteLink {
    private const val GAME = "cop"
    val HOSTS = listOf("https://mobilestalker.ru", "http://mobilestalker.ru")
    private const val PING_MS = 150_000L
    private const val NOTICE_MS = 45_000L
    private const val POSTPONE_MS = 24L * 60 * 60 * 1000
    private const val PUBKEY = "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEu9rD8RQ2ZDt/rX08/k/zsVtNCjC1Tg3Wc144ygyJP9lnLQ0WXTGxBrVDHkkPQ5rZBzfYr/IQhLyPDBZkdN58EQ=="

    private val main = Handler(Looper.getMainLooper())
    private var pingContext: Context? = null
    @Volatile private var pingGame: Game = Game.COP

    private fun prefs(c: Context) = c.getSharedPreferences("sitelink", Context.MODE_PRIVATE)

    // Хост, с которого последний раз ответили: следующие запросы идут сначала на него.
    @Volatile private var goodHost = 0

    private fun open(host: String, path: String, connectMs: Int, readMs: Int): HttpURLConnection =
        (URL(host + path).openConnection() as HttpURLConnection).apply {
            connectTimeout = connectMs
            readTimeout = readMs
            instanceFollowRedirects = true
            setRequestProperty("User-Agent", "StalkerMobile/$GAME")
        }

    /** Ответ сайта на GET: перебираем адреса, пока кто-то не ответит 200. null -- не ответил никто. */
    fun get(path: String, connectMs: Int = 3000, readMs: Int = 4000): String? {
        val order = HOSTS.indices.sortedBy { if (it == goodHost) 0 else 1 }
        for (i in order) {
            try {
                val conn = open(HOSTS[i], path, connectMs, readMs)
                val code = conn.responseCode
                val body = if (code == 200) conn.inputStream.bufferedReader().readText() else null
                conn.disconnect()
                if (body != null) {
                    goodHost = i
                    return body
                }
            } catch (_: Exception) {
            }
        }
        return null
    }

    /** Ответ сайта с подписью: проверяем ключом, возвращаем разобранный json или null (нет ответа / подпись не сошлась). */
    fun getSigned(path: String, connectMs: Int = 3000, readMs: Int = 4000): JSONObject? {
        val body = get(path, connectMs, readMs) ?: return null
        return try {
            val o = JSONObject(body)
            val data = o.getString("data")
            val sig = o.optString("sig")
            if (sig.isEmpty()) return null
            val kf = KeyFactory.getInstance("EC").generatePublic(X509EncodedKeySpec(Base64.decode(PUBKEY, Base64.DEFAULT)))
            val v = Signature.getInstance("SHA256withECDSA")
            v.initVerify(kf)
            v.update(data.toByteArray(Charsets.UTF_8))
            if (v.verify(Base64.decode(sig, Base64.DEFAULT))) JSONObject(data) else null
        } catch (_: Exception) {
            null
        }
    }

    // ---- «Играет сейчас» ----------------------------------------------------------------

    fun installId(c: Context): String {
        val p = prefs(c)
        p.getString("id", null)?.let { if (it.length >= 16) return it }
        val b = ByteArray(16).also { SecureRandom().nextBytes(it) }
        val id = b.joinToString("") { "%02x".format(it) }
        p.edit().putString("id", id).apply()
        return id
    }

    /**
     * Общий номер устройства для всех частей (17.11): случайный hex в файле .mobile_stalker/uid в общей памяти. Нужен только затем,
     * чтобы сайт считал человека с несколькими частями один раз. Если файла нет, он создаётся из номера установки этой части
     * (поэтому у первой запустившейся части общий номер совпадает с её собственным). Нет доступа к общей памяти -- пустая строка.
     */
    fun deviceId(c: Context): String {
        return try {
            val f = File(Environment.getExternalStorageDirectory(), ".mobile_stalker/uid")
            val ok = Regex("^[a-f0-9]{16,64}$")
            if (f.isFile) {
                val t = f.readText().trim().lowercase(Locale.ROOT)
                if (ok.matches(t)) return t
            }
            val id = installId(c).lowercase(Locale.ROOT)
            f.parentFile?.mkdirs()
            f.writeText(id)
            id
        } catch (_: Exception) {
            ""
        }
    }

    private val pingTask = object : Runnable {
        override fun run() {
            val c = pingContext ?: return
            sendPing(c)
            main.postDelayed(this, PING_MS)
        }
    }

    // Окна с сайта приходят и пока игра запущена (12.11): раз в 45 с спрашиваем список, если окна в запасе нет.
    private val noticeTask = object : Runnable {
        override fun run() {
            val c = pingContext ?: return
            if (phase != "check")
                Thread({
                    try { if (notice == null) fetchNotices(c, 3000, 4000) } catch (_: Exception) {}
                    try { if (System.currentTimeMillis() - lastDonors > 240_000L) fetchDonors(c, 3000, 4000, pingGame) } catch (_: Exception) {}
                }, "sitelink-notices").start()
            main.postDelayed(this, NOTICE_MS)
        }
    }

    private fun sendPing(c: Context) {
        val id = installId(c)
        Thread({
            val u = deviceId(c)
            get("/api/ping.php?id=$id&g=$GAME" + (if (u.isNotEmpty()) "&u=$u" else "") + "&v=" + java.net.URLEncoder.encode(installedName(c), "UTF-8"), 4000, 4000)
        }, "sitelink-ping").start()
    }

    /** Игра на экране: раз в несколько минут сообщаем сайту, что она запущена. */
    fun resume(c: Context, game: Game = Game.COP) {
        if (!prefs(c).getBoolean("sitelink_ping", true)) return
        pingContext = c.applicationContext
        pingGame = game
        main.removeCallbacks(pingTask)
        main.post(pingTask)
        main.removeCallbacks(noticeTask)
        main.postDelayed(noticeTask, NOTICE_MS)
    }

    /** Игра свернута или закрыта. */
    fun pause() {
        main.removeCallbacks(pingTask)
        main.removeCallbacks(noticeTask)
    }

    // ---- Обновление игры ----------------------------------------------------------------

    // none -- нечего предлагать; check -- спрашиваем сайт; avail -- есть новая версия; down -- скачивание;
    // inst -- файл скачан, ждём подтверждения установки в окне Android; err -- ошибка.
    @Volatile private var phase = "none"
    @Volatile private var name = ""
    @Volatile private var size = 0L
    @Volatile private var done = 0L
    @Volatile private var total = 0L
    @Volatile private var err = ""
    @Volatile private var path = ""
    @Volatile private var notes = ""
    @Volatile private var latest = 0L
    private val cancelled = AtomicBoolean(false)
    private var checked = false

    @Suppress("DEPRECATION")
    fun installedCode(c: Context): Long {
        val i = c.packageManager.getPackageInfo(c.packageName, 0)
        return if (Build.VERSION.SDK_INT >= 28) i.longVersionCode else i.versionCode.toLong()
    }

    @Suppress("DEPRECATION")
    fun installedName(c: Context): String = try { c.packageManager.getPackageInfo(c.packageName, 0).versionName ?: "" } catch (_: Exception) { "" }

    @Suppress("DEPRECATION")
    private fun hasNetwork(c: Context): Boolean = try {
        (c.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager).activeNetworkInfo?.isConnected == true
    } catch (_: Exception) {
        true
    }

    // Узнать версию и окна один раз за запуск процесса. Блокирующая: вызывать из фонового потока.
    private fun doCheck(app: Context, connectMs: Int, readMs: Int, game: Game) {
        var next = "none"
        try {
            val info = getSigned("/api/version.php?g=$GAME&s=1", connectMs, readMs)
            if (info != null) {
                val code = info.optLong("code", 0L)
                val forced = try { File(app.getExternalFilesDir(null), "update_test").exists() } catch (_: Exception) { false }
                val remoteName = info.optString("name").trim()
                // Код на сайте мог разойтись с кодом APK; та же версия по имени -- не обновление (14.11).
                val sameName = remoteName.isNotEmpty() && remoteName.equals(installedName(app).trim(), ignoreCase = true)
                val newer = code > 0 && (forced || (code > installedCode(app) && !sameName))
                val postponed = !forced && prefs(app).getLong("later_$code", 0L) > System.currentTimeMillis()
                if (newer && !postponed) {
                    latest = code
                    name = info.optString("name").replace('|', ' ')
                    size = info.optLong("size", 0L)
                    path = info.optString("url")
                    notes = info.optString("notes")
                    next = "avail"
                }
            }
        } catch (_: Exception) {
        }
        // Окна с сайта -- до смены состояния: игра ждёт «check», а потом сразу спрашивает и об окнах.
        try { fetchNotices(app, connectMs, readMs) } catch (_: Exception) {}
        try { fetchDonors(app, connectMs, readMs, game) } catch (_: Exception) {}
        phase = next
    }

    /** Один раз за запуск процесса: спросить сайт о новой версии и окнах. Работает в фоне (окно в главном меню). */
    @Synchronized
    fun check(c: Context, game: Game = Game.COP) {
        if (checked) return
        checked = true
        val app = c.applicationContext
        cleanupPart(app)
        if (!hasNetwork(app)) return
        phase = "check"
        Thread({ doCheck(app, 3000, 4000, game) }, "sitelink-version").start()
    }

    /**
     * То же, но ждёт ответа (до [ms] миллисекунд суммарно): перед запуском игры. Возвращает true, если нашлась новая
     * версия, которую ещё не откладывали (имя и размер -- [updateName], [updateSizeMb]).
     */
    fun checkNow(c: Context, ms: Int, game: Game = Game.COP): Boolean {
        synchronized(this) {
            if (checked) return phase == "avail"
            checked = true
        }
        val app = c.applicationContext
        cleanupPart(app)
        if (!hasNetwork(app)) return false
        phase = "check"
        val t = Thread({ doCheck(app, ms / 2, ms / 2, game) }, "sitelink-version")
        t.start()
        t.join(ms.toLong() * 2)
        return phase == "avail"
    }

    val updateName: String get() = name
    val updateNotes: String get() = notes
    val updateSizeMb: Long get() = size shr 20
    val updateDone: Long get() = done
    val updateTotal: Long get() = total
    val updatePhase: String get() = phase
    val updateError: String get() = err

    /**
     * Состояние для игры (update_poll -> update_state): "none", "check", "avail|имя|МБ", "down|сделано МБ|всего МБ|%",
     * "pause|то же" (загрузка остановилась, ждёт «Продолжить»), "net|то же" (пропала сеть, ждёт «Повторить»), "inst",
     * "err|код|подробности" (код -- строка ui_mobile_update_err_<код>, перевод делает игра).
     */
    fun status(): String = when (phase) {
        "avail" -> "avail|$name|${size shr 20}"
        "down", "pause", "net" -> "$phase|${done shr 20}|${total shr 20}|${if (total > 0) done * 100 / total else 0}"
        "err" -> "err|${updateErrorCode}|${updateErrorDetail}"
        else -> phase
    }

    /** Код ошибки (до двоеточия) и подробности (после; только ASCII, без «|») -- для окон игры и лаунчера. */
    val updateErrorCode: String get() = err.substringBefore(':').ifEmpty { "unknown" }
    val updateErrorDetail: String get() =
        err.substringAfter(':', "").filter { it.code in 32..126 && it != '|' }.take(60)

    /** Понятный игроку текст ошибки (лаунчер; игра берёт те же тексты из ui_st_touch.xml по коду). */
    fun errText(ru: Boolean, code: String = updateErrorCode, detail: String = updateErrorDetail): String {
        val d = if (detail.isNotEmpty()) " ($detail)" else ""
        return if (ru) when (code) {
            "unreach" -> "Не удаётся связаться с сайтом mobilestalker.ru. Проверьте интернет или отключите VPN."
            "nonet" -> "Нет подключения к интернету."
            "timeout" -> "Сервер слишком долго не отвечает."
            "ssl" -> "Не удалось установить защищённое соединение. Проверьте дату и время на устройстве или отключите VPN."
            "http404" -> "Файл обновления не найден на сервере."
            "http" -> "Сервер ответил ошибкой$d."
            "short" -> "Файл скачался не полностью."
            "norange" -> "Сервер не поддерживает докачку файла."
            "space" -> if (detail.isNotEmpty()) "Мало места на устройстве, дополнительно нужно: $detail МБ." else "Недостаточно свободного места на устройстве."
            "conflict" -> "Обновление не подходит к установленной игре (другая подпись приложения)."
            "incompat" -> "Обновление не подходит к этому устройству."
            "aborted" -> "Установка отменена."
            "blocked" -> "Установка заблокирована системой."
            "invalid" -> "Файл обновления повреждён."
            "io" -> "Ошибка при загрузке файла$d."
            else -> "Неизвестная ошибка$d."
        } else when (code) {
            "unreach" -> "Cannot reach mobilestalker.ru. Check your internet connection or turn off the VPN."
            "nonet" -> "No internet connection."
            "timeout" -> "The server is taking too long to respond."
            "ssl" -> "Could not set up a secure connection. Check the date and time on the device or turn off the VPN."
            "http404" -> "The update file was not found on the server."
            "http" -> "The server returned an error$d."
            "short" -> "The file was not downloaded completely."
            "norange" -> "The server does not support resuming the download."
            "space" -> if (detail.isNotEmpty()) "Not enough space on the device, additionally needed: $detail MB." else "Not enough free space on the device."
            "conflict" -> "The update does not match the installed game (different app signature)."
            "incompat" -> "The update is not compatible with this device."
            "aborted" -> "The installation was cancelled."
            "blocked" -> "The installation was blocked by the system."
            "invalid" -> "The update file is damaged."
            "io" -> "Download error$d."
            else -> "Unknown error$d."
        }
    }

    /** Код ошибки загрузки: "код" или "код:подробности". */
    private fun errCodeOf(e: Throwable): String {
        val m = e.message ?: ""
        return when {
            m == "nonet" -> "nonet"
            m == "unreach" -> "unreach"
            m == "norange" -> "norange"
            m.startsWith("http ") -> {
                val c = m.substring(5).trim()
                if (c == "404" || c == "410") "http404" else "http:$c"
            }
            m.startsWith("short download") -> "short"
            m.startsWith("space:") -> m
            e is java.net.UnknownHostException || e is java.net.ConnectException || e is java.net.NoRouteToHostException -> "unreach"
            e is java.net.SocketTimeoutException -> "timeout"
            e is javax.net.ssl.SSLException -> "ssl"
            m.contains("ENOSPC") || m.contains("No space left", true) -> "space"
            e is java.io.IOException -> "io:" + m.take(60)
            else -> "unknown:" + m.ifEmpty { e.javaClass.simpleName }.take(60)
        }
    }

    /** Код ошибки установки Android (PackageInstaller) -> наш код. */
    private fun installErrCode(status: Int, msg: String?): String = when (status) {
        PackageInstaller.STATUS_FAILURE_ABORTED -> "aborted"
        PackageInstaller.STATUS_FAILURE_BLOCKED -> "blocked"
        PackageInstaller.STATUS_FAILURE_INVALID -> "invalid"
        PackageInstaller.STATUS_FAILURE_CONFLICT -> "conflict"
        PackageInstaller.STATUS_FAILURE_STORAGE -> "space"
        PackageInstaller.STATUS_FAILURE_INCOMPATIBLE -> "incompat"
        else -> "unknown:" + (msg ?: "install failed").take(60)
    }

    @Volatile private var waiting = false
    @Volatile private var resumed = false

    /** Команды игры (update_cmd): start, cancel, later, ack, retry («Продолжить» / «Повторить»). */
    fun command(c: Context, cmd: String) {
        when (cmd.trim()) {
            "start" -> if (phase == "avail") startDownload(c.applicationContext)
            "cancel" -> {
                cancelled.set(true)
                if (!waiting && (phase == "err" || phase == "net")) phase = "none"
            }
            "later" -> {
                prefs(c).edit().putLong("later_$latest", System.currentTimeMillis() + POSTPONE_MS).apply()
                if (phase == "avail") phase = "none"
            }
            "ack" -> when {
                waiting -> cancelled.set(true)
                phase == "err" || phase == "net" || phase == "pause" -> phase = "none"
            }
            "retry" -> when {
                waiting -> resumed = true
                (phase == "err" || phase == "net") && path.isNotEmpty() -> startDownload(c.applicationContext)
            }
        }
    }

    /**
     * Пауза: загрузка не обрывается, окно остаётся. Поток ждёт «Продолжить» («Повторить») или «Отмену»; сессия установки
     * и уже скачанное сохраняются, после «Продолжить» файл докачивается с того же места (Range). true -- продолжаем.
     */
    private fun waitResume(app: Context, why: String): Boolean {
        err = why
        phase = if (hasNetwork(app)) "pause" else "net"
        resumed = false
        waiting = true
        try {
            while (!resumed && !cancelled.get()) Thread.sleep(200)
        } finally {
            waiting = false
        }
        if (cancelled.get()) return false
        phase = "down"
        return true
    }

    // ---- Докачка (15.11) ------------------------------------------------------------------
    //
    // Файл обновления сначала целиком скачивается в cache/update/part.bin (кэш приложения: система сама чистит его при
    // нехватке места), потом переписывается в сессию установщика. Пока файл не докачан, он переживает закрытие игры:
    // следующая загрузка той же версии идёт с того места (Range). Память: в кэше лежит не больше одного файла; он
    // удаляется после установки / при смене версии / через неделю ([cleanupPart]), а место проверяется до загрузки.

    private fun partFile(app: Context): File = File(File(app.cacheDir, "update").apply { mkdirs() }, "part.bin")

    private fun forgetPart(app: Context) {
        try { partFile(app).delete() } catch (_: Exception) {}
        prefs(app).edit().remove("part_code").remove("part_path").remove("part_total").apply()
    }

    /** Остатки прошлой загрузки: удаляем, если эта версия уже установлена или файлу больше недели. Вызывается при запуске. */
    fun cleanupPart(app: Context) {
        try {
            val f = partFile(app)
            if (!f.exists()) return
            val code = prefs(app).getLong("part_code", 0L)
            val stale = System.currentTimeMillis() - f.lastModified() > 7L * 24 * 60 * 60 * 1000
            // update_test (проверка окна без новой версии на сайте): версия «новее» по условию, кусок не трогаем.
            val forced = try { File(app.getExternalFilesDir(null), "update_test").exists() } catch (_: Exception) { false }
            if (code <= 0L || (code <= installedCode(app) && !forced) || stale) forgetPart(app)
        } catch (_: Exception) {
        }
    }

    /** Сколько МБ уже скачано и лежит для докачки (0 -- ничего). */
    fun partMb(app: Context): Long = try { if (partFile(app).exists()) partFile(app).length() shr 20 else 0L } catch (_: Exception) { 0L }

    private fun startDownload(app: Context) {
        cancelled.set(false)
        total = size
        phase = "down"
        Thread({
            var session: PackageInstaller.Session? = null
            val installer = app.packageManager.packageInstaller
            // Недокачанные данные прошлых попыток в хранилище установщика места не освобождают, пока их не отменить (15.11).
            try {
                for (old in installer.mySessions) {
                    try { installer.abandonSession(old.sessionId) } catch (_: Exception) {}
                }
            } catch (_: Exception) {
            }
            val part = partFile(app)
            try {
                // Проверка окон ошибок без сбоев на сайте: файл update_test_fail в папке игры с текстом
                // (unreach, nonet, timeout, "http 404", pause ...) один раз имитирует эту ошибку и удаляется.
                run {
                    val f = File(app.getExternalFilesDir(null), "update_test_fail")
                    if (f.exists()) {
                        val c = f.readText().trim()
                        f.delete()
                        if (c == "pause") { if (!waitResume(app, "timeout")) throw InterruptedException() }
                        else if (c.isNotEmpty()) throw IllegalStateException(c)
                    }
                }
                // Докачка: частично скачанный файл той же версии (тот же код, адрес и размер) продолжаем с его конца.
                var have = 0L
                val p = prefs(app)
                if (size > 0 && part.exists() && p.getLong("part_code", 0L) == latest && p.getString("part_path", "") == path &&
                    p.getLong("part_total", 0L) == size && part.length() <= size) {
                    have = part.length()
                } else {
                    part.delete()
                }
                if (size > 0) p.edit().putLong("part_code", latest).putString("part_path", path).putLong("part_total", size).apply()
                done = have
                if (size > 0) {
                    // Нужно место и под файл, и под его копию в установщике (пока копия не готова, файл не удаляем).
                    val free = android.os.StatFs(app.cacheDir.absolutePath).availableBytes
                    val need = (size - have) + size + (16L shl 20)
                    if (free < need) throw IllegalStateException("space:" + ((need - free + (1L shl 20) - 1) shr 20))
                }

                if (size <= 0 || have < size) {
                    var conn: HttpURLConnection? = null
                    var offset = have
                    var lastHttp = 0
                    var lastEx: Exception? = null
                    for (attempt in 0..1) {
                        lastHttp = 0
                        for (i in HOSTS.indices.sortedBy { if (it == goodHost) 0 else 1 }) {
                            try {
                                val cc = open(HOSTS[i], path, 10_000, 20_000)
                                if (offset > 0) cc.setRequestProperty("Range", "bytes=$offset-")
                                val code = cc.responseCode
                                if (code == 206 && offset > 0) { conn = cc; goodHost = i; break }
                                if (code == 200) {
                                    // Сервер отдаёт файл целиком (Range не понял): начинаем с нуля.
                                    if (offset > 0) { offset = 0; done = 0; part.delete() }
                                    conn = cc; goodHost = i; break
                                }
                                lastHttp = code
                                cc.disconnect()
                            } catch (e: Exception) {
                                lastEx = e
                            }
                        }
                        // 416: файл на сервере другой длины, чем наш кусок -- кусок негоден, качаем заново.
                        if (conn == null && lastHttp == 416 && offset > 0) {
                            part.delete(); offset = 0; done = 0
                            continue
                        }
                        break
                    }
                    if (conn == null) {
                        if (!hasNetwork(app)) throw IllegalStateException("nonet")
                        if (lastHttp != 0) throw IllegalStateException("http $lastHttp")
                        val e = lastEx
                        if (e != null) throw e
                        throw IllegalStateException("unreach")
                    }
                    if (size <= 0) total = conn.contentLengthLong.takeIf { it > 0 } ?: 0L
                    java.io.FileOutputStream(part, offset > 0).use { out ->
                        // Обрыв посреди файла («unexpected end of stream», пропала сеть, зависло): подключаемся заново и просим
                        // файл с того места, где остановились (Range). Десять неудач подряд (или сразу, если сети нет) --
                        // не ошибка: окно остаётся, загрузка встаёт на паузу до «Продолжить» / «Повторить» / «Отмены».
                        var cur: HttpURLConnection = conn
                        var inp: java.io.InputStream = cur.inputStream
                        val buf = ByteArray(64 * 1024)
                        fun reconnect(why: String): Boolean {
                            try { inp.close() } catch (_: Exception) {}
                            try { cur.disconnect() } catch (_: Exception) {}
                            var attempts = 0
                            while (true) {
                                attempts++
                                var waited = 0
                                while (waited < attempts * 1000 && waited < 5000) {
                                    if (cancelled.get()) throw InterruptedException()
                                    Thread.sleep(250)
                                    waited += 250
                                }
                                for (i in HOSTS.indices.sortedBy { if (it == goodHost) 0 else 1 }) {
                                    try {
                                        val cc = open(HOSTS[i], path, 10_000, 20_000)
                                        cc.setRequestProperty("Range", "bytes=$done-")
                                        val code = cc.responseCode
                                        if (code == 206) {
                                            cur = cc
                                            inp = cc.inputStream
                                            goodHost = i
                                            return true
                                        }
                                        cc.disconnect()
                                        if (code == 200) throw IllegalStateException("norange")
                                        if (code == 404 || code == 403 || code == 410) throw IllegalStateException("http $code")
                                    } catch (e: IllegalStateException) {
                                        throw e
                                    } catch (_: Exception) {
                                    }
                                }
                                if (attempts >= 10 || (attempts >= 2 && !hasNetwork(app))) {
                                    if (!waitResume(app, if (hasNetwork(app)) why else "nonet")) throw InterruptedException()
                                    attempts = 0
                                }
                            }
                        }
                        while (true) {
                            if (cancelled.get()) throw InterruptedException()
                            val n = try { inp.read(buf) } catch (e: java.io.IOException) {
                                if (total > 0 && done < total && reconnect(errCodeOf(e))) continue
                                throw e
                            }
                            if (n < 0) {
                                if (total > 0 && done < total && reconnect("short")) continue
                                break
                            }
                            out.write(buf, 0, n)
                            done += n
                        }
                        try { inp.close() } catch (_: Exception) {}
                        try { cur.disconnect() } catch (_: Exception) {}
                        out.fd.sync()
                    }
                }
                if (total > 0 && done != total) throw IllegalStateException("short download $done/$total")
                if (part.length() != done) throw IllegalStateException("short download ${part.length()}/$done")

                // Файл готов: переписываем в сессию установщика.
                val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL)
                params.setAppPackageName(app.packageName)
                params.setSize(done)
                val sessionId = installer.createSession(params)
                val s = installer.openSession(sessionId)
                session = s
                s.openWrite("update", 0, done).use { out ->
                    java.io.FileInputStream(part).use { fin ->
                        val buf = ByteArray(64 * 1024)
                        while (true) {
                            if (cancelled.get()) throw InterruptedException()
                            val n = fin.read(buf)
                            if (n < 0) break
                            out.write(buf, 0, n)
                        }
                    }
                    s.fsync(out)
                }

                val action = "${app.packageName}.SITELINK_INSTALL"
                val receiver = object : BroadcastReceiver() {
                    @Suppress("DEPRECATION")
                    override fun onReceive(c: Context, i: Intent) {
                        val st = i.getIntExtra(PackageInstaller.EXTRA_STATUS, -1)
                        when (st) {
                            PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                                val confirm = i.getParcelableExtra<Intent>(Intent.EXTRA_INTENT)
                                confirm?.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                                if (confirm != null) c.startActivity(confirm)
                            }
                            PackageInstaller.STATUS_SUCCESS -> {
                                try { c.unregisterReceiver(this) } catch (_: Exception) {}
                                forgetPart(c)
                            }
                            else -> {
                                try { c.unregisterReceiver(this) } catch (_: Exception) {}
                                err = installErrCode(st, i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE))
                                // Битый или чужой файл больше не нужен; при отказе игрока (aborted/blocked) оставляем для повтора.
                                if (err != "aborted" && err != "blocked") forgetPart(c)
                                phase = "err"
                            }
                        }
                    }
                }
                val filter = IntentFilter(action)
                if (Build.VERSION.SDK_INT >= 33) app.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
                else app.registerReceiver(receiver, filter)
                val flags = PendingIntent.FLAG_UPDATE_CURRENT or (if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
                val pi = PendingIntent.getBroadcast(app, sessionId, Intent(action).setPackage(app.packageName), flags)
                phase = "inst"
                s.commit(pi.intentSender)
            } catch (_: InterruptedException) {
                // «Отмена»: недокачанный файл остаётся для докачки (удалится после установки, при смене версии или через неделю).
                try { session?.abandon() } catch (_: Exception) {}
                phase = "none"
            } catch (e: Exception) {
                try { session?.abandon() } catch (_: Exception) {}
                err = errCodeOf(e)
                phase = if (e.message == "nonet") "net" else "err"
            }
        }, "sitelink-download").start()
    }

    // ---- Окна с сайта (админ-панель) ------------------------------------------------------

    private class Notice(val id: String, val rev: String, val once: Boolean, val title: String, val text: String,
        val win: String, val btns: List<Array<String>>)

    @Volatile private var notice: Notice? = null
    @Volatile private var lastNoticeFetch = 0L
    private val noticeShown = HashSet<String>()

    private fun langCode(): String = Locale.getDefault().language.lowercase(Locale.ROOT)

    private fun fetchNotices(app: Context, connectMs: Int, readMs: Int) {
        val lang = langCode()
        val o = getSigned("/api/notices.php?g=$GAME&p=android&v=${installedCode(app)}&lang=$lang", connectMs, readMs) ?: return
        val list = o.optJSONArray("list") ?: return
        val p = prefs(app)
        for (i in 0 until list.length()) {
            val n = list.getJSONObject(i)
            val id = n.optString("id")
            val rev = n.optString("rev")
            if (id.isEmpty() || noticeShown.contains(id)) continue
            val once = n.optBoolean("once", true)
            if (once && p.getString("notice_$id", "") == rev) continue
            val bs = n.optJSONArray("btns")
            val btns = ArrayList<Array<String>>()
            if (bs != null) for (k in 0 until minOf(3, bs.length())) {
                val b = bs.getJSONObject(k)
                btns.add(arrayOf(b.optString("t"), b.optString("a"), b.optString("u"), b.optString("x")))
            }
            notice = Notice(id, rev, once, n.optString("title"), n.optString("text").take(900), n.optString("win"), btns)
            return
        }
    }

    // ---- Поддержавшие в титрах (Donors.kt) -------------------------------------------------------

    @Volatile private var lastDonors = 0L

    private fun fetchDonors(app: Context, connectMs: Int, readMs: Int, game: Game = Game.COP) {
        val o = getSigned("/api/credits.php", connectMs, readMs) ?: return
        val arr = o.optJSONArray("list") ?: return
        val list = ArrayList<Pair<String, Int>>()
        for (i in 0 until arr.length()) {
            val a = arr.optJSONArray(i) ?: continue
            list.add(Pair(a.optString(0), a.optInt(1)))
        }
        lastDonors = System.currentTimeMillis()
        Donors.apply(app, list, game)
    }

    // Текст для движка: windows-1251 для ru/uk/be, иначе windows-1252; всё, кроме букв и цифр ASCII, -- %XX.
    private fun enc(s: String): String {
        val cs = Charset.forName(if (langCode() in listOf("ru", "uk", "be")) "windows-1251" else "windows-1252")
        val sb = StringBuilder()
        for (b in s.toByteArray(cs)) {
            val v = b.toInt() and 0xFF
            val ch = v.toChar()
            if (ch in 'a'..'z' || ch in 'A'..'Z' || ch in '0'..'9' || ch == ' ' || ch == '.' || ch == ',' || ch == ':' ||
                ch == '-' || ch == '/' || ch == '!' || ch == '?' || ch == '(' || ch == ')' || ch == '_') sb.append(ch)
            else sb.append('%').append("%02X".format(v))
        }
        return sb.toString()
    }

    /** Состояние для игры (notice_poll -> notice_state): "none" или "n|id|заголовок|текст|рамка|кнопка~кнопка~кнопка" (кнопка = подпись^действие^ссылка^вид). */
    fun noticeStatus(): String {
        val n = notice ?: return "none"
        if (phase == "check") return "none"
        val b = n.btns.joinToString("~") { enc(it[0]) + "^" + it[1] + "^" + enc(it[2]) + "^" + it[3] }
        val s = "n|" + n.id + "|" + enc(n.title) + "|" + enc(n.text) + "|" + n.win + "|" + b
        return if (s.length < 3900) s else "none"
    }

    /** Команды игры (notice_cmd): shown -- окно показано; url <номер кнопки> -- открыть ссылку кнопки. */
    fun noticeCommand(c: Context, cmd: String) {
        val parts = cmd.trim().split(' ')
        when (parts[0]) {
            "shown" -> {
                val n = notice ?: return
                noticeShown.add(n.id)
                if (n.once) prefs(c).edit().putString("notice_${n.id}", n.rev).apply()
                lastBtns = n.btns
                notice = null
                // следующее окно из списка здесь не ищем: его покажет следующий запуск
            }
            // Игра сама просит свежий список окон (раз в несколько секунд, пока открыто главное меню): не ждём таймера.
            "refresh" -> {
                val now = System.currentTimeMillis()
                if (notice != null || phase == "check" || now - lastNoticeFetch < 15_000L) return
                lastNoticeFetch = now
                val app = c.applicationContext
                Thread({ try { fetchNotices(app, 3000, 4000) } catch (_: Exception) {} }, "sitelink-notices").start()
            }
            "url" -> {
                val k = parts.getOrNull(1)?.toIntOrNull() ?: return
                val u = lastBtns.getOrNull(k)?.get(2) ?: return
                openUrl(c, u)
            }
        }
    }

    // «url <номер>» приходит после «shown», когда notice уже сброшен: кнопки открытого окна запоминаем здесь.
    @Volatile private var lastBtns: List<Array<String>> = emptyList()

    fun openUrl(c: Context, u: String) {
        if (!(u.startsWith("https://") || u.startsWith("http://") || u.startsWith("tg://"))) return
        try {
            val i = Intent(Intent.ACTION_VIEW, Uri.parse(u)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            c.startActivity(i)
        } catch (_: Exception) {
        }
    }

    // ---- Отчёты игроков ---------------------------------------------------------------------

    /**
     * POST на сайт (application/x-www-form-urlencoded или multipart) с перебором адресов: тело готовит [build].
     * Возвращает ответ или null.
     */
    fun post(path: String, build: (HttpURLConnection) -> Unit): String? {
        val order = HOSTS.indices.sortedBy { if (it == goodHost) 0 else 1 }
        for (i in order) {
            try {
                val conn = open(HOSTS[i], path, 8000, 30000)
                conn.requestMethod = "POST"
                conn.doOutput = true
                build(conn)
                val code = conn.responseCode
                val body = (if (code in 200..299) conn.inputStream else conn.errorStream)?.bufferedReader()?.readText()
                conn.disconnect()
                if (code in 200..299 && body != null) { goodHost = i; return body }
            } catch (_: Exception) {
            }
        }
        return null
    }

    val gameKey: String get() = GAME
}
