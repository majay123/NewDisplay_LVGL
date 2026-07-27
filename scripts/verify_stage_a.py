#!/usr/bin/env python3
"""Windows/macOS/Linux 共用的阶段 A 验证入口。"""

from __future__ import annotations

import os
import shlex
import struct
import subprocess
import sys
import zlib
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent


def workspace_path(path: str | Path) -> Path:
    """把工作区内相对路径固定到脚本所在项目根目录，不依赖调用者 cwd。"""
    candidate = Path(path)
    return candidate if candidate.is_absolute() else ROOT / candidate


def run(command: list[str], env: dict[str, str] | None = None) -> None:
    display = subprocess.list2cmdline(command) if sys.platform == "win32" else shlex.join(command)
    print(f"> {display}", flush=True)
    process_env = None if env is None else os.environ | env
    subprocess.run(command, cwd=ROOT, check=True, env=process_env)


def png_chunk(chunk_type: bytes, payload: bytes) -> bytes:
    checksum = zlib.crc32(chunk_type)
    checksum = zlib.crc32(payload, checksum) & 0xFFFFFFFF
    return (
        struct.pack(">I", len(payload))
        + chunk_type
        + payload
        + struct.pack(">I", checksum)
    )


def write_and_verify_png(
    destination: Path,
    width: int,
    height: int,
    rgb_pixels: bytes,
) -> None:
    stride = width * 3
    expected_size = stride * height
    if len(rgb_pixels) != expected_size:
        raise RuntimeError(
            f"RGB pixel size mismatch: expected {expected_size}, got {len(rgb_pixels)}"
        )

    scanlines = bytearray((stride + 1) * height)
    for row in range(height):
        output_offset = row * (stride + 1)
        input_offset = row * stride
        scanlines[output_offset] = 0
        scanlines[output_offset + 1:output_offset + 1 + stride] = (
            rgb_pixels[input_offset:input_offset + stride]
        )

    signature = b"\x89PNG\r\n\x1a\n"
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = (
        signature
        + png_chunk(b"IHDR", header)
        + png_chunk(b"IDAT", zlib.compress(bytes(scanlines), level=9))
        + png_chunk(b"IEND", b"")
    )
    destination.write_bytes(png)

    encoded = destination.read_bytes()
    if not encoded.startswith(signature):
        raise RuntimeError("PNG signature validation failed")

    offset = len(signature)
    idat = bytearray()
    decoded_header: tuple[int, int, int, int, int, int, int] | None = None
    saw_iend = False
    while offset < len(encoded):
        if len(encoded) - offset < 12:
            raise RuntimeError("PNG chunk header is truncated")
        length = struct.unpack(">I", encoded[offset:offset + 4])[0]
        chunk_type = encoded[offset + 4:offset + 8]
        payload_start = offset + 8
        payload_end = payload_start + length
        checksum_end = payload_end + 4
        if checksum_end > len(encoded):
            raise RuntimeError("PNG chunk payload is truncated")
        payload = encoded[payload_start:payload_end]
        expected_crc = struct.unpack(">I", encoded[payload_end:checksum_end])[0]
        actual_crc = zlib.crc32(chunk_type)
        actual_crc = zlib.crc32(payload, actual_crc) & 0xFFFFFFFF
        if actual_crc != expected_crc:
            raise RuntimeError(f"PNG chunk CRC mismatch: {chunk_type!r}")
        if chunk_type == b"IHDR":
            if len(payload) != 13 or decoded_header is not None:
                raise RuntimeError("PNG must contain one valid IHDR chunk")
            decoded_header = struct.unpack(">IIBBBBB", payload)
        elif chunk_type == b"IDAT":
            idat.extend(payload)
        elif chunk_type == b"IEND":
            if payload or checksum_end != len(encoded):
                raise RuntimeError("PNG IEND must be empty and final")
            saw_iend = True
        offset = checksum_end

    if decoded_header != (width, height, 8, 2, 0, 0, 0):
        raise RuntimeError(f"PNG IHDR validation failed: {decoded_header!r}")
    if not saw_iend or not idat:
        raise RuntimeError("PNG requires IDAT and IEND chunks")
    try:
        decoded_scanlines = zlib.decompress(bytes(idat))
    except zlib.error as error:
        raise RuntimeError(f"PNG IDAT decompression failed: {error}") from error
    if decoded_scanlines != bytes(scanlines):
        raise RuntimeError("PNG decoded pixels differ from the source PPM")


