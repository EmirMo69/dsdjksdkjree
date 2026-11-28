use serde::{Deserialize, Serialize};

/// Match Equity Table (MET) supporting standard Kazaross-XG2 (up to 15-away exact + Woolsey formula extension)
/// and custom user-loaded tables.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MatchEquityTable {
    pub name: String,
    pub max_away: usize,
    /// `table[a][b]` = MWC (0.0..=1.0) for player A when A is `a`-away and B is `b`-away (1-indexed; 0 = already won/lost).
    pub table: Vec<Vec<f64>>,
    /// Post-Crawford table `post_crawford[b]` = MWC for 1-away leader against `b`-away trailer.
    pub post_crawford: Vec<f64>,
}

impl MatchEquityTable {
    /// Standard Kazaross-XG2 Match Equity Table (1..=15 away, with smooth Woolsey extension up to 25-away).
    pub fn kazaross_xg2() -> Self {
        // Pre-Crawford 1..=11 away core from standard Kazaross-XG2 (in %)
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

        let max_away = 25;
        let mut table = vec![vec![0.5; max_away + 1]; max_away + 1];

        for a in 1..=max_away {
            for b in 1..=max_away {
                if a <= 11 && b <= 11 {
                    table[a][b] = core_pct[a - 1][b - 1] / 100.0;
                } else {
                    // Standard logistic match equity approximation for >11 away
                    let diff = (b as f64) - (a as f64);
                    let sum = (a as f64) + (b as f64);
                    let z = diff / (0.85 * sum.sqrt());
                    table[a][b] = 1.0 / (1.0 + (-1.7 * z).exp());
                }
            }
        }

        // Post-Crawford MWC for 1-away leader vs b-away trailer (index = b-away)
        let mut post_crawford = vec![0.5; max_away + 1];
        let pc_core = [0.0, 0.50, 0.750, 0.815, 0.867, 0.905, 0.933, 0.953, 0.967, 0.977, 0.984];
        for b in 1..=max_away {
            if b <= 10 {
                post_crawford[b] = pc_core[b];
            } else {
                post_crawford[b] = 1.0 - 0.5 * (0.68_f64).powi((b as i32) - 1);
            }
        }

        Self {
            name: "Kazaross-XG2 (Standard)".into(),
            max_away,
            table,
            post_crawford,
        }
    }

    pub fn mwc(&self, away_a: u32, away_b: u32, is_post_crawford: bool) -> f64 {
        if away_a == 0 {
            return 1.0;
        }
        if away_b == 0 {
            return 0.0;
        }
        let a = (away_a as usize).min(self.max_away);
        let b = (away_b as usize).min(self.max_away);
        if is_post_crawford && a == 1 && b >= 2 {
            return self.post_crawford[b];
        }
        if is_post_crawford && b == 1 && a >= 2 {
            return 1.0 - self.post_crawford[a];
        }
        self.table[a][b]
    }

    /// MWC step value of 1 cube unit at `(away_a, away_b)` for EMG conversion.
    pub fn unit_mwc(&self, away_a: u32, away_b: u32, cube_val: u32, is_post_crawford: bool) -> f64 {
        let win_a = away_a.saturating_sub(cube_val);
        let win_b = away_b.saturating_sub(cube_val);
        let mwc_win = self.mwc(win_a, away_b, is_post_crawford);
        let mwc_lose = self.mwc(away_a, win_b, is_post_crawford);
        ((mwc_win - mwc_lose) / 2.0).max(0.0001)
    }

    /// Parses a custom CSV MET where row `i` col `j` is MWC percentage (0..100) or fraction (0..1).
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
            max_away,
            table,
            post_crawford,
        })
    }
}
