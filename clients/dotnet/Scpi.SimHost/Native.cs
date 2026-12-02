using System;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Scpi.SimHost
{
    /// <summary>
    /// P/Invoke declarations for scpi_native (include/scpi/scpi_c.h).
    /// LibraryImport generates the marshalling at compile time, so there is no
    /// runtime IL stub and the signatures are checked by the compiler.
    /// </summary>
    internal static unsafe partial class Native
    {
        private const string Lib = "scpi_native";
        public const int AbiVersion = 1;

        public const int Ok = 0, EArg = -1, EListen = -2, EInternal = -3;
        public const int NoNodelay = 0x1, SplitWrites = 0x2;

        static Native()
        {
            // SCPI_NATIVE may name the exact library to load (CI points it at
            // the CMake output); otherwise the default probing finds a copy
            // next to the assembly.
            NativeLibrary.SetDllImportResolver(typeof(Native).Assembly, (name, asm, path) =>
            {
                if (name != Lib) return IntPtr.Zero;
                var explicitPath = Environment.GetEnvironmentVariable("SCPI_NATIVE");
                if (!string.IsNullOrEmpty(explicitPath))
                {
                    if (!File.Exists(explicitPath))
                        throw new DllNotFoundException($"SCPI_NATIVE={explicitPath} does not exist");
                    return NativeLibrary.Load(explicitPath);
                }
                return IntPtr.Zero;
            });
        }

        [LibraryImport(Lib, EntryPoint = "scpi_abi_version")]
        public static partial int abi_version();

        [LibraryImport(Lib, EntryPoint = "scpi_engine_create")]
        public static partial EngineHandle engine_create();

        [LibraryImport(Lib, EntryPoint = "scpi_engine_destroy")]
        public static partial void engine_destroy(IntPtr e);

        [LibraryImport(Lib, EntryPoint = "scpi_engine_execute", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int engine_execute(EngineHandle e, string line, byte* output, int cap);

        [LibraryImport(Lib, EntryPoint = "scpi_engine_last_response")]
        public static partial int engine_last_response(byte* output, int cap);

        [LibraryImport(Lib, EntryPoint = "scpi_server_start", StringMarshalling = StringMarshalling.Utf8)]
        public static partial int server_start(EngineHandle e, string bindAddr, int port, int flags, out IntPtr server);

        [LibraryImport(Lib, EntryPoint = "scpi_server_port")]
        public static partial int server_port(ServerHandle s);

        [LibraryImport(Lib, EntryPoint = "scpi_server_clients")]
        public static partial int server_clients(ServerHandle s);

        [LibraryImport(Lib, EntryPoint = "scpi_server_stop")]
        public static partial void server_stop(IntPtr s);
    }

    /// <summary>Owns a scpi_engine*. Released by scpi_engine_destroy.</summary>
    internal sealed class EngineHandle : SafeHandleZeroOrMinusOneIsInvalid
    {
        public EngineHandle() : base(ownsHandle: true) { }

        protected override bool ReleaseHandle()
        {
            Native.engine_destroy(handle);
            return true;
        }
    }

    /// <summary>
    /// Owns a scpi_server*. The server's client threads call into the engine,
    /// so the engine must outlive it. The handle takes a reference on the
    /// engine handle and gives it back only after scpi_server_stop has
    /// returned. Without that, disposing in the wrong order, or the finalizer
    /// running the two releases in either order, would free the engine under
    /// a live server.
    /// </summary>
    internal sealed class ServerHandle : SafeHandleZeroOrMinusOneIsInvalid
    {
        private EngineHandle? _engine;

        public ServerHandle() : base(ownsHandle: true) { }

        public static ServerHandle Start(EngineHandle engine, string bind, int port, int flags)
        {
            bool added = false;
            engine.DangerousAddRef(ref added);
            try
            {
                int rc = Native.server_start(engine, bind, port, flags, out IntPtr raw);
                if (rc != Native.Ok)
                    throw new InvalidOperationException($"scpi_server_start failed: {rc}");
                var h = new ServerHandle { _engine = engine };
                h.SetHandle(raw);
                added = false;  // now owned by h
                return h;
            }
            finally
            {
                if (added) engine.DangerousRelease();
            }
        }

        protected override bool ReleaseHandle()
        {
            Native.server_stop(handle);
            _engine?.DangerousRelease();
            return true;
        }
    }
}
