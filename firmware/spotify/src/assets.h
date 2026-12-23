/*
 * Assets for Spotify Controller ESP32-S3
 * 
 * This file contains image assets (logo, icons) for the display.
 * The images are stored as C arrays in RGB565 format.
 */

#ifndef ASSETS_H
#define ASSETS_H

#include <Arduino.h>

// High-res logo dimensions
#define TOASTER_HEIGHT 101
#define TOASTER_WIDTH 149
// Gear icon dimensions
#define GEAR_HEIGHT 74
#define GEAR_WIDTH 75
// Icon dimensions
#define ICON_SIZE 24

// External references to bitmap data (1-bit monochrome)
extern const unsigned char image_toaster_high_res_1_bits[] PROGMEM;
extern const unsigned char image_gear_high_res_bits[] PROGMEM;
// Legacy grayscale images
extern const unsigned char toaster[] PROGMEM;
extern const unsigned char gear[] PROGMEM;
extern const unsigned char small_gear[] PROGMEM;

#endif // ASSETS_H