use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub enum Player {
    White = 0,
    Black = 1,
}

impl Player {
    pub fn opponent(self) -> Self {
        match self {
            Player::White => Player::Black,
            Player::Black => Player::White,
        }
    }

    pub fn index(self) -> usize {
        self as usize
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum GameOutcomeType {
    Normal = 1,
    Gammon = 2,
    Backgammon = 3,
}

/// Canonical board representation.
/// `points[0..24]`: index 0 is White's 1-point (Black's 24-point),
/// index 23 is White's 24-point (Black's 1-point).
/// Positive values = White checkers, Negative values = Black checkers.
#[derive(Debug, Clone, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub struct Board {
    pub points: [i8; 24],
    pub bar: [u8; 2],
    pub off: [u8; 2],
}

impl Board {
    pub fn empty() -> Self {
        Self {
            points: [0; 24],
            bar: [0, 0],
            off: [0, 0],
        }
    }

    /// Standard Backgammon starting position.
    pub fn standard() -> Self {
        let mut points = [0i8; 24];
        // White moves 24 -> 1 (indices 23 -> 0)
        points[23] = 2;  // White 24-pt
        points[12] = 5;  // White 13-pt
        points[7] = 3;   // White 8-pt
        points[5] = 5;   // White 6-pt

        // Black moves 1 -> 24 (indices 0 -> 23)
        points[0] = -2;  // Black 24-pt (White 1-pt)
        points[11] = -5; // Black 13-pt (White 12-pt)
        points[16] = -3; // Black 8-pt (White 17-pt)
        points[18] = -5; // Black 6-pt (White 19-pt)

        Self {
            points,
            bar: [0, 0],
            off: [0, 0],
        }
    }

    /// Returns checker count for `player` at player-relative point `pt` (1..=24).
    /// Positive = own checkers, 0 = empty, negative = opponent checkers.
    pub fn relative_at(&self, player: Player, pt: u8) -> i8 {
        debug_assert!((1..=24).contains(&pt));
        match player {
            Player::White => self.points[(pt - 1) as usize],
            Player::Black => -self.points[(24 - pt) as usize],
        }
    }

    /// Sets checker count at player-relative point `pt` (1..=24).
    pub fn set_relative_at(&mut self, player: Player, pt: u8, val: i8) {
        debug_assert!((1..=24).contains(&pt));
        match player {
            Player::White => self.points[(pt - 1) as usize] = val,
            Player::Black => self.points[(24 - pt) as usize] = -val,
        }
    }

    /// Total pip count for `player`.
    pub fn pip_count(&self, player: Player) -> u32 {
        let mut pips = (self.bar[player.index()] as u32) * 25;
        for pt in 1..=24u8 {
            let count = self.relative_at(player, pt);
            if count > 0 {
                pips += (count as u32) * (pt as u32);
            }
        }
        pips
    }

    /// True if all remaining checkers of `player` are in home board (points 1..=6).
    pub fn can_bear_off(&self, player: Player) -> bool {
        if self.bar[player.index()] > 0 {
            return false;
        }
        for pt in 7..=24u8 {
            if self.relative_at(player, pt) > 0 {
                return false;
            }
        }
        true
    }

    /// Highest occupied point in home board (1..=6), or 0 if none.
    pub fn highest_home_point(&self, player: Player) -> u8 {
        for pt in (1..=6u8).rev() {
            if self.relative_at(player, pt) > 0 {
                return pt;
            }
        }
        0
    }

    /// Total checkers on board + bar + off for `player`.
    pub fn total_checkers(&self, player: Player) -> u32 {
        let mut total = self.bar[player.index()] as u32 + self.off[player.index()] as u32;
        for pt in 1..=24u8 {
            let c = self.relative_at(player, pt);
            if c > 0 {
                total += c as u32;
            }
        }
        total
    }

