# scpi-engine

A SCPI command parser and a simulated LAN instrument in C++17, built and tested on Windows and Linux. The repo also has a C# client shipped as a NuGet package, a Conan package for the library, and a PyVISA test suite.

SCPI is the text command language that test-and-measurement instruments speak (`MEAS:VOLT:DC?`, `*IDN?`). This repo implements the parser side the way an instrument's firmware would, and puts it behind TCP port 5025 the way LAN instruments do.

```
include/scpi/parser.hpp   command tree, parameter parsing, error queue, status registers
src/parser.cpp            the parser (~510 lines)
src/instrument.cpp        simulated 2-channel bench power supply (CV/CC into a resistive load)
src/server.cpp, net.cpp   multi-client TCP server, Winsock + BSD sockets
bench/bench.cpp           parser throughput, query round-trip latency
fuzz/                     libFuzzer target + a GCC stand-in driver, seed corpus
tests/unit.cpp            65 C++ checks
tests/python/             11 PyVISA tests against the running simulator
clients/dotnet/           Scpi.Client (netstandard2.0, packed to .nupkg) + xUnit tests against the package
conanfile.py, test_package/  Conan 2 package of the library
```

About 1,100 lines of C++ in the library, 400 of tests/fuzz/bench, 270 of C#, 220 of Python.

## What the parser handles

| | Example | Notes |
|---|---|---|
| Short and long forms, any case | `VOLT`, `voltage`, `Volt` | `VOLTA` and `VOL` are rejected (-113); only the two forms are legal |
| Optional nodes | `SOUR1:VOLT:LEV:IMM:AMPL 5` = `VOLT 5` | Patterns are registered as written in a manual: `[:SOURce#]:VOLTage[:LEVel][:IMMediate][:AMPLitude]` |
| Numeric suffixes (channels) | `SOUR2:VOLT 3`, `OUTP2 ON`, `MEAS2:CURR?` | missing = 1; out of range = -114 |
| Compound messages and path context | `SOUR2:VOLT 7;CURR 0.5` sets channel 2's current | IEEE 488.2 rule: after `SOUR2:VOLT` the path is `SOUR2`; a leading `:` resets it; `*` commands leave it alone |
| Several queries in one line | `MEAS2:VOLT?;CURR?` → `+5.0E+00;+5.0E-01` | one response message, results joined by `;` |
| Parameters | numbers with exponents, `MIN`/`MAX`/`DEF`, `ON`/`OFF`, quoted strings with `''` escapes | `;` inside a string is data |
| Unit suffixes | `1500 mV`, `200MA` (milliamps), `1 kOHM` | SCPI rule: `M` is milli, `MA` mega, except `MHZ`/`MOHM` |
| Common commands | `*IDN? *RST *CLS *ESE *ESR? *OPC *OPC? *STB? *TST? *WAI` | |
| Error queue | `SYST:ERR?` → `-113,"Undefined header;FOO"` | standard SCPI-99 codes; 20 deep; overflow turns the newest into -350 |
| Status registers | `*ESR?` CME/EXE bits, `*STB?` error-available and ESB summary | |
| Error policy | A command error (-1xx) discards the rest of the line; an execution error (-2xx) doesn't | |

Error codes produced: -102, -104, -108, -109, -113, -114, -120, -131, -151, -222, -224, -350, -363.

## Results

### 1. A 44 ms stall per query, on Linux only

The server can write a response either in one `send()` or as the text and then the `\n` terminator separately (`--split-writes`, which is what naive code that does `send(resp); send("\n")` does). Combined with Nagle's algorithm (TCP_NODELAY off), the second write waits for the client's ACK of the first. The client is blocked waiting for the `\n`, so it has nothing to piggy-back the ACK on, and its delayed-ACK timer (40 ms minimum on Linux) decides.

Query round-trip latency, `MEAS:VOLT?`, 1 client × 2000 queries, loopback ([`results/`](results/)):

| server writes | TCP_NODELAY | Linux (WSL2) p50 | Linux qps | Windows 11 p50 | Windows qps |
|---|---|---:|---:|---:|---:|
| one `send()` | on (default) | 68 µs | 13,303 | 45 µs | 20,040 |
| text, then `\n` | on | 86 µs | 10,616 | 52 µs | 17,685 |
| one `send()` | off | 67 µs | 14,028 | 45 µs | 18,872 |
| text, then `\n` | **off** | **44,023 µs** | **23** | 52 µs | 17,965 |

- **Reproduced in CI on GitHub's runners** (500 queries, [run 41974154097](https://github.com/Other-Now/scpi-engine/actions/runs/41974154097)):
  - Ubuntu 24.04 (native Linux, not WSL): p50 **41.0 ms**, 24 qps, against 31.8 µs and 29,396 qps with the default writes.
  - Windows Server 2022: 31.0 µs and 27,823 qps, no stall.
- On Linux the bad combination is **580× slower**, and every single query pays it: p50 44.0 ms, p99 48.1 ms, in all three runs I did. 8 clients don't help (181 qps total).
- Either fix alone is enough: one write per response, or TCP_NODELAY.
- **Windows loopback doesn't show it at all.** A developer on Windows would never see this bug; the Linux test rig would. (Only loopback was measured on Windows. Over a real network Windows also delays ACKs, so don't assume it's immune.)
- The server does both fixes by default. `--split-writes --no-nodelay` keeps the bug reachable for the benchmark.

### 2. Parser cost vs. network cost

In-process, Release, i5-9300H:

| line | Linux (GCC 13) | Windows (MSVC 19.44) |
|---|---:|---:|
| `*IDN?` | 212 ns | 387 ns |
| `MEAS:VOLT?` | 792 ns | 1,531 ns |
| `SOUR2:VOLT 3.3;CURR 0.5` | 829 ns | 1,811 ns |
| `SOURce1:VOLTage:LEVel:IMMediate:AMPLitude 1500 mV;:OUTPut1:STATe ON;:MEASure1:SCALar:CURRent:DC?` | 2,233 ns | 3,439 ns |

The parser scans the registered patterns linearly and allocates per component. A typical query costs under 1 µs to parse, about 1% of a 68 µs loopback round trip and far less of a real network's, so I left it simple instead of building a trie. The network numbers above are what a test script feels.

With 8 concurrent clients the server sustained 60–99k queries/s on loopback (one thread per client, one lock per line). The 8-client numbers are noisier than the 1-client ones, especially under WSL2 (one Linux run got 30k qps with a 4.3 ms p99).

### 3. Fuzzing

| run | inputs | result |
|---|---:|---|
| GCC 13 + ASan + UBSan, stand-in mutation driver, 2 min, seed 1 | 501,760 | no crash, no invariant failure |
| same, 10 min, seed 2 ([`results/fuzz-gcc-asan-600s.txt`](results/fuzz-gcc-asan-600s.txt)) | 2,952,192 | no crash, no invariant failure |
| clang libFuzzer (coverage-guided) + ASan + UBSan, 5 min, CI | 2,244,033 | no crash, no invariant failure |

Beyond crashes, the target checks that every response is exactly one line, that every queued error code is one the parser is meant to produce, and that the queue drains within 21 reads. **The fuzzer found nothing.** The things that usually break hand-written parsers were designed out up front rather than found: numbers go through `std::from_chars` (no `stod` exceptions on `1e999`; reported as -120), suffix digits are range-checked (`SOUR99999999999999` is -114, not an overflow), and pattern matching branches only on optional nodes, so its cost doesn't depend on input length. The stand-in driver isn't coverage-guided; the CI libFuzzer run is, and it agrees.

### 4. What the client-side tests caught

- **PyVISA `write()` returns before the instrument has run the command.** Two clients' tests raced until each `write` was followed by `*OPC?`. That's the standard synchronisation, and the tests now use it.
- **A line is atomic, two lines are not.** Four clients each running `SOUR2:VOLT x;VOLT?` 300 times always read back their own value (one lock per program message). Split into two messages, another client's set lands in between. The error queue is also shared across clients, as on a real instrument; there's a test for each.
- **Culture-dependent number formatting in C#.** Under `de-DE`, `$"VOLT {1.5}"` sends `VOLT 1,5`, which the instrument parses as two parameters: -108 *Parameter not allowed*. The client has `WriteInvariant(FormattableString)`, parses with `InvariantCulture`, and has a test that switches the thread culture.
- **`windows.h` `min`/`max` macros** broke `std::min` the first time this built with MSVC; `net.hpp` defines `NOMINMAX` before including Winsock.

## Build and run

Linux:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build
./build/scpi-sim --port 5025
```

Windows (Visual Studio 2022 or Build Tools):

```bat
cmake -S . -B build
cmake --build build --config Release
build\Release\scpi-sim.exe --port 5025
```

Then from anywhere:

```python
import pyvisa
psu = pyvisa.ResourceManager("@py").open_resource("TCPIP0::127.0.0.1::5025::SOCKET",
                                                 read_termination="\n", write_termination="\n")
psu.write("SOUR1:VOLT 12;CURR 500 mA;:OUTP1 ON")
print(psu.query("MEAS1:VOLT?;CURR?;:OUTP1:MODE?"))   # +5.000000E+00;+5.000000E-01;CC
print(psu.query("SYST:ERR?"))                        # 0,"No error"
```

Tests and packages:

```sh
pip install pyvisa pyvisa-py pytest conan
SCPI_SIM=build/scpi-sim python -m pytest tests/python

dotnet pack clients/dotnet/ScpiClient -c Release -o artifacts/nuget   # -> Scpi.Client.1.0.0.nupkg
SCPI_SIM=$PWD/build/scpi-sim dotnet test clients/dotnet/ScpiClient.Tests

conan profile detect && conan create .                                # builds + runs test_package

python scripts/bench.py build          # build/Release on Windows
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DSCPI_FUZZ=ON && cmake --build build-fuzz
./build-fuzz/fuzz-parser fuzz/corpus -max_total_time=300
```

The .NET tests reference the **packed** `Scpi.Client` from the local feed in `clients/dotnet/nuget.config`, not the project, so they test what ships. That config also points the package cache at `build/nuget-packages`: NuGet caches by version, and a re-packed `1.0.0` would otherwise be served stale from `~/.nuget/packages`.

## CI

GitHub Actions, `ubuntu-24.04` and `windows-2022`: CMake build, C++ unit tests, PyVISA tests, NuGet pack + .NET tests against the package, `conan create`, and the benchmark (uploaded as an artifact). A separate job runs the clang libFuzzer target for 5 minutes under ASan + UBSan.

## Not done

- **No real instrument.** The simulator follows SCPI-99 and IEEE 488.2 as far as listed above. It hasn't been checked against Keysight hardware or a conformance suite.
- **No VXI-11 or HiSLIP**, only the raw socket. No USBTMC or GPIB.
- **Not implemented:** `*SRE`/service requests, block data (`#3...`), non-decimal numbers (`#H1F` is rejected with -104), and `*OPC` tracking for overlapped commands. Every command here completes immediately.
- **The parser isn't a full IEEE 488.2 grammar:** it ignores `;;` and doesn't report -410/-420 query errors.
