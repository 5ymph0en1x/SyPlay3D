#include "core/autocalibrate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

#include <windows.h>

namespace sj3d {
namespace {

float percentile(std::vector<float> sample, float p) {
    if (sample.empty()) return 0;
    std::sort(sample.begin(), sample.end());
    const float i = float(sample.size() - 1) * p;
    return std::lerp(sample[size_t(i)], sample[size_t(std::ceil(i))], i - std::floor(i));
}

int bright(const uint8_t* p) { return std::max({p[0], p[1], p[2]}); }

int level(const uint8_t* p, bool pq) {
    if (!pq) return bright(p) * 4;
    uint32_t v;
    std::memcpy(&v, p, sizeof v);
    return int(std::max({v & 1023, (v >> 10) & 1023, (v >> 20) & 1023}));
}

// One vote per scene, not per pixel. Follow the renderer's two constraints
// (CS_Gauge and CS_Aim). Old files have no separate range metadata.
float plane_of(const FrameData& f) {
    std::vector<float> all, seen;
    const auto step = std::max(1u, f.depth_height / 120);
    const auto [reverse, from, to] = f.layout;
    for (unsigned y = 0; y < f.depth_height; y += step) {
        for (unsigned x = 0; x < f.depth_width; x += step) {
            const float hw = f.depth[y * f.depth_width + x];
            if (!(hw >= 0 && hw <= 1) || (from < to && hw >= from && hw <= to)) continue;
            const float q = reverse ? hw : 1 - hw;
            if (q > 0.5f) continue;
            all.push_back(q);
            const float u = 2.f * float(x) / float(f.depth_width) - 1;
            const float v = 2.f * float(y) / float(f.depth_height) - 1;
            const float r = u * u + v * v;
            seen.insert(seen.end(), r < 0.16f ? 4 : r < 0.5f ? 2 : 1, q);
        }
    }
    // Test the whole scene for useful depth, before estimating its plane.
    // A flat background behind nearer objects still contains geometry
    // for the orientation and blend measurements.
    if (all.size() < 64 || percentile(all, .95f) - percentile(all, .05f) < .00001f)
        return 0;
    // Same scene split as CS_Aim. The recorded profile must not bake the
    // transient foreground into the bounds of the adaptive plane.
    const auto bin=[](float q) {
        return std::clamp(int(std::floor((std::log2(std::max(q,1e-6f))+14)*8)),0,111);
    };
    std::array<size_t,112> count{}, weight{};
    for (float q:all) ++count[bin(q)];
    for (float q:seen) ++weight[bin(q)];
    size_t pixels=0, focus=0;
    int last=-1;
    for (int j=0;j<int(count.size());++j) {
        if (!count[j]) continue;
        if (last>0 && j-last>=int(std::ceil(std::log2(6.)*8)) &&
            4*pixels>=3*all.size() && 4*focus>=3*seen.size()) {
            const auto detached=[&](float q){return bin(q)>last;};
            std::erase_if(all,detached);
            std::erase_if(seen,detached);
            break;
        }
        pixels+=count[j]; focus+=weight[j]; last=j;
    }
    return std::max(percentile(seen, .75f), percentile(all, .95f) / 1.65f);
}

// Observed PQ highlights, not the largest individual channel outlier.
float highlight_of(const FrameData& f) {
    std::array<int, 1024> hist{};
    int n = 0;
    for (size_t i = 0; i < f.rgba.size(); i += 4 * 13) {
        ++hist[level(f.rgba.data() + i, true)];
        ++n;
    }
    int v = 1023;
    for (int skip = n / 1000; v && skip >= hist[v]; --v) skip -= hist[v];
    const double m = std::pow(v / 1023., 1 / 78.84375);
    return float(10000 * std::pow(std::max(m - .8359375, 0.) / (18.8515625 - 18.6875 * m),
                                  1 / .1593017578125));
}

// The layer tells us where to look for edges. Match their direction in
// the final (possibly HDR) picture, where the background is unknown.
struct Vec { float x, y; };
struct Edge { Vec pos, direction; };

class Alignment {
public:
    explicit Alignment(const FrameData& f) : w(int(f.width)), h(int(f.height)) {
        const int n = w * h;
        std::vector<uint16_t> scene(n);
        std::vector<uint8_t> ui(n);
        for (int i = 0; i < n; ++i) {
            scene[i] = uint16_t(level(&f.rgba[4 * i], f.color_space == ColorSpace::Pq));
            ui[i] = uint8_t(bright(&f.layer[4 * i]));
        }
        gradient.resize(n);
        for (int y = 1; y < h - 1; ++y) {
            for (int x = 1; x < w - 1; ++x) {
                const int i = y * w + x;
                const float dx = float(scene[i+1] - scene[i-1]), dy = float(scene[i+w] - scene[i-w]);
                const float norm = std::sqrt(dx*dx + dy*dy + 40*40);
                gradient[i] = {dx / norm, dy / norm};
                const float a = float(ui[i+1] - ui[i-1]), b = float(ui[i+w] - ui[i-w]);
                const float len = a*a + b*b;
                if (len < 35*35) continue;
                const float u = (2.f * float(x) + 1) / float(w) - 1;
                const float v = (2.f * float(y) + 1) / float(h) - 1;
                if (std::abs(u*v) < .14f || std::max(std::abs(u), std::abs(v)) > .98f) continue;
                edges.push_back({{u,v}, {a / std::sqrt(len), b / std::sqrt(len)}});
            }
        }
    }

