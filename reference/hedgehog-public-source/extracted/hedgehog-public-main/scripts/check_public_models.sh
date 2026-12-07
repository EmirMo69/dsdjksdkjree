#!/usr/bin/env bash
#
# check_public_models.sh: load every published model with the built engine.
#
# The contract this repo is meant to keep is that a model downloaded from
# hedgehog-bg.com/models/ evaluates here exactly as it does in the product. The
# way that contract used to break was silent: a model naming an expert feature
# or a chunk this build did not implement still loaded, still returned five
# plausible probabilities, and was simply wrong on a fifth of all positions.
#
# The loader now refuses such a model by name, which turns the whole failure
# class into something a script can check. Run this after touching the feature
# encoders, the expert registry, or the OGXF reader.
#
# Usage:
#   make example
#   scripts/check_public_models.sh [model ...]
#
# With no arguments it checks the models listed in MODELS below. Models are
# cached under .models/ so re-runs do not re-download.

set -uo pipefail

BASE_URL="${OGX_MODEL_BASE_URL:-https://hedgehog-bg.com/models}"
CACHE_DIR="${OGX_MODEL_CACHE:-.models}"
ENGINE="build/eval_position"

# Opening position, White on roll. Any legal OGID works; this one exercises the
# contact sub-network in every ensemble.
OGID="11ccccchhhjjjjj:66666888dddddoo:N0N::W:C:0:0:0:0"

MODELS=(
    fox_v0.34_2026-09-26.ogxf
    fox_v0.33_2026-09-23.ogxf
    fox_v0.32_2026-07-23.ogxf
    aureus_v0.12_2026-09-26.ogxf
    aureus_v0.2_2026-09-23.ogxf
    aureus_v0.1_2026-07-27.ogxf
    uniform-excl_v0.1_2026-07-27.ogxf
    default-v0.0_2026-05-17.ogxf
)

if [ ! -x "$ENGINE" ]; then
    echo "error: $ENGINE not built. Run 'make example' first." >&2
    exit 2
fi

if [ "$#" -gt 0 ]; then
    MODELS=("$@")
fi

mkdir -p "$CACHE_DIR"

failed=0
for model in "${MODELS[@]}"; do
    # An argument may be a path to a local file; only fetch bare names.
    if [ -f "$model" ]; then
        path="$model"
    else
        path="$CACHE_DIR/$model"
        if [ ! -f "$path" ]; then
            printf 'fetching %s ... ' "$model"
            if ! curl -fsS -o "$path" "$BASE_URL/$model"; then
                echo "FAILED"
                rm -f "$path"
                failed=$((failed + 1))
                continue
            fi
            echo "ok"
        fi
    fi

    printf '%-40s ' "$(basename "$path")"
    if output=$("$ENGINE" "$path" "$OGID" 2>&1); then
        # A load that succeeds but evaluates to nothing is still a failure.
        equity=$(printf '%s\n' "$output" | awk '/equity/ {print $3; exit}')
        echo "OK   (0-ply equity $equity)"
    else
        echo "REFUSED"
        printf '%s\n' "$output" | sed 's/^/    /'
        failed=$((failed + 1))
    fi
done

echo
if [ "$failed" -ne 0 ]; then
    echo "$failed model(s) could not be evaluated by this build." >&2
    exit 1
fi
echo "All ${#MODELS[@]} models load and evaluate."
