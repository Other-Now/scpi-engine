/* C ABI over the instrument engine, built as the shared library scpi_native
 * (scpi_native.dll / libscpi_native.so). This is what the C# simulation
 * host loads with P/Invoke. Rules for every function:
 *   - no C++ exception crosses this boundary (they become SCPI_E_INTERNAL);
 *   - strings in are NUL-terminated ASCII, strings out are written into a
 *     caller-owned buffer, never allocated here;
 *   - integer status codes, 0 = OK, negative = error. */
#ifndef SCPI_C_H
#define SCPI_C_H

#include <stdint.h>

#ifdef _WIN32
#ifdef SCPI_NATIVE_BUILD
#define SCPI_API __declspec(dllexport)
#else
#define SCPI_API __declspec(dllimport)
#endif
#else
#define SCPI_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define SCPI_ABI_VERSION 1

#define SCPI_OK 0
#define SCPI_E_ARG (-1)      /* null handle or pointer, bad size */
#define SCPI_E_LISTEN (-2)   /* server could not bind */
#define SCPI_E_INTERNAL (-3) /* a C++ exception was caught */

#define SCPI_SERVER_NO_NODELAY 0x1  /* TCP_NODELAY off */
#define SCPI_SERVER_SPLIT_WRITES 0x2 /* send text and '\n' separately */

typedef struct scpi_engine scpi_engine;
typedef struct scpi_server scpi_server;

/* Lets the host refuse a library built against a different header. */
SCPI_API int32_t scpi_abi_version(void);

/* A simulated 2-channel power supply. Thread-safe: one line runs under one
 * lock, so several host threads (and the TCP server) may share an engine. */
SCPI_API scpi_engine* scpi_engine_create(void);
SCPI_API void scpi_engine_destroy(scpi_engine* e); /* stop its servers first */

/* Runs one program message (no terminator). Returns the response length in
 * bytes (0 if nothing was queried; the response ends with '\n'), or a
 * negative SCPI_E_* code. If the length is >= cap the response did not fit:
 * nothing is copied, and the full response stays available to this thread
 * through scpi_engine_last_response. The command is NOT run a second time;
 * a retry would repeat its side effects. Otherwise out is NUL-terminated. */
SCPI_API int32_t scpi_engine_execute(scpi_engine* e, const char* line, char* out, int32_t cap);
SCPI_API int32_t scpi_engine_last_response(char* out, int32_t cap);

/* Serves the engine on TCP (SCPI raw socket). port 0 picks a free port. */
SCPI_API int32_t scpi_server_start(scpi_engine* e, const char* bind_addr, int32_t port, int32_t flags,
                                   scpi_server** out);
SCPI_API int32_t scpi_server_port(const scpi_server* s);
SCPI_API int32_t scpi_server_clients(const scpi_server* s);
/* Closes every client connection, waits for them, frees the server. */
SCPI_API void scpi_server_stop(scpi_server* s);

#ifdef __cplusplus
}
#endif

#endif /* SCPI_C_H */
