"""Validate the production curl callback against a loopback server."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
import time


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        status = {"/deny": 403, "/redirect": 302}.get(self.path, 200)
        payload = b"small" if self.path == "/short" else b"s" * (131072 if self.path == "/exact" else 280000)
        self.send_response(status)
        if status == 302:
            self.send_header("Location", "/large")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        try:
            self.wfile.write(payload[:128])
            time.sleep(0.06)
            self.wfile.write(payload[128:])
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass


with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        subprocess.run([sys.argv[1], str(server.server_port)], timeout=18, check=True)
    finally:
        server.shutdown()
        worker.join()
