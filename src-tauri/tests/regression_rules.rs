use backgammon_studio_lib::core::{
    decode_ogid, decode_ogxm, decode_xgid, encode_ogid, encode_ogxm, encode_xgid,
    generate_legal_moves, Board, DiceRoll, GameMode, GameOutcomeType, MatchState, Player,
    TurnPhase,
};
use backgammon_studio_lib::engine::ProbabilityVector;
use backgammon_studio_lib::storage::Database;

#[test]
fn test_standard_board_pips_and_validity() {
    let b = Board::standard();
    assert!(b.is_valid());
    assert_eq!(b.pip_count(Player::White), 167);
    assert_eq!(b.pip_count(Player::Black), 167);
    assert!(!b.can_bear_off(Player::White));
    assert!(!b.can_bear_off(Player::Black));
}

#[test]
fn test_opening_roll_31_legal_moves() {
    let b = Board::standard();
    let moves = generate_legal_moves(&b, Player::White, DiceRoll::new(3, 1).unwrap());
    // Must produce distinct resulting boards; 8-5 & 6-5 must be included
    assert!(!moves.is_empty());
    let makes_5_pt = moves.iter().any(|m| {
        m.resulting_board.relative_at(Player::White, 5) == 2
    });
    assert!(makes_5_pt, "3-1 must allow making the 5-point (8/5 6/5)");
}

#[test]
fn test_bar_entry_and_hitting() {
    let mut b = Board::empty();
    b.bar[0] = 1; // White on bar
    b.points[19] = -1; // Black blot on White's 20-pt (relative 20) -> entered with die 5 (25 - 5 = 20)
    b.points[18] = -2; // Black made White's 19-pt -> blocked for die 6
    b.points[5] = 14;
    b.points[0] = -12;

    let moves = generate_legal_moves(&b, Player::White, DiceRoll::new(5, 6).unwrap());
    assert_eq!(moves.len(), 1);
    assert_eq!(moves[0].steps[0].from, 25);
    assert_eq!(moves[0].steps[0].to, 20);
    assert!(moves[0].steps[0].hit);
    assert_eq!(moves[0].resulting_board.bar[1], 1);
}

#[test]
fn test_higher_die_only_rule() {
    let mut b = Board::empty();
    // White has 1 checker on point 10; points 7 and 4 are open, point 6 is blocked?
    // Wait: if point 5 (10-5) is open and point 7 (10-3) is open, and after moving 10->7, 7->2 is blocked,
    // and after 10->5, 5->2 is blocked: only 1 die can be played, must play the higher die (5)!
    b.points[9] = 1; // White 10-pt
    b.points[1] = -2; // White 2-pt blocked (Black 23-pt)
    b.points[4] = 0; // White 5-pt open (10 - 5)
    b.points[6] = 0; // White 7-pt open (10 - 3)
    b.off[0] = 14;
    b.off[1] = 13;

    let moves = generate_legal_moves(&b, Player::White, DiceRoll::new(5, 3).unwrap());
    assert_eq!(moves.len(), 1);
    assert_eq!(moves[0].steps[0].from, 10);
    assert_eq!(moves[0].steps[0].to, 5);
}

#[test]
fn test_bearoff_exact_and_overshoot() {
    let mut b = Board::empty();
    b.points[3] = 2; // White 4-pt
    b.off[0] = 13;
    b.points[0] = -15; // Black on White's 1-pt (White's home board) -> Backgammon

    let moves = generate_legal_moves(&b, Player::White, DiceRoll::new(6, 5).unwrap());
    assert_eq!(moves.len(), 1);
    assert_eq!(moves[0].resulting_board.off[0], 15);
    assert_eq!(
        moves[0].resulting_board.outcome(),
        Some((Player::White, GameOutcomeType::Backgammon))
    );
}

