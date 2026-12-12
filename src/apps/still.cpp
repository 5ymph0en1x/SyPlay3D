// sj3d_still: one captured frame, through the very shaders of the engine, into
// a PNG. This is how the relief is tuned.
#include <cstdio>

#include "apps/args.h"
#include "core/capture.h"
#include "core/profile.h"
#include "relief/colour.h"
#include "relief/interface.h"
#include "relief/packer.h"
#include "relief/relief.h"

using namespace sj3d;

int main(int argc, char** argv) try {
    Args args(argc, argv);
    ReliefSettings s;
    InterfaceSettings hud;
    HdrSettings hdr;
    if (const char* game = args.value("--game")) {
        Profile profile;
        std::string why;
        if (!load_profile(profile_path(game), profile, why)) {
            std::fprintf(stderr, "%s\n", why.c_str());
            return 2;
        }
        s.relief = profile.relief.value_or(s.relief);
        s.convergence_q = profile.convergence.value_or(s.convergence_q);
        hud.depth = profile.interface_depth.value_or(hud.depth);
        hud.sight_x = profile.sight_x.value_or(hud.sight_x);
        hud.sight_y = profile.sight_y.value_or(hud.sight_y);
        hud.curve_x = profile.curve_x.value_or(hud.curve_x);
        hud.curve_y = profile.curve_y.value_or(hud.curve_y);
        hud.markers = profile.objective_markers.value_or(0.0f) > 0.5f;
        s.follow = profile.follow.value_or(0.0f) > 0.5f;
        hdr.white = profile.hdr_white.value_or(hdr.white);
        hdr.peak = profile.hdr_peak.value_or(hdr.peak);
    }
    s.relief = float(args.number("--relief", s.relief));
    s.convergence_q = float(args.number("--convergence", s.convergence_q));
    if (args.flag("--follow")) s.follow = true;
    if (args.flag("--fixed-plane")) s.follow = false;
    s.two_layers = !args.flag("--hard-cut");
    s.fixed_point = args.flag("--fixed-point");
    Signal signal = Signal::Sbs1080;
    if (const char* name = args.value("--signal"); name && !parse_signal(name, signal)) {
        std::fprintf(stderr, "unknown signal: %s\n", name);
        return 2;
    }
    const bool warp = args.flag("--warp");
    hud.depth = float(args.number("--hud-depth", hud.depth));
    const bool hud_in_relief = args.flag("--hud-in-relief");
    if (args.flag("--no-markers")) hud.markers = false;
    const double own_from = args.number("--own-from", -1), own_to = args.number("--own-to", 1);
    const auto files = args.rest();
    if (files.size() != 2) {
        std::fprintf(stderr,
                     "sj3d_still <capture.sj3d> <picture.png> [--signal fp720|fp1080|"
                     "tab1080|sbs1080|anaglyph]\n           [--relief 0.015] "
                     "[--convergence 0.025] [--follow] [--fixed-plane] [--hard-cut] [--fixed-point] [--warp]\n"
                     "           [--game Prey] [--hud-depth 0] [--hud-in-relief] [--no-markers] [--own-from 0.88 "
                     "--own-to 1]\n");
        return 2;
    }
    FrameData frame;
    std::string err;
    if (!load_frame(files[0], frame, err)) {
        std::fprintf(stderr, "%s: %s\n", files[0].c_str(), err.c_str());
        return 1;
    }
    // For captures older than the file format's version 2.
    if (own_from >= 0) frame.layout = {frame.layout.reversed, float(own_from), float(own_to)};
    const Gpu gpu = make_gpu(warp);
    const ShaderLibrary shaders;
    const FrameTextures in = upload_frame(gpu.device.Get(), frame);
    ReliefRenderer relief(gpu.device.Get(), shaders);
    Packer packer(gpu.device.Get(), shaders);
    InterfaceLayer interface_layer(gpu.device.Get(), shaders);
    const bool apart = (in.clean.srv || in.layer.srv) && !hud_in_relief;
    ColourConverter colour(gpu.device.Get(), shaders);
    ID3D11ShaderResourceView* const whole =
        colour.to_sdr(gpu.ctx.Get(), in.color.srv.Get(), frame.color_space, hdr, 0);
    ID3D11ShaderResourceView* const clean =
        !apart ? nullptr
        : in.clean.srv
            ? colour.to_sdr(gpu.ctx.Get(), in.clean.srv.Get(), frame.color_space, hdr, 1)
            : interface_layer.under(gpu.ctx.Get(), whole, in.layer.srv.Get(), hud);
    relief.render(gpu.ctx.Get(), apart ? clean : whole,
                  in.depth.srv.Get(), frame.layout, s);
    if (apart)
        interface_layer.render(gpu.ctx.Get(), whole, clean, relief,
                               hud, 0.0f);
    const SignalLayout& l = layout_of(signal);
    const Texture out = make_texture(gpu.device.Get(), l.width, l.height,
                                     DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                                     D3D11_BIND_RENDER_TARGET);
    packer.render(gpu.ctx.Get(), out.rtv.Get(), signal,
                  apart ? interface_layer.eye_linear(0) : relief.eye_linear(0),
                  apart ? interface_layer.eye_linear(1) : relief.eye_linear(1));
    save_png(files[1], l.width, l.height,
             read_back(gpu.device.Get(), gpu.ctx.Get(), out.tex.Get()).data());
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
