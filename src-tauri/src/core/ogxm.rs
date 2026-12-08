use serde::{Deserialize, Serialize};

use super::board::Board;
use super::dice::DiceRoll;
use super::match_state::{CubeDecisionContext, GameMode, MatchState, ResignationOffer, TurnPhase, TurnRecord};
use super::movegen::CheckerStep;
use super::ogid::{decode_ogid, encode_ogid};
use super::board::Player;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct OgxmTurn {
    pub game_number: u32,
    pub turn_index: u32,
    pub player: Player,
    pub action_type: String,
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
    pub moves: Vec<OgxmTurn>,
}

/// Exports a complete `MatchState` (metadata, current OGID, and full move history) into OGXM JSON.
pub fn encode_ogxm(state: &MatchState) -> Result<String, String> {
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
        moves: state
            .move_history
            .iter()
            .map(|r| OgxmTurn {
                game_number: r.game_number,
                turn_index: r.turn_index,
                player: r.player,
                action_type: r.action_type.clone(),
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
    state.move_history = doc
        .moves
        .into_iter()
        .map(|m| TurnRecord {
            game_number: m.game_number,
            turn_index: m.turn_index,
            player: m.player,
            action_type: m.action_type,
            dice: m.dice,
            steps: m.steps,
            board_before: m.board_before,
            cube_context_before: m.cube_context_before,
            board_after: m.board_after,
        })
        .collect();
    state.normalize_legacy_resignation();
    Ok(state)
}


#[cfg(test)]
mod pre_action_board_ogxm_tests {
    use super::*;
    use crate::core::match_state::GameMode;

    fn sample_match() -> MatchState {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let cube_context_before = state.cube_decision_context();
        state.move_history.push(TurnRecord {
            game_number: 1,
            turn_index: 1,
            player: Player::White,
            action_type: "move".into(),
            dice: None,
            steps: vec![],
            board_before: Some(Board::standard()),
            cube_context_before: Some(cube_context_before),
            board_after: Board::standard(),
        });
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

        // Legacy OGXM files did not persist the live decision metadata. Remove
        // the newer fields so this test exercises the actual backwards-compatibility path.
        let encoded = encode_ogxm(&state).unwrap();
        let mut legacy: serde_json::Value = serde_json::from_str(&encoded).unwrap();
        legacy.as_object_mut().unwrap().remove("current_phase");
        legacy.as_object_mut().unwrap().remove("resignation_offer");
        let decoded = decode_ogxm(&legacy.to_string()).unwrap();
        assert_eq!(decoded.phase, TurnPhase::NeedMove);
        assert_eq!(decoded.turn, state.turn);
        assert!(decoded.resignation_offer.is_none());
        assert_eq!(decoded.move_history.len(), state.move_history.len());
        assert_eq!(decoded.move_history.last().unwrap().action_type, "resignation_offer");
    }

    #[test]
    fn ogxm_round_trip_preserves_pending_beaver_phase() {
        let mut state = sample_match();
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
