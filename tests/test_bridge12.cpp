// The bridge fed by a Direct3D 12 game, read by the same engine.
#include "bridge12_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

TEST(bridge12_two_queues_stamp_rejects_an_unsubmitted_writer_and_its_probe) {
    Pair12 b(L"writer_stamp");
    const auto p=picture12(b.game,64,36,23);
    ComPtr<ID3D12CommandQueue> render;
    ComPtr<ID3D12Resource> marker;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"render queue");
    StampWriter12 stamps;
    b.game.begin();
    const auto old=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
    b.game.run();
    b.game.begin();
    const auto fresh=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
    CHECK(old && fresh && old!=fresh);
    const auto send=[&](uint64_t id) {
        return b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{id,int64_t(id)*10,true},
            Extra::None,{},0,{id,p.depth.Get(),p.depth_state,true},render.Get(),{marker.Get(),fresh});
    };
    // The writer is still being recorded. Previous bytes must not pass.
    BridgeFrame f;
    CHECK(send(1)==Publish::Done);
    CHECK(!b.consumer.acquire(b.engine.ctx.Get(),f,5));
    b.producer.finish();
    CHECK(!b.producer.poll_probe() && !b.producer.probing());
    CHECK(b.consumer.acquire(b.engine.ctx.Get(),f,kWait) && f.info.flat && f.info.frame_id==1);
    CHECK(b.producer.mismatches()==1 && b.producer.forced_flat()==1 && !b.producer.verified());
    b.game.run();
    b.game.finish();
    CHECK(send(2)==Publish::Done);
    b.producer.finish();
    CHECK(b.shows(p,2,f) && !f.info.flat && f.info.qpc==20);
    const auto result=b.producer.poll_probe();
    CHECK(result && result->token==2 && b.producer.verified()==1);
    // A private recheck must not expose a flat picture, or the previous
    // metadata for the slot whose colour was just overwritten. Cycle
    // through more probes than there are slots before publishing again.
    for (uint64_t id=3;id<11;++id) {
        CHECK(b.producer.publish(b.game.queue.Get(),p.c(),{},{id,int64_t(id)*10,true},
            Extra::None,{},0,{id,p.depth.Get(),p.depth_state,true},render.Get(),
            {marker.Get(),fresh},true)==Publish::Done);
        b.producer.finish();
        const auto probe=b.producer.poll_probe();
        CHECK(probe && probe->token==id);
        CHECK(!b.consumer.acquire(b.engine.ctx.Get(),f,0));
    }
    CHECK(send(11)==Publish::Done);
    b.producer.finish();
    CHECK(b.shows(p,11,f) && !f.info.flat);
    CHECK(b.game.complaints()==0);
}

TEST(bridge12_two_queues_wait_for_both_copies_and_never_recycle_a_pending_pair) {
    Pair12 b(L"two_queues");
    const auto a=picture12(b.game,64,36,13);
    const auto d=picture12(b.game,64,36,57);
    ComPtr<ID3D12CommandQueue> render;
    ComPtr<ID3D12Fence> gate;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"render queue");
    check(b.game.device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&gate)),"gate");
    const auto send=[&](const Picture12& p,uint64_t id) {
        return b.producer.publish(b.game.queue.Get(),p.c(),p.d(),{id,int64_t(id)*10,true},
                                  Extra::None,{},0,{},render.Get());
    };
    BridgeFrame f;
    for (uint64_t i=1;i<=2;++i) {
        auto* slow=i==1 ? render.Get() : b.game.queue.Get();
        check(slow->Wait(gate.Get(),i),"delay one copy");
        const auto first=send(a,10*i);
        const auto second=send(d,10*i+1);
        const auto third=send(a,10*i+2);
        const auto switching=b.send(a,10*i+3);
        const bool early=b.consumer.acquire(b.engine.ctx.Get(),f,5);
        check(gate->Signal(i),"release the delayed copy");
        CHECK(first==Publish::Done && second==Publish::Done);
        CHECK(third==Publish::Busy && switching==Publish::Busy && !early);
        b.producer.finish();
        CHECK(b.shows(d,10*i+1,f) && f.info.qpc==int64_t(10*i+1)*10);
        CHECK(b.send(a,10*i+4)==Publish::Done && b.shows(a,10*i+4,f));
        b.producer.finish();
    }
    CHECK(b.game.complaints()==0);
}

