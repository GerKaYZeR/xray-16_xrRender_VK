package app.stalker.callofpripyat

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import net.sf.sevenzipjbinding.ExtractAskMode
import net.sf.sevenzipjbinding.ExtractOperationResult
import net.sf.sevenzipjbinding.IArchiveExtractCallback
import net.sf.sevenzipjbinding.IInArchive
import net.sf.sevenzipjbinding.ISequentialOutStream
import net.sf.sevenzipjbinding.PropID
import net.sf.sevenzipjbinding.SevenZip
import net.sf.sevenzipjbinding.SevenZipException
import net.sf.sevenzipjbinding.impl.RandomAccessFileInStream
import java.io.File
import java.io.InputStream
import java.io.OutputStream
import java.io.RandomAccessFile
import java.nio.charset.Charset
import java.util.Locale
import java.util.zip.CRC32
import java.util.zip.ZipFile

/**
 * Состояние установки мода, которое игра читает каждый кадр (команда mods_inst_poll -> modStatus()) и показывает своим
 * окном (ui_mod_install.script). Поля пишет поток установки, читает поток игры.
 *
 * Строка состояния (поля через «|», слова -- коды, переводит сама игра):
 *   idle | pick | copy|%|имя | scan|0|имя | conflict|число|имя;имя;... | install|%|имя|сделано|всего
 *   done|файлов|архивов|bin|вариантов | error|код|подробности | delete|%|имя | deleted|файлов
 */
object ModUi {
    @Volatile var phase = "idle"
    @Volatile var pct = 0
    @Volatile var text = ""
    @Volatile var done = 0
    @Volatile var total = 0
    @Volatile var detail = ""
    @Volatile var cancel = false
    @Volatile var job: ModInstaller.Job? = null
    @Volatile var report: ModInstaller.Report? = null

    private fun clean(s: String, max: Int, keepSemi: Boolean = false): String {
        val t = s.replace('|', '_').let { if (keepSemi) it else it.replace(';', '_') }.replace('\n', ' ')
        return if (t.length > max) "…" + t.substring(t.length - max + 1) else t
    }

    fun busy() = phase != "idle"

    /** Идёт работа (нельзя начинать новую). Итоговые состояния (done, deleted, error, conflict) работой не считаются: старое окно закрыли, не нажав OK -- не должно мешать новому запуску (14.11). */
    fun active() = phase in setOf("pick", "copy", "scan", "install", "finish", "delete", "count")

    /** Начать новую операцию, не проходя через «idle»: игра опрашивает состояние в другом потоке и принимала мгновенный idle за отмену. */
    fun begin(p: String) {
        pct = 0; text = ""; done = 0; total = 0; detail = ""; cancel = false
        job?.tmp?.delete()
        job = null; report = null
        phase = p
    }

    fun reset() {
        phase = "idle"; pct = 0; text = ""; done = 0; total = 0; detail = ""; cancel = false
        job?.tmp?.delete()
        job = null; report = null
    }

    fun status(): String {
        val p = phase
        val s = when (p) {
            "copy", "scan" -> "$p|$pct|${clean(text, 40)}"
            "install", "delete", "finish" -> "$p|$pct|${clean(text, 40)}|$done|$total"
            "count" -> "count|0||$done|0"
            "conflict" -> "conflict|$total|${clean(detail, 120, true)}"
            "done" -> {
                val r = report
                "done|${r?.files ?: 0}|${r?.archives ?: 0}|${if (r?.skippedBin == true) 1 else 0}|${r?.variants ?: 0}"
            }
            "deleted" -> "deleted|$done"
            "error" -> "error|${clean(text, 24)}|${clean(detail, 90)}"
            else -> p
        }
        return s
    }
}

