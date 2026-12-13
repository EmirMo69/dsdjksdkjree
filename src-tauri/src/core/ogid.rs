use super::board::{Board, Player};
use super::dice::DiceRoll;
use super::match_state::{CubeState, GameMode, MatchState, TurnPhase};

fn val_to_base26(v: u8) -> char {
    match v {
        0..=9 => (b'0' + v) as char,
        10..=25 => (b'a' + (v - 10)) as char,
        _ => 'p',
    }
}

fn base26_to_val(c: char) -> Result<u8, String> {
    match c {
        '0'..='9' => Ok(c as u8 - b'0'),
        'a'..='p' => Ok(10 + (c as u8 - b'a')),
        _ => Err(format!("Invalid OGID base-26 character: '{}'", c)),
    }
}

/// Encodes a `MatchState` into the open OGID (OpenGammon Position ID) format:
/// `white:black:cube:dice:color:state:ws:bs:ml:mid`
pub fn encode_ogid(state: &MatchState) -> String {
    // White checkers: bar=0, points 24->1 mapped to 1..=24 (25 - white_rel_pt); off checkers are omitted.
    let mut w_vals: Vec<u8> = Vec::with_capacity(15);
    for _ in 0..state.board.bar[0] {
        w_vals.push(0);
    }
    for idx in (0..24).rev() {
        let count = state.board.points[idx];
        if count > 0 {
            let white_rel = (idx + 1) as u8;
            let ogid_pos = 25 - white_rel;
            for _ in 0..count {
                w_vals.push(ogid_pos);
            }
        }
    }
    w_vals.sort_unstable();
    let white_str: String = w_vals.into_iter().map(val_to_base26).collect();

    // Black checkers: bar=25 ('p'), points 1..=24 mapped to black_rel_pt; off checkers are omitted.
    let mut b_vals: Vec<u8> = Vec::with_capacity(15);
    for _ in 0..state.board.bar[1] {
        b_vals.push(25);
    }
    for idx in 0..24 {
        let count = state.board.points[idx];
        if count < 0 {
            let black_rel = (24 - idx) as u8;
            for _ in 0..count.unsigned_abs() {
                b_vals.push(black_rel);
            }
        }
    }
    b_vals.sort_unstable();
    let black_str: String = b_vals.into_iter().map(val_to_base26).collect();

    let owner_c = match state.cube.owner {
        None => 'N',
        Some(Player::White) => 'W',
        Some(Player::Black) => 'B',
    };
    let cube_pow = (state.cube.value.max(1) as f64).log2().round() as u32;
    // Resignation offers are a UI/game-flow overlay. For engine position
    // analysis, encode the underlying phase that will resume if declined.
    let effective_phase = state.resignation_offer
        .map(|offer| offer.resume_phase)
        .unwrap_or(state.phase);
    let cube_just_taken = effective_phase == TurnPhase::NeedRollOrDouble
        && state.move_history.last().is_some_and(|record| {
            record.game_number == state.game_number && record.action_type == "double_take"
        });
    // OGID cube field 3 is [owner][log2(value)][action], not the
    // identity of the player who offered the cube.
    let cube_action = match (effective_phase, state.cube.offered_by, cube_just_taken) {
        (TurnPhase::CubeOffered | TurnPhase::BeaverOffered, Some(_), _) => 'O',
        (TurnPhase::GameOver | TurnPhase::MatchOver, Some(_), _) => 'P',
        (_, _, true) => 'T',
        _ => 'N',
    };
    let cube_str = format!("{}{}{}", owner_c, cube_pow, cube_action);

    let dice_str = match state.dice {
        Some(d) => format!("{}{}", d.d1, d.d2),
        None => String::new(),
    };

    // Color names the player who reached the position. While a double is
    // pending, that is the offerer; after a pass, it is the responder. The
    // MatchState keeps turn on the offerer until the response is processed.
    let last_mover = match (effective_phase, state.cube.offered_by) {
        (TurnPhase::CubeOffered | TurnPhase::BeaverOffered, Some(player)) => player,
        // Passing a cube offer is the responder's final action.
        (TurnPhase::GameOver | TurnPhase::MatchOver, Some(player)) => player.opponent(),
        // IW is the untouched opening position. HedgeHog's published canonical
        // OGID uses W:IW; the IW state code makes White the opening roller.
        _ if effective_phase == TurnPhase::OpeningRoll => Player::White,
        // A checker play that ends the game does not advance MatchState.turn.
        // The mover remains active in the terminal snapshot.
        _ if matches!(effective_phase, TurnPhase::GameOver | TurnPhase::MatchOver) => state.turn,
        _ => state.turn.opponent(),
    };
    let color_str = match last_mover {
        Player::White => "W",
        Player::Black => "B",
    };

    // OGID field 6 is the turn-state code, not a generic normal-state flag.
    // HedgeHog's parser treats unknown/legacy "N" values as an opening state,
    // which can turn a legal successor into an unrelated opening position.
    let has_current_game_action = state.move_history.iter()
        .any(|record| record.game_number == state.game_number);
    let state_str = match effective_phase {
        TurnPhase::OpeningRoll => "IW",
        // A completed checker play is C. PR is a distinct pre-roll state and
        // must not be used as the successor of a checker move.
        TurnPhase::NeedRollOrDouble if cube_just_taken => "A",
        TurnPhase::NeedRollOrDouble => "C",
        // OGID has no distinct Beaver state; encode a pending Beaver as a
        // generic cube offer while preserving cube value, owner and offerer.
        TurnPhase::CubeOffered | TurnPhase::BeaverOffered => "D",
        // The first play after the opening roll-off is IB; later checker turns
        // use R. A forced opening pass is recorded and therefore not IB.
        TurnPhase::NeedMove if state.turn_index == 0 && !has_current_game_action => "IB",
        TurnPhase::NeedMove => "R",
        // Normally converted to its resume phase above; keep malformed or
        // partially restored resignation snapshots safely representable.
        TurnPhase::ResignationOffered if state.dice.is_some() => "R",
        TurnPhase::ResignationOffered => "C",
        TurnPhase::GameOver if state.cube.offered_by.is_some() => "P",
        TurnPhase::GameOver => "G",
        TurnPhase::MatchOver => "M",
    };

    let match_length_str = if state.is_crawford {
        format!("{}C", state.target_score)
    } else {
        state.target_score.to_string()
    };

    format!(
        "{}:{}:{}:{}:{}:{}:{}:{}:{}:{}",
        white_str,
        black_str,
        cube_str,
        dice_str,
        color_str,
        state_str,
        state.score[0],
        state.score[1],
        match_length_str,
        state.turn_index
    )
}

