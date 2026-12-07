#ifndef NN_CONSTANTS_HPP
#define NN_CONSTANTS_HPP

#include <cmath>
#include <cstdint>
#include "../eval/eval_types.h"  // for NN_OUTPUT_MODE_* and EvalResult tag
#include "dense_chain.hpp"       // for PiecewiseLut

// Constants for float32 NN training and evaluation.

namespace ogx {
namespace nn {

// Global gradient norm clipping threshold for TD learning stability
// Unlike per-parameter clipping, global norm clipping preserves gradient direction
// while controlling total magnitude. This is crucial for TD learning where gradients
// are correlated across outputs (win/gammon/backgammon probabilities).
// Typical gradient norms are O(sqrt(num_params)): for a 2048x512 network with ~1M
// parameters, normal norms are ~50-100. Value of 5.0 provides emergency clipping
// for gradient explosions without interfering with normal training.
constexpr float MAX_GRAD_NORM = 5.0f;

// Legacy per-parameter clipping (kept for reference, no longer used in optimizer)
constexpr float GRADIENT_CLIP = 2.0f;

// Logit clipping for sigmoid stability (keeps outputs in [~4.5e-5, ~1-4.5e-5])
constexpr float LOGIT_CLIP = 10.0f;

// Clipped ReLU activation cap
// Bounds hidden layer activations to [0, ACTIVATION_CAP] for:
// 1. Numerical stability (prevents accumulator explosion)
// 2. Better quantization properties (bounded range maps well to int8/int16)
// 3. Consistent with Stockfish NNUE approach
// Note: cap=6.0 matches logit clipping and allows aggressive early LR without saturation
constexpr float ACTIVATION_CAP = 6.0f;

// ============================================================================
// Shared Activation Functions (DRY)
// ============================================================================

// Clipped ReLU activation: clamp to [0, ACTIVATION_CAP]
inline float clipped_relu(float x) {
    return (x > 0.0f) ? ((x < ACTIVATION_CAP) ? x : ACTIVATION_CAP) : 0.0f;
}

// Clipped ReLU derivative for backpropagation
// Returns 1 if 0 < x < ACTIVATION_CAP, else 0
inline float d_clipped_relu(float x) {
    return (x > 0.0f && x < ACTIVATION_CAP) ? 1.0f : 0.0f;
}

// Standard sigmoid activation
inline float sigmoid(float x) {
    return 1.0f / (1.0f + expf(-x));
}

// Evaluate a piecewise-linear LUT at x. Saturates to left_sat / right_sat
// outside the encoded range. Uses uniform x_step for O(1) lookup when set;
// falls back to binary search otherwise.
inline float piecewise_lut_eval(const PiecewiseLut& lut, float x) {
    const size_t n = lut.x_starts.size();
    if (n == 0) return 0.0f;
    if (x < lut.x_starts[0]) return lut.left_sat;
    if (lut.x_step > 0.0f) {
        size_t idx = (size_t)((x - lut.x_starts[0]) / lut.x_step);
        if (idx >= n) return lut.right_sat;
        return lut.slopes[idx] * x + lut.intercepts[idx];
    }
    // Binary search for non-uniform LUT.
    size_t lo = 0, hi = n;
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) >> 1;
        if (lut.x_starts[mid] <= x) lo = mid;
        else                        hi = mid;
    }
    return lut.slopes[lo] * x + lut.intercepts[lo];
}

// Clip logit to [-LOGIT_CLIP, LOGIT_CLIP] for numerical stability
inline float clip_logit(float x) {
    if (x > LOGIT_CLIP) return LOGIT_CLIP;
    if (x < -LOGIT_CLIP) return -LOGIT_CLIP;
    return x;
}

// Sigmoid with logit clipping for numerical stability
inline float sigmoid_clipped(float x) {
    return sigmoid(clip_logit(x));
}

// Activation codes (mirror NN_ACT_* in nn_eval.hpp / ogx::nn::format::Activation)
//   0 CLIPPED_RELU, 1 RELU, 2 SIGMOID, 3 TANH, 4 LINEAR, 5 LEAKY_RELU
//
// Apply a hidden-layer activation function (scalar).
// NN_ACT_SIGMOID = raw sigmoid (matches the format spec).
// `lut` is optional; consulted only when mode == NN_ACT_PIECEWISE_LINEAR (=6).
// Pass nullptr when no LUT is available; the LUT path then degrades to expf
// sigmoid as a safe default (catches mis-encoded models early).
inline float apply_hidden_act_scalar(unsigned char mode, float x,
                                     const PiecewiseLut* lut = nullptr) {
    switch (mode) {
        case 1:  return (x > 0.0f) ? x : 0.0f;                              // RELU
        case 2:  return sigmoid(x);                                          // SIGMOID (raw)
        case 3:  return tanhf(x);                                            // TANH
        case 4:  return x;                                                   // LINEAR
        case 5:  return (x > 0.0f) ? x : 0.01f * x;                          // LEAKY_RELU
        case 6:  return lut ? piecewise_lut_eval(*lut, x) : sigmoid(x);      // LUT (degrades to sigmoid)
        case 0:                                                              // CLIPPED_RELU
        default: return clipped_relu(x);
    }
}

