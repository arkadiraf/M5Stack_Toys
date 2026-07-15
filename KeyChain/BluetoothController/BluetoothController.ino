#include <Arduino.h>
#include "M5Chain.h"
#include <Adafruit_NeoPixel.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEHIDDevice.h>
#include <HIDTypes.h>

// Chain DualKey hardware pins.
#define KEY1_PIN 0
#define KEY2_PIN 17
#define SWITCH_PIN_1 8
#define SWITCH_PIN_2 7

#define WS2812_PIN 21
#define WS2812_PWR 40
#define NUMPIXELS 2
#define KEY1_PIXEL 1
#define KEY2_PIXEL 0

#define BATTERY_ADC_PIN 10

// Chain bus pins for the side using GPIO 47/48.
#define RXD_PIN GPIO_NUM_47
#define TXD_PIN GPIO_NUM_48

// Set either option to false if that joystick axis should not be inverted.
#define INVERT_JOYSTICK_X false
#define INVERT_JOYSTICK_Y true
#define INVERT_SWITCH_KEYS false

// Calibrated neutral values supplied for this joystick.
constexpr int32_t JOYSTICK_CENTER_X = 35405;
constexpr int32_t JOYSTICK_CENTER_Y = 33522;
constexpr uint8_t LED_BRIGHTNESS = 255;
constexpr uint8_t KEYBOARD_REPORT_ID = 1;

// Divider is 100k (ADC pin to GND) / 51k (battery+ to ADC pin), so
// VBAT = ADC_mV * (100k + 51k) / 100k. Percentage is mapped over a typical LiPo range.
constexpr float BATTERY_DIVIDER_RATIO = 151.0f / 100.0f;
constexpr float BATTERY_EMPTY_VOLTAGE = 3.3f;
constexpr float BATTERY_FULL_VOLTAGE = 4.2f;
constexpr unsigned long BATTERY_REPORT_INTERVAL_MS = 60000;

// USB HID usage codes (HID Usage Tables, Keyboard/Keypad page).
constexpr uint8_t HID_KEY_SPACE = 0x2C;
constexpr uint8_t HID_KEY_RIGHT_ARROW = 0x4F;
constexpr uint8_t HID_KEY_LEFT_ARROW = 0x50;
constexpr uint8_t HID_KEY_DOWN_ARROW = 0x51;
constexpr uint8_t HID_KEY_UP_ARROW = 0x52;

Chain M5Chain;
Adafruit_NeoPixel pixels(NUMPIXELS, WS2812_PIN, NEO_GRB + NEO_KHZ800);

uint8_t joystickId = 0;
bool joystickFound = false;
BLEHIDDevice *hidDevice = nullptr;
BLECharacteristic *keyboardInput = nullptr;
volatile bool bleConnected = false;

struct __attribute__((packed)) KeyboardReport {
    uint8_t modifiers;
    uint8_t reserved;
    uint8_t keys[6];
};

// Standard 6-key-rollover keyboard report (modifier byte, reserved byte, 6 key slots).
static const uint8_t keyboardReportMap[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x06,        // Usage (Keyboard)
    0xA1, 0x01,        // Collection (Application)
    0x85, KEYBOARD_REPORT_ID,
    0x05, 0x07,        // Usage Page (Key Codes)
    0x19, 0xE0,        // Usage Minimum (224)
    0x29, 0xE7,        // Usage Maximum (231)
    0x15, 0x00,        // Logical Minimum (0)
    0x25, 0x01,        // Logical Maximum (1)
    0x75, 0x01,        // Report Size (1)
    0x95, 0x08,        // Report Count (8)
    0x81, 0x02,        // Input (Data, Variable, Absolute) - modifier byte
    0x95, 0x01,        // Report Count (1)
    0x75, 0x08,        // Report Size (8)
    0x81, 0x01,        // Input (Constant) - reserved byte
    0x95, 0x06,        // Report Count (6)
    0x75, 0x08,        // Report Size (8)
    0x15, 0x00,        // Logical Minimum (0)
    0x25, 0x65,        // Logical Maximum (101)
    0x05, 0x07,        // Usage Page (Key Codes)
    0x19, 0x00,        // Usage Minimum (0)
    0x29, 0x65,        // Usage Maximum (101)
    0x81, 0x00,        // Input (Data, Array) - key array
    0xC0               // End Collection
};

class KeyboardServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer *server) override {
        bleConnected = true;
        Serial.println("Bluetooth keyboard connected");
    }

    void onDisconnect(BLEServer *server) override {
        bleConnected = false;
        Serial.println("Bluetooth keyboard disconnected; advertising again");
        BLEDevice::startAdvertising();
    }
};

