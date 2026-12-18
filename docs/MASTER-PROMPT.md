# NITE GEAR — Master Product Prompt (saved 2026-12-18)

Product: NITE GEAR, parent brand NITE, universal peripheral management,
initial target Windows 10/11, initial device: computer mouse.
Promise: "One application. Your mouse. Full control."

Principles: lightweight before feature-heavy; native performance;
simplicity; actual hardware control before fake UI; broad compatibility;
privacy by default; no forced accounts, ads, telemetry, subscriptions,
or unnecessary background services. Never pretend a feature works when
the hardware does not expose it. Useful even when partially supported.

Identity: bg #111318, sidebar #15181E, surface #1C2027, elevated
#252A32, borders #303640, text #ECEEE9 / #9BA2AC / #727A85, accent
#C5DC9B (hover #D5E7B7, dark #35452C), success #9BC878, warning
#E6B66A, error #DF7777, info #86AFCB. No excessive gradients, neon,
glow, glassmorphism, giant typography, decorative animation, fake 3D,
or generic AI dashboard look. Consistent spacing, subtle borders,
small meaningful line icons (one stroke width, never emoji), balanced
negative space, subtle hover, fast restrained transitions. Segoe UI.

Layout: sidebar Overview, Sensitivity, Buttons, Lighting, Performance,
Battery & Power, Profiles, Device Information, Settings. Top bar:
current page, connected device, connection status, device switching.
Content changes per section; do not dump every setting on Overview.

Overview: name, manufacturer, connection, status, model/identifier,
support status; DPI/polling/battery/firmware only when readable;
quick actions. Neutral mouse illustration for unknown devices; never
an incorrect manufacturer image.

Sensitivity: DPI/CPI, stages, stage switching, pointer speed,
Windows acceleration / Enhance Pointer Precision, polling, profiles.
Presets 400..6400 plus custom in supported range. Windows pointer
settings are labeled Windows settings, never confused with hardware DPI.

Buttons: visual layout, reassign supported buttons (left/right/middle/
back/forward, shortcuts, media, app shortcuts), macros with delay,
per-profile mappings, protect essential clicks, reset to default.
No game injection or memory manipulation.

Lighting: enable/disable, color/HEX, brightness, static/breathing/
cycle/rainbow/reactive when supported, with preview. Unsupported
devices get a clear explanation, not fake controls.

Performance: polling/report rate (125/250/500/1000, higher only when
supported), USB info, firmware options, power saving. No FPS promises,
no unsupported firmware mods, no stability risk.

Battery & Power: percent, charging, low (20%) and critical (10%)
configurable quiet notifications, wireless status, remaining-time only
with reliable data. Unavailable battery is explained.

Detection engine (separate from UI): USB VID/PID, HID usage page/usage,
interface ids, manufacturer/product strings, capabilities, connection
type. Multiple mice. Distinguish physical devices from logical HID
interfaces and composite/virtual devices. Compatibility levels:
1 Basic (detect/identify/connection/monitor), 2 Extended (DPI,
polling, buttons, lighting), 3 Advanced (full device-specific).
Never promise universal full hardware control.

Protocol system: modular adapters per manufacturer/family; detection,
HID comm, identification DB, adapter, capability discovery, config
service, monitoring, UI integration. Each adapter declares models,
identification, features, read/write ops, validation, safety, limits.
Official docs or verified reverse-engineered protocols only. No blind
undocumented HID writes, no firmware writes without verified recovery.
Unknown devices stay read-only.

Profiles: create/rename/duplicate/delete/export/import, optional
per-app assignment without constant process scanning, restore defaults.

Device database: local; manufacturer, model, VID/PID, capabilities,
adapter, compatibility, known issues, verification. Community
definitions signed/verified, reviewed, no executable payloads, no
auto-executed scripts, clear trust status.

Performance: minimal idle CPU/RAM, no constant polling, event-driven
where possible, native device notifications, suspend UI updates when
minimized, never interfere with gaming. Measure, do not claim zero.

Security: no injection, memory manipulation, game file modification,
anti-cheat bypass, kernel driver, hidden execution, unnecessary admin,
automatic firmware flashing, or unverified commands. User-mode APIs,
minimum permissions, no anti-cheat claims without testing.

Architecture: native stack, engine independent of UI, modular adapters,
local storage, no unnecessary dependencies. (Implemented here as
Native C/Win32 single EXE, continuing the tested WATTLY/NAQRA engine.)

Settings: startup, tray, start minimized, language, theme,
notifications, auto-detection, profile switching, background
monitoring, power alerts, telemetry off, no account/cloud, diagnostics,
export logs, reset, compatibility info.

UI quality: alignment, spacing, sizing, hierarchy, sidebar proportions,
resizing, hover/focus/disabled/loading/empty/error/disconnected/
unsupported states, meaningful short transitions. Every button does
its advertised action; no decorative controls.

Testing: identification, VID/PID parsing, multiple devices, disconnect/
reconnect, unknown devices, unsupported capabilities, protocol
validation, persistence, profile import/export, notification thresholds,
errors, permissions; mock HID for unit tests; real hardware separately;
record compatibility accurately.

Workflow: research, planning, build, verify, test, document, package.
No fake prototype called complete, no placeholder controls as real
features, no unverified compatibility claims, no ignored resource use,
no generic AI dashboard, no blind writes, no broken navigation, no
ignored accessibility, no skipped tests, no hidden limitations.
Capability-based UI adapts to the connected device.

Goal: trusted universal peripheral platform, mouse first; architecture
ready for keyboard/headset/controller later, not in the first release.
"Connect your mouse. Discover what it supports. Customize what you
need. Close the application. Get back to what matters."
NITE GEAR — Your device. Your control.
