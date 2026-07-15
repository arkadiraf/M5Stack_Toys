#include <Arduino.h>
#include "M5Chain.h"
#include <Adafruit_NeoPixel.h>

// --- DualKey Hardware Pins ---
#define KEY1_PIN 0
#define KEY2_PIN 17

#define SWITCH_PIN_1 8 
#define SWITCH_PIN_2 7 

// --- LED Pins ---
#define WS2812_PIN 21
#define WS2812_PWR 40
#define NUMPIXELS  1

// --- Chain Bus Pins ---
#define RXD_PIN GPIO_NUM_5
#define TXD_PIN GPIO_NUM_6

Chain M5Chain;
Adafruit_NeoPixel pixels(NUMPIXELS, WS2812_PIN, NEO_GRB + NEO_KHZ800);

// Variables for device discovery
device_list_t *devices_list = NULL;
uint16_t device_nums = 0;
chain_status_t chain_status = CHAIN_OK;

uint8_t joystick_id = 0;
bool joystick_found = false;

void setup() {
    Serial.begin(115200);
    Serial.println("Starting DualKey + Chain Joystick Telemetry...");

    // 1. Initialize Built-in Keys
    pinMode(KEY1_PIN, INPUT_PULLUP);
    pinMode(KEY2_PIN, INPUT_PULLUP);

    // 2. Initialize Mode Switch (Changed to INPUT assuming external pull-downs)
    pinMode(SWITCH_PIN_1, INPUT);
    pinMode(SWITCH_PIN_2, INPUT);

    // 3. Initialize RGB LED Power and Object
    pinMode(WS2812_PWR, OUTPUT);
    digitalWrite(WS2812_PWR, HIGH); // Enable power to the WS2812 LED
    pixels.begin();
    pixels.clear();
    pixels.show();

    // 4. Initialize the Chain UART bus
    M5Chain.begin(&Serial2, 115200, RXD_PIN, TXD_PIN);

    // 5. Wait for the Chain bus and discover devices
    while (!M5Chain.isDeviceConnected()) {
        Serial.println("Waiting for Chain bus devices...");
        delay(1000);
    }
    
    chain_status = M5Chain.getDeviceNum(&device_nums);
    if (chain_status == CHAIN_OK) {
        devices_list = (device_list_t *)malloc(sizeof(device_list_t));
        devices_list->count = device_nums;
        devices_list->devices = (device_info_t *)malloc(sizeof(device_info_t) * device_nums);
        
        if (M5Chain.getDeviceList(devices_list)) {
            for (uint8_t i = 0; i < devices_list->count; i++) {
                if (devices_list->devices[i].device_type == CHAIN_JOYSTICK_TYPE_CODE) {
                    joystick_id = devices_list->devices[i].id;
                    joystick_found = true;
                    Serial.printf("Found Chain Joystick at ID: %d\n", joystick_id);
                    break; 
                }
            }
        }
    }

    if (!joystick_found) {
        Serial.println("Chain connected, but no Joystick detected!");
    }
}

void loop() {
    // --- 1. Read DualKey Built-in Keys (Active Low) ---
    bool key1_pressed = (digitalRead(KEY1_PIN) == LOW);
    bool key2_pressed = (digitalRead(KEY2_PIN) == LOW);

    // --- 2. Read the Mode Switch (Raw states for debugging) ---
    int sw1_raw = digitalRead(SWITCH_PIN_1);
    int sw2_raw = digitalRead(SWITCH_PIN_2);
    
    // Determine mode based on active-high logic (adjust if your debug output shows otherwise)
    String mode = "MIDDLE (USB)";
    if (sw1_raw == HIGH) mode = "LEFT (BLE)";
    else if (sw2_raw == HIGH) mode = "RIGHT (WIFI)";

    // --- 3. Read Chain Joystick ---
    uint16_t xAdcValue = 0;
    uint16_t yAdcValue = 0;
    uint8_t joy_btn_status = 1; // Default to unpressed (assuming 0 is pressed)

    if (joystick_found) {
        M5Chain.getJoystick16Adc(joystick_id, &xAdcValue, &yAdcValue);
        M5Chain.getJoystickButtonStatus(joystick_id, &joy_btn_status);
    }
    
    bool joy_pressed = (joy_btn_status == 0); // Active low from the chain bus

    // --- 4. Update RGB LED ---
    if (key1_pressed) {
        pixels.setPixelColor(0, pixels.Color(255, 0, 0)); // Red for Key 1
    } else if (key2_pressed) {
        pixels.setPixelColor(0, pixels.Color(0, 0, 255)); // Blue for Key 2
    } else if (joy_pressed) {
        pixels.setPixelColor(0, pixels.Color(0, 255, 0)); // Green for Joystick
    } else {
        pixels.setPixelColor(0, pixels.Color(0, 0, 0));   // Off
    }
    pixels.show();

    // --- 5. Print the Telemetry Stream ---
    Serial.printf("Mode: %-12s [Raw: %d,%d] | Keys: [K1:%d, K2:%d] | Joy: [X:%5d, Y:%5d, Btn:%d]\n", 
                  mode.c_str(), sw1_raw, sw2_raw,
                  key1_pressed, key2_pressed, 
                  xAdcValue, yAdcValue, joy_btn_status);

    delay(50); // ~20Hz update rate
}