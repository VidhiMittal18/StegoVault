#!/usr/bin/env python3
"""Exercise the actual CLI encode/decode path using a generated BMP."""

import pathlib
import struct
import subprocess
import sys


def write_bmp(path: pathlib.Path, width: int, height: int) -> None:
    row_bytes = width * 3
    row_stride = (row_bytes + 3) & ~3
    pixels = bytearray()
    for y in range(height):
        row = bytearray()
        for x in range(width):
            row.extend(((x * 7 + y) & 0xFF, (y * 11 + x) & 0xFF, (x + y * 3) & 0xFF))
        row.extend(b"\0" * (row_stride - row_bytes))
        pixels.extend(row)
    header = struct.pack(
        "<2sIHHI" "IiiHHIIiiII",
        b"BM",
        54 + len(pixels),
        0,
        0,
        54,
        40,
        width,
        height,
        1,
        24,
        0,
        len(pixels),
        2835,
        2835,
        0,
        0,
    )
    path.write_bytes(header + pixels)


def run(command: list[str]) -> None:
    result = subprocess.run(command, check=False, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            f"CLI command failed ({result.returncode}): {command[1:]}\n"
            f"stdout: {result.stdout}\nstderr: {result.stderr}"
        )


def main() -> int:
    executable = pathlib.Path(sys.argv[1])
    work = pathlib.Path(sys.argv[2])
    work.mkdir(parents=True, exist_ok=True)
    cover = work / "cover.bmp"
    secret = work / "secret.txt"
    encoded = work / "stego.png"
    password_file = work / "password.txt"
    output_dir = work / "decoded"
    bmp_output_dir = work / "decoded-bmp"
    heatmap = work / "heatmap.png"
    original = b"StegoVault CLI end-to-end verification.\n"

    write_bmp(cover, 64, 64)
    secret.write_bytes(original)
    password_file.write_text("test-only local password\n", encoding="utf-8")

    run(
        [
            str(executable),
            "encode",
            "--input",
            str(cover),
            "--file",
            str(secret),
            "--output",
            str(encoded),
            "--placement",
            "adaptive",
            "--bits",
            "2",
            "--password-file",
            str(password_file),
        ]
    )
    run(
        [
            str(executable),
            "decode",
            "--input",
            str(encoded),
            "--outdir",
            str(output_dir),
            "--password-file",
            str(password_file),
        ]
    )
    recovered = output_dir / secret.name
    if recovered.read_bytes() != original:
        raise AssertionError("CLI extraction did not reproduce the original file bytes")

    # Exercise PNG input, BMP output, and BMP extraction as a second real CLI
    # journey (the first journey covers BMP input and PNG output/extraction).
    bmp_stego = work / "stego.bmp"
    run(
        [
            str(executable),
            "encode",
            "--input",
            str(encoded),
            "--file",
            str(secret),
            "--output",
            str(bmp_stego),
            "--placement",
            "rand",
            "--bits",
            "1",
            "--password-file",
            str(password_file),
        ]
    )
    run(
        [
            str(executable),
            "decode",
            "--input",
            str(bmp_stego),
            "--outdir",
            str(bmp_output_dir),
            "--password-file",
            str(password_file),
        ]
    )
    if (bmp_output_dir / secret.name).read_bytes() != original:
        raise AssertionError("BMP CLI extraction did not reproduce the original file bytes")

    run([str(executable), "capacity", "--input", str(cover)])
    run([str(executable), "quality", "--original", str(cover), "--compared", str(encoded)])
    run(
        [
            str(executable),
            "diff",
            "--original",
            str(cover),
            "--compared",
            str(encoded),
            "--output",
            str(heatmap),
        ]
    )
    if not heatmap.is_file():
        raise AssertionError("CLI did not create its difference heatmap")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
