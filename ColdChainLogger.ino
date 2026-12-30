/*
  Cold-Chain Temperature Logger - ESP32 firmware

  Board:      ESP32 Dev Module (ESP32-WROOM-32)
  Libraries:  OneWire 2.3.8, DallasTemperature 4.1.0, RTClib (Adafruit) 2.1.4
              (Preferences, WiFi, WebServer, SD, SPI and Wire come with the ESP32 core)
  Wiring:     DS18B20 data -> GPIO 4 (4.7k pull-up to 3.3 V)
              microSD      -> SPI: CS GPIO 5, SCK GPIO 18, MISO GPIO 19, MOSI GPIO 23
              DS3231       -> I2C: SDA GPIO 21, SCL GPIO 22
              Buzzer       -> GPIO 27
  Supply:     DS18B20 adapter, DS3231 and buzzer from 3.3 V. The microSD module from 5 V.
              ESP32 pins must not be taken above 3.6 V. On a 30-pin expansion board, set
              the voltage jumper to 3.3V before the sensor is plugged in.
*/

#include <sys/time.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <SPI.h>
#include <SD.h>
#include <Wire.h>
#include <RTClib.h>
#include <OneWire.h>
#include <DallasTemperature.h>

// ---------- Settings ----------
// Products offered on the dashboard. The safe range of the chosen product decides the
// alarm and the out-of-range mark in the log. Add a line here to add a product.
// A label is written into the log file, so it must not contain a comma.
struct Product {
  const char* label;
  float tempMin;
  float tempMax;
};
const Product PRODUCTS[] = {
  { "Medicine", 2.0, 8.0 },   // WHO range for refrigerated vaccines, 2C to 8C
  { "Milk",     0.0, 4.0 },   // confirm this range against the vendor's equipment
};
const int PRODUCT_COUNT = sizeof(PRODUCTS) / sizeof(PRODUCTS[0]);

// Calibration: a correction added to every reading. The value in use is kept in the
// logger's memory and can be changed on the dashboard between deployments. This is
// its starting value: in an ice-water check (0.0C) the probe read 0.2C, so 0.2 is
// taken off. For a probe that has not been checked, set 0.0 on the dashboard.
const float DEFAULT_OFFSET_C = -0.2;
const float MAX_OFFSET_C = 2.0;           // largest correction accepted, either way

const char* AP_SSID = "coldlogger";
const char* AP_PASSWORD = "logger123";    // Wi-Fi password: change before deployment
// Needed to start or stop logging and to change the product or the calibration.
// Change it as well.
const char* DASH_PASSWORD = "cold1234";

// ---------- Pin config ----------
#define ONE_WIRE_BUS 4
#define SD_CS 5
#define BUZZER_PIN 27
// Level that sounds the buzzer. These values are for a module marked "High level". For
// one marked "Low level", swap HIGH and LOW.
#define BUZZER_ON HIGH
#define BUZZER_OFF LOW

// ---------- Globals ----------
OneWire oneWire(ONE_WIRE_BUS);
DallasTemperature sensors(&oneWire);
RTC_DS3231 rtc;
WebServer server(80);

Preferences prefs;           // settings and deployment state kept through a power cut

bool deploymentActive = false;
bool readNow = false;        // take a reading straight after Deploy or a restart
unsigned long lastLogTime = 0;
const unsigned long LOG_INTERVAL_MS = 60000;

int productId = 0;           // index into PRODUCTS, chosen on the dashboard
int runProductId = 0;        // product of the deployment whose readings are shown
float tempOffsetC = DEFAULT_OFFSET_C;   // calibration in use, set on the dashboard
int tzOffsetMin = 0;         // time zone of the phone that tapped Deploy, minutes from UTC
uint32_t logNum = 0;         // number of this deployment's log file (0: none yet)
char logName[24] = "";       // its name on the SD card, for example /log0001.csv
bool logMade = false;        // this deployment's file has been started (saved setting)
char firstRow[96] = "";      // first row of that file, saved: tells it from other files
bool historyPending = false; // a resumed deployment's rows still have to be read back

bool rtcOk = false;          // DS3231 answered the last time it was asked
bool clockUnset = false;     // DS3231 lost power and has not been set from a phone yet
bool sensorFault = false;    // last DS18B20 read failed
bool storageFault = false;   // SD card missing, or last write failed
bool sdReady = false;        // SD card mounted
unsigned long lastSdRetry = 0;
const unsigned long SD_RETRY_MS = 10000;   // how often a missing card is tried again

// What the alarm sounds for. Each cause is silenced on its own, so silencing a fault
// never hides a temperature alarm that comes after it.
const uint8_t ALARM_TEMPERATURE = 1;
const uint8_t ALARM_SENSOR = 2;
const uint8_t ALARM_STORAGE = 4;
uint8_t alarmCauses = 0;     // causes present at the latest reading
uint8_t alarmSilenced = 0;   // causes that were silenced; each re-arms when it clears
const unsigned long BEEP_PERIOD_MS = 2000;
const unsigned long BEEP_ON_MS = 300;

// Wrong dashboard passwords: after MAX_PW_FAILS in a row, wait PW_LOCK_MS.
const int MAX_PW_FAILS = 5;
const unsigned long PW_LOCK_MS = 60000;
int pwFails = 0;
bool pwLocked = false;
unsigned long pwLockStart = 0;

// Each deployment has its own log file: /log0001.csv, /log0002.csv, and so on.
const char* LOG_HEADER = "unixtime,local_time,temp_c,breach,product,min_c,max_c,cal_c";
const uint32_t MAX_LOG_NUM = 9999;
// Written after a row that was cut short, so that it is never counted as a reading.
const char* BROKEN_MARK = "#broken";
// What a DS18B20 holds after a power-on reset, before it has measured anything. From
// version 4.0.6 the DallasTemperature library reports it as a disconnected sensor.
const float SENSOR_RESET_C = 85.0;
const uint8_t RTC_I2C_ADDRESS = 0x68;
const uint32_t MIN_VALID_TIME = 1700000000UL;   // November 2023: earlier is not a real time
// A log download is sent in pieces of this many bytes.
const size_t DOWNLOAD_PIECE = 1024;
const int MAX_RAM_POINTS = 200;

struct Reading {
  uint32_t unixTime;
  float temp;
  bool breach;
};

Reading ramBuffer[MAX_RAM_POINTS];
int ramHead = 0;
int ramCount = 0;

// Summary of the current deployment, shown on the dashboard.
uint32_t readingCount = 0;
uint32_t breachCount = 0;
bool haveMinMax = false;
float minTemp = 0;
float maxTemp = 0;

