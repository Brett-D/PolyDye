// Internal types of the klipperlink core: parameter encodings, command flags, the handler type, the dispatch
// table entries and the framing constants. kl_generated.h includes this header and the generated tables use it.
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#ifndef KL_TYPES_H
#define KL_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// How one message parameter is encoded on the wire. Stored as uint8_t in a message's ptypes[] array.
// Every integer kind is one VLQ; the width only documents the intended range.
enum {
    KL_PARAM_U32 = 1,   // %u
    KL_PARAM_I32,       // %i
    KL_PARAM_U16,       // %hu
    KL_PARAM_I16,       // %hi
    KL_PARAM_BYTE,      // %c
    KL_PARAM_STRING,    // %s: length byte + bytes, responses only (truncated to fit)
    KL_PARAM_BUFFER,    // %.*s and %*s: length byte + bytes, responses only (never truncated)
};

// kl_command_t.flags bits.
#define KL_FLAG_IN_SHUTDOWN 0x01u   // the command also runs while the MCU is shut down

// A command handler. args[0 .. nparams-1] hold the decoded parameters; KL_MAX_COMMAND_PARAMS entries are valid.
typedef void (*kl_handler_fn)(const uint32_t *args);

// One response table entry (kl_responses[]).
typedef struct {
    uint8_t id;                 // message id
    uint8_t nparams;            // number of parameters in the format
    const uint8_t *ptypes;      // nparams KL_PARAM_* codes in format order (NULL when nparams is 0)
} kl_response_t;

// One command table entry (kl_commands[]).
typedef struct {
    uint8_t id;                 // message id
    uint8_t flags;              // KL_FLAG_* bits
    uint8_t nparams;            // number of (integer) parameters in the format
    const uint8_t *ptypes;      // nparams KL_PARAM_* codes in format order (NULL when nparams is 0)
    kl_handler_fn handler;      // called with the decoded parameters
} kl_command_t;

// Message block framing (both directions): <len><0x10|seq><content><crc hi><crc lo><0x7E>.
#define KL_FRAME_MIN_LEN     5u      // header + trailer, empty content (ACK / NAK)
#define KL_FRAME_MAX_LEN     64u
#define KL_FRAME_HEADER_LEN  2u      // length byte + sequence byte
#define KL_FRAME_TRAILER_LEN 3u      // CRC (2) + sync
#define KL_FRAME_MAX_CONTENT (KL_FRAME_MAX_LEN - KL_FRAME_HEADER_LEN - KL_FRAME_TRAILER_LEN)
#define KL_FRAME_SEQ_MASK    0x0Fu   // sequence number bits of the sequence byte
#define KL_FRAME_SEQ_HIGH    0x10u   // the sequence byte's fixed high nibble
#define KL_FRAME_SYNC        0x7Eu

#ifdef __cplusplus
}
#endif

#endif // KL_TYPES_H
