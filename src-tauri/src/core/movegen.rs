use std::collections::HashSet;
use serde::{Deserialize, Serialize};
use super::board::{Board, Player};
use super::dice::DiceRoll;

/// A single checker step in player-relative coordinates:
/// `from`: 25 = bar, 1..=24 = board point
/// `to`: 1..=24 = board point, 0 = bear off
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub struct CheckerStep {
    pub from: u8,
    pub to: u8,
    pub hit: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct MoveSequence {
    pub steps: Vec<CheckerStep>,
    pub resulting_board: Board,
}

/// Applies a single die value `die` (1..=6) from `from` (25 = bar, 1..=24 = point).
/// Returns `None` if the step is illegal.
pub fn try_apply_step(board: &Board, player: Player, from: u8, die: u8) -> Option<(Board, CheckerStep)> {
    // DiceRoll fields are public and can be constructed without DiceRoll::new.
    // Never allow zero-pip no-op moves or out-of-range bar-entry arithmetic.
    if !(1..=6).contains(&die) || !board.is_valid() || board.is_game_over() {
        return None;
    }
    let p_idx = player.index();
    let opp_idx = player.opponent().index();

    // Must enter from bar if any checker is on bar
    if board.bar[p_idx] > 0 && from != 25 {
        return None;
    }

    if from == 25 {
        if board.bar[p_idx] == 0 {
            return None;
        }
        let target = 25 - die; // 24 down to 19
        let target_val = board.relative_at(player, target);
        if target_val <= -2 {
            return None;
        }
        let mut next = board.clone();
        next.bar[p_idx] -= 1;
        let hit = if target_val == -1 {
            next.set_relative_at(player, target, 1);
            next.bar[opp_idx] += 1;
            true
        } else {
            next.set_relative_at(player, target, target_val + 1);
            false
        };
        return Some((next, CheckerStep { from: 25, to: target, hit }));
    }

    if !(1..=24).contains(&from) || board.relative_at(player, from) <= 0 {
        return None;
    }

    if from > die {
        let target = from - die;
        let target_val = board.relative_at(player, target);
        if target_val <= -2 {
            return None;
        }
        let mut next = board.clone();
        next.set_relative_at(player, from, next.relative_at(player, from) - 1);
        let hit = if target_val == -1 {
            next.set_relative_at(player, target, 1);
            next.bar[opp_idx] += 1;
            true
        } else {
            next.set_relative_at(player, target, target_val + 1);
            false
        };
        return Some((next, CheckerStep { from, to: target, hit }));
    }

    // Bear-off attempt (from <= die)
    if !board.can_bear_off(player) {
        return None;
    }
    if from < die && board.highest_home_point(player) > from {
        return None;
    }

    let mut next = board.clone();
    next.set_relative_at(player, from, next.relative_at(player, from) - 1);
    next.off[p_idx] += 1;
    Some((next, CheckerStep { from, to: 0, hit: false }))
}

fn collect_moves_for_order(
    board: &Board,
    player: Player,
    dice_order: &[u8],
    idx: usize,
    current_steps: &mut Vec<CheckerStep>,
    results: &mut Vec<(Vec<CheckerStep>, Board)>,
) {
    if idx >= dice_order.len() || board.is_game_over() {
        results.push((current_steps.clone(), board.clone()));
        return;
    }

    let die = dice_order[idx];
    let mut moved = false;

    if board.bar[player.index()] > 0 {
        if let Some((next_board, step)) = try_apply_step(board, player, 25, die) {
            moved = true;
            current_steps.push(step);
            collect_moves_for_order(&next_board, player, dice_order, idx + 1, current_steps, results);
            current_steps.pop();
        }
    } else {
        for from in (1..=24u8).rev() {
            if board.relative_at(player, from) > 0 {
                if let Some((next_board, step)) = try_apply_step(board, player, from, die) {
                    moved = true;
                    current_steps.push(step);
                    collect_moves_for_order(&next_board, player, dice_order, idx + 1, current_steps, results);
                    current_steps.pop();
                }
            }
        }
    }

    if !moved {
        results.push((current_steps.clone(), board.clone()));
    }
}

/// Generates all distinct legal move sequences for `player` given `dice`,
/// enforcing the maximum-dice rule, higher-die rule, and deduplicating identical resulting boards.
pub fn generate_legal_moves(board: &Board, player: Player, dice: DiceRoll) -> Vec<MoveSequence> {
    // DiceRoll's public fields permit bypassing its validating constructor.
    if !(1..=6).contains(&dice.d1)
        || !(1..=6).contains(&dice.d2)
        || !board.is_valid()
        || board.is_game_over()
    {
        return Vec::new();
    }
    let mut raw: Vec<(Vec<CheckerStep>, Board)> = Vec::new();
    let mut steps = Vec::new();

    if dice.is_double() {
        let order = [dice.d1, dice.d1, dice.d1, dice.d1];
        collect_moves_for_order(board, player, &order, 0, &mut steps, &mut raw);
    } else {
        let order1 = [dice.d1, dice.d2];
        let order2 = [dice.d2, dice.d1];
        collect_moves_for_order(board, player, &order1, 0, &mut steps, &mut raw);
        collect_moves_for_order(board, player, &order2, 0, &mut steps, &mut raw);
    }

    let max_len = raw.iter().map(|(s, _)| s.len()).max().unwrap_or(0);
    let mut filtered: Vec<(Vec<CheckerStep>, Board)> = raw
        .into_iter()
        .filter(|(s, _)| s.len() == max_len)
        .collect();

    // If non-double and only 1 die can be used, must use the higher die if possible
    if !dice.is_double() && max_len == 1 {
        let high = dice.d1.max(dice.d2);
        let has_high = filtered.iter().any(|(s, _)| {
            let st = s[0];
            if st.to == 0 {
                st.from == high || (st.from < high && board.highest_home_point(player) == st.from)
            } else {
                st.from - st.to == high
            }
        });
        if has_high {
            filtered.retain(|(s, _)| {
                let st = s[0];
                if st.to == 0 {
                    st.from == high
                        || (st.from < high && board.highest_home_point(player) == st.from)
                } else {
                    st.from - st.to == high
                }
            });
        }
    }

    let mut seen_boards = HashSet::new();
    let mut unique = Vec::new();
    for (s, b) in filtered {
        if seen_boards.insert(b.clone()) {
            unique.push(MoveSequence {
                steps: s,
                resulting_board: b,
            });
        }
    }

    unique
}

/// Validates a staged, incomplete checker move as a prefix that can still
/// reach one of the authoritative legal resulting boards. This is used when
/// restoring autosaved in-progress turns; unlike a committed move, a prefix
/// is not required to consume every playable die yet.
pub fn is_valid_partial_step_sequence(
    board: &Board,
    player: Player,
    roll: DiceRoll,
    pending_steps: &[CheckerStep],
) -> bool {
    if !board.is_valid()
        || !(1..=6).contains(&roll.d1)
        || !(1..=6).contains(&roll.d2)
    {
        return false;
    }
    if pending_steps.is_empty() {
        return true;
    }

    let legal = generate_legal_moves(board, player, roll);
    let Some(target_len) = legal.first().map(|sequence| sequence.steps.len()) else {
        return false;
    };
    if pending_steps.len() > target_len {
        return false;
    }

    fn can_reach_legal_board(
        current: &Board,
        player: Player,
        remaining_dice: &[u8],
        steps_remaining: usize,
        legal: &[MoveSequence],
    ) -> bool {
        if steps_remaining == 0 {
            return legal.iter().any(|sequence| sequence.resulting_board == *current);
        }
        if remaining_dice.len() < steps_remaining {
            return false;
        }

        let mut tried_dice = HashSet::new();
        for (index, die) in remaining_dice.iter().copied().enumerate() {
            if !tried_dice.insert(die) {
                continue;
            }
            let mut next_dice = remaining_dice.to_vec();
            next_dice.remove(index);
            for from in 1..=25 {
                if let Some((next_board, _)) = try_apply_step(current, player, from, die) {
                    if can_reach_legal_board(
                        &next_board,
                        player,
                        &next_dice,
                        steps_remaining - 1,
                        legal,
                    ) {
                        return true;
                    }
                }
            }
        }
        false
    }

    fn match_pending_prefix(
        current: &Board,
        player: Player,
        remaining_dice: &[u8],
        pending_steps: &[CheckerStep],
        pending_index: usize,
        target_len: usize,
        legal: &[MoveSequence],
    ) -> bool {
        if pending_index == pending_steps.len() {
            return can_reach_legal_board(
                current,
                player,
                remaining_dice,
                target_len - pending_index,
                legal,
            );
        }

        let expected = pending_steps[pending_index];
        let mut tried_dice = HashSet::new();
        for (index, die) in remaining_dice.iter().copied().enumerate() {
            if !tried_dice.insert(die) {
                continue;
            }
            if let Some((next_board, applied)) = try_apply_step(current, player, expected.from, die) {
                if applied.to != expected.to || applied.hit != expected.hit {
                    continue;
                }
                let mut next_dice = remaining_dice.to_vec();
                next_dice.remove(index);
                if match_pending_prefix(
                    &next_board,
                    player,
                    &next_dice,
                    pending_steps,
                    pending_index + 1,
                    target_len,
                    legal,
                ) {
                    return true;
                }
            }
        }
        false
    }

    match_pending_prefix(
        board,
        player,
        &roll.pips(),
        pending_steps,
        0,
        target_len,
        &legal,
    )
}

/// Validates a user-submitted `steps` sequence against `roll` and the authoritative
/// `generate_legal_moves` resulting boards. Accepts any legal die/step ordering that
/// reaches a legal resulting board (even if `generate_legal_moves` deduplicated an
/// alternative step order with the same resulting board).
pub fn validate_and_apply_step_sequence(
    board: &Board,
    player: Player,
    roll: DiceRoll,
    steps: &[CheckerStep],
) -> Option<Board> {
    let legal = generate_legal_moves(board, player, roll);
    if steps.is_empty() {
        return legal
            .into_iter()
            .find(|seq| seq.steps.is_empty())
            .map(|seq| seq.resulting_board);
    }

    // A checker step can sometimes be made with either die (for example,
    // bearing off from point 1 with a 1-2 roll). Do not greedily consume the
    // first matching die: a later step may require that die while the first
    // step must use the other one. Backtrack over die assignments and accept
    // only a complete sequence that reaches an authoritative legal board.
    fn apply_with_remaining_dice(
        current: &Board,
        player: Player,
        steps: &[CheckerStep],
        step_index: usize,
        available_dice: &[u8],
        legal: &[MoveSequence],
    ) -> Option<Board> {
        if step_index == steps.len() {
            return legal
                .iter()
                .any(|sequence| sequence.resulting_board == *current)
                .then(|| current.clone());
        }

        let expected = steps[step_index];
        let mut tried_dice = HashSet::new();
        for (index, die) in available_dice.iter().copied().enumerate() {
            if !tried_dice.insert(die) {
                continue;
            }
            let Some((next_board, applied)) =
                try_apply_step(current, player, expected.from, die)
            else {
                continue;
            };
            if applied.to != expected.to || applied.hit != expected.hit {
                continue;
            }

            let mut remaining = available_dice.to_vec();
            remaining.remove(index);
            if let Some(result) = apply_with_remaining_dice(
                &next_board,
                player,
                steps,
                step_index + 1,
                &remaining,
                legal,
            ) {
                return Some(result);
            }
        }
        None
    }

    apply_with_remaining_dice(board, player, steps, 0, &roll.pips(), &legal)
}


#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn single_step_rejects_an_already_finished_checker_position() {
        let mut board = Board::empty();
        board.off[Player::White.index()] = 15;
        board.off[Player::Black.index()] = 14;
        board.set_relative_at(Player::Black, 1, 1);
        assert!(board.is_valid());
        assert!(board.is_game_over());

        assert!(try_apply_step(&board, Player::Black, 1, 1).is_none());
        assert!(generate_legal_moves(&board, Player::Black, DiceRoll::new(1, 2).unwrap()).is_empty());
    }

    #[test]
    fn legal_play_uses_the_maximum_number_of_dice_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.off[player.opponent().index()] = 0;
            board.set_relative_at(player.opponent(), 1, 15);
            board.off[player.index()] = 14;
            board.set_relative_at(player, 8, 1);
            assert!(board.is_valid());

            let moves = generate_legal_moves(&board, player, DiceRoll::new(1, 6).unwrap());
            assert!(!moves.is_empty());
            assert!(
                moves.iter().all(|sequence| sequence.steps.len() == 2),
                "{player:?} must use both dice when both can be played"
            );
        }
    }

    #[test]
    fn higher_die_is_required_when_only_one_non_bearoff_die_can_be_played_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.off[player.index()] = 14;
            board.off[player.opponent().index()] = 11;
            board.set_relative_at(player, 6, 1);
            board.set_relative_at(player, 5, -2);
            board.set_relative_at(player, 3, -2);
            assert!(board.is_valid(), "{player:?} fixture must be valid");

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 2).unwrap());
            assert_eq!(legal.len(), 1, "{player:?} should have one legal sequence");
            assert_eq!(legal[0].steps.len(), 1);
            assert_eq!(
                (legal[0].steps[0].from, legal[0].steps[0].to),
                (6, 4),
                "{player:?} must use the higher die when the lower die is blocked"
            );
        }
    }

    #[test]
    fn higher_die_bears_off_last_checker_from_one_point_for_either_player() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.set_relative_at(player, 1, 1);
            board.off[player.index()] = 14;
            board.set_relative_at(player.opponent(), 1, 15);
            assert!(board.is_valid(), "{player:?} fixture must be valid");

            let dice = DiceRoll::new(5, 2).unwrap();
            let legal = generate_legal_moves(&board, player, dice);

            assert_eq!(legal.len(), 1, "{player:?}");
            assert_eq!(legal[0].steps.len(), 1, "{player:?}");
            assert_eq!(legal[0].steps[0].from, 1, "{player:?}");
            assert_eq!(legal[0].steps[0].to, 0, "{player:?}");
            assert_eq!(legal[0].resulting_board.off[player.index()], 15, "{player:?}");
        }
    }
}