// An out-of-range period is a run of readings in a row that are out of range.
const int MAX_PERIODS = 10;  // the dashboard lists the most recent ones
struct Period {
  uint32_t startTime;
  uint32_t endTime;
  uint32_t readings;
  float low;
  float high;
  bool hasTemp;              // at least one reading in the period had a temperature
  bool sensorFault;          // at least one reading in the period was a failed sensor read
};
Period periods[MAX_PERIODS];
int periodNext = 0;
int periodStored = 0;
uint32_t periodCount = 0;
bool periodOpen = false;

// ---------- History kept for the dashboard ----------
void resetHistory() {
  ramHead = 0;
  ramCount = 0;
  readingCount = 0;
  breachCount = 0;
  haveMinMax = false;
  periodNext = 0;
  periodStored = 0;
  periodCount = 0;
  periodOpen = false;
}

// Adds one reading to the graph buffer, the summary and the out-of-range periods.
// valid is false for a failed sensor read, which has no temperature.
void noteReading(uint32_t ts, bool valid, float tempC, bool breach) {
  readingCount++;
  if (valid) {
    if (!haveMinMax || tempC < minTemp) minTemp = tempC;
    if (!haveMinMax || tempC > maxTemp) maxTemp = tempC;
    haveMinMax = true;
    ramBuffer[ramHead].unixTime = ts;
    ramBuffer[ramHead].temp = tempC;
    ramBuffer[ramHead].breach = breach;
    ramHead = (ramHead + 1) % MAX_RAM_POINTS;
    if (ramCount < MAX_RAM_POINTS) ramCount++;
  }

  if (!breach) {
    periodOpen = false;
    return;
  }
  breachCount++;
  Period* p;
  if (!periodOpen) {
    periodOpen = true;
    periodCount++;
    p = &periods[periodNext];
    periodNext = (periodNext + 1) % MAX_PERIODS;
    if (periodStored < MAX_PERIODS) periodStored++;
    p->startTime = ts;
    p->readings = 0;
    p->low = 0;
    p->high = 0;
    p->hasTemp = false;
    p->sensorFault = false;
  } else {
    p = &periods[(periodNext - 1 + MAX_PERIODS) % MAX_PERIODS];
  }
  p->endTime = ts;
  p->readings++;
  if (valid) {
    if (!p->hasTemp || tempC < p->low) p->low = tempC;
    if (!p->hasTemp || tempC > p->high) p->high = tempC;
    p->hasTemp = true;
  } else {
    p->sensorFault = true;
  }
}

// ---------- SD card and log file ----------
// True if the file on the card is this deployment's own. Its own file begins with the
// heading line and the first row written to it, as far as they reached the card.
bool isOwnLog() {
  File f = SD.open(logName, FILE_READ);
  if (!f) return true;                       // not on this card: it will be made
  char text[200];
  size_t got = f.read((uint8_t*)text, sizeof(text) - 1);
  f.close();
  text[got] = 0;
  if (firstRow[0] == 0) return got == 0;     // nothing has been written yet
  char own[200];
  snprintf(own, sizeof(own), "%s\r\n%s\r\n", LOG_HEADER, firstRow);
  size_t same = 0;
  while (text[same] && text[same] == own[same]) same++;
  return text[same] == 0 || own[same] == 0
         || strncmp(text + same, BROKEN_MARK, strlen(BROKEN_MARK)) == 0;
}

// If the card was changed for one with another deployment's file of the same name, leaves
// that file alone: the next row then goes to the first free file number.
void checkOwnLog() {
  if (!logMade || isOwnLog()) return;
  logMade = false;
  prefs.putBool("logmade", false);
  historyPending = false;
}

// Mounts the SD card. Used at start-up, and again whenever the card was missing or a
// write failed, so a card that is put back is picked up without a restart.
bool mountSd() {
  SD.end();
  sdReady = SD.begin(SD_CS);
  if (sdReady && !deploymentActive) storageFault = false;
  if (sdReady && (deploymentActive || historyPending)) checkOwnLog();
  if (sdReady && historyPending) {
    // The card was not ready when a deployment resumed: read its rows back now.
    historyPending = false;
    if (SD.exists(logName)) {
      resetHistory();
      rebuildFromLog();
    }
  }
  return sdReady;
}

void setLogName() {
  snprintf(logName, sizeof(logName), "/log%04lu.csv", (unsigned long)logNum);
}

// Ends a broken last row, left by a power cut, so that the next row starts on a new line.
// The mark keeps the broken row out of the dashboard's history.
void endBrokenRow() {
  File f = SD.open(logName, FILE_READ);
  if (!f) return;
  uint32_t fileSize = f.size();
  uint8_t last = '\n';
  if (fileSize > 0) {
    f.seek(fileSize - 1);
    f.read(&last, 1);
  }
  f.close();
  if (last == '\n') return;
  File a = SD.open(logName, FILE_APPEND);
  if (a) {
    a.println(BROKEN_MARK);
    a.close();
  }
}

// Opens this deployment's log file for adding a row. The first time, it moves on to
// the first file number that is free on the card.
File openLogForAppend() {
  if (!sdReady && !mountSd()) return File();
  if (!logMade) {
    while (logNum < MAX_LOG_NUM && SD.exists(logName)) {
      logNum++;
      setLogName();
    }
    prefs.putUInt("lognum", logNum);
  }
  File f = SD.open(logName, FILE_APPEND);
  if (f && !logMade) {
    logMade = true;
    prefs.putBool("logmade", true);
  }
  return f;
}

// Adds one row to the log and reads it back from the card. The header row goes in first if
// the file is empty, and the mark if the file ends in a row that was cut short. The
// read-back is needed because the card library reports no error when a full or worn-out
// card does not take the data. Returns true if the row is on the card.
bool saveRow(const char* row) {
  if (!sdReady && !mountSd()) return false;
  File f = openLogForAppend();
  if (!f) return false;
  f.close();                       // the file is on the card now, so its size can be read
  f = SD.open(logName, FILE_READ);
  if (!f) return false;
  size_t sizeBefore = f.size();
  bool cutShort = false;           // the file ends in a broken row
  if (sizeBefore > 0) {
    uint8_t last = 0;
    f.seek(sizeBefore - 1);
    f.read(&last, 1);
    cutShort = last != '\n';
  }
  f.close();
  if (sizeBefore == 0) {           // a new file: remember the row that it begins with
    snprintf(firstRow, sizeof(firstRow), "%s", row);
    prefs.putString("firstrow", firstRow);
  }

  f = SD.open(logName, FILE_APPEND);
  if (!f) return false;
  if (cutShort) f.println(BROKEN_MARK);
  if (sizeBefore < strlen(LOG_HEADER) + 2) f.println(LOG_HEADER);
  f.println(row);
  f.close();

  char back[100];
  size_t rowLen = strlen(row);
  size_t want = rowLen + 2;        // the row and its line ending
  bool saved = false;
  f = SD.open(logName, FILE_READ);
  if (f) {
    size_t sizeNow = f.size();
    if (want <= sizeof(back) && sizeNow >= sizeBefore + want && f.seek(sizeNow - want)) {
      size_t got = f.read((uint8_t*)back, want);
      saved = got == want && memcmp(back, row, rowLen) == 0 && back[want - 1] == '\n';
    }
    f.close();
  }
  return saved;
}

