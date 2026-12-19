#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
"""Test plain-text rendering of the shared manual disclaimer."""

import unittest

from disclaimer import render


class DisclaimerTests(unittest.TestCase):
    """Verify that formatting and links survive plain-text export."""

    def test_plain_text_keeps_links_and_ascii_punctuation(self):
        html = ('<html><body><p><strong>No Warranty.</strong> Provided '
                '<strong>\u201cAS IS\u201d</strong> &amp; available.</p>'
                '<p>See <a href="https://example.com/safety"><code>Safety</code></a>'
                ' before use.</p></body></html>')
        self.assertEqual(render(html),
                         'ECONOPET DISCLAIMER\n\nNo Warranty. Provided "AS IS" & available.\n\n'
                         'See Safety [https://example.com/safety] before use.\n')

    def test_rejects_missing_paragraphs(self):
        with self.assertRaisesRegex(ValueError, "no complete paragraphs"):
            render("<html><body></body></html>")


if __name__ == "__main__":
    unittest.main()
