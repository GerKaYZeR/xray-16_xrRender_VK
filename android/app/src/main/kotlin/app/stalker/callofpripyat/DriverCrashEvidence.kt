package app.stalker.callofpripyat

import java.text.SimpleDateFormat
import java.util.Locale

/**
 * Разбор улик для [DriverCrashGuard]: виноват ли в падении именно кастомный драйвер.
 * Без зависимостей от Android, чтобы проверять на настоящих журналах обычной JVM.
 */
internal object DriverCrashEvidence {
    /** Сюда [DriverAutoLoader] распаковывает драйвер; системный лежит в /vendor/lib64/hw. */
    private const val DRIVER_DIR = "files/vk_driver/"
    private const val SESSION_MARK = "===== XR_SESSION "

    /** Свой вылет обработчик сигналов пишет без «[поток #кадр]»; пересказ прошлого -- всегда с ним. */
    private val OWN_CRASH = Regex("""^\d\d:\d\d:\d\d\.\d{3} !!! ВЫЛЕТ""")
    /** vk_fatal() движка. В пересказе прошлого запуска после «!» идут три пробела и старая строка. */
    private val OWN_FATAL = Regex("""^(\d\d:\d\d:\d\d\.\d{3} )?(\[[^\]]*] )?! Vulkan: FATAL """)

    class Log(val deviceLost: Boolean, val crashInDriver: Boolean)

    /** Последняя сессия журнала, если она начата не раньше [startedAt] (мс). */
    fun readLog(text: String, startedAt: Long): Log {
        val none = Log(false, false)
        val lines = text.lines()
        val at = lines.indexOfLast { it.startsWith(SESSION_MARK) }
        if (at < 0) return none
        val stamp = lines[at].removePrefix(SESSION_MARK).removeSuffix(" =====").trim()
        val time = runCatching { SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).parse(stamp)?.time }
            .getOrNull() ?: return none
        if (time < startedAt - 5_000L) return none
        val session = lines.subList(at + 1, lines.size)
        val crash = session.indexOfFirst { OWN_CRASH.containsMatchIn(it) }
        return Log(
            deviceLost = session.any { OWN_FATAL.containsMatchIn(it) },
            crashInDriver = crash >= 0 && session.subList(crash, session.size).any {
                val s = it.trimStart()
                (s.startsWith("@") || s.startsWith("#")) && s.contains(DRIVER_DIR)
            },
        )
    }

    /**
     * Есть ли драйвер в стеке упавшего потока tombstone (protobuf, Android 12+); null -- не разобрать.
     * Искать путь по всему файлу нельзя: там перечислены все загруженные библиотеки.
     */
    fun tombstoneBlamesDriver(bytes: ByteArray): Boolean? = try {
        var tid = -1L
        val threads = ArrayList<ByteArray>()
        fields(bytes) { field, num, data ->
            if (field == 6 && data == null) tid = num
            if (field == 16 && data != null) threads.add(data)
        }
        var found = false
        var blamed = false
        for (entry in threads) {
            var key = -1L
            var thread: ByteArray? = null
            fields(entry) { field, num, data ->
                if (field == 1 && data == null) key = num
                if (field == 2) thread = data
            }
            val body = thread ?: continue
            if (key != tid) continue
            fields(body) { field, _, frame ->
                if (field == 4 && frame != null) {
                    found = true
                    fields(frame) { f, _, name ->
                        if (f == 6 && name != null && String(name, Charsets.UTF_8).contains(DRIVER_DIR)) blamed = true
                    }
                }
            }
        }
        if (found) blamed else null
    } catch (_: Exception) {
        null
    }

    private fun fields(b: ByteArray, visit: (field: Int, num: Long, data: ByteArray?) -> Unit) {
        var i = 0
        fun varint(): Long {
            var r = 0L
            var shift = 0
            while (true) {
                val c = b[i++].toInt()
                r = r or ((c and 0x7f).toLong() shl shift)
                if (c and 0x80 == 0) return r
                shift += 7
                require(shift < 70)
            }
        }
        while (i < b.size) {
            val key = varint()
            val field = (key ushr 3).toInt()
            when ((key and 7).toInt()) {
                0 -> visit(field, varint(), null)
                1 -> i += 8
                5 -> i += 4
                2 -> {
                    val n = varint()
                    require(n >= 0 && n <= b.size - i)
                    visit(field, 0L, b.copyOfRange(i, i + n.toInt()))
                    i += n.toInt()
                }
                else -> throw IllegalArgumentException("wire type")
            }
        }
    }
}
