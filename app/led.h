/* The board's three status LEDs (pins identified and confirmed on the module).
   All active-low. Driven by hardware PWM (TCC0/TCC1) for brightness.
     PA07 blue  Wi-Fi:  on = connected, fast blink = connecting, slow blink = setup hotspot
     PA06 green link:   on = Home Assistant connected
     PA05 red   error:  on = stove not answering, blink = stove reports an error
                        (error code, safety stop or blocked)
   Brightness 0..100 % (0 = all dark), set from Home Assistant, kept in flash.
   While the Wi-Fi finder runs, they show the signal instead (wififind.h). */
#ifndef LED_H
#define LED_H
#include <stdint.h>
void    led_init(void);
void    led_tick(uint32_t ms);
uint8_t led_brightness(void);
void    led_set_brightness(uint8_t pct);   /* saved to flash 10 s after the last change */
#endif
