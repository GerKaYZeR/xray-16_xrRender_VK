package app.stalker.callofpripyat

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.graphics.Bitmap
import android.graphics.BitmapShader
import android.graphics.Canvas
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Shader
import android.graphics.drawable.Icon

/**
 * Ярлыки отдельных игр на рабочем столе. Ярлык открывает лаунчер с выбранной игрой, а не игровую активити:
 * проверки архивов, распаковка, драйвер и доступ к файлам остаются в одном месте.
 *
 * Интент нарочно совпадает с интентом значка приложения (MAIN/LAUNCHER, игра только в extra). Пока игра открыта,
 * Android по такому ярлыку просто возвращает её на экран; с другим action он положил бы поверх игры второй лаунчер,
 * а тот запустил бы второй движок в том же процессе. SINGLE_TOP доставляет выбор в уже открытый лаунчер (onNewIntent).
 */
object GameShortcut {
    private const val EXTRA_GAME = "shortcut_game"

    /** Видимая часть адаптивного значка: 72 из 108 dp, остальное система срезает маской. */
    private const val ICON_DP = 108f
    private const val VISIBLE_DP = 72f

    fun supported(context: Context): Boolean = runCatching {
        context.getSystemService(ShortcutManager::class.java)?.isRequestPinShortcutSupported == true
    }.getOrDefault(false)

    /** Просит рабочий стол закрепить ярлык; дальше окно подтверждения показывает сама система. */
    fun pin(activity: Activity, game: Game, artwork: Bitmap?, ru: Boolean): Boolean = try {
        val title = game.title(ru)
        val intent = Intent(Intent.ACTION_MAIN)
            .addCategory(Intent.CATEGORY_LAUNCHER)
            .setClass(activity, LauncherActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP)
            .putExtra(EXTRA_GAME, game.id)
        val info = ShortcutInfo.Builder(activity, "game_${game.id}")
            .setShortLabel(title.substringAfter(": "))
            .setLongLabel(title)
            .setIcon(icon(activity, game, artwork))
            .setIntent(intent)
            .build()
        val asked = activity.getSystemService(ShortcutManager::class.java)?.requestPinShortcut(info, null) == true
        LauncherLog.write("ярлык ${game.id}: ${if (asked) "запрос отправлен" else "рабочий стол не поддерживает"}")
        asked
    } catch (e: Exception) {
        LauncherLog.write("ярлык ${game.id}: ошибка $e")
        false
    }

    /** Игра с ярлыка; null -- обычный запуск, неизвестная игра или повтор старого интента из списка недавних. */
    fun gameFrom(intent: Intent?): Game? {
        if (intent == null || intent.flags and Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY != 0) return null
        return Game.byId(runCatching { intent.getStringExtra(EXTRA_GAME) }.getOrNull())
    }

    /** Обложка целиком в значке не читается, поэтому в видимую часть попадает только герой игры. */
    private fun icon(context: Context, game: Game, artwork: Bitmap?): Icon {
        if (artwork == null || artwork.isRecycled) return Icon.createWithResource(context, R.mipmap.ic_launcher)
        // Левый верхний угол и сторона видимого квадрата в долях обложки.
        val (left, top, part) = when (game) {
            Game.SOC -> Triple(0.208f, 0.169f, 0.417f)
            Game.CS -> Triple(0.443f, 0.013f, 0.495f)
            Game.COP -> Triple(0.286f, 0.195f, 0.417f)
        }
        val size = context.dpi(ICON_DP)
        val visible = size * VISIBLE_DP / ICON_DP
        val margin = (size - visible) / 2f
        val scale = visible / (artwork.width * part)
        val shader = BitmapShader(artwork, Shader.TileMode.CLAMP, Shader.TileMode.CLAMP)
        shader.setLocalMatrix(Matrix().apply {
            setScale(scale, scale)
            postTranslate(margin - left * artwork.width * scale, margin - top * artwork.height * scale)
        })
        val bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        Canvas(bitmap).drawPaint(Paint(Paint.FILTER_BITMAP_FLAG).apply { this.shader = shader })
        return Icon.createWithAdaptiveBitmap(bitmap)
    }
}