    bool enough() const { return edges.size() >= size_t(std::max(100, h / 3)); }

    float score(Vec curve, size_t samples = 16000) const {
        float sum = 0;
        int valid = 0, tested = 0;
        const size_t step = std::max(size_t(1), edges.size() / samples);
        for (size_t i = 0; i < edges.size(); i += step) {
            const auto [p, d] = edges[i];
            ++tested;
            // Invert layer_place in interface.hlsl, at pixel centres.
            float x = p.x, y = p.y;
            for (int j = 0; j < 3; ++j) {
                x = p.x / (1 - curve.x*y*y);
                y = p.y / (1 - curve.y*x*x);
            }
            x = (x+1) * float(w) * .5f - .5f;
            y = (y+1) * float(h) * .5f - .5f;
            if (!(x >= 1 && x < float(w-2) && y >= 1 && y < float(h-2))) continue;
            ++valid;
            const int k = int(y)*w + int(x);
            const float tx = x - float(int(x)), ty = y - float(int(y));
            auto dot = [&](int at) { return d.x*gradient[at].x + d.y*gradient[at].y; };
            sum += (1-ty) * ((1-tx)*dot(k) + tx*dot(k+1))
                 + ty * ((1-tx)*dot(k+w) + tx*dot(k+w+1));
        }
        return valid && valid * 4 >= tested * 3 ? sum / float(valid) : 0;
    }

