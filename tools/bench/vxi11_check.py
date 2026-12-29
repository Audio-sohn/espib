#!/usr/bin/env python3
"""Checks the bridge over the network: RPC server, port mapper and VXI-11.

  tools/bench/vxi11_check.py <address> [test ...] [--port /dev/ttyACM0]

Needs firmware with CONFIG_GPIB_UART_BACKEND: this script plays the instrument
on the console, so no other program may use the serial port. Without --port,
the tests that need the instrument are skipped.

Builds all messages with struct.pack, independently of the firmware.
"""
import argparse
import random
import re
import select
import socket
import sys
import threading
import time
from struct import pack, unpack

CORE = 5000                         # port of the core channel
ABORT = None                        # port of the abort channel, None = from create_link
OWN_ADDR = None                     # address of this machine as seen by the bridge, None = automatic
PROG, ABORT_PROG, INTR_PROG = 395183, 395184, 395185
PORTMAP = 111
PMAP_PROG, GETPORT = 100000, 3
TCP, UDP = 6, 17
RECORD_SIZE = 3072                  # CONFIG_ONC_RPC_RECORD_SIZE
MAX_WRITE = 2048
MAX_LINKS = 112                     # CONFIG_VXI11_MAX_LINKS

# VXI-11 procedures, flags, reasons and errors
CREATE, WRITE, READ, READSTB, TRIGGER, CLEAR, REMOTE, LOCAL, LOCK, UNLOCK = range(10, 20)
ENABLE_SRQ, DOCMD, DESTROY, CREATE_INTR, DESTROY_INTR = 20, 22, 23, 25, 26
COMMAND, STATUS, ATN, REN, PASS, ADDRESS, IFC = [0x020000 + i for i in (0, 1, 2, 3, 4, 10, 16)]
WAITLOCK, END, TERMCHR = 0x01, 0x08, 0x80
R_COUNT, R_CHR, R_END = 1, 2, 4
SYNTAX, NOT_ACCESSIBLE, BAD_LINK, PARAMETER, NO_CHANNEL, UNSUPPORTED = 1, 3, 4, 5, 6, 8
RESOURCES, LOCKED, NO_LOCK, TIMEOUT, IO_ERROR = 9, 11, 12, 15, 17
BAD_ADDRESS, ABORTED, HAS_CHANNEL = 21, 23, 29


def u32(*v):
    return pack(f"!{len(v)}I", *v)


def opaque(b):
    return u32(len(b)) + b + bytes(-len(b) % 4)


def call(proc, args=b"", xid=1, prog=PROG, vers=1, rpcvers=2, flavor=0):
    return u32(xid, 0, rpcvers, prog, vers, proc, flavor, 0, 0, 0) + args


def null(port, **kw):
    return call(0, prog=PROG, **kw) if port == CORE else call(0, prog=PMAP_PROG, vers=2, **kw)


def accepted(stat, rest=b"", xid=1):
    return u32(xid, 1, 0, 0, 0, stat) + rest


def frag(data, last=True):
    return u32(len(data) | (0x80000000 if last else 0)) + data


class Client:
    def __init__(self, port, timeout=5):
        self.s = socket.create_connection((ARGS.address, port), timeout=timeout)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.s.close()

    def recv_exact(self, n):
        buf = b""
        while len(buf) < n:
            part = self.s.recv(n - len(buf))
            if not part:
                raise EOFError
            buf += part
        return buf

    def reply(self):
        header, = unpack("!I", self.recv_exact(4))
        assert header & 0x80000000, "reply is not a single fragment"
        return self.recv_exact(header & 0x7FFFFFFF)

    def expect(self, message, reply):
        self.s.sendall(frag(message))
        got = self.reply()
        assert got == reply, f"expected {reply[:64].hex()}, got {got[:64].hex()}"

    def closed(self):
        try:
            return self.s.recv(1) == b""
        except ConnectionResetError:
            return True

    def vanish(self):
        """From now on, nothing from the bridge gets through or is answered, as if switched off"""
        time.sleep(0.2)                             # let the bridge acknowledge the last call
        self.s.setsockopt(socket.IPPROTO_IP, 21, 255)   # Linux: IP_MINTTL, the bridge sends 64
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, pack("ii", 1, 0))


