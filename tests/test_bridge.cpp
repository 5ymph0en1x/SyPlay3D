#include <chrono>
#include <cstring>
#include <d3dcompiler.h>

#include "addon/depth_snapshot.h"
#include "bridge/depth_copy.h"
#include "check.h"
#include "bridge_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

TEST(bridge_msaa_reads_foreground_in_both_depth_directions) {
    Pair b(L"test_msaa11");
    auto* device = b.game.device.Get();
    auto* ctx = b.game.ctx.Get();
    // Same typeless depth/stencil format as Planet Crafter. Give each
    // sample its own depth, then compare every pixel after the bridge.
    constexpr char source[] = R"(
    float4 vs(uint id : SV_VertexID) : SV_Position {
        return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
    }
    float ps(uint i : SV_SampleIndex) : SV_Depth { return (i + 1) / 16.0; }
    )";
    ComPtr<ID3DBlob> vs, ps;
    check(D3DCompile(source, sizeof source - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0",
                     0, 0, &vs, nullptr), "test VS");
    check(D3DCompile(source, sizeof source - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0",
                     0, 0, &ps, nullptr), "test PS");
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex), "VS");
    check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel), "PS");
    constexpr UINT w = 67, h = 37;
    const auto p = picture(b.game, w, h, 5);
    DepthSnapshot snapshot;
    uint64_t id = 0;
    int tested = 0;
    CHECK(!depth_samples(0) && !depth_samples(3) && !depth_samples(16));
    for (UINT n : {2u, 4u, 8u, 1u, 4u}) {
        UINT levels = 0;
        check(device->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, n, &levels),
              "MSAA support");
        if (!levels) { std::printf("    D3D11: %ux unavailable\n", n); continue; }
        std::printf("    D3D11: %ux\n", n);
        if (n > 1) ++tested;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.ArraySize = desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
        desc.SampleDesc.Count = n;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> depth;
        check(device->CreateTexture2D(&desc, nullptr, &depth), "MSAA depth");
        D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
        vd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        vd.ViewDimension = n > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
        ComPtr<ID3D11DepthStencilView> dsv;
        check(device->CreateDepthStencilView(depth.Get(), &vd, &dsv), "MSAA DSV");
        ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        const D3D11_VIEWPORT vp{0,0,float(w),float(h),0,1};
        ctx->RSSetViewports(1,&vp);
        ctx->OMSetRenderTargets(0,nullptr,dsv.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vertex.Get(),nullptr,0);
        ctx->PSSetShader(pixel.Get(),nullptr,0);
        ctx->Draw(3,0);
        ctx->ClearState();
        CHECK_MSG(snapshot.take(device,ctx,depth.Get(),b.err), "%s", b.err.c_str());
        if (!snapshot.view()) return;
        ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        for (bool reversed : {false,true}) {
            CHECK_MSG(b.producer.publish(ctx,p.color.tex.Get(),snapshot.view(),{++id,0,reversed}) ==
                      Publish::Done, "%s", b.producer.last_error().c_str());
            BridgeFrame frame;
            CHECK(b.consumer.acquire(b.engine.ctx.Get(), frame, kWait));
            if (!frame.depth) return;
            CHECK(!frame.info.flat && frame.info.reversed_depth == reversed && frame.info.frame_id == id);
            const auto bytes = bytes_of(b.engine,frame.depth.Get());
            std::vector<float> wanted(w*h, (reversed ? float(n) : 1.f)/16.f);
            CHECK_MSG(bytes.size()==wanted.size()*4 && !std::memcmp(bytes.data(),wanted.data(),bytes.size()),
                      "%ux, reversed=%d", n, int(reversed));
        }
    }
    CHECK(tested>0);
}

TEST(bridge_picture_arrives_exact) {
    Pair b(L"test_exact");
    const Picture p = picture(b.game, 320, 180, 5);
    CHECK_MSG(b.send(p, 1) == Publish::Done, "%s", b.producer.last_error().c_str());
    BridgeFrame f;
    CHECK_MSG(b.consumer.acquire(b.engine.ctx.Get(), f, kWait), "%s",
              b.consumer.last_error().c_str());
    CHECK(f.width == 320 && f.height == 180);
    CHECK(f.info.frame_id == 1 && f.info.qpc == 10 && f.info.reversed_depth);
    CHECK(f.color && same(b.engine, f, p));
}

