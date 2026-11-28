use std::sync::atomic::AtomicBool;
use backgammon_studio_lib::analysis::{
    classify_error, compute_game_summary, explain_move_difference_fa, run_rollout_sync,
    ErrorClass, ErrorThresholds, MatchEquityTable, RolloutCheckpoint, RolloutConfig,
    RolloutProfile, TurnAnalysis,
};
use backgammon_studio_lib::core::{generate_legal_moves, Board, DiceRoll, Player};
use backgammon_studio_lib::engine::ProbabilityVector;
use backgammon_studio_lib::storage::Database;

#[test]
fn test_probability_vector_boundary_equalities_and_tolerance() {
    // Equality: p2 == p1 == p0 and p4 == p3 == 1 - p0
    let p_eq = ProbabilityVector {
        p0_win: 0.60,
        p1_win_gammon: 0.60,
        p2_win_bg: 0.60,
        p3_lose_gammon: 0.40,
        p4_lose_bg: 0.40,
    };
    assert!(p_eq.validate().is_ok());

    // Rounding tolerance (0.001 overshoot from 3-decimal text)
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
fn test_match_equity_table_kazaross_xg2_and_custom_csv() {
    let met = MatchEquityTable::kazaross_xg2();
    assert!((met.mwc(5, 5, false) - 0.500).abs() < 1e-6);
    assert!((met.mwc(1, 2, false) - 0.677).abs() < 1e-6);
    assert!((met.mwc(1, 2, true) - 0.750).abs() < 1e-6); // Post-Crawford 1-away vs 2-away
    assert!(met.unit_mwc(5, 5, 1, false) > 0.0);

    let csv = "50,68\n32,50\n";
    let custom = MatchEquityTable::from_csv("TestMET".into(), csv).unwrap();
    assert!((custom.mwc(1, 2, false) - 0.68).abs() < 1e-6);
}

#[test]
fn test_pr_calculation_excludes_forced_and_separates_checker_cube() {
    let t = ErrorThresholds::default();
    let analyses = vec![
        TurnAnalysis {
            turn_index: 1,
            player: Player::White,
            is_cube_decision: false,
            is_forced: true, // Must be excluded!
            best_move: "bar/24".into(),
            played_move: "bar/24".into(),
            best_equity: 0.0,
            played_equity: 0.0,
            equity_loss_emg: 0.0,
            error_class: ErrorClass::None,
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
        },
    ];

    let summary = compute_game_summary(&analyses);
    assert_eq!(summary.total_decisions, 2);
    assert_eq!(summary.checker_decisions, 1);
    assert_eq!(summary.cube_decisions, 1);
    assert_eq!(summary.blunders, 1);
    assert_eq!(summary.inaccuracies, 1);
    // Total error = 0.100 across 2 decisions -> 500 * 0.050 = 25.0
    assert!((summary.provisional_pr.unwrap() - 25.0).abs() < 1e-6);
}

#[test]
fn test_persian_tactical_explainer_uses_real_board_deltas() {
    let b = Board::standard();
    let moves = generate_legal_moves(&b, Player::White, DiceRoll::new(3, 1).unwrap());
    let best = moves
        .iter()
        .find(|m| m.resulting_board.relative_at(Player::White, 5) == 2)
        .unwrap();
    let worse = moves
        .iter()
        .find(|m| m.resulting_board.relative_at(Player::White, 5) == 0)
        .unwrap();

    let text = explain_move_difference_fa(
        &worse.resulting_board,
        &best.resulting_board,
        Player::White,
        0.095,
    );
    assert!(!text.is_empty());
    assert!(text.contains("0.095"));
    assert!(text.contains("Home Board") || text.contains("زنجیره") || text.contains("مهره تک"));
}

#[test]
fn test_rollout_checkpoint_pause_and_resume_in_sqlite() {
    let b = Board::standard();
    let cancel = AtomicBool::new(false);

    // Run 20 trials first
    let mut cfg = RolloutConfig::from_profile(RolloutProfile::Custom);
    cfg.min_trials = 20;
    cfg.max_trials = 20;
    cfg.target_ci_half_width = None;

    let cp = RolloutCheckpoint {
        job_id: "test-job-1".into(),
        xgid: "std".into(),
        config: cfg,
        completed_trials: 0,
        sum_x: 0.0,
        sum_x2: 0.0,
        wins: 0,
        gammons: 0,
        backgammons: 0,
        rng_step: 0,
    };

    let res1 = run_rollout_sync(cp, &b, Player::White, &cancel);
    assert_eq!(res1.completed_trials, 20);
    assert!((res1.ci_95_full_width - 2.0 * res1.ci_95_half_width).abs() < 1e-9);

    // Save checkpoint to SQLite, reload, and resume to 42 trials
    let db = Database::open_in_memory().unwrap();
    let json = serde_json::to_string(&res1.checkpoint).unwrap();
    db.save_rollout_checkpoint("test-job-1", "std", &json).unwrap();
    let loaded_json = db.load_rollout_checkpoint("test-job-1").unwrap().unwrap();
    let mut resumed_cp: RolloutCheckpoint = serde_json::from_str(&loaded_json).unwrap();
    resumed_cp.config.max_trials = 42;

    let res2 = run_rollout_sync(resumed_cp, &b, Player::White, &cancel);
    assert_eq!(res2.completed_trials, 42);
    assert!(res2.stratified_sampling_applied);
}
