/* The server's half of a WebSocket (RFC 6455), for the browser build.
 *
 * Browsers can't open a TCP socket, so the browser game reaches the server over
 * a WebSocket and sends the same byte stream as a desktop client, split across
 * binary messages. The server peels the WebSocket off and reads what's inside
 * exactly as it reads a TCP connection.
 *
 * Only what a server needs: answering the opening handshake, unmasking the
 * client's frames, and framing its own replies. TLS is not here; Caddy on the
 * box terminates it in front of the server.
 */
#ifndef MS_SRC_NET_WEBSOCKET_H_
#define MS_SRC_NET_WEBSOCKET_H_

#include <string>
#include <string_view>

namespace ms {

// Whether `first_bytes`, the start of what a connection sent, opens a
// WebSocket handshake. A desktop client's first four bytes are a frame length,
// and "GET " would be one far past kMaxFrameBytes, so the two can't be
// confused. Needs at least four bytes to say yes.
bool LooksLikeWebSocket(std::string_view first_bytes);

// How reading the handshake ended.
enum class HandshakeStatus {
  kIncomplete,
  kAccepted,
  // Not a WebSocket upgrade. The connection should close.
  kRefused,
};

// Reads the HTTP upgrade request off the front of `buffer` once all of it has
// arrived, and appends the 101 reply to `reply`. Bytes after the request (the
// client's first frames) stay in `buffer`.
HandshakeStatus AnswerHandshake(std::string& buffer, std::string& reply);

// The Sec-WebSocket-Accept value for a Sec-WebSocket-Key.
std::string WebSocketAccept(std::string_view key);

// How reading frames ended.
enum class WebSocketStatus {
  kOk,
  // The client closed the connection, or sent something no client may send.
  kClosed,
};

// Takes every whole frame off the front of `buffer`: message bytes are
// appended to `stream`, and what the protocol owes the client (a pong for a
// ping) to `reply`. A partial frame stays in `buffer` for the next call.
WebSocketStatus ReadFrames(std::string& buffer, std::string& stream,
                           std::string& reply);

// Appends `payload` to `out` as one binary frame from the server.
void AppendWebSocketFrame(std::string_view payload, std::string& out);

}  // namespace ms

#endif  // MS_SRC_NET_WEBSOCKET_H_
