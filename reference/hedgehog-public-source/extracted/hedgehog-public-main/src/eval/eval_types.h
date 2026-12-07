// eval_types.h - Evaluation result types
#ifndef EVAL_TYPES_H
#define EVAL_TYPES_H

// Named output-mode constants — shared between C and C++ translation units.
// Used to tag EvalResult so equity helpers know whether to apply the
// nested-probability formula or short-circuit to a scalar equity.
//
//   NESTED        — conditional probs: gwin=P(g|win)·win, bgwin=P(bg|gwin)·gwin, ...
//   INDEPENDENT   — independent probs, clamped to satisfy invariants
//   RAW           — pass-through 5 sigmoids (imported nets; may violate invariants)
//   SCALAR_EQUITY — single linear scalar in win[0]; equity = win[0]
#define NN_OUTPUT_MODE_NESTED        0
#define NN_OUTPUT_MODE_INDEPENDENT   1
#define NN_OUTPUT_MODE_RAW           2
#define NN_OUTPUT_MODE_SCALAR_EQUITY 3

// Evaluation result using NESTED probability representation by default.
//
// For NESTED / INDEPENDENT / RAW modes the five floats are probabilities;
// gammon probabilities INCLUDE backgammon (conditional / nested), and:
//   bg_win <= gammon_win <= win
//   bg_loss <= gammon_loss <= (1 - win)
//
// For SCALAR_EQUITY (equity-mode networks) only `win` carries a value:
// it holds a per-unit equity scalar (linear output, roughly in [-3, +3]).
// The other four fields are zero and the `output_mode` tag below tells
// eval_equity() / eval_equity_match() / cubeful_equity_* to return `win`
// directly rather than applying the nested-probability equity formula.
// `cubeful` is the network's own signed per-unit CUBEFUL equity, not a
// probability: roughly [-3, +3], zero on every network that does not carry the
// slot. It is deliberately NOT consumed by eval_equity() or any of the equity
// helpers in equity.h - see the note there. Every float must precede
// output_mode; tests/test_mwc_currency.cpp derives its slot count from that.
typedef struct {
    float win;           // P(any win) — or scalar equity if SCALAR_EQUITY
    float gammon_win;    // P(gammon win) — includes backgammon
    float bg_win;        // P(backgammon win)
    float gammon_loss;   // P(gammon loss) — includes backgammon
    float bg_loss;       // P(backgammon loss)
    float cubeful;       // signed per-unit cubeful equity (0 when absent)
    unsigned char output_mode;  // NN_OUTPUT_MODE_* (default 0 = NESTED)
} EvalResult;

// The FIVE-wide bridge, kept at five on purpose: its ~49 callers hand it a
// five-probability vector and have no sixth value to give. It must zero
// `cubeful` explicitly - without that every one of those callers would ship
// whatever the stack held as a cubeful equity.
static inline EvalResult eval_result_from_output(const float output[5]) {
    EvalResult r;
    r.win = output[0];
    r.gammon_win = output[1];
    r.bg_win = output[2];
    r.gammon_loss = output[3];
    r.bg_loss = output[4];
    r.cubeful = 0.0f;
    r.output_mode = NN_OUTPUT_MODE_NESTED;
    return r;
}

// Variant that propagates the network's output_mode so downstream equity
// helpers can short-circuit on SCALAR_EQUITY (equity-mode models).
// Pass `nn->output_mode` from a populated NNEvalNetwork.
static inline EvalResult eval_result_from_output_with_mode(const float output[5], unsigned char output_mode) {
    EvalResult r = eval_result_from_output(output);
    r.output_mode = output_mode;
    return r;
}

// The SIX-wide siblings, for a caller holding a full output vector from a
// network that declares the cubeful slot. A five-wide caller keeps the pair
// above and keeps its zero.
static inline EvalResult eval_result_from_output_wide(const float output[6]) {
    EvalResult r = eval_result_from_output(output);
    r.cubeful = output[5];
    return r;
}

static inline EvalResult eval_result_from_output_wide_with_mode(const float output[6],
                                                                unsigned char output_mode) {
    EvalResult r = eval_result_from_output_wide(output);
    r.output_mode = output_mode;
    return r;
}

#endif
