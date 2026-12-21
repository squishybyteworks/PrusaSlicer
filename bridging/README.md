# Bridging improvements (branch `bridging-improvements`)

Changes on top of PrusaSlicer 2.9.8 to print flat unsupported areas (bridges, lids, shelves) more cleanly.
Tuned for a Voron 2.4 R2 350 on Klipper with a CPAP part cooler, printing PETG and PLA.

## What changed

| Change | Setting (tab, group) | Default |
|---|---|---|
| **Bridge direction by worst span.** Tests many directions and picks the one whose worst unsupported span is shortest. A line that ends in the air instead of on a supported wall or anchor counts 4× (one free end) or 12× (both). The stock code picks the axis of least spread, or the direction with the fewest floating edges, which often gives diagonal or long lines in L-shaped or irregular holes. | Print → Infill → Advanced → *Bridge direction by shortest span* | on |
| **Bridge density.** The first bridge layer over air can leave a small gap between strands, so they cool faster and don't merge into one sagging sheet. The next layer closes the gaps. | Print → Infill → Advanced → *Bridge density* | 100 % (off) |
| **Cross the bridge on the next layer.** The solid layer printed on top of a bridge runs at 90° to the bridge strands, so each line rests on many strands instead of falling into the gaps between them. | Print → Infill → Advanced → *Cross the bridge on the next layer* | on |
| **Fan spin-up lead.** Every fan speed **increase** is moved earlier in the G-code by the blower's spin-up time (estimated from print time), so the air is already flowing when the bridge or overhang starts. A command never moves past another fan command, a tool change, a wait or custom G-code. Decreases stay where they are. | Printer → General → Cooling hardware → *Fan spin-up lead time* | 0 s (off) |
| **Bridge temperature drop.** For bridge sections that take at least *Minimum bridge time* to print, the nozzle target is lowered *drop* °C a few seconds ahead (*lead time*) and restored when the bridge ends. Bridge sections close together share one drop. | Filament → Cooling → *Lower nozzle temperature for bridges by*; Printer → General → Cooling hardware → *lead time*, *minimum bridge time* | 0 °C (off), 6 s, 4 s |

Internal bridges over sparse infill already line up with the infill below in 2.9 (`PrintObject::bridge_over_infill`), so they are unchanged.

## Recommended settings for the Voron 2.4 with CPAP

Printer preset (Voron_v2_350_afterburner):

- **Fan spin-up lead time: 2 s.** CPAP blowers take about 1.5–3 s to go from cruise to full speed. If bridges still start soft, raise it to 2.5–3 s. Klipper syncs `M106` with motion, so the G-code timing is the timing you get.
- Bridge temperature lead time: 6 s. Minimum bridge time: 4 s.

Print preset:

- Bridge density: **90 %** with thick bridges on (your profiles have them on).
- Bridge direction by shortest span: on. Cross the bridge on the next layer: on.
- Bridging angle: leave at 0 (automatic). A fixed angle (your "Extreme Overhangs" preset uses 135°) turns the direction search off.

Filament presets:

- PETG @VORON (270 °C): drop **10 °C**. PETG strings and droops when hot; 260 °C still bonds well at bridge speeds.
- PLA+ @VORON (220 °C): drop **5–10 °C**.
- Your bridge fan speeds (45 % PETG, 50 % PLA+) stay as they are. The lead time only changes *when* the fan speeds up.

## Test models

`python3 bridging/make_test_models.py` writes `bridging/models/`:

- `bridge_ladder.stl`: 10, 20, 40 and 60 mm bridges on one base. Compare sag under each deck.
- `hole_lid.stl`: a lid over an L-shaped cavity. Checks the direction search (lines should cross the 12 mm arms, not run diagonally).
- `shelf.stl`: a 15 mm shelf held by one wall only. Lines should run out from the wall.

Slice them with this build and with stock 2.9 to compare (bridge direction shows in the preview as the Bridge infill lines).

## Building on macOS (Apple silicon)

CMake 4 can't build the bundled Boost, so a CMake 3.31 lives in `.tools/` (a Python venv, not committed):

```bash
python3 -m venv .tools && .tools/bin/pip install "cmake==3.31.6"
export PATH=$PWD/.tools/bin:$PATH LC_ALL=en_US.UTF-8
cd deps && mkdir -p build && cd build
cmake .. -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
ninja
cd ../.. && mkdir -p build && cd build
cmake .. -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  -DCMAKE_PREFIX_PATH=$PWD/../deps/build/destdir/usr/local -DSLIC3R_STATIC=1 -DSLIC3R_BUILD_TESTS=1
ninja
```

Tests: `build/tests/fff_print/fff_print_tests "[Bridging],[ThermalLookahead],[PrepareInfill]"`.

## Not done yet

- **Arc overhangs** for flat shelves supported on one side only (concentric arcs growing out from the wall). This is a new fill generator and needs its own branch.
- **Sag-aware layer above the bridge** (Z or flow compensation from an estimated sag) and a span limit that adds a support pillar in the middle of very long bridges.
