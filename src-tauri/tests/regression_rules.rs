use backgammon_studio_lib::core::{
    decode_xgid, encode_xgid, generate_legal_moves, Board, DiceRoll, GameMode, GameOutcomeType,
    MatchState, Player, TurnPhase,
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
    assert!(m.can_double());
    m.offer_double().unwrap();
    assert_eq!(m.phase, TurnPhase::CubeOffered);
    // Black passes -> White wins 1 point
    m.respond_double(false, false).unwrap();
    assert_eq!(m.score, [1, 0]);
    assert_eq!(m.phase, TurnPhase::GameOver);

    // Next game: White is 2-away, Black is 3-away -> not Crawford yet
    m.start_next_game().unwrap();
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
    money.offer_double().unwrap();
    money.respond_double(true, true).unwrap(); // Beaver!
    assert_eq!(money.cube.value, 4);
    assert_eq!(money.cube.owner, Some(Player::Black));

    // Match 3-pt: White reaches 2-0 -> next game is Crawford
    let mut m = MatchState::new(GameMode::MatchPlay, 3, false, false);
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
    assert!(!m.is_crawford, "Post-Crawford must allow doubling again");
    // White is 1-away so White doesn't need to double; Black is 2-away so Black can double!
    m.turn = Player::Black;
    assert!(m.can_double());
}

#[test]
fn test_manual_dice_override_recalculates_legal_moves_and_rules() {
    let mut m = MatchState::new(GameMode::FreePlay, 0, false, false);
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
fn test_opening_roll_off_determines_first_player_and_never_ties() {
    // 1) Custom: White rolls higher -> White starts with (5, 2) in NeedMove
    let mut m1 = MatchState::new(GameMode::FreePlay, 0, false, false);
    let (w1, b1) = m1.roll_opening_dice(Some((5, 2))).unwrap();
    assert_eq!((w1, b1), (5, 2));
    assert_eq!(m1.turn, Player::White);
    assert_eq!(m1.phase, TurnPhase::NeedMove);
    assert_eq!(m1.dice, Some(DiceRoll::new(5, 2).unwrap()));

    // 2) Custom: Black rolls higher -> Black starts with (2, 6) in NeedMove
    let mut m2 = MatchState::new(GameMode::FreePlay, 0, false, false);
    let (w2, b2) = m2.roll_opening_dice(Some((2, 6))).unwrap();
    assert_eq!((w2, b2), (2, 6));
    assert_eq!(m2.turn, Player::Black);
    assert_eq!(m2.phase, TurnPhase::NeedMove);
    assert_eq!(m2.dice, Some(DiceRoll::new(2, 6).unwrap()));

    // 3) Custom tie is rejected
    let mut m3 = MatchState::new(GameMode::FreePlay, 0, false, false);
    assert!(m3.roll_opening_dice(Some((4, 4))).is_err());

    // 4) Random opening roll-off across 30 games never produces a tie and assigns turn to higher die
    let mut saw_white = false;
    let mut saw_black = false;
    for _ in 0..30 {
        let mut m = MatchState::new(GameMode::FreePlay, 0, false, false);
        let (w, b) = m.roll_opening_dice(None).unwrap();
        assert_ne!(w, b, "Opening roll-off must re-roll ties");
        assert_eq!(m.phase, TurnPhase::NeedMove);
        if w > b {
            assert_eq!(m.turn, Player::White);
            saw_white = true;
        } else {
            assert_eq!(m.turn, Player::Black);
            saw_black = true;
        }
    }
    assert!(saw_white && saw_black, "Both players should be able to win opening roll");
}
