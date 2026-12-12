#if defined(TFIELD_UI) && (HAS_TFT || defined(ARCH_PORTDUINO))

#include "graphics/view/TFT/TFieldView.h"
#include "graphics/driver/DisplayDriver.h"
#include "graphics/driver/DisplayDriverFactory.h"
#include "graphics/map/MapTileSettings.h"
#include "graphics/map/PMTileService.h"
#include "input/InputDriver.h"
#include "lvgl.h"
#include "mesh-pb-constants.h"
#include "misc/cache/lv_cache.h" // lv_image_cache_drop() is not exported by lvgl.h in 9.6
#include "storage/IStorage.h"
#include "storage/MapStorage.h"
#include "util/BlackBox.h"
#include "util/ILog.h"
#include "util/PNGDecoder.h"

#include "tfield/app.h"
#include "tfield/format.h"
#include "tfield/i18n.h"
#include "tfield/settings.h"
#include "tfield/theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <list>
#include <set>

#if defined(ARCH_PORTDUINO)
#include "PortduinoFS.h"
#include <random>
#else
#include "LittleFS.h"
#include "esp_random.h"
#include "esp_system.h" // esp_reset_reason()
#endif
#if defined(T_DECK) && !defined(ARCH_PORTDUINO)
#include <Wire.h>
#endif

extern fs::FS &persistentFS; // ViewController.cpp: LittleFS in the device, a folder on Linux

// The firmware keeps its latest own GPS fix here. device-ui is linked into the firmware,
// so the track can follow the GPS every few seconds instead of waiting for a position
// broadcast. Weak: a build without the firmware (the native tests) simply has none.
extern meshtastic_Position localPosition __attribute__((weak));

// Tone preview: the firmware's external notification module plays its ringtone (in RAM) through
// the speaker; T-Field writes the tone being chosen there and asks for one notification. Only
// the module's pointer and that one method are needed, so only they are declared here.
#if defined(USE_I2S_BUZZER) && !defined(ARCH_PORTDUINO)
#include "mesh/generated/meshtastic/rtttl.pb.h"
#define TFIELD_TONE_PREVIEW 1
class ExternalNotificationModule
{
  public:
    void startNotification();
};
extern ExternalNotificationModule *externalNotificationModule __attribute__((weak));
extern meshtastic_RTTTLConfig rtttlConfig __attribute__((weak));
extern meshtastic_LocalModuleConfig moduleConfig __attribute__((weak));
#endif

using namespace tfield;

namespace
{
constexpr uint32_t BROADCAST = 0xffffffff;
constexpr const char *SETTINGS_FILE = "/tfield/ajustes.txt";
constexpr const char *OPEN_EDIT_FILE = "/tfield/ajuste_sin_guardar.txt"; // a quiet edit Meshtastic has not saved yet
constexpr const char *QUICK_FILE = "/tfield/respuestas.txt";
constexpr const char *GPS_FILE = "/tfield/gps.txt";
constexpr const char *CLEARED_FILE = "/tfield/borrados.txt";        // "<chat> <utc>" per deleted chat
constexpr const char *RESTART_FILE = "/tfield/reinicio.txt";        // "<utc> <count> <why>"
constexpr const char *EXPECT_FILE = "/tfield/reinicio_esperado.txt"; // T-Field asked for the restart
// private-channel invitation and "I joined" (T-Field UI to T-Field UI, end-to-end encrypted)
constexpr uint8_t MAGIC[3] = {'T', 'F', '1'};
constexpr uint8_t PKT_INVITE = 'I', PKT_JOINED = 'J';

struct Code {
    int value;
    const char *code;
};
const Code REGIONS[] = {
    {meshtastic_Config_LoRaConfig_RegionCode_US, "US"},         {meshtastic_Config_LoRaConfig_RegionCode_EU_433, "EU_433"},
    {meshtastic_Config_LoRaConfig_RegionCode_EU_868, "EU_868"}, {meshtastic_Config_LoRaConfig_RegionCode_CN, "CN"},
    {meshtastic_Config_LoRaConfig_RegionCode_JP, "JP"},         {meshtastic_Config_LoRaConfig_RegionCode_ANZ, "ANZ"},
    {meshtastic_Config_LoRaConfig_RegionCode_KR, "KR"},         {meshtastic_Config_LoRaConfig_RegionCode_TW, "TW"},
    {meshtastic_Config_LoRaConfig_RegionCode_RU, "RU"},         {meshtastic_Config_LoRaConfig_RegionCode_IN, "IN"},
    {meshtastic_Config_LoRaConfig_RegionCode_NZ_865, "NZ_865"}, {meshtastic_Config_LoRaConfig_RegionCode_TH, "TH"},
    {meshtastic_Config_LoRaConfig_RegionCode_UA_433, "UA_433"}, {meshtastic_Config_LoRaConfig_RegionCode_UA_868, "UA_868"},
    {meshtastic_Config_LoRaConfig_RegionCode_MY_433, "MY_433"}, {meshtastic_Config_LoRaConfig_RegionCode_MY_919, "MY_919"},
    {meshtastic_Config_LoRaConfig_RegionCode_SG_923, "SG_923"}, {meshtastic_Config_LoRaConfig_RegionCode_PH_433, "PH_433"},
    {meshtastic_Config_LoRaConfig_RegionCode_PH_868, "PH_868"}, {meshtastic_Config_LoRaConfig_RegionCode_PH_915, "PH_915"},
    {meshtastic_Config_LoRaConfig_RegionCode_ANZ_433, "ANZ_433"}, {meshtastic_Config_LoRaConfig_RegionCode_KZ_433, "KZ_433"},
    {meshtastic_Config_LoRaConfig_RegionCode_KZ_863, "KZ_863"}, {meshtastic_Config_LoRaConfig_RegionCode_NP_865, "NP_865"},
    {meshtastic_Config_LoRaConfig_RegionCode_BR_902, "BR_902"}, {meshtastic_Config_LoRaConfig_RegionCode_LORA_24, "LORA_24"},
};
const Code PRESETS[] = {
    {meshtastic_Config_LoRaConfig_ModemPreset_LONG_FAST, "LONG_FAST"},
    {meshtastic_Config_LoRaConfig_ModemPreset_LONG_SLOW, "LONG_SLOW"},
    {meshtastic_Config_LoRaConfig_ModemPreset_LONG_MODERATE, "LONG_MODERATE"},
    {meshtastic_Config_LoRaConfig_ModemPreset_MEDIUM_SLOW, "MEDIUM_SLOW"},
    {meshtastic_Config_LoRaConfig_ModemPreset_MEDIUM_FAST, "MEDIUM_FAST"},
    {meshtastic_Config_LoRaConfig_ModemPreset_SHORT_SLOW, "SHORT_SLOW"},
    {meshtastic_Config_LoRaConfig_ModemPreset_SHORT_FAST, "SHORT_FAST"},
    {meshtastic_Config_LoRaConfig_ModemPreset_SHORT_TURBO, "SHORT_TURBO"},
};

template <size_t N> const char *codeOf(const Code (&t)[N], int value)
{
    for (auto &c : t)
        if (c.value == value)
            return c.code;
    return nullptr;
}
template <size_t N> int valueOf(const Code (&t)[N], const char *code)
{
    for (auto &c : t)
        if (std::strcmp(c.code, code) == 0)
            return c.value;
    return -1;
}
int indexOf(const std::vector<Option> &opts, const char *code)
{
    for (size_t i = 0; code && i < opts.size(); i++)
        if (std::strcmp(opts[i].code, code) == 0)
            return (int)i;
    return -1;
}

// The firmware's ringtone among T-Field's tones: the same text, or else the same name (before ':')
int toneIndex(const std::string &rtttl)
{
    const auto &t = tones();
    for (size_t i = 0; i < t.size(); i++)
        if (rtttl == t[i].rtttl)
            return (int)i;
    size_t colon = rtttl.find(':');
    if (colon == std::string::npos || colon == 0)
        return -1;
    for (size_t i = 0; i < t.size(); i++)
        if (std::strncmp(t[i].rtttl, rtttl.c_str(), colon + 1) == 0)
            return (int)i;
    return -1;
}

const char *presetName(int preset)
{
    const char *code = codeOf(PRESETS, preset);
    int i = indexOf(lora_presets(), code);
    return i >= 0 ? lora_presets()[i].name : "LongFast";
}

const char *hwModelName(int hw)
{
    switch (hw) {
    case meshtastic_HardwareModel_T_DECK:
        return "T-Deck";
    case meshtastic_HardwareModel_T_DECK_PRO:
        return "T-Deck Pro";
    case meshtastic_HardwareModel_TBEAM:
        return "T-Beam";
    case meshtastic_HardwareModel_T_ECHO:
        return "T-Echo";
    case meshtastic_HardwareModel_RAK4631:
        return "RAK4631";
    case meshtastic_HardwareModel_RAK11310:
        return "RAK11310";
    case meshtastic_HardwareModel_HELTEC_V3:
        return "Heltec V3";
    case meshtastic_HardwareModel_HELTEC_V4:
        return "Heltec V4";
    case meshtastic_HardwareModel_HELTEC_WSL_V3:
        return "Heltec WSL V3";
    case meshtastic_HardwareModel_HELTEC_WIRELESS_TRACKER:
        return "Heltec Tracker";
    case meshtastic_HardwareModel_HELTEC_MESH_NODE_T114:
        return "Heltec T114";
    case meshtastic_HardwareModel_TRACKER_T1000_E:
        return "T1000-E";
    case meshtastic_HardwareModel_STATION_G2:
        return "Station G2";
    case meshtastic_HardwareModel_TLORA_T3_S3:
        return "T3-S3";
    case meshtastic_HardwareModel_NANO_G2_ULTRA:
        return "Nano G2 Ultra";
    case meshtastic_HardwareModel_SEEED_XIAO_S3:
        return "XIAO S3";
    case meshtastic_HardwareModel_SENSECAP_INDICATOR:
        return "SenseCAP Indicator";
    case meshtastic_HardwareModel_WISMESH_TAP:
        return "WisMesh Tap";
    case meshtastic_HardwareModel_T_WATCH_S3:
        return "T-Watch S3";
    case meshtastic_HardwareModel_T_LORA_PAGER:
        return "T-LoRa Pager";
    case meshtastic_HardwareModel_PORTDUINO:
        return "Linux";
    default:
        return "";
    }
}

// roles in the interface's closed vocabulary (translated when drawn)
const char *roleWord(uint8_t role)
{
    switch ((MeshtasticView::eRole)role) {
    case MeshtasticView::client_mute:
        return "cliente silencioso";
    case MeshtasticView::router:
    case MeshtasticView::router_client:
    case MeshtasticView::repeater:
    case MeshtasticView::router_late:
        return "repetidor";
    case MeshtasticView::tracker:
    case MeshtasticView::tak_tracker:
        return "rastreador";
    case MeshtasticView::sensor:
        return "sensor";
    default:
        return "cliente";
    }
}

bool isRelay(uint8_t role)
{
    auto r = (MeshtasticView::eRole)role;
    return r == MeshtasticView::router || r == MeshtasticView::router_client || r == MeshtasticView::repeater ||
           r == MeshtasticView::router_late;
}

uint32_t nowUtc(void)
{
    time_t t = time(nullptr);
    return t > 1600000000 ? (uint32_t)t : 0; // before the clock is set: unknown
}

// minutes between local time and UTC at this moment (TZ comes from the device's time zone)
int tzOffsetMin(time_t t)
{
    struct tm lt, ut;
    localtime_r(&t, &lt);
    gmtime_r(&t, &ut);
    int d = (lt.tm_hour * 60 + lt.tm_min) - (ut.tm_hour * 60 + ut.tm_min);
    if (lt.tm_yday != ut.tm_yday)
        d += (lt.tm_year > ut.tm_year || (lt.tm_year == ut.tm_year && lt.tm_yday > ut.tm_yday)) ? 1440 : -1440;
    return d;
}

void copyText(char *dst, size_t size, const std::string &s)
{
    // cut on a character boundary, never in the middle of an accented letter
    size_t n = std::min(s.size(), size - 1);
    while (n > 0 && n < s.size() && ((uint8_t)s[n] & 0xC0) == 0x80)
        n--;
    std::memcpy(dst, s.data(), n);
    dst[n] = 0;
}

void fillRandom(uint8_t *buf, size_t n)
{
#if defined(ARCH_PORTDUINO)
    std::random_device rd;
    for (size_t i = 0; i < n; i++)
        buf[i] = (uint8_t)rd();
#else
    esp_fill_random(buf, n);
#endif
}

// ------------------------------------------------------------ map tiles from the SD card
// One layer per folder in /maps: z/x/y.png files or a <folder>.pmtiles archive.
class SdTiles : public TileSource
{
  public:
    SdTiles(IStorage &storage, const std::string &style, bool pmtiles)
        : storage(storage), style(style), label(style == "/map" ? "map" : style), archive(pmtiles)
    {
        if (archive)
            pm.reset(new PMTileService(storage));
        readZoomRange();
    }
    ~SdTiles() override
    {
        for (auto &e : cache)
            release(e.second);
    }
    const char *name() const override { return label.c_str(); }
    // the zooms the map really has; T-Field magnifies or shrinks tiles a couple of levels beyond
    uint8_t min_zoom() const override { return zmin; }
    uint8_t max_zoom() const override { return zmax; }

