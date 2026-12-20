# ARION display (ESP32-S3 CrowPanel 3.5")

`esp32/` is the dashboard firmware, v8.3.1 (2026-12-20). It adds three things to the GRAPHS page: bigger graphs,
a TinyML 2 s prediction, and freeze + scrub.

- To build in Arduino IDE 2.x, open `esp32/DISPLAYCODE/DISPLAYCODE.ino`. Use board "ESP32S3 Dev Module",
  Flash 16MB, PSRAM OPI, partition "16M Flash (3MB APP/9.9MB FATFS)", with LovyanGFX 1.3.1.
- The sources are in `esp32/src/*.inc`. Run `esp32/tools/assemble.sh` to regenerate `DISPLAYCODE/arion_display.h`.
- To retrain the predictor on SD logs: `python3 esp32/tools/tinyml/train.py logs/*.csv`. It writes
  `src/p3c_model.inc`. The shipped model is trained on the simulator only.
- The host preview and test harness is `esp32/host/run.sh`. It needs LovyanGFX built for LGFX_LINUX_FB.
- `esp32/NOTES.md` has the version history and the hardware notes.
