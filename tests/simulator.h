// The firmware, compiled unchanged, with helpers to run it and to read its replies.
#pragma once
#include "Arduino.h"
#include "prototypes.h"        // made by run_tests.sh, as the Arduino IDE does
#include "firmware.inc"        // a copy of ColdChainLogger.ino

unsigned long simMs = 0;
int simPin[64];
SerialModel Serial;
WiFiModel WiFi;
std::map<std::string, double> simNvs;
std::map<std::string, std::string> simNvsText;
CardModel simCard;
SdModel SD;
ClockModel simClock;
WireModel Wire;
float simRaw = 5.0;
std::deque<float> simRawNext;
double buzzerSeconds = 0;
long simFileClock = 0;

const uint32_t T0 = 1797474600;           // 17 December 2026, 08:00 IST

// Clears what a power cut clears: everything except the card, the clock and the NVS.
inline void clearMemory() {
  deploymentActive = readNow = false;
  lastLogTime = 0;
  productId = runProductId = 0;
  tempOffsetC = DEFAULT_OFFSET_C;
  tzOffsetMin = 0;
  logNum = 0;
  logName[0] = 0;
  firstRow[0] = 0;
  logMade = historyPending = false;
  rtcOk = clockUnset = sensorFault = storageFault = sdReady = false;
  lastSdRetry = 0;
  alarmCauses = alarmSilenced = 0;
  pwFails = 0;
  pwLocked = false;
  resetHistory();
  server = WebServer(80);
  simCard.mounted = false;
  simPin[BUZZER_PIN] = BUZZER_OFF;
  simFileClock = 0;
}
inline void powerCut(unsigned long offMs) {
  simMs += offMs;
  clearMemory();
  setup();
}
inline void newLogger() {                 // a new logger, a blank card and a clock that is set
  simNvs.clear();
  simNvsText.clear();
  simCard = CardModel();
  simClock = ClockModel();
  simClock.set(T0);
  simRaw = 5.2;
  simRawNext.clear();
  clearMemory();
  setup();
}
inline void run(unsigned long ms, unsigned long step = 10) {
  unsigned long end = simMs + ms;
  while (simMs < end) {
    unsigned long before = simMs;
    bool on = simPin[BUZZER_PIN] == BUZZER_ON;
    loop();
    buzzerSeconds += (on ? simMs - before : 0) / 1000.0;
    if (simPin[BUZZER_PIN] == BUZZER_ON) buzzerSeconds += step / 1000.0;
    simMs += step;
  }
}
inline double beepsPerMinute() {          // seconds of sound in the next two minutes, halved
  double before = buzzerSeconds;
  run(120000);
  return (buzzerSeconds - before) / 2;
}
inline std::string field(const std::string& json, const char* key) {
  std::string k = std::string("\"") + key + "\":";
  size_t i = json.find(k);
  if (i == std::string::npos) return "";
  i += k.size();
  return json.substr(i, json.find_first_of(",}", i) - i);
}
inline std::string status(const char* key) {
  return field(server.request("GET /status", {{"t", std::to_string(simClock.time())}}), key);
}
inline std::vector<std::string> logRows() {   // the rows of the current log, without the header
  std::vector<std::string> rows;
  std::string line;
  for (char c : simCard.files[logName]) {
    if (c == '\n') {
      if (!line.empty() && line[0] != 'u') rows.push_back(line);
      line.clear();
    } else if (c != '\r') {
      line += c;
    }
  }
  return rows;
}
inline std::string lastRow() {
  auto r = logRows();
  return r.empty() ? "" : r.back();
}
inline int post(const char* path, std::map<std::string, std::string> a = {}) {
  if (!a.count("pw")) a["pw"] = DASH_PASSWORD;
  server.request(std::string("POST ") + path, a);
  return server.code;
}
inline int deploy() {
  return post("/deploy", {{"t", std::to_string(simClock.time())}, {"tz", "330"}});
}