    const lv_image_dsc_t *tile(uint8_t z, uint32_t x, uint32_t y) override
    {
        uint64_t k = key(z, x, y);
        for (auto it = cache.begin(); it != cache.end(); ++it)
            if (it->first == k) {
                cache.splice(cache.begin(), cache, it); // most recently used first
                return it->second;
            }
        if (missing.count(k) && missingGen == storage.generation())
            return nullptr;
        if (missingGen != storage.generation())
            missing.clear(), missingGen = storage.generation();
        lv_image_dsc_t *img = archive ? fromArchive(z, x, y) : fromFile(z, x, y);
        if (!img) {
            if (missing.size() > 400)
                missing.clear();
            missing.insert(k);
            return nullptr;
        }
        cache.emplace_front(k, img);
        trim();
        return img;
    }

    void retain(const std::vector<uint64_t> &keys) override
    {
        shown.assign(keys.begin(), keys.end());
        trim();
    }

  private:
    static constexpr size_t KEEP = 10; // 128 KB each, in PSRAM

    void trim(void)
    {
        while (cache.size() > KEEP) {
            auto victim = cache.end();
            for (auto it = cache.end(); it != cache.begin();) {
                --it;
                if (std::find(shown.begin(), shown.end(), it->first) == shown.end()) {
                    victim = it;
                    break;
                }
            }
            if (victim == cache.end())
                return;
            release(victim->second);
            cache.erase(victim);
        }
    }

    static void release(lv_image_dsc_t *img)
    {
        lv_image_cache_drop(img);
        if (img->data)
            lv_free((void *)img->data);
        lv_free(img);
    }

    // .pmtiles: from its header; z/x/y folders: the numbered folders inside the map's folder
    void readZoomRange(void)
    {
        int lo = 99, hi = -1;
        if (archive) {
            char dir[MapTileSettings::TILE_STYLE_SIZE];
            MapTileSettings::styleToDir(style.c_str(), dir, sizeof(dir));
            std::string file = std::string(MapTileSettings::getPrefix()) + "/" + dir + "/" + dir +
                               MapTileSettings::PMTILES_EXTENSION;
            auto f = storage.open(file.c_str(), OpenMode::Read);
            uint8_t buf[pmtiles::HEADER_BYTES];
            pmtiles::headerv3 h;
            if (f && f->readAt(0, buf, sizeof(buf)) && pmtiles::deserialize_header(buf, sizeof(buf), h))
                lo = h.min_zoom, hi = h.max_zoom;
        } else {
            std::string dir = style[0] == '/' ? style : std::string(MapTileSettings::getPrefix()) + "/" + style;
            storage.list(dir.c_str(), [&](const char *name, bool isDir) {
                char *end = nullptr;
                long z = std::strtol(name, &end, 10);
                if (isDir && name[0] && end && !*end && z >= 0 && z <= 22)
                    lo = std::min(lo, (int)z), hi = std::max(hi, (int)z);
            });
        }
        if (hi >= 0 && lo <= hi)
            zmin = (uint8_t)lo, zmax = (uint8_t)hi;
        ILOG_INFO("SD map %s: zoom %u..%u", label.c_str(), zmin, zmax);
    }

    std::string path(uint8_t z, uint32_t x, uint32_t y) const
    {
        char buf[96];
        if (style[0] == '/')
            snprintf(buf, sizeof(buf), "%s/%u/%u/%u.png", style.c_str(), z, (unsigned)x, (unsigned)y);
        else
            snprintf(buf, sizeof(buf), "%s/%s/%u/%u/%u.png", MapTileSettings::getPrefix(), style.c_str(), z, (unsigned)x,
                     (unsigned)y);
        return buf;
    }

    lv_image_dsc_t *fromFile(uint8_t z, uint32_t x, uint32_t y)
    {
        auto file = storage.open(path(z, x, y).c_str(), OpenMode::Read);
        if (!file)
            return nullptr;
        uint64_t size = file->size();
        if (size == 0 || size > 512 * 1024)
            return nullptr;
        uint8_t *png = (uint8_t *)lv_malloc((size_t)size);
        if (!png)
            return nullptr;
        bool ok = file->read(png, (uint32_t)size) == (int32_t)size;
        file.reset();
        lv_image_dsc_t *img = nullptr;
        if (!ok || !decodeImgColor(png, (size_t)size, &img))
            img = nullptr;
        lv_free(png);
        return img;
    }

    lv_image_dsc_t *fromArchive(uint8_t z, uint32_t x, uint32_t y)
    {
        // the service puts the decoded tile into an image object; take it from there
        if (!holder) {
            holder = lv_image_create(lv_layer_sys());
            lv_obj_set_hidden(holder, true);
        }
        MapTileSettings::setTileStyle(style.c_str());
        MapTileSettings::setPMTiles(true);
        if (!pm->load(path(z, x, y).c_str(), holder))
            return nullptr;
        auto *img = (lv_image_dsc_t *)lv_image_get_src(holder);
        lv_image_set_src(holder, nullptr);
        return img && lv_image_src_get_type(img) == LV_IMAGE_SRC_VARIABLE ? img : nullptr;
    }

    IStorage &storage;
    std::string style, label;
    bool archive;
    std::unique_ptr<PMTileService> pm;
    lv_obj_t *holder = nullptr;
    std::list<std::pair<uint64_t, lv_image_dsc_t *>> cache;
    std::vector<uint64_t> shown;
    std::set<uint64_t> missing;
    uint32_t missingGen = 0;
    uint8_t zmin = 1, zmax = 18; // unknown: the whole range, as before
};

TFieldView *self = nullptr;
} // namespace

// ------------------------------------------------------------------ controller
bool TFieldController::sendData(uint32_t to, uint8_t ch, uint8_t hopLimit, uint32_t id, meshtastic_PortNum port, bool usePkc,
                                const uint8_t *bytes, size_t len)
{
    unsigned char buf[meshtastic_Constants_DATA_PAYLOAD_LEN] = {0};
    if (len > sizeof(buf))
        return false;
    std::memcpy(buf, bytes, len);
    return send(to, ch, hopLimit, id, port, false, usePkc, buf, len);
}

// ------------------------------------------------------------------------ view
TFieldView *TFieldView::gui = nullptr;

TFieldView *TFieldView::instance(void)
{
    if (!gui)
        gui = new TFieldView(nullptr, DisplayDriverFactory::create(320, 240));
    return gui;
}

TFieldView *TFieldView::instance(const DisplayDriverConfig &cfg)
{
    if (!gui)
        gui = new TFieldView(&cfg, DisplayDriverFactory::create(cfg));
    return gui;
}

TFieldView::TFieldView(const DisplayDriverConfig *cfg, DisplayDriver *driver)
    : MeshtasticView(cfg, driver, new TFieldController), ctl(static_cast<TFieldController *>(controller))
{
    self = this;
}