class Vxi(Client):
    """VXI-11 client. Every call can be split into start_...() and its result."""
    def __init__(self, **kw):
        super().__init__(CORE, **kw)

    def start(self, proc, args):
        self.s.sendall(frag(call(proc, args)))

    def result(self):
        reply = self.reply()
        assert reply[:24] == accepted(0), f"RPC error: {reply.hex()}"
        return reply[24:]

    def error(self, proc, *args):
        self.start(proc, u32(*args))
        return unpack("!I", self.result()[:4])[0]

    def create(self, device, lock=0, lock_timeout=0):
        self.start(CREATE, u32(1234, lock, lock_timeout) + opaque(device.encode()))
        return unpack("!4I", self.result())

    def link(self, device):
        error, lid, _, _ = self.create(device)
        assert error == 0, f"create_link {device}: error {error}"
        return lid

    def lock(self, lid, flags=0, timeout=0):
        return self.error(LOCK, lid, flags, timeout)

    def docmd(self, lid, cmd, data=b"", size=1, big_endian=1, timeout=3000):
        """data: bytes, or an integer of size bytes"""
        if isinstance(data, int):
            data = data.to_bytes(size, "big" if big_endian else "little")
        self.start(DOCMD, u32(lid, 0, timeout, 0, cmd, big_endian, size) + opaque(data))
        reply = self.result()
        error, length = unpack("!II", reply[:8])
        assert len(reply) == 8 + length + -length % 4
        return error, reply[8:8 + length]

    def start_write(self, lid, data, timeout=3000, flags=END, lock_timeout=0):
        self.start(WRITE, u32(lid, timeout, lock_timeout, flags) + opaque(data))

    def write_result(self):
        return unpack("!II", self.result())         # error, size

    def write(self, *args, **kw):
        self.start_write(*args, **kw)
        return self.write_result()

    def start_read(self, lid, size=MAX_WRITE, timeout=3000, term=None):
        flags = 0 if term is None else TERMCHR
        self.start(READ, u32(lid, size, timeout, 0, flags, term or 0))

    def read_result(self):
        reply = self.result()
        error, reason, size = unpack("!3I", reply[:12])
        assert len(reply) == 12 + size + -size % 4
        return error, reason, reply[12:12 + size]

    def read(self, *args, **kw):
        self.start_read(*args, **kw)
        return self.read_result()


class Abort(Client):
    """Abort channel; vxi is any connection to the core channel"""
    def __init__(self, vxi, **kw):
        error, lid, port, _ = vxi.create("gpib0")
        assert error == 0 and port != 0, f"error {error}, abort port {port}"
        equal(vxi.create("gpib0,1")[2], port)
        super().__init__(ABORT or port, **kw)

    def abort(self, lid):
        self.s.sendall(frag(call(1, u32(lid), prog=ABORT_PROG)))
        reply = self.reply()
        assert reply[:24] == accepted(0) and len(reply) == 28, f"RPC error: {reply.hex()}"
        return unpack("!I", reply[24:])[0]


class Interrupts:
    """Interrupt channel of a core connection; here the bridge is the client"""
    def __init__(self, vxi):
        self.vxi = vxi
        self.listener = socket.create_server(("", 0))
        self.s = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
        self.listener.close()

    def close(self):
        if self.s:
            self.s.close()
            self.s = None

    def create(self, prog=INTR_PROG, vers=1, family=0, port=None):
        own, = unpack("!I", socket.inet_aton(OWN_ADDR or self.vxi.s.getsockname()[0]))
        return self.vxi.error(CREATE_INTR, own, port or self.listener.getsockname()[1], prog, vers, family)

    def open(self):
        equal(self.create(), 0)
        self.listener.settimeout(5)
        self.s, _ = self.listener.accept()
        return self

    def enable(self, lid, handle=b"", on=1):
        self.vxi.start(ENABLE_SRQ, u32(lid, on) + opaque(handle))
        return unpack("!I", self.vxi.result())[0]

    def wait(self, timeout=2.0, answer=False):
        """Handle of the next service request, None if there is none"""
        if not select.select([self.s], [], [], timeout)[0]:
            return None
        self.s.settimeout(2)
        msg = self.s.recv(4, socket.MSG_WAITALL)
        if not msg:
            raise EOFError
        msg = self.s.recv(unpack("!I", msg)[0] & 0x7FFFFFFF, socket.MSG_WAITALL)
        xid, = unpack("!I", msg[:4])
        size, = unpack("!I", msg[40:44])
        handle = msg[44:44 + size]
        equal(msg, call(30, opaque(handle), xid=xid, prog=INTR_PROG))
        if answer:
            self.s.sendall(frag(accepted(0, xid=xid)))
        return handle