#[cfg(test)]
mod rule_regression_tests {
    use super::*;

    #[test]
    fn doubles_allow_up_to_four_checker_steps_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.set_relative_at(player, 6, 15);
            board.set_relative_at(player.opponent(), 1, 15);
            assert!(board.is_valid());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 1).unwrap());
            assert!(!legal.is_empty());
            assert!(
                legal.iter().all(|sequence| sequence.steps.len() == 4),
                "{player:?} should use all four dice when four moves are available"
            );
        }
    }

    #[test]
    fn every_generated_legal_sequence_is_accepted_by_the_move_validator() {
        let mut bear_off = Board::empty();
        bear_off.off[Player::White.index()] = 12;
        bear_off.set_relative_at(Player::White, 3, 3);
        bear_off.off[Player::Black.index()] = 14;
        bear_off.set_relative_at(Player::Black, 1, 1);
        assert!(bear_off.is_valid());

        let mut bar_contact = Board::empty();
        bar_contact.bar[Player::White.index()] = 1;
        bar_contact.off[Player::White.index()] = 14;
        bar_contact.off[Player::Black.index()] = 14;
        bar_contact.set_relative_at(Player::Black, 1, 1);
        assert!(bar_contact.is_valid());

        let positions = [Board::standard(), bear_off, bar_contact];
        for (position_index, board) in positions.iter().enumerate() {
            for player in [Player::White, Player::Black] {
                for d1 in 1..=6 {
                    for d2 in 1..=6 {
                        let roll = DiceRoll::new(d1, d2).unwrap();
                        let legal = generate_legal_moves(board, player, roll);
                        for sequence in &legal {
                            let applied = validate_and_apply_step_sequence(
                                board,
                                player,
                                roll,
                                &sequence.steps,
                            );
                            assert_eq!(
                                applied.as_ref(),
                                Some(&sequence.resulting_board),
                                "generated sequence rejected: position={position_index}, player={player:?}, dice=({d1},{d2}), steps={:?}",
                                sequence.steps,
                            );
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn invalid_board_counts_are_rejected_before_move_generation() {
        let mut board = Board::empty();
        board.off[Player::White.index()] = 15;
        board.points[0] = i8::MIN;

        assert!(try_apply_step(&board, Player::Black, 1, 1).is_none());
        assert!(generate_legal_moves(&board, Player::Black, DiceRoll::new(1, 2).unwrap()).is_empty());
    }

    #[test]
    fn rejects_out_of_range_dice_before_step_generation_or_arithmetic() {
        let mut board = Board::empty();
        board.bar[Player::White.index()] = 1;
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 15;
        assert!(board.is_valid());

        assert!(try_apply_step(&board, Player::White, 25, 0).is_none());
        assert!(try_apply_step(&board, Player::White, 25, 7).is_none());
        assert!(generate_legal_moves(
            &board,
            Player::White,
            DiceRoll { d1: 0, d2: 2 },
        ).is_empty());
        assert!(generate_legal_moves(
            &board,
            Player::White,
            DiceRoll { d1: 7, d2: 2 },
        ).is_empty());
    }

    #[test]
    fn checker_on_bar_must_enter_before_any_other_checker_moves_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.bar[player.index()] = 1;
            board.off[player.index()] = 14;
            board.off[player.opponent().index()] = 14;
            board.set_relative_at(player, 24, -1);
            assert!(board.is_valid());
            assert!(!board.is_game_over());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 2).unwrap());
            assert!(!legal.is_empty());
            assert!(legal.iter().all(|sequence| sequence.steps.first().is_some_and(|step| step.from == 25)));
        }
    }

    #[test]
    fn bar_entry_uses_the_higher_die_when_only_one_entry_is_open_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.bar[player.index()] = 1;
            board.off[player.index()] = 14;
            board.off[player.opponent().index()] = 10;
            // The 1-point entry is blocked; after entering on 19, the remaining 1 is blocked too.
            board.set_relative_at(player, 24, -2);
            board.set_relative_at(player, 19, -1);
            board.set_relative_at(player, 18, -2);
            assert!(board.is_valid());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 6).unwrap());
            assert!(!legal.is_empty());
            assert!(legal.iter().all(|sequence| {
                sequence.steps.len() == 1
                    && sequence.steps[0].from == 25
                    && sequence.steps[0].to == 19
            }));
        }
    }

    #[test]
    fn bar_entry_may_use_the_lower_die_when_the_higher_entry_is_blocked_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.bar[player.index()] = 1;
            board.off[player.index()] = 14;
            board.off[player.opponent().index()] = 10;
            // The 6-point entry is blocked; after entering on 24, the remaining 6 is blocked too.
            board.set_relative_at(player, 19, -2);
            board.set_relative_at(player, 24, -1);
            board.set_relative_at(player, 18, -2);
            assert!(board.is_valid());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 6).unwrap());
            assert!(!legal.is_empty());
            assert!(legal.iter().all(|sequence| {
                sequence.steps.len() == 1
                    && sequence.steps[0].from == 25
                    && sequence.steps[0].to == 24
            }));
        }
    }

    #[test]
    fn blocked_bar_entries_force_the_other_die_or_a_pass_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.bar[player.index()] = 1;
            board.off[player.index()] = 14;
            board.off[player.opponent().index()] = 11;
            board.set_relative_at(player, 24, -2);
            board.set_relative_at(player, 23, -2);
            assert!(board.is_valid());
            assert_eq!(board.relative_at(player, 24), -2);
            assert_eq!(board.relative_at(player, 23), -2);
            assert!(try_apply_step(&board, player, 25, 1).is_none());
            assert!(try_apply_step(&board, player, 25, 2).is_none());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 2).unwrap());
            assert_eq!(legal.len(), 1);
            assert!(legal[0].steps.is_empty());
            assert_eq!(legal[0].resulting_board, board);
        }
    }

    #[test]
    fn a_checker_cannot_bear_off_while_another_remains_outside_home_for_either_player() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.off[player.index()] = 13;
            board.set_relative_at(player, 4, 1);
            board.set_relative_at(player, 7, 1);
            board.off[player.opponent().index()] = 14;
            board.set_relative_at(player.opponent(), 12, 1);

            assert!(!board.can_bear_off(player), "{player:?} still has a checker outside home");
            assert!(try_apply_step(&board, player, 4, 4).is_none());
        }
    }

    #[test]
    fn overshoot_bear_off_uses_highest_occupied_home_point_only_for_either_player() {
        for player in [Player::White, Player::Black] {
            let mut board = Board::empty();
            board.off[player.index()] = 12;
            board.set_relative_at(player, 4, 1);
            board.set_relative_at(player, 6, 1);
            board.set_relative_at(player, 1, 1);
            board.off[player.opponent().index()] = 14;
            board.set_relative_at(player.opponent(), 12, 1);

            assert!(try_apply_step(&board, player, 4, 6).is_none(), "{player:?}");
            assert!(try_apply_step(&board, player, 6, 6).is_some(), "{player:?}");
            assert!(try_apply_step(&board, player, 1, 6).is_none(), "{player:?}");
        }
    }
}


