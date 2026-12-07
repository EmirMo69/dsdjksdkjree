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
    ResignationOffered, // Legacy serialized phase; normalized before gameplay resumes.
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
    pub cube: CubeState,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct TurnRecord {
    pub game_number: u32,
    pub turn_index: u32,
    pub player: Player,
    pub action_type: String, // "move", "no_double", cube responses, or resignation actions
    pub dice: Option<DiceRoll>,
    pub steps: Vec<CheckerStep>,
    /// Exact pre-action board for reproducible analysis; absent only in legacy saved matches.
    #[serde(default)]
    pub board_before: Option<Board>,
    /// Exact match/cube context before this action; absent only in legacy saved matches.
    #[serde(default)]
    pub cube_context_before: Option<CubeDecisionContext>,
    pub board_after: Board,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
/// Legacy OGXM/autosave value retained only so older files remain readable.
pub enum ResignationLevel {
    Single,
    Gammon,
    Backgammon,
    Match,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize)]
/// Legacy pending-offer payload retained for backward-compatible deserialization.
pub struct ResignationOffer {
    pub offered_by: Player,
    pub level: ResignationLevel,
    pub resume_phase: TurnPhase,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MatchState {
    pub id: String,
    pub mode: GameMode,
    pub target_score: u32, // 0 for Unlimited/Money
    pub score: [u32; 2],
    pub is_crawford: bool,
    pub crawford_used: bool,
    pub jacoby: bool,
    pub beaver: bool,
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
    /// Legacy-only field; load paths clear it and restore the original turn phase.
    #[serde(default)]
    pub resignation_offer: Option<ResignationOffer>,
}

impl MatchState {
    /// Converts a pending resignation from older saves into its original playable turn.
    /// Historical move records are retained; new games no longer expose resignation.
    pub fn normalize_legacy_resignation(&mut self) -> bool {
        if self.phase != TurnPhase::ResignationOffered {
            return false;
        }
        if let Some(offer) = self.resignation_offer.take() {
            self.turn = offer.offered_by;
            self.phase = offer.resume_phase;
        } else {
            self.phase = if self.dice.is_some() {
                TurnPhase::NeedMove
            } else {
                TurnPhase::NeedRollOrDouble
            };
        }
        true
    }

    pub fn new(mode: GameMode, target_score: u32, jacoby: bool, beaver: bool) -> Self {
        Self {
            id: Uuid::new_v4().to_string(),
            mode,
            target_score: if mode == GameMode::MatchPlay { target_score.max(1) } else { 0 },
            score: [0, 0],
            is_crawford: false,
            crawford_used: false,
            jacoby: mode == GameMode::MoneyGame && jacoby,
            beaver: mode == GameMode::MoneyGame && beaver,
            cube_limit: 32,
            turn: Player::White,
            phase: TurnPhase::OpeningRoll,
            dice: None,
            board: Board::standard(),
            cube: CubeState::default(),
            game_number: 1,
            turn_index: 0,
            move_history: Vec::new(),
            last_game_winner: None,
            resignation_offer: None,
        }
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
            cube: self.cube.clone(),
        }
    }

