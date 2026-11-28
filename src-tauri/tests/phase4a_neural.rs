use backgammon_studio_lib::core::{Board, Player};
use backgammon_studio_lib::engine::EngineAdapter;
use backgammon_studio_lib::neural::{
    classify_board, encode_features, swap_colors, Activation, BgModelHeader, BoardClassification,
    LayerSpec, LoadedBgModel, NativeNnSkeleton, Regime, FEATURE_DIM, FEATURE_SCHEMA_VERSION,
};

fn build_valid_boards_for_all_regimes() -> Vec<(&'static str, Board, BoardClassification)> {
    // 1. Standard starting position -> Contact
    let b1 = Board::standard();

    // 2. Pure Race -> Race
    let mut b2 = Board::empty();
    b2.points[5] = 15;
    b2.points[18] = -15;

    // 3. Last contact -> Contact
    let mut b3 = Board::empty();
    b3.points[7] = 1;
    b3.points[0] = 14;
    b3.points[6] = -1;
    b3.points[23] = -14;

    // 4. One-sided blocked boundary -> Contact
    let mut b4 = Board::empty();
    b4.points[7] = 1;
    b4.points[0] = 14;
    b4.points[6] = -2;
    b4.points[23] = -13;

    // 5. Checker on Bar -> Contact
    let mut b5 = Board::empty();
    b5.bar = [1, 0];
    b5.points[0] = 14;
    b5.points[23] = -15;

    // 6. Negative: 1-anchor Holding -> Contact
    let mut b6 = Board::empty();
    b6.points[19] = 2;
    b6.points[5] = 13;
    b6.points[18] = -15;

    // 7. Negative: 2 anchors in opp home but pip_deficit = 13 < 20 -> Contact
    let mut b7 = Board::empty();
    b7.points[23] = 2;
    b7.points[21] = 2;
    b7.points[0] = 11;
    b7.points[18] = -15;

    // 8. Negative: Prime-vs-Prime with 2 anchors outside 19..=24 -> Contact
    let mut b8 = Board::empty();
    b8.points[17] = 2;
    b8.points[15] = 2;
    b8.points[5] = 3;
    b8.points[4] = 3;
    b8.points[3] = 5;
    b8.points[6] = -2;
    b8.points[8] = -2;
    b8.points[18] = -11;

    // 9. Positive: 2-anchor Backgame (pip_w=193, pip_b=126, deficit=67 >= 20) -> Backgame
    let mut b9 = Board::empty();
    b9.points[23] = 2;
    b9.points[21] = 2;
    b9.points[12] = 5;
    b9.points[5] = 6;
    b9.points[0] = -2;
    b9.points[18] = -13;

    vec![
        ("standard", b1, BoardClassification::Regime(Regime::Contact)),
        ("race", b2, BoardClassification::Regime(Regime::Race)),
        ("last_contact", b3, BoardClassification::Regime(Regime::Contact)),
        ("one_sided_boundary", b4, BoardClassification::Regime(Regime::Contact)),
        ("bar_contact", b5, BoardClassification::Regime(Regime::Contact)),
        ("neg_1anchor_holding", b6, BoardClassification::Regime(Regime::Contact)),
        ("neg_2anchor_low_pip", b7, BoardClassification::Regime(Regime::Contact)),
        ("neg_prime_outside_anchors", b8, BoardClassification::Regime(Regime::Contact)),
        ("pos_2anchor_backgame", b9, BoardClassification::Regime(Regime::Backgame)),
    ]
}

#[test]
fn test_board_classifier_all_13_scenarios_and_symmetry() {
    for (name, board, expected) in build_valid_boards_for_all_regimes() {
        assert!(board.is_valid(), "Scenario '{}' must have 15 checkers per side", name);
        let actual = classify_board(&board);
        assert_eq!(actual, expected, "Failed classification for '{}'", name);

        let swapped = swap_colors(&board);
        assert!(swapped.is_valid());
        assert_eq!(
            classify_board(&swapped),
            expected,
            "Color-swap symmetry failed for '{}'",
            name
        );
    }

    // 11. Terminal White
    let mut b11 = Board::empty();
    b11.off = [15, 3];
    b11.points[18] = -12;
    assert_eq!(classify_board(&b11), BoardClassification::Terminal);

    // 12. Terminal Black
    let mut b12 = Board::empty();
    b12.off = [2, 15];
    b12.points[5] = 13;
    assert_eq!(classify_board(&b12), BoardClassification::Terminal);

    // 13. Invalid empty White checkers (not Terminal, not Race!)
    let mut b13 = Board::empty();
    b13.points[18] = -15;
    assert_eq!(classify_board(&b13), BoardClassification::Invalid);
}