#[test]
fn test_match_crawford_and_double_rules() {
    let mut m = MatchState::new(GameMode::MatchPlay, 3, false, false);
    m.phase = TurnPhase::NeedRollOrDouble;
    assert!(m.can_double());
    m.offer_double().unwrap();
    assert_eq!(m.phase, TurnPhase::CubeOffered);
    // Black passes -> White wins 1 point
    m.respond_double(false, false).unwrap();
    assert_eq!(m.score, [1, 0]);
    assert_eq!(m.phase, TurnPhase::GameOver);

    // Next game: White is 2-away, Black is 3-away -> not Crawford yet
    m.start_next_game().unwrap();
    m.phase = TurnPhase::NeedRollOrDouble;
    assert!(!m.is_crawford);

    // White doubles and Black takes (cube=2), White wins -> White reaches 3, MatchOver
    m.offer_double().unwrap();
    m.respond_double(true, false).unwrap();
    assert_eq!(m.cube.value, 2);
}

#[test]
fn test_xgid_round_trip() {
    let m = MatchState::new(GameMode::MatchPlay, 7, false, false);
    let xgid = encode_xgid(&m);
    let decoded = decode_xgid(&xgid).unwrap();
    assert_eq!(decoded.board, m.board);
    assert_eq!(decoded.target_score, 7);
    assert_eq!(decoded.turn, m.turn);
    assert_eq!(encode_xgid(&decoded), xgid);
}

#[test]
fn test_probability_contract_and_cubeless_equity() {
    let p = ProbabilityVector {
        p0_win: 0.60,
        p1_win_gammon: 0.20,
        p2_win_bg: 0.02,
        p3_lose_gammon: 0.10,
        p4_lose_bg: 0.01,
    };
    assert!(p.validate().is_ok());
    let eq = p.cubeless_money_equity();
    // (1.20 - 1.0) + (0.20 - 0.10) + (0.02 - 0.01) = 0.20 + 0.10 + 0.01 = 0.31
    assert!((eq - 0.31).abs() < 1e-9);
}

#[test]
fn test_sqlite_save_load_list() {
    let db = Database::open_in_memory().unwrap();
    let mut m = MatchState::new(GameMode::MoneyGame, 0, true, true);
    m.phase = TurnPhase::NeedRollOrDouble;
    m.roll_dice(Some(DiceRoll::new(6, 1).unwrap())).unwrap();
    db.save_match(&m).unwrap();

    let list = db.list_matches().unwrap();
    assert_eq!(list.len(), 1);
    assert_eq!(list[0].id, m.id);

    let loaded = db.load_match(&m.id).unwrap();
    assert_eq!(loaded.id, m.id);
    assert_eq!(loaded.dice, Some(DiceRoll::new(6, 1).unwrap()));
}

#[test]
fn test_full_prime_fan_and_multiple_bar_checkers() {
    let mut b = Board::empty();
    b.bar[0] = 2; // 2 White checkers on bar
    // Block all 6 home points of Black (points 19..=24 in White's relative = indices 18..=23)
    for idx in 18..=23 {
        b.points[idx] = -2;
    }
    b.points[0] = -3;
    b.points[5] = 13;

    let moves = generate_legal_moves(&b, Player::White, DiceRoll::new(6, 4).unwrap());
    assert_eq!(moves.len(), 1);
    assert!(moves[0].steps.is_empty(), "Full prime must produce empty forced pass");
}

#[test]
fn test_beaver_and_crawford_post_crawford() {
    let mut money = MatchState::new(GameMode::MoneyGame, 0, true, true);
    money.phase = TurnPhase::NeedRollOrDouble;
    money.offer_double().unwrap();
    money.respond_double(true, true).unwrap(); // Beaver!
    assert_eq!(money.cube.value, 4);
    assert_eq!(money.cube.owner, Some(Player::Black));

    // Match 3-pt: White reaches 2-0 -> next game is Crawford
    let mut m = MatchState::new(GameMode::MatchPlay, 3, false, false);
    m.phase = TurnPhase::NeedRollOrDouble;
    m.offer_double().unwrap();
    m.respond_double(true, false).unwrap(); // cube = 2
    // Black passes a subsequent redouble? Wait: White has cube=2, if White wins game -> 2-0
    m.dice = Some(DiceRoll::new(1, 1).unwrap());
    m.phase = TurnPhase::NeedMove;
    // Simulate game win by setting board off=15 via direct award check in next game:
    m.score = [2, 0];
    m.phase = TurnPhase::GameOver;
    m.start_next_game().unwrap();
    assert!(m.is_crawford, "At 2-0 in a 3-pt match, next game must be Crawford");
    assert!(!m.can_double(), "Doubling must be illegal during Crawford game");

    // Suppose Black wins 1 point in Crawford game (2-1) -> next game is Post-Crawford (not Crawford)
    m.score = [2, 1];
    m.phase = TurnPhase::GameOver;
    m.start_next_game().unwrap();
    m.phase = TurnPhase::NeedRollOrDouble;
    assert!(!m.is_crawford, "Post-Crawford must allow doubling again");
    // White is 1-away so White doesn't need to double; Black is 2-away so Black can double!
    m.turn = Player::Black;
    assert!(m.can_double());
}

