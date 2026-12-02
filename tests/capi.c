/* The C ABI, from C: proves the header is plain C and the exports link. */
#include <stdio.h>
#include <string.h>

#include "scpi/scpi_c.h"

static int checks, failures;
#define CHECK(c)                                                  \
  do {                                                            \
    ++checks;                                                     \
    if (!(c)) {                                                   \
      ++failures;                                                 \
      printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
    }                                                             \
  } while (0)

int main(void) {
  char buf[64];
  scpi_engine* e = scpi_engine_create();
  scpi_server* s = NULL;

  CHECK(scpi_abi_version() == SCPI_ABI_VERSION);
  CHECK(e != NULL);

  CHECK(scpi_engine_execute(e, "VOLT 5", buf, sizeof buf) == 0);
  CHECK(scpi_engine_execute(e, "VOLT?", buf, sizeof buf) == 14);
  CHECK(strcmp(buf, "+5.000000E+00\n") == 0);

  /* Too small: length is returned, nothing copied, nothing re-executed. */
  CHECK(scpi_engine_execute(e, "SIM1:LOAD 20;LOAD?;:VOLT?", buf, 8) == 28);
  CHECK(scpi_engine_last_response(buf, sizeof buf) == 28);
  CHECK(strcmp(buf, "+2.000000E+01;+5.000000E+00\n") == 0);
  CHECK(scpi_engine_last_response(buf, 28) == 28); /* needs room for NUL */

  /* Bad arguments are codes, not crashes. */
  CHECK(scpi_engine_execute(NULL, "VOLT?", buf, sizeof buf) == SCPI_E_ARG);
  CHECK(scpi_engine_execute(e, NULL, buf, sizeof buf) == SCPI_E_ARG);
  CHECK(scpi_engine_execute(e, "VOLT?", buf, 0) == SCPI_E_ARG);
  CHECK(scpi_server_start(e, "127.0.0.1", 70000, 0, &s) == SCPI_E_ARG);
  CHECK(scpi_server_start(e, "not-an-ip", 0, 0, &s) == SCPI_E_LISTEN && s == NULL);

  CHECK(scpi_server_start(e, "127.0.0.1", 0, 0, &s) == SCPI_OK);
  CHECK(scpi_server_port(s) > 0);
  CHECK(scpi_server_clients(s) == 0);
  scpi_server_stop(s);
  scpi_engine_destroy(e);

  printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
