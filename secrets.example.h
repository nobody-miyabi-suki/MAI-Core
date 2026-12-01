// Copy this file to secrets.h and fill it in. secrets.h is ignored by git.
#pragma once

#define WIFI_SSID     "your-wifi-name"
#define WIFI_PASSWORD "your-wifi-password"

// MAI Core's own hotspot (password needs 8+ characters, otherwise it is open)
#define AP_SSID       "MAI-Core"
#define AP_PASSWORD   "choose-a-password"

// Optional: when set, changing things (upload, delete, play, restart...)
// through the web API needs this token. The dashboard asks for it once.
#define MAI_API_TOKEN ""
