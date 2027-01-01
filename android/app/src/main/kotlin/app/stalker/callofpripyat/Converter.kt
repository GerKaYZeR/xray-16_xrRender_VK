package app.stalker.callofpripyat

import android.app.ActivityManager
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ServiceInfo
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES20
import android.os.BatteryManager
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import android.os.StatFs
import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.concurrent.thread

/**
 * Перевод текстур игры и модов в KTX2 на самом телефоне (вкладка «Конвертер»).
 *
 * Сжимает отдельная программа `libxrconvert.so` (src/utils/xrdb_astc, режим --job): она падает и занимает память отдельно от
 * лаунчера. Здесь -- список файлов, замена старых новыми, оригиналы, нагрев и то, что показывает вкладка. Программа читает
 * исходник и пишет новый файл в сторонку; на место он встаёт переименованием, поэтому остановить можно когда угодно, и
 * следующий запуск продолжит с неготового.
 *
 * Архивы игры лежат в files/<игра>, моды -- в общей папке STALKER/<игра>: это разные разделы, переименование между ними
 * не работает. Поэтому у каждого своя служебная папка: files/converter и STALKER/converter. Внутрь папок игр её класть
 * нельзя: движок примет оригиналы за мод.
 */
object Converter {
    enum class Phase { IDLE, SCAN, WORK, RESTORE }
    enum class Result { NONE, DONE, STOPPED, FAILED }

    @Volatile var phase = Phase.IDLE
        private set
    @Volatile var result = Result.NONE
        private set
    @Volatile var progress = 0f
        private set
    /** Две строки под и над шкалой. */
    @Volatile var title = ""
        private set
    @Volatile var detail = ""
        private set
    @Volatile var userPaused = false
        private set
    /** Почему стоит сам: нагрев или разряд; пусто -- не стоит. */
    @Volatile var holdReason = ""
        private set
    @Volatile var gentle = false
    /** Растёт с каждой строкой консоли: вкладка по нему видит, что пора перерисовать. */
    @Volatile var consoleVersion = 0
        private set

    private val lines = ArrayDeque<String>()
    private val stamp = SimpleDateFormat("HH:mm:ss", Locale.US)

    @Volatile private var stopping = false
    @Volatile private var input: OutputStream? = null
    @Volatile private var process: Process? = null

    fun busy(): Boolean = phase != Phase.IDLE

    fun console(): String = synchronized(lines) { lines.joinToString("\n") }

    fun consoleEmpty(): Boolean = synchronized(lines) { lines.isEmpty() }

    private fun say(text: String) {
        synchronized(lines) {
            lines.addLast("${stamp.format(Date())}  $text")
            while (lines.size > 400) lines.removeFirst()
        }
        consoleVersion++
        LauncherLog.write("конвертер: $text")
    }

    private val ru: Boolean get() = Locale.getDefault().language in setOf("ru", "uk", "be")
    private fun t(russian: String, english: String) = if (ru) russian else english

    private fun size(bytes: Long): String = when {
        bytes >= 1L shl 30 -> String.format(Locale.US, if (ru) "%.1f ГБ" else "%.1f GB", bytes / 1073741824.0)
        bytes >= 1L shl 20 -> "${bytes shr 20} " + t("МБ", "MB")
        else -> "${(bytes + 1023) shr 10} " + t("КБ", "KB")
    }

    private fun duration(seconds: Long): String =
        if (seconds < 60) "$seconds " + t("с", "s") else "${(seconds + 30) / 60} " + t("мин", "min")

    fun sizeText(bytes: Long): String = size(bytes)

    // ---------- Файлы ----------

    /** Место: папка игры, служебная папка на том же разделе и буква для журнала. */
    private class Place(val mark: String, val root: File, private val service: File, val game: Game) {
        val tmp = File(service, "tmp")
        val originals = File(service, "originals/${game.id}")
        /** Что заменено: «путь<TAB>размер нового». По размеру видно, что файл с тех пор не меняли. */
        val journal = File(service, "originals/${game.id}.txt")
        /** Файл, который меняется прямо сейчас. */
        val pending = File(service, "${game.id}.pending")

