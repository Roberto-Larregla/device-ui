#include "input/TrackballSteps.h"
#include <doctest/doctest.h>

namespace
{
// pulses of one direction spread over time: returns the total steps
struct Roll {
    TrackballSteps tb;
    uint32_t t = 1000;
    int dy = 0, dx = 0;
    void read(uint16_t up, uint16_t down, uint16_t left, uint16_t right, bool pressed = false)
    {
        auto o = tb.feed(up, down, left, right, t, pressed);
        dy += o.dy;
        dx += o.dx;
        t += 30; // the interface reads the trackball every ~30 ms
    }
    void idle(uint32_t ms)
    {
        for (uint32_t i = 0; i < ms; i += 30)
            read(0, 0, 0, 0);
    }
};
} // namespace

TEST_CASE("trackball: the first pulse of a turn moves at once")
{
    Roll r;
    r.read(0, 1, 0, 0);
    CHECK(r.dy == 1);
}

TEST_CASE("trackball: no fixed wait, a fast roll gives many steps")
{
    Roll r;
    for (int i = 0; i < 10; i++) // 10 reads of 3 pulses down: 300 ms
        r.read(0, 3, 0, 0);
    // 30 pulses: 1 at once, then one every PULSES_Y (the old driver: at most 1 per 250 ms)
    CHECK(r.dy == 1 + (30 - 1) / TrackballSteps::PULSES_Y);
}

TEST_CASE("trackball: a slow roll keeps stepping")
{
    Roll r;
    for (int i = 0; i < 6; i++) { // one pulse every 120 ms
        r.read(0, 1, 0, 0);
        r.idle(90);
    }
    CHECK(r.dy == 1 + 5 / TrackballSteps::PULSES_Y);
}

TEST_CASE("trackball: up and down, and a new turn starts fresh")
{
    Roll r;
    r.read(2, 0, 0, 0);
    CHECK(r.dy < 0);
    r.idle(TrackballSteps::IDLE_MS + 60);
    int before = r.dy;
    r.read(0, 1, 0, 0);
    CHECK(r.dy == before + 1);
}

TEST_CASE("trackball: a sideways brush while rolling down does not change a value")
{
    Roll r;
    for (int i = 0; i < 6; i++)
        r.read(0, 2, i % 2 ? 2 : 1, 0);
    CHECK(r.dx == 0);
    CHECK(r.dy > 0);
}

TEST_CASE("trackball: left and right need a few pulses")
{
    Roll r;
    r.read(0, 0, 0, 1);
    CHECK(r.dx == 0); // one brush: nothing
    r.read(0, 0, 0, 2);
    CHECK(r.dx == 1);
    r.idle(TrackballSteps::IDLE_MS + 60);
    r.read(0, 0, TrackballSteps::PULSES_X, 0);
    CHECK(r.dx == 0); // right once, left once
    CHECK(r.dy == 0);
}

TEST_CASE("trackball: pressing the ball does not move it")
{
    Roll r;
    r.read(0, 1, 1, 0, true);
    r.read(1, 0, 0, 1, true);
    CHECK(r.dy == 0);
    CHECK(r.dx == 0);
    // released and rolled again within the same touch: no jump from what was pressed
    r.read(0, 1, 0, 0);
    CHECK(r.dy == 0);
    r.read(0, 1, 0, 0);
    CHECK(r.dy == 1);
}

TEST_CASE("trackball: at most a few steps per read")
{
    Roll r;
    r.read(0, 40, 0, 0);
    CHECK(r.dy == TrackballSteps::MAX_Y);
}
