"""Exercise the shipping binary, from reset through the real USART3 IRQ.

Unicorn provides Thumb/M4 execution. This fixture supplies MMIO values, basic
exception stacking and explicit ticks at idle boundaries. It is intentionally
not a cycle-accurate NVIC, FPU stacking, oscillator, DMA or electrical model.
"""

import binascii
import struct
import sys
from pathlib import Path

import unicorn as uc
from unicorn import arm_const as arm

FLASH, RAM = 0x08000000, 0x20000000
RCC, GPIOD, UART, RNG = 0x40023800, 0x40020C00, 0x40004800, 0x50060800
ICSR, PRIORITY, USART_IRQ = 0xE000ED04, 0xE000E400, 39
FRAME = [arm.UC_ARM_REG_R0, arm.UC_ARM_REG_R1, arm.UC_ARM_REG_R2, arm.UC_ARM_REG_R3,
         arm.UC_ARM_REG_R12, arm.UC_ARM_REG_LR, arm.UC_ARM_REG_PC, arm.UC_ARM_REG_XPSR]


class Board:
    def __init__(self, image):
        cpu = self.cpu = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_THUMB | uc.UC_MODE_MCLASS)
        cpu.ctl_set_cpu_model(arm.UC_CPU_ARM_CORTEX_M4)
        self.reg, self.setreg = cpu.reg_read, cpu.reg_write
        for base, size in [(FLASH, 0x80000), (RAM, 0x20000), (0x40000000, 0x24000),
                           (RNG & ~4095, 4096), (0xE000E000, 8192), (0x1FFF7000, 4096)]:
            cpu.mem_map(base, size)
        cpu.mem_write(FLASH, image)
        cpu.mem_protect(FLASH, 0x80000, uc.UC_PROT_READ | uc.UC_PROT_EXEC)
        self.put(0x1FFF7A10, 0x12345678)
        self.rng = iter([1, 0xAA7D0001, 0x7E000002])
        self.pending = False
        self.output = bytearray()
        self.feeds = 0
        cpu.hook_add(uc.UC_HOOK_MEM_READ, self.mmio_read, begin=0x40000000, end=0xE000FFFF)
        cpu.hook_add(uc.UC_HOOK_MEM_WRITE, self.mmio_write, begin=0x40000000, end=0xE000FFFF)
        cpu.hook_add(uc.UC_HOOK_INTR, self.interrupt)
        cpu.hook_add(uc.UC_HOOK_BLOCK, self.block)
        assert self.vector(0) == RAM + 0x20000
        self.setreg(arm.UC_ARM_REG_MSP, self.vector(0))
        self.setreg(arm.UC_ARM_REG_PC, self.vector(1))
        self.setreg(arm.UC_ARM_REG_XPSR, 1 << 24)
        self.until_idle()

    def get(self, address, n=4):
        return int.from_bytes(self.cpu.mem_read(address, n), "little")

    def put(self, address, value, n=4):
        self.cpu.mem_write(address, value.to_bytes(n, "little"))

    def vector(self, index):
        return self.get(FLASH + 4 * index)

    def mmio_read(self, cpu, kind, addr, size, value, data):
        if addr == RCC:
            control = self.get(addr)
            self.put(addr, control | ((control & 0x01010000) << 1))
        elif addr == RCC + 8:
            self.put(addr, self.get(addr) | ((self.get(addr) & 3) << 2))
        elif addr == PRIORITY:
            self.put(addr, self.get(addr, 1) & 0xF0, 1)
        elif addr == RNG + 4:
            self.put(addr, 1)
        elif addr == RNG + 8:
            self.put(addr, next(self.rng))

    def mmio_write(self, cpu, kind, addr, size, value, data):
        if addr == ICSR and value & (1 << 28):
            self.pending = True
        if addr == UART + 4:
            self.output.append(value & 255)
        if addr == 0x40003000 and value == 0xAAAA:
            self.feeds += 1
        # Fail on any write to other GPIO ports or timer blocks.
        if 0x40000000 <= addr < 0x50000000:
            assert any(base <= addr < base + 0x400 for base in
                       (RCC, GPIOD, UART, 0x40003000, 0x40023C00)), hex(addr)

    def interrupt(self, cpu, number, data):
        self.event = number
        cpu.emu_stop()

    def block(self, cpu, address, size, data):
        if self.pending and not self.reg(arm.UC_ARM_REG_IPSR) and not self.reg(arm.UC_ARM_REG_BASEPRI):
            self.pending = False
            self.event = 14
            cpu.emu_stop()

    def enter(self, number):
        process = self.reg(arm.UC_ARM_REG_CONTROL) & 2
        bank = arm.UC_ARM_REG_PSP if process else arm.UC_ARM_REG_MSP
        raw = self.reg(bank) - 32
        stack = raw & ~7
        values = [self.reg(k) for k in FRAME]
        values[-1] |= (raw - stack) << 7
        self.cpu.mem_write(stack, struct.pack("<8I", *values))
        self.setreg(bank, stack)
        self.setreg(arm.UC_ARM_REG_IPSR, number)
        self.setreg(arm.UC_ARM_REG_LR, 0xFFFFFFFD if process else 0xFFFFFFF9)
        self.setreg(arm.UC_ARM_REG_PC, self.vector(number))

    def exception_return(self):
        assert self.reg(arm.UC_ARM_REG_PC) == 0xFFFFFFFC
        stack = self.reg(arm.UC_ARM_REG_PSP)
        values = struct.unpack("<8I", self.cpu.mem_read(stack, 32))
        self.setreg(arm.UC_ARM_REG_PSP, stack + 32 + ((values[-1] >> 7) & 4))
        self.setreg(arm.UC_ARM_REG_CONTROL, 2)
        self.setreg(arm.UC_ARM_REG_IPSR, 0)
        for register, value in zip(FRAME, values):
            self.setreg(register, value)

    def until_idle(self):
        for _ in range(32):
            self.event = None
            self.cpu.emu_start(self.reg(arm.UC_ARM_REG_PC) | 1, 0, count=500000)
            if self.event == 2:
                self.enter(11)  # SVC
            elif self.event == 8:
                self.exception_return()
            elif self.event == 14:
                self.enter(14)  # PendSV
            else:
                pc = self.reg(arm.UC_ARM_REG_PC)
                assert not self.event and not self.reg(arm.UC_ARM_REG_PRIMASK), hex(pc)
                assert self.get(pc - 2, 2) == 0xBF30, f"expected idle WFI, got PC={pc:#x}"
                return
        raise AssertionError("scheduler did not reach idle")

    def tick(self):
        before = self.feeds
        self.enter(15)
        self.until_idle()
        assert self.feeds == before + 1

    def serial_irq(self, status, byte=0):
        self.put(UART, status)
        self.put(UART + 4, byte)
        self.enter(16 + USART_IRQ)
        self.until_idle()

    def receive(self, data):
        for byte in data:
            self.serial_irq(0x20, byte)
        self.put(UART, 0)
        self.tick()

    def drain(self, limit=None):
        self.output.clear()
        while self.get(UART + 12) & 0x80 and (limit is None or len(self.output) < limit):
            assert len(self.output) < 511
            self.serial_irq(0x80)
        self.put(UART, 0)
        return bytes(self.output)


