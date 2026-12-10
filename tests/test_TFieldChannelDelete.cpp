// A deleted channel chat must stay deleted after a restart, also with a busy public channel
// whose log has rotated many times.
#include "PortduinoFS.h"
#include "util/AsyncMessageLog.h"
#include "util/LogRotate.h"
#include <doctest/doctest.h>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <map>
#include <string>
#include <vector>

namespace
{
constexpr uint32_t OWN = 0x11112222, BCAST = 0xffffffff;

struct Restored {
    std::map<std::string, std::vector<std::string>> chats;
};

std::string chatOf(uint32_t from, uint32_t to, uint8_t ch)
{
    if (to == OWN && from != OWN)
        return "node:" + std::to_string(from);
    if (from == OWN && to != BCAST)
        return "node:" + std::to_string(to);
    return "ch:" + std::to_string(ch);
}

Restored restore(const char *dir)
{
    LogRotate log(PortduinoFS, dir, sizeof(LogMessage));
    log.init();
    Restored r;
    LogMessageEnv m;
    while (log.readNext(m)) {
        std::string chat = chatOf(m.from, m.to, m.ch);
        if (m.trashFlag)
            r.chats.erase(chat);
        else
            r.chats[chat].push_back(std::string((const char *)m.bytes, m._size));
    }
    return r;
}

std::unique_ptr<LogMessageEnv> text(uint32_t from, uint32_t to, uint8_t ch, const std::string &t)
{
    return std::make_unique<LogMessageEnv>(from, to, ch, 1765400000, LogMessage::eDefault, false, (uint32_t)t.size(),
                                           (const uint8_t *)t.data());
}

std::string tempRoot()
{
    char tmpl[] = "/tmp/tfield-chdel-XXXXXX";
    return mkdtemp(tmpl);
}
} // namespace

TEST_CASE("T-Field: a deleted public channel stays deleted after a restart, however busy")
{
    for (int count : {20, 400, 3000}) {
        CAPTURE(count);
        std::string root = tempRoot();
        portduinoVFS->mountpoint(root.c_str());
        {
            LogRotate log(PortduinoFS, "/messages", sizeof(LogMessage));
            log.init();
            AsyncMessageLog alog(log);
            alog.start();
            for (int i = 0; i < count; i++) {
                std::string t = "LongFast message number " + std::to_string(i) + " with some text to fill";
                REQUIRE(alog.append(text(1000 + i % 37, BCAST, 0, t)));
                if (i % 50 == 0) // one of ours, still waiting for an answer
                    REQUIRE(alog.append(text(OWN, BCAST, 0, "mine " + std::to_string(i)), 100 + i, 60000));
                if (i % 97 == 0)
                    REQUIRE(alog.append(text(4242, OWN, 0, "direct " + std::to_string(i))));
            }
            REQUIRE(alog.remove(OWN, UINT32_MAX, 0));
            REQUIRE(alog.prepareShutdown(20000));
        }
        Restored r = restore("/messages");
        CHECK(r.chats.count("ch:0") == 0);
        CHECK(r.chats.count("node:4242") == 1);
    }
}

TEST_CASE("T-Field: a full-size (233-byte) message does not hide a later deletion from the restore")
{
    std::string root = tempRoot();
    portduinoVFS->mountpoint(root.c_str());
    {
        LogRotate log(PortduinoFS, "/messages", sizeof(LogMessage));
        log.init();
        AsyncMessageLog alog(log);
        alog.start();
        for (int i = 0; i < 5; i++)
            REQUIRE(alog.append(text(1000 + i, BCAST, 0, "old " + std::to_string(i))));
        REQUIRE(alog.append(text(2000, BCAST, 0, std::string(233, 'x')))); // the largest Meshtastic payload
        std::this_thread::sleep_for(std::chrono::milliseconds(300)); // all written before the deletion
        REQUIRE(alog.remove(OWN, UINT32_MAX, 0));
        REQUIRE(alog.append(text(3000, BCAST, 0, "after")));
        REQUIRE(alog.prepareShutdown(5000));
    }
    Restored r = restore("/messages");
    REQUIRE(r.chats.count("ch:0") == 1);
    CHECK(r.chats["ch:0"].size() == 1);
    CHECK(r.chats["ch:0"][0] == "after");
}

// ------------------------------------------------------- T-Field's own deletion marks
#include "graphics/view/TFT/ClearedChats.h"

TEST_CASE("T-Field: deletion marks keep a chat deleted even when the log lost its own mark")
{
    constexpr uint32_t T0 = 1765400000;
    ClearedChats live;
    // LongFast had messages, then was deleted at T0+100
    live.note(ClearedChats::key(OWN, 1001, BCAST, 0), T0 + 10);
    live.note(ClearedChats::key(OWN, 1002, BCAST, 0), T0 + 50);
    REQUIRE(live.clear("ch:0", T0 + 100));
    // a direct chat with 4242 deleted without the clock set: its newest message is the mark
    live.note(ClearedChats::key(OWN, 4242, OWN, 0), T0 + 20);
    REQUIRE(live.clear("node:4242", 0));
    // nothing known at all: no mark
    CHECK_FALSE(live.clear("ch:3", 0));

    // after a restart (marks loaded from the file), the log is read in order, without its marks
    ClearedChats boot;
    boot.load(live.text());
    CHECK(boot.size() == 2);
    CHECK(boot.deleted("ch:0", T0 + 10));
    CHECK(boot.deleted("ch:0", 0));         // no time, before any newer one: deleted
    CHECK(boot.deleted("ch:0", T0 + 99));   // the same second as the deletion, before it
    CHECK_FALSE(boot.deleted("ch:0", T0 + 100)); // arrived after the deletion
    CHECK_FALSE(boot.deleted("ch:0", 0));   // no time, after a newer one: kept
    CHECK(boot.deleted("node:4242", T0 + 20));
    CHECK_FALSE(boot.deleted("node:4242", T0 + 21));
    CHECK_FALSE(boot.deleted("ch:1", T0)); // never deleted
    // keys: a direct chat is the other node, both ways; a channel, its index
    CHECK(ClearedChats::key(OWN, OWN, 77, 0) == "node:77");
    CHECK(ClearedChats::key(OWN, 77, OWN, 0) == "node:77");
    CHECK(ClearedChats::key(OWN, 77, BCAST, 2) == "ch:2");
    CHECK(ClearedChats::key(OWN, OWN, BCAST, 2) == "ch:2");
}

TEST_CASE("T-Field: deletion marks are bounded and a later deletion moves the mark forward")
{
    ClearedChats c;
    for (uint32_t i = 0; i < ClearedChats::MAX + 10; i++)
        c.clear("node:" + std::to_string(i), 1765400000 + i);
    CHECK(c.size() == ClearedChats::MAX);
    ClearedChats b;
    b.load(c.text());
    CHECK_FALSE(b.deleted("node:0", 1765400000)); // the oldest went
    CHECK(b.deleted("node:" + std::to_string(ClearedChats::MAX + 9), 1765400000));
    c.clear("ch:0", 1765400000);
    c.clear("ch:0", 1765409000);
    ClearedChats d;
    d.load(c.text());
    CHECK(d.deleted("ch:0", 1765408000));
}
