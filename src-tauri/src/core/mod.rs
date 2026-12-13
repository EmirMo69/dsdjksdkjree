pub mod board;
pub mod clock;
pub mod dice;
pub mod match_state;
pub mod movegen;
pub mod ogid;
pub mod ogxm;
pub mod resignation_policy;
pub mod xgid;

pub use board::{Board, GameOutcomeType, Player};
pub use dice::DiceRoll;
pub use clock::{ClockConfig, ClockMode, ClockState, TimeoutRule};
pub use match_state::{CubeDecisionContext, CubeState, GameMode, MatchState, ResignationLevel, ResignationOffer, TurnPhase, TurnRecord};
pub use movegen::{
    generate_legal_moves, is_valid_partial_step_sequence, validate_and_apply_step_sequence, CheckerStep, MoveSequence,
};
pub use ogid::{decode_ogid, encode_ogid};
pub use ogxm::{decode_ogxm, encode_ogxm};
pub use xgid::{decode_xgid, encode_xgid};
pub use resignation_policy::{choose_xg2_resignation_level, is_resignation_decline_action, should_accept_xg2_resignation};
