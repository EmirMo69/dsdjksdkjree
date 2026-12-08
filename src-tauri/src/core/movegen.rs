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

    let mut available_dice = roll.pips();
    let mut cur_board = board.clone();

    for st in steps {
        let mut matched_idx: Option<usize> = None;
        let mut next_board: Option<Board> = None;

        for (i, &die) in available_dice.iter().enumerate() {
            if let Some((nb, applied_step)) = try_apply_step(&cur_board, player, st.from, die) {
                if applied_step.to == st.to && applied_step.hit == st.hit {
                    matched_idx = Some(i);
                    next_board = Some(nb);
                    break;
                }
            }
        }

        let idx = matched_idx?;
        available_dice.remove(idx);
        cur_board = next_board?;
    }

    if legal.iter().any(|seq| seq.resulting_board == cur_board) {
        Some(cur_board)
    } else {
        None
    }
}



fn collect_prefix_states(
    board: &Board,
    player: Player,
    pending_steps: &[CheckerStep],
    step_index: usize,
    available_dice: &[u8],
    results: &mut Vec<(Board, Vec<u8>)>,
) {
    if step_index >= pending_steps.len() {
        results.push((board.clone(), available_dice.to_vec()));
        return;
    }

    let wanted = pending_steps[step_index];
    for (die_index, die) in available_dice.iter().copied().enumerate() {
        if let Some((next_board, applied)) = try_apply_step(board, player, wanted.from, die) {
            if applied != wanted {
                continue;
            }
            let mut remaining = available_dice.to_vec();
            remaining.remove(die_index);
            collect_prefix_states(
                &next_board,
                player,
                pending_steps,
                step_index + 1,
                &remaining,
                results,
            );
        }
    }
}

fn generate_legal_moves_for_remaining_dice(
    board: &Board,
    player: Player,
    dice: &[u8],
) -> Vec<MoveSequence> {
    if dice.is_empty() {
        return vec![MoveSequence { steps: Vec::new(), resulting_board: board.clone() }];
    }

    let mut raw: Vec<(Vec<CheckerStep>, Board)> = Vec::new();
    let mut steps = Vec::new();
    if dice.len() == 2 && dice[0] != dice[1] {
        collect_moves_for_order(board, player, &[dice[0], dice[1]], 0, &mut steps, &mut raw);
        collect_moves_for_order(board, player, &[dice[1], dice[0]], 0, &mut steps, &mut raw);
    } else {
        collect_moves_for_order(board, player, dice, 0, &mut steps, &mut raw);
    }

    let max_len = raw.iter().map(|(sequence, _)| sequence.len()).max().unwrap_or(0);
    let mut filtered: Vec<(Vec<CheckerStep>, Board)> = raw
        .into_iter()
        .filter(|(sequence, _)| sequence.len() == max_len)
        .collect();

    if dice.len() == 2 && dice[0] != dice[1] && max_len == 1 {
        let high = dice[0].max(dice[1]);
        let has_high = filtered.iter().any(|(sequence, _)| {
            let step = sequence[0];
            if step.to == 0 {
                step.from == high || (step.from < high && board.highest_home_point(player) == step.from)
            } else {
                step.from - step.to == high
            }
        });
        if has_high {
            filtered.retain(|(sequence, _)| {
                let step = sequence[0];
                if step.to == 0 {
                    step.from == high || (step.from < high && board.highest_home_point(player) == step.from)
                } else {
                    step.from - step.to == high
                }
            });
        }
    }

    let mut seen_boards = HashSet::new();
    filtered.into_iter().filter_map(|(steps, resulting_board)| {
        if seen_boards.insert(resulting_board.clone()) {
            Some(MoveSequence { steps, resulting_board })
        } else {
            None
        }
    }).collect()
}

/// Resolve a candidate's final board to the legal remaining steps after a player's actual partial sequence.
/// Unlike the public full-turn move list, this explores alternative die orders that can reach the same board.
pub fn resolve_legal_move_suffix_after_prefix(
    board: &Board,
    player: Player,
    dice: DiceRoll,
    pending_steps: &[CheckerStep],
    target_board: &Board,
) -> Option<Vec<CheckerStep>> {
    if !generate_legal_moves(board, player, dice)
        .iter()
        .any(|candidate| &candidate.resulting_board == target_board)
    {
        return None;
    }

    let mut prefix_states = Vec::new();
    collect_prefix_states(board, player, pending_steps, 0, &dice.pips(), &mut prefix_states);
    for (partial_board, remaining_dice) in prefix_states {
        for suffix in generate_legal_moves_for_remaining_dice(&partial_board, player, &remaining_dice) {
            if &suffix.resulting_board == target_board {
                return Some(suffix.steps);
            }
        }
    }
    None
}


