// Every measurement of the sensor, wherever its depth was found, while an
// engine asks for them. The vetted grids keep their own, stricter channel.
#pragma once
#include "bridge/probe_channel.h"

namespace sj3d {
inline constexpr wchar_t scout_name[]=L"Local\\SyPlay3D.ScoutGrid.v1.%016llX";
class ScoutChannel final:public ProbeGrids<scout_name> {};
} // namespace sj3d
