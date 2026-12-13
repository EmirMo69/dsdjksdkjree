use std::sync::{Arc, Mutex};

// GNUbg creates a shared per-user configuration directory; its real-CLI tests
// must not start multiple instances against that directory concurrently.
static GNU_BG_TEST_LOCK: Mutex<()> = Mutex::new(());
use std::thread;
use std::time::Duration;

use backgammon_studio_lib::analysis::{
    compare_beaver_enabled_cube_decision, compare_beaver_response, compare_cube_decision,
    MatchEquityTable,
};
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
fn test_gnubg_real_cube_decisions_match_play_post_crawford_and_beaver() {
    let _guard = GNU_BG_TEST_LOCK.lock().expect("GNUbg test lock poisoned");
    let adapter = require_gnubg();

    let mut pre_crawford = MatchState::new(GameMode::MatchPlay, 7, false, false);
    pre_crawford.phase = TurnPhase::NeedRollOrDouble;
    pre_crawford.score = [3, 5];
    let pre = adapter.analyze_cube_hint(&pre_crawford, 2)
        .expect("GNUbg should return real Match Play cube equities before Crawford");
    assert_eq!(pre.lookahead_rolls, 2, "Match Play comparison must use the HedgeHog 2-ply depth");
    assert!(pre.no_double_equity.is_finite());
    assert!(pre.double_pass_equity.is_finite());
    assert!(pre.double_take_equity.is_finite());
    println!(
        "[GNUbg Match Play 3-5] action={:?} no-double={:.6} pass={:.6} take={:.6}\n{}",
        pre.proper_cube_action, pre.no_double_equity, pre.double_pass_equity,
        pre.double_take_equity, pre.raw_output
    );

    let pre_response = compare_cube_decision(
        "double_take", pre.no_double_equity, pre.double_pass_equity, pre.double_take_equity,
    ).expect("GNUbg response equities should classify Take or Pass");
    println!("[GNUbg Match Play 3-5 responder choice] {}", pre_response.best_action);

    // Exact score match for the HedgeHog 3-away / 3-away reference fixture.
    let mut three_away_each = MatchState::new(GameMode::MatchPlay, 7, false, false);
    three_away_each.phase = TurnPhase::NeedRollOrDouble;
    three_away_each.score = [4, 4];
    let balanced = adapter.analyze_cube_hint(&three_away_each, 2)
        .expect("GNUbg should evaluate the exact HedgeHog 4-4 Match Play reference score");
    assert_eq!(balanced.lookahead_rolls, 2);
    assert!(balanced.no_double_equity.is_finite());
    assert!(balanced.double_pass_equity.is_finite());
    assert!(balanced.double_take_equity.is_finite());
    let balanced_offer = compare_cube_decision(
        "double_offer", balanced.no_double_equity, balanced.double_pass_equity, balanced.double_take_equity,
    ).expect("Exact 4-4 reference offer equities should classify");
    let balanced_response = compare_cube_decision(
        "double_take", balanced.no_double_equity, balanced.double_pass_equity, balanced.double_take_equity,
    ).expect("Exact 4-4 reference response equities should classify");
    println!(
        "[GNUbg Match Play 4-4 HedgeHog reference] offer={} response={} no-double={:.6} pass={:.6} take={:.6}\\n{}",
        balanced_offer.best_action, balanced_response.best_action,
        balanced.no_double_equity, balanced.double_pass_equity, balanced.double_take_equity,
        balanced.raw_output
    );

    let mut post_crawford = MatchState::new(GameMode::MatchPlay, 7, false, false);
    post_crawford.phase = TurnPhase::NeedRollOrDouble;
    post_crawford.score = [6, 4];
    post_crawford.crawford_used = true;
    post_crawford.turn = Player::Black;
    assert!(post_crawford.can_double());
    let post = adapter.analyze_cube_hint(&post_crawford, 2)
        .expect("GNUbg should return real Post-Crawford trailer cube equities");
    assert_eq!(post.lookahead_rolls, 2, "Post-Crawford comparison must use the HedgeHog 2-ply depth");
    assert!(post.no_double_equity.is_finite());
    assert!(post.double_pass_equity.is_finite());
    assert!(post.double_take_equity.is_finite());
    println!(
        "[GNUbg Post-Crawford 6-4] action={:?} no-double={:.6} pass={:.6} take={:.6}\n{}",
        post.proper_cube_action, post.no_double_equity, post.double_pass_equity,
        post.double_take_equity, post.raw_output
    );

    // HedgeHog's reference uses Kazaross-XG2. GNUbg installations can retain
    // another user-selected MET, so repeat the identical position with the
    // bundled Kazaross-XG2 table to isolate MET effects from depth/position.
    let kazaross_met = "/usr/share/gnubg/met/Kazaross-XG2.xml";
    if std::path::Path::new(kazaross_met).is_file() {
        let post_kazaross = adapter
            .analyze_cube_hint_with_met_path(&post_crawford, 2, Some(kazaross_met))
            .expect("GNUbg should evaluate the same Post-Crawford position with Kazaross-XG2 MET");
        let no_double_line = post_kazaross.raw_output.lines()
            .find(|line| line.contains("No double") && !line.contains("Proper cube action"))
            .expect("GNUbg raw cube report should contain its No double line");
        let printed_equity = no_double_line.split_whitespace().last()
            .expect("GNUbg No double line should end in its equity");
        let printed_digits = printed_equity.split('.').nth(1).map(str::len).unwrap_or(0);
        assert!(
            printed_digits >= 6,
            "GNUbg must expose at least six decimal places for exact cross-engine comparison; got {printed_equity}"
        );

        let probability_line = post_kazaross.raw_output.lines().find(|line| {
            let fields = line.split_whitespace().collect::<Vec<_>>();
            fields.len() == 7 && fields[3] == "-"
                && fields[0].parse::<f64>().is_ok()
                && fields[1].parse::<f64>().is_ok()
                && fields[2].parse::<f64>().is_ok()
                && fields[4].parse::<f64>().is_ok()
                && fields[5].parse::<f64>().is_ok()
                && fields[6].parse::<f64>().is_ok()
        }).expect("GNUbg raw cube report should contain its six-outcome probability row");
        let fields = probability_line.split_whitespace().collect::<Vec<_>>();
        let gnubg_probabilities = [
            fields[0].parse::<f64>().unwrap(),
            fields[1].parse::<f64>().unwrap(),
            fields[2].parse::<f64>().unwrap(),
            fields[4].parse::<f64>().unwrap(),
            fields[5].parse::<f64>().unwrap(),
            fields[6].parse::<f64>().unwrap(),
        ];
        // Exact Fox v1.0 probabilities captured from the same standard-opening
        // Post-Crawford OGID at 2-ply in the HedgeHog reference artifact.
        let hedgehog_probabilities = [
            0.5239623188972473,
            0.15365846455097198,
            0.007793392054736614,
            0.12654651701450348,
            0.00702175498008728,
        ];
        let probability_deltas = [
            gnubg_probabilities[0] - hedgehog_probabilities[0],
            gnubg_probabilities[1] - hedgehog_probabilities[1],
            gnubg_probabilities[2] - hedgehog_probabilities[2],
            gnubg_probabilities[4] - hedgehog_probabilities[3],
            gnubg_probabilities[5] - hedgehog_probabilities[4],
        ];
        let official_pc_pass_mwc = MatchEquityTable::kazaross_xg2()
            .mwc(2, 1, true)
            .expect("Kazaross-XG2 Post-Crawford 2-away vs 1-away MWC should be exact");
        let gnubg_no_double_mwc =
            (post_kazaross.no_double_equity + 1.0) * 0.5 * official_pc_pass_mwc;
        println!(
            "[Cross-engine Post-Crawford exact] GNUbg-EMG={:.8} GNUbg-MWC={:.8} KXG2-pass-anchor={:.8} HedgeHog-MWC={:.8} HedgeHog-EMG={:.8} HedgeHog-pass-anchor={:.8}",
            post_kazaross.no_double_equity,
            gnubg_no_double_mwc,
            official_pc_pass_mwc,
            0.33942911028862_f64,
            0.39202427864074707_f64,
            0.4876770079135895_f64
        );
        println!(
            "[Cross-engine Post-Crawford probabilities] GNUbg={:.8}/{:.8}/{:.8}/{:.8}/{:.8} HedgeHog={:.8}/{:.8}/{:.8}/{:.8}/{:.8} delta={:.8}/{:.8}/{:.8}/{:.8}/{:.8}",
            gnubg_probabilities[0], gnubg_probabilities[1], gnubg_probabilities[2],
            gnubg_probabilities[4], gnubg_probabilities[5],
            hedgehog_probabilities[0], hedgehog_probabilities[1], hedgehog_probabilities[2],
            hedgehog_probabilities[3], hedgehog_probabilities[4],
            probability_deltas[0], probability_deltas[1], probability_deltas[2],
            probability_deltas[3], probability_deltas[4]
        );
        println!(
            "[GNUbg Post-Crawford 6-4 Kazaross-XG2 MET] action={:?} no-double={:.8} pass={:.8} take={:.8}\\n{}",
            post_kazaross.proper_cube_action, post_kazaross.no_double_equity,
            post_kazaross.double_pass_equity, post_kazaross.double_take_equity,
            post_kazaross.raw_output
        );    } else {
        println!("[GNUbg Post-Crawford 6-4 Kazaross-XG2 MET] skipped: {kazaross_met} not installed");
    }

    let post_offer = compare_cube_decision(
        "double_offer", post.no_double_equity, post.double_pass_equity, post.double_take_equity,
    ).expect("Post-Crawford GNUbg equities should classify Double or No Double");
    let post_response = compare_cube_decision(
        "double_take", post.no_double_equity, post.double_pass_equity, post.double_take_equity,
    ).expect("Post-Crawford GNUbg response equities should classify Take or Pass");
    println!(
        "[GNUbg Post-Crawford decisions] offer={} response={}",
        post_offer.best_action, post_response.best_action
    );

    // Color/turn reflection control: same 4-away trailer vs 6-away leader,
    // with colors and score slots mirrored. The opening board is symmetric,
    // so current-player cube equities must agree within GNUbg's printed
    // precision. This catches accidental score-perspective or XGID turn swaps.
    let mut post_crawford_mirror = MatchState::new(GameMode::MatchPlay, 7, false, false);
    post_crawford_mirror.phase = TurnPhase::NeedRollOrDouble;
    post_crawford_mirror.score = [4, 6];
    post_crawford_mirror.crawford_used = true;
    post_crawford_mirror.turn = Player::White;
    assert!(post_crawford_mirror.can_double());
    let post_mirror = adapter
        .analyze_cube_hint_with_met_path(&post_crawford_mirror, 2, Some(kazaross_met))
        .expect("GNUbg should evaluate the color-reflected Post-Crawford position");
    for (label, a, b) in [
        ("No Double", post.no_double_equity, post_mirror.no_double_equity),
        ("Double/Pass", post.double_pass_equity, post_mirror.double_pass_equity),
        ("Double/Take", post.double_take_equity, post_mirror.double_take_equity),
    ] {
        assert!(
            (a - b).abs() <= 0.0011,
            "Post-Crawford color reflection changed {label}: original={a:.6}, mirror={b:.6}"
        );
    }
    println!(
        "[GNUbg Post-Crawford color-reflection] original={:.6}/{:.6}/{:.6} mirror={:.6}/{:.6}/{:.6}",
        post.no_double_equity, post.double_pass_equity, post.double_take_equity,
        post_mirror.no_double_equity, post_mirror.double_pass_equity, post_mirror.double_take_equity
    );

    let mut two_cube = MatchState::new(GameMode::MatchPlay, 7, false, false);
    two_cube.phase = TurnPhase::NeedRollOrDouble;
    two_cube.score = [2, 2];
    two_cube.cube.value = 2;
    let two = adapter.analyze_cube_hint(&two_cube, 2)
        .expect("GNUbg should preserve a centered two-point cube in Match Play");
    assert_eq!(two.lookahead_rolls, 2, "Centered-cube comparison must use the HedgeHog 2-ply depth");
    assert!(two.no_double_equity.is_finite());
    assert!(two.double_pass_equity.is_finite());
    assert!(two.double_take_equity.is_finite());
    println!(
        "[GNUbg Match Play centered 2-cube 2-2] action={:?} no-double={:.6} pass={:.6} take={:.6}\n{}",
        two.proper_cube_action, two.no_double_equity, two.double_pass_equity,
        two.double_take_equity, two.raw_output
    );

    let offer_comparison = compare_cube_decision(
        "double_offer", two.no_double_equity, two.double_pass_equity, two.double_take_equity,
    ).expect("GNUbg two-cube offer equities should classify");
    println!("[GNUbg Match Play centered 2-cube decision] {}", offer_comparison.best_action);

    let mut beaver = MatchState::new(GameMode::MoneyGame, 0, false, true);
    beaver.phase = TurnPhase::NeedRollOrDouble;
    let (ordinary, beaver_equity) = adapter.analyze_cube_hint_with_beaver(&beaver, 2)
        .expect("GNUbg should return real Double/Take/Pass and Beaver response equities");
    assert_eq!(ordinary.lookahead_rolls, 2, "Beaver comparison must use the HedgeHog 2-ply depth");
    assert!(ordinary.no_double_equity.is_finite());
    assert!(ordinary.double_pass_equity.is_finite());
    assert!(ordinary.double_take_equity.is_finite());
    assert!(beaver_equity.is_finite());
    println!(
        "[GNUbg Money Game Beaver original cube 1] no-double={:.6} pass={:.6} take={:.6} beaver-response={:.6}\n{}",
        ordinary.no_double_equity, ordinary.double_pass_equity,
        ordinary.double_take_equity, beaver_equity, ordinary.raw_output
    );

    let beaver_comparison = compare_beaver_enabled_cube_decision(
        "double_offer",
        ordinary.no_double_equity,
        ordinary.double_pass_equity,
        ordinary.double_take_equity,
        beaver_equity * 4.0,
        -2.0,
    ).expect("GNUbg Beaver-enabled decision should classify Double/No Double");
    let beaver_response = compare_beaver_enabled_cube_decision(
        "double_take",
        ordinary.no_double_equity,
        ordinary.double_pass_equity,
        ordinary.double_take_equity,
        beaver_equity * 4.0,
        -2.0,
    ).expect("GNUbg Beaver-enabled response should classify Take/Pass/Beaver");
    let beaver_take_or_drop = compare_beaver_response(
        "beaver_take", beaver_equity * 4.0, -2.0,
    ).expect("GNUbg Beaver follow-up should classify Take or Drop");
    println!(
        "[GNUbg Beaver decisions] offer={} response={} original-doubler-followup={}",
        beaver_comparison.best_action, beaver_response.best_action,
        beaver_take_or_drop.best_action
    );

    beaver.cube.value = 2;
    let (ordinary_two, beaver_two) = adapter.analyze_cube_hint_with_beaver(&beaver, 2)
        .expect("GNUbg should scale Beaver response from an original two-point cube");
    let mut expected = beaver.clone();
    expected.cube.value = 8;
    expected.cube.owner = Some(Player::Black);
    let standalone = adapter.analyze_no_double_equity(&expected, 2)
        .expect("GNUbg should evaluate the matching eight-point Beaver cube");
    assert!(ordinary_two.double_take_equity.is_finite());
    assert!(beaver_two.is_finite());
    assert!((beaver_two - standalone).abs() < 1e-6);
    println!(
        "[GNUbg Money Game Beaver original cube 2] no-double={:.6} pass={:.6} take={:.6} beaver-response={:.6} standalone-8-cube={:.6}",
        ordinary_two.no_double_equity, ordinary_two.double_pass_equity,
        ordinary_two.double_take_equity, beaver_two, standalone
    );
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
