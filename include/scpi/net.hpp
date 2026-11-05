// Minimal portable TCP helpers (Winsock / BSD sockets).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#ifdef _WIN32
// winsock2.h pulls in windows.h, whose min/max macros break std::min.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
namespace scpi::net {
using socket_t = SOCKET;
constexpr socket_t kInvalid = INVALID_SOCKET;
}  // namespace scpi::net
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
namespace scpi::net {
using socket_t = int;
constexpr socket_t kInvalid = -1;
}  // namespace scpi::net
#endif

namespace scpi::net {

void init();  // WSAStartup on Windows, no-op elsewhere
void close(socket_t s);
void set_nodelay(socket_t s, bool on);
socket_t listen_tcp(const std::string& addr, uint16_t port, uint16_t* bound_port);
socket_t connect_tcp(const std::string& host, uint16_t port);
bool send_all(socket_t s, std::string_view data);
long recv_some(socket_t s, char* buf, size_t len);  // <= 0 on close/error

}  // namespace scpi::net
