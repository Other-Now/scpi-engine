using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using Scpi;
using Scpi.SimHost;
using Xunit;

namespace Scpi.SimHost.Tests
{
    // SCPI_NATIVE must point at the built scpi_native library (CI sets it).

    public class EngineTests
    {
        [Fact]
        public void ExecutesInProcess()
        {
            using var e = new InstrumentEngine();
            Assert.Equal("", e.Execute("VOLT 5;CURR 1;:OUTP ON"));
            Assert.Equal("+5.000000E+00;+1.000000E+00", e.Execute("VOLT?;CURR?"));
            Assert.Equal("0,\"No error\"", e.Execute("SYST:ERR?"));
        }

        [Fact]
        public void LongResponseIsFetchedNotReExecuted()
        {
            using var e = new InstrumentEngine();
            // 40 queries -> ~560 bytes, more than the 256-byte first buffer.
            // Each SYST:ERR? pops one entry, so re-running the line would show
            // up as missing errors.
            for (int i = 0; i < 20; i++) e.Execute("VOLT 99");
            // ";:" resets the path; a bare second "SYST:ERR?" would resolve
            // as SYST:SYST:ERR? (-113) and discard the rest of the line.
            string line = string.Join(";", Enumerable.Repeat(":SYST:ERR?", 20)) + ";" +
                          string.Join(";", Enumerable.Repeat("*IDN?", 20));
            string r = e.Execute(line);
            Assert.True(r.Length > 256);
            Assert.Equal(20, r.Split(';').Count(p => p.StartsWith("-222", StringComparison.Ordinal)));
            Assert.Equal("0,\"No error\"", e.Execute("SYST:ERR?"));
        }

        [Fact]
        public void RejectsEmbeddedNul()
        {
            using var e = new InstrumentEngine();
            // Marshalled as a C string, "VOLT 5\0;VOLT 9" would silently become "VOLT 5".
            Assert.Throws<ArgumentException>(() => e.Execute("VOLT 5\0;VOLT 9"));
        }

        [Fact]
        public void ParallelCallersShareOneInstrument()
        {
            using var e = new InstrumentEngine();
            // One line is atomic in the engine, so each task reads back its own value.
            var wrong = Enumerable.Range(1, 8).AsParallel().WithDegreeOfParallelism(8).SelectMany(n =>
                Enumerable.Range(0, 2000).Select(_ => e.Execute($"SIM1:LOAD {n};LOAD?"))
                          .Where(r => double.Parse(r, System.Globalization.CultureInfo.InvariantCulture) != n)
                          .ToList()).ToList();
            Assert.Empty(wrong);
        }

        [Fact]
        public void EngineDisposedBeforeServerStaysAliveUntilServerStops()
        {
            var e = new InstrumentEngine();
            var server = e.StartServer();
            using var c = new ScpiClient("127.0.0.1", server.Port);
            c.Write("VOLT 3");
            // Wrong order on purpose. The server holds a reference on the
            // engine handle, so the native engine is not freed yet...
            e.Dispose();
            Assert.Equal(3.0, c.QueryDouble("VOLT?"));
            // ...and is freed only after the server has closed its clients.
            server.Dispose();
            Assert.Throws<System.IO.IOException>(() => c.Query("VOLT?"));
        }

        [Fact]
        public void ServerStopClosesConnectedClients()
        {
            using var e = new InstrumentEngine();
            var server = e.StartServer();
            using var c = new ScpiClient("127.0.0.1", server.Port);
            Assert.StartsWith("SCPI-ENGINE", c.Query("*IDN?"));
            Assert.Equal(1, server.Clients);
            var sw = System.Diagnostics.Stopwatch.StartNew();
            server.Dispose();  // returns only once the client thread has exited
            // Windows once took 120 s here: shutdown() didn't wake the blocked recv.
            Assert.True(sw.Elapsed < TimeSpan.FromSeconds(5), $"stop took {sw.Elapsed}");
            Assert.Throws<System.IO.IOException>(() => c.Query("*IDN?"));
        }
    }

    public class FaultProxyTests
    {
        [Fact]
        public void PassesTrafficThroughUnchanged()
        {
            using var e = new InstrumentEngine();
            using var s = e.StartServer();
            using var p = new FaultProxy(s.Port);
            using var c = new ScpiClient("127.0.0.1", p.Port);
            c.Write("VOLT 4");
            Assert.Equal(4.0, c.QueryDouble("VOLT?"));
            Assert.Equal(0, p.Drops);
        }

        [Fact]
        public void DropsAfterTheNthLine()
        {
            using var e = new InstrumentEngine();
            using var s = e.StartServer();
            using var p = new FaultProxy(s.Port);
            using var c = new ScpiClient("127.0.0.1", p.Port);
            p.Set(FaultKind.DropAfterLines, 2);
            c.Write("VOLT 1");
            c.Write("VOLT 2");  // line 2 reaches the instrument, then the cut
            Assert.ThrowsAny<IOException>(() => c.Query("VOLT?"));
            Assert.Equal("+2.000000E+00", e.Execute("VOLT?"));
            Assert.Equal(1, p.Drops);
        }

        [Fact]
        public void DelayedResponseTimesOutAndFaultsTheClient()
        {
            using var e = new InstrumentEngine();
            using var s = e.StartServer();
            using var p = new FaultProxy(s.Port);
            using var c = new ScpiClient("127.0.0.1", p.Port, timeoutMs: 100);
            p.Set(FaultKind.DelayResponses, 400);
            Assert.Throws<ScpiTimeoutException>(() => c.Query("VOLT?"));
            Assert.Throws<InvalidOperationException>(() => c.Query("VOLT?"));
        }
    }

    public class ScenarioTests
    {
        public static IEnumerable<object[]> Files() =>
            Directory.GetFiles(Path.Combine(AppContext.BaseDirectory, "scenarios"), "*.json")
                     .OrderBy(f => f, StringComparer.Ordinal)
                     .Select(f => new object[] { Path.GetFileName(f) });

        [Theory]
        [MemberData(nameof(Files))]
        public void ScenarioPasses(string file)
        {
            var r = ScenarioRunner.Run(Scenario.Load(Path.Combine(AppContext.BaseDirectory, "scenarios", file)));
            Assert.True(r.Passed, r.Failure);
        }

        [Fact]
        public void AWrongExpectationFailsTheScenario()
        {
            // The runner must be able to fail: same steps, one wrong value.
            var s = new Scenario
            {
                Name = "negative control",
                Steps =
                {
                    new Step { Do = "send", Line = "VOLT 5" },
                    new Step { Do = "engine", Line = "VOLT?", Expect = "6" },
                },
            };
            var r = ScenarioRunner.Run(s);
            Assert.False(r.Passed);
            Assert.Contains("expected '6'", r.Failure);
        }

        [Fact]
        public void AnUnexpectedSuccessFailsTheScenario()
        {
            var s = new Scenario
            {
                Name = "negative control: no fault injected",
                Steps = { new Step { Do = "query", Line = "VOLT?", Fails = "timeout" } },
            };
            Assert.False(ScenarioRunner.Run(s).Passed);
        }

        [Fact]
        public void RejectsUnknownStep()
        {
            var path = Path.GetTempFileName();
            File.WriteAllText(path, "{ \"steps\": [ { \"do\": \"sned\", \"line\": \"VOLT 1\" } ] }");
            try { Assert.Throws<InvalidDataException>(() => Scenario.Load(path)); }
            finally { File.Delete(path); }
        }
    }
}
