# Example: Home Assistant dashboard

A dashboard for a **Clima600, system 6** (buffer tank, mixer, heating pump,
radiators), in the dot-matrix style of the controller's display. It only shows
values; nothing on it writes to the controller.

![Preview](preview.png)

*The chart in the preview shows simulated values.*

- **Diagram** with the temperatures at their sensors. The pump, pipes, mixer and
  burner symbol change color with the outputs. It exists for three window widths,
  the wider ones with more empty dots at the sides.
- **Tiles** with the state of the outputs.
- **Chart** (`heating-chart.js`, a small custom card without dependencies):
  temperatures with a scale; on/off outputs in the same plot without one (off = 10 %
  of the height, on = 90 %). Click a name to hide its line.
- **Languages:** names and titles in English, German, French and Italian, in the
  language of each user's Home Assistant profile (see below).

## Install

1. On the module's `/datapoints` page select `J30069`–`J30073` and the bits
   `J30016.2`–`J30016.5` for ESPHome, then add the module to Home Assistant.
2. Copy `www/4heat/` to `/config/www/4heat/` and `dashboards/heating.yaml` to
   `/config/dashboards/heating.yaml`.
3. Add this to `configuration.yaml`. If `frontend:` or `lovelace:` exist already,
   add only the lines below them:

   ```yaml
   frontend:
     extra_module_url:
       - /local/4heat/heating-chart.js?v=1

   lovelace:
     dashboards:
       heating-4heat:
         mode: yaml
         title: Heating
         icon: mdi:radiator
         show_in_sidebar: true
         filename: dashboards/heating.yaml
   ```
4. Check the configuration and restart Home Assistant.

If entities are missing, compare their IDs with those in `heating.yaml`: they
depend on the names of the module and of the datapoints. After changing
`heating-chart.js`, raise the number after `?v=`, or browsers keep the old file.
Files in `/config/www` can be opened without logging in.

## Languages

States (on, off, unavailable) and number formats come from Home Assistant, in any
of its languages. Names and titles come from the table `TEXT` at the top of
`heating-chart.js`; in `heating.yaml`, `t:pump` stands for its entry `pump`. The
card `custom:heating-translate-card` around the dashboard replaces them. Missing
languages fall back to English. To add one, copy a block of the table and
translate it. The French and Italian texts have not been checked by native
speakers. The dashboard's own title ("Heating") is not translated.

## Estimated mixer position

The Clima600 has no value for the mixer position. The chart adds up the opening
and closing pulses instead:

```yaml
- name: t:mixer
  open: binary_sensor.4heat_esphome_p3_mixer_opens
  close: binary_sensor.4heat_esphome_p4_mixer_closes
  pulse_seconds: 4      # TIM008 / TIM009
  travel_seconds: 120   # running time on the motor's nameplate
```

The starting point is unknown, so it calculates from fully closed and from fully
open at the same time. Both stop at the ends and so come together; until then a
pale band shows what is not known. This needs a motor with end stops. It is an
estimate: small errors add up until the mixer reaches an end again.

## Other systems

The diagram and the output names only fit system 6. For another system, change the
SVG files and the entities in `heating.yaml`.