    Vec fit() const {
        struct Grid { float spacing; int radius; size_t samples; };
        const Grid grids[] = {{.005f,24,1000},{.001f,6,3000},{.0002f,6,8000},{.00005f,5,12000}};
        Vec best{};
        for (auto [step, radius, samples] : grids) {
            const Vec centre = best;
            float top = score(centre, samples);
            for (int i = -radius; i <= radius; ++i)
                for (int j = -radius; j <= radius; ++j) {
                    const Vec trial{centre.x + step*float(i), centre.y + step*float(j)};
                    const float value = score(trial, samples);
                    if (value > top) {
                        top = value;
                        best = trial;
                    }
                }
        }
        return best;
    }
private:
    int w, h;
    std::vector<Vec> gradient;
    std::vector<Edge> edges;
};

// A conservative CPU probe of its own for a game that pins objectives on its world: a
// gold ring, stem, open sides and a two-sided caption. The engine looks for no drawing
// (markers.hlsl), and goes without this.
bool has_marker(const FrameData& f) {
    const int w = int(f.width), h = int(f.height);
    if (h < 540 || w > 8192 || h > 8192) return false;
    const float scale = float(h) / 1440;
    auto ink = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return 0;
        const auto* c = &f.layer[(y*w+x)*4];
        return c[1] > .40f*c[0] && c[1] < .69f*c[0] && c[2] < .22f*c[0] ? int(c[0]) : 0;
    };
    for (int y = h*6/100; y < h*94/100; ++y) {
        for (int x = w/25; x < w-w/25; ++x) {
            if (ink(x,y) < 51) continue;
            auto at = [&](float u, float v) {
                return ink(x + int(std::round(u*scale)), y + int(std::round(v*scale))) > 30;
            };
            for (float r : {10.1f, 14.5f}) {
                if (!at(0,-.46f*r) || at(.52f*r,0) || at(-.52f*r,0)) continue;
                int rim = 0;
                for (int i = -1; i <= 1; ++i)
                    for (int j = -1; j <= 1; ++j) {
                        if (!i && !j) continue;
                        const float u = float(i) * (j ? .707f : 1.f);
                        const float v = float(j) * (i ? .707f : 1.f);
                        rim += at(u*r,v*r) || at(u*(r-1),v*(r-1)) || at(u*(r+1),v*(r+1));
                    }
                if (rim < 7) continue;
                int side = 0, left = 0, right = 0;
                for (float j = -9; j <= 9; j += 3)
                    for (float i = 19; i <= 31; i += 3) side += at(-i,j) + at(i,j);
                for (float j = 31; j <= 44; j += 3)
                    for (float i = 2; i <= 26; i += 4) {
                        left += at(-i,j);
                        right += at(i,j);
                    }
                if (side <= 5 && std::min(left,right) >= 3 && left+right >= 12) return true;
            }
        }
    }
    return false;
}

// Recurring edges in the middle of the picture. Keep the two signs apart
// so unrelated texture in a moving scene does not accumulate as a line.
class Sight {
public:
    void add(const FrameData& f) {
        if (width != int(f.width) || height != int(f.height)) {
            width = int(f.width);
            height = int(f.height);
            frames = 0;
            w = width / 3;
            h = height * 2 / 5;
            counts.assign(w * h, {});
        }
        if (frames >= 48) return;
        ++frames;
        const int radius = std::max(1, height / 480);
        const bool pq = f.color_space == ColorSpace::Pq;
        auto light = [&](int i) {
            if (!f.layer.empty()) return bright(&f.layer[i*4]);
            auto value = [&](const uint8_t* p) {
                return pq ? level(p,true) / 4 : (p[0] + p[1] + p[2]) / 3;
            };
            const int a = value(&f.rgba[i*4]);
            return f.clean.empty() ? a : std::abs(a - value(&f.clean[i*4]));
        };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int k = (y+(height-h)/2)*width + x+(width-w)/2;
                const int diff = 4*light(k) - light(k-radius) - light(k+radius)
                              - light(k-width*radius) - light(k+width*radius);
                if (std::abs(diff) >= 44) ++counts[y*w+x][diff > 0];
            }
    }

    void estimate(Calibration& out) const {
        out.sight_frames = frames;
        if (frames < 5) return;
        struct Point { int x,y,sign; };
        std::vector<Point> points;
        std::vector<int8_t> mask(counts.size());
        for (int i = 0; i < w*h; ++i) {
            auto [a,b] = counts[i];
            if (std::max(a,b) * 2 <= frames) continue;
            const int sign = a > b ? -1 : 1;
            points.push_back({i%w, i/w, sign});
            mask[i] = int8_t(sign);
        }
        // Every pair of opposite pixels nominates a half-pixel centre.
        // The two other corners must agree (both mirror symmetries).
        if (points.size() < 12 || points.size() > 6000) return;
        const int span = std::max(12, height / 7);
        std::vector<int> votes(4*w*h);
        int score = 0, cx = 0, cy = 0;
        for (const Point& a : points)
            for (const Point& b : points) {
                if (a.sign != b.sign || std::abs(a.x-b.x) > span || std::abs(a.y-b.y) > span)
                    continue;
                if (mask[a.y*w+b.x] != a.sign || mask[b.y*w+a.x] != a.sign) continue;
                const int x = a.x+b.x, y = a.y+b.y;
                const int count = ++votes[y*2*w+x];
                if (count > score) { score = count; cx = x; cy = y; }
            }
        if (score < 12) return;
        int nearby = 0;
        for (const Point& p : points) {
            const int dx = std::abs(p.x*2-cx), dy = std::abs(p.y*2-cy);
            if (std::max(dx,dy) <= span) ++nearby;
        }
        // Do not pick one of several equally persistent symmetric widgets.
        if (score*3 < nearby) return;
        for (int i = 0; i < 4*w*h; ++i)
            if (votes[i]*2 > score && std::max(std::abs(i%(2*w)-cx),std::abs(i/(2*w)-cy)) > span)
                return;
        out.sight_pixels = score;
        out.learned.sight_x = float(2*((width-w)/2)+cx+1) / float(2*width);
        out.learned.sight_y = float(2*((height-h)/2)+cy+1) / float(2*height);
    }
private:
    int width = 0, height = 0, w = 0, h = 0, frames = 0;
    std::vector<std::array<uint8_t,2>> counts;
};

