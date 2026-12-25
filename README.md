# PicoBlatand

**Turn a Raspberry Pi Pico W into a native, plug-and-play USB Bluetooth 5.2 adapter for Linux and Windows.**

PicoBlatand is a lightweight, transparent USB Bluetooth HCI forwarder for the Raspberry Pi Pico W (RP2040 + Infineon CYW43439). Instead of emulating a virtual serial (CDC) port or relying on user-space daemons (`btattach`/`hciattach`) or third-party drivers, it implements the standard **USB Bluetooth HCI Transport Layer** (Class `0xE0`, Subclass `0x01`, Protocol `0x01`).

When plugged in, the host operating system recognizes the Pico W as a real USB Bluetooth controller and takes full native control of the radio (pairing, L2CAP, SDP, GATT, HID, RFCOMM, etc.), while the RP2040 simply forwards raw HCI commands, events, and ACL data between USB and the CYW43439 chip.

---

## OS & Hardware Compatibility

| Platform | Native Driver Stack | Setup Required | Status |
| :--- | :--- | :--- | :--- |
| **Linux** | `btusb.ko` + BlueZ (`hci0`) | Plug & play (no extra software) | Supported |
| **Windows 10 / 11** | Inbox `bth.inf` (`BTHUSB.SYS` + `BTHPORT.SYS`) | Plug & play (*Generic Bluetooth Adapter*) | Supported |

* **Supported Board:** Raspberry Pi Pico W (RP2040 + CYW43439, Bluetooth 5.2 BR/EDR + BLE).
* **Single Firmware:** One `.uf2` image works natively on both Linux and Windows with zero reconfiguration.
* **Best For:** Game controllers (DualShock 4, DualSense, Xbox, Switch Pro, GameSir, Wiimotes), mice, keyboards, BLE sensors, and SPP/serial links.

---

## Project Structure

* `main.c`: Dual-core transparent HCI forwarder connecting the CYW43439 radio and TinyUSB via thread-safe FIFO rings.
* `bth_device.c` / `bth_device.h`: TinyUSB Bluetooth HCI device class driver (Interface 0 control/interrupt/bulk endpoints, Interface 1 SCO alternate settings, `SET_INTERFACE`/`GET_INTERFACE`, automatic ZLP framing, and USB reset hooks).
* `usb_descriptors.c` / `usb_descriptors.h`: Standard USB Class `0xE0:01:01` descriptors (Primary HCI Interface 0 + Isochronous SCO Interface 1 Alt Settings 0..5) compatible with both Linux `btusb` and Windows `BTHUSB.SYS`.
* `tusb_config.h`: TinyUSB configuration for RP2040 buffers, endpoints, and SCO alternate setting count.
* `btstack_config.h`: Minimum configuration required by the Pico SDK to initialize the CYW43439 controller firmware.
* `CMakeLists.txt`: CMake build configuration for the Pico SDK.

---

## Architecture and Implementation

* **Core 1 (Exclusive CYW43439 Radio Bridge):** Sole owner of the shared SPI bus to the CYW43439 chip through `cyw43_bluetooth_hci_write()` and `cyw43_bluetooth_hci_read()`. Drains outbound TX queues (prioritizing HCI Commands over ACL Data) and polls inbound HCI Events and ACL Data into critical-section-guarded FIFO rings, eliminating cross-core SPI contention.
* **Core 0 (USB Controller):** Runs TinyUSB and the Bluetooth HCI class driver across standard USB Bluetooth HCI interfaces:
  * **Interface 0 (Primary Controller):**
    * **Endpoint 0 (Control):** Receives HCI commands (`HCI_COMMAND_PKT`, `bmRequestType` `0x20`/`0x21`) and standard interface control requests (`SET_INTERFACE` / `GET_INTERFACE`).
    * **Endpoint `0x81` (Interrupt IN, 64 bytes):** Transmits HCI events (`HCI_EVENT_PKT`) with automatic Zero-Length Packet (ZLP) termination on packet-size multiples.
    * **Endpoint `0x02` (Bulk OUT, 64 bytes):** Receives and reassembles outbound ACL data (`HCI_ACL_PKT`).
    * **Endpoint `0x82` (Bulk IN, 64 bytes):** Transmits inbound ACL data (`HCI_ACL_PKT`) with automatic ZLP termination.
  * **Interface 1 (Isochronous SCO):** Exposes standard Alternate Settings 0..5 (`0, 9, 17, 25, 33, 49` bytes on endpoints `0x03`/`0x83`) required by the Bluetooth Core Specification (Vol 4, Part B) and Windows `BTHUSB.SYS`. Alternate Setting 0 uses `wMaxPacketSize = 0` so no RP2040 USB DPRAM or bus bandwidth is consumed when idle.
* **Clean USB Reset Recovery:** On USB bus reset or unmount, all TX/RX FIFO queues and partial ACL reassembly state are flushed so re-enumeration starts cleanly on both Windows and Linux.
* **Buffer Alignment:** All buffers passed to CYW43 low-level functions are 4-byte aligned (`__attribute__((aligned(4)))`) to avoid DMA bus access faults (`CYBT_ERR_BADARG`).

---

## Technical Specifications and Limitations

### Bluetooth Specification
The CYW43439 controller runs proprietary Cypress/Infineon ROM/patch firmware loaded by the Pico SDK at boot and reports compliance with **Bluetooth Core Specification 5.2**, supporting both BR/EDR (Classic Bluetooth) and BLE (Bluetooth Low Energy, including LE 2M PHY).

