#pragma once

#include "bloopair_compat.h"
#include "types.h"

// remotes the wii knows, once at the first connection
void files_load_pairings(void);
bool files_sensor_bar_on_top(void);
// false = classic controller
bool files_classic_pro(void);
// keys, layouts and pads from the plugin
void files_load_pads(void);
bool files_button_map(const u8 *address, u32 map[BLOOPAIR_XBOX_BUTTONS]);

#ifdef PRO2VWII_VC
// nand work runs in a thread
void files_start(void);
void files_ask_read(void);
void files_ask_log(void);
bool files_ready(void);
#endif
