"""Exercise the production queue with synthetic PCM and concurrent readers."""

import argparse
import json
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[3]
TESTS = Path(__file__).resolve().parent
AUDIO = TESTS.parent
DECODER = ROOT / "src/venezia-vorbis"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    arguments = parser.parse_args()
    arguments.output.mkdir(parents=True, exist_ok=True)
    results = []

    for sanitizer in ("address,undefined", "thread"):
        for name in ("queue_cache_test", "lifetime", "handoff", "earlier", "lead", "priority", "stall"):
            binary = arguments.output / (name + "-" + sanitizer.split(",")[0])
            command = [
                "clang", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-O1",
                "-fno-omit-frame-pointer", "-fsanitize=" + sanitizer, "-pthread",
                "-DVV_FSB_PCM_BYTES=65536",
                '-DPREFETCH_SOURCE="' + str(AUDIO / "codec_prefetch.c") + '"',
                "-I" + str(TESTS), "-I" + str(AUDIO), "-I" + str(DECODER / "include"),
                str(TESTS / (name + ".c")), str(TESTS / "platform.c"),
                str(AUDIO / "codec_timing.c"), str(DECODER / "adapters/pcm_prefix_cache.c"),
            ]
            if name in ("queue_cache_test", "lifetime"):
                command.append(str(AUDIO / "codec_prefetch.c"))
            command.extend(["-o", str(binary)])
            subprocess.run(command, check=True)
            run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
            log = run.stdout + run.stderr
            binary.with_suffix(".log").write_text(log)
            if run.returncode or "Sanitizer:" in log:
                raise RuntimeError(f"{name}/{sanitizer}: {log}")
            results.append({"case": name, "sanitizer": sanitizer, "exit": run.returncode})
            print(f"Passed {name} ({sanitizer})", flush=True)

    (arguments.output / "result.json").write_text(json.dumps(results, indent=4) + "\n")


if __name__ == "__main__":
    main()
