package app.stalker.callofpripyat

import android.app.Activity
import android.content.Context
import android.os.Build
import android.os.PowerManager

/**
 * Защита от троттлинга (25.10): когда система сообщает о заметном нагреве (THERMAL_STATUS_MODERATE и выше), окну
 * включается режим постоянной производительности -- частоты держатся на уровне, который устройство выдерживает без
 * сброса, вместо пилы «разогнались -- перегрелись -- провал». Пока не жарко -- ничего не меняется (потолка FPS нет).
 */
class ThermalGuard(private val activity: Activity) {
    private var listener: PowerManager.OnThermalStatusChangedListener? = null
    private var sustained = false

    fun start() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q || listener != null) return
        try {
            val pm = activity.getSystemService(Context.POWER_SERVICE) as PowerManager
            if (!pm.isSustainedPerformanceModeSupported) return
            val l = PowerManager.OnThermalStatusChangedListener { status ->
                val hot = status >= PowerManager.THERMAL_STATUS_MODERATE
                activity.runOnUiThread { apply(hot) }
            }
            listener = l
            pm.addThermalStatusListener(l)
            apply(pm.currentThermalStatus >= PowerManager.THERMAL_STATUS_MODERATE)
        } catch (_: Throwable) {
        }
    }

    fun stop() {
        val l = listener ?: return
        listener = null
        try {
            (activity.getSystemService(Context.POWER_SERVICE) as PowerManager).removeThermalStatusListener(l)
        } catch (_: Throwable) {
        }
    }

    private fun apply(hot: Boolean) {
        if (hot == sustained) return
        sustained = hot
        try {
            activity.window.setSustainedPerformanceMode(hot)
        } catch (_: Throwable) {
        }
    }
}
