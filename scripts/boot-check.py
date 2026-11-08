"""Bounded diagnostic run; no window or audio. Logs stay under build/run."""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parent.parent
run = root / "build/run"
run.mkdir(parents=True, exist_ok=True)
(root / "reports").mkdir(exist_ok=True)
with (root / "reports/boot-console.log").open("w") as log:
    process = subprocess.Popen(
        [str(root / "build/tools/nascar06_headless"), str(root / "game")],
        cwd=run, stdout=log, stderr=subprocess.STDOUT,
    )
    try:
        result = process.wait(timeout=20)
    except subprocess.TimeoutExpired:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        print("Diagnostic ran for 20 seconds; inspect build/run/logs and reports/boot-console.log.")
        sys.exit(0)
print(f"Diagnostic exited with code {result}; inspect reports/boot-console.log.")
sys.exit(0 if result == 0 else 1)
