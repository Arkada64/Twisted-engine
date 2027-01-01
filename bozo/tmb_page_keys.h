// The keyboard keys an open ONLINE / LAN page (or match chat input) reads as buttons, apart from typed text.
#pragma once

#include <SDL3/SDL_keycode.h>

namespace tmb::page_keys
{
    enum class Action
    {
        None,
        Backspace,
        Up,
        Down,
        Left,
        Right,
        Ok,
        Back
    };

    // Backspace deletes with key repeat too. The other keys are single presses; Enter (main or keypad) with Alt does
    // not confirm, so window shortcuts such as Alt+Enter stay usable.
    inline Action pageKeyAction(SDL_Keycode key, SDL_Keymod mod, bool repeat)
    {
        if (key == SDLK_BACKSPACE)
            return Action::Backspace;
        if (repeat)
            return Action::None;
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER)
            return (mod & SDL_KMOD_ALT) != 0 ? Action::None : Action::Ok;
        switch (key)
        {
        case SDLK_UP:
            return Action::Up;
        case SDLK_DOWN:
            return Action::Down;
        case SDLK_LEFT:
            return Action::Left;
        case SDLK_RIGHT:
            return Action::Right;
        case SDLK_ESCAPE:
            return Action::Back;
        default:
            return Action::None;
        }
    }
}
