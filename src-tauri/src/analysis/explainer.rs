use crate::core::{generate_legal_moves, Board, DiceRoll, Player};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BoardFeatures {
    pub blots: u32,
    pub direct_hit_shots: u32, // out of 36 ordered rolls; excludes hits made after bar entry
    pub bar_entry_hit_shots: u32, // out of 36 ordered rolls; includes entry onto a blot or second-die hit after entry
    pub total_hit_shots: u32, // unique ordered rolls with a hit at any step of any legal sequence, including doubles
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

    // Classify all 36 ordered dice outcomes with the authoritative legal-move
    // generator. A hit made while entering from the bar (or with the second die
    // after that entry) is kept separate from an ordinary direct shot.
    let mut direct_hit_rolls = 0u32;
    let mut bar_entry_hit_rolls = 0u32;
    let mut total_hit_rolls = 0u32;
    for d1 in 1..=6u8 {
        for d2 in 1..=6u8 {
            let dice = DiceRoll::new(d1, d2).expect("dice values are in 1..=6");
            let mut direct_hit = false;
            let mut bar_entry_hit = false;
            let mut any_legal_hit = false;
            for sequence in generate_legal_moves(board, opp, dice) {
                for (index, step) in sequence.steps.iter().enumerate() {
                    if !step.hit {
                        continue;
                    }
                    // Total risk includes a hit at any step of any legal sequence,
                    // including second/third/fourth moves with doubles.
                    any_legal_hit = true;
                    if index == 0 && step.from != 25 {
                        direct_hit = true;
                    } else if (index == 0 && step.from == 25)
                        || (index == 1
                            && sequence.steps.first().is_some_and(|first| first.from == 25))
                    {
                        bar_entry_hit = true;
                    }
                }
            }
            if direct_hit {
                direct_hit_rolls += 1;
            }
            if bar_entry_hit {
                bar_entry_hit_rolls += 1;
            }
            if any_legal_hit {
                total_hit_rolls += 1;
            }
        }
    }

    BoardFeatures {
        blots,
        direct_hit_shots: direct_hit_rolls,
        bar_entry_hit_shots: bar_entry_hit_rolls,
        total_hit_shots: total_hit_rolls,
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
    if equity_loss <= 1e-6 {
        return "بر اساس ارزیابی موتور، حرکت شما با بهترین گزینه هم‌ارزش است؛ در عمق فعلی تحلیل افت Equity معناداری ثبت نشده.".into();
    }

    let f_played = extract_board_features(board_played, player);
    let f_best = extract_board_features(board_best, player);

    let mut reasons = Vec::new();

    if f_played.total_hit_shots > f_best.total_hit_shots {
        let played_direct_pct = (f_played.direct_hit_shots as f64 / 36.0) * 100.0;
        let best_direct_pct = (f_best.direct_hit_shots as f64 / 36.0) * 100.0;
        reasons.push(format!(
            "در حرکت شما، حریف در {} رول از ۳۶ رول می‌تواند با اجرای یکی از توالی‌های قانونی و در هر مرحله مهره تک را بزند؛ از این میان {} رول شامل ضربه مستقیم تک‌تاسی است ({}٪). در حرکت برتر، این خطر {} رول از ۳۶ رول است و {} رول ضربه مستقیم تک‌تاسی دارد ({}٪)",
            f_played.total_hit_shots,
            f_played.direct_hit_shots,
            format!("{:.1}", played_direct_pct),
            f_best.total_hit_shots,
            f_best.direct_hit_shots,
            format!("{:.1}", best_direct_pct)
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
            "ارزیابی موتور نشان می‌دهد این حرکت {:.3} واحد Equity ضعیف‌تر است؛ بااین‌حال، این اختلاف از ویژگی‌های ساده‌ای که مربی فعلاً روی تخته بررسی می‌کند به یک دلیل تاکتیکی مشخص تبدیل نمی‌شود. برای تشخیص علت دقیق، تحلیل عمیق‌تر لازم است.",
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


#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn equal_equity_does_not_invent_a_tactical_reason() {
        let board = Board::standard();
        let explanation = explain_move_difference_fa(&board, &board, Player::White, 0.0);
        assert!(explanation.contains("هم‌ارزش است"));
        assert!(!explanation.contains("از دست می‌دهد"));
    }

    #[test]
    fn unsupported_feature_differences_are_not_described_as_flexibility() {
        let board = Board::standard();
        let explanation = explain_move_difference_fa(&board, &board, Player::White, 0.1);
        assert!(explanation.contains("به یک دلیل تاکتیکی مشخص تبدیل نمی‌شود"));
        assert!(!explanation.contains("انعطاف‌پذیری"));
    }
}
