use std::sync::{Arc, Mutex};

// GNUbg creates a shared per-user configuration directory; its real-CLI tests
// must not start multiple instances against that directory concurrently.
static GNU_BG_TEST_LOCK: Mutex<()> = Mutex::new(());
use std::thread;
use std::time::Duration;

use backgammon_studio_lib::core::{
    decode_xgid, encode_xgid, Board, DiceRoll, GameMode, MatchState, Player, TurnPhase,
};
use backgammon_studio_lib::engine::GnuBgAdapter;

fn require_gnubg() -> GnuBgAdapter {
    let adapter = GnuBgAdapter::new(None);
    assert!(
        adapter.get_path().is_some(),
        "gnubg executable not found in PATH for integration tests"
    );
    adapter
}

#[test]
fn test_gnubg_invalid_path_falls_back_when_installed() {
    let _guard = GNU_BG_TEST_LOCK.lock().expect("GNUbg test lock poisoned");
    let adapter = GnuBgAdapter::new(Some("/nonexistent/path/to/gnubg_missing".into()));
    let info = adapter.info();

    // This suite runs both on machines without GNUbg and in CI where a real
    // CLI is staged. An invalid configured path must fall back when available.
    if info.capabilities.is_ready {
        assert!(info.capabilities.version.is_some());
        let mut position = MatchState::new(GameMode::FreePlay, 0, false, false);
        position.phase = TurnPhase::NeedRollOrDouble;
        position.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
        let result = adapter.analyze_hint(&position, 0, 10)
            .expect("invalid configured path should fall back to installed GNUbg");
        assert!(!result.moves.is_empty());
    } else {
        assert!(info.capabilities.version.is_none());
        let mut position = MatchState::new(GameMode::FreePlay, 0, false, false);
        position.phase = TurnPhase::NeedRollOrDouble;
        position.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
        let err = adapter.analyze_hint(&position, 0, 10).unwrap_err();
        assert!(
            err.contains("Failed to launch") || err.contains("not installed"),
            "Unexpected error: {}",
            err
        );
    }
}

#[test]
fn test_gnubg_malformed_output_rejected() {
    let bad_output = "\
1. Cubeful 0-ply   8/5 6/5                      Eq.:  +0.114
   0.542  0.900  0.008 - 0.458  0.051  0.003"; // p1 > p0 is mathematically invalid!
    let err = GnuBgAdapter::parse_hint_output(bad_output).unwrap_err();
    assert!(err.contains("Invalid win probability ordering"));

    let truncated_output = "1. Cubeful 0-ply   8/5 6/5                      Eq.:  +0.114\n";
    let err2 = GnuBgAdapter::parse_hint_output(truncated_output).unwrap_err();
    assert!(err2.contains("missing probability vector"));
}

