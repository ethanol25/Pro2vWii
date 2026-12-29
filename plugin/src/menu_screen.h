#pragma once

#include <cstdint>

// same numbers as the menu's own screen types
enum {
    SCREEN_ASK = 0,
    SCREEN_TV = 1,
    SCREEN_GAMEPAD = 2,
    SCREEN_BOTH = 3,
    SCREEN_COUNT,
};

extern int32_t gScreen;

// pro hand, false = nintendo's speed
extern bool gFastHand;
void SetFastHand(bool fast);

// buttons held on any pro pad, dialog_pad.cpp
uint32_t HeldProButtons();

bool InWiiUMenu();

void MenuScreenInit();
void MenuScreenStart();
void MenuScreenFind(const void *frame);
void MenuScreenEnd();
