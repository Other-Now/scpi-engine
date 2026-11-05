"""Parser throughput, then query round-trip latency for four server write
configurations. Works on Linux and Windows.

    python scripts/bench.py <dir-with-binaries> [--queries N] [--out FILE]
"""
import argparse
import platform
import subprocess
import sys
from pathlib import Path

CONFIGS = [[], ["--split-writes"], ["--no-nodelay"], ["--split-writes", "--no-nodelay"]]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bindir")
    ap.add_argument("--queries", type=int, default=2000)
    ap.add_argument("--out")
    a = ap.parse_args()
    ext = ".exe" if sys.platform == "win32" else ""
    sim = str(Path(a.bindir) / f"scpi-sim{ext}")
    bench = str(Path(a.bindir) / f"scpi-bench{ext}")

    lines = [f"# {platform.system()} {platform.release()} {platform.processor()}"]
    lines += subprocess.check_output([bench, "parse", "500000"], text=True).splitlines()
    for cfg in CONFIGS:
        proc = subprocess.Popen([sim, "--port", "0", *cfg], stdout=subprocess.PIPE, text=True)
        port = proc.stdout.readline().split()[1]
        for clients in (1, 8):
            r = subprocess.check_output([bench, "net", "127.0.0.1", port, str(clients), str(a.queries)], text=True)
            lines.append(f"CONFIG [{' '.join(cfg) or 'default'}] {r.strip()}")
            print(lines[-1], flush=True)
        proc.kill()
        proc.wait()
    text = "\n".join(lines) + "\n"
    if a.out:
        Path(a.out).write_text(text)
    print(text)


if __name__ == "__main__":
    main()