void startBluetoothKeyboard() {
    BLEDevice::init("Chain DualKey Keyboard");
    BLEServer *server = BLEDevice::createServer();
    server->setCallbacks(new KeyboardServerCallbacks());

    hidDevice = new BLEHIDDevice(server);
    keyboardInput = hidDevice->inputReport(KEYBOARD_REPORT_ID);
    hidDevice->manufacturer()->setValue("M5Stack");
    hidDevice->pnp(0x02, 0x1234, 0x0002, 0x0100);
    hidDevice->hidInfo(0x00, 0x01);
    hidDevice->reportMap((uint8_t *)keyboardReportMap, sizeof(keyboardReportMap));
    hidDevice->startServices();

    BLESecurity *security = new BLESecurity();
    security->setAuthenticationMode(ESP_LE_AUTH_BOND);

    BLEAdvertising *advertising = BLEDevice::getAdvertising();
    advertising->setAppearance(HID_KEYBOARD);
    advertising->addServiceUUID(hidDevice->hidService()->getUUID());
    advertising->start();
    Serial.println("Pair your PC with: Chain DualKey Keyboard");
}

void findJoystick() {
    if (!M5Chain.isDeviceConnected()) {
        Serial.println("No Chain bus device connected");
        return;
    }

    uint16_t deviceCount = 0;
    if (M5Chain.getDeviceNum(&deviceCount) != CHAIN_OK || deviceCount == 0) {
        Serial.println("Could not read the Chain device count");
        return;
    }

    device_list_t deviceList;
    deviceList.count = deviceCount;
    deviceList.devices = (device_info_t *)malloc(sizeof(device_info_t) * deviceCount);
    if (deviceList.devices == nullptr) {
        Serial.println("Could not allocate the Chain device list");
        return;
    }

    if (M5Chain.getDeviceList(&deviceList)) {
        for (uint16_t i = 0; i < deviceList.count; ++i) {
            if (deviceList.devices[i].device_type == CHAIN_JOYSTICK_TYPE_CODE) {
                joystickId = deviceList.devices[i].id;
                joystickFound = true;
                Serial.printf("Found Chain Joystick at ID %u\n", joystickId);
                break;
            }
        }
    }
    free(deviceList.devices);

    if (!joystickFound) {
        Serial.println("No Chain Joystick found");
    }
}

// Returns -1, 0, or +1 depending on whether the axis is tilted at least halfway
// from center toward its low (0) or high (65535) edge.
int8_t axisDirection(uint16_t raw, int32_t center) {
    int32_t delta = (int32_t)raw - center;
    int32_t halfRange = (delta > 0 ? 65535 - center : center) / 2;
    if (abs(delta) < halfRange) {
        return 0;
    }
    return delta > 0 ? 1 : -1;
}

uint8_t readBatteryPercent() {
    uint32_t pinMilliVolts = analogReadMilliVolts(BATTERY_ADC_PIN);
    float batteryVolts = (pinMilliVolts / 1000.0f) * BATTERY_DIVIDER_RATIO;
    float percent = (batteryVolts - BATTERY_EMPTY_VOLTAGE) /
                     (BATTERY_FULL_VOLTAGE - BATTERY_EMPTY_VOLTAGE) * 100.0f;
    return (uint8_t)constrain(percent, 0.0f, 100.0f);
}

void updateButtonLeds(bool key1Pressed, bool key2Pressed) {
    uint32_t green = pixels.Color(0, LED_BRIGHTNESS, 0);
    // Keep the LED rail enabled on battery power as well as USB power.
    digitalWrite(WS2812_PWR, HIGH);
    pixels.setPixelColor(KEY1_PIXEL, key1Pressed ? green : 0);
    pixels.setPixelColor(KEY2_PIXEL, key2Pressed ? green : 0);
    pixels.show();
}

void sendKeyboardReport(const uint8_t *keys, uint8_t keyCount) {
    if (!bleConnected || keyboardInput == nullptr) {
        return;
    }

    KeyboardReport report = {0, 0, {0, 0, 0, 0, 0, 0}};
    for (uint8_t i = 0; i < keyCount && i < 6; ++i) {
        report.keys[i] = keys[i];
    }
    keyboardInput->setValue((uint8_t *)&report, sizeof(report));
    keyboardInput->notify();
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println("Starting Chain DualKey Bluetooth keyboard");

    pinMode(KEY1_PIN, INPUT_PULLUP);
    pinMode(KEY2_PIN, INPUT_PULLUP);
    pinMode(SWITCH_PIN_1, INPUT);
    pinMode(SWITCH_PIN_2, INPUT);

    pinMode(WS2812_PWR, OUTPUT);
    digitalWrite(WS2812_PWR, HIGH);
    pixels.begin();
    pixels.clear();
    pixels.show();

    startBluetoothKeyboard();
    M5Chain.begin(&Serial2, 115200, RXD_PIN, TXD_PIN);

    // Give the Chain bus time to start, without preventing BLE pairing forever.
    unsigned long waitStarted = millis();
    while (!M5Chain.isDeviceConnected() && millis() - waitStarted < 5000) {
        delay(100);
    }
    findJoystick();
}

