#!/usr/bin/env python3
"""Read the active and cancelled US1 S-57 cells from NOAA's download table."""

import re
import sys
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import urljoin, urlsplit


CATALOGUE = "https://www.charts.noaa.gov/ENCs/ENCsIndv.shtml"
CELL_ZIP = re.compile(r"/ENCs/(US1[A-Z0-9]{5})\.zip")


class Catalogue(HTMLParser):
    def __init__(self):
        super().__init__()
        self.rows = {}
        self.row = None
        self.cell = None
        self.links = []

    def handle_starttag(self, tag, attrs):
        if tag == "tr":
            self.row = []
            self.links = []
        elif self.row is not None and tag == "td":
            self.cell = []
        elif self.row is not None and tag == "a":
            href = dict(attrs).get("href")
            if href:
                self.links.append(href)

    def handle_data(self, data):
        if self.cell is not None:
            self.cell.append(data)

    def handle_endtag(self, tag):
        if tag == "td" and self.row is not None and self.cell is not None:
            self.row.append("".join(self.cell).strip())
            self.cell = None
        elif tag == "tr" and self.row is not None:
            for href in self.links:
                url = urlsplit(urljoin(CATALOGUE, href))
                cell = CELL_ZIP.fullmatch(url.path)
                if not cell:
                    continue
                if (
                    url.scheme != "https"
                    or url.netloc not in {"charts.noaa.gov", "www.charts.noaa.gov"}
                    or url.query
                    or url.fragment
                    or len(self.row) < 2
                    or self.row[1] != cell[1]
                ):
                    raise ValueError(f"unexpected NOAA ENC link or row for {cell[1]}")
                code = self.row[0].lower()
                if code == "cxl":
                    status = "cancelled"
                elif code.isascii() and code.isdigit():
                    status = "active"
                else:
                    raise ValueError(f"unexpected NOAA status for {cell[1]}: {code!r}")
                if cell[1] in self.rows:
                    raise ValueError(f"duplicate NOAA row for {cell[1]}")
                self.rows[cell[1]] = (status, url.geturl())
            self.row = None
            self.cell = None


def main():
    if len(sys.argv) != 2:
        raise SystemExit("Usage: render-noaa-us1-catalog.py NOAA_CATALOGUE_HTML")

    parser = Catalogue()
    try:
        parser.feed(Path(sys.argv[1]).read_text(encoding="utf-8"))
        parser.close()
        if not any(status == "active" for status, _ in parser.rows.values()):
            raise ValueError("no active NOAA US1 ENC downloads found")
    except (OSError, ValueError) as error:
        raise SystemExit(f"Cannot read NOAA ENC catalogue: {error}") from error

    for cell, (status, url) in sorted(parser.rows.items()):
        print(f"{status}\t{cell}\t{url}")


if __name__ == "__main__":
    main()