/// Decodes an OGID string (`white:black:cube:dice:color:state:ws:bs:ml:mid`) into a `MatchState`.
pub fn decode_ogid(ogid: &str) -> Result<MatchState, String> {
    let parts: Vec<&str> = ogid.trim().split(':').collect();
    if parts.len() < 9 {
        return Err("OGID must have at least 9 colon-separated fields.".into());
    }
    if parts.len() > 11 {
        return Err("OGID cannot have more than 11 colon-separated fields.".into());
    }

    let mut board = Board::empty();

    // OGID omits borne-off checkers. Field 11 optionally changes the
    // checker count for non-standard variants; ordinary backgammon defaults
    // to fifteen. White's bar is pip 0; Black's bar is pip 25.
    let checkers_per_side: u8 = parts.get(10).copied().filter(|s| !s.is_empty())
        .unwrap_or("15").parse()
        .map_err(|_| "Invalid OGID checker count.")?;
    if !(1..=15).contains(&checkers_per_side) {
        return Err("OGID checker count must be between 1 and 15.".into());
    }
    let w_chars: Vec<char> = parts[0].chars().collect();
    if w_chars.len() > checkers_per_side as usize {
        return Err(format!(
            "OGID white field has {} checkers, exceeding the configured count {}.",
            w_chars.len(), checkers_per_side
        ));
    }
    for ch in &w_chars {
        let v = base26_to_val(*ch)?;
        if v == 0 {
            board.bar[0] += 1;
        } else if v == 25 {
            return Err("OGID White field cannot contain Black's bar pip.".into());
        } else {
            let white_rel = 25 - v;
            let idx = (white_rel - 1) as usize;
            if board.points[idx] < 0 {
                return Err("OGID board conflict between White and Black checkers.".into());
            }
            board.points[idx] += 1;
        }
    }
    board.off[0] = checkers_per_side - w_chars.len() as u8;

    let b_chars: Vec<char> = parts[1].chars().collect();
    if b_chars.len() > checkers_per_side as usize {
        return Err(format!(
            "OGID black field has {} checkers, exceeding the configured count {}.",
            b_chars.len(), checkers_per_side
        ));
    }
    for ch in &b_chars {
        let v = base26_to_val(*ch)?;
        if v == 0 {
            return Err("OGID Black field cannot contain White's bar pip.".into());
        } else if v == 25 {
            board.bar[1] += 1;
        } else {
            let black_rel = v;
            let idx = (24 - black_rel) as usize;
            if board.points[idx] > 0 {
                return Err("OGID board conflict between White and Black checkers.".into());
            }
            board.points[idx] -= 1;
        }
    }
    board.off[1] = checkers_per_side - b_chars.len() as u8;

    let cube_chars: Vec<char> = parts[2].chars().collect();
    if cube_chars.len() != 3 {
        return Err("OGID cube field must be 3 characters (e.g. N0N).".into());
    }
    let cube_owner = match cube_chars[0] {
        'N' => None,
        'W' => Some(Player::White),
        'B' => Some(Player::Black),
        _ => return Err("Invalid OGID cube owner.".into()),
    };
    let cube_pow: u32 = cube_chars[1]
        .to_digit(10)
        .ok_or("Invalid OGID cube power.")?;
    if cube_pow > 6 {
        return Err("OGID cube power must be between 0 and 6 (cube value 1 to 64).".into());
    }
    let cube_val = 2u32.checked_pow(cube_pow).ok_or("Cube power overflow.")?;
    let cube_action = cube_chars[2];
    if !matches!(cube_action, 'N' | 'O' | 'T' | 'P') {
        return Err("Invalid OGID cube action (must be N, O, T, or P).".into());
    }

    let dice = if parts[3].is_empty() || parts[3] == "00" {
        None
    } else {
        let d_chars: Vec<char> = parts[3].chars().collect();
        if d_chars.len() != 2 {
            return Err("OGID dice field must be empty or 2 digits.".into());
        }
        let d1 = d_chars[0].to_digit(10).ok_or("Invalid OGID die 1.")? as u8;
        let d2 = d_chars[1].to_digit(10).ok_or("Invalid OGID die 2.")? as u8;
        Some(DiceRoll::new(d1, d2)?)
    };

    let game_state = parts.get(5).copied().unwrap_or("");

    // The cube action and turn-state fields describe one atomic event. Reject
    // impossible combinations rather than silently decoding them as another phase.
    let action_matches_state = match cube_action {
        'N' => !matches!(game_state, "D" | "A" | "P"),
        'O' => game_state == "D",
        'T' => game_state == "A",
        'P' => matches!(game_state, "P" | "M"),
        _ => false,
    };
    if !action_matches_state {
        return Err(format!(
            "OGID cube action '{}' is inconsistent with game-state '{}'.",
            cube_action, game_state
        ));
    }

    // IW is the one exception to the usual last-mover convention: it is the
    // canonical opening state in which White is about to make the opening roll.
    // In all other phases, the color field names the player who reached the
    // position and therefore the opposite player is to move.
    let last_mover = match parts[4] {
        "W" => Player::White,
        "B" => Player::Black,
        _ => return Err("Invalid OGID last-mover color (must be W or B).".into()),
    };
    let turn = if game_state == "IW" {
        Player::White
    } else {
        last_mover.opponent()
    };
    let offered_by = match cube_action {
        'N' | 'T' => None,
        'O' => Some(last_mover),
        // On a passed cube, the responder is the last mover, so the offerer
        // is the opposite player.
        'P' => Some(last_mover.opponent()),
        _ => unreachable!("cube action was validated above"),
    };
    let cube_owner_matches_action = match cube_action {
        'N' => true,
        'O' => cube_owner.is_none() || cube_owner == Some(last_mover),
        'T' => cube_owner == Some(last_mover) && cube_val >= 2,
        'P' => cube_owner.is_none() || cube_owner == Some(last_mover.opponent()),
        _ => false,
    };
    if !cube_owner_matches_action {
        return Err(format!(
            "OGID cube owner is inconsistent with cube action '{}' and last mover '{}'.",
            cube_action,
            parts[4]
        ));
    }

    let phase = match game_state {
        "" | "N" | "C" | "PR" | "A" => TurnPhase::NeedRollOrDouble,
        "IW" => TurnPhase::OpeningRoll,
        "IB" | "R" => TurnPhase::NeedMove,
        "D" => TurnPhase::CubeOffered,
        "P" | "G" | "RG" => TurnPhase::GameOver,
        "M" | "F" | "RM" | "FF" => TurnPhase::MatchOver,
        other => return Err(format!("Invalid OGID game-state code: '{}'.", other)),
    };
    let match_length_field = parts[8];
    let (score_field, is_crawford) = match match_length_field.strip_suffix('C') {
        Some(score) if !score.is_empty() => (score, true),
        Some(_) => return Err("Invalid OGID Crawford match length.".into()),
        None => (match_length_field, false),
    };
    if score_field.is_empty() || !score_field.bytes().all(|byte| byte.is_ascii_digit()) {
        return Err("OGID match length must be a non-negative integer optionally followed by C.".into());
    }
    let target_score: u32 = score_field
        .parse()
        .map_err(|_| "Invalid OGID match length.")?;
    let score_w: u32 = parts[6].parse().map_err(|_| "Invalid OGID White score.")?;
    let score_b: u32 = parts[7].parse().map_err(|_| "Invalid OGID Black score.")?;
    // OGID field 10 is the move counter, not the game number.
    let move_id: u32 = parts.get(9).copied().unwrap_or("0")
        .parse().map_err(|_| "Invalid OGID move ID.")?;

    let mode = if target_score > 0 {
        GameMode::MatchPlay
    } else {
        GameMode::MoneyGame
    };

    let mut state = MatchState::new(mode, target_score, false, false);
    state.board = board;
    state.cube = CubeState {
        value: cube_val,
        owner: cube_owner,
        offered_by,
    };
    state.turn = turn;
    state.dice = dice;
    state.score = [score_w, score_b];
    state.turn_index = move_id;
    state.is_crawford = is_crawford;
    state.phase = if state.mode == GameMode::MatchPlay
        && (state.score[Player::White.index()] >= state.target_score
            || state.score[Player::Black.index()] >= state.target_score)
    {
        TurnPhase::MatchOver
    } else if state.board.is_game_over() {
        TurnPhase::GameOver
    } else {
        phase
    };

    state.validate_for_play()?;
    Ok(state)
}


