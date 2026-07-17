#pragma once
/**
 * TouchVox HTTP Client Helper
 * ────────────────────────────────────────────────────────────────────────────
 * Drop-in for Scheme 1 (Direct Icon Tap) — include this header in your
 * Wokwi sketch, set the three #define values below, then call:
 *
 *   touchvox_syncNTP();           // once in setup(), recommended
 *   touchvox_sendMessage(type, id);  // on every tile tap
 *   touchvox_isAcknowledged(id);     // in loop() to trigger buzz
 *
 * Required libraries (add to wokwi-project.txt or PlatformIO lib_deps):
 *   - ArduinoJson  (Benoit Blanchon, any 6.x / 7.x)
 *   - Built-in: WiFi.h, HTTPClient.h, time.h
 * ────────────────────────────────────────────────────────────────────────────
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <sys/time.h>

// ── Mandatory: set these three before including the header ───────────────────
#ifndef TOUCHVOX_SERVER_URL
  //  No trailing slash.  Replace with your Render URL after deployment.
  #define TOUCHVOX_SERVER_URL   "https://touchvox-dashboard.onrender.com"
#endif

#ifndef TOUCHVOX_ROOM_NUMBER
  #define TOUCHVOX_ROOM_NUMBER  "101"          // e.g. "101", "2B"
#endif

#ifndef TOUCHVOX_PATIENT_NAME
  #define TOUCHVOX_PATIENT_NAME "Patient"      // shown on nurse card
#endif

// ── Optional tuning ───────────────────────────────────────────────────────────
#ifndef TOUCHVOX_TIMEOUT_MS
  #define TOUCHVOX_TIMEOUT_MS   6000           // HTTP request timeout
#endif
#ifndef TOUCHVOX_POLL_INTERVAL_MS
  #define TOUCHVOX_POLL_INTERVAL_MS  1500      // how often to poll /status
#endif

// ── NTP sync ──────────────────────────────────────────────────────────────────
// Call once in setup() — allows the server to compute accurate HTTP lag.
// Without NTP the server still works; the lag column will just show "N/A".
static bool _tv_ntp_synced = false;

inline void touchvox_syncNTP(const char* tz = "UTC0") {
  // Wokwi's virtual network resolves pool.ntp.org correctly.
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  setenv("TZ", tz, 1);
  tzset();

  Serial.print("[TouchVox] NTP sync");
  struct tm ti;
  int tries = 0;
  while (!getLocalTime(&ti, 1000) && tries++ < 20) Serial.print('.');
  _tv_ntp_synced = (tries < 20);
  Serial.println(_tv_ntp_synced ? " OK" : " FAILED — timestamp will be millis()");
}

// Returns Unix epoch in milliseconds (best available precision).
static inline unsigned long long touchvox_nowMs() {
  if (_tv_ntp_synced) {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (unsigned long long)tv.tv_sec * 1000ULL + tv.tv_usec / 1000ULL;
  }
  // Fall-back: millis since boot.  Server detects this (< year-2000 epoch)
  // and marks lag as N/A instead of showing a wrong number.
  return (unsigned long long)millis();
}

// ── Send a patient call ───────────────────────────────────────────────────────
/**
 * Call this the moment a tile is tapped.
 *
 * @param messageType  Human-readable intent — "pain", "water", "nurse",
 *                     "medicine", "toilet", "blanket", etc.
 *                     Displayed on the nurse card.
 * @param messageId    Unique string.  Suggested format:
 *                       "r" + ROOM + "-" + type + "-" + String(millis())
 *                     e.g.  "r101-pain-34821"
 *                     Store it so you can poll /status later.
 * @returns  HTTP status code (200 = queued on server & pushed to dashboard)
 *           -1 on WiFi/network failure
 */
inline int touchvox_sendMessage(const String& messageType,
                                const String& messageId) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[TouchVox] WiFi not connected — message dropped");
    return -1;
  }

  HTTPClient http;
  http.setTimeout(TOUCHVOX_TIMEOUT_MS);
  const String url = String(TOUCHVOX_SERVER_URL) + "/message";
  http.begin(url);
  http.addHeader("Content-Type", "application/json");

  // Build JSON payload
  StaticJsonDocument<256> doc;
  doc["roomNumber"]   = TOUCHVOX_ROOM_NUMBER;
  doc["patientName"]  = TOUCHVOX_PATIENT_NAME;
  doc["messageId"]    = messageId;
  doc["messageType"]  = messageType;
  doc["timestamp"]    = (unsigned long)touchvox_nowMs();   // Unix ms or millis

  String body;
  serializeJson(doc, body);

  Serial.printf("[TouchVox] POST %s\n  body: %s\n", url.c_str(), body.c_str());

  const int code = http.POST(body);

  if (code > 0) {
    Serial.printf("[TouchVox] Response %d: %s\n",
                  code, http.getString().c_str());
  } else {
    Serial.printf("[TouchVox] Request failed: %s\n",
                  HTTPClient::errorToString(code).c_str());
  }

  http.end();
  return code;
}

// ── Poll for nurse acknowledgment ────────────────────────────────────────────
/**
 * Call this in your loop() after sending a message.
 * Returns true the first time the nurse has pressed Acknowledge.
 * Use the result to trigger the confirmation buzz on the wearable.
 *
 * Example pattern:
 *
 *   static String  pendingId     = "";
 *   static bool    waitingForAck = false;
 *   static unsigned long lastPoll = 0;
 *
 *   // on tile tap:
 *   pendingId     = "r101-pain-" + String(millis());
 *   waitingForAck = true;
 *   touchvox_sendMessage("pain", pendingId);
 *
 *   // in loop():
 *   if (waitingForAck && millis() - lastPoll > TOUCHVOX_POLL_INTERVAL_MS) {
 *     lastPoll = millis();
 *     if (touchvox_isAcknowledged(pendingId)) {
 *       waitingForAck = false;
 *       triggerBuzz();          // your confirmation haptic
 *     }
 *   }
 */
inline bool touchvox_isAcknowledged(const String& messageId) {
  if (WiFi.status() != WL_CONNECTED) return false;

  HTTPClient http;
  http.setTimeout(TOUCHVOX_TIMEOUT_MS);
  const String url = String(TOUCHVOX_SERVER_URL) + "/status/" + messageId;
  http.begin(url);

  const int code = http.GET();
  bool acked = false;

  if (code == 200) {
    StaticJsonDocument<128> doc;
    const DeserializationError err = deserializeJson(doc, http.getString());
    if (!err) acked = doc["acknowledged"] | false;
  }

  http.end();
  return acked;
}

// ── Convenience: build a standard message ID ────────────────────────────────
// Returns a string like "r101-pain-34821"
inline String touchvox_makeId(const String& type) {
  return String("r") + TOUCHVOX_ROOM_NUMBER + "-" + type + "-" + String(millis());
}