#[test]
#[ignore = "Requires real GNU Backgammon CLI installed (run in CI gnubg job)"]
fn test_gnubg_standard_bar_bearoff_forced_and_sequential() {
    let _guard = GNU_BG_TEST_LOCK.lock().expect("GNUbg test lock poisoned");
    let adapter = require_gnubg();
    let info = adapter.info();
    assert!(info.capabilities.is_ready);
    println!("[GnuBG Version]: {:?}", info.capabilities.version);

    // 1. Standard Opening 3-1 (White)
    let mut m_std = MatchState::new(GameMode::MoneyGame, 0, false, false);
    m_std.phase = TurnPhase::NeedRollOrDouble;
    m_std.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
    let res_std = adapter.analyze_hint(&m_std, 0, 10).unwrap();
    println!("[RAW STANDARD 3-1]:\n{}", res_std.raw_output);
    assert!(!res_std.moves.is_empty());
    assert!(res_std.moves[0].move_notation.contains("8/5"));
    assert!(res_std.moves[0].probabilities.validate().is_ok());

    // 2. Bar Position (White on bar, rolled 5-2)
    let mut b_bar = Board::empty();
    b_bar.bar[0] = 1;
    b_bar.points[5] = 14;
    b_bar.points[0] = -13;
    b_bar.points[18] = -2;
    let mut m_bar = MatchState::new(GameMode::MoneyGame, 0, false, false);
    m_bar.phase = TurnPhase::NeedRollOrDouble;
    m_bar.board = b_bar;
    m_bar.roll_dice(Some(DiceRoll::new(5, 2).unwrap())).unwrap();
    let res_bar = adapter.analyze_hint(&m_bar, 0, 10).unwrap();
    println!("[RAW BAR 5-2]:\n{}", res_bar.raw_output);
    assert!(res_bar.moves[0].move_notation.contains("bar/"));

    // 3. Bear-off Position (White bearing off)
    let mut b_off = Board::empty();
    b_off.points[0] = 2;
    b_off.points[1] = 2;
    b_off.off[0] = 11;
    b_off.points[23] = -4;
    b_off.off[1] = 11;
    let mut m_off = MatchState::new(GameMode::MoneyGame, 0, false, false);
    m_off.phase = TurnPhase::NeedRollOrDouble;
    m_off.board = b_off;
    m_off.roll_dice(Some(DiceRoll::new(2, 1).unwrap())).unwrap();
    let res_off = adapter.analyze_hint(&m_off, 0, 10).unwrap();
    println!("[RAW BEAR-OFF 2-1]:\n{}", res_off.raw_output);
    assert!(!res_off.moves.is_empty());
    assert!(res_off.moves[0].probabilities.p0_win > 0.5);

    // 4. Forced Move Position (1 legal move)
    let mut b_forced = Board::empty();
    b_forced.bar[0] = 1;
    b_forced.points[18] = -2; // 19-pt blocked (die 6 blocked)
    b_forced.points[19] = -2; // 20-pt blocked (die 5 blocked)
    b_forced.points[20] = -2; // 21-pt blocked (die 4 blocked)
    b_forced.points[21] = -2; // 22-pt blocked (die 3 blocked)
    b_forced.points[22] = -2; // 23-pt blocked (die 2 blocked)
    b_forced.points[23] = 0;  // 24-pt open (die 1 open!)
    b_forced.points[5] = 14;
    b_forced.points[0] = -5;
    let mut m_forced = MatchState::new(GameMode::MoneyGame, 0, false, false);
    m_forced.phase = TurnPhase::NeedRollOrDouble;
    m_forced.board = b_forced;
    m_forced.roll_dice(Some(DiceRoll::new(6, 1).unwrap())).unwrap();
    let res_forced = adapter.analyze_hint(&m_forced, 0, 10).unwrap();
    println!("[RAW FORCED 6-1]:\n{}", res_forced.raw_output);
    assert_eq!(res_forced.moves.len(), 1);
    // GnuBG combines bar -> 24 -> 18 into "bar/18"
    assert!(
        res_forced.moves[0].move_notation.contains("bar/18")
            || res_forced.moves[0].move_notation.contains("bar/24"),
        "Unexpected forced move notation: {}",
        res_forced.moves[0].move_notation
    );

    // 5. Black's turn (verify player-on-roll perspective)
    let mut m_black = MatchState::new(GameMode::MoneyGame, 0, false, false);
    m_black.turn = Player::Black;
    m_black.dice = Some(DiceRoll::new(6, 5).unwrap());
    m_black.phase = TurnPhase::NeedMove;
    let xgid_b = encode_xgid(&m_black);
    assert_eq!(decode_xgid(&xgid_b).unwrap().turn, Player::Black);
    let res_black = adapter.analyze_hint(&m_black, 1, 5).unwrap();
    assert!(!res_black.moves.is_empty());
    assert_eq!(res_black.lookahead_rolls, 1);
}

#[test]
#[ignore = "Requires real GNU Backgammon CLI installed (run in CI gnubg job)"]
fn test_gnubg_static_probabilities_for_resignation_policy() {
    let _guard = GNU_BG_TEST_LOCK.lock().expect("GNUbg test lock poisoned");
    let adapter = require_gnubg();
    let mut position = MatchState::new(GameMode::MoneyGame, 0, false, false);
    position.phase = TurnPhase::NeedRollOrDouble;
    position.turn = Player::Black;

    let probabilities = adapter.analyze_resignation_probabilities(&position, 0)
        .expect("GNUbg should return a static five-outcome probability vector");
    assert!(probabilities.validate().is_ok());
    assert!((0.0..=1.0).contains(&probabilities.p0_win));
    assert!((0.0..=1.0).contains(&probabilities.p3_lose_gammon));
}

