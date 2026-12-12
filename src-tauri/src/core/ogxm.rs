use serde::{Deserialize, Serialize};

use super::board::Board;
use super::dice::DiceRoll;
use super::match_state::{CubeDecisionContext, GameMode, MatchState, ResignationLevel, ResignationOffer, TurnPhase, TurnRecord};
use super::movegen::{generate_legal_moves, validate_and_apply_step_sequence, CheckerStep};
use super::ogid::{decode_ogid, encode_ogid};
use super::board::Player;
use super::clock::{now_ms, ClockState};

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct OgxmTurn {
    pub game_number: u32,
    pub turn_index: u32,
    pub player: Player,
    pub action_type: String,
    #[serde(default)]
    pub resignation_level: Option<ResignationLevel>,
    pub dice: Option<DiceRoll>,
    pub steps: Vec<CheckerStep>,
    #[serde(default)]
    pub board_before: Option<Board>,
    #[serde(default)]
    pub cube_context_before: Option<CubeDecisionContext>,
    pub board_after: Board,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct OgxmMatch {
    pub format: String,
    pub id: String,
    pub mode: GameMode,
    pub target_score: u32,
    pub score: [u32; 2],
    pub is_crawford: bool,
    pub crawford_used: bool,
    pub jacoby: bool,
    pub beaver: bool,
    pub game_number: u32,
    pub turn_index: u32,
    pub current_ogid: String,
    #[serde(default)]
    pub current_phase: Option<TurnPhase>,
    #[serde(default)]
    pub resignation_offer: Option<ResignationOffer>,
    #[serde(default)]
    pub clock: Option<ClockState>,
    #[serde(default)]
    pub cube_disabled_for_game: bool,
    pub moves: Vec<OgxmTurn>,
}

/// Exports a complete `MatchState` (metadata, current OGID, and full move history) into OGXM JSON.
pub fn encode_ogxm(state: &MatchState) -> Result<String, String> {
    let mut exported_clock = state.clock.clone();
    exported_clock.running = false;
    exported_clock.paused = false;
    exported_clock.last_tick_ms = now_ms();
    let doc = OgxmMatch {
        format: "OGXM/1.0".to_string(),
        id: state.id.clone(),
        mode: state.mode,
        target_score: state.target_score,
        score: state.score,
        is_crawford: state.is_crawford,
        crawford_used: state.crawford_used,
        jacoby: state.jacoby,
        beaver: state.beaver,
        game_number: state.game_number,
        turn_index: state.turn_index,
        current_ogid: encode_ogid(state),
        current_phase: Some(state.phase),
        resignation_offer: state.resignation_offer,
        clock: Some(exported_clock),
        cube_disabled_for_game: state.cube_disabled_for_game,
        moves: state
            .move_history
            .iter()
            .map(|r| OgxmTurn {
                game_number: r.game_number,
                turn_index: r.turn_index,
                player: r.player,
                action_type: r.action_type.clone(),
                resignation_level: r.resignation_level,
                dice: r.dice,
                steps: r.steps.clone(),
                board_before: r.board_before.clone(),
                cube_context_before: r.cube_context_before.clone(),
                board_after: r.board_after.clone(),
            })
            .collect(),
    };
    serde_json::to_string_pretty(&doc).map_err(|e| format!("Failed to serialize OGXM: {}", e))
}

fn validate_historical_cube_action(
    action: &str,
    player: Player,
    context: &CubeDecisionContext,
) -> Result<(), String> {
    let cube = &context.cube;
    // A legal cube is a non-zero power of two below the maximum. Imported
    // history must enforce the same invariant as live MatchState transitions.
    let valid_cube_value = (1..64).contains(&cube.value) && cube.value.is_power_of_two();
    let valid_pre_double = || {
        valid_cube_value
            && !context.is_crawford
            && cube.owner.map_or(true, |owner| owner == player)
            && (context.mode != GameMode::MatchPlay
                || context.target_score.saturating_sub(context.score[player.index()]) > cube.value)
    };

    match action {
        "double_offer" | "no_double" => {
            if cube.offered_by.is_some() || !valid_pre_double() {
                return Err("OGXM history contains an illegal historical pre-double decision.".into());
            }
        }
        "double_pass" | "double_take" | "beaver_offer" => {
            let offerer = cube.offered_by.ok_or(
                "OGXM cube response has no matching historical double offer."
            )?;
            if player != offerer.opponent()
                || !valid_cube_value
                || context.is_crawford
                || cube.owner.is_some_and(|owner| owner != offerer)
                || (context.mode == GameMode::MatchPlay
                    && context.target_score.saturating_sub(context.score[offerer.index()]) <= cube.value)
            {
                return Err("OGXM cube response has an invalid historical offerer, responder, or cube state.".into());
            }
            if action == "beaver_offer"
                && (context.mode != GameMode::MoneyGame || !context.beaver || cube.value > 16)
            {
                return Err("OGXM history contains an illegal historical beaver offer.".into());
            }
        }
        "beaver_take" | "beaver_pass" => {
            let beaverer = cube.offered_by.ok_or(
                "OGXM beaver response has no matching historical beaver offer."
            )?;
            if context.mode != GameMode::MoneyGame
                || !context.beaver
                || player != beaverer.opponent()
                || cube.owner != Some(beaverer)
                || !(4..=64).contains(&cube.value)
                || !cube.value.is_power_of_two()
                || cube.value % 4 != 0
            {
                return Err("OGXM beaver response has an invalid historical beaverer, responder, or cube state.".into());
            }
        }
        _ => {
            // A pending offer is meaningful only on the matching response
            // event. It must never leak into a checker move, resignation,
            // or unrelated historical decision snapshot.
            if cube.offered_by.is_some() {
                return Err("OGXM non-response action contains a pending historical cube offer.".into());
            }
        }
    }
    Ok(())
}

/// Validate the event chain independently of the current-position invariants.
/// Older OGXM records may omit board_before/cube_context_before; those records
/// retain structural checks, while checks requiring the missing snapshot are skipped.
fn validate_ogxm_history(state: &MatchState) -> Result<(), String> {
    let mut previous: Option<&TurnRecord> = None;
    let mut previous_game = 0;
    let mut previous_turn_index = 0;
    let mut latest_current_game: Option<&TurnRecord> = None;

    for record in &state.move_history {
        if record.game_number == 0 || record.game_number > state.game_number {
            return Err("OGXM history contains a record outside the match game range.".into());
        }
        if record.game_number < previous_game {
            return Err("OGXM history game numbers are not chronological.".into());
        }
        if record.game_number == previous_game && record.turn_index <= previous_turn_index {
            return Err("OGXM history turn indexes must increase within each game.".into());
        }
        if record.turn_index == 0 {
            return Err("OGXM history turn indexes must be positive.".into());
        }
        if let Some(dice) = record.dice {
            DiceRoll::new(dice.d1, dice.d2)
                .map_err(|_| "OGXM history contains invalid historical dice values.".to_string())?;
        }
        if !record.board_after.is_valid() {
            return Err("OGXM history contains an invalid post-action board.".into());
        }
        if let Some(board) = &record.board_before {
            if !board.is_valid() {
                return Err("OGXM history contains an invalid pre-action board.".into());
            }
        }

        if let Some(prior) = previous.filter(|prior| prior.game_number == record.game_number) {
            if let Some(before) = &record.board_before {
                if prior.board_after != *before {
                    return Err("OGXM history board chain is discontinuous.".into());
                }
            }
        }

        let is_resignation_action = matches!(
            record.action_type.as_str(),
            "resignation_offer" | "resignation_accept" | "resignation_reject"
                | "match_resignation_accept" | "match_resignation_reject"
        );
        if record.resignation_level.is_some() && !is_resignation_action {
            return Err("OGXM non-resignation history record contains a resignation level.".into());
        }
        if let Some(level) = record.resignation_level {
            let is_match_response = matches!(
                record.action_type.as_str(),
                "match_resignation_accept" | "match_resignation_reject"
            );
            let is_single_game_response = matches!(
                record.action_type.as_str(),
                "resignation_accept" | "resignation_reject"
            );
            if (is_match_response && level != ResignationLevel::Match)
                || (is_single_game_response && level == ResignationLevel::Match)
            {
                return Err("OGXM resignation level does not match its recorded action type.".into());
            }
            if level == ResignationLevel::Match
                && record.cube_context_before.as_ref().is_some_and(|context| context.mode != GameMode::MatchPlay)
            {
                return Err("OGXM match resignation is recorded outside Match Play.".into());
            }
            if record.action_type == "resignation_offer" {
                if let Some(before) = &record.board_before {
                    if matches!(level, ResignationLevel::Gammon | ResignationLevel::Backgammon)
                        && (before.off[record.player.index()] != 0
                            || before.off[record.player.opponent().index()] != 0)
                    {
                        return Err("OGXM gammon resignation offer is inconsistent with the historical borne-off checkers.".into());
                    }
                    if level == ResignationLevel::Backgammon
                        && before.bar[record.player.index()] == 0
                        && !(19..=24u8).any(|point| before.relative_at(record.player, point) > 0)
                    {
                        return Err("OGXM backgammon resignation offer has no checker on the bar or in the winner's home board.".into());
                    }
                }
            }
        }

        match record.action_type.as_str() {
            "move" => {
                let dice = record.dice.ok_or("OGXM checker move is missing its dice.")?;
                if record.steps.is_empty() {
                    return Err("OGXM checker move is missing its checker steps.".into());
                }
                if let Some(before) = &record.board_before {
                    let applied = validate_and_apply_step_sequence(
                        before,
                        record.player,
                        dice,
                        &record.steps,
                    ).ok_or("OGXM history contains an illegal checker move.")?;
                    if applied != record.board_after {
                        return Err("OGXM checker steps do not produce the recorded post-action board.".into());
                    }
                }
            }
            "pass_no_legal_move" => {
                if !record.steps.is_empty() {
                    return Err("OGXM forced-pass record cannot contain checker steps.".into());
                }
                let dice = record.dice.ok_or("OGXM forced-pass record is missing its dice.")?;
                if let Some(before) = &record.board_before {
                    let legal = generate_legal_moves(before, record.player, dice);
                    if legal.len() != 1 || !legal[0].steps.is_empty() {
                        return Err("OGXM forced-pass record has a legal checker move.".into());
                    }
                }
                if record.board_before.as_ref().is_some_and(|before| *before != record.board_after) {
                    return Err("OGXM forced-pass record changed the checker board.".into());
                }
            }
            "double_offer" | "double_pass" | "double_take" | "beaver_offer"
            | "beaver_take" | "beaver_pass" | "no_double" | "resignation_offer"
            | "resignation_accept" | "resignation_reject"
            | "match_resignation_accept" | "match_resignation_reject" => {
                if matches!(
                    record.action_type.as_str(),
                    "double_offer" | "double_pass" | "double_take" | "beaver_offer"
                        | "beaver_take" | "beaver_pass" | "no_double"
                ) && record.dice.is_some() {
                    return Err("OGXM cube and no-double actions cannot contain dice.".into());
                }
                if !record.steps.is_empty() {
                    return Err("OGXM non-checker action unexpectedly contains checker steps.".into());
                }
                if record.board_before.as_ref().is_some_and(|before| *before != record.board_after) {
                    return Err("OGXM non-checker action changed the checker board.".into());
                }
            }
            other => return Err(format!("OGXM history contains an unsupported action type: {other}.")),
        }

        match record.action_type.as_str() {
            "resignation_accept" | "resignation_reject"
            | "match_resignation_accept" | "match_resignation_reject" => {
                let prior = previous
                    .filter(|prior| prior.game_number == record.game_number)
                    .ok_or("OGXM resignation response has no preceding resignation offer.")?;
                let is_match_response = record.action_type.starts_with("match_resignation_");
                let cube_context_matches = match (
                    prior.cube_context_before.as_ref(),
                    record.cube_context_before.as_ref(),
                ) {
                    (Some(offered), Some(responded)) => {
                        offered.mode == responded.mode
                            && offered.target_score == responded.target_score
                            && offered.score == responded.score
                            && offered.is_crawford == responded.is_crawford
                            && offered.jacoby == responded.jacoby
                            && offered.beaver == responded.beaver
                            && offered.cube.value == responded.cube.value
                            && offered.cube.owner == responded.cube.owner
                            && responded.cube.offered_by.is_none()
                    }
                    _ => true,
                };
                let resignation_level_matches = match (prior.resignation_level, record.resignation_level) {
                    (Some(offered), Some(responded)) => offered == responded,
                    (None, None) => true,
                    _ => false,
                };
                if prior.action_type != "resignation_offer"
                    || !resignation_level_matches
                    || record.player != prior.player.opponent()
                    || (is_match_response
                        && (prior.cube_context_before.as_ref()
                            .is_some_and(|context| context.mode != GameMode::MatchPlay)
                            || record.cube_context_before.as_ref()
                                .is_some_and(|context| context.mode != GameMode::MatchPlay)))
                    || prior.dice != record.dice
                    || prior.board_before != record.board_before
                    || prior.board_after != record.board_after
                    || !cube_context_matches
                {
                    return Err("OGXM resignation response does not match its preceding offer, responder, or position.".into());
                }
            }
            _ => {}
        }

        if let Some(context) = &record.cube_context_before {
            // Validate match metadata before cube semantics so malformed score/Crawford
            // snapshots report their primary invariant rather than a secondary cube error.
            if context.mode == GameMode::MatchPlay
                && context.score.iter().any(|score| *score >= context.target_score)
            {
                return Err("OGXM history contains a historical score beyond the match target.".into());
            }
            if context.is_crawford
                && (context.mode != GameMode::MatchPlay
                    || context.target_score <= 1
                    || !context.score.iter().any(|score| score.saturating_add(1) == context.target_score))
            {
                return Err("OGXM history contains an invalid historical Crawford position.".into());
            }
            validate_historical_cube_action(&record.action_type, record.player, context)?;
            match record.action_type.as_str() {
                "double_pass" | "double_take" | "beaver_offer" => {
                    let prior = previous
                        .filter(|prior| prior.game_number == record.game_number)
                        .ok_or("OGXM cube response has no preceding double-offer event.")?;
                    if prior.action_type != "double_offer"
                        || context.cube.offered_by != Some(prior.player)
                    {
                        return Err("OGXM cube response does not follow its recorded double offer.".into());
                    }
                }
                "beaver_take" | "beaver_pass" => {
                    let prior = previous
                        .filter(|prior| prior.game_number == record.game_number)
                        .ok_or("OGXM beaver response has no preceding beaver-offer event.")?;
                    if prior.action_type != "beaver_offer"
                        || context.cube.offered_by != Some(prior.player)
                    {
                        return Err("OGXM beaver response does not follow its recorded beaver offer.".into());
                    }
                }
                _ => {}
            }
            if context.cube.value == 0 || context.cube.value > 64 || !context.cube.value.is_power_of_two() {
                return Err("OGXM history contains an invalid historical doubling cube.".into());
            }
            if (context.mode == GameMode::MatchPlay) != (context.target_score > 0) {
                return Err("OGXM history contains an inconsistent historical match target.".into());
            }
            if context.mode == GameMode::MatchPlay
                && context.score.iter().any(|score| *score >= context.target_score)
            {
                return Err("OGXM history contains a historical score beyond the match target.".into());
            }
            if context.is_crawford
                && (context.mode != GameMode::MatchPlay
                    || context.target_score <= 1
                    || !context.score.iter().any(|score| score.saturating_add(1) == context.target_score))
            {
                return Err("OGXM history contains an invalid historical Crawford position.".into());
            }
            if context.mode != GameMode::MoneyGame && (context.jacoby || context.beaver) {
                return Err("OGXM history enables Money Game rules in another game mode.".into());
            }
            if context.cube.offered_by.is_some_and(|offerer| {
                context.cube.value >= 64
                    || context.cube.owner.is_some_and(|owner| owner != offerer)
            }) {
                return Err("OGXM history contains an inconsistent historical cube offer.".into());
            }
        }

        previous_game = record.game_number;
        previous_turn_index = record.turn_index;
        previous = Some(record);
        if record.game_number == state.game_number {
            latest_current_game = Some(record);
        }
    }

    if let Some(last) = latest_current_game {
        if last.turn_index != state.turn_index {
            return Err("OGXM current turn index does not match the latest history record.".into());
        }
        if last.board_after != state.board {
            return Err("OGXM current board does not match the latest history record.".into());
        }
    }

    Ok(())
}

/// Imports an OGXM JSON match document back into a full `MatchState`.
pub fn decode_ogxm(raw: &str) -> Result<MatchState, String> {
    let doc: OgxmMatch =
        serde_json::from_str(raw.trim()).map_err(|e| format!("Invalid OGXM JSON: {}", e))?;
    if !doc.format.starts_with("OGXM") {
        return Err(format!("Unsupported OGXM format header: {}", doc.format));
    }

    let mut state = decode_ogid(&doc.current_ogid)?;
    state.id = doc.id;
    state.mode = doc.mode;
    state.target_score = doc.target_score;
    state.score = doc.score;
    state.is_crawford = doc.is_crawford;
    state.crawford_used = doc.crawford_used;
    state.jacoby = doc.jacoby;
    state.beaver = doc.beaver;
    state.game_number = doc.game_number;
    state.turn_index = doc.turn_index;
    state.phase = doc.current_phase.unwrap_or(state.phase);
    state.resignation_offer = doc.resignation_offer;
    state.cube_disabled_for_game = doc.cube_disabled_for_game;
    if let Some(mut clock) = doc.clock {
        clock.running = false;
        clock.paused = false;
        clock.last_tick_ms = now_ms();
        state.clock = clock;
    }
    state.move_history = doc
        .moves
        .into_iter()
        .map(|m| TurnRecord {
            game_number: m.game_number,
            turn_index: m.turn_index,
            player: m.player,
            action_type: m.action_type,
            resignation_level: m.resignation_level,
            dice: m.dice,
            steps: m.steps,
            board_before: m.board_before,
            cube_context_before: m.cube_context_before,
            board_after: m.board_after,
        })
        .collect();
    state.normalize_imported_resignation();
    state.validate_for_play()?;
    validate_ogxm_history(&state)?;
    Ok(state)
}


#[cfg(test)]
mod pre_action_board_ogxm_tests {
    use super::*;
    use crate::core::match_state::GameMode;

    fn sample_match() -> MatchState {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        let dice = DiceRoll::new(3, 5).unwrap();
        state.roll_dice(Some(dice)).unwrap();
        let move_sequence = generate_legal_moves(&state.board, state.turn, dice)
            .into_iter()
            .next()
            .expect("standard position should have a legal move");
        state.apply_move(move_sequence.steps).unwrap();
        state
    }

    #[test]
    fn ogxm_round_trip_preserves_pre_action_board() {
        let encoded = encode_ogxm(&sample_match()).unwrap();
        let decoded = decode_ogxm(&encoded).unwrap();
        assert_eq!(decoded.move_history[0].board_before, Some(Board::standard()));
    }

    #[test]
    fn legacy_ogxm_pending_resignation_restores_playable_turn_and_keeps_history() {
        let mut state = sample_match();
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(3, 5).unwrap());
        state.offer_resignation(crate::core::match_state::ResignationLevel::Gammon).unwrap();

        let decoded = decode_ogxm(&encode_ogxm(&state).unwrap()).unwrap();
        assert_eq!(decoded.phase, TurnPhase::NeedMove);
        assert_eq!(decoded.turn, state.turn);
        assert!(decoded.resignation_offer.is_none());
        assert_eq!(decoded.move_history.len(), state.move_history.len());
        assert_eq!(decoded.move_history.last().unwrap().action_type, "resignation_offer");
    }

    #[test]
    fn ogxm_round_trip_preserves_pending_beaver_phase() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::BeaverOffered;
        state.turn = Player::White;
        state.cube.value = 4;
        state.cube.owner = Some(Player::Black);
        state.cube.offered_by = Some(Player::Black);

        let decoded = decode_ogxm(&encode_ogxm(&state).unwrap()).unwrap();
        assert_eq!(decoded.phase, TurnPhase::BeaverOffered);
        assert_eq!(decoded.turn, Player::White);
        assert_eq!(decoded.cube.value, 4);
        assert_eq!(decoded.cube.offered_by, Some(Player::Black));
    }

    #[test]
    fn ogxm_round_trip_preserves_resignation_level_on_offer_and_response() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Gammon).unwrap();
        state.respond_resignation(false).unwrap();

        let decoded = decode_ogxm(&encode_ogxm(&state).unwrap()).unwrap();
        assert_eq!(decoded.move_history[0].resignation_level, Some(ResignationLevel::Gammon));
        assert_eq!(decoded.move_history[1].resignation_level, Some(ResignationLevel::Gammon));
    }

    #[test]
    fn ogxm_round_trip_preserves_whole_match_resignation_level() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Match).unwrap();
        state.respond_resignation(false).unwrap();

        let decoded = decode_ogxm(&encode_ogxm(&state).unwrap()).unwrap();
        assert_eq!(decoded.move_history[0].resignation_level, Some(ResignationLevel::Match));
        assert_eq!(decoded.move_history[1].resignation_level, Some(ResignationLevel::Match));
    }

    #[test]
    fn legacy_ogxm_without_resignation_level_remains_importable() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Single).unwrap();
        state.respond_resignation(false).unwrap();
        let encoded = encode_ogxm(&state).unwrap();
        let mut value: serde_json::Value = serde_json::from_str(&encoded).unwrap();
        for movement in value["moves"].as_array_mut().unwrap() {
            movement.as_object_mut().unwrap().remove("resignation_level");
        }
        let decoded = decode_ogxm(&value.to_string()).unwrap();
        assert!(decoded.move_history.iter().all(|record| record.resignation_level.is_none()));
    }

    #[test]
    fn ogxm_rejects_mismatched_resignation_levels_between_offer_and_response() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Gammon).unwrap();
        state.respond_resignation(false).unwrap();
        let encoded = encode_ogxm(&state).unwrap();
        let mut value: serde_json::Value = serde_json::from_str(&encoded).unwrap();
        value["moves"][1]["resignation_level"] = serde_json::json!("Single");
        let error = decode_ogxm(&value.to_string()).unwrap_err();
        assert!(error.contains("does not match its preceding offer"));
    }

    #[test]
    fn ogxm_round_trip_preserves_historical_cube_context() {
        let decoded = decode_ogxm(&encode_ogxm(&sample_match()).unwrap()).unwrap();
        let context = decoded.move_history[0].cube_context_before.as_ref().unwrap();
        assert_eq!(context.cube.value, 1);
        assert_eq!(context.mode, GameMode::FreePlay);
    }

    #[test]
    fn legacy_ogxm_without_pre_action_board_still_imports() {
        let encoded = encode_ogxm(&sample_match()).unwrap();
        let mut value: serde_json::Value = serde_json::from_str(&encoded).unwrap();
        value["moves"][0]
            .as_object_mut()
            .unwrap()
            .remove("board_before");
        value["moves"][0]
            .as_object_mut()
            .unwrap()
            .remove("cube_context_before");
        value.as_object_mut().unwrap().remove("current_phase");
        value.as_object_mut().unwrap().remove("resignation_offer");
        let decoded = decode_ogxm(&value.to_string()).unwrap();
        assert!(decoded.move_history[0].board_before.is_none());
    }
}


