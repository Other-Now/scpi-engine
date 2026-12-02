// Parser and instrument unit tests. No framework: CHECK records failures
// and main() returns non-zero if any failed.
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

#include "scpi/instrument.hpp"
#include "scpi/parser.hpp"
#include "scpi/server.hpp"

namespace {
int failures = 0;
int checks = 0;

#define CHECK_EQ(a, b)                                                                        \
  do {                                                                                        \
    ++checks;                                                                                 \
    auto va = (a);                                                                            \
    auto vb = (b);                                                                            \
    if (!(va == vb)) {                                                                        \
      ++failures;                                                                             \
      std::printf("%s:%d: CHECK_EQ(%s, %s) failed\n", __FILE__, __LINE__, #a, #b);           \
    }                                                                                         \
  } while (0)

using scpi::PowerSupply;
using std::string;

// Executes `cmd`, then returns the first queued error as "code" ("0" if none)
// and empties the queue.
string err_after(PowerSupply& p, const string& cmd) {
  p.execute(cmd);
  string first = p.execute("SYST:ERR?");
  while (p.execute("SYST:ERR:COUN?") != "0\n") p.execute("SYST:ERR?");
  return first.substr(0, first.find(','));
}

void short_long_and_case() {
  PowerSupply p;
  CHECK_EQ(p.execute("*IDN?"), string("SCPI-ENGINE,SIM-PSU2,0001,1.0\n"));
  p.execute("VOLT 5");
  CHECK_EQ(p.execute("VOLT?"), string("+5.000000E+00\n"));
  p.execute("source1:voltage:level:immediate:amplitude 6");
  CHECK_EQ(p.execute("SOURce:VOLTage?"), string("+6.000000E+00\n"));
  p.execute("Volt:Lev 7");
  CHECK_EQ(p.execute("volt?"), string("+7.000000E+00\n"));
  // Only the short or the long form is valid, nothing in between.
  CHECK_EQ(err_after(p, "VOLTA 5"), string("-113"));
  CHECK_EQ(err_after(p, "VOL 5"), string("-113"));
  CHECK_EQ(err_after(p, "BOGUS"), string("-113"));
}

void numeric_suffixes() {
  PowerSupply p;
  p.execute("SOUR2:VOLT 3");
  CHECK_EQ(p.execute("SOUR2:VOLT?"), string("+3.000000E+00\n"));
  CHECK_EQ(p.execute("SOUR1:VOLT?"), string("+0.000000E+00\n"));
  CHECK_EQ(err_after(p, "SOUR3:VOLT 1"), string("-114"));
  CHECK_EQ(err_after(p, "SOUR0:VOLT 1"), string("-114"));
  CHECK_EQ(err_after(p, "SOUR99999999999999:VOLT 1"), string("-114"));
  CHECK_EQ(err_after(p, "SOUR:VOLT2 1"), string("-113"));  // VOLTage takes no suffix
  p.execute("OUTP2 ON");
  CHECK_EQ(p.execute("OUTP2?;OUTP1?"), string("1;0\n"));
}

void compound_and_path_context() {
  PowerSupply p;
  // After SOUR2:VOLT the path is SOUR2, so CURR means SOUR2:CURR.
  p.execute("SOUR2:VOLT 7;CURR 0.5");
  CHECK_EQ(p.execute("SOUR2:CURR?"), string("+5.000000E-01\n"));
  CHECK_EQ(p.execute("SOUR1:CURR?"), string("+1.000000E-01\n"));
  // A leading ':' resets the path; common commands leave it alone.
  p.execute("SOUR2:VOLT 1;:OUTP2 ON;*OPC;:SOUR2:CURR 0.2;VOLT 2");
  CHECK_EQ(p.execute("OUTP2?;:SOUR2:CURR?;VOLT?"), string("1;+2.000000E-01;+2.000000E+00\n"));
  CHECK_EQ(p.execute("MEAS2:VOLT?;CURR?"), string("+2.000000E+00;+2.000000E-01\n"));
  // Without the ':' the second unit is looked up under SOUR2 and fails.
  CHECK_EQ(err_after(p, "SOUR2:VOLT 1;OUTP2 ON"), string("-113"));
  // OUTP2 is a top-level leaf, so the path after it is the root again.
  CHECK_EQ(err_after(p, "OUTP2 ON;SOUR2:VOLT 3"), string("0"));
}

void command_error_discards_rest_of_line() {
  PowerSupply p;
  CHECK_EQ(p.execute("BAD;VOLT 5;VOLT?"), string(""));
  CHECK_EQ(p.execute("VOLT?"), string("+0.000000E+00\n"));
  CHECK_EQ(err_after(p, "*CLS"), string("0"));
  // An execution error (-222) does not stop the rest of the line.
  CHECK_EQ(p.execute("VOLT 99;CURR 1;CURR?"), string("+1.000000E+00\n"));
  CHECK_EQ(err_after(p, ""), string("-222"));
}

void parameters_and_units() {
  PowerSupply p;
  p.execute("VOLT 1500 mV");
  CHECK_EQ(p.execute("VOLT?"), string("+1.500000E+00\n"));
  p.execute("CURR 200MA");  // milliamp: SCPI strips the base unit first
  CHECK_EQ(p.execute("CURR?"), string("+2.000000E-01\n"));
  p.execute("VOLT 2.5E1");
  CHECK_EQ(p.execute("VOLT?"), string("+2.500000E+01\n"));
  p.execute("VOLT MAX");
  CHECK_EQ(p.execute("VOLT?;VOLT? MIN"), string("+3.000000E+01;+0.000000E+00\n"));
  p.execute("SIM:LOAD 1 kOHM");
  CHECK_EQ(p.execute("SIM:LOAD?"), string("+1.000000E+03\n"));
  CHECK_EQ(err_after(p, "VOLT 2 A"), string("-131"));
  CHECK_EQ(err_after(p, "VOLT 31"), string("-222"));
  CHECK_EQ(err_after(p, "VOLT -1"), string("-222"));
  CHECK_EQ(err_after(p, "VOLT"), string("-109"));
  CHECK_EQ(err_after(p, "VOLT 1,2"), string("-108"));
  CHECK_EQ(err_after(p, "VOLT 1,"), string("-109"));
  CHECK_EQ(err_after(p, "VOLT 'x'"), string("-104"));
  CHECK_EQ(err_after(p, "VOLT #H1F"), string("-104"));
  CHECK_EQ(err_after(p, "VOLT 1e999"), string("-120"));
  CHECK_EQ(err_after(p, "VOLT ."), string("-120"));
  CHECK_EQ(err_after(p, "VOLT 'unterminated"), string("-151"));
  CHECK_EQ(err_after(p, "OUTP MAYBE"), string("-224"));
  CHECK_EQ(err_after(p, "VOLT$ 5"), string("-102"));
  CHECK_EQ(err_after(p, "VOLT::LEV 5"), string("-102"));
  CHECK_EQ(err_after(p, "VOLT 1 2"), string("-102"));
}

void strings_and_separators() {
  scpi::Parser parser;
  scpi::Status st;
  string seen;
  parser.add("DISPlay:TEXT", [&](scpi::Call& c) { seen = c.param(0)->text; }, 1);
  parser.add("DISPlay:TEXT?", [&](scpi::Call& c) { c.result_string(seen); });
  // ';' inside a string is data, and doubled quotes are an escaped quote.
  parser.execute("DISP:TEXT 'a;b''c';TEXT?", st);
  CHECK_EQ(seen, string("a;b'c"));
  CHECK_EQ(parser.execute("DISP:TEXT \"say \"\"hi\"\"\";TEXT?", st), string("\"say \"\"hi\"\"\"\n"));
  CHECK_EQ(st.errors.size(), size_t(0));
}

void error_queue_and_status() {
  PowerSupply p;
  CHECK_EQ(p.execute("*ESR?"), string("128\n"));  // power-on bit
  CHECK_EQ(p.execute("*ESR?"), string("0\n"));
  CHECK_EQ(p.execute("SYST:ERR?"), string("0,\"No error\"\n"));
  p.execute("FOO");
  CHECK_EQ(p.execute("*STB?"), string("4\n"));
  CHECK_EQ(p.execute("SYST:ERR?"), string("-113,\"Undefined header;FOO\"\n"));
  CHECK_EQ(p.execute("*ESR?"), string("32\n"));
  p.execute("VOLT 50");
  CHECK_EQ(p.execute("*ESR?"), string("16\n"));
  p.execute("*ESE 16");
  p.execute("VOLT 50");
  CHECK_EQ(p.execute("*STB?"), string("36\n"));  // EAV + ESB
  p.execute("*CLS");
  CHECK_EQ(p.execute("*STB?;SYST:ERR:COUN?"), string("0;0\n"));
  for (int i = 0; i < 25; ++i) p.execute("FOO" + std::to_string(i));
  CHECK_EQ(p.execute("SYST:ERR:COUN?"), string("20\n"));
  CHECK_EQ(p.execute("SYST:ERR?"), string("-113,\"Undefined header;FOO0\"\n"));
  for (int i = 0; i < 18; ++i) p.execute("SYST:ERR?");
  CHECK_EQ(p.execute("SYST:ERR?"), string("-350,\"Queue overflow\"\n"));
  CHECK_EQ(p.execute("SYST:ERR?"), string("0,\"No error\"\n"));
}

void cv_cc_model() {
  PowerSupply p;
  p.execute("VOLT 10;CURR 0.5;:OUTP ON");  // 10 ohm load would draw 1 A
  CHECK_EQ(p.execute("OUTP:MODE?"), string("CC\n"));
  CHECK_EQ(p.execute("MEAS:VOLT?;CURR?"), string("+5.000000E+00;+5.000000E-01\n"));
  p.execute("CURR 2");
  CHECK_EQ(p.execute("OUTP:MODE?;:MEAS:VOLT:DC?"), string("CV;+1.000000E+01\n"));
  p.execute("*RST");
  CHECK_EQ(p.execute("OUTP:MODE?;:VOLT?"), string("OFF;+0.000000E+00\n"));
}
// Regression: stop() used to leave detached client threads holding a
// reference to the PowerSupply (ASan heap-use-after-free once the engine was
// embedded and destroyed; results/asan-server-stop-before-fix.txt).
void server_stop_closes_clients() {
  auto psu = std::make_unique<PowerSupply>();
  scpi::ServerOptions opt;
  opt.port = 0;
  scpi::Server srv(*psu, opt);
  CHECK_EQ(srv.listen(), true);
  std::thread acceptor([&] { srv.run(); });
  scpi::net::socket_t c = scpi::net::connect_tcp("127.0.0.1", srv.port());
  char buf[256];
  scpi::net::send_all(c, "*IDN?\n");
  CHECK_EQ(scpi::net::recv_some(c, buf, sizeof buf) > 0, true);
  auto t0 = std::chrono::steady_clock::now();
  srv.stop();
  acceptor.join();
  // Windows once took 120 s here (blocked recv not woken by shutdown).
  CHECK_EQ(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5), true);
  CHECK_EQ(srv.clients(), 0);
  if (srv.clients() == 0) {  // else the client thread is still live; recv would block
    psu.reset();
    CHECK_EQ(scpi::net::recv_some(c, buf, sizeof buf), 0L);  // server side closed
  }
  scpi::net::close(c);
}
}  // namespace

int main() {
  short_long_and_case();
  numeric_suffixes();
  compound_and_path_context();
  command_error_discards_rest_of_line();
  parameters_and_units();
  strings_and_separators();
  error_queue_and_status();
  cv_cc_model();
  server_stop_closes_clients();
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