void TFieldView::init(IClientBase *client)
{
    ILOG_INFO("T-Field UI init");
    MeshtasticView::init(client);

    // settings and quick replies saved in the device
    Settings s;
    std::string text;
    if (readFlash(SETTINGS_FILE, text))
        s = settings_from_text(text);
    g_lang = s.lang ? Lang::En : Lang::Es; // build the screens in the saved language right away

    app = new App;
    connectHooks();
    app->init();
    app->set_settings(s);
    if (readFlash(QUICK_FILE, text)) {
        QuickReplies q = app->quick();
        size_t pos = 0;
        for (size_t i = 0; i < q.text.size() && pos <= text.size(); i++) {
            size_t nl = text.find('\n', pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            if (!line.empty())
                q.text[i] = line;
            pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
        }
        app->set_quick(q);
    }
    // a track recorded with a faster GPS that did not get to restore it (power loss)
    if (readFlash(GPS_FILE, text) && std::atoi(text.c_str()) > 0)
        savedGpsInterval = (uint32_t)std::atoi(text.c_str());
    // chats deleted before: their older messages stay deleted when the log is loaded
    if (readFlash(CLEARED_FILE, text))
        cleared.load(text);
    checkRestart();

    // SD card: tracks, waypoints and map tiles
    initPNGDecoder();
    storage = createStorage().release();
    sdMounted = storage && storage->mount() == IStorage::Status::Ok;
    app->set_sd(sdMounted); // without a card the interface does not offer to save
    if (sdMounted) {
        app->load_routes();
        app->load_waypoints();
        if (app->on_read_file) {
            std::string csv;
            if (app->on_read_file(App::TRACK_BACKUP, csv))
                app->recover_track(csv);
        }
        for (auto &style : MapStorage::loadMapStyles(*storage, MapTileSettings::getPrefix()))
            layers.push_back(new SdTiles(*storage, style,
                                         style[0] != '/' && MapStorage::hasMapArchive(*storage, MapTileSettings::getPrefix(),
                                                                                       style.c_str())));
        app->set_map_layers(layers);
    }

    // keyboard and trackball: through the interface first (Backspace goes back, the trackball
    // moves between items), then into LVGL by a keypad of our own
    keypad = lv_indev_create();
    lv_indev_set_type(keypad, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(keypad, readKeys);
    if (inputdriver) {
        wrapInput(inputdriver->getKeyboard());
        wrapInput(inputdriver->getEncoder());
    }
    for (lv_indev_t *in = lv_indev_get_next(nullptr); in; in = lv_indev_get_next(in))
        if (in != keypad && (lv_indev_get_type(in) == LV_INDEV_TYPE_KEYPAD || lv_indev_get_type(in) == LV_INDEV_TYPE_ENCODER))
            wrapInput(in);
    // the touch screen: nothing while locked, so a touch does not wake it either (keys and
    // the trackball do)
    for (lv_indev_t *in = lv_indev_get_next(nullptr); in; in = lv_indev_get_next(in))
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER && lv_indev_get_read_cb(in) && !touchRead.count(in)) {
            touchRead[in] = lv_indev_get_read_cb(in);
            lv_indev_set_read_cb(in, readTouch);
        }
    app->refresh_input_group();

    applySettings(true);
    uiStarted = true;
    if (bluetoothPending) // the radio came up with Bluetooth on: it goes off (and the T-Deck restarts)
        bluetoothOff();
    else
        state = MeshtasticView::eBootScreenDone; // the controller may ask the radio for its configuration now
    publishStatus(true);
}

void TFieldView::connectHooks(void)
{
    app->random_bytes = [](uint8_t *buf, size_t n) { fillRandom(buf, n); };

    // screen lock: off after a few seconds while locked; the setting again once unlocked
    app->on_lock = [this](bool locked) {
        if (displaydriver)
            displaydriver->setScreenTimeout(locked ? LOCKED_OFF_S : app->settings().screen_off_s);
        if (!locked)
            lv_display_trigger_activity(nullptr);
    };

#ifndef CUSTOM_TOUCH_DRIVER
    if (displaydriver && displaydriver->hasTouch())
        app->on_calibrate_touch = [this] { calibrateRequested = true; };
#endif
#ifdef TFIELD_TONE_PREVIEW
    if (&rtttlConfig && &externalNotificationModule)
        app->on_play_tone = [this](const char *rtttl) {
            if (!rtttl || !*rtttl)
                return;
            applySound(false); // sound just turned on: the module has to be on to play it
            // the chosen tone is saved now (the firmware writes it only when it changes, so it
            // cannot be put in RAM just to hear it); it plays once the firmware has it
            fwRingtone = rtttl;
            hasRingtone = true;
            controller->sendConfig(rtttl, ownNode);
            previewTone = rtttl;
            previewAt = lv_tick_get();
        };
#endif

    app->on_send_text = [this](const std::string &chatId, const std::string &text) {
        sendText(chatId, text, app->last_sent_id(), 0);
    };

    app->on_sos = [this](bool active, const std::string &sosText, const std::vector<std::string> &chatIds,
                         const std::vector<uint32_t> &direct) {
        // the bell (\a): the receivers' notification module rings for it even with the sound off
        std::string text = active ? sosText + "\a" : sosText;
        for (auto &id : chatIds)
            sendText(id, text, 0, 0);
        for (uint32_t num : direct)
            sendText("node:" + std::to_string(num), text, 0, num);
    };

    app->on_share_waypoint = [this](const Waypoint &w, const Recipient &r) {
        if (r.channel) {
            int ch = channelOfChat(r.id);
            if (ch >= 0)
                shareWaypoint(BROADCAST, (uint8_t)ch, false, w.name, w.note, w.lat, w.lon);
        } else if (r.node_num) {
            auto it = nodeDb.find(r.node_num);
            bool pkc = it != nodeDb.end() && it->second.hasKey;
            shareWaypoint(r.node_num, it != nodeDb.end() ? it->second.channel : 0, pkc, w.name, w.note, w.lat, w.lon);
        }
    };

    app->on_request_position = [this](uint32_t num) {
        uint32_t id = requests.addRequest(num, ResponseHandler::PositionRequest, (void *)(uintptr_t)num);
        controller->requestPosition(num, positionChannelFor(num), id);
    };
    // where locking/unlocking is, kept across a watchdog restart
    app->on_trace = [](uint8_t step) { BlackBox::ui(step); };
    // its battery: the node answers with its device telemetry (updateMetrics)
    app->on_request_battery = [this](uint32_t num) {
        uint32_t id = requests.addRequest(num, ResponseHandler::anyRequest);
        controller->requestDeviceMetrics(num, positionChannelFor(num), id);
    };

    // Equipo › deslizar hacia abajo: la lista al día ya (hace cuánto, señal), sin usar la radio;
    // sale en la próxima vuelta del bucle (como mucho, un segundo)
    app->on_refresh_nodes = [this]() { teamDirty = true; };

    app->on_traceroute = [this](uint32_t num) {
        auto it = nodeDb.find(num);
        uint32_t id = requests.addRequest(num, ResponseHandler::TraceRouteRequest, (void *)(uintptr_t)num);
        controller->traceRoute(num, it != nodeDb.end() ? it->second.channel : 0, hopLimitFor(num), id);
    };

    app->on_settings = [this](const Settings &) {
        saveSettings();
        applySettings(false);
    };
    app->on_settings_preview = [this](const Settings &) { applySettings(true); };

    app->on_save_quick = [this](const QuickReplies &q) {
        std::string text;
        for (auto &t : q.text)
            text += t + "\n";
        writeFlash(QUICK_FILE, text);
    };

    app->on_recording = [this](bool on) { setRecording(on); };

    app->on_clear_chat = [this](const std::string &chatId, bool) {
        // deleted before the stored messages finished loading: the older ones still to come
        // for this chat are skipped (the deletion itself is saved below)
        if (!messagesRestored)
            clearedWhileRestoring.insert(chatId);
        // saved twice: in T-Field's own file, right now (the time of the newest message it had),
        // and as a mark in the message log, which a separate task writes a moment later
        if (chatId.rfind("node:", 0) == 0) {
            uint32_t num = (uint32_t)std::strtoul(chatId.c_str() + 5, nullptr, 10);
            markCleared(ClearedChats::key(ownNode, num, ownNode, 0));
            controller->removeTextMessages(ownNode, num, 0);
        } else {
            int ch = channelOfChat(chatId);
            if (ch >= 0) {
                markCleared(ClearedChats::key(ownNode, ownNode, BROADCAST, (uint8_t)ch));
                controller->removeTextMessages(ownNode, UINT32_MAX, (uint8_t)ch);
            }
        }
    };

    app->on_channel_set = [this](const std::string &name, const ChannelKey &key) {
        int index = teamChannelIndex;
        if (!name.empty()) {
            for (auto &c : app->chats())
                if (c.is_channel && c.name == name && c.channel > 0)
                    index = c.channel;
            if (index < 1) // first free secondary slot
                for (int i = 1; i < c_max_channels && index < 1; i++)
                    if (!channels[i].used)
                        index = i;
        }
        if (index < 1 || index >= c_max_channels) {
            ILOG_ERROR("T-Field: no free channel slot for the team channel");
            return;
        }
        meshtastic_Channel ch = meshtastic_Channel_init_default;
        ch.index = (int8_t)index;
        if (name.empty()) {
            ch.role = meshtastic_Channel_Role_DISABLED;
            channels[index] = Channel{};
            teamChannelIndex = -1;
        } else {
            ch = teamChannel(index, name, key);
            channels[index] = Channel{true, false, name, ch};
            teamChannelIndex = index;
        }
        controller->sendConfig(ch, ownNode);
        fixChannels(); // and no position on the channels before it
    };

    app->on_channel_invite = [this](uint32_t num, const std::string &name, const ChannelKey &key) {
        auto it = nodeDb.find(num);
        if (it == nodeDb.end() || !it->second.hasKey)
            return; // only end-to-end encrypted: the key must not travel in the clear
        uint8_t buf[64];
        size_t n = 0;
        std::memcpy(buf, MAGIC, 3), n = 3;
        buf[n++] = PKT_INVITE;
        size_t len = std::min(name.size(), (size_t)CHANNEL_NAME_MAX_BYTES);
        buf[n++] = (uint8_t)len;
        std::memcpy(buf + n, name.data(), len), n += len;
        std::memcpy(buf + n, key.data(), key.size()), n += key.size();
        uint32_t id = requests.addRequest(num, ResponseHandler::anyRequest);
        ctl->sendData(num, it->second.channel, hopLimitFor(num), id, meshtastic_PortNum_PRIVATE_APP, true, buf, n);
    };

    app->on_channel_join_ack = [this](uint32_t num) {
        auto it = nodeDb.find(num);
        uint8_t buf[4] = {MAGIC[0], MAGIC[1], MAGIC[2], PKT_JOINED};
        uint32_t id = requests.addRequest(num, ResponseHandler::anyRequest);
        bool pkc = it != nodeDb.end() && it->second.hasKey;
        ctl->sendData(num, it != nodeDb.end() ? it->second.channel : 0, hopLimitFor(num), id, meshtastic_PortNum_PRIVATE_APP,
                      pkc, buf, sizeof(buf));
    };

    // SD card files (tracks, waypoints)
    app->on_read_file = [this](const std::string &path, std::string &content) {
        if (!sdReady())
            return false;
        auto f = storage->open(path.c_str(), OpenMode::Read);
        if (!f)
            return false;
        uint64_t size = f->size();
        if (size > 4 * 1024 * 1024)
            return false;
        content.resize((size_t)size);
        return size == 0 || f->read(&content[0], (uint32_t)size) == (int32_t)size;
    };
    auto writeSd = [this](const std::string &path, const std::string &content, OpenMode mode) {
        if (!sdReady())
            return false;
        size_t slash = path.rfind('/');
        if (slash != std::string::npos && slash > 0)
            storage->mkdir(path.substr(0, slash).c_str());
        auto f = storage->open(path.c_str(), mode);
        if (!f)
            return false;
        if (!content.empty() && f->write(content.data(), (uint32_t)content.size()) != (int32_t)content.size())
            return false;
        return f->sync(); // a small write stays in the buffer: without the card it fails only here
    };
    app->on_save_file = [writeSd](const std::string &path, const std::string &content) {
        return writeSd(path, content, OpenMode::Write);
    };
    app->on_append_file = [writeSd](const std::string &path, const std::string &content) {
        return writeSd(path, content, OpenMode::Append);
    };
    app->on_delete_file = [this](const std::string &path) { return sdReady() && storage->remove(path.c_str()); };
}

// ------------------------------------------------------------ touch calibration
// The panel's own routine (as in the stock UI): a marker in each corner, tap its tip. It draws
// straight to the panel, so the interface is redrawn afterwards. The values are kept in the
// firmware's UI configuration, where the stock UI keeps them too.
void TFieldView::calibrateTouch(void)
{
    if (!displaydriver)
        return;
    auto themed = [](uint32_t hex) { return g_dark ? dark_of(hex) : hex; };
    uint16_t cal[8] = {};
    if (!displaydriver->calibrateTouch(cal, tr("Toca la punta de cada flecha"), themed(col::INK), themed(col::SURF)))
        return;
    if (hasUiCfg) {
        uiCfg.calibration_data.size = 16;
        std::memcpy(uiCfg.calibration_data.bytes, cal, 16);
        controller->storeUIConfig(uiCfg);
    }
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
}

// --------------------------------------------------------------------- sending
void TFieldView::sendText(const std::string &chatId, const std::string &text, uint32_t msgId, uint32_t sosNode)
{
    uint32_t to = BROADCAST;
    uint8_t ch = 0;
    bool pkc = false;
    uint8_t hops = hasLora && lora.hop_limit ? (uint8_t)lora.hop_limit : 3;
    if (chatId.rfind("node:", 0) == 0) {
        to = (uint32_t)std::strtoul(chatId.c_str() + 5, nullptr, 10);
        auto it = nodeDb.find(to);
        if (it != nodeDb.end())
            ch = it->second.channel, pkc = it->second.hasKey;
        hops = hopLimitFor(to);
    } else {
        int c = channelOfChat(chatId);
        if (c < 0) {
            if (msgId)
                app->set_message_status(msgId, "No enviado");
            return;
        }
        ch = (uint8_t)c;
    }
    uint32_t id = requests.addRequest(to, ResponseHandler::TextMessageRequest, (void *)(uintptr_t)to);
    if (sentText.size() > 64) // a status that never came (a broadcast nobody repeated)
        sentText.erase(sentText.begin());
    if (sosText.size() > 64)
        sosText.erase(sosText.begin());
    if (msgId)
        sentText[id] = Sent{msgId, lv_tick_get(), to != BROADCAST, false};
    if (sosNode)
        sosText[id] = sosNode;
    std::string t = text.substr(0, std::min(text.size(), (size_t)meshtastic_Constants_DATA_PAYLOAD_LEN - 1));
    cleared.note(ClearedChats::key(ownNode, ownNode, to, ch), nowUtc());
    controller->sendTextMessage(to, ch, hops, nowUtc() ? nowUtc() : (uint32_t)time(nullptr), id, pkc, t.c_str());
}

void TFieldView::shareWaypoint(uint32_t to, uint8_t ch, bool pkc, const std::string &name, const std::string &note, double lat,
                               double lon)
{
    meshtastic_Waypoint wp = meshtastic_Waypoint_init_default;
    fillRandom((uint8_t *)&wp.id, sizeof(wp.id));
    wp.id |= 1;
    wp.has_latitude_i = wp.has_longitude_i = true;
    wp.latitude_i = (int32_t)std::lround(lat * 1e7);
    wp.longitude_i = (int32_t)std::lround(lon * 1e7);
    wp.expire = 0; // does not expire
    copyText(wp.name, sizeof(wp.name), name);
    copyText(wp.description, sizeof(wp.description), note);
    wp.icon = 0x1F4CD; // round pushpin
    uint8_t buf[meshtastic_Constants_DATA_PAYLOAD_LEN];
    size_t n = pb_encode_to_bytes(buf, sizeof(buf), &meshtastic_Waypoint_msg, &wp);
    if (!n)
        return;
    uint32_t id = requests.addRequest(to, ResponseHandler::anyRequest);
    ctl->sendData(to, ch, to == BROADCAST ? (hasLora ? (uint8_t)lora.hop_limit : 3) : hopLimitFor(to), id,
                  meshtastic_PortNum_WAYPOINT_APP, pkc, buf, n);
}

// Meshtastic reboots 7 s after receiving any position config, though it reads the GPS and
// broadcast intervals live: starting or stopping a track, or changing mode, rebooted the T-Deck
// (twice for a track: the interval is restored at the next boot). These writes go inside an
// edit transaction that is not committed: no reboot and the change is live at once. The
// firmware saves an edit transaction idle for 60 s, without rebooting, when the next admin
// message arrives; saveQuietEdit() sends one.
//
// The firmware closes an idle transaction on its own when the next admin message comes 60 s or
// more after the last change, and then applies that message outside of it: a position config
// sent between 60 and 65 s after the previous one (before saveQuietEdit()) rebooted the T-Deck.
// So every quiet write opens the transaction again: inside one, "begin" only keeps it open; after
// the firmware closed it, it saves what it had (no reboot) and opens a new one for this change.
//
// Until the firmware saves it, a quiet change lives only in its memory: switched off within that
// minute, the T-Deck came back with the setting as it was. T-Field's own file has the change
// already, and a mark says it was not saved there yet: at the next start it is sent again.
void TFieldView::beginQuietEdit(void)
{
    if (!quietEditMs)
        writeFlash(OPEN_EDIT_FILE, "1");
    controller->sendAdminMessage(meshtastic_AdminMessage{.which_payload_variant = meshtastic_AdminMessage_begin_edit_settings_tag,
                                                         .begin_edit_settings = true},
                                 ownNode);
    quietEditMs = lv_tick_get() | 1;
}

void TFieldView::sendQuietly(meshtastic_Config_PositionConfig &&c)
{
    beginQuietEdit();
    controller->sendConfig(std::move(c), ownNode);
}

// Meshtastic 2.8 does not send the battery to the mesh unless asked to ("device telemetry"):
// T-Field always shares it, as often as the mode says. On a public channel the firmware
// coerces anything under 30 min to 30 min at the next boot; T-Field offers 30 min or more.
void TFieldView::shareBattery(void)
{
    if (!hasTelemCfg || !haveApplied)
        return;
    uint32_t want = std::max<uint32_t>(BAT_EVERY_MIN_S, app->settings().bat_every_s);
    if (telemCfg.device_telemetry_enabled && telemCfg.device_update_interval == want)
        return;
    meshtastic_ModuleConfig_TelemetryConfig c = telemCfg;
    c.device_telemetry_enabled = true;
    c.device_update_interval = want;
    telemCfg = c;
    beginQuietEdit(); // a module config reboots the device, except inside an edit
    controller->sendConfig(std::move(c), ownNode);
}

// A received SOS rings even with the sound off (the test build's quiet mode keeps it silent)
bool TFieldView::sosBellAllowed(void) const
{
    return true;
}

// Sound of incoming messages: the external notification module plays the ringtone through the
// speaker. "All" and "direct only" leave out the system beeps (Meshtastic's start melody);
// "direct only" mutes the channels (a direct message is never muted by a channel).
void TFieldView::applySound(bool force)
{
    if (!hasNotifCfg || !hasDevCfg)
        return;
    const Settings &s = app->settings();
    bool on = s.sound != SOUND_NONE;
    // a received SOS carries the bell: it always rings, also with the sound on "nothing"
    bool bell = sosBellAllowed();
    meshtastic_ModuleConfig_ExternalNotificationConfig n = notifCfg;
    if (on || bell) {
        n.enabled = true;
        n.nag_timeout = 0;
#ifdef USE_I2S_BUZZER
        n.use_i2s_as_buzzer = true;
        n.use_pwm = false;
#else
        n.use_pwm = true;
#endif
    }
    n.alert_message_buzzer = on;
    n.alert_bell_buzzer = bell;
    if (force || n.enabled != notifCfg.enabled || n.alert_message_buzzer != notifCfg.alert_message_buzzer ||
        n.alert_bell_buzzer != notifCfg.alert_bell_buzzer || n.nag_timeout != notifCfg.nag_timeout ||
        n.use_i2s_as_buzzer != notifCfg.use_i2s_as_buzzer || n.use_pwm != notifCfg.use_pwm) {
        notifCfg = n;
        beginQuietEdit();
        controller->sendConfig(meshtastic_ModuleConfig_ExternalNotificationConfig{n}, ownNode);
    }
    // notifications only (no system beeps); off entirely only when nothing may ring
    auto mode = on || bell ? meshtastic_Config_DeviceConfig_BuzzerMode_NOTIFICATIONS_ONLY
                           : meshtastic_Config_DeviceConfig_BuzzerMode_DISABLED;
    if (devCfg.buzzer_mode != mode) { // a device config reboots the T-Deck, except inside an edit
        devCfg.buzzer_mode = mode;
        meshtastic_Config_DeviceConfig c = devCfg;
        beginQuietEdit();
        controller->sendConfig(std::move(c), ownNode);
    }
    bool mute = s.sound == SOUND_DIRECT;
    for (int i = 0; i < c_max_channels; i++) {
        meshtastic_Channel &raw = channels[i].raw;
        if (!channels[i].used || !raw.has_settings) // never send settings the radio did not give us
            continue;
        bool muted = raw.settings.has_module_settings && raw.settings.module_settings.is_muted;
        if (muted == mute)
            continue;
        raw.settings.has_module_settings = true;
        raw.settings.module_settings.is_muted = mute;
        controller->sendConfig(raw, ownNode);
    }
    if (on && s.tone < tones().size() && (!hasRingtone || fwRingtone != tones()[s.tone].rtttl)) {
        fwRingtone = tones()[s.tone].rtttl;
        hasRingtone = true;
        controller->sendConfig(fwRingtone.c_str(), ownNode);
    }
}

// The team's private channel carries the exact position (Meshtastic 2.8 sends it on the first
// channel with a precision, and never exactly on a public one): full precision there, none on
// the channels before it, so it goes to the team and not to the whole mesh.
meshtastic_Channel TFieldView::teamChannel(int index, const std::string &name, const ChannelKey &key) const
{
    meshtastic_Channel ch = meshtastic_Channel_init_default;
    ch.index = (int8_t)index;
    ch.has_settings = true;
    copyText(ch.settings.name, sizeof(ch.settings.name), name);
    ch.settings.psk.size = (pb_size_t)key.size();
    std::memcpy(ch.settings.psk.bytes, key.data(), key.size());
    ch.settings.has_module_settings = true;
    ch.settings.module_settings.position_precision = 32;
    ch.settings.module_settings.is_muted = app->settings().sound == SOUND_DIRECT;
    ch.role = meshtastic_Channel_Role_SECONDARY;
    return ch;
}

void TFieldView::fixChannels(void)
{
    if (teamChannelIndex < 1 || teamChannelIndex >= c_max_channels)
        return;
    meshtastic_Channel &team = channels[teamChannelIndex].raw;
    if (team.has_settings && (!team.settings.has_module_settings || team.settings.module_settings.position_precision != 32)) {
        team.settings.has_module_settings = true;
        team.settings.module_settings.position_precision = 32;
        controller->sendConfig(team, ownNode);
    }
    for (int i = 0; i < teamChannelIndex; i++) {
        meshtastic_Channel &raw = channels[i].raw;
        if (!channels[i].used || !raw.has_settings || !raw.settings.has_module_settings ||
            raw.settings.module_settings.position_precision == 0)
            continue;
        raw.settings.module_settings.position_precision = 0;
        controller->sendConfig(raw, ownNode);
    }
}

// A change that needs the reboot (LoRa, GPS on or off): close the open edit first, so that the
// firmware saves it and reboots once, as for the change itself.
void TFieldView::commitQuietEdit(void)
{
    if (!quietEditMs)
        return;
    controller->sendAdminMessage(meshtastic_AdminMessage{.which_payload_variant = meshtastic_AdminMessage_commit_edit_settings_tag,
                                                         .commit_edit_settings = true},
                                 ownNode);
    quietEditMs = 0;
    persistentFS.remove(OPEN_EDIT_FILE); // saved now (and the reboot follows)
}

void TFieldView::saveQuietEdit(void)
{
    if (quietEditMs && lv_tick_get() - quietEditMs > 65000) {
        quietEditMs = 0;
        // any admin message: the firmware saves the idle transaction first (no reboot)
        controller->sendAdminMessage(meshtastic_AdminMessage{.which_payload_variant = meshtastic_AdminMessage_get_config_request_tag,
                                                             .get_config_request = meshtastic_AdminMessage_ConfigType_POSITION_CONFIG},
                                     ownNode);
        persistentFS.remove(OPEN_EDIT_FILE);
    }
}

void TFieldView::setRecording(bool on)
{
    // a track needs the GPS every few seconds; the firmware's default is every two minutes
    if (!hasPosCfg)
        return;
    uint32_t want = std::max<uint32_t>(5, app->settings().track_every_s);
    if (on && !savedGpsInterval && posCfg.gps_update_interval != want) {
        savedGpsInterval = posCfg.gps_update_interval ? posCfg.gps_update_interval : 120;
        writeFlash(GPS_FILE, std::to_string(savedGpsInterval));
        meshtastic_Config_PositionConfig c = posCfg;
        c.gps_update_interval = want;
        posCfg = c;
        sendQuietly(std::move(c));
    } else if (!on && savedGpsInterval) {
        meshtastic_Config_PositionConfig c = posCfg;
        c.gps_update_interval = savedGpsInterval;
        posCfg = c;
        savedGpsInterval = 0;
        writeFlash(GPS_FILE, "0");
        sendQuietly(std::move(c));
    }
}

// -------------------------------------------------------------------- settings
void TFieldView::saveSettings(void)
{
    writeFlash(SETTINGS_FILE, settings_to_text(app->settings()));
}

// T-Deck keyboard backlight. At startup the bus is not ready yet (the write fails with
// ESP_ERR_INVALID_STATE): task_handler() tries again for a few seconds.
bool TFieldView::keyboardLight(bool on)
{
#if defined(T_DECK) && !defined(ARCH_PORTDUINO)
    Wire.beginTransmission(0x55); // T-Deck keyboard: backlight command
    Wire.write(0x01);
    Wire.write(on ? 127 : 0);
    return Wire.endTransmission() == 0;
#else
    return true;
#endif
}

void TFieldView::applySettings(bool preview)
{
    const Settings &s = app->settings();
    // display and keyboard: right away, also while browsing the options
    if (displaydriver) {
        if (displaydriver->hasLight())
            displaydriver->setBrightness((uint8_t)std::min(255, std::max(10, (int)s.brightness) * 255 / 100));
        displaydriver->setScreenTimeout(app->locked() ? LOCKED_OFF_S : s.screen_off_s);
    }
    kbdLightTries = keyboardLight(s.kbd_light) ? 0 : 10;
    if (preview)
        return;

    // what belongs to Meshtastic: only what changed since the radio reported it, so a value
    // this interface cannot show (another region, a custom time zone) is left alone
    if (!haveApplied)
        return;
    if (s.short_name != applied.short_name || s.long_name != applied.long_name) {
        expectReboot(); // a new name restarts the T-Deck
        meshtastic_User u = ownUser;
        copyText(u.short_name, sizeof(u.short_name), s.short_name);
        copyText(u.long_name, sizeof(u.long_name), s.long_name);
        ownUser = u;
        controller->sendConfig(u, ownNode);
    }
    if (hasPosCfg && (s.gps != applied.gps || s.pos_every_s != applied.pos_every_s || s.pos_smart != applied.pos_smart ||
                      s.pos_smart_m != applied.pos_smart_m)) {
        meshtastic_Config_PositionConfig c = posCfg;
        c.gps_mode = s.gps ? meshtastic_Config_PositionConfig_GpsMode_ENABLED : meshtastic_Config_PositionConfig_GpsMode_DISABLED;
        c.position_broadcast_secs = s.pos_every_s;
        c.position_broadcast_smart_enabled = s.pos_smart;
        c.broadcast_smart_minimum_distance = s.pos_smart_m;
        posCfg = c;
        if (s.gps != applied.gps) { // turning the GPS on or off does need the reboot
            expectReboot();
            commitQuietEdit();
            controller->sendConfig(std::move(c), ownNode);
        } else
            sendQuietly(std::move(c)); // intervals (a mode, Settings › GPS): no reboot
    }
    if (hasDevCfg && s.tz != applied.tz && s.tz < time_zones().size()) {
        meshtastic_Config_DeviceConfig c = devCfg;
        copyText(c.tzdef, sizeof(c.tzdef), time_zones()[s.tz].code);
        devCfg = c;
        setenv("TZ", c.tzdef, 1); // the firmware runs in this same process: it is live already
        tzset();
        beginQuietEdit(); // so no reboot (a device config reboots the T-Deck outside of an edit)
        controller->sendConfig(std::move(c), ownNode);
        publishStatus(true);
    }
    if (hasLora && (s.region != applied.region || s.preset != applied.preset || s.hops != applied.hops)) {
        meshtastic_Config_LoRaConfig c = lora;
        if (s.region != applied.region && s.region < lora_regions().size()) {
            int r = valueOf(REGIONS, lora_regions()[s.region].code);
            if (r >= 0)
                c.region = (meshtastic_Config_LoRaConfig_RegionCode)r;
        }
        if (s.preset != applied.preset && s.preset < lora_presets().size()) {
            int p = valueOf(PRESETS, lora_presets()[s.preset].code);
            if (p >= 0)
                c.use_preset = true, c.modem_preset = (meshtastic_Config_LoRaConfig_ModemPreset)p;
        }
        c.hop_limit = std::min<uint32_t>(7, std::max<uint32_t>(1, s.hops));
        lora = c;
        expectReboot();
        commitQuietEdit();
        controller->sendConfig(std::move(c), ownNode); // the radio restarts
    }
    applied = s;
    shareBattery();
    applySound(false);
}

// The radio is the authority for its own settings: names, GPS, time zone and LoRa.
void TFieldView::mergeFirmwareSettings(void)
{
    const Settings mine = app->settings(); // what this interface chose last (also in its own file)
    Settings s = mine;
    if (hasOwnUser) {
        if (ownUser.short_name[0])
            s.short_name = ownUser.short_name;
        if (ownUser.long_name[0])
            s.long_name = ownUser.long_name;
    }
    if (hasPosCfg) {
        s.gps = posCfg.gps_mode != meshtastic_Config_PositionConfig_GpsMode_DISABLED;
        if (posCfg.position_broadcast_secs)
            s.pos_every_s = (uint16_t)std::min<uint32_t>(65535, posCfg.position_broadcast_secs);
        s.pos_smart = posCfg.position_broadcast_smart_enabled;
        // 0 = lo que trae Meshtastic (100 m)
        s.pos_smart_m = (uint16_t)std::min<uint32_t>(2000, posCfg.broadcast_smart_minimum_distance ? posCfg.broadcast_smart_minimum_distance : 100);
    }
    if (hasDevCfg && devCfg.tzdef[0]) {
        int i = indexOf(time_zones(), devCfg.tzdef);
        if (i >= 0)
            s.tz = (uint8_t)i;
    }
    if (hasNotifCfg && hasDevCfg) {
        bool on = notifCfg.enabled && notifCfg.alert_message_buzzer &&
                  devCfg.buzzer_mode != meshtastic_Config_DeviceConfig_BuzzerMode_DISABLED &&
                  devCfg.buzzer_mode != meshtastic_Config_DeviceConfig_BuzzerMode_SYSTEM_ONLY;
        bool muted = devCfg.buzzer_mode == meshtastic_Config_DeviceConfig_BuzzerMode_DIRECT_MSG_ONLY;
        for (int i = 0; i < c_max_channels; i++)
            muted |= channels[i].used && channels[i].raw.settings.has_module_settings &&
                     channels[i].raw.settings.module_settings.is_muted;
        s.sound = !on ? SOUND_NONE : muted ? SOUND_DIRECT : SOUND_ALL;
    }
    if (hasRingtone) {
        int i = toneIndex(fwRingtone);
        if (i >= 0)
            s.tone = (uint8_t)i;
    }
    if (hasLora) {
        int i = indexOf(lora_regions(), codeOf(REGIONS, lora.region));
        if (i >= 0)
            s.region = (uint8_t)i;
        if (lora.use_preset) {
            i = indexOf(lora_presets(), codeOf(PRESETS, lora.modem_preset));
            if (i >= 0)
                s.preset = (uint8_t)i;
        }
        if (lora.hop_limit)
            s.hops = (uint8_t)lora.hop_limit;
    }
    const Settings radio = s;
    // A quiet change the T-Deck was switched off with (see beginQuietEdit): T-Field's choice
    // stands and goes to the radio again, once, at startup
    bool resend = false;
    if (!editRestored && configComplete && hasPosCfg) {
        editRestored = true;
        if (persistentFS.exists(OPEN_EDIT_FILE)) {
            persistentFS.remove(OPEN_EDIT_FILE);
            s.pos_every_s = mine.pos_every_s;
            s.pos_smart = mine.pos_smart;
            s.pos_smart_m = mine.pos_smart_m;
            if (hasDevCfg)
                s.tz = mine.tz;
            if (hasNotifCfg && hasDevCfg)
                s.sound = mine.sound;
            resend = true;
        }
    }
    app->set_settings(s);
    saveSettings(); // T-Field's file follows the radio: at the next start it is the choice to restore
    applied = radio;
    haveApplied = hasOwnUser || hasPosCfg || hasDevCfg || hasLora;
    if (resend) {
        ILOG_INFO("T-Field: a setting not saved before switching off goes to the radio again");
        applySettings(false);
    }
}

// ------------------------------------------------------------- startup states
bool TFieldView::setupUIConfig(const meshtastic_DeviceUIConfig &uiconfig)
{
    // T-Field keeps its own settings; from the stock UI's configuration only the touch
    // calibration is used (it may have been made with the stock UI). The rest is kept as is,
    // so that storing a new calibration changes nothing else.
    uiCfg = uiconfig;
    hasUiCfg = true;
    uint16_t *cal = (uint16_t *)uiCfg.calibration_data.bytes;
    if (displaydriver && uiCfg.calibration_data.size == 16 && (cal[0] || cal[7])) {
#ifndef IGNORE_CALIBRATION_DATA
        displaydriver->calibrate(cal); // only applies the stored values: it does not ask for taps
#endif
    }
    if (state < MeshtasticView::eSetupUIConfig)
        state = MeshtasticView::eSetupUIConfig;
    return true;
}

void TFieldView::configCompleted(void)
{
    MeshtasticView::configCompleted();
    if (!chatsSeeded) {
        // a chat for each channel, as the radio has them
        std::vector<Chat> chats;
        for (int i = 0; i < c_max_channels; i++) {
            if (!channels[i].used)
                continue;
            Chat c;
            c.id = channelChatId((uint8_t)i);
            c.name = channelName((uint8_t)i);
            c.is_channel = true;
            c.channel = (int8_t)i;
            chats.push_back(c);
        }
        app->set_chats(chats);
        chatsSeeded = true;
    }
    if (savedGpsInterval && hasPosCfg && !app->track().recording)
        setRecording(false); // restore the GPS interval a power loss left behind
    mergeFirmwareSettings(); // also the baseline for later changes
    shareBattery();          // Meshtastic 2.8 keeps the battery to itself unless asked
    fixChannels();           // the team channel carries the exact position
    teamDirty = true;
    publishStatus(true);
}

// ------------------------------------------------------------------ node data
void TFieldView::setMyInfo(uint32_t nodeNum, meshtastic_MyNodeInfo_device_id_t)
{
    ownNode = nodeNum;
}

void TFieldView::setDeviceMetaData(int hw_model, const char *version, bool, bool, bool, bool)
{
    hwName = hwModelName(hw_model);
    fwVersion = version ? version : "";
    publishStatus(true);
}

void TFieldView::addOrUpdateNode(uint32_t nodeNum, uint8_t channel, uint32_t lastHeard, const meshtastic_User &cfg)
{
    Node &n = nodeDb[nodeNum];
    n.channel = channel;
    if (lastHeard)
        n.lastHeard = lastHeard;
    updateNode(nodeNum, -1, cfg);
}

void TFieldView::addNode(uint32_t nodeNum, uint8_t channel, const char *userShort, const char *userLong, uint32_t lastHeard,
                         eRole role, bool hasKey, bool)
{
    Node &n = nodeDb[nodeNum];
    n.channel = channel;
    n.shortName = userShort ? userShort : "";
    n.longName = userLong ? userLong : "";
    n.role = (uint8_t)role;
    n.hasKey = hasKey;
    if (lastHeard)
        n.lastHeard = lastHeard;
    teamDirty = true;
}

void TFieldView::updateNode(uint32_t nodeNum, uint8_t channel, const meshtastic_User &cfg)
{
    Node &n = nodeDb[nodeNum];
    if (channel != (uint8_t)-1)
        n.channel = channel;
    n.shortName = cfg.short_name;
    n.longName = cfg.long_name;
    n.role = (uint8_t)cfg.role;
    n.hwModel = cfg.hw_model;
    n.hasKey = cfg.public_key.size == 32;
    if (nodeNum == ownNode) {
        ownUser = cfg;
        bool first = !hasOwnUser;
        hasOwnUser = true;
        if (!first && uiStarted && configComplete)
            mergeFirmwareSettings();
        publishStatus(true);
    }
    teamDirty = true;
}

void TFieldView::removeNode(uint32_t nodeNum)
{
    nodeDb.erase(nodeNum);
    teamDirty = true;
}

bool TFieldView::hasKnownNodeForPacket(uint32_t nodeNum) const
{
    return nodeDb.count(nodeNum) != 0;
}

void TFieldView::updatePosition(uint32_t nodeNum, int32_t lat, int32_t lon, int32_t alt, uint32_t sats, uint32_t precision)
{
    if (lat == 0 && lon == 0)
        return;
    Node &n = nodeDb[nodeNum];
    n.hasPos = true;
    n.lat = lat * 1e-7;
    n.lon = lon * 1e-7;
    n.alt = alt;
    n.posTime = nowUtc();
    if (nodeNum != ownNode)
        lastPosFrom = nodeNum, lastPosAt = lv_tick_get();
    if (precision > 0 && precision < 32) // bits kept: a coarse position for privacy
        n.accuracy = (uint16_t)std::min(65535.0, 23300000.0 / std::pow(2.0, (double)precision));
    if (nodeNum == ownNode) {
        if (sats)
            ownSats = (uint8_t)sats;
        if (!localPosTime) // without the firmware's live fix: the reported one
            publishOwnPosition(n.lat, n.lon, alt, n.posTime, n.accuracy);
    } else if (uiStarted) {
        TrackPoint p;
        p.lat = n.lat, p.lon = n.lon, p.alt = (float)alt, p.epoch = n.posTime;
        app->add_trail_point(nodeNum, p);
    }
    teamDirty = true;
}

// The radio replays the telemetry it kept when the interface connects: a battery heard hours
// ago arrives now. Its age comes from when the radio heard it.
void TFieldView::metricsReceivedAt(uint32_t nodeNum, uint32_t rxTime)
{
    auto it = nodeDb.find(nodeNum);
    if (it == nodeDb.end() || !it->second.batteryAt)
        return;
    uint32_t now = nowUtc();
    if (rxTime < 1600000000 || !now || rxTime >= now)
        return; // no clock to compare: as it arrived
    uint32_t age = now - rxTime;
    if (age > 7 * 24 * 3600) {
        it->second.batteryAt = 0; // a week or more: just "old"
        return;
    }
    it->second.batteryAt = (lv_tick_get() - age * 1000) | 1;
    teamDirty = true;
}

// Also for positions (replayed too): how old it is counts from when the radio heard it
void TFieldView::positionReceivedAt(uint32_t nodeNum, uint32_t rxTime)
{
    auto it = nodeDb.find(nodeNum);
    uint32_t now = nowUtc();
    if (nodeNum == ownNode || it == nodeDb.end() || !it->second.hasPos || rxTime < 1600000000 || !now || rxTime >= now)
        return;
    it->second.posTime = rxTime;
    teamDirty = true;
}

void TFieldView::updateMetrics(uint32_t nodeNum, const meshtastic_DeviceMetrics &m)
{
    Node &n = nodeDb[nodeNum];
    if (m.has_battery_level) {
        n.battery = (int8_t)std::min<uint32_t>(101, m.battery_level);
        n.batteryAt = configComplete ? (lv_tick_get() | 1) : 0; // the node list at power-on says not when
    }
    if (m.has_voltage)
        n.voltage = m.voltage;
    if (nodeNum == ownNode && m.has_battery_level)
        ownBattery = n.battery;
    teamDirty = true;
}

void TFieldView::updateSignalStrength(uint32_t nodeNum, int32_t rssi, float snr)
{
    Node &n = nodeDb[nodeNum];
    n.rssi = (int16_t)rssi;
    n.snr = snr;
    n.hops = 0;
    teamDirty = true;
}

void TFieldView::updateHopsAway(uint32_t nodeNum, uint8_t hopsAway)
{
    nodeDb[nodeNum].hops = (int8_t)hopsAway;
    teamDirty = true;
}

// A replayed packet (the radio repeats what it kept when the interface connects) was heard at its
// rx_time, not now: a node switched off must not look just heard.
void TFieldView::heardAt(uint32_t nodeNum, uint32_t rxTime)
{
    uint32_t now = nowUtc();
    if (rxTime < 1600000000 || !now || rxTime + 60 >= now) {
        updateLastHeard(nodeNum); // live (or no clock to compare)
        return;
    }
    Node &n = nodeDb[nodeNum];
    if (rxTime > n.lastHeard)
        n.lastHeard = rxTime;
    teamDirty = true;
}

void TFieldView::updateLastHeard(uint32_t nodeNum)
{
    uint32_t t = nowUtc();
    if (t)
        nodeDb[nodeNum].lastHeard = t;
    teamDirty = true;
}

// ---------------------------------------------------------------- radio config
void TFieldView::updateChannelConfig(const meshtastic_Channel &ch)
{
    if (ch.index < 0 || ch.index >= c_max_channels)
        return;
    Channel &c = channels[ch.index];
    c.raw = ch;
    c.used = ch.role != meshtastic_Channel_Role_DISABLED;
    c.primary = ch.role == meshtastic_Channel_Role_PRIMARY;
    c.name = ch.has_settings ? ch.settings.name : "";
    const Settings &s = app->settings();
    if (c.used && s.channel.on && c.name == s.channel.name)
        teamChannelIndex = ch.index;
}

void TFieldView::updateTelemetryModule(const meshtastic_ModuleConfig_TelemetryConfig &cfg)
{
    telemCfg = cfg;
    hasTelemCfg = true;
}

void TFieldView::updateExtNotificationModule(const meshtastic_ModuleConfig_ExternalNotificationConfig &cfg)
{
    notifCfg = cfg;
    hasNotifCfg = true;
}

// The ringtone comes after the configuration (ViewController asks for it at the end)
void TFieldView::updateRingtone(const char rtttl[231])
{
    fwRingtone.assign(rtttl, strnlen(rtttl, 230));
    hasRingtone = true;
    if (!app || !haveApplied)
        return;
    int i = toneIndex(fwRingtone);
    if (i >= 0 && i != app->settings().tone) {
        Settings s = app->settings();
        s.tone = (uint8_t)i;
        app->set_settings(s);
        applied.tone = s.tone;
    } else if (i < 0 && app->settings().sound != SOUND_NONE)
        applySound(false); // a ringtone T-Field does not offer (or "Silent"): the chosen one
}

void TFieldView::updateDeviceConfig(const meshtastic_Config_DeviceConfig &cfg)
{
    devCfg = cfg;
    hasDevCfg = true;
    if (cfg.tzdef[0]) {
        setenv("TZ", cfg.tzdef, 1);
        tzset();
    }
    publishStatus(true); // the clock in local time right away, not at the next minute
}

// With Bluetooth on, the firmware is in "programming mode": it sends only this (with our node
// number) and no packets, until Bluetooth goes off again. T-Field does not use Bluetooth: it
// turns it off (the T-Deck restarts) and shows why meanwhile.
void TFieldView::updateBluetoothConfig(const meshtastic_Config_BluetoothConfig &cfg, uint32_t id)
{
    btCfg = cfg;
    if (!ownNode && id)
        ownNode = id;
    if (!cfg.enabled || configComplete || state == MeshtasticView::eWaitingForReboot)
        return;
    state = MeshtasticView::eProgrammingMode; // the controller stops asking for the configuration
    if (!uiStarted) {
        bluetoothPending = true; // init() does it
        return;
    }
    bluetoothOff();
}

void TFieldView::updatePositionConfig(const meshtastic_Config_PositionConfig &cfg)
{
    posCfg = cfg;
    hasPosCfg = true;
}

void TFieldView::updateLoRaConfig(const meshtastic_Config_LoRaConfig &cfg)
{
    lora = cfg;
    hasLora = true;
}

// -------------------------------------------------------------------- messages
std::string TFieldView::channelName(uint8_t ch) const
{
    const Channel &c = channels[ch];
    if (!c.name.empty())
        return c.name;
    if (c.primary || ch == 0) // the public channel is named after the modem preset
        return presetName(hasLora && lora.use_preset ? lora.modem_preset : 0);
    return "Canal " + std::to_string(ch);
}

std::string TFieldView::channelChatId(uint8_t ch) const
{
    const Settings &s = app->settings();
    if (s.channel.on && !s.channel.chat_id.empty() && (int)ch == teamChannelIndex)
        return s.channel.chat_id;
    return "ch:" + std::to_string(ch);
}

int TFieldView::channelOfChat(const std::string &chatId) const
{
    for (auto &c : app->chats())
        if (c.id == chatId && c.is_channel)
            return c.channel >= 0 ? c.channel : 0;
    if (chatId.rfind("ch:", 0) == 0)
        return std::atoi(chatId.c_str() + 3);
    return -1;
}

std::string TFieldView::chatFor(uint32_t from, uint32_t to, uint8_t ch)
{
    if (to == ownNode && from != ownNode)
        return "node:" + std::to_string(from);
    if (from == ownNode && to != BROADCAST)
        return "node:" + std::to_string(to);
    return channelChatId(ch);
}

std::string TFieldView::nodeName(uint32_t num) const
{
    auto it = nodeDb.find(num);
    if (it != nodeDb.end() && !it->second.shortName.empty())
        return it->second.shortName;
    char buf[12];
    snprintf(buf, sizeof(buf), "!%04x", (unsigned)(num & 0xffff));
    return buf;
}

uint32_t TFieldView::nodeColor32(uint32_t num) const
{
    // the interface's identity colors: dark enough for white text on both themes
    static const uint32_t palette[] = {0x3B2E8F, 0x1F63B5, 0x2E6B34, 0x8A5A00, 0x0E7C86, 0x9C2F6E, 0x5B4A3A, 0x6A3FB5};
    uint32_t h = num * 2654435761u;
    return palette[(h >> 24) % (sizeof(palette) / sizeof(palette[0]))];
}

uint8_t TFieldView::hopLimitFor(uint32_t num) const
{
    uint8_t max = hasLora && lora.hop_limit ? (uint8_t)lora.hop_limit : 3;
    auto it = nodeDb.find(num);
    int hops = it != nodeDb.end() ? it->second.hops : -1;
    if (hops < 0)
        return max;
    return (uint8_t)std::min<int>(max, hops + 1);
}

std::string TFieldView::localHHMM(uint32_t epoch) const
{
    time_t t = epoch ? (time_t)epoch : time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);
    return buf;
}

