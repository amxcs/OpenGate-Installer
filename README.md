# OpenGate Installer

[![Ko-fi](https://img.shields.io/badge/Ko--fi-amxcs-ff5e5b?logo=kofi&logoColor=white)](https://ko-fi.com/amxcs)

PlayStation 2 Homebrew installer for **OpenGate** (`OPENGATE` + `wLaunchELF v4.80 R3Z`) with Clean Factory PS2 Format and Card Verification.

## Compatibility

- **PS2 BIOS:** v2.20 and v2.30 (tested on `SCPH-77004` v2.20 and `SCPH-90004` v2.30)
- **Slots:** Supported in both **MC0 (Slot 1)** and **MC1 (Slot 2)**
- **OpenGate Install:** 8 / 16 / 32 / 64 / 128 MB PS2 Memory Cards with raw ECC write support (16 or 32 pages/block)
- **Clean Format & Verify:** 8 / 16 / 32 / 64 / 128 MB Sony & 3rd-party Memory Cards

## Features

1. **Clean Factory PS2 Format** — restores factory PS2 filesystem preserving bad-block table.
2. **Install OpenGate** — installs minimal OpenGate bootloader + `BOOT/BOOT.ELF` (`wLaunchELF v4.80 R3Z`), with non-destructive ECC compatibility check before writing.
3. **Verify Card & Installation** — checks geometry, MagicGate auth, filesystem/ECC, `BOOT/BOOT.ELF`, and OpenGate integrity.

If this helped your console, you can [buy me a coffee](https://ko-fi.com/amxcs).
