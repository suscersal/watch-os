package com.watchos.ai

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.util.Base64
import java.io.ByteArrayOutputStream

/**
 * Картинка для часов: baseline-JPEG не больше MAX_W x MAX_H и ~MAX_BYTES байт (декодер часов - TJpgDec, прогрессивные не читает;
 * Bitmap.compress даёт обычный baseline). Прозрачность заливается белым.
 */
object WebImage {
    const val MAX_W = 360            // ширина тела экрана часов с отступами
    const val MAX_H = 440
    const val MAX_BYTES = 45_000     // в base64 ~60 КБ: часы принимают ответ до 96 КБ

    fun toWatchJson(data: ByteArray): String {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(data, 0, data.size, bounds)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) throw WebError(415, "Cannot decode image")
        if (bounds.outWidth.toLong() * bounds.outHeight > 40_000_000L) throw WebError(413, "Image is too large")

        var sample = 1                                   // грубое уменьшение при чтении экономит память телефона
        while (bounds.outWidth / (sample * 2) >= MAX_W && bounds.outHeight / (sample * 2) >= MAX_H / 2) sample *= 2
        val src = BitmapFactory.decodeByteArray(data, 0, data.size, BitmapFactory.Options().apply {
            inSampleSize = sample
            inPreferredConfig = Bitmap.Config.RGB_565
        }) ?: throw WebError(415, "Cannot decode image")

        val scale = minOf(MAX_W.toFloat() / src.width, MAX_H.toFloat() / src.height, 1f)
        var w = maxOf(1, (src.width * scale).toInt())
        var h = maxOf(1, (src.height * scale).toInt())
        var quality = 70
        var bytes = ByteArray(0)
        while (true) {
            val out = Bitmap.createBitmap(w, h, Bitmap.Config.RGB_565)
            val c = Canvas(out)
            c.drawColor(Color.WHITE)
            c.drawBitmap(src, null, android.graphics.Rect(0, 0, w, h), Paint(Paint.FILTER_BITMAP_FLAG))
            val bo = ByteArrayOutputStream()
            out.compress(Bitmap.CompressFormat.JPEG, quality, bo)
            out.recycle()
            bytes = bo.toByteArray()
            if (bytes.size <= MAX_BYTES || (quality <= 35 && w <= 64)) break
            if (quality > 40) quality -= 15 else { w = maxOf(64, w * 4 / 5); h = maxOf(1, h * 4 / 5) }
        }
        src.recycle()
        return "{\"w\":$w,\"h\":$h,\"jpg\":\"" + Base64.encodeToString(bytes, Base64.NO_WRAP) + "\"}"
    }
}