void TFieldView::newMessage(uint32_t from, uint32_t to, uint8_t ch, const char *msg, uint32_t &msgtime, bool restore)
{
    BlackBox::ui(BlackBox::UI_MSG);
    if (!app || !msg)
        return;
    Message m;
    m.mine = from == ownNode;
    m.from = m.mine ? tr("T\xC3\xBA") : nodeName(from);
    m.from_color = m.mine ? 0 : nodeColor32(from);
    m.from_num = m.mine ? 0 : from;
    m.text = msg;
    m.epoch = msgtime > 1600000000 ? msgtime : nowUtc();
    m.time = localHHMM(m.epoch);
    if (m.mine)
        m.status = "Enviado";
    cleared.note(ClearedChats::key(ownNode, from, to, ch), msgtime > 1600000000 ? msgtime : 0);
    std::string chat = chatFor(from, to, ch);
    app->add_message(chat, m);
    // someone else's SOS: a red strip until seen, and the screen comes on (the bell in the
    // text rings through the notification module, whatever the sound setting)
    if (!restore && !m.mine && app->incoming_text(from, chat, m.text))
        lv_display_trigger_activity(lv_display_get_default());
    BlackBox::ui(BlackBox::UI_MSG_DONE);
}

void TFieldView::restoreMessage(const LogMessage &msg)
{
    if (!app)
        return;
    std::string chat = chatFor(msg.from, msg.to, msg.ch);
    if (msg.trashFlag) { // a "Delete" saved in the log: what was loaded so far for that chat goes
        app->drop_messages(chat);
        return;
    }
    if (msg.status == LogMessage::eDeleted || msg._size == 0 || clearedWhileRestoring.count(chat))
        return;
    std::string key = ClearedChats::key(ownNode, msg.from, msg.to, msg.ch);
    uint32_t when = msg.time > 1600000000 ? (uint32_t)msg.time : 0;
    if (cleared.deleted(key, when)) // deleted, even if the log lost its own mark
        return;
    cleared.note(key, when);
    Message m;
    m.mine = msg.from == ownNode;
    m.from = m.mine ? tr("T\xC3\xBA") : nodeName(msg.from);
    m.from_color = m.mine ? 0 : nodeColor32(msg.from);
    m.from_num = m.mine ? 0 : msg.from;
    m.text.assign((const char *)msg.bytes, msg._size);
    m.epoch = msg.time > 1600000000 ? (uint32_t)msg.time : 0;
    m.time = m.epoch ? localHHMM(m.epoch) : "";
    if (m.mine)
        m.status = msg.status == LogMessage::eAcked     ? "Entregado"
                   : msg.status == LogMessage::eFailed  ? "No enviado"
                   : msg.status == LogMessage::eNoResponse ? "Sin confirmar"
                                                          : "Enviado";
    app->add_message(chat, m);
}

