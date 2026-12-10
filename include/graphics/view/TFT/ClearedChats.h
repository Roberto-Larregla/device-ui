#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>

/**
 * Deleted chats as T-Field keeps them, besides the mark in the message log (that one is written
 * by a separate task a moment later, and a log entry it cannot read hides it).
 *
 * Per chat ("ch:0", "node:123"): the time (UTC) of the newest message it had when it was deleted.
 * When the log is loaded again, its messages up to that time stay deleted. The log is in order, so
 * a message without a time (the clock was not set) counts as older until a newer one came.
 */
class ClearedChats
{
  public:
    static constexpr uint32_t BROADCAST = 0xffffffff;
    static constexpr size_t MAX = 64; // marks kept (the oldest go first)

    // Which chat a message belongs to: a direct chat by the other node, a channel by its index
    static std::string key(uint32_t own, uint32_t from, uint32_t to, uint8_t ch)
    {
        if (to == own && from != own)
            return "node:" + std::to_string(from);
        if (from == own && to != BROADCAST)
            return "node:" + std::to_string(to);
        return "ch:" + std::to_string(ch);
    }

    // a message of that chat, received, sent or loaded (epoch 0: no time)
    void note(const std::string &chat, uint32_t epoch)
    {
        if (!epoch)
            return;
        uint32_t &t = newest[chat];
        t = std::max(t, epoch);
    }

    // the chat was deleted now (now: UTC, 0 if the clock is not set). Everything it had (up to
    // its newest message) and, with the clock set, up to a second ago: what arrives later, even
    // in this same second, is kept. false: no time known at all (only the log's mark is left).
    bool clear(const std::string &chat, uint32_t now)
    {
        auto it = newest.find(chat);
        uint32_t mark = std::max<uint32_t>(it != newest.end() ? it->second : 0, now ? now - 1 : 0);
        passed.erase(chat);
        if (!mark)
            return false;
        uint32_t &m = marks[chat];
        m = std::max(m, mark);
        while (marks.size() > MAX) {
            auto oldest = marks.begin();
            for (auto i = marks.begin(); i != marks.end(); ++i)
                if (i->second < oldest->second)
                    oldest = i;
            marks.erase(oldest);
        }
        return true;
    }

    // a stored message of a deleted chat (loading the log, in order)
    bool deleted(const std::string &chat, uint32_t epoch)
    {
        auto it = marks.find(chat);
        if (it == marks.end())
            return false;
        if (epoch > it->second) {
            passed.insert(chat);
            return false;
        }
        return epoch || !passed.count(chat);
    }

    // "<chat> <utc>" per line
    std::string text(void) const
    {
        std::string t;
        for (auto &kv : marks)
            t += kv.first + " " + std::to_string(kv.second) + "\n";
        return t;
    }

    void load(const std::string &text)
    {
        size_t pos = 0;
        while (pos < text.size()) {
            size_t nl = text.find('\n', pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            size_t sp = line.rfind(' ');
            if (sp != std::string::npos && sp > 0)
                if (uint32_t t = (uint32_t)std::strtoul(line.c_str() + sp + 1, nullptr, 10))
                    marks[line.substr(0, sp)] = t;
            pos = nl == std::string::npos ? text.size() : nl + 1;
        }
    }

    size_t size(void) const { return marks.size(); }

  private:
    std::map<std::string, uint32_t> marks;  // deleted chats
    std::map<std::string, uint32_t> newest; // newest message time seen per chat
    std::set<std::string> passed;           // while loading: a message newer than the mark came
};
