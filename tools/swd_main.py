# Copy to the ESP32 as main.py: starts SWD over Wi-Fi on every boot.
# For USB maintenance, press Ctrl-C in the REPL while the window is open.
# If a file uploaded with POST /put breaks the import, the previous versions
# (*.bak) are put back and the ESP32 restarts, so Wi-Fi access survives.
import os, machine
woke = False
try:
    import swd_sleep
    woke = swd_sleep.check()     # timer wake-up: usually sleeps again right here
except Exception as e:
    print('[swd] sleep check failed:', e)
try:
    import swd_wifi
except Exception as e:
    print('[swd] import failed:', e)
    restored = False
    for f in os.listdir():
        if f.endswith('.py.bak'):
            try:
                os.remove(f[:-4])
            except OSError:
                pass
            os.rename(f, f[:-4])
            restored = True
    if restored:
        print('[swd] restored .bak files, restarting')
        machine.reset()
    raise
swd_wifi.main(woke)
