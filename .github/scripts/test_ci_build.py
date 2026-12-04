#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet

"""Check CI workflow configuration."""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


class CiBuildTests(unittest.TestCase):
    """Check CI workflow inputs."""

    def test_unarchived_package_overwrite_targets_the_uploaded_name(self):
        """Use the ZIP basename for both v7 overwrite deletion and unarchived upload."""
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        upload = workflow.split("- name: Upload Firmware Package", 1)[1]
        inputs = dict(re.findall(r"^          ([\w-]+): (.+)$", upload, re.MULTILINE))
        package = "${{ steps.package.outputs.name }}"
        path = inputs["path"].replace(package, "econopet-test-package")
        deletion_name = inputs.get("name", "artifact").replace(package, "econopet-test-package")
        self.assertEqual(inputs["archive"], "false")
        self.assertEqual(inputs["overwrite"], "true")
        self.assertEqual(deletion_name, Path(path).name)


if __name__ == "__main__":
    unittest.main()
