/*
 * ogxf_eval.c - evaluate positions with an OGXF model, from plain C99.
 *
 * Build (from the repo root):
 *     make libogxf
 *
 * Run:
 *     ./build/ogxf_eval_c.out models/aureus_v0.1_2026-07-27.ogxf "<ogid>" ...
 *     ./build/ogxf_eval_c.out models/fox_v0.32_2026-07-23.ogxf --stdin < positions.txt
 *
 * With no position argument it evaluates the opening position. Output is one
 * tab-separated line per position: win, gammon win, backgammon win, gammon
 * loss, backgammon loss, cubeless equity, and the sub-network the ensemble
 * router picked.
 *
 * This file is compiled by the C compiler at -std=c99 -pedantic. That is the
 * point: it is the standing check that ogxf.h is usable from C, with no C++
 * type and no compiler extension leaking through it.
 */

#include "ogxf.h"

#include <stdio.h>
#include <string.h>

static void print_header(void) {
    printf("#win\tgwin\tbgwin\tgloss\tbgloss\tequity\tnet\tposition\n");
}

static int eval_and_print(const OgxfModel *model, const char *ogid) {
    OgxfEval ev;
    int rc = ogxf_eval_ogid(model, ogid, &ev);
    if (rc != OGXF_OK) {
        fprintf(stderr, "%s: %s\n", ogid, ogxf_strerror(rc));
        return rc;
    }

    printf("%.6f\t%.6f\t%.6f\t%.6f\t%.6f\t%+.6f\t%s\t%s\n",
           ev.probs[0], ev.probs[1], ev.probs[2], ev.probs[3], ev.probs[4],
           ev.equity, ogxf_network_name(model, ev.network), ogid);
    return OGXF_OK;
}

static int eval_opening(const OgxfModel *model) {
    OgxfBoard board;
    OgxfEval ev;
    int rc;

    ogxf_board_initial(&board);
    rc = ogxf_eval_full(model, &board, OGXF_WHITE, &ev);
    if (rc != OGXF_OK) {
        fprintf(stderr, "opening position: %s\n", ogxf_strerror(rc));
        return rc;
    }

    printf("%.6f\t%.6f\t%.6f\t%.6f\t%.6f\t%+.6f\t%s\t(opening, White)\n",
           ev.probs[0], ev.probs[1], ev.probs[2], ev.probs[3], ev.probs[4],
           ev.equity, ogxf_network_name(model, ev.network));
    return OGXF_OK;
}

static void describe(const OgxfModel *model) {
    OgxfModelInfo info;
    int i;

    if (ogxf_model_info(model, &info) != OGXF_OK) return;

    fprintf(stderr, "libogxf %s: %d network(s), %d routing rule(s)\n",
            ogxf_version(), info.num_networks, info.num_router_rules);

    for (i = 0; i < info.num_networks; i++) {
        OgxfNetworkInfo ni;
        int h;
        if (ogxf_network_info(model, i, &ni) != OGXF_OK) continue;

        fprintf(stderr, "  [%d] %-18s %d", i, ogxf_network_name(model, i),
                ni.input_size);
        for (h = 0; h < ni.num_hidden; h++) fprintf(stderr, "x%d", ni.hidden_sizes[h]);
        fprintf(stderr, "x%d", ni.num_outputs);
        if (ni.num_expert_features > 0)
            fprintf(stderr, ", %d expert feature(s) into hidden%d",
                    ni.num_expert_features, ni.expert_mode == 2 ? 1 : 2);
        if (ni.num_moe_experts >= 2)
            fprintf(stderr, ", MoE K=%d", ni.num_moe_experts);
        fprintf(stderr, "\n");
    }
}

static int run_stdin(const OgxfModel *model) {
    char line[512];

    while (fgets(line, (int)sizeof(line), stdin) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (len == 0 || line[0] == '#') continue;
        (void)eval_and_print(model, line);
    }
    return 0;
}

int main(int argc, char **argv) {
    OgxfModel *model;
    int err = OGXF_OK;
    int i;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <model.ogxf> [ogid ...] [--stdin]\n", argv[0]);
        return 2;
    }

    model = ogxf_load(argv[1], &err);
    if (model == NULL) {
        fprintf(stderr, "%s: %s", argv[1], ogxf_strerror(err));
        if (ogxf_last_error_detail()[0] != '\0')
            fprintf(stderr, " (%s)", ogxf_last_error_detail());
        fprintf(stderr, "\n");
        return 1;
    }
    describe(model);
    print_header();

    if (argc == 2) {
        (void)eval_opening(model);
    } else {
        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--stdin") == 0) run_stdin(model);
            else (void)eval_and_print(model, argv[i]);
        }
    }

    ogxf_free(model);
    return 0;
}
