package app.stalker.callofpripyat

import android.animation.ValueAnimator
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorMatrix
import android.graphics.ColorMatrixColorFilter
import android.graphics.ColorFilter
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.graphics.drawable.Drawable
import android.os.Build
import android.text.TextPaint
import android.text.TextUtils
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.View
import android.view.WindowInsets
import android.view.animation.DecelerateInterpolator
import android.view.animation.LinearInterpolator
import android.widget.FrameLayout
import java.util.Locale
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin

/**
 * Палитра КПК «Чистого неба» (текстура ui_pda2): почти чёрный экран, сизые вкладки, белый и сиреневый текст.
 */
object PdaPalette {
    val LCD_BG = Color.rgb(17, 18, 19)
    val PANEL_TOP = Color.argb(205, 26, 28, 30)
    val PANEL_BOT = Color.argb(205, 17, 18, 20)
    val STRIP = Color.rgb(64, 63, 77)
    val TAB = Color.rgb(74, 88, 114)
    val TAB_ACTIVE = Color.rgb(34, 35, 62)

    val BORDER = Color.rgb(92, 93, 98)
    val BORDER_DIM = Color.rgb(56, 57, 62)
    val BORDER_BRIGHT = Color.rgb(140, 141, 148)

    val TEXT_BRIGHT = Color.rgb(238, 238, 244)
    val TEXT_DIM = Color.rgb(172, 172, 188)
    val TEXT_MUTED = Color.rgb(122, 122, 136)
    val CLOCK_TEXT = Color.rgb(206, 206, 222)

    val ACCENT = Color.rgb(172, 180, 220)
    val ACCENT_BRIGHT = Color.rgb(214, 220, 246)
    val ACCENT_BG = Color.rgb(44, 46, 74)
    val WARN = Color.rgb(236, 168, 60)

    val GREEN = Color.rgb(94, 194, 105)
    val RED = Color.rgb(217, 75, 67)
    val CYAN = Color.rgb(77, 174, 240)

    fun withAlpha(color: Int, alpha: Int): Int =
        Color.argb(alpha.coerceIn(0, 255), Color.red(color), Color.green(color), Color.blue(color))
}

internal fun Context.dpf(v: Float): Float = v * resources.displayMetrics.density
internal fun Context.dpi(v: Float): Int = (v * resources.displayMetrics.density + 0.5f).toInt()
internal fun Context.spf(v: Float): Float {
    // Ограничиваем экстремальный fontScale, чтобы вёрстка не съезжала в ландшафте.
    val scaled = resources.displayMetrics.scaledDensity / resources.displayMetrics.density
    val clampedScale = scaled.coerceIn(0.85f, 1.15f)
    return v * resources.displayMetrics.density * clampedScale
}

/** Прямоугольник со срезанными углами -- форма панелей и кнопок КПК «Чистого неба». */
internal fun chamfer(path: Path, l: Float, t: Float, r: Float, b: Float, lt: Float, rt: Float, rb: Float, lb: Float) {
    path.reset()
    path.moveTo(l + lt, t)
    path.lineTo(r - rt, t)
    path.lineTo(r, t + rt)
    path.lineTo(r, b - rb)
    path.lineTo(r - rb, b)
    path.lineTo(l + lb, b)
    path.lineTo(l, b - lb)
    path.lineTo(l, t + lt)
    path.close()
}

/**
 * Экран лаунчера -- стекло КПК «Чистого неба» (pda_cs_glass, из ui_pda2) во весь дисплей. Корпуса нет: телефон сам
 * себе корпус (решение пользователя 30.12).
 */
