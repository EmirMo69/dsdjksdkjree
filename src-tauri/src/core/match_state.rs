use serde::{Deserialize, Serialize};
use uuid::Uuid;

use super::board::{Board, GameOutcomeType, Player};
use super::dice::DiceRoll;
use super::clock::{now_ms, ClockState, TimeoutRule};
use super::movegen::{generate_legal_moves, validate_and_apply_step_sequence, CheckerStep};

/// A Crawford game is due exactly once, at the first completed-game boundary
/// where either player is one-away. The same predicate is used by validation
/// and the next-game transition to prevent lifecycle rules from drifting.
fn is_first_crawford_score(target_score: u32, score: [u32; 2], crawford_used: bool) -> bool {
    target_score > 1
        && !crawford_used
        && score
            .iter()
            .any(|points| target_score.saturating_sub(*points) == 1)
}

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
    ResignationOffered,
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

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CubeDecisionContext {
    pub mode: GameMode,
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
    /// Resignation scope on offer and response events; absent on legacy records and other actions.
    #[serde(default)]
    pub resignation_level: Option<ResignationLevel>,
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
/// The scope of a player's resignation offer.
pub enum ResignationLevel {
    Single,
    Gammon,
    Backgammon,
    Match,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
/// Pending resignation offer; only the opponent may respond.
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
    pub turn: Player,
    pub phase: TurnPhase,
    pub dice: Option<DiceRoll>,
    pub board: Board,
    pub cube: CubeState,
    #[serde(default)]
    pub cube_disabled_for_game: bool,
    pub game_number: u32,
    pub turn_index: u32,
    pub move_history: Vec<TurnRecord>,
    pub last_game_winner: Option<(Player, GameOutcomeType, u32)>,
    /// Legacy-only field; load paths clear it and restore the original turn phase.
    #[serde(default)]
    pub resignation_offer: Option<ResignationOffer>,
    #[serde(default)]
    pub clock: ClockState,
}

impl MatchState {

    /// Validate structural invariants shared by all persisted and imported
    /// match-state entry points. This deliberately does not validate history;
    /// OGXM history has its own chain validator.
    pub fn validate_for_play(&self) -> Result<(), String> {
        if self.id.trim().is_empty() {
            return Err("Match ID cannot be empty.".into());
        }
        if !self.board.is_valid() {
            return Err("Each player must have exactly fifteen checkers.".into());
        }
        if self.board.is_game_over()
            && !matches!(self.phase, TurnPhase::GameOver | TurnPhase::MatchOver)
        {
            return Err("A terminal checker board cannot remain in an active Play phase.".into());
        }
        if self.game_number == 0 {
            return Err("Game number must be at least one.".into());
        }
        if self.cube.value == 0 || self.cube.value > 64 || !self.cube.value.is_power_of_two() {
            return Err("Doubling cube must be a power of two between 1 and 64.".into());
        }
        match self.mode {
            GameMode::MatchPlay if self.target_score == 0 =>
                return Err("Match Play requires a positive target score.".into()),
            GameMode::MoneyGame | GameMode::FreePlay if self.target_score != 0 =>
                return Err("Money Game and Free Play must not have a match target.".into()),
            _ => {}
        }
        self.clock.config.validate()?;
        if self.mode != GameMode::MoneyGame && (self.jacoby || self.beaver) {
            return Err("Jacoby and Beaver rules are available only in Money Game.".into());
        }
        if self.mode != GameMode::MatchPlay && (self.is_crawford || self.crawford_used) {
            return Err("Crawford state is available only in Match Play.".into());
        }
        if self.is_crawford && self.crawford_used {
            return Err("A match cannot be in Crawford game after Crawford has already been used.".into());
        }
        if self.is_crawford && self.target_score <= 1 {
            return Err("A one-point match cannot have a Crawford game.".into());
        }
        if self.mode == GameMode::MatchPlay
            && !matches!(self.phase, TurnPhase::GameOver | TurnPhase::MatchOver)
        {
            let expected_crawford = is_first_crawford_score(
                self.target_score,
                self.score,
                self.crawford_used,
            );
            if self.is_crawford != expected_crawford {
                return Err("An active Match Play game must be Crawford exactly when the first one-away score is reached.".into());
            }
        }
        if self.mode == GameMode::MatchPlay {
            let white_reached_target = self.score[Player::White.index()] >= self.target_score;
            let black_reached_target = self.score[Player::Black.index()] >= self.target_score;
            if white_reached_target && black_reached_target {
                return Err("Both players cannot have reached the match target.".into());
            }
            if (self.phase == TurnPhase::MatchOver) != (white_reached_target || black_reached_target) {
                return Err("Match phase must agree with whether exactly one player reached the target score.".into());
            }
        } else if self.phase == TurnPhase::MatchOver {
            return Err("Match-over phase is available only in Match Play.".into());
        }
        if let Some(dice) = self.dice {
            if !(1..=6).contains(&dice.d1) || !(1..=6).contains(&dice.d2) {
                return Err("Dice values must be between 1 and 6.".into());
            }
        }
        match self.phase {
            TurnPhase::OpeningRoll => {
                if self.dice.is_some_and(|dice| dice.d1 != dice.d2) {
                    return Err("Opening-roll dice must be tied until the opening roll is resolved.".into());
                }
                if self.cube.value != 1 || self.cube.owner.is_some()
                    || self.cube.offered_by.is_some() || self.resignation_offer.is_some()
                {
                    return Err("Opening roll must start with a centered one-point cube and no pending offers.".into());
                }
            }
            TurnPhase::NeedRollOrDouble => {
                if self.dice.is_some() || self.resignation_offer.is_some() {
                    return Err("Pre-roll phase cannot contain dice or a pending resignation.".into());
                }
                if self.cube.offered_by.is_some() {
                    return Err("Pre-roll phase cannot contain a pending cube offer.".into());
                }
            }
            TurnPhase::NeedMove => {
                if self.dice.is_none() || self.cube.offered_by.is_some() || self.resignation_offer.is_some() {
                    return Err("Move phase requires valid dice and no pending cube or resignation offer.".into());
                }
            }
            TurnPhase::CubeOffered => {
                let offerer = self.cube.offered_by;
                let offerer = offerer.ok_or("Cube-offered phase is missing its offerer.")?;
                if self.dice.is_some()
                    || self.turn != offerer.opponent()
                    || self.cube.owner.is_some_and(|owner| owner != offerer)
                    || self.cube.value >= 64
                    || self.is_crawford
                    || (self.mode == GameMode::MatchPlay
                        && self.target_score.saturating_sub(self.score[offerer.index()]) <= self.cube.value)
                    || self.resignation_offer.is_some()
                {
                    return Err("Cube-offered phase requires the responder to be on turn and a legal pre-roll double by the offerer: centered or offerer-owned cube below 64, outside Crawford, with sufficient match-away points, and no dice or resignation offer.".into());
                }
            }
            TurnPhase::BeaverOffered => {
                let beaverer = self.cube.offered_by;
                if self.mode != GameMode::MoneyGame || !self.beaver || self.dice.is_some()
                    || beaverer.is_none()
                    || self.cube.owner != beaverer
                    || beaverer != Some(self.turn.opponent())
                    || !(4..=64).contains(&self.cube.value)
                    || self.cube.value % 4 != 0
                    || self.resignation_offer.is_some()
                {
                    return Err("Beaver-offered phase has inconsistent Money Game cube ownership, responder turn, value, or transient state.".into());
                }
            }
            TurnPhase::ResignationOffered => {
                if self.cube.offered_by.is_some() {
                    return Err("A resignation offer cannot overlap a pending cube offer.".into());
                }
                let offer = self.resignation_offer.ok_or("Resignation-offered phase is missing offer metadata.")?;
                if offer.offered_by != self.turn
                    || !matches!(offer.resume_phase, TurnPhase::NeedRollOrDouble | TurnPhase::NeedMove)
                    || (offer.resume_phase == TurnPhase::NeedMove) != self.dice.is_some()
                    || (offer.level == ResignationLevel::Match && self.mode != GameMode::MatchPlay)
                    || (matches!(offer.level, ResignationLevel::Gammon | ResignationLevel::Backgammon)
                        && self.board.off[offer.offered_by.index()] != 0)
                    || (offer.level == ResignationLevel::Backgammon
                        && (self.board.off[offer.offered_by.opponent().index()] != 0
                            || (self.board.bar[offer.offered_by.index()] == 0
                                && !(19..=24u8).any(|point| self.board.relative_at(offer.offered_by, point) > 0))))
                {
                    return Err("Pending resignation metadata is inconsistent with the match position.".into());
                }
            }
            TurnPhase::GameOver | TurnPhase::MatchOver => {
                if self.dice.is_some() || self.resignation_offer.is_some() {
                    return Err("Completed game cannot retain dice or a pending resignation.".into());
                }
            }
        }
        Ok(())
    }

    /// Migration helper for old save formats that treated pending resignation offers
    /// as non-resumable. Live Play preserves active offers and does not call this helper.
    pub fn normalize_legacy_resignation(&mut self) -> bool {
        if self.phase != TurnPhase::ResignationOffered || self.resignation_offer.is_some() {
            // Offers with metadata are current, resumable Play state. Only
            // legacy offers that lack metadata need migration.
            return false;
        }
        self.phase = if self.dice.is_some() {
            TurnPhase::NeedMove
        } else {
            TurnPhase::NeedRollOrDouble
        };
        true
    }

    /// Normalize an imported external record whose resignation offers are not
    /// part of the resumable in-app Play protocol.
    pub fn normalize_imported_resignation(&mut self) -> bool {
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
            turn: Player::White,
            phase: TurnPhase::OpeningRoll,
            dice: None,
            board: Board::standard(),
            cube: CubeState::default(),
            cube_disabled_for_game: false,
            game_number: 1,
            turn_index: 0,
            move_history: Vec::new(),
            last_game_winner: None,
            resignation_offer: None,
            clock: ClockState::default(),
        }
    }

    pub fn cube_decision_context(&self) -> CubeDecisionContext {
        CubeDecisionContext {
            mode: self.mode,
            target_score: self.target_score,
            score: self.score,
            is_crawford: self.is_crawford,
            jacoby: self.jacoby,
            beaver: self.beaver,
            cube: self.cube.clone(),
        }
    }

    pub fn can_double(&self) -> bool {
        if self.cube_disabled_for_game || self.phase != TurnPhase::NeedRollOrDouble || self.dice.is_some()
            || self.cube.offered_by.is_some() || self.is_crawford || self.cube.value == 0
            || self.cube.value >= 64 || !self.cube.value.is_power_of_two() {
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
        let offerer = self.turn;
        self.cube.offered_by = Some(offerer);
        self.phase = TurnPhase::CubeOffered;
        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: offerer,
            action_type: "double_offer".into(),
            resignation_level: None,
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before.clone()),
            board_after: self.board.clone(),
        });
        // The responder is now on turn while the offer remains pending.
        self.turn = offerer.opponent();
        Ok(())
    }

    pub fn respond_double(&mut self, take: bool, is_beaver: bool) -> Result<(), String> {
        if self.phase != TurnPhase::CubeOffered {
            return Err("No cube offer is currently pending.".into());
        }
        let offerer = self.cube.offered_by.ok_or("Missing cube offerer.")?;
        if self.turn != offerer.opponent() || self.dice.is_some() || self.cube.value == 0
            || self.cube.value >= 64 || !self.cube.value.is_power_of_two()
            || self.cube.owner.is_some_and(|owner| owner != offerer)
            || self.is_crawford
            || (self.mode == GameMode::MatchPlay
                && self.target_score.saturating_sub(self.score[offerer.index()]) <= self.cube.value)
        { return Err("The pending cube offer is not valid for this game state.".into()); }
        if is_beaver && (!take || self.mode != GameMode::MoneyGame || !self.beaver || self.cube.value > 16)
        { return Err("Beaver is only valid as an enabled Money Game take.".into()); }
        let cube_context_before = self.cube_decision_context();
        let responder = offerer.opponent();

        if !take {
            let pts = self.cube.value;
            self.turn_index += 1;
            self.move_history.push(TurnRecord {
                game_number: self.game_number,
                turn_index: self.turn_index,
                player: responder,
                action_type: "double_pass".into(),
                resignation_level: None,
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
                resignation_level: None,
                dice: None,
                steps: vec![],
                board_before: Some(self.board.clone()),
                cube_context_before: Some(cube_context_before.clone()),
                board_after: self.board.clone(),
            });
            return Ok(());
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
            resignation_level: None,
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before.clone()),
            board_after: self.board.clone(),
        });
        Ok(())
    }

    pub fn respond_beaver(&mut self, take: bool) -> Result<(), String> {
        if self.phase != TurnPhase::BeaverOffered {
            return Err("No beaver offer is currently pending.".into());
        }
        let beaverer = self.cube.offered_by.ok_or("Missing beaver offerer.")?;
        if self.mode != GameMode::MoneyGame || !self.beaver || self.cube.owner != Some(beaverer)
            || self.turn != beaverer.opponent() || self.dice.is_some()
            || !(4..=64).contains(&self.cube.value) || !self.cube.value.is_power_of_two() || self.cube.value % 4 != 0
        { return Err("The pending beaver offer is not valid for this game state.".into()); }
        let cube_context_before = self.cube_decision_context();
        let responder = beaverer.opponent();

        self.turn_index += 1;
        self.move_history.push(TurnRecord {
            game_number: self.game_number,
            turn_index: self.turn_index,
            player: responder,
            action_type: if take { "beaver_take" } else { "beaver_pass" }.into(),
            resignation_level: None,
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
            resignation_level: None,
            dice: None,
            steps: vec![],
            board_before: Some(self.board.clone()),
            cube_context_before: Some(cube_context_before),
            board_after: self.board.clone(),
        });
    }

    /// Resolve a position imported directly into NeedMove when the current player
    /// has no legal checker move. Live dice rolls already do this in apply_rolled_dice;
    /// XGID/OGID imports must not leave the board stuck on an unplayable turn.
    pub fn resolve_forced_pass_if_needed(&mut self) -> Result<bool, String> {
        if self.phase != TurnPhase::NeedMove {
            return Ok(false);
        }
        let roll = self.dice.ok_or("Move phase requires dice.")?;
        DiceRoll::new(roll.d1, roll.d2)?;
        if !self.board.is_valid() {
            return Err("Cannot resolve a forced pass on an invalid board.".into());
        }
        let legal = generate_legal_moves(&self.board, self.turn, roll);
        if legal.len() == 1 && legal[0].steps.is_empty() {
            self.apply_rolled_dice(roll);
            return Ok(true);
        }
        Ok(false)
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
                resignation_level: None,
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
        if self.phase != TurnPhase::NeedRollOrDouble
            || self.dice.is_some()
            || self.cube.offered_by.is_some()
        {
            return Err("Cannot roll dice in current phase or with a pending/stale decision.".into());
        }
        if !self.board.is_valid() {
            return Err("Cannot roll dice on an invalid board.".into());
        }
        // Validate injected/test dice before recording a no-double decision or
        // mutating the live turn. Random rolls are generated by the trusted RNG.
        if let Some(roll) = custom_dice {
            DiceRoll::new(roll.d1, roll.d2)?;
        }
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
        self.record_no_double_decision();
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
        if !self.board.is_valid() {
            return Err("Cannot resolve an opening roll on an invalid board.".into());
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
        if steps.is_empty() {
            return Err("An empty checker move cannot be committed; forced passes are resolved when dice are rolled.".into());
        }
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
            resignation_level: None,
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
        // Do not create a pending offer that cannot be resumed after a decline.
        // Imported/legacy states may have a phase/dice mismatch or invalid dice.
        let turn_state_is_valid = match self.phase {
            TurnPhase::NeedRollOrDouble => self.dice.is_none(),
            TurnPhase::NeedMove => self.dice.is_some_and(|dice| {
                (1..=6).contains(&dice.d1) && (1..=6).contains(&dice.d2)
            }),
            _ => false,
        };
        if !turn_state_is_valid {
            return Err("Cannot offer resignation from an inconsistent turn state.".into());
        }
        let loser = self.turn;
        if self.cube.offered_by.is_some() {
            return Err("Cannot offer resignation while a cube offer is pending.".into());
        }
        if self.resignation_offer.is_some() {
            return Err("A resignation offer is already pending.".into());
        }
        if level == ResignationLevel::Match
            && (self.mode != GameMode::MatchPlay || self.target_score == 0)
        {
            return Err("Whole-match resignation is available only in a match.".into());
        }
        if matches!(level, ResignationLevel::Gammon | ResignationLevel::Backgammon)
            && self.board.off[loser.index()] != 0
        {
            return Err("Gammon or backgammon resignation is unavailable after bearing off a checker.".into());
        }
        if level == ResignationLevel::Backgammon
            && self.board.off[loser.opponent().index()] != 0
        {
            return Err("Backgammon resignation is unavailable after the opponent has borne off a checker.".into());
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
            resignation_level: Some(level),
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
        let valid_resume = match offer.resume_phase {
            TurnPhase::NeedRollOrDouble => self.dice.is_none(),
            TurnPhase::NeedMove => self.dice.is_some_and(|dice| {
                (1..=6).contains(&dice.d1) && (1..=6).contains(&dice.d2)
            }),
            _ => false,
        };
        let valid_level = match offer.level {
            ResignationLevel::Match => self.mode == GameMode::MatchPlay && self.target_score > 0,
            ResignationLevel::Single => true,
            ResignationLevel::Gammon => self.board.off[offer.offered_by.index()] == 0,
            ResignationLevel::Backgammon => self.board.off[offer.offered_by.index()] == 0
                && self.board.off[offer.offered_by.opponent().index()] == 0
                && (self.board.bar[offer.offered_by.index()] > 0 || (19..=24u8).any(|p| self.board.relative_at(offer.offered_by, p) > 0)),
        };
        if self.cube.offered_by.is_some()
            || offer.offered_by != self.turn
            || !valid_resume
            || !valid_level
        {
            return Err("The pending resignation offer is not valid for this game state.".into());
        }
        let responder = offer.offered_by.opponent();
        let cube_context_before = self.cube_decision_context();
        // Backfill the offer's scope when responding to a legacy saved match
        // whose historical offer predates the structured resignation field.
        let game_number = self.game_number;
        if let Some(previous_offer) = self.move_history.last_mut().filter(|record| {
            record.game_number == game_number
                && record.action_type == "resignation_offer"
                && record.player == offer.offered_by
        }) {
            previous_offer.resignation_level = Some(offer.level);
        }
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
            resignation_level: Some(offer.level),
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

    pub fn award_game(&mut self, winner: Player, outcome_type: GameOutcomeType, pts: u32) {
        self.clock.running = false;
        self.clock.paused = false;
        // Keep cube.offered_by as the terminal pass marker: OGID encodes a
        // completed double/Beaver pass with cube action "P". The full offer
        // and response context is also retained in move_history.
        self.resignation_offer = None;
        self.dice = None;
        // Money Game scores can accumulate indefinitely, and imported match
        // records may already be near the u32 limit. Never let a completed game
        // wrap the persisted score back to zero (or panic in debug builds).
        self.score[winner.index()] = self.score[winner.index()].saturating_add(pts);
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

    pub fn resolve_clock_timeout(&mut self) -> Result<(), String> {
        let loser = self.clock.timed_out_by.ok_or("Clock has not expired.")?;
        let winner = loser.opponent();
        match self.clock.config.timeout_rule {
            TimeoutRule::ForfeitMatch if self.mode == GameMode::MatchPlay => {
                self.score[winner.index()] = self.target_score;
                self.phase = TurnPhase::MatchOver;
                self.dice = None;
                self.resignation_offer = None;
                self.clock.running = false;
                self.clock.paused = false;
            }
            TimeoutRule::PenaltyPoints if self.mode == GameMode::MatchPlay => {
                let penalty = self.clock.config.timeout_penalty_points.max(1);
                self.score[winner.index()] = self.score[winner.index()].saturating_add(penalty);
                if self.score[winner.index()] >= self.target_score {
                    self.score[winner.index()] = self.target_score;
                    self.phase = TurnPhase::MatchOver;
                    self.clock.running = false;
                    self.clock.paused = false;
                } else {
                    if self.score[winner.index()] == self.target_score.saturating_sub(1) {
                        self.cube_disabled_for_game = true;
                    }
                    self.clock.remaining_ms[loser.index()] = self.clock.initial_time_ms / 2;
                    self.clock.timed_out_by = None;
                    self.clock.turn_elapsed_ms = 0;
                    self.clock.delay_remaining_ms = self.clock.config.delay_seconds as u64 * 1000;
                    self.clock.resume(now_ms(), loser);
                }
            }
            _ => {
                self.dice = None;
                self.resignation_offer = None;
                // Timing out while responding to a Beaver is equivalent to
                // dropping it: the beaverer wins half of the displayed cube.
                let points = if self.phase == TurnPhase::BeaverOffered {
                    (self.cube.value / 2).max(1)
                } else {
                    self.cube.value
                };
                self.award_game(winner, GameOutcomeType::Normal, points);
                self.clock.running = false;
            }
        }
        Ok(())
    }

    pub fn start_next_game(&mut self) -> Result<(), String> {
        if self.phase != TurnPhase::GameOver {
            return Err("Current game is not over.".into());
        }
        if self.mode == GameMode::MatchPlay
            && (self.target_score == 0
                || self.score.iter().any(|score| *score >= self.target_score))
        {
            return Err("The match is already complete or has an invalid target score.".into());
        }
        if self.is_crawford {
            self.is_crawford = false;
            self.crawford_used = true;
        } else if self.mode == GameMode::MatchPlay {
            self.is_crawford = is_first_crawford_score(
                self.target_score,
                self.score,
                self.crawford_used,
            );
        }

        self.game_number += 1;
        self.turn_index = 0;
        self.board = Board::standard();
        self.cube = CubeState::default();
        self.cube_disabled_for_game = false;
        self.dice = None;
        self.turn = Player::White;
        self.phase = TurnPhase::OpeningRoll;
        self.last_game_winner = None;
        self.resignation_offer = None;
        self.clock.reset_for_game(self.target_score, self.turn, now_ms());
        Ok(())
    }
}



#[cfg(test)]
mod clock_timeout_tests {
    use super::*;
    use crate::core::clock::{ClockConfig, ClockMode, ClockState, TimeoutRule};

    #[test]
    fn cube_response_timeout_is_equivalent_to_passing_the_cube() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.clock.timed_out_by = Some(Player::Black);
        state.resolve_clock_timeout().unwrap();
        assert_eq!(state.last_game_winner, Some((Player::White, GameOutcomeType::Normal, 1)));
        assert_eq!(state.phase, TurnPhase::GameOver);
    }

    #[test]
    fn beaver_response_timeout_uses_the_beaver_drop_value_not_the_full_cube() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();
        assert_eq!(state.phase, TurnPhase::BeaverOffered);
        assert_eq!(state.cube.value, 4);
        state.clock.timed_out_by = Some(Player::White);
        state.resolve_clock_timeout().unwrap();
        assert_eq!(state.last_game_winner, Some((Player::Black, GameOutcomeType::Normal, 2)));
        assert_eq!(state.phase, TurnPhase::GameOver);
    }

    #[test]
    fn resignation_response_timeout_awards_the_game_to_the_offerer() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Single).unwrap();
        state.clock.timed_out_by = Some(Player::Black);
        state.resolve_clock_timeout().unwrap();
        assert_eq!(state.last_game_winner, Some((Player::White, GameOutcomeType::Normal, 1)));
        assert_eq!(state.resignation_offer, None);
        assert_eq!(state.phase, TurnPhase::GameOver);
    }

    #[test]
    fn wbgf_timeout_forfeits_the_match_not_only_the_current_game() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.clock = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();
        state.clock.timed_out_by = Some(Player::White);
        state.clock.running = false;
        state.resolve_clock_timeout().unwrap();
        assert_eq!(state.score, [0, 5]);
        assert_eq!(state.phase, TurnPhase::MatchOver);
        state.validate_for_play().unwrap();
    }

    #[test]
    fn xg2_game_loss_policy_awards_only_the_current_game() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Bronstein;
        config.base_time_seconds = 300;
        config.reserve_per_point_seconds = 0;
        config.timeout_rule = TimeoutRule::LoseGame;
        state.clock = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        state.clock.timed_out_by = Some(Player::White);
        state.resolve_clock_timeout().unwrap();
        assert_eq!(state.score[Player::Black.index()], 1);
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert!(!state.clock.running);
    }


    #[test]
    fn xg2_penalty_points_award_score_and_return_half_the_base_time() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Custom;
        config.base_time_seconds = 300;
        config.reserve_per_point_seconds = 0;
        config.timeout_rule = TimeoutRule::PenaltyPoints;
        config.timeout_penalty_points = 2;
        state.clock = ClockState::new(config, 5, Player::White, 1_000).unwrap();
        state.clock.timed_out_by = Some(Player::White);
        state.clock.running = false;
        state.resolve_clock_timeout().unwrap();
        assert_eq!(state.score[Player::Black.index()], 2);
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.clock.remaining_ms[Player::White.index()], 150_000);
        assert!(state.clock.running);
        assert_eq!(state.clock.timed_out_by, None);
    }

    #[test]
    fn penalty_points_disable_the_cube_when_the_opponent_reaches_one_away() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.score = [0, 2];
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Custom;
        config.base_time_seconds = 300;
        config.reserve_per_point_seconds = 0;
        config.timeout_rule = TimeoutRule::PenaltyPoints;
        config.timeout_penalty_points = 2;
        state.clock = ClockState::new(config, 5, Player::White, 1_000).unwrap();
        state.clock.timed_out_by = Some(Player::White);
        state.clock.running = false;
        state.resolve_clock_timeout().unwrap();
        assert_eq!(state.score[Player::Black.index()], 4);
        assert!(state.cube_disabled_for_game);
        assert!(!state.can_double());
    }

    #[test]
    fn clock_state_is_backward_compatible_with_legacy_match_json() {
        let state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let mut value = serde_json::to_value(state).unwrap();
        value.as_object_mut().unwrap().remove("clock");
        value.as_object_mut().unwrap().remove("cube_disabled_for_game");
        let restored: MatchState = serde_json::from_value(value).unwrap();
        assert_eq!(restored.clock.config.mode, ClockMode::Disabled);
    }
}

