#!/usr/bin/env bash
# Build the Echo Plus 2nd gen (lidar) kernel.
#
#   ./build.sh [--out DIR] [--jobs N] [--toolchain DIR] [--test-ramdisk CPIO]
#
# Config: lineage_donut_defconfig + arch/arm64/configs/lidar.fragment.
# --test-ramdisk adds lidar-ramdisk-test.fragment and builds the given cpio
# into the kernel (CONFIG_INITRAMFS_SOURCE), for one-off BootROM test boots.
#
# Output in OUT/dist: Image.gz, modules/*.ko, config, System.map,
# kernel.release and SHA256SUMS.
set -euo pipefail
export LC_ALL=C

ROOT=$(cd "$(dirname "$0")" && pwd)
OUT=$ROOT/out
JOBS=$(nproc)
TOOLCHAIN=${TOOLCHAIN:-}
TEST_RAMDISK=

# Android's prebuilt GCC 4.9 (the 20150123 build the stock kernel used),
# pinned to an exact commit of LineageOS's copy.
TC_REPO=https://github.com/LineageOS/android_prebuilts_gcc_linux-x86_aarch64_aarch64-linux-android-4.9.git
TC_COMMIT=be79a1c2ee1ff7a110b653a682c236979539acd2

while [ $# -gt 0 ]; do
	case $1 in
	--out) OUT=$(realpath -m "$2"); shift 2 ;;
	--jobs) JOBS=$2; shift 2 ;;
	--toolchain) TOOLCHAIN=$(realpath "$2"); shift 2 ;;
	--test-ramdisk) TEST_RAMDISK=$(realpath "$2"); shift 2 ;;
	-h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
	*) echo "unknown option: $1" >&2; exit 2 ;;
	esac
done

if [ -z "$TOOLCHAIN" ]; then
	TOOLCHAIN=$ROOT/.toolchain/aarch64-linux-android-4.9
	if [ "$(git -C "$TOOLCHAIN" rev-parse HEAD 2>/dev/null)" != "$TC_COMMIT" ]; then
		echo "Fetching toolchain $TC_COMMIT"
		rm -rf "$TOOLCHAIN"
		mkdir -p "$TOOLCHAIN"
		git -C "$TOOLCHAIN" init -q
		git -C "$TOOLCHAIN" fetch -q --depth 1 "$TC_REPO" "$TC_COMMIT"
		git -C "$TOOLCHAIN" checkout -q FETCH_HEAD
	fi
fi
CROSS=$TOOLCHAIN/bin/aarch64-linux-android-
[ -x "${CROSS}gcc" ] || { echo "no ${CROSS}gcc" >&2; exit 1; }

# Reproducible build stamps: from the commit, not the build host.
export KBUILD_BUILD_USER=build KBUILD_BUILD_HOST=lidar
export KBUILD_BUILD_TIMESTAMP="$(git -C "$ROOT" log -1 --format=%cd --date=rfc2822 2>/dev/null || date -R)"

K() {
	make -C "$ROOT" O="$OUT" ARCH=arm64 CROSS_COMPILE="$CROSS" \
		HOSTCFLAGS="-DOPENSSL_ENGINE_STUBS -fcommon" "$@"
}

mkdir -p "$OUT"
FRAGMENTS=("$ROOT/arch/arm64/configs/lidar.fragment")
if [ -n "$TEST_RAMDISK" ]; then
	[ -f "$TEST_RAMDISK" ] || { echo "no $TEST_RAMDISK" >&2; exit 1; }
	FRAGMENTS+=("$ROOT/arch/arm64/configs/lidar-ramdisk-test.fragment")
fi
(cd "$ROOT" && ARCH=arm64 scripts/kconfig/merge_config.sh -O "$OUT" -m \
	arch/arm64/configs/lineage_donut_defconfig "${FRAGMENTS[@]}" >/dev/null)
if [ -n "$TEST_RAMDISK" ]; then
	"$ROOT/scripts/config" --file "$OUT/.config" --set-str INITRAMFS_SOURCE "$TEST_RAMDISK"
fi
K -s olddefconfig

# Every fragment line must survive olddefconfig, or a dependency is missing.
for f in "${FRAGMENTS[@]}"; do
	grep -E '^CONFIG_[A-Z0-9_]+=' "$f" | while read -r line; do
		grep -qxF "$line" "$OUT/.config" || { echo "config lost: $line ($f)" >&2; exit 1; }
	done
done

K -j"$JOBS" Image.gz modules

DIST=$OUT/dist
rm -rf "$DIST"
mkdir -p "$DIST/modules"
cp "$OUT/arch/arm64/boot/Image.gz" "$OUT/System.map" "$DIST/"
cp "$OUT/.config" "$DIST/config"
cp "$OUT/include/config/kernel.release" "$DIST/kernel.release"
find "$OUT" -path "$DIST" -prune -o -name '*.ko' -print | while read -r ko; do
	cp "$ko" "$DIST/modules/"
	"${CROSS}strip" --strip-debug "$DIST/modules/$(basename "$ko")"
done
(cd "$DIST" && find . -type f ! -name SHA256SUMS | sort | sed 's|^\./||' |
	xargs sha256sum > SHA256SUMS)
echo "Built $(cat "$DIST/kernel.release") in $DIST"
ls "$DIST" "$DIST/modules"
