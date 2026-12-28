#pragma once

#include "ipc.h"
#include "types.h"

void pad_usb_init(void);
// one of our messages, and it came back
bool pad_usb_owns(const void *message);
void pad_usb_reply(const void *message);
// a command of the wii on its way to the chip
void pad_usb_watch_command(ipcmessage *request, ioctlv *vectors);
// every 10 ms, also starts the pad search
void pad_usb_try_start(void);
#ifdef PRO2VWII_VC
bool pad_usb_started(void);
bool pad_usb_start_wanted(void);
u16 pad_usb_quiet_ticks(void);
#endif
