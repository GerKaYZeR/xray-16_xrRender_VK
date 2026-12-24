package app.stalker.callofpripyat

import android.content.Context
import android.util.Log
import java.io.File
import java.nio.charset.Charset

/**
 * Список поддержавших проект в титрах игры (12.11): сайт отдаёт подписанный список (/api/credits.php), здесь он
 * переписывает страницу «поддержавшие» в файле титров игры. Файл читается движком при открытии титров, поэтому
 * новый патч не нужен. Строки страницы -- подряд идущие узлы после заголовка st_thanks_support_2 с текстом
 * «имя - сумма руб.»; на странице до 10 человек -- в один столбец, 11-20 -- в два, остальные -- на следующих страницах (титры удлиняются, остальные узлы сдвигаются). Без сети остаётся прежний список.
 */
object Donors {
    private const val TAG = "Donors"
    private val CP1251: Charset = Charset.forName("windows-1251")
    private val FILES = listOf("gamedata/configs/ui/ui_credits_base.xml", "gamedata/config/ui/ui_credits.xml")

    private val NODE = Regex(
        """[ \t]*<auto_static start_time="(\d+)" length_sec="(\d+)" x="(-?\d+)" y="(-?\d+)" width="(\d+)" height="(\d+)"([^>]*)>\s*""" +
            """<text align="c" font="([^"]+)" color="([^"]+)">([^<]*)</text>\s*</auto_static>[ \t]*(\r?\n)?"""
    )
    private val ROW = Regex(""" - \d+ руб\.""")

    private fun esc(s: String) = s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")

    /** Переписать страницу поддержавших во всех файлах титров этой игры. true -- что-то изменилось. */
    fun apply(app: Context, list: List<Pair<String, Int>>): Boolean {
        val root = app.getExternalFilesDir(null) ?: return false
        var changed = false
        for (rel in FILES) {
            val f = File(root, rel)
            if (!f.isFile) continue
            try {
                if (patch(f, list)) changed = true
            } catch (e: Exception) {
                Log.w(TAG, "credits patch failed for $rel: $e")
            }
        }
        return changed
    }

    private val TOTAL = Regex("""<length_sec>(\d+)</length_sec>""")
    private val HDR = "st_thanks_support_2"
    private val TITLE = "st_thanks_beta_1" // «Отдельная благодарность» -- над заголовком на каждой странице