class Instrument:
    """The console of the board: data for the bus between log output"""
    LOG = re.compile(rb"(?:\x1b\[[0-9;]*m)?[EWIDV] \(\d+\) [^\n]*\n")

    def __init__(self, port):
        import serial
        self.ser = serial.serial_for_url(port, 115200, timeout=0.05, do_not_open=True)
        if "://" not in port:
            self.ser.dtr = self.ser.rts = False     # do not reset the board
        self.ser.open()
        self.buf = b""

    def send(self, data):
        self.ser.write(data)

    def poll(self):
        self.buf += self.ser.read(4096)

    def flush(self):
        self.poll()
        time.sleep(0.2)
        self.ser.reset_input_buffer()
        self.buf = b""

    def expect(self, data, timeout=5):
        end = time.monotonic() + timeout
        while data not in self.LOG.sub(b"", self.buf):
            assert time.monotonic() < end, f"instrument did not receive {data[:40]}, but {self.buf[-80:]}"
            self.poll()
        assert self.LOG.sub(b"", self.buf) == data, f"instrument received more: {self.buf[:80]}"
        self.buf = b""


def timed(fn):
    start = time.monotonic()
    result = fn()
    return result, (time.monotonic() - start) * 1000


def equal(got, want):
    assert got == want, f"expected {want}, got {got}"


def works(port, tries=1):
    """A new connection is served. Retries while slots are being released."""
    for i in range(tries):
        try:
            with Client(port) as c:
                c.expect(null(port), accepted(0))
            return
        except (EOFError, ConnectionError):
            if i == tries - 1:
                raise
            time.sleep(0.05)


# ---------------------------------------------------------------- RPC server

def test_errors():
    """RPC errors are reported and the connection stays usable"""
    with Client(CORE) as c:
        c.expect(call(0), accepted(0))
        c.expect(call(0, prog=PROG + 1), accepted(1))
        c.expect(call(0, vers=7), accepted(2, u32(1, 1)))
        c.expect(call(99), accepted(3))
        for proc, words in ((CREATE, 4), (WRITE, 5), (READ, 6), (READSTB, 4), (TRIGGER, 4),
                            (CLEAR, 4), (REMOTE, 4), (LOCAL, 4), (LOCK, 3), (UNLOCK, 1), (DESTROY, 1)):
            c.expect(call(proc, bytes(4 * words - 4)), accepted(4))
        c.expect(call(WRITE, u32(1, 0, 0, 0, 0xFFFFFFFF)), accepted(4))
        c.expect(call(0, rpcvers=3), u32(1, 1, 1, 0, 2, 2))
        c.expect(call(0, flavor=1), u32(1, 1, 1, 1, 2))
        c.expect(call(0), accepted(0))


def test_fragments():
    """Bytewise delivery, several fragments, several calls in one segment"""
    for port in CORE, PORTMAP:
        msg = null(port)
        with Client(port) as c:
            for b in frag(msg):
                c.s.sendall(bytes([b]))
                time.sleep(0.002)
            assert c.reply() == accepted(0)
            c.s.sendall(frag(msg[:7], False) + frag(b"", False) + frag(msg[7:], False) + frag(b""))
            assert c.reply() == accepted(0)
            c.s.sendall(b"".join(frag(null(port, xid=x)) for x in range(50)))
            for x in range(50):
                assert c.reply() == accepted(0, xid=x), "replies out of order"


def test_invalid():
    """Unusable streams are closed, the server keeps running"""
    for port in CORE, PORTMAP:
        for data in (u32(0xFFFFFFFF), frag(b""), frag(b"garbage"), frag(call(0)[:20]),
                     frag(b"", False) * 100, u32(0x80000000 | RECORD_SIZE + 1)):
            with Client(port) as c:
                c.s.sendall(data)
                assert c.closed(), f"still open after {data[:16].hex()}"
        for data in (b"\x80", frag(call(0))[:-1]):      # client gives up mid-record
            with Client(port) as c:
                c.s.sendall(data)
        works(port, tries=20)


def test_parallel():
    """All workers in use: no mutual delay, one more is refused, port mapper responds"""
    clients = [Vxi() for _ in range(ARGS.workers)]
    try:
        lids = [c.link("gpib0,1") for c in clients]
        clients[0].start_read(lids[0], timeout=2000)
        start = time.monotonic()
        for _ in range(10):
            for c, lid in list(zip(clients, lids))[1:]:
                equal(c.error(UNLOCK, lid), NO_LOCK)
            works(PORTMAP)
        busy = time.monotonic() - start
        assert not select.select([clients[0].s], [], [], 0)[0], f"requests took {busy:.1f} s"
        with Client(CORE) as extra:
            t = time.monotonic()
            assert extra.closed() and time.monotonic() - t < 1, "extra client not refused"
        equal(clients[0].read_result()[0], TIMEOUT)
    finally:
        for c in clients:
            c.s.close()
    works(CORE, tries=20)