#[cfg(test)]
mod pending_prefix_regression_tests {
    use super::*;

    fn simple_board() -> Board {
        let mut board = Board::empty();
        board.set_relative_at(Player::White, 24, 1);
        board.set_relative_at(Player::White, 13, 1);
        board.off[Player::White.index()] = 13;
        board.set_relative_at(Player::Black, 10, 15);
        board
    }

    #[test]
    fn resolves_alternate_non_double_order_after_user_plays_the_other_die_first() {
        let board = simple_board();
        let dice = DiceRoll::new(5, 3).unwrap();
        let legal = generate_legal_moves(&board, Player::White, dice);
        let target = legal.iter().find(|candidate| candidate.steps.len() == 2).unwrap().resulting_board.clone();
        let pending = [CheckerStep { from: 13, to: 10, hit: false }];

        let suffix = resolve_legal_move_suffix_after_prefix(&board, Player::White, dice, &pending, &target);
        assert_eq!(suffix, Some(vec![CheckerStep { from: 24, to: 19, hit: false }]));
    }

    #[test]
    fn resolves_the_fourth_double_step_after_three_pending_steps() {
        let mut board = Board::empty();
        board.set_relative_at(Player::White, 24, 1);
        board.set_relative_at(Player::White, 18, 1);
        board.set_relative_at(Player::White, 12, 1);
        board.set_relative_at(Player::White, 6, 1);
        board.off[Player::White.index()] = 11;
        board.set_relative_at(Player::Black, 10, 15);
        let dice = DiceRoll::new(5, 5).unwrap();
        let legal = generate_legal_moves(&board, Player::White, dice);
        let candidate = legal.iter().find(|candidate| candidate.steps.len() == 4).unwrap();
        let suffix = resolve_legal_move_suffix_after_prefix(
            &board,
            Player::White,
            dice,
            &candidate.steps[..3],
            &candidate.resulting_board,
        );
        assert_eq!(suffix, Some(candidate.steps[3..].to_vec()));
    }

    #[test]
    fn rejects_a_prefix_that_cannot_reach_the_candidate_board() {
        let board = simple_board();
        let dice = DiceRoll::new(5, 3).unwrap();
        let target = generate_legal_moves(&board, Player::White, dice)[0].resulting_board.clone();
        let invalid = [CheckerStep { from: 24, to: 18, hit: false }];
        assert_eq!(resolve_legal_move_suffix_after_prefix(&board, Player::White, dice, &invalid, &target), None);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn higher_die_bears_off_last_checker_from_one_point() {
        let mut board = Board::empty();
        board.set_relative_at(Player::White, 1, 1);
        board.off[Player::White.index()] = 14;
        board.set_relative_at(Player::Black, 1, 15);

        let dice = DiceRoll::new(5, 2).unwrap();
        let legal = generate_legal_moves(&board, Player::White, dice);

        assert_eq!(legal.len(), 1);
        assert_eq!(legal[0].steps.len(), 1);
        assert_eq!(legal[0].steps[0].from, 1);
        assert_eq!(legal[0].steps[0].to, 0);
        assert_eq!(legal[0].resulting_board.off[Player::White.index()], 15);
    }
}


#[cfg(test)]
mod rule_regression_tests {
    use super::*;

    #[test]
    fn checker_on_bar_must_enter_before_any_other_checker_moves() {
        let mut board = Board::empty();
        board.bar[Player::White.index()] = 1;
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 14;
        board.set_relative_at(Player::Black, 1, 1);
        assert!(board.is_valid());
        assert!(!board.is_game_over());

        let legal = generate_legal_moves(&board, Player::White, DiceRoll::new(1, 2).unwrap());
        assert!(!legal.is_empty());
        assert!(legal.iter().all(|sequence| sequence.steps.first().is_some_and(|step| step.from == 25)));
    }

    #[test]
    fn bar_entry_uses_the_higher_die_when_only_one_entry_is_open() {
        let mut board = Board::empty();
        board.bar[Player::White.index()] = 1;
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 10;
        // The 1-point entry is blocked; after entering on 19, the remaining 1 is blocked too.
        board.set_relative_at(Player::White, 24, -2);
        board.set_relative_at(Player::White, 19, -1);
        board.set_relative_at(Player::White, 18, -2);
        assert!(board.is_valid());

        let legal = generate_legal_moves(&board, Player::White, DiceRoll::new(1, 6).unwrap());
        assert!(!legal.is_empty());
        assert!(legal.iter().all(|sequence| {
            sequence.steps.len() == 1
                && sequence.steps[0].from == 25
                && sequence.steps[0].to == 19
        }));
    }

