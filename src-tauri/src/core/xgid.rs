use super::board::{Board, Player};
use super::dice::DiceRoll;
use super::match_state::{CubeState, GameMode, MatchState, TurnPhase};

fn count_to_char(val: i8) -> char {
    if val == 0 {
        return '-';
    }
    let abs = val.unsigned_abs();
    let offset = (abs - 1).min(14);
    if val > 0 {
        (b'A' + offset) as char
    } else {
        (b'a' + offset) as char
    }
}

fn char_to_count(c: char) -> Result<i8, String> {
    match c {
        '-' => Ok(0),
        'A'..='O' => Ok((c as u8 - b'A' + 1) as i8),
        'a'..='o' => Ok(-((c as u8 - b'a' + 1) as i8)),
        _ => Err(format!("Invalid XGID board char: {}", c)),
    }
}

/// Encodes a `MatchState` into standard XGID string format:
/// `XGID=<26-chars>:<cube_pow>:<cube_owner>:<turn>:<dice>:<score_w>:<score_b>:<crawford_jacoby>:<match_len>:<max_cube>`
///
/// Note: Standard XGID has no dedicated field for an unresolved `TurnPhase::OpeningRoll`.
/// During `OpeningRoll`, `dice` is encoded as `"00"` (or the tied opening dice if tied).
/// Decoding infers terminal GameOver/MatchOver phases from the board and match score.
pub fn encode_xgid(state: &MatchState) -> String {
    let mut chars = String::with_capacity(26);
    chars.push(count_to_char(-(state.board.bar[1] as i8))); // Black bar
    for pt in 0..24 {
        chars.push(count_to_char(state.board.points[pt]));
    }
    chars.push(count_to_char(state.board.bar[0] as i8)); // White bar

    let cube_pow = (state.cube.value as f64).log2().round() as u32;
    let cube_owner = match state.cube.owner {
        None => 0,
        Some(Player::White) => 1,
        Some(Player::Black) => -1,
    };
    let turn = match state.turn {
        Player::White => 1,
        Player::Black => -1,
    };
    let dice_str = match state.dice {
        Some(d) => format!("{}{}", d.d1, d.d2),
        None => "00".to_string(),
    };
    let cj_flag = if state.mode == GameMode::MatchPlay {
        if state.is_crawford { 1 } else { 0 }
    } else {
        let mut bits = 0;
        if state.jacoby { bits |= 1; }
        if state.beaver { bits |= 2; }
        bits
    };

    format!(
        "XGID={}:{}:{}:{}:{}:{}:{}:{}:{}:8",
        chars,
        cube_pow,
        cube_owner,
        turn,
        dice_str,
        state.score[0],
        state.score[1],
        cj_flag,
        state.target_score
    )
}

