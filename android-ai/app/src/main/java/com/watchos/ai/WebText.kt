package com.watchos.ai

import java.net.URI
import java.net.URLDecoder
import java.text.Normalizer

/**
 * Упрощение веб-страниц для часов (docs/browser.md). Без Android-классов, чтобы проверяться на обычной JVM (android-ai/jvmtest).
 * Страница превращается в чистый текст с пометками ссылок [1], [2]... и нарезается на куски по ~1,5 КБ:
 * часы держат в памяти только один кусок и до 12 его ссылок.
 */
object WebText {
    const val CHUNK_BYTES = 1500       // текст одной «страницы» на часах
    const val LINKS_PER_CHUNK = 12
    const val MAX_LINKS = 200
    const val MAX_URL_BYTES = 250      // на часах url до 255 байт с нулём
    const val MAX_IMAGES = 60
    const val IMGS_PER_CHUNK = 6
    const val MAX_CHUNKS = 40          // страница длиннее ~60 КБ текста обрезается

    class Link(val text: String, val url: String)
    class Img(val alt: String, val url: String)
    class Page(val title: String, val text: String, val links: List<Link>, val images: List<Img> = emptyList())
    class ChunkData(val text: String, val links: List<Pair<Int, Link>>, val imgs: List<Pair<Int, Img>>)
    class Result(val title: String, val snippet: String, val url: String)

    // ---------- Символы, которые есть в шрифте часов ----------

    private val CYR_EXTRA = mapOf('і' to 'i', 'ї' to 'i', 'є' to 'e', 'ґ' to 'g', 'І' to 'I', 'Ї' to 'I', 'Є' to 'E', 'Ґ' to 'G', 'ў' to 'y', 'Ў' to 'Y')

    /** Оставляет только то, что рисует шрифт часов (ASCII, кириллица, несколько знаков); остальное заменяет похожим или выбрасывает. */
    fun watchSafe(s: String): String {
        val sb = StringBuilder(s.length)
        var i = 0
        while (i < s.length) {
            val cp = s.codePointAt(i)
            i += Character.charCount(cp)
            when {
                cp == 0x0A -> sb.append('\n')
                cp == 0x09 || cp == 0xA0 || cp == 0x2009 || cp == 0x200A || cp == 0x202F || cp == 0x2002 || cp == 0x2003 -> sb.append(' ')
                cp in 0x20..0x7E -> sb.append(cp.toChar())
                cp == 0x401 || cp == 0x451 || cp in 0x410..0x44F || cp == 0x2116 -> sb.append(cp.toChar())
                cp.toChar() in CYR_EXTRA -> sb.append(CYR_EXTRA[cp.toChar()])
                cp == 0x2018 || cp == 0x2019 || cp == 0x201A || cp == 0x2032 -> sb.append('\'')
                cp == 0x201C || cp == 0x201D || cp == 0x201E || cp == 0xAB || cp == 0xBB -> sb.append('"')
                cp == 0x2013 || cp == 0x2014 || cp == 0x2212 -> sb.append('-')
                cp == 0x2026 -> sb.append("...")
                cp == 0x2022 || cp == 0xB7 -> sb.append('-')
                cp == 0xA9 -> sb.append("(c)")
                cp == 0xB0 -> sb.append('\u00B0')
                cp in 0xC0..0x17F -> {   // латиница с диакритикой -> без неё (é -> e)
                    val base = Normalizer.normalize(String(Character.toChars(cp)), Normalizer.Form.NFD)
                        .filter { it.code in 0x20..0x7E }
                    sb.append(base)
                }
                // всё прочее (иероглифы, эмодзи, управляющие, нулевой ширины) отбрасываем
            }
        }
        return sb.toString()
    }

    // ---------- HTML -> текст ----------

    private val opts = setOf(RegexOption.IGNORE_CASE, RegexOption.DOT_MATCHES_ALL)
    private val reComment = Regex("<!--.*?-->", opts)
    private val reTitle = Regex("<title[^>]*>(.*?)</title>", opts)
    private val reDropBlocks = Regex("<(script|style|noscript|svg|head|nav|footer|aside|iframe|form|select|template|button|canvas|object|embed)\\b[^>]*>.*?</\\1\\s*>", opts)
    private val reAnchor = Regex("<a\\s([^>]*?)>(.*?)</a\\s*>", opts)
    private val reHref = Regex("href\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))", RegexOption.IGNORE_CASE)
    private val reLi = Regex("<li\\b[^>]*>", RegexOption.IGNORE_CASE)
    private val reBlock = Regex("</?(p|div|br|tr|section|article|main|header|ul|ol|table|blockquote|pre|h[1-6]|dl|dt|dd|figure|figcaption|hr|center)\\b[^>]*>", RegexOption.IGNORE_CASE)
    private val reTag = Regex("<[^>]*>")
    private val reSpaces = Regex("[ \\t\\u000B\\u000C\\r]+")
    private val reMarker = Regex("\\[(\\d+)]")
    private val reImgMarker = Regex("\\[ф(\\d+)]")
    private val reImg = Regex("<img\\b([^>]*)>", RegexOption.IGNORE_CASE)
    private val SRC_ATTRS = listOf("data-src", "data-original", "data-lazy-src", "src")