    pub fn is_valid(&self) -> bool {
        // Negating i8::MIN in Black-relative coordinates overflows. Reject
        // this impossible checker count before total_checkers calls relative_at.
        if self.points.contains(&i8::MIN) || (self.off[0] == 15 && self.off[1] == 15) {
            return false;
        }
        self.total_checkers(Player::White) == 15 && self.total_checkers(Player::Black) == 15
    }

    pub fn is_game_over(&self) -> bool {
        self.off[0] == 15 || self.off[1] == 15
    }

    pub fn outcome(&self) -> Option<(Player, GameOutcomeType)> {
        let winner = if self.off[0] == 15 {
            Player::White
        } else if self.off[1] == 15 {
            Player::Black
        } else {
            return None;
        };

        let loser = winner.opponent();
        if self.off[loser.index()] > 0 {
            return Some((winner, GameOutcomeType::Normal));
        }

        // Loser has 0 checkers borne off: check if loser has any checker on bar or in winner's home board (points 19..=24 in loser's relative coords)
        let has_in_winner_home = self.bar[loser.index()] > 0
            || (19..=24u8).any(|pt| self.relative_at(loser, pt) > 0);

        if has_in_winner_home {
            Some((winner, GameOutcomeType::Backgammon))
        } else {
            Some((winner, GameOutcomeType::Gammon))
        }
    }
}


#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn standard_position_has_fifteen_checkers_and_equal_pip_counts() {
        let board = Board::standard();
        assert!(board.is_valid());
        assert_eq!(board.total_checkers(Player::White), 15);
        assert_eq!(board.total_checkers(Player::Black), 15);
        assert_eq!(board.pip_count(Player::White), 167);
        assert_eq!(board.pip_count(Player::Black), 167);
    }

    #[test]
    fn normal_game_result_is_detected_when_loser_has_borne_off() {
        let mut board = Board::empty();
        board.off[Player::White.index()] = 15;
        board.off[Player::Black.index()] = 1;
        board.set_relative_at(Player::Black, 1, 14);
        assert_eq!(board.outcome(), Some((Player::White, GameOutcomeType::Normal)));
    }

    #[test]
    fn gammon_requires_loser_to_have_borne_off_no_checkers() {
        let mut board = Board::empty();
        board.off[Player::White.index()] = 15;
        board.set_relative_at(Player::Black, 1, 15);
        assert_eq!(board.outcome(), Some((Player::White, GameOutcomeType::Gammon)));
    }

    #[test]
    fn backgammon_is_detected_for_bar_or_winner_home_checkers() {
        let mut on_bar = Board::empty();
        on_bar.off[Player::White.index()] = 15;
        on_bar.bar[Player::Black.index()] = 1;
        on_bar.set_relative_at(Player::Black, 1, 14);
        assert_eq!(on_bar.outcome(), Some((Player::White, GameOutcomeType::Backgammon)));

        let mut in_winner_home = Board::empty();
        in_winner_home.off[Player::White.index()] = 15;
        in_winner_home.set_relative_at(Player::Black, 19, 1);
        in_winner_home.set_relative_at(Player::Black, 1, 14);
        assert_eq!(in_winner_home.outcome(), Some((Player::White, GameOutcomeType::Backgammon)));
    }

    #[test]
    fn rejects_a_position_where_both_players_have_borne_off_all_checkers() {
        let mut board = Board::empty();
        board.off = [15, 15];

        assert!(!board.is_valid());
        assert!(board.is_game_over());
    }

    #[test]
    fn invalid_minimum_point_count_is_rejected_without_overflow() {
        let mut board = Board::empty();
        board.off[Player::White.index()] = 15;
        board.points[0] = i8::MIN;

        assert!(!board.is_valid());
    }

    #[test]
    fn unfinished_position_has_no_game_outcome() {
        let board = Board::standard();
        assert_eq!(board.outcome(), None);
        assert!(!board.is_game_over());
    }
}
