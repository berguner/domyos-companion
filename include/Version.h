#pragma once
// Firmware version: `git describe` at build time (tools/version.py).
#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

inline const char* firmwareVersion() { return FW_VERSION; }
