# scpi-engine

A SCPI command parser and a simulated LAN instrument in C++17, built and tested on Windows and Linux. The repo also has a C# client shipped as a NuGet package, a Conan package for the library, and a PyVISA test suite.

It also has a C# simulation host. The host loads the C++ engine as a DLL through a C ABI and P/Invoke, and runs scripted JSON test scenarios. A TCP proxy injects faults into those scenarios: dropped connections, commands cut mid-line, and late responses that cause timeouts. The scenarios also send out-of-range values. The host's tests found three real bugs: two in the C# client and a use-after-free in the C++ server ([result 5](#5-c-simulation-host-engine-via-pinvoke-scripted-fault-injection)).

SCPI is the text command language that test-and-measurement instruments speak (`MEAS:VOLT:DC?`, `*IDN?`). This repo implements the parser side the way an instrument's firmware would, and puts it behind TCP port 5025 the way LAN instruments do.

```
include/scpi/parser.hpp   command tree, parameter parsing, error queue, status registers
src/parser.cpp            the parser (~510 lines)
src/instrument.cpp        simulated 2-channel bench power supply (CV/CC into a resistive load)
src/server.cpp, net.cpp   multi-client TCP server, Winsock + BSD sockets
bench/bench.cpp           parser throughput, query round-trip latency
fuzz/                     libFuzzer target + a GCC stand-in driver, seed corpus
tests/unit.cpp            70 C++ checks (incl. the server-stop regression)
tests/python/             11 PyVISA tests against the running simulator
clients/dotnet/           Scpi.Client (netstandard2.0, packed to .nupkg) + xUnit tests against the package
include/scpi/scpi_c.h     C ABI over the engine -> scpi_native.dll / libscpi_native.so (9 exports)
src/c_api.cpp             no exceptions across the boundary, caller-owned buffers
tests/capi.c              the C ABI tested from plain C
clients/dotnet/Scpi.SimHost/   C# host: P/Invoke bindings (LibraryImport + SafeHandles), fault proxy,
                               scenario runner, `scpi-simhost run|bench`
clients/dotnet/Scpi.SimHost.Tests/  xUnit: engine, proxy, every scenario, negative controls
scenarios/*.json          7 scripted scenarios (faults, out-of-range values)
conanfile.py, test_package/  Conan 2 package of the library
```

About 1,100 lines of C++ in the library, 160 of C ABI, 400 of tests/fuzz/bench, 270 of C# client, 660 of C# simulation host + 190 of its tests, 220 of Python.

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

### 5. C# simulation host: engine via P/Invoke, scripted fault injection

```
 scenario.json ──> ScenarioRunner (C#)
                     │  send / query / errors           │ engine (state check, bypasses the network)
                     ▼                                  ▼
               Scpi.Client ──TCP──> FaultProxy ──TCP──> scpi_server ─┐
                                    drop after N lines               ├─ scpi_engine  (C++, in-process,
                                    cut mid-command                  │   loaded via P/Invoke)
                                    delay responses                  │
                                                    InstrumentEngine.Execute()
```

Every scenario gets a fresh engine inside the test process. The real client package talks to it through the proxy, and `engine` steps read the instrument's state directly. That is how a scenario tells "the command was lost" apart from "only the reply was lost".

| scenario | fault | what it checks | result |
|---|---|---|---|
| 01 configure and measure | none | CV/CC values, no errors | pass |
| 02 out-of-range values | `VOLT 30.0001`, `-0.1`, `CURR 3.5`, `1e999`, `NaN`, `5 A`, `SOUR3` | -222 / -120 / -104 / -131 / -114, and state unchanged after each | pass |
| 03 drop after the command | cut after line 1 | client sees a disconnect, but the instrument **did** apply `VOLT 12`; after reconnect the host must re-read state, not resend | pass |
| 04 drop mid-command | `VOLT 12.5` cut to `VOLT 1` | the fragment is not executed (voltage stays 5, not 1) | pass |
| 05 timeout | response delayed 600 ms, client timeout 200 ms | the client faults; after reconnect every value is correct | pass (failed on client 1.0.0, see below) |
| 06 slow but in time | 150 ms delay, 1 s timeout | no false timeouts | pass |
| 07 errors survive a drop | drop after `VOLT 99` | the error queue belongs to the instrument: -222 is still there after reconnect | pass |