// Derivative of the hidden-layer activation w.r.t. its PRE-activation input.
// Mirrors apply_hidden_act_scalar() mode-for-mode so the backward pass can
// honor nn->hidden_activation. Takes the pre-activation value (the cached
// hidden[] entry is stored pre-activation), matching d_clipped_relu's contract.
// Function-preserving: mode 0 (CLIPPED_RELU) returns exactly d_clipped_relu(x).
// `lut` is consulted only for mode 6 (PIECEWISE_LINEAR).
inline float d_hidden_act(unsigned char mode, float x,
                          const PiecewiseLut* lut = nullptr) {
    switch (mode) {
        case 1:  return (x > 0.0f) ? 1.0f : 0.0f;                            // RELU
        case 2: {                                                            // SIGMOID (raw)
            float s = sigmoid(x);
            return s * (1.0f - s);
        }
        case 3: {                                                            // TANH
            float t = tanhf(x);
            return 1.0f - t * t;
        }
        case 4:  return 1.0f;                                                // LINEAR
        case 5:  return (x > 0.0f) ? 1.0f : 0.01f;                           // LEAKY_RELU
        case 6: {                                                            // LUT: local slope
            if (!lut) { float s = sigmoid(x); return s * (1.0f - s); }
            const size_t n = lut->x_starts.size();
            if (n == 0 || x < lut->x_starts[0]) return 0.0f;
            if (lut->x_step > 0.0f) {
                size_t idx = (size_t)((x - lut->x_starts[0]) / lut->x_step);
                if (idx >= n) return 0.0f;
                return lut->slopes[idx];
            }
            size_t lo = 0, hi = n;
            while (lo + 1 < hi) {
                size_t mid = (lo + hi) >> 1;
                if (lut->x_starts[mid] <= x) lo = mid; else hi = mid;
            }
            return lut->slopes[lo];
        }
        case 0:                                                              // CLIPPED_RELU
        default: return d_clipped_relu(x);
    }
}

// Apply an output-layer activation function (scalar).
// NN_ACT_SIGMOID maps to sigmoid_clipped to preserve OGX's historical
// numerically-stable output behaviour for existing models; the clip is a no-op
// for non-saturated logits, so imported networks match within tolerance.
// `lut` is optional; consulted only when mode == NN_ACT_PIECEWISE_LINEAR.
inline float apply_output_act_scalar(unsigned char mode, float x,
                                     const PiecewiseLut* lut = nullptr) {
    switch (mode) {
        case 1:  return (x > 0.0f) ? x : 0.0f;                              // RELU
        case 0:  return clipped_relu(x);                                     // CLIPPED_RELU
        case 3:  return tanhf(x);                                            // TANH
        case 4:  return x;                                                   // LINEAR
        case 6:  return lut ? piecewise_lut_eval(*lut, x) : sigmoid_clipped(x);  // LUT
        case 2:                                                              // SIGMOID
        default: return sigmoid_clipped(x);
    }
}

// Derivative of an output-layer activation, expressed in terms of the
// activation's own OUTPUT value r rather than its input. The backward pass
// keeps r[] and not the logits, which is why this is the shape the trainer
// needs; every case below is differentiable from r alone.
//
//   SIGMOID       r * (1 - r), the historical hardcoded expression
//   LINEAR        1
//   TANH          1 - r^2
//   RELU          1 above zero
//   CLIPPED_RELU  1 strictly inside the clip, 0 at either bound
//   LUT           takes the sigmoid derivative: the LUT reproduces a sigmoid
//                 curve, and the trainer cannot produce a LUT network anyway.
inline float d_output_act_from_value(unsigned char mode, float r) {
    switch (mode) {
        case 1:  return (r > 0.0f) ? 1.0f : 0.0f;                            // RELU
        case 0:  return (r > 0.0f && r < ACTIVATION_CAP) ? 1.0f : 0.0f;      // CLIPPED_RELU
        case 3:  return 1.0f - r * r;                                        // TANH
        case 4:  return 1.0f;                                                // LINEAR
        case 2:                                                              // SIGMOID
        default: return r * (1.0f - r);
    }
}