def test_full():
    """All workers in use: a client can reconnect right after closing"""
    clients = [Vxi() for _ in range(ARGS.workers)]
    try:
        for i in range(100):
            clients[0].s.close()
            clients.append(Vxi())
            clients.pop(0)
            clients[-1].expect(call(0), accepted(0))
    finally:
        for c in clients:
            c.s.close()
    works(CORE, tries=20)


def getport(prog, vers, proto, **kw):
    return call(GETPORT, u32(prog, vers, proto, 0), prog=PMAP_PROG, vers=2, **kw)


def udp_call(sock, message):
    sock.sendto(message, (ARGS.address, PORTMAP))
    return sock.recv(1024)


def test_portmap():
    """GETPORT over TCP and UDP, also while all workers are busy"""
    cases = [
        (getport(PROG, 1, TCP), accepted(0, u32(CORE))),
        (getport(PROG, 1, UDP), accepted(0, u32(0))),               # TCP only
        (getport(PROG, 2, TCP), accepted(0, u32(0))),
        (getport(PROG + 1, 1, TCP), accepted(0, u32(0))),
        (call(0, prog=PMAP_PROG, vers=2), accepted(0)),
        (call(4, prog=PMAP_PROG, vers=2), accepted(3)),             # DUMP
        (call(GETPORT, u32(PROG, 1, TCP), prog=PMAP_PROG, vers=2), accepted(4)),
        (call(GETPORT, prog=PMAP_PROG, vers=3), accepted(2, u32(2, 2))),
    ]
    busy = [Vxi() for _ in range(ARGS.workers)]
    stuck = Client(PORTMAP)
    try:
        for c in busy:
            c.start_read(c.link("gpib0,1"), timeout=1000)
        stuck.s.sendall(b"\x80")                                   # incomplete record
        with Client(PORTMAP) as c, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
            u.settimeout(2)
            start = time.monotonic()
            for message, want in cases:
                c.expect(message, want)
                assert udp_call(u, message) == want, "wrong UDP reply"
            u.sendto(b"garbage", (ARGS.address, PORTMAP))           # ignored
            assert udp_call(u, getport(PROG, 1, TCP, xid=7)) == accepted(0, u32(CORE), xid=7)
            took = time.monotonic() - start
            assert not select.select([c.s for c in busy], [], [], 0)[0], f"took {took:.1f} s"
        for c in busy:
            equal(c.read_result()[0], TIMEOUT)
    finally:
        for c in busy + [stuck]:
            c.s.close()


def test_reconnect():
    """200 short connections, closed cleanly or by reset"""
    for i in range(200):
        port = CORE if i % 2 else PORTMAP
        with Client(port) as c:
            c.expect(null(port), accepted(0))
            if i % 4 < 2:
                c.s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, pack("ii", 1, 0))
        time.sleep(0.005)


def test_idle():
    """Incomplete records and idle port mapper clients are dropped, VXI-11 clients stay"""
    idle, partial = Client(CORE), []
    for port in CORE, PORTMAP:
        c = Client(port, timeout=15)
        c.s.sendall(frag(null(port))[:-1])
        partial.append(c)
    partial.append(Client(PORTMAP, timeout=15))
    start = time.monotonic()
    for c in partial:
        assert c.closed()
    took = time.monotonic() - start
    assert 9 < took < 13, f"closed after {took:.1f} s"
    idle.expect(call(0), accepted(0))
    idle.s.close()


# ----------------------------------------------------------- links and locks

def test_links():
    """Device names, foreign and old link IDs, all links in use"""
    with Vxi() as a, Vxi() as b:
        for device, error in {
                "gpib0": 0, "GPIB0,5": 0, "gpib0,0": 0, "gpib0,30,30": 0,
                "gpib0,31": BAD_ADDRESS, "gpib0,5,31": BAD_ADDRESS, "gpib0,99999999999": BAD_ADDRESS,
                "gpib0,": SYNTAX, "gpib0,a": SYNTAX, "gpib0,-1": SYNTAX, "gpib0,5,": SYNTAX,
                "gpib0,,5": SYNTAX, "gpib0,5,6,7": SYNTAX, "gpib0, 5": SYNTAX,
                "gpib1,5": NOT_ACCESSIBLE, "inst0": NOT_ACCESSIBLE, "": NOT_ACCESSIBLE,
                "gpib00": NOT_ACCESSIBLE}.items():
            got = a.create(device)
            assert got[0] == error and got[2] != 0 and got[3] == MAX_WRITE, f"{device!r}: {got}"
        lid = a.link("gpib0,1")
        equal([b.error(DESTROY, lid), b.lock(lid), b.error(UNLOCK, lid), b.write(lid, b"x")[0],
               b.read(lid)[0], b.error(CLEAR, lid, 0, 0, 0)], [BAD_LINK] * 6)
        equal((a.error(DESTROY, lid), a.error(DESTROY, lid)), (0, BAD_LINK))
        assert a.link("gpib0,1") != lid
        for old in lid, 0, 0xFFFFFFFF, 0x7FFFFFFF, 255:
            equal(a.write(old, b"x")[0], BAD_LINK)
    time.sleep(0.2)
    with Vxi() as a, Vxi() as b:
        assert len({a.link("gpib0,1") for _ in range(MAX_LINKS)}) == MAX_LINKS
        equal(b.create("gpib0,1")[0], RESOURCES)
        a.s.close()
        time.sleep(0.2)
        b.link("gpib0,1")


