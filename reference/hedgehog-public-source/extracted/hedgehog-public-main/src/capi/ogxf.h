/*
 * ogxf.h - C99 interface to the OGX inference engine.
 *
 * Loads an OpenGammon eXtensible Format (.ogxf) model and evaluates a
 * backgammon position with it, producing the five probabilities the format is
 * built around:
 *
 *     probs[0] = P(win)                probs[3] = P(gammon loss)
 *     probs[1] = P(gammon win)         probs[4] = P(backgammon loss)
 *     probs[2] = P(backgammon win)
 *
 * Gammon probabilities include backgammons, and the win probability includes
 * gammons and backgammons, so the five are nested rather than disjoint. All are
 * from the perspective player's point of view.
 *
 * This header is C99 and declares no C++ types. The implementation behind it is
 * the same engine OGX itself evaluates with - the same loader, feature encoder,
 * expert-feature registry and forward pass - so a model that loads here returns
 * exactly what it returns in the engine, not an approximation of it. Link
 * against the shared library and no C++ runtime is needed at the call site.
 *
 * What loads: the sparse-NNUE family (encodings 0-3, one to eight hidden
 * layers, ENSR/SUBN ensembles, MXOE mixture-of-experts heads, the EXPR/EXH1
 * expert pathways) and dense-input imported models. What does not: any model
 * naming an expert feature or dense layout this build cannot compute. Those are
 * refused at load time rather than evaluated on zeros, since a quietly wrong
 * equity is worse than a failed load - call ogxf_last_error_detail() to see
 * which feature was named.
 *
 * Threading: a loaded model is read-only, so one model may be shared across
 * threads evaluating concurrently. ogxf_load and ogxf_free are not themselves
 * synchronised, and the two error-detail calls report per-thread state.
 */

#ifndef OGXF_H
#define OGXF_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(OGXF_BUILD_SHARED)
#    define OGXF_API __declspec(dllexport)
#  elif defined(OGXF_USE_SHARED)
#    define OGXF_API __declspec(dllimport)
#  else
#    define OGXF_API
#  endif
#elif defined(__GNUC__)
#  define OGXF_API __attribute__((visibility("default")))
#else
#  define OGXF_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------------- */
/* Board                                                                      */
/* ------------------------------------------------------------------------- */

#define OGXF_BLACK 0
#define OGXF_WHITE 1

/*
 * A position, in the 26-slot form the evaluator wants.
 *
 *   pips[p]   = checkers on point p (a point holds one colour at a time)
 *   colors[p] = OGXF_WHITE or OGXF_BLACK; meaningless where pips[p] == 0
 *
 * Point numbering: 0 is White's bar, 25 is Black's bar, 1-24 are the board.
 * White moves toward 24 and bears off past it, so White's home is 19-24; Black
 * moves toward 1 and bears off past it, so Black's home is 1-6.
 *
 * Borne-off counts are not stored. A side holding fewer than 15 checkers on the
 * board has borne the remainder off, which is how the feature encoder derives
 * them - so a partially borne-off position must simply omit those checkers.
 */
typedef struct {
    uint8_t pips[26];
    uint8_t colors[26];
} OgxfBoard;

/* The opening position. */
OGXF_API void ogxf_board_initial(OgxfBoard *board);

/*
 * Parse the position out of an OGID string. Only the two checker fields and the
 * colour field are read; cube, dice, score and match length are ignored.
 *
 * `on_roll`, when non-NULL, receives the side to move. Note that this is the
 * opposite of the OGID's colour field, which names the player who *reached* the
 * position.
 *
 * Returns OGXF_OK or OGXF_ERR_BAD_OGID.
 */
OGXF_API int ogxf_board_from_ogid(const char *ogid, OgxfBoard *board,
                                  int *on_roll);

/* ------------------------------------------------------------------------- */
/* Errors                                                                     */
/* ------------------------------------------------------------------------- */

enum {
    OGXF_OK = 0,
    OGXF_ERR_IO,             /* file missing, unreadable, or too large        */
    OGXF_ERR_ALLOC,          /* out of memory                                 */
    OGXF_ERR_MAGIC,          /* not an OGXF file (the legacy .bin is refused) */
    OGXF_ERR_VERSION,        /* file demands a newer reader                   */
    OGXF_ERR_CORRUPT,        /* truncated, or a chunk contradicts itself      */
    OGXF_ERR_CHECKSUM,       /* CSUM did not match the bytes it covers        */
    OGXF_ERR_MISSING_CHUNK,  /* a required chunk is absent                    */
    OGXF_ERR_BAD_WEIGHT,     /* NaN, Inf, or an absurd magnitude              */
    OGXF_ERR_UNSUPPORTED,    /* a model class this build will not run, which
                                for v1 includes a QUANTIZED model: the engine
                                evaluates those, this library does not         */
    OGXF_ERR_BAD_OGID,       /* position string would not parse               */
    OGXF_ERR_BAD_ARG         /* NULL pointer, or perspective/cube out of range */
};

