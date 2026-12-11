#pragma once

#include "input/InputDriver.h"

class EncoderInputDriver : public InputDriver
{
  public:
    EncoderInputDriver(void);

    virtual void init(void) override;
    virtual ~EncoderInputDriver(void) {}

    static void intPressHandler(void);
    static void intDownHandler(void);
    static void intUpHandler(void);
    static void intLeftHandler(void);
    static void intRightHandler(void);

  protected:
    enum EncoderActionType { TB_ACTION_NONE, TB_ACTION_PRESSED, TB_ACTION_UP, TB_ACTION_DOWN, TB_ACTION_LEFT, TB_ACTION_RIGHT };

    static volatile EncoderActionType action;
    // trackball (type 3): pulses counted by the interrupts, turned into steps when read. Each
    // counter is written only by its interrupt and only read elsewhere (the reader keeps the last
    // value it saw): no lock is shared with an interrupt.
    static volatile uint32_t pulsesUp, pulsesDown, pulsesLeft, pulsesRight;

    static void encoder_read(lv_indev_t *indev, lv_indev_data_t *data);
};