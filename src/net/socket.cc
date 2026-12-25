#include "src/net/socket.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"

namespace ms {
namespace {

bool IsWouldBlock(int error) {
  return error == EAGAIN || error == EWOULDBLOCK;
}
bool IsInProgress(int error) {
  return error == EINPROGRESS;
}
bool IsInterrupted(int error) {
  return error == EINTR;
}

// Every socket here is non-blocking, so this is applied to each one as soon as
// it exists, both accepted and connected.
bool SetNonBlocking(SocketHandle handle) {
  int flags = fcntl(handle, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  return fcntl(handle, F_SETFL, flags | O_NONBLOCK) == 0;
}

// Sends small writes immediately. The lobby wouldn't notice, but a fight
// broadcasts a few hundred bytes every tick and Nagle's algorithm would delay
// them.
void SetNoDelay(SocketHandle handle) {
  int on = 1;
  setsockopt(handle, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
}

// The longest single poll inside Connect. The deadline and the caller's
// abandon check run between polls, so giving up costs at most this much.
constexpr int kConnectPollSliceMs = 20;

// Waits for `handle` to become writable, which is how an in-progress connection
// reports that it has completed.
bool WaitWritable(SocketHandle handle, std::chrono::milliseconds timeout,
                  const std::function<bool()>& abandon) {
  std::chrono::steady_clock::time_point deadline =
      std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (abandon && abandon()) {
      return false;
    }
    pollfd entry = {};
    entry.fd = handle;
    entry.events = POLLOUT;
    int ready = poll(&entry, 1, kConnectPollSliceMs);
    if (ready > 0) {
      return (entry.revents & POLLOUT) != 0;
    }
    if (ready < 0 && !IsInterrupted(errno)) {
      return false;
    }
  }
  return false;
}

// Whether an in-progress connection ended up connected.
bool ConnectSucceeded(SocketHandle handle) {
  int error = 0;
  socklen_t length = sizeof(error);
  if (getsockopt(handle, SOL_SOCKET, SO_ERROR, &error, &length) != 0) {
    return false;
  }
  return error == 0;
}

// Opens one connection to one resolved address. Returns nothing if the address
// didn't answer; the caller tries the next one.
std::optional<Socket> ConnectTo(const addrinfo& address,
                                std::chrono::milliseconds timeout,
                                const std::function<bool()>& abandon) {
  SocketHandle handle =
      socket(address.ai_family, address.ai_socktype, address.ai_protocol);
  if (handle == kInvalidSocket) {
    return std::nullopt;
  }
  Socket opened(handle);
  if (!SetNonBlocking(handle)) {
    return std::nullopt;
  }
  if (connect(handle, address.ai_addr,
              static_cast<socklen_t>(address.ai_addrlen)) != 0) {
    if (!IsInProgress(errno) && !IsWouldBlock(errno)) {
      return std::nullopt;
    }
    if (!WaitWritable(handle, timeout, abandon) || !ConnectSucceeded(handle)) {
      return std::nullopt;
    }
  }
  SetNoDelay(handle);
  return opened;
}

}  // namespace

Socket::~Socket() {
  Close();
}

Socket::Socket(Socket&& other) noexcept : handle_(other.handle_) {
  other.handle_ = kInvalidSocket;
}

Socket& Socket::operator=(Socket&& other) noexcept {
  if (this != &other) {
    Close();
    handle_ = other.handle_;
    other.handle_ = kInvalidSocket;
  }
  return *this;
}

void Socket::Close() {
  if (handle_ != kInvalidSocket) {
    close(handle_);
    handle_ = kInvalidSocket;
  }
}

namespace {

// Opens an IPv6 socket that takes IPv4 too, or a plain IPv4 one on a machine
// without IPv6.
SocketHandle OpenListener(int port) {
  SocketHandle handle = socket(AF_INET6, SOCK_STREAM, 0);
  if (handle != kInvalidSocket) {
    int off = 0;
    setsockopt(handle, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
    int on = 1;
    setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in6 address = {};
    address.sin6_family = AF_INET6;
    address.sin6_addr = in6addr_any;
    address.sin6_port = htons(static_cast<uint16_t>(port));
    if (bind(handle, reinterpret_cast<const sockaddr*>(&address),
             sizeof(address)) == 0) {
      return handle;
    }
    close(handle);
  }
  handle = socket(AF_INET, SOCK_STREAM, 0);
  if (handle == kInvalidSocket) {
    return kInvalidSocket;
  }
  // So a restart can reuse the port instead of waiting out the last
  // connection's TIME_WAIT.
  int on = 1;
  setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = htons(static_cast<uint16_t>(port));
  if (bind(handle, reinterpret_cast<const sockaddr*>(&address),
           sizeof(address)) != 0) {
    close(handle);
    return kInvalidSocket;
  }
  return handle;
}

}  // namespace

std::optional<Socket> Listen(int port) {
  SocketHandle handle = OpenListener(port);
  if (handle == kInvalidSocket) {
    LOG(ERROR) << "Could not bind port " << port;
    return std::nullopt;
  }
  Socket listener(handle);
  if (listen(handle, SOMAXCONN) != 0 || !SetNonBlocking(handle)) {
    LOG(ERROR) << "Could not listen on port " << port;
    return std::nullopt;
  }
  return listener;
}

std::string PeerAddress(const Socket& socket) {
  sockaddr_storage address = {};
  socklen_t length = sizeof(address);
  if (getpeername(socket.handle(), reinterpret_cast<sockaddr*>(&address),
                  &length) != 0) {
    return "";
  }
  char text[INET6_ADDRSTRLEN] = {};
  const void* raw =
      address.ss_family == AF_INET6
          ? static_cast<const void*>(
                &reinterpret_cast<const sockaddr_in6&>(address).sin6_addr)
          : static_cast<const void*>(
                &reinterpret_cast<const sockaddr_in&>(address).sin_addr);
  if (inet_ntop(address.ss_family, raw, text, sizeof(text)) == nullptr) {
    return "";
  }
  // A dual-stack listener sees IPv4 clients as ::ffff:a.b.c.d.
  std::string peer = text;
  if (peer.rfind("::ffff:", 0) == 0 && peer.find('.') != std::string::npos) {
    peer.erase(0, 7);
  }
  return peer;
}

int LocalPort(const Socket& socket) {
  sockaddr_storage address = {};
  socklen_t length = sizeof(address);
  if (getsockname(socket.handle(), reinterpret_cast<sockaddr*>(&address),
                  &length) != 0) {
    return 0;
  }
  if (address.ss_family == AF_INET6) {
    return ntohs(reinterpret_cast<const sockaddr_in6&>(address).sin6_port);
  }
  return ntohs(reinterpret_cast<const sockaddr_in&>(address).sin_port);
}

std::optional<Socket> Accept(const Socket& listener) {
  SocketHandle handle = accept(listener.handle(), nullptr, nullptr);
  if (handle == kInvalidSocket) {
    if (!IsWouldBlock(errno)) {
      LOG(WARNING) << "Accept failed: " << errno;
    }
    return std::nullopt;
  }
  Socket accepted(handle);
  if (!SetNonBlocking(handle)) {
    return std::nullopt;
  }
  SetNoDelay(handle);
  return accepted;
}

std::optional<Socket> Connect(const std::string& host, int port,
                              std::chrono::milliseconds timeout,
                              const std::function<bool()>& abandon) {
  addrinfo hints = {};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* found = nullptr;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) !=
      0) {
    return std::nullopt;
  }
  std::optional<Socket> connected;
  for (addrinfo* entry = found; entry != nullptr && !(abandon && abandon());
       entry = entry->ai_next) {
    connected = ConnectTo(*entry, timeout, abandon);
    if (connected.has_value()) {
      break;
    }
  }
  freeaddrinfo(found);
  return connected;
}

IoStatus Read(const Socket& socket, std::string& out) {
  char buffer[4096];
  int read = static_cast<int>(recv(socket.handle(), buffer, sizeof(buffer), 0));
  if (read > 0) {
    out.append(buffer, static_cast<size_t>(read));
    return IoStatus::kOk;
  }
  if (read == 0) {
    return IoStatus::kClosed;
  }
  return IsWouldBlock(errno) ? IoStatus::kWouldBlock : IoStatus::kError;
}

IoStatus Write(const Socket& socket, std::string& buffer) {
  if (buffer.empty()) {
    return IoStatus::kOk;
  }
  // Without this, writing to a socket the other end has closed kills the
  // process with SIGPIPE.
  int flags = MSG_NOSIGNAL;
  int written = static_cast<int>(send(socket.handle(), buffer.data(),
                                      static_cast<int>(buffer.size()), flags));
  if (written > 0) {
    buffer.erase(0, static_cast<size_t>(written));
    return IoStatus::kOk;
  }
  if (written == 0) {
    return IoStatus::kClosed;
  }
  return IsWouldBlock(errno) ? IoStatus::kWouldBlock : IoStatus::kError;
}

bool Poll(std::vector<PollTarget>& targets, std::chrono::milliseconds timeout) {
  std::vector<pollfd> entries;
  entries.reserve(targets.size());
  for (PollTarget& target : targets) {
    target.readable = false;
    target.writable = false;
    target.closed = false;
    pollfd entry = {};
    entry.fd = target.handle;
    if (target.want_read) {
      entry.events |= POLLIN;
    }
    if (target.want_write) {
      entry.events |= POLLOUT;
    }
    entries.push_back(entry);
  }
  int ready =
      poll(entries.data(), entries.size(), static_cast<int>(timeout.count()));
  if (ready < 0) {
    // A signal interrupted the wait. Nothing is ready, and returning lets the
    // caller's next pass handle whatever the signal was for.
    return IsInterrupted(errno);
  }
  for (size_t i = 0; i < targets.size(); ++i) {
    targets[i].readable = (entries[i].revents & POLLIN) != 0;
    targets[i].writable = (entries[i].revents & POLLOUT) != 0;
    targets[i].closed =
        (entries[i].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0;
  }
  return true;
}

}  // namespace ms
