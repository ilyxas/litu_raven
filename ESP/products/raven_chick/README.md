# RavenChick

[Pulsar F405](pulsar_f405/README.md) is an independent CMake target for the
SpeedyBee F405 AIO and an offline two-peer model. It has no physical actuator bindings.

`chick_mc` and `chick_body` are reserved for independent ESP-IDF device projects.
Each device owns its own:

- `Bootstrap` — composition, wiring, and resource lifetimes.
- `Activities` — product scenarios and orchestration.
- `Services` — product-specific subsystem behavior.
- `Configuration` — device build and resource configuration.

The two ESP-IDF directories remain placeholders. Reusable components are in
[ESP/components](../../components); the reference bootstrap under
`ESP/examples/device_communication` is not a product dependency.