void loop() {
    static uint8_t previousKeys[6] = {0, 0, 0, 0, 0, 0};
    static bool wasConnected = false;
    static unsigned long lastDiscoveryAttempt = 0;
    static unsigned long lastBatteryReport = 0;
    static unsigned long lastSerialPrint = 0;

    bool key1Pressed = digitalRead(KEY1_PIN) == LOW;
    bool key2Pressed = digitalRead(KEY2_PIN) == LOW;
    uint16_t xRaw = JOYSTICK_CENTER_X;
    uint16_t yRaw = JOYSTICK_CENTER_Y;

    if (joystickFound) {
        uint8_t joystickButtonStatus = 1;
        if (M5Chain.getJoystick16Adc(joystickId, &xRaw, &yRaw) != CHAIN_OK ||
            M5Chain.getJoystickButtonStatus(joystickId, &joystickButtonStatus) != CHAIN_OK) {
            joystickFound = false;
            Serial.println("Chain Joystick lost; waiting to rediscover it");
        }
    } else if (millis() - lastDiscoveryAttempt >= 2000) {
        lastDiscoveryAttempt = millis();
        findJoystick();
    }

    int8_t xDir = joystickFound ? axisDirection(xRaw, JOYSTICK_CENTER_X) : 0;
    int8_t yDir = joystickFound ? axisDirection(yRaw, JOYSTICK_CENTER_Y) : 0;
    if (INVERT_JOYSTICK_X) {
        xDir = -xDir;
    }
    if (INVERT_JOYSTICK_Y) {
        yDir = -yDir;
    }

    uint8_t key1Key = INVERT_SWITCH_KEYS ? HID_KEY_DOWN_ARROW : HID_KEY_SPACE;
    uint8_t key2Key = INVERT_SWITCH_KEYS ? HID_KEY_SPACE : HID_KEY_DOWN_ARROW;

    // Build the set of currently active key codes (deduping shared codes, e.g.
    // a physical button and the joystick both requesting Down Arrow).
    uint8_t activeKeys[6] = {0, 0, 0, 0, 0, 0};
    uint8_t activeCount = 0;
    auto addKey = [&](uint8_t keyCode) {
        for (uint8_t i = 0; i < activeCount; ++i) {
            if (activeKeys[i] == keyCode) {
                return;
            }
        }
        if (activeCount < 6) {
            activeKeys[activeCount++] = keyCode;
        }
    };

    if (key1Pressed) addKey(key1Key);
    if (key2Pressed) addKey(key2Key);
    if (xDir < 0) addKey(HID_KEY_LEFT_ARROW);
    if (xDir > 0) addKey(HID_KEY_RIGHT_ARROW);
    if (yDir < 0) addKey(HID_KEY_UP_ARROW);
    if (yDir > 0) addKey(HID_KEY_DOWN_ARROW);

    updateButtonLeds(key1Pressed, key2Pressed);

    bool keysChanged = !wasConnected || memcmp(activeKeys, previousKeys, sizeof(activeKeys)) != 0;
    if (bleConnected && keysChanged) {
        sendKeyboardReport(activeKeys, activeCount);
    }

    memcpy(previousKeys, activeKeys, sizeof(previousKeys));

    if (bleConnected && (!wasConnected || millis() - lastBatteryReport >= BATTERY_REPORT_INTERVAL_MS)) {
        lastBatteryReport = millis();
        hidDevice->setBatteryLevel(readBatteryPercent());
    }

    if (bleConnected && millis() - lastSerialPrint >= 1000) {
        lastSerialPrint = millis();
        Serial.print("Keys:");
        if (activeCount == 0) {
            Serial.print(" none");
        } else {
            for (uint8_t i = 0; i < activeCount; ++i) {
                Serial.printf(" 0x%02X", activeKeys[i]);
            }
        }
        Serial.printf(" | Battery: %u%%\n", readBatteryPercent());
    }

    wasConnected = bleConnected;
    delay(10);
}
