#!/usr/bin/env bash
# full_card_config.sh <suite/name> <results_dir> <out.toml> [slot_capacity]
# The full card's config for one design: its D6 config plus sw_flat's knobs for the device's arithmetic (the WA gradient
# is float on the AIE, so no wa_arith). A slot_capacity below the device's 1048576 cuts a small design into several
# chunks. Meow.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
python3 "$HERE/d6_config.py" "$1" "$2" "$3"
[[ -z ${4:-} ]] || sed -i "s/^\[params\]\$/[params]\nslot_capacity = $4/" "$3"
cat >> "$3" <<'TOML'

[sw_flat]
wa_sums = "tree"
grad_merge = "stream"
hpwl = "fixed"
wa_exp = "lut"
reductions = "lanes"
combine = "per_axis"
slot_order = ["deposit"]
overflow_map = "snapshot"
fixed_base = "exact"
deposit = "fixed"
bin_index = "multiply"
force_sum = "separable"
TOML