#[cfg(test)]
mod ogxm_history_validation_tests {
    use super::*;

    fn valid_history() -> MatchState {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        let dice = DiceRoll::new(2, 5).unwrap();
        state.roll_dice(Some(dice)).unwrap();
        let sequence = generate_legal_moves(&state.board, state.turn, dice)
            .into_iter()
            .next()
            .unwrap();
        state.apply_move(sequence.steps).unwrap();
        state
    }

    #[test]
    fn rejects_history_with_a_discontinuous_board_chain() {
        let mut state = valid_history();
        let alternate = generate_legal_moves(
            &Board::standard(),
            Player::White,
            DiceRoll::new(1, 2).unwrap(),
        ).into_iter().next().unwrap().resulting_board;
        let last = state.move_history.last_mut().unwrap();
        last.board_before = Some(alternate);
        assert!(validate_ogxm_history(&state).unwrap_err().contains("discontinuous"));
    }

    #[test]
    fn rejects_checker_steps_that_do_not_produce_the_recorded_board() {
        let mut state = valid_history();
        let last = state.move_history.last_mut().unwrap();
        last.board_after = Board::standard();
        assert!(validate_ogxm_history(&state).unwrap_err().contains("do not produce"));
    }

    #[test]
    fn rejects_duplicate_turn_indexes_and_unknown_actions() {
        let mut duplicate = valid_history();
        duplicate.move_history[1].turn_index = duplicate.move_history[0].turn_index;
        assert!(validate_ogxm_history(&duplicate).unwrap_err().contains("turn indexes"));

        let mut unknown = valid_history();
        unknown.move_history[0].action_type = "made_up_action".into();
        assert!(validate_ogxm_history(&unknown).unwrap_err().contains("unsupported action"));
    }

