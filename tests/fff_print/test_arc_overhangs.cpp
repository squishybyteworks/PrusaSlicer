#include <catch2/catch_test_macros.hpp>

#include <libslic3r/BridgeDetector.hpp>
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/ExtrusionEntityCollection.hpp>
#include <libslic3r/Fill/FillArcOverhang.hpp>
#include <libslic3r/Layer.hpp>
#include <libslic3r/Print.hpp>

#include "test_data.hpp"

using namespace Slic3r;

namespace {

// Area of the overhang (region minus support) that the arc beads cover.
double covered_share(const ExPolygon &region, const ExPolygons &supported, const Polylines &arcs, coord_t width)
{
    const ExPolygons overhang = diff_ex(ExPolygons{ region }, supported);
    const Polygons   beads    = offset(arcs, float(0.5 * width), ClipperLib::jtRound, scaled<double>(0.01), ClipperLib::etOpenRound);
    double a = 0.;
    for (const ExPolygon &e : intersection_ex(overhang, beads))
        a += e.area();
    double total = 0.;
    for (const ExPolygon &e : overhang)
        total += e.area();
    return a / total;
}

} // namespace

TEST_CASE("Bridge direction reports the share of spans ending in the air", "[ArcOverhangs]")
{
    const coord_t spacing = scaled<coord_t>(0.5);
    double share = -1.;
    SECTION("shelf held by one wall") {
        const Polygons bridge  { Polygon::new_scale({ {-1, 0}, {20, 0}, {20, 20}, {-1, 20} }) };
        const Polygons anchors { Polygon::new_scale({ {-5, -5}, {0, -5}, {0, 25}, {-5, 25} }) };
        detect_bridging_direction_min_span(bridge, anchors, spacing, &share);
        INFO("share " << share);
        REQUIRE(share > 0.9);
    }
    SECTION("hole with walls all around") {
        const Polygons hole   { Polygon::new_scale({ {0, 0}, {10, 0}, {10, 40}, {0, 40} }) };
        const Polygons bridge { expand(hole, scaled<float>(1.)) };
        detect_bridging_direction_min_span(bridge, diff(bridge, hole), spacing, &share);
        INFO("share " << share);
        REQUIRE(share < 0.05);
    }
}

TEST_CASE("Arc overhang generator", "[ArcOverhangs]")
{
    ArcOverhang::Params params;
    params.width          = scaled<coord_t>(0.45);
    params.overlap        = 0.5;
    params.segment_length = scaled<coord_t>(0.3);
    const double step = 0.5 * double(params.width);

    // A 40 mm long shelf sticking out 15 mm from a wall along y = 0. The fill region reaches 1 mm into the wall.
    const ExPolygon  region    { Polygon::new_scale({ {0, -1}, {40, -1}, {40, 15}, {0, 15} }) };
    const ExPolygons supported { ExPolygon{ Polygon::new_scale({ {-5, -5}, {45, -5}, {45, 0}, {-5, 0} }) } };

    SECTION("shelf on one wall") {
        const ArcOverhang::Result result = ArcOverhang::generate(region, supported, params);
        REQUIRE(! result.arcs.empty());

        THEN("the arcs cover the overhang") {
            const double share = covered_share(region, supported, result.arcs, params.width);
            INFO("covered " << share);
            REQUIRE(share > 0.95);
        }
        THEN("the arcs stay inside the region") {
            const ExPolygons inside = offset_ex(ExPolygons{ region }, scaled<float>(0.01));
            for (const Polyline &arc : result.arcs)
                for (const Point &p : arc.points)
                    REQUIRE(std::any_of(inside.begin(), inside.end(), [&p](const ExPolygon &e) { return e.contains(p); }));
        }
        THEN("every arc rests on the support or on arcs printed before it") {
            Polygons held = expand(supported, float(1.5 * step + SCALED_EPSILON));
            for (const Polyline &arc : result.arcs) {
                const Polylines unsupported = diff_pl(Polylines{ arc }, held);
                double free_len = 0.;
                for (const Polyline &pl : unsupported)
                    free_len += pl.length();
                REQUIRE(free_len < 2. * SCALED_EPSILON * double(arc.points.size()));
                append(held, offset(Polylines{ arc }, float(1.5 * step + SCALED_EPSILON), ClipperLib::jtRound, scaled<double>(0.01), ClipperLib::etOpenRound));
                held = union_(held);
            }
        }
        THEN("the part over the wall is left for ordinary bridge lines") {
            REQUIRE(! result.leftover.empty());
            double over_wall = 0.;
            for (const ExPolygon &e : intersection_ex(result.leftover, supported))
                over_wall += e.area();
            REQUIRE(over_wall > 0.5 * scaled(40.) * scaled(1.));
        }
    }
    SECTION("an L-shaped shelf around an outer corner") {
        // Wall along y = 0 for x in [0, 40]; the shelf also wraps 15 mm past the end of the wall.
        const ExPolygon  l_region { Polygon::new_scale({ {0, -1}, {40, -1}, {40, 0}, {55, 0}, {55, 15}, {0, 15} }) };
        const ArcOverhang::Result result = ArcOverhang::generate(l_region, supported, params);
        REQUIRE(! result.arcs.empty());
        const double share = covered_share(l_region, supported, result.arcs, params.width);
        INFO("covered " << share);
        REQUIRE(share > 0.9);
    }
    SECTION("no support: nothing to grow from") {
        const ArcOverhang::Result result = ArcOverhang::generate(region, ExPolygons{}, params);
        REQUIRE(result.arcs.empty());
        REQUIRE(result.leftover.size() == 1);
    }
}

