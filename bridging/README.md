# Bridging improvements (branch `bridging-improvements`)

Changes on top of PrusaSlicer 2.9.8 to print flat unsupported areas (bridges, lids, shelves) more cleanly.
Tuned for a Voron 2.4 R2 350 on Klipper with a CPAP part cooler, printing PETG and PLA.

## What changed

| Change | Setting (tab, group) | Default |
|---|---|---|
| **Bridge direction by worst span.** Tests many directions and picks the one whose worst unsupported span is shortest. A line that ends in the air instead of on a supported wall or anchor counts 4× (one free end) or 12× (both). The stock code picks the axis of least spread, or the direction with the fewest floating edges, which often gives diagonal or long lines in L-shaped or irregular holes. | Print → Infill → Advanced → *Bridge direction by shortest span* | on |
| **Bridge density.** The first bridge layer over air can leave a small gap between strands, so they cool faster and don't merge into one sagging sheet. The next layer closes the gaps. | Print → Infill → Advanced → *Bridge density* | 100 % (off) |
| **Cross the bridge on the next layer.** The solid layer printed on top of a bridge runs at 90° to the bridge strands, so each line rests on many strands instead of falling into the gaps between them. | Print → Infill → Advanced → *Cross the bridge on the next layer* | on |
| **Fan spin-up lead.** Every fan speed **increase** is moved earlier in the G-code by the blower's spin-up time (estimated from print time), so the air is already flowing when the bridge or overhang starts. Dips shorter than the spin-up time (dynamic overhang fan speeds make many) are dropped, since the blower can't follow them and they would cut the spin-up short. Nothing moves past a faster fan command, a tool change, a wait or custom G-code. Decreases stay where they are. | Printer → General → Cooling hardware → *Fan spin-up lead time* | 0 s (off) |
| **Arc overhangs** (branch `arc-overhangs`). A bridge held on one side only (a shelf sticking out of a wall) is filled with concentric arcs growing outward from the supported edge instead of straight lines that end in the air. Each arc overlaps the previous one by 50 % of the line width, so every arc rests on the wall or on an arc already printed. See *Arc overhangs* below. | Print → Infill → Advanced → *Arc overhangs* (Expert mode) | off |
| **Bridge temperature drop.** For bridge sections that take at least *Minimum bridge time* to print, the nozzle target is lowered *drop* °C a few seconds ahead (*lead time*) and restored when the bridge ends. Bridge sections close together share one drop. | Filament → Cooling → *Lower nozzle temperature for bridges by*; Printer → General → Cooling hardware → *lead time*, *minimum bridge time* | 0 °C (off), 6 s, 4 s |

Internal bridges over sparse infill already line up with the infill below in 2.9 (`PrintObject::bridge_over_infill`), so they are unchanged.

## Arc overhangs

The approach was first shown in public by Steven McCulloch's arc overhang experiments: circles of growing radius
around a point on the supported edge, printed one after the other, so each new arc lies half on the one before.