/* A short description of an error code. Never NULL. */
OGXF_API const char *ogxf_strerror(int err);

/*
 * Detail on the most recent failed load on this thread: which expert feature id
 * or dense layout was refused, when the code was OGXF_ERR_UNSUPPORTED. Returns
 * an empty string when there is nothing to add. Valid until the next load on
 * the same thread.
 */
OGXF_API const char *ogxf_last_error_detail(void);

/* ------------------------------------------------------------------------- */
/* Model                                                                      */
/* ------------------------------------------------------------------------- */

typedef struct OgxfModel OgxfModel;

/*
 * Load a model from a .ogxf file. `err`, when non-NULL, receives OGXF_OK or the
 * reason for a NULL return. The CSUM chunk is verified before any weight is
 * used. Single-network files load as a one-network ensemble, so the rest of the
 * API does not care which a file was.
 */
OGXF_API OgxfModel *ogxf_load(const char *path, int *err);

/* Release a model. NULL is accepted. */
OGXF_API void ogxf_free(OgxfModel *model);

/* ------------------------------------------------------------------------- */
/* Evaluation                                                                 */
/* ------------------------------------------------------------------------- */

/* Output modes, as carried by the model (see OgxfEval::output_mode). */
#define OGXF_OUTPUT_NESTED        0  /* probs are nested conditionals         */
#define OGXF_OUTPUT_INDEPENDENT   1  /* independent, clamped monotone         */
#define OGXF_OUTPUT_RAW           2  /* independent, unclamped (imports)      */
#define OGXF_OUTPUT_SCALAR_EQUITY 3  /* probs[0] IS an equity; [1..4] are 0   */

typedef struct {
    float probs[5];
    float equity;     /* cubeless money equity in points, mode-aware        */
    int   network;    /* sub-network the router picked (0 when not routed)  */
    int   output_mode;/* one of OGXF_OUTPUT_*                                */
} OgxfEval;

/*
 * Evaluate `board` from `perspective` (OGXF_WHITE or OGXF_BLACK), writing five
 * probabilities into `probs`. For an ensemble this routes to a sub-network
 * first. Returns OGXF_OK or OGXF_ERR_BAD_ARG.
 */
OGXF_API int ogxf_eval(const OgxfModel *model, const OgxfBoard *board,
                       int perspective, float probs[5]);

/* As ogxf_eval, but also reports equity, routed sub-network and output mode. */
OGXF_API int ogxf_eval_full(const OgxfModel *model, const OgxfBoard *board,
                            int perspective, OgxfEval *out);

/* Evaluate an OGID string from the side on roll. */
OGXF_API int ogxf_eval_ogid(const OgxfModel *model, const char *ogid,
                            OgxfEval *out);

/*
 * Evaluate `count` positions in one call, writing 5 floats per position into
 * `probs` (which must hold 5 * count floats). Equivalent to calling ogxf_eval
 * in a loop; it exists so a caller crossing an FFI boundary per position - a
 * measurement harness, typically - does not pay that crossing 5000 times.
 */
OGXF_API int ogxf_eval_batch(const OgxfModel *model, const OgxfBoard *boards,
                             size_t count, int perspective, float *probs);

/*
 * The sub-network index the ensemble router picks, or 0 for a single-network
 * model. Negative on bad arguments.
 */
OGXF_API int ogxf_route(const OgxfModel *model, const OgxfBoard *board,
                        int perspective);

/*
 * Cubeless money equity in points from five nested probabilities:
 *
 *     2*win + gammon_win + bg_win - 1 - gammon_loss - bg_loss
 *
 * A convenience for callers holding a bare probs[5]; ogxf_eval_full already
 * reports this, and does so mode-aware. It carries no cube and no match score.
 */
OGXF_API float ogxf_equity(const float probs[5]);

/* ------------------------------------------------------------------------- */
/* Evaluation under a cube                                                    */
/* ------------------------------------------------------------------------- */

/*
 * Everything above this line evaluates under a CENTRED cube, and that is the
 * contract, not an omission: it is the surface the published .vectors.json
 * files reproduce, and they are cube-free. A model whose encoding carries no
 * cube block answers identically either way, which is every model published to
 * date - ask ogxf_reads_cube() rather than assuming.
 *
 * The cube is MOVER-RELATIVE: it names what the side being evaluated holds, not
 * a colour. So one board asked from both perspectives under one physical cube
 * takes OGXF_CUBE_MINE from its owner and OGXF_CUBE_THEIRS from the other side,
 * and a caller carrying one cube down to evaluations from both seats owes that
 * flip. ogxf_eval_ogid_cube() is the form that does not, because an OGID names
 * the owner absolutely and the library resolves it.
 */
