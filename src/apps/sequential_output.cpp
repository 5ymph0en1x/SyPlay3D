#include "apps/sequential_output.h"

#include <dwmapi.h>
#include <DirectXPackedVector.h>
#pragma comment(lib, "dwmapi.lib")

#include <algorithm>
#include <cmath>

namespace sj3d {

namespace {
const float kBlack[4] = {0, 0, 0, 1};
}

SequentialOutput::SequentialOutput(ID3D11Device* engine, HWND window, int width, int height,
                                   std::unique_ptr<VBlankClock> oled,
                                   std::unique_ptr<VBlankClock> clock, const Shutter& shutter, int ahead,
                                   bool shared_light, bool hdr)
    : hdr_(hdr), width_(width), height_(height), oled_(std::move(oled)), clock_(std::move(clock)),
      ahead_(std::clamp(ahead, 1, 4)),
      shutter_(clamped(shutter)) {
    if (width <= 0 || height <= 0 || !oled_ || !clock_)
        throw SequentialError("sequential output: no screen or no clock");
    // On the engine's card: shared textures only open on the card that made them.
    ComPtr<IDXGIDevice> theirs;
    ComPtr<IDXGIAdapter> adapter;
    check(engine->QueryInterface(IID_PPV_ARGS(&theirs)), "sequential output: engine device");
    check(theirs->GetAdapter(&adapter), "sequential output: engine card");
    check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, &device_, nullptr, &ctx_),
          "sequential output: device");
    // Ahead of the game and of the relief on the card: a refresh does not wait.
    ComPtr<IDXGIDevice1> ours;
    check(device_.As(&ours), "sequential output: device");
    for (int priority = 7; priority > 0; --priority)
        if (SUCCEEDED(ours->SetGPUThreadPriority(priority))) {
            priority_ = priority;
            break;
        }

    // A few pictures wait in line, each made for the refresh it will be seen at: the
    // card may then be late with one without the screen going without it.
    ComPtr<IDXGIFactory2> factory;
    check(adapter->GetParent(IID_PPV_ARGS(&factory)), "sequential output: factory");
    DXGI_SWAP_CHAIN_DESC1 d = {};
    d.Format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = UINT(ahead_ + 1);
    d.Scaling = DXGI_SCALING_NONE;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    d.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    ComPtr<IDXGISwapChain1> made;
    check(factory->CreateSwapChainForHwnd(device_.Get(), window, &d, nullptr, nullptr, &made),
          "sequential output: swap chain");
    factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    check(made.As(&chain_), "sequential output: swap chain");
    if (hdr) {
        ComPtr<IDXGISwapChain3> coloured;
        check(made.As(&coloured), "sequential output: HDR");
        constexpr DXGI_COLOR_SPACE_TYPE kLight = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;   // scRGB
        UINT support = 0;
        check(coloured->CheckColorSpaceSupport(kLight, &support), "sequential output: HDR");
        if (!(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
            throw GpuError("sequential output: the screen does not take HDR pictures");
        check(coloured->SetColorSpace1(kLight), "sequential output: HDR");
    }
    check(chain_->SetMaximumFrameLatency(UINT(ahead_)), "sequential output: frame latency");
    chain_.As(&media_);
    ComPtr<ID3D11Device5> device5;
    if (SUCCEEDED(device_.As(&device5)) && SUCCEEDED(ctx_.As(&ctx4_)))
        device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&copied_));
    check(chain_->GetBuffer(0, IID_PPV_ARGS(&back_)), "sequential output: back buffer");
    check(device_->CreateRenderTargetView(back_.Get(), nullptr, &view_), "sequential output: view");
    D3D11_TEXTURE2D_DESC back = {};
    back_->GetDesc(&back);
    back_width_ = int(back.Width);
    back_height_ = int(back.Height);

    D3D11_TEXTURE2D_DESC t = {};
    t.Width = UINT(width);
    t.Height = UINT(height);
    t.MipLevels = t.ArraySize = 1;
    t.Format = d.Format;
    t.SampleDesc.Count = 1;
    t.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    t.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    ComPtr<ID3D11DeviceContext> theirs_ctx;
    engine->GetImmediateContext(&theirs_ctx);
    for (auto& pair : written_)
        for (Texture& eye : pair) {
            const size_t slot = size_t(&pair - written_), side = size_t(&eye - pair);
            check(engine->CreateTexture2D(&t, nullptr, &eye.tex), "sequential output: pair");
            check(engine->CreateRenderTargetView(eye.tex.Get(), nullptr, &eye.rtv),
                  "sequential output: pair");
            theirs_ctx->ClearRenderTargetView(eye.rtv.Get(), kBlack);
            ComPtr<IDXGIResource> shared;
            HANDLE handle = nullptr;
            check(eye.tex.As(&shared), "sequential output: pair");
            check(shared->GetSharedHandle(&handle), "sequential output: pair");
            check(device_->OpenSharedResource(handle, IID_PPV_ARGS(&read_[slot][side])),
                  "sequential output: shared pair");
        }
    theirs_ctx->Flush();
    // The card: a plain field for each eye.
    t.MiscFlags = 0;
    const float white[4] = {1, 1, 1, 1};
    for (int side = 0; side < 2; ++side) {
        ComPtr<ID3D11RenderTargetView> field;
        check(device_->CreateTexture2D(&t, nullptr, &field_[side]), "sequential output: card");
        check(device_->CreateRenderTargetView(field_[side].Get(), nullptr, &field),
              "sequential output: card");
        ctx_->ClearRenderTargetView(field.Get(), side == 0 ? white : kBlack);
    }
    if (shared_light) {
        light_ = std::make_unique<EyeLight>(device_.Get(), ShaderLibrary());
        for (int side = 0; side < 2; ++side) {
            check(device_->CreateShaderResourceView(field_[side].Get(), nullptr, &field_view_[side]),
                  "sequential output: card");
            for (int slot = 0; slot < PairSlots::kSlots; ++slot)
                check(device_->CreateShaderResourceView(read_[slot][side].Get(), nullptr, &read_view_[slot][side]),
                      "sequential output: shared pair");
        }
    }
    D3D11_TEXTURE2D_DESC rows = t;
    rows.Height = 8;
    rows.Usage = D3D11_USAGE_STAGING;
    rows.BindFlags = 0;
    rows.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(engine->CreateTexture2D(&rows, nullptr, &rows_), "sequential output: rows");
    // The card tells the presenter by itself which pairs it has finished.
    ComPtr<ID3D11Device5> theirs5;
    HANDLE finished = nullptr;
    check(engine->QueryInterface(IID_PPV_ARGS(&theirs5)), "sequential output: engine fence");
    check(theirs_ctx.As(&theirs4_), "sequential output: engine fence");
    check(device5 ? S_OK : E_NOINTERFACE, "sequential output: fence");
    check(theirs5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&finished_)),
          "sequential output: engine fence");
    check(finished_->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &finished),
          "sequential output: engine fence");
    const HRESULT opened = device5->OpenSharedFence(finished, IID_PPV_ARGS(&finished_here_));
    CloseHandle(finished);
    check(opened, "sequential output: shared fence");

    ready_ = chain_->GetFrameLatencyWaitableObject();
    beat_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ready_ || !beat_ || !wake_) {
        for (const HANDLE h : {ready_, beat_, wake_})
            if (h) CloseHandle(h);
        throw SequentialError("sequential output: no event");
    }
    thread_ = std::thread(&SequentialOutput::run, this);
}

