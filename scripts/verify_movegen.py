#!/usr/bin/env python3
"""Independent reference oracle for all 36 ordered dice rolls on curated positions.

The Rust example emits the production move generator's resulting boards. This
module independently enumerates legal checker steps and compares final boards,
not move notation, so equivalent step orders are treated as the same result.
"""
from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
CARGO = ROOT / "src-tauri" / "Cargo.toml"


def relative(board: dict[str, Any], player: str, point: int) -> int:
    index = point - 1 if player == "White" else 24 - point
    value = board["points"][index]
    return value if player == "White" else -value


def set_relative(board: dict[str, Any], player: str, point: int, value: int) -> None:
    index = point - 1 if player == "White" else 24 - point
    board["points"][index] = value if player == "White" else -value


def clone(board: dict[str, Any]) -> dict[str, Any]:
    return {"points": list(board["points"]), "bar": list(board["bar"]), "off": list(board["off"])}


def can_bear_off(board: dict[str, Any], player: str) -> bool:
    idx = 0 if player == "White" else 1
    return board["bar"][idx] == 0 and all(relative(board, player, p) <= 0 for p in range(7, 25))


def highest_home(board: dict[str, Any], player: str) -> int:
    return next((p for p in range(6, 0, -1) if relative(board, player, p) > 0), 0)


def apply_step(board: dict[str, Any], player: str, source: int, die: int):
    own = 0 if player == "White" else 1
    opponent = 1 - own
    if board["bar"][own] and source != 25:
        return None

    if source == 25:
        if board["bar"][own] == 0:
            return None
        target = 25 - die
    elif 1 <= source <= 24 and relative(board, player, source) > 0:
        target = source - die if source > die else 0
    else:
        return None

    if target:
        target_count = relative(board, player, target)
        if target_count <= -2:
            return None
        nxt = clone(board)
        if source == 25:
            nxt["bar"][own] -= 1
        else:
            set_relative(nxt, player, source, relative(nxt, player, source) - 1)
        hit = target_count == -1
        if hit:
            nxt["bar"][opponent] += 1
            set_relative(nxt, player, target, 1)
        else:
            set_relative(nxt, player, target, target_count + 1)
        return nxt

    if not can_bear_off(board, player):
        return None
    if source < die and highest_home(board, player) > source:
        return None
    nxt = clone(board)
    set_relative(nxt, player, source, relative(nxt, player, source) - 1)
    nxt["off"][own] += 1
    return nxt


def board_key(board: dict[str, Any]) -> tuple:
    return tuple(board["points"]), tuple(board["bar"]), tuple(board["off"])


def enumerate_order(board, player, dice_order):
    outcomes = []

    def visit(current, index, used_die):
        if index >= len(dice_order) or current["off"][0] == 15 or current["off"][1] == 15:
            outcomes.append((current, used_die))
            return
        die = dice_order[index]
        sources = [25] if current["bar"][0 if player == "White" else 1] else range(24, 0, -1)
        moved = False
        for source in sources:
            nxt = apply_step(current, player, source, die)
            if nxt is not None:
                moved = True
                visit(nxt, index + 1, die if used_die is None else used_die)
        if not moved:
            outcomes.append((current, used_die))

    visit(clone(board), 0, None)
    return outcomes


def reference_boards(board, player, d1, d2):
    if d1 == d2:
        raw = enumerate_order(board, player, [d1] * 4)
    else:
        raw = enumerate_order(board, player, [d1, d2]) + enumerate_order(board, player, [d2, d1])
    max_steps = max((0 if used is None else 1) for _, used in raw)
    # The fixture positions are designed so that a turn's result is checked
    # against the full maximum-dice rule below; derive actual step count via
    # the number of checkers transferred from their starting locations.
    # Enumerator returns an explicit count in the detailed form below.
    return raw


def enumerate_order_detailed(board, player, dice_order):
    results = []

    def visit(current, index, steps, first_die):
        if index >= len(dice_order) or current["off"][0] == 15 or current["off"][1] == 15:
            results.append((current, steps, first_die))
            return
        die = dice_order[index]
        sources = [25] if current["bar"][0 if player == "White" else 1] else range(24, 0, -1)
        moved = False
        for source in sources:
            nxt = apply_step(current, player, source, die)
            if nxt is not None:
                moved = True
                visit(nxt, index + 1, steps + 1, die if first_die is None else first_die)
        if not moved:
            results.append((current, steps, first_die))

    visit(clone(board), 0, 0, None)
    return results


def reference_boards(board, player, d1, d2):
    if d1 == d2:
        raw = enumerate_order_detailed(board, player, [d1] * 4)
    else:
        raw = enumerate_order_detailed(board, player, [d1, d2]) + enumerate_order_detailed(board, player, [d2, d1])
    max_steps = max(item[1] for item in raw)
    filtered = [item for item in raw if item[1] == max_steps]
    if d1 != d2 and max_steps == 1:
        high = max(d1, d2)
        high_results = [item for item in filtered if item[2] == high]
        if high_results:
            filtered = high_results
    return {board_key(item[0]) for item in filtered}


def main():
    proc = subprocess.run(
        ["cargo", "run", "--quiet", "--manifest-path", str(CARGO), "--example", "movegen_fixture"],
        cwd=ROOT,
        text=True,
        capture_output=True,
        check=False,
    )
    if proc.returncode:
        sys.stderr.write(proc.stderr)
        return proc.returncode
    fixture = json.loads(proc.stdout)
    position_by_name = {item["name"]: item for item in fixture["positions"]}
    checked = 0
    for result in fixture["results"]:
        position = position_by_name[result["position"]]
        expected = reference_boards(position["board"], result["player"], *result["dice"])
        actual = {board_key(item) for item in result["boards"]}
        if expected != actual:
            print(f"Mismatch: {result['position']} {result['player']} dice={result['dice']}")
            print(f"  Rust only: {len(actual - expected)}")
            print(f"  Oracle only: {len(expected - actual)}")
            return 1
        checked += 1
    print(f"Independent move-generation oracle passed: {checked} position/side/roll cases ({checked * 1} ordered roll cases).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
