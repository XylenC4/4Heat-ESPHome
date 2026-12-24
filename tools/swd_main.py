# Copy to the ESP32 as main.py: starts SWD over Wi-Fi on every boot.
# For USB maintenance, press Ctrl-C in the REPL while the window is open.
import swd_wifi
swd_wifi.main()
