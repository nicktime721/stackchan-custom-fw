#!/usr/bin/env python3
"""Self-check tests for pack_avatar_skin.py."""

import pathlib
import struct
import tempfile
from PIL import Image
import pack_avatar_skin as packer


def test_rgb565_header_and_colors() -> None:
    # Pure red, green, blue top-left 3 pixels
    img = Image.new("RGB", (320, 240), (0, 0, 0))
    img.putpixel((0, 0), (255, 0, 0))
    img.putpixel((1, 0), (0, 255, 0))
    img.putpixel((2, 0), (0, 0, 255))

    blob = packer.encode_lvgl9_rgb565(img)
    assert len(blob) == 12 + 320 * 240 * 2, f"Unexpected size: {len(blob)}"

    magic, cf, flags, w, h, stride, reserved = struct.unpack("<BBHHHHH", blob[:12])
    assert (magic, cf, flags, w, h, stride, reserved) == (0x19, 0x12, 0, 320, 240, 640, 0)

    px0, px1, px2 = struct.unpack("<HHH", blob[12:18])
    assert px0 == 0xF800, f"Red mismatch: {hex(px0)}"
    assert px1 == 0x07E0, f"Green mismatch: {hex(px1)}"
    assert px2 == 0x001F, f"Blue mismatch: {hex(px2)}"


def test_pack_catgirl_skin() -> None:
    repo_root = pathlib.Path(__file__).resolve().parent.parent
    skin_dir = repo_root / "skins" / "catgirl"
    with tempfile.TemporaryDirectory() as tmp:
        out_dir = pathlib.Path(tmp)
        written = packer.pack_skin(skin_dir, out_dir)
        names = sorted(p.name for p in written)
        assert names == [
            "face_angry.bin",
            "face_blink.bin",
            "face_cool.bin",
            "face_happy.bin",
            "face_mouth_open.bin",
            "face_neutral.bin",
            "face_sad.bin",
            "face_speaking.bin",
            "face_thinking.bin",
            "face_wink.bin",
        ], f"Unexpected files: {names}"
        for p in written:
            if p.name == "face_mouth_open.bin":
                blob = p.read_bytes()
                assert len(blob) == 12 + 64 * 40 * 2
                magic, cf, flags, w, h, stride, reserved = struct.unpack("<BBHHHHH", blob[:12])
                assert (magic, cf, flags, w, h, stride, reserved) == (0x19, 0x12, 0, 64, 40, 128, 0)
            else:
                assert p.stat().st_size == 153612

    wake_ogg = repo_root / "overlay" / "firmware" / "main" / "assets" / "sfx" / "wake_cat.ogg"
    assert wake_ogg.is_file(), f"Missing wake SFX: {wake_ogg}"
    ogg_bytes = wake_ogg.read_bytes()
    assert ogg_bytes[:4] == b"OggS" and 1000 < len(ogg_bytes) < 32768, f"Invalid wake_cat.ogg: {len(ogg_bytes)}"


if __name__ == "__main__":
    test_rgb565_header_and_colors()
    test_pack_catgirl_skin()
    print("ALL pack_avatar_skin tests passed.")
