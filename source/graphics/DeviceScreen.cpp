#include "graphics/DeviceScreen.h"
#include "util/BlackBox.h"
#include "Arduino.h"
#include "graphics/common/ViewFactory.h"
#include "graphics/driver/DisplayDriver.h"
#include "util/ILog.h"

#if defined(ARDUINO_ARCH_ESP32)
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// The light-sleep handshake. The interface task holds xSemaphore while it works and lets go only
// between two loops (sleep()), so prepareSleep() - the firmware's loop, just before a light sleep -
// gets it only there: the chip never sleeps with the interface halfway through an I2C read (keyboard,
// touch), a display transfer or an SD write. Before, the interface only took and gave it back at that
// point, so the firmware got it at once and could sleep in the middle of a keyboard read: on waking
// the I2C controller could be stuck raising its NACK interrupt over and over, and the interrupt
// watchdog restarted the T-Deck.
static SemaphoreHandle_t xSemaphore = nullptr;
static bool uiHolds = false;             // only the interface task reads or writes it
static volatile bool sleepHolds = false; // prepareSleep() got it: wakeUp() gives it back (a mutex is
                                         // given back by the task that took it)
#endif

DeviceScreen &DeviceScreen::create(void)
{
    return *new DeviceScreen(nullptr);
}

DeviceScreen &DeviceScreen::create(ISpiLock &spiLock)
{
    // Installed before anything is constructed, so even panel init is guarded.
    ISpiLock::install(&spiLock);
    return *new DeviceScreen(nullptr);
}

DeviceScreen &DeviceScreen::create(const DisplayDriverConfig *cfg, ISpiLock *spiLock)
{
    ILOG_DEBUG("creating DeviceScreen %dx%d ...", cfg ? cfg->width() : 0, cfg ? cfg->height() : 0);
    ISpiLock::install(spiLock);
    return *new DeviceScreen(cfg);
}

DeviceScreen &DeviceScreen::create(DisplayDriverConfig &&cfg, ISpiLock *spiLock)
{
    ISpiLock::install(spiLock);
    return *new DeviceScreen(std::move(cfg));
}

DeviceScreen::DeviceScreen(const DisplayDriverConfig *cfg)
{
    if (cfg) {
        gui = ViewFactory::create(*cfg);
    } else {
        gui = ViewFactory::create();
    }
#if defined(ARDUINO_ARCH_ESP32)
    xSemaphore = xSemaphoreCreateMutex();
    if (!xSemaphore)
        ILOG_ERROR("DeviceScreen: xSemaphoreCreateMutex() failed");
#endif
}

DeviceScreen::DeviceScreen(DisplayDriverConfig &&cfg)
{
    gui = ViewFactory::create(cfg);
}

void DeviceScreen::init(IClientBase *client)
{
    ILOG_DEBUG("DeviceScreen::init()...");
    gui->init(client);

    // #ifdef TFT_BL
    //     digitalWrite(TFT_BL, HIGH);
    //     pinMode(TFT_BL, OUTPUT);
    // #endif

#ifdef VTFT_CTRL
    digitalWrite(VTFT_CTRL, LOW);
    pinMode(VTFT_CTRL, OUTPUT);
#endif
    ILOG_DEBUG("DeviceScreen::init() done.");
}

void DeviceScreen::task_handler(void)
{
#if defined(ARDUINO_ARCH_ESP32)
    if (xSemaphore && !uiHolds && xSemaphoreTake(xSemaphore, portMAX_DELAY) == pdTRUE)
        uiHolds = true; // the first loop (later ones come back from sleep() holding it)
#endif
    BlackBox::ui(BlackBox::UI_LOOP);
    gui->task_handler();
    BlackBox::ui(BlackBox::UI_LOOP);
}

void DeviceScreen::toggleDisplay(void)
{
    gui->toggleDisplay();
}

void DeviceScreen::forceWakeup(void)
{
    gui->getDisplayDriver()->forceWakeup();
}

bool DeviceScreen::prepareShutdown(uint32_t timeoutMs)
{
    return gui->prepareShutdown(timeoutMs);
}

#if defined(ARDUINO_ARCH_ESP32)
int DeviceScreen::prepareSleep(void *)
{
    BlackBox::sleep(BlackBox::SLEEP_PREPARE);
    if (xSemaphore) {
        // waits for the interface to finish the loop it is in (a few ms when the screen is off)
        auto res = xSemaphoreTake(xSemaphore, pdMS_TO_TICKS(1000));
        if (res == pdTRUE) {
            sleepHolds = true;
            BlackBox::sleep(BlackBox::SLEEP_PARKED);
            gui->prepareSleep();
            BlackBox::sleep(BlackBox::SLEEP_ASLEEP);
            return 0;
        }
        // the firmware sleeps anyway (it does not wait for the observers): say so in the black box
        BlackBox::sleep(BlackBox::SLEEP_MISSED);
    }
    return 1;
}

int DeviceScreen::wakeUp(esp_sleep_wakeup_cause_t cause)
{
    BlackBox::sleep(BlackBox::SLEEP_WAKE);
    bool held = sleepHolds;
    if (held)
        gui->wakeUp();
    BlackBox::sleep(BlackBox::SLEEP_AWAKE);
    if (xSemaphore && held) {
        sleepHolds = false;
        return xSemaphoreGive(xSemaphore) == pdTRUE ? 0 : 1;
    }
    return 1;
}
#endif

/**
 * @brief synchronisation point: here we sleep after prepareSleep() was called
 */
void DeviceScreen::sleep(uint32_t sleepTime)
{
#if defined(ARCH_ESP32)
    BlackBox::ui(BlackBox::UI_SYNC);
#if defined(ARDUINO_ARCH_ESP32)
    if (xSemaphore && uiHolds) {
        uiHolds = false;
        xSemaphoreGive(xSemaphore); // nothing half done: the firmware may sleep now
    }
#endif
    vTaskDelay((TickType_t)sleepTime); // yield, do not remove
#if defined(ARDUINO_ARCH_ESP32)
    if (xSemaphore && xSemaphoreTake(xSemaphore, portMAX_DELAY) == pdTRUE) // waits out a light sleep
        uiHolds = true;
#endif
    BlackBox::ui(BlackBox::UI_LOOP);
#endif
}
