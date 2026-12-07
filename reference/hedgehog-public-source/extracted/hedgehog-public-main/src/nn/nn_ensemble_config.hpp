// nn_ensemble_config.hpp - Load ensemble configuration from JSON
//
// Parses a JSON file that defines:
//   - Router features and routing rules
//   - Sub-network model paths
// Then loads each sub-network and assembles into an NNEnsemble.

#ifndef NN_ENSEMBLE_CONFIG_HPP
#define NN_ENSEMBLE_CONFIG_HPP

#include "nn_ensemble.hpp"
#include "nn_io.hpp"
#include "nn_expert_registry.hpp"
#include "nn_format.hpp"
#include "../lib/json_parse.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

namespace ogx {
namespace nn {

// Load ensemble from JSON config file
// JSON format:
// {
//   "ensemble": {
//     "router_features": ["contact", "anchor_count_us"],
//     "default_network": 0,
//     "routing_rules": [
//       {"network": 1, "conditions": [{"feature": "contact", "op": "<", "threshold": 0.5}]}
//     ],
//     "networks": [
//       {"name": "contact", "model": "models/contact.ogxf"},
//       {"name": "race", "model": "models/race.ogxf"}
//     ]
//   }
// }
inline IOResult load_ensemble_config(const char* json_path, NNEnsemble* ensemble) {
    // Read file
    FILE* f = fopen(json_path, "rb");
    if (!f) return IOResult::FILE_NOT_FOUND;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    std::string json_buf(size, '\0');
    if ((long)fread(&json_buf[0], 1, size, f) != size) { fclose(f); return IOResult::READ_ERROR; }
    fclose(f);

    const char* root = json_buf.c_str();
    namespace json = ogx::json;

    // Find "ensemble" object
    const char* ens_obj = json::find_object(root, "ensemble");
    if (!ens_obj || *ens_obj != '{') {
        fprintf(stderr, "ERROR: JSON missing 'ensemble' object\n");
        return IOResult::CORRUPT_DATA;
    }

    nn_ensemble_init(ensemble);

    // Parse default_network
    int default_net = 0;
    json::parse_int_from_object(ens_obj, "default_network", default_net);
    ensemble->default_network = (uint8_t)default_net;

    // Parse router_features array -> resolve names to IDs
    const char* rf_arr = json::find_object(ens_obj, "router_features");
    if (rf_arr && *rf_arr == '[') {
        const char* p = json::array_begin(rf_arr);
        int count = 0;
        while (p && *p != ']' && count < NN_MAX_EXPERT_FEATURES) {
            std::string fname;
            const char* elem = p;
            p = json::parse_string(elem, fname);
            if (!p) break;

            const ExpertFeatureInfo* info = nn_get_expert_feature_by_name(fname.c_str());
            if (!info) {
                fprintf(stderr, "ERROR: Unknown router feature '%s'\n", fname.c_str());
                return IOResult::CORRUPT_DATA;
            }
            ensemble->router_feature_ids[count++] = info->id;

            p = json::skip_ws(p);
            if (*p == ',') p++;
            p = json::skip_ws(p);
        }
        ensemble->router_input_size = count;
    }

    // Parse routing_rules array
    const char* rules_arr = json::find_object(ens_obj, "routing_rules");
    if (rules_arr && *rules_arr == '[') {
        const char* p = json::array_begin(rules_arr);
        int rule_count = 0;
        while (p && *p != ']' && rule_count < NN_MAX_ENSEMBLE_ROUTING_RULES) {
            const char* rule_obj = p;
            if (*rule_obj != '{') break;

            MoeRoutingRule& rule = ensemble->rules[rule_count];
            memset(&rule, 0, sizeof(rule));

            int net_idx = 0;
            json::parse_int_from_object(rule_obj, "network", net_idx);
            rule.expert = (uint8_t)net_idx;

            // Parse conditions array
            const char* cond_arr = json::find_object(rule_obj, "conditions");
            if (cond_arr && *cond_arr == '[') {
                const char* cp = json::array_begin(cond_arr);
                int cond_count = 0;
                while (cp && *cp != ']' && cond_count < NN_MAX_MOE_RULE_CONDITIONS) {
                    if (*cp != '{') break;

                    MoeRoutingCondition& cond = rule.conditions[cond_count];
                    memset(&cond, 0, sizeof(cond));

                    std::string feat_name, op_str;
                    float thresh = 0;
                    json::parse_string_from_object(cp, "feature", feat_name);
                    json::parse_string_from_object(cp, "op", op_str);
                    json::parse_float_from_object(cp, "threshold", thresh);

                    // Resolve feature name
                    const ExpertFeatureInfo* info = nn_get_expert_feature_by_name(feat_name.c_str());
                    if (info) {
                        cond.feature_id = info->id;
                        // Resolve feature_index from router_feature_ids
                        for (int fi = 0; fi < ensemble->router_input_size; fi++) {
                            if (ensemble->router_feature_ids[fi] == info->id) {
                                cond.feature_index = (uint8_t)fi;
                                break;
                            }
                        }
                    }

                    // Parse operator
                    if (op_str == "<") cond.op = MOE_OP_LT;
                    else if (op_str == ">") cond.op = MOE_OP_GT;
                    else if (op_str == "<=") cond.op = MOE_OP_LE;
                    else if (op_str == ">=") cond.op = MOE_OP_GE;
                    else if (op_str == "==") cond.op = MOE_OP_EQ;

                    cond.threshold = thresh;
                    cond_count++;

                    // Skip to next condition
                    cp = json::skip_value(cp);
                    if (!cp) break;
                    cp = json::skip_ws(cp);
                    if (*cp == ',') cp++;
                    cp = json::skip_ws(cp);
                }
                rule.num_conditions = cond_count;
            }

            rule_count++;

            // Skip to next rule
            p = json::skip_value(p);
            if (!p) break;
            p = json::skip_ws(p);
            if (*p == ',') p++;
            p = json::skip_ws(p);
        }
        ensemble->num_rules = rule_count;
    }

    // Parse networks array - load each sub-network
    const char* nets_arr = json::find_object(ens_obj, "networks");
    if (!nets_arr || *nets_arr != '[') {
        fprintf(stderr, "ERROR: JSON missing 'networks' array\n");
        return IOResult::CORRUPT_DATA;
    }

    const char* p = json::array_begin(nets_arr);
    while (p && *p != ']') {
        if (*p != '{') break;

        std::string name, model_path;
        json::parse_string_from_object(p, "name", name);
        json::parse_string_from_object(p, "model", model_path);

        if (model_path.empty()) {
            fprintf(stderr, "ERROR: Network entry missing 'model' path\n");
            nn_ensemble_free(ensemble);
            return IOResult::CORRUPT_DATA;
        }

        NNEvalNetwork* nn = nn_ensemble_add_network(ensemble, name.c_str());
        if (!nn) {
            fprintf(stderr, "ERROR: Too many networks (max %d)\n", NN_MAX_ENSEMBLE_NETWORKS);
            nn_ensemble_free(ensemble);
            return IOResult::CORRUPT_DATA;
        }

        IOResult res = nn_load_auto(nn, model_path.c_str());
        if (res != IOResult::SUCCESS && nn_file_is_ensemble(model_path.c_str())) {
            // Source is an ensemble file - extract sub-network 0
            NNEnsemble src_ens;
            res = nn_load_ensemble_ogxf(&src_ens, model_path.c_str());
            if (res == IOResult::SUCCESS && src_ens.num_networks > 0) {
                // Deep copy so dst owns its own dense_chain (if any). A bare
                // memcpy would alias src_ens.networks[0]->dense_chain into
                // `nn`, and nn_ensemble_free below would then free a pointer
                // still held by `nn`.
                nn_copy(nn, src_ens.networks[0]);
                printf("  (extracted sub-network 0 from ensemble)\n");
                nn_ensemble_free(&src_ens);
            } else {
                fprintf(stderr, "ERROR: Failed to load network '%s' from ensemble '%s': %s\n",
                        name.c_str(), model_path.c_str(), nn_io_error_string(res));
                nn_ensemble_free(ensemble);
                return res;
            }
        } else if (res != IOResult::SUCCESS) {
            fprintf(stderr, "ERROR: Failed to load network '%s' from '%s': %s\n",
                    name.c_str(), model_path.c_str(), nn_io_error_string(res));
            nn_ensemble_free(ensemble);
            return res;
        }

        printf("  Loaded [%d] \"%s\" from %s (%dx%d)\n",
               ensemble->num_networks - 1, name.c_str(), model_path.c_str(),
               nn->hidden1_size, nn->hidden2_size);

        // Skip to next network entry
        p = json::skip_value(p);
        if (!p) break;
        p = json::skip_ws(p);
        if (*p == ',') p++;
        p = json::skip_ws(p);
    }

    if (ensemble->num_networks == 0) {
        fprintf(stderr, "ERROR: No networks loaded\n");
        return IOResult::CORRUPT_DATA;
    }

    // Validate routing rules reference valid network indices
    for (int r = 0; r < ensemble->num_rules; r++) {
        if (ensemble->rules[r].expert >= ensemble->num_networks) {
            fprintf(stderr, "ERROR: Rule %d references network %d but only %d loaded\n",
                    r, ensemble->rules[r].expert, ensemble->num_networks);
            nn_ensemble_free(ensemble);
            return IOResult::CORRUPT_DATA;
        }
    }
    if (ensemble->default_network >= ensemble->num_networks) {
        fprintf(stderr, "ERROR: default_network %d out of range (have %d)\n",
                ensemble->default_network, ensemble->num_networks);
        nn_ensemble_free(ensemble);
        return IOResult::CORRUPT_DATA;
    }

    return IOResult::SUCCESS;
}

} // namespace nn
} // namespace ogx

#endif // NN_ENSEMBLE_CONFIG_HPP
