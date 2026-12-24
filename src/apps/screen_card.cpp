#include "apps/screen_card.h"

#include <DirectXPackedVector.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <vector>

namespace sj3d {
namespace {

// Rasterized only when the words change. No window, screen DC or font installation.
ComPtr<ID3D11Texture2D> make_card(ID3D11Device* device, const ScreenCard::Text& text, int w, int h, bool linear) {
    const auto& label = text.label;
    const COLORREF accent = text.warning ? RGB(255,194,119) : RGB(101,238,209);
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
        DrawTextW(dc,text.title.c_str(),-1,&row,format);
        SetTextColor(dc,accent);
        if (tall) OffsetRect(&row,0,y);
        DrawTextW(dc,label.c_str(),-1,&row,tall ? format : format | DT_RIGHT);
        if (text.bar >= 0) {
            RECT bar{edge,2*y,w-edge,2*y+std::max(3,h/13)};
            fill(bar,RGB(51,72,97));
            bar.right = edge + LONG(float(w-2*edge)*std::min(text.bar,1.0f));
            if (bar.right > edge) fill(bar,accent);
        }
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

void ScreenCard::set(Text text, double lasts_ms) {
    if (!(shown_ && text_ == text)) card_.Reset();
    text_ = std::move(text);
    lasts_ms_ = lasts_ms;
    first_ms_ = -1;
    shown_ = true;
}

void ScreenCard::clear() {
    shown_ = false;
    card_.Reset();
}

void ScreenCard::draw(const Gpu& gpu, const Texture& left, const Texture& right, double now_ms) {
    if (!shown_) return;
    if (first_ms_ < 0) first_ms_ = now_ms;
    if (now_ms - first_ms_ >= lasts_ms_) return clear();
    D3D11_TEXTURE2D_DESC d{};
    left.tex->GetDesc(&d);
    if (d.Width < 320 || d.Height < 160) return;
    const UINT w = std::clamp(d.Width/5,300u,640u);
    const bool linear = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (!card_ || width_ != w || linear != linear_) {
        linear_ = linear;
        width_ = w;
        height_ = w/6;
        card_ = make_card(gpu.device.Get(),text_,int(width_),int(height_),linear);
    }
    if (!card_) return;
    for (auto* eye : {left.tex.Get(),right.tex.Get()})
        gpu.ctx->CopySubresourceRegion(eye,0,(d.Width-width_)/2,d.Height/35,0,card_.Get(),0,nullptr);
}

ScreenCard::Text views_card(const OwnViewsNote& n, bool fr) {
    wchar_t share[16], tenths[16];
    std::swprintf(share, std::size(share), fr ? L"%.0f %%" : L"%.0f%%", double(n.value) * 100);
    std::swprintf(tenths, std::size(tenths), fr ? L"%.1f %%" : L"%.1f%%", double(n.value) * 100);
    if (fr) std::replace(std::begin(tenths), std::end(tenths), L'.', L',');
    ScreenCard::Text t;
    switch (n.of) {
        case OwnViewsNote::weapon:
            t = {fr ? L"Arme" : L"Weapon", share, n.value};
            if (n.known) break;
            t.title += (fr ? L" : " : L": ") + t.label;
            t.label = fr ? L"Pas encore reconnue : fais quelques pas" : L"Not found yet: walk a few steps";
            t.warning = true;
            break;
        case OwnViewsNote::eyes:
            t = {fr ? L"Écart des yeux" : L"Eye distance", share, n.value / kSpacingMost};
            break;
        case OwnViewsNote::screen:
            t = {fr ? L"Recul de l’écran" : L"Screen depth", tenths};
            break;
        case OwnViewsNote::two_eyes:
            t = {fr ? L"Les deux yeux du jeu" : L"The game’s two eyes",
                 n.value > 0 ? (fr ? L"Oui" : L"On") : (fr ? L"Non" : L"Off")};
            break;
        case OwnViewsNote::filled:
            t = {fr ? L"Image" : L"Picture", n.value > 0 ? (fr ? L"Plein écran" : L"Fills the screen")
                                                         : (fr ? L"Hauteur entière" : L"Whole height")};
            break;
    }
    if (!n.can) {
        t.label = fr ? L"Pas réglable dans ce jeu" : L"Cannot be set in this game";
        t.bar = -1;
        t.warning = true;
    }
    return t;
}

ScreenCard::Text eye_order_card(bool other, bool fr) {
    ScreenCard::Text t;
    t.title = other ? (fr ? L"Yeux échangés" : L"Eyes swapped") : fr ? L"Ordre des yeux" : L"Eye order";
    t.label = other ? (fr ? L"Ctrl+Alt+X pour revenir" : L"Ctrl+Alt+X to go back")
                    : fr ? L"Comme au départ" : L"As at the start";
    t.warning = other;
    return t;
}

}  // namespace sj3d