    private fun attr(attrs: String, name: String): String? =
        Regex("(?<![\\w-])" + name + "\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))", RegexOption.IGNORE_CASE).find(attrs)
            ?.let { m -> m.groupValues[1].ifEmpty { m.groupValues[2].ifEmpty { m.groupValues[3] } } }

    fun simplify(htmlIn: String, baseUrl: String): Page {
        var html = reComment.replace(htmlIn, " ")
        val title = reTitle.find(html)?.groupValues?.get(1)?.let { clean(decodeEntities(reTag.replace(it, " "))) } ?: ""
        html = reDropBlocks.replace(html, " ")

        // Картинки: маркер [фN] в тексте, сами картинки часы грузят по нажатию (/img). Мелочь (значки, пиксели) и svg пропускаются.
        val images = ArrayList<Img>()
        val imgByUrl = HashMap<String, Int>()
        html = reImg.replace(html) { m ->
            val a = m.groupValues[1]
            val src = SRC_ATTRS.firstNotNullOfOrNull { n -> attr(a, n)?.takeIf { it.isNotBlank() && !it.trim().startsWith("data:") } }
            val w = attr(a, "width")?.toIntOrNull()
            val h = attr(a, "height")?.toIntOrNull()
            val abs = src?.let { resolve(baseUrl, decodeEntities(it)) }
            val skip = abs == null || abs.substringBefore('?').lowercase().endsWith(".svg") || (w != null && w < 50) || (h != null && h < 50) ||
                abs.toByteArray(Charsets.UTF_8).size > MAX_URL_BYTES
            if (skip) " " else {
                val key = abs!!
                val n: Int? = imgByUrl[key] ?: if (images.size < MAX_IMAGES) {
                    val alt = watchSafe(clean(decodeEntities(reTag.replace(attr(a, "alt") ?: "", " "))))
                    images.add(Img(cutBytes(alt, 70), key))
                    imgByUrl[key] = images.size
                    images.size
                } else null
                if (n == null) " " else " [ф$n] "
            }
        }

        // Ссылки: текст + маркер [n]; повтор того же адреса получает тот же номер.
        val links = ArrayList<Link>()
        val byUrl = HashMap<String, Int>()
        html = reAnchor.replace(html) { m ->
            val attrs = m.groupValues[1]
            val inner = clean(decodeEntities(reTag.replace(m.groupValues[2], " ")))
            val h = reHref.find(attrs)
            val raw = h?.let { it.groupValues[1].ifEmpty { it.groupValues[2].ifEmpty { it.groupValues[3] } } }
            val abs = raw?.let { resolve(baseUrl, decodeEntities(it)) }
            if (inner.isEmpty() || abs == null || abs.toByteArray(Charsets.UTF_8).size > MAX_URL_BYTES) " $inner "
            else {
                val n: Int? = byUrl[abs] ?: if (links.size < MAX_LINKS) {
                    links.add(Link(cutBytes(inner, 60), abs))
                    byUrl[abs] = links.size
                    links.size
                } else null
                if (n == null) inner else "$inner [$n]"
            }
        }

        html = reLi.replace(html, "\n- ")
        html = reBlock.replace(html, "\n")
        html = reTag.replace(html, " ")
        val text = tidy(watchSafe(decodeEntities(html)))
        return Page(watchSafe(title).trim(), text, links, images)
    }

    /** Схлопывает пробелы и пустые строки, выбрасывает строки без букв и цифр (остатки вёрстки). */
    private fun tidy(s: String): String {
        val out = ArrayList<String>()
        var blank = false
        for (raw in s.split('\n')) {
            val line = reSpaces.replace(raw, " ").trim()
            if (line.isEmpty() || line == "-") { blank = out.isNotEmpty(); continue }
            if (line.none { it.isLetterOrDigit() }) continue
            if (blank) out.add("")
            blank = false
            out.add(line)
        }
        return out.joinToString("\n")
    }

    private fun clean(s: String) = reSpaces.replace(s.replace('\n', ' '), " ").trim()