        fun prepare() {
            tmp.deleteRecursively()
            tmp.mkdirs()
            runCatching { File(service, ".nomedia").createNewFile() }
        }

        fun replaced(): LinkedHashMap<String, Long> {
            val out = LinkedHashMap<String, Long>()
            runCatching {
                journal.forEachLine { line ->
                    val p = line.split('\t')
                    if (p.size == 2) out[p[0]] = p[1].toLongOrNull() ?: return@forEachLine
                }
            }
            return out
        }
    }

    private class Item(val place: Place, val rel: String, val size: Long, val archive: Boolean) {
        val file = File(place.root, rel)
        val name: String get() = rel.substringAfterLast('/')
    }

    private fun places(context: Context, game: Game): List<Place> = listOf(
        Place("R", game.root(context), File(Game.appRootOf(context), "converter"), game),
        Place("P", game.publicRoot, File(Game.publicBase(), "converter"), game),
    )

    private val archiveName = Regex("""^.+\.x?db[0-9a-z]?$""")
    private val resourceDirs = setOf("resources", "levels", "patches", "mp", "localization")
    // Папки общей папки, которые движок модом не считает (LocatorAPI.cpp, android_scan_mods), и служебные.
    private val notMods = setOf("bin", "_appdata_", "appdata", "savedgames", "logs", "screenshots", "reports", "cdb_cache", "drivers")

    private fun walk(place: Place, dir: String, accept: (String, Boolean) -> Boolean, out: MutableList<Item>) {
        for (e in GameFiles.listSafe(File(place.root, dir).path)) {
            if (stopping) return
            // Имена в чужой кодировке и с табуляцией программе не передать.
            if (e.name.any { it == '\uFFFD' || it < ' ' }) continue
            val rel = if (dir.isEmpty()) e.name else "$dir/${e.name}"
            val low = e.name.lowercase(Locale.ROOT)
            if (e.dir) {
                if (accept(rel, true)) walk(place, rel, accept, out)
            } else if (e.size > 0 && low != "thumbs.db" && accept(rel, false)) {
                out.add(Item(place, rel, e.size, archiveName.matches(low)))
            }
        }
    }

    private fun collect(context: Context, game: Game): List<Item> {
        val (own, shared) = places(context, game)
        val items = ArrayList<Item>()
        // Архивы игры. Папка gamedata рядом с ними -- файлы самого порта, их не трогаем.
        walk(own, "", { rel, dir ->
            if (dir) rel.substringBefore('/').lowercase(Locale.ROOT) in resourceDirs
            else archiveName.matches(rel.substringAfterLast('/').lowercase(Locale.ROOT))
        }, items)
        val names = items.associate { it.name.lowercase(Locale.ROOT) to it.size }
        val mods = ArrayList<Item>()
        walk(shared, "", { rel, dir ->
            val top = rel.substringBefore('/').lowercase(Locale.ROOT)
            val low = rel.lowercase(Locale.ROOT)
            if (dir) top !in notMods && !top.startsWith("shaders_cache") && !top.startsWith(".")
            else archiveName.matches(low.substringAfterLast('/')) || (low.endsWith(".dds") && "gamedata/" in low)
        }, mods)
        // В общей папке часто лежит и сама игра, из которой её ставили. Движок такие копии пропускает, переводить их незачем.
        val copies = mods.filter { it.archive && it.name.lowercase(Locale.ROOT) in names }
        if (copies.isNotEmpty()) say(t("Копии архивов игры в папке модов пропущены: ${copies.size}", "Copies of game archives in the mods folder skipped: ${copies.size}"))
        if (copies.size in 1..2) {
            // Копию, которых меньше трёх, движок узнаёт по размеру, как у архива игры: его размер менять нельзя.
            val twins = copies.map { it.name.lowercase(Locale.ROOT) }.toSet()
            items.removeAll { it.name.lowercase(Locale.ROOT) in twins }
        }
        items.addAll(mods - copies.toSet())
        return items
    }

