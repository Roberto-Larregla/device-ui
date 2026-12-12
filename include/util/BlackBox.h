#pragma once

#include <cstdint>
#include <string>

/**
 * What the interface was doing, kept across a watchdog or crash restart (RTC memory survives
 * those, not a power cycle). After one, Settings › Node shows where it got stuck, which a T-Deck
 * on battery (no serial log) cannot otherwise tell.
 *
 * ui(): the interface task's step; sleep(): the light-sleep handshake, run from the firmware's
 * loop. Both only store a number: cheap enough for every loop.
 */
namespace BlackBox
{
enum Ui : uint8_t {
    UI_LOOP = 1,     // between interface loops
    UI_LVGL = 2,     // LVGL timers (screens, the hold that unlocks)
    UI_FLUSH = 3,    // sending pixels to the display
    UI_SYNC = 4,     // parked while the firmware sleeps
    UI_TFIELD = 5,   // T-Field's own work after LVGL
    UI_INPUT = 6,    // reading the trackball
    UI_HOLD = 7,     // trackball held (lock/unlock timer)
    UI_KEYS = 8,     // reading the keyboard (I2C)
    UI_KEY_DONE = 9, // handling what was read
    UI_MSG = 15,     // a text message arriving
    UI_MSG_DONE = 16,
    UI_UNLOCK = 10,  // unlocking: start
    UI_UNLOCK_DEL = 11, // the lock screen deleted
    UI_UNLOCK_GROUP = 12, // keys back to the screen
    UI_UNLOCK_END = 13,
    UI_LOCK = 14,    // locking
};
enum Sleep : uint8_t {
    SLEEP_PREPARE = 1, // the firmware asks to sleep
    SLEEP_PARKED = 2,  // the interface is parked
    SLEEP_ASLEEP = 3,  // ready: the SoC sleeps
    SLEEP_WAKE = 4,    // woke up: resuming
    SLEEP_AWAKE = 5,   // resumed
    SLEEP_MISSED = 6,  // the firmware slept without the interface parked (it stayed busy 1 s)
};

enum Log : uint8_t {
    LOG_IDLE = 1,  // message log worker waiting
    LOG_WRITE = 2, // writing a message to flash
};

void ui(uint8_t step);
void sleep(uint8_t step);
void log(uint8_t step); // the message log worker
// after a crash or watchdog restart: what it was doing, e.g. "desbloqueando · tras dormir 12 veces";
// empty when there is nothing kept
std::string lastBoot(void);
// after a crash or watchdog restart: the task that was running and where it was (program
// addresses, read against the build's .elf), from the core dump ESP-IDF saves to flash; the dump
// is erased once read. Empty when there is none.
std::string crashDump(void);
} // namespace BlackBox
