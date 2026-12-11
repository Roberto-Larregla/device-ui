#ifdef INPUTDRIVER_ENCODER_TYPE

#include "input/EncoderInputDriver.h"
#include "Arduino.h"
#include "input/TrackballSteps.h"
#include "util/ILog.h"

#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif

volatile EncoderInputDriver::EncoderActionType EncoderInputDriver::action = TB_ACTION_NONE;
volatile uint32_t EncoderInputDriver::pulsesUp = 0, EncoderInputDriver::pulsesDown = 0, EncoderInputDriver::pulsesLeft = 0,
                  EncoderInputDriver::pulsesRight = 0;

EncoderInputDriver::EncoderInputDriver(void) {}

void EncoderInputDriver::init(void)
{
    // trackball or joystick type encoder with four directions
    if (INPUTDRIVER_ENCODER_TYPE == 3) {
#ifdef INPUTDRIVER_ENCODER_LEFT
        pinMode(INPUTDRIVER_ENCODER_LEFT, INPUT_PULLUP);
        attachInterrupt(INPUTDRIVER_ENCODER_LEFT, intLeftHandler, RISING);
#endif
#ifdef INPUTDRIVER_ENCODER_RIGHT
        pinMode(INPUTDRIVER_ENCODER_RIGHT, INPUT_PULLUP);
        attachInterrupt(INPUTDRIVER_ENCODER_RIGHT, intRightHandler, RISING);
#endif
#ifdef INPUTDRIVER_ENCODER_UP
        pinMode(INPUTDRIVER_ENCODER_UP, INPUT_PULLUP);
        attachInterrupt(INPUTDRIVER_ENCODER_UP, intUpHandler, RISING);
#endif
#ifdef INPUTDRIVER_ENCODER_DOWN
        pinMode(INPUTDRIVER_ENCODER_DOWN, INPUT_PULLUP);
        attachInterrupt(INPUTDRIVER_ENCODER_DOWN, intDownHandler, RISING);
#endif
#ifdef INPUTDRIVER_ENCODER_BTN
        pinMode(INPUTDRIVER_ENCODER_BTN, INPUT);
#endif
    }

    encoder = lv_indev_create();
    lv_indev_set_type(encoder, LV_INDEV_TYPE_ENCODER);
    lv_indev_set_read_cb(encoder, encoder_read);

    if (!inputGroup) {
        inputGroup = lv_group_create();
        lv_group_set_default(inputGroup);
    }
    lv_indev_set_group(encoder, inputGroup);
}

void EncoderInputDriver::encoder_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    // encoder w/o interrupts but read GPIOs directly
    if (INPUTDRIVER_ENCODER_TYPE == 1) {
#ifdef INPUTDRIVER_ENCODER_LEFT
        if (digitalRead(INPUTDRIVER_ENCODER_LEFT))
            data->enc_diff = -1;
#endif
#ifdef INPUTDRIVER_ENCODER_RIGHT
        if (digitalRead(INPUTDRIVER_ENCODER_RIGHT))
            data->enc_diff = 1;
#endif
#ifdef INPUTDRIVER_ENCODER_BTN
        // FIXME: need same logix as below to trigger LONG_PRESSED events
        if (!digitalRead(INPUTDRIVER_ENCODER_BTN)) {
            data->key = LV_KEY_ENTER;
            data->state = LV_INDEV_STATE_PRESSED;
        }
#endif
    }
    // trackball/joystick with additional up/down inputs to control sliders. The pulses are
    // counted (none is lost) and turned into steps right away: no fixed wait between steps,
    // a sideways brush does not change a value, pressing does not move (TrackballSteps).
    else if (INPUTDRIVER_ENCODER_TYPE == 3) {
        static TrackballSteps steps;
        static uint32_t prevkey = 0;

        data->key = 0;
        data->enc_diff = 0;
        data->state = LV_INDEV_STATE_RELEASED;

        bool pressed = action == TB_ACTION_PRESSED;
#ifdef INPUTDRIVER_ENCODER_BTN
        pressed = pressed || !digitalRead(INPUTDRIVER_ENCODER_BTN);
#endif
        action = TB_ACTION_NONE;
        // pulses since the last read; the counters only grow (and wrap), so no lock is needed
        static uint32_t seenUp = 0, seenDown = 0, seenLeft = 0, seenRight = 0;
        uint32_t u = pulsesUp, d = pulsesDown, l = pulsesLeft, r = pulsesRight;
        auto delta = [](uint32_t now, uint32_t &seen) {
            uint32_t n = now - seen;
            seen = now;
            return (uint16_t)(n > 1000 ? 1000 : n);
        };
        uint16_t up = delta(u, seenUp), down = delta(d, seenDown), left = delta(l, seenLeft), right = delta(r, seenRight);
        TrackballSteps::Out out = steps.feed(up, down, left, right, millis(), pressed);

        if (pressed) {
            data->key = LV_KEY_ENTER;
            data->state = LV_INDEV_STATE_PRESSED;
            prevkey = data->key;
        } else if (out.dy) {
            data->enc_diff = out.dy;
        } else if (out.dx) {
            data->key = out.dx < 0 ? LV_KEY_DOWN : LV_KEY_UP; // slider widget reacts on UP/DOWN
            data->state = LV_INDEV_STATE_PRESSED;
            prevkey = data->key;
        } else if (prevkey != 0) {
            // this logic is required for LONG_PRESSED event, see lv_indev.c
            data->state = LV_INDEV_STATE_RELEASED;
            data->key = prevkey;
            prevkey = 0;
        }
    }
}

void IRAM_ATTR EncoderInputDriver::intPressHandler()
{
    action = TB_ACTION_PRESSED;
}

void IRAM_ATTR EncoderInputDriver::intDownHandler()
{
    pulsesDown = pulsesDown + 1; // only this interrupt writes it
}

void IRAM_ATTR EncoderInputDriver::intUpHandler()
{
    pulsesUp = pulsesUp + 1; // only this interrupt writes it
}

void IRAM_ATTR EncoderInputDriver::intLeftHandler()
{
    pulsesLeft = pulsesLeft + 1; // only this interrupt writes it
}

void IRAM_ATTR EncoderInputDriver::intRightHandler()
{
    pulsesRight = pulsesRight + 1; // only this interrupt writes it
}

#endif