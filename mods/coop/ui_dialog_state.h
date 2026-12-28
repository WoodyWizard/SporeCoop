// F9 and automatic vote prompts share the same reusable dialog.
#pragma once

namespace coop_ui {

struct DialogState {
    void (*reset_name)();
    bool open = false;
    bool vote_auto = false;
    bool raise = true;
    bool name_pending = false;

    // An explicit request unmasks the address unless streamer mode is enabled.
    // A vote arriving in an already open dialog preserves the user's choice.
    bool request(bool on, bool vote = false)
    {
        if (!vote || !open)
            vote_auto = vote && on;
        if (on == open)
            return false;
        open = on;
        name_pending = on;
        if (on)
            raise = true;
        return true;
    }

    // Only the outside-frame refresh may call ITextEdit. A stage re-raise or
    // a periodic refresh must preserve any typing since the dialog opened.
    void refresh_name()
    {
        if (!name_pending)
            return;
        name_pending = false;
        reset_name();
    }
};

} // namespace coop_ui