# Independent MC-side codec. Do not import any product framing or ICD code.
def frame(tag, payload):
    raw = tag + payload
    raw += struct.pack(">H", binascii.crc_hqx(raw, 0xFFFF))
    return b"~" + raw.replace(b"}", b"}]").replace(b"~", b"}^") + b"~"


def unpack(data):
    assert data[:1] == data[-1:] == b"~" and b"~" not in data[1:-1]
    raw = data[1:-1].replace(b"}^", b"~").replace(b"}]", b"}")
    assert len(raw) >= 10 and binascii.crc_hqx(raw, 0xFFFF) == 0
    return raw[:8], raw[8:-2]


def budget(tick):
    """115200 8N1 at 1 kHz, independently in each direction."""
    return (tick + 1) * 288 // 25 - tick * 288 // 25


def pressure(image, count, pause=False):
    """Limit TX interrupts themselves so that queued replies stay in the firmware ring."""
    board = Board(image)
    tick = 0
    stream = bytearray()

    def run(data, ticks):
        nonlocal tick
        result = bytearray()
        stream.extend(data)
        for _ in range(ticks):
            capacity = budget(tick)
            result.extend(board.drain(capacity))
            board.receive(stream[:capacity])
            del stream[:capacity]
            tick += 1
        return bytes(result)

    tag, beacon = unpack(run(b"", 3))
    assert not beacon
    hello = struct.pack(">BBHIQQHBBBBH16sQ", 1, 1, 1, 42, 9, 10, 1, 1, 1, 1, 0, 0, b"mc", 3)
    initial = run(frame(tag, hello), 25)
    packets = [unpack(b"~" + part + b"~")[1] for part in initial[1:-1].split(b"~~")]
    assert [p[3] for p in packets] == [5, 2, 3]
    request, origin = struct.unpack_from(">IQ", packets[-1], 4)
    response = frame(tag, struct.pack(">BBHIQQHBB", 1, 0, 4, request, origin, 100, 0, 1, 0))
    # Incoming KeepAlive requests can ask for both a Receipt and a Response.
    for i in range(count):
        payload = struct.pack(">BBHIQQHBB", 1, 1, 3, 1000 + i, 50 + i, 50 + i, 0, 1, 0)
        stream.extend(frame(tag, payload))
    result = bytearray()
    if pause:
        while stream:
            result.extend(run(b"", 1))
        result.extend(run(b"", 1))
    result.extend(run(response, 130))
    assert not stream
    if count == 19:
        # A mandatory reply no longer fits. The tail can be truncated on close.
        new_tag, beacon = unpack(bytes(result[result.rfind(b"~", 0, -1):]))
        assert not beacon and any(new_tag) and new_tag != tag
        return
    # A full ring may drop the report alone. Check every mandatory reply on the wire.
    assert result[:1] == result[-1:] == b"~"
    replies = [unpack(b"~" + part + b"~") for part in result[1:-1].split(b"~~")]
    expect_report = count == 17 or pause
    assert len(replies) == 2 * count + int(expect_report)
    assert all(key == tag for key, _ in replies)
    for i in range(count):
        receipt, reply = replies[2 * i][1], replies[2 * i + 1][1]
        assert receipt == struct.pack(">BBHIHBB", 1, 0, 5, 1000 + i, 3, 0, 0)
        assert len(reply) == 28 and struct.unpack_from(">BBHIQ", reply) == (1, 0, 4, 1000 + i, 50 + i)
    if expect_report:
        assert replies[-1][1][3] == 6
    # Prove that the original generation still handles a fresh request.
    probe = frame(tag, struct.pack(">BBHIQQHBB", 1, 0, 3, 2000, 200, 200, 0, 1, 0))
    key, reply = unpack(run(probe, 12))
    assert key == tag and struct.unpack_from(">BBHIQ", reply) == (1, 0, 4, 2000, 200)