// Clip gradient to prevent explosion
inline float clip_gradient(float g) {
    if (g > GRADIENT_CLIP) return GRADIENT_CLIP;
    if (g < -GRADIENT_CLIP) return -GRADIENT_CLIP;
    return g;
}

// ============================================================================
// Probability Conversion (DRY)
// ============================================================================

// Convert raw NN outputs (conditional probabilities) to final probabilities
// Raw outputs: r[0]=P(win), r[1]=P(gammon|win), r[2]=P(bg|gwin),
//              r[3]=P(gammon|loss), r[4]=P(bg|gloss)
// Final outputs: p[0]=P(win), p[1]=P(gwin), p[2]=P(bgwin),
//                p[3]=P(gloss), p[4]=P(bgloss)
// This architecturally enforces: gwin<=win, bgwin<=gwin, gloss<=1-win, bgloss<=gloss
inline void compute_final_probs(const float* raw, float* final_probs) {
    float win = raw[0];
    float loss = 1.0f - win;
    final_probs[0] = win;
    final_probs[1] = win * raw[1];
    final_probs[2] = final_probs[1] * raw[2];
    final_probs[3] = loss * raw[3];
    final_probs[4] = final_probs[3] * raw[4];
    // The cubeful slot is a PASS-THROUGH and never a product term: it is a
    // signed equity, not a conditional probability, so the nested structure
    // above has nothing to say about it. Written here rather than left to the
    // caller because every destination is a `float output[NN_OUTPUT_SIZE]`
    // declared WITHOUT an initialiser - an unwritten slot 5 is stack garbage
    // that reads as a plausible equity.
    final_probs[5] = raw[5];
}

// Independent output mode: raw outputs ARE the final probabilities (no product structure).
// Clamp during inference to enforce gwin<=win, bgwin<=gwin, gloss<=1-win, bgloss<=gloss.
inline void compute_final_probs_independent(const float* raw, float* final_probs) {
    float win = raw[0];
    float loss = 1.0f - win;
    final_probs[0] = win;
    final_probs[1] = (raw[1] < win) ? raw[1] : win;               // gwin <= win
    final_probs[2] = (raw[2] < final_probs[1]) ? raw[2] : final_probs[1];  // bgwin <= gwin
    final_probs[3] = (raw[3] < loss) ? raw[3] : loss;             // gloss <= loss
    final_probs[4] = (raw[4] < final_probs[3]) ? raw[4] : final_probs[3];  // bgloss <= gloss
    final_probs[5] = raw[5];   // signed equity: no clamp, no invariant to enforce
}

// Raw mode: pass sigmoid outputs through unchanged. Used for imported
// networks whose 5 outputs are truly independent and may
// violate the gwin<=win / bgwin<=gwin / etc. invariants that the
// "independent" mode clamps.
inline void compute_final_probs_raw(const float* raw, float* final_probs) {
    final_probs[0] = raw[0];
    final_probs[1] = raw[1];
    final_probs[2] = raw[2];
    final_probs[3] = raw[3];
    final_probs[4] = raw[4];
    final_probs[5] = raw[5];
}

// Scalar-equity mode: raw[0] is a per-unit equity scalar (linear output),
// the remaining four slots are zero. Used by equity-mode networks.
// Downstream equity helpers detect
// this mode via the carried output_mode tag and return raw[0] unchanged
// instead of applying the 2*win + ... nested-probability formula.
inline void compute_final_probs_scalar_equity(const float* raw, float* final_probs) {
    final_probs[0] = raw[0];
    final_probs[1] = 0.0f;
    final_probs[2] = 0.0f;
    final_probs[3] = 0.0f;
    final_probs[4] = 0.0f;
    // Zero, not raw[5]: a scalar-equity network carries its whole value in
    // raw[0] and has no cubeful head, so there is nothing to pass through.
    final_probs[5] = 0.0f;
}

// Named output-mode constants — see NN_OUTPUT_MODE_* in eval_types.h
// (defined there so both C and C++ translation units can reference them).

// Dispatch based on output_mode.
inline void compute_final_probs_dispatch(const float* raw, float* final_probs, uint8_t output_mode) {
    if (output_mode == NN_OUTPUT_MODE_INDEPENDENT) {
        compute_final_probs_independent(raw, final_probs);
    } else if (output_mode == NN_OUTPUT_MODE_RAW) {
        compute_final_probs_raw(raw, final_probs);
    } else if (output_mode == NN_OUTPUT_MODE_SCALAR_EQUITY) {
        compute_final_probs_scalar_equity(raw, final_probs);
    } else {
        compute_final_probs(raw, final_probs);
    }
}

}  // namespace nn
}  // namespace ogx

#endif  // NN_CONSTANTS_HPP
