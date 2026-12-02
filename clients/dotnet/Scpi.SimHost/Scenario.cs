using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Net.Sockets;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Threading;

namespace Scpi.SimHost
{
    /// <summary>A scripted test scenario, loaded from JSON (see scenarios/).</summary>
    public sealed class Scenario
    {
        public string Name { get; set; } = "";
        /// <summary>Receive/send timeout of the SCPI client, ms.</summary>
        public int ClientTimeoutMs { get; set; } = 2000;
        public List<Step> Steps { get; set; } = new();

        private static readonly JsonSerializerOptions Json = new()
        {
            PropertyNameCaseInsensitive = true,
            ReadCommentHandling = JsonCommentHandling.Skip,
            Converters = { new JsonStringEnumConverter() },
        };

        public static Scenario Load(string path)
        {
            var s = JsonSerializer.Deserialize<Scenario>(File.ReadAllText(path), Json)
                    ?? throw new InvalidDataException($"{path}: empty scenario");
            if (s.Name.Length == 0) s.Name = Path.GetFileNameWithoutExtension(path);
            for (int i = 0; i < s.Steps.Count; i++) s.Steps[i].Validate($"{path} step {i + 1}");
            return s;
        }
    }

    /// <summary>One scenario step. <see cref="Do"/> selects which fields apply.</summary>
    public sealed class Step
    {
        /// <summary>send | query | errors | engine | fault | reconnect | wait</summary>
        public string Do { get; set; } = "";
        /// <summary>The program message (send, query, engine).</summary>
        public string? Line { get; set; }
        /// <summary>Expected response (query, engine). Numbers compare numerically, ';'-separated parts one by one.</summary>
        public string? Expect { get; set; }
        /// <summary>Expected SYST:ERR? codes in order, the queue then being empty (errors).</summary>
        public int[]? Codes { get; set; }
        /// <summary>The step must fail with this: timeout | disconnected | faulted.</summary>
        public string? Fails { get; set; }
        public FaultKind Kind { get; set; }
        /// <summary>Fault argument (lines, bytes or ms) or wait time in ms.</summary>
        public int Arg { get; set; }

        internal void Validate(string where)
        {
            bool needsLine = Do is "send" or "query" or "engine";
            if (Do is not ("send" or "query" or "errors" or "engine" or "fault" or "reconnect" or "wait"))
                throw new InvalidDataException($"{where}: unknown step '{Do}'");
            if (needsLine && string.IsNullOrEmpty(Line)) throw new InvalidDataException($"{where}: '{Do}' needs 'line'");
            if (Do == "errors" && Codes is null) throw new InvalidDataException($"{where}: 'errors' needs 'codes'");
            if (Fails is not (null or "timeout" or "disconnected" or "faulted"))
                throw new InvalidDataException($"{where}: unknown failure '{Fails}'");
        }

        public override string ToString() =>
            Do + (Line is null ? "" : $" {Line}") + (Do == "fault" ? $" {Kind} {Arg}" : "");
    }

    public sealed class ScenarioResult
    {
        public string Name { get; init; } = "";
        public bool Passed { get; init; }
        public int Steps { get; init; }
        public int StepsRun { get; init; }
        public string? Failure { get; init; }
        public double Ms { get; init; }
        public int Drops { get; init; }
    }

    /// <summary>
    /// Runs a scenario against a fresh in-process engine. The SCPI client
    /// (the Scpi.Client package) reaches the engine through TCP and a
    /// <see cref="FaultProxy"/>; 'engine' steps read the instrument directly
    /// through P/Invoke, which is how a scenario checks what really happened
    /// on the instrument while the network is faulted.
    /// </summary>
    public static class ScenarioRunner
    {
        public static ScenarioResult Run(Scenario s)
        {
            var sw = Stopwatch.StartNew();
            using var engine = new InstrumentEngine();
            using var server = engine.StartServer();
            using var proxy = new FaultProxy(server.Port);
            ScpiClient? client = null;
            int i = 0;
            try
            {
                client = Connect(proxy, s.ClientTimeoutMs);
                for (; i < s.Steps.Count; i++)
                {
                    var step = s.Steps[i];
                    string? failure = RunStep(step, engine, proxy, ref client, s.ClientTimeoutMs);
                    if (failure != null)
                        return Result(s, false, i, $"step {i + 1} ({step}): {failure}", sw, proxy);
                }
                return Result(s, true, i, null, sw, proxy);
            }
            finally
            {
                client?.Dispose();
            }
        }

