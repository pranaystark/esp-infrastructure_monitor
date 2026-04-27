#include <Arduino.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <FastLED.h>

// ── Uptime Kuma ───────────────────────────────────
#define API_URL    "https://store.nayeshtal.uk/api/status-page/heartbeat/pranay"

// ── Hardware (Seeed XIAO ESP32C6) ─────────────────
#define NUM_LEDS    3
#define DATA_PIN    0         // XIAO D0 is GPIO 0 (LP_GPIO0)
#define BRIGHTNESS  50
#define RESET_PIN   1         // XIAO D1 is GPIO 1 (LP_GPIO1)

// ── Timing ────────────────────────────────────────
#define CHECK_MS    30000
#define BLINK_FAST  500
#define BLINK_SLOW  1000

CRGB leds[NUM_LEDS];

enum State {
  STATE_ALL_UP,
  STATE_PENDING,
  STATE_DOWN,
  STATE_NO_WIFI,
  STATE_PORTAL
};

State currentState = STATE_NO_WIFI;
unsigned long lastCheck = 0;
unsigned long lastBlink = 0;
unsigned long btnHeld   = 0;
bool blinkOn = false;

void setAll(CRGB color) {
  fill_solid(leds, NUM_LEDS, color);
  FastLED.show();
}

// ── WiFiManager ───────────────────────────────────
void startWiFi() {
  setAll(CRGB::Blue);
  
  WiFiManager wm;
  wm.setConfigPortalTimeout(600);           // 10 minutes
  wm.setTitle("ESP-Uptime");
  wm.setShowInfoUpdate(false);
  wm.setDarkMode(true);
  wm.setShowStaticFields(true);
  wm.setCleanConnect(true);

  wm.setAPCallback([](WiFiManager* mgr) {
    currentState = STATE_PORTAL;
    Serial.println("====================================");
    Serial.println("[WiFi] Portal running!");
    Serial.println("[WiFi] Connect phone/laptop to:");
    Serial.println("       SSID: ESP-Uptime-Setup");
    Serial.println("       (no password)");
    Serial.println("[WiFi] Then open: http://192.168.4.1");
    Serial.println("====================================");
  });

  // autoConnect will create AP if no WiFi, or connect to saved credentials
  bool ok = wm.autoConnect("ESP-Uptime-Setup", "");

  if (ok) {
    Serial.printf("[WiFi] Connected → %s\n", WiFi.localIP().toString().c_str());
    currentState = STATE_ALL_UP;
    setAll(CRGB::Black);
  } else {
    Serial.println("[WiFi] Portal timed out → rebooting");
    delay(1000);
    ESP.restart();
  }
}

// ── BOOT button: hold 3s to wipe saved WiFi ───────
void checkResetButton() {
  if (digitalRead(RESET_PIN) == LOW) {
    if (btnHeld == 0) btnHeld = millis();
    if (millis() - btnHeld >= 3000) {
      Serial.println("[Reset] Wiping WiFi credentials → reboot");
      for (int i = 0; i < 5; i++) {
        setAll(CRGB::White); delay(150);
        setAll(CRGB::Black); delay(150);
      }
      WiFiManager wm;
      wm.resetSettings();
      delay(500);
      ESP.restart();
    }
  } else {
    btnHeld = 0;
  }
}

void checkStatus() {
  if (WiFi.status() != WL_CONNECTED) {
    currentState = STATE_NO_WIFI;
    Serial.println("[WiFi] Lost connection, reconnecting...");
    WiFi.reconnect();
    delay(5000);
    if (WiFi.status() != WL_CONNECTED) startWiFi();
    return;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.useHTTP10(true); // Use HTTP/1.0 for easier parsing without chunked encoding
  http.begin(client, API_URL);
  http.setTimeout(10000);
  http.addHeader("Accept", "application/json");
  http.addHeader("User-Agent", "ESP-Uptime/1.0");
  http.addHeader("Accept-Encoding", "identity");

  int code = http.GET();
  Serial.printf("[HTTP] %d\n", code);

  if (code != 200) {
    Serial.printf("[HTTP] Error: %s\n", http.errorToString(code).c_str());
    http.end();
    return;
  }

  // Read the entire response into a String first
  // This uses more RAM temporarily but guarantees we get the whole payload
  String payload = http.getString();
  
  // End the HTTP connection AFTER reading the string, but BEFORE parsing
  http.end();
  
  // Serial.println(payload); // Uncomment to debug the raw JSON

  JsonDocument filter;
  filter["heartbeatList"] = true;

  JsonDocument doc;
  DeserializationError err = deserializeJson(
    doc, payload,
    DeserializationOption::Filter(filter)
  );

  if (err) {
    Serial.printf("[JSON] Parse error: %s\n", err.c_str());
    return;
  }

  bool anyDown = false, anyPending = false;

  for (JsonPair monitor : doc["heartbeatList"].as<JsonObject>()) {
    JsonArray beats = monitor.value().as<JsonArray>();
    if (beats.size() == 0) continue;

    int status = beats[beats.size() - 1]["status"] | -1;
    const char* msg = beats[beats.size() - 1]["msg"] | "";
    Serial.printf("[monitor %s] status=%d  \"%s\"\n",
                  monitor.key().c_str(), status, msg);

    if (status == 0)                anyDown    = true;
    if (status == 2 || status == 3) anyPending = true;
  }

  if      (anyDown)    currentState = STATE_DOWN;
  else if (anyPending) currentState = STATE_PENDING;
  else                 currentState = STATE_ALL_UP;

  Serial.printf("[state] %s  heap=%lu B\n",
    currentState == STATE_ALL_UP  ? "ALL_UP"  :
    currentState == STATE_PENDING ? "PENDING" : "DOWN",
    (unsigned long)ESP.getFreeHeap());
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n\n[ESP-Uptime] booting...");

  pinMode(RESET_PIN, INPUT_PULLUP);

  FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(BRIGHTNESS);
  FastLED.setCorrection(TypicalLEDStrip);

  for (int i = 0; i < NUM_LEDS; i++) {
    leds[i] = CRGB(20, 20, 20);
    FastLED.show();
    delay(200);
  }
  delay(300);
  setAll(CRGB::Black);

  startWiFi();
  checkStatus();
  lastCheck = millis();
}

void loop() {
  checkResetButton();

  if (millis() - lastCheck >= CHECK_MS) {
    checkStatus();
    lastCheck = millis();
  }

  switch (currentState) {
    case STATE_ALL_UP:
      setAll(CRGB::Green);
      break;

    case STATE_PENDING:
      setAll(CRGB(255, 80, 0));
      break;

    case STATE_DOWN:
      if (millis() - lastBlink >= BLINK_FAST) {
        blinkOn = !blinkOn;
        setAll(blinkOn ? CRGB::Red : CRGB::Black);
        lastBlink = millis();
      }
      break;

    case STATE_NO_WIFI:
      if (millis() - lastBlink >= BLINK_SLOW) {
        blinkOn = !blinkOn;
        setAll(blinkOn ? CRGB::Blue : CRGB::Black);
        lastBlink = millis();
      }
      break;

    case STATE_PORTAL:
      if (millis() - lastBlink >= 800) {
        blinkOn = !blinkOn;
        setAll(blinkOn ? CRGB(128, 0, 128) : CRGB::Black);
        lastBlink = millis();
      }
      break;
  }
}