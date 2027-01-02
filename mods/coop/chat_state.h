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

enum class SystemEvent : uint8_t {
    None = 0,
    HostingPort,
    PlayerJoined,
    PlayerLeft,
    JoiningAddr,
    JoiningMasked,
    Disconnected,
    OutfitOwnTribe,
    OutfitSharedTribe,
    UpdatedDesign,
    CompatNotice,
};

struct ChatMessage {
    std::string text;
    uint32_t color = 0;
    uint8_t sender = 0xFF;
    double timestamp = 0.0;
    MessageType type = MessageType::System;
    SystemEvent sys_event = SystemEvent::None;
    std::string sys_arg;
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
    bool push(const std::string& text, uint32_t color, uint8_t sender, double now, MessageType type,
              SystemEvent sys_event = SystemEvent::None, const std::string& sys_arg = {})
    {
        if (type == MessageType::System) {
            const std::string dedup_key =
                sys_event != SystemEvent::None
                    ? (std::string("#ev:") + std::to_string((int)sys_event) + ":" + sys_arg)
                    : text;
            recent_system.erase(
                std::remove_if(recent_system.begin(), recent_system.end(),
                               [now](const auto& e) { return now - e.second >= kSystemDedupWindow || now < e.second; }),
                recent_system.end());
            for (const auto& e : recent_system) {
                if (e.first == dedup_key)
                    return false;
            }
            if (recent_system.size() >= kRecentSystemCap)
                recent_system.erase(recent_system.begin());
            recent_system.emplace_back(dedup_key, now);
        }

        messages.push_back(ChatMessage{text, color, sender, now, type, sys_event, sys_arg});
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

// Revision-keyed cache of wrapped UI chat lines, rebuilt only when ChatState::revision, wrap mode, or language changes.
struct ChatWrapCache {
    struct Line {
        std::string text;
        uint32_t color = 0;
    };

    uint64_t cached_revision = 0;
    bool cached_layout_fix = false;
    int cached_lang = -1;
    uint32_t rebuilds = 0;
    std::vector<Line> lines;

    void reset()
    {
        cached_revision = 0;
        cached_lang = -1;
        lines.clear();
    }

    template <class TextFn, class WrapFn>
    const std::vector<Line>& sync_localized(uint64_t revision, bool layout_fix, int lang_id,
                                            const std::deque<ChatMessage>& msgs, uint32_t default_color,
                                            TextFn&& text_fn, WrapFn&& wrap_fn)
    {
        if (cached_revision == revision && cached_layout_fix == layout_fix && cached_lang == lang_id)
            return lines;
        lines.clear();
        for (const auto& m : msgs) {
            auto wrapped = wrap_fn(text_fn(m));
            uint32_t col = m.color ? m.color : default_color;
            for (auto& w : wrapped)
                lines.push_back(Line{std::move(w), col});
        }
        cached_revision = revision;
        cached_layout_fix = layout_fix;
        cached_lang = lang_id;
        rebuilds++;
        return lines;
    }

    template <class WrapFn>
    const std::vector<Line>& sync(uint64_t revision, bool layout_fix, const std::deque<ChatMessage>& msgs,
                                  uint32_t default_color, WrapFn&& wrap_fn)
    {
        return sync_localized(revision, layout_fix, 0, msgs, default_color,
                              [](const ChatMessage& m) -> const std::string& { return m.text; },
                              std::forward<WrapFn>(wrap_fn));
    }
};
