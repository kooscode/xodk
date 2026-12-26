#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors

"""The PC's side of tests/network_sockets and tests/portable_sockets: the servers the console reaches at 10.0.2.2 through
xemu's network (its nat backend forwards the console's connections to this PC's 127.0.0.1). Runs until killed, or for
--seconds. Ports (TCP unless said):

    5501  echo                         5502  echo (UDP)
    5503  accepts and never answers (time-outs)
    5510  TLS 1.3, RSA-2048 key        5511  TLS 1.2, RSA-2048 key
    5512  TLS 1.3, ECDSA P-256 key     5513  TLS 1.2, ECDSA P-256 key
    5514  TLS, expired certificate     5515  TLS, certificate for another name
    5516  TLS, certificate from an authority the console does not trust
    5517  HTTPS: /hello (a known page), /big (1 MiB), /chunked (chunked transfer)
    5520  HTTP (plain): /hello

Each line it logs starts with the port."""

import argparse
import http.server
import pathlib
import socket
import socketserver
import ssl
import subprocess
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
CERTIFICATES = HERE / "certificates"


def ensure_certificates():
    """The test's throwaway keys and certificates, made by make_certificates.py the first time (they are never committed)."""
    if not (CERTIFICATES / "test_ca.pem").is_file():
        subprocess.run([sys.executable, "-I", str(HERE / "make_certificates.py")], check=True, timeout=300)
HELLO = b"Hello from the XODK test server.\n"
BIG = bytes(range(256)) * 4096


def log(port, text):
    print(f"{port}: {text}", flush=True)


class EchoHandler(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(30)
        try:
            while True:
                data = self.request.recv(65536)
                if not data:
                    return
                self.request.sendall(data)
        except OSError:
            return


class SilentHandler(socketserver.BaseRequestHandler):
    def handle(self):
        time.sleep(10)


class UdpEchoHandler(socketserver.BaseRequestHandler):
    def handle(self):
        data, sock = self.request
        sock.sendto(data, self.client_address)


class ThreadingTcp(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True


class ThreadingUdp(socketserver.ThreadingMixIn, socketserver.UDPServer):
    allow_reuse_address = True
    daemon_threads = True


class TlsServer(ThreadingTcp):
    """A TCP server whose connections are TLS, with a certificate and a TLS version range."""

    def __init__(self, port, handler, certificate, minimum, maximum):
        super().__init__((BIND_ADDRESS, port), handler)
        self.port = port
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.minimum_version = minimum
        self.context.maximum_version = maximum
        # The client's cipher order decides, so the console's preference (ChaCha20-Poly1305 or AES-GCM) shows.
        self.context.options &= ~ssl.OP_CIPHER_SERVER_PREFERENCE
        # The protocols the ALPN checks offer.
        self.context.set_alpn_protocols(["http/1.1", "xodk-test"])
        self.context.load_cert_chain(CERTIFICATES / f"{certificate}.pem", CERTIFICATES / f"{certificate}.key")

    def get_request(self):
        sock, address = super().get_request()
        sock.settimeout(30)
        try:
            wrapped = self.context.wrap_socket(sock, server_side=True)
        except (ssl.SSLError, OSError) as error:
            log(self.port, f"handshake failed: {error}")
            sock.close()
            raise
        log(self.port, f"{wrapped.version()} {wrapped.cipher()[0]}")
        return wrapped, address


class PageHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    # Redirects for the HTTPS checks: path -> (status, Location).
    REDIRECTS = {
        "/redirect": (302, "/big"),
        "/redirect_twice": (301, "/redirect"),
        "/redirect_relative": (307, "hello"),
        "/redirect_loop": (302, "/redirect_loop"),
        "/redirect_http": (302, "http://example.invalid/hello"),
    }

    def send_body(self, body, content_type="text/plain"):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path in self.REDIRECTS:
            status, location = self.REDIRECTS[self.path]
            self.send_response(status)
            self.send_header("Location", location)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
            return
        if self.path == "/tls_client":
            # The console's TLS server check: the PC connects back to the console's port 80 as a client.
            if CONSOLE_SERVER is None:
                self.send_body(b"skip\n")
            else:
                threading.Thread(target=run_tls_client, daemon=True).start()
                self.send_body(b"started\n")
            return
        if self.path == "/request_headers":
            self.send_body(f"{self.headers.get('Accept')}\n{self.headers.get('User-Agent')}\n".encode())
            return
        if self.path == "/big_chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Connection", "close")
            self.end_headers()
            for start in range(0, len(BIG), 50000):
                piece = BIG[start:start + 50000]
                self.wfile.write(b"%x\r\n%s\r\n" % (len(piece), piece))
            self.wfile.write(b"0\r\n\r\n")
            return
        if self.path == "/chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Connection", "close")
            self.end_headers()
            for piece in (HELLO[:10], HELLO[10:]):
                self.wfile.write(b"%x\r\n%s\r\n" % (len(piece), piece))
            self.wfile.write(b"0\r\n\r\n")
            return
        body = HELLO if self.path == "/hello" else BIG if self.path == "/big" else None
        if body is None:
            self.send_error(404)
            return
        self.send_body(body, "text/plain" if body is HELLO else "application/octet-stream")

    def log_message(self, format, *arguments):
        log(self.server.server_address[1], format % arguments)


