use serde::{Deserialize, Serialize};
use uuid::Uuid;

use super::board::{Board, GameOutcomeType, Player};
use super::dice::DiceRoll;
use super::movegen::{generate_legal_moves, validate_and_apply_step_sequence, CheckerStep};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum GameMode {
    FreePlay,
    MatchPlay,
    MoneyGame,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum TurnPhase {
    OpeningRoll,
    NeedRollOrDouble,
    CubeOffered,
    BeaverOffered,
    NeedMove,
    GameOver,
    MatchOver,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CubeState {
    pub value: u32,
    pub owner: Option<Player>,
    pub offered_by: Option<Player>,
}

impl Default for CubeState {
    fn default() -> Self {
        Self {
            value: 1,
            owner: None,
            offered_by: None,
        }
    }
}

fn default_cube_limit() -> u32 { 64 }

fn default_raccoon_enabled() -> bool { true }

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CubeDecisionContext {
    pub mode: GameMode,
    #[serde(default = "default_cube_limit")]
    pub cube_limit: u32,
    pub target_score: u32,
    pub score: [u32; 2],
    pub is_crawford: bool,
    pub jacoby: bool,
    pub beaver: bool,
    #[serde(default = "default_raccoon_enabled")]
    pub raccoon: bool,
    pub cube: CubeState,
}

impl CubeDecisionContext {
    /// Beaver is legal only when the immediate 4x response stays within the
    /// configured cube cap. Keep this rule shared by play and every analysis path.
    pub fn beaver_allowed(&self) -> bool {
        self.mode == GameMode::MoneyGame
            && self.beaver
            && self.cube.value > 0
            && self.cube.value <= 16
            && self.cube_limit != 0
            && self.cube.value.saturating_mul(4) <= self.cube_limit
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct TurnRecord {
    pub game_number: u32,
    pub turn_index: u32,
    pub player: Player,
    pub action_type: String, // "move", "no_double", or cube responses
    pub dice: Option<DiceRoll>,
    pub steps: Vec<CheckerStep>,
    /// Exact pre-action board for reproducible analysis; absent only in legacy saved matches.
    #[serde(default)]
    pub board_before: Option<Board>,
    /// Exact match/cube context before this action; absent only in legacy saved matches.
    #[serde(default)]
    pub cube_context_before: Option<CubeDecisionContext>,
    /// Signed OGXM settlement from this ply seat's perspective, in micro-points.
    #[serde(default)]
    pub settle_value_micropoints: Option<i64>,
    pub board_after: Board,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MatchState {
    pub id: String,
    pub mode: GameMode,
    pub target_score: u32, // 0 for Unlimited/Money
    pub score: [u32; 2],
    /// Exact OGXM score walk in micro-points (1 point = 1,000,000 units).
    /// Keeps fractional money-session settlements without rounding them into match points.
    #[serde(default)]
    pub ogxm_score_micropoints: [i64; 2],
    pub is_crawford: bool,
    pub crawford_used: bool,
    #[serde(default)]
    pub is_last_game: bool,
    #[serde(default)]
    pub max_games: Option<u32>,
    #[serde(default)]
    pub ogid_cube_owner_code: Option<char>,
    pub jacoby: bool,
    pub beaver: bool,
    #[serde(default = "default_raccoon_enabled")]
    pub raccoon: bool,
    #[serde(default = "default_cube_limit")]
    pub cube_limit: u32,
    pub turn: Player,
    pub phase: TurnPhase,
    pub dice: Option<DiceRoll>,
    pub board: Board,
    pub cube: CubeState,
    pub game_number: u32,
    pub turn_index: u32,
    pub move_history: Vec<TurnRecord>,
    pub last_game_winner: Option<(Player, GameOutcomeType, u32)>,
}

impl MatchState {
    pub fn new(mode: GameMode, target_score: u32, jacoby: bool, beaver: bool) -> Self {
        Self {
            id: Uuid::new_v4().to_string(),
            mode,
            target_score: if mode == GameMode::MatchPlay { target_score.max(1) } else { 0 },
            score: [0, 0],
            ogxm_score_micropoints: [0, 0],
            is_crawford: false,
            crawford_used: false,
            is_last_game: false,
            max_games: None,
            ogid_cube_owner_code: None,
            jacoby: mode == GameMode::MoneyGame && jacoby,
            beaver: mode == GameMode::MoneyGame && beaver,
            raccoon: mode == GameMode::MoneyGame && beaver,
            // HedgeHog cube_types.h: CUBE_MAX_VALUE is the standard 64-point cap.
            cube_limit: 64,
            turn: Player::White,
            phase: TurnPhase::OpeningRoll,
            dice: None,
            board: Board::standard(),
            cube: CubeState::default(),
            game_number: 1,
            turn_index: 0,
            move_history: Vec::new(),
            last_game_winner: None,
        }
    }

    /// Matches HedgeHog score.js isCrawfordGame state: the Crawford game has
    /// already been played, and the current position is no longer that game.
    pub fn is_post_crawford(&self) -> bool {
        if self.mode != GameMode::MatchPlay || self.target_score <= 1
            || !self.crawford_used || self.is_crawford
        {
            return false;
        }
        let away_white = self.target_score.saturating_sub(self.score[0]);
        let away_black = self.target_score.saturating_sub(self.score[1]);
        away_white == 1 || away_black == 1
    }

    pub fn cube_decision_context(&self) -> CubeDecisionContext {
        CubeDecisionContext {
            mode: self.mode,
            cube_limit: self.cube_limit,
            target_score: self.target_score,
            score: self.score,
            is_crawford: self.is_crawford,
            jacoby: self.jacoby,
            beaver: self.beaver,
            raccoon: self.raccoon,
            cube: self.cube.clone(),
        }
    }

    pub fn beaver_allowed(&self) -> bool {
        self.cube_decision_context().beaver_allowed()
    }

    pub fn can_double(&self) -> bool {
        if self.phase != TurnPhase::NeedRollOrDouble
            || self.ogid_cube_owner_code.is_some()
            || self.is_crawford
            || self.cube_limit == 0
            || self
                .cube
                .value
                .checked_mul(2)
                .map_or(true, |next_value| next_value > self.cube_limit)
        {
            return false;
        }
        if let Some(owner) = self.cube.owner {
            if owner != self.turn {
                return false;
            }
        }
        if self.mode == GameMode::MatchPlay && self.target_score > 0 {
            let needed = self.target_score.saturating_sub(self.score[self.turn.index()]);
            if needed <= self.cube.value {
                return false;
            }
        }
        true
    }

    pub fn offer_double(&mut self) -> Result<(), String> {
        if !self.can_double() {
            return Err("Doubling is not legal in the current state.".into());
        }
        let cube_context_before = self.cube_decision_context();
        self.ogid_cube_owner_code = None;
        self.cube.offered_by = Some(self.turn);
        self.phase = TurnPhase::CubeOffered;
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: self.turn,
            action_type: "double_offer".into(),
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before.clone()),
            settle_value_micropoints: None,
            board_after: self.board.clone(),
        });
        Ok(())
    }

    pub fn respond_double(&mut self, take: bool, is_beaver: bool) -> Result<(), String> {
        if self.phase != TurnPhase::CubeOffered {
            return Err("No cube offer is currently pending.".into());
        }
        let cube_context_before = self.cube_decision_context();
        let offerer = self.cube.offered_by.ok_or("Missing cube offerer.")?;
        let responder = offerer.opponent();

        if !take {
            let pts = self.cube.value;
            self.turn_index += 1;
            self.move_history.push(TurnRecord {
                game_number: self.game_number,
                turn_index: self.turn_index,
                player: responder,
                action_type: "double_pass".into(),
                dice: None,
                steps: vec![],
                board_before: Some(self.board.clone()),
                cube_context_before: Some(cube_context_before.clone()),
                settle_value_micropoints: None,
                board_after: self.board.clone(),
            });
            self.award_game(offerer, GameOutcomeType::Normal, pts);
            return Ok(());
        }

        if is_beaver {
            // HedgeHog OGXM: Beaver immediately answers the double at 4x.
            // The original doubler is now on roll; there is no second Take/Drop.
            if !self.beaver_allowed() {
                return Err("Beaver is not allowed here.".into());
            }
            self.cube.value *= 4;
            self.cube.owner = Some(responder);
            self.ogid_cube_owner_code = None;
            self.cube.offered_by = None;
            self.phase = TurnPhase::NeedRollOrDouble;
            self.turn = offerer;
            self.turn_index += 1;
            self.move_history.push(TurnRecord {
                game_number: self.game_number,
                turn_index: self.turn_index,
                player: responder,
                action_type: "beaver_offer".into(),
                dice: None,
                steps: vec![],
                board_before: Some(self.board.clone()),
                cube_context_before: Some(cube_context_before.clone()),
                settle_value_micropoints: None,
                board_after: self.board.clone(),
            });
            return Ok(());
        }

        let next_cube_value = self
            .cube
            .value
            .checked_mul(2)
            .filter(|value| *value <= self.cube_limit)
            .ok_or("The configured cube limit prevents this take.")?;
        self.cube.value = next_cube_value;
        self.cube.owner = Some(responder);
        self.ogid_cube_owner_code = None;
        self.cube.offered_by = None;
        self.phase = TurnPhase::NeedRollOrDouble;
        self.turn = offerer;
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: responder,
            action_type: "double_take".into(),
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before.clone()),
            settle_value_micropoints: None,
            board_after: self.board.clone(),
        });
        Ok(())
    }

    /// Raccoon is an immediate 8x redouble by the original doubler after Beaver.
    pub fn can_raccoon(&self) -> bool {
        let Some(next_cube_value) = self.cube.value.checked_mul(2) else {
            return false;
        };
        if self.ogid_cube_owner_code.is_some()
            || self.mode != GameMode::MoneyGame
            || !self.beaver
            || !self.raccoon
            || self.phase != TurnPhase::NeedRollOrDouble
            || self.cube_limit == 0
            || self.cube.value == 0
            || next_cube_value > self.cube_limit
            || self.cube.owner != Some(self.turn.opponent())
            || self.cube.offered_by.is_some()
        {
            return false;
        }

        self.move_history.last().is_some_and(|record| {
            record.game_number == self.game_number
                && record.action_type == "beaver_offer"
                && record.player == self.turn.opponent()
        })
    }

    /// Migrate saves produced by the former pending-Beaver UI state.
    pub fn normalize_legacy_beaver_phase(&mut self) {
        if self.phase == TurnPhase::BeaverOffered {
            self.phase = TurnPhase::NeedRollOrDouble;
            self.cube.offered_by = None;
        }
    }

    pub fn offer_raccoon(&mut self) -> Result<(), String> {
        if !self.can_raccoon() {
            return Err("Raccoon is only legal as the immediate response to a Beaver.".into());
        }
        let cube_context_before = self.cube_decision_context();
        let raccooner = self.turn;
        self.cube.value = self
            .cube
            .value
            .checked_mul(2)
            .ok_or("Raccoon cube value exceeds the supported range.")?;
        self.cube.owner = Some(raccooner);
        self.ogid_cube_owner_code = None;
        self.cube.offered_by = None;
        // HedgeHog raccoon is an immediate 8x response; the raccooner remains on roll.
        self.turn = raccooner;
        self.phase = TurnPhase::NeedRollOrDouble;
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: raccooner,
            action_type: "raccoon_offer".into(),
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before),
            settle_value_micropoints: None,
            board_after: self.board.clone(),
        });
        Ok(())
    }

    fn record_no_double_decision(&mut self) {
        if !self.can_double() {
            return;
        }
        let cube_context_before = self.cube_decision_context();
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: self.turn,
            action_type: "no_double".into(),
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before),
            settle_value_micropoints: None,
            board_after: self.board.clone(),
        });
    }

    fn apply_rolled_dice(&mut self, roll: DiceRoll) -> DiceRoll {
        let cube_context_before = self.cube_decision_context();
        self.dice = Some(roll);

        let legal = generate_legal_moves(&self.board, self.turn, roll);
        if legal.len() == 1 && legal[0].steps.is_empty() {
            // Forced pass (fan/danced)
            self.turn_index += 1;
            self.move_history.push(TurnRecord {
                game_number: self.game_number,
                turn_index: self.turn_index,
                player: self.turn,
                action_type: "pass_no_legal_move".into(),
                dice: Some(roll),
                steps: vec![],
                board_before: Some(self.board.clone()),
                cube_context_before: Some(cube_context_before.clone()),
                settle_value_micropoints: None,
                board_after: self.board.clone(),
            });
            self.dice = None;
            self.turn = self.turn.opponent();
            self.phase = TurnPhase::NeedRollOrDouble;
        } else {
            self.phase = TurnPhase::NeedMove;
        }
        roll
    }

    pub fn roll_dice(&mut self, custom_dice: Option<DiceRoll>) -> Result<DiceRoll, String> {
        if self.phase != TurnPhase::NeedRollOrDouble {
            return Err("Cannot roll dice in current phase.".into());
        }
        self.record_no_double_decision();
        let roll = match custom_dice {
            Some(roll) => roll,
            None => {
                let mut roll = DiceRoll::roll_random();
                // XG2 displays the higher die as the active die by default.
                // Sorting does not alter the random outcome because dice are unordered.
                if roll.d1 < roll.d2 {
                    std::mem::swap(&mut roll.d1, &mut roll.d2);
                }
                roll
            }
        };
        Ok(self.apply_rolled_dice(roll))
    }

    /// Official backgammon opening roll-off: each player rolls one die.
    /// Returns `(white_die, black_die, resolved)`:
    /// - If `white_die == black_die`, stores the tied dice in `self.dice`, keeps `TurnPhase::OpeningRoll`,
    ///   and returns `resolved = false` so both players must roll again.
    /// - If `white_die != black_die`, sets `self.turn` to the higher-die player and transitions
    ///   directly to `TurnPhase::NeedMove` with those exact dice (`resolved = true`).
    pub fn roll_opening_dice(&mut self, custom: Option<(u8, u8)>) -> Result<(u8, u8, bool), String> {
        if self.phase != TurnPhase::OpeningRoll {
            return Err("Opening roll-off is only valid during OpeningRoll phase.".into());
        }
        let (d_white, d_black) = match custom {
            Some((w, b)) => {
                if !(1..=6).contains(&w) || !(1..=6).contains(&b) {
                    return Err(format!("Invalid opening dice values: ({}, {})", w, b));
                }
                (w, b)
            }
            None => {
                let r = DiceRoll::roll_random();
                (r.d1, r.d2)
            }
        };

        let roll = DiceRoll::new(d_white, d_black)?;
        if d_white == d_black {
            self.dice = Some(roll);
            self.phase = TurnPhase::OpeningRoll;
            return Ok((d_white, d_black, false));
        }

        self.turn = if d_white > d_black {
            Player::White
        } else {
            Player::Black
        };
        // Once the opening roll selects the first player, treat both dice as
        // that player's roll and keep the higher die active on the left.
        let move_roll = if d_white >= d_black {
            roll
        } else {
            DiceRoll { d1: d_black, d2: d_white }
        };
        self.apply_rolled_dice(move_roll);
        Ok((d_white, d_black, true))
    }

    /// Sets dice on an isolated analysis/transcription position.
    /// This method is intentionally not registered as a Tauri command and must
    /// never be wired to the active live-match UI.
    pub fn set_manual_dice(&mut self, d1: u8, d2: u8) -> Result<DiceRoll, String> {
        if self.phase != TurnPhase::NeedMove && self.phase != TurnPhase::NeedRollOrDouble {
            return Err("Cannot manually set dice in current phase.".into());
        }
        let roll = DiceRoll::new(d1, d2)?;
        if self.phase == TurnPhase::NeedRollOrDouble {
            self.record_no_double_decision();
        }
        Ok(self.apply_rolled_dice(roll))
    }

    pub fn apply_move(&mut self, steps: Vec<CheckerStep>) -> Result<(), String> {
        if self.phase != TurnPhase::NeedMove {
            return Err("Not in NeedMove phase.".into());
        }
        let roll = self.dice.ok_or("No dice rolled.")?;
        let board_before = self.board.clone();
        let cube_context_before = self.cube_decision_context();
        let resulting_board = validate_and_apply_step_sequence(&self.board, self.turn, roll, &steps)
            .ok_or_else(|| "Submitted move sequence is not legal.".to_string())?;

        self.board = resulting_board;
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: self.turn,
            action_type: "move".into(),
            dice: Some(roll),
            steps,
            board_before: Some(board_before),
            cube_context_before: Some(cube_context_before.clone()),
            settle_value_micropoints: None,
            board_after: self.board.clone(),
        });
        self.dice = None;

        if let Some((winner, mut outcome_type)) = self.board.outcome() {
            // Jacoby rule: in MoneyGame, if cube is still 1 (never doubled), gammons/BGs count as 1
            if self.mode == GameMode::MoneyGame && self.jacoby && self.cube.value == 1 {
                outcome_type = GameOutcomeType::Normal;
            }
            let pts = self.cube.value.saturating_mul(outcome_type as u32);
            self.award_game(winner, outcome_type, pts);
        } else {
            self.turn = self.turn.opponent();
            self.phase = TurnPhase::NeedRollOrDouble;
        }
        Ok(())
    }

    fn award_game(&mut self, winner: Player, outcome_type: GameOutcomeType, pts: u32) {
        // HedgeHog score.js capPointsWon: a match award cannot exceed the
        // points the winner still needs; money-session scores remain uncapped.
        let awarded = if self.mode == GameMode::MatchPlay && self.target_score > 0 {
            pts.min(self.target_score.saturating_sub(self.score[winner.index()]))
        } else {
            pts
        };
        if self.ogxm_score_micropoints == [0, 0] && self.score != [0, 0] {
            // Legacy autosaves have integer match points but no micro-point field.
            self.ogxm_score_micropoints = [
                self.score[0] as i64 * 1_000_000,
                self.score[1] as i64 * 1_000_000,
            ];
        }
        self.score[winner.index()] = self.score[winner.index()].saturating_add(awarded);
        self.ogxm_score_micropoints[winner.index()] = self.ogxm_score_micropoints[winner.index()]
            .saturating_add(awarded as i64 * 1_000_000);
        self.last_game_winner = Some((winner, outcome_type, awarded));

        if self.mode == GameMode::MatchPlay
            && self.target_score > 0
            && self.score[winner.index()] >= self.target_score
        {
            self.phase = TurnPhase::MatchOver;
        } else {
            self.phase = TurnPhase::GameOver;
        }
    }

    pub fn start_next_game(&mut self) -> Result<(), String> {
        if self.phase != TurnPhase::GameOver {
            return Err("Current game is not over.".into());
        }
        if self.is_crawford {
            self.is_crawford = false;
            self.crawford_used = true;
        } else if self.mode == GameMode::MatchPlay && self.target_score > 1 && !self.crawford_used {
            let a_away = self.target_score.saturating_sub(self.score[0]);
            let b_away = self.target_score.saturating_sub(self.score[1]);
            if a_away == 1 || b_away == 1 {
                self.is_crawford = true;
            }
        }

        self.game_number += 1;
        self.turn_index = 0;
        self.board = Board::standard();
        self.cube = CubeState::default();
        self.ogid_cube_owner_code = None;
        self.dice = None;
        self.turn = Player::White;
        self.phase = TurnPhase::OpeningRoll;
        self.last_game_winner = None;
        Ok(())
    }
}