def main() -> int:
    if sys.version_info < (3, 9):
        print("ERROR: Python 3.9 or newer is required.", file=sys.stderr)
        return 2

    python = sys.executable
    run([python, "-B", "tools/uipkg_tool.py", "build", "examples/customer_ui", "build/stage_a_bundle"])
    run(
        [
            python,
            "-B",
            "tools/uipkg_tool.py",
            "validate",
            "build/stage_a_bundle/HMI_UI_BUNDLE.uipkg",
        ]
    )

    bundle_path = workspace_path("build/stage_a_bundle/HMI_UI_BUNDLE.uipkg")

    if sys.platform == "win32":
        build_dir = "build/windows-vs2022"
        run(
            [
                "cmake",
                "-S",
                ".",
                "-B",
                build_dir,
                "-G",
                "Visual Studio 17 2022",
                "-A",
                "x64",
                "-DHMI_WARNINGS_AS_ERRORS=ON",
            ]
        )
        run(["cmake", "--build", build_dir, "--config", "Debug"])
        run(["ctest", "--test-dir", build_dir, "-C", "Debug", "--output-on-failure"])
        simulator = workspace_path(build_dir) / "Debug" / "hmi_pc_sim.exe"
    else:
        build_dir = "build/cmake"
        run(["cmake", "-S", ".", "-B", build_dir, "-DCMAKE_BUILD_TYPE=Debug", "-DHMI_WARNINGS_AS_ERRORS=ON"])
        run(["cmake", "--build", build_dir, "--parallel"])
        run(["ctest", "--test-dir", build_dir, "--output-on-failure"])
        simulator = workspace_path(build_dir) / "hmi_pc_sim"

    if sys.platform == "darwin":
        run(["sh", "scripts/build_hmi_studio_desktop_macos.sh"])
        desktop_binary = workspace_path(
            "build/desktop/macos/MassageChairHMIStudio.app/Contents/MacOS/"
            "MassageChairHMIStudio"
        )
        desktop_home = workspace_path("build/desktop/selftest-home")
        run(
            [str(desktop_binary), "--self-test"],
            env={"HMI_STUDIO_HOME": str(desktop_home)},
        )

    diagnostic_frame = workspace_path(build_dir) / "stage_a_status_diagnostic.ppm"
    run([str(simulator), str(bundle_path), str(diagnostic_frame)])
    expected_header = b"P6\n1024 600\n255\n"
    try:
        frame = diagnostic_frame.read_bytes()
    except OSError as error:
        raise RuntimeError(f"cannot read diagnostic PPM: {diagnostic_frame}: {error}") from error
    expected_size = len(expected_header) + 1024 * 600 * 3
    if not frame.startswith(expected_header) or len(frame) != expected_size:
        raise RuntimeError(
            "diagnostic PPM validation failed: "
            f"header={frame[:len(expected_header)]!r} size={len(frame)}"
        )

    visual_frame = workspace_path(build_dir) / "stage_a_status_visual.png"
    write_and_verify_png(
        visual_frame,
        width=1024,
        height=600,
        rgb_pixels=frame[len(expected_header):],
    )
    print(f"[frame] wrote and pixel-verified PNG={visual_frame}")
    print("Stage A verification: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except FileNotFoundError as error:
        print(f"ERROR: required command was not found: {error.filename}", file=sys.stderr)
        raise SystemExit(1) from error
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.returncode) from error