/**
 * Установка мода из архива (zip, 7z, rar, rar5) или папки в папку модов (`STALKER/<игра>` в общей памяти), как на ПК кладут
 * в папку игры. Две фазы: analyze -- найти данные мода и проверить конфликты с уже лежащими файлами; install -- записать.
 *
 * Что считается данными мода (по порядку):
 *  1. папка gamedata на любой глубине -- берётся самая верхняя; всё, что внутри, ложится в gamedata/ папки модов, а
 *     архивы игры (.db*, .xdb*) рядом с ней -- в mods/;
 *  2. архивы игры (.db*, .xdb*) без gamedata -- в mods/;
 *  3. папки configs, scripts, textures, meshes, sounds и другие из состава gamedata без самой gamedata -- их содержимое
 *     ложится в gamedata/.
 * Папка bin пропускается: там программа для Windows (xrEngine.exe, dll), у порта свой движок. Readme и прочее в корне не
 * нужны. Имена приводятся к нижнему регистру: файловая система телефона различает регистр, а движок -- нет.
 */
object ModInstaller {
    class Report(
        var files: Int = 0,
        var archives: Int = 0,
        var skippedBin: Boolean = false,
        var variants: Int = 0
    )

    class Item(val rel: String, val size: Long, val src: String, val idx: Int, val crc: Long, val uri: Uri?)

    class Job(
        val label: String,
        val kind: Int, // 0 zip, 1 7z/rar (7-Zip-JBinding), 2 папка, 3 архив игры целиком
        val items: List<Item>,
        val conflicts: List<String>,
        val identical: Set<Int>,
        val report: Report,
        val tmp: File?
    ) {
        val bytes: Long get() = items.sumOf { it.size }
    }

    class Failure(val code: String, val detail: String = "") : Exception(code)

    private val gamedataDirs = setOf(
        "ai", "anims", "configs", "levels", "meshes", "scripts", "shaders", "sounds", "spawns", "textures", "config", "fonts"
    )
    private const val TRASH = ".mod_trash"
    private val junkNames = setOf(".ds_store", "thumbs.db", "desktop.ini")

    // Папки в корне папки модов, которые движок пропускает при сканировании (LocatorAPI.cpp, android_scan_mods) или которые
    // принадлежат игре и приложению: «Удалить моды» их не трогает.
    private val protectedDirs = setOf(
        "bin", "_appdata_", "savedgames", "logs", "screenshots", "reports", "cdb_cache", "dump"
    )

    /**
     * Архив игры/мода: .db, .db0..dbz, .xdb, .xdb0.. -- те же расширения, что ищет движок (LocatorAPI.cpp: «.db»*,
     * «.xdb»*). Thumbs.db и подобные отсеиваются раньше (junkNames).
     */
    private fun isGameArchive(name: String): Boolean {
        val ext = name.substringAfterLast('.', "")
        return name.contains('.') && (ext.startsWith("db") || ext.startsWith("xdb"))
    }

    /** Куда класть файл с таким путём внутри источника (null -- не нужен). Пути уже нормализованы и в нижнем регистре. */
    class Plan(paths: List<List<String>>, val report: Report) {
        private var root = -1
        private var prefix: List<String> = emptyList()
        private var mode = 0 // 1 -- есть gamedata, 2 -- только архивы, 3 -- известные папки

        init {
            var best: Int? = null
            var bestPrefix: List<String>? = null
            val prefixes = HashSet<List<String>>()
            for (p in paths) {
                val i = p.indexOf("gamedata")
                if (i in 0 until p.size - 1) {
                    prefixes.add(p.subList(0, i))
                    if (best == null || i < best || (i == best && joinKey(p.subList(0, i)) < joinKey(bestPrefix!!))) {
                        best = i
                        bestPrefix = p.subList(0, i)
                    }
                }
            }
            if (best != null) {
                mode = 1
                root = best
                prefix = bestPrefix!!
                report.variants = prefixes.size
            } else if (paths.any { isGameArchive(it.last()) && !it.contains("bin") }) {
                mode = 2
            } else {
                var bestJ: Int? = null
                var bestP: List<String>? = null
                for (p in paths) {
                    val j = p.indexOfFirst { it in gamedataDirs }
                    if (j in 0 until p.size - 1 && (bestJ == null || j < bestJ || (j == bestJ && joinKey(p.subList(0, j)) < joinKey(bestP!!)))) {
                        bestJ = j
                        bestP = p.subList(0, j)
                    }
                }
                if (bestJ != null) {
                    mode = 3
                    root = bestJ
                    prefix = bestP!!
                }
            }
        }

