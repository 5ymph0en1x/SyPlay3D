// What the capture add-on needs from the bridge: pictures without a scene, and
// the account of how a picture is made.
#include "bridge_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

TEST(bridge_flat_picture_costs_no_new_textures) {
    Pair b(L"test_flat");
    const Picture p = picture(b.game, 64, 36, 1), q = picture(b.game, 64, 36, 9);
    // The scene's depth is smaller than its colour: a menu must not change that.
    const Picture lesser = picture(b.game, 32, 18, 5);
    BridgeFrame scene, menu, again;
    const auto send = [&](const Picture& colour, ID3D11ShaderResourceView* depth, uint64_t id) {
        const Publish r = b.producer.publish(b.game.ctx.Get(), colour.color.tex.Get(), depth,
                                             {id, 0, true});
        finish(b.game);
        return r;
    };
    CHECK(send(p, lesser.depth.srv.Get(), 1) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), scene, kWait));
    CHECK(!scene.info.flat);
    CHECK(send(q, nullptr, 2) == Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), menu, kWait));
    CHECK(menu.info.flat);
    CHECK(bytes_of(b.engine, menu.color.Get()) == q.rgba);
    CHECK(send(p, lesser.depth.srv.Get(), 3) == Publish::Done);   // not Settling
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), again, kWait));
    CHECK(!again.info.flat);
    CHECK(again.depth_width == 32);
}

TEST(bridge_flat_picture_before_any_scene) {
    Pair b(L"test_flat_first");
    const Picture p = picture(b.game, 64, 36, 1);
    BridgeFrame f;
    CHECK(b.producer.publish(b.game.ctx.Get(), p.color.tex.Get(), nullptr, {1, 0, false}) ==
          Publish::Done);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    CHECK(f.info.flat);
    CHECK(bytes_of(b.engine, f.color.Get()) == p.rgba);
}

TEST(bridge_wanted_only_with_an_engine) {
    Gpu game = new_gpu(), engine = new_gpu();
    BridgeProducer producer;
    BridgeConsumer consumer;
    std::string err;
    CHECK(!producer.wanted());
    CHECK(producer.open(game.device.Get(), L"test_wanted", err));
    CHECK(!producer.wanted());
    CHECK(consumer.connect(engine.device.Get(), L"test_wanted", err));
    CHECK(producer.wanted());
    consumer.disconnect();
    CHECK(!producer.wanted());
}

TEST(bridge_diary) {
    Pair b(L"test_diary");
    std::string text = "untouched";
    CHECK(!b.producer.diary_asked());
    CHECK(!b.consumer.read_diary(text));
    b.consumer.ask_diary();
    CHECK(b.producer.diary_asked());
    CHECK(!b.consumer.read_diary(text));
    CHECK(text == "untouched");
    b.producer.write_diary("how it was made");
    CHECK(!b.producer.diary_asked());
    CHECK(b.consumer.read_diary(text) && text == "how it was made");
    // The next question does not take the old answer for its own.
    b.consumer.ask_diary();
    CHECK(!b.consumer.read_diary(text));
    b.producer.write_diary(std::string(kDiaryBytes + 1000, 'x'));
    CHECK(b.consumer.read_diary(text) && text == std::string(kDiaryBytes, 'x'));
}

TEST(bridge_clean_picture_and_weapon_range) {
    Pair b(L"test_clean");
    const Picture p = picture(b.game, 64, 36, 1), clean = picture(b.game, 64, 36, 9);
    BridgeFrame first, second, third;
    FrameInfo info{1, 0, true, 0.88f, 1.0f};
    const auto send = [&](ID3D11Texture2D* without) {
        Publish r = Publish::Busy;
        for (int i = 0; i < 200 && r != Publish::Done; ++i) {
            r = b.producer.publish(b.game.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(), info,
                                   without);
            if (r != Publish::Done) Sleep(10);
        }
        ++info.frame_id;
        finish(b.game);
        return r == Publish::Done;
    };
    CHECK(send(nullptr) && b.consumer.acquire(b.engine.ctx.Get(), first, kWait));
    CHECK(!first.clean && first.info.own_from == 0.88f && first.info.own_to == 1.0f);
    CHECK(send(clean.color.tex.Get()) &&
          b.consumer.acquire(b.engine.ctx.Get(), second, kWait));
    CHECK(second.clean && bytes_of(b.engine, second.clean.Get()) == clean.rgba);
    CHECK(bytes_of(b.engine, second.color.Get()) == p.rgba);
    // A picture without one, later: no new textures, and nothing stale.
    CHECK(b.producer.publish(b.game.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(), info) ==
          Publish::Done);
    finish(b.game);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), third, kWait) && !third.clean);
    // One of another size is not this picture's.
    const Picture other = picture(b.game, 32, 18, 3);
    ++info.frame_id;
    CHECK(b.producer.publish(b.game.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(), info,
                             other.color.tex.Get()) == Publish::Done);
    finish(b.game);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), third, kWait) && !third.clean);
}