#[cfg(test)]
mod tests {
    use super::*;
    use super::super::match_state::TurnRecord;

    #[test]
    fn rejects_cube_powers_above_backgammon_limit() {
        let base = "11jjjjjhhhccccc:ooddddd88866666:N7N::W:IW:0:0:0:0";
        assert!(decode_ogid(base).unwrap_err().contains("cube power"));
        let power_nine = base.replace("N7N", "N9N");
        assert!(decode_ogid(&power_nine).is_err());
    }

    #[test]
    fn rejects_cube_action_and_turn_state_mismatches() {
        let cases = [
            ("N0N", "D"),
            ("N0O", "C"),
            ("N0T", "C"),
            ("N0N", "A"),
            ("N0N", "P"),
            ("N0P", "G"),
            ("N0O", "P"),
        ];
        for (cube, phase) in cases {
            let value = format!(
                "11jjjjjhhhccccc:ooddddd88866666:{cube}::W:{phase}:0:0:0:0"
            );
            assert!(
                decode_ogid(&value).is_err(),
                "unexpectedly accepted cube={cube}, state={phase}"
            );
        }
        // A dropped cube can end either the game or the match.
        assert!(decode_ogid(
            "11jjjjjhhhccccc:ooddddd88866666:N0P::B:P:1:0:0:1"
        ).is_ok());
        assert!(decode_ogid(
            "11jjjjjhhhccccc:ooddddd88866666:N0P::B:M:1:0:1:1"
        ).is_ok());
    }

