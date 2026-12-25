"""gen_logs.py: writes a synthetic web server log, always the same for the same seed.

Usage: python3 bench/corpus/gen_logs.py [MEGABYTES] > bench/corpus/access.log
"""
import random
import sys

PATHS = ["/", "/index.html", "/about", "/pricing", "/blog/training-models", "/blog/release-notes",
         "/login", "/logout", "/search?q=shipping+times", "/checkout", "/payment/confirm",
         "/admin/settings", "/images/logo.png", "/static/app.js", "/download/report.pdf",
         "/upload", "/health", "/docs/getting-started"]
API = ["users", "orders", "items", "sessions", "metrics", "billing", "ping"]
METHODS = ["GET"] * 14 + ["POST"] * 4 + ["PUT", "DELETE"]
STATUS = [200] * 30 + [301, 302, 304, 304, 400, 401, 403, 404, 404, 500, 502, 503]
AGENTS = [
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/126.0 Safari/537.36",
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 14_5) AppleWebKit/605.1.15 Version/17.5 Safari/605.1.15",
    "Mozilla/5.0 (X11; Linux x86_64; rv:127.0) Gecko/20100101 Firefox/127.0",
    "curl/8.5.0", "python-requests/2.32.3", "Go-http-client/2.0", "monitoring-agent/1.4",
]
MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]


def main():
    target = int(float(sys.argv[1]) * 1_000_000) if len(sys.argv) > 1 else 50_000_000
    rng = random.Random(20190702)
    choose = lambda items: items[int(rng.random() * len(items))]
    below = lambda n: int(rng.random() * n)
    written = 0
    while written < target:
        path = f"/api/{choose(API)}/{below(100000)}" if rng.random() < 0.4 else choose(PATHS)
        line = (
            f"{1 + below(223)}.{below(256)}.{below(256)}.{below(256)} - - "
            f"[{1 + below(28):02}/{choose(MONTHS)}/2024:{below(24):02}:{below(60):02}:{below(60):02} +0000] "
            f'"{choose(METHODS)} {path} HTTP/1.1" {choose(STATUS)} {below(50000)} "-" "{choose(AGENTS)}"\n'
        )
        sys.stdout.write(line)
        written += len(line)


main()
