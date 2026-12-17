# Echo Plus 2nd gen (lidar) kernel

Linux 4.4.22 for the Amazon Echo Plus 2nd gen (codename `lidar`, MediaTek
MT8167B), for a LineageOS port. This repository builds the kernel only; the
LineageOS build downloads a released kernel from here instead of building it.

Based on [jxlarrea/android_kernel_amazon_mt8167](https://github.com/jxlarrea/android_kernel_amazon_mt8167)
(Amazon's Fire OS 6.5.7.1 kernel source for the Echo Dot 3rd gen, `donut`,
which shares the SoC), with the lidar hardware added on top.

## Hardware status

Each item was checked on a real Echo Plus 2nd gen, booting this kernel once
from BootROM (the Echo's own boot slot is never changed).

| Part | Status |
|---|---|
| Boot, USB adb, 4 CPUs, cpufreq | Works |
| Speaker (TLV320AIC3204 + amp) | Works, 48 kHz and 44.1 kHz |
| 3.5 mm line out | Works; plug detected on the `h2w` switch |
| 7 microphones (4 x TLV320AIC3101, TDM) | Work |
| Buttons (Vol+, Vol-, Action, mute) | Work (`gpio-keys`, `gpio-privacy`) |
| Zigbee radio (EFR32, `ttyMT2`) | Works; reset and boot-select lines as rfkill |
| Wi-Fi (MT7668, SDIO) | Scans 2.4 and 5 GHz, connects WPA2, DHCP |
| Bluetooth (MT7668) | `/dev/stpbt` for Android's stack; kernel stack built in |
| Light sensor (TSL2540) | Works, IIO with lux and auto gain |
| Light ring (IS31FL3236), temperature sensors (TMP108 x2, TMP112) | Drivers bind; not exercised yet |
| MCP4631 potentiometer | Probes; raw values read back empty |
| `zigbee_pti` (radio packet trace) | Not built; source not released, not needed |

## Changes from the donut kernel

- `arch/arm64/configs/lidar.fragment`: the lidar config on top of
  `lineage_donut_defconfig` (rfkill-gpio, IIO, MCP4531, TLV320AIC31XX, the
  lidar sound card, TSL2540, the kernel Bluetooth stack).
- `arch/arm64/configs/lidar-ramdisk-test.fragment`: test boots only. Always
  runs the built-in initramfs and keeps SELinux permissive. Not for a normal
  build.
- `sound/soc/mediatek/mt8167/lidar.c`: the lidar sound card machine driver.
  Amazon's is not in any source release; this one is rebuilt from donut's and
  from what the stock lidar kernel does. ADC3101 TDM capture, I2S playback to
  the AIC3204 with MCLK = 512 x fs, `Ext_Speaker_Amp_Switch` (amp enable) and
  `Audio_DacMux_Setting` (1 speaker, 0 line out).
- `sound/soc/codecs/tlv320aic32x4.c`: re-unmute the amp on the codec's MFP pin
  on the next stream, and clock dividers for MCLK = 512 x fs from 8 to
  44.1 kHz.
- `drivers/iio/light/tsl2540.c`: a new ams TSL2540 driver. Amazon's driver is
  not in its source releases; the register map is from the ams datasheet and
  Zephyr's driver.
- `net/rfkill/rfkill-gpio.c`: probe from Amazon's device-tree nodes, so the
  Zigbee reset and SWD clock lines register.
- `security/selinux`: a test-only option to stay permissive.
- A fix for `gpio-privacy` read errors.

## Building

```bash
./build.sh
```

The first run fetches Android's prebuilt GCC 4.9 (`aarch64-linux-android-4.9`,
the build the stock kernel used) into `.toolchain/`, pinned to one commit.
Host tools: `make`, `gcc`, `bc`, `bison`, `flex`, `libssl-dev`, `cpio`, `git`.

Options:

- `--out DIR`: build directory (default `out`)
- `--jobs N`: parallel jobs (default: all CPUs)
- `--toolchain DIR`: use an existing `aarch64-linux-android-4.9` checkout
- `--test-ramdisk CPIO`: build a test-boot kernel with this ramdisk inside it
  (adds `lidar-ramdisk-test.fragment`)

Output in `out/dist`: `Image.gz`, `modules/*.ko`, `config`, `System.map`,
`kernel.release` and `SHA256SUMS`. The build time and host in the kernel
come from the commit, not the build machine. Builds are not byte-identical
across machines: the kernel embeds source paths, and GCC 4.9 cannot remap
them. The build stops if any line of a config fragment does not survive
`olddefconfig`.

## Releases

The **Build kernel** workflow runs only when asked:

- from the Actions tab (**Run workflow**): builds and keeps the output as a
  workflow artifact;
- by pushing a tag like `v0.1.0`: builds and publishes a release with
  `Image.gz`, `modules.tar.gz`, `config`, `System.map`, `kernel.release` and
  `SHA256SUMS`. This is what the LineageOS build downloads.

## Not in this repository

- **Device tree.** There is no lidar device-tree source. The boot image
  carries Amazon's device trees appended to `Image.gz`, taken from the
  device's own boot image when the OS image is packed.
- **Wi-Fi, Bluetooth and Zigbee firmware.** These are Amazon's. The MT7668
  modules load their firmware from the vendor partition.

## Notes for the OS build

- Load `wlan_mt76x8_sdio_prealloc.ko`, then `wlan_mt76x8_sdio.ko`, then
  `btmtksdio.ko`, after the firmware path is available.
- Bluetooth: Android's stack talks to the MT7668 through `/dev/stpbt` (raw
  H4). There is no kernel `hci0` unless something bridges it to `/dev/vhci`.
- Zigbee: at boot, set the `zigbee_swclk` rfkill line high and pulse
  `zigbee_reset`; otherwise the radio stays in its bootloader.
- Line out: on `h2w` = 1, route to the codec's HP outputs, mute the amp with
  `MFP Gpio Mute`, and set `Audio_DacMux_Setting` to 0.
- Light sensor: IIO device `tsl2540`, `in_illuminance_input` in lux.

## License

GPL-2.0, as the Linux kernel (see `COPYING`).