// ------------------------------------------------------------- deleted chats
void TFieldView::markCleared(const std::string &key)
{
    if (cleared.clear(key, nowUtc()))
        writeFlash(CLEARED_FILE, cleared.text());
}

// -------------------------------------------------- why the T-Deck restarted
// Shown in Settings › Node when it restarted without anyone asking (a fault, the watchdog, the
// voltage, Meshtastic): it says what happened when the T-Deck "turns off by itself".
void TFieldView::checkRestart(void)
{
    std::string text;
    if (readFlash(RESTART_FILE, text)) { // "<utc> <count> <why>"
        char *end = nullptr;
        restartEpoch = (uint32_t)std::strtoul(text.c_str(), &end, 10);
        restartCount = (uint32_t)std::strtoul(end, &end, 10);
        while (end && *end == ' ')
            end++;
        restartWhy = end ? std::string(end, std::strcspn(end, "\n")) : "";
    }
#if !defined(ARCH_PORTDUINO)
    bool expected = persistentFS.exists(EXPECT_FILE);
    if (expected)
        persistentFS.remove(EXPECT_FILE);
    const char *why = nullptr;
    switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
        why = "falla del programa";
        break;
    case ESP_RST_INT_WDT:
        why = "se trab\xC3\xB3 (watchdog de interrupciones)";
        break;
    case ESP_RST_TASK_WDT:
        why = "se trab\xC3\xB3 (watchdog de tareas)";
        break;
    case ESP_RST_WDT:
        why = "se trab\xC3\xB3 (watchdog)";
        break;
    case ESP_RST_BROWNOUT:
        why = "ca\xC3\xAD" "da de voltaje";
        break;
    case ESP_RST_DEEPSLEEP: // Meshtastic sleeps it with the battery almost empty
        why = "bater\xC3\xAD" "a agotada";
        break;
    case ESP_RST_SW: // a restart T-Field did not ask for (a configuration, a crash it caught)
        if (!expected)
            why = "Meshtastic la reinici\xC3\xB3";
        break;
    default: // switched on, flashed, reset button: nothing to tell
        break;
    }
    if (why) {
        restartWhy = why;
        // a crash or a watchdog: where the interface was (kept in RTC memory across the restart)
        std::string box = BlackBox::lastBoot();
        auto r = esp_reset_reason();
        if (!box.empty() && (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT))
            restartWhy += " \xC2\xB7 en: " + box;
        // and where the program was, from the core dump (addresses read against the build's .elf)
        std::string dump = BlackBox::crashDump();
        if (!dump.empty())
            restartWhy += " \xC2\xB7 " + dump;
        restartCount++;
        restartEpoch = 0;
        restartNeedsTime = true; // dated once the clock is set (task_handler)
        writeFlash(RESTART_FILE, "0 " + std::to_string(restartCount) + " " + restartWhy + "\n");
    }
