// nn_ensemble.hpp - Multi-network ensemble with hard-coded routing
//
// Holds N independent NNEvalNetwork instances with a rule-based router
// that assigns each position to a specialist sub-network based on
// board features (contact, race, backgame, etc.).
//
// Routing reuses MoeRoutingRule/MoeRoutingCondition from nn_eval.hpp.

#ifndef NN_ENSEMBLE_HPP
#define NN_ENSEMBLE_HPP

#include "nn_eval.hpp"
#include "nn_expert_registry.hpp"
#include <cstdlib>
#include <cstring>
#include <cstdio>

#define NN_MAX_ENSEMBLE_NETWORKS 20
#define NN_MAX_ENSEMBLE_ROUTING_RULES 24

struct NNEnsemble {
    int num_networks;
    NNEvalNetwork* networks[NN_MAX_ENSEMBLE_NETWORKS];   // heap-allocated
    char network_names[NN_MAX_ENSEMBLE_NETWORKS][32];     // human-readable labels

    // Router (always hardcoded for ensembles)
    int router_input_size;
    uint16_t router_feature_ids[NN_MAX_EXPERT_FEATURES];
    uint8_t default_network;
    uint8_t num_rules;
    MoeRoutingRule rules[NN_MAX_ENSEMBLE_ROUTING_RULES];
    // MoeRoutingRule.expert field = network index (0-based)
};

// Initialize ensemble to empty state
inline void nn_ensemble_init(NNEnsemble* ens) {
    memset(ens, 0, sizeof(NNEnsemble));
}

// Free all heap-allocated sub-networks. Releases each sub-network's owned
// dense_chain before freeing the struct itself — bare free() would leak it.
inline void nn_ensemble_free(NNEnsemble* ens) {
    if (!ens) return;
    for (int i = 0; i < ens->num_networks; i++) {
        nn_destroy(ens->networks[i]);
        free(ens->networks[i]);
        ens->networks[i] = nullptr;
    }
    ens->num_networks = 0;
}

// Deep-copy weights from src to dst, allocating dst networks if needed.
// Used by the target-network mechanism: dst is a frozen snapshot that the
// TD bootstrap reads from, refreshed periodically from the live training
// ensemble (src). Safe to call repeatedly on the same dst; reuses or grows
// network allocations as needed.
inline void nn_ensemble_snapshot_to(NNEnsemble* dst, const NNEnsemble* src) {
    if (!dst || !src) return;
    // If shape changed (different num_networks), reset dst.
    if (dst->num_networks != src->num_networks) {
        nn_ensemble_free(dst);
    }
    // Save existing network pointers so we can reuse their allocations.
    NNEvalNetwork* preserved[NN_MAX_ENSEMBLE_NETWORKS];
    int preserved_count = dst->num_networks;
    for (int i = 0; i < preserved_count; i++) preserved[i] = dst->networks[i];

    // Bulk-copy the ensemble struct (overwrites network_names, routing, etc.).
    memcpy(dst, src, sizeof(NNEnsemble));

    // Restore/reallocate network pointers and deep-copy weights. nn_copy
    // duplicates the heap-owned dense_chain instead of aliasing src's pointer
    // (a bare memcpy left the "frozen" TD target sharing src's post-h1 weights,
    // so it tracked live training, and double-freed the shared chain at
    // shutdown). nn_copy(nn_destroy(dst); deep-clone) is safe on both a freshly
    // calloc'd network (chain == nullptr) and a reused one (frees its old chain).
    for (int i = 0; i < src->num_networks; i++) {
        NNEvalNetwork* nn = (i < preserved_count) ? preserved[i] : nullptr;
        if (!nn) nn = (NNEvalNetwork*)calloc(1, sizeof(NNEvalNetwork));
        if (nn && src->networks[i]) {
            nn_copy(nn, src->networks[i]);
        }
        dst->networks[i] = nn;
    }
}

// Allocate and add a sub-network to the ensemble
// Returns pointer to the new network, or nullptr on failure
inline NNEvalNetwork* nn_ensemble_add_network(NNEnsemble* ens, const char* name) {
    if (ens->num_networks >= NN_MAX_ENSEMBLE_NETWORKS) return nullptr;

    // calloc zero-initialises the struct, so dense_chain starts as nullptr.
    NNEvalNetwork* nn = (NNEvalNetwork*)calloc(1, sizeof(NNEvalNetwork));
    if (!nn) return nullptr;

    int idx = ens->num_networks;
    ens->networks[idx] = nn;
    if (name) {
        strncpy(ens->network_names[idx], name, 31);
        ens->network_names[idx][31] = '\0';
    }
    ens->num_networks++;
    return nn;
}

// Route a position to the appropriate sub-network index
inline int nn_ensemble_route(const NNEnsemble* ens, BoardState state, uint8_t perspective) {
    if (ens->num_rules == 0 || ens->router_input_size == 0) {
        return ens->default_network;
    }

    float router_values[NN_MAX_EXPERT_FEATURES];
    nn_compute_selected_expert_features(
        ens->router_feature_ids, ens->router_input_size,
        state, perspective, router_values);

    for (int r = 0; r < ens->num_rules; r++) {
        if (nn_evaluate_routing_rule(&ens->rules[r], router_values))
            return ens->rules[r].expert;  // network index
    }
    return ens->default_network;
}