#define OGXF_CUBE_CENTERED 0  /* nobody owns it; either side may double      */
#define OGXF_CUBE_MINE     1  /* the side being evaluated owns it            */
#define OGXF_CUBE_THEIRS   2  /* the other side owns it                      */

/*
 * The cube-aware result. A superset of OgxfEval in content and a SEPARATE
 * struct in layout, because growing OgxfEval would change its size under every
 * consumer that allocates one.
 *
 * `cubeful` is the network's own signed per-unit cubeful no-double equity, in
 * roughly [-3, +3]. It is not a probability, it is not folded into `equity`,
 * and it is 0 on any model that does not carry the slot - which is every model
 * published to date, so read `num_outputs` before believing a zero.
 */
typedef struct {
    float probs[5];
    float equity;      /* cubeless money equity in points, mode-aware       */
    int   network;     /* sub-network the router picked (0 when not routed) */
    int   output_mode; /* one of OGXF_OUTPUT_*                               */
    float cubeful;     /* per-unit cubeful no-double equity; 0 when absent  */
    int   num_outputs; /* stored width of the routed sub-network            */
} OgxfEvalCube;

/*
 * Does any sub-network of this model read the cube?
 *
 * Model-level on purpose: routing is per position, so a caller that would pay
 * for the cube only where it matters cannot know in advance which member
 * answers, and one cube-aware member is enough. Returns 1, 0, or a negative
 * value on a NULL model.
 */
OGXF_API int ogxf_reads_cube(const OgxfModel *model);

/*
 * As ogxf_eval_full, under `cube` (one of OGXF_CUBE_*). Returns OGXF_OK, or
 * OGXF_ERR_BAD_ARG for a NULL pointer or a cube or perspective out of range.
 */
OGXF_API int ogxf_eval_cube(const OgxfModel *model, const OgxfBoard *board,
                            int perspective, int cube, OgxfEvalCube *out);

/*
 * Evaluate an OGID string from the side on roll, under the cube the OGID
 * carries. The OGID names the cube's owner absolutely; this is where that is
 * resolved against the evaluated seat, so no caller does it twice.
 */
OGXF_API int ogxf_eval_ogid_cube(const OgxfModel *model, const char *ogid,
                                 OgxfEvalCube *out);

/*
 * Evaluate `count` positions under a cube each, writing 5 floats per position
 * into `probs` (which must hold 5 * count floats). `cubes` holds one OGXF_CUBE_*
 * per position, or is NULL for a centred cube throughout. The sixth output is
 * not reported here; a caller that wants it walks ogxf_eval_cube.
 */
OGXF_API int ogxf_eval_batch_cube(const OgxfModel *model, const OgxfBoard *boards,
                                  size_t count, int perspective,
                                  const int *cubes, float *probs);

/*
 * Parse the position AND the cube out of an OGID string. As
 * ogxf_board_from_ogid, plus `cube` receiving the ownership relative to the
 * side on roll. Either output pointer may be NULL.
 */
OGXF_API int ogxf_board_from_ogid_cube(const char *ogid, OgxfBoard *board,
                                       int *on_roll, int *cube);

/* ------------------------------------------------------------------------- */
/* Introspection                                                              */
/* ------------------------------------------------------------------------- */

typedef struct {
    int num_networks;      /* 1 for a plain model, else the ensemble size    */
    int num_router_rules;  /* ensemble routing rules                         */
    int num_router_feats;  /* expert features the router reads               */
    int input_size;        /* input width of sub-network 0                   */
    int num_hidden;        /* hidden layers of sub-network 0                 */
    int num_outputs;       /* 1, 3, 5, or 6 with the cubeful slot            */
    int output_mode;       /* OGXF_OUTPUT_* of sub-network 0                 */
} OgxfModelInfo;

OGXF_API int ogxf_model_info(const OgxfModel *model, OgxfModelInfo *info);

/* Name of sub-network `idx` ("contact", "race", ...), or NULL if out of range. */
OGXF_API const char *ogxf_network_name(const OgxfModel *model, int idx);

typedef struct {
    int input_size;
    int num_hidden;
    int hidden_sizes[8];
    int num_outputs;
    int output_mode;
    int num_expert_features;
    int expert_mode;      /* 0 none, 1 expert->hidden2, 2 expert->hidden1    */
    int num_moe_experts;  /* 0 or 1 when the sub-network carries no MoE      */
    int input_mode;       /* 0 sparse NNUE, 1 dense float input              */
} OgxfNetworkInfo;

OGXF_API int ogxf_network_info(const OgxfModel *model, int idx,
                               OgxfNetworkInfo *info);

/* Library version string, e.g. "0.1.0". */
OGXF_API const char *ogxf_version(void);

#ifdef __cplusplus
}
#endif

#endif /* OGXF_H */
