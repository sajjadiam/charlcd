#!/usr/bin/env python3
"""Measure linked Cortex-M0 reference workload; no target execution or WCET."""

import argparse
import csv
import hashlib
import itertools
import json
import logging
import os
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import NamedTuple


class Build(NamedTuple):
    mode: int
    width: int
    bf: int
    bl: int
    shadow: int
    opt: str
    lto: int


class Tools(NamedTuple):
    clang: str
    size: str
    nm: str
    lld: str


ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    ROOT / "benchmarks/charlcd_benchmark.c",
    ROOT / "src/charlcd.c",
    ROOT / "src/charlcd_parallel.c",
)
MACROS = (
    "CHARLCD_MODE", "CHARLCD_PARALLEL_WIDTH", "CHARLCD_ENABLE_BUSY_FLAG",
    "CHARLCD_ENABLE_BACKLIGHT", "CHARLCD_ENABLE_SHADOW_BUFFER",
)
FLAGS = (
    "--target=arm-none-eabi", "-mcpu=cortex-m0", "-mthumb", "-ffreestanding",
    "-std=c11", "-Wall", "-Wextra", "-Wpedantic", "-Wconversion",
    "-Wsign-conversion", "-Werror", "-ffunction-sections", "-fdata-sections",
    "-DCHARLCD_BENCH_LOCAL_RUNTIME=1", "-I", str(ROOT / "src"),
)
COLUMNS = (*Build._fields, "text", "data", "bss", "flash_bytes",
           "static_ram_bytes", "runtime_symbol_bytes", "core_max_frame_bytes",
           "parallel_max_frame_bytes", "benchmark_max_frame_bytes")


def run(command: list[str], cwd: Path, log: Path) -> str:
    """Record exact argv and merged output, failing on any error or timeout."""
    with log.open("a", encoding="utf-8") as stream:
        stream.write(json.dumps(command) + "\n")
        stream.flush()
        result = subprocess.run(
            command, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, encoding="utf-8", errors="replace", timeout=120,
            env={**os.environ, "LC_ALL": "C"}, check=False,
        )
        stream.write(result.stdout + "\n")
    if result.returncode:
        raise RuntimeError(f"Exit {result.returncode}: see {log}")
    return result.stdout


def resolve_tool(name: str) -> str:
    """Preserve executable basename (LLD dispatches by argv[0])."""
    path = shutil.which(name)
    if path is None:
        raise RuntimeError(f"Required tool not found: {name}")
    return str(Path(path).absolute())


def stack_max(path: Path) -> int:
    """Parse static compiler frames; reject dynamic or malformed estimates."""
    values = []
    for line in path.read_text(encoding="utf-8").splitlines():
        _, count, qualifier = line.rsplit("\t", 2)
        if qualifier != "static":
            raise RuntimeError(f"Non-static stack frame: {path}: {line}")
        values.append(int(count))
    return max(values)


def measure(build: Build, tools: Tools, output: Path) -> dict[str, int | str]:
    """Compile separately, link with section GC, and extract size metrics."""
    name = "_".join(map(str, build))
    folder = output / name
    folder.mkdir()
    log = folder / "commands.log"
    flags = [*FLAGS, f"-{build.opt}"]
    flags.extend(f"-D{k}={v}" for k, v in zip(MACROS, build[:5]))
    flags.extend(["-flto"] if build.lto else ["-fstack-usage"])
    objects = []
    for source in SOURCES:
        obj = folder / (source.stem + ".o")
        run([tools.clang, *flags, "-c", str(source), "-o", str(obj)], folder, log)
        objects.append(str(obj))
    elf = folder / "benchmark.elf"
    run([tools.clang, *flags, "-nostdlib", f"--ld-path={tools.lld}",
         "-Wl,--gc-sections,-e,main", "-Xlinker", "-Map",
         "-Xlinker", str(folder / "benchmark.map"),
         *objects, "-o", str(elf)], folder, log)
    size_output = run([tools.size, "-B", "--radix=10", str(elf)], folder, log)
    text, data, bss = map(int, size_output.splitlines()[1].split()[:3])
    symbols = run([tools.nm, "-S", "--defined-only", str(elf)], folder, log)
    runtime = sum(int(parts[1], 16) for line in symbols.splitlines()
                  if len(parts := line.split()) == 4
                  and parts[-1] in ("__aeabi_memclr", "__aeabi_memclr4"))
    row = dict(zip(Build._fields, build))
    row.update(text=text, data=data, bss=bss, flash_bytes=text + data,
               static_ram_bytes=data + bss, runtime_symbol_bytes=runtime)
    for module, source in zip(("benchmark", "core", "parallel"), SOURCES):
        row[f"{module}_max_frame_bytes"] = (
            "" if build.lto else stack_max(folder / (source.stem + ".su"))
        )
    logging.info("%s: flash=%d static_ram=%d", name, text + data, data + bss)
    return row


