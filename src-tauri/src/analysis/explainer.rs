use crate::core::{Board, Player};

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
    let mut direct_hit_points = Vec::new();
    let mut home_points_made = 0u32;
    let mut anchors = 0u32;
    let mut longest_prime = 0u32;
    let mut cur_prime = 0u32;

    for pt in 1..=24u8 {
        let c = board.relative_at(player, pt);
        if c == 1 {
            blots += 1;
            direct_hit_points.push(pt);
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

    // Count how many of the 36 opponent dice rolls directly hit at least one blot
    let mut hit_rolls = 0u32;
    for d1 in 1..=6u8 {
        for d2 in 1..=6u8 {
            let mut hits = false;
            for &blot_pt in &direct_hit_points {
                // Convert player-relative blot_pt to opponent-relative point: opp_pt = 25 - blot_pt
                let opp_blot = 25 - blot_pt;
                for &die in &[d1, d2] {
                    if board.bar[opp.index()] > 0 {
                        if 25 - die == opp_blot {
                            hits = true;
                        }
                    } else if opp_blot + die <= 24 && board.relative_at(opp, opp_blot + die) > 0 {
                        hits = true;
                    }
                }
            }
            if hits {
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