#[cfg(test)]
mod score_saturation_tests {
    use super::*;

    #[test]
    fn awarding_a_game_saturates_cumulative_money_game_score_instead_of_wrapping() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.score[Player::White.index()] = u32::MAX - 1;

        state.award_game(Player::White, GameOutcomeType::Normal, 3);

        assert_eq!(state.score[Player::White.index()], u32::MAX);
        assert_eq!(state.phase, TurnPhase::GameOver);
    }

    #[test]
    fn reaching_the_maximum_match_target_does_not_overflow_the_score() {
        let mut state = MatchState::new(GameMode::MatchPlay, u32::MAX, false, false);
        state.score[Player::White.index()] = u32::MAX - 1;

        state.award_game(Player::White, GameOutcomeType::Normal, 3);

        assert_eq!(state.score[Player::White.index()], u32::MAX);
        assert_eq!(state.phase, TurnPhase::MatchOver);
    }
}

#[cfg(test)]
mod play_transition_atomicity_tests {
    use super::*;

    #[test]
    fn invalid_board_rejects_normal_and_opening_rolls_without_mutation() {
        let mut normal = MatchState::new(GameMode::FreePlay, 0, false, false);
        normal.phase = TurnPhase::NeedRollOrDouble;
        normal.board.points[0] = i8::MIN;
        let normal_before = serde_json::to_string(&normal).unwrap();
        assert!(normal.roll_dice(Some(DiceRoll::new(4, 2).unwrap())).is_err());
        assert_eq!(serde_json::to_string(&normal).unwrap(), normal_before);

        let mut opening = MatchState::new(GameMode::FreePlay, 0, false, false);
        opening.board.points[0] = i8::MIN;
        let opening_before = serde_json::to_string(&opening).unwrap();
        assert!(opening.roll_opening_dice(Some((6, 2))).is_err());
        assert_eq!(serde_json::to_string(&opening).unwrap(), opening_before);
    }

