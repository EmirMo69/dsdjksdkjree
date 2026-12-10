use std::sync::atomic::AtomicBool;
use backgammon_studio_lib::analysis::{
    classify_error, compute_game_summary, explain_move_difference_fa, extract_board_features,
    run_rollout_sync, run_rollout_with_hook, ErrorClass, ErrorThresholds, MatchEquityTable,
    MetLookupStatus, RolloutCheckpoint, RolloutConfig, RolloutProfile, TurnAnalysis,
    HEURISTIC_POLICY_VERSION,
};
use backgammon_studio_lib::core::{generate_legal_moves, Board, DiceRoll, Player};
use backgammon_studio_lib::engine::ProbabilityVector;
use backgammon_studio_lib::storage::Database;

#[test]
fn test_probability_vector_boundary_equalities_and_tolerance() {
    let p_eq = ProbabilityVector {
        p0_win: 0.60,
        p1_win_gammon: 0.60,
        p2_win_bg: 0.60,
        p3_lose_gammon: 0.40,
        p4_lose_bg: 0.40,
    };
    assert!(p_eq.validate().is_ok());

    let p_tol = ProbabilityVector {
        p0_win: 0.500,
        p1_win_gammon: 0.501,
        p2_win_bg: 0.000,
        p3_lose_gammon: 0.501,
        p4_lose_bg: 0.000,
    };
    assert!(p_tol.validate().is_ok());
}

#[test]
fn test_met_exact_symmetry_post_crawford_and_boundaries() {
    let met = MatchEquityTable::kazaross_xg2();

    // Symmetry check across entire 1..=11 exact Kazaross-XG2 table
    for a in 1..=11u32 {
        for b in 1..=11u32 {
            let r1 = met.lookup(a, b, false);
            let r2 = met.lookup(b, a, false);
            assert_eq!(r1.status, MetLookupStatus::Exact);
            assert_eq!(r2.status, MetLookupStatus::Exact);
            assert!((r1.mwc.unwrap() + r2.mwc.unwrap() - 1.0).abs() < 1e-9);
        }
    }

    // Post-Crawford exact (1..=10) vs Approximate (>10)
    let pc_exact = met.lookup(1, 2, true);
    assert_eq!(pc_exact.status, MetLookupStatus::Exact);
    assert!((pc_exact.mwc.unwrap() - 0.511970).abs() < 1e-6);
    let pc_trailer = met.lookup(2, 1, true);
    assert_eq!(pc_trailer.status, MetLookupStatus::Exact);
    assert!((pc_trailer.mwc.unwrap() - 0.488030).abs() < 1e-6);
    assert!((pc_exact.mwc.unwrap() + pc_trailer.mwc.unwrap() - 1.0).abs() < 1e-9);

    let pc_approx = met.lookup(1, 12, true);
    assert_eq!(pc_approx.status, MetLookupStatus::Approximate);

    // >11 away must be marked Approximate, never Exact
    let gt11 = met.lookup(15, 15, false);
    assert_eq!(gt11.status, MetLookupStatus::Approximate);
    assert!(gt11.source_note.contains("NOT Kazaross-XG2"));

    // >25 away must be Unavailable and mwc()/unit_mwc() must propagate Err without returning 0.5
    let oob = met.lookup(30, 10, false);
    assert_eq!(oob.status, MetLookupStatus::Unavailable);
    assert!(oob.mwc.is_none());
    assert!(met.mwc(30, 10, false).is_err());
    assert!(met.unit_mwc(30, 10, 1, false).is_err());

    // 0-away boundaries
    assert_eq!(met.mwc(0, 5, false).unwrap(), 1.0);
    assert_eq!(met.mwc(5, 0, false).unwrap(), 0.0);
}

