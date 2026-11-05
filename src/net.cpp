#include "scpi/net.hpp"

#include <cstring>

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#endif

namespace scpi::net {

void init() {
#ifdef _WIN32
  static bool done = [] {
    WSADATA d;
    return WSAStartup(MAKEWORD(2, 2), &d) == 0;
  }();
  (void)done;
#endif
}

void close(socket_t s) {
#ifdef _WIN32
  closesocket(s);
#else
  ::close(s);
#endif
}

void set_nodelay(socket_t s, bool on) {
  int v = on ? 1 : 0;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&v), sizeof v);
}

socket_t listen_tcp(const std::string& addr, uint16_t port, uint16_t* bound_port) {
  init();
  socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kInvalid) return kInvalid;
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof one);
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(port);
  if (inet_pton(AF_INET, addr.c_str(), &sa.sin_addr) != 1 ||
      bind(s, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0 || listen(s, 16) != 0) {
    close(s);
    return kInvalid;
  }
  if (bound_port) {
    socklen_t len = sizeof sa;
    getsockname(s, reinterpret_cast<sockaddr*>(&sa), &len);
    *bound_port = ntohs(sa.sin_port);
  }
  return s;
}

socket_t connect_tcp(const std::string& host, uint16_t port) {
  init();
  socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kInvalid) return kInvalid;
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(port);
  if (inet_pton(AF_INET, host.c_str(), &sa.sin_addr) != 1 ||
      connect(s, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0) {
    close(s);
    return kInvalid;
  }
  return s;
}

bool send_all(socket_t s, std::string_view data) {
  while (!data.empty()) {
    int chunk = static_cast<int>(data.size() > (1 << 20) ? (1 << 20) : data.size());
#ifdef _WIN32
    int n = send(s, data.data(), chunk, 0);
#else
    long n = ::send(s, data.data(), static_cast<size_t>(chunk), MSG_NOSIGNAL);
#endif
    if (n <= 0) return false;
    data.remove_prefix(static_cast<size_t>(n));
  }
  return true;
}

long recv_some(socket_t s, char* buf, size_t len) {
  int n = static_cast<int>(len > (1 << 20) ? (1 << 20) : len);
  return static_cast<long>(recv(s, buf, n, 0));
}

}  // namespace scpi::net