    private fun patch(f: File, list: List<Pair<String, Int>>): Boolean {
        val raw = f.readBytes()
        val text = String(raw, CP1251)
        val nodes = NODE.findAll(text).toList()
        val head = nodes.indexOfFirst { it.groupValues[10].trim() == HDR }
        if (head < 0) return false
        val start = nodes[head].groupValues[1].toInt()
        val len = nodes[head].groupValues[2].toInt()
        // Блок поддержавших: заголовок и строки подряд (после первой страницы заголовок повторяется на каждой странице).
        var last = head
        var prevEnd = nodes[head].range.last + 1
        var pagesNow = 1
        for (i in head + 1 until nodes.size) {
            val m = nodes[i]
            val t = m.groupValues[10].trim()
            val isHdr = t == HDR
            // Надпись «Отдельная благодарность» на добавленных страницах стоит прямо перед заголовком -- она тоже часть блока
            val isTitle = t == TITLE && nodes.getOrNull(i + 1)?.groupValues?.get(10)?.trim() == HDR
            if (!isHdr && !isTitle && !ROW.containsMatchIn(m.groupValues[10])) break
            if (text.substring(prevEnd, m.range.first).isNotBlank()) break
            if (isHdr) pagesNow++
            last = i
            prevEnd = m.range.last + 1
        }
        if (last == head) return false // нет ни одной строки -- файл не наш
        val firstRow = nodes[head + 1].groupValues
        val hdr = nodes[head].groupValues
        // Надпись над заголовком первой страницы (стоит перед блоком): её копия нужна каждой следующей странице
        val title = nodes.getOrNull(head - 1)?.groupValues?.takeIf { it[10].trim() == TITLE }
        val x = firstRow[3].toInt()
        // ширина берётся у заголовка (не переписывается): иначе два столбца делят её на каждом запуске
        val w = hdr[5].toInt()
        val y0 = firstRow[4].toInt()
        val step = if (last - head >= 2) nodes[head + 2].groupValues[4].toInt() - y0 else 30
        val nl = if (text.contains("\r\n")) "\r\n" else "\n"
        val perPage = 20
        val pagesNew = maxOf(1, (list.size + perPage - 1) / perPage)
        val delta = (pagesNew - pagesNow) * len
        val pageEnd = start + pagesNow * len

        val sb = StringBuilder()
        for (p in 0 until pagesNew) {
            val ps = start + p * len
            if (p > 0 && title != null) {
                sb.append("				<auto_static start_time=\"").append(ps).append("\" length_sec=\"").append(len)
                    .append("\" x=\"").append(title[3]).append("\" y=\"").append(title[4]).append("\" width=\"").append(title[5])
                    .append("\" height=\"").append(title[6]).append("\"").append(title[7]).append(">").append(nl)
                    .append("					<text align=\"c\" font=\"").append(title[8]).append("\" color=\"").append(title[9]).append("\">")
                    .append(TITLE).append("</text>").append(nl)
                    .append("				</auto_static>").append(nl)
            }
            // заголовок страницы
            sb.append("\t\t\t\t<auto_static start_time=\"").append(ps).append("\" length_sec=\"").append(len)
                .append("\" x=\"").append(hdr[3]).append("\" y=\"").append(hdr[4]).append("\" width=\"").append(hdr[5])
                .append("\" height=\"").append(hdr[6]).append("\"").append(hdr[7]).append(">").append(nl)
                .append("\t\t\t\t\t<text align=\"c\" font=\"").append(hdr[8]).append("\" color=\"").append(hdr[9]).append("\">")
                .append(HDR).append("</text>").append(nl)
                .append("\t\t\t\t</auto_static>").append(nl)
            val items = list.drop(p * perPage).take(perPage)
            val two = items.size > 10
            for ((i, it) in items.withIndex()) {
                val name = it.first.filter { c -> c >= ' ' }.take(24).ifBlank { "?" }
                var line = esc(name) + " - " + it.second + " руб."
                if (line.any { c -> c.code > 127 }) line += "   " // пробелы после кириллицы: TinyXML движка проглатывает '</' (25.10)
                val col = if (two) i / 10 else 0
                val row = if (two) i % 10 else i
                val cw = if (two) w / 2 else w
                val cx = if (two) x + col * cw else x
                sb.append("\t\t\t\t<auto_static start_time=\"").append(ps).append("\" length_sec=\"").append(len)
                    .append("\" x=\"").append(cx).append("\" y=\"").append(y0 + step * row).append("\" width=\"").append(cw)
                    .append("\" height=\"").append(firstRow[6]).append("\"").append(firstRow[7]).append(">").append(nl)
                    .append("\t\t\t\t\t<text align=\"c\" font=\"").append(firstRow[8]).append("\" color=\"").append(firstRow[9]).append("\">")
                    .append(line).append("</text>").append(nl)
                    .append("\t\t\t\t</auto_static>").append(nl)
            }
        }

        // Остальные узлы: всё, что начинается после страницы(страниц) поддержавших, сдвигается на добавленное/убранное время;
        // узел, который идёт поверх них (общая шапка раздела), удлиняется.
        val startLen = Regex("""start_time="(\d+)" length_sec="(\d+)"""")
        val out = StringBuilder()
        var pos = 0
        for ((i, m) in nodes.withIndex()) {
            if (i in head..last) {
                if (i == head) {
                    out.append(text, pos, m.range.first).append(sb)
                    pos = nodes[last].range.last + 1
                }
                continue
            }
            if (m.range.first < pos) continue
            out.append(text, pos, m.range.first)
            var node = m.value
            if (delta != 0) {
                val s0 = m.groupValues[1].toInt()
                val l0 = m.groupValues[2].toInt()
                if (s0 >= pageEnd) node = startLen.replaceFirst(node, "start_time=\"${s0 + delta}\" length_sec=\"$l0\"")
                else if (s0 < pageEnd && s0 + l0 > pageEnd) node = startLen.replaceFirst(node, "start_time=\"$s0\" length_sec=\"${l0 + delta}\"")
            }
            out.append(node)
            pos = m.range.last + 1
        }
        out.append(text, pos, text.length)
        var res = out.toString()
        if (delta != 0) {
            val tm = TOTAL.find(res)
            if (tm != null) res = res.substring(0, tm.range.first) + "<length_sec>${tm.groupValues[1].toInt() + delta}</length_sec>" + res.substring(tm.range.last + 1)
        }
        if (res == text) return false
        val bytes = res.toByteArray(CP1251)
        val tmp = File(f.parentFile, f.name + ".tmp")
        tmp.writeBytes(bytes)
        if (!tmp.renameTo(f)) {
            f.writeBytes(bytes)
            tmp.delete()
        }
        return true
    }
}