    #[test]
    fn rejects_historical_gammon_resignation_after_either_player_bore_off() {
        let mut state = valid_history();
        let record = &mut state.move_history[0];
        let mut before = Board::empty();
        before.set_relative_at(Player::White, 1, 15);
        before.set_relative_at(Player::Black, 1, 14);
        before.off[Player::Black.index()] = 1;
        record.action_type = "resignation_offer".into();
        record.resignation_level = Some(ResignationLevel::Gammon);
        record.dice = None;
        record.steps.clear();
        record.board_before = Some(before.clone());
        record.board_after = before;
        assert!(validate_ogxm_history(&state).unwrap_err().contains("gammon resignation offer"));
    }

    #[test]
    fn rejects_dice_attached_to_cube_and_no_double_actions() {
        let mut state = valid_history();
        let record = state.move_history.last_mut().unwrap();
        record.action_type = "double_offer".into();
        record.dice = Some(DiceRoll::new(1, 2).unwrap());
        record.steps.clear();
        record.board_after = record.board_before.clone().unwrap();
        assert!(validate_ogxm_history(&state).unwrap_err().contains("cannot contain dice"));
    }

    #[test]
    fn rejects_invalid_dice_values_in_historical_records() {
        let mut state = valid_history();
        state.move_history[0].dice = Some(DiceRoll { d1: 0, d2: 7 });
        assert!(validate_ogxm_history(&state).unwrap_err().contains("invalid historical dice"));
    }

