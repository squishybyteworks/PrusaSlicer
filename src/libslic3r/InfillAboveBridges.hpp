#ifndef slic3r_InfillAboveBridges_hpp_
#define slic3r_InfillAboveBridges_hpp_

#include <iostream>
#include <vector>
#include "libslic3r/SurfaceCollection.hpp"

namespace Slic3r::PrepareInfill {
    using SurfaceCollectionRef = std::reference_wrapper<SurfaceCollection>;
    using SurfaceRefsByRegion = std::vector<SurfaceCollectionRef>;
    using SurfaceRefs = std::vector<SurfaceRefsByRegion>;

    // Mark the solid infill right above bridges as stSolidOverBridge. If perpendicular is set, the marked surfaces
    // get a fill angle 90 degrees to the bridge below them.
    void separate_infill_above_bridges(const SurfaceRefs &surfaces, const double expand_offset, const bool perpendicular = false);
}

#endif // slic3r_InfillAboveBridges_hpp_
