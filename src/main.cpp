#include <Arduino.h>
#include "config.h"          // must be first — defines BLE_ENABLED before any #if
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#if BLE_ENABLED
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#endif 

// ─────────────────────────────────────────────
// Two-level menu model
// ─────────────────────────────────────────────
// LEVEL 0 = Category selection (BTN1..BTN4 pick a category)
// LEVEL 1 = Message selection inside the chosen category
enum MenuLevel { LEVEL_CATEGORY, LEVEL_MESSAGE };
static MenuLevel menuLevel = LEVEL_CATEGORY;

// Categories (index matches BTN1..BTN4 at LEVEL 0)
enum Category { CAT_URGENT = 0, CAT_BASIC = 1, CAT_CARE = 2, CAT_PERSONAL = 3, CAT_NONE = -1 };
static int8_t currentCategory = CAT_NONE;

static const char* CATEGORY_NAMES[4] = {
    "URGENT",
    "BASIC NEEDS",
    "CARE REQUEST",
    "PERSONAL CARE"
};

// Messages per category (index matches BTN1..BTN4 at LEVEL 1)
static const char* MESSAGES[4][4] = {
    /* CAT_URGENT   */ { "HELP / EMERGENCY", "PAIN",     "CANNOT BREATHE", "BLEEDING" },
    /* CAT_BASIC    */ { "WATER",            "FOOD",     "WASHROOM",       "BLANKET" },
    /* CAT_CARE     */ { "REPOSITION",       "MEDICINE", "OXYGEN MASK",    "TOO HOT / COLD" },
    /* CAT_PERSONAL */ { "CALL FAMILY",      "CHANGE CLOTHES", "NEED BATH","ORAL CARE" }
};

// Emergency message sent by the physical BACKUP button (bypasses menu entirely)
static const char* EMERGENCY_MESSAGE = "HELP / EMERGENCY";

// Currently pending (unsent) message at LEVEL 1, or nullptr if none
static const char* pendingMessage = nullptr;

// ─────────────────────────────────────────────
// OLED
// ─────────────────────────────────────────────
Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, OLED_RESET);

// ─────────────────────────────────────────────
// BLE
// ─────────────────────────────────────────────
#if BLE_ENABLED
static BLEServer*         pServer      = nullptr;
static BLECharacteristic* pCharacter   = nullptr;
static bool               bleConnected = false;

class ServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer* s) override {
        bleConnected = true;
        Serial.println("[BLE] Client connected");
    }
    void onDisconnect(BLEServer* s) override {
        bleConnected = false;
        Serial.println("[BLE] Client disconnected — restarting advertising");
        BLEDevice::startAdvertising();
    }
};
#endif

// ─────────────────────────────────────────────
// Button debounce state
// ─────────────────────────────────────────────
struct Button {
    uint8_t  pin;
    bool     lastState;
    bool     stableState;
    uint32_t lastChangeTime;
};

// Wiring / pin assignments are UNCHANGED from the original flat-list version.
// The four "message" buttons are now reused as generic BTN1..BTN4, whose
// meaning depends on the current menu level (category vs. message).
static Button buttons[] = {
    { PIN_BTN_WATER,    HIGH, HIGH, 0 },  // BTN1
    { PIN_BTN_PAIN,     HIGH, HIGH, 0 },  // BTN3
    { PIN_BTN_WASHROOM, HIGH, HIGH, 0 },  // BTN2
    { PIN_BTN_HELP,     HIGH, HIGH, 0 },  // BTN4
    { PIN_BTN_CONFIRM,  HIGH, HIGH, 0 },  // CONFIRM
    { PIN_BTN_RESET,    HIGH, HIGH, 0 },  // RESET
    { PIN_BTN_BACKUP,   HIGH, HIGH, 0 },  // BACKUP / EMERGENCY
};
static const uint8_t NUM_BUTTONS = sizeof(buttons) / sizeof(buttons[0]);

// Returns true on falling edge (press) after debounce
static bool buttonPressed(uint8_t idx) {
    Button& b = buttons[idx];
    bool raw = digitalRead(b.pin);
    uint32_t now = millis();
    if (raw != b.lastState) {
        b.lastChangeTime = now;
        b.lastState = raw;
    }
    if ((now - b.lastChangeTime) >= DEBOUNCE_MS) {
        if (b.stableState != b.lastState) {
            b.stableState = b.lastState;
            if (b.stableState == LOW) {
                return true; // falling edge = press
            }
        }
    }
    return false;
}

// Button index constants (pins unchanged; BTN1..BTN4 replace the old
// fixed WATER/WASHROOM/PAIN/HELP roles, which are now menu-dependent)
#define BTN1        0
#define BTN2        1
#define BTN3        2
#define BTN4        3
#define BTN_CONFIRM 4
#define BTN_RESET   5
#define BTN_BACKUP  6

// ─────────────────────────────────────────────
// OLED helpers
// ─────────────────────────────────────────────

