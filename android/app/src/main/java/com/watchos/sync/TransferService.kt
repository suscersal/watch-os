package com.watchos.sync

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager

/**
 * Держит процесс живым и показывает в шторке прогресс долгой передачи (обновление прошивки), пока приложение свёрнуто.
 * Саму передачу делает MainActivity в своём потоке: сервис только владеет уведомлением и wake lock.
 * Запуск: [begin], обновление процента: [update], конец: [end] (оставляет обычное уведомление с итогом).
 */
class TransferService : Service() {
    private var wake: PowerManager.WakeLock? = null

    companion object {
        private const val CHANNEL = "transfer"
        private const val ID_ONGOING = 3
        private const val ID_RESULT = 4

        private fun channel(c: Context) {
            c.getSystemService(NotificationManager::class.java)
                .createNotificationChannel(NotificationChannel(CHANNEL, tr("Transfers", "Передача на часы"), NotificationManager.IMPORTANCE_LOW))
        }

        private fun build(c: Context, title: String, text: String, pct: Int, ongoing: Boolean): Notification {
            val open = PendingIntent.getActivity(c, 0, Intent(c, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE)
            val b = Notification.Builder(c, CHANNEL)
                .setContentTitle(title)
                .setContentText(text)
                .setSmallIcon(if (ongoing) android.R.drawable.stat_sys_upload else android.R.drawable.stat_notify_sync)
                .setContentIntent(open)
                .setOnlyAlertOnce(true)
                .setOngoing(ongoing)
                .setAutoCancel(!ongoing)
            if (ongoing) b.setProgress(100, pct, false)
            return b.build()
        }

        /** Запускает сервис с уведомлением «title 0%». Вызывать, пока приложение на экране (иначе Android не даст). */
        fun begin(c: Context, title: String) {
            channel(c)
            c.startForegroundService(Intent(c, TransferService::class.java).putExtra("title", title))
        }

        fun update(c: Context, title: String, pct: Int) {
            c.getSystemService(NotificationManager::class.java).notify(ID_ONGOING, build(c, title, "$pct%", pct, true))
        }

        /** Останавливает сервис и оставляет итоговое уведомление (успех или ошибка). */
        fun end(c: Context, title: String, text: String) {
            c.stopService(Intent(c, TransferService::class.java))
            channel(c)
            c.getSystemService(NotificationManager::class.java).notify(ID_RESULT, build(c, title, text, 100, false))
        }
    }

    override fun onBind(i: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val title = intent?.getStringExtra("title") ?: tr("Updating the watch", "Обновление часов")
        channel(this)
        val n = build(this, title, "0%", 0, true)
        if (Build.VERSION.SDK_INT >= 29) startForeground(ID_ONGOING, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        else startForeground(ID_ONGOING, n)
        if (wake == null) {
            wake = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "watchsync:transfer")
                .also { it.acquire(30 * 60 * 1000L) }          // с запасом на самый долгий образ; сервис остановит MainActivity
        }
        return START_NOT_STICKY                                  // убил процесс - передача всё равно оборвалась, перезапускать нечего
    }

    override fun onDestroy() {
        wake?.let { if (it.isHeld) it.release() }
        wake = null
        stopForeground(STOP_FOREGROUND_REMOVE)
        super.onDestroy()
    }
}
