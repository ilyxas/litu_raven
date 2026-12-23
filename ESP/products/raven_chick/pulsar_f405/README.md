# Pulsar on SpeedyBee F405 AIO

This bench target runs Raven on the STM32F405. The host model and the ARM image
use the same [composition](Bootstrap/node.cpp), Activity, Services, State,
executors, ICD and UART framing. The model also runs a second Raven peer in the
mission computer (MC) role. See the [design decision](../../../docs/adr/0005-pulsar-f405.md).

**Scope.** The board can discover an MC, respond to Hello, check the return path,
monitor heartbeats and report a verified link. Only the host fixture provides
local touch samples. No BLE, watch, IMU, flight control, ESC protocol or motor
commands are implemented. This image leaves the motor pins at reset defaults.
The MCU watchdog monitors software progress. It does not supervise external power.

## Run the model

From the repository root, with CMake 3.22+ and a C++17 compiler, run

```sh
P=ESP/products/raven_chick/pulsar_f405
cmake -S "$P" -B build/model -DCMAKE_BUILD_TYPE=Debug
cmake --build build/model --parallel
ctest --test-dir build/model --output-on-failure
./build/model/pulsar_model
```

The two peers exchange actual ICD packets over fragmented in-memory UART frames.
After the F405 proves the link, the fixture traces a clockwise circle in local
coordinates. Positive X points right and positive Y points up. The columns are
**virtual lights** ordered NW, NE, SE, SW. A diagonal lights one corner and an
axis lights two neighbors. Center, release, loss of verification and expiry
clear the lights. Values have no pin, duty, speed or thrust interpretation.

A single local producer numbers gestures from 1 within each verification and
samples from 1 within a gesture. `PreviewInput` admits points and releases only
while their verification is current and Verified. A pending probe ID grants no
authority, even during the tick that completes its proof. Points use local,
nondecreasing capture time from the destination clock, have coordinates in
[-1000, 1000] and expire 200 ms after capture. An expired first point also
requires a new gesture, even if it was never displayed.

Validation and ordering checks precede replacement in Latest. Releases use a
cumulative Critical slot and close all gestures up to their ID. The owner
checks verification and expiry again when servicing the Inbox. An accepted
post only means Inbox admission. No Diagnostic packet can become a point or
release.

## Build and exercise the Cortex-M4 image

Use a separate build directory with Arm GNU C++ and Newlib Nano on PATH. CI uses
xPack 15.2.1-1.1, Python 3.12 and Unicorn 2.1.4. The first CMake configure
fetches hash-pinned CMSIS-Core, STM32F4 device support and FreeRTOS sources.
No ESP-IDF installation is required.

```sh
P=ESP/products/raven_chick/pulsar_f405
cmake -S "$P" -B build/arm -DCMAKE_BUILD_TYPE=MinSizeRel \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/$P/Configuration/arm-none-eabi.cmake"
cmake --build build/arm --parallel
python3 -m venv build/pulsar-venv
build/pulsar-venv/bin/python -m pip install unicorn==2.1.4
build/pulsar-venv/bin/python "$P/Tests/arm_bench.py" build/arm/pulsar_f405.bin
```

For offline configuration, pass absolute paths to extracted revisions in
[dependencies.cmake](Configuration/dependencies.cmake) via
`FETCHCONTENT_SOURCE_DIR_CMSIS`, `FETCHCONTENT_SOURCE_DIR_F4` and
`FETCHCONTENT_SOURCE_DIR_KERNEL`. Each is a CMake `-D` cache argument.

The build produces `pulsar_f405.{elf,bin,hex,map}`. The linker reserves 512 KiB
from `0x08000000` for a direct-boot application, 124 KiB for ordinary data and
4 KiB for the main/exception stack. The 64 KiB CCM region is unused. The
8 KiB Raven task stack and static kernel objects are included in ordinary data.
There is no reserved application bootloader offset. No command above connects
to a board, flashes it or changes the four ESCs.

The [ARM fixture](Tests/arm_bench.py) runs the binary starting at its vector
table. It supplies simulated clock readiness, a die ID, RNG values, interrupts
and basic exception frames. It exercises the real scheduler, UART ISR, Raven
code and a separately written MC codec. It checks for unexpected peripheral
writes and stale data following an overrun. It cannot validate actual baud,
electrical levels, interrupt timing, FPU context stacking or board revision.

After both builds, run the [link fixture](Tests/link_bench.py) to pair the
native MC with the emulated ARM image. Only the MC process is restarted.

```sh
build/pulsar-venv/bin/python -B "$P/Tests/link_bench.py" build/arm/pulsar_f405.bin build/model/pulsar_mc_fixture
```

