#!/usr/bin/env python3
"""Convert up to 9 skin images into 320x240 LVGL v9 RGB565 .bin files + 64x40 mouth patch."""

from __future__ import annotations

import argparse
import pathlib
import struct
import sys
from PIL import Image

LV_IMAGE_HEADER_MAGIC = 0x19
LV_COLOR_FORMAT_RGB565 = 0x12
TARGET_W = 320
TARGET_H = 240

# Seamless mouth patch bounding box (encloses neutral<->speaking mouth diff with >=12px margin)
MOUTH_PATCH_X = 128
MOUTH_PATCH_Y = 180
MOUTH_PATCH_W = 64
MOUTH_PATCH_H = 40

REQUIRED_FACES = ("neutral",)
OPTIONAL_FACES = ("blink", "speaking", "happy", "thinking", "sad", "cool", "angry", "wink")
ALL_FACES = REQUIRED_FACES + OPTIONAL_FACES
EXTENSIONS = (".png", ".jpg", ".jpeg", ".webp")


def find_face_file(skin_dir: pathlib.Path, name: str) -> pathlib.Path | None:
    for ext in EXTENSIONS:
        candidate = skin_dir / f"{name}{ext}"
        if candidate.is_file():
            return candidate
    return None


def fit_cover_4x3(img: Image.Image) -> Image.Image:
    """Center-crop to 4:3 only when aspect differs, then Lanczos-resize to 320x240."""
    rgb = img.convert("RGB")
    w, h = rgb.size
    target_ratio = TARGET_W / TARGET_H
    cur_ratio = w / h
    if abs(cur_ratio - target_ratio) > 0.005:
        if cur_ratio > target_ratio:
            new_w = round(h * target_ratio)
            left = (w - new_w) // 2
            rgb = rgb.crop((left, 0, left + new_w, h))
        else:
            new_h = round(w / target_ratio)
            top = (h - new_h) // 2
            rgb = rgb.crop((0, top, w, top + new_h))
    if rgb.size != (TARGET_W, TARGET_H):
        rgb = rgb.resize((TARGET_W, TARGET_H), Image.Resampling.LANCZOS)
    return rgb


def encode_lvgl9_rgb565_raw(rgb: Image.Image) -> bytes:
    """Pack an RGB PIL image of arbitrary size into LVGL v9 RGB565 LE binary with 12-byte header."""
    w, h = rgb.size
    stride = w * 2
    header = struct.pack(
        "<BBHHHHH",
        LV_IMAGE_HEADER_MAGIC,
        LV_COLOR_FORMAT_RGB565,
        0,
        w,
        h,
        stride,
        0,
    )
    raw = rgb.tobytes()
    out = bytearray(len(header) + w * h * 2)
    out[: len(header)] = header
    pos = len(header)
    for i in range(0, len(raw), 3):
        r = raw[i]
        g = raw[i + 1]
        b = raw[i + 2]
        val = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        out[pos] = val & 0xFF
        out[pos + 1] = (val >> 8) & 0xFF
        pos += 2
    return bytes(out)


def encode_lvgl9_rgb565(img: Image.Image) -> bytes:
    """Pack a 320x240 RGB image into LVGL v9 RGB565 little-endian binary with 12-byte header."""
    return encode_lvgl9_rgb565_raw(fit_cover_4x3(img))


def encode_mouth_patch(img: Image.Image) -> bytes:
    """Crop the speaking mouth patch (64x40 at 128,180) so lip-sync avoids 153KB full-screen redraws."""
    rgb = fit_cover_4x3(img).crop(
        (MOUTH_PATCH_X, MOUTH_PATCH_Y, MOUTH_PATCH_X + MOUTH_PATCH_W, MOUTH_PATCH_Y + MOUTH_PATCH_H)
    )
    return encode_lvgl9_rgb565_raw(rgb)


def pack_skin(skin_dir: pathlib.Path, output_dir: pathlib.Path) -> list[pathlib.Path]:
    if not skin_dir.is_dir():
        raise FileNotFoundError(f"Skin directory not found: {skin_dir}")
    output_dir.mkdir(parents=True, exist_ok=True)

    # Remove stale face_*.bin from any previous skin before packing
    for old in output_dir.glob("face_*.bin"):
        old.unlink()

    written: list[pathlib.Path] = []
    for name in ALL_FACES:
        src = find_face_file(skin_dir, name)
        if src is None:
            if name in REQUIRED_FACES:
                raise FileNotFoundError(f"Missing required skin frame: {skin_dir / name}.(png|jpg)")
            continue
        with Image.open(src) as img:
            blob = encode_lvgl9_rgb565(img)
            mouth_blob = encode_mouth_patch(img) if name == "speaking" else None
        dst = output_dir / f"face_{name}.bin"
        dst.write_bytes(blob)
        written.append(dst)
        print(f"[pack_avatar_skin] {src.name} -> {dst.name} ({len(blob)} bytes)")
        if mouth_blob is not None:
            mouth_dst = output_dir / "face_mouth_open.bin"
            mouth_dst.write_bytes(mouth_blob)
            written.append(mouth_dst)
            print(f"[pack_avatar_skin] {src.name} (mouth crop) -> {mouth_dst.name} ({len(mouth_blob)} bytes)")

    total_kb = sum(p.stat().st_size for p in written) / 1024
    print(f"[pack_avatar_skin] Packed {len(written)} asset(s), total {total_kb:.1f} KB")
    return written


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack StackChan custom skin images to LVGL v9 RGB565 .bin")
    parser.add_argument("--skin", default="catgirl", help="Skin folder name under skins/ (default: catgirl)")
    parser.add_argument("--skins-root", default="skins", help="Root directory containing skins/")
    parser.add_argument(
        "--output",
        required=True,
        help="Target assets_bin directory (e.g. upstream/firmware/main/assets/assets_bin)",
    )
    args = parser.parse_args()

    skin_dir = pathlib.Path(args.skins_root) / args.skin
    output_dir = pathlib.Path(args.output)
    pack_skin(skin_dir, output_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
