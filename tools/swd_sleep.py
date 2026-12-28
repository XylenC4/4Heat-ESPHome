# Deep sleep for the ESP32 between SWD windows (used by main.py and swd_wifi.py).
#
# nRESET is not used to wake up: deep sleep's pin wake-up drives pulls/holds on
# the pin and can keep the module in reset. Instead a timer wakes the ESP32
# every CHECK_S seconds and it reads two words over SWD: the firmware's loop
# counter and the module's reset cause. A counter that went back plus a reset
# by the button or power means: open a window. Reboots by the firmware itself
# (update, link check, watchdog) don't count.
import machine, struct
from machine import Pin
import dumplib as d
import samd_flash as sf
import connlog

CHECK_S = 10
MAGIC, TICK = 0x20007C00, 0x20007C08     # debug mailbox, see app/dbg.h
RCAUSE = 0x40000438                      # PM->RCAUSE
RESET_PIN_OR_POWER = 0x17                # POR, BOD12, BOD33, EXT


def read():
    """(tick, reset cause), or (None, 0) if our firmware can't be read.
    Never touches nRESET."""
    try:
        s = d.SWD(d.CLK, d.DIO)
        d.init(s)
        sf.apw(s, sf.CSW, 0x23000012)
        if sf.mem_rd(s, MAGIC) != 0x53414D57:
            return None, 0
        return sf.mem_rd(s, TICK), (sf.mem_rd(s, RCAUSE) or 0) & 0xFF
    except Exception:
        return None, 0
    finally:
        for p in (d.CLK, d.DIO):
            Pin(p, Pin.IN, None)


def was_reset(prev, tick, cause):
    # prev near 2^32: the counter just wrapped around
    return tick is not None and tick < prev < 0xFF000000 and bool(cause & RESET_PIN_OR_POWER)


def sleep(tick=None):
    """Deep sleep; the ESP32 restarts in CHECK_S seconds. Does not return."""
    if tick is None:
        tick = read()[0] or 0
    machine.RTC().memory(b'SLP' + struct.pack('<I', tick) + connlog.blob())
    machine.deepsleep(CHECK_S * 1000)


def check():
    """Call first thing at boot. Goes back to sleep unless a window is due;
    returns True if that is because the module was reset."""
    mem = machine.RTC().memory()
    if machine.reset_cause() != machine.DEEPSLEEP_RESET or mem[:3] != b'SLP':
        return False                     # power-up or reset of the ESP32
    prev = struct.unpack('<I', mem[3:7])[0]
    connlog.restore(mem[7:])
    if connlog.enabled():
        connlog.tick()
    tick, cause = read()
    if was_reset(prev, tick, cause):
        return True
    sleep(prev if tick is None else tick)