SequentialOutput::~SequentialOutput() {
    quit_ = true;
    SetEvent(wake_);
    if (thread_.joinable()) thread_.join();
    for (const HANDLE h : {ready_, beat_, wake_}) CloseHandle(h);
}

void SequentialOutput::update(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* left,
                              ID3D11ShaderResourceView* right, double capture_ms, float gain) {
    if (failed_) return;
    ID3D11ShaderResourceView* const views[2] = {left, right};
    ComPtr<ID3D11Texture2D> eyes[2];
    D3D11_TEXTURE2D_DESC desc[2] = {};
    for (int i = 0; i < 2; ++i) {
        ComPtr<ID3D11Resource> source;
        views[i]->GetResource(&source);
        if (FAILED(source.As(&eyes[i]))) return;
        eyes[i]->GetDesc(&desc[i]);
        if (hdr_ != (desc[i].Format == DXGI_FORMAT_R16G16B16A16_FLOAT))
            throw SequentialError("sequential output: eye format does not match the output");
    }
    if (desc[0].Width != desc[1].Width || desc[0].Height != desc[1].Height) return;
    // The card is still at the pair before this one: this one is let go, since the
    // card is busy enough. It only happens to who does not wait to be asked.
    settle(finished_.Get());
    {
        std::lock_guard lock(m_);
        if (writing_ >= 0) {
            ++dropped_;
            return;
        }
    }
    tell_rows(ctx);
    // Every pair is still being shown by some band: this one is let go.
    const int slot = slots_.take_free();
    if (slot < 0) {
        ++dropped_;
        return;
    }
    // Only the timestamp of recent Windows activity. No input values or device identity.
    LASTINPUTINFO last{sizeof last, 0};
    double input = 0;
    if (capture_ms > 0 && GetLastInputInfo(&last)) {
        const double at = clock_ms() - double(GetTickCount() - last.dwTime);
        if (at <= capture_ms && capture_ms - at <= 100) input = at;
    }
    info_[slot] = {capture_ms, input, gain};
    const UINT w = (std::min)(desc[0].Width, UINT(width_)), h = (std::min)(desc[0].Height, UINT(height_));
    const D3D11_BOX box = {(desc[0].Width - w) / 2, (desc[0].Height - h) / 2, 0,
                           (desc[0].Width - w) / 2 + w, (desc[0].Height - h) / 2 + h, 1};
    for (int i = 0; i < 2; ++i) {
        const Texture& to = written_[slot][i];
        if (w < UINT(width_) || h < UINT(height_)) ctx->ClearRenderTargetView(to.rtv.Get(), kBlack);
        ctx->CopySubresourceRegion(to.tex.Get(), 0, (UINT(width_) - w) / 2, (UINT(height_) - h) / 2, 0,
                                   eyes[i].Get(), 0, &box);
    }
    ++given_;
    if (probe_ && !rows_of_ && clock_ms() - probed_at_ >= 1000.0) {
        probed_at_ = clock_ms();
        rows_of_ = given_;
        for (UINT i = 0; i < 2; ++i)
            for (UINT k = 0; k < 4; ++k) {
                const UINT y = UINT(height_) * (k + 1) / 5;
                const D3D11_BOX row = {0, y, 0, UINT(width_), y + 1, 1};
                ctx->CopySubresourceRegion(rows_.Get(), 0, 0, i * 4 + k, 0, written_[slot][i].tex.Get(),
                                           0, &row);
            }
    }
    // The presenter reads on another device: a pair is only named once the card has
    // finished writing it, and the card says so. Nobody waits here.
    const HRESULT signalled = theirs4_->Signal(finished_.Get(), given_);
    ctx->Flush();
    if (FAILED(signalled)) return;   // the device is lost: the engine finds out by itself
    {
        std::lock_guard lock(m_);
        writing_ = slot;
        writing_no_ = given_;
        // A beat that came while this pair was being drawn counts once it is finished.
        if (WaitForSingleObject(beat_, 0) == WAIT_OBJECT_0) ask_after(finished_.Get());
    }
    if (parked_) finished_->SetEventOnCompletion(given_, wake_);
}

