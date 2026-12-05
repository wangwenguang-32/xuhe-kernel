#!/bin/bash
# Update the boot partition; root=/dev/sda2 is configured in arch/boot/grub.cfg.
set -euo pipefail

SCRIPT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
IMG_FILE=${IMG_FILE:-"$SCRIPT_DIR/disk.img"}
MOUNT_DIR="$SCRIPT_DIR/hdc"
PARTITION_NUM=${PARTITION_NUM:-1}
KERNEL_FILE="$SCRIPT_DIR/kernel.bin"
GRUB_CONFIG="$SCRIPT_DIR/arch/boot/grub.cfg"
LOOP_DEV=""
mounted=0

if [[ $EUID -ne 0 ]]; then
    echo "Run this script with sudo."
    exit 1
fi
if [[ ! "$PARTITION_NUM" =~ ^[1-4]$ ]]; then
    echo "PARTITION_NUM must select an MBR primary boot partition (1-4)."
    exit 1
fi
for input in "$IMG_FILE" "$KERNEL_FILE" "$GRUB_CONFIG"; do
    if [[ ! -f "$input" ]]; then
        echo "Missing file: $input"
        exit 1
    fi
done
if mountpoint -q -- "$MOUNT_DIR"; then
    echo "Mount directory is already in use: $MOUNT_DIR"
    exit 1
fi

cleanup() {
    task_status=$?
    trap - EXIT
    if ((mounted)); then
        if ! umount -- "$MOUNT_DIR"; then
            echo "Unmount failed; leaving loop device attached: $LOOP_DEV" >&2
            exit 1
        fi
    fi
    if [[ -n "$LOOP_DEV" ]]; then
        if ! losetup -d -- "$LOOP_DEV"; then
            echo "Detach failed: $LOOP_DEV" >&2
            exit 1
        fi
    fi
    exit "$task_status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

mkdir -p -- "$MOUNT_DIR"
LOOP_DEV=$(losetup --find --show --partscan -- "$IMG_FILE")
PART_DEV="${LOOP_DEV}p${PARTITION_NUM}"
if [[ ! -b "$PART_DEV" ]]; then
    echo "Boot partition not found: $PART_DEV"
    exit 1
fi
mount -- "$PART_DEV" "$MOUNT_DIR"
mounted=1
mkdir -p -- "$MOUNT_DIR/boot/grub"
install -m 0644 -- "$KERNEL_FILE" "$MOUNT_DIR/boot/kernel.bin"
install -m 0644 -- "$GRUB_CONFIG" "$MOUNT_DIR/boot/grub/grub.cfg"
sync
umount -- "$MOUNT_DIR"
mounted=0
losetup -d -- "$LOOP_DEV"
LOOP_DEV=""
echo "Updated kernel and GRUB configuration on boot partition $PARTITION_NUM."
