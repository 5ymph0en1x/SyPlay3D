// The bridge fed by a Direct3D 12 game, read by the same engine.
#include "bridge12_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

TEST(bridge12_picture_arrives_exact) {
    Pair12 b(L"test12_exact");
    BridgeFrame f;
    for (uint64_t id = 1; id < 20; ++id) {
        const Picture12 p = picture12(b.game, 64, 36, uint8_t(id));
        CHECK_MSG(b.send(p, id) == Publish::Done, "%s", b.producer.last_error().c_str());
        CHECK(b.shows(p, id, f));
        CHECK(f.info.qpc == int64_t(id) * 10 && f.info.reversed_depth && !f.info.flat);
        b.game.finish();
    }
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_every_depth_format) {
    Pair12 b(L"test12_formats");
    constexpr UINT w = 48, h = 32;
    BridgeFrame f;
    const Picture12 base = picture12(b.game, w, h, 3);
    std::vector<uint32_t> d24(size_t(w) * h);
    std::vector<uint16_t> d16(size_t(w) * h);
    for (size_t i = 0; i < d24.size(); ++i) {
        d24[i] = uint32_t(std::lround(double(base.z[i]) * 0xFFFFFF));
        d16[i] = uint16_t(std::lround(base.z[i] * 65535.0f));
    }
    struct Case {
        DXGI_FORMAT format;
        const void* pixels;
        UINT bytes;
        double within;
    };
    uint64_t id = 0;
    for (const Case& c : {Case{DXGI_FORMAT_R32_TYPELESS, base.z.data(), 4, 0.0},
                          Case{DXGI_FORMAT_D32_FLOAT_S8X24_UINT, base.z.data(), 4, 0.0},
                          Case{DXGI_FORMAT_R32G8X24_TYPELESS, base.z.data(), 4, 0.0},
                          Case{DXGI_FORMAT_D24_UNORM_S8_UINT, d24.data(), 4, 1e-7},
                          Case{DXGI_FORMAT_D16_UNORM, d16.data(), 2, 1e-5}}) {
        const auto state = D3D12_RESOURCE_STATE_DEPTH_READ |
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        const auto depth = b.game.texture(w, h, c.format, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                                          c.pixels, c.bytes, state);
        CHECK_MSG(b.producer.publish(b.game.queue.Get(), base.c(), {depth.Get(), state},
                                     {++id, 0, true}) == Publish::Done,
                  "%s", b.producer.last_error().c_str());
        CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait) && f.info.frame_id == id);
        const auto bytes = bytes_of(b.engine, f.depth.Get());
        double worst = 0;
        for (size_t i = 0; i < base.z.size(); ++i) {
            float v;
            std::memcpy(&v, &bytes[i * 4], 4);
            const double wanted = c.bytes == 2 ? d16[i] / 65535.0
                                  : c.within > 0 ? double(d24[i]) / 0xFFFFFF : base.z[i];
            worst = (std::max)(worst, std::abs(v - wanted));
        }
        CHECK_MSG(worst <= c.within, "format %d: %g", int(c.format), worst);
        b.game.finish();
    }
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_puts_the_games_textures_back) {
    // The game goes on as if nothing had happened: it uses them in the state it left
    // them in, and Direct3D's own checks find nothing to say.
    Pair12 b(L"test12_states");
    const Picture12 p = picture12(b.game, 64, 36, 5);
    CHECK(b.send(p, 1) == Publish::Done);
    b.game.begin();
    b.game.barrier(p.color.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    b.game.barrier(p.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                   D3D12_RESOURCE_STATE_DEPTH_READ);
    b.game.run();
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_idle_without_an_engine) {
    Game12 game;
    BridgeProducer12 producer;
    std::string err;
    CHECK_MSG(producer.open(game.device.Get(), L"test12_idle", err), "%s", err.c_str());
    const Picture12 p = picture12(game, 64, 36, 1);
    CHECK(!producer.wanted());
    CHECK(producer.publish(game.queue.Get(), p.c(), p.d(), {1, 0, true}) == Publish::Idle);
    Gpu engine = new_gpu();
    BridgeConsumer consumer;
    BridgeFrame f;
    CHECK(consumer.connect(engine.device.Get(), L"test12_idle", err));
    CHECK(producer.wanted());
    CHECK(producer.publish(game.queue.Get(), p.c(), p.d(), {2, 0, true}) == Publish::Done);
    CHECK(consumer.acquire(engine.ctx.Get(), f, kWait) && f.info.frame_id == 2);
    consumer.disconnect();
    CHECK(!producer.wanted());
    CHECK(producer.publish(game.queue.Get(), p.c(), p.d(), {3, 0, true}) == Publish::Idle);
    game.finish();
    CHECK(game.complaints() == 0);
}

TEST(bridge12_follows_a_resize_and_a_menu) {
    Pair12 b(L"test12_resize");
    BridgeFrame f;
    const Picture12 p = picture12(b.game, 64, 36, 1), q = picture12(b.game, 96, 54, 2);
    CHECK(b.send(p, 1) == Publish::Done && b.shows(p, 1, f));
    // A menu: no depth, no new textures.
    CHECK(b.producer.publish(b.game.queue.Get(), p.c(), {}, {2, 0, true}) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait) && f.info.flat);
    CHECK(b.send(p, 3) == Publish::Done && b.shows(p, 3, f) && !f.info.flat);
    // The card is still busy with the old size when the new one comes.
    Publish r = Publish::Busy;
    for (int i = 0; i < 200 && r != Publish::Done; ++i, Sleep(5)) r = b.send(q, 4);
    CHECK(r == Publish::Done && b.shows(q, 4, f));
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_a_late_card_never_holds_the_game) {
    Pair12 b(L"test12_late");
    const Picture12 p = picture12(b.game, 64, 36, 1);
    BridgeFrame f;
    CHECK(b.send(p, 1) == Publish::Done && b.shows(p, 1, f));
    ComPtr<ID3D12Fence> gate;
    check(b.game.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "gate");
    b.game.queue->Wait(gate.Get(), 1);          // the card stops here
    const uint64_t before = GetTickCount64();
    int done = 0, busy = 0;
    for (uint64_t id = 2; id < 40; ++id) {
        const Publish r = b.send(p, id);
        done += r == Publish::Done;
        busy += r == Publish::Busy;
    }
    CHECK_MSG(done >= 3 && done + busy == 38, "%d done, %d busy", done, busy);
    CHECK(GetTickCount64() - before < 1000);
    // The engine still has its picture, and the card catches up.
    CHECK(same(b.engine, f, Picture{{}, {}, p.rgba, p.z}));
    gate->Signal(1);
    b.game.finish();
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait) && f.info.frame_id > 2);
    CHECK(b.send(p, 100) == Publish::Done && b.shows(p, 100, f));
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_depth_freed_by_the_game_at_once) {
    // The game waits for its own work only, then frees its depth: our copy of it is
    // still to come.
    Pair12 b(L"test12_freed");
    Picture12 p = picture12(b.game, 64, 36, 4);
    const std::vector<float> z = p.z;
    ComPtr<ID3D12Fence> gate;
    check(b.game.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "gate");
    b.game.queue->Wait(gate.Get(), 1);
    CHECK(b.send(p, 1) == Publish::Done);
    ID3D12Resource* const raw = p.depth.Detach();
    CHECK(raw->Release() > 0);                  // ours
    gate->Signal(1);
    BridgeFrame f;
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    const auto depth = bytes_of(b.engine, f.depth.Get());
    CHECK(std::memcmp(depth.data(), z.data(), depth.size()) == 0);
    b.game.finish();
    raw->AddRef();
    b.producer.wanted();                        // tidies up
    CHECK(raw->Release() == 0);                 // given back
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_hdr_colour_and_clean_picture) {
    Pair12 b(L"test12_hdr");
    BridgeFrame f;
    const Picture12 p = picture12(b.game, 64, 36, 1, DXGI_FORMAT_R10G10B10A2_UNORM);
    const Picture12 clean = picture12(b.game, 64, 36, 9, DXGI_FORMAT_R10G10B10A2_UNORM);
    CHECK(b.producer.publish(b.game.queue.Get(), p.c(), p.d(), {1, 0, true}, Extra::Clean,
                             clean.c()) ==
          Publish::Done);
    CHECK(b.shows(p, 1, f));
    CHECK(f.color_format == DXGI_FORMAT_R10G10B10A2_UNORM);
    CHECK(f.clean && bytes_of(b.engine, f.clean.Get()) == clean.rgba);
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_layer_is_only_read) {
    // An interface drawn apart, in a state that is not to be changed, with smaller copies
    // whose state nobody knows. What counts its alpha the other way round is turned.
    Pair12 b(L"test12_layer");
    constexpr auto kReads = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    std::vector<uint8_t> bytes(64 * 36 * 4);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 7);
    BridgeFrame f;
    uint64_t id = 0;
    for (const auto format : {DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM,
                              DXGI_FORMAT_B8G8R8A8_TYPELESS})
        for (const float empty : {0.0f, 1.0f}) {
            const auto layer = b.game.texture(64, 36, format,
                                              D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                              bytes.data(), 4, kReads);
            const Picture12 p = picture12(b.game, 64, 36, uint8_t(++id));
            CHECK_MSG(b.producer.publish(b.game.queue.Get(), p.c(), p.d(),
                                         {id, int64_t(id) * 10, true}, Extra::Layer,
                                         {layer.Get(), kReads}, empty) == Publish::Done,
                      "%s", b.producer.last_error().c_str());
            CHECK(b.shows(p, id, f));
            CHECK(f.layer && !f.clean);
            if (!f.layer) return;
            const auto got = bytes_of(b.engine, f.layer.Get());
            const bool bgr = format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
            int wrong = 0;
            for (size_t i = 0; i < bytes.size(); i += 4) {
                wrong += got[i] != bytes[i + (bgr ? 2 : 0)] || got[i + 1] != bytes[i + 1] ||
                         got[i + 2] != bytes[i + (bgr ? 0 : 2)] ||
                         got[i + 3] != (empty > 0 ? 255 - bytes[i + 3] : bytes[i + 3]);
            }
            CHECK_MSG(wrong == 0, "format %d, empty %g: %d", int(format), empty, wrong);
        }
    // And a picture without any, right after.
    const Picture12 p = picture12(b.game, 64, 36, uint8_t(++id));
    CHECK(b.send(p, id) == Publish::Done && b.shows(p, id, f) && !f.layer);
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_refuses_what_it_cannot_send) {
    Pair12 b(L"test12_refuse");
    const Picture12 p = picture12(b.game, 64, 36, 1);
    const auto soft = b.game.texture(64, 36, DXGI_FORMAT_D32_FLOAT,
                                     D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, nullptr, 0,
                                     D3D12_RESOURCE_STATE_DEPTH_WRITE, 4);
    CHECK(b.producer.publish(b.game.queue.Get(), p.c(),
                             {soft.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE}, {1, 0, true}) ==
          Publish::Failed);
    CHECK(b.producer.last_error().find("4 samples") != std::string::npos);
    CHECK(b.send(p, 2) == Publish::Done);       // and goes on afterwards
    b.game.finish();
}
