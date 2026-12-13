#!/usr/bin/env python3
"""Independent oracle for legal move boards and Tutor hit-risk counts.

The Rust example emits production legal boards plus its Tutor hit-risk count.
This module independently enumerates legal moves and derives hit rolls from
the resulting bar counts, then compares both outputs against the oracle.
The corpus includes standard, bar-entry, bear-off, single/multiple blot,
blocked-point, and prime-contact positions for both player orientations.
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
    if len(position_by_name) != 18:
        raise AssertionError(
            f"Reference corpus size changed unexpectedly: {len(position_by_name)} positions, expected 18"
        )
    expected_cases = len(position_by_name) * 36
    if len(fixture["results"]) != expected_cases:
        raise AssertionError(
            f"Fixture roll coverage is incomplete: {len(fixture['results'])} cases, "
            f"expected {expected_cases}"
        )
    checked = 0
    contact_hit_rolls = {}
    risk_hit_rolls = {name: 0 for name in position_by_name}
    for result in fixture["results"]:
        position = position_by_name[result["position"]]
        expected = reference_boards(position["board"], result["player"], *result["dice"])
        actual = {board_key(item) for item in result["boards"]}

        # Ensure the contact fixtures exercise hits and blocked points rather
        # than merely comparing two generators on an unchallenging position.
        if result["position"].startswith("contact-blot-") and result["dice"] == [6, 1]:
            opponent_bar = 1 if result["player"] == "White" else 0
            if not any(board[1][opponent_bar] > 0 for board in expected):
                raise AssertionError(f"Hit fixture did not produce a hit: {result['position']}")
        if result["position"].startswith("contact-block-") and result["dice"] == [6, 1]:
            opponent_bar = 1 if result["player"] == "White" else 0
            if any(board[1][opponent_bar] > 0 for board in expected):
                raise AssertionError(f"Blocked-point fixture unexpectedly allowed a hit: {result['position']}")
        if result["position"].startswith("bar-blot-") and result["dice"] == [1, 6]:
            opponent_bar = 1 if result["player"] == "White" else 0
            if not any(board[1][opponent_bar] > 0 for board in expected):
                raise AssertionError(f"Bar-entry blot was not hit: {result['position']}")
        if result["position"].startswith("bar-blocked-") and result["dice"] == [1, 2]:
            if any(board_key(board) != board_key(position["board"]) for board in result["boards"]):
                raise AssertionError(f"Blocked bar entries should force a pass: {result['position']}")
            if any(board != board_key(position["board"]) for board in expected):
                raise AssertionError(f"Oracle allowed a move with both bar entries blocked: {result['position']}")
        if expected != actual:
            print(f"Mismatch: {result['position']} {result['player']} dice={result['dice']}")
            print(f"  Rust only: {len(actual - expected)}")
            print(f"  Oracle only: {len(expected - actual)}")
            return 1

        # Tutor risk is the number of ordered rolls where at least one legal
        # opponent sequence hits this player's blot at any step. A hit moves
        # one of this player's checkers to their bar and remains visible in
        # every final board, so this oracle needs no Rust feature logic.
        risk_attacker = "Black" if result["player"] == "White" else "White"
        risk_expected = reference_boards(
            position["board"], risk_attacker, *result["dice"]
        )
        own_bar = 0 if result["player"] == "White" else 1
        starting_bar = position["board"]["bar"][own_bar]
        if any(board[1][own_bar] > starting_bar for board in risk_expected):
            risk_hit_rolls[result["position"]] += 1

        if result["position"].startswith(("contact-blot-", "contact-block-")):
            opponent_bar = 1 if result["player"] == "White" else 0
            can_hit = any(board[1][opponent_bar] > 0 for board in expected)
            key = (result["position"], result["player"])
            contact_hit_rolls[key] = contact_hit_rolls.get(key, 0) + int(can_hit)
        checked += 1

    # A single checker on point 13 can hit the blot on point 7 with any roll
    # containing a six (11 outcomes), any ordered roll totaling six (5), or
    # double twos (one outcome, using three of the four dice): 17/36 total.
    # Two checkers on point 7 block that landing point for every roll.
    for (position_name, player), hit_rolls in contact_hit_rolls.items():
        expected_hits = 17 if position_name.startswith("contact-blot-") else 0
        if hit_rolls != expected_hits:
            raise AssertionError(
                f"Unexpected contact hit coverage for {position_name}/{player}: "
                f"{hit_rolls}/36 rolls, expected {expected_hits}/36"
            )

    for name, position in position_by_name.items():
        expected_hits = position["risk"]["total_hit_shots"]
        actual_hits = risk_hit_rolls[name]
        if actual_hits != expected_hits:
            raise AssertionError(
                f"Tutor hit-risk mismatch for {name}: oracle={actual_hits}/36, "
                f"Rust={expected_hits}/36"
            )

    print(f"Independent move-generation and Tutor hit-risk oracle passed: "
          f"{checked} position/side/roll cases across {len(position_by_name)} positions; "
          f"{len(position_by_name)} independent risk totals matched; single-blot contact "
          f"coverage verified at 17/36 and blocked-point coverage at 0/36; "
          f"bar-entry hits and forced passes verified.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
