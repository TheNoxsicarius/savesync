---
name: Hardware report (it did / didn't work on my console)
about: Reports from real hardware, working or not, are the most useful thing you can send.
title: "[hardware] "
labels: hardware
---

**Which part?** (Switch 1 app / module / overlay / Switch 2 app / plugin / Linux Eden / Linux Steam / Android / hub)

**Console and software**
- Console: (Switch 1 model, or Switch 2)
- Custom firmware: (Atmosphere version / kaiHEN release)
- SaveSync version or commit:

**What happened**
Exactly what you did and what you saw. Copy any on-screen message or result code (like `0x7D402`) exactly.

**Did the games' saves look right afterwards?**

**Logs** (remove your token!)
- `/switch/savesync/sysmodule.log` (module or plugin)
- `journalctl --user -u savesync-eden` or `-u savesync-steam` (Linux)
- The hub's console output around the time it happened
