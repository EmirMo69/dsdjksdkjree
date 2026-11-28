use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};

use crate::engine::ProbabilityVector;
use super::classifier::Regime;
use super::encoder::{FEATURE_DIM, FEATURE_SCHEMA_VERSION};

pub const BGMODEL_MAGIC: &[u8; 8] = b"BGMODEL1";
pub const SUPPORTED_FORMAT_VERSION: &str = "1.0";
pub const MODEL_OUTPUT_DIM: usize = 6;
pub const MAX_LAYER_DIM: usize = 2048;
pub const MAX_TOTAL_PARAMS: usize = 10_000_000;
pub const MIN_OPERATIONAL_WEIGHT_L2: f32 = 1e-4;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum Activation {
    Linear,
    ReLU,
    SiLU,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum ModelRole {
    TestSynthetic,
    TrainedOperational,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ModelProvenance {
    pub training_run_id: String,
    pub dataset_id: String,
    pub training_games: u64,
    pub validation_ece: f64,
    pub declared_weight_l2_norm: f32,
    /// Cryptographic signature over canonical model digest + provenance (required in Phase 4B+).
    pub signature_hex: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct LayerSpec {
    pub in_dim: usize,
    pub out_dim: usize,
    pub activation: Activation,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct BgModelHeader {
    pub format_version: String,
    pub model_version: String,
    pub feature_schema_version: String,
    pub model_role: ModelRole,
    pub provenance: Option<ModelProvenance>,
    pub regime_id: Regime,
    pub layer_spec: Vec<LayerSpec>,
    pub mean_opt: Option<Vec<f32>>,
    pub scale_opt: Option<Vec<f32>>,
    pub temperature: f32,
}

#[derive(Debug, Clone)]
struct LoadedLayer {
    spec: LayerSpec,
    weights: Vec<f32>, // row-major [out_dim * in_dim]
    bias: Vec<f32>,    // [out_dim]
}

#[derive(Debug, Clone)]
pub struct LoadedBgModel {
    pub header: BgModelHeader,
    layers: Vec<LoadedLayer>,
    actual_weight_l2_norm: f32,
}

impl LoadedBgModel {
    /// Parses and validates a `.bgmodel` binary payload:
    /// `[8B magic "BGMODEL1"][32B sha256_payload][4B header_len u32 LE][header_json][tensor_bytes f32 LE]`
    /// where `sha256_payload` is computed over `[header_len || header_json || tensor_bytes]`.
    pub fn from_bytes(bytes: &[u8]) -> Result<Self, String> {
        if bytes.len() < 8 + 32 + 4 {
            return Err("Invalid .bgmodel: file too short.".into());
        }
        if &bytes[0..8] != BGMODEL_MAGIC {
            return Err("Invalid .bgmodel: bad magic header.".into());
        }

        let expected_sha = &bytes[8..40];
        let payload = &bytes[40..];
        let mut hasher = Sha256::new();
        hasher.update(payload);
        let actual_sha = hasher.finalize();
        if actual_sha.as_slice() != expected_sha {
            return Err("Invalid .bgmodel: SHA-256 checksum mismatch.".into());
        }

        let header_len = u32::from_le_bytes(
            payload[0..4]
                .try_into()
                .map_err(|_| "Failed to read header_len")?,
        ) as usize;
        if payload.len() < 4 + header_len {
            return Err("Invalid .bgmodel: truncated header JSON.".into());
        }

        let header: BgModelHeader = serde_json::from_slice(&payload[4..4 + header_len])
            .map_err(|e| format!("Invalid .bgmodel header JSON: {}", e))?;

        if header.format_version != SUPPORTED_FORMAT_VERSION {
            return Err(format!(
                "Unsupported .bgmodel format_version: expected '{}', got '{}'.",
                SUPPORTED_FORMAT_VERSION, header.format_version
            ));
        }
        if header.feature_schema_version != FEATURE_SCHEMA_VERSION {
            return Err(format!(
                "Incompatible feature_schema_version: expected '{}', got '{}'.",
                FEATURE_SCHEMA_VERSION, header.feature_schema_version
            ));
        }
        if !header.temperature.is_finite() || header.temperature <= 0.0 {
            return Err("Invalid .bgmodel: temperature must be finite and > 0.".into());
        }
        if header.layer_spec.is_empty() {
            return Err("Invalid .bgmodel: layer_spec cannot be empty.".into());
        }

        for spec in &header.layer_spec {
            if spec.in_dim == 0 || spec.out_dim == 0 {
                return Err("Invalid .bgmodel: layer dimensions must be > 0.".into());
            }
            if spec.in_dim > MAX_LAYER_DIM || spec.out_dim > MAX_LAYER_DIM {
                return Err(format!(
                    "Invalid .bgmodel: layer dimension exceeds MAX_LAYER_DIM ({}).",
                    MAX_LAYER_DIM
                ));
            }
        }

        if header.layer_spec.first().unwrap().in_dim != FEATURE_DIM {
            return Err(format!(
                "Invalid .bgmodel: first layer in_dim must be {}, got {}.",
                FEATURE_DIM,
                header.layer_spec.first().unwrap().in_dim
            ));
        }
        let last_layer = header.layer_spec.last().unwrap();
        if last_layer.out_dim != MODEL_OUTPUT_DIM {
            return Err(format!(
                "Invalid .bgmodel: final layer out_dim must be {}, got {}.",
                MODEL_OUTPUT_DIM, last_layer.out_dim
            ));
        }
        if last_layer.activation != Activation::Linear {
            return Err("Invalid .bgmodel: final output layer activation must be Linear (raw logits).".into());
        }
        for pair in header.layer_spec.windows(2) {
            if pair[0].out_dim != pair[1].in_dim {
                return Err("Invalid .bgmodel: layer dimension mismatch between consecutive layers.".into());
            }
        }

        if let Some(ref m) = header.mean_opt {
            if m.len() != FEATURE_DIM || m.iter().any(|&v| !v.is_finite()) {
                return Err("Invalid .bgmodel: mean_opt length or finiteness invalid.".into());
            }
        }
        if let Some(ref s) = header.scale_opt {
            if s.len() != FEATURE_DIM || s.iter().any(|&v| !v.is_finite() || v <= 0.0) {
                return Err("Invalid .bgmodel: invalid scale_opt.".into());
            }
        }

        // Overflow-safe parameter count calculation
        let mut expected_floats: usize = 0;
        for spec in &header.layer_spec {
            let w_count = spec
                .in_dim
                .checked_mul(spec.out_dim)
                .ok_or("Invalid .bgmodel: weight count overflow.")?;
            let layer_count = w_count
                .checked_add(spec.out_dim)
                .ok_or("Invalid .bgmodel: layer parameter count overflow.")?;
            expected_floats = expected_floats
                .checked_add(layer_count)
                .ok_or("Invalid .bgmodel: total parameter count overflow.")?;
        }
        if expected_floats > MAX_TOTAL_PARAMS {
            return Err(format!(
                "Invalid .bgmodel: total parameters ({}) exceed MAX_TOTAL_PARAMS ({}).",
                expected_floats, MAX_TOTAL_PARAMS
            ));
        }
        let expected_bytes = expected_floats
            .checked_mul(4)
            .ok_or("Invalid .bgmodel: byte size overflow.")?;

        let tensor_bytes = &payload[4 + header_len..];
        if tensor_bytes.len() != expected_bytes {
            return Err(format!(
                "Invalid .bgmodel: expected {} tensor bytes, got {} (truncated or trailing data).",
                expected_bytes,
                tensor_bytes.len()
            ));
        }

        let mut offset = 0usize;
        let mut layers = Vec::with_capacity(header.layer_spec.len());
        let mut weight_sq_sum: f64 = 0.0;
        for spec in &header.layer_spec {
            let w_len = spec.in_dim * spec.out_dim;
            let mut weights = Vec::with_capacity(w_len);
            for _ in 0..w_len {
                let f = f32::from_le_bytes(tensor_bytes[offset..offset + 4].try_into().unwrap());
                if !f.is_finite() {
                    return Err("Invalid .bgmodel: non-finite weight detected.".into());
                }
                weight_sq_sum += (f as f64) * (f as f64);
                weights.push(f);
                offset += 4;
            }
            let mut bias = Vec::with_capacity(spec.out_dim);
            for _ in 0..spec.out_dim {
                let f = f32::from_le_bytes(tensor_bytes[offset..offset + 4].try_into().unwrap());
                if !f.is_finite() {
                    return Err("Invalid .bgmodel: non-finite bias detected.".into());
                }
                bias.push(f);
                offset += 4;
            }
            layers.push(LoadedLayer {
                spec: spec.clone(),
                weights,
                bias,
            });
        }

        let actual_weight_l2_norm = weight_sq_sum.sqrt() as f32;
        let model = Self {
            header,
            layers,
            actual_weight_l2_norm,
        };

        Ok(model)
    }

    /// Validates structural provenance AND requires an externally provisioned trusted public key.
    /// In Phase 4A, `trusted_public_key` is `None`, so NO model can pass as operational.
    pub fn verify_operational_provenance(
        &self,
        trusted_public_key: Option<&[u8; 32]>,
    ) -> Result<(), String> {
        if self.header.model_role != ModelRole::TrainedOperational {
            return Err("Model is not marked TrainedOperational.".into());
        }
        let prov = self
            .header
            .provenance
            .as_ref()
            .ok_or("TrainedOperational model is missing ModelProvenance.")?;

        if prov.training_run_id.trim().is_empty() || prov.dataset_id.trim().is_empty() {
            return Err("TrainedOperational provenance has empty training_run_id or dataset_id.".into());
        }
        if prov.training_games == 0 {
            return Err("TrainedOperational provenance must have training_games > 0.".into());
        }
        if !prov.validation_ece.is_finite() || prov.validation_ece <= 0.0 || prov.validation_ece > 0.25 {
            return Err("TrainedOperational provenance validation_ece out of valid range (0, 0.25].".into());
        }
        if self.actual_weight_l2_norm <= MIN_OPERATIONAL_WEIGHT_L2 {
            return Err("TrainedOperational model rejected: near-zero weights detected.".into());
        }
        if !prov.declared_weight_l2_norm.is_finite()
            || (prov.declared_weight_l2_norm - self.actual_weight_l2_norm).abs() > 1e-2
        {
            return Err("TrainedOperational provenance declared_weight_l2_norm mismatch.".into());
        }

        // Independent trust gate: self-declared provenance & SHA-256 are never sufficient.
        let _pub_key = trusted_public_key.ok_or_else(|| {
            "Operational model rejected: no trusted signing key provisioned (trust gate locked in Phase 4A)."
                .to_string()
        })?;
        let sig = prov
            .signature_hex
            .as_deref()
            .filter(|s| !s.trim().is_empty())
            .ok_or("Operational model rejected: missing cryptographic signature_hex.")?;
        let _ = sig;
        Err("Cryptographic signature verification not yet enabled in Phase 4A.".into())
    }

    pub fn is_trained_operational(&self, trusted_public_key: Option<&[u8; 32]>) -> bool {
        self.verify_operational_provenance(trusted_public_key).is_ok()
    }

    pub fn forward_logits(&self, input: &[f32; FEATURE_DIM]) -> Result<[f32; MODEL_OUTPUT_DIM], String> {
        let mut cur: Vec<f32> = input.to_vec();
        if let Some(ref mean) = self.header.mean_opt {
            for (x, &m) in cur.iter_mut().zip(mean.iter()) {
                *x -= m;
            }
        }
        if let Some(ref scale) = self.header.scale_opt {
            for (x, &s) in cur.iter_mut().zip(scale.iter()) {
                *x /= s;
            }
        }

        for layer in &self.layers {
            let mut next = vec![0.0f32; layer.spec.out_dim];
            for (o, out_val) in next.iter_mut().enumerate() {
                let row_start = o * layer.spec.in_dim;
                let mut acc = layer.bias[o];
                for i in 0..layer.spec.in_dim {
                    acc += layer.weights[row_start + i] * cur[i];
                }
                *out_val = match layer.spec.activation {
                    Activation::Linear => acc,
                    Activation::ReLU => acc.max(0.0),
                    Activation::SiLU => acc / (1.0 + (-acc).exp()),
                };
            }
            cur = next;
        }

        cur.try_into()
            .map_err(|_| "Unexpected output dimension in forward_logits.".into())
    }

    /// Applies `Softmax(logits / temperature)` and converts the 6 disjoint outcomes
    /// into the validated 5-element `ProbabilityVector`.
    pub fn predict_probabilities(
        &self,
        input: &[f32; FEATURE_DIM],
    ) -> Result<ProbabilityVector, String> {
        let logits = self.forward_logits(input)?;
        let t = self.header.temperature as f64;
        let scaled: Vec<f64> = logits.iter().map(|&z| (z as f64) / t).collect();
        let max_z = scaled.iter().cloned().fold(f64::NEG_INFINITY, f64::max);
        let exps: Vec<f64> = scaled.iter().map(|&z| (z - max_z).exp()).collect();
        let sum_exp: f64 = exps.iter().sum();
        if !sum_exp.is_finite() || sum_exp <= 0.0 {
            return Err("Softmax numerical overflow/underflow.".into());
        }
        let q: Vec<f64> = exps.iter().map(|&e| e / sum_exp).collect();

        let pv = ProbabilityVector {
            p0_win: (q[0] + q[1] + q[2]).clamp(0.0, 1.0),
            p1_win_gammon: (q[1] + q[2]).clamp(0.0, 1.0),
            p2_win_bg: q[2].clamp(0.0, 1.0),
            p3_lose_gammon: (q[4] + q[5]).clamp(0.0, 1.0),
            p4_lose_bg: q[5].clamp(0.0, 1.0),
        };
        pv.validate()?;
        Ok(pv)
    }

    pub fn serialize_bytes(header: &BgModelHeader, tensor_floats: &[f32]) -> Result<Vec<u8>, String> {
        let header_json = serde_json::to_vec(header)
            .map_err(|e| format!("Failed to serialize BgModelHeader: {}", e))?;
        let header_len = (header_json.len() as u32).to_le_bytes();

        let mut payload = Vec::with_capacity(4 + header_json.len() + tensor_floats.len() * 4);
        payload.extend_from_slice(&header_len);
        payload.extend_from_slice(&header_json);
        for &f in tensor_floats {
            payload.extend_from_slice(&f.to_le_bytes());
        }

        let mut hasher = Sha256::new();
        hasher.update(&payload);
        let sha = hasher.finalize();

        let mut out = Vec::with_capacity(8 + 32 + payload.len());
        out.extend_from_slice(BGMODEL_MAGIC);
        out.extend_from_slice(&sha);
        out.extend_from_slice(&payload);
        Ok(out)
    }
}
