#!/usr/bin/env bash
# Verifies that progression_sim produces byte-identical stats for a given
# (branch, seed) whether run alone, alongside every other branch, or as a
# non-first run in a multi-run sweep.
set -euo pipefail

BIN="${TEST_SRCDIR}/_main/analysis/sims/progression_sim"
if [[ ! -x "${BIN}" ]]; then
  BIN="$1"
fi

TMP="$(mktemp -d "${TEST_TMPDIR:-/tmp}/repro_XXXXXX")"
trap 'rm -rf "${TMP}"' EXIT

COMMON=(--total_days=15 --endgame=false --boss_report=false --playtime=false --ledger=false)

"${BIN}" "${COMMON[@]}" --branch=BOW_MASTER --seed=20260814 --runs=1 \
  --stats_out="${TMP}/single.tsv" > /dev/null
"${BIN}" "${COMMON[@]}" --seed=20260814 --runs=1 \
  --stats_out="${TMP}/all.tsv" > /dev/null
"${BIN}" "${COMMON[@]}" --branch=BOW_MASTER --seed=20260813 --runs=2 \
  --stats_out="${TMP}/multi.tsv" > /dev/null

awk -F'\t' '$1 == "Bow Master" && $2 == "20260814"' "${TMP}/single.tsv" > "${TMP}/single_bm.tsv"
awk -F'\t' '$1 == "Bow Master" && $2 == "20260814"' "${TMP}/all.tsv" > "${TMP}/all_bm.tsv"
awk -F'\t' '$1 == "Bow Master" && $2 == "20260814"' "${TMP}/multi.tsv" > "${TMP}/multi_bm.tsv"

if [[ ! -s "${TMP}/single_bm.tsv" ]]; then
  echo "FAIL: single run emitted no rows for Bow Master 20260814" >&2
  exit 1
fi

diff -u "${TMP}/single_bm.tsv" "${TMP}/all_bm.tsv"
diff -u "${TMP}/single_bm.tsv" "${TMP}/multi_bm.tsv"
echo "PASS: $(wc -l < "${TMP}/single_bm.tsv") rows byte-identical across single, all-branches, and multi-run sweeps."