    #[test]
    fn rejects_cube_owner_mismatches_for_offer_take_and_drop() {
        let cases = [
            // A redouble cannot be offered by a player who does not own the cube.
            "W1O",
            // A completed take must leave the cube with the last mover.
            "N0T",
            "W1T",
            // On a drop, the previous owner is the offerer, not the responder.
            "B1P",
        ];
        for cube in cases {
            let state = format!(
                "11jjjjjhhhccccc:ooddddd88866666:{cube}::B:{}:0:0:0:1",
                if cube.ends_with('O') { "D" } else if cube.ends_with('T') { "A" } else { "P" }
            );
            assert!(decode_ogid(&state).is_err(), "unexpectedly accepted {cube}");
        }
        assert!(decode_ogid(
            "11jjjjjhhhccccc:ooddddd88866666:B1T::B:A:0:0:0:1"
        ).is_ok());
        assert!(decode_ogid(
            "11jjjjjhhhccccc:ooddddd88866666:W1P::B:P:0:0:0:1"
        ).is_ok());
    }

    #[test]
    fn rejects_unsupported_match_length_suffixes() {
        for suffix in ["5L", "5CC", "C", ""] {
            let value = format!(
                "11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:{suffix}:0"
            );
            assert!(decode_ogid(&value).is_err(), "accepted {suffix:?}");
        }
    }