    #[test]
    fn invalid_injected_roll_does_not_record_no_double_or_mutate_play_state() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        let before = serde_json::to_value(&state).unwrap();

        let invalid = DiceRoll { d1: 0, d2: 6 };
        assert!(state.roll_dice(Some(invalid)).is_err());

        assert_eq!(serde_json::to_value(&state).unwrap(), before);
        assert!(state.move_history.is_empty());
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.turn, Player::White);
        assert!(state.dice.is_none());
    }

    #[test]
    fn rejected_move_sequence_preserves_board_dice_turn_phase_and_history() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(1, 2).unwrap());
        let before = serde_json::to_value(&state).unwrap();

        assert!(state.apply_move(Vec::new()).is_err());

        assert_eq!(serde_json::to_value(&state).unwrap(), before);
        assert_eq!(state.board, Board::standard());
        assert_eq!(state.dice, Some(DiceRoll::new(1, 2).unwrap()));
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert!(state.move_history.is_empty());
    }

    #[test]
    fn empty_move_cannot_bypass_forced_pass_resolution() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let mut board = Board::empty();
        board.bar[Player::White.index()] = 1;
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 3;
        for point in 1..=6 {
            board.set_relative_at(Player::Black, point, 2);
        }
        assert!(board.is_valid());

        state.board = board;
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(1, 2).unwrap());
        let legal = generate_legal_moves(&state.board, state.turn, state.dice.unwrap());
        assert_eq!(legal.len(), 1);
        assert!(legal[0].steps.is_empty());
        let before = serde_json::to_value(&state).unwrap();

        assert!(state.apply_move(Vec::new()).is_err());

        assert_eq!(serde_json::to_value(&state).unwrap(), before);
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.dice, Some(DiceRoll::new(1, 2).unwrap()));
        assert!(state.move_history.is_empty());
    }

    #[test]
    fn incomplete_or_mid_sequence_invalid_moves_are_rejected_atomically() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        let roll = DiceRoll::new(1, 2).unwrap();
        state.dice = Some(roll);

        let legal = generate_legal_moves(&state.board, state.turn, roll);
        assert!(!legal.is_empty());
        assert!(legal.iter().all(|sequence| sequence.steps.len() == 2));
        let first = legal[0].steps[0];

        let rejected_sequences = [
            vec![first],
            vec![first, CheckerStep { from: 25, to: 24, hit: false }],
        ];
        for steps in rejected_sequences {
            let before = serde_json::to_value(&state).unwrap();
            assert!(state.apply_move(steps).is_err());
            assert_eq!(serde_json::to_value(&state).unwrap(), before);
        }
    }
}


#[cfg(test)]
mod match_state_validation_tests {
    use super::*;
    use crate::core::encode_ogid;

