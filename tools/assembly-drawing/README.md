# KiCad assembly drawings

Generate top and bottom SVG assembly drawings from the rev-b mainboard. Every
part outline is labeled with its designator. The bottom view is mirrored so it
reads as seen from below. The board is only read, never saved.

## Run

Install KiCad (the upstream tool was tried with KiCad 10 and also reads KiCad 8
boards) and run from the repository root:

```sh
tools/assembly-drawing/run.sh
```

The wrapper downloads a pinned copy of Christian Molson's
[KiCad assembly drawing tool](https://github.com/cmolson/co2/tree/0ae6375787fc4dcd41c4090f68e08bf9d61460c8/tools/kicad-assembly-drawing)
and its MIT license to `tools/assembly-drawing/.cache/` on first use. The
script is SHA-256 checked. Subsequent runs reuse the local downloads. To
pre-download without installing KiCad:

```sh
tools/assembly-drawing/run.sh --download-only
```

The default board is `hw/rev-b/mainboard/kicad/Mainboard.kicad_pcb`. The
wrapper uses its title block (`EconoPET 40/8096 rev B`). An explicit `--title`
overrides it. The default output is `tools/assembly-drawing/drawings/`:

- `Mainboard-assembly-top.svg`
- `Mainboard-assembly-bottom.svg`

To select a different output directory, paper, or title:

```sh
tools/assembly-drawing/run.sh -o /tmp/econopet-drawings --paper A2
tools/assembly-drawing/run.sh --title 'EconoPET mainboard' --paper A4
```

Paper defaults to A3. A4 and A2 are also available. Wide boards use landscape.
An optional board path may also be supplied. Relative custom output paths are
relative to the caller's working directory. For a custom board, the upstream
script uses its title block (or file name) unless `--title` is provided.

## KiCad Python

The wrapper first tries `uv python find` and then common KiCad Python paths.
It must use the Python that includes KiCad's `pcbnew` module. No pip packages
are required. If the wrapper cannot find KiCad Python, set `KICAD_PYTHON` to
the executable (including when using a custom KiCad installation):

```sh
KICAD_PYTHON=/usr/bin/python3 tools/assembly-drawing/run.sh
```

On macOS, the bundled interpreter is typically
`/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3`.
On Windows, the bundled interpreter is typically
`C:\Program Files\KiCad\9.0\bin\python.exe` (use Git Bash or WSL to run the
wrapper and make sure KiCad's Python can access the checkout).

For Linux Flatpak, first run `--download-only`, then invoke the downloaded
script directly with KiCad's Python. Use an absolute path for the checkout and
output, and grant Flatpak access to that directory:

```sh
flatpak run --filesystem=/path/to/econopet --command=python3 org.kicad.KiCad \
  /path/to/econopet/tools/assembly-drawing/.cache/kicad_assembly_drawing.py \
  /path/to/econopet/hw/rev-b/mainboard/kicad/Mainboard.kicad_pcb \
  -o /path/to/econopet/tools/assembly-drawing/drawings
```

## Reading the drawings

- A solid grey box is a part fitted on that side.
- A dashed, unfilled box is marked do not populate, or is a through-hole part
  fitted on the other side.
- A black dot is pad 1 (for parts with more than two pads).
- A circle is a mounting hole.

The upstream tool uses each footprint's courtyard, or the box around its pads
if there is no courtyard. Small labels remain sharp when zoomed because the
output is vector. Use A2 for a larger print if needed.