// One row of the log file: unixtime,local_time,temp_c,breach,product,min_c,max_c,cal_c
// Only the first four fields are needed to rebuild the dashboard's history.
void parseLogLine(const char* line) {
  if (line[0] < '0' || line[0] > '9') return;   // header, or a damaged row
  if (strchr(line, '#')) return;                // a row that was cut short
  const char* c1 = strchr(line, ',');
  const char* c2 = c1 ? strchr(c1 + 1, ',') : NULL;
  const char* c3 = c2 ? strchr(c2 + 1, ',') : NULL;
  if (!c3) return;
  uint32_t ts = strtoul(line, NULL, 10);
  bool valid = strncmp(c2 + 1, "ERR", 3) != 0;
  float tempC = valid ? atof(c2 + 1) : 0;
  noteReading(ts, valid, tempC, c3[1] == '1');
}

// After a restart: read this deployment's rows back from its log file, so the
// dashboard shows the same graph, summary and periods as before the power cut.
void rebuildFromLog() {
  endBrokenRow();             // power may have been lost in the middle of writing a row
  File f = SD.open(logName, FILE_READ);
  if (!f) return;

  char line[96];
  int len = 0;
  uint8_t chunk[256];
  int n;
  while ((n = f.read(chunk, sizeof(chunk))) > 0) {
    for (int i = 0; i < n; i++) {
      char c = (char)chunk[i];
      if (c == '\n') {
        line[len] = 0;
        parseLogLine(line);
        len = 0;
      } else if (c != '\r' && len < (int)sizeof(line) - 1) {
        line[len++] = c;
      }
    }
  }
  f.close();
}

// ---------- Clock ----------
// Reads the time from the DS3231, or returns 0 if there is no time that can be trusted.
// The clock library does not report a failed read, so the module is first asked to
// answer, and the time is read twice and has to agree. A module that has stopped
// answering is looked for again each time.
uint32_t readClock() {
  Wire.beginTransmission(RTC_I2C_ADDRESS);
  if (Wire.endTransmission() != 0) {
    rtcOk = false;
    return 0;
  }
  if (!rtcOk) {
    rtcOk = rtc.begin();      // it is back: start it again
    if (!rtcOk) return 0;
  }
  clockUnset = rtc.lostPower();
  if (clockUnset) return 0;
  uint32_t first = rtc.now().unixtime();
  uint32_t second = rtc.now().unixtime();
  if (first < MIN_VALID_TIME && second >= first && second - first <= 1) {
    clockUnset = true;        // it runs, but with an old date: a phone has to set it
    return 0;
  }
  if (first < MIN_VALID_TIME || second < first || second - first > 1) {
    rtcOk = false;
    return 0;
  }
  return second;
}

// The SD card library dates the files from the ESP32's own clock, which starts at 1970
// each time the logger is switched on. This sets it to local time from the DS3231.
void setFileClock(uint32_t ts) {
  struct timeval now = {};
  now.tv_sec = (long)ts + tzOffsetMin * 60L;
  settimeofday(&now, NULL);
}

// ---------- Setup ----------
void setup() {
  Serial.begin(115200);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, BUZZER_OFF);

  sensors.begin();

  rtc.begin();                // starts the I2C bus as well
  readClock();
  if (!rtcOk) {
    Serial.println("RTC not found. Check wiring.");
  } else if (clockUnset) {
    // The clock is set from the phone the next time the dashboard is opened.
    Serial.println("RTC lost power: waiting for the dashboard to set the clock.");
  }

  if (mountSd()) {
    Serial.println("SD card ready.");
  } else {
    // The card is tried again every few seconds (see serviceLogger).
    Serial.println("SD card init failed. Check wiring and card format (FAT32).");
    storageFault = true;
  }

  // Saved settings, and a deployment that was running when the power went off.
  prefs.begin("logger", false);
  productId = prefs.getUChar("product", 0);
  if (productId >= PRODUCT_COUNT) productId = 0;
  runProductId = productId;
  tzOffsetMin = prefs.getInt("tz", 0);
  tempOffsetC = prefs.getFloat("offset", DEFAULT_OFFSET_C);
  if (!(tempOffsetC >= -MAX_OFFSET_C && tempOffsetC <= MAX_OFFSET_C)) {
    tempOffsetC = DEFAULT_OFFSET_C;
  }
  logNum = prefs.getUInt("lognum", 0);
  if (logNum > MAX_LOG_NUM) logNum = MAX_LOG_NUM;
  setLogName();
  logMade = prefs.getBool("logmade", false);
  prefs.getString("firstrow", firstRow, sizeof(firstRow));
  deploymentActive = prefs.getBool("deployed", false);
  if (deploymentActive) {
    if (sdReady) checkOwnLog();
    if (sdReady && logMade && SD.exists(logName)) rebuildFromLog();
    historyPending = logMade && !sdReady;   // read the rows back once the card is there
    readNow = true;
    Serial.println("Deployment resumed after restart.");
  }

  WiFi.softAP(AP_SSID, AP_PASSWORD);
  Serial.print("AP started. IP address: ");
  Serial.println(WiFi.softAPIP());

  setupRoutes();
  server.begin();
  Serial.println("Web server started.");
}

// ---------- Main loop ----------
void loop() {
  server.handleClient();
  serviceLogger();
}

// True while there is a cause for the alarm that has not been silenced.
bool alarmSounding() {
  return (alarmCauses & ~alarmSilenced) != 0;
}

