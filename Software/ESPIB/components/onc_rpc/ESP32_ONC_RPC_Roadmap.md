# ESP32-S3 – VXI-11.2 GPIB Bridge Roadmap

## 1. Objective

Implement a LAN-to-GPIB bridge on the ESP32-S3 in C with ESP-IDF, following VXI-11 and VXI-11.2 (TCP/IP-IEEE 488.1 Interface). The required subset of ONC RPC v2 and XDR is implemented in the standalone component `onc_rpc`, without an external RPC runtime library.

The bridge is the GPIB controller for one or more devices. The default use case is one ESP32 with one instrument; additional devices are simply links with other addresses. The bridge contains no device-specific code: no command parsing, no terminator insertion, no per-instrument workarounds.

### Constraints

- IPv4, lwIP BSD sockets, FreeRTOS; network initialization by the application.
- Several concurrent TCP clients and links. Capacities are set in Kconfig.
- Static contexts and buffers; no dynamic allocation per RPC request in our own code. lwIP manages its own memory.
- Byte-transparent payloads.
- No dynamic service registration, general-purpose RPC server, or external RPC library.
- Trusted laboratory network only; no authentication and no Internet exposure.
- The GPIO mapping is fixed and tested on the PCB: `Hardware/espib_gpio_gpib_mapping.md`.

### Known deviations from VXI-11.2

- No RJ-45/10BASE-T connector and no IEEE 488.1 compliant bus drivers. Do not claim full compliance.
- `Pass Control` (docmd 0x020004) returns error 8.

## 2. Architecture

```text
 Clients --TCP--> conn_worker[0..N-1] --gpib_job_t*--> gpib_task --> Bus
                    ^ fd       ^  +---- notify <-----------+
                    |          | cancel
 :111 / Core / Abort -> net_task (select)
 SRQ pin --ISR--> srq_task --device_intr_srq--> Client
 USB port <--> terminal --gpib_job_t*--> gpib_task
```

```text
main -> vxi11 -> onc_rpc   (XDR, record marking, message codec, dispatch)
              -> gpib      (worker -> control sequences -> line handshake)
     -> terminal -> gpib
```

`onc_rpc` and `gpib` know nothing about each other or about `vxi11` and `terminal`. Those two are clients of `gpib` with equal rights.

### 2.1 Tasks

| Task | Priority / core | Responsibility |
|---|---|---|
| `gpib_task` | 10 / 1 | Only code that drives the bus; executes jobs one after another |
| `srq_task` | 9 / 0 | Woken by the SRQ interrupt; sends `device_intr_srq` |
| `net_task` | 8 / 0 | `select()` loop: portmapper, abort channel, `accept()`; never blocks in a handler |
| `conn_worker` x N | 7 / 0 | One per core connection: receive, dispatch, wait, reply |
| `terminal` | 6 / 0 | Reads the USB port, executes its commands, waits, replies |

`net_task` runs above the workers: two clients under continuous load otherwise keep it from accepting connections and handling aborts. If no worker is free, it waits up to 50 ms for one that is just closing its connection.

Initial values, not standard requirements: N = 8, 4 KB stack and 3 KB each for RX and TX per worker (about 80 KB in total). Measured on the board with Wi-Fi: 172 KB heap free after start, 128 KB minimum under full load, at most 1.5 KB of each 4 KB worker stack used. `CONFIG_LWIP_MAX_SOCKETS` = 32, `CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE` = 16 and `CONFIG_FREERTOS_HZ` = 1000 are set in `sdkconfig.defaults`.

A new connection is then closed; it must not hang in the backlog.

### 2.2 IPC

1. **Job list with mutex**, not an `xQueue`: a queued job must be removable, otherwise an abort waits behind another device's long read.
2. **Link table with mutex**: links, SRQ handles, cancel flags. Never held during I/O. The locks have a list and mutex of their own in `gpib_lock.c`, because they also apply to the terminal.
3. **Task notification as a pure wake-up** ("re-check your condition"): job done, lock released, cancelled. Spurious wake-ups are harmless.