#[cfg(test)]
mod beaver_tests {
    use super::*;

    fn beaver_offer() -> MatchState {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::White;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();
        state
    }

    #[test]
    fn jacoby_only_suppresses_gammons_in_money_games() {
        let mut match_state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        match_state.jacoby = true; // Imported flags must not activate Jacoby in match play.
        match_state.phase = TurnPhase::NeedMove;
        match_state.dice = Some(DiceRoll::new(1, 1).unwrap());
        match_state.board = Board::empty();
        match_state.board.off[Player::White.index()] = 14;
        match_state.board.set_relative_at(Player::White, 1, 1);
        match_state.board.set_relative_at(Player::Black, 19, 15);
        match_state.apply_move(vec![CheckerStep { from: 1, to: 0, hit: false }]).unwrap();
        assert_eq!(
            match_state.last_game_winner,
            Some((Player::White, GameOutcomeType::Backgammon, 3))
        );

        let mut money_state = MatchState::new(GameMode::MoneyGame, 0, true, false);
        money_state.phase = TurnPhase::NeedMove;
        money_state.dice = Some(DiceRoll::new(1, 1).unwrap());
        money_state.board = Board::empty();
        money_state.board.off[Player::White.index()] = 14;
        money_state.board.set_relative_at(Player::White, 1, 1);
        money_state.board.set_relative_at(Player::Black, 19, 15);
        money_state.apply_move(vec![CheckerStep { from: 1, to: 0, hit: false }]).unwrap();
        assert_eq!(
            money_state.last_game_winner,
            Some((Player::White, GameOutcomeType::Normal, 1))
        );
    }