// The logger's own work: the SD card, the readings and the buzzer. It is also called
// between the pieces of a log download, so a long download does not hold it up.
void serviceLogger() {
  // A card that is missing is tried again every few seconds.
  if (!sdReady && millis() - lastSdRetry >= SD_RETRY_MS) {
    lastSdRetry = millis();
    if (mountSd()) {
      Serial.println("SD card ready.");
      if (!deploymentActive) storageFault = false;
    }
  }

  if (deploymentActive && (readNow || millis() - lastLogTime >= LOG_INTERVAL_MS)) {
    readNow = false;
    lastLogTime = millis();
    takeReadingAndLog();
  }

  // Repeating beep while an alarm is active and has not been silenced.
  bool beep = alarmSounding() && (millis() % BEEP_PERIOD_MS < BEEP_ON_MS);
  digitalWrite(BUZZER_PIN, beep ? BUZZER_ON : BUZZER_OFF);
}

// ---------- Core reading + logging ----------
void takeReadingAndLog() {
  sensors.requestTemperatures();
  float rawC = sensors.getTempCByIndex(0);
  // 85.0 is what the sensor holds after a power-on reset, not a measurement. Read
  // again, and if it does not change treat it as a failed read. If the sensor did not
  // answer, look for it again: the library otherwise finds sensors only at start-up.
  for (int retry = 0; retry < 2 && (rawC == SENSOR_RESET_C
       || rawC == DEVICE_DISCONNECTED_C); retry++) {
    if (rawC == DEVICE_DISCONNECTED_C) sensors.begin();
    sensors.requestTemperatures();
    rawC = sensors.getTempCByIndex(0);
  }
  sensorFault = (rawC == DEVICE_DISCONNECTED_C || rawC == SENSOR_RESET_C);
  float tempC = rawC + tempOffsetC;     // calibrated reading

  // Time 0 marks a reading taken while the clock was missing or not yet set.
  uint32_t ts = readClock();
  if (ts) setFileClock(ts);
  // A failed sensor read counts as a breach: the temperature is unknown,
  // so it cannot be called safe.
  bool breach = sensorFault || tempC < PRODUCTS[productId].tempMin
                || tempC > PRODUCTS[productId].tempMax;

  // The same moment as a date and time in the time zone of the phone that tapped Deploy.
  char when[32] = "";
  if (ts) {
    DateTime local((uint32_t)((long)ts + tzOffsetMin * 60L));
    snprintf(when, sizeof(when), "%04d-%02d-%02d %02d:%02d:%02d", local.year(),
             local.month(), local.day(), local.hour(), local.minute(), local.second());
  }

  // The row is built first and written in one go. It names the product, its safe
  // range and the calibration, so the row can be understood from the file alone.
  char temp[12] = "ERR";
  if (!sensorFault) snprintf(temp, sizeof(temp), "%.2f", tempC);
  char row[96];
  snprintf(row, sizeof(row), "%lu,%s,%s,%d,%s,%.1f,%.1f,%.1f", (unsigned long)ts, when,
           temp, breach ? 1 : 0, PRODUCTS[productId].label, PRODUCTS[productId].tempMin,
           PRODUCTS[productId].tempMax, tempOffsetC);

  storageFault = !saveRow(row);
  if (storageFault) {
    sdReady = false;   // mount the card again before the next write
    Serial.println("SD card write failed.");
  }

  noteReading(ts, !sensorFault, tempC, breach);
  if (sensorFault) {
    Serial.println("Sensor read failed.");
  } else {
    Serial.printf("Logged: %lu, %.2f C, breach=%d\n", (unsigned long)ts, tempC, breach);
  }

  // The alarm sounds until its cause clears or Silence is tapped.
  alarmCauses = 0;
  if (sensorFault) {
    alarmCauses |= ALARM_SENSOR;
  } else if (breach) {
    alarmCauses |= ALARM_TEMPERATURE;
  }
  if (storageFault) alarmCauses |= ALARM_STORAGE;
  alarmSilenced &= alarmCauses;   // a cause that has cleared will sound again next time
}

// ---------- Web routes ----------
void setupRoutes() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/deploy", HTTP_POST, handleDeploy);
  server.on("/end", HTTP_POST, handleEnd);
  server.on("/product", HTTP_POST, handleProduct);
  server.on("/calibration", HTTP_POST, handleCalibration);
  server.on("/silence", HTTP_POST, handleSilence);
  server.on("/data", HTTP_GET, handleData);
  server.on("/periods", HTTP_GET, handlePeriods);
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/download", HTTP_GET, handleDownload);
}

// The dashboard sends the phone's clock (Unix time, UTC) with its requests.
void setClockFromRequest() {
  if (!rtcOk || !server.hasArg("t")) return;
  uint32_t phoneTime = strtoul(server.arg("t").c_str(), NULL, 10);
  if (phoneTime > MIN_VALID_TIME) {
    rtc.adjust(DateTime(phoneTime));
    clockUnset = false;
  }
}

// Checks the dashboard password sent with a request and answers the request if it is
// wrong. Returns true if the request may go ahead.
bool checkPassword() {
  if (pwLocked && millis() - pwLockStart < PW_LOCK_MS) {
    server.send(429, "application/json", "{\"error\":\"locked\"}");
    return false;
  }
  pwLocked = false;
  if (server.arg("pw") == DASH_PASSWORD) {
    pwFails = 0;
    return true;
  }
  pwFails++;
  if (pwFails >= MAX_PW_FAILS) {
    pwFails = 0;
    pwLocked = true;
    pwLockStart = millis();
  }
  server.send(403, "application/json", "{\"error\":\"password\"}");
  return false;
}

void handleDeploy() {
  if (!checkPassword()) return;
  if (!deploymentActive) {
    readClock();             // finds a clock module that has been plugged back in
    setClockFromRequest();   // every deployment starts with a correct clock
    if (server.hasArg("tz")) {
      int tz = atoi(server.arg("tz").c_str());
      if (tz >= -720 && tz <= 840) tzOffsetMin = tz;
    }
    prefs.putInt("tz", tzOffsetMin);

    // A new log file for this deployment. It is created with the first reading.
    if (logNum < MAX_LOG_NUM) logNum++;
    setLogName();
    logMade = false;
    historyPending = false;
    prefs.putUInt("lognum", logNum);
    prefs.putBool("logmade", false);
    firstRow[0] = 0;
    prefs.putString("firstrow", "");

    resetHistory();
    runProductId = productId;
    alarmCauses = 0;
    alarmSilenced = 0;
    deploymentActive = true;
    prefs.putBool("deployed", true);
    readNow = true;
  }
  server.send(200, "application/json", "{\"status\":\"deployed\"}");
}

