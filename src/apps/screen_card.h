#pragma once

#include <limits>
#include <string>

#include "apps/own_views_route.h"
#include "core/gpu.h"

namespace sj3d {

// A few words at the top of the picture, drawn at screen depth into both finished eyes,
// never into a game or analysis texture. Drawn again only when they change.
class ScreenCard {
public:
    struct Text {
        std::wstring title, label;
        float bar = -1;                 // what is filled of it, of 1; below 0: no bar
        bool warning = false;
        bool operator==(const Text&) const = default;
    };
    static constexpr double kStays = std::numeric_limits<double>::infinity();
    // Shown from the next picture on, for so long.
    void set(Text text, double lasts_ms = kStays);
    void clear();
    void draw(const Gpu& gpu, const Texture& left, const Texture& right, double now_ms);
private:
    Text text_;
    bool shown_ = false, linear_ = false;
    double lasts_ms_ = kStays, first_ms_ = -1;
    ComPtr<ID3D11Texture2D> card_;
    UINT width_ = 0, height_ = 0;
};

// What a key of the two eyes did. In a game nothing else says so.
ScreenCard::Text views_card(const OwnViewsNote& note, bool french);
// The key that gives each eye the other's picture was pressed. `other`: they are now the other
// way round than when the engine started.
ScreenCard::Text eye_order_card(bool other, bool french);

}  // namespace sj3d
