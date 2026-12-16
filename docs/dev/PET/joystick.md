# Joystick

Known standards:

* SNES Adapter
* Coyote Electronics ("Best of the PET Gazette", pg. 44)
  * Consistent with pet_joystick.txt
  * Consistent with Tynemouth adapter
* Chuck Johnson ("Best of the PET Gazette", pg. 43)
* Space Invaders+

## SNES Pins

SNES  | PET | Function  
------|-----|----------
1     | -   | +5V
2     | PA3 | Clock
3     | PA5 | Latch
4     | PA6 | Data  
7     | -   | GND

PA3, PA5, and PA6 each have 4.7k pull up and 330pF decoupling capacitor.

## Joystick Pins

Controller Port | Co Port 1  | Co Port2   | CJ Port1 | CJ Port2 | Space Invaders+
----------------|------------|------------|----------|----------|----------------
1: Up           | PA0        | PA4        |  PA3     | PA7      | PA2
2: Down         | PA1        | PA5        |  PA2     | PA6      | PA3
3: Left         | PA2        | PA6        |  PA1     | PA5      | PA0
4: Right        | PA3        | PA7        |  PA0     | PA4      | PA1
6: Fire         | PA0 & 1    | PA4 & 5    |  PA2 & 3 | PA6 & 7  | PA5
7: +5V          | -          | -          | -        | -        | -
8: GND          | -          | -          | -        | -        | -

In the Co and CJ standards, pressing Fire pulls both Up/Down inputs low.
Diodes isolate the inputs from one another so that pressing Up or Down does not
pull the opposite direction low through the fire-button junction.

```text
        330R
PA0 ----^v^v----+-------------- Up
                |
                '---|>|---.
                          +---- Fire
                .---|>|---'
        330R    |
PA1 ----^v^v----+-------------- Down
```

With the Co and CJ standards, it is not possible to detect Up or Down presses
and releases while Fire is held.

## Reference

* [snes_adapter.zip](https://www.zimmers.net/anonftp/pub/cbm/documents/projects/interfaces/snes_adapter.zip)
* [Tynemouth Dual 9 way D Joystick for PET Userport V2.0](https://www.sellmyretro.com/uploaded/img/Tynemouth%20Dual%209%20way%20D%20Joystick%20for%20PET%20Userport%20V2.0.pdf?fbclid=IwY2xjawHrbJBleHRuA2FlbQIxMAABHTAS1PNCZxwoIhXek0XZTjusg_Zj7X5dXIipGNEicGcujh1eFZnZjgM-QQ_aem_rPMrUC0e0hj3FEhkqaR_Dg)
* [Best of the PET Gazette](https://ia803407.us.archive.org/1/items/bestofpetgazette00petg/bestofpetgazette00petg.pdf)
* [pet_joystick.txt](https://www.zimmers.net/anonftp/pub/cbm/documents/projects/interfaces/pet_joystick.txt)
