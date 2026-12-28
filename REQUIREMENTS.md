- Board: ESP-32
- Enable: BLE, TCP stack for a WS application, ADC port for microphone input

# BLE WiFi provisioning


### Boot flow
1. If credentials are saved, wait 3 s for a BOOT press (hold 300 ms), then try WiFi 3 times.
2. Start BLE provisioning if nothing is saved, all tries fail, or BOOT was pressed.
3. Once WiFi has an IPv4 address, shut Bluetooth down and leave the loop. The main thread then
   only reconnects WiFi after a drop. Audio must run in its own thread.
- If saved credentials failed at boot, they are retried every 60 s while no phone is connected.
- New credentials replace the saved ones only after they connect.
- Holding BOOT during reset enters the ROM bootloader, so it must be pressed after reset.

### GATT protocol
UUID: `5d56xxxx-f2a3-4b60-9645-c6794235f426`. Firmware and web page must match.
- `0001` service
- `0002` SSID, write, 1-32 bytes
- `0003` password, write, 8-63 bytes, empty or unwritten for an open network
- `0004` command, write, text `1` or byte 0x01 to connect
- `0005` status, read/notify, text: `Waiting for WiFi`, `Connecting`, `Connected`,
  `Wrong password`, `Network not found`, `Connection failed` (max 20 bytes)
