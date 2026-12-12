// What two processes do to each other: cards that run late on either side,
// engines that replace one another, processes that die.
#include <chrono>

#include "bridge_for_tests.h"
#include "child.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

double ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                     start)
        .count();
}

}  // namespace

TEST(bridge_the_last_picture_survives_a_resize) {
    // The engine redraws its last picture when a key is pressed, be it in the
    // middle of a change of size, before any new picture is finished.
    Pair b(L"test_survive");
    const Picture small_one = picture(b.game, 320, 180, 1),
                  large_one = picture(b.game, 640, 360, 2);
    BridgeFrame f, none;
    CHECK(b.send(small_one, 1) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    // A reference of our own, so that the failure can be seen, not suffered.
    ComPtr<ID3D11ShaderResourceView> witness = f.color;
    LateCard card(b);
    b.game.ctx->Wait(card.gate.Get(), 1);
    CHECK(send_settled(b, large_one, 2) == Publish::Done);
    CHECK(!b.consumer.acquire(b.engine.ctx.Get(), none));
    witness->AddRef();
    CHECK_MSG(witness->Release() >= 2, "nobody but the test holds the picture");
    CHECK(same(b.engine, f, small_one));
    card.reach(b, 1);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(same(b.engine, f, large_one));
}

TEST(bridge_a_slot_is_not_reused_while_the_engines_card_reads_it) {
    Pair b(L"test_reading");
    const Picture first = picture(b.game, 64, 36, 1);
    const Texture copy =
        make_texture(b.engine.device.Get(), 64, 36, DXGI_FORMAT_R8G8B8A8_UNORM,
                     D3D11_BIND_SHADER_RESOURCE);
    ComPtr<ID3D11Fence> gate, opener;
    HANDLE shared = nullptr;
    check(b.engine.device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&gate)),
          "gate");
    check(gate->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared), "gate");
    check(b.game.device->OpenSharedFence(shared, IID_PPV_ARGS(&opener)), "gate");
    CloseHandle(shared);

    BridgeFrame f;
    CHECK(b.send(first, 1) == Publish::Done);
    finish(b.game);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    // The engine asks for the picture to be read, but its card is busy.
    b.engine.ctx->Wait(gate.Get(), 1);
    ComPtr<ID3D11Resource> source;
    raw(f.color)->GetResource(&source);
    b.engine.ctx->CopyResource(copy.tex.Get(), source.Get());
    b.engine.ctx->Flush();
    for (uint64_t id = 2; id < 14; ++id) {
        const Picture other = picture(b.game, 64, 36, uint8_t(100 + id));
        CHECK(b.send(other, id) != Publish::Failed);
        finish(b.game);
        b.consumer.acquire(b.engine.ctx.Get(), f);   // hands the first one back
    }
    b.game.ctx->Signal(opener.Get(), 1);
    b.game.ctx->Flush();
    CHECK(read_back(b.engine.device.Get(), b.engine.ctx.Get(), copy.tex.Get()) ==
          first.rgba);
}

TEST(bridge_the_only_finished_picture_is_kept) {
    Pair b(L"test_kept");
    const Picture first = picture(b.game, 64, 36, 1), later = picture(b.game, 64, 36, 99);
    CHECK(b.send(first, 1) == Publish::Done);
    finish(b.game);
    LateCard card(b);
    int skipped = 0;
    for (uint64_t id = 2; id < 12; ++id)
        skipped += card.send(b, later, id) == Publish::Busy;
    CHECK_MSG(skipped == 5, "%d skipped", skipped);   // 5 free slots, 10 pictures
    BridgeFrame f;
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f));
    CHECK(f.info.frame_id == 1 && same(b.engine, f, first));
    card.reach(b, 100);
    finish(b.game);
}

TEST(bridge_an_engine_replaced_does_not_cut_off_the_other) {
    Pair b(L"test_two_engines");
    const Picture p = picture(b.game, 64, 36, 1);
    CHECK(b.send(p, 1) == Publish::Done);
    Gpu other = new_gpu();
    BridgeConsumer second;
    CHECK(second.connect(other.device.Get(), L"test_two_engines", b.err));
    CHECK(second.in_charge() && !b.consumer.in_charge());
    BridgeFrame f;
    CHECK(b.send(p, 2) == Publish::Done);
    finish(b.game);
    CHECK(!b.consumer.acquire(b.engine.ctx.Get(), f));   // no longer its pictures
    b.consumer.disconnect();
    for (uint64_t id = 3; id < 6; ++id) CHECK(b.send(p, id) == Publish::Done);
    finish(b.game);
    CHECK(second.acquire(other.ctx.Get(), f, kWait));
    CHECK(f.info.frame_id == 5 && same(other, f, p));
}