/// Decodes a standard XGID string into a `MatchState`.
pub fn decode_xgid(xgid: &str) -> Result<MatchState, String> {
    let raw = xgid.strip_prefix("XGID=").unwrap_or(xgid);
    let parts: Vec<&str> = raw.split(':').collect();
    if parts.len() < 9 {
        return Err("XGID must have at least 9 colon-separated fields.".into());
    }

    let board_chars: Vec<char> = parts[0].chars().collect();
    if board_chars.len() != 26 {
        return Err("XGID board field must be exactly 26 characters.".into());
    }

    let mut board = Board::empty();
    let b_bar = char_to_count(board_chars[0])?;
    if b_bar > 0 {
        return Err("Black bar count cannot be positive in XGID.".into());
    }
    board.bar[1] = b_bar.unsigned_abs();

    let mut w_on_board: u32 = board.bar[0] as u32;
    let mut b_on_board: u32 = board.bar[1] as u32;

    for i in 0..24 {
        let val = char_to_count(board_chars[i + 1])?;
        board.points[i] = val;
        if val > 0 {
            w_on_board += val as u32;
        } else if val < 0 {
            b_on_board += val.unsigned_abs() as u32;
        }
    }

    let w_bar = char_to_count(board_chars[25])?;
    if w_bar < 0 {
        return Err("White bar count cannot be negative in XGID.".into());
    }
    board.bar[0] = w_bar as u8;
    w_on_board += w_bar as u32;

    if w_on_board > 15 || b_on_board > 15 {
        return Err("More than 15 checkers for a player in XGID.".into());
    }
    board.off[0] = (15 - w_on_board) as u8;
    board.off[1] = (15 - b_on_board) as u8;

    let cube_pow: u32 = parts[1].parse().map_err(|_| "Invalid cube power")?;
    if cube_pow > 6 {
        return Err("XGID cube power must be between 0 and 6.".into());
    }
    let cube_val = 1u32 << cube_pow;
    let cube_owner = match parts[2].parse::<i8>().map_err(|_| "Invalid cube owner")? {
        0 => None,
        1 => Some(Player::White),
        -1 => Some(Player::Black),
        _ => return Err("XGID cube owner must be -1, 0, or 1.".into()),
    };

    let turn = match parts[3].parse::<i8>().map_err(|_| "Invalid turn")? {
        -1 => Player::Black,
        1 => Player::White,
        _ => return Err("XGID turn must be -1 or 1.".into()),
    };

    let dice = match parts[4] {
        "00" | "D" => None,
        value if value.len() == 2 && value.is_ascii() => {
            let bytes = value.as_bytes();
            if !bytes[0].is_ascii_digit() || !bytes[1].is_ascii_digit() {
                return Err("XGID dice must be 00, D, or two digits from 1 to 6.".into());
            }
            let d1 = bytes[0] - b'0';
            let d2 = bytes[1] - b'0';
            Some(DiceRoll::new(d1, d2)?)
        }
        _ => return Err("XGID dice must be 00, D, or two digits from 1 to 6.".into()),
    };

    let score_w: u32 = parts[5].parse().map_err(|_| "Invalid White score")?;
    let score_b: u32 = parts[6].parse().map_err(|_| "Invalid Black score")?;
    let cj_flag: u32 = parts[7].parse().map_err(|_| "Invalid Crawford/Jacoby flag")?;
    let target_score: u32 = parts[8].parse().map_err(|_| "Invalid match length")?;

    let mode = if target_score > 0 {
        GameMode::MatchPlay
    } else {
        GameMode::MoneyGame
    };
    let valid_cj_flag = match mode {
        GameMode::MatchPlay => cj_flag <= 1,
        GameMode::MoneyGame => cj_flag <= 3,
        GameMode::FreePlay => false,
    };
    if !valid_cj_flag {
        return Err("Invalid XGID Crawford/Jacoby/Beaver flag for the selected game mode.".into());
    }

    let mut state = MatchState::new(
        mode,
        target_score,
        mode == GameMode::MoneyGame && (cj_flag & 1) != 0,
        mode == GameMode::MoneyGame && (cj_flag & 2) != 0,
    );
    state.board = board;
    state.cube = CubeState {
        value: cube_val,
        owner: cube_owner,
        offered_by: None,
    };
    state.turn = turn;
    state.dice = dice;
    state.score = [score_w, score_b];
    state.is_crawford = mode == GameMode::MatchPlay && cj_flag == 1;
    state.phase = if mode == GameMode::MatchPlay
        && (score_w >= target_score || score_b >= target_score)
    {
        TurnPhase::MatchOver
    } else if state.board.is_game_over() {
        if dice.is_some() {
            return Err("A terminal XGID checker board cannot contain active dice.".into());
        }
        TurnPhase::GameOver
    } else if dice.is_some() {
        TurnPhase::NeedMove
    } else {
        TurnPhase::NeedRollOrDouble
    };

    state.validate_for_play()?;
    Ok(state)
}


#[cfg(test)]
mod strict_parser_tests {
    use super::*;

