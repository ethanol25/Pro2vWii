#pragma once

#include "types.h"

// virtual console only
void vc_tick(void);
// for the log, returns the count before
u16 vc_count_event(void);
void vc_count_message(void);
// ios starts since the launch
u32 vc_boots(void);
// are nintendo's two reads out
bool usb_event_read_out(void);
bool usb_acl_read_out(void);