void handleEnd() {
  if (!checkPassword()) return;
  deploymentActive = false;
  prefs.putBool("deployed", false);
  alarmCauses = 0;
  alarmSilenced = 0;
  periodOpen = false;
  server.send(200, "application/json", "{\"status\":\"ended\"}");
}

// The product can be changed only between deployments, so one deployment
// is always judged against one safe range.
void handleProduct() {
  if (!checkPassword()) return;
  if (deploymentActive) {
    server.send(409, "application/json", "{\"error\":\"deployed\"}");
    return;
  }
  String idArg = server.arg("id");
  int id = (idArg.length() == 1 && isdigit(idArg[0])) ? idArg[0] - '0' : -1;
  if (id < 0 || id >= PRODUCT_COUNT) {
    server.send(400, "application/json", "{\"error\":\"product\"}");
    return;
  }
  productId = id;
  prefs.putUChar("product", (uint8_t)id);
  server.send(200, "application/json", "{\"status\":\"ok\"}");
}

// The calibration can be changed only between deployments, so one deployment is
// always corrected by one value. It is kept to one decimal place.
void handleCalibration() {
  if (!checkPassword()) return;
  if (deploymentActive) {
    server.send(409, "application/json", "{\"error\":\"deployed\"}");
    return;
  }
  String arg = server.arg("c");
  char* end = NULL;
  float value = strtof(arg.c_str(), &end);
  bool isNumber = arg.length() > 0 && end != arg.c_str() && *end == 0;
  if (!isNumber || !(value >= -MAX_OFFSET_C && value <= MAX_OFFSET_C)) {
    server.send(400, "application/json", "{\"error\":\"calibration\"}");
    return;
  }
  tempOffsetC = lroundf(value * 10) / 10.0f;
  prefs.putFloat("offset", tempOffsetC);
  server.send(200, "application/json", "{\"status\":\"ok\"}");
}

// Silences only what is sounding now. With no alarm it does nothing, so it cannot mute an
// alarm that has not happened yet.
void handleSilence() {
  alarmSilenced |= alarmCauses;
  server.send(200, "application/json", "{\"status\":\"silenced\"}");
}

const char* jsonBool(bool value) {
  return value ? "true" : "false";
}

// The replies below are written out by hand, so they can never be cut short by a
// fixed-size JSON buffer.
void handleStatus() {
  if (!rtcOk || clockUnset) {
    readClock();             // the module may have been plugged back in
    if (clockUnset) setClockFromRequest();   // it lost power: set it from the phone
  }

  String out;
  out.reserve(700);
  char part[200];

  snprintf(part, sizeof(part), "{\"deploymentActive\":%s,\"productId\":%d,"
           "\"productLabel\":\"%s\",\"tempMin\":%.2f,\"tempMax\":%.2f,\"products\":[",
           jsonBool(deploymentActive), productId, PRODUCTS[productId].label,
           PRODUCTS[productId].tempMin, PRODUCTS[productId].tempMax);
  out += part;
  for (int i = 0; i < PRODUCT_COUNT; i++) {
    snprintf(part, sizeof(part), "%s{\"label\":\"%s\",\"min\":%.2f,\"max\":%.2f}",
             i ? "," : "", PRODUCTS[i].label, PRODUCTS[i].tempMin, PRODUCTS[i].tempMax);
    out += part;
  }

  snprintf(part, sizeof(part), "],\"sensorFault\":%s,\"storageFault\":%s,"
           "\"clockFault\":%s,\"alarmSounding\":%s,\"readingCount\":%lu,"
           "\"breachCount\":%lu,\"periodCount\":%lu",
           jsonBool(sensorFault), jsonBool(storageFault),
           jsonBool(!rtcOk || clockUnset), jsonBool(alarmSounding()),
           (unsigned long)readingCount, (unsigned long)breachCount,
           (unsigned long)periodCount);
  out += part;

  snprintf(part, sizeof(part), ",\"calibration\":%.1f", tempOffsetC);
  out += part;
  // The readings belong to this product, even if another one has been chosen since.
  snprintf(part, sizeof(part), ",\"runLabel\":\"%s\",\"runMin\":%.2f,\"runMax\":%.2f",
           PRODUCTS[runProductId].label, PRODUCTS[runProductId].tempMin,
           PRODUCTS[runProductId].tempMax);
  out += part;
  if (logNum > 0) {
    snprintf(part, sizeof(part), ",\"logFile\":\"%s\"", logName + 1);
    out += part;
  }
  if (haveMinMax) {
    snprintf(part, sizeof(part), ",\"minTemp\":%.2f,\"maxTemp\":%.2f", minTemp, maxTemp);
    out += part;
  }
  if (ramCount > 0) {
    int latestIdx = (ramHead - 1 + MAX_RAM_POINTS) % MAX_RAM_POINTS;
    snprintf(part, sizeof(part),
             ",\"latestTemp\":%.2f,\"latestTime\":%lu,\"latestBreach\":%s",
             ramBuffer[latestIdx].temp, (unsigned long)ramBuffer[latestIdx].unixTime,
             jsonBool(ramBuffer[latestIdx].breach));
    out += part;
  }

  out += "}";
  server.send(200, "application/json", out);
}

void handleData() {
  String out;
  out.reserve(ramCount * 48 + 16);
  out += "{\"readings\":[";

  char item[64];
  int startIdx = (ramHead - ramCount + MAX_RAM_POINTS) % MAX_RAM_POINTS;
  for (int i = 0; i < ramCount; i++) {
    int idx = (startIdx + i) % MAX_RAM_POINTS;
    snprintf(item, sizeof(item), "%s{\"t\":%lu,\"v\":%.2f,\"b\":%s}",
             i ? "," : "", (unsigned long)ramBuffer[idx].unixTime,
             ramBuffer[idx].temp, jsonBool(ramBuffer[idx].breach));
    out += item;
  }

  out += "]}";
  server.send(200, "application/json", out);
}

// The most recent out-of-range periods, oldest first.
void handlePeriods() {
  String out;
  out.reserve(periodStored * 150 + 16);
  out += "{\"periods\":[";

  char item[200];
  int startIdx = (periodNext - periodStored + MAX_PERIODS) % MAX_PERIODS;
  for (int i = 0; i < periodStored; i++) {
    const Period& p = periods[(startIdx + i) % MAX_PERIODS];
    bool open = periodOpen && i == periodStored - 1;
    snprintf(item, sizeof(item), "%s{\"start\":%lu,\"end\":%lu,\"open\":%s,"
             "\"readings\":%lu,\"hasTemp\":%s,\"low\":%.2f,\"high\":%.2f,\"fault\":%s}",
             i ? "," : "",
             (unsigned long)p.startTime, (unsigned long)p.endTime, jsonBool(open),
             (unsigned long)p.readings, jsonBool(p.hasTemp), p.low, p.high,
             jsonBool(p.sensorFault));
    out += item;
  }

  out += "]}";
  server.send(200, "application/json", out);
}

