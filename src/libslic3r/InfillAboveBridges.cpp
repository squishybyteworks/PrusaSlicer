#include <cmath>
#include <tcbspan/span.hpp>
#include "libslic3r/InfillAboveBridges.hpp"
#include "libslic3r/ClipperUtils.hpp"

namespace Slic3r::PrepareInfill {
    struct BridgeMarker {
        ExPolygons area;
        // Angle of the bridge extrusions below, or negative if unknown.
        double     bridge_angle;
    };

    void mark_as_infill_above_bridge(const std::vector<BridgeMarker> &markers, const SurfaceRefsByRegion &layer, const bool perpendicular) {
        for (const SurfaceCollectionRef &region : layer) {
            const SurfacesPtr solids{region.get().filter_by_type(stInternalSolid)};
            if (solids.empty()) {
                continue;
            }
            // Keep the thickness and other attributes of the solid infill being split.
            Surface templ{*solids.front()};
            ExPolygons remaining{to_expolygons(solids)};
            Surfaces over_bridge;
            for (const BridgeMarker &marker : markers) {
                ExPolygons intersection{intersection_ex(remaining, marker.area, ApplySafetyOffset::No)};
                if (intersection.empty()) {
                    continue;
                }
                remaining = diff_ex(remaining, marker.area, ApplySafetyOffset::Yes);
                templ.surface_type = stSolidOverBridge;
                templ.bridge_angle = -1.;
                if (perpendicular && marker.bridge_angle >= 0.) {
                    // Lay the lines across the bridge strands, so that each line rests on many strands
                    // instead of sinking into the gaps between them.
                    templ.bridge_angle = std::fmod(marker.bridge_angle + 0.5 * M_PI, M_PI);
                }
                surfaces_append(over_bridge, std::move(intersection), templ);
            }
            if (over_bridge.empty()) {
                continue;
            }
            templ.surface_type = stInternalSolid;
            templ.bridge_angle = -1.;
            region.get().remove_type(stInternalSolid);
            region.get().append(std::move(remaining), templ);
            region.get().append(std::move(over_bridge));
        }
    }

    void separate_infill_above_bridges(const SurfaceRefs &surfaces, const double expand_offset, const bool perpendicular) {
        if (surfaces.empty()) {
            return;
        }

        const SurfaceRefsByRegion *previous_layer{&surfaces.front()};
        for (const SurfaceRefsByRegion &layer : tcb::span{surfaces}.subspan(1)) {
            std::vector<BridgeMarker> markers;
            for (const SurfaceCollectionRef &region : *previous_layer) {
                for (const Surface *bridge : region.get().filter_by_type(stBottomBridge)) {
                    markers.push_back({{bridge->expolygon}, bridge->bridge_angle});
                }
            }
            if (expand_offset > 0) {
                for (BridgeMarker &marker : markers) {
                    marker.area = offset_ex(marker.area, scale_(expand_offset));
                }
            }
            mark_as_infill_above_bridge(markers, layer, perpendicular);
            previous_layer = &layer;
        }
    }
}
