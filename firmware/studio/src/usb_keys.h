// Shortcuts and media keys: the Playdeck acts as a USB keyboard.
#pragma once

void usbKeysBegin();
bool usbShortcut(const char* spec);  // "ctrl+shift+m". false: unknown
bool usbMedia(const char* name);     // "playpause", "next", ... false: unknown