    #[test]
    fn standard_starting_position_matches_official_ogid() {
        let state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        let encoded = encode_ogid(&state);
        let decoded = decode_ogid(&encoded).unwrap();
        let official_start = decode_ogid(
            "11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:0:0"
        ).unwrap();
        assert_eq!(decoded.board, state.board);
        assert_eq!(decoded.board, official_start.board);
        assert_eq!(decoded.turn, Player::White);
        assert_eq!(decoded.phase, TurnPhase::OpeningRoll);
    }

    #[test]
    fn opening_roll_decodes_both_color_variants_as_white_to_roll() {
        // Both forms were accepted unchanged by the HedgeHog community converter.
        // IW is the opening-roll state, so its color field does not change who rolls first.
        let white_color = decode_ogid(
            "11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:1:0"
        ).unwrap();
        let black_color = decode_ogid(
            "11jjjjjhhhccccc:ooddddd88866666:N0N::B:IW:0:0:1:0"
        ).unwrap();

        for opening in [&white_color, &black_color] {
            assert_eq!(opening.turn, Player::White);
            assert_eq!(opening.phase, TurnPhase::OpeningRoll);
        }
        assert_eq!(white_color.board, black_color.board);
        assert_eq!(white_color.turn, black_color.turn);
        assert_eq!(white_color.phase, black_color.phase);
    }

