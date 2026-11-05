// Stand-in for libFuzzer where clang isn't available (built with GCC +
// ASan/UBSan). Mutates a seed corpus with byte edits, SCPI dictionary
// tokens and splices, and calls LLVMFuzzerTestOneInput.
//   fuzz-driver <seconds> <corpus-dir> [seed]
#include <sanitizer/common_interface_defs.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

namespace {
std::string current;

void dump_current() {
  std::ofstream("crash-input", std::ios::binary) << current;
  std::fprintf(stderr, "input saved to ./crash-input (%zu bytes)\n", current.size());
}

const char* kDict[] = {":",  ";",    ",",     "?",    "*",     "\n",   " ",     "'",   "\"",  "#",
                       "SOUR", "SOURce", "VOLT", "VOLTage", "CURR", "LEV", "IMM", "AMPL", "OUTP", "STAT",
                       "MEAS", "SCAL", "DC",  "MODE", "SIM",  "LOAD", "SYST", "ERR", "COUN", "NEXT",
                       "*IDN?", "*RST", "*CLS", "*ESE", "*ESR?", "*OPC?", "*STB?", "MIN", "MAX", "DEF",
                       "ON", "OFF", "mV", "MA", "kOHM", "E", "e-", "1e308", "1e999", "0.", ".5",
                       "2", "99999999999", "-", "+", "\t", "\r"};
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <seconds> <corpus-dir> [seed]\n", argv[0]);
    return 2;
  }
  double secs = std::atof(argv[1]);
  std::mt19937_64 rng(argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 1);
  __sanitizer_set_death_callback(dump_current);

  std::vector<std::string> corpus;
  for (auto& f : std::filesystem::directory_iterator(argv[2])) {
    std::ifstream in(f.path(), std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    corpus.push_back(ss.str());
  }
  if (corpus.empty()) corpus.push_back("*IDN?");

  auto pick = [&](size_t n) { return n ? static_cast<size_t>(rng() % n) : 0; };
  auto t0 = std::chrono::steady_clock::now();
  uint64_t execs = 0;
  for (;;) {
    if ((execs & 1023) == 0 &&
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > secs)
      break;
    current = corpus[pick(corpus.size())];
    int edits = 1 + static_cast<int>(pick(8));
    for (int e = 0; e < edits; ++e) {
      size_t at = pick(current.size() + 1);
      switch (pick(6)) {
        case 0: if (!current.empty()) current[pick(current.size())] = static_cast<char>(rng()); break;
        case 1: current.insert(at, kDict[pick(sizeof kDict / sizeof *kDict)]); break;
        case 2: if (!current.empty()) current.erase(at, pick(8)); break;
        case 3: current.insert(at, 1, static_cast<char>(rng())); break;
        case 4: { const std::string& o = corpus[pick(corpus.size())]; size_t s = pick(o.size() + 1);
                  current.insert(at, o.substr(s, pick(o.size() - s + 1))); break; }
        case 5: current.insert(at, current.substr(0, pick(current.size() + 1))); break;
      }
    }
    if (current.size() > 4096) current.resize(4096);
    LLVMFuzzerTestOneInput(reinterpret_cast<const uint8_t*>(current.data()), current.size());
    ++execs;
    // Keep some mutated inputs so edits compound over time.
    if (corpus.size() < 4096 && pick(64) == 0) corpus.push_back(current);
  }
  double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("FUZZ execs=%llu secs=%.1f execs_per_sec=%.0f corpus=%zu crashes=0\n",
              static_cast<unsigned long long>(execs), el, execs / el, corpus.size());
  return 0;
}
