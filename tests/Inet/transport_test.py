"""Run each request in a child. subprocess.run kills and reaps a hung probe."""
import http.server
import os
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_CONNECT(self):
        time.sleep(2)

    def do_POST(self):
        if self.path == "/upload":
            time.sleep(2)
            return
        body = self.rfile.read(int(self.headers["Content-Length"]))
        self.reply(200, body)

    def do_GET(self):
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
        if self.path == "/short":
            self.wfile.write(b"HTTP/1.0 200 OK\r\nContent-Length: 10\r\n\r\nshort")
            return
        self.reply(int(self.path[1:]), b"reply")

    def reply(self, status, data):
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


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
                        "-addext", "subjectAltName=IP:127.0.0.1,DNS:localhost"],
                       check=True, stderr=subprocess.DEVNULL, timeout=15)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, key)
        cls.cert = str(cert)
        cls.http = cls.start_server()
        cls.silent = cls.start_server(handler=SilentHandler)
        cls.https = cls.start_server(tls)

    @classmethod
    def start_server(cls, tls=None, handler=Handler):
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        if tls:
            server.socket = tls.wrap_socket(server.socket, server_side=True)
        thread = threading.Thread(target=server.serve_forever, args=(0.05,))
        thread.start()
        cls.addClassCleanup(thread.join)
        cls.addClassCleanup(server.server_close)
        cls.addClassCleanup(server.shutdown)
        return ("https" if tls else "http") + f"://127.0.0.1:{server.server_port}"

    def probe(self, backend, scenario, url, trust=False):
        env = {**os.environ, "NO_PROXY": "*", "PROBE_RETRY": self.http + "/200"}
        env.pop("PROBE_CA", None)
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
        self.assertEqual(self.probe("web", "get", self.http + "/short"), b"-1 ")

    def test_responses(self):
        for backend in ("web", "qt"):
            with self.subTest(backend=backend):
                for code in (200, 404, 503):
                    self.assertEqual(self.probe(backend, "get", f"{self.http}/{code}"),
                                     f"{code} reply".encode())
                self.assertEqual(self.probe(backend, "post", self.http + "/"), b"200 ping")
                self.assertEqual(self.probe(backend, "get", self.https + "/200"), b"-1 ")


if __name__ == "__main__":
    executable = Path(sys.argv.pop(1)).resolve()
    unittest.main()
