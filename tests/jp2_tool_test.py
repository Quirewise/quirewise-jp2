#!/usr/bin/env python3
"""End-to-end checks for the jp2cmd command line tool."""

from __future__ import annotations

import subprocess
import sys
import tempfile
from pathlib import Path

failures = 0


def check(condition: bool, message: str) -> None:
    global failures
    if not condition:
        print(f"FAIL: {message}", file=sys.stderr)
        failures += 1


def run(tool: Path, *args: str) -> subprocess.CompletedProcess[bytes]:
    return subprocess.run([str(tool), *args], capture_output=True, check=False)


def parse_netpbm(payload: bytes) -> tuple[int, int, int, bytes]:
    tokens: list[bytes] = []
    index = 0
    while len(tokens) < 4 and index < len(payload):
        while index < len(payload) and payload[index : index + 1].isspace():
            index += 1
        start = index
        while index < len(payload) and not payload[index : index + 1].isspace():
            index += 1
        tokens.append(payload[start:index])
    index += 1
    magic = tokens[0]
    channels = 3 if magic == b"P6" else 1
    return int(tokens[1]), int(tokens[2]), channels, payload[index:]


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: jp2_tool_test.py <jp2cmd> <data-dir>", file=sys.stderr)
        return 2
    tool = Path(sys.argv[1])
    data_dir = Path(sys.argv[2])

    version = run(tool, "--version")
    check(version.returncode == 0, "version exits 0")
    check(b"jp2cmd" in version.stdout, "version mentions the tool")
    check(run(tool).returncode == 2, "no arguments exit 2")

    with tempfile.TemporaryDirectory(prefix="jp2-tool-") as temp:
        work = Path(temp)
        sample = data_dir / "sample.jp2"
        if not sample.is_file():
            check(False, "fixture present")
        else:
            info = run(tool, "info", str(sample))
            check(info.returncode == 0, "info exits 0")
            decoded = work / "sample.pnm"
            result = run(tool, "decode", str(sample), str(decoded))
            check(result.returncode == 0, "decode exits 0")
            if result.returncode == 0:
                width, height, channels, raster = parse_netpbm(
                    decoded.read_bytes())
                check(width > 0 and height > 0, "decoded dimensions")
                check(len(raster) == width * height * channels,
                      "raster size matches the header")
                if info.returncode == 0:
                    fields = info.stdout.split()
                    check(len(fields) == 3, "info prints three fields")
                    check(int(fields[0]) == width and int(fields[1]) == height
                          and int(fields[2]) == channels,
                          "info agrees with the decoded image")

            expected = data_dir / "sample.ppm"
            if expected.is_file() and decoded.is_file():
                check(decoded.read_bytes() == expected.read_bytes(),
                      "decode matches the reference PPM")

            original = sample.read_bytes()
            length = int.from_bytes(original[12:16], "big")
            end = 12 + length
            compatible = (original[:12] + (length + 8).to_bytes(4, "big")
                          + original[16:end] + b"jpxbjpx " + original[end:])
            variant = work / "compatible.jp2"
            variant.write_bytes(compatible)
            output = work / "compatible.pnm"
            check(run(tool, "decode", str(variant), str(output)).returncode == 0
                  and output.read_bytes() == decoded.read_bytes(),
                  "additional JPX compatibility brands preserve JP2 pixels")
            variant.write_bytes(compatible[:20] + b"jpx " + compatible[24:])
            check(run(tool, "decode", str(variant), str(output)).returncode != 0,
                  "JPX major brand remains unsupported")

        bogus = work / "bogus.jp2"
        bogus.write_bytes(b"not a jpeg 2000 stream")
        check(run(tool, "decode", str(bogus), str(work / "x.pnm")).returncode == 4,
              "malformed input exits 4")

    if failures:
        print(f"{failures} jp2 tool check(s) failed", file=sys.stderr)
        return 1
    print("jp2 tool checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
