# Device support (honest levels)

Level 1 detection/monitoring, Level 2 control read, Level 3 write-verified.
"Needs hardware test" means the protocol is documented and implemented,
but not yet confirmed on a physical device by the developer. The app says
so on the device card itself.

## Level 3 — write-verified control
- Razer wireless (Viper/DeathAdder/Basilisk/Cobra families): battery,
  charging, DPI, onboard stages, polling, idle sleep, low-power
  threshold. Verified by write + read-back on developer hardware
  (Viper V3 Pro SE). Stage writing still needs a final on-device
  confirmation. Close Synapse while editing.

## Level 2 — battery + DPI (needs hardware test)
- Logitech HID++: battery (0x1004/0x1000/0x1001), DPI (0x2201).

## Level 1 — battery read (needs hardware test)
- SteelSeries Aerox/Prime battery query.
- Compx family v1 + v2 (Pulsar/VXE/ATK/LAMZU/VGN/Redragon/Ajazz/
  Attack Shark/Zaopin/MCHOSE/AULA/Dareu/Corsair Sabre v2 and other
  3554/25A7-OEM receivers): battery + charging.
- Sinowealth family (Glorious Model O/D Wireless, LAMZU Maya X,
  WLmouse, G-Wolves and other FFFF-collection mice): battery + charging.
- HyperX Pulsefire Haste Wireless (03F0:028E/048E): battery + charging.
- Keychron / Lemokey mice (3434/362D, FFC1 collection): battery + charging.
- Endgame Gear XM2w 4K: battery.
- Standard HID battery (Battery Strength 0x06:0x20 / Battery System
  0x85) for mouse-like devices that expose it: percent only.
- Bluetooth mice: Windows PnP battery property when exposed.

## Level 1 — detection only (read-only, never written to)
- ~89 vendor IDs / ~70 brand names and 87 known model entries are
  recognized by name, including Attack Shark, AULA, Ajazz, Darmoshark,
  VXE, ATK, VGN, MCHOSE, Zaopin, Delux, Redragon, Fantech, Havit,
  Rapoo, Dareu, Machenike, Akko, MonsGeek, Epomaker, NuPhy, Keychron,
  Corsair, ASUS ROG, MSI, Finalmouse, Ninjutso, Zowie, Cooler Master,
  Roccat/Turtle Beach, GameSir, 8BitDo, Microsoft, Lenovo, Apple.
- Every other HID mouse: name/brand/VID:PID/connection/capabilities,
  read-only. "Copy device report" in Device Information produces a
  report that helps add support later.
- Lighting: no verified write protocol yet; RGB presence is reported
  honestly and no blind commands are sent.

Unknown devices never receive writes. No firmware flashing, no game
injection, no anti-cheat bypass.
