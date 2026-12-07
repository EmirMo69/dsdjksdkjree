/*
 * Endgame/Gammon Table Stubs
 *
 * This build is NN-only and does not ship the bearoff/gammon databases.
 * These no-op implementations satisfy the endgame ABI so the ensemble
 * evaluator can be passed NULL tables and always falls through to the
 * network. Replace this file with real implementations (and the matching
 * bearoff/escape sources) if you want exact endgame lookups.
 */

#include "endgame_table.h"
#include "gammon_table.h"
#include <cstdlib>
#include <cstring>

extern "C" {

// --- EndgameTable stubs ---

EndgameTable* endgame_table_create(const char* cache_path) {
    (void)cache_path;
    return nullptr;
}

EndgameTable* endgame_table_create_ex(const char* cache_path, int pips,
                                       BearoffProgressCallback progress_callback,
                                       void* user_data) {
    (void)cache_path;
    (void)pips;
    (void)progress_callback;
    (void)user_data;
    return nullptr;
}

void endgame_table_free(EndgameTable* et) {
    (void)et;
}

const BearoffDatabase* endgame_table_db(const EndgameTable* et) {
    (void)et;
    return nullptr;
}

bool endgame_table_applicable(const EndgameTable* et, BoardState state) {
    (void)et;
    (void)state;
    return false;
}

EvalResult endgame_table_eval(const EndgameTable* et, BoardState state, uint8_t to_move) {
    (void)et;
    (void)state;
    (void)to_move;
    EvalResult result;
    memset(&result, 0, sizeof(result));
    return result;
}

int endgame_table_get_pips(const EndgameTable* et) {
    (void)et;
    return 0;
}

float endgame_table_win_prob(const EndgameTable* et, uint32_t idx_a, uint32_t idx_b, bool a_moves_first) {
    (void)et;
    (void)idx_a;
    (void)idx_b;
    (void)a_moves_first;
    return 0.0f;
}

bool endgame_table_applicable_for_training(const EndgameTable* et, BoardState state,
                                           uint8_t* white_borne_off, uint8_t* black_borne_off) {
    (void)et;
    (void)state;
    (void)white_borne_off;
    (void)black_borne_off;
    return false;
}

// --- GammonTable stubs ---

GammonTable* gammon_table_create(const char* first_bearoff_path, const char* bg_escape_path) {
    (void)first_bearoff_path;
    (void)bg_escape_path;
    return nullptr;
}

GammonTable* gammon_table_create_ex(const char* first_bearoff_path,
                                    const char* bg_escape_path,
                                    const char* bearoff6_path,
                                    const char* lagger_path) {
    (void)first_bearoff_path;
    (void)bg_escape_path;
    (void)bearoff6_path;
    (void)lagger_path;
    return nullptr;
}

void gammon_table_free(GammonTable* gt) {
    (void)gt;
}

bool gammon_table_applicable(const GammonTable* gt, BoardState state) {
    (void)gt;
    (void)state;
    return false;
}

bool gammon_table_eval(const GammonTable* gt, BoardState state, uint8_t to_move,
                       float* gammon_win, float* gammon_loss) {
    (void)gt;
    (void)state;
    (void)to_move;
    (void)gammon_win;
    (void)gammon_loss;
    return false;
}

uint8_t gammon_table_eval_masked(const GammonTable* gt, BoardState state, uint8_t to_move,
                                 float* gammon_win, float* gammon_loss) {
    (void)gt;
    (void)state;
    (void)to_move;
    (void)gammon_win;
    (void)gammon_loss;
    return 0;  // no direction reliable; caller keeps its own estimate
}

uint8_t gammon_table_eval_bg_masked(const GammonTable* gt, BoardState state, uint8_t to_move,
                                    float* bg_win, float* bg_loss) {
    (void)gt;
    (void)state;
    (void)to_move;
    (void)bg_win;
    (void)bg_loss;
    return 0;
}

bool gammon_table_eval_bg(const GammonTable* gt, BoardState state, uint8_t to_move,
                          float* bg_win, float* bg_loss) {
    (void)gt;
    (void)state;
    (void)to_move;
    (void)bg_win;
    (void)bg_loss;
    return false;
}

void gammon_table_get_coverage(const GammonTable* gt, int* out_outer_points, int* out_max_checkers) {
    (void)gt;
    if (out_outer_points) *out_outer_points = 0;
    if (out_max_checkers) *out_max_checkers = 0;
}

bool gammon_table_has_bg_escape(const GammonTable* gt) {
    (void)gt;
    return false;
}

bool gammon_table_bg_overlay_applicable(const GammonTable* gt, BoardState state) {
    (void)gt;
    (void)state;
    return false;
}

bool gammon_table_eval_bg_only(const GammonTable* gt, BoardState state, uint8_t to_move,
                                float* bg_win, float* bg_loss) {
    (void)gt;
    (void)state;
    (void)to_move;
    (void)bg_win;
    (void)bg_loss;
    return false;
}

} // extern "C"
