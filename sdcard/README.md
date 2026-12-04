# EconoPET Release Notes

For the user manual, firmware updates, and more, visit the [project page](https://dlehenbauer.github.io/econopet).

## Updating Firmware

1. Copy the contents of this archive to a FAT32-formatted microSD card.
2. Insert the microSD card into the EconoPET board.
3. Power on. The firmware will update automatically.

For detailed instructions, see the [user manual](https://dlehenbauer.github.io/econopet).

## Changelog

### v0.3.0 (2026-11-27)

- Added SuperPET support (6809, ACIA, and MMU)
- Beta support for D64/D80/D82 disk images (see `/disk/README.md`)
- Enter menu by holding *both* Shift keys (holding MENU button still works too)
- Fixed horizontal timing for 9-inch CRTs ([#40](https://github.com/DLehenbauer/econopet/issues/40))
- Fixed compatibility with older SD cards ([#32](https://github.com/DLehenbauer/econopet/issues/32))
- Built-in diagnostics for board builders (see [diagnostics.md](https://github.com/DLehenbauer/econopet/blob/main/docs/dev/PET/diagnostics.md))
- Rev-B boards only:
  - PET 2001 IRQ timing now uses the VIDEO ON (SYNC) signal
  - The 50/60 Hz DIP switch now selects the menu's CRT refresh rate

### v0.2.0 (2026-02-22)

- High-Speed Virtual Datasette (see `/prg/README.md`)
- HDMI output now supports limited CRTC emulation (R1, R6, R9, R12-R13)
- Optionally load a default configuration when powered on (set `default:` in `config.yaml`)
- ColourPET preview (RGBI output on HDMI, color buffer starts at $8800)

### v0.1.0 (2025-08-29)

- Minimal viable product

## License

This project is released under the [CC0 1.0 Universal](LICENSE) (CC0) license, placing it in the public domain.

**Exception:** external dependencies are subject to their own licenses as noted in their respective source code and in [NOTICE.md](NOTICE.md).