// Footer labels permanently identifying the last three pushbuttons.
// Display-only — does not affect wiring or button logic.
static void drawFooterLabels() {
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.drawLine(0, 54, 127, 54, SSD1306_WHITE);
    display.setCursor(0, 57);
    display.print("CONFIRM");
    display.setCursor(48, 57);
    display.print("RESET");
    display.setCursor(88, 57);
    display.print("EMERG");
}

static void drawCategoryMenu() {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(16, 0);
    display.print("SELECT CATEGORY");
    display.drawLine(0, 10, 127, 10, SSD1306_WHITE);

    // 2x2 grid, one entry per category, BTN1..BTN4 order
    display.setCursor(4,  16); display.print("1:"); display.print(CATEGORY_NAMES[0]);
    display.setCursor(4,  28); display.print("2:"); display.print(CATEGORY_NAMES[1]);
    display.setCursor(4,  38); display.print("3:"); display.print(CATEGORY_NAMES[2]);
    display.setCursor(4,  48); display.print("4:"); display.print(CATEGORY_NAMES[3]);

    drawFooterLabels();
    display.display();
}

static void drawMessageMenu(int8_t category) {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.print(CATEGORY_NAMES[category]);
    display.drawLine(0, 10, 127, 10, SSD1306_WHITE);

    // List the 4 items for this category, BTN1..BTN4 order
    display.setCursor(0, 14); display.print("1:"); display.print(MESSAGES[category][0]);
    display.setCursor(0, 24); display.print("2:"); display.print(MESSAGES[category][1]);
    display.setCursor(0, 34); display.print("3:"); display.print(MESSAGES[category][2]);
    display.setCursor(0, 44); display.print("4:"); display.print(MESSAGES[category][3]);

    drawFooterLabels();
    display.display();
}

static void drawPendingScreen(const char* item) {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.print("Pending:");
    display.setCursor(0, 12);
    display.print(item);
    display.drawLine(0, 24, 127, 24, SSD1306_WHITE);
    display.setCursor(0, 30);
    display.print("Confirm?");

    drawFooterLabels();
    display.display();
}

static void drawSentScreen(const char* name) {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 20);
    display.print("Sent:");
    display.setCursor(0, 32);
    display.print(name);
    display.display();
}

static void drawAlertScreen() {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(10, 20);
    display.print("ALERT:");
    display.setTextSize(2);
    display.setCursor(4, 36);
    display.print("NEEDS HELP");
    display.display();
}

// ─────────────────────────────────────────────
// BLE send
// ─────────────────────────────────────────────
static void bleSend(const char* msg) {
#if BLE_ENABLED
    if (pCharacter == nullptr) return;
    pCharacter->setValue((uint8_t*)msg, strlen(msg));
    if (bleConnected) {
        pCharacter->notify();
        Serial.printf("[BLE] TX (notify): %s\n", msg);
    } else {
        Serial.printf("[BLE] TX (no client — value set, no notify): %s\n", msg);
    }
#else
    // BLE disabled for simulation — log what would be transmitted
    Serial.printf("[BLE-SIM] Would transmit: \"%s\"\n", msg);
#endif
}

// ─────────────────────────────────────────────
// Feedback helpers (brief blocking sequences per spec)
// ─────────────────────────────────────────────
static void feedbackConfirm() {
    // 400ms buzzer + 200ms LED (buzzer lengthened so it's reliably audible)
    digitalWrite(PIN_BUZZER, HIGH);
    delay(400);
    digitalWrite(PIN_BUZZER, LOW);
    digitalWrite(PIN_LED, HIGH);
    delay(200);
    digitalWrite(PIN_LED, LOW);
}

static void feedbackBackup() {
    // 3 longer 250ms beeps (with 150ms gaps) + 500ms LED flash
    for (int i = 0; i < 3; i++) {
        digitalWrite(PIN_BUZZER, HIGH);
        delay(250);
        digitalWrite(PIN_BUZZER, LOW);
        if (i < 2) delay(150);
    }
    digitalWrite(PIN_LED, HIGH);
    delay(500);
    digitalWrite(PIN_LED, LOW);
}

// ─────────────────────────────────────────────
// Menu transition helpers
// ─────────────────────────────────────────────
static void goToCategoryLevel() {
    menuLevel = LEVEL_CATEGORY;
    currentCategory = CAT_NONE;
    pendingMessage = nullptr;
    drawCategoryMenu();
}

static void selectCategory(int8_t idx) {
    currentCategory = idx;
    menuLevel = LEVEL_MESSAGE;
    pendingMessage = nullptr;
    Serial.printf("[MENU] Category selected: %s\n", CATEGORY_NAMES[idx]);
    drawMessageMenu(idx);
}

static void selectMessage(int8_t idx) {
    pendingMessage = MESSAGES[currentCategory][idx];
    Serial.printf("[MENU] Pending message: %s\n", pendingMessage);
    drawPendingScreen(pendingMessage);
}

