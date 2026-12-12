#include "util/BlackBox.h"

#if defined(ARDUINO_ARCH_ESP32)
#include "Arduino.h"
#include "esp_attr.h"
#include "sdkconfig.h"
#if defined(__XTENSA__) && defined(CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH) && defined(CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF) && \
    __has_include("esp_core_dump.h")
#include "esp_core_dump.h"
#define BB_CORE_DUMP 1
#endif
#define BB_KEEP RTC_NOINIT_ATTR
#else
#include <chrono>
#define BB_KEEP
static uint32_t millis(void)
{
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
#endif

namespace
{
constexpr uint32_t MAGIC = 0x7F1E1D00;
BB_KEEP volatile uint32_t keptMagic;
BB_KEEP volatile uint32_t keptUi;     // step
BB_KEEP volatile uint32_t keptSleep;  // step
BB_KEEP volatile uint32_t keptSleeps; // light sleeps since power-on
BB_KEEP volatile uint32_t keptWoke;   // seconds of uptime at the last wake-up
BB_KEEP volatile uint32_t keptAt;     // seconds of uptime at the last step
BB_KEEP volatile uint32_t keptLog;    // message log worker step
BB_KEEP volatile uint32_t keptMsgAt;  // seconds of uptime when the last text message arrived

std::string previous;
bool started = false;

const char *uiWords(uint32_t s)
{
    switch (s) {
    case BlackBox::UI_LOOP:
        return "entre vueltas";
    case BlackBox::UI_LVGL:
        return "pantallas (LVGL)";
    case BlackBox::UI_FLUSH:
        return "dibujando";
    case BlackBox::UI_SYNC:
        return "esperando el sue\xC3\xB1o";
    case BlackBox::UI_TFIELD:
        return "T-Field";
    case BlackBox::UI_INPUT:
        return "leyendo la bola";
    case BlackBox::UI_KEYS:
        return "leyendo el teclado (I2C)";
    case BlackBox::UI_KEY_DONE:
        return "atendiendo una tecla";
    case BlackBox::UI_MSG:
        return "recibiendo un mensaje";
    case BlackBox::UI_MSG_DONE:
        return "mensaje recibido";
    case BlackBox::UI_HOLD:
        return "bola mantenida";
    case BlackBox::UI_UNLOCK:
        return "desbloqueando";
    case BlackBox::UI_UNLOCK_DEL:
        return "desbloqueando (pantalla)";
    case BlackBox::UI_UNLOCK_GROUP:
        return "desbloqueando (teclas)";
    case BlackBox::UI_UNLOCK_END:
        return "recién desbloqueada";
    case BlackBox::UI_LOCK:
        return "bloqueando";
    default:
        return "?";
    }
}

const char *sleepWords(uint32_t s)
{
    switch (s) {
    case BlackBox::SLEEP_PREPARE:
        return "por dormir";
    case BlackBox::SLEEP_PARKED:
        return "durmiendo (preparando)";
    case BlackBox::SLEEP_ASLEEP:
        return "dormida";
    case BlackBox::SLEEP_WAKE:
        return "despertando";
    case BlackBox::SLEEP_AWAKE:
        return "despierta";
    case BlackBox::SLEEP_MISSED:
        return "durmi\xC3\xB3 sin esperar a la interfaz";
    default:
        return "sin dormir";
    }
}

void start(void)
{
    if (started)
        return;
    started = true;
    if (keptMagic == MAGIC) {
        char buf[220];
        uint32_t ago = keptAt >= keptWoke ? keptAt - keptWoke : 0;
        char msg[40] = "";
        if (keptMsgAt && keptAt >= keptMsgAt)
            snprintf(msg, sizeof(msg), " \xC2\xB7 mensaje hace %lus", (unsigned long)(keptAt - keptMsgAt));
        snprintf(buf, sizeof(buf), "%s \xC2\xB7 %s \xC2\xB7 %lu sue\xC3\xB1os, %lus tras despertar%s%s [u%lu s%lu l%lu]",
                 uiWords(keptUi), sleepWords(keptSleep), (unsigned long)keptSleeps, (unsigned long)ago, msg,
                 keptLog == BlackBox::LOG_WRITE ? " \xC2\xB7 guardando un mensaje" : "", (unsigned long)keptUi,
                 (unsigned long)keptSleep, (unsigned long)keptLog);
        previous = buf;
    }
    keptMagic = MAGIC;
    keptUi = 0;
    keptSleep = 0;
    keptSleeps = 0;
    keptWoke = 0;
    keptAt = 0;
    keptLog = 0;
    keptMsgAt = 0;
}
} // namespace

namespace BlackBox
{
void ui(uint8_t step)
{
    if (!started)
        start();
    keptUi = step;
    keptAt = millis() / 1000;
    if (step == UI_MSG)
        keptMsgAt = keptAt;
}

void log(uint8_t step)
{
    if (!started)
        start();
    keptLog = step;
}

void sleep(uint8_t step)
{
    if (!started)
        start();
    keptSleep = step;
    if (step == SLEEP_ASLEEP)
        keptSleeps = keptSleeps + 1;
    if (step == SLEEP_AWAKE)
        keptWoke = millis() / 1000;
}

std::string lastBoot(void)
{
    start();
    return previous;
}

std::string crashDump(void)
{
#if defined(BB_CORE_DUMP)
    if (esp_core_dump_image_check() != ESP_OK)
        return "";
    std::string out;
    esp_core_dump_summary_t *sum = new esp_core_dump_summary_t;
    if (esp_core_dump_get_summary(sum) == ESP_OK) {
        char buf[200];
        int n = snprintf(buf, sizeof(buf), "tarea %.16s, pc %08lx", sum->exc_task, (unsigned long)sum->exc_pc);
        uint32_t depth = sum->exc_bt_info.depth;
        for (uint32_t i = 0; i < depth && i < 10 && n > 0 && n < (int)sizeof(buf) - 10; i++) {
            if (sum->exc_bt_info.bt[i] == sum->exc_pc && i == 0)
                continue;
            n += snprintf(buf + n, sizeof(buf) - n, " %08lx", (unsigned long)sum->exc_bt_info.bt[i]);
        }
        if (sum->exc_bt_info.corrupted && n > 0 && n < (int)sizeof(buf) - 4)
            snprintf(buf + n, sizeof(buf) - n, " ~");
        out = buf;
    }
    delete sum;
    esp_core_dump_image_erase(); // the next crash leaves its own
    return out;
#else
    return "";
#endif
}
} // namespace BlackBox