    #[test]
    fn validates_a_new_match_and_allows_a_tied_opening_roll() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        assert!(state.validate_for_play().is_ok());
        state.dice = Some(DiceRoll::new(4, 4).unwrap());
        assert!(state.validate_for_play().is_ok());
    }

    #[test]
    fn terminal_checker_board_is_rejected_in_active_play_phases() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.board = Board::empty();
        state.board.off[Player::White.index()] = 15;
        state.board.off[Player::Black.index()] = 14;
        state.board.set_relative_at(Player::Black, 1, 1);
        assert!(state.board.is_valid());
        assert!(state.board.is_game_over());

        state.phase = TurnPhase::NeedRollOrDouble;
        assert!(state.validate_for_play().unwrap_err().contains("terminal checker board"));

        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(3, 1).unwrap());
        assert!(state.validate_for_play().unwrap_err().contains("terminal checker board"));

        state.phase = TurnPhase::GameOver;
        state.dice = None;
        assert!(state.validate_for_play().is_ok());
    }

    #[test]
    fn rejects_invalid_cube_and_mode_rule_combinations() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.cube.value = 3;
        assert!(state.validate_for_play().is_err());

        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.beaver = true;
        assert!(state.validate_for_play().is_err());
    }

    #[test]
    fn match_target_score_requires_match_over_and_exactly_one_winner() {
        let mut active = MatchState::new(GameMode::MatchPlay, 5, false, false);
        active.score[Player::White.index()] = 5;
        assert!(active.validate_for_play().is_err());

        let mut game_over = active.clone();
        game_over.phase = TurnPhase::GameOver;
        assert!(game_over.validate_for_play().is_err());

        let mut valid_match_over = active.clone();
        valid_match_over.phase = TurnPhase::MatchOver;
        assert!(valid_match_over.validate_for_play().is_ok());

        let mut both_won = valid_match_over;
        both_won.score[Player::Black.index()] = 5;
        assert!(both_won.validate_for_play().is_err());
    }

    #[test]
    fn completed_double_pass_retains_terminal_ogid_pass_marker() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        assert_eq!(state.cube.offered_by, Some(Player::White));

        state.respond_double(false, false).unwrap();
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert_eq!(state.cube.offered_by, Some(Player::White));
        assert!(state.dice.is_none());
        assert!(state.resignation_offer.is_none());
        assert!(state.validate_for_play().is_ok());
        assert_eq!(encode_ogid(&state).split(':').nth(2).unwrap(), "N0P");
        assert_eq!(state.move_history.last().unwrap().action_type, "double_pass");
    }

    #[test]
    fn completed_beaver_pass_retains_terminal_ogid_pass_marker() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();
        assert_eq!(state.phase, TurnPhase::BeaverOffered);
        assert_eq!(state.cube.offered_by, Some(Player::Black));

        state.respond_beaver(false).unwrap();
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert_eq!(state.cube.offered_by, Some(Player::Black));
        assert!(state.dice.is_none());
        assert!(state.resignation_offer.is_none());
        assert!(state.validate_for_play().is_ok());
        assert_eq!(encode_ogid(&state).split(':').nth(2).unwrap(), "B2P");
        assert_eq!(state.move_history.last().unwrap().action_type, "beaver_pass");
    }

    #[test]
    fn one_point_match_cannot_enter_crawford() {
        let mut state = MatchState::new(GameMode::MatchPlay, 1, false, false);
        state.is_crawford = true;
        assert!(state.validate_for_play().unwrap_err().contains("one-point match"));
    }

    #[test]
    fn opening_roll_requires_a_centered_one_point_cube() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.cube.value = 2;
        assert!(state.validate_for_play().unwrap_err().contains("centered one-point cube"));

        let mut owned = MatchState::new(GameMode::FreePlay, 0, false, false);
        owned.cube.owner = Some(Player::White);
        assert!(owned.validate_for_play().unwrap_err().contains("centered one-point cube"));
    }

    #[test]
    fn rejects_phase_and_transient_state_mismatches() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        assert!(state.validate_for_play().is_err());

        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.dice = Some(DiceRoll::new(2, 5).unwrap());
        assert!(state.validate_for_play().is_err());
    }

    #[test]
    fn cube_offer_phase_requires_responder_turn_and_valid_cube_ownership_and_value() {
        let mut valid = MatchState::new(GameMode::MoneyGame, 0, false, true);
        valid.phase = TurnPhase::NeedRollOrDouble;
        valid.offer_double().unwrap();
        assert_eq!(valid.turn, Player::Black);
        assert!(valid.validate_for_play().is_ok());

        let mut wrong_turn = valid.clone();
        wrong_turn.turn = Player::White;
        assert!(wrong_turn.validate_for_play().is_err());

        let mut wrong_owner = valid.clone();
        wrong_owner.cube.owner = Some(Player::Black);
        assert!(wrong_owner.validate_for_play().is_err());

        let mut max_cube = valid.clone();
        max_cube.cube.value = 64;
        assert!(max_cube.validate_for_play().is_err());
    }

    #[test]
    fn cube_offer_phase_rejects_crawford_and_match_scores_that_forbid_doubling() {
        let mut valid = MatchState::new(GameMode::MatchPlay, 7, false, false);
        valid.phase = TurnPhase::NeedRollOrDouble;
        valid.offer_double().unwrap();
        assert!(valid.validate_for_play().is_ok());

        let mut crawford = valid.clone();
        crawford.is_crawford = true;
        assert!(crawford.validate_for_play().is_err());

        let mut too_close_to_target = valid.clone();
        too_close_to_target.score[Player::White.index()] = 6;
        assert!(too_close_to_target.validate_for_play().is_err());

        let mut still_doubleable = valid;
        still_doubleable.score[Player::White.index()] = 5;
        assert!(still_doubleable.validate_for_play().is_ok());
    }

    #[test]
    fn beaver_offer_phase_requires_beaverer_owner_opponent_turn_and_valid_value() {
        let mut valid = MatchState::new(GameMode::MoneyGame, 0, false, true);
        valid.phase = TurnPhase::NeedRollOrDouble;
        valid.offer_double().unwrap();
        valid.respond_double(true, true).unwrap();
        assert!(valid.validate_for_play().is_ok());

        let mut wrong_turn = valid.clone();
        wrong_turn.turn = Player::Black;
        assert!(wrong_turn.validate_for_play().is_err());

        let mut wrong_owner = valid.clone();
        wrong_owner.cube.owner = Some(Player::White);
        assert!(wrong_owner.validate_for_play().is_err());

        let mut too_small = valid.clone();
        too_small.cube.value = 2;
        assert!(too_small.validate_for_play().is_err());

        let mut valid_higher_value = valid.clone();
        valid_higher_value.cube.value = 8;
        assert!(valid_higher_value.validate_for_play().is_ok());
    }

    #[test]
    fn pending_backgammon_resignation_requires_a_checker_on_bar_or_in_winner_home() {
        let mut invalid = MatchState::new(GameMode::FreePlay, 0, false, false);
        invalid.phase = TurnPhase::NeedRollOrDouble;
        invalid.board = Board::empty();
        invalid.board.set_relative_at(Player::White, 1, 15);
        invalid.board.set_relative_at(Player::Black, 1, 15);
        invalid.offer_resignation(ResignationLevel::Single).unwrap();
        invalid.resignation_offer.as_mut().unwrap().level = ResignationLevel::Backgammon;
        assert!(invalid.validate_for_play().is_err());

        let mut valid = MatchState::new(GameMode::FreePlay, 0, false, false);
        valid.phase = TurnPhase::NeedRollOrDouble;
        valid.board = Board::empty();
        valid.board.bar[Player::White.index()] = 1;
        valid.board.set_relative_at(Player::White, 1, 14);
        valid.board.set_relative_at(Player::Black, 1, 15);
        valid.offer_resignation(ResignationLevel::Backgammon).unwrap();
        assert!(valid.validate_for_play().is_ok());
    }

    #[test]
    fn rejects_inconsistent_beaver_and_resignation_offers() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::BeaverOffered;
        assert!(state.validate_for_play().is_err());

        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::ResignationOffered;
        assert!(state.validate_for_play().is_err());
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
    fn malformed_imported_cube_offers_are_rejected_without_state_mutation() {
        let mut wrong_turn = MatchState::new(GameMode::MoneyGame, 0, false, true);
        wrong_turn.phase = TurnPhase::NeedRollOrDouble;
        wrong_turn.offer_double().unwrap();
        wrong_turn.turn = Player::White;
        let mut invalid_owner = MatchState::new(GameMode::MoneyGame, 0, false, true);
        invalid_owner.phase = TurnPhase::NeedRollOrDouble;
        invalid_owner.offer_double().unwrap();
        invalid_owner.cube.owner = Some(Player::Black);
        let mut invalid_value = MatchState::new(GameMode::MoneyGame, 0, false, true);
        invalid_value.phase = TurnPhase::NeedRollOrDouble;
        invalid_value.offer_double().unwrap();
        invalid_value.cube.value = 3;
        for mut state in [wrong_turn, invalid_owner, invalid_value] {
            let before = serde_json::to_string(&state).unwrap();
            assert!(state.respond_double(false, false).is_err());
            assert_eq!(serde_json::to_string(&state).unwrap(), before);
        }
    }

    #[test]
    fn beaver_requires_a_second_decision_from_the_original_doubler() {
        let state = beaver_offer();
        assert_eq!(state.phase, TurnPhase::BeaverOffered);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 4);
        assert_eq!(state.cube.owner, Some(Player::Black));
        assert_eq!(state.cube.offered_by, Some(Player::Black));
        assert_eq!(state.move_history.last().unwrap().action_type, "beaver_offer");
    }

    #[test]
    fn beaver_flag_cannot_be_combined_with_a_pass_response() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        let before = serde_json::to_value(&state).unwrap();
        assert!(state.respond_double(false, true).is_err());
        assert_eq!(serde_json::to_value(&state).unwrap(), before);
    }

    #[test]
    fn malformed_imported_beaver_offer_is_rejected_without_state_mutation() {
        let mut state = beaver_offer();
        state.turn = Player::Black;
        let before = serde_json::to_string(&state).unwrap();
        assert!(state.respond_beaver(true).is_err());
        assert_eq!(serde_json::to_string(&state).unwrap(), before);
    }

    #[test]
    fn malformed_non_power_of_two_beaver_cube_is_rejected_without_state_mutation() {
        let mut state = beaver_offer();
        state.cube.value = 12;
        let before = serde_json::to_string(&state).unwrap();
        assert!(state.respond_beaver(true).is_err());
        assert_eq!(serde_json::to_string(&state).unwrap(), before);
    }

    #[test]
    fn accepting_a_beaver_keeps_the_four_cube_and_returns_the_turn_to_the_original_doubler() {
        let mut state = beaver_offer();
        state.respond_beaver(true).unwrap();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 4);
        assert_eq!(state.cube.owner, Some(Player::Black));
        assert_eq!(state.cube.offered_by, None);
        assert_eq!(state.move_history.last().unwrap().action_type, "beaver_take");
    }

    #[test]
    fn dropping_a_beaver_awards_only_the_pre_beaver_double_value() {
        let mut state = beaver_offer();
        state.respond_beaver(false).unwrap();
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert_eq!(state.score[1], 2);
        assert_eq!(state.last_game_winner.as_ref().unwrap().0, Player::Black);
        assert_eq!(state.move_history.last().unwrap().action_type, "beaver_pass");
    }

    #[test]
    fn pending_beaver_offer_survives_saved_match_json_round_trip() {
        let state = beaver_offer();
        let json = serde_json::to_string(&state).expect("serialize pending beaver state");
        let mut restored: MatchState =
            serde_json::from_str(&json).expect("restore pending beaver state");
        assert_eq!(restored.phase, TurnPhase::BeaverOffered);
        assert_eq!(restored.turn, Player::White);
        assert_eq!(restored.cube, state.cube);
        assert_eq!(restored.move_history.last().unwrap().action_type, "beaver_offer");
        assert!(restored.respond_beaver(true).is_ok());
    }

    #[test]
    fn stale_imported_dice_cannot_be_doubled_or_replaced_by_a_new_roll() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.dice = Some(DiceRoll::new(2, 5).unwrap());
        let before = serde_json::to_string(&state).unwrap();

        assert!(!state.can_double());
        assert!(state.offer_double().is_err());
        assert!(state.roll_dice(Some(DiceRoll::new(1, 6).unwrap())).is_err());
        assert_eq!(serde_json::to_string(&state).unwrap(), before);

        state.dice = None;
        state.cube.offered_by = Some(Player::White);
        let before_pending_offer = serde_json::to_string(&state).unwrap();
        assert!(!state.can_double());
        assert!(state.roll_dice(Some(DiceRoll::new(1, 6).unwrap())).is_err());
        assert_eq!(serde_json::to_string(&state).unwrap(), before_pending_offer);
    }

    #[test]
    fn invalid_custom_roll_is_rejected_without_recording_a_no_double_or_mutating_state() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        let before = serde_json::to_string(&state).unwrap();

        assert!(state.roll_dice(Some(DiceRoll { d1: 0, d2: 5 })).is_err());
        assert_eq!(serde_json::to_string(&state).unwrap(), before);
        assert!(state.move_history.is_empty());
    }

    #[test]
    fn invalid_imported_cube_values_cannot_be_doubled() {
        for value in [0, 3, 12, 63] {
            let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
            state.phase = TurnPhase::NeedRollOrDouble;
            state.cube.value = value;
            let before = serde_json::to_string(&state).unwrap();
            assert!(!state.can_double(), "cube value {value} must not be doubleable");
            assert!(state.offer_double().is_err());
            assert_eq!(serde_json::to_string(&state).unwrap(), before);
        }
    }

    #[test]
    fn black_doubler_take_and_drop_responses_are_symmetric() {
        let mut take = MatchState::new(GameMode::MoneyGame, 0, false, false);
        take.turn = Player::Black;
        take.phase = TurnPhase::NeedRollOrDouble;
        take.offer_double().unwrap();
        take.respond_double(true, false).unwrap();
        assert_eq!(take.turn, Player::Black);
        assert_eq!(take.cube.owner, Some(Player::White));
        assert_eq!(take.move_history.last().unwrap().player, Player::White);

        let mut drop = MatchState::new(GameMode::MoneyGame, 0, false, false);
        drop.turn = Player::Black;
        drop.phase = TurnPhase::NeedRollOrDouble;
        drop.offer_double().unwrap();
        drop.respond_double(false, false).unwrap();
        assert_eq!(drop.score[Player::Black.index()], 1);
        assert_eq!(drop.last_game_winner.unwrap().0, Player::Black);
        assert_eq!(drop.phase, TurnPhase::GameOver);
    }

    #[test]
    fn black_doubler_beaver_response_preserves_the_original_doubler_turn() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.turn = Player::Black;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();

        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.cube.owner, Some(Player::White));
        assert_eq!(state.cube.offered_by, Some(Player::White));
        state.respond_beaver(true).unwrap();
        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.cube.value, 4);
        assert_eq!(state.cube.owner, Some(Player::White));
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
        state.beaver = true; // Simulates a legacy or edited imported save.
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        assert!(state.respond_double(true, true).is_err());
        assert_eq!(state.phase, TurnPhase::CubeOffered);
        assert_eq!(state.cube.value, 1);
    }

    #[test]
    fn beaver_cannot_increase_the_cube_above_sixty_four() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube.value = 32;
        state.offer_double().unwrap();
        assert!(state.respond_double(true, true).is_err());
    }
}

