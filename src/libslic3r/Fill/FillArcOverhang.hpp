///|/ PrusaSlicer is released under the terms of the AGPLv3 or higher
///|/
#ifndef slic3r_FillArcOverhang_hpp_
#define slic3r_FillArcOverhang_hpp_

#include <cstddef>

#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Polyline.hpp"

namespace Slic3r::ArcOverhang {

// Arc overhangs: fill a bridge that is held on one side only (a shelf sticking out of a wall) with concentric
// arcs that grow outward from the supported edge. Each arc is laid next to the previous one, overlapping it by
// `overlap` of the extrusion width, so every point of a new arc rests on an arc (or on the support) that is
// already printed. Nothing ends in the air the way straight bridge lines over a shelf do.
//
// The arcs come in "trees": circles of growing radius around a seed point on the edge of the support. A tree
// grows until its circles no longer meet any reachable unfilled area. If part of the overhang is still empty,
// a new tree is seeded on the edge of what is filled now (the support plus the earlier arcs), until nothing
// worth filling is left or no seed can reach it.
struct Params {
    // Extrusion width of an arc (scaled).
    coord_t width          { 0 };
    // Share of the width by which each arc overlaps the previous one (0.5 = 50 %).
    double  overlap        { 0.5 };
    // Arcs are approximated by straight segments of about this length (scaled); short arcs get at least 16
    // segments per full circle.
    coord_t segment_length { 0 };
    // Limits that keep pathological shapes fast.
    size_t  max_trees      { 64 };
    size_t  max_arcs       { 20000 };
};

struct Result {
    // Arc centerlines in print order: every arc rests on the support or on arcs before it.
    Polylines  arcs;
    // Parts of `region` not covered by the arcs (the part over the support, plus any area no arc could reach).
    // Fill them with ordinary bridge lines.
    ExPolygons leftover;
};

// region:    the bridge area to fill (fill area, inside the perimeters).
// supported: what holds the arcs: the slices of the layer below, near the region.
// If no arc can be anchored, `arcs` is empty and `leftover` is the whole region.
Result generate(const ExPolygon &region, const ExPolygons &supported, const Params &params);

} // namespace Slic3r::ArcOverhang

#endif // slic3r_FillArcOverhang_hpp_
