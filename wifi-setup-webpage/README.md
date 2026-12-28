## GATT protocol
UUID: `5d56xxxx-f2a3-4b60-9645-c6794235f426`. Firmware and web page must match.
- `0001` service
- `0002` SSID, write, 1-32 bytes
- `0003` password, write, 8-63 bytes, empty or unwritten for an open network
- `0004` command, write, text `1` or byte 0x01 to connect
- `0005` status, read/notify, text: `Waiting for WiFi`, `Connecting`, `Connected`,
  `Wrong password`, `Network not found`, `Connection failed` (max 20 bytes)

## Browser support
Use Chrome on Android. Tested by hand on 2026-12-28:
- **Chrome on Android**: works as far as tested. The IoT device appears in the device picker. Sending
  credentials has not been recorded as tested yet.
- **Brave on Android**: does not work. "Choose device" and all inputs stay disabled, although nRF Connect
  lists the device on the same setup. Likely cause, not confirmed: Brave does not expose the Web Bluetooth
  API (`navigator.bluetooth`), so the page disables itself on load.
