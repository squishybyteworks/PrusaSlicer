///|/ PrusaSlicer is released under the terms of the AGPLv3 or higher
///|/
// Arc overhangs, after the approach Steven McCulloch showed in his public arc overhang experiments:
// fill an overhang with circles of growing radius around a point on the supported edge.
#include "FillArcOverhang.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/libslic3r.h"

namespace Slic3r::ArcOverhang {

namespace {

// Arc tolerance of the round offsets (for jtRound, the "miter limit" argument of offset() is Clipper's arc tolerance).
const double arc_tolerance = scaled<double>(0.01);

// A full circle as a closed polyline, starting (and ending) at start_angle.
Polyline make_circle(const Point &center, double radius, double start_angle, double segment_length)
{
    const size_t n = std::max<size_t>(16, size_t(std::ceil(2. * PI * radius / segment_length)));
    Polyline out;
    out.points.reserve(n + 1);
    for (size_t i = 0; i <= n; ++ i) {
        const double a = start_angle + 2. * PI * double(i % n) / double(n);
        out.points.emplace_back(Point(Vec2d(center.cast<double>() + Vec2d(radius * std::cos(a), radius * std::sin(a)))));
    }
    return out;
}

// Clipping a closed polyline cuts it at its start point too. Join the two pieces that meet there.
void join_at_seam(Polylines &pieces, const Polyline &circle)
{
    if (pieces.size() < 2)
        return;
    const Point &seam = circle.first_point();
    const auto near_seam = [&seam](const Point &p) { return (p - seam).cast<double>().squaredNorm() < sqr(double(SCALED_EPSILON) * 4.); };
    auto it_end   = std::find_if(pieces.begin(), pieces.end(), [&](const Polyline &pl) { return near_seam(pl.last_point()); });
    auto it_begin = std::find_if(pieces.begin(), pieces.end(), [&](const Polyline &pl) { return near_seam(pl.first_point()); });
    if (it_end == pieces.end() || it_begin == pieces.end() || it_end == it_begin)
        return;
    it_end->points.insert(it_end->points.end(), it_begin->points.begin() + 1, it_begin->points.end());
    pieces.erase(it_begin);
}

// Point half way along a polyline and the direction of the polyline there.
std::pair<Point, Vec2d> middle_of(const Polyline &pl)
{
    const double half = 0.5 * pl.length();
    double acc = 0.;
    for (size_t i = 1; i < pl.points.size(); ++ i) {
        const Vec2d a = pl.points[i - 1].cast<double>();
        const Vec2d b = pl.points[i].cast<double>();
        const double l = (b - a).norm();
        if (l > 0. && acc + l >= half) {
            const Vec2d dir = (b - a) / l;
            return { Point(Vec2d(a + dir * (half - acc))), dir };
        }
        acc += l;
    }
    return { pl.first_point(), Vec2d(1., 0.) };
}

bool contains(const ExPolygons &expolygons, const Point &p)
{
    for (const ExPolygon &e : expolygons)
        if (e.contains(p))
            return true;
    return false;
}

// One arc piece of a tree and the pieces of the previous ring it rests on.
struct ArcNode {
    Polyline         arc;
    std::vector<int> parents;
    std::vector<int> children;
    size_t           waiting { 0 };
};

// Does `arc` come within `dist` of `other` anywhere? (Points of `arc` sampled, segments of `other` exact.)
bool arcs_touch(const Polyline &arc, const Polyline &other, double dist)
{
    const BoundingBox bb_other = get_extents(other).inflated(coord_t(dist));
    if (! bb_other.overlap(get_extents(arc)))
        return false;
    for (const Point &p : arc.points) {
        if (! bb_other.contains(p))
            continue;
        for (size_t i = 1; i < other.points.size(); ++ i)
            if (Line(other.points[i - 1], other.points[i]).distance_to(p) <= dist)
                return true;
    }
    return false;
}

// Print order of one tree: an arc piece may go once every piece it rests on is printed; of the pieces that may
// go, the one nearest to where the nozzle is comes next. Once the rings split (around a corner, or into the left
// and right ends of a shelf) this finishes one branch before the next, instead of jumping between them.
Polylines order_tree(std::vector<ArcNode> &nodes)
{
    Polylines out;
    out.reserve(nodes.size());
    std::vector<int> ready;
    for (int i = 0; i < int(nodes.size()); ++ i) {
        nodes[i].waiting = nodes[i].parents.size();
        if (nodes[i].waiting == 0)
            ready.push_back(i);
    }
    while (! ready.empty()) {
        size_t best = 0;
        bool   flip = false;
        if (! out.empty()) {
            const Point &last = out.back().last_point();
            double best_d = std::numeric_limits<double>::max();
            for (size_t i = 0; i < ready.size(); ++ i) {
                const Polyline &pl = nodes[ready[i]].arc;
                const double d0 = (pl.first_point() - last).cast<double>().squaredNorm();
                const double d1 = (pl.last_point()  - last).cast<double>().squaredNorm();
                if (d0 < best_d) { best_d = d0; best = i; flip = false; }
                if (d1 < best_d) { best_d = d1; best = i; flip = true; }
            }
        }
        const int id = ready[best];
        ready.erase(ready.begin() + best);
        if (flip)
            nodes[id].arc.reverse();
        out.emplace_back(std::move(nodes[id].arc));
        for (int child : nodes[id].children)
            if (-- nodes[child].waiting == 0)
                ready.push_back(child);
    }
    return out;
}

} // namespace

Result generate(const ExPolygon &region, const ExPolygons &supported, const Params &params)
{
    Result result;
    const double width = double(params.width);
    if (width <= 0. || region.empty()) {
        result.leftover = { region };
        return result;
    }
    // Distance between the centerlines of neighbouring arcs.
    const double step           = std::max(0.1, 1. - std::clamp(params.overlap, 0., 0.9)) * width;
    const double segment_length = params.segment_length > 0 ? double(params.segment_length) : width;
    const double min_arc_length = width;
    const double min_area       = 4. * width * width;

    // Where arc centerlines may run: inside the region by half a width, so the beads stay inside it.
    const ExPolygons centerline_area = shrink_ex({ region }, float(0.5 * width));
    // Only the support near the region matters.
    Polygons filled = intersection(to_polygons(supported), expand(ExPolygons{ region }, float(2. * width)));
    // Overhang: where arcs are needed.
    const ExPolygons overhang = diff_ex(centerline_area, filled);
    if (filled.empty() || overhang.empty()) {
        result.leftover = { region };
        return result;
    }

    const auto remaining_area = [&]() {
        ExPolygons r = opening_ex(diff_ex(overhang, filled), float(0.5 * step));
        r.erase(std::remove_if(r.begin(), r.end(), [min_area](const ExPolygon &e) { return e.area() < min_area; }), r.end());
        return r;
    };

    Polylines all_arcs;
    size_t    num_arcs = 0;
    for (size_t tree = 0; tree < params.max_trees && num_arcs < params.max_arcs; ++ tree) {
        const ExPolygons remaining = remaining_area();
        if (remaining.empty())
            break;
        // Arcs may run half a width into what is already filled, so their ends rest on it.
        const ExPolygons reach = intersection_ex(offset_ex(remaining, float(0.5 * width)), centerline_area);
        // Any arc point this close to the filled area rests on it.
        const Polygons filled_zone = expand(filled, float(1.5 * step));
        const BoundingBox bbox = get_extents(remaining);
        const double max_radius = (bbox.max - bbox.min).cast<double>().norm() + 2. * width;

        // Seed candidates: the middles of the edges where the remaining area meets the filled area, longest first.
        Polylines interface = intersection_pl(to_polylines(remaining), expand(filled, float(0.75 * step)));
        interface.erase(std::remove_if(interface.begin(), interface.end(), [&](const Polyline &pl) { return pl.length() < 2. * width; }), interface.end());
        std::sort(interface.begin(), interface.end(), [](const Polyline &l, const Polyline &r) { return l.length() > r.length(); });
        if (interface.size() > 8)
            interface.resize(8);

        Polylines tree_arcs;
        for (const Polyline &edge : interface) {
            std::vector<ArcNode> nodes;
            std::vector<int>     previous_ids;
            auto [seed, tangent] = middle_of(edge);
            // Start the circles on the filled side, so their seam is not inside the area being filled.
            Vec2d normal(- tangent.y(), tangent.x());
            if (! contains(remaining, Point(Vec2d(seed.cast<double>() + normal * step))))
                normal = - normal;
            const double start_angle = std::atan2(- normal.y(), - normal.x());

            Polylines previous;
            for (double radius = step; radius < max_radius && num_arcs < params.max_arcs; radius += step) {
                const Polyline circle = make_circle(seed, radius, start_angle, segment_length);
                Polylines pieces = intersection_pl(Polylines{ circle }, reach);
                join_at_seam(pieces, circle);
                // Keep only what rests on the filled area or on the previous arc.
                Polygons support = filled_zone;
                if (! previous.empty())
                    append(support, offset(previous, float(1.5 * step), ClipperLib::jtRound, arc_tolerance, ClipperLib::etOpenRound));
                pieces = intersection_pl(pieces, union_(support));
                join_at_seam(pieces, circle);
                pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [min_arc_length](const Polyline &pl) { return pl.length() < min_arc_length; }), pieces.end());
                if (pieces.empty())
                    break;
                previous = pieces;
                num_arcs += pieces.size();
                std::vector<int> ids;
                for (Polyline &pl : pieces) {
                    ArcNode node;
                    for (int prev_id : previous_ids)
                        if (arcs_touch(pl, nodes[prev_id].arc, 1.5 * step + SCALED_EPSILON)) {
                            node.parents.push_back(prev_id);
                            nodes[prev_id].children.push_back(int(nodes.size()));
                        }
                    node.arc = std::move(pl);
                    ids.push_back(int(nodes.size()));
                    nodes.emplace_back(std::move(node));
                }
                previous_ids = std::move(ids);
            }
            if (! nodes.empty()) {
                tree_arcs = order_tree(nodes);
                break;
            }
        }
        if (tree_arcs.empty())
            // No seed reaches what is left.
            break;
        // The next tree starts one step from these arcs, so it overlaps them like the arcs of one tree do.
        append(filled, offset(tree_arcs, float(0.95 * step), ClipperLib::jtRound, arc_tolerance, ClipperLib::etOpenRound));
        filled = union_(filled);
        append(all_arcs, std::move(tree_arcs));
    }

    if (all_arcs.empty()) {
        result.leftover = { region };
        return result;
    }
    const Polygons covered = offset(all_arcs, float(0.5 * width), ClipperLib::jtRound, arc_tolerance, ClipperLib::etOpenRound);
    result.leftover = opening_ex(diff_ex(ExPolygons{ region }, covered), float(0.25 * width));
    result.leftover.erase(std::remove_if(result.leftover.begin(), result.leftover.end(),
        [&width](const ExPolygon &e) { return e.area() < width * width; }), result.leftover.end());
    result.arcs = std::move(all_arcs);
    return result;
}

} // namespace Slic3r::ArcOverhang
