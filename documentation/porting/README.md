# Porting documentation

Design studies and plans for running Momentum on non-Flipper hardware.

| Target | Documents | Status |
| --- | --- | --- |
| LilyGo T-Embed CC1101 Plus (ESP32-S3) | [`t-embed-cc1101-plus/`](t-embed-cc1101-plus/README.md) | Phase 3: desktop, menus, settings and asset packs run on the board, no radios yet, [`ports/t-embed-cc1101-plus/`](../../ports/t-embed-cc1101-plus/README.md) |

Each target folder contains:

- a hardware dossier with a verified pin map and open questions;
- a case study of an existing firmware that supports the board;
- a port plan with architecture, HAL mapping, phases, testing, and risks;
- a reference list with pinned repository revisions.