### Bandwidth and Throughput
* **Over-the-Air Physical Rate:** Up to 2–3 Mbps raw in BR/EDR (2-DH5, 3-DH5 modulation) and 1–2 Mbps in BLE (LE 1M / LE 2M PHY).
* **Internal SPI Bus:** Operates at approximately 33 MHz half-duplex between the RP2040 and CYW43439.
* **USB Interface:** Full-Speed USB 2.0 (12 Mbps signaling rate, ~8–9 Mbps effective payload throughput).

### Audio and Isochronous Limitations
* **SCO / eSCO Voice Audio:** Interface 1 is exposed with spec-compliant alternate settings (0..5) for native Windows `BTHUSB.SYS` and Linux `btusb` enumeration, but live SCO voice audio streaming (HSP/HFP microphone) is not bridged over SPI.
* **A2DP Stereo Streaming:** A2DP audio packets travel over standard ACL links (L2CAP). While host audio stacks can negotiate an A2DP connection, continuous streaming may experience buffer underruns due to SPI bridge overhead and buffer sizing. This adapter is not intended for low-latency or high-fidelity audio playback.

---

## Flashing Instructions

1. Download the latest `PicoBlatand-vX.Y.Z.uf2` from the [Releases](https://github.com/reyhe66243/PicoBlatand/releases) page.
2. Hold down the white **BOOTSEL** button on the Raspberry Pi Pico W.
3. Plug the USB cable into your PC while holding BOOTSEL, then release the button.
4. A removable drive named `RPI-RP2` will appear.
5. Copy the `.uf2` file to the `RPI-RP2` drive:
   * **Linux:** `cp PicoBlatand-v1.1.0.uf2 /run/media/$USER/RPI-RP2/`
   * **Windows:** Drag and drop `PicoBlatand-v1.1.0.uf2` onto the `RPI-RP2` drive in File Explorer.
6. The board will reboot automatically and appear as a native USB Bluetooth adapter.

---

## Verification on Windows (10 / 11)

1. Plug the flashed Pico W into a USB port.
2. Open **Device Manager** (`Win + X` -> *Device Manager*) and expand **Bluetooth**.
3. The adapter should appear automatically as **Generic Bluetooth Adapter** using the inbox Microsoft driver (`bth.inf` / `BTHUSB.SYS`) with no errors, alongside both Classic (`Microsoft Bluetooth Enumerator`) and BLE (`Microsoft Bluetooth LE Enumerator`) stacks.
4. Open **Settings -> Bluetooth & devices** to pair and connect controllers, keyboards, mice, or BLE devices natively.

> **Upgrading from v1.0.0 on Windows:** If you previously connected v1.0.0 and Windows cached an error state, right-click the old device in Device Manager, select **Uninstall device**, and reconnect the Pico W.

---

## Verification on Linux

### 1. Kernel Detection
Check `dmesg` to verify `btusb` detects the controller:
```bash
sudo dmesg | tail -n 25
```
Expected output:
```text
usb 1-1: new full-speed USB device number ... using xhci_hcd
usb 1-1: New USB device found, idVendor=2e8a, idProduct=000b, bcdDevice= 2.00
usb 1-1: New USB device strings: Mfr=1, Product=2, SerialNumber=3
usb 1-1: Product: PicoBlatand Bluetooth Adapter
usb 1-1: Manufacturer: Raspberry Pi
Bluetooth: Core ver 2.22
Bluetooth: Generic Bluetooth USB device found
Bluetooth: hci0: read local version complete
Bluetooth: hci0: Primary controller ...
```

### 2. Adapter Status
```bash
bluetoothctl list
sudo btmgmt info
hciconfig -a
```

### 3. Pairing Devices with `bluetoothctl`
```bash
bluetoothctl
[bluetooth]# power on
[bluetooth]# default-agent
[bluetooth]# scan on
# Put your controller or peripheral in pairing mode
[bluetooth]# pair XX:XX:XX:XX:XX:XX
[bluetooth]# connect XX:XX:XX:XX:XX:XX
[bluetooth]# trust XX:XX:XX:XX:XX:XX
```

Linux will automatically load the required kernel driver (e.g. `hid-generic`, `hid-sony`, `hid-nintendo`).

---

## Building from Source

### Prerequisites

Debian / Ubuntu:
```bash
sudo apt-get update
sudo apt-get install -y cmake gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib build-essential git
```

Arch Linux / Manjaro:
```bash
sudo pacman -S cmake arm-none-eabi-gcc arm-none-eabi-newlib base-devel git
```

### Build Steps

1. Clone the Pico SDK if not already available:
   ```bash
   git clone --recurse-submodules https://github.com/raspberrypi/pico-sdk.git
   export PICO_SDK_PATH="$(pwd)/pico-sdk"
   ```

2. Generate build files and compile:
   ```bash
   mkdir build
   cd build
   cmake -DPICO_BOARD=pico_w ..
   make -j$(nproc)
   ```

3. The generated `PicoBlatand.uf2` binary will be located in the `build/` directory.

---

## Changelog

See [CHANGELOG.md](CHANGELOG.md) for the full release history.

## License

This project is licensed under the GNU General Public License v3.0 (GPL-3.0). See [LICENSE](LICENSE) for details.