Jobs and buffers live in the static connection context. Invariant: **cancelling means setting the flag and waiting for completion; a worker never abandons a submitted job.**

### 2.3 Decisions

- **Locks:** a lock on the interface link `gpib0` locks the whole bus. Two links conflict if they have the same address or if one of them is an interface link. The specification leaves this open.
- **`io_timeout`:** the deadline starts once no foreign lock blocks the request, and includes the time spent waiting for the bus. Otherwise the client gives up before the reply arrives. Round very small values, including 0, up to a configured minimum.
- **No bus preemption:** a pending read occupies the bus until data, timeout or abort. Clients with several devices use SRQ and `device_readstb`.
- **`gpib.h` is the backend contract.** VXI-11.2 is defined in terms of IEEE 488.1 operations, so there is no additional abstract backend interface. Job list, timeout and cancellation exist once in `gpib.c`; a backend (`gpib_backend.h`) only executes single jobs. The UART test backend and the bus hardware are two such backends.

### 2.4 Order of work

1. A-F: `onc_rpc`
2. G, H, K, J: portmapper and VXI-11 against the UART backend
3. I: `gpib` component, verified on a real instrument
4. L: integration with real GPIB
5. M, N, O: abort, SRQ, docmd

## 3. Work Package A – Component Skeleton

Files: `CMakeLists.txt`, `Kconfig`, `include/onc_rpc.h`.

- [x] Create the component using `idf_component_register()`. The lwIP dependency follows with Work Package F.
- [x] Build for target `esp32s3` with ESP-IDF v6.1.
- [x] Define configuration limits.

Suggested initial values for `vxi11`: Core port 5000, abort port 5001, maximum payload per write 2048 bytes (the standard requires at least 1024; more costs RAM twice per worker). `CONFIG_ONC_RPC_RECORD_SIZE` = payload plus headers and padding.

**Acceptance criteria:** Empty component builds for ESP32-S3. No socket or VXI-11 logic.

Resource: [ESP-IDF Build System](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/build-system.html).

## 4. Work Package B – XDR Codec

Files: `rpc_xdr.c`, `rpc_xdr.h`.

- [x] Reader/writer context with buffer, capacity, cursor, and error status.
- [x] `xdr_read_u32()` / `xdr_write_u32()`; add signed 32-bit integers, Boolean, and enum.
- [x] Fixed opaque and variable opaque; strings with explicit lengths.
- [x] Write four-byte alignment padding and account for it when reading.
- [x] Check remaining capacity before every access; prevent length overflows.
- [x] No unaligned pointer casts, direct transmission of C structs, or `strlen()` on binary data.

**Acceptance criteria:** 42 is encoded as `00 00 00 2A`, variable opaque `ABC` as `00 00 00 03 41 42 43 00`. Truncated buffers and oversized lengths are rejected without reading or writing outside the buffer.