def test_errors_vxi():
    """Parameter errors and operations the link or the backend does not support"""
    with Vxi() as c:
        dev, intf = c.link("gpib0,1"), c.link("gpib0")
        equal(c.write(dev, bytes(MAX_WRITE + 1)), (PARAMETER, 0))
        for lid in dev, intf:
            for proc in READSTB, TRIGGER, CLEAR, REMOTE, LOCAL:
                equal(c.error(proc, lid, 0, 0, 500), UNSUPPORTED)


def test_locks():
    """Conflicts between devices and interface, waiting, release on disconnect"""
    names = "gpib0,1", "gpib0,2", "gpib0", "gpib0,1,5"
    a, b = Vxi(), Vxi()
    a1, a2, a_intf, a_sec = [a.link(n) for n in names]
    b1, b2, b_intf, b_sec = lids = [b.link(n) for n in names]

    def state():
        """A lock is free if it can be taken."""
        result = []
        for lid in lids:
            result.append(b.lock(lid))
            if result[-1] == 0:
                b.error(UNLOCK, lid)
        return result

    equal(state(), [0, 0, 0, 0])
    equal((a.lock(a1), a.lock(a1)), (0, LOCKED))
    equal(state(), [LOCKED, 0, LOCKED, 0])
    equal((a.write(a_intf, b"x")[0], b.write(b1, b"x")[0], b.read(b_intf)[0]), (LOCKED,) * 3)
    equal(b.error(UNLOCK, b1), NO_LOCK)
    equal((a.error(UNLOCK, a1), a.lock(a_intf)), (0, 0))
    equal(state(), [LOCKED] * 4)
    equal((a.error(DESTROY, a_intf), a.lock(a_sec)), (0, 0))
    equal(state(), [0, 0, LOCKED, LOCKED])
    equal((a.error(UNLOCK, a_sec), a.lock(a1)), (0, 0))

    for flags, timeout, least, most in ((WAITLOCK, 0, 0, 250), (0, 2000, 0, 250), (WAITLOCK, 500, 500, 800)):
        result, ms = timed(lambda: b.lock(b1, flags, timeout))
        assert result == LOCKED and least <= ms < most, f"error {result} after {ms:.0f} ms"
    result, ms = timed(lambda: b.create("gpib0,1", 1, 400))
    assert result[:2] == (LOCKED, 0) and 400 <= ms < 700, f"{result} after {ms:.0f} ms"
    b.start(LOCK, u32(b1, WAITLOCK, 5000))
    time.sleep(0.3)
    a.s.close()                     # frees the lock
    result, ms = timed(b.result)
    assert result == u32(0) and ms < 400, f"lock after {ms:.0f} ms"
    b.s.close()


def test_lock_stress():
    """Six clients compete for the lock: never two at once, all get their turn"""
    held, errors, counts = [], [], []
    end = time.monotonic() + 8

    def run(device):
        n = 0
        try:
            with Vxi(timeout=10) as c:
                lid = c.link(device)
                while time.monotonic() < end:
                    equal(c.lock(lid, WAITLOCK, 8000), 0)
                    held.append(device)
                    n += 1
                    if len(held) > 1:
                        errors.append("lock held twice")
                    held.pop()
                    equal(c.error(UNLOCK, lid), 0)
        except (AssertionError, EOFError, OSError) as e:
            errors.append(repr(e))
        counts.append(n)

    threads = [threading.Thread(target=run, args=(d,)) for d in ("gpib0,1", "gpib0") * 3]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errors, errors[:3]
    assert min(counts) * 2 > max(counts), f"unfair: {counts}"


# ------------------------------------------------------- with the instrument

