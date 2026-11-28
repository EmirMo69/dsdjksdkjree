use crate::core::{Board, Player};
use super::classifier::{classify_board, BoardClassification, Regime};

pub const FEATURE_SCHEMA_VERSION: &str = "fe-216-v1";
pub const FEATURE_DIM: usize = 216;

fn encode_point_neurons(count: u8) -> [f32; 4] {
    let c = count as f32;
    [
        if count >= 1 { 1.0 } else { 0.0 },
        if count >= 2 { 1.0 } else { 0.0 },
        if count >= 3 { 1.0 } else { 0.0 },
        if count > 3 { (c - 3.0) / 2.0 } else { 0.0 },
    ]
}

fn count_blots(board: &Board, p: Player) -> u32 {
    (1..=24u8).filter(|&pt| board.relative_at(p, pt) == 1).count() as u32
}

fn count_made_points(board: &Board, p: Player) -> u32 {
    (1..=24u8).filter(|&pt| board.relative_at(p, pt) >= 2).count() as u32
}

fn count_home_points(board: &Board, p: Player) -> u32 {
    (1..=6u8).filter(|&pt| board.relative_at(p, pt) >= 2).count() as u32
}

fn count_anchors(board: &Board, p: Player) -> u32 {
    (19..=24u8).filter(|&pt| board.relative_at(p, pt) >= 2).count() as u32
}

fn count_opp_home_checkers(board: &Board, p: Player) -> u32 {
    let mut n = board.bar[p.index()] as u32;
    for pt in 19..=24u8 {
        let c = board.relative_at(p, pt);
        if c > 0 {
            n += c as u32;
        }
    }
    n
}

fn longest_prime(board: &Board, p: Player) -> u32 {
    let mut best = 0u32;
    let mut cur = 0u32;
    for pt in 1..=24u8 {
        if board.relative_at(p, pt) >= 2 {
            cur += 1;
            best = best.max(cur);
        } else {
            cur = 0;
        }
    }
    best.min(6)
}

/// Approximate geometric single-die direct shot count (out of 36 ordered dice pairs).
/// Respects mandatory bar entry (`bar[attacker] > 0`), but does NOT simulate full 2-die legal moves.
fn raw_single_die_hit_opportunities(board: &Board, defender: Player) -> u32 {
    let attacker = defender.opponent();
    let blot_pts: Vec<u8> = (1..=24u8)
        .filter(|&pt| board.relative_at(defender, pt) == 1)
        .collect();
    if blot_pts.is_empty() {
        return 0;
    }

    let mut hit_rolls = 0u32;
    for d1 in 1..=6u8 {
        for d2 in 1..=6u8 {
            let mut hits = false;
            for &def_pt in &blot_pts {
                let att_target = 25 - def_pt;
                for &die in &[d1, d2] {
                    if board.bar[attacker.index()] > 0 {
                        if 25 - die == att_target {
                            hits = true;
                        }
                    } else if att_target + die <= 24
                        && board.relative_at(attacker, att_target + die) > 0
                    {
                        hits = true;
                    }
                }
            }
            if hits {
                hit_rolls += 1;
            }
        }
    }
    hit_rolls
}

/// Encodes a valid, non-terminal `Board` into the exact 216-dimensional `fe-216-v1` feature vector
/// from the perspective of `perspective` (`Self`).
pub fn encode_features(board: &Board, perspective: Player) -> Result<[f32; FEATURE_DIM], String> {
    let regime = match classify_board(board) {
        BoardClassification::Invalid => {
            return Err("Cannot encode features for an Invalid board.".into())
        }
        BoardClassification::Terminal => {
            return Err("Cannot encode features for a Terminal (game-over) board.".into())
        }
        BoardClassification::Regime(r) => r,
    };

    let opp = perspective.opponent();
    let mut out = [0.0f32; FEATURE_DIM];

    // 0..96: Self points (pt = 1..=24)
    // 96..192: Opp points at Self-relative pt = 1..=24
    for pt in 1..=24u8 {
        let val = board.relative_at(perspective, pt);
        let self_count = if val > 0 { val as u8 } else { 0 };
        let opp_count = if val < 0 { val.unsigned_abs() } else { 0 };

        let s_neurons = encode_point_neurons(self_count);
        let o_neurons = encode_point_neurons(opp_count);
        let base_s = ((pt - 1) as usize) * 4;
        let base_o = 96 + ((pt - 1) as usize) * 4;
        out[base_s..base_s + 4].copy_from_slice(&s_neurons);
        out[base_o..base_o + 4].copy_from_slice(&o_neurons);
    }

    // 192..196: Bar & Off
    out[192] = board.bar[perspective.index()] as f32 / 2.0;
    out[193] = board.bar[opp.index()] as f32 / 2.0;
    out[194] = board.off[perspective.index()] as f32 / 15.0;
    out[195] = board.off[opp.index()] as f32 / 15.0;

    // 196..200: Pip & Race
    let pip_self = board.pip_count(perspective) as f32;
    let pip_opp = board.pip_count(opp) as f32;
    out[196] = (pip_self / 375.0).clamp(0.0, 1.0);
    out[197] = (pip_opp / 375.0).clamp(0.0, 1.0);
    out[198] = ((pip_opp - pip_self) / 200.0).clamp(-1.0, 1.0);
    out[199] = if regime == Regime::Race { 1.0 } else { 0.0 };

    // 200..216: Structural & Tactical Features (exact order per Revision 4.2)
    out[200] = count_blots(board, perspective) as f32 / 15.0;
    out[201] = count_blots(board, opp) as f32 / 15.0;
    out[202] = raw_single_die_hit_opportunities(board, perspective) as f32 / 36.0;
    out[203] = raw_single_die_hit_opportunities(board, opp) as f32 / 36.0;
    out[204] = longest_prime(board, perspective) as f32 / 6.0;
    out[205] = longest_prime(board, opp) as f32 / 6.0;
    out[206] = count_home_points(board, perspective) as f32 / 6.0;
    out[207] = count_home_points(board, opp) as f32 / 6.0;
    out[208] = count_anchors(board, perspective) as f32 / 6.0;
    out[209] = count_anchors(board, opp) as f32 / 6.0;
    out[210] = if board.can_bear_off(perspective) { 1.0 } else { 0.0 };
    out[211] = if board.can_bear_off(opp) { 1.0 } else { 0.0 };
    out[212] = count_opp_home_checkers(board, perspective) as f32 / 15.0;
    out[213] = count_opp_home_checkers(board, opp) as f32 / 15.0;
    out[214] = count_made_points(board, perspective) as f32 / 7.0;
    out[215] = count_made_points(board, opp) as f32 / 7.0;

    Ok(out)
}
