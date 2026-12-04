package com.watchos.ai

import com.google.android.gms.tasks.Tasks
import com.google.mlkit.common.model.DownloadConditions
import com.google.mlkit.nl.languageid.LanguageIdentification
import com.google.mlkit.nl.translate.TranslateLanguage
import com.google.mlkit.nl.translate.Translation
import com.google.mlkit.nl.translate.TranslatorOptions
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException

class TranslateError(val code: Int, msg: String) : Exception(msg)

/**
 * Перевод без ИИ-провайдера: офлайн-модели Google ML Kit (около 30 МБ на язык). Модель языка скачивается один раз при первом
 * переводе (нужен интернет, у Watch AI он идёт через VPN), дальше перевод работает без сети. Исходный язык определяется сам.
 */
object Translate {
    private const val WAIT_S = 45L   // часы ждут ответ до ~60 с

    private val names = mapOf(
        "английский" to TranslateLanguage.ENGLISH, "русский" to TranslateLanguage.RUSSIAN,
        "немецкий" to TranslateLanguage.GERMAN, "французский" to TranslateLanguage.FRENCH,
        "испанский" to TranslateLanguage.SPANISH, "итальянский" to TranslateLanguage.ITALIAN,
        "китайский" to TranslateLanguage.CHINESE, "японский" to TranslateLanguage.JAPANESE,
        "корейский" to TranslateLanguage.KOREAN, "турецкий" to TranslateLanguage.TURKISH,
        "арабский" to TranslateLanguage.ARABIC, "португальский" to TranslateLanguage.PORTUGUESE,
    )

    /** Название по-русски ("английский") или код ("en") -> код языка ML Kit; null, если язык не поддерживается. */
    fun code(to: String): String? {
        val t = to.trim().lowercase()
        return names[t] ?: TranslateLanguage.fromLanguageTag(t)
    }

    private fun <T> await(task: com.google.android.gms.tasks.Task<T>): T = try {
        Tasks.await(task, WAIT_S, TimeUnit.SECONDS)
    } catch (_: TimeoutException) {
        throw TranslateError(504, "Модель скачивается, повтори позже")
    } catch (e: ExecutionException) {
        throw TranslateError(502, "Перевод не удался: ${e.cause?.message ?: e.message}")
    }

    private fun sourceOf(text: String): String {
        val tag = try { await(LanguageIdentification.getClient().identifyLanguage(text)) } catch (_: TranslateError) { "und" }
        TranslateLanguage.fromLanguageTag(tag)?.let { return it }
        // короткий текст язык не определяется: кириллица - русский, иначе английский
        return if (text.any { it in '\u0400'..'\u04FF' }) TranslateLanguage.RUSSIAN else TranslateLanguage.ENGLISH
    }

    /** Блокирующий вызов: только из рабочего потока. */
    fun run(text: String, to: String): String {
        val target = code(to) ?: throw TranslateError(400, "Язык не поддерживается: $to")
        val source = sourceOf(text)
        if (source == target) return text
        val tr = Translation.getClient(TranslatorOptions.Builder().setSourceLanguage(source).setTargetLanguage(target).build())
        try {
            await(tr.downloadModelIfNeeded(DownloadConditions.Builder().build()))   // без требования Wi-Fi: у телефона может быть только мобильная сеть
            return await(tr.translate(text))
        } finally {
            tr.close()
        }
    }
}
