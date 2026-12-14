#include <random>

#include "addon/plane_state.h"
#include "addon/depth_order.h"
#include "check.h"

using namespace sj3d;

namespace {
constexpr uint32_t W = 0x10, R = 0xE0, S = 0x80;     // written, read, read by pixels

bool is(const PlaneState& p, uint32_t wanted) {
    uint32_t usage = 0;
    return p.certain(usage) && usage == wanted;
}
bool unsure(const PlaneState& p) {
    uint32_t usage = 0;
    return !p.certain(usage);
}
}  // namespace

TEST(depth_order_two_queues_require_a_current_scene_and_matching_output) {
    QueuePairOrder p;
    constexpr QueuePairOrder::Submission output{22,225,77};
    CHECK(p.refused(output,22,77));
    p.start({11,38,77});
    CHECK(p.refused(output,22,77));
    p.touch({11,191,77},true);
    p.touch({11,214,77},false);
    CHECK(!p.refused(output,22,77));
    CHECK(!p.refused(output,22,88)); // worker switched queues after submitting
    CHECK(p.refused({22,225,88},22,88));
    CHECK(p.refused({},22,77));
    CHECK(p.refused({33,225,77},22,77));
    CHECK(p.refused({22,190,77},22,77));
    p.touch({33,215,77},false);
    p.touch({11,216,77},true);
    CHECK(p.refused(output,22,77));
    p.start({11,217,77});
    CHECK(p.refused(output,22,77));
    p.touch({11,218,77},true);
    CHECK(!p.refused(output,22,77));
}

TEST(depth_order_two_queues_worker_stamp_only_covers_the_last_saved_draw) {
    QueuePairOrder order;
    constexpr QueuePairOrder::Submission back{22,219,8}, writer{11,60,7};
    order.start({11,35,7});
    order.touch({11,37,7},true);
    order.snapshot({11,37,7});
    order.touch({11,40,7},true);
    order.snapshot({11,40,7});
    order.touch(writer,true);
    CHECK(order.refused(back,22,8,true));
    order.snapshot(writer);
    order.reuse(203,false);
    order.touch({11,208,7},false);
    CHECK(order.needs_stamp(back,8));
    CHECK(order.refused(back,22,8));
    CHECK(!order.refused(back,22,8,true));
    CHECK(order.refused({22,201,8},22,8,true));
    order.invalidate("partial clear");
    CHECK(order.refused(back,22,8,true));
}

TEST(depth_order_two_queues_alias_requires_the_final_writer_copy) {
    QueuePairOrder order;
    constexpr QueuePairOrder::Submission back{22,234,7}, writer{11,200,7};
    const auto refused=[&] { return order.refused(back,22,7); };
    order.start({11,38,7});
    order.touch({11,41,7},true);
    order.snapshot({11,41,7});
    order.touch(writer,true);
    order.reuse(201,false);
    order.touch({11,202,7},false);
    order.touch({11,223,7},false);
    CHECK(refused()); // the early copy predates two late draws
    order.start({11,38,7});
    order.reuse(159,false);
    order.touch(writer,true);
    order.snapshot(writer);
    order.reuse(214,false);
    order.touch({11,223,7},false);
    CHECK(!refused() && order.copy==200);
    order.touch({11,224,7},true);
    CHECK(refused());
    order.snapshot({11,224,7});
    CHECK(!refused());
    order.reuse(225,true);
    CHECK(refused());
    order.start({11,226,7});
    order.touch({11,227,7},true);
    order.snapshot({11,227,7});
    order.invalidate("partial clear");
    order.touch({11,228,7},true);
    order.snapshot({11,228,7});
    CHECK(refused());
}

TEST(depth_order_follows_submissions_and_keeps_a_completed_copy) {
    DepthOrder p;
    p.transition(11,1,true);
    p.clear(11,2);
    p.draw(11,4);
    p.snapshot(11,4);
    CHECK(p.saved(11).origin==2 && p.saved(11).writer==4);
    p.draw(11,7);
    CHECK(!p.saved(11));
    p.snapshot(11,7);
    p.transition(11,8,false);
    CHECK(p.saved(11).origin==2 && p.saved(11).writer==7);
    CHECK(!p.saved(12));
    p.clear(11,9);
    CHECK(!p.saved(11));
}

TEST(depth_order_rejects_stale_unordered_and_foreign_work) {
    DepthOrder p;
    p.draw(11,1);
    p.snapshot(11,1);
    CHECK(!p.saved(11)); // recording the clear first would not help
    p.clear(11,2);
    p.snapshot(11,3);
    CHECK(!p.saved(11));
    p.clear(11,4);
    p.draw(22,5);
    p.snapshot(22,5);
    CHECK(!p.saved(22));
    p.transition(22,6,true);
    p.draw(22,7);
    p.snapshot(22,7);
    CHECK(p.saved(22));
    p.transition(11,8,true);
    CHECK(!p.saved(22));
    p.transition(11,9,false);
    p.draw(11,10);
    p.snapshot(11,10);
    CHECK(!p.saved(11));
    p.clear(11,11);
    p.draw(11,11);
    p.snapshot(11,11);
    CHECK(!p.saved(11)); // same-list proofs use the local path
}

