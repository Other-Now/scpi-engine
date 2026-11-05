# Notes: SCPI, IEEE 488.2, and the decisions in this repo

## The standards, in one paragraph each

- **IEEE 488.2** defines the message syntax that SCPI sits on: program messages (one line, units separated by `;`), response messages (results separated by `;`, terminated by newline), the common commands (`*IDN?`, `*RST`, `*CLS`, `*OPC`, `*ESR?`, `*STB?`, ...), and the status model (Standard Event Status Register, Status Byte).
- **SCPI** (1999) adds the command *tree*: hierarchical headers (`SOURce:VOLTage:LEVel`), short/long forms, optional nodes, numeric suffixes, standard parameter types (`MIN`/`MAX`/`DEF`, `ON`/`OFF`, unit suffixes), the `SYSTem:ERRor?` queue and its negative error codes.
- **Transport** is separate: GPIB, USBTMC, VXI-11, HiSLIP, or a raw TCP socket on port 5025. This repo only does the raw socket, which is the simplest and the one PyVISA calls `::SOCKET`.

## Error code classes

| range | class | ESR bit |
|---|---|---|
| -100…-199 | command error: the parser couldn't understand it | CME (0x20) |
| -200…-299 | execution error: understood but couldn't be done (out of range) | EXE (0x10) |
| -300…-399 | device-specific (queue overflow, input buffer overrun) | DDE (0x08) |
| -400…-499 | query error (response lost or unterminated) | QYE (0x04) |

Codes I emit, and when:
- `-102` syntax: bad character in a header, `VOLT::LEV`, `VOLT 1 2`.
- `-104` data type: a string or `#H1F` where a number was expected.
- `-108` too many parameters.
- `-109` missing parameter.
- `-113` undefined header.
- `-114` suffix out of range.
- `-120` bad number or overflow (`1e999`).
- `-131` wrong unit.
- `-151` unterminated string.
- `-222` out of range.
- `-224` bad enum value (`OUTP MAYBE`).
- `-350` queue overflow.
- `-363` line longer than 64 KiB.

## Decisions worth defending

**Patterns written as in the manual.** `[:SOURce#]:VOLTage[:LEVel][:IMMediate][:AMPLitude]` is registered exactly as an instrument manual prints it.
- Upper-case letters are the short form, `[]` marks an optional node, `#` takes a suffix.
- Matching is a small depth-first search that branches only on optional nodes: at most 2^4 = 16 paths for the longest pattern here, whatever the input.
- A trie would be faster, but at <1 µs per query against a 68 µs round trip it isn't worth it (README, result 2).

**Path context uses what was typed.** After `SOUR2:VOLT 7`, the next unit's prefix is `SOUR2`, i.e. the typed header minus its last node.
- IEEE 488.2 defines it as the parent node in the tree.
- The two differ only when a header ends inside an optional node, and nothing in this tree depends on that.
- A leading `:` resets the path; `*` commands don't change it.
- Classic trap: in `SOUR2:VOLT 1;OUTP2 ON`, the second unit resolves as `SOUR2:OUTP2` and is -113. It needs `;:OUTP2 ON`.

**Command errors stop the line, execution errors don't.** `BAD;VOLT 5` leaves the voltage alone: a parser that's lost can't trust the rest of the line. `VOLT 99;CURR 1` still sets the current: `VOLT 99` was understood, it just couldn't be done.

**One lock per program message.**
- A whole line is atomic, so `VOLT x;VOLT?` reads back x even with other clients connected.
- Two separate lines are not atomic.
- The error queue is per instrument, not per connection, so client B can read client A's errors. Real multi-client instruments behave the same way, and that's why test frameworks usually own the instrument exclusively.

**One thread per client.** An instrument has a handful of clients. A thread each is the simplest correct design and costs nothing at this scale; an event loop would make sense at thousands of connections, which instruments never see.

**Newline framing, with a 64 KiB line cap.**
- Responses go out in a single `send()` with `TCP_NODELAY` set (see the Nagle story).
- Lines over 64 KiB are discarded up to the next newline and reported as -363, and the connection stays usable.

**`std::from_chars` for numbers.** `stod` throws `out_of_range` on `1e999` and depends on the locale. `from_chars` does neither and is in both GCC 11+ and MSVC 2019+.

## The Nagle + delayed-ACK story, step by step

1. The client sends `MEAS:VOLT?\n` and blocks reading until it sees `\n`.
2. The server sends `+5.000000E+00` (segment 1). Nothing is in flight, so Nagle sends it now.
3. The server sends `\n` (segment 2). Segment 1 isn't ACKed yet, so Nagle holds this small segment.
4. The client gets segment 1. Its application sends nothing (it's waiting for `\n`), so there's no data to piggy-back an ACK on. Delayed ACK waits for a second segment or the timer: 40 ms minimum on Linux.
5. The timer fires and the ACK goes out. Nagle releases `\n`, and the client finally returns: about 44 ms per query.

Fix either side: write each response in one `send()`, or set `TCP_NODELAY`. The server does both. Windows loopback didn't reproduce it.

## Packaging

- **Conan 2:** `conanfile.py` builds only the library (`SCPI_BUILD_TOOLS=OFF`) and installs headers plus the static lib. `package_info` declares the CMake target `scpi::scpi` and system libs (`ws2_32` / `pthread`). `test_package/` is a separate consumer that `find_package`s it and runs a query in-process; `conan create .` runs it.
- **NuGet:**
  - `Scpi.Client` targets `netstandard2.0`, so .NET Framework 4.6.1+ and .NET 5+ can both use it.
  - The tests consume the `.nupkg` through a local feed, using `packageSourceMapping` so `Scpi.*` can only come from the local feed.
  - `globalPackagesFolder` is set so a re-packed 1.0.0 isn't served from the user cache.

## Questions I'd expect

- *How would you add a new command?* One `add()` call with the manual's pattern and a lambda. The handler gets typed parameters through `Call::number/boolean/mnemonic`, which raise the right error codes.
- *How would `*OPC` work for a slow command (a sweep)?* Track pending operations. `*OPC` sets the OPC bit when the count hits zero; `*OPC?` blocks the response until then; `*WAI` blocks execution of later commands. Here every command finishes immediately, so they're trivial.
- *Why did the culture bug happen in C#?* String interpolation uses `CurrentCulture`, so under de-DE `1.5` formats as `1,5`, and `,` is the SCPI parameter separator. The fix is to format with `InvariantCulture`.
- *What would you fuzz next?* A differential test, short form vs long form of the same random command must leave identical state, and a structure-aware generator from the registered patterns.
