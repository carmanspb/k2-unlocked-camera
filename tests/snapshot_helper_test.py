#!/usr/bin/env python3
"""Check native JPEG conversion directly, without the service's FFmpeg fallback."""
import pathlib
import struct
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
    if pathlib.Path(sys.argv[1]).name.endswith("-hw"):
        server = subprocess.Popen([sys.argv[1], "--server"], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            for count, expected_jpeg in ((15, True), (14, False), (15, True)):
                server.stdin.write(struct.pack("=III", len(encoded), count, 1) + encoded)
                server.stdin.flush()
                length = struct.unpack("=I", server.stdout.read(4))[0]
                image = server.stdout.read(length)
                assert bool(length) == expected_jpeg
                if expected_jpeg:
                    assert image.startswith(b"\xff\xd8") and image.endswith(b"\xff\xd9")
        finally:
            server.terminate()
            server.wait(timeout=5)
    wrong_count = subprocess.run([sys.argv[1], "14"], input=encoded,
                                 capture_output=True, timeout=20)
    assert wrong_count.returncode != 0 and not wrong_count.stdout

    sources = []
    for width, height in ((1280, 720), (1920, 1080)):
        source = pathlib.Path(folder) / f"{width}x{height}.h264"
        subprocess.run([
            "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
            "-f", "lavfi", "-i", f"testsrc2=size={width}x{height}:rate=15",
            "-frames:v", "15", "-c:v", "libx264", "-preset", "ultrafast",
            "-tune", "zerolatency", "-profile:v", "baseline", "-pix_fmt", "yuv420p",
            "-x264-params", "aud=1:repeat-headers=1:slices=4:keyint=15",
            "-f", "h264", str(source)
        ], check=True, timeout=20)
        sources.append(source.read_bytes())
        image = subprocess.run([sys.argv[1], "15", "ai"], input=source.read_bytes(),
                               capture_output=True, timeout=20, check=True).stdout
        assert image.startswith(b"\xff\xd8") and image.endswith(b"\xff\xd9")
        dimensions = subprocess.run([
            "ffprobe", "-v", "error", "-f", "mjpeg", "-show_entries",
            "stream=width,height", "-of", "csv=p=0", "pipe:0"
        ], input=image, capture_output=True, timeout=20, check=True).stdout.strip()
        assert dimensions == b"640,360", (width, height, dimensions)
        if pathlib.Path(sys.argv[1]).name.endswith("-hw"):
            nv12 = subprocess.run([sys.argv[1], "15", "nv12"], input=source.read_bytes(),
                                  capture_output=True, timeout=20, check=True).stdout
            assert len(nv12) == 640 * 360 * 3 // 2

    if pathlib.Path(sys.argv[1]).name.endswith("-hw"):
        server = subprocess.Popen([sys.argv[1], "--server"], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            for index, clip in enumerate((*sources, *reversed(sources))):
                mode = (0, 2, 3, 1)[index]
                server.stdin.write(struct.pack("=III", len(clip), 15, mode) + clip)
                server.stdin.flush()
                length = struct.unpack("=I", server.stdout.read(4))[0]
                image = server.stdout.read(length)
                if mode in (2, 3):
                    assert length == 640 * 360 * 3 // 2
                else:
                    dimensions = subprocess.run([
                        "ffprobe", "-v", "error", "-f", "mjpeg", "-show_entries",
                        "stream=width,height", "-of", "csv=p=0", "pipe:0"
                    ], input=image, capture_output=True, timeout=20, check=True).stdout.strip()
                    assert dimensions == (b"640,360" if mode == 1 else
                                          (b"1280,720" if index == 0 else b"1920,1080")), dimensions
                if mode == 3:
                    jpeg_length = struct.unpack("=I", server.stdout.read(4))[0]
                    jpeg = server.stdout.read(jpeg_length)
                    dimensions = subprocess.run([
                        "ffprobe", "-v", "error", "-f", "mjpeg", "-show_entries",
                        "stream=width,height", "-of", "csv=p=0", "pipe:0"
                    ], input=jpeg, capture_output=True, timeout=20, check=True).stdout.strip()
                    assert dimensions == b"1920,1080", dimensions
        finally:
            server.terminate()
            server.wait(timeout=5)

    for color, lower, upper in (("black", 0, 20), ("white", 230, 255)):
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
        ai_jpeg = subprocess.run([sys.argv[1], "1", "ai"], input=clip.read_bytes(),
                                 capture_output=True, timeout=20, check=True).stdout
        ai_pixels = subprocess.run([
            "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error",
            "-f", "mjpeg", "-i", "pipe:0", "-frames:v", "1",
            "-pix_fmt", "gray", "-f", "rawvideo", "pipe:1"
        ], input=ai_jpeg, capture_output=True, timeout=20, check=True).stdout
        assert len(ai_pixels) == 640 * 360
        assert lower <= ai_pixels[180 * 640 + 320] <= upper, color
