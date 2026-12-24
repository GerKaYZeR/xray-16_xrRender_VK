package app.stalker.callofpripyat

import android.content.Context
import android.net.Uri
import android.os.Environment
import android.os.StatFs
import android.provider.DocumentsContract
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.util.Locale

/**
 * Лицензионные архивы игры (.db) в папке ресурсов приложения.
 *
 * Патч (APK без вшитых архивов) приносит только gamedata порта: без архивов игры движок падал при загрузке.
 * Теперь лаунчер сначала проверяет архивы и нужную версию (ТЧ 1.0006, ЧН 1.5.10, ЗП 1.6.02), а если их нет --
 * ищет установленную игру сам (память телефона и карта), а не найдёт -- просит выбрать папку и копирует архивы оттуда.
 *
 * Раскладка папки ресурсов -- как в полном APK: архивы ТЧ лежат в корне, у ЧН и ЗП -- в resources/, levels/,
 * patches/, mp/, localization/ (язык -- подпапкой: localization/rus/xrussian.db; так движок находит языки).
 * Установка с ПК раскладывает языки плоско (Localization/xrussian.db) -- при копировании они переносятся в подпапки.
 */
class GameFiles(context: Context, private val root: File) {
    enum class Game { SOC, CS, COP }

    enum class State { OK, MISSING, OLD_VERSION }

    class Progress(val doneBytes: Long, val totalBytes: Long, val name: String)

    class NoSpaceException(val needBytes: Long, val freeBytes: Long) : IOException("no space")

    val game: Game = when {
        context.packageName.endsWith("shadowofchernobyl") -> Game.SOC
        context.packageName.endsWith("callofpripyat") -> Game.COP
        else -> Game.CS
    }

    val version: String = when (game) {
        Game.SOC -> "1.0006"
        Game.CS -> "1.5.10"
        Game.COP -> "1.6.02"
    }

    /** Без чего игра не запустится (базовые архивы любой версии). */
    private val base: List<String> = when (game) {
        Game.SOC -> (0..9).map { "gamedata.db$it" } + listOf("gamedata.dba", "gamedata.dbb")
        Game.CS -> listOf("resources/configs.db") + (0..2).map { "resources/resources.db$it" } +
            (0..2).map { "levels/levels.db$it" }
        Game.COP -> listOf("resources/configs.db") + (0..4).map { "resources/resources.db$it" } +
            (0..1).map { "levels/levels.db$it" }
    }

    /** Архивы последнего патча: по ним видно, что версия -- нужная, а не ниже. */
    private val patch: List<String> = when (game) {
        Game.SOC -> listOf("gamedata.dbc", "gamedata.dbd")
        Game.CS -> listOf("patches/xpatch_10.db")
        Game.COP -> listOf("patches/xpatch_02.db")
    }

    private fun present(list: List<String>, have: (String) -> Boolean) = list.all(have)

    private fun stateOf(have: (String) -> Boolean): State = when {
        !present(base, have) -> State.MISSING
        !present(patch, have) -> State.OLD_VERSION
        else -> State.OK
    }

    /** Что лежит в папке ресурсов приложения. */
    fun state(): State = stateOf { File(root, it).let { f -> f.isFile && f.length() > 0 } }

    /** Каких обязательных файлов не хватает (базовые архивы и архив патча), чтобы игроку не гадать. */
    private fun missingOf(have: (String) -> Boolean): List<String> = (base + patch).filter { !have(it) }

    fun missingInResources(): List<String> = missingOf { File(root, it).let { f -> f.isFile && f.length() > 0 } }

    // ---------- Источники: системный выбор папки (SAF) или обычная папка (доступ ко всем файлам уже выдан) ----------

    /** Запись каталога: ключ (документ или путь), имя, признак папки, размер. */
    class Entry(val key: String, val name: String, val dir: Boolean, val size: Long)

    abstract inner class Reader {
        abstract val rootKey: String
        abstract fun list(dirKey: String): List<Entry>
        abstract fun open(key: String): InputStream?
        abstract val label: String
    }

