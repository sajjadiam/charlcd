"""Audit the exported controller and parallel API in both Doxygen HTML profiles."""
from __future__ import annotations

import argparse
import re
from html.parser import HTMLParser
from pathlib import Path

CORE_COMMON = frozenset({
    "charlcd_timing_set_defaults", "charlcd_geometry_set_default",
    "charlcd_create", "charlcd_init", "charlcd_recover", "charlcd_abort",
    "charlcd_disable", "charlcd_deinit", "charlcd_clear", "charlcd_home",
    "charlcd_set_cursor", "charlcd_write_char", "charlcd_write_buffer",
    "charlcd_write_line", "charlcd_write_wrap", "charlcd_set_display_state",
    "charlcd_create_char", "charlcd_set_backlight", "charlcd_update_frame",
    "charlcd_get_state", "charlcd_get_display_state",
})
CORE_ASYNC = frozenset({
    "charlcd_get_operation", "charlcd_get_operation_state",
    "charlcd_get_last_status", "charlcd_is_busy", "charlcd_process",
})
PARALLEL = frozenset({
    "charlcd_parallel_timing_set_defaults", "charlcd_parallel_create",
})


class FunctionTitles(HTMLParser):
    """Extract documented function titles, not arbitrary text references."""

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.capturing = False
        self.parts: list[str] = []
        self.names: list[str] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        if tag == "h2" and "memtitle" in (dict(attrs).get("class") or "").split():
            self.capturing = True
            self.parts.clear()

    def handle_data(self, data: str) -> None:
        if self.capturing:
            self.parts.append(data)

    def handle_endtag(self, tag: str) -> None:
        if tag == "h2" and self.capturing:
            title = "".join(self.parts)
            match = re.search(r"\b(charlcd_\w+)\s*\(\s*\)\s*$", title)
            if match:
                self.names.append(match.group(1))
            self.capturing = False


def check(path: Path, expected: frozenset[str]) -> bool:
    try:
        parser = FunctionTitles()
        parser.feed(path.read_text(encoding="utf-8"))
        parser.close()
    except (OSError, UnicodeError) as exc:
        print(f"FAIL {path}: {exc}")
        return False
    actual = set(parser.names)
    missing, unexpected = expected - actual, actual - expected
    duplicate = len(parser.names) != len(actual)
    passed = not (missing or unexpected or duplicate)
    print(f"{'PASS' if passed else 'FAIL'} {path}: "
          f"{len(actual & expected)}/{len(expected)} expected functions")
    if missing:
        print("  Missing: " + ", ".join(sorted(missing)))
    if unexpected:
        print("  Unexpected: " + ", ".join(sorted(unexpected)))
    if duplicate:
        print("  Duplicate function titles detected")
    return passed


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path("build/doxygen"))
    args = parser.parse_args()
    results = []
    for profile, core in (("blocking", CORE_COMMON),
                          ("nonblocking", CORE_COMMON | CORE_ASYNC)):
        html = args.root / profile / "html"
        results.append(check(html / "charlcd_8h.html", core))
        results.append(check(html / "charlcd__parallel_8h.html", PARALLEL))
    print("API audit: " + ("PASS" if all(results) else "FAIL"))
    return 0 if all(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