7/7 scenarios pass on Linux ([`results/scenarios-linux-wsl2.txt`](results/scenarios-linux-wsl2.txt)). xUnit has 19 tests: the engine, the proxy, each scenario as a theory, and two negative controls that check a scenario *can* fail. The suite passed 20 runs in a row after the proxy fix below. Both test projects also run on the Windows CI runner, where the engine is loaded as `scpi_native.dll`.

**Bugs it found**

1. **The client returned the wrong answer after a timeout (Scpi.Client 1.0.0).** One query timed out and its response arrived late. After that, *every* later query returned the answer to an earlier query, and nothing threw ([`results/client-1.0.0-after-timeout.txt`](results/client-1.0.0-after-timeout.txt)):
   ```
   CURR?      -> IOException: ... Connection timed out.
   SIM1:LOAD? -> +5.000000E+00   (expected +10)
   VOLT?      -> +1.000000E+00   (expected +5)
   CURR?      -> +1.000000E+01   (expected +1)
   ```
   Two causes stacked up:
   - SCPI responses have no request id, so the late reply to `CURR?` was taken as the reply to the next query.
   - `ReadLine` reset `_start` but not `_end` before a `Read` that then threw. The next call re-read bytes that had already been returned, which is why `SIM1:LOAD?` got the *older* `VOLT?` answer.

   **Fix (1.1.0):** a timeout throws `ScpiTimeoutException` and marks the client `Faulted`. Every later call throws until the caller reconnects. The buffer is also emptied before each read. Scenario 05 and `TimeoutFaultsTheClient` cover it.

2. **Use-after-free when the host stopped the server (C++).** `Server::stop()` closed the listener, but the client threads were detached and kept a reference to the `PowerSupply`. In `scpi-sim` the process just exits, so this never showed up. In a host that stops the server and frees the engine, the next command from a connected client ran on freed memory ([`results/asan-server-stop-before-fix.txt`](results/asan-server-stop-before-fix.txt), ASan heap-use-after-free in `Server::serve`).
   - The new regression test fails on the old code in 5 of 5 runs, with an ASan stack-use-after-return in 4 of them.
   - **Fix:** the server now tracks its client sockets. `stop()` shuts each one down and waits for the threads to exit.
   - On the C# side, `ServerHandle` holds a `DangerousAddRef` on the engine's `SafeHandle`. Even disposing (or finalizing) the engine first can't free it under a live server. There is a test for that order.

3. **The first fix for bug 2 made `stop()` take 2 minutes on Windows.** After the fix, CI was green on both OSes, but the Windows xUnit run took 4 minutes against 1 s on Linux. Per-test timings showed that the two tests which stop the server with a client still connected took exactly 2 minutes each.
   - On Windows, `shutdown(SD_BOTH)` doesn't complete a `recv()` that is already blocked in another thread. That `recv` only returned when the FIN_WAIT_2 timer, 120 s, tore the connection down.
   - **Fix:** `shutdown` + `CancelIoEx` on each client socket, re-issued every 100 ms while threads remain. The owning thread still closes the socket, so a handle value can't be reused under it.
   - **Result:** those two tests went from 2 m to 2–4 ms, and the suite from 4.0 minutes to 2.2 s.
   - Both the C++ and C# tests now assert that `stop()` takes under 5 s, so a regression fails instead of just running slowly.

4. **The fault proxy itself was flaky.** "Drop after line N" waited 20 ms before closing, and sometimes the response got through in that window: 1 failure in 3 runs. Once a cut is decided, the proxy now discards the response, so the fault means the same thing every time.

**What the P/Invoke boundary costs** (WSL2, i5-9300H, .NET 8, median of 7 batches, 3 runs, [`results/simhost-bench-linux-wsl2.txt`](results/simhost-bench-linux-wsl2.txt)):

| call | ns per call |
|---|---:|
| empty P/Invoke round trip (`scpi_abi_version`) | 3 |
| `engine.Execute("VOLT 5")` from C# | 398–446 |
| `engine.Execute("MEAS:VOLT?")` from C# | 983–1,153 |
| same line, C++ calling the parser directly (same session) | 901–1,931 |
| same query over loopback TCP with Scpi.Client | 84,665–119,176 |

