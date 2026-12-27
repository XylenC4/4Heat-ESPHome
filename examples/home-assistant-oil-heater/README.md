# Example: dashboard with wood stove, heating tank and oil heater

A variant of the [dashboard for system 6](../home-assistant/) with a different
diagram. The tiles and the chart are the same. It only shows values; nothing on
it writes to the controller.

![Preview](preview.png)

*The preview shows simulated values.*

From left to right:

- **Wood stove** with its own pump. It only heats the tank. The controller has no
  sensor there and does not switch this pump, so both never change color.
- **Heating tank**, without a sensor.
- **Oil heater** with a small boiler inside. `T2`, `T3` and `T5` are all in this boiler
  and nearly equal, so the diagram only shows `T3`. In the chart `T2` and `T5` start
  hidden; click their names to show them (`hidden: true` in the YAML file).
  The flame changes color with output `P5`, the controller's burner request. If `P5`
  is not connected, it does not show whether the oil heater is running.
- **Mixer** (`P3`, `P4`), **heating pump** (`P6`), flow temperature `T4` and
  **radiators**. The return goes directly to the heating tank and to the mixer.

## Install

As in the [first example](../home-assistant/README.md#install), with these files:

1. Copy `www/4heat-oil-heater/` to `/config/www/4heat-oil-heater/` and
   `dashboards/heating-oil-heater.yaml` to `/config/dashboards/`.
2. Add this to `configuration.yaml`:

   ```yaml
   frontend:
     extra_module_url:
       - /local/4heat-oil-heater/heating-chart.js?v=1

   lovelace:
     dashboards:
       heating-oil-heater:
         mode: yaml
         title: Heating
         icon: mdi:radiator
         show_in_sidebar: true
         filename: dashboards/heating-oil-heater.yaml
   ```
3. Check the configuration and restart Home Assistant.

To use both examples at once, load only this `heating-chart.js`: it is the same card
with the additional names "boiler bottom/middle/top".
