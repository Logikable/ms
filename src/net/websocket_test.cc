#include "src/net/websocket.h"

#include <gtest/gtest.h>

#include <string>

namespace ms {
namespace {

// A frame as a browser sends it: masked, with `mask` as the key.
std::string ClientFrame(unsigned char opcode, const std::string& payload,
                        bool fin = true) {
  const unsigned char mask[4] = {0x37, 0xFA, 0x21, 0x3D};
  std::string frame;
  frame += static_cast<char>((fin ? 0x80 : 0) | opcode);
  if (payload.size() < 126) {
    frame += static_cast<char>(0x80 | payload.size());
  } else {
    frame += static_cast<char>(0x80 | 126);
    frame += static_cast<char>(payload.size() >> 8);
    frame += static_cast<char>(payload.size() & 0xFF);
  }
  frame.append(reinterpret_cast<const char*>(mask), 4);
  for (size_t i = 0; i < payload.size(); ++i) {
    frame += static_cast<char>(payload[i] ^ mask[i % 4]);
  }
  return frame;
}

constexpr char kRequest[] =
    "GET / HTTP/1.1\r\n"
    "Host: msidle.duckdns.org:21712\r\n"
    "Upgrade: websocket\r\n"
    "Connection: Upgrade\r\n"
    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
    "Sec-WebSocket-Protocol: binary\r\n"
    "Sec-WebSocket-Version: 13\r\n\r\n";

// The worked example in RFC 6455 section 1.3.
TEST(WebSocketTest, AcceptMatchesTheRfcExample) {
  EXPECT_EQ(WebSocketAccept("dGhlIHNhbXBsZSBub25jZQ=="),
            "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

TEST(WebSocketTest, OnlyAnHttpGetLooksLikeAWebSocket) {
  EXPECT_TRUE(LooksLikeWebSocket("GET / HTTP/1.1"));
  EXPECT_FALSE(LooksLikeWebSocket("GE"));
  EXPECT_FALSE(LooksLikeWebSocket(std::string("\x10\0\0\0", 4)));
}

TEST(WebSocketTest, TheHandshakeIsAnsweredAndWhatFollowsKept) {
  std::string buffer = std::string(kRequest) + ClientFrame(0x2, "hi");
  std::string reply;
  ASSERT_EQ(AnswerHandshake(buffer, reply), HandshakeStatus::kAccepted);
  EXPECT_NE(reply.find("101 Switching Protocols"), std::string::npos);
  EXPECT_NE(reply.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo="),
            std::string::npos);
  EXPECT_NE(reply.find("Sec-WebSocket-Protocol: binary"), std::string::npos);
  EXPECT_EQ(buffer, ClientFrame(0x2, "hi"));
}

TEST(WebSocketTest, AHalfRequestWaitsForTheRest) {
  std::string buffer = std::string(kRequest).substr(0, 40);
  std::string reply;
  EXPECT_EQ(AnswerHandshake(buffer, reply), HandshakeStatus::kIncomplete);
  EXPECT_TRUE(reply.empty());
}

TEST(WebSocketTest, APlainHttpRequestIsRefused) {
  std::string buffer = "GET / HTTP/1.1\r\nHost: x\r\n\r\n";
  std::string reply;
  EXPECT_EQ(AnswerHandshake(buffer, reply), HandshakeStatus::kRefused);
}

TEST(WebSocketTest, FramesBecomeOneStreamWhereverTheySplit) {
  std::string buffer = ClientFrame(0x2, "abc", /*fin=*/false) +
                       ClientFrame(0x0, "def") + ClientFrame(0x2, "ghi");
  std::string stream;
  std::string reply;
  // Half the last frame first: the rest waits.
  std::string tail = buffer.substr(buffer.size() - 3);
  buffer.resize(buffer.size() - 3);
  ASSERT_EQ(ReadFrames(buffer, stream, reply), WebSocketStatus::kOk);
  EXPECT_EQ(stream, "abcdef");
  buffer += tail;
  ASSERT_EQ(ReadFrames(buffer, stream, reply), WebSocketStatus::kOk);
  EXPECT_EQ(stream, "abcdefghi");
  EXPECT_TRUE(buffer.empty());
  EXPECT_TRUE(reply.empty());
}

TEST(WebSocketTest, ALongFrameUsesTheExtendedLength) {
  std::string payload(300, 'x');
  std::string buffer = ClientFrame(0x2, payload);
  std::string stream;
  std::string reply;
  ASSERT_EQ(ReadFrames(buffer, stream, reply), WebSocketStatus::kOk);
  EXPECT_EQ(stream, payload);
}

TEST(WebSocketTest, APingIsAnsweredWithAPong) {
  std::string buffer = ClientFrame(0x9, "beat");
  std::string stream;
  std::string reply;
  ASSERT_EQ(ReadFrames(buffer, stream, reply), WebSocketStatus::kOk);
  EXPECT_EQ(reply, std::string("\x8A\x04", 2) + "beat");
  EXPECT_TRUE(stream.empty());
}

TEST(WebSocketTest, ACloseOrAnUnmaskedFrameEndsTheConnection) {
  std::string stream;
  std::string reply;
  std::string close = ClientFrame(0x8, "");
  EXPECT_EQ(ReadFrames(close, stream, reply), WebSocketStatus::kClosed);
  std::string unmasked = "\x82\x02hi";
  EXPECT_EQ(ReadFrames(unmasked, stream, reply), WebSocketStatus::kClosed);
}

TEST(WebSocketTest, ServerFramesCarryTheirLength) {
  std::string out;
  AppendWebSocketFrame("hey", out);
  EXPECT_EQ(out, std::string("\x82\x03hey", 5));
  out.clear();
  AppendWebSocketFrame(std::string(200, 'y'), out);
  EXPECT_EQ(out.substr(0, 4), std::string("\x82\x7E\x00\xC8", 4));
  EXPECT_EQ(out.size(), 204u);
  out.clear();
  AppendWebSocketFrame(std::string(70000, 'z'), out);
  EXPECT_EQ(static_cast<unsigned char>(out[1]), 127);
  EXPECT_EQ(out.size(), 70010u);
}

}  // namespace
}  // namespace ms
