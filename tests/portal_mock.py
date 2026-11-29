#!/usr/bin/env python3
"""Поддельный captive portal для проверки входа в сеть на часах (src/watch/portal.c).

Запуск для ручной проверки в симуляторе (шаги и снимки экрана описаны в docs/captive-portal.md):
    python3 tests/portal_mock.py serve 8099
    WATCH_PORTAL_PROBE=http://127.0.0.1:8099/generate_204 ./bin/main

Автоматическая проверка (cmake --build build --target portal_test):
    python3 tests/portal_mock.py test <путь к watch_portal_test>

Что изображает портал (как типичный «вход по номеру телефона»):
  /generate_204      204, если устройство уже авторизовано, иначе 302 на /login (адрес относительный)
  /login             ставит куку sid, форма: скрытый токен, телефон, флажок «согласен», кнопка
  POST /step1        проверяет куку, токен, телефон и флажок; при ошибке показывает форму снова с текстом ошибки;
                     при успехе 302 на /code
  /code, POST /code  второй шаг: код из SMS (верный 1234); успех - устройство авторизовано, 302 на /welcome
  /probe_js          проверка, где форму рисует только JavaScript (на часах: «форма не найдена»)
  /probe_meta        проверка, которая ведёт на /login через <meta refresh>
  /probe_511         ответ 511 с формой входа прямо в теле
  /reset             сбросить авторизацию (для повторных запусков)
"""
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

STATE = {"authorized": False, "token": "T-4f9c2a", "sid": "sid-77aa", "posts": []}


def page(body, title="Wi-Fi Cafe"):
    return ("<!DOCTYPE html><html><head><meta charset='utf-8'><title>%s</title>"
            "<style>.x{display:none}</style><script>var junk = '<form>fake</form>';</script></head>"
            "<body>%s</body></html>" % (title, body)).encode("utf-8")


LOGIN_FORM = """
<h1>Добро пожаловать в Wi-Fi&nbsp;Cafe</h1>
%(msg)s
<form method="post" action="step1">
  <input type="hidden" name="token" value="%(token)s">
  <input type="text" name="trap" value="" style="display:none">
  <label for="ph">Номер телефона</label>
  <input id="ph" type="tel" name="phone" placeholder="+7...">
  <label><input type="checkbox" name="agree" value="yes"> Согласен с условиями &laquo;Кафе&raquo;</label>
  <select name="lang"><option value="ru" selected>Русский</option><option value="en">English</option></select>
  <button type="submit" name="go" value="1">Получить код</button>
</form>
<form action="/other" method="get"><input type="text" name="q"><input type="submit" value="Поиск"></form>
"""

