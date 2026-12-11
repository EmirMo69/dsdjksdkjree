use serde::{Deserialize, Serialize};
use std::time::{SystemTime, UNIX_EPOCH};

use super::board::Player;

pub fn now_ms() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_millis().min(u64::MAX as u128) as u64
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, Default)]
#[serde(rename_all = "snake_case")]
pub enum ClockMode { #[default] Disabled, Wbgf, Bronstein, Fischer, Custom }

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, Default)]
#[serde(rename_all = "snake_case")]
pub enum TimeoutRule { #[default] ForfeitMatch, LoseGame, PenaltyPoints }

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct ClockConfig {
    pub mode: ClockMode,
    pub base_time_seconds: u32,
    pub reserve_per_point_seconds: u32,
    pub delay_seconds: u32,
    pub increment_seconds: u32,
    pub reset_each_game: bool,
    pub timeout_rule: TimeoutRule,
    pub timeout_penalty_points: u32,
}
impl Default for ClockConfig {
    fn default() -> Self {
        Self { mode: ClockMode::Disabled, base_time_seconds: 600, reserve_per_point_seconds: 120,
            delay_seconds: 12, increment_seconds: 0, reset_each_game: false,
            timeout_rule: TimeoutRule::ForfeitMatch, timeout_penalty_points: 1 }
    }
}
impl ClockConfig {
    pub fn wbgf() -> Self { Self { mode: ClockMode::Wbgf, ..Self::default() } }
    pub fn validate(&self) -> Result<(), String> {
        if self.base_time_seconds > 86_400 || self.reserve_per_point_seconds > 86_400
            || self.delay_seconds > 3_600 || self.increment_seconds > 3_600 || self.timeout_penalty_points > 25 {
            return Err("Clock settings exceed the supported limits.".into());
        }
        if self.timeout_rule == TimeoutRule::PenaltyPoints && self.timeout_penalty_points == 0 {
            return Err("Penalty-points timeout mode requires a positive penalty.".into());
        }
        match self.mode {
            ClockMode::Disabled => {},
            ClockMode::Wbgf if self.reserve_per_point_seconds != 120 || self.delay_seconds != 12
                || self.increment_seconds != 0 || self.reset_each_game || self.timeout_rule != TimeoutRule::ForfeitMatch =>
                return Err("WBGF standard requires 120 seconds per match point, 12-second simple delay, no increment, no per-game reset, and match forfeiture on timeout.".into()),
            ClockMode::Bronstein if self.increment_seconds != 0 =>
                return Err("Bronstein uses a per-turn delay refund, not a Fischer increment.".into()),
            ClockMode::Bronstein | ClockMode::Fischer | ClockMode::Custom if self.base_time_seconds == 0 && self.reserve_per_point_seconds == 0 =>
                return Err("A custom clock requires a positive base time.".into()),
            _ => {}
        }
        Ok(())
    }
    pub fn initial_time_ms(&self, target_score: u32) -> u64 {
        let seconds = if self.mode == ClockMode::Wbgf || (target_score > 0 && self.reserve_per_point_seconds > 0) {
            self.reserve_per_point_seconds as u64 * target_score.max(1) as u64
        } else { self.base_time_seconds as u64 };
        seconds.saturating_mul(1000)
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct ClockState {
    pub config: ClockConfig,
    pub remaining_ms: [u64; 2],
    pub initial_time_ms: u64,
    pub delay_remaining_ms: u64,
    /// Elapsed time in the current turn, used by Bronstein's end-of-turn refund.
    pub turn_elapsed_ms: u64,
    /// Last clock checkpoint persisted to SQLite.
    pub last_persist_ms: u64,
    pub active_player: Player,
    pub running: bool,
    pub paused: bool,
    pub last_tick_ms: u64,
    pub timed_out_by: Option<Player>,
}
impl Default for ClockState {
    fn default() -> Self {
        Self { config: ClockConfig::default(), remaining_ms: [0, 0], initial_time_ms: 0,
            delay_remaining_ms: 0, turn_elapsed_ms: 0, last_persist_ms: 0, active_player: Player::White, running: false, paused: false, last_tick_ms: 0, timed_out_by: None }
    }
}
impl ClockState {
    pub fn new(config: ClockConfig, target_score: u32, active_player: Player, now: u64) -> Result<Self, String> {
        config.validate()?;
        if config.mode == ClockMode::Wbgf && target_score == 0 {
            return Err("WBGF match clock requires a Match Play target score.".into());
        }
        if config.mode != ClockMode::Disabled && target_score == 0 && config.base_time_seconds == 0 {
            return Err("A non-match clock requires a positive base time.".into());
        }
        let initial = config.initial_time_ms(target_score);
        let enabled = config.mode != ClockMode::Disabled;
        Ok(Self { delay_remaining_ms: if enabled { config.delay_seconds as u64 * 1000 } else { 0 },
            config, remaining_ms: [initial, initial], initial_time_ms: initial, turn_elapsed_ms: 0,
            last_persist_ms: now, active_player, running: enabled, paused: false, last_tick_ms: now, timed_out_by: None })
    }
    pub fn settle(&mut self, now: u64) -> bool {
        if !self.running || self.config.mode == ClockMode::Disabled || now <= self.last_tick_ms {
            self.last_tick_ms = now.max(self.last_tick_ms);
            return false;
        }
        let elapsed = now - self.last_tick_ms;
        self.last_tick_ms = now;
        self.turn_elapsed_ms = self.turn_elapsed_ms.saturating_add(elapsed);
        let bank = &mut self.remaining_ms[self.active_player.index()];
        if self.config.mode == ClockMode::Bronstein {
            // Bronstein charges elapsed time immediately, then refunds the
            // unused part of the per-turn delay only when the move completes.
            *bank = bank.saturating_sub(elapsed);
            self.delay_remaining_ms = (self.config.delay_seconds as u64 * 1000)
                .saturating_sub(self.turn_elapsed_ms);
        } else {
            // WBGF Simple Delay and Fischer/custom delay consume delay first.
            let delay_used = elapsed.min(self.delay_remaining_ms);
            self.delay_remaining_ms -= delay_used;
            let charged = elapsed - delay_used;
            *bank = bank.saturating_sub(charged);
        }
        if *bank == 0 { self.timed_out_by = Some(self.active_player); self.running = false; }
        self.timed_out_by.is_some()
    }

    /// Checkpoint live clock state at most once per second while enabled.
    pub fn checkpoint_due(&self, now: u64) -> bool {
        self.config.mode != ClockMode::Disabled
            && now.saturating_sub(self.last_persist_ms) >= 1_000
    }

    pub fn mark_persisted(&mut self, now: u64) {
        self.last_persist_ms = now;
    }

    pub fn transition(&mut self, previous_player: Player, previous_phase: super::match_state::TurnPhase,
        next_player: Player, next_phase: super::match_state::TurnPhase, now: u64) {
        use super::match_state::TurnPhase;
        if self.config.mode == ClockMode::Disabled { return; }
        let completed_turn = (previous_phase == TurnPhase::NeedMove
            && matches!(next_phase, TurnPhase::NeedRollOrDouble | TurnPhase::GameOver | TurnPhase::MatchOver))
            || (previous_phase == TurnPhase::NeedRollOrDouble
                && next_phase == TurnPhase::NeedRollOrDouble
                && previous_player != next_player);
        let clock_owner = if next_phase == TurnPhase::ResignationOffered {
            next_player.opponent()
        } else {
            next_player
        };
        let owner_changed = self.active_player != clock_owner;
        // Bronstein refunds unused delay whenever the clock passes to another
        // decision-maker (checker move, cube response, or resignation response).
        let terminal_phase = matches!(next_phase, TurnPhase::GameOver | TurnPhase::MatchOver);
        // A Bronstein refund belongs to a completed move or a hand-off to
        // another live decision-maker. Accepting a resignation or dropping a
        // cube ends the game; it must not refund time for an unfinished turn.
        let bronstein_turn_ended = completed_turn || (owner_changed && !terminal_phase && next_phase != TurnPhase::OpeningRoll);
        if completed_turn || owner_changed {
            if self.config.mode == ClockMode::Bronstein && bronstein_turn_ended {
                let refund = self.turn_elapsed_ms.min(self.config.delay_seconds as u64 * 1000);
                self.remaining_ms[self.active_player.index()] =
                    self.remaining_ms[self.active_player.index()].saturating_add(refund);
            }
            // Fischer increment is a move increment, not a reward for merely
            // offering/taking a cube or answering a resignation.
            if completed_turn && matches!(self.config.mode, ClockMode::Fischer | ClockMode::Custom) {
                self.remaining_ms[previous_player.index()] = self.remaining_ms[previous_player.index()]
                    .saturating_add(self.config.increment_seconds as u64 * 1000);
            }
            self.turn_elapsed_ms = 0;
        }
        if matches!(next_phase, TurnPhase::GameOver | TurnPhase::MatchOver) {
            self.running = false; self.paused = false; self.last_tick_ms = now; return;
        }
        if next_phase == TurnPhase::OpeningRoll {
            self.active_player = clock_owner;
            self.running = false;
            self.last_tick_ms = now;
            return;
        }
        if previous_phase == TurnPhase::OpeningRoll && next_phase != TurnPhase::OpeningRoll {
            self.active_player = clock_owner;
            self.delay_remaining_ms = self.config.delay_seconds as u64 * 1000;
            self.turn_elapsed_ms = 0;
            self.last_tick_ms = now;
            self.running = !self.paused;
            return;
        }
        if self.active_player != clock_owner || completed_turn {
            self.active_player = clock_owner;
            self.delay_remaining_ms = self.config.delay_seconds as u64 * 1000;
            self.turn_elapsed_ms = 0;
            self.last_tick_ms = now; self.running = !self.paused;
        }
    }

    pub fn suspend_computer_turn(&mut self, vs_computer: bool, now: u64) {
        if vs_computer && self.active_player == Player::Black {
            self.running = false;
            self.last_tick_ms = now;
        }
    }

    pub fn pause(&mut self, now: u64) { self.settle(now); self.running = false; self.paused = true; self.last_tick_ms = now; }
    pub fn resume(&mut self, now: u64, player: Player) {
        if self.config.mode == ClockMode::Disabled || self.timed_out_by.is_some() { return; }
        if self.active_player != player {
            self.delay_remaining_ms = self.config.delay_seconds as u64 * 1000;
            self.turn_elapsed_ms = 0;
        }
        self.active_player = player; self.last_tick_ms = now; self.paused = false; self.running = true;
    }
    pub fn reset_for_game(&mut self, target_score: u32, player: Player, now: u64) {
        if self.config.reset_each_game {
            let initial = self.config.initial_time_ms(target_score);
            self.initial_time_ms = initial; self.remaining_ms = [initial, initial];
        }
        self.active_player = player; self.delay_remaining_ms = self.config.delay_seconds as u64 * 1000;
        self.last_tick_ms = now; self.last_persist_ms = now; self.turn_elapsed_ms = 0; self.timed_out_by = None; self.paused = false; self.running = false;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn periodic_clock_checkpoint_is_due_after_one_second_and_resets_after_save() {
        let clock = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();
        assert!(!clock.checkpoint_due(1_999));
        assert!(clock.checkpoint_due(2_000));
        let mut saved = clock.clone();
        saved.mark_persisted(2_000);
        assert!(!saved.checkpoint_due(2_999));
        assert!(saved.checkpoint_due(3_000));
    }

    #[test]
    fn bronstein_refunds_delay_when_a_cube_decision_changes_clock_owner() {
        use super::super::match_state::TurnPhase;
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Bronstein;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.delay_seconds = 12;
        let mut clock = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        clock.settle(4_000);
        clock.transition(Player::White, TurnPhase::NeedRollOrDouble,
            Player::Black, TurnPhase::CubeOffered, 4_000);
        assert_eq!(clock.remaining_ms[Player::White.index()], 60_000);
        assert_eq!(clock.active_player, Player::Black);
        assert_eq!(clock.turn_elapsed_ms, 0);
    }

    #[test] fn wbgf_profile_rejects_nonstandard_timeout_and_reset_rules() {
        let mut config = ClockConfig::wbgf();
        config.timeout_rule = TimeoutRule::LoseGame;
        assert!(config.validate().is_err());
        config = ClockConfig::wbgf();
        config.reset_each_game = true;
        assert!(config.validate().is_err());
        let mut bronstein = ClockConfig::default();
        bronstein.mode = ClockMode::Bronstein;
        bronstein.increment_seconds = 1;
        assert!(bronstein.validate().is_err());
    }

    #[test] fn wbgf_clock_uses_two_minutes_per_point_and_twelve_second_delay() {
        let c = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();
        assert_eq!(c.remaining_ms, [600_000, 600_000]); assert_eq!(c.delay_remaining_ms, 12_000);
    }



    #[test] fn reset_each_game_controls_whether_the_bank_is_refilled() {
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Custom;
        config.base_time_seconds = 300;
        config.reserve_per_point_seconds = 0;
        let mut clock = ClockState::new(config.clone(), 0, Player::White, 1_000).unwrap();
        clock.remaining_ms[0] = 100_000;
        clock.reset_for_game(0, Player::White, 2_000);
        assert_eq!(clock.remaining_ms, [100_000, 300_000]);
        assert!(!clock.running);

        config.reset_each_game = true;
        let mut reset = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        reset.remaining_ms[0] = 100_000;
        reset.reset_for_game(0, Player::White, 2_000);
        assert_eq!(reset.remaining_ms, [300_000, 300_000]);
        assert!(!reset.running);
    }

