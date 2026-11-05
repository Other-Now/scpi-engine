// Builds against the installed package and drives the instrument in-process.
#include <cstdio>

#include "scpi/instrument.hpp"

int main() {
  scpi::PowerSupply psu;
  psu.execute("VOLT 5;CURR 1;:OUTP ON");
  std::string r = psu.execute("*IDN?;:MEAS:VOLT?");
  std::printf("consumer: %s", r.c_str());
  return r == "SCPI-ENGINE,SIM-PSU2,0001,1.0;+5.000000E+00\n" ? 0 : 1;
}
