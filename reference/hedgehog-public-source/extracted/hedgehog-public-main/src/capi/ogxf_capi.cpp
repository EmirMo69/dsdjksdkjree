/*
 * ogxf_capi.cpp - the C99 surface declared in ogxf.h, over the OGX engine.
 *
 * Everything here is glue: argument checking, board conversion, and mapping the
 * engine's IOResult onto the small error enum the header exposes. No evaluation
 * logic lives in this file, and none should - the point of the shim is that a
 * consumer linking it gets the same loader, encoder and forward pass the engine
 * runs, so there is no second implementation to drift.
 */

#define OGXF_BUILD_SHARED 1
#include "ogxf.h"

#include "../backgammon.hpp"
#include "../ogid.h"
#include "../ogid_cube.hpp"
#include "../eval/equity_util.h"
#include "../nn/nn_ensemble.hpp"
#include "../nn/nn_io.hpp"

#include <cstdlib>
#include <cstring>

#define OGXF_CAPI_VERSION "0.2.0"

using ogx::nn::IOResult;

struct OgxfModel {
    NNEnsemble ens;
};

namespace {

/* Engine result codes are richer than the header's enum; collapse the ones a
 * caller cannot act on differently. */
int map_io_result(IOResult r) {
    switch (r) {
        case IOResult::SUCCESS:                   return OGXF_OK;
        case IOResult::FILE_NOT_FOUND:
        case IOResult::READ_ERROR:
        case IOResult::WRITE_ERROR:
        case IOResult::FILE_TOO_LARGE:            return OGXF_ERR_IO;
        case IOResult::INVALID_MAGIC:             return OGXF_ERR_MAGIC;
        case IOResult::VERSION_MISMATCH:          return OGXF_ERR_VERSION;
        case IOResult::CHECKSUM_MISMATCH:         return OGXF_ERR_CHECKSUM;
        case IOResult::MISSING_CHUNK:             return OGXF_ERR_MISSING_CHUNK;
        case IOResult::WEIGHT_VALIDATION_FAILED:  return OGXF_ERR_BAD_WEIGHT;
        case IOResult::UNSUPPORTED_FEATURE:
        case IOResult::UNSUPPORTED_MODEL_FEATURE: return OGXF_ERR_UNSUPPORTED;
        case IOResult::CORRUPT_DATA:
        case IOResult::INVALID_CHUNK:
        case IOResult::SIZE_MISMATCH:
        case IOResult::ENCODING_MISMATCH:         return OGXF_ERR_CORRUPT;
    }
    return OGXF_ERR_CORRUPT;
}

/* OgxfBoard -> BoardState. Rejects a side carrying more than 15 checkers; a
 * side carrying fewer has borne the rest off, which is exactly what the feature
 * encoder infers from the shortfall. */
bool board_to_state(const OgxfBoard *board, BoardState *out) {
    uint8_t white[15], black[15];
    memset(white, 0xFF, sizeof(white));
    memset(black, 0xFF, sizeof(black));

    int nw = 0, nb = 0;
    for (int p = 0; p < 26; p++) {
        int count = board->pips[p];
        if (count == 0) continue;
        const bool is_white = (board->colors[p] == OGXF_WHITE);
        for (int c = 0; c < count; c++) {
            if (is_white) {
                if (nw >= 15) return false;
                white[nw++] = (uint8_t)p;
            } else {
                if (nb >= 15) return false;
                black[nb++] = (uint8_t)p;
            }
        }
    }
    *out = bg_set_state(white, black);
    return true;
}

bool valid_perspective(int perspective) {
    return perspective == OGXF_WHITE || perspective == OGXF_BLACK;
}

void fill_eval(const NNEnsemble *ens, int net_idx, const float probs[5],
               OgxfEval *out) {
    for (int i = 0; i < 5; i++) out->probs[i] = probs[i];
    out->network = net_idx;
    const NNEvalNetwork *nn = ens->networks[net_idx];
    out->output_mode = nn ? (int)nn->output_mode : OGXF_OUTPUT_NESTED;
    out->equity = equity_from_nn_output_with_mode(
        out->probs, (unsigned char)out->output_mode);
}

/* OGXF_CUBE_* -> the extractor's aux. The two enumerations are the same three
 * values in the same order (centred, mine, theirs), and the static_assert is
 * what keeps that a checked fact rather than a coincidence the next enumerator
 * breaks silently. */
static_assert((int)EQUITY_CENTERED_CUBE == OGXF_CUBE_CENTERED
              && (int)EQUITY_WE_OWN_CUBE == OGXF_CUBE_MINE
              && (int)EQUITY_OPPONENT_OWNS == OGXF_CUBE_THEIRS,
              "the C ABI's cube constants must mirror CubeOwnership");

bool valid_cube(int cube) {
    return cube >= OGXF_CUBE_CENTERED && cube <= OGXF_CUBE_THEIRS;
}

NNAuxContext aux_for_cube(int cube) {
    NNAuxContext aux;
    nn_aux_context_init(&aux);
    aux.ownership = (CubeOwnership)cube;
    return aux;
}

void fill_eval_cube(const NNEnsemble *ens, int net_idx,
                    const float probs[NN_OUTPUT_SIZE], OgxfEvalCube *out) {
    OgxfEval base;
    fill_eval(ens, net_idx, probs, &base);
    for (int i = 0; i < 5; i++) out->probs[i] = base.probs[i];
    out->equity = base.equity;
    out->network = base.network;
    out->output_mode = base.output_mode;

    const NNEvalNetwork *nn = ens->networks[net_idx];
    out->num_outputs = nn ? (int)nn->num_outputs : 5;
    /* The slot is meaningful only where the routed sub-network declares it. A
     * five-output net's forward writes an explicit 0.0f there, so this is a
     * statement about the CONTRACT rather than a guard against garbage. */
    out->cubeful = (out->num_outputs > (int)ogx::nn::OUT_CUBEFUL)
                       ? probs[ogx::nn::OUT_CUBEFUL]
                       : 0.0f;
}

}  // namespace

