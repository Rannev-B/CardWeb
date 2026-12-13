# CardWeb 0.1.0

A first bootable interface prototype for the M5Stack Cardputer-Adv (ESP32-S3).

This version tests the display and keyboard only. It does **not** load web pages yet.
Wi-Fi, HTTP/HTTPS, HTML parsing and rendering are planned for later versions.

## Build firmware in GitHub Actions

1. Open the repository's **Actions** tab.
2. Select **Build CardWeb firmware** and wait for the run to finish.
3. Open the successful run and download the **CardWeb-firmware** artifact.

The artifact includes `CardWeb-merged.bin`, a merged image intended to be flashed at offset `0x0`,
as well as the individual build images for debugging.

## Flashing

For a first flash, use an ESP32-S3-compatible flasher and select `CardWeb-merged.bin` at offset `0x0`.
The merged image combines the bootloader, partition table, boot_app0 and application image from the same build.
Do not flash `firmware.bin` by itself at offset `0x0`.

## Hardware

M5Stack Cardputer / Cardputer-Adv, ESP32-S3.
