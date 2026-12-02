#include "scpi/scpi_c.h"

#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "scpi/server.hpp"

struct scpi_engine {
  scpi::PowerSupply psu;
};

struct scpi_server {
  std::unique_ptr<scpi::Server> server;
  std::thread accept_thread;
};

namespace {
// Per thread, so two host threads sharing an engine can't swap responses.
thread_local std::string g_last;

int32_t copy_out(const std::string& s, char* out, int32_t cap) {
  if (s.size() >= static_cast<size_t>(cap)) return static_cast<int32_t>(s.size());
  std::memcpy(out, s.data(), s.size());
  out[s.size()] = '\0';
  return static_cast<int32_t>(s.size());
}
}  // namespace

extern "C" {

int32_t scpi_abi_version(void) { return SCPI_ABI_VERSION; }

scpi_engine* scpi_engine_create(void) {
  try {
    return new scpi_engine();
  } catch (...) {
    return nullptr;
  }
}

void scpi_engine_destroy(scpi_engine* e) { delete e; }

int32_t scpi_engine_execute(scpi_engine* e, const char* line, char* out, int32_t cap) {
  if (!e || !line || !out || cap <= 0) return SCPI_E_ARG;
  try {
    g_last = e->psu.execute(line);
    if (g_last.size() > INT32_MAX - 1) return SCPI_E_INTERNAL;
    return copy_out(g_last, out, cap);
  } catch (...) {
    return SCPI_E_INTERNAL;
  }
}

int32_t scpi_engine_last_response(char* out, int32_t cap) {
  if (!out || cap <= 0) return SCPI_E_ARG;
  return copy_out(g_last, out, cap);
}

int32_t scpi_server_start(scpi_engine* e, const char* bind_addr, int32_t port, int32_t flags,
                          scpi_server** out) {
  if (!e || !out || port < 0 || port > 65535) return SCPI_E_ARG;
  *out = nullptr;
  try {
    scpi::ServerOptions opt;
    if (bind_addr) opt.bind = bind_addr;
    opt.port = static_cast<uint16_t>(port);
    opt.nodelay = !(flags & SCPI_SERVER_NO_NODELAY);
    opt.split_writes = (flags & SCPI_SERVER_SPLIT_WRITES) != 0;
    auto s = std::make_unique<scpi_server>();
    s->server = std::make_unique<scpi::Server>(e->psu, opt);
    if (!s->server->listen()) return SCPI_E_LISTEN;
    scpi::Server* srv = s->server.get();
    s->accept_thread = std::thread([srv] { srv->run(); });
    *out = s.release();
    return SCPI_OK;
  } catch (...) {
    return SCPI_E_INTERNAL;
  }
}

int32_t scpi_server_port(const scpi_server* s) { return s ? s->server->port() : SCPI_E_ARG; }

int32_t scpi_server_clients(const scpi_server* s) { return s ? s->server->clients() : SCPI_E_ARG; }

void scpi_server_stop(scpi_server* s) {
  if (!s) return;
  s->server->stop();
  if (s->accept_thread.joinable()) s->accept_thread.join();
  delete s;
}

}  // extern "C"