        private static ScenarioResult Result(Scenario s, bool ok, int run, string? why, Stopwatch sw, FaultProxy p) =>
            new() { Name = s.Name, Passed = ok, Steps = s.Steps.Count, StepsRun = ok ? run : run + 1,
                    Failure = why, Ms = sw.Elapsed.TotalMilliseconds, Drops = p.Drops };

        private static ScpiClient Connect(FaultProxy proxy, int timeoutMs) =>
            new ScpiClient("127.0.0.1", proxy.Port, timeoutMs);

        // Returns null if the step passed, otherwise why it failed.
        private static string? RunStep(Step st, InstrumentEngine engine, FaultProxy proxy,
                                       ref ScpiClient? client, int timeoutMs)
        {
            switch (st.Do)
            {
                case "fault":
                    proxy.Set(st.Kind, st.Arg);
                    return null;
                case "wait":
                    Thread.Sleep(st.Arg);
                    return null;
                case "reconnect":
                    client?.Dispose();
                    client = Connect(proxy, timeoutMs);
                    return null;
                case "engine":
                    return Compare(st.Expect, engine.Execute(st.Line!));
            }

            var c = client!;
            string? response = null;
            try
            {
                switch (st.Do)
                {
                    case "send":
                        c.Write(st.Line!);
                        c.WaitComplete();  // *OPC?: the command has run when this returns
                        break;
                    case "query":
                        response = c.Query(st.Line!);
                        break;
                    case "errors":
                        var got = c.ReadErrors().Select(e => e.Code).ToArray();
                        return got.SequenceEqual(st.Codes!) ? null
                            : $"error queue [{string.Join(",", got)}], expected [{string.Join(",", st.Codes!)}]";
                }
            }
            catch (Exception ex) when (st.Fails != null)
            {
                string kind = Classify(ex);
                return kind == st.Fails ? null : $"failed as '{kind}' ({ex.GetType().Name}: {ex.Message}), expected '{st.Fails}'";
            }
            catch (Exception ex)
            {
                return $"unexpected {Classify(ex)}: {ex.GetType().Name}: {ex.Message}";
            }
            if (st.Fails != null) return $"expected '{st.Fails}', but it succeeded" + (response is null ? "" : $" with '{response}'");
            return st.Do == "query" ? Compare(st.Expect, response!) : null;
        }

        /// <summary>Maps a client exception to the scenario's failure names.</summary>
        public static string Classify(Exception ex)
        {
            if (ex is ScpiTimeoutException) return "timeout";
            if (ex is ObjectDisposedException || ex is InvalidOperationException) return "faulted";
            for (var e = ex; e != null; e = e.InnerException)
                if (e is SocketException se && se.SocketErrorCode == SocketError.TimedOut) return "timeout";
            if (ex is IOException || ex is SocketException) return "disconnected";
            return "other";
        }

        /// <summary>Numbers compare numerically (1e-9 relative), other parts case-insensitively.</summary>
        public static string? Compare(string? expect, string actual)
        {
            if (expect is null) return null;
            var e = expect.Split(';');
            var a = actual.Split(';');
            bool same = e.Length == a.Length && e.Zip(a).All(p =>
            {
                const NumberStyles f = NumberStyles.Float;
                var inv = CultureInfo.InvariantCulture;
                if (double.TryParse(p.First, f, inv, out var x) && double.TryParse(p.Second, f, inv, out var y))
                    return Math.Abs(x - y) <= 1e-9 * Math.Max(1.0, Math.Abs(x));
                return string.Equals(p.First.Trim(), p.Second.Trim(), StringComparison.OrdinalIgnoreCase);
            });
            return same ? null : $"got '{actual}', expected '{expect}'";
        }
    }
}