GitHub CI runners, one run each, `MEAS:VOLT?`:

| runner | P/Invoke | in-process | TCP |
|---|---:|---:|---:|
| Ubuntu 24.04 | 2 ns | 743 ns | 27.6 µs |
| Windows Server 2022 | 1 ns | 742 ns | 30.4 µs |

- The boundary is not where the time goes. The calls use `LibraryImport`, which generates the marshalling at compile time. The arguments are a UTF-8 string, a stack buffer and an int.
- Calling from C# costs the same as calling from C++, within this machine's noise. I can't resolve a marshalling overhead below about 100 ns here.
- In-process execution is about 85× faster than the same query over loopback TCP. That's why the host runs scenario state checks in-process.

**C ABI design points.**
- Exceptions never cross the boundary; they come back as `SCPI_E_INTERNAL`.
- Responses go into a buffer the caller owns. If the buffer is too small, the call returns the needed length and the caller fetches the response with `scpi_engine_last_response`, which is per thread. A naive "call again with a bigger buffer" would execute the command twice: a test runs 20 `SYST:ERR?` in one line to check that nothing is popped twice.
- The library is built with hidden visibility, so only the 9 `scpi_*` functions are exported, on Linux (`nm -D`) and Windows (`dumpbin -exports`) alike.
- The host checks `scpi_abi_version()` before using anything.
- A `\0` inside a C# string would silently truncate the command at the C boundary, so `Execute` rejects it.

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

# C# simulation host (needs the C ABI library from the CMake build)
export SCPI_NATIVE=$PWD/build/libscpi_native.so    # build\Release\scpi_native.dll on Windows
dotnet test clients/dotnet/Scpi.SimHost.Tests
dotnet run --project clients/dotnet/Scpi.SimHost -c Release -- run scenarios
dotnet run --project clients/dotnet/Scpi.SimHost -c Release -- bench

python scripts/bench.py build          # build/Release on Windows
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DSCPI_FUZZ=ON && cmake --build build-fuzz
./build-fuzz/fuzz-parser fuzz/corpus -max_total_time=300
```

The .NET tests reference the **packed** `Scpi.Client` from the local feed in `clients/dotnet/nuget.config`, not the project, so they test what ships. That config also points the package cache at `build/nuget-packages`: NuGet caches by version, and a re-packed `1.0.0` would otherwise be served stale from `~/.nuget/packages`.

## CI

GitHub Actions, `ubuntu-24.04` and `windows-2022`:
- CMake build, the C++ unit tests and the C ABI test (Linux also runs both under ASan + UBSan);
- the PyVISA tests;
- NuGet pack, then the .NET client tests against the package;
- the simulation host's xUnit tests, the scenario run and the P/Invoke benchmark;
- `conan create`;
- the network benchmark.

Results are uploaded as artifacts. A separate job runs the clang libFuzzer target for 5 minutes under ASan + UBSan.

## Not done

- **No real instrument.** The simulator follows SCPI-99 and IEEE 488.2 as far as listed above. It hasn't been checked against Keysight hardware or a conformance suite.
- **No VXI-11 or HiSLIP**, only the raw socket. No USBTMC or GPIB.
- **Not implemented:** `*SRE`/service requests, block data (`#3...`), non-decimal numbers (`#H1F` is rejected with -104), and `*OPC` tracking for overlapped commands. Every command here completes immediately.
- **The parser isn't a full IEEE 488.2 grammar:** it ignores `;;` and doesn't report -410/-420 query errors.
- **Simulation host limits.**
  - Faults are injected at the TCP level on loopback, not on a real network: no packet loss, reordering or half-open connections.
  - The client recovers from a timeout by reconnecting. It does not send a device clear, which raw sockets don't have (VXI-11 and HiSLIP do).
  - There's no reconnect-and-retry policy: the scenarios show *why* a blind retry is wrong (03), but the host leaves the decision to the test.
  - The P/Invoke benchmark ran on WSL2 locally. Windows numbers come only from CI.