        private fun joinKey(l: List<String>) = l.joinToString("/")

        fun found() = mode != 0

        fun target(p: List<String>): String? {
            // bin -- программа для Windows. Внутри gamedata папка с таким именем -- уже данные мода.
            val underGamedata = mode == 1 && p.size > root && p[root] == "gamedata"
            if (!underGamedata && p.subList(0, p.size - 1).contains("bin")) {
                report.skippedBin = true
                return null
            }
            val name = p.last()
            when (mode) {
                1 -> {
                    if (p.size > root + 1 && p.subList(0, root) == prefix && p[root] == "gamedata")
                        return p.subList(root, p.size).joinToString("/")
                    // Архив мода лежит не обязательно рядом с gamedata (Мод\db\...): любой, кроме bin.
                    if (isGameArchive(name)) {
                        report.archives++
                        return "mods/$name"
                    }
                }
                2 -> if (isGameArchive(name)) {
                    report.archives++
                    return "mods/$name"
                }
                3 -> if (p.size > root + 1 && p.subList(0, root) == prefix && p[root] in gamedataDirs)
                    return "gamedata/" + p.subList(root, p.size).joinToString("/")
            }
            return null
        }
    }

    private fun normalize(raw: String): List<String>? {
        val parts = raw.replace('\\', '/').split('/').filter { it.isNotEmpty() && it != "." }
        if (parts.isEmpty() || parts.any { it == ".." }) return null
        val low = parts.map { it.lowercase(Locale.ROOT) }
        if (low.any { it == "__macosx" } || low.last() in junkNames || low.last().startsWith("._")) return null
        return low
    }

