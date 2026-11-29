import argparse
import json
import math
import platform
import subprocess
import tempfile
import time
from pathlib import Path


def measure(executable: Path, trial: Path) -> dict[str, float]:
    source = trial / "samples"
    source.mkdir(parents=True)
    fixture = source / "Somium startup fixture.wav"
    fixture.touch()

    profile = trial / "profile"
    cache = profile / "cache"
    cache.mkdir(parents=True)
    (profile / "preferences.json").write_text(
        json.dumps({"version": 1, "keep_in_tray": False}), encoding="utf-8"
    )
    (cache / "session.json").write_text(
        json.dumps(
            {
                "version": 1,
                "directory": source.as_posix(),
                "selected": fixture.as_posix(),
                "rows": [{"path": fixture.as_posix(), "size": 0, "modified_ms": 0}],
            }
        ),
        encoding="utf-8",
    )

    trace = trial / "trace.ndjson"
    stderr = trial / "stderr.txt"
    command = [
        str(executable),
        "--profile-dir", str(profile),
        "--timing-file", str(trace),
        "--exit-after-startup",
    ]
    with stderr.open("wb") as output:
        start = time.monotonic_ns()
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stderr=output)
        try:
            while time.monotonic_ns() - start < 5_000_000_000:
                if trace.exists():
                    lines = trace.read_text(encoding="utf-8").splitlines()
                    for line in lines:
                        try:
                            record = json.loads(line)
                        except json.JSONDecodeError:
                            continue
                        if record.get("event") == "startup.cached_view_ready" and record.get("value") == 1:
                            return {
                                "launch_to_observation_ms": (time.monotonic_ns() - start) / 1e6,
                                "in_process_ready_ms": record["elapsed_ns"] / 1e6,
                            }
                if process.poll() is not None:
                    break
                time.sleep(0.002)
            raise RuntimeError(f"Cached view was not observed. Somium output:\n{stderr.read_text(errors='replace')}")
        finally:
            try:
                process.wait(timeout=1)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


def main() -> None:
    parser = argparse.ArgumentParser(description="Measure a fresh Somium process restoring a seeded cached view.")
    parser.add_argument("executable", type=Path)
    parser.add_argument("--trials", type=int, default=10)
    args = parser.parse_args()
    if args.trials < 1:
        parser.error("--trials must be at least 1")
    executable = args.executable.resolve()
    if not executable.is_file():
        parser.error("executable must be a built Somium binary")

    with tempfile.TemporaryDirectory(prefix="somium-bench-") as workspace:
        samples = [measure(executable, Path(workspace) / f"trial-{index}") for index in range(args.trials)]
    ordered = sorted(sample["launch_to_observation_ms"] for sample in samples)
    print(
        json.dumps(
            {
                "platform": platform.platform(),
                "executable": str(executable),
                "samples": samples,
                "p95_launch_to_observation_ms": ordered[math.ceil(0.95 * len(ordered)) - 1],
            },
            indent=2,
        )
    )


if __name__ == "__main__":
    main()