TEST(plane_state_moved_as_a_whole) {
    PlaneState p;
    CHECK(unsure(p));
    p.start(R);
    for (int i = 0; i < 5; ++i) {
        p.barrier(R, W);
        p.is_now(W);
        CHECK(is(p, W));
        p.barrier(W, R);
        CHECK(is(p, R) && !p.split());
    }
}

TEST(plane_state_found_on_the_way) {
    PlaneState p;                       // made before we were there
    p.barrier(W, R);
    CHECK(is(p, R));
    PlaneState q;
    q.is_now(W);
    CHECK(is(q, W) && !q.split());
}

TEST(plane_state_stencil_moved_alone) {
    // The depth stays written while the stencil is read, then goes to be read in turn.
    PlaneState p;
    p.start(W);
    for (int frame = 0; frame < 4; ++frame) {
        p.barrier(W, S);                // the stencil
        p.is_now(W);                    // ... the game goes on drawing
        CHECK(is(p, W) && p.split());
        p.barrier(W, R);                // the depth: only it can be there
        CHECK(is(p, R));
        p.barrier(R, W);
        p.barrier(S, W);
        p.is_now(W);
        CHECK(is(p, W));
    }
}

TEST(plane_state_says_when_it_cannot_tell) {
    PlaneState p;
    p.start(W);
    p.barrier(W, S);
    p.is_now(W);                        // two planes, then
    p.barrier(S, W);
    p.barrier(W, R);                    // either of them, or both
    CHECK(unsure(p));
    p.is_now(W);
    CHECK(is(p, W));
}

TEST(plane_state_never_lies) {
    // Whatever a correct game does with its two planes, once it has shown that it moves
    // them separately: the answer is the truth, or none.
    std::mt19937 dice(11);
    const uint32_t states[3] = {W, R, S};
    int told = 0, lies = 0, asked = 0;
    for (int game = 0; game < 2000; ++game) {
        uint32_t depth = W, stencil = W;
        PlaneState p;
        p.start(W);
        for (int step = 0; step < 60; ++step) {
            const uint32_t to = states[dice() % 3];
            switch (dice() % 4) {
                case 0:
                    if (depth != stencil || depth == to) break;
                    p.barrier(depth, to);
                    depth = stencil = to;
                    break;
                case 1:
                    if (depth != to) p.barrier(depth, to);
                    depth = to;
                    break;
                case 2:
                    if (stencil != to) p.barrier(stencil, to);
                    stencil = to;
                    break;
                default:                    // cleared, or drawn with
                    if (depth == W && dice() % 2) p.is_now(W);
                    else if (depth != S) p.drawn();
            }
            if (!p.split()) continue;
            ++asked;
            uint32_t usage;
            if (p.certain(usage)) {
                ++told;
                lies += usage != depth;
            }
        }
    }
    std::printf("    told %d times of %d, wrong %d\n", told, asked, lies);
    CHECK(told > asked / 3);
    CHECK_MSG(lies * 100 < told, "%d", lies);
}

TEST(plane_state_of_cyberpunk) {
    // Its scene's depth through one picture, 12 December 2026. Twice it draws with a
    // pipeline that writes depth while the depth is only open to reading: allowed, and
    // nothing is written. It was taken for a proof that the planes move separately, and
    // the whole game was shown flat.
    PlaneState p;
    p.start(0x40);
    for (int picture = 0; picture < 3; ++picture) {
        p.barrier(0x40, W);
        p.is_now(W);                            // cleared
        p.drawn();
        for (int pass = 0; pass < 4; ++pass) {
            p.barrier(W, R);
            p.drawn();
            p.barrier(R, W);
            p.drawn();
        }
        p.barrier(W, 0x40);
        p.barrier(0x40, R);
        p.barrier(R, 0x8E0);
        p.barrier(0x8E0, W);
        p.barrier(W, R);
        p.drawn();
        p.barrier(R, 0x40);
        CHECK(is(p, 0x40) && !p.split());
    }
}

TEST(plane_state_a_draw_where_none_can_be) {
    // Only shaders read it, yet the game draws with it: the stencil had moved alone, and
    // the depth is where both were before.
    for (const uint32_t before : {W, R}) {
        PlaneState p;
        p.start(before);
        p.barrier(before, S);
        p.drawn();
        CHECK(is(p, before) && p.split());
    }
    PlaneState p;                       // through two such states: either of them
    p.start(W);
    p.barrier(W, R);
    p.barrier(R, S);
    p.drawn();
    CHECK(unsure(p) && p.split());
    p.is_now(W);
    CHECK(is(p, W));
}
