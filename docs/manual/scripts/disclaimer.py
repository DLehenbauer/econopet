#!/usr/bin/env python3
# SPDX-License-Identifier: CC0-1.0
# https://github.com/dlehenbauer/econopet
"""Render the shared Typst disclaimer to the repository's plain-text file."""

import argparse
from html.parser import HTMLParser
from pathlib import Path
import subprocess
import textwrap


SCRIPT_DIR = Path(__file__).resolve().parent
MANUAL_DIR = SCRIPT_DIR.parent
OUTPUT = MANUAL_DIR.parent.parent / "DISCLAIMER.txt"
ASCII = str.maketrans({
    "\u2018": "'", "\u2019": "'", "\u201c": '"', "\u201d": '"',
    "\u2013": "-", "\u2014": "-", "\u2026": "...", "\u00a0": " ",
})


class DisclaimerParser(HTMLParser):
    """Extract paragraphs and link destinations from the rendered disclaimer."""

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.paragraphs = []
        self.parts = None
        self.links = []

    def handle_starttag(self, tag, attrs):
        if tag == "p":
            if self.parts is not None:
                raise ValueError("Nested disclaimer paragraph")
            self.parts = []
        elif tag == "a" and self.parts is not None:
            self.links.append(dict(attrs).get("href", ""))

    def handle_endtag(self, tag):
        if tag == "a" and self.parts is not None:
            url = self.links.pop()
            if url:
                self.parts.append(f" [{url}]")
        elif tag == "p" and self.parts is not None:
            self.paragraphs.append(" ".join("".join(self.parts).split()).translate(ASCII))
            self.parts = None

    def handle_data(self, data):
        if self.parts is not None:
            self.parts.append(data)


def render(html):
    """Format the disclaimer as ASCII paragraphs with explicit link destinations."""
    parser = DisclaimerParser()
    parser.feed(html)
    parser.close()
    if not parser.paragraphs or parser.parts is not None or parser.links:
        raise ValueError("The rendered disclaimer contains no complete paragraphs")
    paragraphs = [textwrap.fill(paragraph, width=78, break_long_words=False,
                                break_on_hyphens=False)
                  for paragraph in parser.paragraphs]
    return "\n\n".join(["ECONOPET DISCLAIMER", *paragraphs]) + "\n"


def main():
    """Write or verify the disclaimer from the shared Typst component."""
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true",
                      help="verify the generated file (default)")
    mode.add_argument("--write", action="store_true",
                      help="replace DISCLAIMER.txt with the generated text")
    args = parser.parse_args()
    result = subprocess.run(
        ["typst", "compile", "--features", "html", "--format", "html",
         "--root", str(MANUAL_DIR), str(SCRIPT_DIR / "disclaimer.typ"), "-"],
        capture_output=True, text=True, check=False,
    )
    if result.returncode:
        parser.exit(result.returncode, result.stderr)
    generated = render(result.stdout)
    if args.write:
        OUTPUT.write_text(generated, encoding="ascii")
    elif not OUTPUT.exists() or OUTPUT.read_text(encoding="ascii") != generated:
        parser.exit(1, "DISCLAIMER.txt is out of date. Run "
                    "uv run --no-project python docs/manual/scripts/disclaimer.py --write\n")


if __name__ == "__main__":
    main()