    inner class SafReader(private val context: Context, private val tree: Uri) : Reader() {
        override val rootKey: String = DocumentsContract.getTreeDocumentId(tree)
        override val label: String get() = Uri.decode(tree.toString())

        override fun list(dirKey: String): List<Entry> {
            val out = ArrayList<Entry>()
            val uri = DocumentsContract.buildChildDocumentsUriUsingTree(tree, dirKey)
            val cols = arrayOf(
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE,
            )
            context.contentResolver.query(uri, cols, null, null, null)?.use { c ->
                while (c.moveToNext()) {
                    val id = c.getString(0) ?: continue
                    val name = c.getString(1) ?: continue
                    val dir = c.getString(2) == DocumentsContract.Document.MIME_TYPE_DIR
                    val size = if (c.isNull(3)) 0L else c.getLong(3)
                    out.add(Entry(id, name, dir, size))
                }
            }
            return out
        }

        override fun open(key: String): InputStream? =
            context.contentResolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, key))
    }

    inner class FileReader(private val top: File) : Reader() {
        override val rootKey: String = top.absolutePath
        override val label: String get() = top.absolutePath

        override fun list(dirKey: String): List<Entry> = listSafe(dirKey)

        override fun open(key: String): InputStream? = File(key).inputStream()
    }

    /** Файл найденной установки: ключ в источнике и размер. */
    class Doc(val key: String, val size: Long)

    /** Найденная в выбранной папке установка: путь назначения (как в папке ресурсов) -> документ. */
    inner class Source(val reader: Reader, val files: Map<String, Doc>) {
        /** Папка, где нашлась игра (для сообщения игроку: автопоиск идёт от корня памяти). */
        var where: String = reader.rootKey
        val label: String get() = if (reader is FileReader) where else reader.label
        val state: State = stateOf { files.containsKey(it) }
        val totalBytes: Long get() = files.values.sumOf { it.size }
        /** Чего в этой установке не хватает до запуска (для сообщения игроку). */
        val missing: List<String> get() = missingOf { files.containsKey(it) }
    }

    private fun isArchive(name: String) = Regex("""^.+\.db[0-9a-z]?$""").matches(name)

    /** Папка языка для архива локализации ПК-установки: xrussian.db -> rus, xenglish.db -> eng. */
    private fun languageDir(name: String): String? {
        val m = Regex("""^x([a-z]+)\.db$""").find(name) ?: return null
        val lang = m.groupValues[1]
        return when (lang) {
            "russian" -> "rus"; "english" -> "eng"; "ukrainian" -> "ukr"; "german" -> "ger"
            "french" -> "fra"; "italian" -> "ita"; "spanish" -> "spa"; "polish" -> "pol"
            else -> lang.take(3)
        }
    }

    /** Архивы установки в папке документа (без поиска глубже). */
    private fun collect(reader: Reader, dirKey: String): Map<String, Doc> {
        val files = HashMap<String, Doc>()
        for (e in reader.list(dirKey)) {
            val name = e.name.lowercase(Locale.ROOT)
            if (!e.dir) {
                if (game == Game.SOC && name.startsWith("gamedata.db")) files[name] = Doc(e.key, e.size)
                continue
            }
            if (game == Game.SOC) continue
            when (name) {
                "resources", "levels", "mp" -> for (c in reader.list(e.key)) {
                    val n = c.name.lowercase(Locale.ROOT)
                    if (!c.dir && isArchive(n)) files["$name/$n"] = Doc(c.key, c.size)
                }
                "patches" -> for (c in reader.list(e.key)) {
                    val n = c.name.lowercase(Locale.ROOT)
                    // Только архивы патчей GSC: свои архивы сборки порт приносит сам.
                    if (!c.dir && Regex("""^xpatch_\d+\.db$""").matches(n)) files["patches/$n"] = Doc(c.key, c.size)
                }
                "localization" -> for (c in reader.list(e.key)) {
                    val n = c.name.lowercase(Locale.ROOT)
                    if (c.dir) {
                        // Уже разложено по языкам (папка ресурсов другого телефона).
                        // У ПК-установок архив языка бывает на уровень глубже («localization/En/localization/xenglish.db»):
                        // без этого копировался один русский, и телефон с другим языком получал игру на русском (2.12).
                        val inner = reader.list(c.key)
                        val nested = inner.filter { it.dir && it.name.equals("localization", ignoreCase = true) }
                            .flatMap { reader.list(it.key) }
                        for (l in inner + nested) {
                            val ln = l.name.lowercase(Locale.ROOT)
                            // Папка языка -- по имени архива (xenglish.db -> eng): у ПК-установок OpenXRay папки «en», «fr».
                            if (!l.dir && isArchive(ln)) files["localization/${languageDir(ln) ?: n}/$ln"] = Doc(l.key, l.size)
                        }
                    } else if (isArchive(n)) {
                        val lang = languageDir(n)
                        files[if (lang != null) "localization/$lang/$n" else "localization/$n"] = Doc(c.key, c.size)
                    }
                }
            }
        }
        return files
    }

    /**
     * Ищет установку в выбранной папке и в её подпапках (на два уровня: игрок мог выбрать папку «Игры»).
     * Возвращает лучшую находку: нужной версии, иначе более старую, иначе пустую.
     */
    fun scan(reader: Reader, maxDepth: Int = 2, skipDir: (String) -> Boolean = { false }): Source {
        var best = Source(reader, collect(reader, reader.rootKey))
        if (best.state == State.OK) return best
        val queue = ArrayDeque(listOf(reader.rootKey to 0))
        while (queue.isNotEmpty()) {
            val (key, depth) = queue.removeFirst()
            if (depth >= maxDepth) continue
            for (e in reader.list(key)) {
                if (!e.dir || skipDir(e.name)) continue
                val found = Source(reader, collect(reader, e.key)).also { it.where = e.key }
                if (found.state.ordinal < best.state.ordinal || (found.state == best.state && found.files.size > best.files.size)) {
                    best = found
                    if (best.state == State.OK) return best
                }
                queue.addLast(e.key to depth + 1)
            }
        }
        return best
    }

    fun scanTree(context: Context, tree: Uri): Source = scan(SafReader(context, tree))

    fun scanFolder(dir: File): Source = scan(FileReader(dir))

    /**
     * Автопоиск: где в памяти телефона и на карте лежит установленная игра нужной версии. Доступ ко всем файлам
     * лаунчер уже получил для папки данных; системный выбор папки при этом не нужен (и у части телефонов не работает).
     */
    fun findInstalled(): Source? {
        val roots = LinkedHashSet<File>()
        @Suppress("DEPRECATION")
        roots.add(Environment.getExternalStorageDirectory())
        for (v in listSafe("/storage")) {
            if (v.dir && v.name != "self" && v.name != "emulated" && File(v.key).canRead()) roots.add(File(v.key))
        }
        // Папки, где игру обычно не держат: система, данные приложений, кэши.
        val skip = { name: String ->
            val n = name.lowercase(Locale.ROOT)
            n.startsWith(".") || n == "android" || n == "dcim" || n == "pictures" || n == "movies" || n == "music" ||
                n == "alarms" || n == "notifications" || n == "ringtones" || n == "podcasts" || n == "cdb_cache"
        }
        var best: Source? = null
        for (r in roots) {
            if (!r.isDirectory) continue
            val src = try {
                scan(FileReader(r), maxDepth = 3, skipDir = skip)
            } catch (e: Exception) {
                continue
            }
            if (src.state == State.OK) return src
            if (best == null || src.state.ordinal < best.state.ordinal) best = src
        }
        return best?.takeIf { it.files.isNotEmpty() }
    }

    /** Копирует архивы найденной установки в папку ресурсов; совпавшие по размеру пропускает. */
    @Throws(IOException::class)
    fun copy(source: Source, onProgress: (Progress) -> Unit) {
        root.mkdirs()
        val todo = source.files.filter { (path, doc) ->
            val f = File(root, path)
            !(f.isFile && f.length() == doc.size)
        }
        val total = todo.values.sumOf { it.size }
        val free = StatFs(root.absolutePath).availableBytes
        if (free < total + SPARE_BYTES) throw NoSpaceException(total + SPARE_BYTES, free)
        var done = 0L
        var lastReport = 0L
        val buffer = ByteArray(1 shl 20)
        for ((path, doc) in todo.entries.sortedBy { it.key }) {
            val target = File(root, path)
            target.parentFile?.mkdirs()
            val part = File(target.parentFile, target.name + ".part")
            val input = source.reader.open(doc.key) ?: throw IOException("cannot open $path")
            input.use { inp ->
                part.outputStream().buffered(1 shl 20).use { out ->
                    while (true) {
                        val n = inp.read(buffer)
                        if (n < 0) break
                        out.write(buffer, 0, n)
                        done += n
                        val now = System.nanoTime()
                        if (now - lastReport > 100_000_000L) {
                            lastReport = now
                            onProgress(Progress(done, total, path))
                        }
                    }
                }
            }
            if (doc.size > 0 && part.length() != doc.size) {
                part.delete()
                throw IOException("size mismatch for $path: ${part.length()} != ${doc.size}")
            }
            target.delete()
            if (!part.renameTo(target)) throw IOException("cannot rename ${part.name}")
            onProgress(Progress(done, total, path))
        }
    }

    /** Название части для сообщений игроку. */
    fun title(ru: Boolean): String = when (game) {
        Game.SOC -> if (ru) "S.T.A.L.K.E.R.: Тень Чернобыля" else "S.T.A.L.K.E.R.: Shadow of Chernobyl"
        Game.CS -> if (ru) "S.T.A.L.K.E.R.: Чистое небо" else "S.T.A.L.K.E.R.: Clear Sky"
        Game.COP -> if (ru) "S.T.A.L.K.E.R.: Зов Припяти" else "S.T.A.L.K.E.R.: Call of Pripyat"
    }

    /** Подсказка, какую папку выбрать. */
    fun folderHint(ru: Boolean): String = when (game) {
        Game.SOC -> if (ru) "В ней лежат файлы gamedata.db0 ... gamedata.dbd." else "It contains the files gamedata.db0 ... gamedata.dbd."
        else -> if (ru) "В ней есть папки resources, levels и patches." else "It contains the folders resources, levels and patches."
    } + if (ru) "\nСаму папку «Download» Android выбрать не даёт -- положите игру в папку внутри неё."
    else "\nAndroid does not allow choosing «Download» itself -- put the game into a folder inside it."

    /** Чего не хватает до нужной версии (в папке ресурсов; если там всё есть -- весь список). */
    fun patchHint(): String = patch.filter { !File(root, it).isFile }.ifEmpty { patch }.joinToString(", ")

    companion object {
        private const val SPARE_BYTES = 256L shl 20

        /**
         * Содержимое папки без java.io.File.list(): у файловой системы телефона бывают имена в кодировке cp1251 (папки,
         * созданные с ПК), и File.list() на них обрывает приложение («input is not valid Modified UTF-8», JNI abort).
         * java.nio читает имена байтами и подставляет замену на нечитаемые -- такие имена игре всё равно не нужны.
         */
        fun listSafe(dirPath: String): List<Entry> {
            val out = ArrayList<Entry>()
            try {
                java.nio.file.Files.newDirectoryStream(java.nio.file.Paths.get(dirPath)).use { stream ->
                    for (p in stream) {
                        val name = p.fileName?.toString() ?: continue
                        val dir = java.nio.file.Files.isDirectory(p)
                        val size = if (dir) 0L else try { java.nio.file.Files.size(p) } catch (e: Exception) { 0L }
                        out.add(Entry(p.toString(), name, dir, size))
                    }
                }
            } catch (e: Exception) {
                // нет доступа или папка исчезла -- как пустая
            }
            return out
        }
    }
}
