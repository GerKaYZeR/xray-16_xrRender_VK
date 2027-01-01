package app.stalker.callofpripyat

import android.content.Context
import android.os.StatFs
import java.io.File
import java.io.IOException

/**
 * Данные игры, вшитые в APK (assets/pack), -> корень ресурсов выбранной игры
 * (`Android/data/app.stalker.launch/files/{soc,cs,cop}`).
 *
 * Пак разделён на общую основу и оверлей игры:
 *  - `assets/pack/base/`   -- fsgame.ltx и общие для ТЧ/ЧН/ЗП шейдеры/ресурсы;
 *  - `assets/pack/<id>/`   -- пер-игровые скрипты, конфиги, текстуры, свой fsgame.ltx.
 * Каждый манифест: первая строка -- `id<TAB>метка сборки`, дальше `путь<TAB>размер<TAB>режим`.
 * Режим `o` -- файл перезаписывается при каждой новой сборке, `k` -- архив игры (.db*): остаётся,
 * если размер совпал. Сначала ставятся файлы основы, затем поверх -- оверлей игры, и только потом
 * в корень игры пишется `.pack_id` (метка основы + оверлея).
 *
 * Прерванная распаковка продолжается с места остановки: готовые архивы пропускаются, недописанные
 * лежат как `*.part`. APK без папки pack (сборка для разработки) распаковки не требует -- данные
 * кладутся через adb. Папка gamedata/ принадлежит приложению (моды игрока -- в общей папке):
 * после распаковки из неё удаляется всё, чего нет в основе и оверлее, иначе файл, убранный из новой
 * сборки, остался бы от прежней и продолжал бы действовать.
 *
 * Поверх основы и оверлея ложатся правки без нового APK ([HotFix]): [install] ставит их сразу, [applyHotfix] меняет
 * только затронутые файлы. Что из них стоит сейчас, записано в `.hotfix` в корне игры: номер и список путей.
 */
class PackInstaller(private val context: Context, private val root: File, private val game: Game) {
    /** [file] -- файл правки; null -- берётся из APK ([asset]). */
    class Entry(val path: String, val asset: String, val size: Long, val keep: Boolean, val file: File? = null)

    class Progress(val doneBytes: Long, val totalBytes: Long, val name: String)

    class NoSpaceException(val needBytes: Long, val freeBytes: Long) : IOException("no space")

    private val marker = File(root, ".pack_id")
    private var baseId: String? = null
    private var overlayId: String? = null
    private var entries: List<Entry> = emptyList()
    private val hotMarker = File(root, ".hotfix")
    private val hotfix: HotFix.Layer? = HotFix.active(context)

    private val packId: String?
        get() = if (baseId != null && overlayId != null) "$baseId+$overlayId" else null

    init {
        val base = readManifest("$DIR/base")
        val overlay = readManifest("$DIR/${game.id}")
        if (base != null && overlay != null) {
            baseId = base.first
            overlayId = overlay.first
            // Оверлей игры перекрывает одноимённые файлы основы (например, свой fsgame.ltx).
            val merged = LinkedHashMap<String, Entry>()
            for (e in base.second) merged[e.path] = e
            for (e in overlay.second) merged[e.path] = e
            for (c in hotfix?.changes(game).orEmpty()) {
                if (c.sha == null) merged.remove(c.path)
                else merged[c.path] = Entry(c.path, "", c.size, false, hotfix!!.file(c))
            }
            entries = merged.values.toList()
        }
    }

    private fun readManifest(assetDir: String): Pair<String, List<Entry>>? {
        return runCatching {
            context.assets.open("$assetDir/manifest.txt").bufferedReader(Charsets.UTF_8).use { reader ->
                val first = reader.readLine()?.split('\t')
                if (first == null || first.size < 2 || first[0] != "id") return null
                val list = ArrayList<Entry>()
                reader.forEachLine { line ->
                    val p = line.split('\t')
                    if (p.size >= 3) {
                        list.add(Entry(p[0], "$assetDir/${p[0]}", p[1].toLong(), p[2] == "k"))
                    }
                }
                Pair(first[1], list)
            }
        }.getOrNull()
    }

    /** Есть ли что распаковывать: в APK есть данные и метка на диске другая. */
    fun needed(): Boolean {
        val id = packId ?: return false
        return runCatching { marker.readText().trim() }.getOrNull() != id
    }

    private fun alreadyThere(e: Entry): Boolean {
        val f = File(root, e.path)
        return e.keep && f.isFile && f.length() == e.size
    }