    #[test]
    fn rejects_inconsistent_historical_cube_context() {
        let mut score = valid_history();
        let context = score.move_history[0].cube_context_before.as_mut().unwrap();
        context.mode = GameMode::MatchPlay;
        context.target_score = 5;
        context.score = [5, 0];
        assert!(validate_ogxm_history(&score).unwrap_err().contains("score beyond"));

        let mut crawford = valid_history();
        let context = crawford.move_history[0].cube_context_before.as_mut().unwrap();
        context.mode = GameMode::MatchPlay;
        context.target_score = 5;
        context.score = [0, 0];
        context.is_crawford = true;
        assert!(validate_ogxm_history(&crawford).unwrap_err().contains("Crawford"));

        let mut offer = valid_history();
        let move_record = offer.move_history.iter_mut()
            .find(|record| record.action_type == "move")
            .expect("valid_history must contain a checker-move record");
        let context = move_record.cube_context_before.as_mut().unwrap();
        context.cube.offered_by = Some(Player::White);
        context.cube.owner = Some(Player::White);
        assert!(validate_ogxm_history(&offer).unwrap_err().contains("non-response action contains a pending historical cube offer"));

        // Independently verify that a response cannot claim an offer made by
        // a player who does not own the cube.
        let mut invalid_offer = offer.move_history.iter()
            .find(|record| record.action_type == "move")
            .and_then(|record| record.cube_context_before.clone())
            .expect("checker-move record must retain its pre-action cube context");
        invalid_offer.cube.owner = Some(Player::Black);
        assert!(validate_historical_cube_action("double_take", Player::Black, &invalid_offer)
            .unwrap_err()
            .contains("invalid historical offerer"));
    }