#[test]
fn test_feature_encoder_216_dims_and_golden_vectors() {
    let std_board = Board::standard();
    let f_white = encode_features(&std_board, Player::White).unwrap();
    let f_black = encode_features(&std_board, Player::Black).unwrap();

    assert_eq!(f_white.len(), FEATURE_DIM);
    assert_eq!(FEATURE_DIM, 216);
    // Standard board is symmetric, so White and Black feature vectors must match bit-for-bit!
    assert_eq!(f_white, f_black);

    // Golden values for Board::standard():
    // Point 6 (index 5 in 0..96 -> base 20) has 5 White checkers: [1, 1, 1, (5-3)/2 = 1.0]
    assert_eq!(f_white[20], 1.0);
    assert_eq!(f_white[21], 1.0);
    assert_eq!(f_white[22], 1.0);
    assert_eq!(f_white[23], 1.0);
    // Point 24 (index 23 -> base 92) has 2 White checkers: [1, 1, 0, 0]
    assert_eq!(f_white[92], 1.0);
    assert_eq!(f_white[93], 1.0);
    assert_eq!(f_white[94], 0.0);
    assert_eq!(f_white[95], 0.0);
    // Bar & Off = 0
    assert_eq!(&f_white[192..196], &[0.0, 0.0, 0.0, 0.0]);
    // Pip = 167 / 375.0
    assert!((f_white[196] - 167.0 / 375.0).abs() < 1e-6);
    assert!((f_white[197] - 167.0 / 375.0).abs() < 1e-6);
    assert_eq!(f_white[198], 0.0);
    assert_eq!(f_white[199], 0.0); // Contact
    // Blots = 0, raw_single_die_hit_opportunities = 0, longest_prime = 1/6, home_pts = 1/6, anchors = 1/6, made_pts = 4/7
    assert_eq!(f_white[200], 0.0);
    assert_eq!(f_white[202], 0.0);
    assert!((f_white[204] - 1.0 / 6.0).abs() < 1e-6);
    assert!((f_white[206] - 1.0 / 6.0).abs() < 1e-6);
    assert!((f_white[208] - 1.0 / 6.0).abs() < 1e-6);
    assert_eq!(f_white[210], 0.0); // can_bear_off = false
    assert!((f_white[214] - 4.0 / 7.0).abs() < 1e-6);

    // Reject Invalid and Terminal boards
    let mut b_invalid = Board::empty();
    b_invalid.points[18] = -15;
    assert!(encode_features(&b_invalid, Player::White).is_err());

    let mut b_term = Board::empty();
    b_term.off = [15, 0];
    b_term.points[18] = -15;
    assert!(encode_features(&b_term, Player::White).is_err());
}

fn make_synthetic_model_bytes(regime: Regime, schema: &str, in_dim: usize, out_dim: usize) -> Vec<u8> {
    let header = BgModelHeader {
        format_version: "1.0".into(),
        model_version: "test-skeleton-v0".into(),
        feature_schema_version: schema.into(),
        regime_id: regime,
        layer_spec: vec![LayerSpec {
            in_dim,
            out_dim,
            activation: Activation::Linear,
        }],
        mean_opt: None,
        scale_opt: None,
        temperature: 1.0,
    };
    let floats = vec![0.0f32; in_dim * out_dim + out_dim];
    LoadedBgModel::serialize_bytes(&header, &floats).unwrap()
}

#[test]
fn test_bgmodel_loader_validation_and_skeleton_readiness() {
    // 1. Empty skeleton must report is_ready = false and refuse evaluation
    let mut skel = NativeNnSkeleton::empty();
    assert!(!skel.info().capabilities.is_ready);
    assert!(skel.evaluate_position(&Board::standard(), Player::White, 0).is_err());

    // 2. Reject bad magic, bad checksum, bad schema, bad dims
    let mut valid_contact = make_synthetic_model_bytes(Regime::Contact, FEATURE_SCHEMA_VERSION, 216, 6);
    assert!(LoadedBgModel::from_bytes(&valid_contact).is_ok());

    let mut bad_magic = valid_contact.clone();
    bad_magic[0] = b'X';
    assert!(LoadedBgModel::from_bytes(&bad_magic).is_err());

    let mut bad_sha = valid_contact.clone();
    *bad_sha.last_mut().unwrap() ^= 0xFF;
    assert!(LoadedBgModel::from_bytes(&bad_sha).is_err());

    let bad_schema = make_synthetic_model_bytes(Regime::Contact, "fe-999-v0", 216, 6);
    assert!(LoadedBgModel::from_bytes(&bad_schema).unwrap_err().contains("feature_schema_version"));

    let bad_in = make_synthetic_model_bytes(Regime::Contact, FEATURE_SCHEMA_VERSION, 200, 6);
    assert!(LoadedBgModel::from_bytes(&bad_in).unwrap_err().contains("in_dim"));

    let bad_out = make_synthetic_model_bytes(Regime::Contact, FEATURE_SCHEMA_VERSION, 216, 5);
    assert!(LoadedBgModel::from_bytes(&bad_out).unwrap_err().contains("out_dim"));

    // 3. Loading all 3 regimes makes skeleton ready and produces valid ProbabilityVector
    let valid_race = make_synthetic_model_bytes(Regime::Race, FEATURE_SCHEMA_VERSION, 216, 6);
    let valid_bg = make_synthetic_model_bytes(Regime::Backgame, FEATURE_SCHEMA_VERSION, 216, 6);
    skel.load_model_bytes(&valid_contact).unwrap();
    assert!(!skel.is_ready()); // Still missing Race & Backgame!
    skel.load_model_bytes(&valid_race).unwrap();
    skel.load_model_bytes(&valid_bg).unwrap();
    assert!(skel.is_ready());

    let eval = skel.evaluate_position(&Board::standard(), Player::White, 0).unwrap();
    assert!(eval.probabilities.validate().is_ok());
    // Zero weights -> uniform 1/6 across 6 outcomes -> p0 = 0.5, p1 = 1/3, p2 = 1/6, p3 = 1/3, p4 = 1/6
    assert!((eval.probabilities.p0_win - 0.5).abs() < 1e-6);
    assert!(eval.cubeless_equity.abs() < 1e-6);
}