    /** Сколько байт ещё предстоит записать. */
    fun bytesToWrite(): Long = entries.filter { !alreadyThere(it) }.sumOf { it.size }

    @Throws(IOException::class)
    fun install(onProgress: (Progress) -> Unit) {
        val id = packId ?: return
        root.mkdirs()
        val todo = entries.filter { !alreadyThere(it) }
        val total = todo.sumOf { it.size }
        val free = StatFs(root.absolutePath).availableBytes
        // Запас на подпорки системы и журналы.
        if (free < total + SPARE_BYTES)
            throw NoSpaceException(total + SPARE_BYTES, free)

        var done = 0L
        val buffer = ByteArray(1 shl 20)
        var lastReport = 0L
        for (e in todo) {
            write(e, buffer) { n ->
                done += n
                val now = System.nanoTime()
                if (now - lastReport > 100_000_000L) {
                    lastReport = now
                    onProgress(Progress(done, total, e.path))
                }
            }
            onProgress(Progress(done, total, e.path))
        }
        removeStale()
        writeHotMarker(hotfix?.id.orEmpty(), hotfix?.changes(game).orEmpty().map { it.path })
        // Метку пересоздаём: чужой файл (данные перенесены из другого пакета) перезаписать нельзя, а удалить -- можно.
        marker.delete()
        marker.writeText(id)
    }

    private fun write(e: Entry, buffer: ByteArray, onBytes: (Int) -> Unit) {
        val target = File(root, e.path)
        target.parentFile?.mkdirs()
        val part = File(target.parentFile, target.name + ".part")
        val source = e.file?.inputStream()
            ?: context.assets.open(e.asset, android.content.res.AssetManager.ACCESS_STREAMING)
        source.use { input ->
            part.outputStream().buffered(1 shl 20).use { out ->
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    out.write(buffer, 0, n)
                    onBytes(n)
                }
            }
        }
        if (part.length() != e.size) {
            val got = part.length()
            part.delete()
            throw IOException("size mismatch for ${e.path}: $got != ${e.size}")
        }
        target.delete()
        if (!part.renameTo(target))
            throw IOException("cannot rename ${part.name}")
    }

    private fun hotState(): List<String> = runCatching { hotMarker.readLines() }.getOrDefault(emptyList())

    private fun writeHotMarker(id: String, paths: Collection<String>) {
        hotMarker.delete()
        if (id.isNotEmpty()) hotMarker.writeText((listOf(id) + paths).joinToString("\n"))
    }

    /**
     * Привести файлы игры к текущим правкам: поставить новые, вернуть из APK то, что правки больше не трогают. Меняются
     * только эти файлы, поэтому быстро и без окна. Прерванное повторится: пока не закончено, в метке стоит другой номер,
     * а список путей -- общий для старых и новых правок. Возвращает число изменённых файлов. Игра должна быть закрыта.
     */
    @Throws(IOException::class)
    fun applyHotfix(): Int {
        if (packId == null || needed()) return 0 // полная распаковка поставит правки сама
        val now = hotState()
        val id = hotfix?.id.orEmpty()
        if (now.firstOrNull().orEmpty() == id) return 0
        val paths = hotfix?.changes(game).orEmpty().map { it.path }
        val touched = (now.drop(1) + paths).distinct()
        writeHotMarker("меняются", touched)
        val byPath = entries.associateBy { it.path }
        val buffer = ByteArray(1 shl 16)
        for (p in touched) {
            val e = byPath[p]
            if (e != null) write(e, buffer) {} else File(root, p).delete()
        }
        writeHotMarker(id, paths)
        return touched.size
    }

    /** Удаляет из gamedata/ файлы, которых нет в основе, оверлее игры и правках. */
    private fun removeStale() {
        val keep = entries.filter { it.path.startsWith("$GAMEDATA/") }.map { it.path }.toHashSet()
        if (keep.isEmpty()) return
        val base = File(root, GAMEDATA)
        base.walkBottomUp().forEach { f ->
            if (f == base) return@forEach
            val rel = GAMEDATA + "/" + f.relativeTo(base).invariantSeparatorsPath
            if (f.isFile && rel !in keep) f.delete()
            else if (f.isDirectory) f.delete() // только пустые
        }
    }

    companion object {
        const val DIR = "pack"
        private const val GAMEDATA = "gamedata"
        private const val SPARE_BYTES = 256L shl 20
    }
}
