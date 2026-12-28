#ifndef PRO2VWII_BLOOPAIR_COMPAT_H
#define PRO2VWII_BLOOPAIR_COMPAT_H

#include <bloopair/controllers/common.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

bool bloopair_compat_decode_xbox_series(const uint8_t *packet,
                                       size_t packet_size,
                                       BloopairReportBuffer *output);

// pro buttons per XBOX_ button, from bloopair's conf
#define BLOOPAIR_XBOX_BUTTONS 18
void bloopair_compat_remap(const BloopairReportBuffer *input,
                           const uint32_t map[BLOOPAIR_XBOX_BUTTONS],
                           BloopairReportBuffer *output);

void bloopair_compat_map_classic(const BloopairReportBuffer *input,
                                uint16_t *buttons, uint8_t axes[4]);

#endif