#[test]
fn test_manual_dice_override_recalculates_legal_moves_and_rules() {
    let mut m = MatchState::new(GameMode::FreePlay, 0, false, false);
    m.phase = TurnPhase::NeedRollOrDouble;
    m.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
    assert_eq!(m.phase, TurnPhase::NeedMove);
    let moves_31 = generate_legal_moves(&m.board, m.turn, m.dice.unwrap());

    // Manually change dice from 3-1 to 6-6 while in NeedMove
    m.set_manual_dice(6, 6).unwrap();
    assert_eq!(m.phase, TurnPhase::NeedMove);
    assert_eq!(m.dice, Some(DiceRoll::new(6, 6).unwrap()));
    let moves_66 = generate_legal_moves(&m.board, m.turn, m.dice.unwrap());
    assert_ne!(moves_31.len(), moves_66.len());
    assert!(moves_66.iter().all(|seq| seq.steps.len() == 4));

    // Reject invalid die values
    assert!(m.set_manual_dice(0, 6).is_err());
    assert!(m.set_manual_dice(6, 7).is_err());

    // Manual dice resulting in no legal moves (full prime) triggers forced pass & turn switch
    let mut blocked = Board::empty();
    blocked.bar[0] = 1;
    for idx in 18..=23 {
        blocked.points[idx] = -2;
    }
    blocked.points[0] = -3;
    blocked.points[5] = 14;
    m.board = blocked;
    m.turn = Player::White;
    m.phase = TurnPhase::NeedMove;
    m.set_manual_dice(4, 2).unwrap();
    assert_eq!(m.turn, Player::Black);
    assert_eq!(m.phase, TurnPhase::NeedRollOrDouble);
    assert_eq!(m.dice, None);

    // Reject manual dice in GameOver or CubeOffered
    m.phase = TurnPhase::GameOver;
    assert!(m.set_manual_dice(2, 3).is_err());
}

#[test]
fn test_ai_heuristic_move_selection_advances_turn() {
    use backgammon_studio_lib::analysis::pick_best_heuristic_move;

    let mut m = MatchState::new(GameMode::FreePlay, 0, false, false);
    m.phase = TurnPhase::NeedRollOrDouble;
    m.turn = Player::Black;
    let roll = m.roll_dice(Some(DiceRoll::new(5, 3).unwrap())).unwrap();
    assert_eq!(m.phase, TurnPhase::NeedMove);

    let best = pick_best_heuristic_move(&m.board, m.turn, roll)
        .expect("Heuristic AI must select a legal move");
    m.apply_move(best.steps).unwrap();
    assert_eq!(m.turn, Player::White);
    assert_eq!(m.phase, TurnPhase::NeedRollOrDouble);
}

