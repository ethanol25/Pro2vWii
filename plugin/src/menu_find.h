#pragma once

#include <cstdint>

// places in the menu's code, same in every region
enum MenuPlace {
    MENU_NO_TV_MODE,
    MENU_SET_SCREEN,
    MENU_LEAVE,
    MENU_LAUNCH,
    MENU_CHECK_TV,
    MENU_ASK,
    MENU_SELECT,
    MENU_GAMEPAD_ONLY,
    MENU_HDMI_ERROR,
    MENU_HAI_ERROR,
    // pro hand speed
    MENU_HAND,
    MENU_HAND_HOME,
    MENU_PLACES
};

// words from code, -1 = not there, -2 = more than once
void FindMenuPlaces(const uint32_t *code, uint32_t words, int32_t found[MENU_PLACES]);
