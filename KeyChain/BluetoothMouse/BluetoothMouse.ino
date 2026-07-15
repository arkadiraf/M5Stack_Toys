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

// Chain bus pins for the side using GPIO 47/48.
#define RXD_PIN GPIO_NUM_47
#define TXD_PIN GPIO_NUM_48

// Set either option to false if that mouse axis should not be inverted.
#define INVERT_MOUSE_X false
#define INVERT_MOUSE_Y true
#define INVERT_SWITCH_KEYS false

// Calibrated neutral values supplied for this joystick.
constexpr int32_t JOYSTICK_CENTER_X = 35405;
constexpr int32_t JOYSTICK_CENTER_Y = 33522;
constexpr int32_t JOYSTICK_DEAD_ZONE = 2500;
constexpr int8_t MAX_CURSOR_SPEED = 18;
constexpr uint8_t LED_BRIGHTNESS = 255;
constexpr uint8_t MOUSE_REPORT_ID = 1;
constexpr unsigned long KEY_DEBOUNCE_MS = 20;

constexpr uint8_t MOUSE_LEFT = 0x01;
constexpr uint8_t MOUSE_RIGHT = 0x02;
constexpr uint8_t MOUSE_MIDDLE = 0x04;

class DebouncedKey {
  public:
    explicit DebouncedKey(uint8_t pin) : pin_(pin) {}

    void begin() {
        pinMode(pin_, INPUT_PULLUP);
        bool pressed = digitalRead(pin_) == LOW;
        rawPressed_ = pressed;
        stablePressed_ = pressed;
        rawChangedAt_ = millis();
    }

    bool update() {
        bool pressed = digitalRead(pin_) == LOW;
        unsigned long now = millis();

        if (pressed != rawPressed_) {
            rawPressed_ = pressed;
            rawChangedAt_ = now;
        }

        if (stablePressed_ != rawPressed_ && now - rawChangedAt_ >= KEY_DEBOUNCE_MS) {
            stablePressed_ = rawPressed_;
        }
        return stablePressed_;
    }

  private:
    uint8_t pin_;
    bool rawPressed_ = false;
    bool stablePressed_ = false;
    unsigned long rawChangedAt_ = 0;
};

Chain M5Chain;
Adafruit_NeoPixel pixels(NUMPIXELS, WS2812_PIN, NEO_GRB + NEO_KHZ800);
DebouncedKey key1(KEY1_PIN);
DebouncedKey key2(KEY2_PIN);

uint8_t joystickId = 0;
bool joystickFound = false;
BLEHIDDevice *hidDevice = nullptr;
BLECharacteristic *mouseInput = nullptr;
volatile bool bleConnected = false;

struct __attribute__((packed)) MouseReport {
    uint8_t buttons;
    int8_t x;
    int8_t y;
    int8_t wheel;
};

// Three buttons, relative X/Y movement, and a vertical wheel.
static const uint8_t mouseReportMap[] = {
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x85, MOUSE_REPORT_ID,
    0x09, 0x01,        // Usage (Pointer)
    0xA1, 0x00,        // Collection (Physical)
    0x05, 0x09,        // Usage Page (Button)
    0x19, 0x01,        // Usage Minimum (Button 1)
    0x29, 0x03,        // Usage Maximum (Button 3)
    0x15, 0x00,        // Logical Minimum (0)
    0x25, 0x01,        // Logical Maximum (1)
    0x95, 0x03,        // Report Count (3)
    0x75, 0x01,        // Report Size (1)
    0x81, 0x02,        // Input (Data, Variable, Absolute)
    0x95, 0x01,        // Report Count (1)
    0x75, 0x05,        // Report Size (5)
    0x81, 0x01,        // Input (Constant) - padding
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x30,        // Usage (X)
    0x09, 0x31,        // Usage (Y)
    0x09, 0x38,        // Usage (Wheel)
    0x15, 0x81,        // Logical Minimum (-127)
    0x25, 0x7F,        // Logical Maximum (127)
    0x75, 0x08,        // Report Size (8)
    0x95, 0x03,        // Report Count (3)
    0x81, 0x06,        // Input (Data, Variable, Relative)
    0xC0,              // End Collection
    0xC0               // End Collection
};

class MouseServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer *server) override {
        bleConnected = true;
        Serial.println("Bluetooth mouse connected");
    }

    void onDisconnect(BLEServer *server) override {
        bleConnected = false;
        Serial.println("Bluetooth mouse disconnected; advertising again");
        BLEDevice::startAdvertising();
    }
};

