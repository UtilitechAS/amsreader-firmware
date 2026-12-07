"""Fail the build when firmware.bin is larger than custom_max_app_size.

PlatformIO checks the image against the app partition of the table the
build is linked with. Devices in the field may still have smaller app
partitions than that, and an image that does not fit cannot be installed
over the air on them. Set custom_max_app_size in an env to the smallest
app partition the release must still reach.
"""
Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

import os

limit_option = env.GetProjectOption("custom_max_app_size", "")  # noqa: F821


def check_app_size(source, target, env):
    path = str(target[0])
    size = os.path.getsize(path)
    limit = int(limit_option, 0)
    if size > limit:
        print("Error: %s is %d bytes, %d over custom_max_app_size (%d)."
              % (os.path.basename(path), size, size - limit, limit))
        env.Exit(1)
    print("App size %d bytes, %d below custom_max_app_size (%d)." % (size, limit - size, limit))


if limit_option:
    env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", check_app_size)  # noqa: F821
