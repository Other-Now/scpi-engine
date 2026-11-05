// Raw-socket SCPI server, the way LAN instruments expose SCPI on port 5025:
// newline-terminated program messages in, newline-terminated responses out,
// one thread per client, all clients sharing one instrument.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "scpi/instrument.hpp"
#include "scpi/net.hpp"

namespace scpi {

struct ServerOptions {
  std::string bind = "127.0.0.1";
  uint16_t port = 5025;      // 0 picks a free port
  bool nodelay = true;       // TCP_NODELAY on accepted sockets
  bool split_writes = false;  // send the response and its '\n' separately
  size_t max_line = 64 * 1024;
};

class Server {
 public:
  Server(PowerSupply& psu, ServerOptions opt);
  ~Server();
  bool listen();  // false if the port can't be bound
  uint16_t port() const { return port_; }
  void run();  // accept loop; returns after stop()
  void stop();
  int clients() const { return clients_.load(); }

 private:
  void serve(net::socket_t s);

  PowerSupply& psu_;
  ServerOptions opt_;
  net::socket_t listener_ = net::kInvalid;
  uint16_t port_ = 0;
  std::atomic<bool> stopping_{false};
  std::atomic<int> clients_{0};
};

}  // namespace scpi