TEST(bridge_newest_wins) {
    Pair b(L"test_newest");
    const Picture one = picture(b.game, 64, 36, 1), two = picture(b.game, 64, 36, 2),
                  three = picture(b.game, 64, 36, 3);
    CHECK(b.send(one, 1) == Publish::Done);
    CHECK(b.send(two, 2) == Publish::Done);
    CHECK(b.send(three, 3) == Publish::Done);
    finish(b.game);
    BridgeFrame f;
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(f.info.frame_id == 3 && same(b.engine, f, three));
    CHECK(!b.consumer.acquire(b.engine.ctx.Get(), f));
}

TEST(bridge_regional_engine_prefers_a_recent_verified_original) {
    Pair b(L"test_verified");
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    const auto ms = [&](double t) { return int64_t(t * double(hz.QuadPart) / 1000.0); };
    const Picture live = picture(b.game, 64, 36, 5), flat = picture(b.game, 64, 36, 80);
    const int64_t start = ms(1000);
    // Every picture keeps its own colour, depth and time, whichever is taken.
    const auto send = [&](uint64_t id, bool depth, double at) {
        const Picture& p = depth ? live : flat;
        const auto sent = b.producer.publish(b.game.ctx.Get(), p.color.tex.Get(),
                                             depth ? p.depth.srv.Get() : nullptr,
                                             {id, start + ms(at), true});
        CHECK_MSG(sent == Publish::Done, "picture %d: %d %s", int(id), int(sent),
                  b.producer.last_error().c_str());
    };
    const auto take = [&](uint64_t id, bool depth) {
        finish(b.game);
        BridgeFrame f;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
        CHECK_MSG(f.info.frame_id == id && f.info.flat == !depth, "wanted %d, got %d flat %d",
                  int(id), int(f.info.frame_id), int(f.info.flat));
        if (f.info.frame_id == id && depth) CHECK(same(b.engine, f, live));
        // The slots handed back in this burst stay protected until the engine's
        // card has read them: without this, the game rightly skips a picture.
        finish(b.engine);
    };
    // Without the opt-in, the newest one, as always.
    send(1, true, 0); send(2, false, 9);
    take(2, false);
    b.consumer.regional_depth(true);
    // While flat is shown, a lone verified picture would only be a flash.
    send(3, true, 12); send(4, false, 18);
    take(4, false);
    // Relief starts on the newest original only.
    send(5, true, 20);
    take(5, true);
    // It is then carried on by the newest verified one, not the first; then
    // never by one older than it.
    send(6, true, 25); send(7, true, 30); send(8, false, 40); send(9, false, 50);
    take(7, true);
    take(9, false);
    BridgeFrame none;
    CHECK(!b.consumer.acquire(b.engine.ctx.Get(), none));
    // The flat one shown ended the relief: what follows has to start again.
    send(10, true, 55); send(11, false, 60);
    take(11, false);
    // A verified newest one is still the best, and carries on over and over.
    send(12, true, 65); send(13, true, 70);
    take(13, true);
    send(14, true, 80); send(15, false, 85);
    take(14, true);
    send(16, true, 90); send(17, false, 95);
    take(16, true);
    // Too old, or dated after the flat one: the past is not shown for the present.
    send(18, true, 100); send(19, false, 131);
    take(19, false);
    send(20, true, 140);
    take(20, true);
    send(21, true, 160); send(22, false, 150);
    take(22, false);
    // Verified and already presented: it cannot come back.
    send(23, true, 200);
    take(23, true);
    send(24, false, 210);
    take(24, false);
    // The opt-in is withdrawn with the engine's regional reader.
    b.consumer.regional_depth(false);
    send(25, true, 220);
    take(25, true);
    send(26, true, 225); send(27, false, 230);
    take(27, false);
}

