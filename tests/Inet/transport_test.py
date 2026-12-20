"""Run each request in a child. subprocess.run kills and reaps a hung probe."""
import http.server
import ipaddress
import socketserver
import os
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest


CHUNKED = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
BAD_RESPONSES = {
    "short-error": b"HTTP/1.1 400 Bad\r\nContent-Length: 12\r\n\r\nshort",
    "truncated": CHUNKED + b"5\r\nhi",
    "no-zero": CHUNKED + b"2\r\nhi\r\n",
    "overflow": b"HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\nx",
    "duplicate": b"HTTP/1.1 200 OK\r\nContent-Length: 4\r\nContent-Length: 1\r\n\r\nx",
    "invalid-length": b"HTTP/1.1 200 OK\r\nContent-Length: 1x\r\n\r\nx",
    "ambiguous": b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 0\r\n\r\n0\r\n\r\n",
}


# QNetworkReply exposes the decoded body only. These wire-format errors
# are not reported by Qt and can only be checked by the socket-level parser.
BAD_FRAMING = {
    "no-terminator": CHUNKED + b"2\r\nhi\r\n0\r\n",
    "invalid-size": CHUNKED + b"zz\r\nhi\r\n0\r\n\r\n",
    "invalid-crlf": CHUNKED + b"2\r\nhiXX0\r\n\r\n",
    "excessive-header": b"HTTP/1.1 200 OK\r\nX: " + b"x" * 65536 + b"\r\n\r\n",
    "excessive-trailers": CHUNKED + b"0\r\n" + b"X: value\r\n" * 7000 + b"\r\n",
    "bad-status": b"HTTP/1.1 2000 OK\r\nContent-Length: 0\r\n\r\n",
}


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def authenticate(self):
        if self.headers.get_all("Proxy-Authorization") == ["Basic ZHVtbXk6cEBzcw=="]:
            return True
        self.wfile.write(b'HTTP/1.1 407 Auth\r\nProxy-Authenticate: Basic realm="test"\r\n'
                         b'Connection: close\r\nContent-Length: 0\r\n\r\n')
        return False

    def do_CONNECT(self):
        if self.path == "target.invalid:443":
            time.sleep(2)
            return
        if "Authorization" in self.headers or "DUMMY" in str(self.headers):
            self.reply(400, b"")
            return
        if not self.authenticate():
            return
        if self.path == "target.invalid:8443":
            self.wfile.write(b"HTTP/1.1 20")
            time.sleep(0.03)
            self.wfile.write(b"0 OK\r\nX-Long: " + b"a" * 2048 + b"\r\n\r")
            time.sleep(0.03)
            self.wfile.write(b"\n")
            with self.server.tls.wrap_socket(self.connection, server_side=True) as tunnel:
                Handler(tunnel, self.client_address, self.server)
            return
        responses = {
            "target.invalid:8444": b"HTTP/1.1 407 Auth\r\nContent-Length: 6\r\n\r\nSECRET",
            "target.invalid:8445": b"HTTP/1.1 502 Failed\r\nX: HTTP/1.1 200 OK\r\n\r\n",
            "target.invalid:8446": b"HTTP/1.1 200 OK\r\nX: " + b"a" * 65536 + b"\r\n\r\n",
            "target.invalid:8447": b"HTTP/1.1 200 OK\r\n",
        }
        self.wfile.write(responses[self.path])

    def do_POST(self):
        if self.path == "/upload":
            time.sleep(2)
            return
        body = self.rfile.read(int(self.headers["Content-Length"]))
        self.reply(200, body)

    def do_GET(self):
        if isinstance(getattr(self.server, "target", None), tuple) and self.path != "/auth":
            self.reply(400, b"")
            return
        if self.path.startswith("http://target.invalid:8345/"):
            if not self.authenticate():
                return
            if self.path.endswith("/407"):
                self.reply(407, b"SECRET")
                return
        if self.path.endswith("/auth"):
            direct = self.path == "/auth"
            ok = (self.headers.get("Authorization") == "Bearer DUMMY_ORIGIN"
                  and (not direct or "Proxy-Authorization" not in self.headers))
            self.reply(200 if ok else 400, b"ok")
            return
        if self.path == "/silent":
            time.sleep(2)
            return
        if self.path == "/partial":
            self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Length: ")
            time.sleep(2)
            return
        if self.path == "/drip":
            try:
                self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\n")
                for _ in range(50):
                    self.wfile.write(b"x")
                    time.sleep(0.03)
            except OSError:
                pass
            return
        if self.path == "/chunk":
            self.wfile.write(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhe")
            time.sleep(0.05)
            self.wfile.write(b"llo\r\n0\r\n\r\n")
            return
        if self.path.startswith("/size/"):
            _, _, framing, size = self.path.split("/")
            size = int(size)
            data = b"x" * size
            try:
                self.send_response(200)
                if framing == "length":
                    self.send_header("Content-Length", str(size))
                if framing == "chunked":
                    self.send_header("Transfer-Encoding", "chunked")
                    data = b"%x\r\n" % size + data + b"\r\n0\r\n\r\n"
                self.end_headers()
                self.wfile.write(data)
            except OSError:
                pass  # The receiver may reject the declared size immediately.
            return
        if self.path.startswith("/framing/"):
            self.wfile.write(BAD_FRAMING[self.path[9:]])
            return
        if self.path.startswith("/bad/"):
            self.wfile.write(BAD_RESPONSES[self.path[5:]])
            return
        if self.path == "/short":
            self.wfile.write(b"HTTP/1.0 200 OK\r\nContent-Length: 10\r\n\r\nshort")
            return
        self.reply(int(self.path[1:]), b"reply")

    def reply(self, status, data):
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class KeepHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    count = 0
    posts = []

    def log_message(self, *args):
        pass

    def do_CONNECT(self):
        self.wfile.write(b"HTTP/1.1 200 OK\r\n\r\n")
        self.close_connection = True
        with self.server.tls.wrap_socket(self.connection, server_side=True) as tunnel:
            KeepHandler(tunnel, self.client_address, self.server)

    def do_POST(self):
        self.rfile.read(int(self.headers["Content-Length"]))
        self.posts.append(self.count)
        self.close_connection = True  # Drop a fully received POST before replying.

    def do_GET(self):
        self.count += 1
        action = self.path.rsplit("/", 1)[-1]
        if action == "stall":
            time.sleep(2)
            self.close_connection = True
            return
        if action == "large":
            self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nxx")
            return
        if action == "short":
            self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nx")
            self.close_connection = True
            return
        if action == "chunk":
            self.wfile.write(CHUNKED + b"1\r\n2\r\n0\r\nTrailer: end\r\n\r\n")
            return
        self.send_response(200)
        if action == "close":
            self.send_header("Connection", "keep-alive, CLOSE")
        elif action == "explicit":
            self.send_header("Connection", "Keep-Alive")
        self.send_header("Content-Length", "1")
        self.end_headers()
        self.wfile.write(str(self.count).encode())
        if action == "stale":
            self.close_connection = True


class SocksHandler(socketserver.StreamRequestHandler):
    def handle(self):
        self.connection.settimeout(3)
        mode = self.server.mode
        read = self.rfile.read

        def reply(stage, data):
            self.server.stage = stage
            if mode == "stall-" + stage:
                time.sleep(2)
                return False
            self.wfile.write(data[:1])
            time.sleep(0.005)
            self.wfile.write(data[1:])
            return True

        if read(1) != b"\x05":
            return
        methods = read(read(1)[0])
        method = 0 if mode in ("anonymous", "downgrade") else 2
        if mode == "reject":
            method = 255
        self.server.methods = methods
        if not reply("method", bytes((5, method))) or method == 255:
            return
        if method == 2:
            if read(1) != b"\x01":
                return
            user = read(read(1)[0])
            password = read(read(1)[0])
            valid = user == b"dummy" and password == b"p@ss" and mode != "denied"
            if not reply("auth", bytes((1, int(not valid)))) or not valid:
                return
        if read(3) != b"\x05\x01\x00":
            return
        kind = read(1)[0]
        if kind == 3:
            host = read(read(1)[0]).decode("ascii")
        elif kind in (1, 4):
            host = str(ipaddress.ip_address(read(4 if kind == 1 else 16)))
        else:
            return
        port = int.from_bytes(read(2), "big")
        self.server.target = (kind, host, port)
        if mode in ("failed", "bad-version", "bad-type", "bad-reserved", "empty-domain", "truncated"):
            self.wfile.write({
                "failed": b"\x05\x05\x00\x01",
                "bad-version": b"\x04\x00\x00\x01",
                "bad-type": b"\x05\x00\x00\x02",
                "bad-reserved": b"\x05\x00\x01\x01",
                "empty-domain": b"\x05\x00\x00\x03\x00",
                "truncated": b"\x05\x00\x00\x04\x01",
            }[mode])
            return
        if not reply("connect", bytes((5, 0, 0, kind))):
            return
        bound = {1: bytes(4), 4: bytes(16), 3: b"\x03abc"}[kind]
        if not reply("address", bound + b"\x00\x50"):
            return
        handler = KeepHandler if mode == "keep" else Handler
        if port == 8443:
            with self.server.tls.wrap_socket(self.connection, server_side=True) as tls:
                handler(tls, self.client_address, self.server)
        else:
            handler(self.connection, self.client_address, self.server)


class SilentHandler(http.server.BaseHTTPRequestHandler):
    def handle(self):
        time.sleep(2)


class TransportTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        root = Path(tmp.name)
        key, cert = root / "key.pem", root / "cert.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                        "-keyout", key, "-out", cert, "-days", "1", "-subj", "/CN=localhost",
                        "-addext", "subjectAltName=IP:127.0.0.1,DNS:localhost,DNS:target.invalid"],
                       check=True, stderr=subprocess.DEVNULL, timeout=15)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, key)
        cls.cert = str(cert)
        cls.tls = tls
        cls.http = cls.start_server()
        cls.silent = cls.start_server(handler=SilentHandler)
        cls.https = cls.start_server(tls)
        cls.keep = cls.start_server(handler=KeepHandler)
        cls.keep_tls = cls.start_server(tls, KeepHandler).replace("127.0.0.1", "localhost")

    @classmethod
    def start_server(cls, tls=None, handler=Handler):
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        if tls:
            server.socket = tls.wrap_socket(server.socket, server_side=True)
        server.tls = cls.tls
        thread = threading.Thread(target=server.serve_forever, args=(0.05,))
        thread.start()
        cls.addClassCleanup(thread.join)
        cls.addClassCleanup(server.server_close)
        cls.addClassCleanup(server.shutdown)
        return ("https" if tls else "http") + f"://127.0.0.1:{server.server_port}"

    def probe(self, backend, scenario, url, trust=False, proxy=None):
        env = {**os.environ, "NO_PROXY": "*", "PROBE_RETRY": self.http + "/200"}
        env.pop("PROBE_CA", None)
        if scenario == "proxy" or proxy:
            proxy = proxy or self.http.replace("127.", "dummy:p%40ss@127.")
            env.update(HTTP_PROXY=proxy, HTTPS_PROXY=proxy, NO_PROXY="", no_proxy="")
        if trust:
            env["PROBE_CA"] = self.cert
        start = time.monotonic()
        result = subprocess.run([executable, backend, scenario, url], capture_output=True,
                                timeout=5, env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        if scenario.endswith(("-cancel", "-timeout")) and scenario != "pre-cancel":
            elapsed = time.monotonic() - start
            self.assertGreater(elapsed, 0.08)
            self.assertLess(elapsed, 2)
        return result.stdout

    @unittest.skipUnless(sys.platform.startswith("linux"), "uses the linker wrapper for getaddrinfo")
    def test_slow_dns(self):
        slow = self.http.replace("127.0.0.1", "slow.invalid")
        for scenario in ("dns-timeout", "dns-cancel", "dns-full"):
            self.probe("web", scenario, slow + "/200")
        fast = self.http.replace("127.0.0.1", "race.invalid")
        self.assertEqual(self.probe("web", "get", fast + "/200"), b"200 reply")

    def test_deadlines_and_cancellation(self):
        for reason in ("timeout", "cancel"):
            if sys.platform.startswith("linux"):
                self.probe("web", "connect-" + reason, self.http + "/200")
            for backend in ("web", "qt"):
                for path in ("silent", "partial", "drip"):
                    with self.subTest(backend=backend, reason=reason, path=path):
                        self.probe(backend, "read-" + reason, self.http + "/" + path)
            for stage, url in (("proxy", self.http), ("handshake", self.silent.replace("http:", "https:")),
                               ("upload", self.http + "/upload"), ("upload", self.https + "/upload"),
                               ("read", self.https + "/drip")):
                with self.subTest(stage=stage, reason=reason, url=url):
                    self.probe("web", stage + "-" + reason, url.replace("127.0.0.1", "localhost"), trust=True)

    def socks(self, mode):
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), SocksHandler)
        server.mode, server.stage, server.target = mode, None, None
        server.tls = self.tls
        thread = threading.Thread(target=server.serve_forever, args=(0.02,))
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        auth = "" if mode == "anonymous" else "dummy:p%40ss@"
        return server, f"socks5://{auth}127.0.0.1:{server.server_port}"

    def test_keep_alive(self):
        for url in (self.keep, self.keep_tls):
            for action, expected in (("again", b"123"), ("explicit", b"123"), ("chunk", b"123"),
                                     ("close", b"121"), ("stale", b"121"), ("short", b"1-1"),
                                     ("auth", b"121121121"), ("stop", b"111111"), ("abort", b"1-1-1"),
                                     ("legacy", b"121"), ("limit", b"1-1")):
                with self.subTest(action=action, url=url):
                    self.assertEqual(self.probe("web", "keep-" + action, url, trust=True), expected)
        self.assertEqual(self.probe("web", "keep-route", self.keep), b"1211")
        self.assertEqual(self.probe("web", "keep-trust", self.keep_tls, trust=True), b"12111")

    def test_keep_alive_proxy(self):
        proxy = self.keep.replace("127.", "dummy:pass@127.")
        url = "http://target.invalid:8181"
        self.assertEqual(self.probe("web", "keep-proxy", url, proxy=proxy), b"12111")
        _, socks = self.socks("keep")
        for route in (proxy, socks):
            for target in (url, "https://target.invalid:8443"):
                with self.subTest(route=route.split(":")[0], target=target):
                    self.assertEqual(self.probe("web", "keep-again", target, trust=True, proxy=route), b"123")

    def test_no_replay_after_post(self):
        for url in (self.keep, self.keep_tls):
            KeepHandler.posts.clear()
            self.assertEqual(self.probe("web", "keep-drop", url, trust=True), b"1-1")
            self.assertEqual(KeepHandler.posts, [1])
            for backend in ("web", "qt"):
                KeepHandler.posts.clear()
                self.assertEqual(self.probe(backend, "post", url + "/drop", trust=True), b"-1 ")
                self.assertEqual(KeepHandler.posts, [0])


    def test_socks5_routes(self):
        for mode in ("anonymous", "authenticated"):
            server, proxy = self.socks(mode)
            for backend in ("web", "qt"):
                for kind, host, port in ((1, "192.0.2.10", 8080), (4, "2001:db8::1", 8080),
                                         (3, "target.invalid", 8080), (3, "target.invalid", 8443)):
                    with self.subTest(mode=mode, backend=backend, host=host, port=port):
                        scheme = "https" if port == 8443 else "http"
                        authority = f"[{host}]" if kind == 4 else host
                        url = f"{scheme}://{authority}:{port}/auth"
                        server.stage = server.target = None
                        result = self.probe(backend, "proxy", url, trust=True, proxy=proxy)
                        self.assertEqual(result, b"200 ok", (server.stage, server.target))
                        self.assertEqual(server.target, (kind, host, port))
                        if backend == "web":
                            self.assertEqual(server.methods, b"\x00" if mode == "anonymous" else b"\x02")

    def test_socks5_url_settings(self):
        server, proxy = self.socks("authenticated")
        for url in ("http://target.invalid/auth", "https://target.invalid:8443/auth"):
            self.assertEqual(self.probe("web", "legacy", url, trust=True, proxy=proxy), b"200 ok")
        self.assertEqual(server.methods, b"\x02")

    def test_socks5_rejects_bad_replies(self):
        for mode in ("reject", "downgrade", "denied", "failed", "bad-type", "bad-version",
                     "bad-reserved", "empty-domain", "truncated"):
            with self.subTest(mode=mode):
                server, proxy = self.socks(mode)
                self.assertEqual(self.probe("web", "proxy", "http://target.invalid/auth", proxy=proxy), b"-1 ")
                self.assertIsNotNone(server.stage)
                if mode in ("reject", "downgrade", "denied"):
                    self.assertIsNone(server.target)

    def test_socks5_interruption(self):
        for stage in ("method", "auth", "connect", "address"):
            for reason in ("timeout", "cancel"):
                with self.subTest(stage=stage, reason=reason):
                    server, proxy = self.socks("stall-" + stage)
                    self.probe("web", "socks-" + reason, "https://target.invalid/", proxy=proxy)
                    self.assertEqual(server.stage, stage)

    def test_proxy_authentication(self):
        for backend in ("web", "qt"):
            for url in (self.http + "/auth", "http://target.invalid:8345/auth",
                        "https://target.invalid:8443/auth"):
                with self.subTest(backend=backend, url=url):
                    self.assertEqual(self.probe(backend, "proxy", url, trust=True), b"200 ok")
            for url in ("http://target.invalid:8345/407", "https://target.invalid:8444/auth"):
                with self.subTest(backend=backend, url=url):
                    self.assertEqual(self.probe(backend, "proxy", url), b"-1 ")

    def test_invalid_connect(self):
        for port in (8445, 8446, 8447):
            self.assertEqual(self.probe("web", "proxy", f"https://target.invalid:{port}/auth"), b"-1 ")

    def test_tls_and_fragmented_chunks(self):
        url = self.https.replace("127.0.0.1", "localhost")
        self.assertEqual(self.probe("web", "post", url + "/", trust=True), b"200 ping")
        self.assertEqual(self.probe("web", "get", url + "/chunk", trust=True), b"200 hello")

    def test_without_application(self):
        self.probe("qt", "no-app", self.http + "/200")

    def test_request_options(self):
        for scenario in ("pre-cancel", "limit"):
            self.probe("web", scenario, self.http + "/200")

    def test_incomplete_response(self):
        for backend in ("web", "qt"):
            self.assertEqual(self.probe(backend, "bounded", self.http + "/short"), b"-1 0 0")
            for name in BAD_RESPONSES:
                with self.subTest(backend=backend, name=name):
                    self.assertEqual(self.probe(backend, "bounded", self.http + "/bad/" + name), b"-1 0 0")

    def test_web_framing(self):
        self.probe("web", "self-test", self.http)
        for name in BAD_FRAMING:
            with self.subTest(name=name):
                self.assertEqual(self.probe("web", "bounded", self.http + "/framing/" + name), b"-1 0 0")

    def test_body_limit(self):
        for backend in ("web", "qt"):
            for framing in ("length", "chunked", "close"):
                for size, expected in ((4194304, b"200 4194304 0"), (4194305, b"-1 0 1")):
                    with self.subTest(backend=backend, framing=framing, size=size):
                        url = f"{self.http}/size/{framing}/{size}"
                        self.assertEqual(self.probe(backend, "bounded", url), expected)

    def test_responses(self):
        for backend in ("web", "qt"):
            with self.subTest(backend=backend):
                for code in (200, 400, 401, 404, 429, 500, 503):
                    self.assertEqual(self.probe(backend, "get", f"{self.http}/{code}"),
                                     f"{code} reply".encode())
                self.assertEqual(self.probe(backend, "post", self.http + "/"), b"200 ping")
                self.assertEqual(self.probe(backend, "get", self.https + "/200"), b"-1 ")


if __name__ == "__main__":
    executable = Path(sys.argv.pop(1)).resolve()
    unittest.main()
