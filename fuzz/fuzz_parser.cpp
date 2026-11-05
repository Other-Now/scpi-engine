// libFuzzer target. Besides crashes and sanitizer reports, it checks:
//  - every response is empty or exactly one line ending in '\n';
//  - every queued error uses a code the parser is meant to produce;
//  - the error queue drains to "0,No error" within its capacity + 1 reads.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

#include "scpi/instrument.hpp"

namespace {
void fail(const char* what, const std::string& detail) {
  std::fprintf(stderr, "INVARIANT: %s: [%s]\n", what, detail.c_str());
  std::abort();
}

const std::set<int> kCodes = {-102, -104, -108, -109, -113, -114, -120, -131,
                              -151, -222, -224, -350, -363};
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  scpi::PowerSupply psu;
  std::string in(reinterpret_cast<const char*>(data), size);
  size_t start = 0;
  while (start <= in.size()) {
    size_t nl = in.find('\n', start);
    if (nl == std::string::npos) nl = in.size();
    std::string line = in.substr(start, nl - start);
    std::string resp = psu.execute(line);
    if (!resp.empty() && (resp.back() != '\n' || resp.find('\n') != resp.size() - 1))
      fail("response is not one line", resp);
    start = nl + 1;
  }
  for (size_t i = 0;; ++i) {
    if (i > scpi::ErrorQueue::kCapacity) fail("error queue does not drain", "");
    std::string e = psu.execute("SYST:ERR?");
    int code = std::atoi(e.c_str());
    if (code == 0) {
      if (e != "0,\"No error\"\n") fail("bad empty-queue reply", e);
      break;
    }
    if (!kCodes.count(code)) fail("unexpected error code", e);
  }
  return 0;
}
