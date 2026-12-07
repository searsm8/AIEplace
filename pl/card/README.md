# pl/card — run the field solves on the VCK5000 and compare them

Two designs, already built (xclbin + the source tree it was built from, a "kit"):

| `DESIGN=` | what | kit |
|---|---|---|
| `geert` | Geert's 96-lane field solve (a36dce8) | `geert_card` |
| `efield` | efield_CU, 8-lane AIE FFT (8820653) | `efield_card_v7` |

## On the cluster (Geert)
```bash
git pull                                   # branch pl_algo
cd pl/card
make kit DESIGN=geert; make kit DESIGN=efield   # once: copies the kits from /pub/scratch/msears/card_kits to ~/
ssh vck                                    # the cards are there; then, in the same checkout:
make run-vck DESIGN=geert                  # ~1 min: correctness checks, 30 s timed loop, power samples
make run-vck DESIGN=efield
make report                                # resources, runtime and energy, side by side (any hacc host)
```
`make log DESIGN=...` prints the newest run's log, `make runs DESIGN=...` lists every run with its verdict, `make help`
lists the options (`RUNS`, `LOOP_S`, `XCLBIN`, `XRT_DEVICE_BDF` picks the card, default `0000:c1:00.1`).

## From WSL (Mark)
The same commands; they go over ssh (`vck` for runs, `build` for files). `report` and `analyzer` copy what they read
into `build/card/<design>/`, and `analyzer` opens vitis_analyzer locally (WSLg), so no X forwarding.

## What the numbers are
- **Resources**: routed kernel utilization (kernels only, platform excluded); DSP from the full-device report; AIE
  cores and tiles from the AIE compiler's mapping report.
- **Runtime**: after the checks the host launches back to back for `LOOP_S` seconds on data already on the card
  (`host/sw_flat/test/card_bench.hpp`); kernel ms is start to done on the host clock. Copy times to and from the card
  are shown apart.
- **Energy**: `xbutil` reads the card's three 12 V rails (V x A) every 0.4–3 s during the loop; mJ per solve = mean
  card power while looping x median kernel ms. Only ~1 sample a second, so keep `LOOP_S` at 30 or more. "Above idle"
  is not reliable at this sample count, and Geert's AIE graph runs free, so his idle window is not idle.

`make publish-kit DESIGN=...` refreshes `/pub/scratch/msears/card_kits/` after a rebuild (Mark).