#endif
}

void TFieldView::expectReboot(void)
{
    writeFlash(EXPECT_FILE, "1");
    expectRebootAt = lv_tick_get() | 1;
}

// The controller reports the routing answer here before textMessageStatus(): keep why it failed
void TFieldView::handleResponse(uint32_t, uint32_t id, const meshtastic_Routing &routing, const meshtastic_MeshPacket &)
{
    if (routing.which_variant != meshtastic_Routing_error_reason_tag || !sentText.count(id))
        return;
    if (sendError.size() > 64)
        sendError.erase(sendError.begin());
    sendError[id] = routing.error_reason;
}

void TFieldView::textMessageStatus(uint32_t requestId, LogMessage::MsgStatus status)
{
    auto sos = sosText.find(requestId);
    if (sos != sosText.end()) {
        if (status == LogMessage::eAcked)
            app->sos_ack(sos->second);
        if (status != LogMessage::eHeard)
            sosText.erase(sos);
    }
    auto it = sentText.find(requestId);
    if (it == sentText.end())
        return;
    int error = meshtastic_Routing_Error_NONE;
    auto err = sendError.find(requestId);
    if (err != sendError.end()) {
        error = err->second;
        sendError.erase(err);
    }
    uint32_t msgId = it->second.msgId;
    switch (status) {
    case LogMessage::eAcked:
        app->set_message_status(msgId, "Entregado");
        break;
    case LogMessage::eNoResponse:
        app->set_message_status(msgId, "Sin confirmar");
        break;
    case LogMessage::eFailed:
        switch (error) {
        // direct messages travel end-to-end encrypted: one of the two nodes lacks the other's
        // public key, or has an old one (the other node was reinstalled with a full erase)
        case meshtastic_Routing_Error_NO_CHANNEL:
        case meshtastic_Routing_Error_PKI_FAILED:
        case meshtastic_Routing_Error_PKI_UNKNOWN_PUBKEY:
        case meshtastic_Routing_Error_PKI_SEND_FAIL_PUBLIC_KEY:
            app->set_message_status(msgId, "Error de clave");
            break;
        case meshtastic_Routing_Error_MAX_RETRANSMIT: // it went out, and nobody confirmed it
            app->set_message_status(msgId, "Sin confirmar");
            break;
        default:
            app->set_message_status(msgId, "No enviado");
            break;
        }
        break;
    default:
        return; // heard by a repeater: still on its way
    }
    sentText.erase(it);
    requests.removeRequest(requestId);
}

