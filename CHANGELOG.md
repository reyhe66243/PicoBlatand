# Changelog

All notable changes to PicoBlatand are documented in this file.

## [v1.1.0] - 2026-12-25

### Added
- **Native Windows 10 / 11 support** via the inbox Microsoft USB Bluetooth stack (`bth.inf` / `BTHUSB.SYS` + `BTHPORT.SYS`) as a plug-and-play *Generic Bluetooth Adapter* (Classic BR/EDR + BLE), using the same single `.uf2` binary as Linux.
- **USB Interface 1 (Isochronous SCO)** descriptors with standard Bluetooth Core Spec Vol 4 Part B Alternate Settings 0..5 (`0, 9, 17, 25, 33, 49` bytes on endpoints `0x03`/`0x83`), with zero DPRAM/bandwidth usage on idle Alt 0.
- Standard `SET_INTERFACE` and `GET_INTERFACE` control transfer handling in `bth_device.c` plus support for both `0x20` (device) and `0x21` (interface) class HCI command requests.
- Automatic **Zero-Length Packet (ZLP)** framing on Interrupt IN (HCI Events) and Bulk IN (ACL Data) endpoints when packet lengths are exact multiples of `wMaxPacketSize`.
- GitHub Actions workflow (`.github/workflows/build-and-release.yml`) for automated firmware builds and tagged UF2 releases with SHA-256 checksums.

### Changed
- Refactored `main.c` so **Core 1 exclusively owns the CYW43439 SPI bus** (both TX and RX) using separate critical-section-guarded command and ACL FIFO rings, prioritizing HCI Commands over ACL Data and eliminating cross-core SPI contention.
- Added USB ready gating (`tud_bt_is_ready()`) and full TX/RX queue + ACL reassembly cleanup on USB bus reset/unmount (`tud_bt_reset_cb` / `tud_umount_cb`).
- Bumped `bcdDevice` to `0x0200` and fixed Bulk endpoint `bInterval` to `0` per USB 2.0 Full-Speed spec.
- Updated `README.md` with OS compatibility overview, architecture updates, and Windows/Linux verification instructions.

## [v1.0.0] - 2026-09-10

### Added
- Initial release of PicoBlatand native USB Bluetooth HCI adapter firmware for Raspberry Pi Pico W on Linux (`btusb.ko` / BlueZ).
