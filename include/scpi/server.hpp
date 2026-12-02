// Raw-socket SCPI server, the way LAN instruments expose SCPI on port 5025:
// newline-terminated program messages in, newline-terminated responses out,
// one thread per client, all clients sharing one instrument.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <set>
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
  // Stops accepting, shuts down every client connection and waits for the
  // client threads to finish, so the PowerSupply may be destroyed afterwards.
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
  std::mutex mu_;  // guards conns_
  std::condition_variable idle_;
  std::set<net::socket_t> conns_;
};

}  // namespace scpi
