use std::collections::BTreeSet;

use backgammon_studio_lib::analysis::extract_board_features;
use backgammon_studio_lib::core::{
    decode_ogid, encode_ogid, generate_legal_moves, Board, DiceRoll, GameMode, MatchState, Player, TurnPhase,
};
use serde_json::{json, Value};

fn position_ogid(board: &Board, turn: Player, dice: Option<DiceRoll>, phase: TurnPhase, turn_index: u32) -> String {
    let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
    state.board = board.clone();
    state.turn = turn;
    state.dice = dice;
    state.phase = phase;
    state.turn_index = turn_index;
    encode_ogid(&state)
}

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

fn contact_position(player: Player, target_count: i8) -> Board {
    let mut board = Board::empty();
    board.off[player.index()] = 14;
    board.off[player.opponent().index()] = 15 - target_count as u8;
    board.set_relative_at(player, 13, 1);
    board.set_relative_at(player, 7, -target_count);
    assert!(board.is_valid());
    board
}

fn contact_multi_blot_position(player: Player) -> Board {
    let mut board = Board::empty();
    board.off[player.index()] = 13;
    board.off[player.opponent().index()] = 13;
    for point in [13, 10] {
        board.set_relative_at(player, point, 1);
    }
    for point in [7, 4] {
        board.set_relative_at(player, point, -1);
    }
    assert!(board.is_valid());
    board
}

fn prime_contact_position(player: Player) -> Board {
    let mut board = Board::empty();
    board.off[player.index()] = 1;
    board.off[player.opponent().index()] = 13;
    for point in 8..=13 {
        board.set_relative_at(player, point, 2);
    }
    for point in [6, 5] {
        board.set_relative_at(player, point, 1);
    }
    for point in [7, 4] {
        board.set_relative_at(player, point, -1);
    }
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
        ("contact-blot-white", contact_position(Player::White, 1), Player::White),
        ("contact-blot-black", contact_position(Player::Black, 1), Player::Black),
        ("contact-block-white", contact_position(Player::White, 2), Player::White),
        ("contact-block-black", contact_position(Player::Black, 2), Player::Black),
        ("contact-multi-blot-white", contact_multi_blot_position(Player::White), Player::White),
        ("contact-multi-blot-black", contact_multi_blot_position(Player::Black), Player::Black),
        ("prime-contact-white", prime_contact_position(Player::White), Player::White),
        ("prime-contact-black", prime_contact_position(Player::Black), Player::Black),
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
                let legal = generate_legal_moves(board, *player, dice);
                let boards: Vec<Value> = legal
                    .iter()
                    .map(|sequence| serde_json::to_value(&sequence.resulting_board).expect("serialize board"))
                    .collect();
                let input_ogid = position_ogid(
                    board,
                    *player,
                    Some(dice),
                    TurnPhase::NeedMove,
                    1,
                );
                let decoded_input = decode_ogid(&input_ogid).expect("fixture OGID must decode");
                assert_eq!(decoded_input.board, *board, "OGID board round-trip: {name}");
                assert_eq!(decoded_input.turn, *player, "OGID turn round-trip: {name}");
                assert_eq!(decoded_input.dice, Some(dice), "OGID dice round-trip: {name}");
                assert_eq!(decoded_input.phase, TurnPhase::NeedMove, "OGID phase round-trip: {name}");
                let expected_board_keys: BTreeSet<String> = legal
                    .iter()
                    .map(|sequence| {
                        let after_ogid = position_ogid(
                            &sequence.resulting_board,
                            player.opponent(),
                            None,
                            TurnPhase::NeedRollOrDouble,
                            2,
                        );
                        after_ogid.split(':').take(2).collect::<Vec<_>>().join(":")
                    })
                    .collect();
                results.push(json!({
                    "position": name,
                    "player": if *player == Player::White { "White" } else { "Black" },
                    "dice": [d1, d2],
                    "input_ogid": input_ogid,
                    "expected_board_keys": expected_board_keys,
                    "boards": boards,
                }));
            }
        }
    }

    println!("{}", json!({ "positions": positions.iter().map(|(name, board, player)| json!({
        "name": name,
        "player": if *player == Player::White { "White" } else { "Black" },
        "board": board,
        "risk": {
            "total_hit_shots": extract_board_features(board, *player).total_hit_shots,
        },
    })).collect::<Vec<_>>(), "results": results }));
}