#[test]
fn test_pr_calculation_excludes_forced_and_separates_checker_cube() {
    let t = ErrorThresholds::default();
    let analyses = vec![
        TurnAnalysis {
            turn_index: 1,
            player: Player::White,
            is_cube_decision: false,
            is_forced: true,
            best_move: "bar/24".into(),
            played_move: "bar/24".into(),
            best_equity: 0.0,
            played_equity: 0.0,
            equity_loss_emg: 0.0,
            error_class: ErrorClass::None,
            best_steps: None,
            explanation_fa: String::new(),
        },
        TurnAnalysis {
            turn_index: 2,
            player: Player::White,
            is_cube_decision: false,
            is_forced: false,
            best_move: "8/5 6/5".into(),
            played_move: "6/2".into(),
            best_equity: 0.114,
            played_equity: 0.034,
            equity_loss_emg: 0.080,
            error_class: classify_error(0.080, t),
            best_steps: None,
            explanation_fa: String::new(),
        },
        TurnAnalysis {
            turn_index: 3,
            player: Player::White,
            is_cube_decision: true,
            is_forced: false,
            best_move: "Double".into(),
            played_move: "No Double".into(),
            best_equity: 0.300,
            played_equity: 0.280,
            equity_loss_emg: 0.020,
            error_class: classify_error(0.020, t),
            best_steps: None,
            explanation_fa: String::new(),
        },
    ];

    let summary = compute_game_summary(&analyses);
    assert_eq!(summary.total_decisions, 2);
    assert_eq!(summary.checker_decisions, 1);
    assert_eq!(summary.cube_decisions, 1);
    assert!((summary.provisional_pr.unwrap() - 25.0).abs() < 1e-6);
    assert!((summary.checker_pr.unwrap() - 40.0).abs() < 1e-6);
    assert!((summary.cube_pr.unwrap() - 10.0).abs() < 1e-6);
    assert!(summary.note.to_ascii_lowercase().contains("provisional"));
}

#[test]
fn test_explainer_exact_numeric_features_both_directions() {
    // 1. White has 1 blot on White's 8-pt; Black has 1 checker on White's 2-pt (6 pips behind).
    // Black moves 1 -> 24, so hitting White's 8-pt from 2-pt requires rolling a 6 -> 11/36 rolls!
    let mut b = Board::empty();
    b.points[7] = 1;    // White blot at White's 8-pt
    b.points[0] = 14;   // Rest of White on White's 1-pt
    b.points[1] = -1;   // Black at White's 2-pt (Black's 23-pt)
    b.points[23] = -14; // Rest of Black at White's 24-pt (Black's 1-pt)

    let f_w = extract_board_features(&b, Player::White);
    assert_eq!(f_w.blots, 1);
    assert_eq!(f_w.direct_hit_shots, 11); // Single-die direct shots remain 11/36.
    assert_eq!(f_w.total_hit_shots, 17); // Includes legal two-die combinations and doubles.
    assert_eq!(f_w.pip_count, 8 + 14);

    // 2. Black blot at White's 20-pt, White on bar. Entry can hit directly or the second die can hit after entry.
    let mut b2 = Board::empty();
    b2.bar[0] = 1;       // White on bar
    b2.points[0] = 14;
    b2.points[19] = -1;  // Black blot at White's 20-pt (25 - 5 = 20)
    b2.points[23] = -14;

    let f_b = extract_board_features(&b2, Player::Black);
    assert_eq!(f_b.blots, 1);
    assert_eq!(f_b.direct_hit_shots, 0); // A hit made while entering from the bar is classified separately.
    assert_eq!(f_b.bar_entry_hit_shots, 15);
    assert_eq!(f_b.total_hit_shots, 15); // Includes every legal sequence after bar entry.

    // 3. Prime length, Home board points, and Anchors
    let mut b3 = Board::empty();
    b3.points[1] = 2; // pt 2 (home)
    b3.points[2] = 2; // pt 3 (home)
    b3.points[3] = 2; // pt 4 (home)
    b3.points[4] = 2; // pt 5 (home) -> 4-prime & 4 home points!
    b3.points[19] = 2; // pt 20 (anchor)
    b3.points[21] = 2; // pt 22 (anchor) -> 2 anchors!
    b3.off[0] = 3;
    b3.off[1] = 15;

    let f3 = extract_board_features(&b3, Player::White);
    assert_eq!(f3.longest_prime, 4);
    assert_eq!(f3.home_points_made, 4);
    assert_eq!(f3.anchors, 2);

    // Confirm Persian text integrates real numeric output
    let moves = generate_legal_moves(&Board::standard(), Player::White, DiceRoll::new(3, 1).unwrap());
    let text = explain_move_difference_fa(
        &moves[0].resulting_board,
        &moves.last().unwrap().resulting_board,
        Player::White,
        0.050,
    );
    assert!(text.contains("0.050"));
}


