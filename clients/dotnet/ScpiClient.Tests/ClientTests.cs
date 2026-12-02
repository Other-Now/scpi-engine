using System;
using System.Diagnostics;
using System.Globalization;
using System.Linq;
using System.Threading;
using Scpi;
using Xunit;

namespace Scpi.Tests
{
    /// Starts scpi-sim (path in SCPI_SIM) on a free port for the test class.
    public sealed class Simulator : IDisposable
    {
        private readonly Process _proc;
        public int Port { get; }

        public Simulator()
        {
            var exe = Environment.GetEnvironmentVariable("SCPI_SIM")
                      ?? throw new InvalidOperationException("set SCPI_SIM to the scpi-sim binary");
            _proc = Process.Start(new ProcessStartInfo(exe, "--port 0")
            {
                RedirectStandardOutput = true,
                UseShellExecute = false,
            })!;
            var line = _proc.StandardOutput.ReadLine()!.Split(' ');
            Assert.Equal("LISTENING", line[0]);
            Port = int.Parse(line[1], CultureInfo.InvariantCulture);
        }

        public void Dispose()
        {
            _proc.Kill();
            _proc.WaitForExit();
        }
    }

    public class ClientTests : IClassFixture<Simulator>
    {
        private readonly Simulator _sim;
        public ClientTests(Simulator sim) => _sim = sim;

        private ScpiClient Open()
        {
            var c = new ScpiClient("127.0.0.1", _sim.Port);
            c.Write("*RST;*CLS");
            return c;
        }

        [Fact]
        public void IdentifiesItself()
        {
            using var c = Open();
            Assert.Equal(new[] { "SCPI-ENGINE", "SIM-PSU2" }, c.Identify().Take(2));
        }

        [Fact]
        public void ConfiguresAndMeasures()
        {
            using var c = Open();
            c.Write("SOUR2:VOLT 12;CURR 0.5;:OUTP2 ON");
            c.WaitComplete();
            Assert.Equal(new[] { 5.0, 0.5 }, c.QueryDoubles("MEAS2:VOLT?;CURR?"));
            Assert.Equal("CC", c.Query("OUTP2:MODE?"));
            c.CheckErrors();
        }

        [Fact]
        public void CheckErrorsThrowsWithEveryQueuedError()
        {
            using var c = Open();
            c.Write("VOLT 99");
            c.Write("SOUR7:VOLT 1");
            var ex = Assert.Throws<ScpiException>(() => c.CheckErrors());
            Assert.Equal(new[] { -222, -114 }, ex.Errors.Select(e => e.Code));
            c.CheckErrors();  // the queue is empty now
        }

        [Fact]
        public void InterpolatedNumbersFollowTheThreadCulture()
        {
            var saved = CultureInfo.CurrentCulture;
            try
            {
                CultureInfo.CurrentCulture = CultureInfo.GetCultureInfo("de-DE");
                using var c = Open();
                double v = 1.5;

                c.Write($"VOLT {v}");  // sends "VOLT 1,5": two parameters
                Assert.Equal(new[] { -108 }, c.ReadErrors().Select(e => e.Code));

                c.WriteInvariant($"VOLT {v}");  // sends "VOLT 1.5"
                Assert.Equal(1.5, c.QueryDouble("VOLT?"));
                c.CheckErrors();
            }
            finally
            {
                CultureInfo.CurrentCulture = saved;
            }
        }

        [Fact]
        public void TimeoutFaultsTheClient()
        {
            // A peer that accepts and never answers.
            var silent = new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback, 0);
            silent.Start();
            try
            {
                int port = ((System.Net.IPEndPoint)silent.LocalEndpoint).Port;
                using var c = new ScpiClient("127.0.0.1", port, timeoutMs: 150);
                Assert.Throws<ScpiTimeoutException>(() => c.Query("VOLT?"));
                Assert.True(c.Faulted);
                // A late answer would now be read as this query's; refuse instead.
                Assert.Throws<InvalidOperationException>(() => c.Query("CURR?"));
                Assert.Throws<InvalidOperationException>(() => c.Write("VOLT 1"));
            }
            finally
            {
                silent.Stop();
            }
        }

        [Fact]
        public void ClientsOnSeparateThreads()
        {
            // One line is atomic on the instrument, so each thread always reads
            // back its own value even though they share channel 1.
            var wrong = new System.Collections.Concurrent.ConcurrentBag<double>();
            var threads = Enumerable.Range(1, 4).Select(n => new Thread(() =>
            {
                using var c = new ScpiClient("127.0.0.1", _sim.Port);
                for (int i = 0; i < 200; i++)
                {
                    double got = c.QueryDouble(FormattableString.Invariant($"SIM1:LOAD {n};LOAD?"));
                    if (got != n) wrong.Add(got);
                }
            })).ToList();
            threads.ForEach(t => t.Start());
            threads.ForEach(t => t.Join());
            Assert.Empty(wrong);
        }
    }
}