uint64_t fingerprint(const FrameData& f) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t i = 0; i < f.rgba.size(); i += 4*257) {
        uint32_t v;
        std::memcpy(&v, &f.rgba[i], sizeof v);
        hash = (hash ^ v) * 1099511628211ull;
    }
    return hash;
}

}  // namespace

struct AutoCalibrate::State {
    Calibration stats;
    std::unordered_set<uint64_t> seen;
    std::vector<float> planes, highlights, before, after;
    Sight sight;
    Vec curve{};

    void match(const FrameData& f) {
        Alignment a(f);
        if (!a.enough()) return;
        if (stats.fitted < 2) {
            const Vec fit = a.fit();
            const float value = a.score(fit);
            if (value < .35f || value < a.score({}) + .08f) return;
            if (!stats.fitted || std::max(std::abs(fit.x-curve.x), std::abs(fit.y-curve.y)) > .003f) {
                curve = fit;
                stats.fitted = 1;
            } else {
                curve = {(fit.x+curve.x)/2, (fit.y+curve.y)/2};
                ++stats.fitted;
            }
        } else {
            // Frozen coefficients, evaluated only on unseen pictures.
            const float ref = a.score({}), value = a.score(curve);
            before.push_back(ref);
            after.push_back(value);
            stats.validation_frames.push_back(stats.pictures);
            ++stats.checked;
            if (value >= .35f && value > ref + .08f) ++stats.confirmed;
        }
    }
};

AutoCalibrate::AutoCalibrate() : state_(std::make_unique<State>()) {}
AutoCalibrate::~AutoCalibrate() = default;

float AutoCalibrate::alignment(const FrameData& f, float curve_x, float curve_y) {
    if (f.width < 32 || f.height < 32 || size_t(f.width)*f.height > 4096*2304 ||
        f.rgba.size() != size_t(f.width)*f.height*4 || f.layer.size() != f.rgba.size() ||
        !(std::abs(curve_x) <= .3f && std::abs(curve_y) <= .3f)) return 0;
    return Alignment(f).score({curve_x,curve_y});
}

void AutoCalibrate::observe(const FrameData& f) {
    auto& s = *state_;
    auto& c = s.stats;
    ++c.pictures;
    if (f.width < 32 || f.height < 32 || f.width > 8192 || f.height > 8192 ||
        size_t(f.width)*f.height > 4096*2304 || f.rgba.size() != size_t(f.width)*f.height*4 ||
        (!f.clean.empty() && f.clean.size() != f.rgba.size()) ||
        (!f.layer.empty() && f.layer.size() != f.rgba.size()) ||
        f.depth_width > 16384 || f.depth_height > 16384 ||
        f.depth.size() != size_t(f.depth_width)*f.depth_height ||
        (f.color_space != ColorSpace::Sdr && f.color_space != ColorSpace::Pq)) {
        ++c.flat;
        return;
    }
    float coverage = 0;
    if (!f.layer.empty()) {
        int visible = 0, total = 0;
        for (size_t i = 3; i < f.layer.size(); i += 4*31) {
            visible += f.layer[i] > 64;
            ++total;
        }
        coverage = float(visible) / float(total);
        if (coverage > .50f) { ++c.opaque; return; }
    }
    const float plane = plane_of(f);
    if (plane < .00001f) { ++c.flat; return; }
    if (!s.seen.insert(fingerprint(f)).second) { ++c.duplicates; return; }
    ++c.scenes;
    c.reversed += f.layout.reversed;
    c.layers += !f.layer.empty();
    c.clean += !f.clean.empty();
    const auto analysis=analyse_layers(f);
    c.flip_y.add(analysis.flip_y);
    c.linear.add(analysis.linear);
    s.planes.push_back(plane);
    if (!f.layer.empty() && coverage < .001f) return;
    s.sight.add(f);
    if (f.color_space == ColorSpace::Pq) s.highlights.push_back(highlight_of(f));
    if (!f.layer.empty()) {
        s.match(f);
        c.markers += has_marker(f);
    }
}

