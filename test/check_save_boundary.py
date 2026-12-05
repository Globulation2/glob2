#!/usr/bin/env python3
"""Fail the build when a save-file boundary regresses.

The map and saved-game readers are the path a hosted room uses to run code on
every joiner. These checks keep the gates that close that path from being
edited back out:

- USL file load stays off unless a caller opts in
- saved AI ids stop at the last real controller
- script token reads go through Story::at
- script dispatch does not call a member pointer after a bare assert
- QuickJS bytecode is not loaded from a file
- every production map/save entry point arms validateUntrusted
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

STORY_FILES = (
    "src/scripting/sgsl/StoryExecute.cpp",
    "src/scripting/sgsl/StoryActions.cpp",
    "src/scripting/sgsl/StoryConditions.cpp",
)
ENTRY_POINTS = (
    "src/hud/GameGUIPersistence.cpp",
    "src/engine/EngineLoaders.cpp",
    "src/app/Glob2.cpp",
    "src/app/cli/MapCommand.cpp",
)


def javascript_id(text: str) -> int | None:
    match = re.search(r"JAVASCRIPT\s*=\s*(\d+)", text)
    return int(match.group(1)) if match else None


def saved_ai_limit(text: str) -> int | None:
    match = re.search(r"MaxSavedAIImplementation\s*=\s*(\d+)", text)
    return int(match.group(1)) if match else None


def story_index_violations(text: str) -> list[str]:
    bad = []
    for number, line in enumerate(text.splitlines(), 1):
        if "line[" not in line:
            continue
        if re.search(r"return\s+line\[", line):
            continue
        bad.append(f"{number}: {line.strip()}")
    return bad


def bare_member_call(text: str) -> bool:
    """True when a member-pointer call is guarded only by assert, or not at all."""
    for match in re.finditer(r"\(this->\*", text):
        window = text[max(0, match.start() - 500):match.start()]
        window = re.sub(r"assert\s*\([^;]*\)\s*;", "", window)
        if "end()" not in window:
            return True
    return False


def bytecode_load(text: str) -> bool:
    return "JS_READ_OBJ_BYTECODE" in text or "JS_ReadObject" in text


def problems(root: Path = ROOT) -> list[str]:
    found = []
    usl = (root / "libs/usl/src/usl.h").read_text()
    if "allowFileLoading = false" not in usl:
        found.append("libs/usl/src/usl.h: file load must stay off by default")
    ai = javascript_id((root / "src/common/AIImplementationId.h").read_text())
    limit = saved_ai_limit((root / "libs/gag/include/BinaryStream.h").read_text())
    if ai is None or limit is None or ai != limit:
        found.append(
            f"saved AI id limit {limit} does not match AI::JAVASCRIPT {ai}"
        )
    for relative in STORY_FILES:
        for line in story_index_violations((root / relative).read_text()):
            found.append(f"{relative}: token read bypasses Story::at: {line}")
    dispatch = (root / "src/scripting/sgsl/StoryExecute.cpp").read_text()
    parser = (root / "src/scripting/sgsl/Parser.cpp").read_text()
    if bare_member_call(dispatch) or bare_member_call(parser):
        found.append("SGSL calls a member pointer without an end() check")
    for path in (root / "src").rglob("*.cpp"):
        if "third_party" in path.parts:
            continue
        if bytecode_load(path.read_text(errors="ignore")):
            found.append(f"{path.relative_to(root)}: loads QuickJS bytecode")
    for path in (root / "src").rglob("*.h"):
        if bytecode_load(path.read_text(errors="ignore")):
            found.append(f"{path.relative_to(root)}: loads QuickJS bytecode")
    for relative in ENTRY_POINTS:
        if "validateUntrusted" not in (root / relative).read_text():
            found.append(f"{relative}: map/save load does not arm validateUntrusted")
    return found


def main() -> int:
    found = problems()
    if found:
        print("save-boundary check failed:", file=sys.stderr)
        for item in found:
            print(f"  {item}", file=sys.stderr)
        return 1
    print(f"save-boundary check passed ({len(ENTRY_POINTS)} entry points)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
