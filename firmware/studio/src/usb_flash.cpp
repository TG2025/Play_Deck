// The same file as in firmware/claude-deck/src: change both together.
// Lets esptool and browser flashers update the deck without the BOOT button.
//
// This firmware runs TinyUSB (serial + keyboard) under the same USB ids, 303A:1001, as
// the ESP32-S3's built-in USB serial/JTAG port. Flashing tools therefore use the reset
// sequence of the built-in port, which the Arduino core's TinyUSB serial port ignores.
// The wrappers below (--wrap in platformio.ini) make the deck behave like that port:
//   - the reset sequence restarts the chip into its ROM bootloader
//   - the serial number and interface order match the bootloader's, so the port keeps
//     its name on macOS and a flashing tool can reopen it after the restart
// The core's own ways into the bootloader (opening the port at 1200 baud) still work.

#include "usb_flash.h"
#include <esp32-hal-tinyusb.h>
#include <esp_mac.h>
#include <tusb.h>

extern "C" {

// The sequence, as (DTR, RTS): 0,0 for 100 ms; 1,0 for 100 ms; 1,1 briefly; 0,1.
// Checking the times keeps programs that just open or close the port from matching.
static const uint32_t HOLD_MIN_MS = 50, HOLD_MAX_MS = 1000, PASS_MAX_MS = 50;

// The restart drops the USB port, and the computer needs about 115 ms to notice. esptool
// reopens a port that drops during its reset sequence but gives up if it drops right
// after. So the first full sequence only arms the restart, and the start of esptool's
// next attempt (about a second later) triggers it. Tools that send the sequence once get
// the restart after ARMED_MS.
static const uint32_t ARMED_MS = 3000;
static const uint32_t DETACH_MS = 120;  // long enough for the computer to see the drop

static volatile bool armed = false;
static volatile uint32_t armedAt = 0;

static void enterBootloader() {
  armed = false;
  tud_disconnect();
  delay(DETACH_MS);
  usb_persist_restart(RESTART_BOOTLOADER);
}

static void onLines(bool dtr, bool rts) {
  enum : uint8_t { NONE = 0, RTS_ON = 1, DTR_ON = 2, BOTH = 3 };
  static uint8_t lines = NONE, step = 0;
  static uint32_t since = 0;

  uint8_t next = (dtr ? DTR_ON : 0) | (rts ? RTS_ON : 0);
  if (next == lines) return;
  uint32_t now = millis(), held = now - since;
  bool heldOk = held >= HOLD_MIN_MS && held <= HOLD_MAX_MS;
  if (lines == NONE && next == DTR_ON && held >= HOLD_MIN_MS) {
    step = 1;
    if (armed) enterBootloader();
  } else if (step == 1 && next == BOTH && heldOk) {
    step = 2;
  } else if ((step == 2 && next == RTS_ON && held <= PASS_MAX_MS) ||
             (step == 1 && next == RTS_ON && heldOk)) {  // both lines changed at once
    step = 0;
    armedAt = now;
    armed = true;
  } else {
    step = 0;
  }
  lines = next;
  since = now;
}

// TinyUSB's handler for control requests to the serial port
bool __real_cdcd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const* request);

bool __wrap_cdcd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const* request) {
  bool ok = __real_cdcd_control_xfer_cb(rhport, stage, request);
  if (ok && stage == CONTROL_STAGE_ACK && request->bRequest == CDC_REQUEST_SET_CONTROL_LINE_STATE) {
    onLines(request->wValue & 1, request->wValue & 2);
  }
  return ok;
}

// Same serial number format as the bootloader: the MAC address with colons
esp_err_t __real_tinyusb_init(tinyusb_device_config_t* config);

esp_err_t __wrap_tinyusb_init(tinyusb_device_config_t* config) {
  static char serial[18];
  uint8_t m[6];
  esp_efuse_mac_get_default(m);
  snprintf(serial, sizeof(serial), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  config->serial_number = serial;
  return __real_tinyusb_init(config);
}

// Interfaces are numbered in slot order and the keyboard's slot comes before serial.
// The bootloader has serial first, so move the keyboard to the last slot.
esp_err_t __real_tinyusb_enable_interface2(tinyusb_interface_t interface, uint16_t len,
                                           tinyusb_descriptor_cb_t cb, bool reserveEndpoints);

esp_err_t __wrap_tinyusb_enable_interface2(tinyusb_interface_t interface, uint16_t len,
                                           tinyusb_descriptor_cb_t cb, bool reserveEndpoints) {
  if (interface == USB_INTERFACE_HID) interface = USB_INTERFACE_CUSTOM;
  return __real_tinyusb_enable_interface2(interface, len, cb, reserveEndpoints);
}

}  // extern "C"

void usbFlashLoop() {
  if (armed && millis() - armedAt > ARMED_MS) enterBootloader();
}