    /** Прерванная замена: оригинал уже убран, нового ещё нет -- возвращаем оригинал. Вызывается и перед запуском игры. */
    fun recover(context: Context, game: Game) {
        if (busy()) return
        for (place in places(context, game)) recover(place)
    }

    private fun recover(place: Place) {
        val rel = runCatching { place.pending.readText() }.getOrNull() ?: return
        val target = File(place.root, rel)
        val original = File(place.originals, rel)
        if (rel.isNotEmpty() && !target.exists() && original.isFile) original.renameTo(target)
        place.pending.delete()
    }

    /** Ставит готовый файл на место старого; со старым -- по выбору игрока. */
    private fun swap(item: Item, made: File, keep: Boolean) {
        val target = item.file
        if (keep) {
            val original = File(item.place.originals, item.rel)
            original.parentFile?.mkdirs()
            item.place.pending.writeText(item.rel)
            if (!target.renameTo(original)) throw IOException("rename ${item.rel}")
            val length = made.length()
            if (!made.renameTo(target)) {
                original.renameTo(target)
                throw IOException("rename ${item.rel}")
            }
            item.place.journal.appendText("${item.rel}\t$length\n")
            item.place.pending.delete()
        } else if (!made.renameTo(target)) {
            throw IOException("rename ${item.rel}")
        }
    }

    /** Сколько места занимают сохранённые оригиналы игры. */
    fun originalsSize(context: Context, game: Game): Long =
        places(context, game).sumOf { p -> p.originals.walkTopDown().filter { it.isFile }.sumOf { it.length() } }

    fun dropOriginals(context: Context, game: Game) {
        for (p in places(context, game)) {
            p.originals.deleteRecursively()
            p.journal.delete()
        }
        say(t("${game.titleRu}: оригиналы удалены", "${game.titleEn}: originals deleted"))
    }

    private fun restore(context: Context, game: Game) {
        var back = 0
        var kept = 0
        for (p in places(context, game)) {
            recover(p)
            var left = 0
            val replaced = p.replaced()
            val all = p.originals.walkTopDown().filter { it.isFile }.toList()
            for ((i, original) in all.withIndex()) {
                if (stopping) return
                progress = i.toFloat() / all.size
                val rel = original.relativeTo(p.originals).invariantSeparatorsPath
                detail = rel.substringAfterLast('/')
                val target = File(p.root, rel)
                // Мод с тех пор удалили или обновили: старый файл ему не нужен.
                val ours = if (target.exists()) replaced[rel] == target.length() else p.mark == "R"
                if (ours && original.renameTo(target)) back++ else left++
            }
            kept += left
            if (left == 0) {
                p.originals.deleteRecursively()
                p.journal.delete()
            }
        }
        progress = 1f
        say(t("${game.titleRu}: возвращено файлов: $back", "${game.titleEn}: files restored: $back"))
        if (kept > 0) say(t("Не тронуто $kept: после перевода эти файлы удалили или заменили", "$kept left alone: these files were deleted or replaced after conversion"))
    }

    // ---------- Управление ----------

    fun start(context: Context, games: List<Game>, keep: Boolean) = launch(context, t("Поиск файлов", "Looking for files")) { service ->
        gameLoop@ for ((n, game) in games.withIndex()) {
            val part = if (games.size > 1) "${n + 1}/${games.size}  " else ""
            if (stopping) break@gameLoop
            convert(service, game, keep, part)
        }
    }

    fun startRestore(context: Context, game: Game) = launch(context, t("Возвращаю оригиналы", "Restoring originals")) { service ->
        phase = Phase.RESTORE
        restore(service, game)
    }

    fun togglePause() {
        if (phase != Phase.WORK && phase != Phase.SCAN) return
        userPaused = !userPaused
        say(if (userPaused) t("Пауза", "Paused") else t("Продолжаю", "Resumed"))
    }

    fun stop() {
        if (!busy() || stopping) return
        stopping = true
        say(t("Останавливаю", "Stopping"))
        send("quit")
    }

    private var job: ((Context) -> Unit)? = null