#[test]
fn test_tutor_hit_risk_counts_later_legal_hit_after_bar_entry() {
    // Black starts on the bar. Five rolls are classified as bar-entry hits;
    // total risk also includes a hit on a later step of a legal sequence.
    let mut board = Board::empty();
    board.set_relative_at(Player::White, 8, 1);
    board.off[Player::White.index()] = 14;
    board.bar[Player::Black.index()] = 1;
    board.off[Player::Black.index()] = 14;

    assert!(board.is_valid());
    let features = extract_board_features(&board, Player::White);
    assert_eq!(features.blots, 1);
    assert_eq!(features.direct_hit_shots, 0);
    assert_eq!(features.bar_entry_hit_shots, 5);
    assert_eq!(features.total_hit_shots, 6); // Includes every legal hit sequence; the bar-entry subset remains five.
}

#[test]
fn test_rollout_exact_resume_reproducibility_and_unfinished_handling() {
    let b = Board::standard();
    let cancel = AtomicBool::new(false);

    // 1. Continuous 42-trial run
    let mut cfg_full = RolloutConfig::from_profile(RolloutProfile::NativeFast);
    cfg_full.seed = 99999;
    let cp_full = RolloutCheckpoint {
        job_id: "cont".into(),
        xgid: "xgid-pos-A".into(),
        policy_version: HEURISTIC_POLICY_VERSION.into(),
        config: cfg_full,
        completed_trials: 0,
        unfinished_games: 0,
        total_attempts: 0,
        sum_x: 0.0,
        sum_x2: 0.0,
        wins: 0,
        gammons: 0,
        backgammons: 0,
    };
    let res_full = run_rollout_sync(cp_full, &b, Player::White, &cancel);
    assert_eq!(res_full.completed_trials, 42);
    assert!(res_full.ci_status.contains("Approximate"));
    assert!(!res_full.cubeful_supported);

    // 2. Deterministic Cancel-based Pause mid-run (at trial 20 with constant max_trials = 42)
    let mut cfg_cancel = RolloutConfig::from_profile(RolloutProfile::NativeFast);
    cfg_cancel.seed = 99999;
    let cp_cancel = RolloutCheckpoint {
        job_id: "resumed".into(),
        xgid: "xgid-pos-A".into(),
        policy_version: HEURISTIC_POLICY_VERSION.into(),
        config: cfg_cancel.clone(),
        completed_trials: 0,
        unfinished_games: 0,
        total_attempts: 0,
        sum_x: 0.0,
        sum_x2: 0.0,
        wins: 0,
        gammons: 0,
        backgammons: 0,
    };

    let cancel_flag = AtomicBool::new(false);
    let res_part = run_rollout_with_hook(cp_cancel, &b, Player::White, &cancel_flag, |done| {
        if done == 20 {
            cancel_flag.store(true, std::sync::atomic::Ordering::SeqCst);
        }
    });
    assert!(res_part.completed_trials > 0);
    assert!(res_part.completed_trials < cfg_cancel.max_trials);
    assert_eq!(res_part.completed_trials, 20);
    assert!(res_part.stopped_reason.contains("Cancelled"));

    let db = Database::open_in_memory().unwrap();
    let json = serde_json::to_string(&res_part.checkpoint).unwrap();
    db.save_rollout_checkpoint("resumed", "xgid-pos-A", &json).unwrap();
    let loaded: RolloutCheckpoint =
        serde_json::from_str(&db.load_rollout_checkpoint("resumed").unwrap().unwrap()).unwrap();

    // Valid Resume with identical config & cancel cleared
    assert!(loaded.validate_match("xgid-pos-A", &cfg_cancel, HEURISTIC_POLICY_VERSION).is_ok());
    let cancel_off = AtomicBool::new(false);
    let res_resumed = run_rollout_sync(loaded, &b, Player::White, &cancel_off);

    // Exact bit-for-bit comparison (to_bits()) across ALL statistical fields!
    assert_eq!(res_resumed.completed_trials, res_full.completed_trials);
    assert_eq!(res_resumed.unfinished_games, res_full.unfinished_games);
    assert_eq!(res_resumed.checkpoint.total_attempts, res_full.checkpoint.total_attempts);
    assert_eq!(res_resumed.checkpoint.wins, res_full.checkpoint.wins);
    assert_eq!(res_resumed.checkpoint.gammons, res_full.checkpoint.gammons);
    assert_eq!(res_resumed.checkpoint.backgammons, res_full.checkpoint.backgammons);
    assert_eq!(res_resumed.checkpoint.sum_x.to_bits(), res_full.checkpoint.sum_x.to_bits());
    assert_eq!(res_resumed.checkpoint.sum_x2.to_bits(), res_full.checkpoint.sum_x2.to_bits());
    assert_eq!(res_resumed.mean_equity.to_bits(), res_full.mean_equity.to_bits());
    assert_eq!(res_resumed.std_dev.to_bits(), res_full.std_dev.to_bits());
    assert_eq!(res_resumed.ci_95_half_width.to_bits(), res_full.ci_95_half_width.to_bits());
    assert_eq!(res_resumed.ci_95_full_width.to_bits(), res_full.ci_95_full_width.to_bits());
    assert_eq!(res_resumed.win_rate.to_bits(), res_full.win_rate.to_bits());
    assert_eq!(res_resumed.gammon_rate.to_bits(), res_full.gammon_rate.to_bits());
    assert_eq!(res_resumed.backgammon_rate.to_bits(), res_full.backgammon_rate.to_bits());

    // 3. Unfinished game handling: max_steps_per_game = 1 must NOT record 0.0 as a completed trial!
    let mut cfg_unfin = RolloutConfig::from_profile(RolloutProfile::Custom);
    cfg_unfin.max_steps_per_game = 1;
    cfg_unfin.max_trials = 5;
    let cp_unfin = RolloutCheckpoint {
        job_id: "unfin".into(),
        xgid: "std".into(),
        policy_version: HEURISTIC_POLICY_VERSION.into(),
        config: cfg_unfin,
        completed_trials: 0,
        unfinished_games: 0,
        total_attempts: 0,
        sum_x: 0.0,
        sum_x2: 0.0,
        wins: 0,
        gammons: 0,
        backgammons: 0,
    };
    let res_unfin = run_rollout_sync(cp_unfin, &b, Player::White, &cancel);
    assert_eq!(res_unfin.completed_trials, 0);
    assert!(res_unfin.unfinished_games > 0);
}

