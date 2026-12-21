///|/ Copyright (c) Prusa Research 2016 - 2021 Vojtěch Bubník @bubnikv
///|/ Copyright (c) Slic3r 2014 - 2016 Alessandro Ranellucci @alranel
///|/ Copyright (c) 2015 Maksim Derbasov @ntfshard
///|/
///|/ PrusaSlicer is released under the terms of the AGPLv3 or higher
///|/
#include "BridgeDetector.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <numeric>

#include "ClipperUtils.hpp"
#include "Geometry.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ExPolygon.hpp"
#include "libslic3r/Line.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/Polyline.hpp"
#include "libslic3r/libslic3r.h"

namespace Slic3r {

BridgeDetector::BridgeDetector(
    ExPolygon         _expolygon,
    const ExPolygons &_lower_slices, 
    coord_t           _spacing) :
    // The original infill polygon, not inflated.
    expolygons(expolygons_owned),
    // All surfaces of the object supporting this region.
    lower_slices(_lower_slices),
    spacing(_spacing)
{
    this->expolygons_owned.push_back(std::move(_expolygon));
    initialize();
}

BridgeDetector::BridgeDetector(
    const ExPolygons  &_expolygons,
    const ExPolygons  &_lower_slices,
    coord_t            _spacing) : 
    // The original infill polygon, not inflated.
    expolygons(_expolygons),
    // All surfaces of the object supporting this region.
    lower_slices(_lower_slices),
    spacing(_spacing)
{
    initialize();
}

void BridgeDetector::initialize()
{
    // 5 degrees stepping
    this->resolution = PI/36.0; 
    // output angle not known
    this->angle = -1.;

    // Outset our bridge by an arbitrary amout; we'll use this outer margin for detecting anchors.
    Polygons grown = offset(this->expolygons, float(this->spacing));
    
    // Detect possible anchoring edges of this bridging region.
    // Detect what edges lie on lower slices by turning bridge contour and holes
    // into polylines and then clipping them with each lower slice's contour.
    // Currently _edges are only used to set a candidate direction of the bridge (see bridge_direction_candidates()).
	Polygons contours;
	contours.reserve(this->lower_slices.size());
	for (const ExPolygon &expoly : this->lower_slices)
		contours.push_back(expoly.contour);
    this->_edges = intersection_pl(to_polylines(grown), contours);
    
    #ifdef SLIC3R_DEBUG
    printf("  bridge has %zu support(s)\n", this->_edges.size());
    #endif
    
    // detect anchors as intersection between our bridge expolygon and the lower slices
    // safety offset required to avoid Clipper from detecting empty intersection while Boost actually found some edges
    this->_anchor_regions = intersection_ex(grown, union_safety_offset(this->lower_slices));
    
    /*
    if (0) {
        require "Slic3r/SVG.pm";
        Slic3r::SVG::output("bridge.svg",
            expolygons      => [ $self->expolygon ],
            red_expolygons  => $self->lower_slices,
            polylines       => $self->_edges,
        );
    }
    */
}

bool BridgeDetector::detect_angle(double bridge_direction_override)
{
    if (this->_edges.empty() || this->_anchor_regions.empty()) 
        // The bridging region is completely in the air, there are no anchors available at the layer below.
        return false;

    std::vector<BridgeDirection> candidates;
    if (bridge_direction_override == 0.) {
        std::vector<double> angles = bridge_direction_candidates();
        candidates.reserve(angles.size());
        for (size_t i = 0; i < angles.size(); ++ i)
            candidates.emplace_back(BridgeDirection(angles[i]));
    } else
        candidates.emplace_back(BridgeDirection(bridge_direction_override));
    
    /*  Outset the bridge expolygon by half the amount we used for detecting anchors;
        we'll use this one to clip our test lines and be sure that their endpoints
        are inside the anchors and not on their contours leading to false negatives. */
    Polygons clip_area = offset(this->expolygons, 0.5f * float(this->spacing));
    
    /*  we'll now try several directions using a rudimentary visibility check:
        bridge in several directions and then sum the length of lines having both
        endpoints within anchors */
        
    bool have_coverage = false;
    for (size_t i_angle = 0; i_angle < candidates.size(); ++ i_angle)
    {
        const double angle = candidates[i_angle].angle;

        Lines lines;
        {
            // Get an oriented bounding box around _anchor_regions.
            BoundingBox bbox = get_extents_rotated(this->_anchor_regions, - angle);
            // Cover the region with line segments.
            lines.reserve((bbox.max(1) - bbox.min(1) + this->spacing) / this->spacing);
            double s = sin(angle);
            double c = cos(angle);
            //FIXME Vojtech: The lines shall be spaced half the line width from the edge, but then 
            // some of the test cases fail. Need to adjust the test cases then?
//            for (coord_t y = bbox.min(1) + this->spacing / 2; y <= bbox.max(1); y += this->spacing)
            for (coord_t y = bbox.min(1); y <= bbox.max(1); y += this->spacing)
                lines.push_back(Line(
                    Point((coord_t)round(c * bbox.min(0) - s * y), (coord_t)round(c * y + s * bbox.min(0))),
                    Point((coord_t)round(c * bbox.max(0) - s * y), (coord_t)round(c * y + s * bbox.max(0)))));
        }

        double total_length = 0;
        double max_length = 0;
        {
            Lines clipped_lines = intersection_ln(lines, clip_area);
            for (size_t i = 0; i < clipped_lines.size(); ++i) {
                const Line &line = clipped_lines[i];
                if (expolygons_contain(this->_anchor_regions, line.a) && expolygons_contain(this->_anchor_regions, line.b)) {
                    // This line could be anchored.
                    double len = line.length();
                    total_length += len;
                    max_length = std::max(max_length, len);
                }
            }        
        }
        if (total_length == 0.)
            continue;

        have_coverage = true;
        // Sum length of bridged lines.
        candidates[i_angle].coverage = total_length;
        /*  The following produces more correct results in some cases and more broken in others.
            TODO: investigate, as it looks more reliable than line clipping. */
        // $directions_coverage{$angle} = sum(map $_->area, @{$self->coverage($angle)}) // 0;
        // max length of bridged lines
        candidates[i_angle].max_length = max_length;
    }

    // if no direction produced coverage, then there's no bridge direction
    if (! have_coverage)
        return false;
    
    // sort directions by coverage - most coverage first
    std::sort(candidates.begin(), candidates.end());
    
    // if any other direction is within extrusion width of coverage, prefer it if shorter
    // TODO: There are two options here - within width of the angle with most coverage, or within width of the currently perferred?
    size_t i_best = 0;
    for (size_t i = 1; i < candidates.size() && candidates[i_best].coverage - candidates[i].coverage < this->spacing; ++ i)
        if (candidates[i].max_length < candidates[i_best].max_length)
            i_best = i;

    this->angle = candidates[i_best].angle;
    if (this->angle >= PI)
        this->angle -= PI;
    
    #ifdef SLIC3R_DEBUG
    printf("  Optimal infill angle is %d degrees\n", (int)Slic3r::Geometry::rad2deg(this->angle));
    #endif
    
    return true;
}

std::vector<double> BridgeDetector::bridge_direction_candidates() const
{
    // we test angles according to configured resolution
    std::vector<double> angles;
    for (int i = 0; i <= PI/this->resolution; ++i)
        angles.push_back(i * this->resolution);
    
    // we also test angles of each bridge contour
    {
        Lines lines = to_lines(this->expolygons);
        for (Lines::const_iterator line = lines.begin(); line != lines.end(); ++line)
            angles.push_back(line->direction());
    }
    
    /*  we also test angles of each open supporting edge
        (this finds the optimal angle for C-shaped supports) */
    for (const Polyline &edge : this->_edges)
        if (edge.first_point() != edge.last_point())
            angles.push_back(Line(edge.first_point(), edge.last_point()).direction());
    
    // remove duplicates
    double min_resolution = PI/180.0;  // 1 degree
    std::sort(angles.begin(), angles.end());
    for (size_t i = 1; i < angles.size(); ++i) {
        if (Slic3r::Geometry::directions_parallel(angles[i], angles[i-1], min_resolution)) {
            angles.erase(angles.begin() + i);
            --i;
        }
    }
    /*  compare first value with last one and remove the greatest one (PI) 
        in case they are parallel (PI, 0) */
    if (Slic3r::Geometry::directions_parallel(angles.front(), angles.back(), min_resolution))
        angles.pop_back();

    return angles;
}

/*
static void get_trapezoids(const ExPolygon &expoly, Polygons* polygons) const
{
    ExPolygons expp;
    expp.push_back(expoly);
    boost::polygon::get_trapezoids(*polygons, expp);
}

void ExPolygon::get_trapezoids(ExPolygon clone, Polygons* polygons, double angle) const
{
    clone.rotate(PI/2 - angle, Point(0,0));
    clone.get_trapezoids(polygons);
    for (Polygons::iterator polygon = polygons->begin(); polygon != polygons->end(); ++polygon)
        polygon->rotate(-(PI/2 - angle), Point(0,0));
}
*/

// This algorithm may return more trapezoids than necessary
// (i.e. it may break a single trapezoid in several because
// other parts of the object have x coordinates in the middle)
static void get_trapezoids2(const ExPolygon& expoly, Polygons* polygons)
{
    Polygons     src_polygons = to_polygons(expoly);
    // get all points of this ExPolygon
    const Points pp = to_points(src_polygons);

    // build our bounding box
    BoundingBox bb(pp);

    // get all x coordinates
    std::vector<coord_t> xx;
    xx.reserve(pp.size());
    for (Points::const_iterator p = pp.begin(); p != pp.end(); ++p)
        xx.push_back(p->x());
    std::sort(xx.begin(), xx.end());

    // find trapezoids by looping from first to next-to-last coordinate
    Polygons rectangle;
    rectangle.emplace_back(Polygon());
    for (std::vector<coord_t>::const_iterator x = xx.begin(); x != xx.end()-1; ++x) {
        coord_t next_x = *(x + 1);
        if (*x != next_x) {
            // intersect with rectangle
            // append results to return value
            rectangle.front() = { { *x, bb.min.y() }, { next_x, bb.min.y() }, { next_x, bb.max.y() }, { *x, bb.max.y() } };
            polygons_append(*polygons, intersection(rectangle, src_polygons));
        }
    }
}

static void get_trapezoids2(const ExPolygon &expoly, Polygons* polygons, double angle)
{
    ExPolygon clone = expoly;
    clone.rotate(PI/2 - angle, Point(0,0));
    get_trapezoids2(clone, polygons);
    for (Polygon &polygon : *polygons)
        polygon.rotate(-(PI/2 - angle), Point(0,0));
}

// Coverage is currently only used by the unit tests. It is extremely slow and unreliable!
Polygons BridgeDetector::coverage(double angle) const
{
    if (angle == -1)
        angle = this->angle;

    Polygons covered;

    if (angle != -1) {
        // Get anchors, convert them to Polygons and rotate them.
        Polygons anchors = to_polygons(this->_anchor_regions);
        polygons_rotate(anchors, PI/2.0 - angle);
        
        for (ExPolygon expolygon : this->expolygons) {
            // Clone our expolygon and rotate it so that we work with vertical lines.
            expolygon.rotate(PI/2.0 - angle);            
            // Outset the bridge expolygon by half the amount we used for detecting anchors;
            // we'll use this one to generate our trapezoids and be sure that their vertices
            // are inside the anchors and not on their contours leading to false negatives.
            for (ExPolygon &expoly : offset_ex(expolygon, 0.5f * float(this->spacing))) {
                // Compute trapezoids according to a vertical orientation
                Polygons trapezoids;
                get_trapezoids2(expoly, &trapezoids, PI/2.0);
                for (const Polygon &trapezoid : trapezoids) {
                    // not nice, we need a more robust non-numeric check
                    size_t n_supported = 0;
                    for (const Line &supported_line : intersection_ln(trapezoid.lines(), anchors))
                        if (supported_line.length() >= this->spacing)
                            ++ n_supported;
                    if (n_supported >= 2) 
                        covered.push_back(std::move(trapezoid));
                }
            }
        }

        // Unite the trapezoids before rotation, as the rotation creates tiny gaps and intersections between the trapezoids
        // instead of exact overlaps.
        covered = union_(covered);
        // Intersect trapezoids with actual bridge area to remove extra margins and append it to result.
        polygons_rotate(covered, -(PI/2.0 - angle));
    	covered = intersection(this->expolygons, covered);
#if 0
        {
            my @lines = map @{$_->lines}, @$trapezoids;
            $_->rotate(-(PI/2 - $angle), [0,0]) for @lines;
            
            require "Slic3r/SVG.pm";
            Slic3r::SVG::output(
                "coverage_" . rad2deg($angle) . ".svg",
                expolygons          => [$self->expolygon],
                green_expolygons    => $self->_anchor_regions,
                red_expolygons      => $coverage,
                lines               => \@lines,
            );
        }
#endif
    }
    return covered;
}

/*  This method returns the bridge edges (as polylines) that are not supported
    but would allow the entire bridge area to be bridged with detected angle
    if supported too */
void
BridgeDetector::unsupported_edges(double angle, Polylines* unsupported) const
{
    if (angle == -1) angle = this->angle;
    if (angle == -1) return;

    Polygons grown_lower = offset(this->lower_slices, float(this->spacing));

    for (ExPolygons::const_iterator it_expoly = this->expolygons.begin(); it_expoly != this->expolygons.end(); ++ it_expoly) {    
        // get unsupported bridge edges (both contour and holes)
        Lines unsupported_lines = to_lines(diff_pl(to_polylines(*it_expoly), grown_lower));
        /*  Split into individual segments and filter out edges parallel to the bridging angle
            TODO: angle tolerance should probably be based on segment length and flow width,
            so that we build supports whenever there's a chance that at least one or two bridge
            extrusions would be anchored within such length (i.e. a slightly non-parallel bridging
            direction might still benefit from anchors if long enough)
            double angle_tolerance = PI / 180.0 * 5.0; */
        for (const Line &line : unsupported_lines)
            if (! Slic3r::Geometry::directions_parallel(line.direction(), angle)) {
                unsupported->emplace_back(Polyline());
                unsupported->back().points.emplace_back(line.a);
                unsupported->back().points.emplace_back(line.b);
            }
    }
    
    /*
    if (0) {
        require "Slic3r/SVG.pm";
        Slic3r::SVG::output(
            "unsupported_" . rad2deg($angle) . ".svg",
            expolygons          => [$self->expolygon],
            green_expolygons    => $self->_anchor_regions,
            red_expolygons      => union_ex($grown_lower),
            no_arrows           => 1,
            polylines           => \@bridge_edges,
            red_polylines       => $unsupported,
        );
    }
    */
}

std::tuple<Vec2d, double> detect_bridging_direction_min_span(const Polygons &bridge_area, const Polygons &anchors, coord_t spacing, double *free_end_share)
{
    if (free_end_share != nullptr)
        *free_end_share = 0.;
    // Penalties for a bridge line whose unsupported span ends in the air rather than on an anchor.
    // A strand anchored at one end only droops like a cantilever; one with both ends free mostly fails.
    static constexpr double one_end_free_factor  = 4.;
    static constexpr double both_ends_free_factor = 12.;
    // Upper bound on scan lines per direction, to keep huge bridges fast.
    static constexpr size_t max_scan_lines = 400;

    if (spacing <= 0)
        return detect_bridging_direction(bridge_area, anchors);
    // Only the anchors near this bridge matter; clipping keeps the point-in-polygon tests below cheap.
    const Polygons supported = intersection(anchors, expand(bridge_area, 2.f * float(spacing)));
    const Polygons overhang  = diff(bridge_area, supported);
    if (overhang.empty())
        return detect_bridging_direction(bridge_area, anchors);

    // Candidate directions: every 5 degrees, plus the directions of long edges of the overhang and their
    // perpendiculars (these catch rectangular holes and C-shaped supports exactly).
    std::vector<double> angles;
    for (int i = 0; i < 36; ++ i)
        angles.push_back(double(i) * PI / 36.);
    {
        Lines edges = to_lines(overhang);
        std::sort(edges.begin(), edges.end(), [](const Line &l, const Line &r) { return l.length() > r.length(); });
        const double min_edge_len = 3. * double(spacing);
        for (size_t i = 0; i < edges.size() && i < 32 && edges[i].length() > min_edge_len; ++ i) {
            const double a = edges[i].direction();
            angles.push_back(a);
            angles.push_back(a + 0.5 * PI);
        }
    }
    for (double &a : angles) {
        a = std::fmod(a, PI);
        if (a < 0.)
            a += PI;
    }
    std::sort(angles.begin(), angles.end());
    angles.erase(std::unique(angles.begin(), angles.end(), [](double l, double r) { return std::abs(l - r) < PI / 180.; }), angles.end());

    double best_angle = -1.;
    double best_cost  = std::numeric_limits<double>::max();
    double best_free_share = 0.;
    // (score, length) of each unsupported span.
    std::vector<std::pair<double, double>> scores;
    for (const double angle : angles) {
        // Rotate so that the bridge lines become horizontal scan lines.
        Polygons area_r     = bridge_area;
        Polygons overhang_r = overhang;
        Polygons support_r  = supported;
        polygons_rotate(area_r, -angle);
        polygons_rotate(overhang_r, -angle);
        polygons_rotate(support_r, -angle);
        const ExPolygons support_ex = union_ex(support_r);
        const std::vector<BoundingBox> support_bboxes = [&support_ex]() {
            std::vector<BoundingBox> out;
            for (const ExPolygon &e : support_ex)
                out.push_back(get_extents(e.contour));
            return out;
        }();
        // Is the point (just beyond the end of a bridge line) over something that holds the line?
        auto supported_at = [&support_ex, &support_bboxes](const Point &p) {
            for (size_t i = 0; i < support_ex.size(); ++ i)
                if (support_bboxes[i].contains(p) && support_ex[i].contains(p))
                    return true;
            return false;
        };
        const BoundingBox bbox = get_extents(area_r);
        if (! bbox.defined)
            continue;
        const coord_t height = bbox.max.y() - bbox.min.y();
        const coord_t step   = std::max<coord_t>(spacing, coord_t(height / coord_t(max_scan_lines)) + 1);
        Lines scan;
        for (coord_t y = bbox.min.y() + step / 2; y < bbox.max.y(); y += step)
            scan.emplace_back(Point(bbox.min.x() - spacing, y), Point(bbox.max.x() + spacing, y));
        if (scan.empty())
            continue;

        // Chords through the whole bridge region (overhang + anchors) and the unsupported spans on them.
        // Clipping a horizontal line keeps its y coordinate, so both sets can be matched per scan line.
        std::map<coord_t, std::vector<std::pair<coord_t, coord_t>>> chords;
        for (const Line &l : intersection_ln(scan, area_r))
            chords[l.a.y()].emplace_back(std::min(l.a.x(), l.b.x()), std::max(l.a.x(), l.b.x()));
        scores.clear();
        // Length of the spans with at least one end in the air.
        double free_len = 0.;
        const coord_t eps = std::max<coord_t>(spacing / 2, SCALED_EPSILON);
        for (const Line &l : intersection_ln(scan, overhang_r)) {
            const coord_t a = std::min(l.a.x(), l.b.x());
            const coord_t b = std::max(l.a.x(), l.b.x());
            if (b - a < spacing)
                continue;
            int free_ends = 0;
            if (auto it = chords.find(l.a.y()); it != chords.end()) {
                for (const auto &[c0, c1] : it->second)
                    if (c0 <= a + eps && b <= c1 + eps) {
                        // If the span stops short of the end of its chord, the line continues over an anchor
                        // inside the bridge region. If it runs to the chord end, the line ends at a perimeter,
                        // which holds it only if there is support right below that perimeter.
                        const coord_t y = l.a.y();
                        free_ends = int(a - c0 < eps && ! supported_at(Point(c0 - spacing, y))) +
                                    int(c1 - b < eps && ! supported_at(Point(c1 + spacing, y)));
                        break;
                    }
            } else
                free_ends = 2;
            const double len = double(b - a);
            if (free_ends > 0)
                free_len += len;
            scores.emplace_back(len * (free_ends == 0 ? 1. : free_ends == 1 ? one_end_free_factor : both_ends_free_factor), len);
        }
        if (scores.empty())
            continue;
        // Statistics weighted by span length, i.e. by the bridged area: a few short lines in a corner don't
        // make up for long lines elsewhere. The score that 95 % of the bridged area stays under decides;
        // a small share of the mean breaks ties between directions with the same worst spans.
        // (A plain mean would always favour slightly tilted lines, whose short end pieces lower it.)
        std::sort(scores.begin(), scores.end());
        double total_len = 0., weighted_sum = 0.;
        for (const auto &[score, len] : scores) {
            total_len    += len;
            weighted_sum += score * len;
        }
        double p95 = scores.back().first;
        for (double acc = 0.; const auto &[score, len] : scores) {
            acc += len;
            if (acc >= 0.95 * total_len) {
                p95 = score;
                break;
            }
        }
        const double cost = p95 + 0.05 * weighted_sum / total_len;
        if (cost < best_cost) {
            best_cost  = cost;
            best_angle = angle;
            best_free_share = free_len / total_len;
        }
    }

    if (best_angle < 0.)
        return detect_bridging_direction(bridge_area, anchors);
    if (free_end_share != nullptr)
        *free_end_share = best_free_share;
    return { Vec2d(std::cos(best_angle), std::sin(best_angle)), best_cost };
}

Polylines
BridgeDetector::unsupported_edges(double angle) const
{
    Polylines pp;
    this->unsupported_edges(angle, &pp);
    return pp;
}

}