The fixture limits USART3 TX interrupts as well as delivery to the board,
observes real Raven responses, disconnects the MC, waits for a fresh beacon and
replays the previous Hello. It then requires verification with the same MC
device ID, a new boot ID and only two or three bytes per tick. It reads the
peer-exchange capability from both Hello packets. No USB port or radio is opened.
Discovery can take several seconds after silence. This session timeout is
independent of the 200 ms local preview lifetime. Neither defines a motor
safety policy.

## Bench wiring

Board reference [SPEEDYBEEF405AIO](https://github.com/betaflight/config/blob/master/configs/SPBE/SPEEDYBEEF405AIO/config.h).
Confirm this exact target and the connector orientation before using the pin map.
GPIO17 and GPIO18 are proposed ESP32-S3 assignments for a future MC build.

| ESP32-S3 | Direction | SpeedyBee pad | STM32 pin |
| --- | :---: | --- | --- |
| GPIO17 TX | → | R3 | PD9, USART3 RX, AF7 |
| GPIO18 RX | ← | T3 | PD8, USART3 TX, AF7 |
| GND | ↔ | G | common reference |

Use 3.3 V UART at 115200, 8N1 without flow control. Check the pad markings and
continuity through any DJI adapter. Keep BAT, 9 V, 5 V and SBUS off the data
harness. The separate LiPo power input is independent of these three wires.

```mermaid
flowchart LR
    PC["USB host"] -->|USB power| ESP["ESP32-S3 · future MC"]
    PC -->|USB power or ROM DFU| FC["SpeedyBee · F405"]
    ESP -->|"TX17 → R3"| FC
    FC -->|"T3 → RX18"| ESP
    ESP ---|GND| FC
    Battery["LiPo · disconnected for this bench"] -. separate power input .-> Power["ESC power stage"]
```

For initial bring-up keep props removed and the separate LiPo disconnected.
Verify the actual USB-powered logic rails and pinout before attaching UART.
Keep a backup of the current FC firmware and settings and verify ROM DFU
recovery before a future flash. Running firmware uses USART3 only. The USB
connector on the FC does not become a Raven serial console. An actual bench
exchange needs a compatible MC or a 3.3 V USB-to-UART peer on that line.
The existing Wi-Fi example is not a UART peer.

## UART interoperability

Each frame is `7E | escaped(tag[8] + payload + crc[2]) | 7E`. Integers are big
endian. Escape each 7E or 7D inside the delimiters as 7D followed by the byte
XOR 20 hex. CRC-16/CCITT-FALSE covers the unescaped tag and payload, polynomial
0x1021, initial 0xFFFF, no reflection or final XOR. With an empty payload and
tag 0x0102030405060708 a complete beacon is `7E 01 02 03 04 05 06 07 08 47 92 7E`.

1. F405 emits a zero-payload beacon every 500 ms while awaiting Hello. The MC
   echoes this nonzero tag on every frame. Use a new MC session for a new tag.
   The tag rejects previous sessions. It does not authenticate the sender.
2. Send one [ICD v1](../../../components/raven_icd/include/raven_icd/device_protocol.hpp)
   HelloRequest as a payload, with an MC identity, boot ID, capability bit 0, Ready status,
   nonzero exchange and ACK requested. Check the Receipt **and** HelloResponse.
3. Respond to the F405 KeepAliveRequest with a Ready KeepAliveResponse echoing
   its exchange and origin. A successful probe produces a best-effort Diagnostic,
   code `0x0405`, with text `Pulsar F405: link verified`. Continue answering
   heartbeats. A missing report alone does not establish link failure.
   A bound peer's NotReady status revokes verification and clears the lights.
   After a correlated Ready heartbeat the node requires a new probe and gesture.
4. Check recovery by breaking the UART data path. The normal peer timeout or a
   UART fault retires the old generation. Wait for the next beacon before
   reconnecting. Verify that frames with the old tag have no effect.

Payloads are at most 64 bytes, one ICD packet per frame. A worst-case escaped
frame is 150 bytes. Invalid CRC, stuffing, oversize or a partial frame still open
50 ms after its first body byte are discarded. A matching tag with malformed
ICD closes the session. UART errors and refused mandatory writes also close
it. A tag is generated from the boot nonce and local session generation.

The link attempts one optional verification report per successful probe. If
the TX inbox or UART ring cannot admit the entire report, the node skips it,
increments `LinkStats::diagnostic_drops` and preserves the pending replies.
This exception requires zero bytes accepted and a healthy transport. It never
applies to a partial write, a line fault or a mandatory response.