TEST_CASE("Arc overhangs in a sliced shelf", "[ArcOverhangs]")
{
    // A 5 mm wall, 20 mm tall, with a 15 mm shelf sticking out at the top (3 mm thick).
    TriangleMesh wall(its_make_cube(5., 30., 20.));
    TriangleMesh shelf(its_make_cube(17., 30., 3.));
    shelf.translate(3.f, 0.f, 20.f);
    wall.merge(shelf);

    auto bridge_layer_fills = [&wall](bool arc_overhangs, size_t &marked_surfaces, size_t &arc_collections, double bridge_angle = 0.) {
        Print print;
        Test::init_and_process_print({ wall }, print, {
            { "arc_overhangs",      arc_overhangs ? "1" : "0" },
            { "layer_height",       0.2 },
            { "first_layer_height", 0.2 },
            { "perimeters",         2 },
            { "fill_density",       "20%" },
            { "bridge_angle",       bridge_angle },
        });
        marked_surfaces = 0;
        arc_collections = 0;
        for (const Layer *layer : print.objects().front()->layers())
            for (const LayerRegion *layerm : layer->regions()) {
                for (const Surface &s : layerm->fill_surfaces())
                    marked_surfaces += s.arc_overhang;
                for (const ExtrusionEntity *ee : layerm->fills()) {
                    auto *eec = dynamic_cast<const ExtrusionEntityCollection *>(ee);
                    if (eec != nullptr && eec->no_sort && eec->entities.size() > 20 &&
                        eec->entities.front()->role() == ExtrusionRole::BridgeInfill)
                        ++ arc_collections;
                }
            }
    };

    size_t marked = 0, arcs = 0;
    SECTION("option on") {
        bridge_layer_fills(true, marked, arcs);
        INFO("marked " << marked << " arc collections " << arcs);
        REQUIRE(marked >= 1);
        REQUIRE(arcs >= 1);
    }
    SECTION("option on, fixed bridging angle") {
        bridge_layer_fills(true, marked, arcs, 135.);
        INFO("marked " << marked << " arc collections " << arcs);
        REQUIRE(marked >= 1);
        REQUIRE(arcs >= 1);
    }
    SECTION("option off") {
        bridge_layer_fills(false, marked, arcs);
        REQUIRE(marked == 0);
        REQUIRE(arcs == 0);
    }
}

TEST_CASE("Turning arc overhangs on re-slices an already sliced print", "[ArcOverhangs]")
{
    // The GUI keeps the sliced print and only invalidates the steps a changed option affects.
    TriangleMesh wall(its_make_cube(5., 30., 20.));
    TriangleMesh shelf(its_make_cube(17., 30., 3.));
    shelf.translate(3.f, 0.f, 20.f);
    wall.merge(shelf);

    auto count_arc_collections = [](const Print &print) {
        size_t n = 0;
        for (const Layer *layer : print.objects().front()->layers())
            for (const LayerRegion *layerm : layer->regions())
                for (const ExtrusionEntity *ee : layerm->fills())
                    if (auto *eec = dynamic_cast<const ExtrusionEntityCollection *>(ee);
                        eec != nullptr && eec->no_sort && eec->entities.size() > 20 &&
                        eec->entities.front()->role() == ExtrusionRole::BridgeInfill)
                        ++ n;
        return n;
    };

    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "arc_overhangs",      "0" },
        { "layer_height",       0.2 },
        { "first_layer_height", 0.2 },
        { "perimeters",         2 },
        { "fill_density",       "20%" },
    });
    Print print;
    Model model;
    Test::init_print({ wall }, print, model, config);
    print.process();
    REQUIRE(count_arc_collections(print) == 0);

    config.set_deserialize_strict({ { "arc_overhangs", "1" } });
    print.apply(model, config);
    print.process();
    REQUIRE(count_arc_collections(print) >= 1);

    config.set_deserialize_strict({ { "arc_overhangs", "0" } });
    print.apply(model, config);
    print.process();
    REQUIRE(count_arc_collections(print) == 0);
}