def build_matrix(args: argparse.Namespace) -> list[Build]:
    """Choose four reference profiles or all 48 feature combinations."""
    configs = (list(itertools.product((0, 1), (4, 8, 12), (0, 1), (0, 1), (0, 1)))
               if args.matrix == "full" else
               [(m, w, f, f, f) for m in (0, 1) for w, f in ((4, 0), (12, 1))])
    lto = {"off": (0,), "on": (1,), "both": (0, 1)}[args.lto]
    return [Build(*c, opt, link) for c in configs
            for opt in dict.fromkeys(args.optimization or ["Oz"]) for link in lto]


def source_hashes() -> dict[str, str]:
    """Fingerprint actual inputs, including uncommitted edits."""
    files = sorted((ROOT / "src").glob("*.h")) + list(SOURCES) + [Path(__file__).resolve()]
    return {str(p.relative_to(ROOT)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in files}


def manifest(args: argparse.Namespace, tools: Tools, output: Path) -> dict[str, str]:
    """Save input hashes, tool versions and Git revision when available."""
    hashes = source_hashes()
    revision = None
    git = shutil.which("git")
    if git and (ROOT / ".git").exists():
        revision = run([git, "rev-parse", "HEAD"], ROOT, output / "tools.log").strip()
    metadata = {
        "git_revision": revision,
        "target": "arm-none-eabi/cortex-m0/thumb",
        "runtime": "benchmark-local EABI memclr; no startup or MCU linker script",
        "measurement": "Berkeley text+data and data+bss; no placement padding",
        "stack": "maximum individual static compiler frame before linking; no LTO report",
        "arguments": vars(args),
        "sha256": hashes,
        "tools": {key: {"path": value, "version": run([value, "--version"], output,
                   output / "tools.log")} for key, value in tools._asdict().items()},
    }
    (output / "manifest.json").write_text(json.dumps(metadata, indent=2) + "\n",
                                          encoding="utf-8")
    return hashes


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, help="New output directory")
    parser.add_argument("--matrix", choices=("profiles", "full"), default="profiles")
    parser.add_argument("--optimization", choices=("O2", "Os", "Oz"), action="append")
    parser.add_argument("--lto", choices=("off", "on", "both"), default="both")
    parser.add_argument("--jobs", type=int, default=2)
    for name in ("clang", "size", "nm", "ld.lld"):
        parser.add_argument("--" + ("lld" if name == "ld.lld" else name), default=name)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    logging.basicConfig(level=logging.INFO, format="%(levelname)s: %(message)s")
    try:
        tools = Tools(*(resolve_tool(getattr(args, key)) for key in Tools._fields))
        output = Path(args.output).resolve()
        output.mkdir(parents=True, exist_ok=False)
        hashes = manifest(args, tools, output)
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            rows = list(pool.map(lambda build: measure(build, tools, output),
                                 build_matrix(args)))
        if source_hashes() != hashes:
            raise RuntimeError("Benchmark inputs changed during measurement")
        with (output / "results.csv").open("w", newline="", encoding="utf-8") as stream:
            writer = csv.DictWriter(stream, fieldnames=COLUMNS)
            writer.writeheader()
            writer.writerows(rows)
        logging.info("Completed %d builds; results: %s", len(rows), output / "results.csv")
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        logging.error("Benchmark failed: %s", error)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