TEST(bridge_a_held_picture_never_stalls_the_game) {
    Pair b(L"test_held");
    const Picture held = picture(b.game, 256, 144, 9);
    CHECK(b.send(held, 1) == Publish::Done);
    BridgeFrame f;
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    const Picture other = picture(b.game, 256, 144, 77);
    double slowest = 0.0;
    for (int i = 0; i < 50; ++i) {
        const auto start = std::chrono::steady_clock::now();
        CHECK(b.send(other, 2 + i) != Publish::Failed);   // or skipped: never late
        const std::chrono::duration<double, std::milli> took =
            std::chrono::steady_clock::now() - start;
        slowest = (std::max)(slowest, took.count());
    }
    CHECK_MSG(slowest < 20.0, "slowest publish %.2f ms", slowest);
    finish(b.game);
    CHECK(same(b.engine, f, held));
    CHECK(b.send(other, 60) == Publish::Done);
    finish(b.game);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(f.info.frame_id == 60 && same(b.engine, f, other));
}

TEST(bridge_a_card_far_behind_still_shows_pictures) {
    // Worse than any queue a game may build: ten pictures behind, more than
    // there are slots. Some are skipped; the engine must still get some.
    Pair b(L"test_overloaded");
    LateCard card(b);
    const Picture even = picture(b.game, 64, 36, 3), odd = picture(b.game, 64, 36, 200);
    int shown = 0;
    uint64_t last = 0;
    for (uint64_t id = 1; id <= 60; ++id) {
        card.send(b, (id & 1) ? odd : even, id);
        if (id <= 10) continue;
        card.reach(b, id - 10);
        card.wait(id - 10);
        BridgeFrame f;
        if (!b.consumer.acquire(b.engine.ctx.Get(), f)) continue;
        ++shown;
        CHECK(f.info.frame_id > last && f.info.frame_id <= id - 10);
        last = f.info.frame_id;
        CHECK(same(b.engine, f, (f.info.frame_id & 1) ? odd : even));
    }
    card.reach(b, 1000);
    CHECK_MSG(shown >= 10, "%d pictures shown out of 50", shown);
}

TEST(bridge_a_game_whose_gpu_runs_late_is_still_shown) {
    // The usual case of a demanding game: its processor is several pictures
    // ahead of its graphics card, so the newest picture published is NEVER
    // finished. The engine must take the newest one that is.
    Pair b(L"test_late");
    LateCard card(b);
    std::vector<Picture> pictures;
    for (int i = 0; i <= 12; ++i) pictures.push_back(picture(b.game, 64, 36, uint8_t(i * 11)));
    for (uint64_t id = 1; id <= 4; ++id) card.send(b, pictures[id], id);
    BridgeFrame f;
    CHECK(!b.consumer.acquire(b.engine.ctx.Get(), f, 20));
    // From here the card stays two pictures behind, for ever.
    for (uint64_t id = 5; id <= 12; ++id) {
        card.reach(b, id - 3);
        card.send(b, pictures[id], id);
        card.wait(id - 3);
        const bool got = b.consumer.acquire(b.engine.ctx.Get(), f, kWait);
        CHECK_MSG(got && f.info.frame_id == id - 3, "picture %d: got %d (%d)", int(id),
                  got, int(f.info.frame_id));
        if (got) CHECK(same(b.engine, f, pictures[f.info.frame_id]));
    }
    card.reach(b, 100);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
}