class PdaScreenRoot(context: Context) : FrameLayout(context) {
    private val contentHost = FrameLayout(context)
    private var safeL = 0
    private var safeT = 0
    private var safeR = 0
    private var safeB = 0
    private var bootSweep = 1f
    private var bootAnim: ValueAnimator? = null
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val scanPaint = Paint().apply {
        color = Color.argb(8, 0, 0, 0)
        strokeWidth = 1f
    }
    private val glassPaint = Paint(Paint.FILTER_BITMAP_FLAG)
    private val glass: Bitmap? =
        runCatching { BitmapFactory.decodeResource(resources, R.drawable.pda_cs_glass) }.getOrNull()
    private val glassSrc = Rect()
    private val glassDst = Rect()

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        val g = glass ?: return
        // Заполнить экран без искажений: лишнее по высоте или ширине обрезается.
        val k = max(w / g.width.toFloat(), h / g.height.toFloat())
        val sw = (w / k).toInt().coerceIn(1, g.width)
        val sh = (h / k).toInt().coerceIn(1, g.height)
        glassSrc.set(g.width - sw, g.height - sh, g.width, g.height)
        glassDst.set(0, 0, w, h)
    }

    override fun onDraw(canvas: Canvas) {
        glass?.let { canvas.drawBitmap(it, glassSrc, glassDst, glassPaint) }
    }

    init {
        setWillNotDraw(false)
        setBackgroundColor(PdaPalette.LCD_BG)
        contentHost.setBackgroundColor(Color.TRANSPARENT)
        addView(contentHost, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT))
    }

    fun setScreenContent(view: View) {
        contentHost.removeAllViews()
        contentHost.addView(view, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT))
    }

    fun playBootSweep() {
        bootAnim?.cancel()
        bootSweep = 0f
        bootAnim = ValueAnimator.ofFloat(0f, 1f).apply {
            duration = 420L
            interpolator = DecelerateInterpolator()
            addUpdateListener {
                bootSweep = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    override fun onDetachedFromWindow() {
        bootAnim?.cancel()
        bootAnim = null
        super.onDetachedFromWindow()
    }

    override fun onApplyWindowInsets(insets: WindowInsets): WindowInsets {
        if (Build.VERSION.SDK_INT >= 30) {
            val cut = insets.getInsets(WindowInsets.Type.displayCutout())
            safeL = cut.left
            safeT = cut.top
            safeR = cut.right
            safeB = cut.bottom
        } else {
            val cut = insets.displayCutout
            safeL = cut?.safeInsetLeft ?: 0
            safeT = cut?.safeInsetTop ?: 0
            safeR = cut?.safeInsetRight ?: 0
            safeB = cut?.safeInsetBottom ?: 0
        }
        val pad = context.dpi(8f)
        contentHost.setPadding(max(pad, safeL), max(pad, safeT), max(pad, safeR), max(pad, safeB))
        return insets
    }

    override fun dispatchDraw(canvas: Canvas) {
        super.dispatchDraw(canvas)
        val step = context.dpf(3f).coerceAtLeast(3f)
        var y = 0f
        while (y < height) {
            canvas.drawLine(0f, y, width.toFloat(), y, scanPaint)
            y += step
        }
        if (bootSweep in 0.01f..0.99f) {
            val sy = bootSweep * height
            val band = context.dpf(26f)
            paint.shader = LinearGradient(
                0f, sy - band, 0f, sy + band * 0.2f,
                intArrayOf(0, Color.argb(((1f - bootSweep) * 68f).toInt(), 172, 180, 220), 0),
                null, Shader.TileMode.CLAMP,
            )
            canvas.drawRect(0f, max(0f, sy - band), width.toFloat(), min(height.toFloat(), sy + band * 0.2f), paint)
            paint.shader = null
        }
    }
}

/**
 * Панель КПК «Чистого неба»: полупрозрачная, срезанные углы, тонкая светлая рамка.
 */
class PdaPanelDrawable(
    private val context: Context,
    private val topColor: Int = PdaPalette.PANEL_TOP,
    private val botColor: Int = PdaPalette.PANEL_BOT,
    private val borderColor: Int = PdaPalette.BORDER,
) : Drawable() {
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val path = Path()

    override fun onBoundsChange(bounds: Rect) {
        super.onBoundsChange(bounds)
        val s = context.dpf(0.5f)
        val c = min(context.dpf(9f), min(bounds.width(), bounds.height()) * 0.2f)
        chamfer(path, bounds.left + s, bounds.top + s, bounds.right - s, bounds.bottom - s, c * 0.55f, c, c * 0.55f, c * 0.55f)
        fillPaint.shader = LinearGradient(
            0f, bounds.top.toFloat(), 0f, bounds.bottom.toFloat(), topColor, botColor, Shader.TileMode.CLAMP,
        )
    }

    override fun draw(canvas: Canvas) {
        canvas.drawPath(path, fillPaint)
        borderPaint.strokeWidth = context.dpf(1f)
        borderPaint.color = borderColor
        canvas.drawPath(path, borderPaint)
    }

    override fun setAlpha(alpha: Int) {
        fillPaint.alpha = alpha
        borderPaint.alpha = alpha
    }

    override fun setColorFilter(colorFilter: ColorFilter?) {
        fillPaint.colorFilter = colorFilter
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity(): Int = PixelFormat.TRANSLUCENT
}

/**
 * Векторные иконки, нарисованные кодом.
 */
enum class PdaIcon {
    NONE, PLAY, UPDATE, REFRESH, DRIVER, FOLDER, BACK, GITHUB, CHECK, RESET, EXTERNAL, INFO, DOWNLOAD
}

internal fun drawPdaIcon(
    canvas: Canvas,
    icon: PdaIcon,
    cx: Float,
    cy: Float,
    size: Float,
    color: Int,
    strokeW: Float,
) {
    if (icon == PdaIcon.NONE) return
    val p = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        this.color = color
        strokeWidth = strokeW
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
    }
    val r = size * 0.42f
    when (icon) {
        PdaIcon.NONE -> {}
        PdaIcon.PLAY -> {
            p.style = Paint.Style.FILL
            val path = Path().apply {
                moveTo(cx - r * 0.62f, cy - r * 0.85f)
                lineTo(cx + r * 0.92f, cy)
                lineTo(cx - r * 0.62f, cy + r * 0.85f)
                close()
            }
            canvas.drawPath(path, p)
        }
        PdaIcon.CHECK -> {
            p.style = Paint.Style.STROKE
            val path = Path().apply {
                moveTo(cx - r * 0.82f, cy + r * 0.05f)
                lineTo(cx - r * 0.22f, cy + r * 0.68f)
                lineTo(cx + r * 0.86f, cy - r * 0.60f)
            }
            canvas.drawPath(path, p)
        }
        PdaIcon.BACK -> {
            p.style = Paint.Style.STROKE
            val path = Path().apply {
                moveTo(cx + r * 0.72f, cy)
                lineTo(cx - r * 0.65f, cy)
                moveTo(cx - r * 0.12f, cy - r * 0.62f)
                lineTo(cx - r * 0.72f, cy)
                lineTo(cx - r * 0.12f, cy + r * 0.62f)
            }
            canvas.drawPath(path, p)
        }
        PdaIcon.REFRESH, PdaIcon.RESET -> {
            p.style = Paint.Style.STROKE
            val oval = RectF(cx - r * 0.82f, cy - r * 0.82f, cx + r * 0.82f, cy + r * 0.82f)
            canvas.drawArc(oval, -55f, 285f, false, p)
            val ang = -55f * PI / 180.0
            val ax = cx + (r * 0.82f * cos(ang)).toFloat()
            val ay = cy + (r * 0.82f * sin(ang)).toFloat()
            val arrow = Path().apply {
                moveTo(ax - r * 0.42f, ay - r * 0.08f)
                lineTo(ax + r * 0.05f, ay + r * 0.12f)
                lineTo(ax + r * 0.12f, ay - r * 0.42f)
            }
            canvas.drawPath(arrow, p)
        }
        PdaIcon.DOWNLOAD, PdaIcon.UPDATE -> {
            p.style = Paint.Style.STROKE
            canvas.drawLine(cx, cy - r * 0.85f, cx, cy + r * 0.35f, p)
            val arrow = Path().apply {
                moveTo(cx - r * 0.52f, cy - r * 0.12f)
                lineTo(cx, cy + r * 0.42f)
                lineTo(cx + r * 0.52f, cy - r * 0.12f)
            }
            canvas.drawPath(arrow, p)
            canvas.drawLine(cx - r * 0.78f, cy + r * 0.78f, cx + r * 0.78f, cy + r * 0.78f, p)
        }
        PdaIcon.FOLDER -> {
            p.style = Paint.Style.STROKE
            val path = Path().apply {
                moveTo(cx - r * 0.88f, cy - r * 0.55f)
                lineTo(cx - r * 0.25f, cy - r * 0.55f)
                lineTo(cx - r * 0.02f, cy - r * 0.28f)
                lineTo(cx + r * 0.88f, cy - r * 0.28f)
                lineTo(cx + r * 0.88f, cy + r * 0.68f)
                lineTo(cx - r * 0.88f, cy + r * 0.68f)
                close()
            }
            canvas.drawPath(path, p)
        }
        PdaIcon.DRIVER -> {
            p.style = Paint.Style.STROKE
            val box = RectF(cx - r * 0.56f, cy - r * 0.56f, cx + r * 0.56f, cy + r * 0.56f)
            canvas.drawRect(box, p)
            for (i in -1..1) {
                val off = i * r * 0.35f
                canvas.drawLine(cx + off, cy - r * 0.92f, cx + off, cy - r * 0.56f, p)
                canvas.drawLine(cx + off, cy + r * 0.56f, cx + off, cy + r * 0.92f, p)
                canvas.drawLine(cx - r * 0.92f, cy + off, cx - r * 0.56f, cy + off, p)
                canvas.drawLine(cx + r * 0.56f, cy + off, cx + r * 0.92f, cy + off, p)
            }
            p.style = Paint.Style.FILL
            canvas.drawRect(cx - r * 0.22f, cy - r * 0.22f, cx + r * 0.22f, cy + r * 0.22f, p)
        }
        PdaIcon.EXTERNAL -> {
            p.style = Paint.Style.STROKE
            canvas.drawLine(cx - r * 0.72f, cy + r * 0.72f, cx + r * 0.72f, cy - r * 0.72f, p)
            val head = Path().apply {
                moveTo(cx + r * 0.08f, cy - r * 0.72f)
                lineTo(cx + r * 0.72f, cy - r * 0.72f)
                lineTo(cx + r * 0.72f, cy - r * 0.08f)
            }
            canvas.drawPath(head, p)
        }
        PdaIcon.GITHUB -> {
            p.style = Paint.Style.STROKE
            canvas.drawCircle(cx, cy, r * 0.84f, p)
            canvas.drawLine(cx - r * 0.32f, cy + r * 0.42f, cx - r * 0.32f, cy - r * 0.22f, p)
            canvas.drawLine(cx + r * 0.32f, cy + r * 0.16f, cx + r * 0.32f, cy - r * 0.22f, p)
            canvas.drawLine(cx - r * 0.32f, cy + r * 0.14f, cx + r * 0.32f, cy + r * 0.14f, p)
            p.style = Paint.Style.FILL
            canvas.drawCircle(cx - r * 0.32f, cy - r * 0.32f, r * 0.16f, p)
            canvas.drawCircle(cx + r * 0.32f, cy - r * 0.32f, r * 0.16f, p)
            canvas.drawCircle(cx - r * 0.32f, cy + r * 0.42f, r * 0.16f, p)
        }
        PdaIcon.INFO -> {
            p.style = Paint.Style.STROKE
            canvas.drawCircle(cx, cy, r * 0.82f, p)
            canvas.drawLine(cx, cy - r * 0.1f, cx, cy + r * 0.46f, p)
            p.style = Paint.Style.FILL
            canvas.drawCircle(cx, cy - r * 0.42f, r * 0.11f, p)
        }
    }
}

/**
 * Кнопка КПК со скошенными углами, анимацией нажатия, бликом и спиннером.
 */
class PdaButton(
    context: Context,
    label: String = "",
    var icon: PdaIcon = PdaIcon.NONE,
    var style: Style = Style.SECONDARY,
    var textSp: Float = 12f,
    private val minWidthDp: Float = 0f,
    private val minHeightDp: Float = 36f,
    private val padHDp: Float = 14f,
    private val padVDp: Float = 7f,
) : View(context) {

    enum class Style { PRIMARY, SECONDARY, GHOST, DANGER }

    var label: String = label
        set(value) {
            field = value
            requestLayout()
            invalidate()
        }

    var busy: Boolean = false
        set(value) {
            if (field == value) return
            field = value
            updateAnim()
            invalidate()
        }

    var shimmer: Boolean = false
        set(value) {
            if (field == value) return
            field = value
            updateAnim()
            invalidate()
        }

    var dotColor: Int = 0
        set(value) {
            field = value
            invalidate()
        }

    private var pressAmt = 0f
    private var animPhase = 0f
    private var pressAnim: ValueAnimator? = null
    private var loopAnim: ValueAnimator? = null

    private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val sheenPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
    }
    private val spinPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
    }
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val path = Path()
    private val spinRect = RectF()

    init {
        isClickable = true
        isFocusable = true
    }

    override fun setEnabled(enabled: Boolean) {
        super.setEnabled(enabled)
        updateAnim()
        invalidate()
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        updateAnim()
    }

    override fun onDetachedFromWindow() {
        loopAnim?.cancel()
        loopAnim = null
        pressAnim?.cancel()
        pressAnim = null
        super.onDetachedFromWindow()
    }

    private fun updateAnim() {
        val need = isAttachedToWindow && (busy || (shimmer && isEnabled))
        if (need && loopAnim == null) {
            loopAnim = ValueAnimator.ofFloat(0f, 1f).apply {
                duration = if (busy) 950L else 2800L
                repeatCount = ValueAnimator.INFINITE
                interpolator = LinearInterpolator()
                addUpdateListener {
                    animPhase = it.animatedValue as Float
                    invalidate()
                }
                start()
            }
        } else if (!need && loopAnim != null) {
            loopAnim?.cancel()
            loopAnim = null
            invalidate()
        } else if (need && loopAnim != null) {
            loopAnim?.duration = if (busy) 950L else 2800L
        }
    }

    private fun animatePress(pressed: Boolean) {
        pressAnim?.cancel()
        pressAnim = ValueAnimator.ofFloat(pressAmt, if (pressed) 1f else 0f).apply {
            duration = if (pressed) 75L else 140L
            interpolator = DecelerateInterpolator()
            addUpdateListener {
                pressAmt = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (!isEnabled) return false
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                animatePress(true)
                performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> animatePress(false)
        }
        return super.onTouchEvent(event)
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        textPaint.textSize = context.spf(textSp)
        val iconSize = if (icon != PdaIcon.NONE || busy) context.dpf(textSp + 1.5f) else 0f
        val gap = if (iconSize > 0f && label.isNotEmpty()) context.dpf(6.5f) else 0f
        val dotW = if (dotColor != 0) context.dpf(12f) else 0f
        val txtW = if (label.isNotEmpty()) textPaint.measureText(label) else 0f
        val wantW = max(
            context.dpi(minWidthDp),
            (txtW + iconSize + gap + dotW + context.dpf(padHDp * 2f)).toInt(),
        )
        val fm = textPaint.fontMetrics
        val txtH = fm.descent - fm.ascent
        val wantH = max(
            context.dpi(minHeightDp),
            (max(txtH, iconSize) + context.dpf(padVDp * 2f)).toInt(),
        )
        setMeasuredDimension(
            resolveSize(wantW, widthMeasureSpec),
            resolveSize(wantH, heightMeasureSpec),
        )
    }

    private fun buildChamferPath(l: Float, t: Float, r: Float, b: Float, c: Float) {
        path.reset()
        path.moveTo(l + c, t)
        path.lineTo(r - c, t)
        path.lineTo(r, t + c)
        path.lineTo(r, b - c)
        path.lineTo(r - c, b)
        path.lineTo(l + c, b)
        path.lineTo(l, b - c)
        path.lineTo(l, t + c)
        path.close()
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 2f || h <= 2f) return

        val scale = 1f - pressAmt * 0.04f
        val dy = pressAmt * context.dpf(1f)
        canvas.save()
        canvas.translate(w * 0.5f, h * 0.5f + dy)
        canvas.scale(scale, scale)
        canvas.translate(-w * 0.5f, -h * 0.5f)

        val alphaMul = if (isEnabled) 1f else 0.48f
        val pad = context.dpf(1f)
        val cut = min(context.dpf(4.5f), h * 0.2f)
        buildChamferPath(pad, pad, w - pad, h - pad, cut)

        val (topCol, botCol, brdCol, fgCol) = when (style) {
            Style.PRIMARY -> arrayOf(
                Color.rgb(92, 108, 142),
                Color.rgb(66, 79, 108),
                PdaPalette.ACCENT,
                Color.WHITE,
            )
            Style.SECONDARY -> arrayOf(
                Color.rgb(74, 74, 90),
                PdaPalette.STRIP,
                if (pressAmt > 0.05f) PdaPalette.ACCENT else PdaPalette.BORDER_BRIGHT,
                PdaPalette.TEXT_BRIGHT,
            )
            Style.GHOST -> arrayOf(
                Color.argb(190, 44, 44, 53),
                Color.argb(190, 34, 34, 41),
                if (pressAmt > 0.05f) PdaPalette.ACCENT else PdaPalette.BORDER,
                PdaPalette.CLOCK_TEXT,
            )
            Style.DANGER -> arrayOf(
                Color.rgb(98, 42, 38),
                Color.rgb(62, 26, 24),
                Color.rgb(217, 88, 76),
                Color.rgb(248, 224, 222),
            )
        }

        bgPaint.shader = LinearGradient(0f, pad, 0f, h - pad, topCol, botCol, Shader.TileMode.CLAMP)
        bgPaint.alpha = (255 * alphaMul).toInt()
        canvas.drawPath(path, bgPaint)

        if (pressAmt > 0.01f) {
            sheenPaint.shader = null
            sheenPaint.color = Color.argb((pressAmt * 42f).toInt(), 220, 226, 255)
            canvas.drawPath(path, sheenPaint)
        }

        if (shimmer && isEnabled && !busy) {
            val sx = -w * 0.4f + animPhase * (w * 1.8f)
            canvas.save()
            canvas.clipPath(path)
            sheenPaint.shader = LinearGradient(
                sx - w * 0.22f, 0f, sx + w * 0.22f, h,
                intArrayOf(0, Color.argb(55, 220, 226, 255), 0),
                null,
                Shader.TileMode.CLAMP,
            )
            canvas.drawRect(0f, 0f, w, h, sheenPaint)
            canvas.restore()
        }

        borderPaint.strokeWidth = context.dpf(1f)
        borderPaint.color = PdaPalette.withAlpha(Color.WHITE, (42 * alphaMul).toInt())
        canvas.drawLine(pad + cut, pad + context.dpf(1f), w - pad - cut, pad + context.dpf(1f), borderPaint)

        borderPaint.strokeWidth = context.dpf(1.1f)
        borderPaint.color = PdaPalette.withAlpha(brdCol, (235 * alphaMul).toInt())
        canvas.drawPath(path, borderPaint)

        textPaint.textSize = context.spf(textSp)
        textPaint.color = PdaPalette.withAlpha(fgCol, (255 * alphaMul).toInt())

        val iconSize = if (icon != PdaIcon.NONE || busy) context.dpf(textSp + 1.5f) else 0f
        val gap = if (iconSize > 0f && label.isNotEmpty()) context.dpf(6.5f) else 0f
        val dotW = if (dotColor != 0) context.dpf(11f) else 0f
        val availText = max(0f, w - context.dpf(padHDp * 1.2f) - iconSize - gap - dotW)
        val drawText = if (label.isNotEmpty()) {
            TextUtils.ellipsize(label, textPaint, availText, TextUtils.TruncateAt.END).toString()
        } else ""
        val txtW = if (drawText.isNotEmpty()) textPaint.measureText(drawText) else 0f
        val totalW = dotW + iconSize + gap + txtW
        var curX = (w - totalW) * 0.5f

        if (dotColor != 0) {
            val dr = context.dpf(3.2f)
            val dcy = h * 0.5f
            dotPaint.color = PdaPalette.withAlpha(dotColor, 75)
            canvas.drawCircle(curX + dr, dcy, dr * 1.9f, dotPaint)
            dotPaint.color = dotColor
            canvas.drawCircle(curX + dr, dcy, dr, dotPaint)
            curX += dotW
        }

        if (busy) {
            val r = iconSize * 0.42f
            val icx = curX + iconSize * 0.5f
            val icy = h * 0.5f
            spinRect.set(icx - r, icy - r, icx + r, icy + r)
            spinPaint.strokeWidth = context.dpf(1.8f)
            spinPaint.color = PdaPalette.withAlpha(fgCol, 70)
            canvas.drawCircle(icx, icy, r, spinPaint)
            spinPaint.color = PdaPalette.withAlpha(fgCol, (255 * alphaMul).toInt())
            canvas.drawArc(spinRect, animPhase * 360f, 110f, false, spinPaint)
            curX += iconSize + gap
        } else if (icon != PdaIcon.NONE) {
            drawPdaIcon(
                canvas, icon,
                curX + iconSize * 0.5f, h * 0.5f,
                iconSize,
                PdaPalette.withAlpha(fgCol, (255 * alphaMul).toInt()),
                context.dpf(1.5f),
            )
            curX += iconSize + gap
        }

        if (drawText.isNotEmpty()) {
            val fm = textPaint.fontMetrics
            val ty = h * 0.5f - (fm.ascent + fm.descent) * 0.5f
            canvas.drawText(drawText, curX, ty, textPaint)
        }

        canvas.restore()
    }
}

