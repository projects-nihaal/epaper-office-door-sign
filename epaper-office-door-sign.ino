#include <Arduino.h>
#include <SPI.h>
#include <GxEPD2_BW.h>
#include <Fonts/FreeSans12pt7b.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>

#include "secrets.h"  // ssid, password, statusURL, presetsURL (not committed)

#define EPD_MOSI 35
#define EPD_CLK  36
#define EPD_CS   34
#define EPD_DC   37
#define EPD_RST  38
#define EPD_BUSY 33

#define IR_A_PIN GPIO_NUM_5
#define IR_B_PIN GPIO_NUM_6
#define IR_ACTIVE_LOW true
#define IR_WAKE_MASK ((1ULL << 5) | (1ULL << 6))

#define GESTURE_ARM_MS    300
#define GESTURE_WINDOW_MS 1500

// Used only until the first successful presets fetch
#define DEFAULT_A_TO_B "Stepped out"
#define DEFAULT_B_TO_A "In the office"

GxEPD2_BW<GxEPD2_290_T94, GxEPD2_290_T94::HEIGHT> display(
  GxEPD2_290_T94(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

RTC_DATA_ATTR bool firstBoot = true;
RTC_DATA_ATTR char lastMessage[100]   = "";
RTC_DATA_ATTR char cloudSnapshot[100] = "";
RTC_DATA_ATTR bool overrideActive     = false;
RTC_DATA_ATTR char presetAtoB[100]    = DEFAULT_A_TO_B;
RTC_DATA_ATTR char presetBtoA[100]    = DEFAULT_B_TO_A;

void showMessage(String msg) {
  display.setRotation(1);
  display.setFont(&FreeSans12pt7b);
  display.setTextColor(GxEPD_BLACK);
  display.setFullWindow();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setCursor(10, 40);
    display.println(msg);
  } while (display.nextPage());
  display.hibernate();
}

bool sensorActive(gpio_num_t pin) {
  int reading = digitalRead(pin);
  return IR_ACTIVE_LOW ? (reading == LOW) : (reading == HIGH);
}

// 0 = no gesture, 1 = A then B, 2 = B then A
int detectGesture() {
  pinMode(IR_A_PIN, INPUT_PULLUP);
  pinMode(IR_B_PIN, INPUT_PULLUP);

  int first = 0;

  // Ask the hardware which pin actually caused the wake
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1) {
    uint64_t mask = esp_sleep_get_ext1_wakeup_status();
    bool aFired = mask & (1ULL << 5);
    bool bFired = mask & (1ULL << 6);
    if (aFired && !bFired)      first = 1;
    else if (bFired && !aFired) first = 2;
    else if (aFired && bFired) {
      Serial.println("Gesture: both sensors fired together - ambiguous");
      return 0;
    }
  }

  // Fallback for timer or power-on wakes
  if (first == 0) {
    unsigned long t = millis();
    while (millis() - t < GESTURE_ARM_MS && first == 0) {
      if (sensorActive(IR_A_PIN))      first = 1;
      else if (sensorActive(IR_B_PIN)) first = 2;
      delay(2);
    }
  }
  if (first == 0) {
    Serial.println("Gesture: no sensor active");
    return 0;
  }

  Serial.print("Gesture: first sensor ");
  Serial.println(first == 1 ? "A" : "B");

  unsigned long t = millis();
  while (millis() - t < GESTURE_WINDOW_MS) {
    if (first == 1 && sensorActive(IR_B_PIN)) { Serial.println("Gesture: A -> B"); return 1; }
    if (first == 2 && sensorActive(IR_A_PIN)) { Serial.println("Gesture: B -> A"); return 2; }
    delay(5);
  }

  Serial.println("Gesture: only one sensor fired (plain presence)");
  return 0;
}

void applyOverride(const char* msg) {
  overrideActive = true;
  if (String(msg) != String(lastMessage)) {
    strncpy(lastMessage, msg, sizeof(lastMessage) - 1);
    lastMessage[sizeof(lastMessage) - 1] = '\0';
    showMessage(msg);
    Serial.print("Override set: ");
    Serial.println(msg);
  } else {
    Serial.println("Override already showing this message");
  }
}

void printWakeReason() {
  switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_EXT1:  Serial.println("Wake reason: IR sensor (ext1)"); break;
    case ESP_SLEEP_WAKEUP_TIMER: Serial.println("Wake reason: timer"); break;
    default:                     Serial.println("Wake reason: power-on / reset"); break;
  }
}

bool connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  Serial.println("Connecting to WiFi...");
  WiFi.begin(ssid, password);
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi connection FAILED.");
    return false;
  }
  Serial.println("WiFi connected.");
  return true;
}

