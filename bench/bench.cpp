// scpi-bench parse [iterations]
//   In-process parser throughput on a mix of typical lines.
// scpi-bench net <host> <port> <clients> <queries-per-client>
//   Each client thread does MEAS:VOLT? round trips; reports qps and latency.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "scpi/instrument.hpp"
#include "scpi/net.hpp"

using clk = std::chrono::steady_clock;

namespace {

int parse_bench(long iters) {
  const char* lines[] = {
      "MEAS:VOLT?",
      "SOUR2:VOLT 3.3;CURR 0.5",
      "*IDN?",
      "SOURce1:VOLTage:LEVel:IMMediate:AMPLitude 1500 mV;:OUTPut1:STATe ON;:MEASure1:SCALar:CURRent:DC?",
      "SYST:ERR?",
  };
  constexpr int kLines = sizeof lines / sizeof *lines;
  scpi::PowerSupply psu;
  size_t sink = 0;
  for (int w = 0; w < 10000; ++w) sink += psu.execute(lines[w % kLines]).size();
  for (int i = 0; i < kLines; ++i) {
    auto t0 = clk::now();
    for (long n = 0; n < iters; ++n) sink += psu.execute(lines[i]).size();
    double ns = std::chrono::duration<double, std::nano>(clk::now() - t0).count() / iters;
    std::printf("PARSE ns_per_line=%.0f lines_per_sec=%.0f line=\"%s\"\n", ns, 1e9 / ns, lines[i]);
  }
  return sink == 0;  // keep the work observable
}

int net_bench(const std::string& host, uint16_t port, int clients, int queries) {
  std::vector<std::vector<double>> lat(static_cast<size_t>(clients));
  std::vector<std::thread> threads;
  auto t0 = clk::now();
  for (int c = 0; c < clients; ++c) {
    threads.emplace_back([&, c] {
      scpi::net::socket_t s = scpi::net::connect_tcp(host, port);
      if (s == scpi::net::kInvalid) {
        std::fprintf(stderr, "connect failed\n");
        std::exit(1);
      }
      scpi::net::set_nodelay(s, true);
      auto& l = lat[static_cast<size_t>(c)];
      l.reserve(static_cast<size_t>(queries));
      char buf[256];
      for (int q = 0; q < queries; ++q) {
        auto a = clk::now();
        scpi::net::send_all(s, "MEAS:VOLT?\n");
        for (;;) {  // until the terminator arrives
          long n = scpi::net::recv_some(s, buf, sizeof buf);
          if (n <= 0) std::exit(1);
          if (buf[n - 1] == '\n') break;
        }
        l.push_back(std::chrono::duration<double, std::micro>(clk::now() - a).count());
      }
      scpi::net::close(s);
    });
  }
  for (auto& t : threads) t.join();
  double el = std::chrono::duration<double>(clk::now() - t0).count();
  std::vector<double> all;
  for (auto& l : lat) all.insert(all.end(), l.begin(), l.end());
  std::sort(all.begin(), all.end());
  auto pct = [&](double p) { return all[std::min(all.size() - 1, static_cast<size_t>(p * all.size()))]; };
  std::printf("NET clients=%d queries=%zu qps=%.0f p50_us=%.1f p99_us=%.1f max_us=%.1f\n", clients, all.size(),
              all.size() / el, pct(0.50), pct(0.99), all.back());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 2 && !std::strcmp(argv[1], "parse")) return parse_bench(argc > 2 ? std::atol(argv[2]) : 200000);
  if (argc >= 6 && !std::strcmp(argv[1], "net"))
    return net_bench(argv[2], static_cast<uint16_t>(std::atoi(argv[3])), std::atoi(argv[4]), std::atoi(argv[5]));
  std::fprintf(stderr, "usage: %s parse [iters] | net <host> <port> <clients> <queries>\n", argv[0]);
  return 2;
}