TEST(bridge_a_new_capture_of_the_same_game_takes_over) {
    Pair b(L"test_takeover");
    const Picture p = picture(b.game, 64, 36, 1);
    BridgeFrame f;
    CHECK(b.send(p, 1) == Publish::Done);
    finish(b.game);
    CHECK(b.consumer.acquire(b.engine.ctx.Get(), f, kWait));
    Gpu next_device = new_gpu();
    const Picture q = picture(next_device, 64, 36, 2);
    {
        BridgeProducer next;
        CHECK(next.open(next_device.device.Get(), L"test_takeover", b.err));
        const auto from_next = [&](uint64_t id) {
            Publish r = Publish::Busy;
            for (int i = 0; i < 100 && r != Publish::Done; ++i, Sleep(5))
                r = next.publish(next_device.ctx.Get(), q.color.tex.Get(), q.depth.srv.Get(),
                                 {id, int64_t(id) * 10, (id & 1) != 0});
            finish(next_device);
            return r == Publish::Done && b.consumer.acquire(b.engine.ctx.Get(), f, kWait) &&
                   f.info.frame_id == id && same(b.engine, f, q);
        };
        CHECK(from_next(50));
        CHECK(b.send(p, 2) == Publish::Idle);       // the old one has been replaced
        CHECK(from_next(51));                       // and disturbed nothing
        b.producer.close();                         // nor does it when it leaves
        CHECK(b.consumer.producer_alive());
        LUID card;
        CHECK(BridgeConsumer::find_game(L"test_takeover", card) == BridgeConsumer::Game::There);
        CHECK(from_next(52));
    }
    CHECK(!b.consumer.producer_alive());
}

TEST(bridge_another_version_is_named) {
    // An older capture, with a smaller memory of its own.
    const HANDLE mapping = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096,
        bridge_mapping_name(L"test_version").c_str());
    auto* old = static_cast<uint32_t*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    old[0] = kBridgeMagic;
    old[1] = kBridgeVersion - 1;
    old[2] = GetCurrentProcessId();
    const std::vector<uint32_t> before(old, old + 1024);
    LUID card;
    CHECK(BridgeConsumer::find_game(L"test_version", card) ==
          BridgeConsumer::Game::OtherVersion);
    BridgeConsumer consumer;
    Gpu engine = new_gpu();
    std::string err;
    CHECK(!consumer.connect(engine.device.Get(), L"test_version", err));
    CHECK_MSG(err.find("version") != std::string::npos, "%s", err.c_str());
    CHECK(std::vector<uint32_t>(old, old + 1024) == before);    // nothing was touched
    UnmapViewOfFile(old);
    CloseHandle(mapping);
}

TEST(bridge_tells_the_game_and_what_it_costs) {
    Pair b(L"test_stats");
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    CHECK(b.consumer.game_name() == std::filesystem::path(self).filename().string());
    CaptureStats s;
    s.sent = 3;
    s.mean_ms = 0.25f;
    s.worst_us = 900;
    s.worst_copy_us = 200;
    b.producer.tell(s);
    s.sent = 4;
    s.worst_us = 100;               // a better picture does not hide the worst one
    s.worst_copy_us = 50;
    b.producer.tell(s);
    CaptureStats got = b.consumer.take_stats();
    CHECK(got.sent == 4 && got.mean_ms == 0.25f);
    CHECK(got.worst_us == 900 && got.worst_copy_us == 200);
    b.producer.tell(s);             // once read, it starts again
    got = b.consumer.take_stats();
    CHECK(got.worst_us == 100 && got.worst_copy_us == 50);
}
