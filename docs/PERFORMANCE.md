# Performance
Native C/Win32, single EXE (~209KB), no runtime. Device scans and
mouse operations run on background threads; UI paints double-buffered
GDI only on change. Default scan every 60s (30/60/120/300 selectable).
No background services. The Performance section shows measured working
set from Windows; no zero-impact claim is made. Wine preview idle
memory is measured in TESTING.md.
