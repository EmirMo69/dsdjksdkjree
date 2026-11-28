use crate::core::{Board, CheckerStep, DiceRoll, Player};
use crate::engine::{
    EngineAdapter, EngineCapabilities, EngineInfo, EvaluationResult,
};

use super::classifier::{classify_board, BoardClassification, Regime};
use super::encoder::encode_features;
use super::model::LoadedBgModel;

/// Phase 4A Inference Skeleton for the Native Neural Network.
/// Remains `is_ready = false` until all three regime models (`Race`, `Backgame`, `Contact`)
/// are loaded with valid cryptographic provenance verified against `trusted_public_key`.
/// In Phase 4A, `trusted_public_key` is `None`, so NO model can make the engine ready.
#[derive(Debug, Default)]
pub struct NativeNnSkeleton {
    race_model: Option<LoadedBgModel>,
    backgame_model: Option<LoadedBgModel>,
    contact_model: Option<LoadedBgModel>,
    trusted_public_key: Option<[u8; 32]>,
}

impl NativeNnSkeleton {
    pub fn empty() -> Self {
        Self::default()
    }

    pub fn load_model_bytes(&mut self, bytes: &[u8]) -> Result<(), String> {
        let model = LoadedBgModel::from_bytes(bytes)?;
        model.verify_operational_provenance(self.trusted_public_key.as_ref())?;
        match model.header.regime_id {
            Regime::Race => self.race_model = Some(model),
            Regime::Backgame => self.backgame_model = Some(model),
            Regime::Contact => self.contact_model = Some(model),
        }
        Ok(())
    }

    pub fn is_ready(&self) -> bool {
        let all_present = self.race_model.is_some()
            && self.backgame_model.is_some()
            && self.contact_model.is_some();
        if !all_present {
            return false;
        }
        let key = self.trusted_public_key.as_ref();
        self.race_model.as_ref().unwrap().is_trained_operational(key)
            && self.backgame_model.as_ref().unwrap().is_trained_operational(key)
            && self.contact_model.as_ref().unwrap().is_trained_operational(key)
    }

    fn model_for_regime(&self, regime: Regime) -> Option<&LoadedBgModel> {
        match regime {
            Regime::Race => self.race_model.as_ref(),
            Regime::Backgame => self.backgame_model.as_ref(),
            Regime::Contact => self.contact_model.as_ref(),
        }
    }
}

impl EngineAdapter for NativeNnSkeleton {
    fn info(&self) -> EngineInfo {
        let ready = self.is_ready();
        let version = self
            .contact_model
            .as_ref()
            .map(|m| m.header.model_version.clone());

        EngineInfo {
            capabilities: EngineCapabilities {
                engine_id: "native-nn-skeleton".into(),
                display_name: "Native Neural Engine (Phase 4A Skeleton)".into(),
                version,
                integration_kind: "native".into(),
                max_lookahead_rolls: 0, // Search/Expectiminimax is out of scope in Phase 4A
                supports_rollout: false,
                supports_bearoff_db: false,
                is_ready: ready,
            },
            executable_path: None,
            notes: if ready {
                "Phase 4A static inference skeleton ready (0-roll lookahead only).".into()
            } else {
                "Not ready: no valid trained .bgmodel weights loaded (is_ready = false).".into()
            },
        }
    }

    fn evaluate_position(
        &self,
        board: &Board,
        turn: Player,
        lookahead_rolls: u8,
    ) -> Result<EvaluationResult, String> {
        if !self.is_ready() {
            return Err("Native NN engine is not ready (is_ready = false): no valid models loaded.".into());
        }
        if lookahead_rolls > 0 {
            return Err("Multi-roll lookahead search is not implemented in Phase 4A.".into());
        }

        let regime = match classify_board(board) {
            BoardClassification::Invalid => return Err("Cannot evaluate Invalid board.".into()),
            BoardClassification::Terminal => return Err("Terminal board should be evaluated via board.outcome().".into()),
            BoardClassification::Regime(r) => r,
        };

        let model = self
            .model_for_regime(regime)
            .ok_or("Missing model for classified regime.")?;
        let features = encode_features(board, turn)?;
        let probabilities = model.predict_probabilities(&features)?;

        Ok(EvaluationResult {
            probabilities,
            engine_equity: None,
            cubeless_equity: probabilities.cubeless_money_equity(),
            lookahead_rolls: 0,
            native_ply_label: "Native 0-roll lookahead (static)".into(),
            engine_id: "native-nn-skeleton".into(),
        })
    }

    fn rank_moves(
        &self,
        _board: &Board,
        _turn: Player,
        _dice: DiceRoll,
        _lookahead_rolls: u8,
    ) -> Result<Vec<(Vec<CheckerStep>, EvaluationResult)>, String> {
        Err("Move ranking / search is outside Phase 4A scope.".into())
    }
}
