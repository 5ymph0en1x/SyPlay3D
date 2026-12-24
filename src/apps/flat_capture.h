// Key C while the picture is flat: the colour as the survey sees it, and what
// the sensor measured during two seconds. In relief the capture holds the picture:
// only the measures are kept, on the depth that was chosen and on the others.
// Files are written by another thread.
#pragma once
#include <dxgiformat.h>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "bridge/scout_channel.h"
#include "core/color_space.h"

namespace sj3d {
// The raw bytes of one picture, rows packed.
struct FlatPicture {
    uint32_t width=0,height=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    ColorSpace space=ColorSpace::Sdr;
    std::vector<uint8_t> bytes;
};
std::vector<uint8_t> flat_rgba(const FlatPicture& picture);     // empty for an unknown format

class FlatCapture {
public:
    static constexpr double duration_ms=2000.;
    static constexpr unsigned limit=48;
    // False while one is under way. `stem` names the .png and the folder, `title` opens the report.
    bool start(LONG64 producer,uint32_t generation,std::filesystem::path stem,double now,FlatPicture picture={},
               std::string title="Flat capture");
    // How many grids were written, once, when everything is on the disk.
    std::optional<unsigned> tick(double now);
    bool busy() const { return running_ || writing_.valid(); }
    const std::string& report() const { return report_; }
private:
    using Grids=std::vector<std::unique_ptr<ProbeGrid>>;
    struct Written { unsigned count=0; std::string report; };
    static Written write(const std::filesystem::path& stem,const FlatPicture& picture,const Grids& grids,bool attached,
                         const std::string& title);
    ScoutChannel channel_;
    ProbeGrid scratch_{};
    Grids grids_;
    FlatPicture picture_;
    std::filesystem::path stem_;
    std::string report_,title_;
    double until_=0;
    bool running_=false,attached_=false;
    std::future<Written> writing_;
};
} // namespace sj3d
