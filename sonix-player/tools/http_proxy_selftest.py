#!/usr/bin/env python3
"""Exercise the player's real TLS-over-TLS and HTTP code against local peers."""
import argparse
import base64
import http.server
import pathlib
import select
import shlex
import socket
import socketserver
import ssl
import subprocess
import tempfile
import threading
import time

PAYLOAD = bytes(range(256)) * 2048
AUTH = b"Basic " + base64.b64encode(b"test-user:test-password")


def digest(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return f"{value:08x}"


class Origin(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        self.server.requests.append((self.path, dict(self.headers)))
        if self.path.startswith("/redirect"):
            self.send_response(302)
            self.send_header("Location", f"https://next.test:{self.server.server_port}/data?Signature=a%2Bb%2Fc&Policy=unchanged")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(PAYLOAD)))
        self.end_headers()
        try:
            if self.path == "/slow-body":
                self.wfile.write(PAYLOAD[:1000])
                self.wfile.flush()
                time.sleep(2)
                self.wfile.write(PAYLOAD[1000:])
                return
            self.wfile.write(PAYLOAD[:1000] if self.path == "/truncated" else PAYLOAD)
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass


class Proxy(socketserver.BaseRequestHandler):
    def handle(self):
        client = self.request
        client.settimeout(4)
        upstream = None
        try:
            headers = b""
            while b"\r\n\r\n" not in headers and len(headers) < 8192:
                part = client.recv(1)
                if not part:
                    return
                headers += part
            first = headers.split(b"\r\n", 1)[0].decode()
            self.server.requests.append(first)
            if b"Proxy-Authorization: " + AUTH + b"\r\n" not in headers or self.server.mode == "authfail":
                client.sendall(b"HTTP/1.1 407 Proxy Authentication Required\r\nContent-Length: 0\r\n\r\n")
                return
            if self.server.mode == "closed":
                return
            if self.server.mode == "slow":
                client.sendall(b"HTTP/1.1 200 ")
                time.sleep(3.5)
                return
            if self.server.mode == "overlong":
                client.sendall(b"HTTP/1.1 200 OK\r\nX-Fill: " + b"a" * 5000 + b"\r\n\r\n")
                return
            if self.server.mode == "badstatus":
                client.sendall(b"HTTP/1.1 2000 Bad\r\n\r\n")
                return
            answer = b"HTTP/1.1 200 Connection established\r\n\r\n"
            if self.server.mode == "fragment":
                for byte in answer:
                    client.sendall(bytes([byte]))
            else:
                client.sendall(answer)
            # Tunnel raw origin TLS records through the outer TLS connection.
            upstream = socket.create_connection(("127.0.0.1", self.server.origin_port), timeout=4)
            while True:
                ready = [client] if client.pending() else select.select([client, upstream], [], [], 4)[0]
                if not ready:
                    return
                for source in ready:
                    data = source.recv(16384)
                    if not data:
                        return
                    (upstream if source is client else client).sendall(data)
        except (OSError, ssl.SSLError):
            pass
        finally:
            if upstream:
                upstream.close()


