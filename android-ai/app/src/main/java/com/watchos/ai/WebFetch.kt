package com.watchos.ai

import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.URI
import java.net.URL
import java.net.URLEncoder

class WebError(val code: Int, msg: String) : Exception(msg)

/** Загрузка страниц и поиск для браузера на часах (docs/browser.md). Работает под VPN телефона: часы сами в интернет не ходят. */
object WebFetch {
    private const val MAX_DOWNLOAD = 600_000
    private const val JS_THRESHOLD = 250     // меньше стольких знаков текста - пробуем выполнить скрипты (WebRender)
    private const val UA = "Mozilla/5.0 (Linux; Android 13; Mobile) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Mobile Safari/537.36"

    private class Cached(val url: String, val title: String, val chunks: List<String>, val links: List<WebText.Link>)
    private val cache = object : LinkedHashMap<String, Cached>(4, 0.75f, true) {
        override fun removeEldestEntry(e: MutableMap.MutableEntry<String, Cached>?) = size > 3
    }

    fun search(q: String): String {
        val url = "https://html.duckduckgo.com/html/?kl=ru-ru&q=" + URLEncoder.encode(q, "UTF-8")
        val (html, _) = get(url)
        if (WebText.isBlockedSearch(html)) throw WebError(503, "Search engine asked for a captcha, try later")
        val rs = WebText.parseSearch(html)
        return WebText.searchJson(rs)
    }

    /** Кусок p страницы url. Страница грузится один раз (p = 0 или нет в кеше) и режется; часы просят куски по очереди. */
    fun page(url: String, p: Int): String {
        var c = synchronized(cache) { cache[url] }
        if (c == null || p == 0) {
            val (html, finalUrl) = get(url)
            var pg = WebText.simplify(html, finalUrl)
            // Почти пусто, а скриптов много: страница строится JavaScript'ом. Отдаём её WebView и берём что получилось лучше.
            if (pg.text.length < JS_THRESHOLD && html.contains("<script", true)) {
                val rendered = WebRender.render(finalUrl)
                if (rendered != null) {
                    val r = WebText.simplify(rendered, finalUrl)
                    if (r.text.length > pg.text.length) pg = r
                }
            }
            val text = if (pg.text.isBlank()) "(Empty page)" else pg.text
            c = Cached(url, pg.title.ifEmpty { URI(finalUrl).host ?: url }, WebText.chunks(text), pg.links)
            synchronized(cache) { cache[url] = c }
        }
        return WebText.pageJson(c.title, c.chunks, c.links, p)
    }

    /** Закрытые адреса: телефон не должен ходить в локальную сеть и на себя по просьбе устройства из раздачи. */
    private fun checkHost(u: URL) {
        if (u.protocol != "http" && u.protocol != "https") throw WebError(400, "Only http/https links")
        val addrs = try { InetAddress.getAllByName(u.host) } catch (_: Exception) { throw WebError(502, "Host not found: ${u.host}") }
        for (a in addrs) if (a.isLoopbackAddress || a.isSiteLocalAddress || a.isLinkLocalAddress || a.isAnyLocalAddress)
            throw WebError(403, "Local addresses are blocked")
    }

    /** GET с ручными редиректами (до 5, с проверкой каждого адреса). Возвращает html и конечный адрес. */
    private fun get(start: String): Pair<String, String> {
        var cur = start
        for (hop in 0..5) {
            val u = try { URL(cur) } catch (_: Exception) { throw WebError(400, "Bad link") }
            checkHost(u)
            val c = u.openConnection() as HttpURLConnection
            try {
                c.instanceFollowRedirects = false
                c.connectTimeout = 8000
                c.readTimeout = 12000
                c.setRequestProperty("User-Agent", UA)
                c.setRequestProperty("Accept", "text/html,application/xhtml+xml;q=0.9,*/*;q=0.5")
                c.setRequestProperty("Accept-Language", "ru,en;q=0.8")
                val code = try { c.responseCode } catch (e: Exception) { throw WebError(502, "No connection: ${e.message}") }
                if (code in 301..303 || code == 307 || code == 308) {
                    val loc = c.getHeaderField("Location") ?: throw WebError(502, "Bad redirect")
                    cur = WebText.resolve(cur, loc) ?: throw WebError(502, "Bad redirect")
                    continue
                }
                if (code != 200) throw WebError(502, "Site answered $code")
                val type = (c.contentType ?: "text/html").lowercase()
                if (!type.startsWith("text/") && !type.contains("xml")) throw WebError(415, "Not a web page ($type)")
                val buf = ByteArrayOutputStream()
                c.inputStream.use { i ->
                    val b = ByteArray(8192)
                    while (buf.size() < MAX_DOWNLOAD) { val n = i.read(b); if (n < 0) break; buf.write(b, 0, n) }
                }
                return decode(buf.toByteArray(), type) to cur
            } finally { c.disconnect() }
        }
        throw WebError(502, "Too many redirects")
    }

    private fun decode(b: ByteArray, type: String): String {
        var cs = Regex("charset=([\\w-]+)").find(type)?.groupValues?.get(1)
        if (cs == null) {
            val head = String(b, 0, minOf(b.size, 2048), Charsets.ISO_8859_1)
            cs = Regex("charset\\s*=\\s*[\"']?([\\w-]+)", RegexOption.IGNORE_CASE).find(head)?.groupValues?.get(1)
        }
        val charset = try { java.nio.charset.Charset.forName(cs ?: "UTF-8") } catch (_: Exception) { Charsets.UTF_8 }
        return String(b, charset)
    }
}
