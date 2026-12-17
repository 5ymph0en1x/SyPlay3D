#pragma once
#include "bridge/geometry_log.h"
#include "core/depth_lifecycle.h"

namespace sj3d {
// Independent mapping. Old engines, sensors and the geometry replay keep
// their original wire formats. The producer never waits for this reader.
using DepthLifecycleLog=GeometryChannel<DepthFrame,1,true>;
} // namespace sj3d