#[cfg(test)]
mod resignation_tests {
    use super::*;

    #[test]
    fn backgammon_resignation_requires_the_winner_to_have_borne_off_no_checkers() {
        let mut board = Board::empty();
        board.set_relative_at(Player::White, 1, 14);
        board.set_relative_at(Player::Black, 1, 14);
        board.bar[Player::White.index()] = 1;
        board.off[Player::Black.index()] = 1;
        assert!(board.is_valid());

        let mut offered = MatchState::new(GameMode::FreePlay, 0, false, false);
        offered.board = board.clone();
        offered.phase = TurnPhase::NeedRollOrDouble;
        let before_offer = serde_json::to_value(&offered).unwrap();
        assert!(offered.offer_resignation(ResignationLevel::Backgammon).is_err());
        assert_eq!(serde_json::to_value(&offered).unwrap(), before_offer);

        let mut imported = MatchState::new(GameMode::FreePlay, 0, false, false);
        imported.board = board;
        imported.phase = TurnPhase::ResignationOffered;
        imported.resignation_offer = Some(ResignationOffer {
            offered_by: Player::White,
            level: ResignationLevel::Backgammon,
            resume_phase: TurnPhase::NeedRollOrDouble,
        });
        let before_response = serde_json::to_value(&imported).unwrap();
        assert!(imported.respond_resignation(true).is_err());
        assert_eq!(serde_json::to_value(&imported).unwrap(), before_response);
    }

    #[test]
    fn gammon_resignation_is_valid_after_the_winner_has_borne_off_checkers() {
        let mut board = Board::empty();
        board.set_relative_at(Player::White, 1, 14);
        board.set_relative_at(Player::White, 2, 1);
        board.set_relative_at(Player::Black, 1, 14);
        board.off[Player::Black.index()] = 1;
        assert!(board.is_valid());

        let mut offered = MatchState::new(GameMode::FreePlay, 0, false, false);
        offered.board = board.clone();
        offered.phase = TurnPhase::NeedRollOrDouble;
        offered.offer_resignation(ResignationLevel::Gammon).unwrap();
        assert!(offered.validate_for_play().is_ok());
        offered.respond_resignation(true).unwrap();
        assert_eq!(
            offered.last_game_winner,
            Some((Player::Black, GameOutcomeType::Gammon, 2))
        );

        // Imported pending offers must obey the same Gammon rule at validation
        // and response time, not just when created through the live command.
        let mut imported = MatchState::new(GameMode::FreePlay, 0, false, false);
        imported.board = board;
        imported.phase = TurnPhase::ResignationOffered;
        imported.resignation_offer = Some(ResignationOffer {
            offered_by: Player::White,
            level: ResignationLevel::Gammon,
            resume_phase: TurnPhase::NeedRollOrDouble,
        });
        assert!(imported.validate_for_play().is_ok());
        imported.respond_resignation(true).unwrap();
        assert_eq!(
            imported.last_game_winner,
            Some((Player::Black, GameOutcomeType::Gammon, 2))
        );
    }

    #[test]
    fn resignation_transitions_reject_overlapping_cube_offers_without_mutation() {
        let mut offering = MatchState::new(GameMode::FreePlay, 0, false, false);
        offering.phase = TurnPhase::NeedRollOrDouble;
        offering.cube.offered_by = Some(Player::White);
        let before_offer = serde_json::to_value(&offering).unwrap();
        assert!(offering.offer_resignation(ResignationLevel::Single).is_err());
        assert_eq!(serde_json::to_value(&offering).unwrap(), before_offer);

        let mut responding = MatchState::new(GameMode::FreePlay, 0, false, false);
        responding.phase = TurnPhase::ResignationOffered;
        responding.resignation_offer = Some(ResignationOffer {
            offered_by: Player::White,
            level: ResignationLevel::Single,
            resume_phase: TurnPhase::NeedRollOrDouble,
        });
        responding.cube.offered_by = Some(Player::White);
        let before_response = serde_json::to_value(&responding).unwrap();
        assert!(responding.respond_resignation(true).is_err());
        assert_eq!(serde_json::to_value(&responding).unwrap(), before_response);
    }

    #[test]
    fn active_match_requires_the_first_one_away_game_to_be_crawford() {
        let one_point_match = MatchState::new(GameMode::MatchPlay, 1, false, false);
        assert!(one_point_match.validate_for_play().is_ok());

        let mut skipped_crawford = MatchState::new(GameMode::MatchPlay, 3, false, false);
        skipped_crawford.score = [2, 0];
        assert!(skipped_crawford.validate_for_play().is_err());

        // Reaching one-away at the end of a game does not retroactively mark
        // that completed game Crawford; the next game is the Crawford game.
        let mut game_over = MatchState::new(GameMode::MatchPlay, 3, false, false);
        game_over.score = [1, 0];
        game_over.award_game(Player::White, GameOutcomeType::Normal, 1);
        assert_eq!(game_over.phase, TurnPhase::GameOver);
        assert!(game_over.validate_for_play().is_ok());

        game_over.start_next_game().unwrap();
        assert!(game_over.is_crawford);
        assert!(!game_over.crawford_used);
        assert!(game_over.validate_for_play().is_ok());

        game_over.award_game(Player::Black, GameOutcomeType::Normal, 1);
        assert!(game_over.validate_for_play().is_ok());
        game_over.start_next_game().unwrap();
        assert!(!game_over.is_crawford);
        assert!(game_over.crawford_used);
        assert!(game_over.validate_for_play().is_ok());
    }

