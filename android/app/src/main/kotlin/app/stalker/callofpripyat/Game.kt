package app.stalker.callofpripyat

import android.content.Context
import android.os.Environment
import java.io.File

/**
 * Профиль игры -- единый источник правды для лаунчера, GameFiles, игровых активити и драйвера.
 *
 * У каждой игры свой корень ресурсов `Android/data/app.stalker.launch/files/<id>/`, свой процесс
 * и своя общая папка игрока в `/storage/emulated/0/STALKER/<игра>` (Shadow of Chernobyl, Clear Sky,
 * Call of Pripyat). Движок получает явный флаг игры (`-soc`/`-cs`/`-cop`), поэтому режим не зависит
 * от `openxray.ltx` из модов.
 */
enum class Game(
    val id: String,
    val titleRu: String,
    val titleEn: String,
    val engineFlag: String,
    val publicFolder: String,
    val version: String,
    val process: String,
) {
    SOC(
        "soc",
        "S.T.A.L.K.E.R.: Тень Чернобыля",
        "S.T.A.L.K.E.R.: Shadow of Chernobyl",
        "-soc",
        "Shadow of Chernobyl",
        "1.0006",
        ":soc",
    ),
    CS(
        "cs",
        "S.T.A.L.K.E.R.: Чистое небо",
        "S.T.A.L.K.E.R.: Clear Sky",
        "-cs",
        "Clear Sky",
        "1.5.10",
        ":cs",
    ),
    COP(
        "cop",
        "S.T.A.L.K.E.R.: Зов Припяти",
        "S.T.A.L.K.E.R.: Call of Pripyat",
        "-cop",
        "Call of Pripyat",
        "1.6.02",
        ":cop",
    );

    /** Без чего игра не запустится (базовые архивы любой версии). */
    val baseArchives: List<String>
        get() = when (this) {
            SOC -> (0..9).map { "gamedata.db$it" } + listOf("gamedata.dba", "gamedata.dbb")
            CS -> listOf("resources/configs.db") + (0..2).map { "resources/resources.db$it" } +
                (0..2).map { "levels/levels.db$it" }
            COP -> listOf("resources/configs.db") + (0..4).map { "resources/resources.db$it" } +
                (0..1).map { "levels/levels.db$it" }
        }

    /** Архивы последнего патча: по ним видно, что версия -- нужная, а не ниже. */
    val patchArchives: List<String>
        get() = when (this) {
            SOC -> listOf("gamedata.dbc", "gamedata.dbd")
            CS -> listOf("patches/xpatch_10.db")
            COP -> listOf("patches/xpatch_02.db")
        }

    val activityClass: Class<out BaseGameActivity>
        get() = when (this) {
            SOC -> SocActivity::class.java
            CS -> CsActivity::class.java
            COP -> CopActivity::class.java
        }

    /** Служба переднего плана в процессе этой игры (не в процессе лаунчера). */
    val keepAliveServiceClass: Class<out KeepAliveService>
        get() = when (this) {
            SOC -> KeepAliveSocService::class.java
            CS -> KeepAliveCsService::class.java
            COP -> KeepAliveCopService::class.java
        }

    /** Общая папка игрока в `/storage/emulated/0/STALKER/<игра>` (сейвы, логи, моды, user.ltx). */
    val publicRoot: File
        get() = File(publicBase(), publicFolder)

    /** Старое место общей папки в корне памяти (`STALKER <игра>`) -- только для миграции и fallback. */
    val legacyPublicRoot: File
        get() = File(Environment.getExternalStorageDirectory(), "STALKER $publicFolder")

    fun title(ru: Boolean): String = if (ru) titleRu else titleEn

    fun reportTitle(): String = "S.T.A.L.K.E.R. " + when (this) {
        SOC -> "Shadow of Chernobyl"
        CS -> "Clear Sky"
        COP -> "Call of Pripyat"
    }

    /** Полное имя процесса игры для ApplicationExitInfo (`app.stalker.launch:cop`). */
    fun processName(context: Context): String = context.packageName + process

    /** Корень данных приложения (общий для лаунчера, обновлений и пула драйверов). */
    fun appRoot(context: Context): File = appRootOf(context)

    /** Корень ресурсов конкретной игры: `files/<id>/`. */
    fun root(context: Context): File = File(appRootOf(context), id)

    companion object {
        fun appRootOf(context: Context): File = context.getExternalFilesDir(null) ?: context.filesDir

        fun byId(id: String?): Game? = entries.firstOrNull { it.id == id }

        /** Общая папка STALKER в памяти устройства: в ней пул драйверов и папки игроков. */
        fun publicBase(): File = File(Environment.getExternalStorageDirectory(), "STALKER")

        /** Общий пул драйверов в общей памяти (переживает удаление приложения). */
        fun driverPool(): File = File(publicBase(), "drivers")
    }
}