// Sends the log file of the current (or most recent) deployment. The file goes out in
// small pieces, and between pieces the logger carries on with its readings and the
// buzzer. The file is opened for each piece and closed again before anything else is
// done, so it is never open twice. Rows added while the download runs are not part of
// it; the next download has them.
void handleDownload() {
  File f;
  if (logNum > 0 && (sdReady || mountSd())) f = SD.open(logName, FILE_READ);
  if (!f) {
    server.send(404, "text/plain", "No log file to download.");
    return;
  }
  uint32_t total = f.size();
  f.close();

  server.setContentLength(total);
  server.send(200, "text/csv", "");
  static uint8_t piece[DOWNLOAD_PIECE];
  uint32_t sent = 0;
  while (sent < total && server.client().connected()) {
    f = SD.open(logName, FILE_READ);
    if (!f) break;
    size_t want = (total - sent < sizeof(piece)) ? (total - sent) : sizeof(piece);
    size_t got = f.seek(sent) ? f.read(piece, want) : 0;
    f.close();
    if (got == 0) break;
    server.sendContent((const char*)piece, got);
    sent += got;
    serviceLogger();
  }
}

// The dashboard page is kept in flash and sent from there, so opening the dashboard
// does not copy the page into working memory. Its text is at the end of this file.
extern const char INDEX_HTML[];

void handleRoot() {
  server.send_P(200, "text/html", INDEX_HTML);
}

