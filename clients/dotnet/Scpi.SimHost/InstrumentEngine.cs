using System;
using System.Text;

namespace Scpi.SimHost
{
    /// <summary>
    /// The C++ instrument engine loaded in-process. <see cref="Execute"/> calls
    /// straight into it; <see cref="StartServer"/> also exposes it on TCP so
    /// the real SCPI client can talk to the same instrument state.
    /// </summary>
    public sealed class InstrumentEngine : IDisposable
    {
        private readonly EngineHandle _h;

        public InstrumentEngine()
        {
            int abi = Native.abi_version();
            if (abi != Native.AbiVersion)
                throw new InvalidOperationException($"scpi_native ABI {abi}, this host expects {Native.AbiVersion}");
            _h = Native.engine_create();
            if (_h.IsInvalid) throw new OutOfMemoryException("scpi_engine_create returned null");
        }

        /// <summary>Runs one program message; returns the response without its '\n' ("" if none).</summary>
        public unsafe string Execute(string line)
        {
            if (line is null) throw new ArgumentNullException(nameof(line));
            if (line.IndexOf('\0') >= 0) throw new ArgumentException("NUL in program message", nameof(line));
            Span<byte> stack = stackalloc byte[256];
            int n;
            fixed (byte* p = stack) n = Native.engine_execute(_h, line, p, stack.Length);
            if (n < 0) throw new InvalidOperationException($"scpi_engine_execute failed: {n}");
            if (n < stack.Length) return Trim(stack.Slice(0, n));

            // Did not fit. Executing again would repeat the side effects, so
            // fetch the stored response instead. It is per thread, and we have
            // not left this thread since the call.
            var big = new byte[n + 1];
            fixed (byte* p = big) n = Native.engine_last_response(p, big.Length);
            return Trim(big.AsSpan(0, n));
        }

        private static string Trim(ReadOnlySpan<byte> s) =>
            Encoding.ASCII.GetString(s.Length > 0 && s[^1] == (byte)'\n' ? s[..^1] : s);

        /// <summary>Serves this engine on TCP. Port 0 picks a free port.</summary>
        public EngineServer StartServer(int port = 0, bool nodelay = true, bool splitWrites = false)
        {
            int flags = (nodelay ? 0 : Native.NoNodelay) | (splitWrites ? Native.SplitWrites : 0);
            return new EngineServer(ServerHandle.Start(_h, "127.0.0.1", port, flags));
        }

        /// <inheritdoc/>
        public void Dispose() => _h.Dispose();
    }

    /// <summary>A running TCP server over an <see cref="InstrumentEngine"/>.</summary>
    public sealed class EngineServer : IDisposable
    {
        private readonly ServerHandle _h;
        internal EngineServer(ServerHandle h) { _h = h; Port = Native.server_port(h); }

        public int Port { get; }
        public int Clients => Native.server_clients(_h);

        /// <summary>Closes every client connection and stops listening.</summary>
        public void Dispose() => _h.Dispose();
    }
}
