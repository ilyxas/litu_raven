# Host MC

The Raven mission-computer composition running as a process on a regular OS.
It reuses the portable components (`raven_core`, `raven_icd`, `raven_comms`,
`raven_services`, `raven_diagnostics`) exactly as the firmware MC does; only
the platform seam differs:

- POSIX TCP listener and per-session endpoints instead of Wi-Fi + `TcpManager`;
- `HostOwner` (`std::thread` + condition variable) instead of the FreeRTOS
  `OwnerTask`, with the same contract: Inbox wake hook, periodic tick, finite
  batches, serialized handlers — plus a clean stop, which a host process needs;
- identity from the command line instead of factory MAC, `steady_clock`
  instead of `esp_timer`, journal to stdout instead of UART/BLE.

This is a reference composition for development without hardware, not the
product `chick_mc` (that stays an ESP-IDF project). Nothing here is added to
`raven_platform`; the host seam lives in this directory until a second
consumer proves it should move.

## Build

```sh
cmake -S ESP/examples/host_mc -B build/host_mc
cmake --build build/host_mc
```

No ESP-IDF is required; a host C++17 compiler and CMake are enough.

## Run

```sh
build/host_mc/raven_host_mc --port 8080
# options: --device-id ID --boot-id ID --name NAME
```

The MC listens as a TCP server, initiates Hello to each connecting peer, and
prints journal events to stdout. Ctrl-C (SIGINT/SIGTERM) stops it cleanly:
listener closes, sessions are closed and retired, owners join.

Pair it with the external simulator in `ESP/tools/simulator`; its
`run_scenarios.sh` starts this MC, runs every scenario, and stops it.

## What this slice proves, and what it does not

Proves: the MC composition, PeerService handshake/heartbeat, Receipt
admission, session generations and the message flow run unchanged on a host
OS, driven by an external process over real TCP and the real ICD.

Does not prove: Wi-Fi/BLE behavior, FreeRTOS timing, or anything on physical
hardware. There are no ICD commands, Activities, or drivers (mock or real) in
this slice; those are the next steps on top of this path.
