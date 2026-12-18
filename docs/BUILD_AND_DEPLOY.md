# Build And Deploy

These instructions cover firmware builds for macOS, Linux, and Windows, plus static hosting of the WebUSB app through GitHub Pages.

## 1. Prerequisites

Hardware:

- nRF52840 board supported by the Adafruit nRF52 Arduino core
- USB cable
- Steam Controller 2 controller

Software:

- [mise](https://mise.jdx.dev), which installs PlatformIO and runs the build tasks
- Chrome or Edge for the WebUSB app

## 2. Install the tools

Install [mise](https://mise.jdx.dev/getting-started.html), then from the
repository root:

```bash
mise install    # PlatformIO and clang-format, versions pinned in mise.toml
mise tasks      # lists every build / flash / check task
```

Without mise, `pipx install platformio==6.1.19` and call `pio` directly; the
tasks in [`mise.toml`](../mise.toml) show the commands.

## 3. Install the board core

Nothing to do: the first build downloads the platform pinned in
`platformio.ini` (`nordicnrf52`), the Adafruit nRF52 core 1.7.0, its toolchain
and `adafruit-nrfutil` into `~/.platformio`.

## 4. Build the firmware

From the repository root:

```bash
mise run build          # same as: pio run -e feather
```

Every build setting lives in [`platformio.ini`](../platformio.ini), so nothing
needs passing on the command line. The USB values the firmware depends on:

- `CFG_TUD_HID=6` — Steam mode exposes four HID interfaces (the Adafruit nRF core defaults to 2); one extra for mouse and one for WebUSB brings the total to 6.
- `CFG_TUD_TASK_QUEUE_SZ=512` — a deeper TinyUSB device event queue; the default of 16 can deadlock the firmware's loop under heavy USB traffic and trip the watchdog.
- `CFG_TUD_VENDOR_TX_BUFSIZE=256` — the WebUSB status blob (~118 B) must fit the vendor TX FIFO in one write; the default 64 is too small and the panel (which drops frames rather than block the loop) would send nothing — a blank dashboard.

It also sets three linker wrappers (`tud_vendor_control_xfer_cb`,
`tud_descriptor_string_cb`, `usbd_control_xfer_cb`), which route vendor control
requests, preserve the full 178-byte Xbox security string, and validate actual
EP0 OUT transfer lengths respectively. Compile-time checks guard the USB
defines; nothing guards the wrappers, so keep all three if you edit the env.

Outputs land in `build/pio/<env>/`: `firmware.hex`, the serial DFU package
`firmware.zip`, and for UF2-bootloader boards `firmware.uf2`.

| env | Target |
|---|---|
| `feather` (default) | Adafruit Feather nRF52840 and the Pro Micro / SuperMini / nice!nano clones |
| `xiao` | Seeed XIAO nRF52840 / Sense (§4b) |
| `raytac` | Raytac MDBT50Q-CX-40 (§4a) |
| `feather_recovery` | one-time factory-reset image (§6) |
| `xiao_recovery` | the same for the XIAO |
| `reversepuck` | ReversePuck controller dongle |
| `sniffer` | RF sniffer, see [`puck_sniffer/README.md`](../puck_sniffer/README.md) |

```bash
mise run build xiao                                   # another env
mise run build-all                                    # every env
PLATFORMIO_BUILD_FLAGS="-DOPK_LOG=1" mise run build   # add your own defines
```

### Xbox 360 build and validation status

The default `adafruit:nrf52:feather52840` build passed with **Adafruit nRF52 core
1.7.0**. The Xbox 360 firmware has **not been flashed or tested on a console**;
stock-console support remains experimental and awaiting validation. It runs
retail authentication in software on the existing nRF52840 OpenPuck, with no
donor controller or added hardware.

From the repository root, the non-hardware checks are:

```bash
mise run test
python3 tools/test-xinput.py --check-fixtures
mise run check
mise run build
```

Native tests require Python 3, C11/C++17 compilers, and OpenSSL for independent
fixture regeneration. These are **synthetic fixtures, not console captures**;
passing tests and a firmware build do not prove physical USB operation or stock
console compatibility. See [../tests/xinput/README.md](../tests/xinput/README.md)
for harness limits and [XBOX360.md](XBOX360.md) for the physical test checklist.

Before distributing firmware, retain the libxsm3 **LGPL-2.1-or-later**, ExCrypt
**BSD-3-Clause**, and descriptor **MIT** notices and license texts. Static
firmware redistribution must also satisfy applicable LGPL source/relinking
requirements, not just include a license notice. See
[../OpenPuck/src/libxsm3/NOTICE.md](../OpenPuck/src/libxsm3/NOTICE.md),
[../OpenPuck/src/libxsm3/LICENSE.txt](../OpenPuck/src/libxsm3/LICENSE.txt), and
[XBOX360.md](XBOX360.md#licensing-and-redistribution).

### 4a. Raytac MDBT50Q-CX-40

Retail listings may shorten MDBT50Q-CX-40 to `MDBT50Q-CX`. This target is only
for the nRF52840 model with 1 MB flash and 256 KB RAM, not the CX-33.

The build borrows PlatformIO's `raytac_mdbt50q_rx` board (Adafruit's
`mdbt50qrx` profile) for its nRF52840, S140, and linker settings.
CX-40 GPIO differences remain in OpenPuck.

#### Prerequisites

Download [nRF Util](https://www.nordicsemi.com/Products/Development-tools/nRF-Util)
and put it in your path.

```bash
mkdir -p ~/.local/bin
install -m 755 ~/Downloads/nrfutil ~/.local/bin/nrfutil
export PATH="$HOME/.local/bin:$PATH"

# Install the DFU packaging and flashing commands.
nrfutil --version
nrfutil install nrf5sdk-tools
nrfutil install device
```

#### First-time S140 provisioning

OpenPuck requires S140 6.1.1 (`0xB6`). Download and extract Nordic's
[nRF5 SDK](https://www.nordicsemi.com/Products/Development-software/nRF5-SDK) v15.3.0,
then provision its SoftDevice before installing OpenPuck for the first time:

```bash
# Hold the dongle button while inserting it; release when the LED fades.
SDK=/path/to/nRF5_SDK
mise run raytac:provision-softdevice \
  "$SDK/components/softdevice/s140/hex/s140_nrf52_6.1.1_softdevice.hex"

# Unplug the dongle and re-enter Open DFU before installing the application.
```

Provisioning is separate from routine builds and updates.

#### Build and flash

```bash
# Build and create a Nordic Secure DFU application package.
./gen_version.sh   # recommended: embeds version (when tagged) + git hash provenance
mise run build raytac
mise run raytac:package

# Enter physical Open DFU mode, then flash the package.
mise run raytac:flash

# For later updates, this runs all three commands above.
mise run raytac:deploy
```

The build also emits `build/pio/raytac/firmware.zip` in Adafruit's older
DFU v0.5 format; ignore it. `mise run raytac:package` creates
`build/pio/raytac/OpenPuck-mdbt50q-cx-40.zip`, the Secure DFU package used by
the factory Open DFU bootloader. These targets do not replace that bootloader,
and `mise run flash` / `pio run -t upload` refuse or fail on this board.

The relevant flash layout is:

- S140 and the MBR occupy the region below the application.
- OpenPuck starts at `0x26000` and must end before `0xED000`.
- InternalFS occupies `0xED000` through `0xF3FFF`.
- The factory bootloader occupies `0xF4000` through `0xFFFFF`.

The populated active-low blue LED is P0.08. OpenPuck reserves it for the
existing remote-wake diagnostic rather than connection or pairing state.
The WebUSB firmware updater (§5b), its serial/UF2 DFU buttons, and the debug
full-board wipe all target the Adafruit bootloader and are rejected by this
build; use the physical Open DFU workflow above instead. The panel's factory
erase (§6, filesystem-only) and the serial `ERASE-ALL` console command work
normally.

### 4b. Seeed XIAO nRF52840 / XIAO nRF52840 Sense

The XIAO keeps its factory Adafruit UF2 bootloader, so drag-and-drop, the
panel's UF2 DFU button and the WebUSB updater all work. That bootloader ships
with S140 7.3.0 instead of 6.1.1, which moves the application start from
`0x26000` to `0x27000`. The build therefore uses the Feather profile with
[`boards/nrf52840_s140_v7.ld`](../boards/nrf52840_s140_v7.ld); see the
`xiao` env in [`platformio.ini`](../platformio.ini) and
[`OpenPuck/board_xiao.h`](../OpenPuck/board_xiao.h).

```bash
mise run build xiao                              # -> build/pio/xiao/firmware.uf2
mise run flash -e xiao /dev/cu.usbmodem1101      # or drag the .uf2 onto XIAO-SENSE / XIAO-BOOT
```

Double-tap the RST pad to enter the bootloader. **Only flash XIAO images onto
a XIAO**, in either direction: a standard build lands one page off and will
not boot (double-tap RST and drag the right `.uf2` to recover).

The WebUSB updater handles this itself. Firmware reports its board in the
status blob (v23), so the releases list offers the
`OpenPuck-<ver>-xiao-standard.uf2` / `-xiao-factory-reset.uf2` assets on a
XIAO, and the panel refuses any image whose start address doesn't match the
connected puck. XIAO builds from before status v23 don't report a board and
are treated as standard: drag-and-drop one current XIAO `.uf2` first.

Pin assignments (header label → nRF pin):

| Function | XIAO pin |
|---|---|
| Remote-wake LED | onboard RGB, blue channel (P0.06, active low) |
| PS5 MAX3421E INT / CS / SCK / MOSI / MISO | D0 / D1 / D2 / D3 / D4 |
| ColdBoot power switch (`OPK_PWR_SWITCH=1`) | D5 |

The Pro Micro defaults are not usable on the XIAO: P0.20/P0.22/P0.24 drive its
onboard QSPI flash and P0.17 is the charger status line.

## 5. Upload the firmware

The quickest path is the mise tasks. The serial port is a **required argument** (find it with `pio device list`):

```bash
mise run flash /dev/cu.usbmodem1101          # upload the most recent build to that port
mise run deploy /dev/cu.usbmodem1101         # build + flash in one step
mise run flash -e xiao /dev/cu.usbmodem1101  # another env
```

Use the port for your OS: macOS `/dev/cu.usbmodem*`, Linux `/dev/ttyACM0`, Windows `COM5`.
Without mise: `pio run -e feather -t upload --upload-port COM5`.

> **DFU note:** in puck (Steam/Lizard) mode the firmware drops the CDC serial port to free a USB endpoint, so the uploader can't auto-reset the board into its bootloader. If the upload can't connect, put the board in DFU mode first by **double-tapping RST**, then `mise run flash <bootloader-port>` (re-check `pio device list` — the port can change in DFU mode). The drag-and-drop UF2 path in §5b also works.

Xbox 360 mode also has no CDC serial port, and deliberately omits WebUSB and wake
HID. For configuration or WebUSB updates, connect to a PC and hold all four back
buttons (**L4 + R4 + L5 + R5**) plus **A** to return to Steam mode. Afterward,
**back-4 + X** returns to Xbox by default (X can be reassigned; A is fixed).
Physical DFU remains the recovery path if no paired controller is available.

## 5b. Upload via UF2 drag-and-drop

If the board has the **Adafruit nRF52 UF2 bootloader** (common on Pro Micro nRF52840 boards), you can upload by dragging the compiled `.uf2` file onto the board's mass-storage volume:

1. **Double-tap the RST button**. The board mounts as a **UF2BOOT** / **NRF52BOOT** drive.
2. Copy `build/pio/<env>/firmware.uf2` (e.g. `build/pio/feather/firmware.uf2`) onto the drive. The board auto-ejects and reboots with the new firmware.

### Flashing from the WebUSB panel (no tools, no drag-and-drop)

In Xbox 360 mode, first return to Steam mode with **back-4 + A** on a PC; the
Xbox USB layout has no configuration/update interface.

A board already running OpenPuck (status protocol v15+) can be updated entirely from the
[WebUSB configurator](https://joshuata.github.io/openpuck/)'s **Firmware update** tab: drag-and-drop a
`.uf2` (or click to browse), or pick a version from the built-in **releases list** — each release offers the
standard build or, via its checkbox, the `-factory-reset` build (wipes settings + pairing once on first
boot). Each entry shows the release's GitHub notes under a collapsible **release notes** toggle and, when
the release is marked as a pre-release on GitHub, a **pre-release** badge (un-marking it on GitHub removes
the badge on the next list refresh; pre-releases are never suggested by the "update available" notice). A blocking modal shows download/transfer/verify/apply progress and reports the old → new build once
the puck reconnects. Under the hood the panel extracts the app image from the `.uf2` and streams it over the
normal WebUSB connection into spare flash high in the app region (~15 s; the running firmware keeps working);
the firmware CRC32-verifies what landed and commits a one-page "apply on reboot" record; a final automatic
reboot copies staged→app from RAM (~5 s dark) and comes back up on the new firmware. See
`libraries/FwUpdate/src/fw_update.h` for the design.

> **Release downloads / the `firmware` branch:** GitHub's release-asset CDN sends no CORS headers, so the
> browser cannot fetch release assets directly. The release workflow therefore mirrors every OpenPuck `.uf2`
> onto the orphan **`firmware`** branch, and the panel downloads from
> `raw.githubusercontent.com/joshuata/openpuck/firmware/<asset>` (which is CORS-clean). If a release is
> missing from the mirror, the panel falls back to opening the asset in a new tab for manual drag-and-drop.

> **Release notes and the pre-release flag are owned by GitHub, not the workflow:** the release job uploads
> its artifacts onto an existing release (`gh release upload --clobber`) and only authors a title/body when
> it creates the release itself from a bare tag push. Notes written in the GitHub UI, a custom release
> title, and the pre-release checkbox therefore survive the artifact build that follows publishing.

Failure safety: **nothing is armed until the staged image verifies in flash**, so a disconnect, error, or
power cut during the transfer leaves the current firmware untouched. The apply step erases the app's vector
page first and rewrites it last (first word dead-last), so even a power cut mid-apply leaves the board
"app-less" — the resident UF2 bootloader then keeps it as the UF2BOOT drive for drag-and-drop recovery. A
half-flashed, crash-looping state is not reachable.

## 6. Factory reset (erase persistent storage)

Re-flashing firmware does **not** erase the board's internal LittleFS. The paired-controller bond (`bonds.bin`) and every saved setting (`cfg.bin`: USB mode, chord assignments, back-paddle map, mouse sensitivity) survive a fresh build and upload. To bring a board up in a truly clean state — a new unit, a hand-me-down with a stale bond, or a corrupted config — wipe the filesystem with one of:

- **Recovery build (`-DOPK_FACTORY_RESET=1`):** a firmware that wipes all persistent storage **once, on the first boot after flashing**, then behaves like a normal build that persists settings. Use it to recover a board from a bad config/bond without a console or panel:

  ```bash
  ./gen_version.sh   # recommended: embeds version (when tagged) + git hash provenance
  mise run build feather_recovery
  ```

  (`feather_recovery` is the `feather` env plus `-DOPK_FACTORY_RESET=1`; the usual USB flags are still baked in.)

  It is **not** a wipe-every-boot image: after the one-time reset it stamps a tag file with the build's git hash, so subsequent boots skip the wipe and persist normally. Flashing this same image again won't re-wipe (the tag matches); flashing a **different** build (different git hash) re-triggers the one-time reset. For an on-demand wipe at any time, use the WebUSB button or serial `ERASE-ALL` below. Re-pair the controller after a reset.
- **WebUSB panel (a mode exposing WebUSB):** open the panel (§8), and in the maintenance card click **⚠ Factory erase**. Confirm the two warning dialogs and type `ERASE` when prompted. The board reformats its filesystem and reboots to factory defaults. From Xbox 360 mode, first return to Steam with **back-4 + A**.
- **Serial console (CDC):** connect to the board's serial port at 115200 baud and send the line `ERASE-ALL` (exact, all caps). Same effect: reformat + reboot.

Both reformat the entire internal filesystem (`cfg.bin` + `bonds.bin` and anything else), so the action is irreversible and the controller must be **re-paired afterwards** (see §7).

Note on the serial method: puck (Steam/Lizard) mode drops the CDC console by default to free a USB endpoint for the wake-mouse interface, so the serial port may not be present in that mode. Either arm the one-shot debug CDC first (panel debug-CDC toggle / `D` console command, which keeps the console for the next boot), or use the WebUSB **Factory erase** button in Steam mode. Xbox 360 mode exposes neither CDC nor WebUSB.

## 7. Pair and verify

1. Flash the board.
2. Plug it into the host.
3. In Steam mode it enumerates as a puck-compatible device.
4. Pair the controller to one of the bond slots.
5. Verify that the slot returns `0xB4 = 0x02` when connected.

## 8. Run the WebUSB app locally

WebUSB requires a secure context. `http://localhost` qualifies.

### macOS / Linux

```bash
cd docs
python3 -m http.server 8008
```

Open:

```text
http://localhost:8008
```

### Windows

```powershell
cd docs
py -m http.server 8008
```

Open:

```text
http://localhost:8008
```

## 9. Known operational details

- Chrome or Edge is required for WebUSB.
- The board re-enumerates on USB mode switches.
- Poll interval tuning in the WebUSB app is session-only by design.
- Bonds persist in the board's internal filesystem.
