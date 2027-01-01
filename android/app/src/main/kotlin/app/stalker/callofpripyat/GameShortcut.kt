package app.stalker.callofpripyat

import android.content.Intent

/**
 * Игра с ярлыка рабочего стола. Кнопки создания ярлыков в лаунчере больше нет, но закреплённые раньше ярлыки
 * (MAIN/LAUNCHER, игра в extra) остались у игроков и должны открывать свою игру.
 */
object GameShortcut {
    private const val EXTRA_GAME = "shortcut_game"

    /** null -- обычный запуск, неизвестная игра или повтор старого интента из списка недавних. */
    fun gameFrom(intent: Intent?): Game? {
        if (intent == null || intent.flags and Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY != 0) return null
        return Game.byId(runCatching { intent.getStringExtra(EXTRA_GAME) }.getOrNull())
    }
}