void TFieldView::packetReceived(const meshtastic_MeshPacket &p)
{
    MeshtasticView::packetReceived(p);
    if (!app || p.which_payload_variant != meshtastic_MeshPacket_decoded_tag || p.from == ownNode)
        return;
    const auto &d = p.decoded;
    if (d.portnum == meshtastic_PortNum_WAYPOINT_APP) {
        meshtastic_Waypoint wp = meshtastic_Waypoint_init_default;
        if (!pb_decode_from_bytes(d.payload.bytes, d.payload.size, &meshtastic_Waypoint_msg, &wp))
            return;
        uint32_t now = nowUtc();
        if (!wp.has_latitude_i || !wp.has_longitude_i || (wp.expire && now && wp.expire < now))
            return; // a deleted or expired waypoint
        Waypoint w;
        w.lat = wp.latitude_i * 1e-7;
        w.lon = wp.longitude_i * 1e-7;
        w.name = wp.name;
        w.note = wp.description;
        w.from = nodeName(p.from);
        w.epoch = now;
        w.time = localHHMM(now);
        app->receive_waypoint(w, chatFor(p.from, p.to, p.channel));
    } else if (d.portnum == meshtastic_PortNum_PRIVATE_APP && d.payload.size >= 4 &&
               std::memcmp(d.payload.bytes, MAGIC, 3) == 0 && p.to == ownNode) {
        uint8_t type = d.payload.bytes[3];
        if (type == PKT_INVITE && p.pki_encrypted && d.payload.size >= 5) {
            size_t len = d.payload.bytes[4];
            if (len == 0 || len > CHANNEL_NAME_MAX_BYTES || d.payload.size != 5 + len + 32)
                return;
            ChannelKey key;
            std::memcpy(key.data(), d.payload.bytes + 5 + len, key.size());
            app->receive_channel_invite(p.from, std::string((const char *)d.payload.bytes + 5, len), key);
        } else if (type == PKT_JOINED) {
            app->channel_joined(p.from);
        }
    }
}

void TFieldView::handleResponse(uint32_t from, uint32_t id, const meshtastic_RouteDiscovery &route)
{
    auto req = requests.findRequest(id);
    if (!app || req.type != ResponseHandler::TraceRouteRequest)
        return;
    uint32_t target = (uint32_t)(uintptr_t)req.cookie;
    std::string text = nodeName(ownNode);
    for (pb_size_t i = 0; i < route.route_count && i < 8; i++)
        text += " \xE2\x80\xBA " + nodeName(route.route[i]);
    text += " \xE2\x80\xBA " + nodeName(target);
    text += ", " + format_hops((int)route.route_count);
    if (route.snr_towards_count > 0) {
        char buf[32];
        double snr = route.snr_towards[route.snr_towards_count - 1] / 4.0;
        snprintf(buf, sizeof(buf), " \xC2\xB7 SNR %.1f dB", snr);
        std::string s = buf;
        if (!english())
            std::replace(s.begin(), s.end(), '.', ',');
        text += s;
    }
    app->traceroute_result(target, text);
    requests.removeRequest(id);
}

// The answer to "request position": the firmware answers with the position, or (no fix to share,
// or none on that channel) with a "no response" that only says the node is there. The position, if
// any, was just stored by updatePosition, right before this.
void TFieldView::handlePositionResponse(uint32_t from, uint32_t request_id, int32_t, float, bool)
{
    bool withPosition = lastPosFrom == from && lv_tick_get() - lastPosAt < 3000;
    if (app)
        app->position_received(from, withPosition);
    requests.removeRequest(request_id);
}

// A node answers with its position only on a channel that carries positions. T-Field leaves it off
// the main channel (so it is not public) and on in the team's: ask a teammate there. Position
// requests never travel PKI-encrypted, so the channel decides.
uint8_t TFieldView::positionChannelFor(uint32_t num) const
{
    if (app && teamChannelIndex >= 1 && teamChannelIndex < c_max_channels) {
        const std::vector<uint32_t> &team = app->settings().team;
        if (std::find(team.begin(), team.end(), num) != team.end())
            return (uint8_t)teamChannelIndex;
    }
    auto it = nodeDb.find(num);
    return it != nodeDb.end() ? it->second.channel : 0;
}

// ------------------------------------------------------- status and team lists
void TFieldView::publishOwnPosition(double lat, double lon, int32_t alt, uint32_t epoch, uint16_t acc,
                                    const Position *gps)
{
    havePos = true;
    ownLat = lat, ownLon = lon, ownAlt = alt;
    if (!app)
        return;
    Position p;
    if (gps)
        p = *gps;
    p.valid = true;
    p.lat = lat, p.lon = lon, p.alt = alt, p.acc_m = acc;
    app->set_position(p);
    TrackPoint t;
    t.lat = lat, t.lon = lon, t.alt = (float)alt, t.epoch = epoch ? epoch : nowUtc();
    app->add_track_point(t);
    teamDirty = true;
}

void TFieldView::pollLocalPosition(void)
{
    if (&localPosition == nullptr)
        return;
    // device-ui is compiled with the firmware's own generated mesh.pb.h: these are the fields of
    // the pinned firmware (one that went away would fail the build, not read garbage)
    uint32_t t = localPosition.time;
    int32_t lat = localPosition.latitude_i, lon = localPosition.longitude_i;
    if (!t || t == localPosTime || (lat == 0 && lon == 0))
        return;
    localPosTime = t;
    // the GPS reading behind this fix, for Settings › GPS & position: satellites in use (the
    // firmware only knows them with a fix), 2D/3D (GSA), GPS/DGPS (GGA) and DOP × 100
    Position gps;
    gps.sats = (uint8_t)std::min<uint32_t>(localPosition.sats_in_view, 255);
    gps.fix_type = (uint8_t)std::min<uint32_t>(localPosition.fix_type, 255);
    gps.fix_quality = (uint8_t)std::min<uint32_t>(localPosition.fix_quality, 255);
    gps.hdop = (uint16_t)std::min<uint32_t>(localPosition.HDOP, 65535);
    gps.pdop = (uint16_t)std::min<uint32_t>(localPosition.PDOP, 65535);
    if (gps.sats) // the header's "GPS 9" follows the live fix, not the last broadcast
        ownSats = gps.sats;
    publishOwnPosition(lat * 1e-7, lon * 1e-7, localPosition.altitude, t, 0, &gps);
}

void TFieldView::publishStatus(bool force)
{
    if (!app)
        return;
    // The screen starts before the firmware sets the time zone: until then localtime() is UTC
    // (hours off anywhere but UTC) and stayed on screen until the next minute. No zone yet: no clock.
    const char *tzEnv = getenv("TZ");
    std::string tz = tzEnv ? tzEnv : "";
    uint32_t now = (!tz.empty() || hasDevCfg) ? nowUtc() : 0;
    time_t t = now ? (time_t)now : time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    uint32_t minute = (uint32_t)(t / 60);
    std::string name = hasOwnUser ? ownUser.short_name : "";
    bool fix = havePos && (localPosTime ? now - localPosTime < 300 : true);
    if (!force && minute == lastStatusMinute && ownBattery == lastBattery && ownSats == lastSats && fix == lastFix &&
        name == lastName && tz == lastTz && (now != 0) == lastHadTime)
        return;
    lastStatusMinute = minute, lastBattery = ownBattery, lastSats = ownSats, lastFix = fix, lastName = name;
    lastTz = tz, lastHadTime = now != 0;

    Status s;
    s.epoch = now;
    s.hour = (uint8_t)lt.tm_hour;
    s.minute = (uint8_t)lt.tm_min;
    s.battery = ownBattery;
    s.sats = ownSats;
    s.gps_fix = fix;
    s.short_name = name;
    char id[12];
    snprintf(id, sizeof(id), "!%08x", (unsigned)ownNode);
    s.node_id = ownNode ? id : "";
    s.hw = hwName;
    s.firmware = fwVersion;
    s.restart_why = restartWhy;
    s.restart_epoch = restartEpoch;
    s.restart_count = restartCount;
    if (now && havePos) {
        DaylightInfo d = daylight_info(now, tzOffsetMin(t), ownLat, ownLon);
        if (d.valid) {
            s.sunrise = d.sunrise;
            s.sunset = d.sunset;
            s.daylight_min = d.minutes_left;
        }
    }
    app->set_status(s);
}

