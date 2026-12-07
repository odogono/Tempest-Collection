#!/usr/bin/env python3
"""Deterministic repository hygiene checks for Tempest Collection (macOS fork).

Checks:
1. Unique 4-digit numeric prefixes in docs/adr/ (prevents ADR number collisions).
2. Valid git format-patch structure and unique prefixes in third_party/patches/*/*.patch.
3. No unresolved git merge conflict markers in tracked text files.
"""

from __future__ import annotations

import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

ADR_RE = re.compile(r"^(\d{4})-.+\.md$")
PATCH_RE = re.compile(r"^(\d{4})-.+\.patch$")
FROM_RE = re.compile(r"^From [0-9a-f]{40} ")
CONFLICT_START_RE = re.compile(r"^<{7} ")
CONFLICT_MID_RE = re.compile(r"^={7}$")
CONFLICT_END_RE = re.compile(r"^>{7} ")

BINARY_SUFFIXES = {
    ".png", ".jpg", ".jpeg", ".bmp", ".ico", ".icns", ".wav", ".ogg", ".mp3",
    ".ttf", ".otf", ".zip", ".dmg", ".dylib", ".dll", ".so", ".a", ".lib",
    ".exe", ".bin", ".jag", ".nuz", ".iso", ".pup", ".pkg", ".rif",
}


def check_adrs() -> list[str]:
    errors: list[str] = []
    adr_dir = ROOT / "docs" / "adr"
    if not adr_dir.is_dir():
        return errors
    seen: dict[str, str] = {}
    for path in sorted(adr_dir.iterdir()):
        if not path.is_file() or path.suffix != ".md":
            continue
        m = ADR_RE.match(path.name)
        if not m:
            errors.append(f"docs/adr/{path.name}: expected NNNN-slug.md filename")
            continue
        num = m.group(1)
        if num in seen:
            errors.append(
                f"docs/adr/{path.name}: duplicate ADR number {num} (already used by {seen[num]})"
            )
        else:
            seen[num] = path.name
    return errors


def check_patches() -> list[str]:
    errors: list[str] = []
    patches_root = ROOT / "third_party" / "patches"
    if not patches_root.is_dir():
        return errors
    for core_dir in sorted(p for p in patches_root.iterdir() if p.is_dir()):
        seen: dict[str, str] = {}
        for patch in sorted(core_dir.glob("*.patch")):
            rel = patch.relative_to(ROOT).as_posix()
            m = PATCH_RE.match(patch.name)
            if not m:
                errors.append(f"{rel}: expected NNNN-slug.patch filename")
                continue
            num = m.group(1)
            if num in seen:
                errors.append(
                    f"{rel}: duplicate patch number {num} in {core_dir.name} (already used by {seen[num]})"
                )
            else:
                seen[num] = patch.name

            text = patch.read_text(encoding="utf-8", errors="replace")
            lines = text.splitlines()
            if not lines or not FROM_RE.match(lines[0]):
                errors.append(f"{rel}: missing 'From <40-hex>' git format-patch header on line 1")
            if not any(line.startswith("Date: ") for line in lines[:20]):
                errors.append(f"{rel}: missing 'Date:' header")
            if not any(line.startswith("Subject: ") for line in lines[:20]):
                errors.append(f"{rel}: missing 'Subject:' header")

            # Every 'diff --git' block should carry a git metadata line (catches hand-edited patches).
            diff_indices = [i for i, line in enumerate(lines) if line.startswith("diff --git ")]
            if not diff_indices:
                errors.append(f"{rel}: no 'diff --git' hunks found")
            for idx in diff_indices:
                window = lines[idx + 1 : idx + 6]
                if not any(
                    w.startswith((
                        "index ",
                        "new file mode ",
                        "deleted file mode ",
                        "old mode ",
                        "new mode ",
                        "similarity index ",
                        "rename from ",
                    ))
                    for w in window
                ):
                    errors.append(
                        f"{rel}:{idx + 1}: 'diff --git' block missing git format-patch metadata (regenerate with git format-patch)"
                    )
                    break
    return errors


def check_conflict_markers() -> list[str]:
    errors: list[str] = []
    try:
        out = subprocess.check_output(
            ["git", "-C", str(ROOT), "ls-files", "-z"],
            stderr=subprocess.DEVNULL,
        )
    except (subprocess.CalledProcessError, FileNotFoundError):
        return errors

    for raw in out.split(b"\0"):
        if not raw:
            continue
        rel = raw.decode("utf-8", errors="replace")
        if rel.startswith("third_party/patches/"):
            continue
        path = ROOT / rel
        if not path.is_file() or path.suffix.lower() in BINARY_SUFFIXES:
            continue
        try:
            data = path.read_bytes()
        except OSError:
            continue
        if b"\0" in data[:4096]:
            continue
        lines = data.decode("utf-8", errors="replace").splitlines()
        in_conflict = False
        saw_mid = False
        start_line = 0
        for lineno, line in enumerate(lines, 1):
            if not in_conflict and CONFLICT_START_RE.match(line):
                in_conflict = True
                saw_mid = False
                start_line = lineno
            elif in_conflict and not saw_mid and CONFLICT_MID_RE.match(line):
                saw_mid = True
            elif in_conflict and saw_mid and CONFLICT_END_RE.match(line):
                errors.append(f"{rel}:{start_line}: unresolved git merge conflict markers")
                in_conflict = False
                saw_mid = False
    return errors


def main() -> int:
    errors = []
    errors.extend(check_adrs())
    errors.extend(check_patches())
    errors.extend(check_conflict_markers())
    if errors:
        print("FAIL: repository hygiene checks failed:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1
    print("OK: repository hygiene checks passed (ADRs, patches, conflict markers)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
