import os
import socket
import subprocess
import sys
from pathlib import Path

import pytest
import pyvisa

ROOT = Path(__file__).resolve().parents[2]


def sim_binary() -> str:
    if os.environ.get("SCPI_SIM"):
        return os.environ["SCPI_SIM"]
    exe = "scpi-sim.exe" if sys.platform == "win32" else "scpi-sim"
    for cand in (ROOT / "build" / exe, ROOT / "build" / "Release" / exe):
        if cand.exists():
            return str(cand)
    pytest.exit("set SCPI_SIM to the scpi-sim binary", 2)


@pytest.fixture(scope="session")
def server():
    """One simulator for the session, on a free port, like one bench instrument."""
    proc = subprocess.Popen([sim_binary(), "--port", "0"], stdout=subprocess.PIPE, text=True)
    line = proc.stdout.readline().split()
    assert line[0] == "LISTENING", line
    yield int(line[1])
    proc.kill()
    proc.wait()


@pytest.fixture(scope="session")
def rm():
    rm = pyvisa.ResourceManager("@py")
    yield rm
    rm.close()


def open_inst(rm, port):
    inst = rm.open_resource(f"TCPIP0::127.0.0.1::{port}::SOCKET")
    inst.read_termination = "\n"
    inst.write_termination = "\n"
    inst.timeout = 3000
    return inst


@pytest.fixture
def inst(rm, server):
    i = open_inst(rm, server)
    i.write("*RST;*CLS")
    yield i
    i.close()


def errors(inst):
    """Drains SYST:ERR? and returns the codes, the usual end-of-test check."""
    out = []
    while True:
        code, _, _ = inst.query("SYST:ERR?").partition(",")
        if int(code) == 0:
            return out
        out.append(int(code))


@pytest.fixture
def raw(server):
    s = socket.create_connection(("127.0.0.1", server), timeout=3)
    yield s
    s.close()
