"""Check geographic names and their scale limits in a vector ENC export."""

import argparse
import subprocess
from pathlib import Path

from osgeo import gdal

from quality_enc import SampleCell


def write_example(path):
    cell = SampleCell(path)
    cell.area("M_COVR", 302, -70.03, 42.0, -69.97, 42.04, CATCOV=1)
    cell.area("DEPARE", 42, -70.03, 42.0, -69.97, 42.04, DRVAL1=20, DRVAL2=50)
    cell.area("FAIRWY", 51, -70.026, 42.03, -70.004, 42.033, GRUP=2, OBJNAM="North Reach Channel")
    cell.area("ACHARE", 4, -70.021, 42.009, -70.015, 42.017, GRUP=2, CATACH=["1"],
              OBJNAM="West Cove Anchorage", SCAMIN=18000)
    cell.area("SEAARE", 119, -70.021, 42.009, -70.015, 42.017, GRUP=2, CATSEA=44,
              OBJNAM="West Cove Anchorage", SCAMIN=12000)
    cell.point("ACHARE", 4, -70.019, 42.023, GRUP=2, CATACH=["1"], NOBJNM="Middle Anchorage")
    cell.area("LNDARE", 71, -70.002, 42.014, -69.989, 42.022, OBJNAM="Juniper's Island")
    cell.point("SEAARE", 119, -69.986, 42.032, GRUP=2, CATSEA=44, NOBJNM="East Passage Channel")
    cell.shape("BRIDGE", 11, [(-69.978, 42.017), (-69.978, 42.024)], (1,), GRUP=2, CATBRG=["1"],
               OBJNAM="East Narrows Bridge", VERCLR=22)
    cell.area("BUISGL", 12, -70.014, 42.004, -70.013, 42.005, GRUP=2, FUNCTN=["33"],
              OBJNAM="South Head Lighthouse")

    lighthouse_node = cell.node(-69.991, 42.016, isolated=True)
    cell.feature("LNDMRK", 74, 1, [lighthouse_node], GRUP=2, CATLMK=["17"], FUNCTN=["33"], CONVIS=1,
                 OBJNAM="West Head Lighthouse")
    # Both co-located records name the lighthouse. Its characteristic must remain readable too.
    cell.feature("LIGHTS", 75, 1, [lighthouse_node], GRUP=2, OBJNAM="West Head Lighthouse",
                 LITCHR=2, SIGGRP="(2)", SIGPER=12, COLOUR=["1"], VALNMR=7)
    cell.point("LIGHTS", 75, -69.982, 42.008, GRUP=2, OBJNAM="Outer Ledge Light",
               LITCHR=2, SIGPER=5, COLOUR=["4"], VALNMR=4)
    cell.dataset = None


def write_long_fairway(path):
    cell = SampleCell(path)
    cell.area("M_COVR", 302, -70.055, 42.0, -69.945, 42.024, CATCOV=1)
    cell.area("DEPARE", 42, -70.055, 42.0, -69.945, 42.024, DRVAL1=20, DRVAL2=50)
    cell.area("FAIRWY", 51, -70.05, 42.01, -69.95, 42.014, GRUP=2, OBJNAM="Long Reach Channel")
    cell.dataset = None


def exported_text(viewer, cache, enc, scale):
    pdf = enc.with_name(f"{enc.stem}-{scale}.pdf")
    subprocess.run([viewer, "--cache-dir", cache, "--offline", "--enc", enc,
                    "--pdf-scale", str(scale), "--pdf", pdf], check=True)
    images = subprocess.check_output(["pdfimages", "-list", pdf], text=True)
    if len(images.splitlines()) != 2:
        raise RuntimeError(f"Geographic names added raster content at 1:{scale}")
    return " ".join(subprocess.check_output(["pdftotext", "-layout", pdf, "-"], text=True).split())


def check_portrayal(viewer, cache, work_dir):
    work_dir.mkdir(parents=True, exist_ok=True)
    enc = work_dir / "NAMES001.000"
    write_example(enc)
    for scale, anchorage_count in ((10000, 1), (14000, 1), (24000, 0)):
        captions = exported_text(viewer, cache, enc, scale)
        expected = {
            "North Reach Channel": 1,
            "East Passage Channel": 1,
            "West Cove Anchorage": anchorage_count,
            "Middle Anchorage": 1,
            "Juniper's Island": 1,
            "East Narrows Bridge": 1,
            "V.clr 22.0": 1,
            "South Head Lighthouse": 1,
            "West Head Lighthouse": 1,
            "Fl(2) W 12s7M": 1,
            "Outer Ledge Light": 1,
            "Fl G 5s4M": 1,
        }
        mismatches = []
        for label, count in expected.items():
            occurrences = captions.count(label)
            if occurrences != count:
                mismatches.append(f"{label!r} appeared {occurrences} times, expected {count}")
        if mismatches:
            raise RuntimeError(f"Incorrect geographic names at 1:{scale}: " + ". ".join(mismatches)
                               + f". PDF text: {captions}")

    long_fairway = work_dir / "FAIRWY01.000"
    write_long_fairway(long_fairway)
    captions = exported_text(viewer, cache, long_fairway, 14000)
    if captions.count("Long Reach Channel") < 2:
        raise RuntimeError(f"The long fairway name did not repeat. PDF text: {captions}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--write-example", type=Path, metavar="CELL.000")
    action.add_argument("--check", nargs=3, type=Path, metavar=("VIEWER", "CACHE", "WORK_DIR"))
    args = parser.parse_args()
    gdal.UseExceptions()
    if args.check is not None:
        check_portrayal(*args.check)
    else:
        write_example(args.write_example)


if __name__ == "__main__":
    main()
