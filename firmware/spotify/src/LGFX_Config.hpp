#pragma once

#define LGFX_USE_V1

#include <LovyanGFX.hpp>

// LovyanGFX Configuration for PlayDeck Spotify Controller
// ESP32-S3 with ST7789VI 240x320 SPI Display

class LGFX : public lgfx::LGFX_Device
{
  // ST7789 Panel instance
  lgfx::Panel_ST7789 _panel_instance;

  // SPI Bus instance
  lgfx::Bus_SPI _bus_instance;

  // Backlight control instance
  lgfx::Light_PWM _light_instance;

public:
  LGFX(void)
  {
    { // SPI Bus configuration
      auto cfg = _bus_instance.config();

      cfg.spi_host = SPI3_HOST;        // Using SPI3_HOST for ESP32-S3
      cfg.spi_mode = 0;                // SPI mode 0
      cfg.freq_write = 80000000;       // 80MHz for writing
      cfg.freq_read  = 16000000;       // 16MHz for reading
      cfg.spi_3wire  = true;           // Use MOSI for receiving
      cfg.use_lock   = true;           // Use transaction lock
      cfg.dma_channel = SPI_DMA_CH_AUTO; // Auto DMA channel selection
      
      // SPI Pin assignments from your hardware
      cfg.pin_sclk = 12;               // SPI Clock
      cfg.pin_mosi = 11;               // SPI MOSI
      cfg.pin_miso = 13;               // SPI MISO
      cfg.pin_dc   = 14;               // Data/Command pin

      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }

    { // Display panel configuration
      auto cfg = _panel_instance.config();

      cfg.pin_cs           =    10;    // Chip Select
      cfg.pin_rst          =    15;    // Reset
      cfg.pin_busy         =    -1;    // Not used

      cfg.panel_width      =   240;    // Physical width
      cfg.panel_height     =   320;    // Physical height
      cfg.offset_x         =     0;    // X offset
      cfg.offset_y         =     0;    // Y offset
      cfg.offset_rotation  =     0;    // Rotation offset
      cfg.dummy_read_pixel =     8;    // Dummy read bits for pixel
      cfg.dummy_read_bits  =     1;    // Dummy read bits for other data
      cfg.readable         =  true;    // Data read capable
      cfg.invert           = false;    // Display inversion
      cfg.rgb_order        = false;    // RGB order
      cfg.dlen_16bit       = false;    // 16-bit data length
      cfg.bus_shared       =  true;    // Shared bus with SD card/other devices

      _panel_instance.config(cfg);
    }

    // Backlight configuration
    { 
      auto cfg = _light_instance.config();

      cfg.pin_bl = 36;                 // Backlight pin (PCB v3)
      cfg.invert = false;              // Not inverted (N-channel MOSFET)
      cfg.freq   = 12000;              // PWM frequency
      cfg.pwm_channel = 7;             // PWM channel

      _light_instance.config(cfg);
      _panel_instance.setLight(&_light_instance);
    }

    setPanel(&_panel_instance);
  }
};
