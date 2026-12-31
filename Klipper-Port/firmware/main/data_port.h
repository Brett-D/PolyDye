// Data port (USB port 1): uploads ink passes into the pass store.
//
// Frames, in both directions (integers little-endian):
//   "PD" | type u8 | seq u8 | length u32 | payload[length] | crc32 u32
// The CRC is zlib's CRC-32 over type, seq, length and payload. Every request gets one reply with the same seq:
// type 0x80 (OK) or 0xFF (error), both with a JSON payload. Requests:
//   0x01 HELLO   -> {"protocol":2,"firmware":...,"nozdata_size":42,"cart":"color"|"black","passes":N,"free":B,
//                    "partition":"ota_0","app_state":"valid"|"pending"|"unknown","rolled_back":null|"<version>"}
//   0x10 PUT     layer u16, pass u16, cart u8, flags u8, columns u16, then columns * 42 bytes of nozzle data
//   0x11 DELETE  layer u16, pass u16
//   0x12 CLEAR
//   0x13 LIST    -> {"passes":[[layer,pass,columns,cart,flags],...]}
// Firmware update (see fw_update.h); refused while Klipper is using the board:
//   0x20 FW_BEGIN   size u32, sha256[32] of the image  -> {"partition":"ota_1"}
//   0x21 FW_DATA    offset u32, then up to 4096 image bytes, in order
//   0x22 FW_END     -> {"version":...}: the image is checked and selected for the next boot
//   0x23 FW_ABORT
//   0x24 FW_CONFIRM -> {"app_state":"valid"}: keeps a "pending" image (otherwise it rolls back)
//   0x25 REBOOT     replies, waits up to 2 s for the host to close the port, leaves USB cleanly, restarts the board
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include "esp_err.h"

#define DATA_PORT_PROTOCOL 2

esp_err_t data_port_start(void);
