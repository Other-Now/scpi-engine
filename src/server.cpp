#include "scpi/server.hpp"

#include <chrono>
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
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (stopping_) {  // stop() ran between accept() and here
        net::close(s);
        break;
      }
      conns_.insert(s);
      ++clients_;
    }
    std::thread([this, s] {
      serve(s);
      std::lock_guard<std::mutex> lk(mu_);
      conns_.erase(s);
      net::close(s);
      if (--clients_ == 0) idle_.notify_all();
    }).detach();
  }
}

namespace {
void shutdown_both(net::socket_t s) {
#ifdef _WIN32
  shutdown(s, SD_BOTH);
#else
  shutdown(s, SHUT_RDWR);
#endif
}

// Makes a recv() blocked in another thread return. On Linux shutdown() does
// that. On Windows it doesn't: the recv stayed blocked until the FIN_WAIT_2
// timer (120 s) tore the connection down, so stop() took 2 minutes on the CI
// runner. CancelIoEx aborts the pending recv, and after shutdown() any later
// recv fails at once. The owning thread still does the closesocket, so a
// handle value can't be reused under it.
void wake_reader(net::socket_t s) {
  shutdown_both(s);
#ifdef _WIN32
  CancelIoEx(reinterpret_cast<HANDLE>(s), nullptr);
#endif
}
}  // namespace

void Server::stop() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (stopping_.exchange(true) || listener_ == net::kInvalid) return;
  }
  shutdown_both(listener_);  // wakes a blocked accept() on Linux
  net::close(listener_);
  // Client threads use psu_. They used to be detached and simply outlive the
  // server: harmless in scpi-sim, which exits, but a use-after-free once the
  // engine is embedded in a host that stops the server and frees the engine
  // (results/asan-server-stop-before-fix.txt). Wake each recv() and wait.
  std::unique_lock<std::mutex> lk(mu_);
  // Re-wake every 100 ms in case a thread was between two recv() calls.
  do {
    for (net::socket_t s : conns_) wake_reader(s);
  } while (!idle_.wait_for(lk, std::chrono::milliseconds(100), [this] { return clients_.load() == 0; }));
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
