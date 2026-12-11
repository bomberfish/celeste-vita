# LiveArea assets

## THESE MUST BE 8-BIT INDEXED PNGs

The Vita's installer rejects a VPK whose LiveArea images are not palette PNGs,
with **`0x8010113D`**. Nothing about the error names the format, and the images
look perfectly fine on a desktop, so this is worth writing down: a first attempt
here shipped 8-bit RGBA (`colortype 6`) produced by macOS `sips`, and every
install failed with that code.

What the system wants is `colortype 3`, depth <= 8.

## Regenerating them

Sources are Celeste's own artwork, from a local install:

```sh
S="$HOME/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources"

magick "$S/Celeste-icon.png"                  -resize 128x128! -colors 256 PNG8:icon0.png
magick "$S/Content/Graphics/SplashScreen.png" -resize 840x500! -colors 256 PNG8:livearea/contents/bg.png
magick "$S/Content/Graphics/SplashScreen.png" -resize 280x158! -colors 256 PNG8:livearea/contents/startup.png
```

`PNG8:` is what forces the indexed format; `-colors 256` builds the palette.
`sips` cannot produce indexed PNGs at all, which is how the first attempt went
wrong. The `!` on `-resize` suppresses aspect-ratio preservation, which is wanted
here because the system draws these at exactly these dimensions.

## Checking before you ship

```sh
python3 - <<'PY'
import struct, glob
for f in glob.glob('**/*.png', recursive=True):
    w,h,bd,ct = struct.unpack_from('>IIBB', open(f,'rb').read(), 16)
    print(f, f'{w}x{h}', 'depth', bd, 'colortype', ct, 'OK' if ct==3 else 'WRONG -- will fail 0x8010113D')
PY
```

## Sizes

| file | size |
|---|---|
| `icon0.png` | 128x128 |
| `livearea/contents/bg.png` | 840x500 |
| `livearea/contents/startup.png` | 280x158 |
