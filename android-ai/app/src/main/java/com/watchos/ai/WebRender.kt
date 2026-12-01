package com.watchos.ai

import android.annotation.SuppressLint
import android.content.Context
import android.os.Handler
import android.os.Looper
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import org.json.JSONTokener
import java.io.ByteArrayInputStream
import java.net.InetAddress
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

/**
 * Страницы, которые без JavaScript пусты (приложения на React и т. п.): открываем их в скрытом WebView, ждём, пока скрипты
 * соберут страницу, и берём готовый HTML. Дальше он идёт в тот же упрощатор (WebText). Картинки не грузятся.
 */
object WebRender {
    @Volatile var context: Context? = null          // ставит AiService
    private const val LOAD_TIMEOUT_MS = 18_000L
    private const val SETTLE_MS = 2_500L             // после onPageFinished скрипты ещё достраивают страницу
    private const val UA = "Mozilla/5.0 (Linux; Android 13; Mobile) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Mobile Safari/537.36"

    private val lock = Any()                         // один WebView за раз: он тяжёлый

    private fun isLocal(host: String?): Boolean {
        if (host.isNullOrEmpty()) return true
        return try {
            InetAddress.getAllByName(host).any { it.isLoopbackAddress || it.isSiteLocalAddress || it.isLinkLocalAddress || it.isAnyLocalAddress }
        } catch (_: Exception) { false }             // не нашлось - пусть WebView сам покажет ошибку
    }

    /** HTML страницы после выполнения скриптов или null (нет контекста, ошибка, таймаут). */
    @SuppressLint("SetJavaScriptEnabled")
    fun render(url: String): String? {
        val ctx = context ?: return null
        synchronized(lock) {
            val main = Handler(Looper.getMainLooper())
            val done = CountDownLatch(1)
            val html = AtomicReference<String?>(null)
            var web: WebView? = null
            main.post {
                try {
                    val w = WebView(ctx)
                    web = w
                    w.settings.apply {
                        javaScriptEnabled = true
                        domStorageEnabled = true
                        blockNetworkImage = true
                        loadsImagesAutomatically = false
                        allowFileAccess = false
                        allowContentAccess = false
                        userAgentString = UA
                    }
                    w.webViewClient = object : WebViewClient() {
                        override fun onPageFinished(v: WebView, u: String) {
                            main.postDelayed({
                                v.evaluateJavascript("document.documentElement.outerHTML") { r ->
                                    // ответ - JSON-строка в кавычках со своими экранированиями
                                    html.set(try { JSONTokener(r).nextValue() as? String } catch (_: Exception) { null })
                                    done.countDown()
                                }
                            }, SETTLE_MS)
                        }
                        override fun onReceivedError(v: WebView, req: WebResourceRequest, err: android.webkit.WebResourceError) {
                            if (req.isForMainFrame) done.countDown()
                        }
                        // Редиректы и подзапросы страницы тоже не должны вести в локальную сеть.
                        override fun shouldInterceptRequest(v: WebView, req: WebResourceRequest): WebResourceResponse? =
                            if (isLocal(req.url.host)) WebResourceResponse("text/plain", "utf-8", ByteArrayInputStream(ByteArray(0))) else null
                    }
                    w.loadUrl(url)
                } catch (_: Exception) { done.countDown() }
            }
            done.await(LOAD_TIMEOUT_MS + SETTLE_MS, TimeUnit.MILLISECONDS)
            main.post { try { web?.stopLoading(); web?.destroy() } catch (_: Exception) {} }
            return html.get()
        }
    }
}
