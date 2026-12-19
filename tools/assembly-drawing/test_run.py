#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
"""Test the assembly-drawing wrapper offline and check the rev-b board metadata."""

import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
TOOL = Path(__file__).resolve().parent


class RunTests(unittest.TestCase):
    """Exercise wrapper defaults, forwarding, and cache behavior without KiCad."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.tool = self.root / "tools" / "assembly-drawing"
        self.tool.mkdir(parents=True)
        self.script = self.tool / "run.sh"
        shutil.copyfile(TOOL / "run.sh", self.script)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.log = self.root / "calls"
        self.board = self.root / "hw/rev-b/mainboard/kicad/Mainboard.kicad_pcb"
        self.board.parent.mkdir(parents=True)
        self.board.touch()
        self.write_executable("curl", '#!/usr/bin/env bash\n'
                              'echo "curl $*" >> "$CALL_LOG"\n'
                              'printf fixture > "${@: -1}"\n')
        self.write_executable("sha256sum", '#!/usr/bin/env bash\n'
                              'echo c0877838053c26013a85007d5b62fa215b6691be2d971cac4bc4cbb5a8e6eb05\n')
        self.write_executable("kicad-python", '#!/usr/bin/env bash\n'
                              'if [[ "$1" == -c ]]; then exit 0; fi\n'
                              'printf "%s\\n" "$@" > "$CALL_LOG"\n')
        self.env = dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}",
                        CALL_LOG=str(self.log), KICAD_PYTHON=str(self.bin / "kicad-python"))

    def write_executable(self, name, text):
        """Create a standalone mock command for the wrapper."""
        command = self.bin / name
        command.write_text(text, encoding="ascii")
        command.chmod(0o755)

    def run_wrapper(self, *args):
        """Invoke the isolated wrapper and return its captured result."""
        return subprocess.run(["bash", str(self.script), *args], cwd=self.root,
                              env=self.env, capture_output=True, text=True, check=True)

    def test_default_board_and_output(self):
        self.run_wrapper()
        self.assertEqual(self.log.read_text().splitlines(), [
            str(self.tool / ".cache/kicad_assembly_drawing.py"), str(self.board),
            "-o", str(self.tool / "drawings"),
        ])

    def test_options_and_custom_board(self):
        self.run_wrapper("--paper", "A2", "--title", "Custom title", "--out=relative",
                         "custom board.kicad_pcb")
        self.assertEqual(self.log.read_text().splitlines(), [
            str(self.tool / ".cache/kicad_assembly_drawing.py"), "custom board.kicad_pcb",
            "--paper", "A2", "--title", "Custom title", "--out=relative",
        ])

    def test_help_and_download_cache(self):
        self.assertIn("Default board", self.run_wrapper("--help").stdout)
        self.assertFalse((self.tool / ".cache").exists())
        self.run_wrapper("--download-only")
        self.assertEqual(len(self.log.read_text().splitlines()), 2)
        self.assertTrue((self.tool / ".cache/LICENSE").is_file())
        self.log.unlink()
        self.run_wrapper("--download-only")
        self.assertFalse(self.log.exists())

    def test_board_revision_matches_project(self):
        project = ROOT / "hw/rev-b/mainboard/kicad"
        board = (project / "Mainboard.kicad_pcb").read_text(encoding="utf-8")
        variables = json.loads((project / "Mainboard.kicad_pro").read_text(encoding="utf-8"))
        self.assertEqual(re.search(r'\(rev "([^"]+)"\)', board).group(1),
                         variables["text_variables"]["REVISION"])


if __name__ == "__main__":
    unittest.main()