/**
 * Заголовок раздела: полоса ui_pda2_caption из КПК «Чистого неба».
 */
class PdaHeaderBar(context: Context) : View(context) {
    var title: String = ""
        set(value) {
            field = value
            invalidate()
        }

    var badgeText: String = ""
        set(value) {
            field = value
            invalidate()
        }

    var badgeColor: Int = PdaPalette.TEXT_DIM
        set(value) {
            field = value
            invalidate()
        }

    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val linePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val outer = Path()
    private val strip = Path()
    private val titlePaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        color = PdaPalette.TEXT_BRIGHT
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
    }
    private val badgePaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
    }
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG)

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        val s = context.dpf(0.5f)
        val c = h * 0.26f
        val m = context.dpf(3f)
        chamfer(outer, s, s, w - s, h - s, c, c, 0f, 0f)
        chamfer(strip, m, m, w - m, h - m, c * 0.7f, c * 0.7f, 0f, 0f)
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        fillPaint.color = PdaPalette.PANEL_BOT
        canvas.drawPath(outer, fillPaint)
        fillPaint.color = PdaPalette.STRIP
        canvas.drawPath(strip, fillPaint)
        linePaint.strokeWidth = context.dpf(1f)
        linePaint.color = PdaPalette.BORDER
        canvas.drawPath(outer, linePaint)

        val hDp = h / context.resources.displayMetrics.density
        titlePaint.textSize = context.spf((hDp * 0.45f).coerceIn(12f, 16f))
        val fm = titlePaint.fontMetrics
        val ty = h * 0.5f - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(title, context.dpf(12f), ty, titlePaint)

        if (badgeText.isNotEmpty()) {
            badgePaint.textSize = context.spf((hDp * 0.31f).coerceIn(9f, 11.5f))
            badgePaint.color = badgeColor
            val bw = badgePaint.measureText(badgeText)
            val bfm = badgePaint.fontMetrics
            val by = h * 0.5f - (bfm.ascent + bfm.descent) * 0.5f
            val bx = w - context.dpf(10f) - bw
            canvas.drawText(badgeText, bx, by, badgePaint)
            val dr = context.dpf(2.6f)
            dotPaint.color = PdaPalette.withAlpha(badgeColor, 75)
            canvas.drawCircle(bx - context.dpf(7.5f), h * 0.5f, dr * 1.9f, dotPaint)
            dotPaint.color = badgeColor
            canvas.drawCircle(bx - context.dpf(7.5f), h * 0.5f, dr, dotPaint)
        }
    }
}

