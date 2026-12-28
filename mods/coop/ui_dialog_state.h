// F9 and automatic vote prompts share the same reusable dialog.
#pragma once

namespace coop_ui {

struct DialogState {
    void (*reset_name)();
    bool open = false;
    bool vote_auto = false;
    bool raise = true;

    // An explicit request unmasks the address unless streamer mode is enabled.
    // A vote arriving in an already open dialog preserves the user's choice.
    bool request(bool on, bool vote = false)
    {
        if (!vote || !open)
            vote_auto = vote && on;
        if (on == open)
            return false;
        open = on;
        if (on) {
            raise = true;
            reset_name();
        }
        return true;
    }
};

} // namespace coop_ui