Calibration AutoCalibrate::result() const {
    const auto& s = *state_;
    Calibration r = s.stats;
    s.sight.estimate(r);
    r.uncorrected = percentile(s.before, .5f);
    r.alignment = percentile(s.after, .5f);
    if (r.checked >= 2 && r.confirmed * 5 >= r.checked * 4) {
        // The finest grid spacing is 0.00005. Report the mean of two fits
        // without the noise from rounding their binary representation.
        r.learned.curve_x = std::round(s.curve.x * 40000) / 40000;
        r.learned.curve_y = std::round(s.curve.y * 40000) / 40000;
    }
    if (r.markers >= 3) r.learned.objective_markers = 1.f;
    if (r.scenes >= 8 && (r.reversed == 0 || r.reversed == r.scenes)) {
        r.learned.depth_flip_y=r.flip_y.consensus();
        r.learned.hud_linear=r.linear.consensus();
        r.near_low = percentile(s.planes, .10f);
        r.near_high = percentile(s.planes, .90f);
        // Favour a slightly nearer fallback. Let the moving plane take over
        // when typical close and distant scenes differ by more than an octave.
        r.learned.convergence = percentile(s.planes, .75f);
        r.learned.follow = r.near_high > 2*r.near_low ? 1.f : 0.f;
    }
    r.hdr_frames = int(s.highlights.size());
    r.highlight = percentile(s.highlights, .5f);
    if (r.hdr_frames >= 6 && r.highlight >= 50 &&
        percentile(s.highlights,.75f) - percentile(s.highlights,.25f) < .10f*r.highlight)
        r.learned.hdr_peak = std::round(r.highlight / 10)*10;
    return r;
}

std::filesystem::path calibration_path(const std::string& executable) {
    return profile_path(executable, captures() / "AutoCalibrate");
}

void overlay_calibration(Profile& base, const Profile& measured) {
    if (measured.depth_flip_y) base.depth_flip_y=measured.depth_flip_y;
    if (measured.hud_linear) base.hud_linear=measured.hud_linear;
    if (measured.sight_x && measured.sight_y) {
        base.sight_x = measured.sight_x;
        base.sight_y = measured.sight_y;
    }
    if (measured.curve_x && measured.curve_y) {
        base.curve_x = measured.curve_x;
        base.curve_y = measured.curve_y;
    }
    if (measured.convergence && measured.follow) {
        base.convergence = measured.convergence;
        base.follow = measured.follow;
    }
    // On unless the profile says otherwise: what the player wrote there is not overruled.
    if (measured.objective_markers && !base.objective_markers)
        base.objective_markers = measured.objective_markers;
    if (measured.hdr_peak && *measured.hdr_peak >= base.hdr_white.value_or(203.f))
        base.hdr_peak = measured.hdr_peak;
}