#[test]
fn test_autosave_mid_match_partial_steps_bar_and_resume_prompt() {
    use backgammon_studio_lib::core::CheckerStep;
    use backgammon_studio_lib::storage::is_unfinished_resumable;

    let mut db = Database::open_in_memory().unwrap();

    // 1. Fresh untouched game is NOT flagged as unfinished resumable
    let fresh = MatchState::new(GameMode::FreePlay, 0, false, false);
    assert!(!is_unfinished_resumable(&fresh, &[]));

    // 2. Mid-match game with partial human steps, swapped dice, and BAR state
    let mut m = MatchState::new(GameMode::MatchPlay, 5, false, false);
    m.phase = TurnPhase::NeedRollOrDouble;
    m.score = [2, 1];
    m.game_number = 3;
    m.board.bar[0] = 1;
    m.board.points[23] -= 1;
    m.roll_dice(Some(DiceRoll::new(5, 3).unwrap())).unwrap();
    let partial = vec![CheckerStep {
        from: 25,
        to: 20,
        hit: false,
    }];
    assert!(is_unfinished_resumable(&m, &partial));

    db.save_autosave(&m, &partial, true, true).unwrap();
    let loaded = db.load_autosave().unwrap().expect("Autosave should load");
    assert_eq!(loaded.state.score, [2, 1]);
    assert_eq!(loaded.state.game_number, 3);
    assert_eq!(loaded.state.board.bar[0], 1);
    assert_eq!(loaded.state.dice, Some(DiceRoll::new(5, 3).unwrap()));
    assert_eq!(loaded.pending_steps, partial);
    assert!(loaded.dice_swapped);
    assert!(loaded.vs_computer);

    // 3. Starting a new game archives the unfinished autosave into `matches` without deleting it
    let archived_id = db
        .archive_autosave_to_matches()
        .unwrap()
        .expect("Should archive unfinished game");
    assert_eq!(archived_id, m.id);
    db.clear_autosave().unwrap();
    assert!(db.load_autosave().unwrap().is_none());
    let saved = db.list_matches().unwrap();
    assert_eq!(saved.len(), 1);
    assert_eq!(saved[0].id, m.id);

    // 4. MatchOver is NOT resumable
    let mut finished = MatchState::new(GameMode::MatchPlay, 3, false, false);
    finished.phase = TurnPhase::MatchOver;
    finished.score = [3, 1];
    assert!(!is_unfinished_resumable(&finished, &[]));
}

#[test]
fn test_autosave_ai_turn_no_duplicate_execution() {
    use backgammon_studio_lib::analysis::pick_best_heuristic_move;
    use backgammon_studio_lib::storage::is_unfinished_resumable;

    let mut db = Database::open_in_memory().unwrap();

    // Case A: Closed mid-animation during AI turn (backend still NeedMove for Black, pending_steps empty)
    let mut ai_mid = MatchState::new(GameMode::FreePlay, 0, false, false);
    ai_mid.phase = TurnPhase::NeedRollOrDouble;
    ai_mid.turn = Player::Black;
    let roll = ai_mid.roll_dice(Some(DiceRoll::new(6, 2).unwrap())).unwrap();
    db.save_autosave(&ai_mid, &[], false, true).unwrap();

    let rec_a = db.load_autosave().unwrap().unwrap();
    assert!(is_unfinished_resumable(&rec_a.state, &rec_a.pending_steps));
    assert_eq!(rec_a.state.turn, Player::Black);
    assert_eq!(rec_a.state.phase, TurnPhase::NeedMove);
    assert!(rec_a.pending_steps.is_empty());

    // Case B: AI already committed apply_move before close -> turn is White, NeedRollOrDouble, dice None
    let best = pick_best_heuristic_move(&ai_mid.board, Player::Black, roll).unwrap();
    ai_mid.apply_move(best.steps).unwrap();
    db.save_autosave(&ai_mid, &[], false, true).unwrap();

    let rec_b = db.load_autosave().unwrap().unwrap();
    assert_eq!(rec_b.state.turn, Player::White);
    assert_eq!(rec_b.state.phase, TurnPhase::NeedRollOrDouble);
    assert_eq!(rec_b.state.dice, None);
}

#[test]
fn test_new_match_archives_previous_unfinished_game_in_matches() {
    use backgammon_studio_lib::commands::game_commands::archive_before_new_match;

    let mut db = Database::open_in_memory().unwrap();
    let mut prev = MatchState::new(GameMode::MatchPlay, 5, false, false);
    prev.phase = TurnPhase::NeedRollOrDouble;
    prev.score = [1, 2];
    prev.roll_dice(Some(DiceRoll::new(6, 4).unwrap())).unwrap();
    db.save_autosave(&prev, &[], false, true).unwrap();

    // Simulate starting a new match via archive_before_new_match
    archive_before_new_match(&db, &prev, &[]).unwrap();
    let next = MatchState::new(GameMode::FreePlay, 0, false, false);
    db.save_autosave(&next, &[], false, true).unwrap();

    let saved = db.list_matches().unwrap();
    assert_eq!(saved.len(), 1);
    assert_eq!(saved[0].id, prev.id);
    assert_eq!(saved[0].score_white, 1);
    assert_eq!(saved[0].score_black, 2);
}

