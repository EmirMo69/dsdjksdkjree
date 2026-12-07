// test_expert_registry.cpp: the expert-feature registry must be complete.
//
// Why this test exists. A model file names the expert features it wants by
// numeric id, in its EXPR / ROUT / ENSR chunks. For a long time an id with no
// registry entry evaluated to 0.0 and the network ran on anyway, returning five
// perfectly plausible probabilities computed from an input it was never trained
// on. On the shipped 12-net model that hit every blitz position, roughly a
// fifth of all positions, and pushed a won blitz from 0.99 win down to 0.64.
// Nothing crashed and nothing warned.
//
// So two things are pinned here:
//   1. Every id a shipped model actually names resolves to a real implementation.
//   2. An id nobody implements reports itself as invalid, which is what
//      nn_load_ensemble_ogxf keys its refusal off.

#include "lib/unity/unity.h"

#include "src/nn/nn_expert_registry.hpp"
#include "src/nn/nn_format.hpp"

#include <cstdio>

void setUp(void) {}
void tearDown(void) {}

namespace eid = ogx::nn::format::expert_id;

// Ids used by the models published at https://hedgehog-bg.com/models/:
// structural + routing features, plus the 50 contact-family frame slots.
static void check_id(uint16_t id, const char* what) {
    char msg[128];
    snprintf(msg, sizeof(msg), "expert feature 0x%04X (%s) is not registered", id, what);
    TEST_ASSERT_TRUE_MESSAGE(nn_is_valid_expert_feature_id(id), msg);

    const ExpertFeatureInfo* info = nn_get_expert_feature(id);
    TEST_ASSERT_NOT_NULL_MESSAGE(info, msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(info->compute, msg);
    // A zero normalization would divide the feature to inf/nan.
    TEST_ASSERT_TRUE_MESSAGE(info->normalization != 0.0f, msg);
}

static void test_structural_features_registered(void) {
    check_id(eid::PIP_COUNT_US, "pip_count_us");
    check_id(eid::PIP_COUNT_OPP, "pip_count_opp");
    check_id(eid::BLOT_COUNT_US, "blot_count_us");
    check_id(eid::BLOT_COUNT_OPP, "blot_count_opp");
    check_id(eid::PRIME_LENGTH_US, "prime_length_us");
    check_id(eid::PRIME_LENGTH_OPP, "prime_length_opp");
    check_id(eid::ANCHOR_COUNT_US, "anchor_count_us");
    check_id(eid::ANCHOR_COUNT_OPP, "anchor_count_opp");
    check_id(eid::CONTACT, "contact");
    check_id(eid::RACE_LEADER, "race_leader");
    check_id(eid::BUILDERS_US, "builders_us");
    check_id(eid::BUILDERS_OPP, "builders_opp");
    check_id(eid::HOME_BOARD_POINTS_US, "home_board_points_us");
    check_id(eid::HOME_BOARD_POINTS_OPP, "home_board_points_opp");
    check_id(eid::TIMING_US, "timing_us");
    check_id(eid::TIMING_OPP, "timing_opp");
    check_id(eid::ANCHOR_POSITION_US, "anchor_position_us");
    check_id(eid::ANCHOR_POSITION_OPP, "anchor_position_opp");
    check_id(eid::PERSPECTIVE, "perspective");
}

// The tactical block. HAS_LOW_ANCHOR and ATTACK_CONTAIN are the two that were
// missing from this build; the shipped 12-net model routes blitz and defensive
// holding positions through HAS_LOW_ANCHOR.
static void test_tactical_features_registered(void) {
    check_id(eid::TRAPPED_US, "trapped_us");
    check_id(eid::TRAPPED_OPP, "trapped_opp");
    check_id(eid::HAS_ADVANCED_ANCHOR_US, "has_advanced_anchor_us");
    check_id(eid::HAS_ADVANCED_ANCHOR_OPP, "has_advanced_anchor_opp");
    check_id(eid::BAR_COUNT_US, "bar_count_us");
    check_id(eid::BAR_COUNT_OPP, "bar_count_opp");
    check_id(eid::BORNE_OFF_US, "borne_off_us");
    check_id(eid::BORNE_OFF_OPP, "borne_off_opp");
    check_id(eid::MAX_PIP_DIST_US, "max_pip_dist_us");
    check_id(eid::MAX_PIP_DIST_OPP, "max_pip_dist_opp");
    check_id(eid::HAS_LOW_ANCHOR_US, "has_low_anchor_us");
    check_id(eid::HAS_LOW_ANCHOR_OPP, "has_low_anchor_opp");
    check_id(eid::ATTACK_CONTAIN, "attack_contain");
}

// 25 frame slots x {us, opp}, ids 0x0050..0x0081. Used by the fox family.
static void test_contact_family_features_registered(void) {
    for (int k = 0; k < 50; k++) {
        check_id((uint16_t)(eid::CONTACT_EXPERT_BASE + k), "contact-family slot");
    }
}

// 10 distinct extended slots x {us, opp}, ids 0x0090..0x00A3.
static void test_contact_ext_features_registered(void) {
    for (int k = 0; k < 20; k++) {
        check_id((uint16_t)(eid::CONTACT_EXPERT_EXT_BASE + k), "contact-ext slot");
    }
}

// An id nobody implements must say so. This is the signal nn_load_ogxf and
// nn_load_ensemble_ogxf turn into UNSUPPORTED_MODEL_FEATURE. If it ever starts
// answering "valid" for everything, models load again and evaluate on zeros.
static void test_unknown_ids_are_rejected(void) {
    TEST_ASSERT_FALSE(nn_is_valid_expert_feature_id(0x0000));
    TEST_ASSERT_FALSE(nn_is_valid_expert_feature_id(0x0FFF));
    TEST_ASSERT_FALSE(nn_is_valid_expert_feature_id(eid::INVALID));
    TEST_ASSERT_NULL(nn_get_expert_feature(0x0FFF));
}

// Every row of the table must be complete and must round-trip through both
// lookups. The JSON ensemble config resolves router features BY NAME, so a
// name/id mismatch silently routes positions to the wrong sub-network.
static void test_every_registered_feature_round_trips(void) {
    const ExpertFeatureInfo* all = nn_get_all_expert_features();
    TEST_ASSERT_NOT_NULL(all);
    for (int i = 0; i < NN_NUM_REGISTERED_FEATURES; i++) {
        const ExpertFeatureInfo& row = all[i];
        TEST_ASSERT_NOT_NULL(row.name);
        TEST_ASSERT_NOT_NULL(row.compute);
        TEST_ASSERT_TRUE(row.normalization != 0.0f);
        TEST_ASSERT_TRUE_MESSAGE(nn_is_valid_expert_feature_id(row.id), row.name);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(&row, nn_get_expert_feature(row.id), row.name);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(&row, nn_get_expert_feature_by_name(row.name), row.name);
        uint16_t id = 0;
        TEST_ASSERT_EQUAL_INT_MESSAGE(1, nn_resolve_expert_feature_names(row.name, &id, 1),
                                      row.name);
        TEST_ASSERT_EQUAL_HEX16_MESSAGE(row.id, id, row.name);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_structural_features_registered);
    RUN_TEST(test_tactical_features_registered);
    RUN_TEST(test_contact_family_features_registered);
    RUN_TEST(test_contact_ext_features_registered);
    RUN_TEST(test_unknown_ids_are_rejected);
    RUN_TEST(test_every_registered_feature_round_trips);
    return UNITY_END();
}
