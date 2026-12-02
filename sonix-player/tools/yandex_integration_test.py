#!/usr/bin/env python3
"""Exercise the probe against a loopback server using the real firmware HTTP code."""
import http.server
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading


class Handler(http.server.BaseHTTPRequestHandler):
    mode = "ok"
    seen = []

    def log_message(self, *_):
        pass

    def reply(self, body, status=200):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.seen.append(self.path)
        assert self.headers.get("Authorization") == "OAuth synthetic-test-token"
        if self.mode == "redirect":
            self.send_response(302)
            self.send_header("Location", f"http://127.0.0.1:{self.server.server_port}/must-not-be-called")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.mode == "expired":
            self.reply({"error": {"message": "synthetic-test-token"}}, 401)
        elif self.path == "/account/status":
            self.reply({"result": {"account": {"uid": 4294967299, "displayName": "Test"}}})
        elif self.path == "/users/4294967299/likes/tracks":
            self.reply({"result": {"library": {"tracks": [] if self.mode == "empty" else [{"id": "9876543210"}]}}})
        else:
            self.reply({"error": "unexpected request"}, 404)

    def do_POST(self):
        self.seen.append(self.path)
        assert self.path == "/tracks"
        assert self.headers.get("Authorization") == "OAuth synthetic-test-token"
        body = self.rfile.read(int(self.headers["Content-Length"]))
        assert body == b"track-ids=9876543210"
        self.reply({"result": [{"id": "9876543210", "title": "Музыка", "artists": [{"name": "Artist"}], "available": True}]})


def main():
    binary = str(Path(sys.argv[1]).resolve())
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with tempfile.TemporaryDirectory(prefix="sonix-yandex-") as temp:
            token = Path(temp) / "token"
            token.write_text("synthetic-test-token\n")
            token.chmod(0o600)
            env = dict(os.environ, SONIX_YANDEX_TEST_BASE=f"http://127.0.0.1:{server.server_port}")
            for mode in ("ok", "empty", "expired", "redirect"):
                Handler.mode, Handler.seen = mode, []
                result = subprocess.run([binary, str(token)], env=env, text=True, capture_output=True, timeout=30)
                assert "synthetic-test-token" not in result.stdout + result.stderr
                assert result.returncode == (0 if mode in ("ok", "empty") else 1), result.stderr
                if mode == "ok":
                    assert "9876543210  Artist — Музыка" in result.stdout
                    assert Handler.seen == ["/account/status", "/users/4294967299/likes/tracks", "/tracks"]
                if mode == "empty":
                    assert "/tracks" not in Handler.seen
                if mode == "redirect":
                    assert Handler.seen == ["/account/status"], Handler.seen
                if mode == "expired":
                    assert "expired or rejected" in result.stderr
    finally:
        server.shutdown()
        server.server_close()
        thread.join()
    print("yandex: real HTTP integration checks passed")


if __name__ == "__main__":
    main()