    #[test]
    fn bar_entry_may_use_the_lower_die_when_the_higher_entry_is_blocked() {
        let mut board = Board::empty();
        board.bar[Player::White.index()] = 1;
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 10;
        // The 6-point entry is blocked; after entering on 24, the remaining 6 is blocked too.
        board.set_relative_at(Player::White, 19, -2);
        board.set_relative_at(Player::White, 24, -1);
        board.set_relative_at(Player::White, 18, -2);
        assert!(board.is_valid());

        let legal = generate_legal_moves(&board, Player::White, DiceRoll::new(1, 6).unwrap());
        assert!(!legal.is_empty());
        assert!(legal.iter().all(|sequence| {
            sequence.steps.len() == 1
                && sequence.steps[0].from == 25
                && sequence.steps[0].to == 24
        }));
    }

    #[test]
    fn blocked_bar_entries_force_the_other_die_or_a_pass() {
        let mut board = Board::empty();
        board.bar[Player::White.index()] = 1;
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 11;
        // White-relative points 24 and 23 are the two bar-entry destinations.
        board.set_relative_at(Player::White, 24, -2);
        board.set_relative_at(Player::White, 23, -2);
        assert!(board.is_valid());
        assert_eq!(board.relative_at(Player::White, 24), -2);
        assert_eq!(board.relative_at(Player::White, 23), -2);
        assert!(try_apply_step(&board, Player::White, 25, 1).is_none());
        assert!(try_apply_step(&board, Player::White, 25, 2).is_none());

        let legal = generate_legal_moves(&board, Player::White, DiceRoll::new(1, 2).unwrap());
        assert_eq!(legal.len(), 1);
        assert!(legal[0].steps.is_empty());
        assert_eq!(legal[0].resulting_board, board);
    }

    #[test]
    fn a_checker_cannot_bear_off_while_another_remains_outside_home() {
        let mut board = Board::empty();
        board.off[Player::White.index()] = 13;
        board.set_relative_at(Player::White, 4, 1);
        board.set_relative_at(Player::White, 7, 1);
        board.off[Player::Black.index()] = 15;

        assert!(!board.can_bear_off(Player::White));
        assert!(try_apply_step(&board, Player::White, 4, 4).is_none());
    }

    #[test]
    fn overshoot_bear_off_matches_hedgehog_for_both_players_and_exact_rolls() {
        for player in [Player::White, Player::Black] {
            let opponent = player.opponent();
            let mut board = Board::empty();
            board.off[player.index()] = 12;
            board.off[opponent.index()] = 15;
            board.set_relative_at(player, 4, 1);
            board.set_relative_at(player, 6, 1);
            board.set_relative_at(player, 1, 1);

            // HedgeHog bg_canmove: an overshoot from point 4 is illegal
            // while a checker remains on a higher home point (point 6).
            assert!(try_apply_step(&board, player, 4, 6).is_none());
            // The checker on the highest occupied point may overshoot.
            assert!(try_apply_step(&board, player, 6, 6).is_some());
            // Exact bear-off is always legal, even with a checker farther out.
            assert!(try_apply_step(&board, player, 4, 4).is_some());
            // A lower point cannot use an overshoot while point 6 is occupied.
            assert!(try_apply_step(&board, player, 1, 6).is_none());
        }
    }
}


#[cfg(test)]
mod hedgehog_hit_and_blocking_parity_tests {
    use super::*;

    #[test]
    fn ordinary_move_hits_opponent_blot_for_both_players() {
        for player in [Player::White, Player::Black] {
            let opponent = player.opponent();
            let mut board = Board::empty();
            board.off[player.index()] = 14;
            board.off[opponent.index()] = 14;
            board.set_relative_at(player, 8, 1);
            board.set_relative_at(player, 5, -1);
            assert!(board.is_valid());

            let (next, step) = try_apply_step(&board, player, 8, 3)
                .expect("an open point containing one opposing checker must be hittable");
            assert_eq!(step, CheckerStep { from: 8, to: 5, hit: true });
            assert_eq!(next.relative_at(player, 5), 1);
            assert_eq!(next.bar[opponent.index()], 1);
            assert_eq!(next.total_checkers(player), 15);
            assert_eq!(next.total_checkers(opponent), 15);
        }
    }