/**
 * Карточка выбора игры (ТЧ / ЧН / ЗП) со строгим масштабом 1:1 и анимациями.
 */
class PdaGameCard(
    context: Context,
    val game: Game,
    private val artwork: Bitmap?,
) : View(context) {

    enum class BadgeState { READY, PACK_NEEDED, MISSING }

    var selectedState: Boolean = false
        set(value) {
            if (field == value) return
            field = value
            animateSelect(value)
            invalidate()
        }

    var badgeState: BadgeState = BadgeState.MISSING
        set(value) {
            field = value
            invalidate()
        }

    var badgeLabel: String = ""
        set(value) {
            field = value
            invalidate()
        }

    private var selectAmt = 0f
    private var pressAmt = 0f
    private var scanPhase = 0f
    private var selectAnim: ValueAnimator? = null
    private var pressAnim: ValueAnimator? = null
    private var pulseAnim: ValueAnimator? = null

    private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val imgPaint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
    private val shadePaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val bracketPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.SQUARE
    }
    private val pillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
    }
    private val gameName = game.title(Locale.getDefault().language in listOf("ru", "uk", "be")).substringAfter(": ")
    private val namePaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
        textAlign = Paint.Align.CENTER
    }
    private val grayFilter = ColorMatrixColorFilter(ColorMatrix().apply { setSaturation(0f) })
    private val imgRect = RectF()
    private val srcRect = Rect()
    private val pillRect = RectF()
    private val clipPath = Path()

    init {
        isClickable = true
        isFocusable = true
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        if (pulseAnim == null) {
            pulseAnim = ValueAnimator.ofFloat(0f, 1f).apply {
                duration = 3200L
                repeatCount = ValueAnimator.INFINITE
                interpolator = LinearInterpolator()
                addUpdateListener {
                    scanPhase = it.animatedValue as Float
                    if (selectAmt > 0.05f || badgeState != BadgeState.READY) {
                        invalidate()
                    }
                }
                start()
            }
        }
    }

    override fun onDetachedFromWindow() {
        pulseAnim?.cancel()
        pulseAnim = null
        selectAnim?.cancel()
        selectAnim = null
        pressAnim?.cancel()
        pressAnim = null
        super.onDetachedFromWindow()
    }

    private fun animateSelect(sel: Boolean) {
        selectAnim?.cancel()
        selectAnim = ValueAnimator.ofFloat(selectAmt, if (sel) 1f else 0f).apply {
            duration = 190L
            interpolator = DecelerateInterpolator()
            addUpdateListener {
                selectAmt = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    private fun animatePress(pressed: Boolean) {
        pressAnim?.cancel()
        pressAnim = ValueAnimator.ofFloat(pressAmt, if (pressed) 1f else 0f).apply {
            duration = if (pressed) 75L else 150L
            interpolator = DecelerateInterpolator()
            addUpdateListener {
                pressAmt = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                animatePress(true)
                performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> animatePress(false)
        }
        return super.onTouchEvent(event)
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 4f || h <= 4f) return

        // Строгий квадрат 1:1 — иконки игр никогда не растягиваются и не уезжают.
        val outerPad = context.dpf(6f)
        val nameSp = 13f
        val nameH = context.dpf(nameSp + 9f)
        val side = min(max(8f, w - outerPad * 2f), max(8f, h - outerPad * 2f - nameH))
        val left = (w - side) * 0.5f
        val top = (h - side - nameH) * 0.5f

        val scale = 1f + selectAmt * 0.025f - pressAmt * 0.045f
        canvas.save()
        canvas.translate(w * 0.5f, h * 0.5f)
        canvas.scale(scale, scale)
        canvas.translate(-w * 0.5f, -h * 0.5f)

        imgRect.set(left, top, left + side, top + side)
        val r = context.dpf(3.5f)

        if (selectAmt > 0.02f) {
            val pulse = 0.72f + 0.28f * sin(scanPhase * 2f * PI).toFloat()
            strokePaint.strokeWidth = context.dpf(5f)
            strokePaint.color = PdaPalette.withAlpha(PdaPalette.ACCENT, (selectAmt * pulse * 78f).toInt())
            canvas.drawRoundRect(imgRect, r, r, strokePaint)
        }

        bgPaint.color = Color.rgb(16, 18, 20)
        canvas.drawRoundRect(imgRect, r, r, bgPaint)

        clipPath.reset()
        clipPath.addRoundRect(imgRect, r, r, Path.Direction.CW)
        canvas.save()
        canvas.clipPath(clipPath)

        if (artwork != null && !artwork.isRecycled) {
            val bw = artwork.width
            val bh = artwork.height
            val minSide = min(bw, bh)
            val sx = (bw - minSide) / 2
            val sy = (bh - minSide) / 2
            srcRect.set(sx, sy, sx + minSide, sy + minSide)
            // Файлов игры нет -- обложка чёрно-белая.
            imgPaint.colorFilter = if (badgeState == BadgeState.MISSING) grayFilter else null
            imgPaint.alpha = if (badgeState == BadgeState.MISSING) 170 else 255
            canvas.drawBitmap(artwork, srcRect, imgRect, imgPaint)
        }

        if (selectAmt > 0.15f) {
            val scanY = imgRect.top + scanPhase * side
            shadePaint.shader = LinearGradient(
                0f, scanY - context.dpf(14f), 0f, scanY + context.dpf(2f),
                intArrayOf(0, PdaPalette.withAlpha(PdaPalette.ACCENT_BRIGHT, (selectAmt * 42f).toInt()), 0),
                null, Shader.TileMode.CLAMP,
            )
            canvas.drawRect(imgRect.left, scanY - context.dpf(14f), imgRect.right, scanY + context.dpf(2f), shadePaint)
        }

        canvas.restore()

        // Статусная LED-метка в правом верхнем углу
        val ledColor = when (badgeState) {
            BadgeState.READY -> PdaPalette.GREEN
            BadgeState.PACK_NEEDED -> PdaPalette.CYAN
            BadgeState.MISSING -> PdaPalette.WARN
        }
        val bSp = (side / context.resources.displayMetrics.density * 0.048f).coerceIn(8.5f, 11f)
        textPaint.textSize = context.spf(bSp)
        val bTextW = if (badgeLabel.isNotEmpty()) textPaint.measureText(badgeLabel) else 0f
        val pillH = context.dpf(bSp + 7.5f)
        val dr = context.dpf(2.7f)
        val pillW = if (bTextW > 0f) context.dpf(14f) + bTextW + context.dpf(6f) else pillH
        val pMargin = context.dpf(6f)
        pillRect.set(imgRect.right - pMargin - pillW, imgRect.top + pMargin, imgRect.right - pMargin, imgRect.top + pMargin + pillH)
        pillPaint.color = Color.argb(210, 11, 13, 15)
        canvas.drawRoundRect(pillRect, context.dpf(2.5f), context.dpf(2.5f), pillPaint)
        strokePaint.strokeWidth = context.dpf(0.9f)
        strokePaint.color = PdaPalette.withAlpha(ledColor, 190)
        canvas.drawRoundRect(pillRect, context.dpf(2.5f), context.dpf(2.5f), strokePaint)

        val dcx = if (bTextW > 0f) pillRect.left + context.dpf(7.5f) else pillRect.centerX()
        val dcy = pillRect.centerY()
        val ledPulse = if (badgeState == BadgeState.READY) 1f else 0.5f + 0.5f * sin(scanPhase * 4f * PI).toFloat()
        dotPaint.color = PdaPalette.withAlpha(ledColor, (85 * ledPulse).toInt())
        canvas.drawCircle(dcx, dcy, dr * 1.9f, dotPaint)
        dotPaint.color = PdaPalette.withAlpha(ledColor, (175 + 80 * ledPulse).toInt())
        canvas.drawCircle(dcx, dcy, dr, dotPaint)
        if (bTextW > 0f) {
            textPaint.color = PdaPalette.TEXT_BRIGHT
            val bfm = textPaint.fontMetrics
            canvas.drawText(
                badgeLabel,
                dcx + dr + context.dpf(4.5f),
                pillRect.centerY() - (bfm.ascent + bfm.descent) * 0.5f,
                textPaint,
            )
        }

        // Название -- под обложкой, белым по тёмному
        namePaint.textSize = context.spf(nameSp)
        namePaint.color = if (badgeState == BadgeState.MISSING) PdaPalette.TEXT_DIM else PdaPalette.TEXT_BRIGHT
        val name = TextUtils.ellipsize(gameName, namePaint, w - outerPad, TextUtils.TruncateAt.END).toString()
        val nfm = namePaint.fontMetrics
        canvas.drawText(name, w * 0.5f, imgRect.bottom + context.dpf(4f) + nameH * 0.5f - (nfm.ascent + nfm.descent) * 0.5f, namePaint)

        // Рамка
        strokePaint.strokeWidth = context.dpf(if (selectAmt > 0.1f) 1.5f else 1.1f)
        strokePaint.color = blendColor(PdaPalette.BORDER, PdaPalette.ACCENT, selectAmt)
        canvas.drawRoundRect(imgRect, r, r, strokePaint)

        // Угловые тактические скобы (как на карте/блоках КПК)
        val brk = min(context.dpf(14f), side * 0.13f)
        val ext = context.dpf(3.5f) * selectAmt
        val pulse = 0.72f + 0.28f * sin(scanPhase * 2f * PI).toFloat()
        bracketPaint.strokeWidth = context.dpf(if (selectAmt > 0.1f) 2.2f else 1.3f)
        bracketPaint.color = if (selectAmt > 0.05f) {
            PdaPalette.withAlpha(PdaPalette.ACCENT_BRIGHT, (selectAmt * pulse * 255f).toInt())
        } else {
            PdaPalette.withAlpha(PdaPalette.BORDER_BRIGHT, 145)
        }
        val l = imgRect.left - ext
        val t = imgRect.top - ext
        val ri = imgRect.right + ext
        val b = imgRect.bottom + ext
        canvas.drawLine(l, t + brk, l, t, bracketPaint)
        canvas.drawLine(l, t, l + brk, t, bracketPaint)
        canvas.drawLine(ri - brk, t, ri, t, bracketPaint)
        canvas.drawLine(ri, t, ri, t + brk, bracketPaint)
        canvas.drawLine(l, b - brk, l, b, bracketPaint)
        canvas.drawLine(l, b, l + brk, b, bracketPaint)
        canvas.drawLine(ri - brk, b, ri, b, bracketPaint)
        canvas.drawLine(ri, b, ri, b - brk, bracketPaint)

        canvas.restore()
    }
}

/**
 * Сегментированная шкала прогресса в стиле КПК.
 */
class PdaProgressBar(context: Context) : View(context) {
    var progress: Float = 0f
        set(value) {
            field = value.coerceIn(0f, 1f)
            invalidate()
        }

    var indeterminate: Boolean = false
        set(value) {
            if (field == value) return
            field = value
            updateAnim()
            invalidate()
        }

    var accentColor: Int = PdaPalette.CYAN
        set(value) {
            field = value
            invalidate()
        }

    private var phase = 0f
    private var anim: ValueAnimator? = null
    private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val segPaint = Paint(Paint.ANTI_ALIAS_FLAG)

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        updateAnim()
    }

    override fun onDetachedFromWindow() {
        anim?.cancel()
        anim = null
        super.onDetachedFromWindow()
    }

    private fun updateAnim() {
        if (isAttachedToWindow && indeterminate && anim == null) {
            anim = ValueAnimator.ofFloat(0f, 1f).apply {
                duration = 1250L
                repeatCount = ValueAnimator.INFINITE
                interpolator = LinearInterpolator()
                addUpdateListener {
                    phase = it.animatedValue as Float
                    invalidate()
                }
                start()
            }
        } else if (!indeterminate && anim != null) {
            anim?.cancel()
            anim = null
        }
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        setMeasuredDimension(w, resolveSize(context.dpi(12f), heightMeasureSpec))
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 4f || h <= 4f) return
        bgPaint.color = Color.rgb(10, 12, 14)
        canvas.drawRect(0f, 0f, w, h, bgPaint)
        borderPaint.strokeWidth = context.dpf(1f)
        borderPaint.color = PdaPalette.BORDER
        canvas.drawRect(0.5f, 0.5f, w - 0.5f, h - 0.5f, borderPaint)

        val pad = context.dpf(2f)
        val innerW = w - pad * 2f
        val innerH = h - pad * 2f
        val segStep = context.dpf(6f)
        val segW = context.dpf(4f)
        val count = max(1, (innerW / segStep).toInt())

        for (i in 0 until count) {
            val sx = pad + i * (innerW / count)
            val norm = i.toFloat() / count
            val alpha = if (indeterminate) {
                val dist = abs(norm - phase)
                val wrap = min(dist, 1f - dist)
                if (wrap < 0.22f) (255 * (1f - wrap / 0.22f)).toInt() else 0
            } else {
                if (norm < progress) 255 else 0
            }
            segPaint.color = if (alpha > 0) PdaPalette.withAlpha(accentColor, alpha)
            else Color.rgb(28, 32, 35)
            canvas.drawRect(sx, pad, sx + min(segW, innerW / count - 1f), pad + innerH, segPaint)
        }
    }
}

