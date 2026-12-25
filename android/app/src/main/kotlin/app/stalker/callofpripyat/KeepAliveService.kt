package app.stalker.callofpripyat

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder

/**
 * Служба переднего плана на время игры: процесс с такой службой система выгружает из памяти в последнюю
 * очередь, и игрок, вернувшись из другого приложения, продолжает игру, а не видит главное меню (решение
 * пользователя 18.10). Когда игрок закрывает игру сам (смахивает из списка задач или выходит из меню),
 * служба останавливается вместе с задачей -- ничего не держит.
 */
open class KeepAliveService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val manager = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            manager.createNotificationChannel(
                NotificationChannel(CHANNEL, "Game", NotificationManager.IMPORTANCE_MIN))
        }
        val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            Notification.Builder(this, CHANNEL) else @Suppress("DEPRECATION") Notification.Builder(this)
        val notification = builder
            .setSmallIcon(applicationInfo.icon)
            .setContentTitle(applicationInfo.loadLabel(packageManager))
            .setOngoing(true)
            .build()
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q)
                startForeground(ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK)
            else
                startForeground(ID, notification)
        } catch (e: Exception) {
            // Не вышло стать службой переднего плана -- игра работает как раньше.
            stopSelf()
        }
        return START_NOT_STICKY
    }

    override fun onTaskRemoved(rootIntent: Intent?) {
        stopSelf()
        super.onTaskRemoved(rootIntent)
    }

    private companion object {
        const val CHANNEL = "keep_alive"
        const val ID = 1
    }
}

/** Служба процесса :soc. Отдельный класс нужен, чтобы служба жила в том же процессе, что и игра. */
class KeepAliveSocService : KeepAliveService()

/** Служба процесса :cs. */
class KeepAliveCsService : KeepAliveService()

/** Служба процесса :cop. */
class KeepAliveCopService : KeepAliveService()
