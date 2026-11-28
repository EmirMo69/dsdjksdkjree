pub mod contract;
pub mod gnubg;

pub use contract::{
    EngineAdapter, EngineCapabilities, EngineInfo, EvaluationResult, HintAnalysisResult,
    ProbabilityVector, RankedMoveEval,
};
pub use gnubg::GnuBgAdapter;
