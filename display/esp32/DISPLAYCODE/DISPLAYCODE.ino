// ARION display v8.3.1 (ESP32-S3 CrowPanel 3.5"): v8.2 + GRAPHS: bigger lanes, TinyML 2 s prediction, freeze + scrub, gear markers, hold a slot = clear.
// All firmware lives in arion_display.h (keep it, fonts_saira.h, fonts_theme.h, shiftlight.h and boot_assets.h in this folder).
// The code is in a header on purpose: the Arduino IDE auto-generates function prototypes only for .ino files and
// can place them above our type declarations ("'GlyphRef' has not been declared"). A header is compiled as-is.
//
// Tools menu (REQUIRED): Board "ESP32S3 Dev Module", Flash Size "16MB (128Mb)", PSRAM "OPI PSRAM",
// Partition Scheme "16M Flash (3MB APP/9.9MB FATFS)". USB CDC On Boot: either.
#include "arion_display.h"
