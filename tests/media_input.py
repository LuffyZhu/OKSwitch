"""Serve generated test video as a local HTTP range endpoint. No external requests."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import subprocess
import tempfile
import threading
import time
from urllib.parse import urlsplit


class Ranges(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def handle(self):
        # A seek legitimately closes a previous in-flight HTTP range.
        try:
            super().handle()
        except ConnectionResetError:
            pass

    def do_GET(self):
        variant = urlsplit(self.path).path.lstrip("/")
        payload = self.server.media[variant]
        match = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers["Range"])
        begin = int(match[1])
        end = min(len(payload)-1, int(match[2] or len(payload)-1))
        self.server.requests.append((variant, begin, end))
        if variant == "denied" or (variant in {"revoked", "expired.mp4"} and begin > 0):
            self.send_error(403)
            return
        if variant == "redirect":
            self.send_response(302)
            self.send_header("Content-Length", "0")
            self.send_header("Location", "/sliced")
            self.end_headers()
            return
        if variant == "transient" and sum(x[0] == variant for x in self.server.requests) == 1:
            self.send_error(503)
            return
        if begin > end:
            self.send_response(416)
            self.send_header("Content-Range", f"bytes */{len(payload)}")
            self.send_header("Content-Length", "3")
            self.end_headers()
            self.wfile.write(b"EOF")
            return
        try:
            if variant in {"delayed.mp4", "delayed.m4a"}:
                time.sleep(6)
            if variant == "resume.mp4" and begin:
                time.sleep(0.5)
            if variant == "pause":
                time.sleep(0.3)
            if variant in {"sliced", "unknown", "modified"}:
                end = min(end, begin + 79999)
            if variant == "whole":
                self.send_response(200)
                begin = 0
            else:
                self.send_response(206)
                total = "*" if variant == "unknown" else len(payload)
                if variant == "modified" and begin:
                    total += 200
                actual = begin + (variant == "misaligned")
                self.send_header("Content-Range", f"bytes {actual}-{end}/{total}")
            self.send_header("Content-Length", str(end-begin+1))
            self.end_headers()
            if not begin and variant == "expired.mp4":
                # Expire a playable fast-start file one quarter of the way in.
                self.wfile.write(payload[:len(payload)//4])
                self.close_connection = True
                return
            if not begin and variant in {"revoked", "disconnect"}:
                # Truncate mid-block. A resume must request the first byte not published.
                self.wfile.write(payload[:117123])
                self.close_connection = True
                return
            for offset in range(begin, end+1, 16384):
                if variant == "fast.mp4" and offset < 524288:
                    time.sleep(0.03125)  # 512 KiB/s for the initial range
                self.wfile.write(payload[offset:min(offset+16384, end+1)])
        except (ConnectionError, OSError):
            self.close_connection = True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--player", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        def ffmpeg(*args_ff):
            subprocess.run([args.ffmpeg, "-loglevel", "error", *args_ff], cwd=scratch, check=True)
        ffmpeg("-f", "lavfi", "-i", "testsrc2=size=640x360:rate=25:duration=12",
               "-an", "-c:v", "libx264", "-g", "25", "-preset", "ultrafast", "tail.mp4")
        ffmpeg("-i", "tail.mp4", "-c", "copy", "-movflags", "+faststart", "fast.mp4")
        ffmpeg("-i", "tail.mp4", "-c", "copy", "movie.mkv")
        if args.player:
            ffmpeg("-i", "fast.mp4", "-t", "2", "-c", "copy", "-movflags", "+faststart", "short.mp4")
            ffmpeg("-f", "lavfi", "-i", "anullsrc=r=48000:cl=stereo", "-t", "12",
                   "-c:a", "aac", "-movflags", "+faststart", "silence.m4a")
            ffmpeg("-f", "lavfi", "-i", "testsrc2=size=160x90:rate=8:duration=48",
                   "-an", "-c:v", "libx264", "-g", "8", "-preset", "ultrafast",
                   "-movflags", "+faststart", "long.mp4")
        with ThreadingHTTPServer(("127.0.0.1", 0), Ranges) as server:
            server.media = {path.name: path.read_bytes() for path in Path(scratch).iterdir()}
            for name in ("denied", "revoked", "disconnect", "sliced", "whole", "pause",
                         "unknown", "modified", "misaligned", "transient", "redirect"):
                server.media[name] = bytes(range(251)) * 2600
            if args.player:
                server.media["video.mp4"] = server.media["fast.mp4"]
                server.media["resume.mp4"] = server.media["fast.mp4"]
                server.media["expired.mp4"] = server.media["fast.mp4"]
                server.media["delayed.mp4"] = server.media["short.mp4"]
                server.media["delayed.m4a"] = server.media["silence.m4a"]
            server.requests = []
            threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                subprocess.run([str(args.binary.resolve()), f"http://127.0.0.1:{server.server_port}"],
                               check=True, timeout=95 if args.player else 60)
            finally:
                server.shutdown()
                print("HTTP requests", len(server.requests))


if __name__ == "__main__":
    main()
