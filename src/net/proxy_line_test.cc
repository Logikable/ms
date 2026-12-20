#include "src/net/proxy_line.h"

#include <string>

#include "gtest/gtest.h"

namespace ms {
namespace {

TEST(ProxyLineTest, TakesTheClientsAddressAndLeavesItsBytes) {
  std::string buffer = "PROXY TCP4 203.0.113.5 10.0.0.1 51000 21711\r\nGET /";
  std::string address = "127.0.0.1";
  EXPECT_EQ(TakeProxyLine(buffer, address), ProxyLine::kTaken);
  EXPECT_EQ(address, "203.0.113.5");
  EXPECT_EQ(buffer, "GET /");
}

TEST(ProxyLineTest, ReadsIpv6) {
  std::string buffer = "PROXY TCP6 2001:db8::1 ::1 51000 21711\r\n";
  std::string address;
  EXPECT_EQ(TakeProxyLine(buffer, address), ProxyLine::kTaken);
  EXPECT_EQ(address, "2001:db8::1");
  EXPECT_TRUE(buffer.empty());
}

TEST(ProxyLineTest, UnknownKeepsTheSocketsAddress) {
  std::string buffer = "PROXY UNKNOWN\r\nx";
  std::string address = "127.0.0.1";
  EXPECT_EQ(TakeProxyLine(buffer, address), ProxyLine::kTaken);
  EXPECT_EQ(address, "127.0.0.1");
  EXPECT_EQ(buffer, "x");
}

TEST(ProxyLineTest, WaitsForTheRestOfALine) {
  std::string address;
  for (std::string buffer : {"PRO", "PROXY TCP4 203.0"}) {
    EXPECT_EQ(TakeProxyLine(buffer, address), ProxyLine::kIncomplete);
  }
}

TEST(ProxyLineTest, AClientWithoutOneIsLeftAlone) {
  std::string address = "::1";
  for (std::string buffer :
       {std::string("GET / HTTP/1.1"), std::string("\0\0\0\5", 4)}) {
    const std::string before = buffer;
    EXPECT_EQ(TakeProxyLine(buffer, address), ProxyLine::kNone);
    EXPECT_EQ(buffer, before);
  }
  EXPECT_EQ(address, "::1");
}

TEST(ProxyLineTest, RefusesALineTooLongOrUnreadable) {
  std::string address;
  std::string endless = "PROXY " + std::string(200, 'x');
  EXPECT_EQ(TakeProxyLine(endless, address), ProxyLine::kBroken);
  std::string garbled = "PROXY SCTP\r\n";
  EXPECT_EQ(TakeProxyLine(garbled, address), ProxyLine::kBroken);
}

}  // namespace
}  // namespace ms
