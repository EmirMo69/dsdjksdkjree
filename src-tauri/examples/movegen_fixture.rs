use backgammon_studio_lib::core::{
    encode_ogid, generate_legal_moves, Board, DiceRoll, GameMode, MatchState, Player, TurnPhase,
};
use serde_json::{json, Value};

fn standard() -> Board {
    Board::standard()
}

fn bar_position(player: Player) -> Board {
    let mut board = Board::empty();
    board.bar[player.index()] = 1;
    board.off[player.index()] = 14;
    board.off[player.opponent().index()] = 9;
    for point in [24, 23, 18] {
        board.set_relative_at(player, point, -2);
    }
    assert!(board.is_valid());
    board
}

fn bearoff_position(player: Player) -> Board {
    let mut board = Board::empty();
    board.off[player.index()] = 12;
    board.set_relative_at(player, 24, -15);
    for point in [1, 3, 6] {
        board.set_relative_at(player, point, 1);
    }
    assert!(board.is_valid());
    board
}

fn bearoff_overshoot_position(player: Player, blocked_by_higher_checker: bool) -> Board {
    let mut board = Board::empty();
    board.off[player.index()] = if blocked_by_higher_checker { 13 } else { 14 };
    board.off[player.opponent().index()] = 14;
    board.set_relative_at(player, 4, 1);
    if blocked_by_higher_checker {
        board.set_relative_at(player, 6, 1);
    }
    // Keep the opponent's fifteenth checker on the far point: a position with
    // all 15 opposing checkers already borne off is terminal, not a live
    // bear-off position for move-generation parity.
    board.set_relative_at(player.opponent(), 24, 1);
    assert!(board.is_valid());
    assert!(!board.is_game_over());
    board
}

fn contact_position(player: Player, target_count: i8) -> Board {
    let mut board = Board::empty();
    board.off[player.index()] = 14;
    board.off[player.opponent().index()] = 15 - target_count as u8;
    board.set_relative_at(player, 13, 1);
    board.set_relative_at(player, 7, -target_count);
    assert!(board.is_valid());
    board
}

fn bar_blot_position(player: Player) -> Board {
    let mut board = Board::empty();
    board.bar[player.index()] = 1;
    board.off[player.index()] = 14;
    board.off[player.opponent().index()] = 14;
    board.set_relative_at(player, 24, -1);
    assert!(board.is_valid());
    board
}

fn bar_blocked_position(player: Player) -> Board {
    let mut board = Board::empty();
    board.bar[player.index()] = 1;
    board.off[player.index()] = 14;
    board.off[player.opponent().index()] = 11;
    board.set_relative_at(player, 24, -2);
    board.set_relative_at(player, 23, -2);
    assert!(board.is_valid());
    board
}

fn main() {
    let positions = vec![
        ("standard-white", standard(), Player::White),
        ("standard-black", standard(), Player::Black),
        ("bar-white", bar_position(Player::White), Player::White),
        ("bar-black", bar_position(Player::Black), Player::Black),
        ("bearoff-white", bearoff_position(Player::White), Player::White),
        ("bearoff-black", bearoff_position(Player::Black), Player::Black),
        ("bearoff-overshoot-white", bearoff_overshoot_position(Player::White, false), Player::White),
        ("bearoff-overshoot-black", bearoff_overshoot_position(Player::Black, false), Player::Black),
        ("bearoff-overshoot-blocked-white", bearoff_overshoot_position(Player::White, true), Player::White),
        ("bearoff-overshoot-blocked-black", bearoff_overshoot_position(Player::Black, true), Player::Black),
        ("contact-blot-white", contact_position(Player::White, 1), Player::White),
        ("contact-blot-black", contact_position(Player::Black, 1), Player::Black),
        ("contact-block-white", contact_position(Player::White, 2), Player::White),
        ("contact-block-black", contact_position(Player::Black, 2), Player::Black),
        ("bar-blot-white", bar_blot_position(Player::White), Player::White),
        ("bar-blot-black", bar_blot_position(Player::Black), Player::Black),
        ("bar-blocked-white", bar_blocked_position(Player::White), Player::White),
        ("bar-blocked-black", bar_blocked_position(Player::Black), Player::Black),
    ];

    let mut results = Vec::new();
    for (name, board, player) in &positions {
        for d1 in 1..=6 {
            for d2 in 1..=6 {
                let dice = DiceRoll::new(d1, d2).expect("valid fixture dice");
                let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
                state.board = board.clone();
                state.turn = *player;
                state.phase = TurnPhase::NeedMove;
                state.dice = Some(dice);
                state.turn_index = 1;
                let input_ogid = encode_ogid(&state);
                let legal_sequences = generate_legal_moves(board, *player, dice);
                let boards: Vec<Value> = legal_sequences
                    .iter()
                    .map(|sequence| serde_json::to_value(&sequence.resulting_board).expect("serialize board"))
                    .collect();
                let mut expected_board_keys: Vec<String> = legal_sequences
                    .into_iter()
                    .map(|sequence| {
                        let mut successor = state.clone();
                        successor.board = sequence.resulting_board;
                        successor.turn = player.opponent();
                        successor.phase = TurnPhase::NeedRollOrDouble;
                        successor.dice = None;
                        encode_ogid(&successor)
                            .split(':')
                            .take(2)
                            .collect::<Vec<_>>()
                            .join(":")
                    })
                    .collect();
                expected_board_keys.sort();
                expected_board_keys.dedup();
                results.push(json!({
                    "position": name,
                    "player": if *player == Player::White { "White" } else { "Black" },
                    "dice": [d1, d2],
                    "input_ogid": input_ogid,
                    "boards": boards,
                    "expected_board_keys": expected_board_keys,
                }));
            }
        }
    }

    println!("{}", json!({ "positions": positions.iter().map(|(name, board, player)| json!({
        "name": name,
        "player": if *player == Player::White { "White" } else { "Black" },
        "board": board,
    })).collect::<Vec<_>>(), "results": results }));
}
