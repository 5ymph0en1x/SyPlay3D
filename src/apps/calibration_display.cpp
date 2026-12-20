#include "apps/calibration_display.h"

#include <algorithm>
#include <cmath>
#include <DirectXPackedVector.h>

namespace sj3d {

DepthHint depth_hint(const std::string& code, bool intermittent) {
    return code == "CHECKING" || code == "MISALIGNED" ? DepthHint::Searching :
           code == "INTERMITTENT" || intermittent ? DepthHint::Intermittent : DepthHint::None;
}

std::wstring calibration_caption(const CalibrationProgress& p, bool fr, DepthHint hint) {
    const auto count = [](int n) {
        return std::to_wstring(n) + L" / " + std::to_wstring(CalibrationProgress::goal);
    };
    switch (p.phase) {
        case CalibrationPhase::Scenes: return count(p.scenes) + (fr ? L" scènes" : L" scenes");
        case CalibrationPhase::Hud: return L"HUD  " + count(p.hud);
        case CalibrationPhase::NoDepth:
            if (hint == DepthHint::Searching) return fr ? L"Recherche de la profondeur" : L"Searching for depth";
            return fr ? L"Sans profondeur" : L"No depth";
        case CalibrationPhase::Applied:
        case CalibrationPhase::Loaded:
            if (hint == DepthHint::Intermittent)
                return fr ? L"Profil enregistré, relief intermittent" : L"Profile saved, intermittent relief";
            if (p.phase == CalibrationPhase::Applied) return fr ? L"Profil appliqué" : L"Profile applied";
            return fr ? L"Profil chargé" : L"Profile loaded";
        case CalibrationPhase::Inconclusive: return fr ? L"Profil inchangé" : L"No change";
        case CalibrationPhase::Error: return fr ? L"Analyse arrêtée" : L"Analysis stopped";
        default: return fr ? L"En attente" : L"Waiting";
    }
}

namespace {

// Rasterize only when the counters change. No window, screen DC or font installation.
ComPtr<ID3D11Texture2D> make_card(ID3D11Device* device, const CalibrationProgress& p,
                                 bool fr, DepthHint hint, int w, int h, bool linear) {
    const auto label = calibration_caption(p,fr,hint);
    const bool warning = hint == DepthHint::Intermittent || p.phase == CalibrationPhase::NoDepth || p.phase == CalibrationPhase::Error ||
                         p.phase == CalibrationPhase::Inconclusive;
    const COLORREF accent = warning ? RGB(255,194,119) : RGB(101,238,209);
    const int edge = w/24, y = h*2/5;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    std::vector<uint32_t> rgba(size_t(w)*h);
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    void* bits = nullptr;
    HBITMAP image = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    // A long message takes two smaller rows, the title above it.
    const bool tall = label.size() > 20;
    HFONT font = CreateFontW(tall ? -w/25 : -w/19,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,
                             DEFAULT_PITCH,L"Segoe UI");
    if (image && font) {
        auto old_bitmap = SelectObject(dc,image);
        auto old_font = SelectObject(dc,font);
        const auto fill = [&](RECT r,COLORREF colour) {
            SetDCBrushColor(dc,colour);
            FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        fill({0,0,w,h},RGB(12,21,35));
        SetBkMode(dc,TRANSPARENT);
        RECT row{edge,0,w-edge,tall ? y : 2*y};
        constexpr UINT format = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
        SetTextColor(dc,RGB(242,248,255));
        DrawTextW(dc,L"AutoCalibrate",-1,&row,format);
        SetTextColor(dc,accent);
        if (tall) OffsetRect(&row,0,y);
        DrawTextW(dc,label.c_str(),-1,&row,tall ? format : format | DT_RIGHT);
        RECT bar{edge,2*y,w-edge,2*y+std::max(3,h/13)};
        fill(bar,RGB(51,72,97));
        int n = p.phase == CalibrationPhase::Hud ? p.hud : p.scenes;
        if (p.done() && !warning) n = CalibrationProgress::goal;
        bar.right = edge + (w-2*edge)*std::min(n,CalibrationProgress::goal)/CalibrationProgress::goal;
        if (n > 0) fill(bar,accent);
        GdiFlush();
        const auto* pixels = static_cast<const uint32_t*>(bits);
        for (size_t i=0; i<rgba.size(); ++i) {
            const auto v = pixels[i];
            rgba[i] = 0xff000000u | ((v & 255) << 16) | (v & 0xff00) | ((v >> 16) & 255);
        }
        SelectObject(dc,old_font);
        SelectObject(dc,old_bitmap);
    }
    DeleteDC(dc);
    if (font) DeleteObject(font);
    if (image) DeleteObject(image);
    if (!font || !image) return {};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    D3D11_SUBRESOURCE_DATA data{rgba.data(),UINT(w)*4,0};
    using namespace DirectX::PackedVector;
    std::vector<HALF> light;
    if (linear) {
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        HALF table[256];
        for (int i = 0; i < 256; ++i) {
            const float x = float(i)/255;
            table[i] = XMConvertFloatToHalf(x <= .04045f ? x/12.92f : std::pow((x+.055f)/1.055f,2.4f));
        }
        light.reserve(4*rgba.size());
        for (const auto pixel : rgba)
            for (int shift = 0; shift < 32; shift += 8) light.push_back(table[(pixel >> shift) & 255]);
        data = {light.data(), UINT(w)*8, 0};
    }
    ComPtr<ID3D11Texture2D> result;
    device->CreateTexture2D(&desc,&data,&result);
    return result;
}

}  // namespace

void CalibrationDisplay::set(const CalibrationProgress& state,bool french,DepthHint hint) {
    if (state_ == state && french_ == french && hint_ == hint) return;
    clear();
    state_ = state;
    hint_ = hint;
    french_ = french;
}

void CalibrationDisplay::clear() {
    state_.reset();
    card_.Reset();
    first_ms_ = -1;
    width_ = height_ = 0;
}

void CalibrationDisplay::draw(const Gpu& gpu,const Texture& left,const Texture& right,double now_ms) {
    if (!state_) return;
    if (first_ms_ < 0) first_ms_ = now_ms;
    if (state_->done() && now_ms-first_ms_ >= 4000) { clear(); return; }
    D3D11_TEXTURE2D_DESC d{};
    left.tex->GetDesc(&d);
    if (d.Width < 320 || d.Height < 160) return;
    const UINT w = std::clamp(d.Width/5,300u,640u);
    const bool linear = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (width_ != w || linear != linear_) {
        linear_ = linear;
        width_ = w;
        height_ = w/6;
        card_ = make_card(gpu.device.Get(),*state_,french_,hint_,width_,height_,linear);
    }
    if (!card_) return;
    for (auto* eye : {left.tex.Get(),right.tex.Get()})
        gpu.ctx->CopySubresourceRegion(eye,0,(d.Width-width_)/2,d.Height/35,0,card_.Get(),0,nullptr);
}

}  // namespace sj3d
