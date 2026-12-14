#include "relief/autocorrect.h"
#include "relief/nvidia_flow.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace sj3d {

bool RepairMemory::load(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > 128 || ec) return false;
    std::ifstream in(path);
    std::string version;
    RepairMemory candidate;
    if (!(in >> version) || version != "AutoCorrect-1") return false;
    for (auto& v : candidate.preference)
        if (!(in >> v) || v < -4 || v > 4) return false;
    if (!(in >> std::ws).eof()) return false;
    *this = candidate;
    return true;
}

bool RepairMemory::save(const std::filesystem::path& path) const {
    if (path.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    auto tmp = path;
    tmp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream out(tmp, std::ios::trunc);
    out << "AutoCorrect-1";
    for (int v : preference) out << ' ' << v;
    out << '\n';
    out.close();
    if (out && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    std::filesystem::remove(tmp, ec);
    return false;
}

void RepairPolicy::reset() {
    trials_.clear();
    recent_.clear();
    choices_.clear();
}

namespace {

unsigned error_of(const RepairScore& s, unsigned radius) {
    return radius == 1 ? s.narrow : s.wide;
}

bool improves(const RepairScore& s, unsigned radius) {
    // At least two independent probes and a 30% gain over leaving it alone.
    return s.samples >= 2 && s.original >= 24 * s.samples &&
           error_of(s, radius) * 10 < 7 * s.original;
}

}  // namespace

void RepairStats::decline(Refusal reason, unsigned index, const RepairScore& score,
                          unsigned radius, unsigned hits, unsigned needed) {
    auto& r = refusals[size_t(reason)];
    r = {r.count + 1, samples, index, radius, hits, needed, score};
}

std::string RepairStats::decisions(bool details) const {
    constexpr std::array names{"sparse", "gain", "waiting", "motion", "conflict",
                               "cooldown", "capacity", "vanished", "prediction", "measured"};
    static_assert(names.size() == size_t(Refusal::count));
    std::ostringstream out;
    for (size_t i = 0; i < names.size(); ++i) {
        const auto& r = refusals[i];
        if (details && !r.count) continue;
        if (out.tellp() > 0) out << (details ? " | " : " ");
        out << names[i] << '=' << r.count;
        if (!details) continue;
        const auto& s = r.score;
        out << " last #" << r.inspection << " tile " << r.index / 4 << " class " << r.index % 4
            << " probes " << s.samples << " errors " << s.original << '/' << s.narrow << '/' << s.wide;
        if (s.samples) out << " cell " << s.x << ',' << s.y;
        if (r.radius) out << " radius " << r.radius;
        if (r.needed) out << " support " << r.hits << '/' << r.needed;
        if (Refusal(i) == Refusal::measured) out << " rendered " << s.deployed;
    }
    return out.str();
}

namespace {

unsigned predecessor(const RepairScore& s, unsigned index) {
    return s.previous == RepairScore::fixed ? index : s.previous;
}

// Follow the correspondence chain, never borrowing an unrelated tile's
// observations. A missing detection is different from a failed prediction.
struct Evidence {
    unsigned hits = 0, loss = 0, consecutive = 0, strong = 0;
};

Evidence evidence(const std::deque<std::vector<RepairScore>>& frames, unsigned i,
                  unsigned radius, bool manual) {
    Evidence e;
    unsigned gaps = 0, age = 0;
    bool empty = false;
    for (auto it = frames.rbegin(); it != frames.rend() && i != RepairScore::broken; ++it) {
        const auto& s = (*it)[i];
        if (++age > (manual ? RepairPolicy::history : 5)) break;
        if (!s.samples) {
            if (empty || ++gaps > 2) break;
            empty = true;
        } else {
            if (!improves(s, radius)) break;
            empty = false;
            const unsigned loss = error_of(s, radius);
            e.loss += loss;
            ++e.hits;
            if (!gaps) {
                ++e.consecutive;
                if (e.strong + 1 == e.consecutive && s.samples >= 4 &&
                    s.original >= 128 * s.samples && loss * 5 <= 2 * s.original) ++e.strong;
            }
        }
        i = predecessor(s, i);
    }
    return e;
}

}  // namespace

void RepairPolicy::observe(std::vector<RepairScore> scores, bool manual, RepairStats& stats) {
    if (trials_.size() != scores.size()) {
        reset();
        trials_.resize(scores.size());
    }
    // Resolve conflicts before moving any state. A previous incident must
    // never spawn two trials, even when it straddles a tile boundary.
    const auto broken = RepairScore::broken;
    std::vector<unsigned> owner(scores.size(), broken);
    for (unsigned i = 0; i < scores.size(); ++i) {
        auto& s = scores[i];
        if (recent_.empty() || !s.samples) { s.previous = RepairScore::fixed; continue; }
        const unsigned p = predecessor(s, i);
        if (p >= scores.size() || p % 4 != i % 4) {
            s.previous = broken;
        } else if (s.previous != RepairScore::fixed) {
            const auto& old = recent_.back()[p];
            // Only bridge an empty observation at a stationary position.
            const int dx = int(s.from_x) - old.x, dy = int(s.from_y) - old.y;
            if (old.samples ? dx*dx + dy*dy > 9 : (s.x != s.from_x || s.y != s.from_y))
                s.previous = broken;
        }
        if (s.previous == broken) {
            stats.decline(Refusal::motion, i, s);
            continue;
        }
        if (owner[p] != broken) {
            auto& first = scores[owner[p]];
            if (first.previous != broken) stats.decline(Refusal::conflict, owner[p], first);
            first.previous = s.previous = broken;
            stats.decline(Refusal::conflict, i, s);
        } else owner[p] = i;
    }
    // Only the original dispatch tile has a measured residual. A relocated
    // trial can keep its strength but earns no vote until Verify sees it.
    auto next = trials_;
    for (unsigned i = 0; i < scores.size(); ++i) {
        auto& s = scores[i];
        if (!s.samples && owner[i] != broken) s.previous = broken;
        const unsigned p = predecessor(s, i);
        if (s.previous != RepairScore::fixed && p != broken && recent_.back()[p].samples) {
            ++stats.tracked;
            if (i != p) ++stats.moved;
        }
        if (trials_[i].radius && p != i) {
            next[i] = {};
            if (owner[i] == broken || scores[owner[i]].previous == broken)
                stats.decline(Refusal::vanished, i, s, trials_[i].radius);
        }
        if (p != broken && p != i && !trials_[i].cooldown) {
            next[i] = trials_[p];
            if (next[i].radius) ++stats.transfers;
        }
    }
    trials_.swap(next);
    if (recent_.size() == history) recent_.pop_front();
    recent_.push_back(std::move(scores));
    choices_.clear();
    const auto& now = recent_.back();
    struct Proposal { unsigned index, radius, gain; bool familiar, severe, recurrent; };
    std::vector<Proposal> proposals;
    for (unsigned i = 0; i < now.size(); ++i) {
        Trial& t = trials_[i];
        const unsigned kind = i % 4;
        int& prior = memory_.preference[kind];
        const auto& s = now[i];
        if (t.cooldown) {
            --t.cooldown;
            if (s.samples) stats.decline(Refusal::cooldown, i, s);
            continue;
        }
        if (t.radius) {
            const bool verified = predecessor(s, i) == i;
            const bool worse = verified && s.samples && s.deployed >= s.original;
            if (!improves(s, t.radius) || worse) {
                stats.decline(worse ? Refusal::measured : s.samples ? Refusal::prediction :
                              Refusal::vanished, i, s, t.radius);
                if (worse || (s.samples && error_of(s, t.radius) >= s.original)) {
                    ++stats.rollbacks;
                    if ((t.radius == 1 && prior > 0) || (t.radius == 3 && prior < 0))
                        prior += prior > 0 ? -1 : 1;
                    t = {0, 0, 8};
                } else t = {0, 0, 2};
                continue;
            }
            if (verified) ++t.wins;
            if (!t.credited && t.wins >= 10) {
                t.credited = true;
                ++stats.confirmations;
                prior = std::clamp(prior + (t.radius == 1 ? 1 : -1), -4, 4);
            }
            choices_.push_back({i / 4, kind, t.radius, std::min(t.wins + 1, 4u)});
            continue;
        }
        if (!s.samples) continue;
        if (!improves(s, 1) && !improves(s, 3)) {
            stats.decline(s.samples < 2 ? Refusal::sparse : Refusal::gain, i, s);
            continue;
        }
        ++stats.incidents;
        const auto one = evidence(recent_, i, 1, manual), three = evidence(recent_, i, 3, manual);
        const auto accepts = [&](const Evidence& e, bool familiar) {
            return e.hits >= 3 || (e.consecutive >= 2 && (manual || familiar || e.strong >= 2));
        };
        const bool a = accepts(one, prior > 0), b = accepts(three, prior < 0);
        const bool wide = a != b ? b : one.hits != three.hits ? three.hits > one.hits :
            one.loss == three.loss ? prior < 0 : three.loss < one.loss;
        const unsigned radius = wide ? 3 : 1;
        const auto& e = wide ? three : one;
        const bool familiar = wide ? prior < 0 : prior > 0;
        if (!a && !b) {
            const unsigned need = e.hits == 1 && (manual || familiar || e.strong) ? 2 : 3;
            stats.decline(Refusal::waiting, i, s, radius, e.hits, need);
            continue;
        }
        proposals.push_back({i, radius, s.original - error_of(s, radius), familiar,
                             e.strong >= 2 && e.hits == 2, e.consecutive < 3 && e.hits >= 3});
    }
    std::stable_sort(proposals.begin(), proposals.end(), [](const auto& a, const auto& b) {
        return a.gain > b.gain;
    });
    for (const auto& p : proposals) {
        if (choices_.size() >= limit) {
            stats.decline(Refusal::capacity, p.index, now[p.index], p.radius);
            continue;
        }
        trials_[p.index] = {p.radius, 0};
        choices_.push_back({p.index / 4, p.index % 4, p.radius, 1});
        if (p.familiar) ++stats.remembered;
        if (p.severe) ++stats.severe;
        if (p.recurrent) ++stats.recurrent;
        ++stats.trials;
    }
    stats.active = unsigned(choices_.size());
    stats.history = unsigned(recent_.size());
}

std::string RepairPolicy::review() const {
    unsigned best = 0, region = 0, supported = 0, radius = 0;
    if (!recent_.empty()) {
        for (unsigned i = 0; i < recent_.back().size(); ++i) {
            unsigned gain[2] = {}, hits[2] = {};
            unsigned index = i;
            for (auto it = recent_.rbegin(); it != recent_.rend() && index != RepairScore::broken; ++it) {
                const auto& s = (*it)[index];
                index = predecessor(s, index);
                for (int j = 0; j < 2; ++j) {
                    const unsigned r = j ? 3 : 1;
                    if (improves(s, r)) {
                        gain[j] += s.original - error_of(s, r);
                        ++hits[j];
                    }
                }
            }
            for (int j = 0; j < 2; ++j) if (gain[j] > best) {
                best = gain[j];
                region = i / 4;
                supported = hits[j];
                radius = j ? 3 : 1;
            }
        }
    }
    if (!best) return "no supported correction";
    return "region " + std::to_string(region) + ", radius " + std::to_string(radius) +
           ", support " + std::to_string(supported) + "/" + std::to_string(recent_.size());
}

namespace {

struct Params {
    UINT w, h, zw, zh, gx, gy, pitch, mask;
    UINT slot, available, review, columns;
    UINT flow, pad[3];
    struct Job { UINT tile, modes, pad[2]; } jobs[RepairPolicy::limit];
};
static_assert(sizeof(Params) == 320);

D3D11_TEXTURE2D_DESC shape(ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    view->GetResource(&resource);
    check(resource.As(&texture), "AutoCorrect texture");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    return desc;
}

}  // namespace

struct AutoCorrect::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11ComputeShader> inspect, prepare, apply, verify, luma;
    std::unique_ptr<NvidiaFlow> flow;
    std::string fallback;
    ComPtr<ID3D11Buffer> constants, video;
    ComPtr<ID3D11UnorderedAccessView> history;
    Texture scores, patch, targets;
    ComPtr<ID3D11Texture2D> staging;
    Params cb{};
    UINT rows = 0;
    RepairPolicy policy;
    RepairMemory initial;
    std::filesystem::path path;
    RepairStats stats;
    std::array<unsigned, size_t(Refusal::count)> reported{};
    bool pending = false, annotated = false, ready = false;
    uint64_t id = 0;
    unsigned kind = 0;
    float relief = 0;
    double last = 0, sampled = 0, marked_until = -1;

    Impl(ID3D11Device* d, const ShaderLibrary& shaders, const std::filesystem::path& file)
        : device(d), inspect(shaders.compute(d, "autocorrect.hlsl", "Inspect")),
          prepare(shaders.compute(d, "autocorrect.hlsl", "Prepare")),
          apply(shaders.compute(d, "autocorrect.hlsl", "Apply")),
          verify(shaders.compute(d, "autocorrect.hlsl", "Verify")),
          luma(shaders.compute(d, "autocorrect.hlsl", "MotionInputs")), path(file) {
        const D3D11_BUFFER_DESC b{sizeof(Params), D3D11_USAGE_DEFAULT,
                                  D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        check(d->CreateBuffer(&b, nullptr, &constants), "AutoCorrect parameters");
        if (!path.empty() && initial.load(path)) policy = RepairPolicy(initial);
    }

    void reset() {
        pending = ready = false;
        cb.available = cb.slot = cb.flow = 0;
        stats.active = stats.history = 0;
        marked_until = -1;
        policy.reset();
    }

    void resize(UINT w, UINT h) {
        flow.reset();
        fallback.clear();
        // At most 384 x 216 x 16 snapshots of 16 bytes, regardless of
        // output or depth resolution. Keep each dispatch divisible by 8.
        const UINT pitch = std::max((w + 383) / 384, (h + 215) / 216);
        const UINT gx = (w + pitch - 1) / pitch, gy = (h + pitch - 1) / pitch;
        const UINT columns = (gx + 7) / 8;
        rows = (gy + 7) / 8;
        const D3D11_BUFFER_DESC b{gx * gy * 16u * RepairPolicy::history,
            D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0,
            D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16};
        check(device->CreateBuffer(&b, nullptr, video.ReleaseAndGetAddressOf()), "AutoCorrect ring");
        check(device->CreateUnorderedAccessView(video.Get(), nullptr,
              history.ReleaseAndGetAddressOf()), "AutoCorrect history");
        targets = make_texture(device.Get(), gx, gy, DXGI_FORMAT_R32G32B32A32_UINT,
                               D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE);
        scores = make_texture(device.Get(), columns * 10, rows, DXGI_FORMAT_R32G32B32A32_UINT,
                              D3D11_BIND_UNORDERED_ACCESS);
        D3D11_TEXTURE2D_DESC desc{};
        scores.tex->GetDesc(&desc);
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&desc, nullptr, staging.ReleaseAndGetAddressOf()),
              "AutoCorrect counters");
        patch = make_texture(device.Get(), pitch * 8, pitch * 8 * RepairPolicy::limit,
                             DXGI_FORMAT_R32G32_UINT,
                             D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE);
        cb.w = w; cb.h = h; cb.gx = gx; cb.gy = gy;
        cb.pitch = pitch; cb.columns = columns;
        if (gx < 160 || gy < 96) fallback = "small grid";
    }

    // FrameGen works at a different cadence and is optional. Keep this
    // NVOF session local to the reduced inspection grid on the same GPU.
    void motion(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole) {
        cb.flow = 0;
        if (!cb.available || !fallback.empty()) return;
        try {
            if (!flow) flow = std::make_unique<NvidiaFlow>(device.Get(), ctx,
                (cb.gx + 3) & ~3u, (cb.gy + 3) & ~3u);
            ctx->UpdateSubresource(constants.Get(), 0, nullptr, &cb, 0, 0);
            ctx->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
            ctx->CSSetShaderResources(0, 1, &whole);
            ID3D11UnorderedAccessView* inputs[]{history.Get(), flow->input(0), flow->input(1)};
            ctx->CSSetUnorderedAccessViews(0, 3, inputs, nullptr);
            ctx->CSSetShader(luma.Get(), nullptr, 0);
            ctx->Dispatch(cb.columns, rows, 1);
            ctx->ClearState();
            flow->execute();
            cb.flow = 1;
            ++stats.flow;
        } catch (const GpuError& e) {
            // WARP, non-NVIDIA, unsupported sizes and a busy optical flow
            // engine must not disable spatial correction or interpolation.
            fallback = e.what();
            flow.reset();
        }
        ctx->ClearState();
    }

    void decode(RepairScore& s, const uint32_t* track, unsigned kind_index) const {
        if (!s.samples) return;
        const auto mean = [&](unsigned sum) { return uint16_t((sum + s.samples / 2) / s.samples); };
        s.x = mean(track[0] & 65535);
        s.y = mean(track[0] >> 16);
        if (!cb.flow) return;
        s.previous = RepairScore::broken;
        if (track[1] != s.samples) return;
        // Reject inconsistent vectors (variance over two cells squared)
        // even when each point individually has a plausible round trip.
        const int dx = int(track[0] & 65535) - int(track[2] & 65535);
        const int dy = int(track[0] >> 16) - int(track[2] >> 16);
        if (track[3] * s.samples > unsigned(dx*dx + dy*dy) + 2*s.samples*s.samples) return;
        s.from_x = mean(track[2] & 65535);
        s.from_y = mean(track[2] >> 16);
        s.previous = 4 * (cb.columns * (s.from_y / 8) + s.from_x / 8) + kind_index;
    }

    void collect(ID3D11DeviceContext* ctx) {
        if (!pending) return;
        std::vector<RepairScore> values(rows * cb.columns * 4);
        D3D11_MAPPED_SUBRESOURCE map{};
        HRESULT hr = ctx->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
        check(hr, "AutoCorrect counter read");
        unsigned count = 0, changed = 0, jumps = 0, flicker = 0;
        for (UINT y = 0; y < rows; ++y) {
            const auto* row = reinterpret_cast<const uint32_t*>(
                static_cast<const uint8_t*>(map.pData) + y * map.RowPitch);
            for (UINT x = 0; x < cb.columns; ++x) {
                const auto* tile = row + 40*x;
                for (unsigned i = 0; i < 4; ++i) {
                    const auto* s = tile + 4*i;
                    auto& value = values[4*(y * cb.columns + x)+i];
                    value = {s[0],s[1],s[2],s[3],tile[20+i]};
                    decode(value, tile + 24 + 4*i, i);
                }
                count += tile[16];
                changed += tile[17];
                flicker += tile[18];
                jumps += tile[19];
            }
        }
        ctx->Unmap(staging.Get(), 0);
        pending = false;
        ++stats.samples;
        stats.flicker += flicker;
        if (jumps * 10 > count) ++stats.jumps;
        if (changed * 3 > count || jumps * 4 > count) {
            ++stats.cuts;
            reset();
            return;
        }
        policy.observe(std::move(values), annotated, stats);
    }

    void run(ID3D11DeviceContext* ctx, const CorrectionFrame& f, bool room) {
        if (!f.whole || !f.depth || !f.disparity || !f.id || !(f.relief > 0)) {
            reset();
            return;
        }
        const auto color = shape(f.whole), depth = shape(f.depth);
        if (color.Width != cb.w || color.Height != cb.h) {
            reset();
            resize(color.Width, color.Height);
        }
        if (cb.zw != depth.Width || cb.zh != depth.Height || kind != f.kind ||
            cb.mask != UINT(f.mask != nullptr) || f.relief != relief ||
            f.id < id || f.ms < last || f.ms - last > 500 ||
            (pending && f.ms - sampled > 500)) reset();
        cb.zw = depth.Width; cb.zh = depth.Height; cb.mask = f.mask != nullptr;
        kind = f.kind;
        relief = f.relief;
        const bool fresh = f.original && (!ready || id != f.id);
        if (fresh) { last = f.ms; id = f.id; }
        if (!room) {
            ++stats.skips;
            reset();
            return;
        }
        if (fresh) collect(ctx);
        const bool due = fresh && !pending && (!ready || f.ms - sampled >= 125);
        if (!due && policy.choices().empty()) return;

        ctx->ClearState();
        if (due) {
            const bool had_flow = flow != nullptr;
            motion(ctx, f.whole);
            // Never mix mobile trials with fixed-tile history if an active
            // optical flow session becomes unavailable mid-stream.
            if (had_flow && !flow) reset();
        }
        cb.review = f.ms <= marked_until;
        UINT jobs = 0;
        for (const auto& c : policy.choices()) {
            UINT i = 0;
            while (i < jobs && cb.jobs[i].tile != c.region) ++i;
            if (i == jobs) cb.jobs[jobs++] = {c.region, 0, {}};
            cb.jobs[i].modes |= (c.radius | (c.strength << 4)) << (8 * c.kind);
        }
        ctx->UpdateSubresource(constants.Get(), 0, nullptr, &cb, 0, 0);
        ctx->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
        ID3D11ShaderResourceView* in[] = {f.whole, f.depth, f.disparity, f.mask,
                                          f.left.srv.Get(), f.right.srv.Get()};
        ctx->CSSetShaderResources(0, 6, in);
        if (due) {
            if (cb.flow) {
                ID3D11ShaderResourceView* vectors[]{flow->vectors(0), flow->vectors(1)};
                ctx->CSSetShaderResources(7, 2, vectors);
            }
            ID3D11UnorderedAccessView* out[] = {history.Get(), scores.uav.Get(), targets.uav.Get()};
            ctx->CSSetUnorderedAccessViews(0, 3, out, nullptr);
            ctx->CSSetShader(inspect.Get(), nullptr, 0);
            ctx->Dispatch(cb.columns, rows, 1);
            ID3D11UnorderedAccessView* none[3]{};
            ctx->CSSetUnorderedAccessViews(0, 3, none, nullptr);
            sampled = f.ms;
            annotated = cb.review != 0;
            pending = ready = true;
            cb.slot = (cb.slot + 1) % RepairPolicy::history;
            cb.available = std::min(cb.available + 1, RepairPolicy::history - 1);
        }
        if (jobs) {
            ctx->CSSetUnorderedAccessViews(0, 1, patch.uav.GetAddressOf(), nullptr);
            ctx->CSSetShader(prepare.Get(), nullptr, 0);
            ctx->Dispatch(cb.pitch, cb.pitch, jobs);
            ctx->ClearState();
            ID3D11UnorderedAccessView* out[] = {f.left.uav.Get(), f.right.uav.Get()};
            ctx->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
            ctx->CSSetShaderResources(0, 1, patch.srv.GetAddressOf());
            ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
            ctx->CSSetShader(apply.Get(), nullptr, 0);
            ctx->Dispatch(cb.pitch, cb.pitch, jobs);
            if (due) {
                ctx->ClearState();
                ID3D11ShaderResourceView* checked[] = {f.left.srv.Get(), f.right.srv.Get(), targets.srv.Get()};
                ctx->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
                ctx->CSSetShaderResources(4, 3, checked);
                ctx->CSSetUnorderedAccessViews(1, 1, scores.uav.GetAddressOf(), nullptr);
                ctx->CSSetShader(verify.Get(), nullptr, 0);
                ctx->Dispatch(1, 1, jobs);
            }
        }
        ctx->ClearState();
        if (due) ctx->CopyResource(staging.Get(), scores.tex.Get());
    }
};