TEST(bridge12_survey_candidates_without_showing_trials) {
    Pair12 b(L"survey12");
    constexpr UINT w=320,h=180;
    std::vector<uint32_t> rgb(w*h);
    std::vector<float> z(w*h),other(w*h);
    for (UINT y=0;y<h;++y) for (UINT x=0;x<w;++x) {
        const bool post=y>=110 && x%32<13;
        z[y*w+x]=post?.08f:.002f;
        other[y*w+x]=y>=110 && (x+7)%32<13?.08f:.002f;
        rgb[y*w+x]=post?0xffcd9b5c:0xff14509b;
    }
    constexpr auto state=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    const auto colour=b.game.texture(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
    const auto tex=[&](const auto& data) {
        return b.game.texture(w,h,DXGI_FORMAT_D32_FLOAT,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                              data.data(),4,state);
    };
    const auto a=tex(z),d=tex(other);
    for (uint64_t id=1;id<=4;++id) {
        auto* candidate=id==2?d.Get():a.Get();
        const auto sent=b.producer.publish(b.game.queue.Get(),{colour.Get(),D3D12_RESOURCE_STATE_PRESENT},
            {id==1?nullptr:a.Get(),state},{id,1,true},Extra::None,{},0,{id,candidate,state,true});
        CHECK(sent==Publish::Done && b.producer.probing());
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),frame,kWait) && frame.info.flat==(id==1));
        if (id!=1) {
            const auto bytes=bytes_of(b.engine,frame.depth.Get());
            CHECK(bytes.size()==z.size()*4 && std::memcmp(bytes.data(),z.data(),bytes.size())==0);
        }
        b.game.finish();
        const auto result=b.producer.poll_probe();
        CHECK(result && result->token==id && result->geometry.edges>=100);
        if (result) {
            if (id==2) CHECK(!result->geometry.flip_y);
            else CHECK(result->geometry.flip_y==false);
        }
        CHECK(!b.producer.poll_probe());
    }
    CHECK(b.game.complaints()==0);
}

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
                                         {layer.Get(), kReads}, empty,{id,p.depth.Get(),p.depth_state,true}) == Publish::Done,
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
            b.game.finish();
            const auto checked=b.producer.poll_probe();
            CHECK(checked && checked->token==id && checked->geometry.coverage>0);
        }
    // And a picture without any, right after.
    const Picture12 p = picture12(b.game, 64, 36, uint8_t(++id));
    CHECK(b.send(p, id) == Publish::Done && b.shows(p, id, f) && !f.layer);
    b.game.finish();
    CHECK(b.game.complaints() == 0);
}

TEST(bridge12_msaa_roundtrip_and_resize) {
    Pair12 b(L"test12_msaa");
    const Picture12 p = picture12(b.game, 64, 36, 1);
    const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1};
    ComPtr<ID3D12DescriptorHeap> views;
    check(b.game.device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)), "DSV heap");
    auto handle = views->GetCPUDescriptorHandleForHeapStart();
    uint64_t id = 0;
    for (UINT n : {2u, 4u, 8u}) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{DXGI_FORMAT_D32_FLOAT_S8X24_UINT,n};
        check(b.game.device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&q,sizeof q),
              "MSAA support");
        if (!q.NumQualityLevels) { std::printf("    D3D12: %ux unavailable\n",n); continue; }
        std::printf("    D3D12: %ux\n",n);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = q.Format;
        clear.DepthStencil.Depth = .375f;
        const auto depth = b.game.texture(64,36,q.Format,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                                          nullptr,0,D3D12_RESOURCE_STATE_DEPTH_WRITE,n,&clear);
        b.game.device->CreateDepthStencilView(depth.Get(),nullptr,handle);
        b.game.begin();
        b.game.list->ClearDepthStencilView(handle,D3D12_CLEAR_FLAG_DEPTH,.375f,0,0,nullptr);
        b.game.run();
        CHECK_MSG(b.producer.publish(b.game.queue.Get(),p.c(),{depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE},
                                     {++id,0,n==4},Extra::None,{},0,
                                     {n,depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,n==4})==Publish::Done,
                  "%s",b.producer.last_error().c_str());
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(), frame, kWait));
        if (!frame.depth) return;
        CHECK(!frame.info.flat && frame.info.frame_id==id);
        const auto bytes = bytes_of(b.engine,frame.depth.Get());
        std::vector<float> wanted(64*36,.375f);
        CHECK(bytes.size()==wanted.size()*4 && !std::memcmp(bytes.data(),wanted.data(),bytes.size()));
        b.game.finish();
        const auto result=b.producer.poll_probe();
        CHECK(result && result->token==n && result->geometry.edges==0);
    }
    CHECK(id>0);
    CHECK(b.send(p,++id) == Publish::Done);
    BridgeFrame f;
    CHECK(b.shows(p,id,f));
    b.game.finish();
    CHECK(b.game.complaints()==0);
}
