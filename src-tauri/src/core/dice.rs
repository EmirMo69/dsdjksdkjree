use rand::Rng;
use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
pub struct DiceRoll {
    pub d1: u8,
    pub d2: u8,
}

impl DiceRoll {
    pub fn new(d1: u8, d2: u8) -> Result<Self, String> {
        if !(1..=6).contains(&d1) || !(1..=6).contains(&d2) {
            return Err(format!("Invalid dice values: ({}, {})", d1, d2));
        }
        Ok(Self { d1, d2 })
    }

    pub fn roll_random() -> Self {
        let mut rng = rand::thread_rng();
        Self {
            d1: rng.gen_range(1..=6),
            d2: rng.gen_range(1..=6),
        }
    }

    pub fn is_double(self) -> bool {
        self.d1 == self.d2
    }

    pub fn pips(self) -> Vec<u8> {
        if self.d1 == self.d2 {
            vec![self.d1; 4]
        } else {
            vec![self.d1, self.d2]
        }
    }
}