    #[test]
    fn new_games_use_hedgehogs_standard_64_cube_limit() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        assert_eq!(state.cube_limit, 64);

        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube.value = 32;
        assert!(state.can_double());
        state.offer_double().unwrap();
        state.respond_double(true, false).unwrap();
        assert_eq!(state.cube.value, 64);

        // At the standard cap no further double is legal, even for the owner.
        state.turn = Player::Black;
        assert_eq!(state.cube.owner, Some(Player::Black));
        assert!(!state.can_double());
    }

    #[test]
    fn post_crawford_requires_the_crawford_game_to_have_been_used() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [6, 4];
        assert!(!state.is_post_crawford());
        state.crawford_used = true;
        assert!(state.is_post_crawford());
        state.is_crawford = true;
        assert!(!state.is_post_crawford());
    }

    #[test]
    fn match_score_award_is_capped_at_the_winners_remaining_points() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [6, 1];
        state.award_game(Player::White, GameOutcomeType::Backgammon, 6);
        assert_eq!(state.score, [7, 1]);
        assert_eq!(state.last_game_winner, Some((Player::White, GameOutcomeType::Backgammon, 1)));
        assert_eq!(state.phase, TurnPhase::MatchOver);
    }

    #[test]
    fn live_game_awards_keep_the_ogxm_micro_point_total_in_sync() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.award_game(Player::White, GameOutcomeType::Gammon, 2);
        state.award_game(Player::Black, GameOutcomeType::Normal, 1);
        assert_eq!(state.ogxm_score_micropoints, [2_000_000, 1_000_000]);
    }

    #[test]
    fn money_game_score_awards_are_not_capped() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.score = [6, 1];
        state.award_game(Player::White, GameOutcomeType::Backgammon, 6);
        assert_eq!(state.score, [12, 1]);
        assert_eq!(state.last_game_winner, Some((Player::White, GameOutcomeType::Backgammon, 6)));
    }

    #[test]
    fn beaver_completes_the_double_and_returns_the_roll_to_the_original_doubler() {
        let state = beaver_offer();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 4);
        assert_eq!(state.cube.owner, Some(Player::Black));
        assert_eq!(state.cube.offered_by, None);
        assert_eq!(state.move_history.last().unwrap().action_type, "beaver_offer");
        assert!(state.can_raccoon());
    }

    #[test]
    fn raccoon_redoubles_immediately_to_eight_and_keeps_the_raccooner_on_roll() {
        let mut state = beaver_offer();
        state.offer_raccoon().unwrap();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 8);
        assert_eq!(state.cube.owner, Some(Player::White));
        assert_eq!(state.cube.offered_by, None);
        assert_eq!(state.move_history.last().unwrap().action_type, "raccoon_offer");
        assert!(!state.can_raccoon());
    }

    #[test]
    fn raccoon_rule_is_independent_from_beaver_rule() {
        let mut state = beaver_offer();
        state.raccoon = false;
        assert!(state.beaver);
        assert!(!state.can_raccoon());
        assert!(state.offer_raccoon().is_err());
    }

    #[test]
    fn legacy_pending_beaver_state_normalizes_to_the_completed_beaver_position() {
        let mut state = beaver_offer();
        state.phase = TurnPhase::BeaverOffered;
        state.cube.offered_by = Some(Player::Black);
        state.normalize_legacy_beaver_phase();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.cube.offered_by, None);
        assert!(state.can_raccoon());
    }

    #[test]
    fn raccoon_window_closes_after_the_original_doubler_rolls() {
        let mut state = beaver_offer();
        state.roll_dice(Some(DiceRoll::new(3, 2).unwrap())).unwrap();
        assert!(!state.can_raccoon());
        assert!(state.offer_raccoon().is_err());
    }

    #[test]
    fn completed_beaver_and_raccoon_states_survive_saved_match_json_round_trip() {
        let state = beaver_offer();
        let json = serde_json::to_string(&state).expect("serialize pending beaver");
        let mut restored: MatchState =
            serde_json::from_str(&json).expect("restore pending beaver");
        assert_eq!(restored.phase, TurnPhase::NeedRollOrDouble);
        assert!(restored.can_raccoon());
        restored.offer_raccoon().unwrap();

        let json = serde_json::to_string(&restored).expect("serialize pending raccoon");
        let restored: MatchState =
            serde_json::from_str(&json).expect("restore pending raccoon");
        assert_eq!(restored.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(restored.cube.offered_by, None);
        assert_eq!(restored.cube.value, 8);
    }

    #[test]
    fn legacy_completed_beaver_save_keeps_its_raccoon_compatibility() {
        let mut state = beaver_offer();
        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube.offered_by = None;
        assert!(state.can_raccoon());
        state.offer_raccoon().unwrap();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.cube.offered_by, None);
    }

    #[test]
    fn beaver_is_disabled_outside_money_game_even_if_requested() {
        let state = MatchState::new(GameMode::MatchPlay, 7, false, true);
        assert!(!state.beaver);
    }

    #[test]
    fn imported_match_play_state_cannot_enable_beaver_by_setting_flag() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.beaver = true;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        assert!(state.respond_double(true, true).is_err());
        assert_eq!(state.phase, TurnPhase::CubeOffered);
        assert_eq!(state.cube.value, 1);
    }

    #[test]
    fn beaver_cannot_increase_the_cube_above_sixty_four() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.cube_limit = 64;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube.value = 32;
        state.offer_double().unwrap();
        assert!(state.respond_double(true, true).is_err());
    }

    #[test]
    fn non_power_of_two_cube_limit_blocks_only_doubles_that_exceed_the_cap() {
        let mut blocked = MatchState::new(GameMode::MoneyGame, 0, false, false);
        blocked.phase = TurnPhase::NeedRollOrDouble;
        blocked.cube.value = 2;
        blocked.cube_limit = 3;
        assert!(!blocked.can_double());
        assert!(blocked.offer_double().is_err());

        let mut allowed = MatchState::new(GameMode::MoneyGame, 0, false, false);
        allowed.phase = TurnPhase::NeedRollOrDouble;
        allowed.cube.value = 1;
        allowed.cube_limit = 3;
        assert!(allowed.can_double());
        allowed.offer_double().unwrap();
        allowed.respond_double(true, false).unwrap();
        assert_eq!(allowed.cube.value, 2);
        assert!(!allowed.can_double());
    }

    #[test]
    fn cube_take_and_raccoon_reject_u32_multiplication_overflow() {
        let mut take = MatchState::new(GameMode::MoneyGame, 0, false, false);
        take.phase = TurnPhase::CubeOffered;
        take.cube.offered_by = Some(Player::White);
        take.cube.value = 1 << 31;
        take.cube_limit = u32::MAX;
        assert!(take.respond_double(true, false).is_err());

        let mut raccoon = MatchState::new(GameMode::MoneyGame, 0, true, true);
        raccoon.phase = TurnPhase::NeedRollOrDouble;
        raccoon.turn = Player::White;
        raccoon.cube.value = 1 << 31;
        raccoon.cube.owner = Some(Player::Black);
        raccoon.cube_limit = u32::MAX;
        raccoon.move_history.push(TurnRecord {
            game_number: raccoon.game_number,
            turn_index: raccoon.turn_index,
            player: Player::Black,
            action_type: "beaver_offer".into(),
            dice: None,
            steps: vec![],
            board_before: Some(raccoon.board.clone()),
            cube_context_before: None,
            settle_value_micropoints: None,
            board_after: raccoon.board.clone(),
        });
        assert!(!raccoon.can_raccoon());
        assert!(raccoon.offer_raccoon().is_err());
    }

    #[test]
    fn beaver_legality_respects_every_configured_cube_limit() {
        for (limit, value, expected) in [
            (0, 1, false),
            (2, 1, false),
            (4, 1, true),
            (4, 2, false),
            (8, 2, true),
            (32, 8, true),
            (32, 16, false),
            (64, 16, true),
            (64, 32, false),
        ] {
            let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
            state.cube_limit = limit;
            state.cube.value = value;
            assert_eq!(
                state.beaver_allowed(),
                expected,
                "unexpected Beaver legality for cube {value}, limit {limit}"
            );
        }
    }
    #[test]
    fn ogid_dead_and_unknown_cube_owners_disable_double_and_raccoon() {
        for owner_code in ['D', '?'] {
            let ogid = format!(
                "11jjjjjhhhccccc:ooddddd88866666:{owner_code}0N::W:R:0:0:7:1"
            );
            let mut state = super::super::ogid::decode_ogid(&ogid)
                .expect("decode special OGID cube owner");
            state.mode = GameMode::MoneyGame;
            state.beaver = true;
            state.phase = TurnPhase::NeedRollOrDouble;
            state.turn = Player::White;
            state.cube.owner = None;
            assert_eq!(state.ogid_cube_owner_code, Some(owner_code));
            assert!(!state.can_double(), "{owner_code} must not be treated as centered");
            assert!(state.offer_double().is_err());

            // Model a legacy completed-beaver state, which otherwise enables
            // Raccoon, to prove the special OGID owner blocks that path too.
            state.cube.owner = Some(Player::Black);
            state.cube.offered_by = None;
            state.move_history.push(TurnRecord {
                game_number: state.game_number,
                turn_index: state.turn_index,
                player: Player::Black,
                action_type: "beaver_offer".into(),
                dice: None,
                steps: vec![],
                board_before: None,
                cube_context_before: None,
                settle_value_micropoints: None,
                board_after: state.board.clone(),
            });
            assert!(!state.can_raccoon(), "{owner_code} must not enable Raccoon");
            assert!(state.offer_raccoon().is_err());
        }
    }

}