def test_write(inst):
    """Data arrives unchanged, all byte values, maximum length"""
    data = bytes(range(256)) * (MAX_WRITE // 256)
    with Vxi() as c:
        lid = c.link("gpib0,5")
        for part in b"*IDN?\n", b"\0", b"no terminator", data:
            equal(c.write(lid, part), (0, len(part)))
            inst.expect(part)
        equal(c.write(lid, b""), (0, 0))


def test_read(inst):
    """End of message, term char, short reads, all byte values, long messages"""
    with Vxi() as c:
        lid = c.link("gpib0,5")
        inst.send(b"ACME,1\nsecond\r\nthird\r")
        equal([c.read(lid) for _ in range(3)],
              [(0, R_END, b"ACME,1\n"), (0, R_END, b"second\n"), (0, R_END, b"third\n")])
        inst.send(b"abc;def\n")
        equal(c.read(lid, term=ord(";")), (0, R_CHR, b"abc;"))
        equal(c.read(lid, 2), (0, R_COUNT, b"de"))
        equal(c.read(lid, 2, term=10), (0, R_COUNT | R_CHR | R_END, b"f\n"))
        equal(c.read(lid, 0), (0, R_COUNT, b""))
        data = bytes(b for b in range(256) if b not in b"\r\n")
        inst.send(data)
        equal(c.read(lid, len(data)), (0, R_COUNT, data))
        data = b"0123456789abcdef" * 250                    # longer than one reply
        c.start_read(lid, 100000)
        inst.send(data + b"\n")
        error, reason, got = c.read_result()
        equal((error, reason), (0, 0))
        equal(c.read(lid, 100000), (0, R_END, data[len(got):] + b"\n"))


def test_io_timeout(inst):
    """Timeout with partial data, while another client has the bus, client disconnects"""
    with Vxi() as a, Vxi() as b:
        la, lb = a.link("gpib0,5"), b.link("gpib0,6")
        inst.send(b"part")
        for timeout, most, data in ((400, 600, b"part"), (0, 200, b"")):
            result, ms = timed(lambda: a.read(la, timeout=timeout))
            assert result == (TIMEOUT, 0, data) and timeout <= ms < most, f"{result} after {ms:.0f} ms"
        a.start_read(la, timeout=1500)
        time.sleep(0.1)
        result, ms = timed(lambda: b.write(lb, b"late", timeout=300))
        assert result == (TIMEOUT, 0) and 300 <= ms < 500, f"{result} after {ms:.0f} ms"
        b.start_write(lb, b"after the read")
        inst.send(b"answer\n")
        equal(a.read_result(), (0, R_END, b"answer\n"))
        equal(b.write_result(), (0, 14))
        inst.expect(b"after the read")
        a.start_read(la, timeout=20000)
        time.sleep(0.1)
        a.s.close()
        result, ms = timed(lambda: b.write(lb, b"free"))
        assert result == (0, 4) and ms < 500, f"{result} after {ms:.0f} ms"
        inst.expect(b"free")


def test_abort_lock():
    """Abort while waiting for a lock, without a call in progress, invalid links"""
    with Vxi() as a, Vxi() as b, Abort(a) as x:
        la, lb = a.link("gpib0,5"), b.link("gpib0,5")
        x.expect(call(0, prog=ABORT_PROG), accepted(0))
        x.expect(call(2, prog=ABORT_PROG), accepted(3))
        x.expect(call(1, prog=ABORT_PROG), accepted(4))
        for lid in 0, 0xFFFFFFFF, lb + 256:
            equal(x.abort(lid), BAD_LINK)
        equal(x.abort(la), 0)                       # nothing to abort
        equal(a.lock(la), 0)                        # not affected by the abort before
        for start in (lambda: b.start(LOCK, u32(lb, WAITLOCK, 20000)),
                      lambda: b.start(READSTB, u32(lb, WAITLOCK, 20000, 20000)),
                      lambda: b.start_write(lb, b"x", flags=END | WAITLOCK, lock_timeout=20000)):
            start()
            time.sleep(0.1)
            assert not select.select([b.s], [], [], 0)[0], "did not wait for the lock"
            equal(x.abort(la), 0)                   # another link
            time.sleep(0.1)
            assert not select.select([b.s], [], [], 0)[0], "aborted by another link"
            equal(x.abort(lb), 0)
            result, ms = timed(b.result)
            assert unpack("!I", result[:4])[0] == ABORTED and ms < 200, f"{result.hex()} after {ms:.0f} ms"
        equal(a.error(UNLOCK, la), 0)
        equal(b.lock(lb), 0)
        equal(b.error(DESTROY, lb), 0)
        equal(x.abort(lb), BAD_LINK)


def test_intr():
    """Interrupt channel: create, errors, closed by either side, one per connection"""
    with Vxi() as a, Interrupts(a) as i:
        lid = a.link("gpib0,5")
        equal(a.error(DESTROY_INTR), NO_CHANNEL)
        for kw in {"family": 1}, {"family": 2}, {"prog": PROG}, {"vers": 2}:
            equal(i.create(**kw), UNSUPPORTED)
        with socket.socket() as s:
            s.bind(("", 0))                         # nobody listens there
            result, ms = timed(lambda: i.create(port=s.getsockname()[1]))
            assert result == NO_CHANNEL and ms < 4000, f"{result} after {ms:.0f} ms"
        equal(i.enable(lid, b"no channel yet"), 0)
        equal(i.enable(lid + 256), BAD_LINK)
        a.expect(call(ENABLE_SRQ, u32(lid, 1) + opaque(bytes(41))), accepted(4))
        equal(i.enable(lid, bytes(40)), 0)
        i.open()
        equal(i.create(), HAS_CHANNEL)
        equal(a.error(DESTROY_INTR), 0)
        equal(i.s.recv(1), b"")
        equal(a.error(DESTROY_INTR), NO_CHANNEL)
        i.close()
        i.open()
        i.close()                                   # without telling the bridge
        time.sleep(0.2)
        i.open()
        equal(i.enable(lid, on=0), 0)
        a.s.close()
        i.s.settimeout(2)
        equal(i.s.recv(1), b"")
    works(CORE, tries=100)
    clients = [Vxi() for _ in range(ARGS.workers)]
    channels = [Interrupts(c).open() for c in clients]
    works(PORTMAP)
    for c, i in zip(clients, channels):
        equal(i.create(), HAS_CHANNEL)
        i.__exit__()
        c.s.close()
    works(CORE, tries=100)


def test_vanish():
    """Clients that vanish without closing: locks, bus and workers are free after about 25 s"""
    # Needs a direct connection: a proxy or an emulator would answer for the client
    observer, writer, owner, waiting, reading = (Vxi(timeout=60) for _ in range(5))
    idle = [Vxi() for _ in range(ARGS.workers - 5)]
    gone = [owner, waiting, reading, *idle]
    took, errors = {}, []

    def run(name, fn):
        try:
            result = fn()
            took[name] = time.monotonic() - start
            # nobody may listen at the address of the writer
            assert result == 0 or (name, result) == ("bus", IO_ERROR), f"error {result}"
        except (AssertionError, EOFError, OSError) as e:
            errors.append(f"{name}: {e!r}")

    def connect():
        while time.monotonic() - start < 50:
            try:
                works(CORE)
                return 0
            except (EOFError, ConnectionError):
                time.sleep(0.2)
        return -1

    lid, wid = observer.link("gpib0,5"), writer.link("gpib0,7")
    equal(owner.lock(owner.link("gpib0,5")), 0)
    waiting.start(LOCK, u32(waiting.link("gpib0,5"), WAITLOCK, 300000))
    reading.start_read(reading.link("gpib0,6"), timeout=300000)     # keeps the bus busy
    with Client(CORE) as c:
        assert c.closed(), "a worker is still free"
    start = time.monotonic()
    for c in gone:
        c.vanish()
    threads = [threading.Thread(target=run, args=a) for a in (
        ("lock", lambda: observer.lock(lid, WAITLOCK, 50000)),
        ("bus", lambda: writer.write(wid, b"x", timeout=50000)[0]),
        ("worker", connect))]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    for c in observer, writer, *gone:
        c.s.close()
    print("     " + ", ".join(f"{name} free after {t:.1f} s" for name, t in took.items()))
    assert not errors, errors
    assert all(20 < t < 32 for t in took.values()), took
    works(CORE, tries=100)


def test_docmd():
    """Parameter errors of device_docmd"""
    with Vxi() as c:
        lid, dev = c.link("gpib0"), c.link("gpib0,5")
        for cmd, data, size in ((COMMAND, bytes(129), 1), (COMMAND, bytes(4), 2), (STATUS, b"", 2),
                                (STATUS, 1, 4), (STATUS, bytes(2), 1), (STATUS, 0, 2), (STATUS, 9, 2),
                                (ATN, bytes(4), 2), (REN, 1, 1), (ADDRESS, 5, 2), (ADDRESS, 31, 4),
                                (ADDRESS, 1 << 24, 4), (IFC, b"x", 1)):
            equal((cmd, c.docmd(lid, cmd, data, size)), (cmd, (PARAMETER, b"")))
            equal(c.docmd(dev, cmd, data, size), (UNSUPPORTED, b""))
        for cmd in COMMAND - 1, 0, PASS, 0x02000B, 0x020011, 0xFFFFFFFF:
            equal(c.docmd(lid, cmd, 1, 4), (UNSUPPORTED, b""))
        equal(c.docmd(dev, IFC), (UNSUPPORTED, b""))
        equal(c.docmd(lid + 256, STATUS, 1, 2), (BAD_LINK, b""))
        with Vxi() as d:
            equal(d.lock(d.link("gpib0,7")), 0)
            equal(c.docmd(lid, STATUS, 1, 2), (LOCKED, b""))


def test_abort(inst):
    """Abort a running read and a job that waits for the bus; the next calls work"""
    with Vxi() as a, Vxi() as b, Abort(b) as x:
        la, lb = a.link("gpib0,5"), b.link("gpib0,6")
        inst.send(b"part")
        a.start_read(la, timeout=20000)
        time.sleep(0.3)
        b.start_write(lb, b"queued", timeout=20000)
        time.sleep(0.1)
        equal(x.abort(lb), 0)
        result, ms = timed(b.write_result)
        assert result == (ABORTED, 0) and ms < 200, f"{result} after {ms:.0f} ms"
        assert not select.select([a.s], [], [], 0.1)[0], "the running read ended, too"
        b.start_write(lb, b"after the abort", timeout=20000)
        a.start_write(la, b", pending call")    # not in progress yet, so not aborted
        time.sleep(0.1)
        equal(x.abort(la), 0)
        result, ms = timed(a.read_result)
        assert result == (ABORTED, 0, b"part") and ms < 200, f"{result} after {ms:.0f} ms"
        equal(b.write_result(), (0, 15))
        equal(a.write_result(), (0, 14))
        inst.expect(b"after the abort, pending call")
        for _ in range(50):
            a.start_read(la, timeout=20000)
            time.sleep(random.uniform(0, 0.02))
            equal(x.abort(la), 0)
            if not select.select([a.s], [], [], 0.3)[0]:
                equal(x.abort(la), 0)           # the first one came before the read
            equal(a.read_result(), (ABORTED, 0, b""))
        inst.send(b"answer\n")
        equal(a.read(la), (0, R_END, b"answer\n"))


def test_clients(inst):
    """Five clients at the same time: every message complete and in order"""
    end, errors, sent = time.monotonic() + 8, [], [0] * 5

    def run(i):
        try:
            lid = clients[i].link(f"gpib0,{i}")
            while time.monotonic() < end:
                message = b"%d:%d:%s\n" % (i, sent[i], b"q" * random.randrange(60))
                equal(clients[i].write(lid, message, timeout=8000), (0, len(message)))
                sent[i] += 1
        except (AssertionError, EOFError, OSError) as e:
            errors.append(repr(e))

    clients = [Vxi(timeout=10) for _ in range(5)]
    threads = [threading.Thread(target=run, args=(i,)) for i in range(5)]
    for t in threads:
        t.start()
    while any(t.is_alive() for t in threads):
        inst.poll()
    for _ in range(10):
        inst.poll()
    for c in clients:
        c.s.close()     # not earlier: the log output would end up in a message
    lines = inst.LOG.sub(b"", inst.buf).splitlines()
    inst.buf = b""
    assert not errors, errors[:3]
    assert min(sent) * 2 > max(sent), f"unfair: {sent}"
    for i in range(5):
        equal([int(m.split(b":")[1]) for m in lines if m.startswith(b"%d:" % i)], list(range(sent[i])))
    equal(len(lines), sum(sent))


TESTS = {name[5:]: fn for name, fn in globals().items() if name.startswith("test_")}


def main():
    global ARGS
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("address")
    ap.add_argument("tests", nargs="*", help="tests to run (default: all): " + " ".join(TESTS))
    ap.add_argument("--port", help="serial port of the board")
    ap.add_argument("--workers", type=int, default=8, help="CONFIG_ONC_RPC_MAX_WORKERS")
    ARGS = ap.parse_args()
    unknown = [t for t in ARGS.tests if t not in TESTS]
    if unknown:
        ap.error(f"unknown test(s): {' '.join(unknown)}")
    inst = Instrument(ARGS.port) if ARGS.port else None
    failed = 0
    for name in ARGS.tests or TESTS:
        test = TESTS[name]
        args = [inst] if test.__code__.co_varnames[:test.__code__.co_argcount] else []
        if args and not inst:
            print(f"skip {name:11s}          needs --port")
            continue
        start = time.monotonic()
        try:
            if inst:
                inst.flush()
            test(*args)
            result = "ok  "
        except (AssertionError, EOFError, OSError) as e:
            result, failed = "FAIL", failed + 1
            print(f"     {type(e).__name__}: {e}")
        print(f"{result} {name:11s} {time.monotonic() - start:5.1f} s  {test.__doc__}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