#[test]
fn test_rollout_checkpoint_rejects_every_config_mismatch() {
    let base_cfg = RolloutConfig::from_profile(RolloutProfile::NativeStandard);
    let cp = RolloutCheckpoint {
        job_id: "cfg-test".into(),
        xgid: "xgid-A".into(),
        policy_version: HEURISTIC_POLICY_VERSION.into(),
        config: base_cfg.clone(),
        completed_trials: 10,
        unfinished_games: 0,
        total_attempts: 10,
        sum_x: 1.0,
        sum_x2: 10.0,
        wins: 6,
        gammons: 1,
        backgammons: 0,
    };

    // Baseline match passes
    assert!(cp.validate_match("xgid-A", &base_cfg, HEURISTIC_POLICY_VERSION).is_ok());

    // 1. xgid mismatch
    assert!(cp.validate_match("xgid-B", &base_cfg, HEURISTIC_POLICY_VERSION).is_err());
    // 2. policy_version mismatch
    assert!(cp.validate_match("xgid-A", &base_cfg, "v0").is_err());
    // 3. profile mismatch
    let mut c = base_cfg.clone();
    c.profile = RolloutProfile::NativeDeep;
    assert!(cp.validate_match("xgid-A", &c, HEURISTIC_POLICY_VERSION).is_err());
    // 4. min_trials mismatch
    let mut c = base_cfg.clone();
    c.min_trials = 999;
    assert!(cp.validate_match("xgid-A", &c, HEURISTIC_POLICY_VERSION).is_err());
    // 5. max_trials mismatch
    let mut c = base_cfg.clone();
    c.max_trials = 999;
    assert!(cp.validate_match("xgid-A", &c, HEURISTIC_POLICY_VERSION).is_err());
    // 6. target_ci_half_width mismatch
    let mut c = base_cfg.clone();
    c.target_ci_half_width = Some(0.005);
    assert!(cp.validate_match("xgid-A", &c, HEURISTIC_POLICY_VERSION).is_err());
    // 7. seed mismatch
    let mut c = base_cfg.clone();
    c.seed = 42;
    assert!(cp.validate_match("xgid-A", &c, HEURISTIC_POLICY_VERSION).is_err());
    // 8. stratified_first_roll mismatch
    let mut c = base_cfg.clone();
    c.stratified_first_roll = false;
    assert!(cp.validate_match("xgid-A", &c, HEURISTIC_POLICY_VERSION).is_err());
    // 9. max_steps_per_game mismatch
    let mut c = base_cfg.clone();
    c.max_steps_per_game = 500;
    assert!(cp.validate_match("xgid-A", &c, HEURISTIC_POLICY_VERSION).is_err());
}