// Evaluate a position using the ensemble (full refresh, no incremental updates)
// Returns outputs filled with the routed sub-network's outputs.
//
// The explicit-cube form, and the real implementation. `aux` is read only for
// the blocks the routed sub-network's encoding actually sets, so handing one to
// an ensemble of aux-free members costs nothing and changes nothing. Routing is
// deliberately NOT a function of it: which specialist owns a position is a
// question about the board.
inline void nn_ensemble_eval_aux(const NNEnsemble* ens, BoardState state, uint8_t perspective,
                                 const NNAuxContext* aux,
                                 float outputs[NN_OUTPUT_SIZE], int* out_network_idx) {
    int net_idx = nn_ensemble_route(ens, state, perspective);
    if (net_idx < 0 || net_idx >= ens->num_networks) net_idx = ens->default_network;

    const NNEvalNetwork* nn = ens->networks[net_idx];

    NNFeatureVector fv;
    nn_extract_features_for_aux(const_cast<NNEvalNetwork*>(nn), state, perspective, aux, &fv);
    NNAccumulator acc;
    nn_accumulator_refresh(nn, &fv, &acc);
    nn_forward_with_accumulator(nn, &acc, state, perspective, outputs);

    if (out_network_idx) *out_network_idx = net_idx;
}

// Does ANY member of this ensemble read the cube? Model-level deliberately, the
// same shape as the browser's scalar-equity question and for the same reason:
// which member owns a position is decided per leaf, so a tree whose leaves can
// route to a cube-aware member has to price every leaf as if they do. Members
// may differ - one distilled specialist carrying the aux tail is enough.
inline bool nn_ensemble_reads_cube(const NNEnsemble* ens) {
    if (!ens) return false;
    for (int i = 0; i < ens->num_networks; i++) {
        if (nn_reads_cube(ens->networks[i])) return true;
    }
    return false;
}

// The cube-blind wrapper: a centred cube, exactly what the bare sparse
// extractor defaults to. Every caller that holds no cube state keeps this form.
inline void nn_ensemble_eval(const NNEnsemble* ens, BoardState state, uint8_t perspective,
                             float outputs[NN_OUTPUT_SIZE], int* out_network_idx) {
    NNAuxContext aux;
    nn_aux_context_init(&aux);
    nn_ensemble_eval_aux(ens, state, perspective, &aux, outputs, out_network_idx);
}

// Wrap a single network into a 1-network ensemble (no routing)
inline void nn_ensemble_wrap_single(NNEnsemble* ens, NNEvalNetwork* nn, const char* name) {
    nn_ensemble_init(ens);
    ens->num_networks = 1;
    ens->networks[0] = nn;
    if (name) {
        strncpy(ens->network_names[0], name, 31);
        ens->network_names[0][31] = '\0';
    }
    ens->default_network = 0;
    ens->num_rules = 0;
    ens->router_input_size = 0;
}

// Print ensemble summary
inline void nn_ensemble_print_summary(const NNEnsemble* ens) {
    printf("Ensemble: %d network(s), %d routing rule(s), %d router feature(s)\n",
           ens->num_networks, ens->num_rules, ens->router_input_size);
    printf("  Default network: %d\n", ens->default_network);

    for (int i = 0; i < ens->num_networks; i++) {
        const NNEvalNetwork* nn = ens->networks[i];
        const char* name = ens->network_names[i][0] ? ens->network_names[i] : "(unnamed)";
        printf("  [%d] \"%s\": %dx%d", i, name, nn->hidden1_size, nn->hidden2_size);
        if (nn->moe_num_experts >= 2) {
            printf(" MoE(K=%d)", nn->moe_num_experts);
        }
        if (nn->expert_input_size > 0) {
            printf(" +%d expert features", nn->expert_input_size);
        }
        printf(" (%s encoding)\n",
               nn->feature_encoding.encoding_style == 1 ? "1-hot" : "N-hot");
    }

    for (int r = 0; r < ens->num_rules; r++) {
        const MoeRoutingRule& rule = ens->rules[r];
        printf("  Rule %d -> network %d: ", r, rule.expert);
        for (int c = 0; c < rule.num_conditions; c++) {
            const MoeRoutingCondition& cond = rule.conditions[c];
            const char* op_str = "?";
            switch (cond.op) {
                case MOE_OP_LT: op_str = "<"; break;
                case MOE_OP_GT: op_str = ">"; break;
                case MOE_OP_LE: op_str = "<="; break;
                case MOE_OP_GE: op_str = ">="; break;
                case MOE_OP_EQ: op_str = "=="; break;
            }
            if (c > 0) printf(" AND ");
            const ExpertFeatureInfo* info = nn_get_expert_feature(cond.feature_id);
            printf("%s %s %.3f",
                   info ? info->name : "???", op_str, cond.threshold);
        }
        printf("\n");
    }
}

#endif // NN_ENSEMBLE_HPP
