using System;
using System.Collections.Generic;
using System.Net;
using System.Net.Sockets;
using System.Threading;
using System.Threading.Tasks;

namespace Scpi.SimHost
{
    /// <summary>What the proxy does to traffic from now on.</summary>
    public enum FaultKind
    {
        /// <summary>Forward everything unchanged.</summary>
        None,
        /// <summary>Forward the next N complete program messages, then close both sides. No response to the Nth reaches the client.</summary>
        DropAfterLines,
        /// <summary>Forward only the first N bytes of what the client sends next, then close.</summary>
        Truncate,
        /// <summary>Hold every response chunk for N ms before passing it on.</summary>
        DelayResponses,
    }

    /// <summary>
    /// A TCP proxy between a SCPI client and the instrument server that
    /// injects network faults. Changing the fault applies to live
    /// connections at the next chunk of data, so a scenario can fault an
    /// established session in the middle.
    /// </summary>
    public sealed class FaultProxy : IDisposable
    {
        private readonly TcpListener _listener;
        private readonly int _upstreamPort;
        private readonly object _gate = new object();
        private readonly List<Conn> _conns = new();
        private readonly CancellationTokenSource _cts = new();
        private FaultKind _kind;
        private int _arg;
        private int _drops;

        public FaultProxy(int upstreamPort)
        {
            _upstreamPort = upstreamPort;
            _listener = new TcpListener(IPAddress.Loopback, 0);
            _listener.Start();
            Port = ((IPEndPoint)_listener.LocalEndpoint).Port;
            _ = AcceptLoop();
        }

        public int Port { get; }

        /// <summary>Connections the proxy has cut so far.</summary>
        public int Drops => Volatile.Read(ref _drops);

        public void Set(FaultKind kind, int arg = 0)
        {
            lock (_gate) { _kind = kind; _arg = arg; }
        }

        private async Task AcceptLoop()
        {
            while (!_cts.IsCancellationRequested)
            {
                TcpClient client;
                try { client = await _listener.AcceptTcpClientAsync(_cts.Token); }
                catch { return; }
                var server = new TcpClient { NoDelay = true };
                try { await server.ConnectAsync(IPAddress.Loopback, _upstreamPort); }
                catch { client.Dispose(); server.Dispose(); continue; }
                client.NoDelay = true;
                var pair = new Conn(client, server);
                lock (_gate) _conns.Add(pair);
                _ = Upstream(pair);
                _ = Downstream(pair);
            }
        }

        // Client -> instrument. Counts program messages for DropAfterLines.
        private async Task Upstream(Conn c)
        {
            var buf = new byte[4096];
            try
            {
                var from = c.Client.GetStream();
                var to = c.Server.GetStream();
                for (;;)
                {
                    int n = await from.ReadAsync(buf, _cts.Token);
                    if (n <= 0) break;
                    int forward = n;
                    bool cut = false;
                    lock (_gate)
                    {
                        if (_kind == FaultKind.Truncate)
                        {
                            forward = Math.Min(_arg, n);
                            cut = true;
                            _kind = FaultKind.None;
                        }
                        else if (_kind == FaultKind.DropAfterLines)
                        {
                            for (int i = 0; i < n && _arg > 0; i++)
                                if (buf[i] == (byte)'\n' && --_arg == 0) { forward = i + 1; cut = true; }
                            if (cut) _kind = FaultKind.None;
                        }
                        if (cut) c.Cutting = true;
                    }
                    if (forward > 0) await to.WriteAsync(buf.AsMemory(0, forward), _cts.Token);
                    if (cut)
                    {
                        // Let the instrument read the bytes before the sockets
                        // close: closing with its response unread sends a RST,
                        // which can discard data the instrument hasn't read yet.
                        await Task.Delay(20);
                        Kill(c, counted: true);
                        return;
                    }
                }
            }
            catch { }
            Kill(c, counted: false);
        }

        // Instrument -> client. Applies DelayResponses.
        private async Task Downstream(Conn c)
        {
            var buf = new byte[4096];
            try
            {
                var from = c.Server.GetStream();
                var to = c.Client.GetStream();
                for (;;)
                {
                    int n = await from.ReadAsync(buf, _cts.Token);
                    if (n <= 0) break;
                    if (c.Cutting) continue;  // response lost with the connection
                    int delay;
                    lock (_gate) delay = _kind == FaultKind.DelayResponses ? _arg : 0;
                    if (delay > 0) await Task.Delay(delay, _cts.Token);
                    await to.WriteAsync(buf.AsMemory(0, n), _cts.Token);
                }
            }
            catch { }
            Kill(c, counted: false);
        }

        private void Kill(Conn c, bool counted)
        {
            lock (_gate)
            {
                if (!_conns.Remove(c)) return;  // the other pump got here first
                if (counted) _drops++;
            }
            c.Client.Dispose();
            c.Server.Dispose();
        }

        public void Dispose()
        {
            _cts.Cancel();
            _listener.Stop();
            List<Conn> all;
            lock (_gate) { all = new(_conns); _conns.Clear(); }
            foreach (var c in all) { c.Client.Dispose(); c.Server.Dispose(); }
        }

        private sealed class Conn
        {
            public Conn(TcpClient client, TcpClient server) { Client = client; Server = server; }
            public TcpClient Client { get; }
            public TcpClient Server { get; }
            // Set when a cut has been decided: from then on nothing more reaches
            // the client, so "drop after line N" deterministically means the
            // command was delivered and its response was lost.
            public volatile bool Cutting;
        }
    }
}