// ---------- HTML page ----------
const char INDEX_HTML[] PROGMEM = R"HTMLPAGE(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Cold Chain Logger</title>
<style>
  * { box-sizing: border-box; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Arial, sans-serif;
    margin: 0;
    padding: 0;
    background: #eef1f5;
    color: #1a1a1a;
  }
  header {
    background: #16324f;
    color: white;
    padding: 20px 20px 24px 20px;
  }
  header h1 {
    font-size: 19px;
    margin: 0 0 4px 0;
    font-weight: 600;
  }
  header .subtitle {
    font-size: 13px;
    color: #a9bdd4;
  }
  .container {
    padding: 16px;
    max-width: 700px;
    margin: 0 auto;
  }
  .card {
    background: white;
    border-radius: 12px;
    padding: 18px;
    margin-bottom: 14px;
    box-shadow: 0 1px 3px rgba(0,0,0,0.08);
  }
  .status-row {
    display: flex;
    align-items: center;
    gap: 10px;
    margin-bottom: 14px;
  }
  .status-dot {
    width: 12px;
    height: 12px;
    border-radius: 50%;
    flex-shrink: 0;
  }
  .status-dot.idle { background: #9aa1a8; }
  .status-dot.ok { background: #1f9254; }
  .status-dot.breach { background: #d6342c; }
  .status-text {
    font-weight: 600;
    font-size: 15px;
  }
  .status-text.idle { color: #5a6269; }
  .status-text.ok { color: #1f9254; }
  .status-text.breach { color: #d6342c; }
  .reading-value {
    font-size: 42px;
    font-weight: 700;
    line-height: 1;
    margin-bottom: 4px;
  }
  .reading-time {
    font-size: 13px;
    color: #777;
    margin-bottom: 10px;
  }
  .range-badge {
    display: inline-block;
    font-size: 13px;
    color: #16324f;
    background: #e4ecf5;
    padding: 5px 12px;
    border-radius: 20px;
    font-weight: 500;
  }
  .summary {
    font-size: 13px;
    color: #444;
    margin-top: 12px;
    line-height: 1.5;
  }
  .summary:empty { display: none; }
  .product-row {
    display: flex;
    align-items: center;
    gap: 10px;
    margin-top: 16px;
    font-size: 14px;
    font-weight: 600;
    color: #444;
  }
  select {
    flex: 1;
    padding: 10px;
    font-size: 15px;
    border: 1px solid #c5ccd3;
    border-radius: 8px;
    background: white;
    color: #1a1a1a;
  }
  select:disabled { opacity: 0.6; }
  .cal-row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 10px;
    margin-top: 12px;
    font-size: 14px;
    font-weight: 600;
    color: #444;
  }
  .periods {
    font-size: 14px;
    line-height: 1.6;
    color: #1a1a1a;
    white-space: pre-line;
  }
  .button-row {
    display: flex;
    gap: 10px;
  }
  button {
    flex: 1;
    padding: 14px;
    font-size: 15px;
    font-weight: 600;
    border: none;
    border-radius: 8px;
    cursor: pointer;
  }
  .cal-btn {
    flex: none;
    padding: 8px 14px;
    font-size: 14px;
    background: #e4ecf5;
    color: #16324f;
  }
  .deploy-btn { background: #198754; color: white; }
  .end-btn { background: #dc3545; color: white; }
  .silence-btn {
    display: none;
    width: 100%;
    margin-top: 10px;
    background: #16324f;
    color: white;
  }
  button:disabled { opacity: 0.4; cursor: not-allowed; }
  .card h2 {
    font-size: 14px;
    font-weight: 600;
    color: #444;
    margin: 0 0 12px 0;
    text-transform: uppercase;
    letter-spacing: 0.4px;
  }
  canvas {
    width: 100%;
    height: 340px;
    display: block;
  }
  .meta-note {
    font-size: 12px;
    color: #888;
    margin-top: 10px;
  }
  .warning {
    font-size: 13px;
    font-weight: 600;
    color: #d6342c;
    margin-top: 12px;
    white-space: pre-line;
  }
  .warning:empty { display: none; }
  a.download {
    display: inline-block;
    margin-top: 4px;
    font-size: 14px;
    color: #16324f;
    font-weight: 600;
    text-decoration: none;
  }
  a.download:active { opacity: 0.7; }
</style>
</head>
<body>

<header>
  <h1>Cold Chain Logger</h1>
  <div class="subtitle">ESP32 based temperature monitoring</div>
</header>

<div class="container">

  <div class="card">
    <div class="status-row">
      <div class="status-dot idle" id="statusDot"></div>
      <div class="status-text idle" id="statusText">Loading status...</div>
    </div>
    <div class="reading-value" id="latestReading">--</div>
    <div class="reading-time" id="latestTime">--</div>
    <div class="range-badge" id="rangeBadge">Safe range: --</div>
    <div class="summary" id="summary"></div>
    <div class="warning" id="warning"></div>
    <div class="product-row">
      <label for="productSelect">Product</label>
      <select id="productSelect" onchange="setProduct()"></select>
    </div>
    <div class="cal-row">
      <span>Calibration: <span id="calValue">--</span></span>
      <button class="cal-btn" id="calBtn" onclick="setCalibration()">Change</button>
    </div>
    <div class="warning" id="notice"></div>
    <div style="margin-top: 16px;" class="button-row">
      <button class="deploy-btn" id="deployBtn" onclick="deploy()">Deploy</button>
      <button class="end-btn" id="endBtn"
              onclick="endDeployment()">End Deployment</button>
    </div>
    <button class="silence-btn" id="silenceBtn"
            onclick="silenceAlarm()">Silence alarm</button>
  </div>

  <div class="card">
    <h2>Temperature History</h2>
    <canvas id="chart"></canvas>
    <div class="meta-note">Graph shows the most recent readings held in memory, with the
      times of the first, middle and last one. The full record is in the log file.</div>
    <a class="download" id="downloadLink" href="/download"
       download="log.csv">Download CSV log</a>
  </div>

  <div class="card">
    <h2>Out-of-range periods</h2>
    <div class="periods" id="periods">--</div>
  </div>

</div>

<script>
let tempMin = 0, tempMax = 0;   // safe range of the readings that are shown
let calibration = 0;       // correction the logger adds to every reading, in C
let dashPassword = null;   // asked for once, kept only while this page is open

function clockTime(ts) {
  const options = { hour: '2-digit', minute: '2-digit' };
  return new Date(ts * 1000).toLocaleTimeString([], options);
}
function dayOf(ts) {
  return new Date(ts * 1000).toLocaleDateString([], { day: 'numeric', month: 'short' });
}

async function fetchStatus() {
  const dot = document.getElementById('statusDot');
  const text = document.getElementById('statusText');
  const deployBtn = document.getElementById('deployBtn');
  const endBtn = document.getElementById('endBtn');

  let data;
  try {
    // The clock of this phone goes with the request so the logger can recover its own.
    const res = await fetch('/status?t=' + Math.floor(Date.now() / 1000));
    data = await res.json();
  } catch (e) {
    dot.className = 'status-dot idle';
    text.className = 'status-text idle';
    text.innerText = 'Connection to logger lost';
    return;
  }
  // After a deployment another product can be chosen. The readings on the page keep the
  // safe range they were judged by.
  const haveRun = data.readingCount > 0;
  tempMin = haveRun ? data.runMin : data.tempMin;
  tempMax = haveRun ? data.runMax : data.tempMax;
  const otherProduct = haveRun && data.runLabel !== data.productLabel;

  document.getElementById('downloadLink').download = data.logFile || 'log.csv';
  document.getElementById('rangeBadge').innerText =
    (otherProduct ? 'Safe range of these readings (' + data.runLabel + '): '
      : 'Safe range: ') + tempMin.toFixed(1) + ' to ' + tempMax.toFixed(1) + ' C';

  const warnings = [];
  if (data.storageFault) {
    warnings.push('Warning: SD card error. Readings are not being saved.');
  }
  if (data.clockFault) {
    warnings.push('Warning: clock (RTC) not found. Readings are saved with a time of 0.');
  }
  document.getElementById('warning').innerText = warnings.join('\n');
  document.getElementById('silenceBtn').style.display =
    data.alarmSounding ? 'block' : 'none';

  // Product choice: can be changed only while no deployment is running.
  const select = document.getElementById('productSelect');
  if (select.options.length !== data.products.length) {
    select.innerHTML = '';
    data.products.forEach((p, i) => {
      const option = document.createElement('option');
      option.value = i;
      option.innerText = p.label + ' (' + p.min.toFixed(1) + ' to ' +
        p.max.toFixed(1) + ' C)';
      select.appendChild(option);
    });
  }
  if (document.activeElement !== select) select.value = data.productId;
  select.disabled = data.deploymentActive;

  // Calibration: like the product, it can be changed only between deployments.
  calibration = data.calibration;
  document.getElementById('calValue').innerText =
    (calibration > 0 ? '+' : '') + calibration.toFixed(1) + ' C';
  document.getElementById('calBtn').disabled = data.deploymentActive;

  let summary = '';
  if (data.readingCount > 0) {
    summary = 'Since Deploy: ' + data.readingCount +
      (data.readingCount === 1 ? ' reading' : ' readings');
    if (data.minTemp !== undefined) {
      summary += ', lowest ' + data.minTemp.toFixed(2) + ' C, highest ' +
        data.maxTemp.toFixed(2) + ' C';
    }
    summary += ', ' + data.breachCount + ' out of range';
  }
  document.getElementById('summary').innerText = summary;

  if (!data.deploymentActive) {
    dot.className = 'status-dot idle';
    text.className = 'status-text idle';
    text.innerText = 'Not deployed';
    deployBtn.disabled = false;
    endBtn.disabled = true;
  } else if (data.sensorFault) {
    dot.className = 'status-dot breach';
    text.className = 'status-text breach';
    text.innerText = 'ALERT: Sensor not responding';
    deployBtn.disabled = true;
    endBtn.disabled = false;
  } else if (data.latestTemp === undefined) {
    dot.className = 'status-dot idle';
    text.className = 'status-text idle';
    text.innerText = 'Deployed, waiting for first reading';
    deployBtn.disabled = true;
    endBtn.disabled = false;
  } else if (data.latestBreach) {
    dot.className = 'status-dot breach';
    text.className = 'status-text breach';
    text.innerText = 'ALERT: Temperature out of range';
    deployBtn.disabled = true;
    endBtn.disabled = false;
  } else {
    dot.className = 'status-dot ok';
    text.className = 'status-text ok';
    text.innerText = 'Deployed, temperature normal';
    deployBtn.disabled = true;
    endBtn.disabled = false;
  }

  // Two decimals, as in the log: with one, 4.05 C reads as 4.0 C beside an alert.
  const reading = document.getElementById('latestReading');
  const readingTime = document.getElementById('latestTime');
  let when = 'time not set';
  if (data.latestTime) when = new Date(data.latestTime * 1000).toLocaleString();
  if (data.deploymentActive && data.sensorFault) {
    // There is no temperature now, so the last good one must not look current.
    reading.innerText = '-- C';
    readingTime.innerText = (data.latestTemp === undefined) ? 'No good reading yet'
      : 'Last good reading: ' + data.latestTemp.toFixed(2) + ' C, ' + when;
  } else if (data.latestTemp !== undefined) {
    reading.innerText = data.latestTemp.toFixed(2) + ' C';
    readingTime.innerText = 'Last reading: ' + when;
  } else {
    reading.innerText = '--';
    readingTime.innerText = '--';
  }
}

// Sends a request that needs the dashboard password and shows why if it is refused.
async function protectedPost(url) {
  if (dashPassword === null) dashPassword = prompt('Dashboard password');
  let notice = '';
  if (dashPassword !== null) {
    try {
      const res = await fetch(url + (url.includes('?') ? '&' : '?') + 'pw=' +
        encodeURIComponent(dashPassword), { method: 'POST' });
      if (res.status === 403) {
        dashPassword = null;
        notice = 'Wrong password.';
      } else if (res.status === 429) {
        dashPassword = null;
        notice = 'Too many wrong passwords. Wait a minute and try again.';
      } else if (res.status === 409) {
        notice = 'End the deployment before changing this setting.';
      } else if (res.status === 400) {
        notice = 'Enter a number from -2.0 to 2.0.';
      }
    } catch (e) {
      // fetchStatus() below reports the lost connection.
    }
  }
  document.getElementById('notice').innerText = notice;
  await fetchStatus();
  fetchDataAndDraw();
}

function deploy() {
  // The clock and time zone of this phone go with the request: the logger sets its
  // real-time clock from them and writes local times in the log.
  const now = Math.floor(Date.now() / 1000);
  const zone = -new Date().getTimezoneOffset();
  protectedPost('/deploy?t=' + now + '&tz=' + zone);
}

function endDeployment() {
  protectedPost('/end');
}

function setProduct() {
  const select = document.getElementById('productSelect');
  const id = select.value;
  select.blur();             // lets the next status reply put the saved choice back
  protectedPost('/product?id=' + id);
}

function setCalibration() {
  const entry = prompt('Calibration correction in C, from -2.0 to 2.0. ' +
    'It is added to every reading.', calibration.toFixed(1));
  if (entry === null) return;
  protectedPost('/calibration?c=' + encodeURIComponent(entry.trim()));
}

async function silenceAlarm() {
  await fetch('/silence', { method: 'POST' });
  fetchStatus();
}

async function fetchDataAndDraw() {
  try {
    const res = await fetch('/data');
    const data = await res.json();
    drawChart(data.readings);
    const res2 = await fetch('/periods');
    const data2 = await res2.json();
    showPeriods(data2.periods);
  } catch (e) {
    // Keep the last graph; fetchStatus() reports the lost connection.
  }
}

// Lists the out-of-range periods, newest first.
function showPeriods(list) {
  const lines = list.slice().reverse().map(p => {
    let when = 'time not set';
    if (p.start) {
      const sameDay = dayOf(p.start) === dayOf(p.end);
      const end = p.open ? 'now' : !p.end ? '(time not set)'
        : (sameDay ? '' : dayOf(p.end) + ', ') + clockTime(p.end);
      when = dayOf(p.start) + ', ' + clockTime(p.start) + ' to ' + end;
    }
    const what = [];
    if (p.hasTemp && p.high > tempMax) what.push('highest ' + p.high.toFixed(2) + ' C');
    if (p.hasTemp && p.low < tempMin) what.push('lowest ' + p.low.toFixed(2) + ' C');
    if (p.fault) what.push('sensor not responding');
    const count = p.readings + (p.readings === 1 ? ' reading' : ' readings');
    return when + ': ' + what.join(', ') + ' (' + count + ')';
  });
  document.getElementById('periods').innerText =
    lines.length ? lines.join('\n') : 'None since Deploy.';
}

function drawChart(readings) {
  const canvas = document.getElementById('chart');
  const dpr = window.devicePixelRatio || 1;
  const cssWidth = canvas.clientWidth;
  const cssHeight = canvas.clientHeight;
  canvas.width = cssWidth * dpr;
  canvas.height = cssHeight * dpr;
  const ctx = canvas.getContext('2d');
  ctx.scale(dpr, dpr);

  const w = cssWidth, h = cssHeight;
  ctx.clearRect(0, 0, w, h);

  if (readings.length < 2) {
    ctx.fillStyle = '#999';
    ctx.font = '14px Arial';
    ctx.fillText('Not enough data yet', 20, h / 2);
    return;
  }

  const temps = readings.map(r => r.v);
  const padding = 48;
  const minT = Math.min(...temps, tempMin) - 1;
  const maxT = Math.max(...temps, tempMax) + 1;

  function xFor(i) {
    return padding + (i / (readings.length - 1)) * (w - 2 * padding);
  }
  function yFor(t) {
    return h - padding - ((t - minT) / (maxT - minT)) * (h - 2 * padding);
  }

  ctx.fillStyle = 'rgba(31, 146, 84, 0.08)';
  ctx.fillRect(padding, yFor(tempMax), w - 2 * padding, yFor(tempMin) - yFor(tempMax));

  ctx.strokeStyle = '#ddd';
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.moveTo(padding, padding);
  ctx.lineTo(padding, h - padding);
  ctx.lineTo(w - padding, h - padding);
  ctx.stroke();

  ctx.strokeStyle = '#16324f';
  ctx.lineWidth = 2.5;
  ctx.beginPath();
  readings.forEach((r, i) => {
    const x = xFor(i), y = yFor(r.v);
    if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
  });
  ctx.stroke();

  ctx.fillStyle = '#d6342c';
  readings.forEach((r, i) => {
    if (r.b) {
      ctx.beginPath();
      ctx.arc(xFor(i), yFor(r.v), 4, 0, Math.PI * 2);
      ctx.fill();
    }
  });

  ctx.fillStyle = '#888';
  ctx.font = '12px Arial';
  ctx.fillText(maxT.toFixed(1) + ' C', 4, padding + 4);
  ctx.fillText(minT.toFixed(1) + ' C', 4, h - padding + 4);

  // Clock times of the first, middle and last reading shown.
  ctx.textAlign = 'center';
  const last = readings.length - 1;
  [0, Math.floor(last / 2), last].forEach(i => {
    if (readings[i].t) {
      ctx.fillText(clockTime(readings[i].t), xFor(i), h - padding + 20);
    }
  });
  ctx.textAlign = 'left';
}

fetchStatus().then(fetchDataAndDraw);   // status first: the graph needs the safe range
setInterval(fetchStatus, 5000);
setInterval(fetchDataAndDraw, 10000);
window.addEventListener('resize', fetchDataAndDraw);
</script>

</body>
</html>
)HTMLPAGE";
