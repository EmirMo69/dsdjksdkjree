use backgammon_studio_lib::analysis::{explain_move_difference_fa, extract_board_features};
use backgammon_studio_lib::core::{Board, Player};

fn open_single_blot_at_distance(distance: u8) -> Board {
    assert!((1..=12).contains(&distance));

    // White's blot is on point 13. Black's lone attacking checker is placed
    // distance pips behind it; all other checkers are borne off so the path is open.
    let mut board = Board::empty();
    board.set_relative_at(Player::White, 13, 1);
    board.set_relative_at(Player::Black, 12 + distance, 1);
    board.off[Player::White.index()] = 14;
    board.off[Player::Black.index()] = 14;

    assert!(board.is_valid());
    board
}

#[test]
fn standard_single_blot_hit_shot_table_distances_one_through_twelve() {
    let expected = [11, 12, 14, 15, 15, 17, 6, 6, 5, 3, 2, 3];

    for (index, expected_shots) in expected.iter().enumerate() {
        let distance = (index + 1) as u8;
        let board = open_single_blot_at_distance(distance);
        let features = extract_board_features(&board, Player::White);

        assert_eq!(
            features.total_hit_shots, *expected_shots,
            "distance {distance}: expected {expected_shots} hit rolls, got {}",
            features.total_hit_shots
        );
        assert_eq!(
            features.direct_hit_shots,
            if distance <= 6 { 11 } else { 0 },
            "distance {distance}: direct_hit_shots must remain single-die only"
        );
        assert_eq!(features.bar_entry_hit_shots, 0);
    }
}

#[test]
fn persian_explanation_distinguishes_all_legal_hit_rolls_from_direct_shots() {
    let six_away = open_single_blot_at_distance(6);
    let seven_away = open_single_blot_at_distance(7);
    let explanation =
        explain_move_difference_fa(&six_away, &seven_away, Player::White, 0.1);

    assert!(explanation.contains("17 رول از ۳۶ رول"));
    assert!(explanation.contains("6 رول از ۳۶ رول"));
    assert!(explanation.contains("ضربه مستقیم تک‌تاسی"));
    assert!(explanation.contains("0.100"));
}
