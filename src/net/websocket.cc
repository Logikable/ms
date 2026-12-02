#include "src/net/websocket.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "absl/strings/ascii.h"
#include "absl/strings/escaping.h"
#include "absl/strings/match.h"
#include "absl/strings/str_split.h"
#include "absl/strings/strip.h"
#include "src/net/frame.h"

namespace ms {
namespace {

// RFC 6455 section 1.3: appended to the client's key before hashing.
constexpr char kAcceptGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

// A request header larger than this isn't a browser's, and isn't waited on.
constexpr size_t kMaxHandshakeBytes = 8192;

enum Opcode : uint8_t {
  kContinuation = 0x0,
  kText = 0x1,
  kBinary = 0x2,
  kClose = 0x8,
  kPing = 0x9,
  kPong = 0xA,
};

uint32_t Rotate(uint32_t value, int bits) {
  return (value << bits) | (value >> (32 - bits));
}

// SHA-1, which the handshake needs and nothing else does. Not for security:
// the accept value only proves the server read the request.
std::array<unsigned char, 20> Sha1(std::string_view input) {
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  std::string message(input);
  const uint64_t bit_length = static_cast<uint64_t>(input.size()) * 8;
  message += static_cast<char>(0x80);
  while (message.size() % 64 != 56) {
    message += '\0';
  }
  for (int i = 7; i >= 0; --i) {
    message += static_cast<char>((bit_length >> (i * 8)) & 0xFF);
  }
  for (size_t block = 0; block < message.size(); block += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      w[i] = 0;
      for (int b = 0; b < 4; ++b) {
        w[i] = (w[i] << 8) |
               static_cast<unsigned char>(message[block + i * 4 + b]);
      }
    }
    for (int i = 16; i < 80; ++i) {
      w[i] = Rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
      uint32_t f = 0;
      uint32_t k = 0;
      if (i < 20) {
        f = (b & c) | (~b & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6;
      }
      uint32_t next = Rotate(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = Rotate(b, 30);
      b = a;
      a = next;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  }
  std::array<unsigned char, 20> digest;
  for (int i = 0; i < 5; ++i) {
    for (int b = 0; b < 4; ++b) {
      digest[i * 4 + b] = static_cast<unsigned char>(h[i] >> (24 - b * 8));
    }
  }
  return digest;
}

}  // namespace

bool LooksLikeWebSocket(std::string_view first_bytes) {
  return absl::StartsWith(first_bytes, "GET ");
}

std::string WebSocketAccept(std::string_view key) {
  std::array<unsigned char, 20> digest = Sha1(std::string(key) + kAcceptGuid);
  return absl::Base64Escape(std::string_view(
      reinterpret_cast<const char*>(digest.data()), digest.size()));
}

HandshakeStatus AnswerHandshake(std::string& buffer, std::string& reply) {
  size_t end = buffer.find("\r\n\r\n");
  if (end == std::string::npos) {
    return buffer.size() > kMaxHandshakeBytes ? HandshakeStatus::kRefused
                                              : HandshakeStatus::kIncomplete;
  }
  std::string_view request(buffer.data(), end);
  std::string key;
  bool upgrade = false;
  bool binary_offered = false;
  bool first = true;
  for (std::string_view line : absl::StrSplit(request, "\r\n")) {
    if (first) {
      first = false;
      if (!absl::StartsWith(line, "GET ")) {
        return HandshakeStatus::kRefused;
      }
      continue;
    }
    size_t colon = line.find(':');
    if (colon == std::string_view::npos) {
      continue;
    }
    std::string name = absl::AsciiStrToLower(line.substr(0, colon));
    std::string_view value = absl::StripAsciiWhitespace(line.substr(colon + 1));
    if (name == "sec-websocket-key") {
      key = std::string(value);
    } else if (name == "upgrade") {
      upgrade = absl::EqualsIgnoreCase(value, "websocket");
    } else if (name == "sec-websocket-protocol") {
      for (std::string_view offered : absl::StrSplit(value, ',')) {
        binary_offered |= absl::StripAsciiWhitespace(offered) == "binary";
      }
    }
  }
  if (!upgrade || key.empty()) {
    return HandshakeStatus::kRefused;
  }
  reply +=
      "HTTP/1.1 101 Switching Protocols\r\n"
      "Upgrade: websocket\r\n"
      "Connection: Upgrade\r\n"
      "Sec-WebSocket-Accept: " +
      WebSocketAccept(key) + "\r\n";
  // Emscripten's sockets ask for "binary", and a browser drops a connection
  // whose server ignores the protocol it asked for.
  if (binary_offered) {
    reply += "Sec-WebSocket-Protocol: binary\r\n";
  }
  reply += "\r\n";
  buffer.erase(0, end + 4);
  return HandshakeStatus::kAccepted;
}

WebSocketStatus ReadFrames(std::string& buffer, std::string& stream,
                           std::string& reply) {
  while (buffer.size() >= 2) {
    const auto byte = [&](size_t i) {
      return static_cast<unsigned char>(buffer[i]);
    };
    const uint8_t opcode = byte(0) & 0x0F;
    const bool masked = (byte(1) & 0x80) != 0;
    uint64_t length = byte(1) & 0x7F;
    size_t header = 2;
    if (length == 126) {
      if (buffer.size() < 4) {
        return WebSocketStatus::kOk;
      }
      length = (uint64_t{byte(2)} << 8) | byte(3);
      header = 4;
    } else if (length == 127) {
      if (buffer.size() < 10) {
        return WebSocketStatus::kOk;
      }
      length = 0;
      for (size_t i = 2; i < 10; ++i) {
        length = (length << 8) | byte(i);
      }
      header = 10;
    }
    // A client must mask every frame (RFC 6455 section 5.1), and no frame
    // here is ever larger than a protocol frame.
    if (!masked || length > kMaxFrameBytes + kFrameHeaderBytes) {
      return WebSocketStatus::kClosed;
    }
    if (buffer.size() < header + 4 + length) {
      return WebSocketStatus::kOk;
    }
    const unsigned char* mask =
        reinterpret_cast<const unsigned char*>(buffer.data() + header);
    std::string payload = buffer.substr(header + 4, length);
    for (size_t i = 0; i < payload.size(); ++i) {
      payload[i] = static_cast<char>(payload[i] ^ mask[i % 4]);
    }
    buffer.erase(0, header + 4 + length);
    switch (opcode) {
      case kContinuation:
      case kText:
      case kBinary:
        // The stream doesn't care where messages split, so fragments are
        // appended as they come.
        stream += payload;
        break;
      case kPing: {
        reply += static_cast<char>(0x80 | kPong);
        reply += static_cast<char>(payload.size());
        reply += payload;
        break;
      }
      case kPong:
        break;
      case kClose:
      default:
        return WebSocketStatus::kClosed;
    }
  }
  return WebSocketStatus::kOk;
}

void AppendWebSocketFrame(std::string_view payload, std::string& out) {
  out += static_cast<char>(0x80 | kBinary);
  const uint64_t length = payload.size();
  if (length < 126) {
    out += static_cast<char>(length);
  } else if (length <= 0xFFFF) {
    out += static_cast<char>(126);
    out += static_cast<char>((length >> 8) & 0xFF);
    out += static_cast<char>(length & 0xFF);
  } else {
    out += static_cast<char>(127);
    for (int i = 7; i >= 0; --i) {
      out += static_cast<char>((length >> (i * 8)) & 0xFF);
    }
  }
  out += payload;
}

}  // namespace ms
