#!/usr/bin/env python3
"""Universal image converter for KOS27 Photo Viewer (PNG/JPG/GIF/WEBP/ICO/TIFF/TGA -> 24-bit BMP)."""
import sys

def main():
    if len(sys.argv) < 3:
        sys.exit(1)
    src, dst = sys.argv[1], sys.argv[2]
    try:
        from PIL import Image, ImageOps
    except ImportError:
        sys.exit(2)
    try:
        im = ImageOps.exif_transpose(Image.open(src))
        if getattr(im, "is_animated", False):
            im.seek(0)
        if im.mode in ("RGBA", "LA", "P"):
            bg = Image.new("RGBA", im.size, (24, 28, 36, 255))
            rgba = im.convert("RGBA")
            bg.alpha_composite(rgba)
            im = bg.convert("RGB")
        else:
            im = im.convert("RGB")
        if im.width > 1600 or im.height > 1600:
            im.thumbnail((1600, 1600))
        im.save(dst, format="BMP")
        print(f"OK|{im.width}x{im.height}")
    except Exception as e:
        print(f"ERR|{e}")
        sys.exit(1)

if __name__ == "__main__":
    main()
