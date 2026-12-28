#pragma once

#include "ipc.h"
#include "types.h"

// log lines, all limited
void log_time(const char *tag);
void log_packet(const char *tag, const u8 *data, s32 size, s32 max);
void events_host_command(const u8 *cmd, u32 size);
void events_from_chip(const u8 *event, s32 size);
void events_acl_from_chip(const u8 *packet, s32 size);
void events_tick(void);
#ifdef PRO2VWII_VC
void events_vc_request(const ipcmessage *msg);
#endif
