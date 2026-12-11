#pragma once

#include <cstdint>
#include <cstdlib>

/**
 * Turns the pulses of a four-pin trackball (the T-Deck's: one pulse per bit of turn, on the pin
 * of that direction) into steps, without the fixed wait between steps that made it feel slow:
 *  - up/down: the first pulse of a turn moves at once, then one step every PULSES_Y pulses;
 *  - left/right change a value, so they take PULSES_X pulses per step;
 *  - while the ball rolls one way, a brush to the side does not count (and the other way round);
 *  - pulses while the ball is pressed are the finger pushing it: they do not move;
 *  - a partial count is forgotten after IDLE_MS without pulses (a new turn starts fresh).
 * No hardware here: the driver counts pulses in its interrupts and feeds them in.
 */
class TrackballSteps
{
  public:
    struct Out {
        int8_t dy = 0; // > 0 down
        int8_t dx = 0; // > 0 right; at most one step per read
    };

    static constexpr int PULSES_Y = 2;
    static constexpr int PULSES_X = 3;
    static constexpr uint32_t IDLE_MS = 350;
    static constexpr uint32_t LOCK_MS = 300; // the other axis ignored this long after a step
    static constexpr int MAX_Y = 4;          // steps per read

    Out feed(uint16_t up, uint16_t down, uint16_t left, uint16_t right, uint32_t now, bool pressed)
    {
        Out out;
        bool any = up || down || left || right;
        if (pressed) {
            accY = accX = 0;
            fresh = false; // still the same touch
            if (any)
                lastPulse = now;
            return out;
        }
        if (!any) {
            if (!fresh && now - lastPulse > IDLE_MS)
                accY = accX = 0, fresh = true;
            return out;
        }
        if (!fresh && now - lastPulse > IDLE_MS)
            accY = accX = 0, fresh = true;
        lastPulse = now;

        int dy = (int)down - (int)up, dx = (int)right - (int)left;
        bool yRecent = stepY && now - stepY < LOCK_MS, xRecent = stepX && now - stepX < LOCK_MS;
        if (yRecent && !xRecent)
            dx = 0; // rolling up/down: a sideways brush is noise
        else if (xRecent && !yRecent)
            dy = 0;
        accY += dy;
        accX += dx;

        int sy = 0, sx = 0;
        if (accY && fresh && !xRecent && std::abs(accY) >= std::abs(accX)) {
            sy = accY > 0 ? 1 : -1; // the first pulse of a turn moves at once
            accY -= sy;
        }
        int more = accY / PULSES_Y;
        sy += more;
        accY -= more * PULSES_Y;
        if (std::abs(accX) >= PULSES_X)
            sx = accX > 0 ? 1 : -1;

        if (sy && sx) { // both at once: the one that moved more
            if (std::abs(dy) * PULSES_X >= std::abs(dx) * PULSES_Y)
                sx = 0;
            else
                sy = 0;
        }
        if (sy) {
            if (sy > MAX_Y)
                sy = MAX_Y;
            if (sy < -MAX_Y)
                sy = -MAX_Y;
            out.dy = (int8_t)sy;
            stepY = now | 1;
            accX = 0;
            fresh = false;
        } else if (sx) {
            out.dx = (int8_t)sx;
            accX -= sx * PULSES_X;
            stepX = now | 1;
            accY = 0;
            fresh = false;
        }
        return out;
    }

  private:
    int accY = 0, accX = 0;
    uint32_t lastPulse = 0, stepY = 0, stepX = 0;
    bool fresh = true; // no step yet in this turn
};
