import com.watchos.ai.WebText

private var fails = 0
private fun check(name: String, ok: Boolean) { println((if (ok) "ok   " else "FAIL ") + name); if (!ok) fails++ }

fun main() {
    val html = """<html><head><title>Тест &amp; страница</title><style>p{}</style><script>var x=1;</script></head>
<body><nav><a href="/menu">Меню</a></nav><h1>Заголовок</h1><p>Привет, <a href="/a?x=1&amp;y=2#frag">ссылка</a> и <a href="https://e.com/b">вторая</a> и снова <a href="/a?x=1&y=2">ссылка</a>.</p>
<ul><li>один</li><li>два</li></ul><!-- коммент --><p>日本語 emoji 😀 café №5 – тире</p><a href="javascript:void(0)">js</a><a href="#top">top</a>
<p><a href="/img"><img src="x.png"></a></p><footer>подвал</footer></body></html>"""
    val p = WebText.simplify(html, "https://site.org/dir/page")
    println(p.text); println(p.links.map { it.url })
    check("title", p.title == "Тест & страница")
    check("script/nav/footer dropped", !p.text.contains("var x") && !p.text.contains("Меню") && !p.text.contains("подвал"))
    check("links dedup+resolve", p.links.size == 2 && p.links[0].url == "https://site.org/a?x=1&y=2" && p.links[1].url == "https://e.com/b")
    check("markers", p.text.contains("ссылка [1]") && p.text.contains("вторая [2]") && p.text.count { it == '[' } == 3)
    check("list", p.text.contains("- один") && p.text.contains("- два"))
    check("font-safe", !p.text.contains("日") && !p.text.contains("😀") && p.text.contains("cafe") && p.text.contains("№5") && p.text.contains("- тире"))
    check("js/anchor links ignored", !p.text.contains("js [") && !p.text.contains("top ["))

    // нарезка
    val long = (1..400).joinToString("\n") { "Строка номер $it с текстом [1] и ещё словами для объёма" }
    val ch = WebText.chunks(long)
    check("chunks fit", ch.isNotEmpty() && ch.all { it.toByteArray().size <= WebText.CHUNK_BYTES })
    check("chunks keep text", ch.joinToString("\n").contains("Строка номер 400"))
    val huge = "слово ".repeat(1000)
    check("long line split", WebText.chunks(huge).all { it.toByteArray().size <= WebText.CHUNK_BYTES } && WebText.chunks(huge).size >= 4)
    val many = (1..20).joinToString(" ") { "x [$it]" }
    val links = (1..20).map { WebText.Link("l$it", "https://a/$it") }
    val (t, used) = WebText.forChunk(many, links)
    check("links per chunk capped", used.size == 12 && !t.contains("[13]") && t.contains("[12]"))
    val js = WebText.pageJson("T\"q", ch, p.links, 1)
    check("pageJson shape", js.startsWith("{\"title\":\"T\\\"q\",\"n\":") && js.contains("\"p\":1"))

    // поиск
    val ddg = """<div class="result"><h2 class="result__title"><a rel="nofollow" class="result__a" href="//duckduckgo.com/l/?uddg=https%3A%2F%2Fru.wikipedia.org%2Fwiki%2FKotlin&amp;rut=abc">Kotlin &mdash; Википедия</a></h2>
<a class="result__snippet" href="//duckduckgo.com/l/?uddg=x">Kotlin — <b>язык</b> программирования.</a></div>
<div class="result result--ad"><a class="result__a" href="https://duckduckgo.com/y.js?ad_provider=x&u=1">Реклама</a></div>
<div class="result"><a class="result__a" href="https://kotlinlang.org/">Kotlin Programming Language</a><a class="result__snippet" href="https://kotlinlang.org/">Official site</a></div>"""
    val rs = WebText.parseSearch(ddg)
    println(WebText.searchJson(rs))
    check("search 2 results, ad dropped", rs.size == 2)
    check("search unwrap", rs[0].url == "https://ru.wikipedia.org/wiki/Kotlin" && rs[1].url == "https://kotlinlang.org/")
    check("search text", rs[0].title == "Kotlin - Википедия" && rs[0].snippet.startsWith("Kotlin - язык") && rs[1].snippet == "Official site")
    check("captcha detect", WebText.isBlockedSearch("<div class=\"anomaly-modal__title\">") && !WebText.isBlockedSearch(ddg))
    check("entities", WebText.decodeEntities("a&#1040;&#x41;&lt;&unknown;") == "aАA<&unknown;")
    check("cutBytes", WebText.cutBytes("привет", 5) == "пр" && WebText.cutBytes("abc", 10) == "abc")
    if (fails > 0) { println("RESULT: FAIL ($fails)"); System.exit(1) }
    println("RESULT: PASS")
}