    fn valid_xgid() -> String {
        encode_xgid(&MatchState::new(GameMode::MoneyGame, 0, false, false))
    }

    fn replace_field(xgid: &str, index: usize, value: &str) -> String {
        let mut fields: Vec<String> = xgid
            .strip_prefix("XGID=")
            .unwrap()
            .split(':')
            .map(str::to_owned)
            .collect();
        fields[index] = value.to_owned();
        format!("XGID={}", fields.join(":"))
    }

    #[test]
    fn rejects_cube_powers_above_the_supported_limit() {
        let xgid = replace_field(&valid_xgid(), 1, "7");
        assert!(decode_xgid(&xgid).is_err());
    }

    #[test]
    fn rejects_unknown_cube_owners_and_turn_values() {
        let base = valid_xgid();
        assert!(decode_xgid(&replace_field(&base, 2, "2")).is_err());
        assert!(decode_xgid(&replace_field(&base, 3, "0")).is_err());
    }

    #[test]
    fn accepts_only_explicit_no_dice_markers_or_two_valid_dice() {
        let base = valid_xgid();
        for malformed in ["", "0", "0x", "70", "77", "123", "  "] {
            assert!(
                decode_xgid(&replace_field(&base, 4, malformed)).is_err(),
                "unexpectedly accepted dice field {malformed:?}"
            );
        }
        assert!(decode_xgid(&replace_field(&base, 4, "00")).is_ok());
        assert!(decode_xgid(&replace_field(&base, 4, "D")).is_ok());

        let mut rolled = replace_field(&base, 4, "65");
        assert!(decode_xgid(&rolled).is_ok());
        rolled = replace_field(&base, 4, "12");
        assert!(decode_xgid(&rolled).is_ok());
    }

    #[test]
    fn infers_terminal_game_and_match_phases_from_xgid_position() {
        let mut finished_game = MatchState::new(GameMode::MoneyGame, 0, false, false);
        finished_game.board = Board::empty();
        finished_game.board.off[Player::White.index()] = 15;
        finished_game.board.off[Player::Black.index()] = 14;
        finished_game.board.set_relative_at(Player::Black, 1, 1);
        finished_game.phase = TurnPhase::GameOver;
        let decoded_game = decode_xgid(&encode_xgid(&finished_game)).unwrap();
        assert_eq!(decoded_game.phase, TurnPhase::GameOver);
        assert_eq!(decoded_game.board, finished_game.board);

        let mut finished_match = MatchState::new(GameMode::MatchPlay, 5, false, false);
        finished_match.score[Player::White.index()] = 5;
        finished_match.phase = TurnPhase::MatchOver;
        let decoded_match = decode_xgid(&encode_xgid(&finished_match)).unwrap();
        assert_eq!(decoded_match.phase, TurnPhase::MatchOver);
    }

    #[test]
    fn rejects_terminal_xgid_positions_that_still_contain_dice() {
        let mut terminal = MatchState::new(GameMode::MoneyGame, 0, false, false);
        terminal.board = Board::empty();
        terminal.board.off[Player::White.index()] = 15;
        terminal.board.off[Player::Black.index()] = 14;
        terminal.board.set_relative_at(Player::Black, 1, 1);
        terminal.phase = TurnPhase::GameOver;
        let encoded = encode_xgid(&terminal);
        let with_dice = replace_field(&encoded, 4, "31");
        assert!(decode_xgid(&with_dice).unwrap_err().contains("terminal XGID"));
    }

    #[test]
    fn rejects_mode_incompatible_flag_bits() {
        let base = valid_xgid();
        assert!(decode_xgid(&replace_field(&base, 7, "4")).is_err());

        let match_play = encode_xgid(&MatchState::new(GameMode::MatchPlay, 5, false, false));
        assert!(decode_xgid(&replace_field(&match_play, 7, "2")).is_err());
    }
}
