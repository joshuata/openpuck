# PlatformIO allows one src_dir per project, but this repo holds two sketches
# (OpenPuck, ReversePuckFirmware). Each env names its own in custom_src_dir.
Import("env")  # noqa: F821

src = env.GetProjectOption("custom_src_dir", "")  # noqa: F821
if src:
    env.Replace(PROJECT_SRC_DIR="$PROJECT_DIR/" + src)  # noqa: F821
