# Testing
- Decoder unit tests: tests/test_decoders.c (SteelSeries, Compx
  checksum/battery, Endgame, Logitech) — pass.
- Build: MinGW-w64 cross-compile, warnings only from GetProcAddress
  casts (standard Win32 pattern).
- Wine run + screenshots: Arabic RTL and English LTR overview,
  sensitivity, buttons, settings in preview/ (sample data, clearly
  labeled preview; never shipped as real readings).
- Real hardware still needed: Razer stage writing final confirmation,
  Logitech/SteelSeries/Compx/Endgame battery on physical devices,
  button remap hook in games, tray balloons on Windows 11.