def serve(server):
    threading.Thread(target=server.serve_forever, daemon=True).start()


# Where the servers listen (--bind).
BIND_ADDRESS = "127.0.0.1"


# Where the console's port 80 answers from this PC (--console-server), for the TLS server check; None skips it.
CONSOLE_SERVER = None


def connect_to_console(context, session):
    """One connection to the console's server: a line in the clear as FTP's AUTH TLS, then TLS over the same socket and an echo."""
    plain = socket.create_connection(CONSOLE_SERVER, timeout=20)
    plain.sendall(b"AUTH TLS\r\n")
    reply = plain.recv(64)
    if not reply.startswith(b"234"):
        raise OSError(f"the console answered {reply!r}")
    secure = context.wrap_socket(plain, server_hostname="xodk-test.example", session=session)
    secure.sendall(b"over the console's TLS")
    echoed = secure.recv(64)
    if echoed != b"over the console's TLS":
        raise OSError(f"the console echoed {echoed!r}")
    return secure


def run_tls_client():
    """A full handshake and a resumed one with TLS 1.2, then with TLS 1.3, against the console's server."""
    time.sleep(0.5)
    for version in (ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3):
        try:
            context = ssl.create_default_context(cafile=str(CERTIFICATES / "test_ca.pem"))
            context.minimum_version = version
            context.maximum_version = version
            first = connect_to_console(context, None)
            session = first.session
            first.close()
            second = connect_to_console(context, session)
            log(80, f"{second.version()} to the console, resumed {second.session_reused}")
            second.close()
        except (ssl.SSLError, OSError) as error:
            log(80, f"{version.name} to the console failed: {error}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--console-server", help="HOST:PORT where the console's port 80 answers (xemu: 127.0.0.1 and the forwarded port)")
    parser.add_argument("--seconds", type=float, default=0, help="stop after this long (0: when killed)")
    parser.add_argument("--bind", default="127.0.0.1",
                        help="the address to listen on: 127.0.0.1 for xemu, or the PC's LAN address for a console (build with NETWORK_TEST_HOST)")
    arguments = parser.parse_args()
    ensure_certificates()
    global BIND_ADDRESS, CONSOLE_SERVER
    BIND_ADDRESS = arguments.bind
    if arguments.console_server:
        host, _, port = arguments.console_server.rpartition(":")
        CONSOLE_SERVER = (host, int(port))
    tls12 = ssl.TLSVersion.TLSv1_2
    tls13 = ssl.TLSVersion.TLSv1_3
    servers = [
        ThreadingTcp((BIND_ADDRESS, 5501), EchoHandler),
        ThreadingUdp((BIND_ADDRESS, 5502), UdpEchoHandler),
        ThreadingTcp((BIND_ADDRESS, 5503), SilentHandler),
        TlsServer(5510, EchoHandler, "server_rsa", tls13, tls13),
        TlsServer(5511, EchoHandler, "server_rsa", tls12, tls12),
        TlsServer(5512, EchoHandler, "server_ecdsa", tls13, tls13),
        TlsServer(5513, EchoHandler, "server_ecdsa", tls12, tls12),
        TlsServer(5514, EchoHandler, "server_expired", tls12, tls13),
        TlsServer(5515, EchoHandler, "server_other_name", tls12, tls13),
        TlsServer(5516, EchoHandler, "server_untrusted", tls12, tls13),
        TlsServer(5517, PageHandler, "server_ecdsa", tls12, tls13),
        ThreadingTcp((BIND_ADDRESS, 5520), PageHandler),
    ]
    for server in servers:
        serve(server)
    print("ready", flush=True)
    started = time.monotonic()
    while arguments.seconds == 0 or time.monotonic() - started < arguments.seconds:
        time.sleep(0.5)
    return 0


if __name__ == "__main__":
    sys.exit(main())