    private fun launch(context: Context, first: String, body: (Context) -> Unit) {
        synchronized(this) {
            if (busy()) return
            phase = Phase.SCAN
        }
        result = Result.NONE
        stopping = false
        userPaused = false
        holdReason = ""
        progress = 0f
        title = first
        detail = ""
        job = body
        try {
            val intent = Intent(context, ConverterService::class.java)
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) context.startForegroundService(intent) else context.startService(intent)
        } catch (e: Exception) {
            say(t("Не удалось запустить: ", "Could not start: ") + e)
            result = Result.FAILED
            phase = Phase.IDLE
        }
    }

    /** Тело службы: в своём потоке, до конца работы. */
    internal fun run(service: Context) {
        val body = job ?: return
        job = null
        try {
            body(service)
            result = if (stopping) Result.STOPPED else if (result == Result.NONE) Result.DONE else result
        } catch (e: Exception) {
            result = Result.FAILED
            say(t("Ошибка: ", "Error: ") + (e.message ?: e.javaClass.simpleName))
        }
        title = when (result) {
            Result.STOPPED -> t("Остановлено", "Stopped")
            Result.FAILED -> t("Не получилось, подробности в консоли", "Failed, see the console")
            else -> t("Готово", "Done")
        }
        if (result == Result.STOPPED) say(t("Остановлено. Готовое сохранено, в следующий раз продолжу отсюда", "Stopped. Finished files are kept, the next run continues from here"))
        detail = ""
        phase = Phase.IDLE
    }

    private fun send(command: String) {
        runCatching {
            input?.let { synchronized(it) { it.write("$command\n".toByteArray()); it.flush() } }
        }
    }

    // ---------- Перевод одной игры ----------

    private class Failure(message: String) : Exception(message)

    private fun convert(context: Context, game: Game, keep: Boolean, part: String) {
        say("== " + game.title(ru))
        phase = Phase.SCAN
        progress = 0f
        title = part + t("Поиск файлов", "Looking for files")
        if (running(context, game)) throw Failure(t("Игра запущена, сначала закройте её", "The game is running, close it first"))
        if (!hasAstc()) throw Failure(t("Видеочип не умеет ASTC: переводить нельзя, игра станет хуже", "The GPU does not support ASTC, conversion would only hurt"))
        for (p in places(context, game)) recover(p)
        var items = collect(context, game)
        if (items.isEmpty()) {
            say(t("Файлов игры нет", "No game files found"))
            return
        }
        say(t("Архивов: ${items.count { it.archive }}, отдельных текстур: ${items.count { !it.archive }}",
            "Archives: ${items.count { it.archive }}, loose textures: ${items.count { !it.archive }}"))

        val run = Run(context, game, keep, part)
        try {
            // Программа упала на текстуре -- эту текстуру пропускаем; не хватило памяти -- меньше потоков. И заново с неготового.
            var attempts = 0
            while (!stopping) {
                when (val code = run.once(items)) {
                    0 -> break
                    5 -> Unit
                    9, 137 -> {
                        run.threads = maxOf(1, run.threads / 2)
                        run.batch = maxOf(4, run.batch / 2)
                        say(t("Не хватило памяти, продолжаю, потоков: ${run.threads}", "Out of memory, continuing with ${run.threads} threads"))
                    }
                    else -> if (!stopping) throw Failure(t("Программа перевода закрылась (код $code)", "The converter exited (code $code)"))
                }
                if (++attempts > 12) throw Failure(t("Слишком много сбоев подряд", "Too many failures in a row"))
                items = items.filter { it !in run.finished }
            }
        } finally {
            for (p in places(context, game)) p.tmp.deleteRecursively()
            run.summary()
        }
    }

    private class Run(val context: Context, val game: Game, val keep: Boolean, val part: String) {
        private val cores = Runtime.getRuntime().availableProcessors()
        private val ram = ActivityManager.MemoryInfo().also {
            (context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager).getMemoryInfo(it)
        }.totalMem
        var threads = if (ram < 3L shl 30) maxOf(1, cores / 2) else cores
        var batch = if (ram < 3L shl 30) 12 else if (ram < 6L shl 30) 32 else 64
        val finished = HashSet<Item>()
        private val skip = ArrayList<String>()
        private var textures = 0
        private var before = 0L
        private var after = 0L
        private var failed = 0
        private val began = System.nanoTime()

        fun once(items: List<Item>): Int {
            val work = File(Game.appRootOf(context), "converter").apply { mkdirs() }
            for (p in items.map { it.place }.distinctBy { it.mark }) p.prepare()
            val made = { i: Int -> File(items[i].place.tmp, "$i.${items[i].name.substringAfterLast('.')}") }
            val list = File(work, "job.txt")
            list.bufferedWriter().use { w ->
                for ((i, item) in items.withIndex()) w.write("${item.file.path}\t${made(i).path}\t${item.rel}\n")
            }
            val skipFile = File(work, "skip.txt").apply { writeText(skip.joinToString("") { it + "\n" }) }
            val program = File(context.applicationInfo.nativeLibraryDir, PROGRAM)
            if (!program.isFile) throw Failure(t("В этой сборке нет программы перевода", "This build has no converter"))
            val p = ProcessBuilder(program.path, "--job", list.path, "--threads", "$threads", "--batch", "$batch", "--skip", skipFile.path)
                .redirectErrorStream(true).start()
            process = p
            input = p.outputStream
            if (stopping) send("quit") // остановили, пока программа запускалась
            val watch = watch(p)
            var broken: Exception? = null
            try {
                read(p, items, made)
            } catch (e: Exception) {
                broken = e
                send("quit")
            }
            val code = p.waitFor()
            watch.interrupt()
            input = null
            process = null
            holdReason = ""
            if (broken != null && !stopping) throw broken
            return if (stopping) 0 else code
        }

        private fun read(p: Process, items: List<Item>, made: (Int) -> File) {
            var total = 1L
            var count = 0
            var needed = 0L
            var largest = 0L
            var current = ""
            val started = HashMap<Int, Long>()
            var base = 0L
            p.inputStream.bufferedReader().forEachLine { line ->
                if (!line.startsWith("@")) {
                    if (line.isNotBlank()) say(line)
                    return@forEachLine
                }
                val a = line.split('\t')
                val i = a.getOrNull(1)?.toIntOrNull() ?: 0
                when (a[0]) {
                    "@scan" -> {
                        title = part + t("Проверка файлов", "Checking files")
                        detail = items.getOrNull(i)?.name ?: ""
                        progress = i.toFloat() / items.size
                    }
                    "@need" -> {
                        val bytes = a[2].toLong()
                        needed += bytes
                        largest = maxOf(largest, bytes)
                    }
                    "@total" -> {
                        total = maxOf(1L, a[1].toLong())
                        count = a[2].toInt()
                        progress = 0f
                        if (count == 0) say(t("Всё уже переведено", "Everything is already converted"))
                        else {
                            say(t("К переводу: текстур $count, файлы на ${size(needed)}", "To convert: $count textures, files total ${size(needed)}"))
                            val free = StatFs(Game.appRootOf(context).path).availableBytes
                            val want = (if (keep) needed else largest) + SPARE
                            if (free < want)
                                throw Failure(t("Мало места: нужно ${size(want)}, свободно ${size(free)}", "Not enough space: ${size(want)} needed, ${size(free)} free"))
                        }
                        phase = Phase.WORK
                        base = System.nanoTime() - paused
                        send("go")
                    }
                    "@file" -> {
                        current = items[i].name
                        started[i] = System.nanoTime() - paused
                    }
                    "@p" -> {
                        val work = a[1].toLong()
                        val done = a[2].toInt()
                        progress = work.toFloat() / total
                        val spent = (System.nanoTime() - paused - base) / 1e9
                        val rest = if (spent > 8 && work > total / 100) (spent / work * (total - work)).toLong() else -1L
                        title = part + "${(progress * 100).toInt()}%" + if (rest >= 0) t(", осталось ", ", left ") + duration(rest) else ""
                        detail = (if (current.isEmpty()) "" else "$current   ") + t("текстур $done / $count", "textures $done / $count")
                    }
                    "@done" -> {
                        finish(items[i], made(i), a, started[i])
                        if (items[i].archive && started.containsKey(i)) {
                            current = ""
                            send("next")
                        }
                    }
                    "@crash" -> {
                        val name = a.getOrElse(1) { "" }
                        if (name.isEmpty()) throw Failure(t("Сбой программы перевода", "The converter crashed"))
                        skip.add(name)
                        say(t("Сбой на текстуре $name: пропускаю её", "Crashed on texture $name: skipping it"))
                    }
                }
            }
        }

        private fun finish(item: Item, made: File, a: List<String>, start: Long?) {
            val converted = a[3].toInt()
            val was = a[5].toLong()
            val now = a[6].toLong()
            when (a[2]) {
                "ok" -> {
                    swap(item, made, keep)
                    textures += converted
                    before += was
                    after += now
                    if (item.archive) {
                        val took = if (start != null) ", " + duration((System.nanoTime() - paused - start) / 1_000_000_000) else ""
                        say("${item.name}: " + t("текстур ", "textures ") + "$converted, ${size(was)} -> ${size(now)}$took")
                    }
                }
                "bad" -> say("${item.name}: " + t("архив не разобран, оставлен как есть", "unknown archive, left as is"))
                "fail" -> {
                    failed++
                    made.delete()
                    say("${item.name}: " + t("не получилось, оставлен как есть", "failed, left as is"))
                }
            }
            finished.add(item)
        }

        fun summary() {
            val took = duration((System.nanoTime() - began) / 1_000_000_000)
            if (textures > 0) say(t("Переведено текстур: $textures, было ${size(before)}, стало ${size(after)}, время $took",
                "Textures converted: $textures, ${size(before)} -> ${size(after)}, took $took"))
            if (failed > 0) say(t("Файлов с ошибкой: $failed", "Files failed: $failed"))
        }

        @Volatile private var paused = 0L // сколько простояли, нс: чтобы оценка времени не врала

        /** Нагрев, разряд, пауза и число потоков -- раз в секунду. */
        private fun watch(p: Process): Thread = thread(name = "converter-watch") {
            val power = context.getSystemService(Context.POWER_SERVICE) as PowerManager
            var sentPause = false
            var sentThreads = threads
            var last = System.nanoTime()
            try {
                while (p.isAlive) {
                    Thread.sleep(1000)
                    val battery = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
                    val heat = (battery?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0) ?: 0) / 10
                    val level = battery?.getIntExtra(BatteryManager.EXTRA_LEVEL, 100) ?: 100
                    val plugged = (battery?.getIntExtra(BatteryManager.EXTRA_PLUGGED, 1) ?: 1) != 0
                    val status = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) power.currentThermalStatus else 0
                    val held = holdReason.isNotEmpty()
                    // Остановка и продолжение -- на разных порогах, иначе дёргалось бы каждую секунду.
                    val hot = heat >= if (held) HEAT_RESUME else HEAT_PAUSE
                    val throttled = status >= if (held) PowerManager.THERMAL_STATUS_MODERATE else PowerManager.THERMAL_STATUS_SEVERE
                    val empty = !plugged && level <= if (held) 20 else 15
                    val reason = when {
                        hot || throttled -> t("остываю, $heat °C", "cooling down, $heat °C")
                        empty -> t("мало заряда, $level%", "low battery, $level%")
                        else -> ""
                    }
                    if (held != reason.isNotEmpty())
                        say(if (reason.isNotEmpty()) t("Пауза: ", "Paused: ") + reason else t("Продолжаю, $heat °C", "Resumed, $heat °C"))
                    holdReason = reason
                    val pause = userPaused || reason.isNotEmpty()
                    val now = System.nanoTime()
                    if (sentPause) paused += now - last
                    last = now
                    if (pause != sentPause) {
                        send(if (pause) "pause" else "resume")
                        sentPause = pause
                    }
                    val warm = status >= PowerManager.THERMAL_STATUS_MODERATE
                    val want = if (gentle || warm) maxOf(1, minOf(threads, cores / 2)) else threads
                    if (want != sentThreads) {
                        send("threads $want")
                        sentThreads = want
                    }
                }
            } catch (_: InterruptedException) {
            }
        }
    }

    private fun running(context: Context, game: Game): Boolean =
        (context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager).runningAppProcesses.orEmpty()
            .any { it.processName == game.processName(context) }

    @Volatile private var astc: Boolean? = null

    /** Умеет ли видеочип ASTC: без него движок распаковывал бы текстуры процессором, дольше и вчетверо тяжелее. */
    private fun hasAstc(): Boolean {
        astc?.let { return it }
        val display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
        val version = IntArray(2)
        if (!EGL14.eglInitialize(display, version, 0, version, 1)) return true // не узнали -- не мешаем
        val config = arrayOfNulls<EGLConfig>(1)
        val found = IntArray(1)
        EGL14.eglChooseConfig(display, intArrayOf(EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
            EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE), 0, config, 0, 1, found, 0)
        if (found[0] == 0) return true
        val glContext = EGL14.eglCreateContext(display, config[0], EGL14.EGL_NO_CONTEXT,
            intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE), 0)
        val surface = EGL14.eglCreatePbufferSurface(display, config[0], intArrayOf(EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE), 0)
        var ok = true
        if (EGL14.eglMakeCurrent(display, surface, surface, glContext)) {
            val extensions = GLES20.glGetString(GLES20.GL_EXTENSIONS).orEmpty()
            ok = "texture_compression_astc" in extensions
            if (!ok) say(t("Видеочип: ", "GPU: ") + GLES20.glGetString(GLES20.GL_RENDERER))
        }
        // Дисплей не закрываем (eglTerminate): им в этом же процессе рисует сам лаунчер.
        EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
        EGL14.eglDestroySurface(display, surface)
        EGL14.eglDestroyContext(display, glContext)
        astc = ok
        return ok
    }

    private const val PROGRAM = "libxrconvert.so"
    private const val SPARE = 400L shl 20
    const val HEAT_PAUSE = 45 // °C батареи; 865 на всех ядрах и на зарядке доходил до 43
    private const val HEAT_RESUME = 42
}