    private fun displayName(ctx: Context, uri: Uri): String {
        try {
            ctx.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                if (it.moveToFirst()) return it.getString(0) ?: ""
            }
        } catch (_: Exception) {
        }
        return uri.lastPathSegment?.substringAfterLast('/') ?: "mod"
    }

    private fun displaySize(ctx: Context, uri: Uri): Long {
        try {
            ctx.contentResolver.query(uri, arrayOf(OpenableColumns.SIZE), null, null, null)?.use {
                if (it.moveToFirst() && !it.isNull(0)) return it.getLong(0)
            }
        } catch (_: Exception) {
        }
        return -1
    }

    private var sevenZipReady = false

    private fun ensureSevenZip() {
        if (sevenZipReady) return
        try {
            System.loadLibrary("7-Zip-JBinding")
            SevenZip.initLoadedLibraries()
            sevenZipReady = true
        } catch (e: Throwable) {
            throw Failure("sevenzip", e.message ?: e.javaClass.simpleName)
        }
    }

    private fun checkCancel() {
        if (ModUi.cancel) throw Failure("cancel")
    }

    private fun crcOf(f: File): Long {
        val c = CRC32()
        f.inputStream().use { input ->
            val buf = ByteArray(1 shl 16)
            while (true) {
                val n = input.read(buf)
                if (n < 0) break
                c.update(buf, 0, n)
            }
        }
        return c.value
    }

    /** Сравнение с тем, что уже лежит в папке модов: тот же размер (и CRC, если известен) -- файл тот же, иначе -- конфликт. */
    private fun findConflicts(dest: File, items: List<Item>): Pair<List<String>, Set<Int>> {
        val conflicts = ArrayList<String>()
        val same = HashSet<Int>()
        for ((i, it) in items.withIndex()) {
            val f = File(dest, it.rel)
            if (!f.isFile) continue
            if (f.length() != it.size) {
                conflicts.add(it.rel)
            } else if (it.crc >= 0 && crcOf(f) != it.crc) {
                conflicts.add(it.rel)
            } else {
                same.add(i)
            }
            if (i % 50 == 0) checkCancel()
        }
        return conflicts to same
    }

    // ---- Фаза 1: разбор источника ----------------------------------------------------------------------------------

    fun analyzeArchive(ctx: Context, uri: Uri, dest: File): Job {
        val name = displayName(ctx, uri)
        val tmp = File(ctx.cacheDir, "mod_install_" + System.nanoTime() + ".bin")
        ModUi.phase = "copy"; ModUi.text = name; ModUi.pct = 0
        val size = displaySize(ctx, uri)
        try {
            ctx.contentResolver.openInputStream(uri)?.use { input ->
                tmp.outputStream().use { out ->
                    val buf = ByteArray(1 shl 16)
                    var done = 0L
                    var lastPct = -1
                    while (true) {
                        checkCancel()
                        val n = input.read(buf)
                        if (n < 0) break
                        out.write(buf, 0, n)
                        done += n
                        if (size > 0) {
                            val p = (done * 100 / size).toInt().coerceIn(0, 100)
                            if (p != lastPct) { lastPct = p; ModUi.pct = p }
                        }
                    }
                }
            } ?: throw Failure("open")
            ModUi.phase = "scan"; ModUi.pct = 0
            val head = ByteArray(8)
            tmp.inputStream().use { it.read(head) }
            val isZip = head[0] == 'P'.code.toByte() && head[1] == 'K'.code.toByte()
            val is7z = head[0] == '7'.code.toByte() && head[1] == 'z'.code.toByte() && head[2] == 0xBC.toByte()
            val isRar = head[0] == 'R'.code.toByte() && head[1] == 'a'.code.toByte() && head[2] == 'r'.code.toByte() && head[3] == '!'.code.toByte()
            val report = Report()
            val job = when {
                isZip -> analyzeZip(tmp, dest, name, report)
                is7z || isRar -> analyze7z(tmp, dest, name, report)
                isGameArchive(name.lowercase(Locale.ROOT)) -> {
                    if (tmp.length() <= 0L) throw Failure("nodata")
                    val items = listOf(Item("mods/" + name.lowercase(Locale.ROOT), tmp.length(), name, 0, -1, null))
                    report.archives = 1
                    val (c, s) = findConflicts(dest, items)
                    Job(name, 3, items, c, s, report, tmp)
                }
                else -> throw Failure("notarchive")
            }
            return job
        } catch (e: Throwable) {
            tmp.delete()
            throw e
        }
    }

    // Имена файлов в zip, сделанном русской Windows-программой, лежат в кодировке IBM866, а не UTF-8. Новый ZipFile
    // (Android 16) декодирует имена лениво: конструктор проходит, а «MALFORMED[1]» вылетает позже, при переборе
    // записей, -- мимо прежнего запасного пути. Поэтому имена проверяются здесь же, до выбора кодировки.
    private fun openZip(file: File): ZipFile {
        try {
            val z = ZipFile(file, Charsets.UTF_8)
            try {
                val en = z.entries()
                while (en.hasMoreElements()) en.nextElement().name
                return z
            } catch (e: Exception) {
                z.close()
            }
        } catch (_: Exception) {
        }
        return ZipFile(file, Charset.forName("IBM866"))
    }

    private fun analyzeZip(file: File, dest: File, label: String, report: Report): Job {
        val zip = openZip(file)
        zip.use {
            val entries = zip.entries().toList().filter { !it.isDirectory }
            val parsed = entries.mapNotNull { e -> normalize(e.name)?.let { e to it } }
            val plan = Plan(parsed.map { it.second }, report)
            if (!plan.found()) throw Failure("nodata")
            val items = ArrayList<Item>()
            for ((e, p) in parsed) {
                val rel = plan.target(p) ?: continue
                items.add(Item(rel, e.size, e.name, items.size, e.crc, null))
            }
            if (items.isEmpty() || items.none { it.size > 0 }) throw Failure("nodata") // пустой мод (нет ни одного непустого файла) не ставим
            val (c, s) = findConflicts(dest, items)
            return Job(label, 0, items, c, s, report, file)
        }
    }

    private fun analyze7z(file: File, dest: File, label: String, report: Report): Job {
        ensureSevenZip()
        val raf = RandomAccessFile(file, "r")
        try {
            val arc = SevenZip.openInArchive(null, RandomAccessFileInStream(raf))
            try {
                val parsed = ArrayList<Triple<Int, List<String>, Long>>()
                val crcs = HashMap<Int, Long>()
                for (i in 0 until arc.numberOfItems) {
                    if (arc.getProperty(i, PropID.IS_FOLDER) == true) continue
                    val path = arc.getProperty(i, PropID.PATH) as? String ?: continue
                    val p = normalize(path) ?: continue
                    val size = (arc.getProperty(i, PropID.SIZE) as? Number)?.toLong() ?: 0L
                    parsed.add(Triple(i, p, size))
                    (arc.getProperty(i, PropID.CRC) as? Number)?.let { crcs[i] = it.toLong() and 0xFFFFFFFFL }
                }
                val plan = Plan(parsed.map { it.second }, report)
                if (!plan.found()) throw Failure("nodata")
                val items = ArrayList<Item>()
                for ((i, p, size) in parsed) {
                    val rel = plan.target(p) ?: continue
                    items.add(Item(rel, size, "", i, crcs[i] ?: -1, null))
                }
                if (items.isEmpty() || items.none { it.size > 0 }) throw Failure("nodata") // пустой мод не ставим
                val (c, s) = findConflicts(dest, items)
                return Job(label, 1, items, c, s, report, file)
            } finally {
                arc.close()
            }
        } catch (e: SevenZipException) {
            throw Failure("fail", e.message ?: "7z")
        } finally {
            raf.close()
        }
    }

    fun analyzeTree(ctx: Context, tree: Uri, dest: File): Job {
        val rootId = DocumentsContract.getTreeDocumentId(tree)
        val label = rootId.substringAfterLast('/').substringAfterLast(':').ifEmpty { "mod" }
        ModUi.phase = "scan"; ModUi.text = label; ModUi.pct = 0
        val found = ArrayList<Triple<List<String>, Uri, Long>>()
        fun walk(docId: String, path: List<String>) {
            checkCancel()
            val children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, docId)
            ctx.contentResolver.query(
                children,
                arrayOf(
                    DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                    DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                    DocumentsContract.Document.COLUMN_MIME_TYPE,
                    DocumentsContract.Document.COLUMN_SIZE
                ),
                null, null, null
            )?.use { c ->
                val list = ArrayList<List<Any>>()
                while (c.moveToNext())
                    list.add(listOf(c.getString(0), c.getString(1) ?: "", c.getString(2) ?: "", if (c.isNull(3)) 0L else c.getLong(3)))
                for (row in list) {
                    val id = row[0] as String
                    val nm = row[1] as String
                    if (row[2] == DocumentsContract.Document.MIME_TYPE_DIR) walk(id, path + nm)
                    else found.add(Triple(path + nm, DocumentsContract.buildDocumentUriUsingTree(tree, id), row[3] as Long))
                }
            }
            ModUi.text = label + " (" + found.size + ")"
        }
        walk(rootId, emptyList())
        val parsed = found.mapNotNull { (p, u, s) -> normalize(p.joinToString("/"))?.let { Triple(it, u, s) } }
        val report = Report()
        val plan = Plan(parsed.map { it.first }, report)
        if (!plan.found()) throw Failure("nodata")
        val items = ArrayList<Item>()
        for ((p, u, s) in parsed) {
            val rel = plan.target(p) ?: continue
            items.add(Item(rel, s, "", items.size, -1, u))
        }
        if (items.isEmpty()) throw Failure("nodata")
        val (c, s) = findConflicts(dest, items)
        return Job(label, 2, items, c, s, report, null)
    }

    // ---- Фаза 2: запись ---------------------------------------------------------------------------------------------

    private class Counter(val total: Long) {
        var written = 0L
        var lastPct = -1
        fun add(n: Number) {
            written += n.toLong()
            val p = if (total > 0) (written * 100 / total).toInt().coerceIn(0, 100) else 0
            if (p != lastPct) { lastPct = p; ModUi.pct = p }
        }
    }

    private fun copyTo(input: InputStream, out: OutputStream, counter: Counter) {
        val buf = ByteArray(1 shl 16)
        while (true) {
            val n = input.read(buf)
            if (n < 0) break
            out.write(buf, 0, n)
            counter.add(n)
            if (ModUi.cancel) throw Failure("cancel")
        }
    }

    private fun openOut(dest: File, rel: String): OutputStream? {
        val out = File(dest, rel)
        val parent = out.parentFile ?: return null
        if (parent.exists() && !parent.isDirectory) return null
        parent.mkdirs()
        if (out.isDirectory) return null
        return out.outputStream().buffered(1 shl 16)
    }

    /**
     * Установка в два шага: все файлы пишутся в служебную папку рядом с модами, и только когда запись закончена целиком и
     * игрок не нажал «Отмена», переносятся на место. Отмена (или ошибка) посреди записи ничего в папке модов не меняет:
     * служебная папка просто удаляется.
     */
    fun install(ctx: Context, job: Job, dest: File) {
        val stage = File(dest, ".mod_staging")
        stage.deleteRecursively()
        try {
            writeAll(ctx, job, stage)
            checkCancel()
            // Перенос на место и уборка занимают время (десятки тысяч файлов на общей памяти): показываем отдельный этап с полоской,
            // иначе окно застывает на 100 % и кажется, что установка зависла (14.11). Отменить его уже нельзя.
            ModUi.phase = "finish"; ModUi.pct = 0; ModUi.done = 0; ModUi.total = 0; ModUi.text = ""
            commitStage(stage, dest)
            job.report.files = job.items.size
            recordInstalled(dest, job.items.map { it.rel })
        } finally {
            stage.deleteRecursively()
        }
    }

    /** Переносит записанное из служебной папки на место (rename на том же разделе -- мгновенно). */
    private fun commitStage(stage: File, dest: File) {
        val root = stage.canonicalPath + File.separator
        val staged = stage.walkTopDown().filter { it.isFile }.toList()
        ModUi.total = staged.size
        staged.forEach { f ->
            val rel = f.canonicalPath.removePrefix(root)
            ModUi.text = f.name
            val target = File(dest, rel)
            target.parentFile?.mkdirs()
            if (target.exists()) target.delete()
            if (!f.renameTo(target)) {
                f.copyTo(target, overwrite = true)
                f.delete()
            }
            ModUi.done = ModUi.done + 1
            if (ModUi.total > 0) ModUi.pct = ModUi.done * 100 / ModUi.total
        }
        ModUi.pct = 100
    }

    private fun writeAll(ctx: Context, job: Job, dest: File) {
        val counter = Counter(job.bytes)
        ModUi.phase = "install"; ModUi.pct = 0; ModUi.done = 0; ModUi.total = job.items.size
        var written = 0
        fun fileDone(it: Item, skipped: Boolean) {
            if (!skipped) written++
            ModUi.done = ModUi.done + 1
        }
        when (job.kind) {
            0 -> {
                val zip = openZip(job.tmp!!)
                zip.use {
                    for ((i, item) in job.items.withIndex()) {
                        checkCancel()
                        ModUi.text = item.rel.substringAfterLast('/')
                        if (i in job.identical) {
                            counter.add(item.size.toInt()); fileDone(item, true); continue
                        }
                        val e = zip.getEntry(item.src) ?: continue
                        val out = openOut(dest, item.rel)
                        if (out != null) out.use { o -> zip.getInputStream(e).use { copyTo(it, o, counter) } }
                        fileDone(item, false)
                    }
                }
            }
            1 -> {
                ensureSevenZip()
                val raf = RandomAccessFile(job.tmp, "r")
                try {
                    val arc = SevenZip.openInArchive(null, RandomAccessFileInStream(raf))
                    try {
                        val byIndex = HashMap<Int, Pair<Int, Item>>()
                        for ((i, item) in job.items.withIndex()) if (i !in job.identical) byIndex[item.idx] = i to item
                        for (i in job.identical) { counter.add(job.items[i].size.toInt()); ModUi.done = ModUi.done + 1 }
                        val indices = byIndex.keys.sorted().toIntArray()
                        if (indices.isNotEmpty()) {
                            arc.extract(indices, false, object : IArchiveExtractCallback {
                                private var cur: OutputStream? = null
                                override fun setTotal(total: Long) {}
                                override fun setCompleted(complete: Long) {}
                                override fun getStream(index: Int, mode: ExtractAskMode): ISequentialOutStream? {
                                    if (ModUi.cancel) throw SevenZipException("cancel")
                                    if (mode != ExtractAskMode.EXTRACT) return null
                                    val entry = byIndex[index] ?: return null
                                    ModUi.text = entry.second.rel.substringAfterLast('/')
                                    cur = openOut(dest, entry.second.rel)
                                    val o = cur ?: return ISequentialOutStream { it.size }
                                    return ISequentialOutStream { data ->
                                        if (ModUi.cancel) throw SevenZipException("cancel")
                                        o.write(data)
                                        counter.add(data.size)
                                        data.size
                                    }
                                }
                                override fun prepareOperation(mode: ExtractAskMode) {}
                                override fun setOperationResult(result: ExtractOperationResult) {
                                    try { cur?.close() } catch (_: Exception) {}
                                    cur = null
                                    written++
                                    ModUi.done = ModUi.done + 1
                                    if (result != ExtractOperationResult.OK)
                                        throw SevenZipException("extract: $result")
                                }
                            })
                        }
                    } finally {
                        arc.close()
                    }
                } catch (e: SevenZipException) {
                    if (ModUi.cancel) throw Failure("cancel")
                    throw Failure("fail", e.message ?: "7z")
                } finally {
                    raf.close()
                }
            }
            2 -> {
                for ((i, item) in job.items.withIndex()) {
                    ModUi.text = item.rel.substringAfterLast('/')
                    val out = openOut(dest, item.rel)
                    if (out != null) {
                        out.use { o -> ctx.contentResolver.openInputStream(item.uri!!)?.use { copyTo(it, o, counter) } }
                    }
                    fileDone(item, false)
                }
            }
            3 -> {
                val item = job.items[0]
                ModUi.text = item.rel.substringAfterLast('/')
                val out = openOut(dest, item.rel) ?: throw Failure("fail", item.rel)
                out.use { o -> job.tmp!!.inputStream().use { copyTo(it, o, counter) } }
                fileDone(item, false)
            }
        }
    }

    // ---- Журнал установленных файлов ---------------------------------------------------------------------------

    /** Журнал файлов, добавленных кнопкой «Установить моды» (по строке на файл, путь от папки модов). */
    private fun manifestFile(root: File) = File(root, "mods_installed.txt")

    /**
     * Дописывает в журнал файлы установленного мода: «Удалить моды» убирает по нему и их тоже -- где бы они ни лежали,
     * в том числе архивы мода, поставленные в корень папки (gamedata.dbe и т. п.), а не в mods/.
     */
    private fun recordInstalled(root: File, rels: List<String>) {
        try {
            val f = manifestFile(root)
            val known = LinkedHashSet<String>()
            if (f.isFile) f.readLines(Charsets.UTF_8).forEach { if (it.isNotBlank()) known.add(it.trim()) }
            val before = known.size
            rels.forEach { known.add(it.replace('\\', '/')) }
            f.writeText(known.joinToString("\n") + "\n", Charsets.UTF_8)
            android.util.Log.i("ModInstaller", "журнал установленных модов: +" + (known.size - before) + " файлов, всего " + known.size)
        } catch (e: Exception) {
            android.util.Log.w("ModInstaller", "не удалось записать журнал установленных модов: $e")
        }
    }

    /** Файлы из журнала установки (существующие, внутри папки модов). */
    private fun installedFiles(root: File): List<File> {
        val f = manifestFile(root)
        if (!f.isFile) return emptyList()
        val rootPath = root.canonicalPath + File.separator
        return f.readLines(Charsets.UTF_8).mapNotNull { line ->
            val rel = line.trim()
            if (rel.isEmpty() || rel.contains("..")) return@mapNotNull null
            val file = File(root, rel)
            if (file.isFile && file.canonicalPath.startsWith(rootPath)) file else null
        }
    }

    /** Архивы игры прямо в корне папки модов: официальные лежат в данных приложения, так что это архивы модов. */
    private fun rootArchives(root: File): List<File> =
        (root.listFiles() ?: emptyArray()).filter { it.isFile && isGameArchive(it.name.lowercase(Locale.ROOT)) }

    // ---- Удалить моды --------------------------------------------------------------------------------------------

    /**
     * Удаляет моды из папки модов: gamedata, mods и остальные папки, кроме служебных (логи, снимки экрана, сохранения,
     * кэши шейдеров и т.п. -- protectedDirs и shaders_cache*). Файлы в корне (user.ltx, раскладка, кэши) не трогаются, кроме архивов игры (.db*, .xdb*) и файлов из журнала mods_installed.txt.
     */
    /** Возвращает число стёртых файлов, -1 -- удаление отменено игроком. */
    fun deleteMods(root: File): Int {
        val targets = (root.listFiles() ?: emptyArray()).filter {
            it.isDirectory && it.name.lowercase(Locale.ROOT).let { n -> n !in protectedDirs && !n.startsWith("shaders_cache") && !n.startsWith("vk_") && n != TRASH }
        }
        // Файлы из журнала установки (в том числе вне папок -- в корне) и архивы корня: gamedata.dbe и т. п. раньше не удалялись.
        val extra = (installedFiles(root) + rootArchives(root)).distinctBy { it.canonicalPath }
        ModUi.phase = "delete"; ModUi.pct = 0; ModUi.done = 0; ModUi.total = 0; ModUi.text = ""
        // Этап 1 (мгновенный, его можно отменить): всё, что составляет мод, переносится в корзину одним переименованием.
        // Движок корзину не читает, так что мод либо ещё есть целиком, либо уже убран целиком -- «наполовину удалённого» мода
        // (скрипты убраны, конфиги остались) больше не бывает, а такой мод ломал загрузку сохранений.
        val trash = File(root, TRASH)
        trash.mkdirs()
        val moved = ArrayList<Pair<File, File>>() // (куда перенесено, откуда)
        var seq = 0
        fun rollback() {
            for ((to, from) in moved.asReversed()) {
                try { from.parentFile?.mkdirs(); to.renameTo(from) } catch (_: Exception) {}
            }
            moved.clear()
        }
        try {
            for (f in targets + extra) {
                if (ModUi.cancel) { rollback(); ModUi.cancel = false; ModUi.reset(); return -1 }
                ModUi.text = f.name
                val to = File(trash, "m" + System.currentTimeMillis() + "_" + (seq++) + "_" + f.name)
                // Файл из журнала установки уже мог пропасть (убран вручную, другой установкой): убирать нечего (16.11, «не удаляется мод»)
                if (!f.exists()) continue
                if (!f.renameTo(to)) {
                    // переименование не вышло (файл открыт, другая файловая система): копия в корзину и удаление исходного
                    val ok = try { if (f.isDirectory) f.copyRecursively(to, true) else { f.copyTo(to, true); true } } catch (_: Exception) { false }
                    if (!ok || !(if (f.isDirectory) f.deleteRecursively() else f.delete())) throw java.io.IOException("не удалось убрать " + f.name)
                }
                moved.add(to to f)
            }
        } catch (e: Exception) {
            rollback()
            throw e
        }
        // Этап 2: корзина стирается с полоской. Мод уже убран, отмена здесь только прерывает стирание (остаток сотрётся при
        // следующем удалении).
        // Подсчёт файлов для полоски на общей памяти идёт долго: до него полоска стояла на нуле, и удаление казалось не начатым.
        // Теперь это отдельный этап с живым счётчиком.
        ModUi.phase = "count"; ModUi.done = 0; ModUi.pct = 0
        var total = 0
        fun count(f: File) {
            if (f.isDirectory) f.listFiles()?.forEach { count(it) }
            else { total++; if (total % 100 == 0) ModUi.done = total }
        }
        count(trash)
        ModUi.total = total; ModUi.done = 0; ModUi.pct = 0
        ModUi.cancel = false
        ModUi.phase = "delete"
        fun del(f: File) {
            if (ModUi.cancel) return
            if (f.isDirectory) {
                f.listFiles()?.forEach { del(it) }
                f.delete()
            } else {
                ModUi.text = f.name
                f.delete()
                ModUi.done = ModUi.done + 1
                if (total > 0) ModUi.pct = ModUi.done * 100 / total
            }
        }
        trash.listFiles()?.forEach { del(it) }
        if (!ModUi.cancel) trash.delete()
        manifestFile(root).delete()
        return ModUi.done
    }
}
