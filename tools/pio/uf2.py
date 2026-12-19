# Emit a drag-and-drop .uf2 next to the .hex. The Adafruit core ships
# uf2conv.py but neither its Arduino recipe nor the PlatformIO builder runs it.
import os

Import("env")  # noqa: F821

# nRF52840 UF2 family id (boards.txt: feather52840.build.uf2_family).
FAMILY = "0xADA52840"

if env.GetProjectOption("custom_uf2", "no") == "yes":  # noqa: F821
    platform = env.PioPlatform()  # noqa: F821
    uf2conv = os.path.join(
        platform.get_package_dir("framework-arduinoadafruitnrf52"),
        "tools", "uf2conv", "uf2conv.py")
    hex_path = "$BUILD_DIR/${PROGNAME}.hex"
    uf2 = env.Command(  # noqa: F821
        "$BUILD_DIR/${PROGNAME}.uf2", hex_path,
        env.VerboseAction(  # noqa: F821
            '"$PYTHONEXE" "%s" -f %s -c -o $TARGET $SOURCE' % (uf2conv, FAMILY),
            "Building $TARGET"))
    env.Depends("buildprog", uf2)  # noqa: F821