#[test]
fn test_opening_roll_off_rules_ties_modes_and_autosave_resume() {
    use backgammon_studio_lib::storage::is_unfinished_resumable;

    // 1) White rolls 6, Black rolls 2 -> White starts with 6-2 in NeedMove without another roll
    let mut m1 = MatchState::new(GameMode::FreePlay, 0, false, false);
    assert_eq!(m1.phase, TurnPhase::OpeningRoll);
    assert!(!m1.can_double(), "Doubling must be blocked during OpeningRoll");
    assert!(m1.offer_double().is_err(), "offer_double must fail during OpeningRoll");
    assert!(m1.roll_dice(None).is_err(), "normal roll_dice must fail during OpeningRoll");
    assert!(m1.set_manual_dice(3, 1).is_err(), "manual dice must fail during OpeningRoll");
    assert!(m1.apply_move(vec![]).is_err(), "checker movement must fail during OpeningRoll");

    let (w1, b1, resolved1) = m1.roll_opening_dice(Some((6, 2))).unwrap();
    assert_eq!((w1, b1, resolved1), (6, 2, true));
    assert_eq!(m1.turn, Player::White);
    assert_eq!(m1.phase, TurnPhase::NeedMove);
    assert_eq!(m1.dice, Some(DiceRoll::new(6, 2).unwrap()));

    // First move uses those exact opening dice directly
    let legal = generate_legal_moves(&m1.board, m1.turn, m1.dice.unwrap());
    assert!(!legal.is_empty());
    m1.apply_move(legal[0].steps.clone()).unwrap();
    assert_eq!(m1.turn, Player::Black);
    assert_eq!(m1.phase, TurnPhase::NeedRollOrDouble);

    // 2) White rolls 2, Black rolls 6 -> Black starts with the higher die first (6-2)
    let mut m2 = MatchState::new(GameMode::FreePlay, 0, false, false);
    let (w2, b2, resolved2) = m2.roll_opening_dice(Some((2, 6))).unwrap();
    assert_eq!((w2, b2, resolved2), (2, 6, true));
    assert_eq!(m2.turn, Player::Black);
    assert_eq!(m2.phase, TurnPhase::NeedMove);
    assert_eq!(m2.dice, Some(DiceRoll::new(6, 2).unwrap()));

    // 3) Equal dice & repeated ties -> stays in OpeningRoll, stores tied dice, neither player starts prematurely
    let mut m3 = MatchState::new(GameMode::MatchPlay, 5, false, false);
    let (w3a, b3a, res3a) = m3.roll_opening_dice(Some((4, 4))).unwrap();
    assert_eq!((w3a, b3a, res3a), (4, 4, false));
    assert_eq!(m3.phase, TurnPhase::OpeningRoll);
    assert_eq!(m3.dice, Some(DiceRoll::new(4, 4).unwrap()));
    assert!(m3.roll_dice(None).is_err());
    assert!(!m3.can_double());

    // Repeated tie (2, 2) still stays OpeningRoll
    let (w3b, b3b, res3b) = m3.roll_opening_dice(Some((2, 2))).unwrap();
    assert_eq!((w3b, b3b, res3b), (2, 2, false));
    assert_eq!(m3.phase, TurnPhase::OpeningRoll);
    assert_eq!(m3.dice, Some(DiceRoll::new(2, 2).unwrap()));

    // Auto-Save & Resume during unresolved tied OpeningRoll preserves exact state
    let mut db = Database::open_in_memory().unwrap();
    assert!(is_unfinished_resumable(&m3, &[]));
    db.save_autosave(&m3, &[], false, true).unwrap();
    let resumed = db.load_autosave().unwrap().unwrap();
    assert_eq!(resumed.state.phase, TurnPhase::OpeningRoll);
    assert_eq!(resumed.state.dice, Some(DiceRoll::new(2, 2).unwrap()));

    // Finally resolved on third roll
    let mut m3_resumed = resumed.state;
    let (_, _, res3c) = m3_resumed.roll_opening_dice(Some((3, 5))).unwrap();
    assert!(res3c);
    assert_eq!(m3_resumed.turn, Player::Black);
    assert_eq!(m3_resumed.phase, TurnPhase::NeedMove);

    // 4) All game modes + start_next_game() enter OpeningRoll
    for mode in [GameMode::FreePlay, GameMode::MatchPlay, GameMode::MoneyGame] {
        let target = if mode == GameMode::MatchPlay { 3 } else { 0 };
        let mut mg = MatchState::new(mode, target, false, false);
        assert_eq!(mg.phase, TurnPhase::OpeningRoll);
        mg.phase = TurnPhase::GameOver;
        mg.start_next_game().unwrap();
        assert_eq!(mg.phase, TurnPhase::OpeningRoll);
        assert_eq!(mg.dice, None);
    }
}