    #[test]
    fn current_pending_resignation_with_metadata_survives_normalization() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(3, 5).unwrap());
        state.offer_resignation(ResignationLevel::Single).unwrap();
        let offer = state.resignation_offer;

        assert!(!state.normalize_legacy_resignation());
        assert_eq!(state.phase, TurnPhase::ResignationOffered);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.dice, Some(DiceRoll::new(3, 5).unwrap()));
        assert_eq!(state.resignation_offer, offer);
        assert_eq!(state.move_history.last().unwrap().action_type, "resignation_offer");
    }

    #[test]
    fn malformed_imported_resignation_offers_are_rejected_without_state_mutation() {
        let mut wrong_turn = MatchState::new(GameMode::FreePlay, 0, false, false);
        wrong_turn.phase = TurnPhase::NeedRollOrDouble;
        wrong_turn.offer_resignation(ResignationLevel::Single).unwrap();
        wrong_turn.turn = Player::Black;
        let mut invalid_level = MatchState::new(GameMode::MoneyGame, 0, false, false);
        invalid_level.phase = TurnPhase::NeedRollOrDouble;
        invalid_level.offer_resignation(ResignationLevel::Single).unwrap();
        invalid_level.resignation_offer.as_mut().unwrap().level = ResignationLevel::Match;
        let mut invalid_resume = MatchState::new(GameMode::FreePlay, 0, false, false);
        invalid_resume.phase = TurnPhase::NeedRollOrDouble;
        invalid_resume.offer_resignation(ResignationLevel::Single).unwrap();
        invalid_resume.resignation_offer.as_mut().unwrap().resume_phase = TurnPhase::OpeningRoll;

        let mut invalid_resume_dice = MatchState::new(GameMode::FreePlay, 0, false, false);
        invalid_resume_dice.phase = TurnPhase::ResignationOffered;
        invalid_resume_dice.dice = Some(DiceRoll { d1: 0, d2: 5 });
        invalid_resume_dice.resignation_offer = Some(ResignationOffer {
            offered_by: Player::White,
            level: ResignationLevel::Single,
            resume_phase: TurnPhase::NeedMove,
        });

        for mut state in [wrong_turn, invalid_level, invalid_resume, invalid_resume_dice] {
            let before = serde_json::to_string(&state).unwrap();
            assert!(state.respond_resignation(true).is_err());
            assert_eq!(serde_json::to_string(&state).unwrap(), before);
        }
    }

    #[test]
    fn legacy_pending_resignation_without_metadata_uses_dice_to_restore_phase() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::ResignationOffered;
        state.resignation_offer = None;
        state.dice = None;

        assert!(state.normalize_legacy_resignation());
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert!(state.resignation_offer.is_none());
    }

    #[test]
    fn rejected_resignation_restores_the_original_turn_phase_and_dice() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(3, 5).unwrap());
        state.offer_resignation(ResignationLevel::Single).unwrap();
        assert_eq!(state.phase, TurnPhase::ResignationOffered);
        state.respond_resignation(false).unwrap();
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert_eq!(state.dice, Some(DiceRoll::new(3, 5).unwrap()));
        assert!(state.resignation_offer.is_none());
        assert_eq!(state.move_history.last().unwrap().action_type, "resignation_reject");
    }

    #[test]
    fn accepted_resignation_awards_the_offered_points_and_ends_the_game() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Single).unwrap();
        state.respond_resignation(true).unwrap();
        assert_eq!(state.score[Player::Black.index()], 1);
        assert_eq!(state.last_game_winner, Some((Player::Black, GameOutcomeType::Normal, 1)));
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert!(state.dice.is_none());
        assert!(state.resignation_offer.is_none());
    }

    #[test]
    fn black_resignation_is_accepted_and_awards_white_the_game() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.turn = Player::Black;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Single).unwrap();
        state.respond_resignation(true).unwrap();

        assert_eq!(state.score, [1, 0]);
        assert_eq!(state.last_game_winner, Some((Player::White, GameOutcomeType::Normal, 1)));
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert!(state.resignation_offer.is_none());
    }

    #[test]
    fn declining_black_mid_turn_resignation_restores_black_dice_and_phase() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.turn = Player::Black;
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(4, 2).unwrap());
        state.offer_resignation(ResignationLevel::Single).unwrap();
        state.respond_resignation(false).unwrap();

        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert_eq!(state.dice, Some(DiceRoll::new(4, 2).unwrap()));
        assert!(state.resignation_offer.is_none());
    }

    #[test]
    fn black_whole_match_resignation_awards_white_only_the_points_needed() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [4, 2];
        state.turn = Player::Black;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube.value = 8;

        state.offer_resignation(ResignationLevel::Match).unwrap();
        state.respond_resignation(true).unwrap();

        assert_eq!(state.score, [7, 2]);
        assert_eq!(state.last_game_winner, Some((Player::White, GameOutcomeType::Normal, 3)));
        assert_eq!(state.phase, TurnPhase::MatchOver);
    }

    #[test]
    fn whole_match_resignation_ends_the_match_and_awards_only_the_points_needed() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, true, false);
        state.score = [4, 2];
        state.turn = Player::White;
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(3, 5).unwrap());
        state.cube.value = 4;

        state.offer_resignation(ResignationLevel::Match).unwrap();
        state.respond_resignation(true).unwrap();

        // Match resignation ends the match at the exact target score. It is
        // independent of the current game cube and the Jacoby rule.
        assert_eq!(state.score[Player::Black.index()], 5);
        assert_eq!(state.last_game_winner, Some((Player::Black, GameOutcomeType::Normal, 3)));
        assert_eq!(state.phase, TurnPhase::MatchOver);
        assert!(state.dice.is_none());
        assert!(state.resignation_offer.is_none());
        assert_eq!(state.move_history.last().unwrap().action_type, "match_resignation_accept");
    }

    #[test]
    fn declined_match_resignation_from_mid_turn_restores_dice_and_game_phase() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [2, 4];
        state.turn = Player::White;
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(2, 6).unwrap());

        state.offer_resignation(ResignationLevel::Match).unwrap();
        state.respond_resignation(false).unwrap();

        assert_eq!(state.score, [2, 4]);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert_eq!(state.dice, Some(DiceRoll::new(2, 6).unwrap()));
        assert!(state.resignation_offer.is_none());
        assert_eq!(state.move_history.last().unwrap().action_type, "match_resignation_reject");
    }

    #[test]
    fn declined_whole_match_resignation_resumes_the_current_game() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [3, 4];
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Match).unwrap();
        state.respond_resignation(false).unwrap();

        assert_eq!(state.score, [3, 4]);
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert!(state.resignation_offer.is_none());
    }

    #[test]
    fn resignation_offer_rejects_phase_and_dice_mismatches_without_mutation() {
        let mut preroll_with_stale_dice = MatchState::new(GameMode::FreePlay, 0, false, false);
        preroll_with_stale_dice.phase = TurnPhase::NeedRollOrDouble;
        preroll_with_stale_dice.dice = Some(DiceRoll::new(2, 5).unwrap());

        let mut move_without_dice = MatchState::new(GameMode::FreePlay, 0, false, false);
        move_without_dice.phase = TurnPhase::NeedMove;
        move_without_dice.dice = None;

        let mut move_with_invalid_dice = MatchState::new(GameMode::FreePlay, 0, false, false);
        move_with_invalid_dice.phase = TurnPhase::NeedMove;
        move_with_invalid_dice.dice = Some(DiceRoll { d1: 0, d2: 5 });

        for mut state in [preroll_with_stale_dice, move_without_dice, move_with_invalid_dice] {
            let before = serde_json::to_string(&state).unwrap();
            assert!(state.offer_resignation(ResignationLevel::Single).is_err());
            assert_eq!(serde_json::to_string(&state).unwrap(), before);
        }
    }

    #[test]
    fn whole_match_resignation_is_rejected_outside_match_play() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        assert!(state.offer_resignation(ResignationLevel::Match).is_err());
    }

    #[test]
    fn resignation_level_is_validated_against_the_losing_position() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        assert!(state.offer_resignation(ResignationLevel::Gammon).is_ok());

        let mut opponent_has_borne_off = MatchState::new(GameMode::FreePlay, 0, false, false);
        opponent_has_borne_off.phase = TurnPhase::NeedRollOrDouble;
        opponent_has_borne_off.board = Board::empty();
        opponent_has_borne_off.board.set_relative_at(Player::White, 1, 15);
        opponent_has_borne_off.board.set_relative_at(Player::Black, 1, 14);
        opponent_has_borne_off.board.off[Player::Black.index()] = 1;
        assert!(opponent_has_borne_off.offer_resignation(ResignationLevel::Gammon).is_ok());
        assert_eq!(opponent_has_borne_off.phase, TurnPhase::ResignationOffered);
        assert_eq!(
            opponent_has_borne_off.resignation_offer.map(|offer| offer.level),
            Some(ResignationLevel::Gammon)
        );
        assert!(opponent_has_borne_off.validate_for_play().is_ok());

        let mut backgammon = MatchState::new(GameMode::FreePlay, 0, false, false);
        backgammon.phase = TurnPhase::NeedRollOrDouble;
        backgammon.board.bar[Player::White.index()] = 1;
        backgammon.board.points[23] -= 1;
        assert!(backgammon.offer_resignation(ResignationLevel::Backgammon).is_ok());
    }

    #[test]
    fn pending_gammon_resignation_remains_valid_after_opponent_bears_off() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.board = Board::empty();
        state.board.set_relative_at(Player::White, 1, 15);
        state.board.set_relative_at(Player::Black, 1, 14);
        state.board.off[Player::Black.index()] = 1;
        state.phase = TurnPhase::ResignationOffered;
        state.resignation_offer = Some(ResignationOffer {
            offered_by: Player::White,
            level: ResignationLevel::Gammon,
            resume_phase: TurnPhase::NeedRollOrDouble,
        });
        assert!(state.validate_for_play().is_ok());
        state.respond_resignation(true).unwrap();
        assert_eq!(
            state.last_game_winner,
            Some((Player::Black, GameOutcomeType::Gammon, 2))
        );
    }

    #[test]
    fn pending_backgammon_resignation_requires_opponent_to_have_borne_off_none() {
        let mut valid = MatchState::new(GameMode::FreePlay, 0, false, false);
        valid.board = Board::empty();
        valid.board.bar[Player::White.index()] = 1;
        valid.board.set_relative_at(Player::White, 1, 14);
        valid.board.set_relative_at(Player::Black, 1, 15);
        valid.phase = TurnPhase::NeedRollOrDouble;
        valid.offer_resignation(ResignationLevel::Backgammon).unwrap();
        assert!(valid.validate_for_play().is_ok());

        let mut invalid = valid;
        invalid.board.off[Player::Black.index()] = 1;
        invalid.board.set_relative_at(Player::Black, 1, 14);
        assert!(invalid.board.is_valid());
        assert!(invalid.validate_for_play().is_err());
    }
}

#[cfg(test)]
mod forced_pass_tests {
    use super::*;

    #[test]
    fn imported_need_move_positions_resolve_forced_pass_for_both_players() {
        for player in [Player::White, Player::Black] {
            let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
            let mut board = Board::empty();
            board.bar[player.index()] = 1;
            board.off[player.index()] = 14;
            board.off[player.opponent().index()] = 3;
            for point in 1..=6 {
                board.set_relative_at(player.opponent(), point, 2);
            }
            assert!(board.is_valid());

            state.board = board;
            state.turn = player;
            state.phase = TurnPhase::NeedMove;
            state.dice = Some(DiceRoll::new(1, 2).unwrap());

            assert!(state.resolve_forced_pass_if_needed().unwrap());
            assert_eq!(state.turn, player.opponent());
            assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
            assert!(state.dice.is_none());
            let pass = state.move_history.last().unwrap();
            assert_eq!(pass.action_type, "pass_no_legal_move");
            assert_eq!(pass.player, player);
            assert!(pass.steps.is_empty());
            assert!(state.validate_for_play().is_ok());
        }
    }