#[test]
#[ignore = "Requires real GNU Backgammon CLI installed (run in CI gnubg job)"]
fn test_gnubg_combined_ai_pre_roll_analysis() {
    let _guard = GNU_BG_TEST_LOCK.lock().expect("GNUbg test lock poisoned");
    let adapter = require_gnubg();
    let mut position = MatchState::new(GameMode::MoneyGame, 0, false, true);
    position.turn = Player::Black;
    position.phase = TurnPhase::NeedRollOrDouble;

    let (quick, cube, beaver) = adapter
        .analyze_ai_turn_pre_roll(&position, true, true)
        .expect("combined pre-roll analysis should succeed");
    let quick = quick.expect("combined output should include resignation probabilities");
    let cube = cube.expect("combined output should include the cube hint");
    let beaver = beaver.expect("Beaver-enabled money game should include its response equity");
    assert!(quick.validate().is_ok());
    assert!(cube.no_double_equity.is_finite());
    assert!(cube.double_pass_equity.is_finite());
    assert!(cube.double_take_equity.is_finite());
    assert!(beaver.is_finite());

    let (quick_only, cube_none, beaver_none) = adapter
        .analyze_ai_turn_pre_roll(&position, true, false)
        .expect("resignation-only pre-roll analysis should succeed");
    assert!(quick_only.is_some());
    assert!(cube_none.is_none());
    assert!(beaver_none.is_none());
}

#[test]
#[ignore = "Requires real GNU Backgammon CLI installed (run in CI gnubg job)"]
fn test_gnubg_combined_ai_pre_roll_analysis() {
    let _guard = GNU_BG_TEST_LOCK.lock().expect("GNUbg test lock poisoned");
    let adapter = require_gnubg();
    let mut position = MatchState::new(GameMode::MoneyGame, 0, false, true);
    position.turn = Player::Black;
    position.phase = TurnPhase::NeedRollOrDouble;

    let (quick, cube, beaver) = adapter
        .analyze_ai_turn_pre_roll(&position, true, true)
        .expect("combined pre-roll analysis should succeed");
    let quick = quick.expect("combined output should include resignation probabilities");
    let cube = cube.expect("combined output should include the cube hint");
    let beaver = beaver.expect("Beaver-enabled money game should include its response equity");
    assert!(quick.validate().is_ok());
    assert!(cube.no_double_equity.is_finite());
    assert!(cube.double_pass_equity.is_finite());
    assert!(cube.double_take_equity.is_finite());
    assert!(beaver.is_finite());

    let (quick_only, cube_none, beaver_none) = adapter
        .analyze_ai_turn_pre_roll(&position, true, false)
        .expect("resignation-only pre-roll analysis should succeed");
    assert!(quick_only.is_some());
    assert!(cube_none.is_none());
    assert!(beaver_none.is_none());
}

#[test]
#[ignore = "Requires real GNU Backgammon CLI installed (run in CI gnubg job)"]
fn test_gnubg_timeout_and_cancellation() {
    let _guard = GNU_BG_TEST_LOCK.lock().expect("GNUbg test lock poisoned");
    let adapter = Arc::new(require_gnubg());
    let mut m = MatchState::new(GameMode::MoneyGame, 0, false, false);
    m.phase = TurnPhase::NeedRollOrDouble;
    m.roll_dice(Some(DiceRoll::new(4, 2).unwrap())).unwrap();

    // 1. Timeout test: 10ms is far shorter than 4-ply GnuBG evaluation
    adapter.set_timeout_ms(10).unwrap();
    let timeout_res = adapter.analyze_hint(&m, 4, 10);
    assert!(timeout_res.is_err());
    assert!(
        timeout_res.as_ref().unwrap_err().contains("timed out"),
        "Expected timeout error, got: {:?}",
        timeout_res
    );

    // 2. Cancellation test on 4-ply evaluation
    adapter.set_timeout_ms(15_000).unwrap();
    let adapter_clone = Arc::clone(&adapter);
    let handle = thread::spawn(move || {
        thread::sleep(Duration::from_millis(50));
        adapter_clone.cancel_active();
    });
    let cancel_res = adapter.analyze_hint(&m, 4, 10);
    handle.join().unwrap();
    assert!(cancel_res.is_err());
    println!("[Cancel Test Error]: {}", cancel_res.unwrap_err());
}