TEST(bridge_follows_a_resize) {
    Pair b(L"test_resize");
    const Picture little = picture(b.game, 320, 180, 1),
                  large = picture(b.game, 640, 360, 2);
    BridgeFrame f;
    CHECK(b.send(little, 1) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(b.send(little, 2) == Publish::Done);   // left unread
    CHECK(send_settled(b, large, 3) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(f.width == 640 && f.height == 360 && f.info.frame_id == 3);
    CHECK(same(b.engine, f, large));
}

TEST(bridge_depth_may_be_smaller_than_the_colour) {
    Pair b(L"test_upscaler");
    const Picture color = picture(b.game, 320, 180, 1), depth = picture(b.game, 160, 90, 2);
    CHECK(b.producer.publish(b.game.ctx.Get(), color.color.tex.Get(),
                             depth.depth.srv.Get(), {1, 0, false}) == Publish::Done);
    BridgeFrame f;
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(f.width == 320 && f.depth_width == 160 && f.depth_height == 90);
    CHECK(bytes_of(b.engine, raw(f.color)) == color.rgba);
}

TEST(bridge_idle_without_an_engine) {
    Gpu game = new_gpu();
    BridgeProducer producer;
    std::string err;
    CHECK(producer.open(game.device.Get(), L"test_idle", err));
    const Picture p = picture(game, 64, 36, 1);
    CHECK(producer.publish(game.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(), {}) ==
          Publish::Idle);
    LUID adapter;
    CHECK(BridgeConsumer::find_game(L"test_idle", adapter) == BridgeConsumer::Game::There);
    producer.close();
    CHECK(BridgeConsumer::find_game(L"test_idle", adapter) == BridgeConsumer::Game::None);
}

TEST(bridge_engine_comes_back) {
    Pair b(L"test_return");
    const Picture p = picture(b.game, 64, 36, 1), q = picture(b.game, 64, 36, 2);
    BridgeFrame f;
    CHECK(b.send(p, 1) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    // Gone with a slot in hand, as a killed engine goes.
    b.consumer.disconnect();
    CHECK(b.send(p, 2) == Publish::Idle);
    CHECK(b.consumer.connect(b.engine.device.Get(), L"test_return", b.err));
    for (uint64_t id = 3; id < 8; ++id) CHECK(b.send(q, id) == Publish::Done);
    finish(b.game);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(f.info.frame_id == 7 && same(b.engine, f, q));
}

TEST(bridge_engine_killed_with_a_slot_in_hand) {
    Pair b(L"test_killed");
    const Picture p = picture(b.game, 64, 36, 1), q = picture(b.game, 64, 36, 2);
    BridgeFrame f;
    CHECK(b.send(p, 1) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(b.send(p, 2) == Publish::Done);
    // A second engine, the first one never having said goodbye.
    BridgeConsumer second;
    CHECK(second.connect(b.engine.device.Get(), L"test_killed", b.err));
    for (uint64_t id = 3; id < 12; id += 4) {
        CHECK(b.send(p, id) == Publish::Done);
        finish(b.game);
        CHECK(second.acquire(b.engine.ctx.Get(), f, kWait));
        CHECK(f.info.frame_id == id);
        for (uint64_t more = 1; more < 4; ++more)
            CHECK(b.send(q, id + more) == Publish::Done);
        finish(b.game);
        CHECK(same(b.engine, f, p));   // still ours, whatever came since
    }
}

TEST(bridge_leaves_the_games_state_alone) {
    Pair b(L"test_state");
    const Picture p = picture(b.game, 64, 36, 1);
    const Texture target = make_texture(b.game.device.Get(), 64, 36,
                                        DXGI_FORMAT_R8G8B8A8_UNORM,
                                        D3D11_BIND_RENDER_TARGET);
    auto* ctx = b.game.ctx.Get();
    ctx->OMSetRenderTargets(1, target.rtv.GetAddressOf(), nullptr);
    ctx->CSSetShaderResources(0, 1, p.color.srv.GetAddressOf());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
    CHECK(b.send(p, 1) == Publish::Done);

    ComPtr<ID3D11RenderTargetView> rtv;
    ctx->OMGetRenderTargets(1, &rtv, nullptr);
    ComPtr<ID3D11ShaderResourceView> srv;
    ctx->CSGetShaderResources(0, 1, &srv);
    ComPtr<ID3D11ComputeShader> shader;
    ctx->CSGetShader(&shader, nullptr, nullptr);
    D3D11_PRIMITIVE_TOPOLOGY topology;
    ctx->IAGetPrimitiveTopology(&topology);
    CHECK(rtv == target.rtv);
    CHECK(srv == p.color.srv);
    CHECK(!shader);
    CHECK(topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
    ctx->ClearState();
}

TEST(bridge_refuses_what_it_cannot_send) {
    Pair b(L"test_refuse");
    const Picture p = picture(b.game, 64, 36, 1);
    const Texture odd = make_texture(b.game.device.Get(), 64, 36, DXGI_FORMAT_R8_UNORM,
                                     D3D11_BIND_SHADER_RESOURCE);
    CHECK(b.producer.publish(b.game.ctx.Get(), odd.tex.Get(), p.depth.srv.Get(), {}) ==
          Publish::Failed);
    CHECK(!b.producer.last_error().empty());
    CHECK(b.send(p, 1) == Publish::Done);   // and goes on afterwards
}