void TFieldView::publishTeam(void)
{
    uint32_t now = nowUtc();
    std::vector<TeamNode> team;
    team.reserve(nodeDb.size());
    for (auto &kv : nodeDb) {
        if (kv.first == ownNode || kv.first == 0)
            continue;
        const Node &n = kv.second;
        TeamNode t;
        t.num = kv.first;
        t.name = nodeName(kv.first);
        t.long_name = n.longName;
        t.color = nodeColor32(kv.first);
        t.role = roleWord(n.role);
        t.relay = isRelay(n.role);
        t.hw = hwModelName(n.hwModel);
        t.has_pki = n.hasKey;
        t.battery = n.battery;
        t.bat_age_s = n.batteryAt ? lv_tick_elaps(n.batteryAt) / 1000 : 0xffffffff;
        t.voltage = n.voltage;
        t.snr = n.snr;
        t.rssi = n.rssi;
        t.hops = n.hops;
        t.heard_ago_s = n.lastHeard && now > n.lastHeard ? now - n.lastHeard : (n.lastHeard ? 0 : 0xffffffff);
        t.stale = !n.lastHeard || t.heard_ago_s > secs_until_offline;
        if (n.hops == 0 && n.rssi != 0)
            t.signal = n.snr > 5 ? 4 : n.snr > 0 ? 3 : n.snr > -7 ? 2 : 1;
        else if (n.hops > 0)
            t.signal = 1;
        if (n.hasPos) {
            t.has_pos = true;
            t.lat = n.lat, t.lon = n.lon;
            t.acc_m = n.accuracy;
            t.pos_age_s = n.posTime && now > n.posTime ? now - n.posTime : 0;
            if (havePos) {
                t.dist_m = (int32_t)std::lround(haversine_m(ownLat, ownLon, n.lat, n.lon));
                t.bearing_deg = (int16_t)std::lround(bearing_deg(ownLat, ownLon, n.lat, n.lon));
                t.has_alt = n.alt != 0;
                t.alt_diff_m = n.alt - ownAlt;
            }
        }
        team.push_back(t);
    }
    // nearest first; without a position, the most recently heard
    std::sort(team.begin(), team.end(), [](const TeamNode &a, const TeamNode &b) {
        if ((a.dist_m >= 0) != (b.dist_m >= 0))
            return a.dist_m >= 0;
        if (a.dist_m >= 0)
            return a.dist_m < b.dist_m;
        return a.heard_ago_s < b.heard_ago_s;
    });
    app->set_team(team);
}

void TFieldView::screenSaving(bool enabled)
{
    if (enabled && app && uiStarted && !app->bluetooth_off_shown())
        app->lock(); // the screen went off: it comes back locked
    if (!enabled)
        publishStatus(true);
}

// ---------------------------------------------------------------- Bluetooth
void TFieldView::bluetoothOff(void)
{
    bluetoothPending = false;
    app->hide_splash();
    app->show_bluetooth_off();
    btCfg.enabled = false;
    state = MeshtasticView::eWaitingForReboot;
    expectReboot();
    controller->sendConfig(meshtastic_Config_BluetoothConfig{btCfg}, ownNode); // the firmware restarts
}

void TFieldView::task_handler(void)
{
    MeshtasticView::task_handler();
    BlackBox::ui(BlackBox::UI_TFIELD);
    if (!uiStarted)
        return;
    if (calibrateRequested) {
        calibrateRequested = false;
        calibrateTouch();
    }
#ifdef TFIELD_TONE_PREVIEW
    if (!previewTone.empty()) {
        // once the firmware has the tone and the sound on (the admin messages take a moment)
        bool ready = &moduleConfig && moduleConfig.external_notification.enabled &&
                     moduleConfig.external_notification.alert_message_buzzer &&
                     std::strncmp(rtttlConfig.ringtone, previewTone.c_str(), sizeof(rtttlConfig.ringtone)) == 0;
        if (ready || lv_tick_get() - previewAt > 2000) {
            if (ready && externalNotificationModule)
                externalNotificationModule->startNotification();
            previewTone.clear();
        }
    }
#endif
    uint32_t ms = lv_tick_get();
    if (ms - lastPoll >= 1000) {
        lastPoll = ms;
        pollLocalPosition();
        publishStatus(false);
        saveQuietEdit();
        // a direct message with no answer at all (no ack, no nak) after 90 s: "Sin confirmar",
        // as the message log stores it. A late answer can still turn it into "Entregado".
        for (auto &kv : sentText) {
            Sent &s = kv.second;
            if (s.direct && !s.late && ms - s.at > 90000) {
                s.late = true;
                app->set_message_status(s.msgId, "Sin confirmar");
            }
        }
        if (restartNeedsTime && nowUtc()) { // the restart, dated: now minus the time since it
            restartNeedsTime = false;
            restartEpoch = nowUtc() - std::min<uint32_t>(nowUtc(), ms / 1000);
            writeFlash(RESTART_FILE, std::to_string(restartEpoch) + " " + std::to_string(restartCount) + " " + restartWhy + "\n");
            publishStatus(true);
        }
        if (expectRebootAt && ms - expectRebootAt > 120000) { // it did not restart after all
            expectRebootAt = 0;
            persistentFS.remove(EXPECT_FILE);
        }
        if (kbdLightTries && keyboardLight(app->settings().kbd_light))
            kbdLightTries = 0;
        else if (kbdLightTries)
            kbdLightTries--;
        uint32_t now = (uint32_t)(ms / 1000);
        // the team: when something changed (at most once a second), and every minute for "5 min ago"
        if ((teamDirty && configComplete) || now - lastTeam >= 60) {
            teamDirty = false;
            lastTeam = now;
            publishTeam();
        }
    }
}

// ----------------------------------------------------------------------- input
void TFieldView::wrapInput(lv_indev_t *indev)
{
    if (!indev || indev == keypad || hwRead.count(indev))
        return;
    lv_indev_read_cb_t cb = lv_indev_get_read_cb(indev);
    if (!cb)
        return;
    hwRead[indev] = cb;
    lv_indev_set_read_cb(indev, readHardware);
}

void TFieldView::pushKey(uint32_t key, bool pressed)
{
    static uint32_t swallowed = 0;
    if (pressed) {
        if (displaydriver && displaydriver->isPowersaving()) {
            lv_display_trigger_activity(lv_display_get_default()); // the first key only wakes the screen
            swallowed = key;
            return;
        }
        if (app && app->handle_key(key)) {
            swallowed = key;
            if (!app->locked()) // a key the interface used keeps the screen on too (locked: no)
                lv_display_trigger_activity(lv_display_get_default());
            return;
        }
        swallowed = 0;
        keyQueue.push_back({key, true});
        lv_display_trigger_activity(lv_display_get_default());
    } else {
        if (key == swallowed) {
            swallowed = 0;
            return;
        }
        keyQueue.push_back({key, false});
    }
}

// Reads the hardware (keyboard, trackball) and hands its keys to the interface.
void TFieldView::readHardware(lv_indev_t *indev, lv_indev_data_t *data)
{
    TFieldView *v = gui;
    BlackBox::ui(lv_indev_get_type(indev) == LV_INDEV_TYPE_ENCODER ? BlackBox::UI_INPUT : BlackBox::UI_KEYS);
    auto it = v->hwRead.find(indev);
    lv_indev_data_t raw;
    std::memset(&raw, 0, sizeof(raw));
    raw.state = LV_INDEV_STATE_RELEASED;
    if (it != v->hwRead.end())
        it->second(indev, &raw);
    BlackBox::ui(BlackBox::UI_KEY_DONE);
    auto &st = v->hwState[indev]; // key held, pressed
    if (lv_indev_get_type(indev) == LV_INDEV_TYPE_ENCODER) {
        // trackball: up/down move between items, left/right change a value, click is Enter
        for (int i = 0; i < std::abs((int)raw.enc_diff) && i < 4; i++) {
            uint32_t k = raw.enc_diff < 0 ? LV_KEY_UP : LV_KEY_DOWN;
            v->pushKey(k, true);
            v->pushKey(k, false);
        }
        if (raw.state == LV_INDEV_STATE_PRESSED && raw.key == LV_KEY_ENTER) {
            if (!st.second) {
                BlackBox::ui(BlackBox::UI_HOLD);
                if (v->app)
                    v->app->trackball_hold(true); // held for a second: lock or unlock
                v->pushKey(LV_KEY_ENTER, true), st = {LV_KEY_ENTER, true};
            }
        } else if (raw.state == LV_INDEV_STATE_PRESSED && (raw.key == LV_KEY_UP || raw.key == LV_KEY_DOWN)) {
            uint32_t k = raw.key == LV_KEY_DOWN ? LV_KEY_LEFT : LV_KEY_RIGHT; // the driver sends left as "down"
            v->pushKey(k, true);
            v->pushKey(k, false);
        } else if (st.second && st.first == LV_KEY_ENTER && raw.state == LV_INDEV_STATE_RELEASED) {
            v->pushKey(LV_KEY_ENTER, false);
            if (v->app)
                v->app->trackball_hold(false);
            st = {0, false};
        }
        data->enc_diff = 0;
    } else {
        if (raw.state == LV_INDEV_STATE_PRESSED && raw.key) {
            if (!st.second || st.first != raw.key) {
                if (st.second)
                    v->pushKey(st.first, false);
                v->pushKey(raw.key, true);
                st = {raw.key, true};
            }
        } else if (st.second) {
            v->pushKey(st.first, false);
            st = {0, false};
        }
    }
    data->state = LV_INDEV_STATE_RELEASED;
    data->key = 0;
    BlackBox::ui(BlackBox::UI_LVGL); // read from an LVGL timer
}

// The touch screen: while locked a touch does nothing (nor wakes the screen).
void TFieldView::readTouch(lv_indev_t *indev, lv_indev_data_t *data)
{
    TFieldView *v = gui;
    auto it = v->touchRead.find(indev);
    if (it != v->touchRead.end())
        it->second(indev, data);
    if (v->app && v->app->locked())
        data->state = LV_INDEV_STATE_RELEASED;
}

// The keypad LVGL listens to: the keys the interface did not use.
void TFieldView::readKeys(lv_indev_t *, lv_indev_data_t *data)
{
    TFieldView *v = gui;
    if (!v->keyQueue.empty()) {
        KeyEvent ev = v->keyQueue.front();
        v->keyQueue.erase(v->keyQueue.begin());
        if (ev.pressed)
            v->curKey = ev.key, v->curPressed = true;
        else if (ev.key == v->curKey)
            v->curPressed = false;
    }
    data->key = v->curKey;
    data->state = v->curPressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = !v->keyQueue.empty();
}

// ----------------------------------------------------------------------- files
bool TFieldView::readFlash(const char *path, std::string &out)
{
    File f = persistentFS.open(path, "r");
    if (!f)
        return false;
    out.clear();
    char buf[256];
    size_t n;
    while ((n = f.read((uint8_t *)buf, sizeof(buf))) > 0)
        out.append(buf, n);
    f.close();
    return true;
}

bool TFieldView::writeFlash(const char *path, const std::string &content)
{
    persistentFS.mkdir("/tfield");
    File f = persistentFS.open(path, "w");
    if (!f)
        return false;
    bool ok = f.write((const uint8_t *)content.data(), content.size()) == content.size();
    f.close();
    return ok;
}

// The card is looked for only at startup: without one, each try blocked the screen 1-2 s
// (the T-Deck has no card-detect pin), every minute while recording a track.
bool TFieldView::sdReady(void)
{
    return storage && sdMounted;
}

#endif
