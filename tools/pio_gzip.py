# PlatformIO post-build step: writes firmware.bin.gz next to firmware.bin.
# Copy it to the SD card as TonyOS/update/tonyos.bin.gz (or attach it to a
# GitHub Release); it is about half the size of the .bin.
import gzip
import os

Import("env")  # noqa: F821 (provided by PlatformIO)


def compress(source, target, env):
    path = str(target[0])
    with open(path, "rb") as f:
        data = f.read()
    packed = gzip.compress(data, compresslevel=9, mtime=0)  # no time stamp: same input, same file
    with open(path + ".gz", "wb") as f:
        f.write(packed)
    print("firmware.bin.gz: %d -> %d bytes (%d%%)" % (len(data), len(packed), 100 * len(packed) // len(data)))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", compress)  # noqa: F821