std::string calibration_report(const Calibration& r) {
    std::ostringstream s;
    s << "# SyPlay AutoCalibrate v1\n"
      << "# Frames " << r.pictures << ", scenes " << r.scenes << ", opaque " << r.opaque
      << ", flat/unsupported " << r.flat << ", duplicates " << r.duplicates
      << "\n# Reversed " << r.reversed << ", isolated HUD " << r.layers << ", clean " << r.clean
      << "\n# Depth votes: upright " << r.flip_y.no << ", flip Y " << r.flip_y.yes
      << ". HUD blend votes: encoded " << r.linear.no << ", linear " << r.linear.yes
      << "\n# Sight: " << r.sight_pixels << " symmetric pixels on a consensus of "
      << r.sight_frames << " frames\n"
      << "# HUD curve: " << r.fitted << " fit, " << r.confirmed << "/" << r.checked
      << " validated, median alignment " << r.uncorrected << " -> " << r.alignment
      << "\n# Objective icon and caption: " << r.markers << " frames"
      << "\n# Estimated plane, p10-p90: " << r.near_low << " .. " << r.near_high
      << "\n# HDR10: " << r.hdr_frames << " frames, median p99.9 " << r.highlight
      << " nits. Peak is an estimate. Paper white and relief are user settings.\n";
    const auto& p = r.learned;
    const auto put = [&](const char* key, std::optional<float> value) {
        if (value) s << key << " = " << std::setprecision(7) << *value << '\n';
    };
    put("sight_x", p.sight_x);
    put("sight_y", p.sight_y);
    put("interface_curve_x", p.curve_x);
    put("interface_curve_y", p.curve_y);
    put("objective_markers", p.objective_markers);
    put("convergence", p.convergence);
    put("convergence_follows", p.follow);
    put("depth_flip_y", p.depth_flip_y);
    put("hud_linear", p.hud_linear);
    put("hdr_peak", p.hdr_peak);
    return s.str();
}

static void replace_profile(const std::filesystem::path& path,const std::string& text) {
    namespace fs = std::filesystem;
    auto tmp = path;
    tmp += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    try {
        std::ofstream out(tmp);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << text;
        out.close();
        fs::rename(tmp, path);
    } catch (...) {
        std::error_code ec;
        fs::remove(tmp, ec);
        throw;
    }
}

void save_calibration(const std::filesystem::path& path, const Calibration& r) {
    namespace fs = std::filesystem;
    if (!r.usable()) throw std::runtime_error("Insufficient calibration data");
    fs::create_directories(path.parent_path());
    if (fs::exists(path)) {
        std::string header;
        std::ifstream previous(path);
        if (!std::getline(previous, header) || header != "# SyPlay AutoCalibrate v1")
            throw std::runtime_error("Refusing to overwrite an unrecognised profile");
    }
    replace_profile(path,calibration_report(r));
}

LayerReview::LayerReview(const std::filesystem::path& path)
    :path_(path),stamp_(std::filesystem::last_write_time(path)) {}

bool LayerReview::observe(const LayerAnalysis& a) {
    if (seen_.size()>=goal || (!a.flip_y && !a.linear) ||
        std::find(seen_.begin(),seen_.end(),a.signature)!=seen_.end()) return false;
    seen_.push_back(a.signature);
    depth_.add(a.flip_y);
    blend_.add(a.linear);
    return seen_.size()==goal;
}

bool LayerReview::save_missing() const {
    namespace fs=std::filesystem;
    Profile existing;
    std::string err;
    if (seen_.size()!=goal || !fs::exists(path_) || fs::last_write_time(path_)!=stamp_ ||
        !load_profile(path_,existing,err) ||
        !(existing.convergence || existing.sight_y || existing.curve_y)) return false;
    const auto depth=depth_.consensus(), blend=blend_.consensus();
    const bool add_depth=depth && !existing.depth_flip_y, add_blend=blend && !existing.hud_linear;
    if (!add_depth && !add_blend) return false;
    std::ifstream in(path_);
    std::string line;
    if (!std::getline(in,line) || line!="# SyPlay AutoCalibrate v1") return false;
    std::ostringstream out;
    out<<line<<'\n';
    while (std::getline(in,line)) out<<line<<'\n';
    if (in.bad() || !in.eof()) return false;
    in.close();
    out<<"# Layer review: "<<seen_.size()<<" views, upright "<<depth_.no<<", flip Y "<<depth_.yes
       <<", encoded "<<blend_.no<<", linear "<<blend_.yes<<'\n';
    if (add_depth) out<<"depth_flip_y = "<<*depth<<'\n';
    if (add_blend) out<<"hud_linear = "<<*blend<<'\n';
    if (fs::last_write_time(path_)!=stamp_) return false;
    replace_profile(path_,out.str());
    return true;
}

}  // namespace sj3d
