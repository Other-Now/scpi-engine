// scpi-sim: the simulated power supply on a TCP port.
//   scpi-sim [--port N] [--bind ADDR] [--no-nodelay] [--split-writes]
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "scpi/server.hpp"

int main(int argc, char** argv) {
  scpi::ServerOptions opt;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--port") && i + 1 < argc) opt.port = static_cast<uint16_t>(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--bind") && i + 1 < argc) opt.bind = argv[++i];
    else if (!std::strcmp(argv[i], "--no-nodelay")) opt.nodelay = false;
    else if (!std::strcmp(argv[i], "--split-writes")) opt.split_writes = true;
    else {
      std::fprintf(stderr, "usage: %s [--port N] [--bind ADDR] [--no-nodelay] [--split-writes]\n", argv[0]);
      return 2;
    }
  }
  scpi::PowerSupply psu;
  scpi::Server server(psu, opt);
  if (!server.listen()) {
    std::fprintf(stderr, "cannot listen on %s:%u\n", opt.bind.c_str(), opt.port);
    return 1;
  }
  // Tests read this line to learn the port when started with --port 0.
  std::printf("LISTENING %u\n", server.port());
  std::fflush(stdout);
  server.run();
  return 0;
}