    #[test]
    fn omits_borne_off_checkers_and_round_trips_both_bars() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.board = Board::empty();
        state.board.off = [14, 13];
        state.board.bar = [1, 1];
        state.board.points[23] = -1;
        let encoded = encode_ogid(&state);
        let fields: Vec<&str> = encoded.split(':').collect();
        assert_eq!(fields[0], "0");
        assert_eq!(fields[1], "1p");

        let decoded = decode_ogid(&encoded).unwrap();
        assert_eq!(decoded.board, state.board);
        assert!(decoded.board.is_valid());
    }

    #[test]
    fn encodes_official_hedgehog_turn_state_codes() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        let opening_ogid = encode_ogid(&state);
        assert_eq!(opening_ogid.split(':').nth(4), Some("W"));
        assert_eq!(opening_ogid.split(':').nth(5), Some("IW"));
        assert_eq!(decode_ogid(&opening_ogid).unwrap().turn, Player::White);

        state.phase = TurnPhase::NeedRollOrDouble;
        assert_eq!(encode_ogid(&state).split(':').nth(5), Some("C"));

        state.phase = TurnPhase::NeedMove;
        state.turn_index = 1;
        state.dice = Some(DiceRoll::new(3, 1).unwrap());
        assert_eq!(encode_ogid(&state).split(':').nth(5), Some("R"));

        state.phase = TurnPhase::GameOver;
        assert_eq!(encode_ogid(&state).split(':').nth(5), Some("G"));

        state.phase = TurnPhase::MatchOver;
        assert_eq!(encode_ogid(&state).split(':').nth(5), Some("M"));
    }

    #[test]
    fn encodes_opening_roll_result_as_ib_and_regular_roll_as_r() {
        let mut opening = MatchState::new(GameMode::MoneyGame, 0, false, false);
        opening.phase = TurnPhase::NeedMove;
        opening.turn = Player::Black;
        opening.dice = Some(DiceRoll::new(5, 3).unwrap());
        let opening_id = encode_ogid(&opening);
        assert_eq!(opening_id.split(':').nth(4), Some("W"));
        assert_eq!(opening_id.split(':').nth(5), Some("IB"));
        assert_eq!(decode_ogid(&opening_id).unwrap().turn, Player::Black);

        opening.turn_index = 1;
        let regular_id = encode_ogid(&opening);
        assert_eq!(regular_id.split(':').nth(5), Some("R"));
    }

    #[test]
    fn decodes_official_hedgehog_turn_state_codes() {
        let base = "11jjjjjhhhccccc:ooddddd88866666:N0N:31:B:";
        let rolled = decode_ogid(&format!("{base}R:0:0:0:1")).unwrap();
        assert_eq!(rolled.phase, TurnPhase::NeedMove);
        assert_eq!(rolled.turn, Player::White);

        let checker_complete = decode_ogid("11jjjjjhhhccccc:ooddddd88866666:N0N::B:C:0:0:0:1").unwrap();
        assert_eq!(checker_complete.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(checker_complete.dice, None);

        let pre_roll = decode_ogid("11jjjjjhhhccccc:ooddddd88866666:N0N::B:PR:0:0:0:1").unwrap();
        assert_eq!(pre_roll.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(pre_roll.dice, None);

        let legacy = decode_ogid("11jjjjjhhhccccc:ooddddd88866666:N0N::B:N:0:0:0:1").unwrap();
        assert_eq!(legacy.phase, TurnPhase::NeedRollOrDouble);

        let opening = decode_ogid("11jjjjjhhhccccc:ooddddd88866666:N0N::W:IW:0:0:1:0").unwrap();
        assert_eq!(opening.phase, TurnPhase::OpeningRoll);
    }

    #[test]
    fn decodes_checker_play_complete_and_crawford_match_modifier() {
        let ogid = "11jjjjjhhhccccc:ooddddd88866666:N0N::W:C:4:3:5C:7";
        let decoded = decode_ogid(ogid).unwrap();
        assert_eq!(decoded.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(decoded.target_score, 5);
        assert!(decoded.is_crawford);
        assert_eq!(encode_ogid(&decoded).split(':').nth(8), Some("5C"));
    }

    #[test]
    fn ogid_color_field_is_last_mover_not_player_to_move() {
        let mut white_to_move = MatchState::new(GameMode::MoneyGame, 0, false, false);
        white_to_move.turn = Player::White;
        white_to_move.dice = Some(DiceRoll::new(3, 1).unwrap());
        white_to_move.phase = TurnPhase::NeedMove;

        let encoded = encode_ogid(&white_to_move);
        assert_eq!(encoded.split(':').nth(4), Some("B"));
        let decoded = decode_ogid(&encoded).unwrap();
        assert_eq!(decoded.turn, Player::White);

        let mut black_to_move = white_to_move.clone();
        black_to_move.turn = Player::Black;
        let encoded = encode_ogid(&black_to_move);
        assert_eq!(encoded.split(':').nth(4), Some("W"));
        let decoded = decode_ogid(&encoded).unwrap();
        assert_eq!(decoded.turn, Player::Black);
    }

    #[test]
    fn terminal_checker_result_keeps_the_winner_as_last_mover() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.turn = Player::White;
        state.phase = TurnPhase::GameOver;
        state.board.off[0] = 15;
        state.board.off[1] = 15;
        let encoded = encode_ogid(&state);
        assert_eq!(encoded.split(':').nth(4), Some("W"));
        assert_eq!(encoded.split(':').nth(5), Some("G"));
        assert_eq!(decode_ogid(&encoded).unwrap().turn, Player::Black);
    }

    #[test]
    fn pending_cube_offer_ogid_round_trips_with_responder_on_roll() {
        let mut offered = MatchState::new(GameMode::MoneyGame, 0, false, false);
        offered.turn = Player::Black;
        offered.phase = TurnPhase::CubeOffered;
        offered.cube.offered_by = Some(Player::White);

        let encoded = encode_ogid(&offered);
        assert_eq!(encoded.split(':').nth(4), Some("W"));
        assert_eq!(encoded.split(':').nth(5), Some("D"));

        let decoded = decode_ogid(&encoded).unwrap();
        assert_eq!(decoded.turn, Player::Black);
        assert_eq!(decoded.cube.offered_by, Some(Player::White));
        assert_eq!(decoded.phase, TurnPhase::CubeOffered);
    }

    #[test]
    fn encodes_and_decodes_official_ogid_cube_actions() {
        let mut offered = MatchState::new(GameMode::MoneyGame, 0, false, false);
        offered.turn = Player::White;
        offered.phase = TurnPhase::CubeOffered;
        offered.cube.offered_by = Some(Player::White);

        let encoded_offer = encode_ogid(&offered);
        assert_eq!(encoded_offer.split(':').nth(2), Some("N0O"));
        assert_eq!(encoded_offer.split(':').nth(4), Some("W"));
        assert_eq!(encoded_offer.split(':').nth(5), Some("D"));
        let decoded_offer = decode_ogid(&encoded_offer).unwrap();
        assert_eq!(decoded_offer.phase, TurnPhase::CubeOffered);
        assert_eq!(decoded_offer.turn, Player::Black);
        assert_eq!(decoded_offer.cube.offered_by, Some(Player::White));

        let mut dropped = offered;
        dropped.phase = TurnPhase::GameOver;
        let encoded_drop = encode_ogid(&dropped);
        assert_eq!(encoded_drop.split(':').nth(2), Some("N0P"));
        assert_eq!(encoded_drop.split(':').nth(5), Some("P"));
        let decoded_drop = decode_ogid(&encoded_drop).unwrap();
        assert_eq!(decoded_drop.phase, TurnPhase::GameOver);
        assert_eq!(decoded_drop.cube.offered_by, Some(Player::White));
        assert_eq!(encoded_drop.split(':').nth(4), Some("B"));

        let mut match_dropped = dropped;
        match_dropped.mode = GameMode::MatchPlay;
        match_dropped.target_score = 1;
        match_dropped.score = [1, 0];
        match_dropped.phase = TurnPhase::MatchOver;
        let encoded_match_drop = encode_ogid(&match_dropped);
        assert_eq!(encoded_match_drop.split(':').nth(2), Some("N0P"));
        assert_eq!(encoded_match_drop.split(':').nth(5), Some("M"));
        let decoded_match_drop = decode_ogid(&encoded_match_drop).unwrap();
        assert_eq!(decoded_match_drop.phase, TurnPhase::MatchOver);
        assert_eq!(decoded_match_drop.cube.offered_by, Some(Player::White));
    }

    #[test]
    fn encodes_a_pending_beaver_as_a_generic_ogid_cube_offer() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.turn = Player::White;
        state.phase = TurnPhase::BeaverOffered;
        state.cube.value = 4;
        state.cube.owner = Some(Player::Black);
        state.cube.offered_by = Some(Player::Black);

        let encoded = encode_ogid(&state);
        assert_eq!(encoded.split(':').nth(2), Some("B2O"));
        assert_eq!(encoded.split(':').nth(4), Some("B"));
        assert_eq!(encoded.split(':').nth(5), Some("D"));

        // OGID does not distinguish an ordinary double from a Beaver.
        let decoded = decode_ogid(&encoded).unwrap();
        assert_eq!(decoded.phase, TurnPhase::CubeOffered);
        assert_eq!(decoded.turn, Player::White);
        assert_eq!(decoded.cube.offered_by, Some(Player::Black));
    }

    #[test]
    fn encodes_and_decodes_a_just_taken_cube_as_at() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.turn = Player::White;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.cube.value = 2;
        state.cube.owner = Some(Player::Black);
        state.move_history.push(TurnRecord {
            game_number: state.game_number,
            turn_index: 1,
            player: Player::Black,
            action_type: "double_take".into(),
            resignation_level: None,
            dice: None,
            steps: vec![],
            board_before: None,
            cube_context_before: None,
            board_after: state.board.clone(),
        });

        let encoded = encode_ogid(&state);
        assert_eq!(encoded.split(':').nth(2), Some("B1T"));
        assert_eq!(encoded.split(':').nth(4), Some("B"));
        assert_eq!(encoded.split(':').nth(5), Some("A"));
        let decoded = decode_ogid(&encoded).unwrap();
        assert_eq!(decoded.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(decoded.turn, Player::White);
        assert_eq!(decoded.cube.owner, Some(Player::Black));
        assert_eq!(decoded.cube.offered_by, None);
    }

    #[test]
    fn ogid_move_id_round_trips_as_turn_index_not_game_number() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.game_number = 9;
        state.turn_index = 23;
        state.phase = TurnPhase::NeedRollOrDouble;

        let encoded = encode_ogid(&state);
        assert_eq!(encoded.split(':').nth(9), Some("23"));
        let decoded = decode_ogid(&encoded).unwrap();
        assert_eq!(decoded.turn_index, 23);
        assert_eq!(decoded.game_number, 1);
    }

    #[test]
    fn decodes_the_reported_hedgehog_successor_color_correctly() {
        let ogid = "1cccccchhjjjjkk:66666888dddddoo:N0N::B:IW:0:0:0:0";
        let decoded = decode_ogid(ogid).unwrap();
        assert_eq!(decoded.turn, Player::White);
        assert!(decoded.board.is_valid());

        let round_trip = decode_ogid(&encode_ogid(&decoded)).unwrap();
        assert_eq!(round_trip.turn, Player::White);
        assert_eq!(round_trip.board, decoded.board);
        // The decoder tolerates HedgeHog's stale B:IW metadata, but the
        // encoder always emits the official canonical W:IW opening position.
        assert_eq!(encode_ogid(&decoded).split(':').nth(4), Some("W"));
    }
}
