#ifndef PINS_H
#define PINS_H

// ============================================================
// ESP32-S3 SEEED STUDIO XIAO PIN MAPPING
// ============================================================

// OLED - I2C
#define OLED_SDA    5   // D4 - I2C Data
#define OLED_SCL    6   // D5 - I2C Clock

// 4 BUTTONS
#define BTN_SELECT  3   // D2 - Select/Enter
#define BTN_UP      4   // D3 - Navigation Up
#define BTN_DOWN    2   // D1 - Navigation Down / Wake
#define BTN_BACK    9   // D10 - Back/Exit

// Battery
#define BATTERY_PIN    1   // D0 - ADC input for battery

// OLED Power Control
#define OLED_POWER_PIN 8   // D9 - Control OLED power during sleep

#endif