TEST(bridge_a_size_that_keeps_changing_does_not_burden_the_game) {
    Pair b(L"test_flapping");
    const Picture color = picture(b.game, 256, 144, 1), large = picture(b.game, 256, 144, 2),
                  half = picture(b.game, 128, 72, 3);
    int rebuilt = 0, refused = 0;
    BridgeFrame f;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) {
        const Picture& depth = i % 2 ? large : half;
        const Publish r = b.producer.publish(b.game.ctx.Get(), color.color.tex.Get(),
                                             depth.depth.srv.Get(),
                                             {uint64_t(i) + 1, 0, false});
        CHECK(r != Publish::Failed);
        refused += r == Publish::Settling;
        finish(b.game);
        if (b.consumer.acquire(b.engine.ctx.Get(), f, 20))
            rebuilt += f.depth_width != 0;
    }
    const double took = ms_since(start);
    const int allowed = 2 + int(took / kRebuildPauseMs);
    // One size or the other is in place: its half of the pictures goes through.
    CHECK_MSG(refused >= 50 - allowed, "%d refused of 50 (%.0f ms)", refused, took);
    CHECK_MSG(rebuilt >= 50 - 2 * allowed, "%d shown (%.0f ms)", rebuilt, took);
    // ... and a size that stays is followed.
    CHECK(send_settled(b, large, 1000) == Publish::Done);
}

TEST(bridge_waits_no_longer_than_asked) {
    Pair b(L"test_patience");
    const Picture p = picture(b.game, 64, 36, 1);
    LateCard card(b);
    card.send(b, p, 1);
    BridgeFrame f;
    double worst = 0;
    for (int i = 0; i < 10; ++i) {
        const auto start = std::chrono::steady_clock::now();
        CHECK(!b.consumer.acquire(b.engine.ctx.Get(), f, 4));
        worst = (std::max)(worst, ms_since(start));
    }
    // Windows may wake us a timer tick late when nobody asked for a finer one.
    CHECK_MSG(worst < 24.0, "asked 4 ms, worst %.1f ms", worst);
    card.reach(b, 1);
    finish(b.game);
}

TEST(bridge_a_killed_engine_frees_the_game) {
    Gpu game = new_gpu();
    BridgeProducer producer;
    std::string err;
    CHECK(producer.open(game.device.Get(), L"test_dead_engine", err));
    const Picture p = picture(game, 64, 36, 1);
    Child engine(L"child_engine", L"test_dead_engine");
    Publish r = Publish::Idle;
    for (int i = 0; i < 500 && r != Publish::Done; ++i) {
        r = producer.publish(game.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(),
                             {uint64_t(i) + 1, 0, false});
        Sleep(10);
    }
    CHECK(r == Publish::Done);
    engine.kill();
    CHECK(producer.publish(game.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(), {}) ==
          Publish::Idle);
}

TEST(bridge_a_killed_game_is_noticed) {
    Child game(L"child_game", L"test_dead_game");
    Gpu engine = new_gpu();
    BridgeConsumer consumer;
    std::string err;
    bool connected = false;
    for (int i = 0; i < 500 && !connected; ++i) {
        connected = consumer.connect(engine.device.Get(), L"test_dead_game", err);
        if (!connected) Sleep(10);
    }
    CHECK_MSG(connected, "%s", err.c_str());
    BridgeFrame f;
    bool got = false;
    for (int i = 0; i < 500 && !got; ++i) {
        got = consumer.acquire(engine.ctx.Get(), f, 10);
        if (!got) Sleep(10);
    }
    CHECK(got && f.width == 64);
    CHECK(consumer.producer_alive());
    game.kill();
    CHECK(!consumer.producer_alive());
    // Its memory may be taken over by a new game, even while we hold it.
    BridgeProducer next;
    CHECK_MSG(next.open(engine.device.Get(), L"test_dead_game", err), "%s", err.c_str());
}

// ---- what the children do -----------------------------------------------------------

namespace sj3d::test {

int child_engine(const std::wstring& name) {
    Gpu gpu = new_gpu();
    BridgeConsumer consumer;
    std::string err;
    BridgeFrame f;
    for (int i = 0; i < 3000; ++i) {   // half a minute at most, if the test dies
        if (!consumer.connected()) consumer.connect(gpu.device.Get(), name, err);
        if (consumer.connected()) consumer.acquire(gpu.ctx.Get(), f, 5);
        Sleep(10);
    }
    return 0;
}

int child_game(const std::wstring& name) {
    Gpu gpu = new_gpu();
    BridgeProducer producer;
    std::string err;
    if (!producer.open(gpu.device.Get(), name, err)) return 1;
    const Picture p = picture(gpu, 64, 36, 1);
    for (int i = 0; i < 3000; ++i) {
        producer.publish(gpu.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(),
                         {uint64_t(i) + 1, 0, false});
        Sleep(10);
    }
    return 0;
}

}  // namespace sj3d::test
