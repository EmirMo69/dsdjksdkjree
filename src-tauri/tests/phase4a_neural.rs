use backgammon_studio_lib::core::{Board, Player};
use backgammon_studio_lib::engine::EngineAdapter;
use backgammon_studio_lib::neural::{
    classify_board, encode_features, swap_colors, Activation, BgModelHeader, BoardClassification,
    LayerSpec, LoadedBgModel, ModelProvenance, ModelRole, NativeNnSkeleton, Regime, FEATURE_DIM,
    FEATURE_SCHEMA_VERSION, MAX_LAYER_DIM, SUPPORTED_FORMAT_VERSION,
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

fn make_test_model_bytes(
    regime: Regime,
    format_version: &str,
    schema: &str,
    layers: Vec<LayerSpec>,
    role: ModelRole,
    provenance: Option<ModelProvenance>,
    fill_val: f32,
) -> Vec<u8> {
    let header = BgModelHeader {
        format_version: format_version.into(),
        model_version: "test-skeleton-v0".into(),
        feature_schema_version: schema.into(),
        model_role: role,
        provenance,
        regime_id: regime,
        layer_spec: layers.clone(),
        mean_opt: None,
        scale_opt: None,
        temperature: 1.0,
    };
    let total: usize = layers.iter().map(|l| l.in_dim * l.out_dim + l.out_dim).sum();
    let floats = vec![fill_val; total];
    LoadedBgModel::serialize_bytes(&header, &floats).unwrap()
}

#[test]
fn test_bgmodel_loader_validation_and_synthetic_cannot_ready_engine() {
    // 1. Empty skeleton must report is_ready = false and refuse evaluation
    let mut skel = NativeNnSkeleton::empty();
    assert!(!skel.info().capabilities.is_ready);
    assert!(skel.evaluate_position(&Board::standard(), Player::White, 0).is_err());

    let single_layer = vec![LayerSpec {
        in_dim: 216,
        out_dim: 6,
        activation: Activation::Linear,
    }];

    // 2. TestSynthetic (both zero and non-zero weights) MUST NOT make the operational engine ready!
    let syn_contact = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        single_layer.clone(), ModelRole::TestSynthetic, None, 0.0,
    );
    let syn_nonzero = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        single_layer.clone(), ModelRole::TestSynthetic, None, 0.25,
    );
    let syn_race = make_test_model_bytes(
        Regime::Race, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        single_layer.clone(), ModelRole::TestSynthetic, None, 0.0,
    );
    let syn_bg = make_test_model_bytes(
        Regime::Backgame, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        single_layer.clone(), ModelRole::TestSynthetic, None, 0.0,
    );

    assert!(skel.load_model_bytes(&syn_contact).is_err());
    assert!(skel.load_model_bytes(&syn_nonzero).is_err());
    assert!(skel.load_model_bytes(&syn_race).is_err());
    assert!(skel.load_model_bytes(&syn_bg).is_err());
    assert!(!skel.is_ready(), "TestSynthetic models must NEVER make NativeNnSkeleton ready");
    assert!(skel.evaluate_position(&Board::standard(), Player::White, 0).is_err());

    // 3. Forged TrainedOperational with zero weights -> rejected
    let fake_prov_zero = ModelProvenance {
        training_run_id: "fake-run".into(),
        dataset_id: "fake-ds".into(),
        training_games: 1000,
        validation_ece: 0.02,
        declared_weight_l2_norm: 0.0,
        signature_hex: None,
    };
    let fake_op_zero = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        single_layer.clone(), ModelRole::TrainedOperational, Some(fake_prov_zero), 0.0,
    );
    let loaded_zero = LoadedBgModel::from_bytes(&fake_op_zero).unwrap();
    assert!(loaded_zero.verify_operational_provenance(None).unwrap_err().contains("near-zero weights"));
    assert!(skel.load_model_bytes(&fake_op_zero).is_err());

    // 4. Forged TrainedOperational with NON-ZERO weights & matching L2 norm & valid SHA-256 -> STILL REJECTED!
    let w_count = 216 * 6;
    let non_zero_val = 0.05f32;
    let exact_l2 = ((w_count as f64) * (non_zero_val as f64) * (non_zero_val as f64)).sqrt() as f32;

    for &regime in &[Regime::Contact, Regime::Race, Regime::Backgame] {
        let forged_prov = ModelProvenance {
            training_run_id: "forged-run-999".into(),
            dataset_id: "forged-ds-999".into(),
            training_games: 50_000,
            validation_ece: 0.015,
            declared_weight_l2_norm: exact_l2,
            signature_hex: Some("deadbeef".into()),
        };
        let forged_bytes = make_test_model_bytes(
            regime, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
            single_layer.clone(), ModelRole::TrainedOperational, Some(forged_prov), non_zero_val,
        );
        let err = skel.load_model_bytes(&forged_bytes).unwrap_err();
        assert!(
            err.contains("no trusted signing key"),
            "Forged non-zero model for {:?} must be rejected by trust gate, got: {}",
            regime, err
        );
    }
    assert!(!skel.is_ready(), "Forged non-zero models across all 3 regimes must NEVER make engine ready");
    assert!(skel.evaluate_position(&Board::standard(), Player::White, 0).is_err());

    // 5. Forged L2 norm mismatch -> rejected
    let bad_l2_prov = ModelProvenance {
        training_run_id: "run-1".into(),
        dataset_id: "ds-1".into(),
        training_games: 1000,
        validation_ece: 0.02,
        declared_weight_l2_norm: 999.0,
        signature_hex: None,
    };
    let bad_l2_bytes = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        single_layer.clone(), ModelRole::TrainedOperational, Some(bad_l2_prov), non_zero_val,
    );
    assert!(skel.load_model_bytes(&bad_l2_bytes).unwrap_err().contains("l2_norm mismatch"));

    // 4. Reject bad magic, bad checksum, bad format_version, bad schema, zero/oversized dims, non-linear output, trailing bytes
    let mut bad_magic = syn_contact.clone();
    bad_magic[0] = b'X';
    assert!(LoadedBgModel::from_bytes(&bad_magic).is_err());

    let mut bad_sha = syn_contact.clone();
    *bad_sha.last_mut().unwrap() ^= 0xFF;
    assert!(LoadedBgModel::from_bytes(&bad_sha).is_err());

    let bad_fmt = make_test_model_bytes(
        Regime::Contact, "2.0", FEATURE_SCHEMA_VERSION,
        single_layer.clone(), ModelRole::TestSynthetic, None, 0.0,
    );
    assert!(LoadedBgModel::from_bytes(&bad_fmt).unwrap_err().contains("format_version"));

    let bad_schema = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, "fe-999-v0",
        single_layer.clone(), ModelRole::TestSynthetic, None, 0.0,
    );
    assert!(LoadedBgModel::from_bytes(&bad_schema).unwrap_err().contains("feature_schema_version"));

    let zero_dim = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        vec![LayerSpec { in_dim: 0, out_dim: 6, activation: Activation::Linear }],
        ModelRole::TestSynthetic, None, 0.0,
    );
    assert!(LoadedBgModel::from_bytes(&zero_dim).unwrap_err().contains("> 0"));

    let over_dim = vec![
        LayerSpec { in_dim: 216, out_dim: MAX_LAYER_DIM + 1, activation: Activation::ReLU },
        LayerSpec { in_dim: MAX_LAYER_DIM + 1, out_dim: 6, activation: Activation::Linear },
    ];
    let over_header = BgModelHeader {
        format_version: SUPPORTED_FORMAT_VERSION.into(),
        model_version: "over".into(),
        feature_schema_version: FEATURE_SCHEMA_VERSION.into(),
        model_role: ModelRole::TestSynthetic,
        provenance: None,
        regime_id: Regime::Contact,
        layer_spec: over_dim,
        mean_opt: None,
        scale_opt: None,
        temperature: 1.0,
    };
    let over_bytes = LoadedBgModel::serialize_bytes(&over_header, &[]).unwrap();
    assert!(LoadedBgModel::from_bytes(&over_bytes).unwrap_err().contains("MAX_LAYER_DIM"));

    let bad_out_act = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        vec![LayerSpec { in_dim: 216, out_dim: 6, activation: Activation::ReLU }],
        ModelRole::TestSynthetic, None, 0.0,
    );
    assert!(LoadedBgModel::from_bytes(&bad_out_act).unwrap_err().contains("Linear"));

    // Trailing extra byte must be rejected (and re-signed payload so it hits tensor_bytes check)
    let mut extra_header = BgModelHeader {
        format_version: SUPPORTED_FORMAT_VERSION.into(),
        model_version: "extra".into(),
        feature_schema_version: FEATURE_SCHEMA_VERSION.into(),
        model_role: ModelRole::TestSynthetic,
        provenance: None,
        regime_id: Regime::Contact,
        layer_spec: single_layer,
        mean_opt: None,
        scale_opt: None,
        temperature: 1.0,
    };
    extra_header.mean_opt = Some(vec![0.0; 216]);
    let extra_bytes = LoadedBgModel::serialize_bytes(&extra_header, &[0.0f32; 216 * 6 + 6 + 1]).unwrap();
    assert!(LoadedBgModel::from_bytes(&extra_bytes).unwrap_err().contains("trailing data"));

    // 5. Multi-layer TestSynthetic forward pass & Softmax -> ProbabilityVector invariants
    let multi_layers = vec![
        LayerSpec { in_dim: 216, out_dim: 16, activation: Activation::SiLU },
        LayerSpec { in_dim: 16, out_dim: 8, activation: Activation::ReLU },
        LayerSpec { in_dim: 8, out_dim: 6, activation: Activation::Linear },
    ];
    let multi_bytes = make_test_model_bytes(
        Regime::Contact, SUPPORTED_FORMAT_VERSION, FEATURE_SCHEMA_VERSION,
        multi_layers, ModelRole::TestSynthetic, None, 0.01,
    );
    let multi_model = LoadedBgModel::from_bytes(&multi_bytes).unwrap();
    let features = encode_features(&Board::standard(), Player::White).unwrap();
    let pv = multi_model.predict_probabilities(&features).unwrap();
    assert!(pv.validate().is_ok());
    // Still cannot make operational skeleton ready!
    assert!(!skel.is_ready());
}
