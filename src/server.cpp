#include "scpi/server.hpp"

#include <thread>

namespace scpi {

Server::Server(PowerSupply& psu, ServerOptions opt) : psu_(psu), opt_(std::move(opt)) {}

Server::~Server() { stop(); }

bool Server::listen() {
  listener_ = net::listen_tcp(opt_.bind, opt_.port, &port_);
  return listener_ != net::kInvalid;
}

void Server::run() {
  while (!stopping_) {
    net::socket_t s = accept(listener_, nullptr, nullptr);
    if (s == net::kInvalid) {
      if (stopping_) break;
      continue;
    }
    net::set_nodelay(s, opt_.nodelay);
    ++clients_;
    std::thread([this, s] {
      serve(s);
      net::close(s);
      --clients_;
    }).detach();
  }
}

void Server::stop() {
  if (stopping_.exchange(true) || listener_ == net::kInvalid) return;
#ifdef _WIN32
  shutdown(listener_, SD_BOTH);
#else
  shutdown(listener_, SHUT_RDWR);  // wakes a blocked accept() on Linux
#endif
  net::close(listener_);
}

void Server::serve(net::socket_t s) {
  std::string buf;
  bool discarding = false;  // inside an over-long line
  char chunk[4096];
  for (;;) {
    long n = net::recv_some(s, chunk, sizeof chunk);
    if (n <= 0) return;
    buf.append(chunk, static_cast<size_t>(n));
    size_t start = 0;
    for (size_t nl; (nl = buf.find('\n', start)) != std::string::npos; start = nl + 1) {
      if (discarding) {
        discarding = false;
        continue;
      }
      std::string_view line(buf.data() + start, nl - start);
      if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
      std::string resp = psu_.execute(line);
      if (resp.empty()) continue;
      bool ok = opt_.split_writes
                    ? net::send_all(s, std::string_view(resp).substr(0, resp.size() - 1)) && net::send_all(s, "\n")
                    : net::send_all(s, resp);
      if (!ok) return;
    }
    buf.erase(0, start);
    if (buf.size() > opt_.max_line) {
      if (!discarding) psu_.error(err::InputBufferOverrun);
      discarding = true;
      buf.clear();
    }
  }
}

}  // namespace scpi