    #[test]
    fn blocked_points_reject_normal_moves_and_bar_entry_but_blots_are_hit_for_both_players() {
        for player in [Player::White, Player::Black] {
            let opponent = player.opponent();

            let mut blocked = Board::empty();
            blocked.off[player.index()] = 14;
            blocked.off[opponent.index()] = 13;
            blocked.set_relative_at(player, 8, 1);
            blocked.set_relative_at(player, 5, -2);
            assert!(blocked.is_valid());
            assert!(try_apply_step(&blocked, player, 8, 3).is_none());

            let mut bar_entry = Board::empty();
            bar_entry.bar[player.index()] = 1;
            bar_entry.off[player.index()] = 14;
            bar_entry.off[opponent.index()] = 14;
            bar_entry.set_relative_at(player, 22, -1);
            assert!(bar_entry.is_valid());

            let (next, step) = try_apply_step(&bar_entry, player, 25, 3)
                .expect("bar entry onto an opposing blot must hit");
            assert_eq!(step, CheckerStep { from: 25, to: 22, hit: true });
            assert_eq!(next.bar[player.index()], 0);
            assert_eq!(next.bar[opponent.index()], 1);
            assert_eq!(next.relative_at(player, 22), 1);
            assert_eq!(next.total_checkers(player), 15);
            assert_eq!(next.total_checkers(opponent), 15);
        }
    }
}


#[cfg(test)]
mod hedgehog_dice_usage_parity_tests {
    use super::*;

    #[test]
    fn both_non_double_dice_are_used_when_a_two_step_turn_exists_for_both_players() {
        for player in [Player::White, Player::Black] {
            let opponent = player.opponent();
            let mut board = Board::empty();
            board.off[player.index()] = 13;
            board.off[opponent.index()] = 14;
            board.set_relative_at(player, 8, 1);
            board.set_relative_at(player, 6, 1);
            // Keep the opponent in play: an all-off opponent makes the position terminal.
            board.set_relative_at(player, 24, -1);
            assert!(board.is_valid());
            assert!(!board.is_game_over());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 2).unwrap());
            assert!(!legal.is_empty());
            assert!(legal.iter().all(|sequence| sequence.steps.len() == 2));
        }
    }

    #[test]
    fn doubles_are_applied_up_to_four_times_for_both_players() {
        for player in [Player::White, Player::Black] {
            let opponent = player.opponent();
            let mut board = Board::empty();
            board.off[player.index()] = 11;
            board.off[opponent.index()] = 14;
            board.set_relative_at(player, 8, 4);
            board.set_relative_at(opponent, 1, 1);
            assert!(board.is_valid());
            assert!(!board.is_game_over());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 1).unwrap());
            assert!(!legal.is_empty());
            assert!(legal.iter().all(|sequence| sequence.steps.len() == 4));
        }
    }

    #[test]
    fn doubles_stop_after_all_checkers_are_borne_off_mid_turn_for_both_players() {
        for player in [Player::White, Player::Black] {
            let opponent = player.opponent();
            let mut board = Board::empty();
            board.off[player.index()] = 13;
            board.off[opponent.index()] = 14;
            board.set_relative_at(player, 2, 2);
            board.set_relative_at(opponent, 1, 1);
            assert!(board.is_valid());
            assert!(!board.is_game_over());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(6, 6).unwrap());
            assert_eq!(legal.len(), 1);
            assert_eq!(legal[0].steps.len(), 2);
            assert_eq!(legal[0].resulting_board.off[player.index()], 15);
        }
    }

    #[test]
    fn higher_die_is_mandatory_when_only_one_die_can_be_played_for_both_players() {
        for player in [Player::White, Player::Black] {
            let opponent = player.opponent();
            let mut board = Board::empty();
            board.off[player.index()] = 14;
            board.off[opponent.index()] = 13;
            board.set_relative_at(player, 8, 1);
            // Both dice are individually playable from point 8, but after either
            // move the remaining die would land on the opponent's blocked point 1.
            // Therefore HedgeHog's higher-die rule requires the 6.
            board.set_relative_at(player, 1, -2);
            assert!(board.is_valid());

            let legal = generate_legal_moves(&board, player, DiceRoll::new(1, 6).unwrap());
            assert!(!legal.is_empty());
            assert!(legal.iter().all(|sequence| {
                sequence.steps.len() == 1
                    && sequence.steps[0] == CheckerStep { from: 8, to: 2, hit: false }
            }));
        }
    }
}