def check(image):
    b = Board(image)
    assert b.get(0xE000ED08) == FLASH and b.get(0xE000E014) == 83999
    assert b.get(GPIOD) == 0x000A0000 and b.get(GPIOD + 36) == 0x77
    assert b.get(RCC + 0x30) == 8 and b.get(RCC + 0x40) == 1 << 18
    assert b.get(UART + 8) == 365 and b.get(UART + 12) == 0x20AC
    assert b.get(PRIORITY + USART_IRQ, 1) == 0x60 and b.get(0xE000E104) & (1 << 7)
    tag, beacon = unpack(b.drain())
    assert any(tag) and not beacon
    hello = struct.pack(">BBHIQQHBBBBH16sQ", 1, 1, 1, 42, 9, 10, 0, 1, 1, 1, 0, 0, b"mc", 3)
    b.receive(frame(tag, hello))
    assert not b.drain()  # one 64-byte slice per turn
    b.tick()
    assert unpack(b.drain()) == (tag, struct.pack(">BBHIHBB", 1, 0, 5, 42, 1, 0, 0))
    b.tick()
    reply_tag, reply = unpack(b.drain())
    assert reply_tag == tag and len(reply) == 56
    assert struct.unpack_from(">BBHI", reply) == (1, 0, 2, 42)
    assert int.from_bytes(reply[24:26], "big") & 1
    assert reply[27:29] == b"\x02\x01" and reply[32:48].rstrip(b"\0") == b"Pulsar F405"
    b.tick()
    probe_tag, probe = unpack(b.drain())
    assert probe_tag == tag and len(probe) == 28
    version, flags, kind, request, origin = struct.unpack_from(">BBHIQ", probe)
    assert (version, flags, kind) == (1, 0, 3) and request
    b.receive(frame(tag, struct.pack(">BBHIQQHBB", 1, 0, 4, request, origin, 20, 0, 1, 0)))
    b.tick()
    log_tag, log = unpack(b.drain())
    assert log_tag == tag and struct.unpack_from(">BBHI", log) == (1, 0, 6, 0)
    assert log[24:] == b"Pulsar F405: link verified"
    b.serial_irq(8)  # USART overrun
    b.tick()
    b.tick()
    new_tag, beacon = unpack(b.drain())
    assert new_tag != tag and not beacon
    b.receive(frame(tag, hello))
    b.tick()
    assert not b.drain()
    print("ARM binary passed reset, RTOS, USART3, peer probe, overrun and stale-frame checks")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O so fixture assertions stay enabled")
    image = Path(sys.argv[1]).read_bytes()
    check(image)
    for n, pause in ((17, False), (18, False), (18, True), (19, False)):
        pressure(image, n, pause)
    print("ARM paced TX passed optional report loss, mandatory overflow and continued exchange")
