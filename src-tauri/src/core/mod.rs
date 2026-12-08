pub mod board;
pub mod dice;
pub mod match_state;
pub mod movegen;
pub mod ogid;
pub mod ogxm;
pub mod xgid;

pub use board::{Board, GameOutcomeType, Player};
pub use dice::DiceRoll;
pub use match_state::{CubeDecisionContext, CubeState, GameMode, MatchState, TurnPhase, TurnRecord};
pub use movegen::{
    generate_legal_moves, resolve_legal_move_suffix_after_prefix, validate_and_apply_step_sequence, CheckerStep, MoveSequence,
};
pub use ogid::{decode_ogid, encode_ogid};
pub use ogxm::{decode_hedgehog_ogxm_projection, decode_ogxm, encode_ogxm};
pub use xgid::{decode_xgid, encode_xgid};
