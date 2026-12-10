use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub enum MetLookupStatus {
    Exact,
    Approximate,
    Unavailable,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MetLookupResult {
    pub mwc: Option<f64>,
    pub status: MetLookupStatus,
    pub source_note: String,
}

/// Match Equity Table (MET) separating exact Kazaross-XG2 tabulated data (1..=11 away pre-Crawford,
/// 1..=10 away Post-Crawford) from computational approximations (>11 away).
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MatchEquityTable {
    pub name: String,
    pub exact_max_away: usize,
    pub exact_post_crawford_max: usize,
    pub max_away: usize,
    /// `table[a][b]` = MWC (0.0..=1.0) for player A when A is `a`-away and B is `b`-away.
    pub table: Vec<Vec<f64>>,
    /// Post-Crawford table `post_crawford[b]` = MWC for 1-away leader against `b`-away trailer.
    pub post_crawford: Vec<f64>,
}

impl MatchEquityTable {
    /// Standard Kazaross-XG2 Match Equity Table.
    /// Source: Publicly published Kazaross-XG2 table compiled by Neil Kazaross
    /// (eXtreme Gammon 2 manual, extremegammon.com/extremegammon2.pdf & bkgm.com).
    /// Exact tabulated data covers 1..=11 away (pre-Crawford) and 1..=10 away (Post-Crawford).
    /// Values beyond 11-away use a separate Woolsey-style logistic approximation and are explicitly marked Approximate.
    pub fn kazaross_xg2() -> Self {
        #[rustfmt::skip]
        let core_pct: [[f64; 11]; 11] = [
            // 1     2     3     4     5     6     7     8     9     10    11  (B-away)
            [50.0, 67.7, 75.1, 81.2, 85.4, 88.8, 91.3, 93.4, 94.9, 96.1, 97.0], // A=1
            [32.3, 50.0, 59.8, 67.4, 73.7, 78.6, 82.6, 85.9, 88.6, 90.8, 92.6], // A=2
            [24.9, 40.2, 50.0, 57.7, 64.5, 70.1, 74.9, 78.9, 82.3, 85.2, 87.6], // A=3
            [18.8, 32.6, 42.3, 50.0, 56.9, 62.9, 68.1, 72.6, 76.5, 79.9, 82.8], // A=4
            [14.6, 26.3, 35.5, 43.1, 50.0, 56.1, 61.6, 66.5, 70.8, 74.5, 77.9], // A=5
            [11.2, 21.4, 29.9, 37.1, 43.9, 50.0, 55.6, 60.7, 65.2, 69.3, 73.0], // A=6
            [ 8.7, 17.4, 25.1, 31.9, 38.4, 44.4, 50.0, 55.2, 59.9, 64.2, 68.1], // A=7
            [ 6.6, 14.1, 21.1, 27.4, 33.5, 39.3, 44.8, 50.0, 54.8, 59.3, 63.4], // A=8
            [ 5.1, 11.4, 17.7, 23.5, 29.2, 34.8, 40.1, 45.2, 50.0, 54.6, 58.8], // A=9
            [ 3.9,  9.2, 14.8, 20.1, 25.5, 30.7, 35.8, 40.7, 45.4, 50.0, 54.3], // A=10
            [ 3.0,  7.4, 12.4, 17.2, 22.1, 27.0, 31.9, 36.6, 41.2, 45.7, 50.0], // A=11
        ];

        let exact_max_away = 11;
        let exact_post_crawford_max = 10;
        let max_away = 25;
        let mut table = vec![vec![0.5; max_away + 1]; max_away + 1];

        for a in 1..=max_away {
            for b in 1..=max_away {
                if a <= exact_max_away && b <= exact_max_away {
                    table[a][b] = core_pct[a - 1][b - 1] / 100.0;
                } else {
                    // Logistic approximation ONLY for >11-away (never labeled as exact Kazaross-XG2)
                    let diff = (b as f64) - (a as f64);
                    let sum = (a as f64) + (b as f64);
                    let z = diff / (0.85 * sum.sqrt());
                    table[a][b] = 1.0 / (1.0 + (-1.7 * z).exp());
                }
            }
        }

        let mut post_crawford = vec![0.5; max_away + 1];
        let pc_core = [0.0, 0.50, 0.750, 0.815, 0.867, 0.905, 0.933, 0.953, 0.967, 0.977, 0.984];
        for b in 1..=max_away {
            if b <= exact_post_crawford_max {
                post_crawford[b] = pc_core[b];
            } else {
                post_crawford[b] = 1.0 - 0.5 * (0.68_f64).powi((b as i32) - 1);
            }
        }

        Self {
            name: "Kazaross-XG2 (1-11 away exact)".into(),
            exact_max_away,
            exact_post_crawford_max,
            max_away,
            table,
            post_crawford,
        }
    }

    pub fn lookup(&self, away_a: u32, away_b: u32, is_post_crawford: bool) -> MetLookupResult {
        if away_a == 0 {
            return MetLookupResult {
                mwc: Some(1.0),
                status: MetLookupStatus::Exact,
                source_note: "Match already won by player A (0-away).".into(),
            };
        }
        if away_b == 0 {
            return MetLookupResult {
                mwc: Some(0.0),
                status: MetLookupStatus::Exact,
                source_note: "Match already lost by player A (opponent 0-away).".into(),
            };
        }

        let a = away_a as usize;
        let b = away_b as usize;
        if a > self.max_away || b > self.max_away {
            return MetLookupResult {
                mwc: None,
                status: MetLookupStatus::Unavailable,
                source_note: format!(
                    "Score ({}-away, {}-away) exceeds MET maximum ({}-away).",
                    a, b, self.max_away
                ),
            };
        }

        if is_post_crawford && a == 1 && b >= 2 {
            let is_exact = b <= self.exact_post_crawford_max;
            return MetLookupResult {
                mwc: Some(self.post_crawford[b]),
                status: if is_exact {
                    MetLookupStatus::Exact
                } else {
                    MetLookupStatus::Approximate
                },
                source_note: if is_exact {
                    "Kazaross-XG2 Post-Crawford exact table".into()
                } else {
                    "Post-Crawford exponential extrapolation (>10-away, Approximate)".into()
                },
            };
        }

        if is_post_crawford && b == 1 && a >= 2 {
            let is_exact = a <= self.exact_post_crawford_max;
            return MetLookupResult {
                mwc: Some(1.0 - self.post_crawford[a]),
                status: if is_exact {
                    MetLookupStatus::Exact
                } else {
                    MetLookupStatus::Approximate
                },
                source_note: if is_exact {
                    "Kazaross-XG2 Post-Crawford exact table".into()
                } else {
                    "Post-Crawford exponential extrapolation (>10-away, Approximate)".into()
                },
            };
        }

        let is_exact = a <= self.exact_max_away && b <= self.exact_max_away;
        MetLookupResult {
            mwc: Some(self.table[a][b]),
            status: if is_exact {
                MetLookupStatus::Exact
            } else {
                MetLookupStatus::Approximate
            },
            source_note: if is_exact {
                self.name.clone()
            } else {
                "Logistic approximation (>11-away, NOT Kazaross-XG2 data)".into()
            },
        }
    }

    /// Returns MWC as `Result<f64, String>`.
    /// Never returns a fabricated fallback (such as 0.5) when the score is Unavailable.
    pub fn mwc(&self, away_a: u32, away_b: u32, is_post_crawford: bool) -> Result<f64, String> {
        let res = self.lookup(away_a, away_b, is_post_crawford);
        match res.mwc {
            Some(v) => Ok(v),
            None => Err(res.source_note),
        }
    }

    /// MWC step value of 1 cube unit at `(away_a, away_b)` for EMG conversion.
    /// Propagates `Unavailable` errors without substituting dummy MWC values.
    pub fn unit_mwc(
        &self,
        away_a: u32,
        away_b: u32,
        cube_val: u32,
        is_post_crawford: bool,
    ) -> Result<f64, String> {
        let win_a = away_a.saturating_sub(cube_val);
        let win_b = away_b.saturating_sub(cube_val);
        let mwc_win = self.mwc(win_a, away_b, is_post_crawford)?;
        let mwc_lose = self.mwc(away_a, win_b, is_post_crawford)?;
        Ok(((mwc_win - mwc_lose) / 2.0).max(0.0001))
    }

    pub fn from_csv(name: String, csv_text: &str) -> Result<Self, String> {
        let mut rows: Vec<Vec<f64>> = Vec::new();
        for line in csv_text.lines() {
            let trimmed = line.trim();
            if trimmed.is_empty() || trimmed.starts_with('#') {
                continue;
            }
            let vals: Result<Vec<f64>, _> = trimmed
                .split(',')
                .map(|s| s.trim().parse::<f64>())
                .collect();
            let mut row = vals.map_err(|_| "Invalid float in custom MET CSV.".to_string())?;
            for v in &mut row {
                if *v > 1.0 {
                    *v /= 100.0;
                }
                if !v.is_finite() || *v < 0.0 || *v > 1.0 {
                    return Err("MET values must be in [0, 1] or [0, 100].".into());
                }
            }
            rows.push(row);
        }
        if rows.is_empty() || rows.iter().any(|r| r.len() != rows.len()) {
            return Err("Custom MET CSV must be a non-empty square matrix.".into());
        }
        let max_away = rows.len();
        let mut table = vec![vec![0.5; max_away + 1]; max_away + 1];
        for (i, r) in rows.iter().enumerate() {
            for (j, &v) in r.iter().enumerate() {
                table[i + 1][j + 1] = v;
            }
        }
        let post_crawford = table[1].clone();
        Ok(Self {
            name,
            exact_max_away: max_away,
            exact_post_crawford_max: max_away,
            max_away,
            table,
            post_crawford,
        })
    }
}


#[cfg(test)]
mod kazaross_xg2_score_state_tests {
    use super::*;

    #[test]
    fn exact_pre_crawford_table_is_complementary_for_every_published_score_pair() {
        let met = MatchEquityTable::kazaross_xg2();
        for away_a in 1..=11 {
            for away_b in 1..=11 {
                let forward = met.lookup(away_a, away_b, false);
                let reverse = met.lookup(away_b, away_a, false);
                assert_eq!(forward.status, MetLookupStatus::Exact);
                assert_eq!(reverse.status, MetLookupStatus::Exact);
                let sum = forward.mwc.unwrap() + reverse.mwc.unwrap();
                assert!((sum - 1.0).abs() < 1e-10, "{away_a}-away vs {away_b}-away: {sum}");
            }
        }
    }

    #[test]
    fn post_crawford_table_uses_the_leader_and_trailer_orientation() {
        let met = MatchEquityTable::kazaross_xg2();
        let leader = met.lookup(1, 2, true);
        let trailer = met.lookup(2, 1, true);
        assert_eq!(leader.status, MetLookupStatus::Exact);
        assert_eq!(trailer.status, MetLookupStatus::Exact);
        assert!((leader.mwc.unwrap() - 0.750).abs() < 1e-12);
        assert!((trailer.mwc.unwrap() - 0.250).abs() < 1e-12);

        let equal = met.lookup(1, 1, true);
        assert!((equal.mwc.unwrap() - 0.5).abs() < 1e-12);
    }

    #[test]
    fn post_crawford_exact_boundary_and_approximation_are_reported_correctly() {
        let met = MatchEquityTable::kazaross_xg2();
        assert_eq!(met.lookup(1, 10, true).status, MetLookupStatus::Exact);
        assert_eq!(met.lookup(1, 11, true).status, MetLookupStatus::Approximate);
        assert_eq!(met.lookup(11, 1, true).status, MetLookupStatus::Approximate);
    }

    #[test]
    fn unavailable_match_scores_never_fall_back_to_half() {
        let met = MatchEquityTable::kazaross_xg2();
        let result = met.lookup(26, 3, false);
        assert_eq!(result.status, MetLookupStatus::Unavailable);
        assert_eq!(result.mwc, None);
        assert!(met.mwc(26, 3, false).is_err());
    }
}