    #[test]
    fn rejects_cube_responses_without_a_matching_offer() {
        let mut state = valid_history();
        let record = state.move_history.last_mut().unwrap();
        record.action_type = "double_take".into();
        record.dice = None;
        record.steps.clear();
        record.board_after = record.board_before.clone().unwrap();
        assert!(validate_ogxm_history(&state).unwrap_err().contains("no matching historical double offer"));

        let mut beaver = valid_history();
        let record = beaver.move_history.last_mut().unwrap();
        record.action_type = "beaver_pass".into();
        record.dice = None;
        record.steps.clear();
        record.board_after = record.board_before.clone().unwrap();
        assert!(validate_ogxm_history(&beaver).unwrap_err().contains("no matching historical beaver offer"));
    }

    #[test]
    fn rejects_cube_responses_without_the_preceding_offer_event() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, false).unwrap();
        state.move_history.remove(0);
        assert!(validate_ogxm_history(&state).unwrap_err().contains("no preceding double-offer"));
    }

    #[test]
    fn rejects_beaver_responses_without_the_preceding_beaver_event() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();
        state.respond_beaver(true).unwrap();
        state.move_history.remove(1);
        assert!(validate_ogxm_history(&state).unwrap_err().contains("does not follow its recorded beaver offer"));
    }

    #[test]
    fn rejects_cube_responses_from_the_wrong_player() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();
        state.move_history.last_mut().unwrap().player = Player::White;
        assert!(validate_ogxm_history(&state).unwrap_err().contains("invalid historical offerer, responder"));
    }

    #[test]
    fn rejects_beaver_offers_when_the_rule_is_disabled() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, false).unwrap();
        let record = state.move_history.last_mut().unwrap();
        record.action_type = "beaver_offer".into();
        assert!(validate_ogxm_history(&state).unwrap_err().contains("illegal historical beaver offer"));
    }

    #[test]
    fn rejects_zero_and_non_power_of_two_cube_values_in_historical_decisions() {
        let mut zero_pre_double = valid_history();
        zero_pre_double.move_history[0]
            .cube_context_before
            .as_mut()
            .unwrap()
            .cube
            .value = 0;
        assert!(validate_ogxm_history(&zero_pre_double)
            .unwrap_err()
            .contains("pre-double decision"));

        let mut invalid_double_response = MatchState::new(GameMode::MoneyGame, 0, false, false);
        invalid_double_response.phase = TurnPhase::NeedRollOrDouble;
        invalid_double_response.offer_double().unwrap();
        invalid_double_response.respond_double(true, false).unwrap();
        invalid_double_response
            .move_history
            .last_mut()
            .unwrap()
            .cube_context_before
            .as_mut()
            .unwrap()
            .cube
            .value = 3;
        assert!(validate_ogxm_history(&invalid_double_response)
            .unwrap_err()
            .contains("invalid historical offerer, responder, or cube state"));
    }

    #[test]
    fn rejects_no_double_when_cube_is_owned_by_the_opponent() {
        let mut state = valid_history();
        let record = state.move_history.last_mut().unwrap();
        record.action_type = "no_double".into();
        record.dice = None;
        record.steps.clear();
        record.board_after = record.board_before.clone().unwrap();
        record.cube_context_before.as_mut().unwrap().cube.owner = Some(record.player.opponent());
        assert!(validate_ogxm_history(&state).unwrap_err().contains("pre-double decision"));
    }

    #[test]
    fn rejects_crawford_context_in_a_one_point_match() {
        let mut state = valid_history();
        let context = state.move_history[0].cube_context_before.as_mut().unwrap();
        context.mode = GameMode::MatchPlay;
        context.target_score = 1;
        context.score = [0, 0];
        context.is_crawford = true;
        assert!(validate_ogxm_history(&state).unwrap_err().contains("Crawford"));
    }

    #[test]
    fn legacy_history_without_pre_action_board_remains_accepted() {
        let mut state = valid_history();
        for record in &mut state.move_history {
            record.board_before = None;
            record.cube_context_before = None;
        }
        assert!(validate_ogxm_history(&state).is_ok());
    }
}


