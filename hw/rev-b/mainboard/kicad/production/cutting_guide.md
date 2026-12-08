# Header cutting guide

## Strip 1: 649-1012937892001BLF (1x20)

```txt
          cut    cut        cut        cut             cut
           v      v          v          v               v
|   J11    | J23  |   J27    |   J28    |      J15      |      J16      |
| 9V POWER | MENU | 6V POWER | 5V POWER | CASS_A_HEADER | CASS_B_HEADER |
|---1x2----|-1x2--|---1x2----|---1x2----|------1x6------|------1x6------|
|   O O    | O O  |   O O    |   O O    |  O O O O O O  |  O O O O O O  |
```

## Strip 2: 649-1012938195001BLF (2x25)

```txt
|                         J4                        |
|                   BUS_EXPANSION                   |
|------------------------2x25-----------------------|
| O O O O O O O O O O O O O O O O O O O O O O O O O |
| O O O O O O O O O O O O O O O O O O O O O O O O O |
```

## Strip 3: 649-1012938192401BLF (2x12)

```txt
                       cut
                        v
|          J14          |     Unused    |
|      USER_HEADER      | Keep as spare |
|----------2x11---------|------2x1------|
| O O O O O O O O O O O |       O       |
| O O O O O O O O O O O |       O       |
```

## Strip 4: 649-1012938192401BLF (2x12)

```txt
                     cut
                      v
|          J9         |     Unused    |
|       FPGA_MCU      | Keep as spare |
|---------2x10--------|------2x2------|
| O O O O O O O O O O |      O O      |
| O O O O O O O O O O |      O O      |
```

## Strip 5: 649-1012938192401BLF (2x12)

```txt
                   cut
                    v
|        J20        |     Unused    |
|    IEEE_HEADER    | Keep as spare |
|--------2x9--------|------2x3------|
| O O O O O O O O O |     O O O     |
| O O O O O O O O O |     O O O     |
```

## Strip 6: 649-1012938192401BLF (2x12)

```txt
        cut               cut
         v                 v
|  J10   |       J19       |     Unused    |
| 5V PWR |   KEYBOARD_EX   | Keep as spare |
|--2x3---|-------2x8-------|------2x1------|
| O O O  | O O O O O O O O |       O       |
| O O O  | O O O O O O O O |       O       |
```