/** Держит перевод живым, когда лаунчер свёрнут: уведомление с процентами и запрет сна процессора. */
class ConverterService : Service() {
    private var worker: Thread? = null

    override fun onBind(intent: Intent?): IBinder? = null

    private fun notification(): Notification {
        val manager = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            manager.createNotificationChannel(NotificationChannel(CHANNEL, "Converter", NotificationManager.IMPORTANCE_LOW))
        val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            Notification.Builder(this, CHANNEL) else @Suppress("DEPRECATION") Notification.Builder(this)
        val open = PendingIntent.getActivity(this, 0, Intent(this, LauncherActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT), PendingIntent.FLAG_IMMUTABLE)
        return builder
            .setSmallIcon(applicationInfo.icon)
            .setContentTitle(Converter.title)
            .setContentText(Converter.holdReason.ifEmpty { Converter.detail })
            .setProgress(1000, (Converter.progress * 1000).toInt(), false)
            .setContentIntent(open)
            .setOnlyAlertOnce(true)
            .setOngoing(true)
            .build()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q)
                startForeground(ID, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
            else
                startForeground(ID, notification())
        } catch (e: Exception) {
            LauncherLog.write("конвертер: служба без уведомления: $e")
        }
        if (worker?.isAlive == true) return START_NOT_STICKY
        worker = thread(name = "converter") {
            val lock = (getSystemService(POWER_SERVICE) as PowerManager).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "stalker:converter")
            lock.acquire(12L * 60 * 60 * 1000)
            val manager = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
            val ticker = thread(name = "converter-note") {
                try {
                    while (true) {
                        Thread.sleep(2000)
                        manager.notify(ID, notification())
                    }
                } catch (_: InterruptedException) {
                }
            }
            try {
                Converter.run(this)
            } finally {
                ticker.interrupt()
                ticker.join()
                if (lock.isHeld) lock.release()
                @Suppress("DEPRECATION")
                stopForeground(true)
                stopSelf()
            }
        }
        return START_NOT_STICKY
    }

    private companion object {
        const val CHANNEL = "converter"
        const val ID = 2
    }
}
