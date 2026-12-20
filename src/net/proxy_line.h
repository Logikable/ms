/* The PROXY protocol's v1 line, which Caddy sends ahead of a client's bytes so
 * the server can see who the client is (server/caddy/caddy.json).
 */
#ifndef MS_SRC_NET_PROXY_LINE_H_
#define MS_SRC_NET_PROXY_LINE_H_

#include <string>

namespace ms {

enum class ProxyLine {
  // `buffer` doesn't start with one: the client's own bytes come first.
  kNone,
  // It might, once more bytes arrive.
  kIncomplete,
  // It did: the line is gone from `buffer`, and `address` holds the client's.
  kTaken,
  // It starts like one but isn't: longer than v1 allows, or unreadable.
  kBroken,
};

// Takes a v1 line ("PROXY TCP4 203.0.113.5 10.0.0.1 51000 21711\r\n") off the
// front of `buffer`. "PROXY UNKNOWN" leaves `address` as it was.
ProxyLine TakeProxyLine(std::string& buffer, std::string& address);

}  // namespace ms

#endif  // MS_SRC_NET_PROXY_LINE_H_
