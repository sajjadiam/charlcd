"""Build and audit both CharLCD HTML references with a pinned CSS theme."""
from __future__ import annotations

import hashlib
import subprocess
import sys
from pathlib import Path
from urllib.request import urlopen

THEME_REV = "46483f1e5a70ffb9ecd3b82d0a1cd1b24edf13da"  # v2.5.0
THEME_URL = f"https://raw.githubusercontent.com/jothepro/doxygen-awesome-css/{THEME_REV}"
ASSETS = (
    ("doxygen-awesome.css", "doxygen-awesome.css",
     "665f73347a15156b7d13e1ca797fcf0977c21eb8"),
    ("LICENSE", "doxygen-awesome-license.txt",
     "8bf804a2a6098284e6342167b72500a67e317948"),
)
OUTPUT = Path("build/doxygen-themed")
MAX_ASSET_BYTES = 1024 * 1024


def blob_sha(data: bytes) -> str:
    """Compute the Git blob ID for an upstream asset."""
    header = f"blob {len(data)}\0".encode("ascii")
    return hashlib.sha1(header + data, usedforsecurity=False).hexdigest()


def prepare_theme(root: Path) -> None:
    """Download and verify assets, or reuse an already verified local cache."""
    cache = root / OUTPUT / "_theme"
    cache.mkdir(parents=True, exist_ok=True)
    for source, name, expected in ASSETS:
        target = cache / name
        if target.is_file() and blob_sha(target.read_bytes()) == expected:
            continue
        with urlopen(f"{THEME_URL}/{source}", timeout=30) as response:
            data = response.read(MAX_ASSET_BYTES + 1)
        if len(data) > MAX_ASSET_BYTES or blob_sha(data) != expected:
            raise ValueError(f"Unexpected upstream asset content: {source}")
        target.write_bytes(data)


def build_profile(root: Path, profile: str, config: str) -> None:
    """Extend the existing profile without changing its API configuration."""
    destination = OUTPUT / profile
    (root / destination).mkdir(parents=True, exist_ok=True)
    theme = (OUTPUT / "_theme").as_posix()
    overrides = (
        f"@INCLUDE = {config}\n"
        f"OUTPUT_DIRECTORY = {destination.as_posix()}\n"
        "HTML_COLORSTYLE = LIGHT\n"
        "DISABLE_INDEX = NO\n"
        "FULL_SIDEBAR = NO\n"
        f"HTML_EXTRA_STYLESHEET = {theme}/doxygen-awesome.css\n"
        f"HTML_EXTRA_FILES = {theme}/doxygen-awesome-license.txt\n"
    )
    print(f"Building {profile} documentation", flush=True)
    subprocess.run(["doxygen", "-"], input=overrides, text=True,
                   cwd=root, check=True)
    html = root / destination / "html"
    for _, name, expected in ASSETS:
        if blob_sha((html / name).read_bytes()) != expected:
            raise ValueError(f"Unexpected published asset: {html / name}")
    if not (html / "index.html").is_file():
        raise ValueError(f"Missing documentation entry point: {html}")


def main() -> int:
    root = Path(__file__).resolve().parent
    try:
        prepare_theme(root)
        build_profile(root, "blocking", "Doxyfile.blocking")
        build_profile(root, "nonblocking", "Doxyfile")
        subprocess.run([sys.executable, "check_doxygen_api.py", "--root",
                        OUTPUT.as_posix()], cwd=root, check=True)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        print(f"Documentation build failed: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
