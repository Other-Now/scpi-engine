"""Drives the simulator the way a test-automation script drives a real
instrument: PyVISA over a raw TCP socket on the SCPI port."""
import threading

import pytest

from conftest import errors, open_inst


def test_identify(inst):
    maker, model, serial, fw = inst.query("*IDN?").split(",")
    assert (maker, model) == ("SCPI-ENGINE", "SIM-PSU2")
    assert errors(inst) == []


def test_configure_and_measure(inst):
    inst.write("SOUR1:VOLT 12;CURR 2;:OUTP1 ON")
    assert inst.query("*OPC?") == "1"
    assert inst.query_ascii_values("MEAS1:VOLT?;CURR?", separator=";") == pytest.approx([12.0, 1.2])
    assert inst.query("OUTP1:MODE?") == "CV"
    assert errors(inst) == []


def test_constant_current_crossover(inst):
    # 10 ohm load: 12 V would need 1.2 A, so a 0.5 A limit puts it in CC at 5 V.
    inst.write("VOLT 12;CURR 500 mA;:OUTP ON")
    assert inst.query("OUTP:MODE?") == "CC"
    assert inst.query_ascii_values("MEAS:VOLT?")[0] == pytest.approx(5.0)


def test_short_and_long_forms_are_equivalent(inst):
    inst.write("SOURce2:VOLTage:LEVel:IMMediate:AMPLitude 3.3")
    assert float(inst.query("sour2:volt?")) == pytest.approx(3.3)
    inst.write("volt2 1")
    assert errors(inst) == [-113]


def test_errors_are_queued_with_standard_codes(inst):
    inst.write("VOLT 99")         # -222 data out of range
    inst.write("SOUR3:VOLT 1")    # -114 header suffix out of range
    inst.write("OUTP MAYBE")      # -224 illegal parameter value
    inst.write("FETCH:EVERYTHING")  # -113 undefined header
    assert inst.query("*STB?") == "4"  # error/event queue not empty
    assert errors(inst) == [-222, -114, -224, -113]
    assert inst.query("*STB?") == "0"


def test_min_max_queries(inst):
    assert inst.query_ascii_values("VOLT? MIN;VOLT? MAX;CURR? MAX", separator=";") == [0.0, 30.0, 3.0]


def test_line_is_atomic_across_clients(rm, server):
    """Two clients hammer the same channel. Because a whole program message
    runs under one lock, 'VOLT x;VOLT?' always reads back its own x."""
    bad = []

    def worker(v):
        i = open_inst(rm, server)
        for _ in range(300):
            got = float(i.query(f"SOUR2:VOLT {v};VOLT?"))
            if got != v:
                bad.append((v, got))
        i.close()

    ts = [threading.Thread(target=worker, args=(v,)) for v in (1.0, 2.0, 3.0, 4.0)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    assert bad == []


def test_split_across_lines_is_not_atomic(rm, server):
    """The flip side: a set and a query sent as two messages can interleave
    with another client, which real multi-client instruments also allow."""
    a, b = open_inst(rm, server), open_inst(rm, server)
    a.write("SOUR2:VOLT 1")
    a.query("*OPC?")  # write() returns before the instrument has run it
    b.write("SOUR2:VOLT 2")
    b.query("*OPC?")
    assert float(a.query("SOUR2:VOLT?")) == 2.0
    a.close()
    b.close()


def test_error_queue_is_shared_between_clients(rm, server, inst):
    other = open_inst(rm, server)
    other.write("NOT:A:COMMAND")
    other.query("*OPC?")
    assert errors(inst) == [-113]  # one instrument, one queue
    other.close()


def test_byte_at_a_time_writes(raw):
    for ch in b"*IDN?\n":
        raw.sendall(bytes([ch]))
    assert raw.recv(256).startswith(b"SCPI-ENGINE,")


def test_overlong_line_is_dropped_and_reported(raw, inst):
    raw.sendall(b"VOLT " + b"1" * 70000 + b"\n*OPC?\n")
    assert raw.recv(16) == b"1\n"  # connection still usable
    assert errors(inst) == [-363]