    private val named = mapOf("amp" to "&", "lt" to "<", "gt" to ">", "quot" to "\"", "apos" to "'", "nbsp" to " ", "laquo" to "\u00AB", "raquo" to "\u00BB",
        "ndash" to "\u2013", "mdash" to "\u2014", "hellip" to "\u2026", "rsquo" to "\u2019", "lsquo" to "\u2018", "rdquo" to "\u201D", "ldquo" to "\u201C",
        "copy" to "\u00A9", "deg" to "\u00B0", "middot" to "\u00B7", "bull" to "\u2022", "minus" to "\u2212", "times" to "\u00D7", "euro" to "EUR", "shy" to "")
    private val reEntity = Regex("&(#[0-9]+|#[xX][0-9a-fA-F]+|[a-zA-Z]+);")

    fun decodeEntities(s: String): String {
        if (!s.contains('&')) return s
        return reEntity.replace(s) { m ->
            val e = m.groupValues[1]
            when {
                e.startsWith("#x") || e.startsWith("#X") -> e.substring(2).toIntOrNull(16)?.let { cpStr(it) } ?: m.value
                e.startsWith("#") -> e.substring(1).toIntOrNull()?.let { cpStr(it) } ?: m.value
                else -> named[e] ?: named[e.lowercase()] ?: m.value
            }
        }
    }

    private fun cpStr(cp: Int) = if (cp in 1..0x10FFFF) String(Character.toChars(cp)) else ""

    // ---------- Адреса ----------

    /** Абсолютный http(s)-адрес или null (якоря, javascript:, mailto: и прочее не нужны). */
    fun resolve(base: String, href: String): String? {
        val h = href.trim()
        if (h.isEmpty() || h.startsWith("#")) return null
        val low = h.lowercase()
        if (low.startsWith("javascript:") || low.startsWith("mailto:") || low.startsWith("tel:") || low.startsWith("data:")) return null
        return try {
            val u = URI(base).resolve(URI(h.replace(" ", "%20")))
            val sc = u.scheme?.lowercase()
            if ((sc != "http" && sc != "https") || u.host.isNullOrEmpty()) null
            else URI(u.scheme, u.userInfo, u.host, u.port, u.path, u.query, null).toString()   // без #якоря
        } catch (_: Exception) { null }
    }

    // ---------- Нарезка на «страницы» часов ----------

    /** Режет текст по границам строк/слов так, чтобы кусок влез в CHUNK_BYTES байт UTF-8 (пометка [n] не разрезается). */
    fun chunks(text: String, maxBytes: Int = CHUNK_BYTES): List<String> {
        val out = ArrayList<String>()
        val cur = StringBuilder()
        var curBytes = 0
        fun flush() { val t = cur.toString().trim('\n', ' '); if (t.isNotEmpty()) out.add(t); cur.setLength(0); curBytes = 0 }
        for (line in text.split('\n')) {
            var rest = line
            while (true) {
                val need = rest.toByteArray(Charsets.UTF_8).size + 1
                if (curBytes + need <= maxBytes) { cur.append(rest).append('\n'); curBytes += need; break }
                if (curBytes > 0 && need <= maxBytes) { flush(); continue }
                // строка длиннее куска: режем по пробелу
                val head = cutBytes(rest, maxBytes - curBytes - 1)
                val sp = head.lastIndexOf(' ')
                val piece = if (sp > head.length / 2) head.substring(0, sp) else head
                if (piece.isEmpty()) { flush(); continue }
                cur.append(piece).append('\n'); flush()
                rest = rest.substring(piece.length).trimStart()
                if (rest.isEmpty()) break
            }
            if (out.size >= MAX_CHUNKS) break
        }
        flush()
        return out.take(MAX_CHUNKS)
    }

    /** Кусок + только его ссылки и картинки (не больше LINKS_PER_CHUNK и IMGS_PER_CHUNK; лишние маркеры убираются). */
    fun forChunk(chunk: String, links: List<Link>, images: List<Img> = emptyList()): ChunkData {
        val used = LinkedHashMap<Int, Link>()
        val usedImg = LinkedHashMap<Int, Img>()
        var text = reMarker.replace(chunk) { m ->
            val n = m.groupValues[1].toInt()
            val l = links.getOrNull(n - 1)
            when {
                l == null -> ""
                used.containsKey(n) -> m.value
                used.size < LINKS_PER_CHUNK -> { used[n] = l; m.value }
                else -> ""
            }
        }
        text = reImgMarker.replace(text) { m ->
            val n = m.groupValues[1].toInt()
            val im = images.getOrNull(n - 1)
            when {
                im == null -> ""
                usedImg.containsKey(n) -> m.value
                usedImg.size < IMGS_PER_CHUNK -> { usedImg[n] = im; m.value }
                else -> ""
            }
        }
        text = text.replace(Regex(" {2,}"), " ").replace(" \n", "\n")
        return ChunkData(text, used.map { it.key to it.value }, usedImg.map { it.key to it.value })
    }

