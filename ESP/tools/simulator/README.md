# Simulator

An external client that plays a Raven Node against an MC over real TCP and
the real ICD. It is a separate process on purpose: the message must travel
the same path a device message travels. It reuses `raven_icd` and
`length_framing` from the components, so the wire format cannot drift from
the implementation under test; everything else (socket, scenario logic) is
its own.

The MC initiates its own Hello; the simulator answers it and also initiates
one Hello of its own, so Hello/Receipt and KeepAlive are exercised in both
directions.

## Build

```sh
cmake -S ESP/tools/simulator -B build/simulator
cmake --build build/simulator
```

No ESP-IDF is required; a host C++17 compiler and CMake are enough.

## Run

Start an MC first (host process from `ESP/examples/host_mc`, or firmware),
then:

```sh
build/simulator/raven_simulator --host 127.0.0.1 --port 8080 --scenario happy
```

Options: `--device-id ID --boot-id ID --name NAME --timeout-ms N`.
Exit code is 0 only when the scenario's checks pass.

## Scenarios

- `happy` — Hello + Receipt and KeepAlive complete in both directions.
- `repeat-hello` — a second Hello on an established session is answered and
  the session stays usable.
- `second-client` — two sessions are served concurrently; the first survives
  the second disconnecting.
- `bad-framing` — garbage length prefix; the MC must close the session.
- `unknown-type` — well-framed packet with an unknown ICD type; the MC must
  close the session.
- `mid-packet-drop` — half a frame, then the connection drops; the MC must
  stay alive for the next client (the script proves this with a final
  `happy` run).

## All scenarios against a fresh host MC

```sh
ESP/tools/simulator/run_scenarios.sh build/host_mc build/simulator [port]
```

The script starts the host MC, runs every scenario in order, stops the MC
with SIGINT, and fails if any scenario or the clean stop fails.
