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
 */
class PackInstaller(private val context: Context, private val root: File, private val game: Game) {
    class Entry(val path: String, val asset: String, val size: Long, val keep: Boolean)

    class Progress(val doneBytes: Long, val totalBytes: Long, val name: String)

    class NoSpaceException(val needBytes: Long, val freeBytes: Long) : IOException("no space")

    private val marker = File(root, ".pack_id")
    private var baseId: String? = null
    private var overlayId: String? = null
    private var entries: List<Entry> = emptyList()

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
            val target = File(root, e.path)
            target.parentFile?.mkdirs()
            val part = File(target.parentFile, target.name + ".part")
            context.assets.open(e.asset, android.content.res.AssetManager.ACCESS_STREAMING).use { input ->
                part.outputStream().buffered(1 shl 20).use { out ->
                    while (true) {
                        val n = input.read(buffer)
                        if (n < 0) break
                        out.write(buffer, 0, n)
                        done += n
                        val now = System.nanoTime()
                        if (now - lastReport > 100_000_000L) {
                            lastReport = now
                            onProgress(Progress(done, total, e.path))
                        }
                    }
                }
            }
            if (part.length() != e.size) {
                part.delete()
                throw IOException("size mismatch for ${e.path}: ${part.length()} != ${e.size}")
            }
            target.delete()
            if (!part.renameTo(target))
                throw IOException("cannot rename ${part.name}")
            onProgress(Progress(done, total, e.path))
        }
        removeStale()
        // Метку пересоздаём: чужой файл (данные перенесены из другого пакета) перезаписать нельзя, а удалить -- можно.
        marker.delete()
        marker.writeText(id)
    }

    /** Удаляет из gamedata/ файлы, которых нет в основе и оверлее игры. */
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