// Names the pair under way, if the card has finished it. On either thread, each with
// the fence of its own device.
void SequentialOutput::settle(ID3D11Fence* finished) {
    std::lock_guard lock(m_);
    if (writing_ < 0 || finished->GetCompletedValue() < writing_no_) return;
    slots_.publish(writing_);
    writing_ = -1;
    if (parked_.exchange(false)) SetEvent(wake_);
}

// At a beat: at once, or as soon as the card has finished the pair under way.
void SequentialOutput::ask_for_a_pair() {
    std::lock_guard lock(m_);
    if (writing_ < 0) SetEvent(beat_);
    else ask_after(finished_here_.Get());
}

// Once for each pair, or the card's answer would count for several beats. Under m_.
void SequentialOutput::ask_after(ID3D11Fence* finished) {
    if (asked_after_ == writing_no_) return;
    asked_after_ = writing_no_;
    if (FAILED(finished->SetEventOnCompletion(writing_no_, beat_))) SetEvent(beat_);
}

// The rows read back for probe(), once the card has finished the pair they come from.
void SequentialOutput::tell_rows(ID3D11DeviceContext* ctx) {
    if (!rows_of_ || finished_->GetCompletedValue() < rows_of_) return;
    D3D11_MAPPED_SUBRESOURCE map = {};
    const HRESULT hr = ctx->Map(rows_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
    // The driver may learn it a little after the fence: asked again at the next pair.
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
    rows_of_ = 0;
    if (FAILED(hr)) return;
    double sum = 0;
    for (UINT k = 0; k < 4; ++k) {
        const auto* l = static_cast<const unsigned char*>(map.pData) + size_t(map.RowPitch) * k;
        const auto* r = l + size_t(map.RowPitch) * 4;
        for (int x = 0; x < width_ * 4; ++x)
            if (x % 4 != 3) {
                if (hdr_) {
                    using namespace DirectX::PackedVector;
                    const float delta = XMConvertHalfToFloat(reinterpret_cast<const HALF*>(l)[x]) -
                                        XMConvertHalfToFloat(reinterpret_cast<const HALF*>(r)[x]);
                    sum += 255 * (std::min)(1.0f, std::abs(delta));
                } else sum += std::abs(int(l[x]) - int(r[x]));
            }
    }
    ctx->Unmap(rows_.Get(), 0);
    eyes_apart_ = sum / (4.0 * width_ * 3);
}

std::string window_above(HWND window) {
    RECT own{};
    if (!GetWindowRect(window, &own)) return "?";
    const POINT middle = {(own.left + own.right) / 2, (own.top + own.bottom) / 2};
    for (HWND h = GetTopWindow(nullptr); h && h != window; h = GetWindow(h, GW_HWNDNEXT)) {
        RECT r{};
        BOOL cloaked = FALSE;
        if (!IsWindowVisible(h) || IsIconic(h) || !GetWindowRect(h, &r) || !PtInRect(&r, middle)) continue;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
        if (cloaked) continue;
        char name[64] = "";
        GetClassNameA(h, name, sizeof name);
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        return std::string(name) + " of process " + std::to_string(pid);
    }
    return {};
}

const char* way_to_the_screen(int mode) {
    switch (mode) {
        case DXGI_FRAME_PRESENTATION_MODE_COMPOSED: return "composed by Windows";
        case DXGI_FRAME_PRESENTATION_MODE_OVERLAY: return "straight, on a plane of its own";
        case DXGI_FRAME_PRESENTATION_MODE_NONE: return "not shown";
        case DXGI_FRAME_PRESENTATION_MODE_COMPOSITION_FAILURE: return "refused by the composition";
    }
    return "not told";
}

void raise_window(HWND window) {
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void SequentialOutput::show_card(bool on) {
    card_ = on;
    if (on && parked_.exchange(false)) SetEvent(wake_);
}

void SequentialOutput::suspend() {
    std::lock_guard lock(m_);
    parked_ = true;
    // A pair the card is still at is forgotten: it must not bring the output back. Its
    // slot may be written again at once, the card does things in order.
    writing_ = -1;
    stats_.relief = false;
}

void SequentialOutput::set(const Shutter& shutter) {
    std::lock_guard lock(m_);
    shutter_ = clamped(shutter);
}

Shutter SequentialOutput::shutter() const {
    std::lock_guard lock(m_);
    return shutter_;
}

SequentialStats SequentialOutput::stats() const {
    SequentialStats s;
    {
        std::lock_guard lock(m_);
        s = stats_;
    }
    s.pairs = slots_.published();
    s.superseded = slots_.superseded();
    s.dropped = dropped_; // no free slot or GPU still writing, distinct from a newer ready pair winning
    s.eyes_apart = eyes_apart_;
    return s;
}

std::string SequentialOutput::failure() const {
    std::lock_guard lock(m_);
    return failure_;
}

// Nothing here waits for anything but the screen: no file, no journal, no lock
// held for more than a few instructions.
void SequentialOutput::run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    Slide slide;
    Lock lock;
    double began = clock_ms(), before = 0, signalled = 0;
    // Without a beat to follow, pictures are counted far below any true beat.
    long long first_band = -1, turn = -1000000, pictures = 0, hitches = 0, stale = 0, kept[3] = {};
    double shown_ms = 0, asked_way = 0, last_due = -1;
    long long unfinished = 0, judged = 0;
    // The last pictures: those in line, and those Windows still has on the way.
    constexpr int kTold = 32;
    double due_of[kTold] = {};
    PairInfo source[kTold];
    double measured = 0, age = -1, input_age = -1;
    constexpr int kTurns = 16;
    double slept[kTurns]{};
    int pending[kTurns]{};
    const bool derived = clock_->derived();
    long long landed[4] = {};
    Landing way_taken;
    UINT seen_last = 0, number_of[kTold] = {};
    int way = -1;
    try {
        while (!quit_) {
            if (parked_) {
                WaitForSingleObject(wake_, 50);
                settle(finished_here_.Get());
                // Whoever prepares the pairs waits for a beat: it still gets one.
                ask_for_a_pair();
                slide.restart();
                lock.restart();
                began = clock_ms();
                before = 0;
                last_due = -1;
                judged = pictures;
                continue;
            }
            const double waiting = clock_ms();
            const bool waited = WaitForSingleObject(ready_, 0) != WAIT_OBJECT_0;
            if (waited) WaitForSingleObject(ready_, 100);
            settle(finished_here_.Get());
            const double now = clock_ms();
            slept[pictures % kTurns] = waited ? now - waiting : 0;
            pending[pictures % kTurns] = copied_ ? int(pictures - (long long)copied_->GetCompletedValue()) : -1;
            // Which pictures the card had not finished when their refresh came.
            if (copied_)
                for (const long long done = (long long)copied_->GetCompletedValue();
                     judged < pictures && due_of[judged % kTold] <= now; ++judged)
                    if (done < judged + 1) ++unfinished;
            // A window that is not shown does not hold the pictures back.
            if (before > 0 && now - before < 0.3) Sleep(1);
            const Beat oled = oled_->now(), clock = clock_->now();
            const Shutter s = shutter();
            const bool fresh = oled.fresh(now) && clock.fresh(now);
            if (!fresh) ++stale;
            if (before > 0) shown_ms += now - before;

            Fall falls[kBands];
            Eye eyes[kBands];
            long long beats[kBands];
            int slot[kBands];
            if (fresh) {
                // A picture kept for two refreshes or more. What follows is right
                // again: each picture is placed by the clock, not by counting. The
                // first two seconds are spent settling.
                if (now - began > 2000 && before > 0)
                    if (const int n = refreshes_kept(now - before, oled.period); n > 1) {
                        ++hitches;
                        ++kept[(std::min)(n, 4) - 2];
                    }
                last_due = refresh_due(oled, now, last_due, waited, ahead_);
                const double shown = last_due + way_taken.correction() * oled.period;
                for (int i = 0; i < kBands; ++i) {
                    const double middle = (i + 0.5) / kBands;
                    falls[i] = fall_at(oled, clock, s, shown, middle);
                    eyes[i] = band_at(oled, clock, s, shown, middle).eye;
                    beats[i] = falls[i].beat;
                }
                if (!derived) slide.sample(now, place_of(oled, clock), oled.period);
            } else {
                // No beat to follow: the newest pair, whole, at each picture.
                slide.restart();
                last_due = -1;
                std::fill(beats, beats + kBands, --turn);
            }
            lock.observe(now, fresh, derived || slide.ready(), derived ? 0 : slide.per_second());
            const bool relief = lock.relief();
            // Flat: the left eye for both, whatever the glasses are doing.
            if (!relief) std::fill(eyes, eyes + kBands, Eye::Left);
            slots_.assign(beats, slot, kBands);

            if (fresh ? beats[0] != first_band : now - signalled >= 1000.0 / 60) {
                first_band = beats[0];
                signalled = now;
                ask_for_a_pair();
            }

            const bool card = card_;
            // Relief is only there with both clocks: every band then has its fall.
            const bool shared = light_ && relief;
            bool whole = true;
            for (int i = 0; i < kBands; ++i)
                whole = whole && (shared || eyes[i] != Eye::Dark) && (card || slot[i] >= 0);
            if (!whole) ctx_->ClearRenderTargetView(view_.Get(), kBlack);
            if (shared) {
                Strip strips[kBands];
                const int made = strips_of(falls, slot, kBands, back_height_, s.scan, strips);
                light_->begin(ctx_.Get(), view_.Get());
                for (int i = 0; i < made; ++i) {
                    const int side = int(strips[i].eye), from = strips[i].slot;
                    if (from < 0 && !card) continue;
                    light_->draw(ctx_.Get(), card ? field_view_[side].Get() : read_view_[from][side].Get(),
                                 back_width_, strips[i], s.lit, !hdr_ ? 0.0f : card ? 1.0f : info_[from].gain);
                }
            }
            for (int i = 0; !shared && i < kBands;) {
                int end = i + 1;
                while (end < kBands && eyes[end] == eyes[i] && slot[end] == slot[i]) ++end;
                const UINT top = UINT(back_height_ * i / kBands);
                const D3D11_BOX box = {0, top, 0, UINT((std::min)(back_width_, width_)),
                                       UINT((std::min)(back_height_ * end / kBands, height_)), 1};
                const Eye eye = eyes[i];
                const int from = slot[i];
                i = end;
                if (eye == Eye::Dark || (from < 0 && !card) || box.bottom <= box.top) continue;
                ctx_->CopySubresourceRegion(back_.Get(), 0, 0, top, 0,
                                            card ? field_[int(eye)].Get() : read_[from][int(eye)].Get(),
                                            0, &box);
            }
            if (copied_) ctx4_->Signal(copied_.Get(), UINT64(pictures + 1));
            const int centre = slot[kBands / 2];
            const PairInfo pair = !card && centre >= 0 ? info_[centre] : PairInfo{};
            source[pictures % kTold] = pair;
            due_of[pictures % kTold] = fresh ? last_due : now + 1000;
            check(chain_->Present(1, 0), "sequential output: Present");
            before = now;
            ++pictures;
            UINT number = 0;
            chain_->GetLastPresentCount(&number);
            number_of[(pictures - 1) % kTold] = number;
            DXGI_FRAME_STATISTICS seen = {};
            if (fresh && SUCCEEDED(chain_->GetFrameStatistics(&seen)) && seen.SyncQPCTime.QuadPart &&
                seen.PresentCount != seen_last) {
                seen_last = seen.PresentCount;
                static const double per_ms = [] {
                    LARGE_INTEGER f;
                    QueryPerformanceFrequency(&f);
                    return double(f.QuadPart) / 1000.0;
                }();
                const double at = double(seen.SyncQPCTime.QuadPart) / per_ms -
                                  double(seen.SyncRefreshCount - seen.PresentRefreshCount) * oled.period;
                for (int i = 0; i < kTold; ++i)
                    if (number_of[i] == seen.PresentCount && due_of[i] < now + 500) {
                        const double off = std::round((at - due_of[i]) / oled.period);
                        const double late = off - way_taken.lag();
                        const auto& original = source[i];
                        if (original.capture_ms > measured && at >= original.capture_ms) {
                            measured = original.capture_ms;
                            age = at - measured;
                            input_age = original.input_ms > 0 ? at - original.input_ms : -1;
                        }
                        if (relief && way_taken.known() && late > 0 && late <= 100) {
                            std::lock_guard guard(m_);
                            auto& n = stats_.slips;
                            if (!n || at - stats_.slip[(n - 1) % stats_.kSlips].at > 60) {
                                stats_.slip[n++ % stats_.kSlips] = {at, *std::max_element(slept, slept + kTurns),
                                    int(late), *std::max_element(pending, pending + kTurns)};
                            }
                        }
                        // Flat, both eyes are given the same: there is no wrong moment.
                        if (relief) ++landed[late < 0 ? 0 : late < 1 ? 1 : late < 2 ? 2 : 3];
                        way_taken.observe(int(std::clamp(off, -1.0, 100.0)));
                    }
            }
            if (media_ && now - asked_way >= 500) {
                asked_way = now;
                DXGI_FRAME_STATISTICS_MEDIA told = {};
                way = SUCCEEDED(media_->GetFrameStatisticsMedia(&told)) ? int(told.CompositionMode) : -1;
            }

            std::lock_guard guard(m_);
            stats_.capture_ms = age;
            stats_.input_ms = input_age;
            stats_.gain = shared && hdr_ ? pair.gain : 1;
            stats_.relief = relief && !parked_;
            stats_.oled_hz = oled.known ? 1000.0 / oled.period : 0;
            stats_.clock_hz = clock.known ? 1000.0 / clock.period : 0;
            stats_.slide = slide.ready() ? slide.per_second() : 0;
            stats_.place = fresh ? place_of(oled, clock) : 0;
            stats_.pictures = pictures;
            stats_.hitches = hitches;
            std::copy(kept, kept + 3, stats_.kept);
            stats_.stale = stale;
            stats_.oled_restarts = oled.restarts;
            stats_.shown_ms = shown_ms;
            stats_.way = way;
            std::copy(landed, landed + 4, stats_.landed);
            stats_.lag = way_taken.known() ? way_taken.lag() : -1;
            stats_.unfinished = unfinished;
        }
    } catch (const std::exception& e) {
        std::lock_guard guard(m_);
        failure_ = e.what();
        stats_.relief = false;
        failed_ = true;
    }
    // Whoever waits for a beat must find out.
    SetEvent(beat_);
}

}  // namespace sj3d