class ThreadedProxy(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True


def run_tests(probe, runner=()):
    with tempfile.TemporaryDirectory(prefix="sonix-proxy-test-") as temp:
        root = pathlib.Path(temp)
        ca = root / "ca.pem"
        key = root / "key.pem"
        cert = root / "cert.pem"
        for command in [
            ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(root / "ca.key"), "-out", str(ca), "-days", "1", "-subj", "/CN=Sonix test CA"],
            ["openssl", "req", "-newkey", "rsa:2048", "-nodes", "-keyout", str(key), "-out", str(root / "leaf.csr"), "-subj", "/CN=localhost"],
        ]:
            subprocess.run(command, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        (root / "extensions").write_text("subjectAltName=DNS:localhost,DNS:origin.test,DNS:next.test\nextendedKeyUsage=serverAuth\n")
        subprocess.run(["openssl", "x509", "-req", "-in", str(root / "leaf.csr"), "-CA", str(ca), "-CAkey", str(root / "ca.key"), "-CAcreateserial", "-out", str(cert), "-days", "1", "-extfile", str(root / "extensions")], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(cert, key)
        origin = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Origin)
        origin.daemon_threads = True
        origin.requests = []
        origin.socket = ctx.wrap_socket(origin.socket, server_side=True)
        proxy = ThreadedProxy(("127.0.0.1", 0), Proxy)
        proxy.socket = ctx.wrap_socket(proxy.socket, server_side=True)
        proxy.origin_port = origin.server_port
        proxy.requests = []
        proxy.mode = "normal"
        for server in (origin, proxy):
            threading.Thread(target=server.serve_forever, daemon=True).start()
        config = root / "config.ini"
        proxy_url = f"https://localhost:{proxy.server_address[1]}"

        def case(name, *, route="tidal", mode="normal", path="/data", method="get", host="origin.test", password="test-password", proxy_setting=None, trusted=True, success=True):
            proxy.mode = mode
            config.write_text(f"[network]\nca_bundle={ca if trusted else root / 'missing.pem'}\n[tidal]\nproxy_url={proxy_url if proxy_setting is None else proxy_setting}\nproxy_username=test-user\nproxy_password={password}\n")
            result = subprocess.run([*runner, str(probe), str(config), f"https://{host}:{origin.server_port}{path}", method, route], text=True, capture_output=True, timeout=9)
            if success:
                assert result.returncode == 0 and f"bytes={len(PAYLOAD)} hash={digest(PAYLOAD)}" in result.stdout, (name, result.stdout, result.stderr)
            else:
                assert result.returncode == 1, (name, result.stdout, result.stderr)
            assert "test-password" not in result.stdout + result.stderr
            print(f"PASS {name}")

        try:
            case("concurrent TLS initialization", method="parallel")
            case("nested TLS GET")
            case("nested TLS stream", method="stream")
            case("fragmented CONNECT", mode="fragment")
            case("cross-host redirect", path="/redirect")
            assert any("CONNECT next.test:" in r for r in proxy.requests)
            assert any(path.endswith("Signature=a%2Bb%2Fc&Policy=unchanged") for path, _ in origin.requests)
            assert not any("Proxy-Authorization" in headers for _, headers in origin.requests)
            case("wrong password", password="wrong", success=False)
            case("proxy 407", mode="authfail", success=False)
            case("closed CONNECT", mode="closed", success=False)
            case("bounded CONNECT headers", mode="overlong", success=False)
            case("invalid CONNECT status", mode="badstatus", success=False)
            case("CONNECT deadline", mode="slow", success=False)
            case("outer hostname verification", proxy_setting=f"https://127.0.0.1:{proxy.server_address[1]}", success=False)
            case("inner hostname verification", host="wrong.test", success=False)
            case("untrusted proxy certificate", trusted=False, success=False)
            count = len(origin.requests)
            case("proxy down: no direct fallback", host="localhost", proxy_setting="https://localhost:1", success=False)
            assert len(origin.requests) == count
            case("invalid proxy scheme", proxy_setting="http://localhost:1", success=False)
            case("missing proxy auth", password="", success=False)
            case("truncated origin body", path="/truncated", success=False)
            case("truncated stream", path="/truncated", method="stream", success=False)
            case("cancel nested TLS stream", path="/slow-body", method="cancel", success=False)
            count = len(proxy.requests)
            case("unrelated service stays direct", host="localhost", route="direct", proxy_setting="https://localhost:1")
            assert len(proxy.requests) == count
            case("unset proxy stays direct", host="localhost", proxy_setting="")
            # Independent request processes share the mock server; exercise
            # simultaneous handshakes and streaming without global route state.
            case("concurrent setup")
            import concurrent.futures
            with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
                results = list(pool.map(lambda _: subprocess.run([*runner, str(probe), str(config), f"https://localhost:{origin.server_port}/data", "stream", "tidal"], capture_output=True), range(4)))
            assert all(p.returncode == 0 for p in results)
            print("PASS concurrent transfers")
        finally:
            for server in (proxy, origin):
                server.shutdown()
                server.server_close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("probe", type=pathlib.Path)
    parser.add_argument("--runner", default="", help="Optional emulator command, parsed without a shell")
    args = parser.parse_args()
    run_tests(args.probe.resolve(), shlex.split(args.runner))
