using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net.Sockets;
using System.Text;

namespace Scpi
{
    /// <summary>One entry from the instrument's error queue.</summary>
    public readonly struct ScpiError
    {
        /// <summary>SCPI error code, e.g. -113.</summary>
        public int Code { get; }
        /// <summary>Error text as reported by the instrument.</summary>
        public string Message { get; }

        /// <summary>Creates an error entry.</summary>
        public ScpiError(int code, string message) { Code = code; Message = message; }

        /// <inheritdoc/>
        public override string ToString() => $"{Code},\"{Message}\"";
    }

    /// <summary>Thrown by <see cref="ScpiClient.CheckErrors"/> when the queue is not empty.</summary>
    public sealed class ScpiException : Exception
    {
        /// <summary>Every error that was in the queue.</summary>
        public IReadOnlyList<ScpiError> Errors { get; }

        /// <summary>Creates the exception from the drained queue.</summary>
        public ScpiException(IReadOnlyList<ScpiError> errors)
            : base("instrument reported: " + string.Join("; ", errors)) { Errors = errors; }
    }

    /// <summary>A query got no complete response within the timeout.</summary>
    public sealed class ScpiTimeoutException : IOException
    {
        /// <summary>Creates the exception.</summary>
        public ScpiTimeoutException(string query, Exception inner)
            : base($"no response to '{query}' within the timeout; the client is now faulted", inner) { }
    }

    /// <summary>
    /// SCPI over a raw TCP socket: newline-terminated commands and responses.
    /// Not thread-safe; use one client per thread.
    /// </summary>
    /// <remarks>
    /// After a timeout or I/O error the client is <see cref="Faulted"/> and
    /// every further call throws <see cref="InvalidOperationException"/>;
    /// dispose it and connect again. The late response to the timed-out query
    /// may still arrive, and SCPI responses carry no request id, so a client
    /// that kept going would hand that answer to the next query. 1.0.0 did
    /// exactly that (results/client-1.0.0-after-timeout.txt).
    /// </remarks>
    public sealed class ScpiClient : IDisposable
    {
        private readonly TcpClient _tcp;
        private readonly NetworkStream _stream;
        private readonly byte[] _buf = new byte[4096];
        private int _start, _end;
        private string? _faultReason;

        /// <summary>True once a timeout or I/O error has made the response stream untrustworthy.</summary>
        public bool Faulted => _faultReason != null;

        /// <summary>Connects to an instrument.</summary>
        public ScpiClient(string host, int port = 5025, int timeoutMs = 3000)
        {
            _tcp = new TcpClient { NoDelay = true, ReceiveTimeout = timeoutMs, SendTimeout = timeoutMs };
            _tcp.Connect(host, port);
            _stream = _tcp.GetStream();
        }

        /// <summary>Sends one program message.</summary>
        public void Write(string command)
        {
            ThrowIfFaulted();
            var bytes = Encoding.ASCII.GetBytes(command + "\n");
            try
            {
                _stream.Write(bytes, 0, bytes.Length);
            }
            catch (IOException ex)
            {
                _faultReason = "write failed: " + ex.Message;
                throw;
            }
        }

        /// <summary>
        /// Sends a command formatted with the invariant culture. Use this for
        /// numbers: under de-DE, $"VOLT {1.5}" becomes "VOLT 1,5", which an
        /// instrument reads as two parameters.
        /// </summary>
        public void WriteInvariant(FormattableString command) =>
            Write(command.ToString(CultureInfo.InvariantCulture));

        /// <summary>Sends a query and returns the response without its terminator.</summary>
        public string Query(string query)
        {
            Write(query);
            try
            {
                return ReadLine();
            }
            catch (IOException ex)
            {
                bool timedOut = ex.InnerException is SocketException se && se.SocketErrorCode == SocketError.TimedOut;
                _faultReason = (timedOut ? "timed out on " : "read failed on ") + query;
                if (timedOut) throw new ScpiTimeoutException(query, ex);
                throw;
            }
        }

        private void ThrowIfFaulted()
        {
            if (_faultReason != null)
                throw new InvalidOperationException($"SCPI client is faulted ({_faultReason}); reconnect");
        }

        /// <summary>Queries a single number.</summary>
        public double QueryDouble(string query) => ParseDouble(Query(query));

        /// <summary>Queries several numbers, separated by ',' or ';'.</summary>
        public double[] QueryDoubles(string query)
        {
            var parts = Query(query).Split(',', ';');
            var values = new double[parts.Length];
            for (int i = 0; i < parts.Length; i++) values[i] = ParseDouble(parts[i]);
            return values;
        }

        /// <summary>*IDN? split into its four fields.</summary>
        public string[] Identify() => Query("*IDN?").Split(',');

        /// <summary>Blocks until the instrument has processed everything sent so far.</summary>
        public void WaitComplete() => Query("*OPC?");

        /// <summary>Drains SYST:ERR? until it reports 0.</summary>
        public IReadOnlyList<ScpiError> ReadErrors()
        {
            var errors = new List<ScpiError>();
            for (int i = 0; i < 100; i++)
            {
                var r = Query("SYST:ERR?");
                int comma = r.IndexOf(',');
                int code = int.Parse(comma < 0 ? r : r.Substring(0, comma), CultureInfo.InvariantCulture);
                if (code == 0) break;
                errors.Add(new ScpiError(code, comma < 0 ? "" : r.Substring(comma + 1).Trim('"')));
            }
            return errors;
        }

        /// <summary>Throws <see cref="ScpiException"/> if the error queue is not empty.</summary>
        public void CheckErrors()
        {
            var errors = ReadErrors();
            if (errors.Count > 0) throw new ScpiException(errors);
        }

        private static double ParseDouble(string s) =>
            double.Parse(s, NumberStyles.Float, CultureInfo.InvariantCulture);

        private string ReadLine()
        {
            var line = new StringBuilder();
            for (;;)
            {
                for (int i = _start; i < _end; i++)
                {
                    if (_buf[i] != (byte)'\n') continue;
                    line.Append(Encoding.ASCII.GetString(_buf, _start, i - _start));
                    _start = i + 1;
                    return line.ToString().TrimEnd('\r');
                }
                line.Append(Encoding.ASCII.GetString(_buf, _start, _end - _start));
                // Empty the buffer before reading. 1.0.0 reset only _start, so
                // when Read threw, _end kept its old value and the next call
                // re-read bytes that had already been returned.
                _start = _end = 0;
                _end = _stream.Read(_buf, 0, _buf.Length);
                if (_end <= 0) throw new IOException("instrument closed the connection");
            }
        }

        /// <inheritdoc/>
        public void Dispose()
        {
            _stream.Dispose();
            _tcp.Dispose();
        }
    }
}