    pub fn can_double(&self) -> bool {
        if self.phase != TurnPhase::NeedRollOrDouble
            || self.is_crawford
            || self.cube_limit == 0
            || self.cube.value >= self.cube_limit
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
                board_after: self.board.clone(),
            });
            self.award_game(offerer, GameOutcomeType::Normal, pts);
            return Ok(());
        }

        if is_beaver {
            // A beaver is a redouble to four times the original cube value.
            // The original doubler must still be allowed to take or drop it.
            if self.mode != GameMode::MoneyGame
                || !self.beaver
                || self.cube.value > 16
                || self.cube_limit == 0
                || self.cube.value.saturating_mul(4) > self.cube_limit
            {
                return Err("Beaver is not allowed here.".into());
            }
            self.cube.value *= 4;
            self.cube.owner = Some(responder);
            self.cube.offered_by = Some(responder);
            self.phase = TurnPhase::BeaverOffered;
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
                board_after: self.board.clone(),
            });
            return Ok(());
        }

        if self.cube_limit == 0 || self.cube.value.saturating_mul(2) > self.cube_limit {
            return Err("The configured cube limit prevents this take.".into());
        }
        self.cube.value *= 2;
        self.cube.owner = Some(responder);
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
            board_after: self.board.clone(),
        });
        Ok(())
    }

    /// Raccoon is the original doubler's immediate redouble response to a Beaver.
    /// Older saves represented the Beaver as already accepted; retain that path.
    pub fn can_raccoon(&self) -> bool {
        if self.mode != GameMode::MoneyGame
            || !self.beaver
            || self.cube_limit == 0
            || self.cube.value == 0
            || self.cube.value.saturating_mul(2) > self.cube_limit
            || self.cube.owner == Some(self.turn)
        {
            return false;
        }

        let pending_beaver = self.phase == TurnPhase::BeaverOffered
            && self.cube.offered_by == Some(self.turn.opponent())
            && self.cube.owner == Some(self.turn.opponent());
        let legacy_completed_beaver = self.phase == TurnPhase::NeedRollOrDouble
            && self.cube.offered_by.is_none()
            && self.move_history.last().is_some_and(|record| {
                record.game_number == self.game_number
                    && record.action_type == "beaver_offer"
                    && record.player == self.turn.opponent()
            });
        pending_beaver || legacy_completed_beaver
    }

    pub fn offer_raccoon(&mut self) -> Result<(), String> {
        if !self.can_raccoon() {
            return Err("Raccoon is only legal as the immediate response to a Beaver.".into());
        }
        let cube_context_before = self.cube_decision_context();
        let raccooner = self.turn;
        self.cube.value *= 2;
        self.cube.owner = Some(raccooner);
        self.cube.offered_by = Some(raccooner);
        self.turn = raccooner.opponent();
        self.phase = TurnPhase::CubeOffered;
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
            board_after: self.board.clone(),
        });
        Ok(())
    }

    pub fn respond_beaver(&mut self, take: bool) -> Result<(), String> {
        if self.phase != TurnPhase::BeaverOffered {
            return Err("No beaver offer is currently pending.".into());
        }
        let cube_context_before = self.cube_decision_context();
        let beaverer = self.cube.offered_by.ok_or("Missing beaver offerer.")?;
        let responder = beaverer.opponent();

        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: responder,
            action_type: if take { "beaver_take" } else { "beaver_pass" }.into(),
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before),
            board_after: self.board.clone(),
        });

        if take {
            self.cube.offered_by = None;
            self.phase = TurnPhase::NeedRollOrDouble;
            self.turn = responder;
        } else {
            // Dropping a beaver loses the value of the original double (half
            // of the four-times cube now shown in the pending beaver offer).
            let drop_points = self.cube.value / 2;
            self.award_game(beaverer, GameOutcomeType::Normal, drop_points);
        }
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
            board_after: self.board.clone(),
        });
        self.dice = None;

        if let Some((winner, mut outcome_type)) = self.board.outcome() {
            // Jacoby rule: in MoneyGame, if cube is still 1 (never doubled), gammons/BGs count as 1
            if self.jacoby && self.cube.value == 1 {
                outcome_type = GameOutcomeType::Normal;
            }
            let pts = self.cube.value * (outcome_type as u32);
            self.award_game(winner, outcome_type, pts);
        } else {
            self.turn = self.turn.opponent();
            self.phase = TurnPhase::NeedRollOrDouble;
        }
        Ok(())
    }

    pub fn offer_resignation(&mut self, level: ResignationLevel) -> Result<(), String> {
        if !matches!(self.phase, TurnPhase::NeedRollOrDouble | TurnPhase::NeedMove) {
            return Err("Resignation can only be offered during an active turn.".into());
        }
        let loser = self.turn;
        if self.resignation_offer.is_some() {
            return Err("A resignation offer is already pending.".into());
        }
        if level == ResignationLevel::Match
            && (self.mode != GameMode::MatchPlay || self.target_score == 0)
        {
            return Err("Whole-match resignation is available only in a match.".into());
        }
        if !matches!(level, ResignationLevel::Single | ResignationLevel::Match)
            && self.board.off[loser.index()] != 0
        {
            return Err("Gammon or backgammon resignation is unavailable after bearing off a checker.".into());
        }
        if level == ResignationLevel::Backgammon {
            let loser_in_winner_home = self.board.bar[loser.index()] > 0
                || (19..=24u8).any(|point| self.board.relative_at(loser, point) > 0);
            if !loser_in_winner_home {
                return Err("Backgammon resignation is unavailable: no checker is on the bar or in the winner's home board.".into());
            }
        }

        let cube_context_before = self.cube_decision_context();
        let resume_phase = self.phase;
        self.resignation_offer = Some(ResignationOffer { offered_by: loser, level, resume_phase });
        self.phase = TurnPhase::ResignationOffered;
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: loser,
            action_type: "resignation_offer".into(),
            dice: self.dice,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before.clone()),
            board_after: self.board.clone(),
        });
        Ok(())
    }

    pub fn respond_resignation(&mut self, accept: bool) -> Result<(), String> {
        if self.phase != TurnPhase::ResignationOffered {
            return Err("No resignation offer is currently pending.".into());
        }
        let offer = self.resignation_offer.ok_or("Missing resignation offer details.")?;
        let responder = offer.offered_by.opponent();
        let cube_context_before = self.cube_decision_context();
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: responder,
            action_type: match (offer.level, accept) {
                (ResignationLevel::Match, true) => "match_resignation_accept",
                (ResignationLevel::Match, false) => "match_resignation_reject",
                (_, true) => "resignation_accept",
                (_, false) => "resignation_reject",
            }.into(),
            dice: self.dice,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before.clone()),
            board_after: self.board.clone(),
        });
        self.resignation_offer = None;
        if accept {
            self.dice = None;
            if offer.level == ResignationLevel::Match {
                let points_to_finish_match = self.target_score.saturating_sub(self.score[responder.index()]);
                self.award_game(responder, GameOutcomeType::Normal, points_to_finish_match);
            } else {
                let mut outcome = match offer.level {
                    ResignationLevel::Single => GameOutcomeType::Normal,
                    ResignationLevel::Gammon => GameOutcomeType::Gammon,
                    ResignationLevel::Backgammon => GameOutcomeType::Backgammon,
                    ResignationLevel::Match => unreachable!("match resignation handled above"),
                };
                if self.jacoby && self.cube.value == 1 {
                    outcome = GameOutcomeType::Normal;
                }
                let points = self.cube.value * (outcome as u32);
                self.award_game(responder, outcome, points);
            }
        } else {
            self.phase = offer.resume_phase;
        }
        Ok(())
    }

    fn award_game(&mut self, winner: Player, outcome_type: GameOutcomeType, pts: u32) {
        self.score[winner.index()] += pts;
        self.last_game_winner = Some((winner, outcome_type, pts));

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
        self.dice = None;
        self.turn = Player::White;
        self.phase = TurnPhase::OpeningRoll;
        self.last_game_winner = None;
        self.resignation_offer = None;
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
    fn beaver_creates_a_pending_decision_for_the_original_doubler() {
        let state = beaver_offer();
        assert_eq!(state.phase, TurnPhase::BeaverOffered);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 4);
        assert_eq!(state.cube.owner, Some(Player::Black));
        assert_eq!(state.cube.offered_by, Some(Player::Black));
        assert_eq!(state.move_history.last().unwrap().action_type, "beaver_offer");
        assert!(state.can_raccoon());
    }

    #[test]
    fn taking_beaver_resumes_play_without_leaving_a_raccoon_option() {
        let mut state = beaver_offer();
        state.respond_beaver(true).unwrap();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 4);
        assert_eq!(state.cube.owner, Some(Player::Black));
        assert_eq!(state.cube.offered_by, None);
        assert_eq!(state.move_history.last().unwrap().action_type, "beaver_take");
        assert!(!state.can_raccoon());
    }

    #[test]
    fn dropping_beaver_awards_twice_the_original_cube_to_the_beaverer() {
        let mut state = beaver_offer();
        state.respond_beaver(false).unwrap();
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert_eq!(state.last_game_winner, Some((Player::Black, GameOutcomeType::Normal, 2)));
    }

    #[test]
    fn raccoon_redoubles_to_eight_and_opens_a_real_cube_response() {
        let mut state = beaver_offer();
        state.offer_raccoon().unwrap();
        assert_eq!(state.phase, TurnPhase::CubeOffered);
        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.cube.value, 8);
        assert_eq!(state.cube.owner, Some(Player::White));
        assert_eq!(state.cube.offered_by, Some(Player::White));
        assert_eq!(state.move_history.last().unwrap().action_type, "raccoon_offer");
        assert!(!state.can_raccoon());

        state.respond_double(true, false).unwrap();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 16);
        assert_eq!(state.cube.owner, Some(Player::Black));
        assert_eq!(state.cube.offered_by, None);
    }

    #[test]
    fn raccoon_is_not_available_after_the_beaver_has_been_taken() {
        let mut state = beaver_offer();
        state.respond_beaver(true).unwrap();
        assert!(!state.can_raccoon());
        assert!(state.offer_raccoon().is_err());
    }

    #[test]
    fn pending_beaver_and_raccoon_states_survive_saved_match_json_round_trip() {
        let state = beaver_offer();
        let json = serde_json::to_string(&state).expect("serialize pending beaver");
        let mut restored: MatchState =
            serde_json::from_str(&json).expect("restore pending beaver");
        assert_eq!(restored.phase, TurnPhase::BeaverOffered);
        assert!(restored.can_raccoon());
        restored.offer_raccoon().unwrap();

        let json = serde_json::to_string(&restored).expect("serialize pending raccoon");
        let restored: MatchState =
            serde_json::from_str(&json).expect("restore pending raccoon");
        assert_eq!(restored.phase, TurnPhase::CubeOffered);
        assert_eq!(restored.cube.offered_by, Some(Player::White));
        assert_eq!(restored.cube.value, 8);
    }

    #[test]
    fn legacy_completed_beaver_save_keeps_its_raccoon_compatibility() {
        let mut state = beaver_offer();
        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube.offered_by = None;
        assert!(state.can_raccoon());
        state.offer_raccoon().unwrap();
        assert_eq!(state.phase, TurnPhase::CubeOffered);
        assert_eq!(state.cube.offered_by, Some(Player::White));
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
}