#[test]
fn test_deduplicated_alternative_step_paths_remain_legal() {
    use backgammon_studio_lib::core::CheckerStep;

    // White has checkers on 13 and 12; points 10 and 9 are open; dice 3-1.
    // Both [13->10, 10->9] and [12->9, 13->12] and [13->12, 12->9] produce the exact same
    // resulting board. Even though generate_legal_moves deduplicates by resulting_board,
    // apply_move must accept ALL valid step paths and still reject illegal ones.
    let mut base = Board::empty();
    base.points[12] = 4; // White 13-pt
    base.points[11] = 1; // White 12-pt
    base.points[5] = 10; // White 6-pt
    base.points[0] = -15; // Black 1-pt

    let mut m_a = MatchState::new(GameMode::FreePlay, 0, false, false);
    m_a.phase = TurnPhase::NeedRollOrDouble;
    m_a.board = base.clone();
    m_a.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
    assert!(m_a
        .apply_move(vec![
            CheckerStep { from: 12, to: 9, hit: false },
            CheckerStep { from: 13, to: 12, hit: false },
        ])
        .is_ok());

    let mut m_b = MatchState::new(GameMode::FreePlay, 0, false, false);
    m_b.phase = TurnPhase::NeedRollOrDouble;
    m_b.board = base.clone();
    m_b.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
    assert!(m_b
        .apply_move(vec![
            CheckerStep { from: 13, to: 12, hit: false },
            CheckerStep { from: 12, to: 9, hit: false },
        ])
        .is_ok());
    assert_eq!(m_a.board, m_b.board);

    // Illegal step must still be rejected
    let mut m_bad = MatchState::new(GameMode::FreePlay, 0, false, false);
    m_bad.phase = TurnPhase::NeedRollOrDouble;
    m_bad.board = base;
    m_bad.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
    assert!(m_bad
        .apply_move(vec![CheckerStep { from: 12, to: 10, hit: false }])
        .is_err());
}

#[test]
fn test_explain_move_for_state_accepts_deduplicated_alternative_steps() {
    use backgammon_studio_lib::commands::game_commands::explain_move_for_state;
    use backgammon_studio_lib::core::CheckerStep;

    let mut base = Board::empty();
    base.points[12] = 4; // White 13-pt
    base.points[11] = 1; // White 12-pt
    base.points[5] = 10; // White 6-pt
    base.points[0] = -15;

    let mut m = MatchState::new(GameMode::FreePlay, 0, false, false);
    m.phase = TurnPhase::NeedRollOrDouble;
    m.board = base;
    m.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();

    // Even when played_steps uses deduplicated [12->9, 13->12] and best_steps uses [13->10, 6->5],
    // explain_move_for_state must resolve both resulting boards cleanly.
    let msg = explain_move_for_state(
        &m,
        &[
            CheckerStep { from: 12, to: 9, hit: false },
            CheckerStep { from: 13, to: 12, hit: false },
        ],
        &[
            CheckerStep { from: 13, to: 10, hit: false },
            CheckerStep { from: 6, to: 5, hit: false },
        ],
        0.12,
    )
    .expect("explain_move_for_state must accept deduplicated alternative step path");
    assert!(!msg.trim().is_empty());
}

