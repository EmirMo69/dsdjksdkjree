use crate::core::{generate_legal_moves, Board, DiceRoll, Player};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BoardFeatures {
    pub blots: u32,
    pub direct_hit_shots: u32, // out of 36 rolls
    pub longest_prime: u32,
    pub home_points_made: u32,
    pub anchors: u32,
    pub pip_count: u32,
}

pub fn extract_board_features(board: &Board, player: Player) -> BoardFeatures {
    let opp = player.opponent();
    let mut blots = 0u32;
    let mut home_points_made = 0u32;
    let mut anchors = 0u32;
    let mut longest_prime = 0u32;
    let mut cur_prime = 0u32;

    for pt in 1..=24u8 {
        let c = board.relative_at(player, pt);
        if c == 1 {
            blots += 1;
        }
        if c >= 2 {
            cur_prime += 1;
            longest_prime = longest_prime.max(cur_prime);
            if pt <= 6 {
                home_points_made += 1;
            }
            if pt >= 19 {
                anchors += 1;
            }
        } else {
            cur_prime = 0;
        }
    }

    // Count all 36 ordered dice outcomes using the authoritative legal-move
    // generator. This includes bar entry followed by a hit with the second die,
    // doubles, blocked points, and the maximum-dice rule.
    let mut hit_rolls = 0u32;
    for d1 in 1..=6u8 {
        for d2 in 1..=6u8 {
            let dice = DiceRoll::new(d1, d2).expect("dice values are in 1..=6");
            let can_hit = generate_legal_moves(board, opp, dice)
                .iter()
                .any(|sequence| {
                    sequence.steps.iter().enumerate().any(|(index, step)| {
                        step.hit
                            && (index == 0
                                || (index == 1
                                    && sequence.steps.first().is_some_and(|first| first.from == 25)))
                    })
                });
            if can_hit {
                hit_rolls += 1;
            }
        }
    }

    BoardFeatures {
        blots,
        direct_hit_shots: hit_rolls,
        longest_prime,
        home_points_made,
        anchors,
        pip_count: board.pip_count(player),
    }
}

/// Generates a deterministic Persian tactical explanation strictly from real board feature deltas
/// between the player's chosen board and the engine's best board (never LLM guesswork).
pub fn explain_move_difference_fa(
    board_played: &Board,
    board_best: &Board,
    player: Player,
    equity_loss: f64,
) -> String {
    let f_played = extract_board_features(board_played, player);
    let f_best = extract_board_features(board_best, player);

    let mut reasons = Vec::new();

    if f_played.direct_hit_shots > f_best.direct_hit_shots {
        let pct_played = (f_played.direct_hit_shots as f64 / 36.0) * 100.0;
        let pct_best = (f_best.direct_hit_shots as f64 / 36.0) * 100.0;
        reasons.push(format!(
            "در حرکت شما احتمال خوردن مستقیم مهره تک {} از ۳۶ تاس ({:.1}٪) است، در حالی که در حرکت برتر این ریسک {} از ۳۶ تاس ({:.1}٪) است",
            f_played.direct_hit_shots, pct_played, f_best.direct_hit_shots, pct_best
        ));
    } else if f_played.blots > f_best.blots {
        reasons.push(format!(
            "حرکت شما {} مهره تک (Blot) روی تخته باقی می‌گذارد در مقابل {} مهره تک در حرکت برتر",
            f_played.blots, f_best.blots
        ));
    }

    if f_best.longest_prime > f_played.longest_prime {
        reasons.push(format!(
            "حرکت پیشنهادی زنجیره (Prime) به طول {} می‌سازد (در مقابل طول {} در حرکت شما)",
            f_best.longest_prime, f_played.longest_prime
        ));
    }

    if f_best.home_points_made > f_played.home_points_made {
        reasons.push(format!(
            "حرکت برتر {} خانه در خانه خودی (Home Board) می‌بندد (در مقابل {} خانه)",
            f_best.home_points_made, f_played.home_points_made
        ));
    }

    if f_best.anchors > f_played.anchors {
        reasons.push("حرکت پیشنهادی یک لنگر (Anchor) امن در زمین حریف حفظ یا ایجاد می‌کند".into());
    }

    if f_best.pip_count < f_played.pip_count {
        reasons.push(format!(
            "حرکت برتر امتیاز پیپ (Pip Count) را به {} می‌رساند",
            f_best.pip_count
        ));
    }

    if reasons.is_empty() {
        format!(
            "بر اساس ارزیابی موتور، این حرکت از نظر ساختار کلی موقعیت و انعطاف‌پذیری تاس‌های بعدی {:.3} واحد Equity از دست می‌دهد.",
            equity_loss
        )
    } else {
        format!(
            "{} (افت Equity: {:.3}).",
            reasons.join("؛ "),
            equity_loss
        )
    }
}
