using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.Json;

namespace Scpi.SimHost
{
    /// <summary>
    ///   scpi-simhost run &lt;scenario.json|dir&gt;... [--json out.json]
    ///   scpi-simhost bench [--n N]
    /// </summary>
    public static class Program
    {
        public static int Main(string[] args)
        {
            if (args.Length > 0 && args[0] == "run") return Run(args.Skip(1).ToList());
            if (args.Length > 0 && args[0] == "bench") return Bench(args.Skip(1).ToList());
            Console.Error.WriteLine("usage: scpi-simhost run <scenario.json|dir>... [--json out.json]\n" +
                                    "       scpi-simhost bench [--n N]");
            return 2;
        }

        private static int Run(List<string> args)
        {
            string? jsonOut = null;
            int j = args.IndexOf("--json");
            if (j >= 0 && j + 1 < args.Count) { jsonOut = args[j + 1]; args.RemoveRange(j, 2); }

            var files = args.SelectMany(a => Directory.Exists(a)
                ? Directory.GetFiles(a, "*.json").OrderBy(f => f, StringComparer.Ordinal).ToArray()
                : new[] { a }).ToList();
            if (files.Count == 0) { Console.Error.WriteLine("no scenarios"); return 2; }

            var results = new List<ScenarioResult>();
            foreach (var f in files)
            {
                var r = ScenarioRunner.Run(Scenario.Load(f));
                results.Add(r);
                Console.WriteLine($"{(r.Passed ? "PASS" : "FAIL")}  {r.StepsRun,2}/{r.Steps,-2} steps  " +
                                  $"{r.Ms,7:F0} ms  drops={r.Drops}  {r.Name}");
                if (!r.Passed) Console.WriteLine("      " + r.Failure);
            }
            int failed = results.Count(r => !r.Passed);
            Console.WriteLine($"{results.Count - failed}/{results.Count} scenarios passed");
            if (jsonOut != null)
                File.WriteAllText(jsonOut, JsonSerializer.Serialize(results, new JsonSerializerOptions { WriteIndented = true }));
            return failed == 0 ? 0 : 1;
        }

        // Where the time goes: crossing P/Invoke, running a line in-process,
        // and the same query over loopback TCP with the real client.
        private static int Bench(List<string> args)
        {
            int n = 200_000;
            int k = args.IndexOf("--n");
            if (k >= 0 && k + 1 < args.Count) n = int.Parse(args[k + 1], CultureInfo.InvariantCulture);

            using var engine = new InstrumentEngine();
            using var server = engine.StartServer();
            using var client = new ScpiClient("127.0.0.1", server.Port);
            engine.Execute("VOLT 5;CURR 1;:OUTP ON");

            Console.WriteLine($"{RuntimeInfo()}, {n:N0} calls per row, median of 7 batches");
            Report("P/Invoke round trip (scpi_abi_version)", n, () => Native.abi_version());
            Report("in-process Execute(\"MEAS:VOLT?\")", n, () => engine.Execute("MEAS:VOLT?"));
            Report("in-process Execute(\"VOLT 5\")", n, () => engine.Execute("VOLT 5"));
            Report("TCP Query(\"MEAS:VOLT?\") via Scpi.Client", Math.Max(1, n / 50), () => client.Query("MEAS:VOLT?"));
            return 0;
        }

        private static string RuntimeInfo() =>
            $"{System.Runtime.InteropServices.RuntimeInformation.OSDescription.Trim()}, " +
            $".NET {Environment.Version}";

        private static void Report(string what, int n, Action op)
        {
            for (int i = 0; i < Math.Min(n, 1000); i++) op();  // warm up (JIT, tiering)
            var per = new double[7];
            for (int b = 0; b < per.Length; b++)
            {
                var sw = Stopwatch.StartNew();
                for (int i = 0; i < n; i++) op();
                per[b] = sw.Elapsed.TotalMilliseconds * 1e6 / n;
            }
            Array.Sort(per);
            Console.WriteLine($"  {what,-44} {per[3],10:F0} ns/call  (min {per[0]:F0}, max {per[^1]:F0})");
        }
    }
}
