use serde::{Deserialize, Serialize};
use crate::core::{Board, Player};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub enum Regime {
    Race,
    Backgame,
    Contact,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub enum BoardClassification {
    Invalid,
    Terminal,
    Regime(Regime),
}

/// Mirrors canonical indices `i <-> 23 - i`, negates checker signs, and swaps bar/off.
pub fn swap_colors(board: &Board) -> Board {
    let mut swapped = Board::empty();
    for i in 0..24 {
        swapped.points[i] = -board.points[23 - i];
    }
    swapped.bar = [board.bar[1], board.bar[0]];
    swapped.off = [board.off[1], board.off[0]];
    swapped
}

/// Classifies a board strictly in priority order:
/// `Invalid` -> `Terminal` -> `Regime(Race)` -> `Regime(Backgame)` -> `Regime(Contact)`.
///
/// Note: `Board::is_valid()` verifies 15-checker conservation per player; it is not a full
/// reachability/legality proof of arbitrary constructed boards.
pub fn classify_board(board: &Board) -> BoardClassification {
    if !board.is_valid() {
        return BoardClassification::Invalid;
    }
    if board.is_game_over() {
        return BoardClassification::Terminal;
    }

    let max_white_idx: Option<i32> = if board.bar[0] > 0 {
        Some(24)
    } else {
        (0..24).rev().find(|&i| board.points[i] > 0).map(|i| i as i32)
    };

    let min_black_idx: Option<i32> = if board.bar[1] > 0 {
        Some(-1)
    } else {
        (0..24).find(|&i| board.points[i] < 0).map(|i| i as i32)
    };

    let (w_max, b_min) = match (max_white_idx, min_black_idx) {
        (Some(w), Some(b)) => (w, b),
        _ => return BoardClassification::Invalid,
    };

    if board.bar[0] == 0 && board.bar[1] == 0 && w_max < b_min {
        return BoardClassification::Regime(Regime::Race);
    }

    if is_heuristic_backgame(board) {
        return BoardClassification::Regime(Regime::Backgame);
    }

    BoardClassification::Regime(Regime::Contact)
}

fn is_heuristic_backgame(board: &Board) -> bool {
    for &p in &[Player::White, Player::Black] {
        let mut anchors = 0u32;
        for pt in 19..=24u8 {
            if board.relative_at(p, pt) >= 2 {
                anchors += 1;
            }
        }
        let mut deep_checkers = board.bar[p.index()] as u32;
        for pt in 13..=24u8 {
            let c = board.relative_at(p, pt);
            if c > 0 {
                deep_checkers += c as u32;
            }
        }
        let pip_deficit =
            (board.pip_count(p) as i32) - (board.pip_count(p.opponent()) as i32);

        if (anchors >= 2 && deep_checkers >= 4 && pip_deficit >= 20)
            || (anchors >= 1 && deep_checkers >= 4 && pip_deficit >= 35)
        {
            return true;
        }
    }
    false
}
