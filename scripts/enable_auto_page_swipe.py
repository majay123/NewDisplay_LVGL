#!/usr/bin/env python3
"""Enable circular swipe navigation for auto_1..auto_5 without touching other page data."""

from __future__ import annotations

import argparse
import shutil
from pathlib import Path


def apply(project: Path, transition_ms: int = 260) -> list[Path]:
    if not 80 <= transition_ms <= 1000:
        raise ValueError("transition_ms must be from 80 to 1000")
    changed: list[Path] = []
    for index in range(1, 6):
        page = project / "pages" / f"auto_{index}.yaml"
        if not page.is_file():
            raise FileNotFoundError(f"missing page: {page}")
        text = page.read_text(encoding="utf-8")
        if "  swipe_navigation:\n" in text:
            continue
        left = f"auto_{1 if index == 5 else index + 1}"
        right = f"auto_{5 if index == 1 else index - 1}"
        marker = f'  reference_image: "artwork.page.auto_{index}"\n'
        if text.count(marker) != 1:
            raise ValueError(f"unexpected page format: {page}")
        block = (
            marker
            + "  swipe_navigation:\n"
            + f'    left: "{left}"\n'
            + f'    right: "{right}"\n'
            + f"    transition_ms: {transition_ms}\n"
        )
        backup = page.with_suffix(page.suffix + ".before-swipe.bak")
        if not backup.exists():
            shutil.copy2(page, backup)
        page.write_text(text.replace(marker, block), encoding="utf-8")
        changed.append(page)
    return changed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("project", type=Path)
    parser.add_argument("--transition-ms", type=int, default=260)
    args = parser.parse_args()
    changed = apply(args.project.expanduser().resolve(), args.transition_ms)
    for path in changed:
        print(path)
    print(f"updated={len(changed)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