CODE_FORM = """
<p>Мы отправили код в SMS.</p>
%(msg)s
<form method="post" action="/code">
  <input type="hidden" name="token2" value="C-991">
  <input type="text" name="code" placeholder="Код из SMS" autocomplete="one-time-code">
  <button type="submit">Войти</button>
</form>
"""


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _send(self, status, body=b"", headers=()):
        self.send_response(status)
        for k, v in headers:
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _cookie_ok(self):
        return ("sid=" + STATE["sid"]) in (self.headers.get("Cookie") or "")

    def do_GET(self):
        u = urlparse(self.path)
        if u.path == "/generate_204":
            if STATE["authorized"]:
                return self._send(204)
            return self._send(302, headers=[("Location", "/login?orig=generate_204&mac=aa-bb")])
        if u.path == "/reset":
            STATE["authorized"] = False
            STATE["posts"].clear()
            return self._send(200, b"ok")
        if u.path == "/login":
            body = page(LOGIN_FORM % {"msg": "", "token": STATE["token"]})
            return self._send(200, body, [("Content-Type", "text/html; charset=utf-8"),
                                          ("Set-Cookie", "sid=%s; Path=/; HttpOnly" % STATE["sid"]),
                                          ("Set-Cookie", "lang=ru; Path=/; Max-Age=3600")])
        if u.path == "/code":
            if not self._cookie_ok():
                return self._send(403, b"no cookie")
            return self._send(200, page(CODE_FORM % {"msg": ""}), [("Content-Type", "text/html; charset=utf-8")])
        if u.path == "/welcome":
            return self._send(200, page("<h1>Вы в сети</h1>"), [("Content-Type", "text/html; charset=utf-8")])
        if u.path == "/probe_js":
            return self._send(302, headers=[("Location", "/jsonly")])
        if u.path == "/jsonly":
            return self._send(200, page("<div id='app'></div><script>render('app')</script>", "Loading"),
                              [("Content-Type", "text/html; charset=utf-8")])
        if u.path == "/probe_meta":
            return self._send(200, page("", "..").replace(b"</head>", b"<meta http-equiv='refresh' content='0; url=/login'></head>"),
                              [("Content-Type", "text/html")])
        if u.path == "/probe_511":      # RFC 6585: «требуется аутентификация в сети», форма приходит вместе с кодом 511
            return self._send(511, page(LOGIN_FORM % {"msg": "", "token": STATE["token"]}), [("Content-Type", "text/html; charset=utf-8")])
        if u.path == "/big":
            return self._send(200, page("<p>" + "x" * 300000 + "</p>"), [("Content-Type", "text/html")])
        return self._send(404, b"not found")

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        data = parse_qs(self.rfile.read(n).decode("utf-8"), keep_blank_values=True)
        one = lambda k: (data.get(k) or [""])[0]
        u = urlparse(self.path)
        STATE["posts"].append((u.path, {k: v[0] for k, v in data.items()}, self.headers.get("Referer"), self.headers.get("Origin")))
        if u.path == "/step1":
            err = None
            if not self._cookie_ok():
                err = "Сессия истекла"
            elif one("token") != STATE["token"]:
                err = "Неверный токен"
            elif one("trap") != "":
                err = "Бот"
            elif len(one("phone")) < 10:
                err = "Неверный номер телефона"
            elif one("agree") != "yes":
                err = "Нужно согласие с условиями"
            elif one("go") != "1" or one("lang") != "ru":
                err = "Не хватает полей"
            if err:
                msg = "<p class='err'>%s</p>" % err
                return self._send(200, page(LOGIN_FORM % {"msg": msg, "token": STATE["token"]}),
                                  [("Content-Type", "text/html; charset=utf-8")])
            return self._send(302, headers=[("Location", "/code")])
        if u.path == "/code":
            if not self._cookie_ok() or one("token2") != "C-991":
                return self._send(403, b"bad")
            if one("code") != "1234":
                return self._send(200, page(CODE_FORM % {"msg": "<p>Неверный код</p>"}),
                                  [("Content-Type", "text/html; charset=utf-8")])
            STATE["authorized"] = True
            return self._send(302, headers=[("Location", "/welcome")])
        return self._send(404, b"not found")


def serve(port):
    srv = ThreadingHTTPServer(("127.0.0.1", port), H)
    return srv


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "serve":
        port = int(sys.argv[2]) if len(sys.argv) > 2 else 8099
        srv = serve(port)
        print("portal mock on http://127.0.0.1:%d" % port, flush=True)
        srv.serve_forever()
    elif len(sys.argv) >= 3 and sys.argv[1] == "test":
        srv = serve(0)
        port = srv.server_address[1]
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        rc = subprocess.call([sys.argv[2], "http://127.0.0.1:%d" % port])
        if rc == 0:
            # сервер видел ровно то, что должен был: токен, скрытое поле выпадающего списка, Referer и Origin
            posts = [p for p in STATE["posts"] if p[0] == "/step1"]
            ok = len(posts) >= 3 and posts[-1][1].get("token") == STATE["token"] and posts[-1][1].get("lang") == "ru" \
                and posts[-1][1].get("agree") == "yes" and "agree" not in posts[1][1] \
                and posts[0][2] and "/login" in posts[0][2] and posts[-1][2].endswith("/step1") \
                and all((p[3] or "").startswith("http://127.0.0.1") for p in posts)
            if not ok:
                print("mock: сервер получил не то, что ожидалось:", posts)
                rc = 1
        srv.shutdown()
        sys.exit(rc)
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == "__main__":
    main()
