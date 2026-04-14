#!/bin/bash
set -e

# ===========================================================================
# AB3DMOT Benchmark — Automated Evaluation Script
#
# Delegates to run_stress.sh which runs the 0001_stress sequence
# (KITTI 0001 x100 ≈ 44,700 frames) against all 7 storage backends.
# Output: output/ab3dmot/ab3dmot_stress_results.csv
# ===========================================================================

SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" >/dev/null 2>&1 && pwd )"
exec bash "${SCRIPT_DIR}/run_stress.sh" "$@"
