#pragma once

// --- Button Pins (INPUT_PULLUP, active LOW) ---
#define PIN_BTN_WATER     13
#define PIN_BTN_WASHROOM  14
#define PIN_BTN_PAIN      27
#define PIN_BTN_HELP      26
#define PIN_BTN_CONFIRM   25
#define PIN_BTN_RESET     33
#define PIN_BTN_BACKUP    32

// --- Output Pins ---
#define PIN_BUZZER        4   // active HIGH, via 100Ω series resistor
#define PIN_LED           17  // TX2 = IO17, via 68Ω series resistor, active HIGH

// --- OLED ---
#define OLED_SDA          21
#define OLED_SCL          22
#define OLED_I2C_ADDR     0x3C
#define OLED_WIDTH        128
#define OLED_HEIGHT       64
#define OLED_RESET        -1

// --- Debounce ---
#define DEBOUNCE_MS       50

// --- BLE ---
// Set BLE_ENABLED to 1 when flashing real hardware.
// Leave at 0 for the simulator: the QEMU ESP32 model does not emulate the
// Bluetooth radio, so BLEDevice::init() faults the simulation.
// All sends are logged to Serial regardless of this flag.
#define BLE_ENABLED           0

#define BLE_DEVICE_NAME       "PatientBadge"
#define BLE_SERVICE_UUID      "12345678-1234-1234-1234-123456789abc"
#define BLE_CHAR_UUID         "87654321-4321-4321-4321-cba987654321"