    #[test]
    fn imported_need_move_position_with_legal_moves_is_unchanged() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(1, 2).unwrap());
        let before = serde_json::to_string(&state).unwrap();

        assert!(!state.resolve_forced_pass_if_needed().unwrap());
        assert_eq!(serde_json::to_string(&state).unwrap(), before);
    }

    #[test]
    fn blocked_bar_entry_is_recorded_as_a_forced_pass_and_advances_turn() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let mut board = Board::empty();
        board.bar[Player::White.index()] = 1;
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 3;

        // White enters on points 24..19. Black blocks all six with made points.
        for point in 1..=6 {
            board.set_relative_at(Player::Black, point, 2);
        }
        assert!(board.is_valid());
        let original_board = board.clone();
        state.board = board;
        state.turn = Player::White;
        state.phase = TurnPhase::NeedRollOrDouble;

        let roll = DiceRoll::new(1, 2).unwrap();
        let legal = generate_legal_moves(&state.board, Player::White, roll);
        assert_eq!(legal.len(), 1);
        assert!(legal[0].steps.is_empty());

        state.roll_dice(Some(roll)).expect("dice roll should resolve as a forced pass");

        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.dice, None);
        let last = state.move_history.last().expect("forced pass should be recorded");
        assert_eq!(last.action_type, "pass_no_legal_move");
        assert_eq!(last.player, Player::White);
        assert!(last.steps.is_empty());
        assert_eq!(last.board_before, Some(original_board));
        assert_eq!(last.board_after, state.board);
        assert_eq!(last.turn_index, 2);
        assert_eq!(state.turn_index, 2);
        assert_eq!(state.move_history.len(), 2);
    }

    #[test]
    fn forced_single_die_move_is_accepted_and_advances_turn() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let mut board = Board::empty();
        board.set_relative_at(Player::White, 6, 1);
        board.set_relative_at(Player::White, 5, -2);
        board.set_relative_at(Player::White, 3, -2);
        board.off[Player::White.index()] = 14;
        board.off[Player::Black.index()] = 11;
        assert!(board.is_valid());

        state.board = board.clone();
        state.turn = Player::White;
        state.phase = TurnPhase::NeedMove;
        let roll = DiceRoll::new(2, 1).unwrap();
        state.dice = Some(roll);

        let legal = generate_legal_moves(&state.board, Player::White, roll);
        assert_eq!(legal.len(), 1);
        assert_eq!(legal[0].steps.len(), 1);
        assert_eq!(legal[0].steps[0].from, 6);
        assert_eq!(legal[0].steps[0].to, 4);

        state.apply_move(legal[0].steps.clone()).expect("forced single-die move should commit");

        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.dice, None);
        assert_eq!(state.turn_index, 1);
        let last = state.move_history.last().expect("forced move should be recorded");
        assert_eq!(last.action_type, "move");
        assert_eq!(last.player, Player::White);
        assert_eq!(last.steps, legal[0].steps);
        assert_eq!(last.board_before, Some(board));
        assert_eq!(last.board_after, state.board);
        state.validate_for_play().expect("next player's state should be valid");
    }

    #[test]
    fn partially_playable_doubles_commit_the_maximum_steps_and_advance_turn() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let mut board = Board::empty();
        board.set_relative_at(Player::White, 6, 2);
        board.set_relative_at(Player::White, 2, -2);
        board.off[Player::White.index()] = 13;
        board.off[Player::Black.index()] = 13;
        assert!(board.is_valid());

        state.board = board.clone();
        state.turn = Player::White;
        state.phase = TurnPhase::NeedMove;
        let roll = DiceRoll::new(2, 2).unwrap();
        state.dice = Some(roll);

        let legal = generate_legal_moves(&state.board, Player::White, roll);
        assert!(!legal.is_empty());
        assert!(legal.iter().all(|sequence| sequence.steps.len() == 2));

        state.apply_move(legal[0].steps.clone()).expect("maximum playable double steps should commit");

        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.dice, None);
        assert_eq!(state.turn_index, 1);
        let last = state.move_history.last().expect("double move should be recorded");
        assert_eq!(last.action_type, "move");
        assert_eq!(last.steps.len(), 2);
        assert_eq!(last.board_before, Some(board));
        assert_eq!(last.board_after, state.board);
        state.validate_for_play().expect("next player's state should be valid");
    }
}


#[cfg(test)]
mod pre_action_board_tests {
    use super::*;

    #[test]
    fn checker_move_record_keeps_the_exact_position_before_the_move() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        let roll = DiceRoll::new(1, 2).unwrap();
        state.roll_dice(Some(roll)).unwrap();
        let before = state.board.clone();
        let move_sequence = generate_legal_moves(&before, state.turn, roll)
            .into_iter()
            .next()
            .expect("standard position should have a legal move");
        state.apply_move(move_sequence.steps).unwrap();
        let record = state.move_history.last().unwrap();
        assert_eq!(record.board_before, Some(before));
        assert_eq!(record.board_after, state.board);
    }
}

#[cfg(test)]
mod no_double_history_tests {
    use super::*;

    #[test]
    fn rolling_records_no_double_only_when_the_cube_was_available() {
        let mut available = MatchState::new(GameMode::MoneyGame, 0, false, false);
        available.phase = TurnPhase::NeedRollOrDouble;
        available.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
        let no_double = available.move_history.first().unwrap();
        assert_eq!(no_double.action_type, "no_double");
        assert_eq!(no_double.player, Player::White);
        assert!(no_double.dice.is_none());
        let context = no_double.cube_context_before.as_ref().unwrap();
        assert_eq!(context.cube.value, 1);
        assert_eq!(context.cube.offered_by, None);

        let mut unavailable = MatchState::new(GameMode::MoneyGame, 0, false, false);
        unavailable.phase = TurnPhase::NeedRollOrDouble;
        unavailable.cube.owner = Some(Player::Black);
        unavailable.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
        assert!(!unavailable.move_history.iter().any(|r| r.action_type == "no_double"));
    }
}

#[cfg(test)]
mod cube_decision_context_tests {
    use super::*;

    #[test]
    fn double_offer_records_the_exact_pre_offer_cube_and_match_context() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [3, 5];
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::White;

        state.offer_double().unwrap();

        let context = state.move_history.last().unwrap().cube_context_before.as_ref().unwrap();
        assert_eq!(context.mode, GameMode::MatchPlay);
        assert_eq!(context.target_score, 7);
        assert_eq!(context.score, [3, 5]);
        assert_eq!(context.cube.value, 1);
        assert_eq!(context.cube.owner, None);
        assert_eq!(context.cube.offered_by, None);
        assert_eq!(state.cube.offered_by, Some(Player::White));
    }

    #[test]
    fn take_and_drop_records_preserve_the_pending_offer_context() {
        let mut take_state = MatchState::new(GameMode::MoneyGame, 0, true, true);
        take_state.phase = TurnPhase::NeedRollOrDouble;
        take_state.offer_double().unwrap();
        take_state.respond_double(true, false).unwrap();
        let take_context = take_state.move_history.last().unwrap().cube_context_before.as_ref().unwrap();
        assert_eq!(take_context.cube.value, 1);
        assert_eq!(take_context.cube.offered_by, Some(Player::White));
        assert!(take_context.jacoby);
        assert!(take_context.beaver);

        let mut drop_state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        drop_state.phase = TurnPhase::NeedRollOrDouble;
        drop_state.offer_double().unwrap();
        drop_state.respond_double(false, false).unwrap();
        let drop_context = drop_state.move_history.last().unwrap().cube_context_before.as_ref().unwrap();
        assert_eq!(drop_context.cube.value, 1);
        assert_eq!(drop_context.cube.offered_by, Some(Player::White));
        assert_eq!(drop_state.last_game_winner.unwrap().0, Player::White);
    }

    #[test]
    fn cube_decision_context_survives_saved_match_json_round_trip() {
        let mut state = MatchState::new(GameMode::MatchPlay, 9, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.score = [6, 4];
        state.turn = Player::White;
        state.cube.value = 2;
        state.cube.owner = Some(Player::White);
        state.roll_dice(Some(DiceRoll::new(4, 2).unwrap())).unwrap();

        let json = serde_json::to_string(&state).unwrap();
        let restored: MatchState = serde_json::from_str(&json).unwrap();
        let context = restored.move_history[0].cube_context_before.as_ref().unwrap();
        assert_eq!(context.mode, GameMode::MatchPlay);
        assert_eq!(context.target_score, 9);
        assert_eq!(context.score, [6, 4]);
        assert_eq!(context.cube.value, 2);
        assert_eq!(context.cube.owner, Some(Player::White));
        assert_eq!(context.is_crawford, false);
    }

    #[test]
    fn beaver_record_keeps_cube_value_before_beaver_redoubles() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();

        let record = state.move_history.last().unwrap();
        let context = record.cube_context_before.as_ref().unwrap();
        assert_eq!(record.action_type, "beaver_offer");
        assert_eq!(context.cube.value, 1);
        assert_eq!(context.cube.offered_by, Some(Player::White));
        assert_eq!(state.cube.value, 4);
    }
}

#[cfg(test)]
mod history_compatibility_tests {
    use super::*;

    #[test]
    fn tied_opening_roll_retries_and_the_next_non_tie_selects_the_winner() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);

        assert_eq!(state.roll_opening_dice(Some((4, 4))).unwrap(), (4, 4, false));
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
        assert_eq!(state.dice, Some(DiceRoll::new(4, 4).unwrap()));
        assert!(state.validate_for_play().is_ok());

        assert_eq!(state.roll_opening_dice(Some((6, 2))).unwrap(), (6, 2, true));
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.phase, TurnPhase::NeedMove);
        assert_eq!(state.dice, Some(DiceRoll::new(6, 2).unwrap()));
        assert!(state.validate_for_play().is_ok());
    }

    #[test]
    fn invalid_opening_roll_does_not_mutate_the_match_state() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let before = serde_json::to_string(&state).unwrap();

        assert!(state.roll_opening_dice(Some((0, 6))).is_err());
        assert_eq!(serde_json::to_string(&state).unwrap(), before);
        assert!(state.validate_for_play().is_ok());
    }

    #[test]
    fn white_opening_winner_gets_the_higher_die_first_for_their_turn() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        let (white_die, black_die, resolved) = state
            .roll_opening_dice(Some((5, 2)))
            .expect("opening roll should resolve");
        assert!(resolved);
        assert_eq!((white_die, black_die), (5, 2));
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.dice, Some(DiceRoll::new(5, 2).unwrap()));
    }

    #[test]
    fn black_opening_winner_gets_the_higher_die_first_for_their_turn() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        let (white_die, black_die, resolved) = state
            .roll_opening_dice(Some((2, 5)))
            .expect("opening roll should resolve");
        assert!(resolved);
        assert_eq!((white_die, black_die), (2, 5));
        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.dice, Some(DiceRoll::new(5, 2).unwrap()));
    }

    #[test]
    fn random_turn_rolls_keep_the_higher_die_first_for_xg2_default_selection() {
        for _ in 0..100 {
            let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
            state.phase = TurnPhase::NeedRollOrDouble;
            let roll = state.roll_dice(None).expect("random roll should succeed");
            assert!(roll.d1 >= roll.d2);
        }
    }

    #[test]
    fn legacy_turn_records_without_pre_action_board_still_deserialize() {
        let record = TurnRecord {
            game_number: 1,
            turn_index: 1,
            player: Player::White,
            action_type: "move".into(),
            resignation_level: None,
            dice: Some(DiceRoll::new(1, 2).unwrap()),
            steps: vec![],
            board_before: Some(Board::standard()),
            cube_context_before: None,
            board_after: Board::standard(),
        };
        let mut value = serde_json::to_value(record).unwrap();
        value.as_object_mut().unwrap().remove("board_before");
        value.as_object_mut().unwrap().remove("cube_context_before");
        let restored: TurnRecord = serde_json::from_value(value).unwrap();
        assert!(restored.board_before.is_none());
        assert!(restored.cube_context_before.is_none());
    }
}


