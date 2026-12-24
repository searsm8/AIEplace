---
title: "ffmpeg in WSL for MP4s, and white backgrounds in Pillow GIFs"
author: Msears
date: 2026-12-24
---

## Decided
- ffmpeg 4.2.2 (libx264) is now in WSL through `pip install --user --no-deps imageio-ffmpeg`; get its path with imageio_ffmpeg.get_ffmpeg_exe(). This replaces the "no ffmpeg" line in the 2026-12-24 iteration-animation learning.
- Encode an MP4 from the rendered frames, not from the GIF: 0.55 MB against 9.3 MB at 1080p.

## Tried and ruled out
- Changing the GIF palette before Pillow's quantize: the background stayed (252,252,252). Set that palette entry to white on the converted frames instead.

## Watch out
- `ffmpeg` is not on the PATH, only inside the Python package.