/**
 * Верхняя полоса КПК «Чистого неба»: слева подпись «FFD@32-45\\\\Карта», справа вкладки (выбранная -- тёмная) и
 * кнопка драйвера Turnip / PanVK на месте последней.
 */
class PdaTabBar(context: Context) : View(context) {
    var tabs: List<String> = emptyList()
        set(value) {
            field = value
            requestLayout()
            invalidate()
        }

    /** Версия слева: видна всегда целиком, [prefix] перед ней -- если хватает места. */
    var title: String = ""
        set(value) {
            field = value
            invalidate()
        }

    var prefix: String = ""

    var activeTab: Int = 0
        set(value) {
            if (field == value) return
            field = value
            animateIndicator(value.toFloat())
        }

    var driverLabel: String = "Turnip / PanVK"
        set(value) {
            field = value
            invalidate()
        }

    var driverDotColor: Int = PdaPalette.TEXT_DIM
        set(value) {
            field = value
            invalidate()
        }

    var updateDotVisible: Boolean = false
        set(value) {
            field = value
            invalidate()
        }

    var onTabSelected: ((Int) -> Unit)? = null
    var onDriverClick: (() -> Unit)? = null

    private var indicatorPos = 0f
    private var driverPressed = false
    private var indicatorAnim: ValueAnimator? = null
    private val tabRects = ArrayList<RectF>()
    private val driverRect = RectF()
    private val linePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
    }
    private val titlePaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        color = PdaPalette.CLOCK_TEXT
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.NORMAL)
    }
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val path = Path()

    init {
        isClickable = true
    }

    override fun onDetachedFromWindow() {
        indicatorAnim?.cancel()
        indicatorAnim = null
        super.onDetachedFromWindow()
    }

    private fun animateIndicator(target: Float) {
        indicatorAnim?.cancel()
        indicatorAnim = ValueAnimator.ofFloat(indicatorPos, target).apply {
            duration = 190L
            interpolator = DecelerateInterpolator()
            addUpdateListener {
                indicatorPos = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val x = event.x
        val y = event.y
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                if (driverRect.contains(x, y)) {
                    driverPressed = true
                    performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                    invalidate()
                }
                return true
            }
            MotionEvent.ACTION_UP -> {
                val wasDriver = driverPressed
                driverPressed = false
                invalidate()
                if (wasDriver && driverRect.contains(x, y)) {
                    onDriverClick?.invoke()
                    return true
                }
                for (i in tabRects.indices) {
                    if (tabRects[i].contains(x, y)) {
                        performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP)
                        onTabSelected?.invoke(i)
                        return true
                    }
                }
            }
            MotionEvent.ACTION_CANCEL -> {
                driverPressed = false
                invalidate()
            }
        }
        return super.onTouchEvent(event)
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 4f || h <= 4f) return

        // Рамка полосы -- как у ui_pda2_caption
        val half = context.dpf(0.5f)
        val c = h * 0.24f
        chamfer(path, half, half, w - half, h - half, c, c, 0f, 0f)
        fillPaint.color = PdaPalette.PANEL_BOT
        canvas.drawPath(path, fillPaint)
        linePaint.strokeWidth = context.dpf(1f)
        linePaint.color = PdaPalette.BORDER
        canvas.drawPath(path, linePaint)

        val m = context.dpf(4f)
        val gap = context.dpf(3f)
        val hDp = h / context.resources.displayMetrics.density
        val padH = context.dpf(15f)
        val dotW = context.dpf(12f)
        textPaint.textSize = context.spf((hDp * 0.36f).coerceIn(13f, 16f))
        titlePaint.textSize = context.spf((hDp * 0.32f).coerceIn(11.5f, 14f))
        val titlePad = context.dpf(12f)
        // Сначала место версии, остальное вкладкам: не входят -- ужимаются вместе с текстом.
        val room = max(w * 0.66f, w - m * 2f - gap - titlePad * 2f - titlePaint.measureText(title))
        val want = tabs.sumOf { (textPaint.measureText(it) + padH * 2f + gap).toDouble() }.toFloat() +
            textPaint.measureText(driverLabel) + dotW + padH * 2f
        val fit = min(1f, room / max(1f, want))
        textPaint.textSize *= fit
        val pad = padH * fit
        val fm = textPaint.fontMetrics
        val textY = h * 0.5f - (fm.ascent + fm.descent) * 0.5f

        // Справа налево: драйвер, затем вкладки
        var right = w - m
        val drvW = textPaint.measureText(driverLabel) + dotW + pad * 2f
        driverRect.set(right - drvW, m, right, h - m)
        right = driverRect.left - gap
        val widths = tabs.map { textPaint.measureText(it) + pad * 2f }
        var x = right - widths.sum() - gap * max(0, tabs.size - 1)
        val stripRight = x - gap

        chamfer(path, driverRect.left, driverRect.top, driverRect.right, driverRect.bottom, 0f, c * 0.8f, 0f, 0f)
        fillPaint.color = if (driverPressed) PdaPalette.TAB_ACTIVE else PdaPalette.STRIP
        canvas.drawPath(path, fillPaint)
        val dr = context.dpf(3f)
        dotPaint.color = PdaPalette.withAlpha(driverDotColor, 80)
        canvas.drawCircle(driverRect.left + pad + dr, h * 0.5f, dr * 1.8f, dotPaint)
        dotPaint.color = driverDotColor
        canvas.drawCircle(driverRect.left + pad + dr, h * 0.5f, dr, dotPaint)
        textPaint.color = PdaPalette.TEXT_BRIGHT
        canvas.drawText(driverLabel, driverRect.left + pad + dotW, textY, textPaint)

        tabRects.clear()
        for (i in tabs.indices) {
            val box = RectF(x, m, x + widths[i], h - m)
            tabRects.add(box)
            val sel = (1f - abs(indicatorPos - i)).coerceIn(0f, 1f)
            fillPaint.color = blendColor(PdaPalette.TAB, PdaPalette.TAB_ACTIVE, sel)
            canvas.drawRect(box, fillPaint)
            if (sel > 0f) {
                linePaint.color = PdaPalette.withAlpha(PdaPalette.ACCENT, (150 * sel).toInt())
                canvas.drawRect(box.left + half, box.top + half, box.right - half, box.bottom - half, linePaint)
            }
            textPaint.color = blendColor(PdaPalette.TEXT_BRIGHT, Color.WHITE, sel)
            canvas.drawText(tabs[i], box.left + pad, textY, textPaint)
            if (i == 1 && updateDotVisible) {
                dotPaint.color = PdaPalette.GREEN
                canvas.drawCircle(box.right - context.dpf(6f), box.top + context.dpf(6f), context.dpf(2.6f), dotPaint)
            }
            x = box.right + gap
        }

        chamfer(path, m, m, stripRight, h - m, c * 0.8f, 0f, 0f, 0f)
        fillPaint.color = PdaPalette.STRIP
        canvas.drawPath(path, fillPaint)
        val space = max(1f, stripRight - m - titlePad * 2f)
        val full = "$prefix   $title"
        // С подписью -- пока текст не мельче 4/5 обычного, иначе одна версия во всю ширину.
        val line = if (prefix.isNotEmpty() && titlePaint.measureText(full) * 0.8f <= space) full else title
        titlePaint.textSize *= min(1f, space / max(1f, titlePaint.measureText(line)))
        val tfm = titlePaint.fontMetrics
        canvas.drawText(line, m + titlePad, h * 0.5f - (tfm.ascent + tfm.descent) * 0.5f, titlePaint)
    }
}

private fun blendColor(c1: Int, c2: Int, t: Float): Int {
    val k = t.coerceIn(0f, 1f)
    return Color.argb(
        (Color.alpha(c1) + (Color.alpha(c2) - Color.alpha(c1)) * k).toInt(),
        (Color.red(c1) + (Color.red(c2) - Color.red(c1)) * k).toInt(),
        (Color.green(c1) + (Color.green(c2) - Color.green(c1)) * k).toInt(),
        (Color.blue(c1) + (Color.blue(c2) - Color.blue(c1)) * k).toInt(),
    )
}