// Returns the body, or an empty string on failure
String httpGet(const char* url) {
  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(10);

  HTTPClient http;
  http.begin(client, url);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  http.addHeader("User-Agent", "ESP32");

  String body = "";
  int code = http.GET();
  Serial.print("HTTP response code: ");
  Serial.println(code);
  if (code == HTTP_CODE_OK) body = http.getString();
  http.end();
  return body;
}

// Pulls the two preset lines and caches them in RTC memory
void fetchPresets() {
  String body = httpGet(presetsURL);
  if (body.length() == 0) {
    Serial.println("Presets fetch failed - keeping cached values.");
    return;
  }

  int nl = body.indexOf('\n');
  if (nl < 0) {
    Serial.println("Presets file has only one line - expected two.");
    return;
  }

  String a = body.substring(0, nl);       a.trim();
  String b = body.substring(nl + 1);      b.trim();
  int nl2 = b.indexOf('\n');              // ignore anything past line 2
  if (nl2 >= 0) { b = b.substring(0, nl2); b.trim(); }

  if (a.length() > 0) {
    strncpy(presetAtoB, a.c_str(), sizeof(presetAtoB) - 1);
    presetAtoB[sizeof(presetAtoB) - 1] = '\0';
  }
  if (b.length() > 0) {
    strncpy(presetBtoA, b.c_str(), sizeof(presetBtoA) - 1);
    presetBtoA[sizeof(presetBtoA) - 1] = '\0';
  }

  Serial.print("Presets cached -> A->B: \"");
  Serial.print(presetAtoB);
  Serial.print("\"  B->A: \"");
  Serial.print(presetBtoA);
  Serial.println("\"");
}

void fetchAndDisplay() {
  Serial.println("Entering fetchAndDisplay()");
  if (!connectWiFi()) return;

  // Refresh the gesture presets while the radio is already up
  fetchPresets();

  String payload = httpGet(statusURL);
  payload.trim();

  if (payload.length() > 0) {
    Serial.print("Payload: \"");
    Serial.print(payload);
    Serial.println("\"");

    if (payload != String(cloudSnapshot)) {
      Serial.println("Cloud message changed - clearing any override.");
      strncpy(cloudSnapshot, payload.c_str(), sizeof(cloudSnapshot) - 1);
      cloudSnapshot[sizeof(cloudSnapshot) - 1] = '\0';
      overrideActive = false;

      if (payload != String(lastMessage)) {
        strncpy(lastMessage, payload.c_str(), sizeof(lastMessage) - 1);
        lastMessage[sizeof(lastMessage) - 1] = '\0';
        showMessage(payload);
      }
    } else if (overrideActive) {
      Serial.println("Override active and cloud unchanged - holding gesture message.");
    } else if (payload != String(lastMessage)) {
      strncpy(lastMessage, payload.c_str(), sizeof(lastMessage) - 1);
      lastMessage[sizeof(lastMessage) - 1] = '\0';
      showMessage(payload);
    } else {
      Serial.println("Message unchanged - skipping display update.");
    }
  } else {
    Serial.println("Status fetch failed.");
  }

  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

void setup() {
  Serial.begin(115200);
  printWakeReason();

  int gesture = detectGesture();   // do this first, while the hand is still moving

  SPI.begin(EPD_CLK, -1, EPD_MOSI);
  if (firstBoot) {
    display.init(115200, true, 2, false);
    firstBoot = false;
  } else {
    display.init(115200, false, 2, false);
  }

  if (gesture == 1)      applyOverride(presetAtoB);
  else if (gesture == 2) applyOverride(presetBtoA);
  else                   fetchAndDisplay();

  rtc_gpio_init(IR_A_PIN);
  rtc_gpio_set_direction(IR_A_PIN, RTC_GPIO_MODE_INPUT_ONLY);
  rtc_gpio_pullup_en(IR_A_PIN);
  rtc_gpio_pulldown_dis(IR_A_PIN);

  rtc_gpio_init(IR_B_PIN);
  rtc_gpio_set_direction(IR_B_PIN, RTC_GPIO_MODE_INPUT_ONLY);
  rtc_gpio_pullup_en(IR_B_PIN);
  rtc_gpio_pulldown_dis(IR_B_PIN);

  esp_sleep_enable_ext1_wakeup(IR_WAKE_MASK, ESP_EXT1_WAKEUP_ANY_LOW);
  esp_sleep_enable_timer_wakeup(60 * 1000000ULL);
  esp_deep_sleep_start();
}

void loop() {}