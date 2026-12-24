package app.stalker.callofpripyat

import android.app.Activity
import android.graphics.Color
import android.os.Build
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.util.TypedValue
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.WindowInsets
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.FrameLayout

/**
 * Поле ввода над экранной клавиатурой (решение пользователя 14.10).
 *
 * Прежде клавиатура говорила с невидимым полем SDL, а движку доставалась только
 * разница «что стало минус что было» -- набором стираний и букв. Подсказки Т9
 * заменяют слово целиком, и эта разница расходилась с текстом игры: слово не
 * менялось, а следующие буквы добавляли мусор («Гуппировка аа»). Да и само поле
 * игры клавиатура часто закрывала.
 *
 * Теперь клавиатура работает с обычным полем Android, видимым прямо над ней:
 * подсказки, исправления, вставка -- всё как в любом приложении. Движок раз в кадр
 * забирает весь текст целиком (imeTakeText) и ставит его в своё поле; Enter --
 * обычная клавиша Enter для игры.
 */
class ImeOverlay(private val activity: Activity) {
    private var bar: FrameLayout? = null
    private var edit: EditText? = null
    private var suppress = false
    private var imeSeen = false

    @Volatile
    private var pending: String? = null

    /** Текст, изменённый с прошлого вызова, или null. Вызывается из потока движка. */
    fun takeText(): String? {
        val text = pending
        pending = null
        return text
    }

    fun show(text: String) {
        activity.runOnUiThread {
            val e = edit ?: create()
            suppress = true
            if (e.text.toString() != text) {
                e.setText(text)
            }
            e.setSelection(e.text.length)
            suppress = false
            bar?.visibility = View.VISIBLE
            imeSeen = false
            e.requestFocus()
            val imm = activity.getSystemService(Activity.INPUT_METHOD_SERVICE) as InputMethodManager
            imm.showSoftInput(e, InputMethodManager.SHOW_IMPLICIT)
        }
    }

    /** Клавиатура закрыта (или полосы нет) -- открыть снова; набранный в поле текст остаётся. */
    fun showIfHidden(text: String) {
        activity.runOnUiThread {
            val e = edit
            val shown = bar?.visibility == View.VISIBLE
            if (e != null && shown && imeOpen()) return@runOnUiThread
            show(if (e != null && shown) e.text.toString() else text)
        }
    }

    private fun imeOpen(): Boolean {
        val decor = activity.window.decorView
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R)
            return decor.rootWindowInsets?.isVisible(WindowInsets.Type.ime()) ?: false
        val visible = android.graphics.Rect()
        decor.getWindowVisibleDisplayFrame(visible)
        return decor.rootView.height - visible.bottom > decor.rootView.height * 0.15f
    }

    fun hide() {
        activity.runOnUiThread {
            val e = edit ?: return@runOnUiThread
            val imm = activity.getSystemService(Activity.INPUT_METHOD_SERVICE) as InputMethodManager
            imm.hideSoftInputFromWindow(e.windowToken, 0)
            e.clearFocus()
            bar?.visibility = View.GONE
            pending = null
        }
    }

    private fun create(): EditText {
        val density = activity.resources.displayMetrics.density
        val e = EditText(activity).apply {
            setSingleLine(true)
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_AUTO_CORRECT
            imeOptions = EditorInfo.IME_ACTION_DONE or EditorInfo.IME_FLAG_NO_EXTRACT_UI or
                EditorInfo.IME_FLAG_NO_FULLSCREEN
            setTextColor(Color.rgb(240, 217, 182))
            setHintTextColor(Color.GRAY)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 20f)
            setBackgroundColor(Color.argb(235, 24, 22, 20))
            val pad = (10 * density).toInt()
            setPadding(pad, pad, pad, pad)
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
                override fun afterTextChanged(s: Editable?) {
                    if (!suppress) {
                        pending = s?.toString() ?: ""
                    }
                }
            })
            setOnEditorActionListener { _, actionId, event ->
                val enter = actionId == EditorInfo.IME_ACTION_DONE || actionId == EditorInfo.IME_ACTION_GO ||
                    (event != null && event.keyCode == KeyEvent.KEYCODE_ENTER && event.action == KeyEvent.ACTION_DOWN)
                if (enter) {
                    // Сначала текст (движок заберёт его в этом же кадре), потом Enter.
                    pending = text.toString()
                    org.libsdl.app.SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_ENTER)
                    org.libsdl.app.SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_ENTER)
                }
                enter
            }
        }
        val frame = FrameLayout(activity).apply {
            setBackgroundColor(Color.argb(160, 0, 0, 0))
            visibility = View.GONE
            addView(e, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT))
        }
        activity.addContentView(frame, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM))
        // Поле -- вплотную над клавиатурой: игра на весь экран, окно под клавиатуру не сжимается, поэтому
        // сдвигаем поле на высоту клавиатуры сами. Клавиатуру убрали (жест «Назад») -- убираем и поле.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            activity.window.decorView.setOnApplyWindowInsetsListener { decor, insets ->
                val ime = insets.getInsets(WindowInsets.Type.ime()).bottom
                frame.translationY = -ime.toFloat()
                if (ime > 0) {
                    imeSeen = true
                } else if (imeSeen && frame.visibility == View.VISIBLE) {
                    imeSeen = false
                    frame.visibility = View.GONE
                    e.clearFocus()
                }
                decor.onApplyWindowInsets(insets)
            }
        }
        // Слушатель отступов выше срабатывает не всегда (его может занять SDL, до Android 11 его нет), и полоса
        // оставалась на экране без клавиатуры -- например, после выхода из окна сохранения касанием в игре
        // (бетатестер, 20.10). Каждую перекладку окна проверяем, открыта ли клавиатура; закрылась -- полосу прячем.
        frame.viewTreeObserver.addOnGlobalLayoutListener {
            if (frame.visibility != View.VISIBLE) return@addOnGlobalLayoutListener
            val decor = activity.window.decorView
            val open: Boolean
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                open = decor.rootWindowInsets?.isVisible(WindowInsets.Type.ime()) ?: false
            } else {
                val visible = android.graphics.Rect()
                decor.getWindowVisibleDisplayFrame(visible)
                val covered = decor.rootView.height - visible.bottom
                open = covered > decor.rootView.height * 0.15f
                frame.translationY = if (open) -covered.toFloat() else 0f
            }
            if (open) {
                imeSeen = true
            } else if (imeSeen) {
                imeSeen = false
                frame.visibility = View.GONE
                e.clearFocus()
            }
        }
        bar = frame
        edit = e
        return e
    }
}