Resource: [RFC 4506 – XDR](https://www.rfc-editor.org/rfc/rfc4506.html), Section 4 (data types), particularly integer, Boolean, opaque, and string.

## 5. Work Package C – RPC Message Codec

Files: `rpc_message.c`, `rpc_message.h`.

- [x] Decode CALL header: XID, message type, RPC version, program, program version, procedure.
- [x] Read credential and verifier as bounded opaque_auth structures; maximum 400 bytes per authentication body.
- [x] Support AUTH_NONE; initially reject other authentication flavors with an appropriate AUTH_ERROR. Add AUTH_SYS only if required by a client; do not treat it as genuine identity verification.
- [x] Encode Accepted Reply and Denied Reply, including their different union branches.
- [x] Implement SUCCESS, PROG_UNAVAIL, PROG_MISMATCH (version range), PROC_UNAVAIL, GARBAGE_ARGS, SYSTEM_ERR, RPC_MISMATCH, and AUTH_ERROR.
- [x] Return the original XID; pass the argument region as a bounded view of the RX buffer.
- [x] Discard messages or close the TCP connection if the header cannot be reconstructed; do not invent an XID.

**Acceptance criteria:** Headers match RFC 5531. Incorrect RPC version, invalid authentication lengths, and truncated headers are handled. No sockets or concrete services yet.

Resource: [RFC 5531 – ONC RPC v2](https://www.rfc-editor.org/rfc/rfc5531.html), Sections 8–10 (messages and authentication).

## 6. Work Package D – Dispatcher

Files: `rpc_dispatch.c`, `rpc_dispatch.h`.

- [x] Define static service/procedure descriptors.
- [x] Validate program, version, and procedure in that order.
- [x] Define a handler interface with XDR reader, XDR writer, and explicit service context.
- [x] Implement NULL procedure (0).
- [x] Fully validate arguments before a handler causes side effects.
- [x] Separate RPC protocol errors from future VXI-11 device errors.

**Acceptance criteria:** Unknown programs, versions, and procedures return the appropriate errors. No networking or VXI-11 dependency.

## 7. Work Package E – TCP Record Marking

Files: `rpc_record.c`, `private_include/rpc_record.h`.

- [x] Read four-byte fragment header: highest bit = final fragment, lower 31 bits = length.
- [x] Develop a state machine for partial headers, partial fragments, and complete records.
- [x] Assemble multiple fragments into one record; process multiple records in an input stream.
- [x] Bound total length and fragment count before copying; handle empty fragments correctly.
- [x] Initially encode replies as a single final fragment.
- [x] Abort oversized or incomplete records in a controlled manner; no unbounded memory reservation.

**Acceptance criteria:** Records arriving in arbitrary pieces and in several fragments are assembled correctly; the following record stays untouched. A final fragment header for 40 bytes is `80 00 00 28`. Limits are enforced.

Resource: RFC 5531, Section 11 (Record Marking). UDP does not use record marking.

## 8. Work Package F – Connections and FreeRTOS

Files: `rpc_server.c`, `include/rpc_server.h`; `main/wifi.c`, `main/services.c`, `tools/bench/vxi11_check.py`.

- [x] `net_task`: listening sockets, `select()`, `accept()`; hand the socket to a free worker or close it.
- [x] `conn_worker`: recv → record → message codec → dispatcher → reply → send. RPCs of one connection are processed strictly in order.
- [x] Non-blocking service mode for short handlers in `net_task` (portmapper, abort), using the same record state machine per connection.
- [x] Handle partial `send()` results, EOF, socket errors, and timeouts.
- [x] Absolute deadlines for incomplete records and send operations. Do not close idle connections; detect dead clients with TCP keepalive.
- [x] Connection-closed callback so that services can release their resources.
- [x] `rpc_server_start()` returns once all ports are listening. The server runs until reset; there is no stop function.
- [x] Log minimum free stack and heap when a connection closes.
- [x] Run the acceptance test on the board over Wi-Fi.
- [x] Check on the board that a client that vanished without closing is dropped after about 25 s (`vanish` test): with a lock, waiting for a lock and during a read that occupies the bus.

**Acceptance criteria:** A Python socket client calls a temporary echo service over Wi-Fi, including fragmented, truncated and malformed records; Wireshark shows correct RPC messages. N clients work in parallel, and one blocked handler does not delay the others. Client N+1 is closed immediately. Repeated connections, partial transfers, and disconnections cause neither leaks nor a blocked server.

Status: tested on the board over Wi-Fi, first with a temporary echo service, now through VXI-11 with `vxi11_check.py`. No heap loss after 800 connections. Median response time of a NULL call: 7–8 ms.

Resources: [ESP-IDF lwIP](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/lwip.html), [FreeRTOS](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/freertos_idf.html).

**Milestone M1:** Standalone ONC-RPC server with echo service works.

## 9. Work Package G – Static Portmapper

Files: `portmapper.c`, `portmapper.h`.

- [x] RPC program 100000, version 2, port 111; NULL (0), GETPORT (3).
- [x] GETPORT arguments: program, version, transport protocol, port (each u32).
- [x] Static table of program, version, protocol and port; unknown combination → 0.
- [x] Entry for VXI-11 Core: program 395183 (0x0607AF), version 1, TCP (6).
- [x] TCP uses existing record marking; process UDP datagrams directly as RPC messages.
- [x] Runs in `net_task`; a slow TCP client must not block UDP, abort or `accept()`.
- [x] Close idle TCP connections after 10 s, so that they cannot use up the connections for the abort channel.
- [x] Advertise services only after successful `listen()`: all ports are opened before the first request is answered.
- [x] Initially omit SET, UNSET, DUMP, and CALLIT; return PROC_UNAVAIL.

**Acceptance criteria:** GETPORT over TCP and UDP returns the expected port; unknown services and requests for a UDP mapping of the TCP-only Core return 0. NULL works. Portmapper remains reachable during a blocked Core request. `rpcinfo -p` requires DUMP and is not an acceptance criterion.

Status: the `portmap` test in `vxi11_check.py` passes on the board; broadcast requests are answered as well.

Resource: [RFC 1833 – Binding Protocols](https://www.rfc-editor.org/rfc/rfc1833.html), Section 3 (Port Mapper v2).

## 10. Work Package H – VXI-11 Data Types, Links and Locks

Files: `vxi11_xdr.c/.h`, `vxi11_link.c/.h`.

- [x] Codecs for all core RPC structures from VXI-11 Section C.
- [x] Watch the field order: `device_write` and `device_read` carry `io_timeout` before `lock_timeout`, `Device_GenericParms` the other way round.
- [x] XDR encodes `char`, `unsigned char` and `unsigned short` (`termChar`, `stb`, `abortPort`, `hostPort`) as four bytes.
- [x] Static link table; at least 14 links per connection (VXI-11.2 RULE B.4).
- [x] Link: ID with generation counter, owning connection, address, lock flag, busy and abort flags.
- [x] Link IDs are unique across all connections, because aborts arrive on a different connection. On the core channel, reject IDs owned by another connection with error 4.
- [x] Parse `gpib0`, `gpib0,<pad>`, `gpib0,<pad>,<sad>`; validate the ranges. `create_link` performs no bus access.
- [x] Locks: conflict rule from section 2.3; `waitlock` and `lock_timeout`; a repeated `device_lock` by the owner returns error 11.
- [x] Releasing a lock wakes the waiting workers. The link that has waited longest goes first; links still blocked by another lock are skipped, so that a client can lock two devices one after the other.
- [x] Waiting for a lock also ends when the client disconnects.
- [x] `destroy_link` and connection loss release locks and links.

**Acceptance criteria:** Handled correctly, verified over RPC together with Work Package J: stale and foreign IDs, table exhaustion (error 9), invalid addresses, lock conflicts between two devices and between device and interface link, cleanup after disconnection.

Status: checked on the board together with Work Package J, including six clients competing for one lock.

Resource: the VXI-11 specification (sections B.4–B.6 and C) and VXI-11.2 (sections B.1–B.3), available from the VXIbus Consortium.

## 11. Work Package I – GPIB Component

Files: `include/gpib.h`, `private_include/gpib_backend.h`, `gpib.c`, `gpib_hal.c`, `gpib_handshake.c`, `gpib_protocol.c`.

The interface is defined in `gpib.h`: `gpib_submit()`, `gpib_wait()` and `gpib_cancel()` for jobs with an operation, address, deadline, buffers and results. A query remains a separate write and read. The operations for `device_docmd` are added with Work Package O.

**I1 – HAL and handshake** (`gpib_hal.c`, `gpib_handshake.c`)

- [x] HAL: open-drain line control, data byte, talker and listener direction.
- [x] The pin mapping exists only once. The former bench console was replaced by the terminal (Work Package P).
- [x] Source handshake: NRFD and NDAC both released before DAV means no listener. Reported as an error after 1 ms.
- [x] Acceptor handshake with EOI detection. Keep NRFD asserted after the last byte until ATN is asserted, otherwise a byte can be lost.
- [x] Use the job deadline instead of a fixed line timeout and check the cancel flag while waiting.
- [x] Poll for 1 ms, then sleep one tick between polls. During fast transfers, let other tasks run every 50 ms (task watchdog).
- [x] ATN is controlled by the caller, not released automatically after commands.

**I2 – Control sequences** (`gpib_protocol.c`)

- [x] SEND, RECEIVE, SEND COMMAND, device clear, trigger, remote, local, serial poll, IFC as defined in IEEE 488.2, 16.2.
- [ ] Verify every sequence against the standard. It is not in this repository; the implementation is from memory.
- [x] Primary and secondary addresses; address the device again for every operation, except for a read that continues a partial one (some devices start their message over when addressed again).
- [x] After power-on: IFC pulse, then REN true (VXI-11.2 RULE B.5).
- [x] After timeout, cancel or error: take control, unaddress, release data and handshake lines. No automatic IFC, since it affects all devices.

**I3 – Worker** (`gpib.c`)

- [x] `gpib_task` with job list; `gpib_cancel()` removes queued jobs immediately and flags running ones. A queued job also ends at its deadline.
- [x] Backend for the bus hardware, the default in Kconfig.
- [x] SRQ interrupt and level query for `srq_task`.

**Acceptance criteria:** With a real instrument, checked with `tools/bench`: read and write with and without EOI, TermChar, full buffer followed by a continued read without byte loss, serial poll. Also a missing listener, a stalled handshake, cancel while queued and while running, and two devices with different addresses.

Status: tested in QEMU against a simulated bus with fast, slow and stalling devices, primary and secondary addresses. Tested over VXI-11 on a real instrument (Keithley 617): write, read, serial poll, device clear, trigger, remote/local, 360 ms handshake hold-off, timeout during write and read with recovery, reading a message in parts, abort, no error in 86 queries. Not yet tested on the real bus: several instruments, secondary addresses.

Known from the write test with a Fluke 45 (branch `test/fluke45`): the meter holds off single bytes for up to 80 ms.

Resources: [Keysight – GPIB Fundamentals](https://helpfiles.keysight.com/csg/e5080a/programming/learning_about_gpib/gp-ib_fundamentals.htm), [HP-IB Tutorial](https://www.hp9845.net/9845/tutorials/hpib/index.html), [Linux-GPIB Documentation](https://linux-gpib.sourceforge.io/doc_html/).

## 12. Work Package J – VXI-11 Core Procedures

Files: `vxi11_core.c`, `include/vxi11.h`. Program 395183, version 1, plus NULL (0).

| Procedure | No. | Device link | Interface link (`gpib0`) |
|---|---:|---|---|
| create_link | 10 | no bus access | no bus access |
| device_write | 11 | address, send data | send data only |
| device_read | 12 | address, receive | receive only |
| device_readstb | 13 | serial poll | error 8 |
| device_trigger | 14 | address, GET | GET only |
| device_clear | 15 | SDC | DCL |
| device_remote | 16 | remote with lockout | error 8 |
| device_local | 17 | GTL | error 8 |
| device_lock / device_unlock | 18 / 19 | no bus access | no bus access |
| destroy_link | 23 | no bus access | no bus access |

- [x] Common sequence: validate link → mark busy, clear cancel flag → wait for foreign locks → submit job → wait → reply. Reply only after the action is complete.
- [x] While waiting for a job or lock, check periodically whether the client has disconnected, and cancel if so.
- [x] Map the END flag to EOI. Never add or remove terminators.
- [x] Read reason bits: REQCNT (1), CHR (2), END (4), combined if several apply. If the reply buffer is full, return reason 0 so that the client continues reading.
- [x] Return the transferred byte count for timeout and abort as well.
- [x] Errors: 4 invalid link, 5 parameter error (including data larger than `maxRecvSize`), 11 locked, 15 timeout, 17 I/O error (including no listener), 23 abort.

**Acceptance criteria:** With the UART backend over real RPC transport: write, read, link and lock procedures; two clients with different devices, two links to the same device, lock contention, invalid links, timeouts, large payloads, disconnection during a read.

Status: `vxi11_check.py` passes on the board over Wi-Fi. `create_link` returns abort port 0 until Work Package M. `device_enable_srq`, `device_docmd` and the interrupt channel procedures are answered with PROC_UNAVAIL until Work Packages N and O.

## 13. Work Package K – UART Test Backend

File: `gpib/gpib_uart.c`, optional, selected with `CONFIG_GPIB_UART_BACKEND`. Executes the jobs on the console UART instead of the bus. It allows end-to-end tests without GPIB hardware. Since Work Package P, USB no longer shows this output: use the UART pins or the UART port of the dev board.

- [x] Use the console UART. Log output appears between the data; test scripts filter it out.
- [x] `GPIB_SEND` outputs bytes unchanged. `GPIB_RECEIVE` reads until the end of the line, which simulates EOI and is distinct from a requested TermChar. CR, LF and CR LF arrive as LF.
- [x] All other operations return "not supported".
- [x] Preserve remaining data after message termination for the next read.
- [x] No artificial response to `*IDN?`; enter the response at the terminal.

**Acceptance criteria:** An ASCII command appears at the terminal and the manually entered response reaches the client. Test timeout, short reads, and transparency for 0x00 and 0xFF.

Status: tested on the board, including a write that takes longer than its timeout: the reported byte count matches what arrived.

## 14. Work Package L – End-to-End Acceptance

- [x] Install PyVISA and pyvisa-py on the host. Used: PyVISA 1.16.2, pyvisa-py 0.8.1.
- [x] Open explicit resources. `list_resources()` finds the bridge, but as `TCPIP::<address>::INSTR` without the GPIB address, which does not work as a resource.
- [x] Run with the UART backend.
- [x] Run with real GPIB (`tools/bench/visa_query.py`).

```python
import pyvisa
rm = pyvisa.ResourceManager('@py')
with rm.open_resource('TCPIP0::192.168.1.50::gpib0,27::INSTR') as dev:
    dev.timeout = 10000
    dev.write_raw(b'F1R0C0X')   # command for the device under test
    print(repr(dev.read_raw()))
rm.close()
```

IP and address are examples.

- [ ] Trace GETPORT → TCP connection → Create Link → Write → Read → Destroy Link in Wireshark. According to its source, pyvisa-py opens one connection per resource and does not use the abort channel.
- [ ] Test repeated opening/closing, disconnection, timeout, and reconnection.
- [ ] Operate two GPIB devices from one script and from two scripts in parallel.
- [ ] Log free heap, minimum free heap, task stack high-water mark, and socket lifetime.

**Milestone M2 / Version 0.1:** Bidirectional PyVISA ↔ UART communication works. Reached.

**Milestone M3 / Version 0.2:** PyVISA communicates with a real GPIB device; two devices work on one bridge.

Resources: [PyVISA](https://pyvisa.readthedocs.io/), [pyvisa-py](https://github.com/pyvisa/pyvisa-py), [python-vxi11 as an independent client reference](https://github.com/python-ivi/python-vxi11), [Wireshark RPC](https://www.wireshark.org/docs/dfref/r/rpc.html).

## 15. Work Package M – Abort Channel

Program 395184 (0x0607B0), version 1, `device_abort` (1), handled in `net_task`.

- [x] Return the same abort port in every `create_link` reply (5001).
- [x] Abort only an RPC in progress, including waits for a lock or the bus. Not affected: `destroy_link`, `device_enable_srq`, `device_unlock`.
- [x] Send the abort reply first, then cancel (RULE B.6.107). The aborted RPC returns error 23.

**Acceptance criteria:** Abort a running read, a job queued behind another device, and a lock wait. An abort without an active RPC returns 0 and does not affect the next RPC. Met; on a real instrument the aborted call returns within 10 ms (idle network). `create_link` with a lock cannot be aborted, the client has no link ID yet.

## 16. Work Package N – SRQ and Interrupt Channel

- [x] `create_intr_chan` (25): connect to the client via TCP with a bounded timeout. Errors: 6 not established, 8 unsupported protocol, program or version, 29 already established.
- [x] `destroy_intr_chan` (26), `device_enable_srq` (20). One interrupt channel per core connection.
- [x] Link: add SRQ enable flag and handle (max. 40 bytes); `destroy_link` and connection loss clear them.
- [x] Send `device_intr_srq` (program 395185, procedure 30) to every enabled link when SRQ becomes true, and when a link is newly enabled while SRQ is already true. Never otherwise.
- [x] The message is one-way: do not wait for a reply. A slow client must not block `srq_task`.
- [x] No automatic serial poll; that is up to the client.

**Acceptance criteria:** Two clients both receive an SRQ and find the requesting device with `device_readstb`. SRQ is delivered during a running read. Met in simulation with several devices, and on a Keithley 617 with two clients.

- The SRQ interrupt disables itself for about 1 ms, because the line floats without a powered instrument.
- A client that does not read its messages, or closes the connection, loses its channel.
- pyvisa-py 0.8.1 cannot receive service requests: it only has the bare calls. `Interrupts` in `tools/bench/vxi11_check.py` shows how a client does it.
- The 617 stays silent if it was addressed to talk without having a reading (e.g. a read that timed out) and its next reading is complete before it is requested. This happens with every way of ending the read (ATN only, UNT, IFC, device clear), so it is a property of the instrument. Reading right after the trigger avoids it.

## 17. Work Package O – device_docmd

Procedure 22, only on interface links; a device link returns error 8.

| Command | cmd | data_in length | datasize |
|---|---|---:|---:|
| Send Command | 0x020000 | 0–128 | 1 |
| Bus Status | 0x020001 | 2 | 2 |
| ATN Control | 0x020002 | 2 | 2 |
| REN Control | 0x020003 | 2 | 2 |
| Pass Control | 0x020004 | 4 | 4 |
| Bus Address | 0x02000A | 4 | 4 |
| IFC Control | 0x020010 | 0 | any |

- [x] Unknown commands return error 8; wrong length or datasize returns error 5.
- [x] Swap bytes in `data_in` and `data_out` according to `network_order` and `datasize`.

**Acceptance criteria:** A client addresses a device manually via `gpib0` under an interface lock and exchanges data without interference from other links. Met, also on a Keithley 617.

The lock on `gpib0` also blocks the client's own device links. REN and the bus address keep their new value for all clients until reset.

**Milestone M4 / Version 0.3:** All VXI-11.2 RPCs are implemented except for the deviations listed in section 1. Reached.

## 18. Work Package P – USB Terminal

Component `terminal`: a client of the GPIB component like the VXI-11 workers, without a bus driver of its own. It starts after booting, also without network, and makes the bridge a USB-GPIB adapter.

- [x] Commands of the Prologix GPIB-USB controllers, which pyvisa-py supports on serial ports. USBTMC was not chosen: it would take the USB port away from flashing and debugging.
- [x] Locks moved from `vxi11_link.c` to `gpib/gpib_lock.c`. The terminal waits up to 3 s for a foreign lock or for the bus. It holds the lock during a read, and with `++auto 1` from writing to the end of the answer.
- [x] Timeout per byte (`byte_timeout_ms`) as an alternative to the deadline for the whole job. It does not include waiting for the bus.
- [x] Flow control: the USB driver discards data when its buffer is full. The receive interrupt is switched off before that, so that the host has to wait.
- [x] Log output only on the UART, with `++log 1` also on USB. What is printed before the terminal starts still appears on USB.
- [x] Errors are only reported with `++verbose 1`, because a program would take them for data.
- [x] `CONFIG_GPIB_LINE_TEST` adds `++lines`, which drives single lines in the GPIB task. `tools/bench/bench.py` uses it.
- [ ] Run `bench.py` with the logic analyzer. Only `readback` has been run since it was moved to the terminal.

**Acceptance criteria:** An instrument answers in the terminal and with PyVISA over USB, also while a network client uses it.

Status: tested in QEMU against the simulated bus, there over the UART: all commands, escaping, messages longer than the buffers, timeouts, locks, one USB and three network clients at the same time. On the board with a Keithley 617: by hand, with PyVISA, together with a network client (137 queries without error), 6000 commands sent ahead while the bus was blocked. At least 2.8 KB of the 4 KB stack stay free.

Opening the port with pyserial does not restart the board. Programs that clear DTR and RTS one after the other do.

## 19. Work Package Q – Wi-Fi Setup

Files: `main/wifi.c`, `main/wifi_command.c`. The command `++wifi` replaces SSID and password in menuconfig, so that one firmware fits every network.

- [x] `terminal_add_command()`: the terminal knows nothing about Wi-Fi, `main` adds the command.
- [x] Scan, select, store, delete, state with the reason of a failure. Changes apply without a restart.
- [x] The network is stored by the Wi-Fi driver in NVS, unencrypted. The password is never printed, and masked while it is typed.
- [x] Names of foreign networks are printed without control characters.
- [x] Connect with real credentials, also after a restart.
- [ ] Change from one working network to another.

Status: command tested in QEMU with a simulated driver. On the board: scan with Wi-Fi off and during attempts to connect, unknown network, wrong password, storage and deletion over a restart, connection about 2 s after a restart. A scan during LAN queries only delays them (0.4 s at most).

## 20. Proposed Project Structure

```text
components/
  onc_rpc/      include/, private_include/, rpc_xdr, rpc_message, rpc_dispatch, rpc_record, rpc_server
  portmapper/   portmapper
  vxi11/        include/, vxi11_core, vxi11_xdr, vxi11_link, vxi11_intr
  gpib/         include/, private_include/, gpib, gpib_lock, gpib_uart, gpib_hal, gpib_handshake, gpib_protocol
  terminal/     include/, private_include/, terminal, port_usb, port_uart
main/           Wi-Fi with its command, service startup
```

Service modules depend on `onc_rpc`, not vice versa. Only `vxi11` and `terminal` depend on `gpib`. A component is created with its work package; there are no empty placeholders.

## 21. Backlog

- [ ] Pass Control and operation as a non-active controller.
- [ ] Portmapper DUMP and discovery, if a client needs it.
- [ ] Larger buffers in PSRAM.
- [ ] Transceiver hardware for more devices or longer cables.

## 22. Development Rules and Current Task

1. Work on only one work package at a time. Proceed only after passing its acceptance criteria.
2. Verify on the target with real clients, Wireshark and `tools/bench`, including error cases.
3. Do not introduce hardware or service dependencies into the generic RPC stack.
4. No architectural changes without a concrete blocker; collect ideas in the backlog.
5. Protocol specifications take precedence over examples and client implementations.
6. Function names, ports, buffer sizes, and module boundaries are working decisions, not standard requirements.

**All work packages up to Q are done on branch `srv/onc_rpc`.** They are implemented and tested on the board, except for the open items listed there.
