#include "scpi/instrument.hpp"

#include <algorithm>

namespace scpi {

PowerSupply::PowerSupply() {
  add_common_commands(parser_, status_);
  parser_.add("*IDN?", [](Call& c) { c.result_raw("SCPI-ENGINE,SIM-PSU2,0001,1.0"); });
  parser_.add("*RST", [this](Call&) { reset(); });

  parser_.add("[:SOURce#]:VOLTage[:LEVel][:IMMediate][:AMPLitude]", [this](Call& c) {
    if (Channel* ch = channel(c))
      if (auto v = c.number(0, "V", 0.0, kMaxVolt, 0.0)) ch->volt = *v;
  }, 1);
  parser_.add("[:SOURce#]:VOLTage[:LEVel][:IMMediate][:AMPLitude]?", [this](Call& c) {
    if (Channel* ch = channel(c)) {
      if (c.count() == 0) return c.result(ch->volt);
      if (auto v = c.number(0, "V", 0.0, kMaxVolt, 0.0)) c.result(*v);  // VOLT? MAX
    }
  }, 1);
  parser_.add("[:SOURce#]:CURRent[:LEVel][:IMMediate][:AMPLitude]", [this](Call& c) {
    if (Channel* ch = channel(c))
      if (auto v = c.number(0, "A", 0.0, kMaxCurr, 0.1)) ch->curr = *v;
  }, 1);
  parser_.add("[:SOURce#]:CURRent[:LEVel][:IMMediate][:AMPLitude]?", [this](Call& c) {
    if (Channel* ch = channel(c)) {
      if (c.count() == 0) return c.result(ch->curr);
      if (auto v = c.number(0, "A", 0.0, kMaxCurr, 0.1)) c.result(*v);
    }
  }, 1);

  parser_.add("OUTPut#[:STATe]", [this](Call& c) {
    if (Channel* ch = channel(c))
      if (auto on = c.boolean(0)) ch->on = *on;
  }, 1);
  parser_.add("OUTPut#[:STATe]?", [this](Call& c) {
    if (Channel* ch = channel(c)) c.result(ch->on);
  });
  parser_.add("OUTPut#:MODE?", [this](Call& c) {
    if (Channel* ch = channel(c))
      c.result_raw(!ch->on ? "OFF" : out_volt(*ch) < ch->volt ? "CC" : "CV");
  });

  parser_.add("MEASure#[:SCALar]:VOLTage[:DC]?", [this](Call& c) {
    if (Channel* ch = channel(c)) c.result(out_volt(*ch));
  });
  parser_.add("MEASure#[:SCALar]:CURRent[:DC]?", [this](Call& c) {
    if (Channel* ch = channel(c)) c.result(out_volt(*ch) / ch->load);
  });

  // Not a real instrument command: lets tests change the simulated load.
  parser_.add("SIMulation#:LOAD", [this](Call& c) {
    if (Channel* ch = channel(c))
      if (auto r = c.number(0, "OHM", 0.1, 1e6, 10.0)) ch->load = *r;
  }, 1);
  parser_.add("SIMulation#:LOAD?", [this](Call& c) {
    if (Channel* ch = channel(c)) c.result(ch->load);
  });
}

void PowerSupply::reset() {
  ch_ = {};
}

PowerSupply::Channel* PowerSupply::channel(Call& c, size_t suffix_index) {
  int n = c.suffix(suffix_index);
  if (n < 1 || n > kChannels) {
    c.error(err::HeaderSuffixOutOfRange, std::to_string(n));
    return nullptr;
  }
  return &ch_[static_cast<size_t>(n - 1)];
}

double PowerSupply::out_volt(const Channel& ch) const {
  if (!ch.on) return 0.0;
  return std::min(ch.volt, ch.curr * ch.load);
}

std::string PowerSupply::execute(std::string_view line) {
  std::lock_guard<std::mutex> lk(mu_);
  return parser_.execute(line, status_);
}

void PowerSupply::error(int code, std::string_view detail) {
  std::lock_guard<std::mutex> lk(mu_);
  status_.error(code, detail);
}

}  // namespace scpi