    // ---------- Результаты поиска (DuckDuckGo HTML) ----------

    private val reResultA = Regex("<a\\s([^>]*class=\"[^\"]*result__a[^\"]*\"[^>]*)>(.*?)</a\\s*>", opts)
    private val reSnippet = Regex("class=\"[^\"]*result__snippet[^\"]*\"[^>]*>(.*?)</(?:a|td|div)\\s*>", opts)

    fun isBlockedSearch(html: String) = html.contains("anomaly-modal", true) || html.contains("challenge-form", true) || html.contains("g-recaptcha", true)

    fun parseSearch(html: String, max: Int = 8): List<Result> {
        val ms = reResultA.findAll(html).toList()
        val out = ArrayList<Result>()
        for ((i, m) in ms.withIndex()) {
            val href = reHref.find(m.groupValues[1])?.let { it.groupValues[1].ifEmpty { it.groupValues[2] } } ?: continue
            val url = unwrapDdg(decodeEntities(href)) ?: continue
            val title = watchSafe(clean(decodeEntities(reTag.replace(m.groupValues[2], " "))))
            if (title.isEmpty()) continue
            val end = if (i + 1 < ms.size) ms[i + 1].range.first else html.length
            val sn = reSnippet.find(html.substring(m.range.last, end))?.groupValues?.get(1)
                ?.let { watchSafe(clean(decodeEntities(reTag.replace(it, " ")))) } ?: ""
            out.add(Result(cutBytes(title, 90), cutBytes(sn, 150), url))
            if (out.size >= max) break
        }
        return out
    }

    /** У DuckDuckGo ссылка идёт через //duckduckgo.com/l/?uddg=<адрес>; реклама (y.js) отбрасывается. */
    fun unwrapDdg(href: String): String? {
        var h = href
        if (h.startsWith("//")) h = "https:$h"
        if (h.contains("duckduckgo.com/y.js") || h.contains("ad_provider") || h.contains("ad_domain")) return null
        val k = h.indexOf("uddg=")
        if (k >= 0) {
            val v = h.substring(k + 5).substringBefore('&')
            h = try { URLDecoder.decode(v, "UTF-8") } catch (_: Exception) { return null }
        }
        val abs = resolve("https://duckduckgo.com/", h) ?: return null
        return if (abs.toByteArray(Charsets.UTF_8).size > MAX_URL_BYTES) null else abs
    }

    // ---------- JSON для часов (руками: без org.json, чтобы работало и на JVM) ----------

    fun jstr(s: String): String {
        val sb = StringBuilder("\"")
        for (c in s) when {
            c == '"' -> sb.append("\\\"")
            c == '\\' -> sb.append("\\\\")
            c == '\n' -> sb.append("\\n")
            c.code < 0x20 -> sb.append(' ')
            else -> sb.append(c)
        }
        return sb.append('"').toString()
    }

    fun searchJson(rs: List<Result>) =
        "{\"results\":[" + rs.joinToString(",") { "{\"t\":${jstr(it.title)},\"s\":${jstr(it.snippet)},\"u\":${jstr(it.url)}}" } + "]}"

    fun pageJson(title: String, chunks: List<String>, links: List<Link>, p: Int, images: List<Img> = emptyList()): String {
        val total = chunks.size
        val idx = p.coerceIn(0, maxOf(0, total - 1))
        val c = forChunk(chunks.getOrElse(idx) { "" }, links, images)
        return "{\"title\":${jstr(cutBytes(title, 90))},\"n\":$total,\"p\":$idx,\"text\":${jstr(c.text)},\"links\":[" +
            c.links.joinToString(",") { (n, l) -> "{\"i\":$n,\"t\":${jstr(l.text)},\"u\":${jstr(l.url)}}" } + "],\"imgs\":[" +
            c.imgs.joinToString(",") { (n, im) -> "{\"i\":$n,\"a\":${jstr(im.alt)},\"u\":${jstr(im.url)}}" } + "]}"
    }

    /** Обрезает строку до maxBytes в UTF-8, не разрезая символ. */
    fun cutBytes(s: String, maxBytes: Int): String {
        if (maxBytes <= 0) return ""
        if (s.toByteArray(Charsets.UTF_8).size <= maxBytes) return s
        var bytes = 0
        var i = 0
        while (i < s.length) {
            val cp = s.codePointAt(i)
            val n = String(Character.toChars(cp)).toByteArray(Charsets.UTF_8).size
            if (bytes + n > maxBytes) break
            bytes += n
            i += Character.charCount(cp)
        }
        return s.substring(0, i)
    }
}