#[cfg(test)]
mod opening_roll_regression_tests {
    use super::*;

    #[test]
    fn tied_opening_roll_retries_and_then_starts_with_the_winners_dice() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);

        assert_eq!(state.roll_opening_dice(Some((4, 4))).unwrap(), (4, 4, false));
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.dice, Some(DiceRoll::new(4, 4).unwrap()));

        assert_eq!(state.roll_opening_dice(Some((6, 3))).unwrap(), (6, 3, true));
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert_eq!(state.dice, Some(DiceRoll::new(6, 3).unwrap()));
    }

    #[test]
    fn black_wins_opening_roll_and_plays_the_higher_die_first() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);

        assert_eq!(state.roll_opening_dice(Some((2, 5))).unwrap(), (2, 5, true));
        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert_eq!(state.dice, Some(DiceRoll::new(5, 2).unwrap()));
    }

    #[test]
    fn opening_roll_rejects_invalid_dice_and_non_opening_phases_without_mutation() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        assert!(state.roll_opening_dice(Some((0, 5))).is_err());
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.dice, None);

        state.phase = TurnPhase::NeedMove;
        let before = state.clone();
        assert!(state.roll_opening_dice(Some((6, 2))).is_err());
        assert_eq!(state.phase, before.phase);
        assert_eq!(state.turn, before.turn);
        assert_eq!(state.dice, before.dice);
    }
}
