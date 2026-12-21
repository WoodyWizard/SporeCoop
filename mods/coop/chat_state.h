#pragma once
// Unified lobby chat history, reset-safe system-event deduplication, and revision-cached UI wrap (BUG-2002).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

enum class MessageType : uint8_t {
    System = 0,
    Player = 1,
};

struct ChatMessage {
    std::string text;
    uint32_t color = 0;
    uint8_t sender = 0xFF;
    double timestamp = 0.0;
    MessageType type = MessageType::System;
};

struct ChatState {
    static constexpr size_t kMaxMessages = 50;
    static constexpr size_t kRecentSystemCap = 16;
    static constexpr double kSystemDedupWindow = 2.5; // BUG-1691: suppress duplicate system notices within 2.5 s

    std::deque<ChatMessage> messages;
    std::vector<std::pair<std::string, double>> recent_system;
    uint64_t revision = 1; // starts at 1 so a default-constructed cache (rev 0) always syncs once

    // Push a message into history. Duplicate MessageType::System events within kSystemDedupWindow are suppressed;
    // MessageType::Player messages are never suppressed by system deduplication.
    bool push(const std::string& text, uint32_t color, uint8_t sender, double now, MessageType type)
    {
        if (type == MessageType::System) {
            recent_system.erase(
                std::remove_if(recent_system.begin(), recent_system.end(),
                               [now](const auto& e) { return now - e.second >= kSystemDedupWindow || now < e.second; }),
                recent_system.end());
            for (const auto& e : recent_system) {
                if (e.first == text)
                    return false;
            }
            if (recent_system.size() >= kRecentSystemCap)
                recent_system.erase(recent_system.begin());
            recent_system.emplace_back(text, now);
        }

        messages.push_back(ChatMessage{text, color, sender, now, type});
        while (messages.size() > kMaxMessages)
            messages.pop_front();
        revision++;
        return true;
    }

    // Clear both chat history and system deduplication state (called on lobby reset / new session).
    void reset()
    {
        messages.clear();
        recent_system.clear();
        revision++;
    }

    bool empty() const { return messages.empty(); }
    size_t size() const { return messages.size(); }
};

// Revision-keyed cache of wrapped UI chat lines, rebuilt only when ChatState::revision or wrap mode changes.
struct ChatWrapCache {
    struct Line {
        std::string text;
        uint32_t color = 0;
    };

    uint64_t cached_revision = 0;
    bool cached_layout_fix = false;
    uint32_t rebuilds = 0;
    std::vector<Line> lines;

    void reset()
    {
        cached_revision = 0;
        lines.clear();
    }

    template <class WrapFn>
    const std::vector<Line>& sync(uint64_t revision, bool layout_fix, const std::deque<ChatMessage>& msgs,
                                  uint32_t default_color, WrapFn&& wrap_fn)
    {
        if (cached_revision == revision && cached_layout_fix == layout_fix)
            return lines;
        lines.clear();
        for (const auto& m : msgs) {
            auto wrapped = wrap_fn(m.text);
            uint32_t col = m.color ? m.color : default_color;
            for (auto& w : wrapped)
                lines.push_back(Line{std::move(w), col});
        }
        cached_revision = revision;
        cached_layout_fix = layout_fix;
        rebuilds++;
        return lines;
    }
};
