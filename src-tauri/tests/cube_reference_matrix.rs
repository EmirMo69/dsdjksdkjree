use backgammon_studio_lib::core::{
    Board, CheckerStep, DiceRoll, GameMode, GameOutcomeType, MatchState, Player, TurnPhase,
};

/// Reference expectations are literal rule outcomes, not values obtained by
/// calling the production cube-policy helpers.
#[test]
fn cube_availability_reference_matrix_without_beaver() {
    struct Case {
        name: &'static str,
        mode: GameMode,
        target: u32,
        score: [u32; 2],
        crawford: bool,
        cube_value: u32,
        owner: Option<Player>,
        turn: Player,
        expected: bool,
    }

    let cases = [
        Case { name: "money game centered cube", mode: GameMode::MoneyGame, target: 0, score: [0, 0], crawford: false, cube_value: 1, owner: None, turn: Player::White, expected: true },
        Case { name: "cube owned by player on roll", mode: GameMode::MoneyGame, target: 0, score: [0, 0], crawford: false, cube_value: 2, owner: Some(Player::White), turn: Player::White, expected: true },
        Case { name: "cube owned by opponent", mode: GameMode::MoneyGame, target: 0, score: [0, 0], crawford: false, cube_value: 2, owner: Some(Player::Black), turn: Player::White, expected: false },
        Case { name: "Crawford game", mode: GameMode::MatchPlay, target: 5, score: [4, 2], crawford: true, cube_value: 1, owner: None, turn: Player::Black, expected: false },
        Case { name: "post-Crawford game", mode: GameMode::MatchPlay, target: 5, score: [4, 2], crawford: false, cube_value: 1, owner: None, turn: Player::Black, expected: true },
        Case { name: "one-away player cannot double a centered one-cube", mode: GameMode::MatchPlay, target: 5, score: [4, 2], crawford: false, cube_value: 1, owner: None, turn: Player::White, expected: false },
        Case { name: "two-away player may double post-Crawford", mode: GameMode::MatchPlay, target: 5, score: [4, 2], crawford: false, cube_value: 1, owner: None, turn: Player::Black, expected: true },
        Case { name: "cube already reaches match-winning value", mode: GameMode::MatchPlay, target: 5, score: [3, 2], crawford: false, cube_value: 2, owner: None, turn: Player::White, expected: false },
        Case { name: "maximum cube value", mode: GameMode::MoneyGame, target: 0, score: [0, 0], crawford: false, cube_value: 64, owner: None, turn: Player::White, expected: false },
    ];

    for case in cases {
        let mut state = MatchState::new(case.mode, case.target, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.score = case.score;
        state.is_crawford = case.crawford;
        state.cube.value = case.cube_value;
        state.cube.owner = case.owner;
        state.turn = case.turn;
        assert_eq!(state.can_double(), case.expected, "{}", case.name);
    }
}

#[test]
fn cube_take_and_pass_reference_outcomes() {
    let mut take = MatchState::new(GameMode::MoneyGame, 0, false, false);
    take.phase = TurnPhase::NeedRollOrDouble;
    take.turn = Player::White;
    take.offer_double().unwrap();
    take.respond_double(true, false).unwrap();
    assert_eq!(take.cube.value, 2);
    assert_eq!(take.cube.owner, Some(Player::Black));
    assert_eq!(take.cube.offered_by, None);
    assert_eq!(take.turn, Player::White);
    assert_eq!(take.phase, TurnPhase::NeedRollOrDouble);
    assert_eq!(take.move_history.last().unwrap().action_type, "double_take");

    let mut pass = MatchState::new(GameMode::MoneyGame, 0, false, false);
    pass.phase = TurnPhase::NeedRollOrDouble;
    pass.turn = Player::White;
    pass.offer_double().unwrap();
    pass.respond_double(false, false).unwrap();
    assert_eq!(pass.score, [1, 0]);
    assert_eq!(pass.phase, TurnPhase::GameOver);
    assert_eq!(pass.last_game_winner, Some((Player::White, GameOutcomeType::Normal, 1)));
    assert_eq!(pass.move_history.last().unwrap().action_type, "double_pass");
}

fn award_white_gammon(jacoby: bool, cube_value: u32) -> MatchState {
    let mut state = MatchState::new(GameMode::MoneyGame, 0, jacoby, false);
    state.board = Board::empty();
    state.board.points[0] = 1; // White's final checker, one pip from bearing off.
    state.board.points[9] = -15; // Black has borne off none and is outside White's home board.
    state.board.off[0] = 14;
    state.turn = Player::White;
    state.phase = TurnPhase::NeedRollOrDouble;
    state.cube.value = cube_value;
    state.roll_dice(Some(DiceRoll::new(1, 1).unwrap())).unwrap();
    state.apply_move(vec![CheckerStep { from: 1, to: 0, hit: false }]).unwrap();
    state
}

#[test]
fn jacoby_reference_matrix_only_suppresses_undoubled_money_game_gammons() {
    let jacoby_centered = award_white_gammon(true, 1);
    assert_eq!(jacoby_centered.score, [1, 0]);

    let jacoby_turned = award_white_gammon(true, 2);
    assert_eq!(jacoby_turned.score, [4, 0]);

    let standard_centered = award_white_gammon(false, 1);
    assert_eq!(standard_centered.score, [2, 0]);
}
