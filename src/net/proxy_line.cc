#include "src/net/proxy_line.h"

#include <string>
#include <string_view>
#include <vector>

#include "absl/strings/match.h"
#include "absl/strings/str_split.h"

namespace ms {
namespace {

constexpr std::string_view kPrefix = "PROXY ";
// The spec's longest v1 line, CRLF included.
constexpr size_t kLongestLine = 107;

}  // namespace

ProxyLine TakeProxyLine(std::string& buffer, std::string& address) {
  const size_t compared = std::min(buffer.size(), kPrefix.size());
  if (std::string_view(buffer).substr(0, compared) !=
      kPrefix.substr(0, compared)) {
    return ProxyLine::kNone;
  }
  const size_t end = buffer.find("\r\n");
  if (end == std::string::npos) {
    return buffer.size() < kLongestLine ? ProxyLine::kIncomplete
                                        : ProxyLine::kBroken;
  }
  if (end + 2 > kLongestLine) {
    return ProxyLine::kBroken;
  }
  std::vector<std::string_view> fields =
      absl::StrSplit(std::string_view(buffer).substr(0, end), ' ');
  if (fields.size() >= 3 && (fields[1] == "TCP4" || fields[1] == "TCP6")) {
    address = std::string(fields[2]);
  } else if (fields.size() < 2 || fields[1] != "UNKNOWN") {
    return ProxyLine::kBroken;
  }
  buffer.erase(0, end + 2);
  return ProxyLine::kTaken;
}

}  // namespace ms
