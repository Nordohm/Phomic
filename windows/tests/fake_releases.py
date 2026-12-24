"""Tests which releases Phomic offers as an update: only those with an installer for Windows.

    python -I fake_releases.py <path to Phomic.exe>

Starts Phomic (quit a running one first) with PHOMIC_UPDATE_URL pointing here instead of at GitHub. It asks 15 s after
it starts, so each of the cases takes about 20 s.
"""
import http.server
import json
import os
import pathlib
import subprocess
import sys
import threading
import time

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import fake_iphone_wifi as wifi  # noqa: E402

PORT = 27180
PAGE = "https://github.com/Nordohm/Phomic/releases/"


def release(version, *files, **more):
    assets = [{"name": f, "browser_download_url": f"{PAGE}download/v{version}/{f}", "digest": "sha256:" + "0" * 64} for f in files]
    return dict({"tag_name": "v" + version, "html_url": f"{PAGE}tag/v{version}", "assets": assets, "draft": False,
                 "prerelease": False}, **more)


LINUX = release("9.0.0", "phomic_9.0.0_amd64.deb")
CASES = [
    ("a release for Linux alone", [LINUX], None),
    ("Linux 9, Windows 8 and 7", [LINUX, release("7.0.0", "Phomic-Setup-7.0.0.exe"), release("8.0.0", "Phomic-Setup-8.0.0.exe")], "8.0.0"),
    ("a draft and an old one", [release("9.9.0", "Phomic-Setup-9.9.0.exe", draft=True), release("1.0.0", "Phomic-Setup-1.0.0.exe")], None),
]
answer = {"body": b"[]", "asked": 0}


class GitHub(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        answer["asked"] += 1
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(answer["body"])))
        self.end_headers()
        self.wfile.write(answer["body"])

    def log_message(self, *_):
        pass


def main():
    server = http.server.ThreadingHTTPServer(("127.0.0.1", PORT), GitHub)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    program = sys.argv[1]
    failed = 0
    for name, releases, expected in CASES:
        answer.update(body=json.dumps(releases).encode(), asked=0)
        process = subprocess.Popen([program], env=dict(os.environ, PHOMIC_UPDATE_URL=f"http://127.0.0.1:{PORT}/releases"))
        deadline = time.time() + 40
        while not answer["asked"] and time.time() < deadline:
            time.sleep(0.5)
        time.sleep(2)
        text = wifi.window_text()
        offered = next((line.split("Phomic ")[1].split(" is available")[0] for line in text.splitlines() if " is available" in line), None)
        ok = answer["asked"] > 0 and offered == expected and "Waiting for your iPhone" in text
        failed += not ok
        print(f"{'PASS' if ok else 'FAIL'}  {name:28} offered: {offered}, expected: {expected}, asked {answer['asked']} times", flush=True)
        subprocess.run([program, "--quit"])
        process.wait(15)
    print(f"\n{failed} failed" if failed else "\nall passed")
    return failed


if __name__ == "__main__":
    sys.exit(main())