// ─────────────────────────────────────────────
// BLE init
// ─────────────────────────────────────────────
static void initBLE() {
#if BLE_ENABLED
    BLEDevice::init(BLE_DEVICE_NAME);
    pServer = BLEDevice::createServer();
    pServer->setCallbacks(new ServerCallbacks());

    BLEService* pService = pServer->createService(BLE_SERVICE_UUID);

    pCharacter = pService->createCharacteristic(
        BLE_CHAR_UUID,
        BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
    );
    pCharacter->addDescriptor(new BLE2902());
    pCharacter->setValue("idle");

    pService->start();

    BLEAdvertising* pAdv = BLEDevice::getAdvertising();
    pAdv->addServiceUUID(BLE_SERVICE_UUID);
    pAdv->setScanResponse(true);
    pAdv->setMinPreferred(0x06);
    BLEDevice::startAdvertising();

    Serial.println("[BLE] Advertising started as '" BLE_DEVICE_NAME "'");
#else
    Serial.println("[BLE] Disabled (simulation mode) — set BLE_ENABLED 1 for real hardware");
#endif
}

// ─────────────────────────────────────────────
// setup / loop
// ─────────────────────────────────────────────
void setup() {
    Serial.begin(115200);
    Serial.println("[BOOT] Patient Badge starting (two-level menu)...");

    // Buttons
    pinMode(PIN_BTN_WATER,    INPUT_PULLUP);
    pinMode(PIN_BTN_WASHROOM, INPUT_PULLUP);
    pinMode(PIN_BTN_PAIN,     INPUT_PULLUP);
    pinMode(PIN_BTN_HELP,     INPUT_PULLUP);
    pinMode(PIN_BTN_CONFIRM,  INPUT_PULLUP);
    pinMode(PIN_BTN_RESET,    INPUT_PULLUP);
    pinMode(PIN_BTN_BACKUP,   INPUT_PULLUP);

    // Outputs
    pinMode(PIN_BUZZER, OUTPUT);
    pinMode(PIN_LED,    OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
    digitalWrite(PIN_LED,    LOW);

    // OLED
    Wire.begin(OLED_SDA, OLED_SCL);
    if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR)) {
        Serial.println("[OLED] Init FAILED — check wiring/address");
        // Continue anyway; display calls will be no-ops
    } else {
        Serial.println("[OLED] Init OK");
    }
    display.clearDisplay();
    display.display();

    // Start at LEVEL 0 (Category selection)
    goToCategoryLevel();

    // BLE
    initBLE();

#if BLE_ENABLED
    Serial.println("[BOOT] Ready. BLE enabled.");
#else
    Serial.println("[BOOT] Ready. BLE disabled (simulation mode).");
#endif
}

void loop() {
    // ── BTN1..BTN4: meaning depends on menu level ──
    for (int8_t i = 0; i < 4; i++) {
        if (buttonPressed(i)) {
            Serial.printf("[BTN] BTN%d pressed (level=%d)\n", i + 1, menuLevel);
            if (menuLevel == LEVEL_CATEGORY) {
                selectCategory(i);
            } else { // LEVEL_MESSAGE
                selectMessage(i);
            }
        }
    }

    // ── CONFIRM ──
    if (buttonPressed(BTN_CONFIRM)) {
        Serial.println("[BTN] CONFIRM pressed");
        if (pendingMessage != nullptr) {
            Serial.printf("[STATE] Sending: %s\n", pendingMessage);
            bleSend(pendingMessage);
            feedbackConfirm();
            drawSentScreen(pendingMessage);
            delay(1000);
            goToCategoryLevel();
            Serial.println("[STATE] Returned to LEVEL 0 (Category Selection)");
        } else {
            Serial.println("[STATE] CONFIRM ignored — nothing pending");
        }
    }

    // ── RESET ──
    if (buttonPressed(BTN_RESET)) {
        Serial.println("[BTN] RESET pressed");
        if (menuLevel == LEVEL_MESSAGE) {
            Serial.println("[STATE] Clearing pending selection — back to Category Selection");
            goToCategoryLevel();
        } else {
            Serial.println("[STATE] RESET — already at Category Selection, redisplaying");
            drawCategoryMenu();
        }
    }

    // ── BACKUP (EMERGENCY bypass) ──
    if (buttonPressed(BTN_BACKUP)) {
        Serial.println("[BTN] BACKUP pressed — sending HELP / EMERGENCY alert");
        bleSend(EMERGENCY_MESSAGE);
        feedbackBackup();
        drawAlertScreen();
        delay(1500);
        goToCategoryLevel();
        Serial.println("[STATE] Returned to LEVEL 0 (Category Selection) after BACKUP");
    }

    // Yield to FreeRTOS scheduler so the idle task (and WDT) stay healthy
    delay(1);
}