#[test]
fn test_backgammon_engine_trait_and_heuristic_engine_fallback() {
    use backgammon_studio_lib::engine::{BackgammonEngine, EngineKind, HeuristicEngine};

    let engine = HeuristicEngine::new();
    assert_eq!(engine.id(), "heuristic-internal");
    assert!(engine.info().capabilities.is_ready);

    let mut m = MatchState::new(GameMode::FreePlay, 0, false, false);
    m.roll_opening_dice(Some((5, 2))).unwrap();
    let best = engine.pick_best_move(&m).expect("HeuristicEngine must pick a legal move");
    assert!(!best.is_empty());
    let hint = engine.analyze_hint(&m, 0, 1).unwrap();
    assert_eq!(hint.moves.len(), 1);
    assert!(hint.moves[0].probabilities.validate().is_ok());

    assert_eq!(EngineKind::from_setting_str("gnubg"), EngineKind::Gnubg);
    assert_eq!(EngineKind::from_setting_str("heuristic"), EngineKind::Heuristic);
    assert_eq!(EngineKind::from_setting_str("auto"), EngineKind::Auto);
    assert_eq!(EngineKind::from_setting_str("unknown"), EngineKind::Auto);
}

#[test]
fn test_ogid_round_trip_and_standard_starting_position() {
    // 1) Standard board starting OGID matches canonical checker layout
    let mut m = MatchState::new(GameMode::MoneyGame, 0, false, false);
    m.phase = TurnPhase::OpeningRoll;
    let ogid = encode_ogid(&m);
    assert!(
        ogid.starts_with("11ccccchhhjjjjj:66666888dddddoo:N0N::W:IW:"),
        "Unexpected standard OGID: {}",
        ogid
    );
    let decoded_std = decode_ogid(&ogid).unwrap();
    assert_eq!(decoded_std.board, m.board);

    // 2) Bar, bearoff, cube, dice, Crawford round-trip
    let mut m2 = MatchState::new(GameMode::MatchPlay, 7, false, false);
    m2.board.bar[0] = 1;
    m2.board.points[23] -= 1;
    m2.board.off[1] = 2;
    m2.board.points[18] += 2;
    m2.turn = Player::Black;
    m2.dice = Some(DiceRoll::new(6, 3).unwrap());
    m2.cube.value = 4;
    m2.cube.owner = Some(Player::White);
    // Crawford starts only when a player is exactly one-away; 5/7 is
    // two-away and must be rejected by the shared MatchState validator.
    m2.score = [6, 2];
    m2.is_crawford = true;
    m2.phase = TurnPhase::NeedMove;

    let ogid2 = encode_ogid(&m2);
    let d2 = decode_ogid(&ogid2).unwrap();
    assert_eq!(d2.board, m2.board);
    assert_eq!(d2.turn, Player::Black);
    assert_eq!(d2.dice, Some(DiceRoll::new(6, 3).unwrap()));
    assert_eq!(d2.cube.value, 4);
    assert_eq!(d2.cube.owner, Some(Player::White));
    assert_eq!(d2.score, [6, 2]);
    assert_eq!(d2.target_score, 7);
    assert!(d2.is_crawford);

    // 3) Invalid OGID rejected
    assert!(decode_ogid("invalid:ogid").is_err());
    // White's checker field cannot contain Black's bar pip (25).
    assert!(decode_ogid("11pcccc:66666888dddddoo:N0N::W:C:0:0:0:1").is_err());
}