AutoCorrect::AutoCorrect(ID3D11Device* device, const ShaderLibrary& shaders,
                         const std::filesystem::path& memory)
    : impl_(std::make_unique<Impl>(device, shaders, memory)) {}
AutoCorrect::~AutoCorrect() = default;
void AutoCorrect::process(ID3D11DeviceContext* ctx, const CorrectionFrame& frame, bool room) {
    impl_->run(ctx, frame, room);
}
void AutoCorrect::reset() { impl_->reset(); }
const RepairStats& AutoCorrect::stats() const { return impl_->stats; }
bool AutoCorrect::save() const {
    const auto& memory = impl_->policy.memory();
    return impl_->path.empty() || memory.preference == impl_->initial.preference ||
           memory.save(impl_->path);
}
std::string AutoCorrect::mark(double ms) {
    if (ms - impl_->last > 500) reset();
    ++impl_->stats.reports;
    impl_->marked_until = ms + 2000;
    const auto details = stats().decisions(true);
    return "incident marked, " + impl_->policy.review() + ", " + report() +
        (details.empty() ? "" : "\nAutoCorrect decisions: " + details);
}
std::string AutoCorrect::take_decisions() {
    // At most one example per changed reason per journal interval. No
    // per-probe file writes or unbounded queue on the rendering thread.
    auto latest = stats();
    for (size_t i = 0; i < latest.refusals.size(); ++i) {
        auto& count = latest.refusals[i].count;
        if (count == impl_->reported[i]) count = 0;
        else impl_->reported[i] = count;
    }
    return latest.decisions(true);
}
std::string AutoCorrect::report() const {
    const auto& s = stats();
    std::ostringstream out;
    out << "history " << s.history << "/16, inspected " << s.samples
        << ", candidates " << s.incidents << ", trials " << s.trials << ", active " << s.active
        << ", confirmed " << s.confirmations << ", reused " << s.remembered
        << ", rollbacks " << s.rollbacks << ", flicker " << s.flicker << ", jumps " << s.jumps
        << ", cuts " << s.cuts << ", budget skips " << s.skips << ", marks " << s.reports
        << ", flow " << (impl_->flow ? "NVIDIA" : impl_->fallback.empty() ? "pending" : "fixed")
        << " pairs " << s.flow << ", tracked " << s.tracked << ", moved " << s.moved
        << ", transfers " << s.transfers << ", severe " << s.severe << ", recurrent " << s.recurrent
        << ", declined " << s.decisions(false);
    if (!impl_->fallback.empty()) out << " (" << impl_->fallback << ')';
    return out.str();
}

}  // namespace sj3d
