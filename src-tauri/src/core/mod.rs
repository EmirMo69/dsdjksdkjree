pub mod board;
pub mod dice;
pub mod match_state;
pub mod movegen;
pub mod resignation_policy;
pub mod ogid;
pub mod ogxm;
pub mod xgid;

pub use board::{Board, GameOutcomeType, Player};
pub use dice::DiceRoll;
pub use match_state::{CubeDecisionContext, CubeState, GameMode, MatchState, ResignationLevel, ResignationOffer, TurnPhase, TurnRecord};
pub use resignation_policy::{choose_xg2_resignation_level, should_accept_xg2_resignation, XG2_MEANINGLESS_GAMMON_LOSS_THRESHOLD, XG2_SINGLE_RESIGN_GAMMON_WIN_THRESHOLD};
pub use movegen::{
    generate_legal_moves, validate_and_apply_step_sequence, CheckerStep, MoveSequence,
};
pub use ogid::{decode_ogid, encode_ogid};
pub use ogxm::{decode_ogxm, encode_ogxm};
pub use xgid::{decode_xgid, encode_xgid};