#[cfg(test)]
mod partial_pending_move_tests {
    use super::*;

    #[test]
    fn accepts_a_valid_incomplete_prefix_of_a_legal_move_for_both_players() {
        for player in [Player::White, Player::Black] {
            let board = Board::standard();
            let roll = DiceRoll::new(6, 1).unwrap();
            let first_step = generate_legal_moves(&board, player, roll)
                .into_iter()
                .find_map(|sequence| sequence.steps.first().copied())
                .expect("standard position should have a legal first step");

            assert!(is_valid_partial_step_sequence(
                &board,
                player,
                roll,
                &[first_step],
            ));
        }
    }

    #[test]
    fn rejects_a_pending_step_that_cannot_be_applied_to_the_saved_position() {
        let board = Board::standard();
        let roll = DiceRoll::new(6, 1).unwrap();
        let invalid = CheckerStep {
            from: 24,
            to: 1,
            hit: false,
        };

        assert!(!is_valid_partial_step_sequence(
            &board,
            Player::White,
            roll,
            &[invalid],
        ));
    }

    #[test]
    fn rejects_a_pending_step_with_an_incorrect_hit_flag() {
        let board = Board::standard();
        let roll = DiceRoll::new(6, 1).unwrap();
        let mut step = generate_legal_moves(&board, Player::White, roll)[0].steps[0];
        step.hit = !step.hit;

        assert!(!is_valid_partial_step_sequence(
            &board,
            Player::White,
            roll,
            &[step],
        ));
    }