#[cfg(test)]
mod crawford_tests {
    use super::*;

    #[test]
    fn crawford_game_starts_when_either_player_is_one_away() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [4, 2];
        state.phase = TurnPhase::GameOver;

        state.start_next_game().unwrap();

        assert!(state.is_crawford);
        assert!(!state.crawford_used);
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
        state.phase = TurnPhase::NeedRollOrDouble;
        assert!(state.offer_double().is_err());
    }

    #[test]
    fn crawford_game_starts_when_black_is_one_away() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [2, 4];
        state.phase = TurnPhase::GameOver;

        state.start_next_game().unwrap();

        assert!(state.is_crawford);
        assert!(!state.crawford_used);
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
    }

    #[test]
    fn crawford_is_played_once_then_cube_becomes_available_again() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [4, 2];
        state.phase = TurnPhase::GameOver;
        state.start_next_game().unwrap();
        assert!(state.is_crawford);

        state.phase = TurnPhase::GameOver;
        state.start_next_game().unwrap();

        assert!(!state.is_crawford);
        assert!(state.crawford_used);
        state.turn = Player::Black; // White is one-away and cannot profitably double.
        state.phase = TurnPhase::NeedRollOrDouble;
        assert!(state.offer_double().is_ok());
    }

    #[test]
    fn crawford_is_not_reactivated_after_it_has_been_used() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [4, 2];
        state.phase = TurnPhase::GameOver;
        state.start_next_game().unwrap();
        state.phase = TurnPhase::GameOver;
        state.start_next_game().unwrap();

        state.score = [4, 3];
        state.phase = TurnPhase::GameOver;
        state.start_next_game().unwrap();

        assert!(!state.is_crawford);
        assert!(state.crawford_used);
    }
}


#[cfg(test)]
mod next_game_lifecycle_tests {
    use super::*;

    #[test]
    fn starting_next_game_is_rejected_after_match_over_without_mutating_state() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [5, 2];
        state.phase = TurnPhase::MatchOver;
        let before = state.clone();

        assert_eq!(
            state.start_next_game().unwrap_err(),
            "Current game is not over."
        );
        assert_eq!(state.game_number, before.game_number);
        assert_eq!(state.phase, before.phase);
        assert_eq!(state.score, before.score);
        assert_eq!(state.board, before.board);
    }

    #[test]
    fn next_game_enters_crawford_when_a_player_is_one_point_away() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [4, 2];
        state.phase = TurnPhase::GameOver;

        state.start_next_game().unwrap();

        assert_eq!(state.game_number, 2);
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
        assert_eq!(state.score, [4, 2]);
        assert!(state.is_crawford);
        assert!(!state.crawford_used);
        assert_eq!(state.cube, CubeState::default());
        assert!(state.dice.is_none());
    }

    #[test]
    fn next_game_rejects_malformed_game_over_state_after_match_target_is_reached() {
        for score in [[5, 2], [2, 6]] {
            let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
            state.score = score;
            state.phase = TurnPhase::GameOver;
            let before = serde_json::to_value(&state).unwrap();

            assert!(state.start_next_game().is_err());
            assert_eq!(serde_json::to_value(&state).unwrap(), before);
        }
    }

    #[test]
    fn next_game_rejects_match_play_with_zero_target_without_mutation() {
        let mut state = MatchState::new(GameMode::MatchPlay, 1, false, false);
        state.target_score = 0;
        state.phase = TurnPhase::GameOver;
        let before = serde_json::to_value(&state).unwrap();

        assert!(state.start_next_game().is_err());
        assert_eq!(serde_json::to_value(&state).unwrap(), before);
    }

    #[test]
    fn game_after_crawford_clears_crawford_and_marks_it_used() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [4, 2];
        state.is_crawford = true;
        state.phase = TurnPhase::GameOver;

        state.start_next_game().unwrap();

        assert!(!state.is_crawford);
        assert!(state.crawford_used);
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
    }
}

#[cfg(test)]
mod scoring_regression_tests {
    use super::*;

    fn final_bearoff_state(
        mode: GameMode,
        target_score: u32,
        jacoby: bool,
        cube_value: u32,
        white_score: u32,
        black_off: u8,
        black_bar: u8,
    ) -> MatchState {
        let mut state = MatchState::new(mode, target_score, jacoby, false);
        let mut board = Board::empty();
        board.off[Player::White.index()] = 14;
        board.set_relative_at(Player::White, 1, 1);

        board.off[Player::Black.index()] = black_off;
        board.bar[Player::Black.index()] = black_bar;
        let black_on_board = 15 - black_off - black_bar;
        if black_on_board > 0 {
            board.set_relative_at(Player::Black, 7, black_on_board as i8);
        }

        assert!(board.is_valid());
        state.board = board;
        state.turn = Player::White;
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(1, 2).unwrap());
        state.cube.value = cube_value;
        state.score[Player::White.index()] = white_score;
        state
    }

    fn bear_off_last_white_checker(state: &mut MatchState) {
        state
            .apply_move(vec![CheckerStep {
                from: 1,
                to: 0,
                hit: false,
            }])
            .unwrap();
    }

    fn final_black_bearoff_state(
        mode: GameMode,
        target_score: u32,
        cube_value: u32,
        black_score: u32,
        white_off: u8,
        white_bar: u8,
    ) -> MatchState {
        let mut state = MatchState::new(mode, target_score, false, false);
        let mut board = Board::empty();
        board.off[Player::Black.index()] = 14;
        board.set_relative_at(Player::Black, 1, 1);

        board.off[Player::White.index()] = white_off;
        board.bar[Player::White.index()] = white_bar;
        let white_on_board = 15 - white_off - white_bar;
        if white_on_board > 0 {
            board.set_relative_at(Player::Black, 7, -(white_on_board as i8));
        }

        assert!(board.is_valid());
        state.board = board;
        state.turn = Player::Black;
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(1, 2).unwrap());
        state.cube.value = cube_value;
        state.score[Player::Black.index()] = black_score;
        state
    }

    fn bear_off_last_black_checker(state: &mut MatchState) {
        state
            .apply_move(vec![CheckerStep {
                from: 1,
                to: 0,
                hit: false,
            }])
            .unwrap();
    }

    #[test]
    fn bearoff_scores_normal_gammon_and_backgammon_with_cube_multiplier() {
        let cases = [
            (1, 0, GameOutcomeType::Normal, 2),
            (0, 0, GameOutcomeType::Gammon, 4),
            (0, 1, GameOutcomeType::Backgammon, 6),
        ];

        for (black_off, black_bar, outcome, points) in cases {
            let mut state = final_bearoff_state(
                GameMode::MoneyGame,
                0,
                false,
                2,
                0,
                black_off,
                black_bar,
            );
            bear_off_last_white_checker(&mut state);

            assert_eq!(state.score[Player::White.index()], points);
            assert_eq!(
                state.last_game_winner,
                Some((Player::White, outcome, points))
            );
            assert_eq!(state.phase, TurnPhase::GameOver);
        }
    }

    #[test]
    fn black_bearoff_scores_normal_gammon_and_backgammon_symmetrically() {
        let cases = [
            (1, 0, GameOutcomeType::Normal, 2),
            (0, 0, GameOutcomeType::Gammon, 4),
            (0, 1, GameOutcomeType::Backgammon, 6),
        ];

        for (white_off, white_bar, outcome, points) in cases {
            let mut state = final_black_bearoff_state(
                GameMode::MoneyGame,
                0,
                2,
                0,
                white_off,
                white_bar,
            );
            bear_off_last_black_checker(&mut state);

            assert_eq!(state.score[Player::Black.index()], points);
            assert_eq!(
                state.last_game_winner,
                Some((Player::Black, outcome, points))
            );
            assert_eq!(state.phase, TurnPhase::GameOver);
        }
    }

    #[test]
    fn jacoby_suppresses_unturned_gammon_and_match_score_ends_the_match() {
        let mut jacoby = final_bearoff_state(
            GameMode::MoneyGame,
            0,
            true,
            1,
            0,
            0,
            0,
        );
        bear_off_last_white_checker(&mut jacoby);
        assert_eq!(jacoby.score[Player::White.index()], 1);
        assert_eq!(
            jacoby.last_game_winner,
            Some((Player::White, GameOutcomeType::Normal, 1))
        );

        let mut match_state = final_bearoff_state(
            GameMode::MatchPlay,
            3,
            false,
            2,
            1,
            1,
            0,
        );
        bear_off_last_white_checker(&mut match_state);
        assert_eq!(match_state.score[Player::White.index()], 3);
        assert_eq!(match_state.phase, TurnPhase::MatchOver);
        assert_eq!(
            match_state.last_game_winner,
            Some((Player::White, GameOutcomeType::Normal, 2))
        );
    }
}


#[cfg(test)]
mod resignation_history_tests {
    use super::*;

    #[test]
    fn resignation_level_is_kept_on_offer_and_response_records() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_resignation(ResignationLevel::Gammon).unwrap();
        // Simulate a pre-migration save whose pending offer lacks the new field.
        state.move_history.last_mut().unwrap().resignation_level = None;
        state.respond_resignation(false).unwrap();
        assert_eq!(state.move_history.last().unwrap().resignation_level, Some(ResignationLevel::Gammon));
    }
}


#[cfg(test)]
mod exhaustive_crawford_score_matrix_tests {
    use super::*;

    #[test]
    fn first_crawford_game_is_selected_for_every_valid_match_score() {
        for target in 1..=11 {
            for white in 0..target {
                for black in 0..target {
                    let expected = target > 1 && (white + 1 == target || black + 1 == target);
                    let mut state = MatchState::new(GameMode::MatchPlay, target, false, false);
                    state.score = [white, black];
                    state.phase = TurnPhase::GameOver;

                    state.start_next_game().unwrap();

                    assert_eq!(
                        state.is_crawford,
                        expected,
                        "target={target}, score=({white},{black})"
                    );
                    assert!(!state.crawford_used);
                    state.validate_for_play().unwrap();
                }
            }
        }
    }

    #[test]
    fn post_crawford_never_reenters_crawford_for_any_valid_match_score() {
        for target in 2..=11 {
            for white in 0..target {
                for black in 0..target {
                    let mut state = MatchState::new(GameMode::MatchPlay, target, false, false);
                    state.score = [white, black];
                    state.phase = TurnPhase::GameOver;
                    state.is_crawford = true;

                    state.start_next_game().unwrap();

                    assert!(!state.is_crawford, "target={target}, score=({white},{black})");
                    assert!(state.crawford_used);
                    state.validate_for_play().unwrap();
                }
            }
        }
    }

    #[test]
    fn one_point_match_never_schedules_a_crawford_game() {
        let mut state = MatchState::new(GameMode::MatchPlay, 1, false, false);
        state.phase = TurnPhase::GameOver;
        state.start_next_game().unwrap();
        assert!(!state.is_crawford);
        assert!(!state.crawford_used);
        state.validate_for_play().unwrap();
    }
}