    #[test] fn next_game_waits_for_opening_roll_before_restarting_clock() {
        let mut c = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();
        c.reset_for_game(5, Player::White, 5_000);
        c.transition(Player::Black, super::super::match_state::TurnPhase::GameOver,
            Player::White, super::super::match_state::TurnPhase::OpeningRoll, 5_000);
        assert!(!c.running);
        c.transition(Player::White, super::super::match_state::TurnPhase::OpeningRoll,
            Player::Black, super::super::match_state::TurnPhase::NeedMove, 25_000);
        assert!(c.running);
        assert_eq!(c.active_player, Player::Black);
    }

    #[test] fn opening_roll_starts_the_clock_for_the_winner_without_charging_the_roll() {
        let mut c = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();
        c.running = false;
        c.transition(Player::White, super::super::match_state::TurnPhase::OpeningRoll,
            Player::Black, super::super::match_state::TurnPhase::NeedMove, 20_000);
        assert!(c.running);
        assert_eq!(c.active_player, Player::Black);
        assert_eq!(c.remaining_ms, [600_000, 600_000]);
        assert_eq!(c.delay_remaining_ms, 12_000);
    }

    #[test] fn simple_delay_is_consumed_before_main_reserve() {
        let mut c = ClockState::new(ClockConfig::wbgf(), 3, Player::White, 1_000).unwrap();
        assert!(!c.settle(8_000)); assert_eq!(c.delay_remaining_ms, 5_000); assert_eq!(c.remaining_ms[0], 360_000);
        assert!(!c.settle(15_000)); assert_eq!(c.remaining_ms[0], 358_000);
    }

    #[test] fn timeout_is_reported_only_once_after_the_clock_stops() {
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Fischer;
        config.base_time_seconds = 1;
        config.reserve_per_point_seconds = 0;
        config.delay_seconds = 0;
        let mut c = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        assert!(c.settle(2_500));
        assert!(!c.settle(3_000));
        assert_eq!(c.timed_out_by, Some(Player::White));
    }

    #[test] fn elapsed_time_never_underflows_and_records_timeout() {
        let mut config = ClockConfig::default(); config.mode = ClockMode::Fischer;
        config.base_time_seconds = 2; config.reserve_per_point_seconds = 0; config.delay_seconds = 0;
        let mut c = ClockState::new(config, 0, Player::Black, 1_000).unwrap();
        assert!(c.settle(4_000)); assert_eq!(c.remaining_ms[1], 0);
        assert_eq!(c.timed_out_by, Some(Player::Black)); assert!(!c.running);
    }


    #[test] fn resignation_offer_uses_responder_clock_then_returns_to_offerer_on_decline() {
        let mut c = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();
        c.transition(Player::White, super::super::match_state::TurnPhase::NeedMove,
            Player::White, super::super::match_state::TurnPhase::ResignationOffered, 5_000);
        assert_eq!(c.active_player, Player::Black);
        assert!(c.running);
        c.transition(Player::White, super::super::match_state::TurnPhase::ResignationOffered,
            Player::White, super::super::match_state::TurnPhase::NeedMove, 8_000);
        assert_eq!(c.active_player, Player::White);
        assert!(c.running);
    }


    #[test] fn computer_clock_is_suspended_and_human_clock_restarts_after_ai_turn() {
        let mut c = ClockState::new(ClockConfig::wbgf(), 5, Player::Black, 1_000).unwrap();
        c.remaining_ms[1] = 300_000;
        c.suspend_computer_turn(true, 5_000);
        assert!(!c.running);
        assert!(!c.paused);
        assert_eq!(c.remaining_ms[1], 300_000);
        c.transition(Player::Black, super::super::match_state::TurnPhase::NeedMove,
            Player::White, super::super::match_state::TurnPhase::NeedRollOrDouble, 8_000);
        assert!(c.running);
        assert_eq!(c.active_player, Player::White);
    }

    #[test] fn pause_and_resume_preserve_the_remaining_delay() {
        let mut c = ClockState::new(ClockConfig::wbgf(), 3, Player::White, 1_000).unwrap();
        c.settle(5_000);
        c.pause(5_000);
        assert!(c.paused);
        assert_eq!(c.delay_remaining_ms, 8_000);
        c.resume(25_000, Player::White);
        assert!(!c.paused);
        assert_eq!(c.delay_remaining_ms, 8_000);
        assert!(c.running);
    }


    #[test] fn hedge_hog_custom_clock_supports_reserve_delay_and_increment_together() {
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Custom;
        config.reserve_per_point_seconds = 120;
        config.delay_seconds = 12;
        config.increment_seconds = 3;
        let mut c = ClockState::new(config, 5, Player::White, 1_000).unwrap();
        assert_eq!(c.remaining_ms, [600_000, 600_000]);
        c.remaining_ms[0] = 100_000;
        c.transition(Player::White, super::super::match_state::TurnPhase::NeedMove,
            Player::Black, super::super::match_state::TurnPhase::NeedRollOrDouble, 5_000);
        assert_eq!(c.remaining_ms[0], 103_000);
    }


    #[test] fn completed_turn_gets_increment_even_when_forced_pass_keeps_same_player() {
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Custom;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.increment_seconds = 3;
        config.delay_seconds = 12;
        let mut c = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        c.remaining_ms[0] = 40_000;
        c.delay_remaining_ms = 0;
        c.transition(Player::White, super::super::match_state::TurnPhase::NeedMove,
            Player::White, super::super::match_state::TurnPhase::NeedRollOrDouble, 5_000);
        assert_eq!(c.remaining_ms[0], 43_000);
        assert_eq!(c.delay_remaining_ms, 12_000);
        assert!(c.running);
    }

    #[test] fn offering_a_double_does_not_grant_a_move_increment() {
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Fischer;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.increment_seconds = 3;
        let mut c = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        c.remaining_ms[0] = 40_000;
        c.transition(Player::White, super::super::match_state::TurnPhase::NeedRollOrDouble,
            Player::Black, super::super::match_state::TurnPhase::CubeOffered, 5_000);
        assert_eq!(c.remaining_ms[0], 40_000);
        assert_eq!(c.active_player, Player::Black);
    }

    #[test] fn fischer_increment_is_applied_when_turn_changes() {
        let mut config = ClockConfig::default(); config.mode = ClockMode::Fischer;
        config.base_time_seconds = 60; config.reserve_per_point_seconds = 0; config.increment_seconds = 3;
        let mut c = ClockState::new(config, 0, Player::White, 1_000).unwrap(); c.remaining_ms[0] = 40_000;
        c.transition(Player::White, super::super::match_state::TurnPhase::NeedMove,
            Player::Black, super::super::match_state::TurnPhase::NeedRollOrDouble, 5_000);
        assert_eq!(c.remaining_ms[0], 43_000); assert_eq!(c.active_player, Player::Black);
    }


    #[test]
    fn bronstein_refunds_only_the_unused_delay_when_turn_completes() {
        use super::super::match_state::TurnPhase;
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Bronstein;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.delay_seconds = 12;
        let mut clock = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        clock.settle(6_000); // 5 seconds elapsed: charge now, refund on completion.
        assert_eq!(clock.remaining_ms[0], 55_000);
        assert_eq!(clock.delay_remaining_ms, 7_000);
        clock.transition(Player::White, TurnPhase::NeedMove, Player::Black, TurnPhase::NeedRollOrDouble, 6_000);
        assert_eq!(clock.remaining_ms[0], 60_000);
        assert_eq!(clock.turn_elapsed_ms, 0);
        assert_eq!(clock.active_player, Player::Black);
    }

    #[test]
    fn bronstein_pause_and_resume_preserve_elapsed_delay_for_current_turn() {
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Bronstein;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.delay_seconds = 12;
        let mut clock = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        clock.settle(5_000);
        clock.pause(5_000);
        clock.resume(25_000, Player::White);
        assert_eq!(clock.turn_elapsed_ms, 4_000);
        assert_eq!(clock.delay_remaining_ms, 8_000);
        clock.settle(29_000);
        clock.transition(Player::White, super::super::match_state::TurnPhase::NeedMove,
            Player::Black, super::super::match_state::TurnPhase::NeedRollOrDouble, 29_000);
        assert_eq!(clock.remaining_ms[0], 60_000);
    }

    #[test]
    fn cube_take_and_beaver_response_transfer_clock_to_the_decision_maker() {
        use super::super::match_state::{MatchState, GameMode, TurnPhase};
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Fischer;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.increment_seconds = 2;
        let mut clock = ClockState::new(config, 0, Player::White, 1_000).unwrap();

        state.offer_double().unwrap();
        clock.transition(Player::White, TurnPhase::NeedRollOrDouble, state.turn, state.phase, 2_000);
        assert_eq!(clock.active_player, Player::Black);

        state.respond_double(true, true).unwrap();
        clock.transition(Player::Black, TurnPhase::CubeOffered, state.turn, state.phase, 3_000);
        assert_eq!(clock.active_player, Player::White);
        assert_eq!(clock.remaining_ms[Player::Black.index()], 60_000); // No move increment for taking/beavering.

        state.respond_beaver(true).unwrap();
        clock.transition(Player::White, TurnPhase::BeaverOffered, state.turn, state.phase, 4_000);
        assert_eq!(clock.active_player, Player::White);
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
    }

    #[test]
    fn resignation_offer_decline_and_accept_route_clock_correctly() {
        use super::super::match_state::{MatchState, GameMode, TurnPhase, ResignationLevel};
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        let mut clock = ClockState::new(ClockConfig::wbgf(), 5, Player::White, 1_000).unwrap();

        state.offer_resignation(ResignationLevel::Single).unwrap();
        clock.transition(Player::White, TurnPhase::NeedRollOrDouble, state.turn, state.phase, 2_000);
        assert_eq!(clock.active_player, Player::Black);
        state.respond_resignation(false).unwrap();
        clock.transition(Player::White, TurnPhase::ResignationOffered, state.turn, state.phase, 3_000);
        assert_eq!(clock.active_player, Player::White);

        state.offer_resignation(ResignationLevel::Single).unwrap();
        clock.transition(Player::White, TurnPhase::NeedRollOrDouble, state.turn, state.phase, 4_000);
        state.respond_resignation(true).unwrap();
        clock.transition(Player::White, TurnPhase::ResignationOffered, state.turn, state.phase, 5_000);
        assert!(!clock.running);
        assert!(matches!(state.phase, TurnPhase::GameOver | TurnPhase::MatchOver));
    }


    #[test]
    fn bronstein_charges_elapsed_immediately_and_refunds_only_at_turn_end() {
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Bronstein;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.delay_seconds = 12;
        let mut clock = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        assert!(!clock.settle(5_000));
        assert_eq!(clock.remaining_ms[0], 56_000);
        assert_eq!(clock.delay_remaining_ms, 8_000);
        clock.transition(Player::White, super::super::match_state::TurnPhase::NeedMove,
            Player::Black, super::super::match_state::TurnPhase::NeedRollOrDouble, 5_000);
        assert_eq!(clock.remaining_ms[0], 64_000);
        assert_eq!(clock.turn_elapsed_ms, 0);
        assert_eq!(clock.active_player, Player::Black);
    }

    #[test]
    fn cube_take_and_beaver_acceptance_transfer_clock_to_the_next_actor() {
        use super::super::match_state::TurnPhase as P;
        let mut clock = ClockState::new({
            let mut c = ClockConfig::default();
            c.mode = ClockMode::Bronstein;
            c.base_time_seconds = 60;
            c.reserve_per_point_seconds = 0;
            c.delay_seconds = 12;
            c
        }, 0, Player::White, 1_000).unwrap();

        // Initial double: White's decision ends; Black gets the response clock.
        clock.settle(4_000);
        clock.transition(Player::White, P::NeedRollOrDouble, Player::Black, P::CubeOffered, 4_000);
        assert_eq!(clock.active_player, Player::Black);
        assert_eq!(clock.remaining_ms[0], 60_000); // 3s charged, 3s refunded.

        // Take: Black becomes the player to roll; no second clock hand-off.
        clock.transition(Player::Black, P::CubeOffered, Player::Black, P::NeedRollOrDouble, 5_000);
        assert_eq!(clock.active_player, Player::Black);
        assert!(clock.running);

        // Beaver: Black beavers, White must answer.
        clock.transition(Player::Black, P::CubeOffered, Player::White, P::BeaverOffered, 7_000);
        assert_eq!(clock.active_player, Player::White);
        clock.transition(Player::White, P::BeaverOffered, Player::Black, P::NeedRollOrDouble, 9_000);
        assert_eq!(clock.active_player, Player::Black);
    }

    #[test]
    fn cube_drop_stops_clock_without_refunding_an_unfinished_bronstein_turn() {
        use super::super::match_state::TurnPhase as P;
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Bronstein;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.delay_seconds = 12;
        let mut clock = ClockState::new(config, 0, Player::Black, 1_000).unwrap();
        clock.settle(5_000); // 4s charged, but no decision hand-off yet.
        clock.transition(Player::Black, P::CubeOffered, Player::White, P::GameOver, 5_000);
        assert_eq!(clock.remaining_ms[Player::Black.index()], 56_000);
        assert!(!clock.running);
    }

    #[test]
    fn resignation_response_uses_responder_clock_and_decline_returns_to_offerer() {
        use super::super::match_state::TurnPhase as P;
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Fischer;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.increment_seconds = 5;
        let mut clock = ClockState::new(config, 0, Player::White, 1_000).unwrap();
        clock.transition(Player::White, P::NeedMove, Player::White, P::ResignationOffered, 2_000);
        assert_eq!(clock.active_player, Player::Black);
        assert_eq!(clock.remaining_ms[0], 60_000); // No move increment for offering.
        clock.transition(Player::White, P::ResignationOffered, Player::White, P::NeedMove, 4_000);
        assert_eq!(clock.active_player, Player::White);
        assert_eq!(clock.remaining_ms[1], 60_000); // No increment for declining.
        clock.transition(Player::White, P::ResignationOffered, Player::White, P::GameOver, 5_000);
        assert!(!clock.running);
        assert_eq!(clock.remaining_ms[1], 60_000); // Acceptance is not a completed checker move.
    }
}
