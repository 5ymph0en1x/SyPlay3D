// sj3d_still: one captured frame, through the very shaders of the engine, into
// a PNG. This is how the relief is tuned.
#include <cstdio>

#include "apps/args.h"
#include "core/autocalibrate.h"
#include "core/capture.h"
#include "core/profile.h"
#include "relief/colour.h"
#include "relief/embedded_hud.h"
#include "relief/interface.h"
#include "relief/layers.h"
#include "relief/packer.h"
#include "relief/relief.h"

using namespace sj3d;

int main(int argc, char** argv) try {
    Args args(argc, argv);
    ReliefSettings s;
    InterfaceSettings hud;
    LayerChoice layers;
    HdrSettings hdr;
    const char* game = args.value("--game");
    const char* automatic = args.value("--autocalibrate");
    if (game && automatic) return 2;
    if (game || automatic) {
        Profile profile;
        std::string why;
        if (!load_profile(profile_path(automatic ? automatic : game), profile, why)) {
            std::fprintf(stderr, "%s\n", why.c_str());
            return 2;
        }
        if (automatic) {
            Profile measured;
            const auto path = calibration_path(automatic);
            if (!std::filesystem::exists(path) || !load_profile(path, measured, why)) {
                std::fprintf(stderr, "No valid AutoCalibrate profile for %s %s\n", automatic, why.c_str());
                return 2;
            }
            overlay_calibration(profile, measured);
        }
        s.relief = profile.relief.value_or(s.relief);
        s.convergence_q = profile.convergence.value_or(s.convergence_q);
        hud.depth = profile.interface_depth.value_or(hud.depth);
        hud.sight_x = profile.sight_x.value_or(hud.sight_x);
        hud.sight_y = profile.sight_y.value_or(hud.sight_y);
        hud.curve_x = profile.curve_x.value_or(hud.curve_x);
        hud.curve_y = profile.curve_y.value_or(hud.curve_y);
        hud.markers = markers_wanted(profile);
        layers={profile.depth_flip_y.value_or(0)>.5f,profile.hud_linear.value_or(0)>.5f};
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
    const bool raw_layers = args.flag("--raw-layers");
    const char* mask = args.value("--hud-mask");
    if (args.flag("--no-markers")) hud.markers = false;
    // One picture has no motion to tell a marker from the interface by: with this, every
    // small island goes on what it covers, as it would once it had been seen to move.
    hud.at_once = args.flag("--bubbles");
    const double own_from = args.number("--own-from", -1), own_to = args.number("--own-to", 1);
    const auto files = args.rest();
    if (files.size() != 2) {
        std::fprintf(stderr,
                     "sj3d_still <capture.sj3d> <picture.png> [--signal fp720|fp1080|"
                     "tab1080|sbs1080|fsbs|anaglyph]\n           [--relief 0.015] "
                     "[--convergence 0.025] [--follow] [--fixed-plane] [--hard-cut] [--fixed-point] [--warp]\n"
                     "           [--game Prey | --autocalibrate Prey] [--hud-depth 0] [--hud-in-relief] [--hud-mask file.png] [--raw-layers] [--bubbles] [--no-markers] [--own-from 0.88 "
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
    const auto analysis=analyse_layers(frame);
    if (raw_layers) layers={};
    else {
        layers.flip_y=analysis.flip_y.value_or(layers.flip_y);
        layers.linear=analysis.linear.value_or(layers.linear);
    }
    hud.linear_hud=layers.linear && in.clean.srv && frame.color_space==ColorSpace::Sdr;
    std::printf("%s\nApplied: depth %s, HUD %s\n",analysis.report().c_str(),
                layers.flip_y?"flip Y":"upright",hud.linear_hud?"linear":"encoded");
    LayerProbe probe(gpu.device.Get(),shaders);
    auto* depth=probe.orient(gpu.ctx.Get(),in.depth.srv.Get(),layers.flip_y);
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
    auto* scene = apart ? clean : whole;
    std::optional<EmbeddedHud> embedded;
    if (!apart && !hud_in_relief && s.relief>0) {
        embedded.emplace(gpu.device.Get(),shaders);
        scene=embedded->separate(gpu.ctx.Get(),whole,depth,frame.layout.reversed,1);
    }
    relief.render(gpu.ctx.Get(), scene,
                  depth, frame.layout, s);
    if (embedded) embedded->restore(gpu.ctx.Get(),whole,relief);
    if (apart)
        interface_layer.render(gpu.ctx.Get(), whole, clean, relief,
                               hud, 0.0f);
    if (auto* records = apart ? interface_layer.markers() : nullptr) {
        // Where each small island is, and how far it was moved: the disparity between the
        // eyes, in pixels of this picture.
        D3D11_BUFFER_DESC d = {};
        records->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = d.MiscFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> copy;
        check(gpu.device->CreateBuffer(&d, nullptr, &copy), "bubbles");
        gpu.ctx->CopyResource(copy.Get(), records);
        D3D11_MAPPED_SUBRESOURCE map = {};
        check(gpu.ctx->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "bubbles");
        const auto* m = static_cast<const Marker*>(map.pData);
        int carried = 0, left = 0;
        for (UINT i = 0; i < InterfaceMarkers::kMarkers; ++i)
            if (m[i].group) ++(m[i].moving && m[i].edge >= 0.05f ? carried : left);    // as the engine counts
        std::printf("bubbles: %d in the scene, %d on the sheet%s\n", carried, left,
                    carried || hud.at_once ? "" : " (one picture shows no motion: --bubbles)");
        for (UINT i = 0; i < InterfaceMarkers::kMarkers; ++i)
            if (m[i].group && m[i].moving)
                std::printf("  at %.0f,%.0f (%.0f x %.0f): %+.1f px, weight %.3f\n", m[i].x, m[i].y,
                            m[i].box[2] - m[i].box[0], m[i].box[3] - m[i].box[1], m[i].disparity,
                            m[i].shown * m[i].edge);
        gpu.ctx->Unmap(copy.Get(), 0);
    }
    if (mask) {
        if (!embedded && !apart) {
            std::fprintf(stderr,"HUD disabled. No mask available.\n");
            return 2;
        }
        const auto& layer=embedded ? embedded->scene() : interface_layer.layer();
        auto pixels=read_back(gpu.device.Get(),gpu.ctx.Get(),layer.tex.Get());
        for (size_t i=0;i<pixels.size();i+=4)
            pixels[i]=pixels[i+1]=pixels[i+2]=pixels[i+3];
        save_png(mask,frame.width,frame.height,pixels.data());
    }
    const SignalLayout& l = layout_of(signal);
    const Texture out = make_texture(gpu.device.Get(), l.width, l.height,
                                     DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                                     D3D11_BIND_RENDER_TARGET);
    packer.render(gpu.ctx.Get(), out.rtv.Get(), signal,
                  apart ? interface_layer.eye_linear(0) : relief.eye_linear(0),
                  apart ? interface_layer.eye_linear(1) : relief.eye_linear(1));
    save_png(files[1], l.width, l.height,
             read_back(gpu.device.Get(), gpu.ctx.Get(), out.tex.Get()).data());
    if (embedded) {
        if (auto n=embedded->sample(gpu.ctx.Get()))
            std::printf("Embedded HUD: %u protected pixels\n",*n);
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
