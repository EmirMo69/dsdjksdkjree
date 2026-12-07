// eval_position.cpp: minimal usage example for the HedgeHog engine.
//
// Loads an ensemble OGXF model, parses an OGID position, and prints
// the network's 0-ply evaluation plus a community 2-ply search result.
//
// Usage:
//   eval_position <model.ogxf> "<ogid>"
//
// Example (starting position, no dice rolled yet, White on roll):
//   eval_position my_model.ogxf "11ccccchhhjjjjj:66666888dddddoo:N0N::W:C:0:0:0:0"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "src/backgammon.hpp"
#include "src/ogid.h"
#include "src/eval/eval_ensemble.h"
#include "src/eval/equity.h"
#include "src/search/search_community.hpp"

static void print_eval(const char* label, const EvalResult& r) {
    float equity = eval_equity(&r);
    printf("%s\n", label);
    printf("  win        : %.4f\n", r.win);
    printf("  gammon_win : %.4f\n", r.gammon_win);
    printf("  bg_win     : %.4f\n", r.bg_win);
    printf("  gammon_loss: %.4f\n", r.gammon_loss);
    printf("  bg_loss    : %.4f\n", r.bg_loss);
    printf("  equity     : %+.4f (money game, cubeless)\n", equity);
}

int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s <model.ogxf> \"<ogid>\"\n", argv[0]);
        return 2;
    }

    const char* model_path = argv[1];
    const char* ogid_str = argv[2];

    BoardState state;
    int color = 0;
    if (ogid_parse(ogid_str, &state, &color) != 0) {
        fprintf(stderr, "error: could not parse OGID: %s\n", ogid_str);
        return 1;
    }
    printf("OGID  : %s\n", ogid_str);
    printf("color : %s to move\n", color == BG_WHITE ? "White" : "Black");

    NNEnsembleContext* ctx = ensemble_context_create(model_path, nullptr);
    if (!ctx) {
        fprintf(stderr, "error: could not load model: %s\n", model_path);
        const char* detail = ogx::nn::nn_io_last_error_detail();
        if (detail && detail[0]) fprintf(stderr, "       %s\n", detail);
        return 1;
    }

    EvalResult zero_ply = eval_ensemble(state, color, ctx);
    print_eval("0-ply (direct NN evaluation):", zero_ply);

    EvalResult two_ply = ogx_community::community_search_ensemble(
        ctx, state, color, color, /*depth*/ 2, /*explorer*/ nullptr);
    print_eval("2-ply (community expectiminimax):", two_ply);

    ensemble_context_free(ctx);
    return 0;
}