    #[test]
    fn accepts_an_empty_pending_sequence_without_changing_the_move_state() {
        let board = Board::standard();
        assert!(is_valid_partial_step_sequence(
            &board,
            Player::White,
            DiceRoll::new(3, 5).unwrap(),
            &[],
        ));
    }

    #[test]
    fn rejects_an_empty_pending_sequence_for_an_invalid_board_or_roll() {
        let invalid_board = Board::empty();
        assert!(!is_valid_partial_step_sequence(
            &invalid_board,
            Player::White,
            DiceRoll::new(3, 5).unwrap(),
            &[],
        ));

        let valid_board = Board::standard();
        assert!(!is_valid_partial_step_sequence(
            &valid_board,
            Player::White,
            DiceRoll { d1: 0, d2: 5 },
            &[],
        ));
    }
}


#[cfg(test)]
mod ambiguous_die_assignment_regression_tests {
    use super::*;
    use crate::core::board::Board;

    #[test]
    fn legal_bear_off_sequence_backtracks_when_first_step_matches_both_dice() {
        let mut board = Board::empty();
        board.off[Player::White.index()] = 12;
        board.set_relative_at(Player::White, 1, 1);
        board.set_relative_at(Player::White, 2, 1);
        board.set_relative_at(Player::White, 3, 1);
        board.set_relative_at(Player::Black, 1, 15);
        assert!(board.is_valid());

        let roll = DiceRoll::new(1, 2).unwrap();
        let steps = [
            CheckerStep { from: 1, to: 0, hit: false },
            CheckerStep { from: 2, to: 0, hit: false },
        ];
        let legal = generate_legal_moves(&board, Player::White, roll);
        let expected = legal
            .iter()
            .find(|sequence| sequence.resulting_board.off[Player::White.index()] == 14)
            .expect("both checkers should be bearable using die 2 first, then die 1")
            .resulting_board
            .clone();

        assert_eq!(
            validate_and_apply_step_sequence(&board, Player::White, roll, &steps),
            Some(expected)
        );
    }
}