/* -------------------------------------------------------------------------- */
/* Board                                                                       */
/* -------------------------------------------------------------------------- */

extern "C" void ogxf_board_initial(OgxfBoard *board) {
    if (!board) return;
    memset(board, 0, sizeof(*board));
    BoardState state = bg_initial_state();
    bg_get_pips(state, board->pips, board->colors);
}

extern "C" int ogxf_board_from_ogid(const char *ogid, OgxfBoard *board,
                                    int *on_roll) {
    if (!ogid || !board) return OGXF_ERR_BAD_ARG;

    BoardState state;
    int color = OGXF_WHITE;
    if (ogid_parse(ogid, &state, &color) != OGID_OK) return OGXF_ERR_BAD_OGID;

    memset(board, 0, sizeof(*board));
    bg_get_pips(state, board->pips, board->colors);
    if (on_roll) *on_roll = color;
    return OGXF_OK;
}

extern "C" int ogxf_board_from_ogid_cube(const char *ogid, OgxfBoard *board,
                                         int *on_roll, int *cube) {
    if (!ogid) return OGXF_ERR_BAD_ARG;

    BoardState state;
    OGIDInfo info;
    ogid_info_init(&info);
    if (ogid_parse_full(ogid, &state, &info) != OGID_OK) return OGXF_ERR_BAD_OGID;

    if (board) {
        memset(board, 0, sizeof(*board));
        bg_get_pips(state, board->pips, board->colors);
    }
    if (on_roll) *on_roll = info.color;
    if (cube) {
        /* The OGID names the owner absolutely and the extractor wants it
         * relative to the seat being evaluated, so the conversion belongs here
         * and not at a caller: both directions already have one door each
         * (ogid_cube_state, cube_ownership_for_player) and a third spelling is
         * how two readers of one cube come to disagree. */
        const CubeState cs = ogid_cube_state(&info);
        *cube = (int)cube_ownership_for_player(&cs, (uint8_t)info.color);
    }
    return OGXF_OK;
}

/* -------------------------------------------------------------------------- */
/* Errors                                                                      */
/* -------------------------------------------------------------------------- */

extern "C" const char *ogxf_strerror(int err) {
    switch (err) {
        case OGXF_OK:                return "ok";
        case OGXF_ERR_IO:            return "file could not be read";
        case OGXF_ERR_ALLOC:         return "out of memory";
        case OGXF_ERR_MAGIC:         return "not an OGXF file";
        case OGXF_ERR_VERSION:       return "file requires a newer reader";
        case OGXF_ERR_CORRUPT:       return "file is truncated or inconsistent";
        case OGXF_ERR_CHECKSUM:      return "checksum mismatch";
        case OGXF_ERR_MISSING_CHUNK: return "a required chunk is missing";
        case OGXF_ERR_BAD_WEIGHT:    return "weight is NaN, infinite or absurd";
        case OGXF_ERR_UNSUPPORTED:   return "model needs a feature this build lacks";
        case OGXF_ERR_BAD_OGID:      return "position string would not parse";
        case OGXF_ERR_BAD_ARG:       return "invalid argument";
        default:                     return "unknown error";
    }
}

extern "C" const char *ogxf_last_error_detail(void) {
    const char *detail = ogx::nn::nn_io_last_error_detail();
    return detail ? detail : "";
}

/* -------------------------------------------------------------------------- */
/* Model                                                                       */
/* -------------------------------------------------------------------------- */

