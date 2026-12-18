# Device support (honest levels)
Level 1 detection/monitoring, Level 2 control read, Level 3 write-verified.
- Razer wireless (Viper/DeathAdder/Basilisk/Cobra families): battery,
  charging, DPI, onboard stages, polling, idle sleep, low-power
  threshold. Verified on developer hardware (Viper V3 Pro SE).
  Stage writing still needs a final on-device confirmation.
- Logitech HID++: battery (0x1004/0x1000/0x1001), DPI (0x2201).
  Needs broader hardware tests.
- SteelSeries Aerox/Prime: battery query. Needs hardware tests.
- Compx family (Pulsar/VXE/ATK/LAMZU/VGN/Redragon/Ajazz/Attack Shark/
  Zaopin/Corsair Sabre v2): battery. Needs hardware tests.
- Endgame Gear XM2w 4K: battery. Needs hardware tests.
- Bluetooth mice: Windows PnP battery property when exposed.
- Every other HID mouse: name/brand/VID/PID/connection, read-only.
- Lighting: no verified write protocol yet; RGB presence is reported
  honestly and no blind commands are sent.
Unknown devices never receive writes.
