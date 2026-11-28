/* websocket_proto.h — the WebSocket protocol (RFC 6455) without any I/O: the
 * HTTP upgrade, frame encoding and an incremental frame reader. Used by
 * websocket.c and by the tests' echo server.
 */

#ifndef WEBSOCKET_PROTO_H
#define WEBSOCKET_PROTO_H

#include "net_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net_url.h"

NET_INTERNAL void websocket_sha1(const void *data, size_t len, uint8_t out[20]);
// out needs 4 * ((len + 2) / 3) + 1 bytes; it is NUL-terminated. Returns the
// length without the NUL.
NET_INTERNAL size_t websocket_base64_encode(const uint8_t *in, size_t len,
                                            char *out);

// Sec-WebSocket-Key from 16 random bytes.
NET_INTERNAL void websocket_make_key(const uint8_t random[16], char key[25]);
// The Sec-WebSocket-Accept a server must answer for key.
NET_INTERNAL void websocket_accept_key(const char *key, char accept[29]);

// The client's upgrade request. headers ("Name: value") and protocols are
// NULL-terminated and may be NULL. Returns the length, or -1 if it doesn't
// fit or a header contains a line break.
NET_INTERNAL int websocket_build_request(char *out, size_t cap,
                                         const net_url *u, const char *key,
                                         const char *const *headers,
                                         const char *const *protocols);

// The server's answer to the upgrade request; pointers are into buf.
typedef struct {
   size_t consumed; // the HTTP response's length (frames may follow it)
   int status;      // also set when refused, 0 if not an HTTP response
   const char *reason;
   size_t reason_len;
   const char *headers; // the header lines, each ending in CRLF
   size_t headers_len;
   const char *protocol; // Sec-WebSocket-Protocol, NULL if none
   size_t protocol_len;
} websocket_answer;

// Checks the server's answer to the upgrade request. protocols are the ones
// offered (NULL-terminated, may be NULL); the server may pick one of them or
// none. 1: accepted. 0: not complete yet. -1: refused, with the reason in
// err.
NET_INTERNAL int websocket_parse_response(const char *buf, size_t len,
                                          const char *key,
                                          const char *const *protocols,
                                          websocket_answer *a, char *err,
                                          size_t err_cap);

enum {
   WEBSOCKET_OP_CONT = 0x0,
   WEBSOCKET_OP_TEXT = 0x1,
   WEBSOCKET_OP_BINARY = 0x2,
   WEBSOCKET_OP_CLOSE = 0x8,
   WEBSOCKET_OP_PING = 0x9,
   WEBSOCKET_OP_PONG = 0xA,
};

#define WEBSOCKET_FRAME_HEADER_MAX 14

// Writes one final frame to out, which needs len + WEBSOCKET_FRAME_HEADER_MAX
// bytes. Clients pass a mask; servers pass NULL. Returns the frame's length.
NET_INTERNAL size_t websocket_frame_encode(uint8_t *out, int opcode,
                                           const void *payload, size_t len,
                                           const uint8_t mask[4]);
// The payload of a close frame: code then reason, truncated to fit 125 bytes.
NET_INTERNAL size_t websocket_close_payload(uint8_t out[125], int code,
                                            const char *reason);

NET_INTERNAL bool websocket_utf8_valid(const uint8_t *s, size_t len);

typedef enum {
   WEBSOCKET_EV_NONE, // need more bytes
   WEBSOCKET_EV_TEXT,
   WEBSOCKET_EV_BINARY,
   WEBSOCKET_EV_PING,
   WEBSOCKET_EV_PONG,
   WEBSOCKET_EV_CLOSE, // code (1005 if none) and reason
   WEBSOCKET_EV_ERROR, // the peer broke the protocol: close with code, reason
                       // says why
} websocket_event_type;

typedef struct {
   websocket_event_type type;
   const uint8_t *data;
   size_t len;
   int code;
   const char *reason;
} websocket_event;

typedef struct {
   bool server; // expects masked frames (a server reading a client)
   size_t max_message;
   uint8_t *in;
   size_t in_len, in_pos, in_cap;
   uint8_t *msg; // a fragmented message being put together
   size_t msg_len, msg_cap;
   int msg_op; // its opcode, 0 when none is in progress
   bool msg_done;
   char reason[124];
} websocket_reader;

NET_INTERNAL void websocket_reader_init(websocket_reader *r, bool server,
                           size_t max_message);
NET_INTERNAL void websocket_reader_free(websocket_reader *r);
// False when out of memory.
NET_INTERNAL bool websocket_reader_feed(websocket_reader *r, const void *data,
                                        size_t len);
// The next event. Its data stays valid until the next call to next or feed.
// After WEBSOCKET_EV_ERROR the reader must not be used again.
NET_INTERNAL websocket_event websocket_reader_next(websocket_reader *r);

#endif