extern "C" OgxfModel *ogxf_load(const char *path, int *err) {
    if (!path) {
        if (err) *err = OGXF_ERR_BAD_ARG;
        return NULL;
    }

    OgxfModel *model = (OgxfModel *)calloc(1, sizeof(OgxfModel));
    if (!model) {
        if (err) *err = OGXF_ERR_ALLOC;
        return NULL;
    }
    nn_ensemble_init(&model->ens);

    /* Auto-detect: a file without an ENSR chunk loads as a one-network
     * ensemble, so every path below this point is uniform. */
    IOResult r = ogx::nn::nn_load_auto_ensemble(&model->ens, path);
    if (r != IOResult::SUCCESS) {
        nn_ensemble_free(&model->ens);
        free(model);
        if (err) *err = map_io_result(r);
        return NULL;
    }
    if (model->ens.num_networks <= 0) {
        nn_ensemble_free(&model->ens);
        free(model);
        if (err) *err = OGXF_ERR_CORRUPT;
        return NULL;
    }

    /* Quantized models are refused, deliberately and for v1 only (G3 of
     * docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md). This library's whole contract is
     * that scripts/check_capi_parity.sh holds it to BYTE-IDENTICAL output
     * against the engine - not a tolerance - so it must not become the one
     * surface where "identical" quietly means "the same quantization". The
     * engine evaluates these files; supporting them here is a later, separate
     * change with its own parity run. */
    for (int i = 0; i < model->ens.num_networks; i++) {
        if (nn_is_quantized(model->ens.networks[i])) {
            nn_ensemble_free(&model->ens);
            free(model);
            if (err) *err = OGXF_ERR_UNSUPPORTED;
            return NULL;
        }
    }

    if (err) *err = OGXF_OK;
    return model;
}

extern "C" void ogxf_free(OgxfModel *model) {
    if (!model) return;
    nn_ensemble_free(&model->ens);
    free(model);
}

/* -------------------------------------------------------------------------- */
/* Evaluation                                                                  */
/* -------------------------------------------------------------------------- */

extern "C" int ogxf_eval_full(const OgxfModel *model, const OgxfBoard *board,
                              int perspective, OgxfEval *out) {
    if (!model || !board || !out || !valid_perspective(perspective))
        return OGXF_ERR_BAD_ARG;

    BoardState state;
    if (!board_to_state(board, &state)) return OGXF_ERR_BAD_ARG;

    float probs[NN_OUTPUT_SIZE] = {};
    int net_idx = 0;
    nn_ensemble_eval(&model->ens, state, (uint8_t)perspective, probs, &net_idx);
    fill_eval(&model->ens, net_idx, probs, out);
    return OGXF_OK;
}

extern "C" int ogxf_eval(const OgxfModel *model, const OgxfBoard *board,
                         int perspective, float probs[5]) {
    if (!probs) return OGXF_ERR_BAD_ARG;

    OgxfEval ev;
    int rc = ogxf_eval_full(model, board, perspective, &ev);
    if (rc != OGXF_OK) return rc;
    for (int i = 0; i < 5; i++) probs[i] = ev.probs[i];
    return OGXF_OK;
}

extern "C" int ogxf_eval_ogid(const OgxfModel *model, const char *ogid,
                              OgxfEval *out) {
    OgxfBoard board;
    int on_roll = OGXF_WHITE;
    int rc = ogxf_board_from_ogid(ogid, &board, &on_roll);
    if (rc != OGXF_OK) return rc;
    return ogxf_eval_full(model, &board, on_roll, out);
}

extern "C" int ogxf_eval_batch(const OgxfModel *model, const OgxfBoard *boards,
                               size_t count, int perspective, float *probs) {
    if (!model || (!boards && count) || (!probs && count) ||
        !valid_perspective(perspective))
        return OGXF_ERR_BAD_ARG;

    for (size_t i = 0; i < count; i++) {
        int rc = ogxf_eval(model, &boards[i], perspective, probs + i * 5);
        if (rc != OGXF_OK) return rc;
    }
    return OGXF_OK;
}

extern "C" int ogxf_reads_cube(const OgxfModel *model) {
    if (!model) return OGXF_ERR_BAD_ARG;
    return nn_ensemble_reads_cube(&model->ens) ? 1 : 0;
}

extern "C" int ogxf_eval_cube(const OgxfModel *model, const OgxfBoard *board,
                              int perspective, int cube, OgxfEvalCube *out) {
    if (!model || !board || !out || !valid_perspective(perspective) || !valid_cube(cube))
        return OGXF_ERR_BAD_ARG;

    BoardState state;
    if (!board_to_state(board, &state)) return OGXF_ERR_BAD_ARG;

    const NNAuxContext aux = aux_for_cube(cube);
    float probs[NN_OUTPUT_SIZE] = {};
    int net_idx = 0;
    nn_ensemble_eval_aux(&model->ens, state, (uint8_t)perspective, &aux, probs, &net_idx);
    fill_eval_cube(&model->ens, net_idx, probs, out);
    return OGXF_OK;
}