#[cfg(test)]
mod resignation_history_chain_tests {
    use super::*;
    use crate::core::match_state::{GameMode, ResignationLevel};

    fn accepted_resignation() -> MatchState {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Single).unwrap();
        state.respond_resignation(true).unwrap();
        state
    }

    #[test]
    fn resignation_response_requires_the_preceding_offer_event() {
        let mut state = accepted_resignation();
        state.move_history.remove(0);
        assert!(validate_ogxm_history(&state).unwrap_err()
            .contains("no preceding resignation offer"));
    }

    #[test]
    fn resignation_response_must_come_from_the_opponent() {
        let mut state = accepted_resignation();
        let response = state.move_history.last_mut().unwrap();
        response.player = response.player.opponent();
        assert!(validate_ogxm_history(&state).unwrap_err()
            .contains("does not match its preceding offer"));
    }

    #[test]
    fn resignation_response_must_preserve_the_offered_position_and_dice() {
        let mut state = accepted_resignation();
        let response = state.move_history.last_mut().unwrap();
        response.dice = Some(DiceRoll::new(2, 5).unwrap());
        assert!(validate_ogxm_history(&state).unwrap_err()
            .contains("does not match its preceding offer"));
    }

    #[test]
    fn valid_resignation_offer_and_response_pass_history_validation() {
        let state = accepted_resignation();
        validate_ogxm_history(&state).unwrap();
    }
}


#[cfg(test)]
mod clock_ogxm_tests {
    use super::*;
    use crate::core::clock::{ClockConfig, ClockMode};

    #[test]
    fn ogxm_preserves_clock_bank_but_imports_paused() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.clock = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();
        state.clock.remaining_ms = [480_000, 510_000];
        state.cube_disabled_for_game = true;
        let encoded = encode_ogxm(&state).unwrap();
        let decoded = decode_ogxm(&encoded).unwrap();
        assert_eq!(decoded.clock.remaining_ms, [480_000, 510_000]);
        assert_eq!(decoded.clock.config.mode, ClockMode::Wbgf);
        assert!(!decoded.clock.running);
        assert!(!decoded.clock.paused);
        assert!(decoded.cube_disabled_for_game);
    }
}