#[test]
fn test_tutor_gnubg_notation_resolution_and_persian_diff() {
    use backgammon_studio_lib::core::{generate_legal_moves, DiceRoll};
    use backgammon_studio_lib::engine::resolve_gnubg_notation_steps;

    let b = Board::standard();
    let d31 = DiceRoll::new(3, 1).unwrap();

    // Order-independent notation resolution: "8/5 6/5" vs "6/5 8/5"
    let best_steps = resolve_gnubg_notation_steps(&b, Player::White, d31, "8/5 6/5")
        .expect("Should resolve 8/5 6/5");
    let best_rev = resolve_gnubg_notation_steps(&b, Player::White, d31, "6/5 8/5")
        .expect("Should resolve reversed 6/5 8/5");
    assert_eq!(best_steps, best_rev);

    // Combined multi-die move notation: "24/18" on 4-2
    let d42 = DiceRoll::new(4, 2).unwrap();
    let combined = resolve_gnubg_notation_steps(&b, Player::White, d42, "24/18")
        .expect("Should resolve combined move 24/18");
    assert_eq!(combined.len(), 2);

    // Doubles multiplicity notation: "24/20(2) 13/9(2)" on 4-4
    let d44 = DiceRoll::new(4, 4).unwrap();
    let doubles = resolve_gnubg_notation_steps(&b, Player::White, d44, "24/20(2) 13/9(2)")
        .expect("Should resolve doubles multiplicity notation");
    assert_eq!(doubles.len(), 4);

    // Compare distinct played move (24/21 24/23) vs best move (8/5 6/5)
    let played_steps = resolve_gnubg_notation_steps(&b, Player::White, d31, "24/21 24/23")
        .expect("Should resolve 24/21 24/23");
    let legal = generate_legal_moves(&b, Player::White, d31);
    let played_board = &legal
        .iter()
        .find(|m| m.steps == played_steps)
        .unwrap()
        .resulting_board;
    let best_board = &legal
        .iter()
        .find(|m| m.steps == best_steps)
        .unwrap()
        .resulting_board;

    let fa = explain_move_difference_fa(played_board, best_board, Player::White, 0.15);
    assert!(
        fa.contains("Home Board") || fa.contains("Blot"),
        "Tutor explanation must reflect actual tactical difference between played and best boards: {}",
        fa
    );
    assert!(fa.contains("0.150"));
}

#[test]
fn test_rollout_concurrent_cancel_and_checkpoint_resume() {
    use std::sync::{Arc, atomic::Ordering};
    use backgammon_studio_lib::storage::Database;

    let b = Board::standard();
    let cfg = RolloutConfig::from_profile(RolloutProfile::NativeStandard);
    let cp = RolloutCheckpoint {
        job_id: "concurrent-cancel-job".into(),
        xgid: "xgid-std".into(),
        policy_version: HEURISTIC_POLICY_VERSION.into(),
        config: cfg.clone(),
        completed_trials: 0,
        unfinished_games: 0,
        total_attempts: 0,
        sum_x: 0.0,
        sum_x2: 0.0,
        wins: 0,
        gammons: 0,
        backgammons: 0,
    };

    let cancel = Arc::new(AtomicBool::new(false));
    let cancel_worker = Arc::clone(&cancel);
    let b_worker = b.clone();

    let handle = std::thread::spawn(move || {
        run_rollout_sync(cp, &b_worker, Player::White, &cancel_worker)
    });

    std::thread::sleep(std::time::Duration::from_millis(5));
    cancel.store(true, Ordering::SeqCst);

    let partial = handle.join().expect("Worker thread should join cleanly");
    assert!(
        partial.completed_trials < cfg.max_trials,
        "Expected early stop on cancel, got {} trials",
        partial.completed_trials
    );

    let db = Database::open_in_memory().unwrap();
    let json = serde_json::to_string(&partial.checkpoint).unwrap();
    db.save_rollout_checkpoint("concurrent-cancel-job", "xgid-std", &json)
        .unwrap();
    let loaded_json = db
        .load_rollout_checkpoint("concurrent-cancel-job")
        .unwrap()
        .unwrap();
    let loaded_cp: RolloutCheckpoint = serde_json::from_str(&loaded_json).unwrap();
    assert!(loaded_cp
        .validate_match("xgid-std", &cfg, HEURISTIC_POLICY_VERSION)
        .is_ok());

    let cancel_resume = AtomicBool::new(false);
    let resumed = run_rollout_sync(loaded_cp, &b, Player::White, &cancel_resume);
    assert!(resumed.completed_trials >= cfg.min_trials);
}