extern "C" int ogxf_eval_ogid_cube(const OgxfModel *model, const char *ogid,
                                   OgxfEvalCube *out) {
    OgxfBoard board;
    int on_roll = OGXF_WHITE;
    int cube = OGXF_CUBE_CENTERED;
    int rc = ogxf_board_from_ogid_cube(ogid, &board, &on_roll, &cube);
    if (rc != OGXF_OK) return rc;
    return ogxf_eval_cube(model, &board, on_roll, cube, out);
}

extern "C" int ogxf_eval_batch_cube(const OgxfModel *model, const OgxfBoard *boards,
                                    size_t count, int perspective,
                                    const int *cubes, float *probs) {
    if (!model || (!boards && count) || (!probs && count) ||
        !valid_perspective(perspective))
        return OGXF_ERR_BAD_ARG;

    for (size_t i = 0; i < count; i++) {
        OgxfEvalCube ev;
        const int cube = cubes ? cubes[i] : OGXF_CUBE_CENTERED;
        int rc = ogxf_eval_cube(model, &boards[i], perspective, cube, &ev);
        if (rc != OGXF_OK) return rc;
        for (int k = 0; k < 5; k++) probs[i * 5 + k] = ev.probs[k];
    }
    return OGXF_OK;
}

extern "C" int ogxf_route(const OgxfModel *model, const OgxfBoard *board,
                          int perspective) {
    if (!model || !board || !valid_perspective(perspective)) return -1;

    BoardState state;
    if (!board_to_state(board, &state)) return -1;

    int idx = nn_ensemble_route(&model->ens, state, (uint8_t)perspective);
    if (idx < 0 || idx >= model->ens.num_networks)
        idx = model->ens.default_network;
    return idx;
}

extern "C" float ogxf_equity(const float probs[5]) {
    if (!probs) return 0.0f;
    return equity_from_nn_output(probs);
}

/* -------------------------------------------------------------------------- */
/* Introspection                                                               */
/* -------------------------------------------------------------------------- */

extern "C" int ogxf_model_info(const OgxfModel *model, OgxfModelInfo *info) {
    if (!model || !info) return OGXF_ERR_BAD_ARG;
    memset(info, 0, sizeof(*info));

    const NNEnsemble *ens = &model->ens;
    info->num_networks = ens->num_networks;
    info->num_router_rules = ens->num_rules;
    info->num_router_feats = ens->router_input_size;

    const NNEvalNetwork *nn = ens->networks[0];
    if (nn) {
        info->input_size = nn->input_size;
        info->num_hidden = nn->dense_chain ? nn_num_hidden(nn) : 0;
        info->num_outputs = nn->num_outputs;
        info->output_mode = nn->output_mode;
    }
    return OGXF_OK;
}

extern "C" const char *ogxf_network_name(const OgxfModel *model, int idx) {
    if (!model || idx < 0 || idx >= model->ens.num_networks) return NULL;
    return model->ens.network_names[idx];
}

extern "C" int ogxf_network_info(const OgxfModel *model, int idx,
                                 OgxfNetworkInfo *info) {
    if (!model || !info || idx < 0 || idx >= model->ens.num_networks)
        return OGXF_ERR_BAD_ARG;

    memset(info, 0, sizeof(*info));
    const NNEvalNetwork *nn = model->ens.networks[idx];
    if (!nn) return OGXF_ERR_BAD_ARG;

    info->input_size = nn->input_size;
    info->num_outputs = nn->num_outputs;
    info->output_mode = nn->output_mode;
    info->num_expert_features = nn->expert_input_size;
    /* Models written before the expert_mode field carry 0 even when they use
     * the expert->hidden2 path, which the engine detects from the hidden size
     * rather than the flag. Report what the network actually does. */
    info->expert_mode = nn->expert_mode;
    if (info->expert_mode == EXPERT_MODE_NONE && nn->expert_hidden_size > 0)
        info->expert_mode = EXPERT_MODE_H2;
    info->num_moe_experts = nn->moe_num_experts;
    info->input_mode = nn->input_mode;

    if (nn->dense_chain) {
        int n = nn_num_hidden(nn);
        if (n > 8) n = 8;
        info->num_hidden = n;
        for (int i = 0; i < n; i++) info->hidden_sizes[i] = nn_hidden_size(nn, i);
    }
    return OGXF_OK;
}

extern "C" const char *ogxf_version(void) {
    return OGXF_CAPI_VERSION;
}