void startBluetoothMouse() {
    BLEDevice::init("Chain DualKey Mouse");
    BLEServer *server = BLEDevice::createServer();
    server->setCallbacks(new MouseServerCallbacks());

    hidDevice = new BLEHIDDevice(server);
    mouseInput = hidDevice->inputReport(MOUSE_REPORT_ID);
    hidDevice->manufacturer()->setValue("M5Stack");
    hidDevice->pnp(0x02, 0x1234, 0x0002, 0x0100);
    hidDevice->hidInfo(0x00, 0x01);
    hidDevice->reportMap((uint8_t *)mouseReportMap, sizeof(mouseReportMap));
    hidDevice->startServices();

    BLESecurity *security = new BLESecurity();
    security->setAuthenticationMode(ESP_LE_AUTH_BOND);

    BLEAdvertising *advertising = BLEDevice::getAdvertising();
    advertising->setAppearance(HID_MOUSE);
    advertising->addServiceUUID(hidDevice->hidService()->getUUID());
    advertising->start();
    Serial.println("Pair your PC with: Chain DualKey Mouse");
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

// Convert an ADC value to relative cursor movement. The dead zone suppresses
// neutral-position noise; speed then increases linearly toward either edge.
int8_t axisToMovement(uint16_t raw, int32_t center) {
    int32_t delta = (int32_t)raw - center;
    int32_t magnitude = abs(delta);
    if (magnitude <= JOYSTICK_DEAD_ZONE) {
        return 0;
    }

    int32_t availableRange = (delta > 0 ? 65535 - center : center) - JOYSTICK_DEAD_ZONE;
    int32_t speed = 1 + ((magnitude - JOYSTICK_DEAD_ZONE) * (MAX_CURSOR_SPEED - 1)) /
                            max((int32_t)1, availableRange);
    speed = constrain(speed, 1, MAX_CURSOR_SPEED);
    return delta > 0 ? (int8_t)speed : (int8_t)-speed;
}

void updateButtonLeds(bool key1Pressed, bool key2Pressed) {
    uint32_t green = pixels.Color(0, LED_BRIGHTNESS, 0);
    // Keep the LED rail enabled on battery power as well as USB power.
    digitalWrite(WS2812_PWR, HIGH);
    pixels.setPixelColor(KEY1_PIXEL, key1Pressed ? green : 0);
    pixels.setPixelColor(KEY2_PIXEL, key2Pressed ? green : 0);
    pixels.show();
}

void sendMouseReport(uint8_t buttons, int8_t x, int8_t y) {
    if (!bleConnected || mouseInput == nullptr) {
        return;
    }

    MouseReport report = {buttons, x, y, 0};
    mouseInput->setValue((uint8_t *)&report, sizeof(report));
    mouseInput->notify();
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println("Starting Chain DualKey Bluetooth mouse");

    key1.begin();
    key2.begin();
    pinMode(SWITCH_PIN_1, INPUT);
    pinMode(SWITCH_PIN_2, INPUT);

    pinMode(WS2812_PWR, OUTPUT);
    digitalWrite(WS2812_PWR, HIGH);
    pixels.begin();
    pixels.clear();
    pixels.show();

    startBluetoothMouse();
    M5Chain.begin(&Serial2, 115200, RXD_PIN, TXD_PIN);

    // Give the Chain bus time to start, without preventing BLE pairing forever.
    unsigned long waitStarted = millis();
    while (!M5Chain.isDeviceConnected() && millis() - waitStarted < 5000) {
        delay(100);
    }
    findJoystick();
}

void loop() {
    static uint8_t previousButtons = 0;
    static bool wasConnected = false;
    static unsigned long lastDiscoveryAttempt = 0;

    bool key1Pressed = key1.update();
    bool key2Pressed = key2.update();
    uint16_t xRaw = JOYSTICK_CENTER_X;
    uint16_t yRaw = JOYSTICK_CENTER_Y;
    uint8_t joystickButtonStatus = 1;

    if (joystickFound) {
        if (M5Chain.getJoystick16Adc(joystickId, &xRaw, &yRaw) != CHAIN_OK ||
            M5Chain.getJoystickButtonStatus(joystickId, &joystickButtonStatus) != CHAIN_OK) {
            joystickFound = false;
            Serial.println("Chain Joystick lost; waiting to rediscover it");
        }
    } else if (millis() - lastDiscoveryAttempt >= 2000) {
        lastDiscoveryAttempt = millis();
        findJoystick();
    }

    bool joystickPressed = joystickFound && joystickButtonStatus == 0;
    uint8_t key1MouseButton = INVERT_SWITCH_KEYS ? MOUSE_RIGHT : MOUSE_LEFT;
    uint8_t key2MouseButton = INVERT_SWITCH_KEYS ? MOUSE_LEFT : MOUSE_RIGHT;
    uint8_t buttons = (key1Pressed ? key1MouseButton : 0) |
                      (key2Pressed ? key2MouseButton : 0) |
                      (joystickPressed ? MOUSE_MIDDLE : 0);
    int8_t moveX = joystickFound ? axisToMovement(xRaw, JOYSTICK_CENTER_X) : 0;
    int8_t moveY = joystickFound ? axisToMovement(yRaw, JOYSTICK_CENTER_Y) : 0;
    if (INVERT_MOUSE_X) {
        moveX = -moveX;
    }
    if (INVERT_MOUSE_Y) {
        moveY = -moveY;
    }

    updateButtonLeds(key1Pressed, key2Pressed);

    // Send movement continuously while deflected and send button state changes.
    if (bleConnected && (moveX != 0 || moveY != 0 || buttons != previousButtons || !wasConnected)) {
        sendMouseReport(buttons, moveX, moveY);
    }

    previousButtons = buttons;
    wasConnected = bleConnected;
    delay(10);
}