#[test]
fn test_ogxm_match_round_trip_preserves_history_and_metadata() {
    let mut m = MatchState::new(GameMode::MatchPlay, 5, false, false);
    m.roll_opening_dice(Some((5, 2))).unwrap();
    let legal = generate_legal_moves(&m.board, m.turn, m.dice.unwrap());
    m.apply_move(legal[0].steps.clone()).unwrap();
    m.score = [1, 0];

    let ogxm_json = encode_ogxm(&m).unwrap();
    assert!(ogxm_json.contains("OGXM/1.0"));
    let restored = decode_ogxm(&ogxm_json).unwrap();
    assert_eq!(restored.id, m.id);
    assert_eq!(restored.mode, GameMode::MatchPlay);
    assert_eq!(restored.target_score, 5);
    assert_eq!(restored.score, [1, 0]);
    assert_eq!(restored.board, m.board);
    assert_eq!(restored.move_history.len(), 1);
    assert_eq!(restored.move_history[0].steps, legal[0].steps);

    assert!(decode_ogxm("{bad json").is_err());
    assert!(decode_ogxm(r#"{"format":"OTHER"}"#).is_err());
}

#[test]
fn test_new_match_during_unfinished_game_resets_state_preserves_history_and_blocks_old_resume() {
    use backgammon_studio_lib::commands::game_commands::prepare_new_match_and_persist;
    use backgammon_studio_lib::core::CheckerStep;
    use backgammon_studio_lib::storage::is_unfinished_resumable;

    let mut db = Database::open_in_memory().unwrap();
    let mut prev = MatchState::new(GameMode::MatchPlay, 5, false, false);
    prev.roll_opening_dice(Some((6, 2))).unwrap();
    let legal = generate_legal_moves(&prev.board, prev.turn, prev.dice.unwrap());
    prev.apply_move(legal[0].steps.clone()).unwrap();
    prev.roll_dice(Some(DiceRoll::new(5, 3).unwrap())).unwrap();
    let pending = vec![CheckerStep { from: 13, to: 8, hit: false }];
    db.save_autosave(&prev, &pending, true, true).unwrap();

    // Start a new MoneyGame before the previous match finishes
    let next = prepare_new_match_and_persist(
        &mut db,
        &prev,
        &pending,
        true,
        GameMode::MoneyGame,
        0,
        true,
        true,
        None,
    )
    .unwrap();

    // 1. New match has clean opening-roll state and no leftover dice or moves
    assert_ne!(next.id, prev.id);
    assert_eq!(next.mode, GameMode::MoneyGame);
    assert_eq!(next.phase, TurnPhase::OpeningRoll);
    assert_eq!(next.dice, None);
    assert_eq!(next.turn_index, 0);
    assert!(next.move_history.is_empty());
    assert_eq!(next.board, Board::standard());

    // 2. Previous unfinished match is preserved in saved matches
    let saved = db.list_matches().unwrap();
    assert_eq!(saved.len(), 1);
    assert_eq!(saved[0].id, prev.id);
    let loaded_prev = db.load_match(&prev.id).unwrap();
    assert_eq!(loaded_prev.move_history, prev.move_history);
    assert_eq!(loaded_prev.dice, Some(DiceRoll::new(5, 3).unwrap()));

    // 3. Restarting app (check_resumable_game) sees the new OpeningRoll autosave and does NOT restore old match
    let rec = db.load_autosave().unwrap().unwrap();
    assert_eq!(rec.state.id, next.id);
    assert!(rec.pending_steps.is_empty());
    assert!(!rec.dice_swapped);
    assert!(!is_unfinished_resumable(&rec.state, &rec.pending_steps));
}

#[test]
fn test_new_match_archives_distinct_autosave_and_current_unfinished_match() {
    use backgammon_studio_lib::commands::game_commands::prepare_new_match_and_persist;
    use backgammon_studio_lib::storage::is_unfinished_resumable;

    let mut db = Database::open_in_memory().unwrap();

    let mut autosaved = MatchState::new(GameMode::MatchPlay, 5, false, false);
    autosaved.roll_opening_dice(Some((6, 2))).unwrap();
    let autosaved_legal = generate_legal_moves(&autosaved.board, autosaved.turn, autosaved.dice.unwrap());
    autosaved.apply_move(autosaved_legal[0].steps.clone()).unwrap();
    autosaved.roll_dice(Some(DiceRoll::new(5, 3).unwrap())).unwrap();
    db.save_autosave(&autosaved, &[], false, true).unwrap();

    let mut current = MatchState::new(GameMode::MoneyGame, 0, true, true);
    current.roll_opening_dice(Some((4, 1))).unwrap();
    let current_legal = generate_legal_moves(&current.board, current.turn, current.dice.unwrap());
    current.apply_move(current_legal[0].steps.clone()).unwrap();
    current.roll_dice(Some(DiceRoll::new(3, 2).unwrap())).unwrap();
    assert!(is_unfinished_resumable(&current, &[]));

    let next = prepare_new_match_and_persist(
        &mut db, &current, &[], true, GameMode::MoneyGame, 0, true, true, None,
    ).unwrap();

    let saved = db.list_matches().unwrap();
    let saved_ids: std::collections::HashSet<_> = saved.iter().map(|item| item.id.as_str()).collect();
    assert_eq!(saved.len(), 2);
    assert!(saved_ids.contains(autosaved.id.as_str()));
    assert!(saved_ids.contains(current.id.as_str()));
    assert_ne!(next.id, current.id);
}