**Which bridges get arcs.** When bridges are detected (`LayerRegion::process_external_surfaces`, `merge_bridges`),
the shortest-span direction search (`detect_bridging_direction_min_span`) also reports how much of the bridge, in the
best direction it found, still has lines ending in the air. If that is at least 30 % (by length), no direction can
anchor the bridge at both ends, and the bridge surface is marked `Surface::arc_overhang`. A bridge between two walls
scores 0 %, a shelf held by one wall about 100 %. This works with a fixed bridging angle too (the "Extreme
Overhangs" preset uses 135°): the bridge is still checked for one-sided support, and the fixed angle is only used for
the straight lines around the arcs.

**How the arcs are laid out** (`src/libslic3r/Fill/FillArcOverhang.cpp`):

1. The support is the slices of the layer below, near the bridge. The overhang is the bridge minus the support.
2. A seed point is placed in the middle of the longest edge where the overhang meets the support. Circles of radius
   *step*, 2 × *step*, … are drawn around it (*step* = half the line width) and clipped to the unfilled overhang.
   Each arc may run half a line width into what is already filled, so its ends rest on it.
3. Only the parts of an arc within 1.5 × *step* of the previous arc or of the filled area are kept: nothing is
   printed over air. The circles grow until nothing is left to keep.
4. If part of the overhang is still empty (behind a corner, say), a new seed is placed on the edge of what is filled
   now (the support plus the arcs) and the next tree of arcs grows from there.
5. Arcs are printed in an order where every arc comes after the arcs it rests on. Of the arcs that may go next, the
   one closest to the nozzle goes first, so once the rings split (the two ends of a long shelf) one branch is finished
   before the next.
6. What the arcs don't cover (the strip over the wall, and any spot no arc could reach) gets ordinary bridge lines:
   the part over the wall before the arcs, the rest after them.
7. On the arc layer the arcs also take the place of the perimeters and gap fill over air. Perimeters printed before
   the arcs would hang in the air and fall; so the arcs run out to the edge of the slice, and the perimeters are cut
   where the slice has nothing below it (only on that layer, near the shelf). What stays of the perimeters rests on the
   layer below. The next layer's perimeters rest on the arcs.

Arcs are bridge infill: they use the bridge flow, bridge fan speed, the fan lead and the bridge temperature drop.
With 50 % overlap they use about twice the filament of straight bridge lines over the same area.

**Speeds** (Print → Speed, Expert mode; shown when *Arc overhangs* is on):

| Setting | Default | What it does |
|---|---|---|
| *Arc overhangs* (`arc_overhangs_speed`) | 5 mm/s | Speed of the arcs. Each arc hangs half in the air, so 3–8 mm/s. 0 = bridge speed. The straight bridge lines around the arcs keep the bridge speed. |
| *Layer above arc overhangs* (`arc_overhangs_next_layer_speed`) | 10 mm/s | Highest speed for everything on the next layer that lies over the arcs (perimeters, solid infill, gap fill), so it doesn't pull the arcs loose. The rest of that layer prints at its usual speeds. 0 = no limit. |

Keep the bridge fan at 100 %. The arcs are 0.1–0.2 mm apart, so they print as one continuous spiral of short moves;
the travel between two arcs is too short to retract.

**Results on `shelf.stl`** (same profiles as below, plus `arc_overhangs = 1`; `bridging/out/arcs.ini`):

| | Straight lines (`new.ini`) | Arcs |
|---|---|---|
| Shelf bridge (z 20.2) | 90°, out from the wall, 14.7 mm lines with one end in the air | one tree of arcs centered on the middle of the wall, out to the shelf's edges; no perimeters over air |
| Bridge extrusion length on that layer | 1244 mm | 3377 mm |
| Retractions on that layer | 1 | 2 |
| Speeds | bridge 60 mm/s | arcs 5 mm/s; z 20.4 over the arcs 10 mm/s |
| Estimated print time | 29 min 3 s | 42 min 0 s |

`hole_lid.stl` and `bridge_ladder.stl` (bridges with support on both sides) give the same G-code with the option on
or off. On `bridge_test_plate.stl`, all four one-sided shelves and the half-disc shelf get arcs; the span ladder and
the L-shaped lid keep straight lines.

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

## Bridge test plate

`bridging/bridge_test_plate.stl` (layout: `bridging/bridge_test_plate.svg`, generator: `make_test_plate.py`) puts everything
on one plate: 125 x 70 mm, about 1 h 5 min and 19 g of PETG with the Voron profile. **Print it with supports off.**
PrusaSlicer warns about floating bridge anchors and long bridges; that is what the plate tests.

- **A, span ladder:** bridges of 10, 20, 30, 40 (front row), 50 and 60 mm (second row), 8 mm above the bed, 1.2 mm
  thick decks. Ticks on top of each deck: one per 10 mm of span. Look at the sag under each deck and at strands that
  pulled loose near the pillars.
- **B, L-shaped lid:** a box whose 1.2 mm lid bridges an L-shaped cavity with 12 mm arms. The new direction search lays
  the lid's bridge lines diagonally (longest line 19.9 mm, stock 29.5 mm on this plate). Cut or snap the lid off to see
  the underside.
- **C, one-sided shelves:** shelves sticking out 5, 10, 15 and 20 mm from a 16 mm wall, held on one side only (ticks:
  one per 5 mm of depth), and a half-disc shelf of 12 mm radius on the other side. These are the arc overhang cases;
  without arc overhangs, look at how far out the shelf stays flat before it curls or droops.

To compare builds, print the plate once per build or setting, and label each print (a marker on the base of the L box)
with the build and settings.

## Test models

`python3 bridging/make_test_models.py` writes `bridging/models/`:

- `bridge_ladder.stl`: 10, 20, 40 and 60 mm bridges on one base. Compare sag under each deck.
- `hole_lid.stl`: a lid over an L-shaped cavity with 12 mm wide arms. Diagonal lines are best here: they stay under 12 × √2 ≈ 17 mm in both arms, while lines along either arm get 35–55 mm long in the other.
- `shelf.stl`: a 15 mm shelf held by one wall only. Lines should run out from the wall.

`python3 bridging/compare.py a.gcode b.gcode` prints, for every layer with bridge infill, the bridge direction, the longest bridge line, the direction of the solid layer above, how long the fan has been at bridge speed when the bridge starts, and the M104 changes.

### Results (Voron 2.4 350 profile, 0.2 mm V2 print profile, PETG @VORON)

Stock settings (`bridge_min_span_direction = 0`, `over_bridge_perpendicular = 0`, no lead) vs. the recommended ones above, same build:

| Model, layer | Stock | New |
|---|---|---|
| hole_lid, lid bridge (z 15.2) | 70°, longest line 39.5 mm | 45°, longest line 19.9 mm |
| shelf, shelf bridge (z 20.2) | 0°, along the wall: 38.4 mm lines, both ends in the air | 90°, out from the wall: 14.7 mm lines |
| bridge_ladder, decks (z 12.2) | 0°, layer above at 135° | 0°, layer above at 90°; 17 % less bridge filament (90 % density) |
| Fan at bridge speed when a bridge starts | 0 s (command at the bridge start) | 2.2–9.9 s ahead |
| Nozzle during long bridges | 270 °C | 260 °C, set 6 s ahead, 270 °C after |
| Fan commands in the ladder G-code | 248 | 89 |

Estimated print time is unchanged (within 5 s).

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

Tests: `build/tests/fff_print/fff_print_tests "[Bridging],[ThermalLookahead],[PrepareInfill],[ArcOverhangs]"`.

### Installing next to a stock PrusaSlicer

```bash
bridging/package_macos.sh
```

builds `build/package/PrusaSlicer-Bridging-<version>-arm64.dmg` (Apple silicon, macOS 13 or later). Drag
*PrusaSlicer Bridging* to Applications; it does not replace PrusaSlicer.app. It can be installed next to a stock
PrusaSlicer because:

- the app is *PrusaSlicer Bridging.app* with its own bundle identifier (`com.squishybyteworks.prusaslicer-bridging`,
  set in `version.inc`);
- its settings live in `~/Library/Application Support/PrusaSlicer-Bridging` (`SLIC3R_APP_FULL_NAME` in
  `libslic3r.h`). On first start it offers to copy the printers and presets of an installed PrusaSlicer; the
  PrusaSlicer folder is only read. Presets you change in one app don't change in the other;
- it doesn't claim the `prusaslicer://` links (Printables "Open in PrusaSlicer"), and it registers for STL, 3MF and
  G-code files only as an alternate app, so your current defaults stay;
- G-code headers still say "generated by PrusaSlicer", so Klipper/Moonraker read thumbnails and times as before.

The script signs with the Developer ID certificate and notarizes with the `squishy-notary` profile when they are in
the keychain, so the DMG also opens on another Mac without a Gatekeeper warning.

## Not done yet

- **Arc overhang overlap setting.** The overlap between arcs is fixed at 50 % of the line width.
- **Sag-aware layer above the bridge** (Z or flow compensation from an estimated sag) and a span limit that adds a support pillar in the middle of very long bridges.
