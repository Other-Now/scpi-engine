// A simulated two-channel bench power supply driven entirely by SCPI.
// Each channel has a fixed resistive load, so the output sits in constant
// voltage (CV) or constant current (CC) mode like a real supply.
#pragma once

#include <array>
#include <mutex>
#include <string>
#include <string_view>

#include "scpi/parser.hpp"

namespace scpi {

class PowerSupply {
 public:
  static constexpr int kChannels = 2;
  static constexpr double kMaxVolt = 30.0, kMaxCurr = 3.0;

  PowerSupply();
  PowerSupply(const PowerSupply&) = delete;
  PowerSupply& operator=(const PowerSupply&) = delete;

  // Executes one program message. Thread-safe: a whole line runs under one
  // lock, so "VOLT 5;:OUTP ON" is atomic with respect to other clients.
  std::string execute(std::string_view line);
  void error(int code, std::string_view detail = {});

 private:
  struct Channel {
    double volt = 0.0, curr = 0.1, load = 10.0;
    bool on = false;
  };
  void reset();
  Channel* channel(Call& c, size_t suffix_index = 0);
  double out_volt(const Channel& ch) const;

  std::mutex mu_;
  Status status_;
  Parser parser_;
  std::array<Channel, kChannels> ch_;
};

}  // namespace scpi
