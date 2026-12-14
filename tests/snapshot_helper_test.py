#!/usr/bin/env python3
"""Check native JPEG conversion directly, without the service's FFmpeg fallback."""
import pathlib
import subprocess
import sys
import tempfile


with tempfile.TemporaryDirectory(prefix="k2-snapshot-helper-") as folder:
    video = pathlib.Path(folder) / "source.h264"
    subprocess.run([
        "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
        "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=15",
        "-frames:v", "15", "-c:v", "libx264", "-preset", "ultrafast",
        "-tune", "zerolatency", "-profile:v", "baseline", "-pix_fmt", "yuv420p",
        "-x264-params", "aud=1:repeat-headers=1:slices=4:keyint=15",
        "-f", "h264", str(video)
    ], check=True, timeout=20)
    encoded = video.read_bytes()
    result = subprocess.run([sys.argv[1], "15"], input=encoded,
                            capture_output=True, timeout=20, check=True)
    assert result.stdout.startswith(b"\xff\xd8")
    assert result.stdout.endswith(b"\xff\xd9")
    wrong_count = subprocess.run([sys.argv[1], "14"], input=encoded,
                                 capture_output=True, timeout=20)
    assert wrong_count.returncode != 0 and not wrong_count.stdout

    for color, lower, upper in (("black", 0, 5), ("white", 250, 255)):
        clip = pathlib.Path(folder) / f"{color}.h264"
        subprocess.run([
            "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
            "-f", "lavfi", "-i", f"color=c={color}:size=64x64:rate=15",
            "-frames:v", "1", "-c:v", "libx264", "-preset", "ultrafast",
            "-pix_fmt", "yuv420p", "-f", "h264", str(clip)
        ], check=True, timeout=20)
        jpeg = subprocess.run([sys.argv[1], "1"], input=clip.read_bytes(),
                              capture_output=True, timeout=20, check=True).stdout
        pixels = subprocess.run([
            "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
            "-f", "mjpeg", "-i", "pipe:0", "-frames:v", "1",
            "-pix_fmt", "gray", "-f", "rawvideo", "pipe:1"
        ], input=jpeg, capture_output=True, timeout=20, check=True).stdout
        assert len(pixels) == 64 * 64
        assert lower <= pixels[32 * 64 + 32] <= upper, color
