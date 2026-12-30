// Tests of the logger's firmware on a simulated board. Run with run_tests.sh.
#include "simulator.h"
#include <fstream>
#include <iostream>
#include <sstream>

static int passed = 0, failed = 0;
static void group(const char* name) { printf("\n%s\n", name); }
static void check(const char* what, bool ok) {
  printf("  %s  %s\n", ok ? "pass" : "FAIL", what);
  (ok ? passed : failed)++;
}
static bool sounding(double perMinute) { return perMinute > 8 && perMinute < 11; }
static size_t count(const std::string& s, const char* w) {
  size_t n = 0;
  for (size_t i = 0; (i = s.find(w, i)) != std::string::npos; i++) n++;
  return n;
}

static void testNormal() {
  group("Normal deployment");
  newLogger();
  check("nothing is logged before Deploy", (run(120000), simCard.files.empty()));
  check("Deploy is accepted", deploy() == 200);
  run(600000);
  check("a reading at once and then one a minute", logRows().size() == 10 && readingCount == 10);
  check("rows are exactly 60 s apart", logRows()[9].substr(0, 10) ==
        std::to_string(strtoul(logRows()[8].c_str(), NULL, 10) + 60));
  check("the file starts with the heading line", simCard.files[logName].rfind(LOG_HEADER, 0) == 0);
  check("the calibration is applied (5.1875 read, 4.99 logged)",
        (simRaw = 5.1875, run(60000), lastRow().find(",4.99,0,Medicine,2.0,8.0,-0.2") != std::string::npos));
  check("no alarm in range", beepsPerMinute() == 0);
  simRaw = 8.2;                             // 8.0 after the correction: the limit itself
  check("8.00 C is in range", (run(60000), lastRow().find(",8.00,0,") != std::string::npos));
  simRaw = 8.25;
  check("8.05 C is out of range", (run(60000), lastRow().find(",8.05,1,") != std::string::npos));
  check("the alarm sounds, 0.3 s in every 2 s", sounding(beepsPerMinute()));
  simRaw = 2.1875;
  check("1.99 C is out of range", (run(60000), lastRow().find(",1.99,1,") != std::string::npos));
  simRaw = 5.2;
  run(60000);
  check("the alarm stops when the temperature recovers", beepsPerMinute() == 0);
  check("End is accepted and logging stops",
        post("/end") == 200 && (run(1000), true) && [] { size_t n = logRows().size(); run(180000); return logRows().size() == n; }());
}

static void testSilence() {
  group("Silencing the alarm");
  newLogger(); deploy(); run(60000);
  simRaw = 15; run(60000);
  check("sounds for a high temperature", sounding(beepsPerMinute()));
  post("/silence");
  check("stops when silenced", beepsPerMinute() == 0);
  check("the alert stays on the dashboard", status("latestBreach") == "true");
  simRaw = 5.2; run(120000); simRaw = 15; run(60000);
  check("sounds again for the next excursion", sounding(beepsPerMinute()));

  newLogger(); deploy(); run(60000);
  simCard.remove(); run(60000);
  check("sounds when the SD card is missing", sounding(beepsPerMinute()));
  post("/silence");
  check("the SD card alarm can be silenced", beepsPerMinute() == 0);
  simRaw = 15; run(60000);
  check("a temperature alarm still sounds after an SD card alarm was silenced", sounding(beepsPerMinute()));
  post("/silence");
  check("the temperature alarm can then be silenced as well", beepsPerMinute() == 0);

  newLogger(); deploy(); run(60000);
  simRaw = DEVICE_DISCONNECTED_C; run(60000);
  check("sounds when the sensor is unplugged", sounding(beepsPerMinute()));
  post("/silence"); run(60000);
  simRaw = 15; run(60000);
  check("a temperature alarm still sounds after a sensor alarm was silenced", sounding(beepsPerMinute()));

  newLogger(); deploy(); run(60000);
  simRaw = 15; run(60000); post("/silence"); run(60000);
  simCard.remove(); run(60000);
  check("an SD card alarm sounds after a temperature alarm was silenced", sounding(beepsPerMinute()));

  newLogger(); deploy(); run(60000);
  post("/silence");
  simRaw = 15; run(60000);
  check("Silence with no alarm does not mute the next alarm", sounding(beepsPerMinute()));

  newLogger();
  post("/silence"); deploy(); simRaw = 15; run(60000);
  check("Silence before Deploy does not mute the first alarm", sounding(beepsPerMinute()));
}

static void testSensor() {
  group("Sensor faults");
  newLogger(); deploy(); run(60000);
  simRaw = DEVICE_DISCONNECTED_C; run(60000);
  check("a missing sensor is logged as ERR with the breach mark", lastRow().find(",ERR,1,") != std::string::npos);
  check("the dashboard is told", status("sensorFault") == "true");
  simRaw = 5.2; run(60000);
  check("normal again at the next good reading", lastRow().find(",5.00,0,") != std::string::npos && beepsPerMinute() == 0);
  simRawNext = {85, 5.2}; run(60000);
  check("85.0 once: the next read is used", lastRow().find(",5.00,0,") != std::string::npos);
  simRawNext = {85, 85, 5.2}; run(60000);
  check("85.0 twice: the third read is used", lastRow().find(",5.00,0,") != std::string::npos);
  simRaw = 85; run(60000);
  check("85.0 every time: logged as ERR, never as a temperature", lastRow().find(",ERR,1,") != std::string::npos);
  check("the highest reading does not become 85", status("maxTemp") == "5.00");

  newLogger(); deploy(); run(60000);
  simRawNext = {DEVICE_DISCONNECTED_C, 5.2}; run(60000);
  check("no answer once: the next read is used, with no alarm",
        lastRow().find(",5.00,0,") != std::string::npos && beepsPerMinute() == 0);

  newLogger(); simRaw = DEVICE_DISCONNECTED_C; clearMemory(); setup(); deploy(); run(120000);
  check("no sensor at switch-on: ERR and the alarm", lastRow().find(",ERR,1,") != std::string::npos && alarmSounding());
  simRaw = 5.2; run(60000);
  check("sensor plugged in later: found without a restart",
        lastRow().find(",5.00,0,") != std::string::npos && status("sensorFault") == "false" && !alarmSounding());
}

static void testCard() {
  group("SD card faults");
  newLogger(); deploy(); run(180000);
  size_t before = logRows().size();
  simCard.remove(); run(60000);
  check("card out: warning", status("storageFault") == "true");
  simCard.insert(); run(60000);
  check("card back: saving resumes without a restart", logRows().size() == before + 1 && status("storageFault") == "false");
  check("the heading line is not repeated", count(simCard.files[logName], "unixtime") == 1);

  simCard.full = true; before = logRows().size(); run(60000);
  check("a write that is lost without an error is noticed", status("storageFault") == "true");
  check("and the alarm sounds", sounding(beepsPerMinute()));
  simCard.full = false; run(60000);
  check("saving resumes when the card takes data again", logRows().size() == before + 1 && status("storageFault") == "false");
  check("the alarm stops", (run(60000), beepsPerMinute() == 0));

  simCard.cutAt = 30; run(60000);
  check("a row that is only partly written is noticed", status("storageFault") == "true");
  run(60000);
  std::string text = simCard.files[logName];
  check("it is ended with a mark, and the next row is complete on its own line",
        text.find("#broken\r\n") != std::string::npos && lastRow().find(",5.00,0,Medicine,2.0,8.0,-0.2") != std::string::npos && status("storageFault") == "false");

  newLogger(); simClock.present = false; simCard.full = false;
  clearMemory(); setup(); deploy(); run(120000);   // no clock: every row is the same text
  simCard.full = true; run(60000);
  check("a lost row is noticed even if it equals the row before it", status("storageFault") == "true");

  newLogger(); simCard.remove(); clearMemory(); setup();
  check("no card at switch-on: warning from the start", status("storageFault") == "true");
  deploy(); run(120000); simCard.insert(); run(120000);
  check("card put in later: file made with its heading line, saving begins",
        simCard.files[logName].rfind(LOG_HEADER, 0) == 0 && logRows().size() >= 1 && status("storageFault") == "false");

  newLogger(); simCard.files["/log0001.csv"] = "other\r\n"; deploy(); run(60000);
  check("a file that is already on the card is left alone",
        simCard.files["/log0001.csv"] == "other\r\n" && std::string(logName) == "/log0002.csv");
  post("/end"); deploy(); run(60000);
  check("the next deployment gets a new file", std::string(logName) == "/log0003.csv" && logRows().size() == 1);
  check("no file was ever open twice", simCard.openMost == 1);

  const std::string other = std::string(LOG_HEADER) + "\r\n1700000001,2023-11-15 03:43:21,3.00,0,Milk,0.0,4.0,0.0\r\n";
  newLogger(); deploy(); run(120000);
  simCard.remove(); run(60000); simCard.files = {{"/log0001.csv", other}}; simCard.insert(); run(60000);
  check("card changed for one with another log0001.csv: that file is left alone",
        simCard.files["/log0001.csv"] == other);
  check("and the rows go to the next free file", std::string(logName) == "/log0002.csv" && logRows().size() == 1 &&
        simCard.files[logName].rfind(LOG_HEADER, 0) == 0 && status("storageFault") == "false");
  powerCut(10000); run(60000);
  check("after a power cut the other file's rows are not counted",
        std::string(logName) == "/log0002.csv" && status("minTemp") == "5.00" && readingCount == logRows().size());

  newLogger(); deploy(); run(120000);
  simCard.files = {{"/log0001.csv", other}}; powerCut(10000); run(60000);
  check("the same if the card is changed while the power is off", simCard.files["/log0001.csv"] == other &&
        std::string(logName) == "/log0002.csv" && status("minTemp") == "5.00");

  newLogger(); deploy(); run(120000);
  simCard.remove(); run(60000); simCard.files.clear(); simCard.insert(); run(120000); powerCut(10000); run(60000);
  check("card changed for a blank one: one file, also after a power cut",
        simCard.files.size() == 1 && std::string(logName) == "/log0001.csv" && readingCount == logRows().size());

  newLogger(); deploy(); run(120000);
  simCard.remove(); run(60000); simCard.files.clear(); simCard.insert(); simCard.cutAt = 90; run(180000);
  check("the same if the first row on the blank card is cut short",
        simCard.files.size() == 1 && std::string(logName) == "/log0001.csv" && logRows().size() == 3);

  newLogger(); deploy(); run(130000);
  simCard.cutAt = 40; run(75000); simCard.remove(); run(60000); simCard.insert(); run(60000);
  check("a row only partly written, then the card out and back: the next row is on its own line",
        count(simCard.files[logName], "#broken\r\n") == 1 && lastRow().rfind("1797474", 0) == 0 &&
        lastRow().find(",5.00,0,Medicine,2.0,8.0,-0.2") == 30 && lastRow().size() == 59);
  newLogger(); simCard.cutAt = 20; deploy(); run(130000);
  check("a heading line that was cut short is written again",
        simCard.files[logName].find(std::string("#broken\r\n") + LOG_HEADER + "\r\n1797474") == 20);
  newLogger(); simCard.full = true; deploy(); run(120000);
  simCard.remove(); simCard.files = {{"/log0001.csv", other}}; simCard.full = false; simCard.insert(); run(120000);
  check("card changed before any row was saved: the other file is left alone",
        simCard.files["/log0001.csv"] == other && std::string(logName) == "/log0002.csv" && logRows().size() >= 1);
  const std::string unended = other.substr(0, other.size() - 2);
  newLogger(); deploy(); run(120000); simCard.remove(); powerCut(10000); run(1000); post("/end");
  simCard.files = {{"/log0001.csv", unended}}; simCard.insert(); run(20000);
  check("card changed after End: the other file is left alone", simCard.files["/log0001.csv"] == unended);
  newLogger(); simCard.cutAt = 90; deploy(); run(30000); powerCut(10000); run(60000);
  check("first row cut short, then a power cut: still its own file",
        simCard.files.size() == 1 && logRows().size() == 2 && readingCount == 1);

  newLogger(); deploy(); run(120000);
  for (int i = 0; i < 3; i++) { simCard.remove(); run(60000); simCard.insert(); run(60000); }
  powerCut(10000); run(60000);
  check("the same card out and back: still one file", simCard.files.size() == 1);
}

static void testClock() {
  group("Clock faults");
  newLogger(); deploy(); run(120000);
  simClock.present = false; run(60000);
  check("clock lost during a deployment: time 0, empty local time", lastRow().rfind("0,,", 0) == 0);
  check("the dashboard is told", status("clockFault") == "true");
  check("the temperature is still logged and checked",
        (simRaw = 15, run(60000), lastRow().rfind("0,,14.80,1,", 0) == 0));
  simRaw = 5.2; simClock.present = true; run(60000);
  check("clock back: correct time again", strtoul(lastRow().c_str(), NULL, 10) - simClock.time() + 60 <= 60);
  check("the warning clears", status("clockFault") == "false");
  simClock.garbled = true; run(60000);
  check("a clock that answers with nonsense is not believed", lastRow().rfind("0,,", 0) == 0);
  simClock.garbled = false; run(60000);
  check("and is used again when it recovers", lastRow().rfind("17974", 0) == 0);

  newLogger(); deploy(); run(60000);
  simClock.present = false; run(60000);
  simClock.present = true; simClock.lostPower = true; simClock.base = 946684800; run(60000);
  check("clock back with a dead cell: time 0 until a phone opens the dashboard", lastRow().rfind("0,,", 0) == 0);
  server.request("GET /status", {{"t", std::to_string(T0 + 500)}}); run(60000);
  check("the phone then sets it", lastRow().rfind("17974751", 0) == 0);

  newLogger(); simClock.present = false; clearMemory(); setup();
  check("no clock at switch-on: warning", status("clockFault") == "true");
  simClock.present = true;
  check("plugged in later: found without a restart", status("clockFault") == "false");

  newLogger(); simClock.set(946771200); clearMemory(); setup();   // runs, but in January 2000
  post("/deploy", {{"tz", "330"}}); run(1000);          // the phone sends no time
  check("a clock with an old date is not believed", lastRow().rfind("0,,", 0) == 0);
  newLogger(); simClock.set(946771200); clearMemory(); setup();
  post("/deploy", {{"t", std::to_string(T0)}, {"tz", "330"}}); run(1000);
  check("and Deploy sets it from the phone", lastRow().rfind("1797474600,2026-12-17 08:00:00,", 0) == 0);
  check("files on the card are dated in local time", simFileClock == (long)T0 + 330 * 60);

  newLogger(); simClock.set(T0 - 86400 * 40);
  post("/deploy", {{"t", std::to_string(T0)}, {"tz", "330"}}); run(1000);
  check("Deploy sets the clock from the phone", lastRow().rfind("1797474600,2026-12-17 08:00:00,", 0) == 0);
}

static void testPower() {
  group("Power cuts");
  newLogger(); deploy(); run(300000); simRaw = 15; run(120000); simRaw = 5.2; run(120000);
  std::string periods = server.request("GET /periods"), data = server.request("GET /data");
  uint32_t n = readingCount, b = breachCount;
  clearMemory(); simMs += 360000; setup();
  check("summary, periods and graph are rebuilt from the log",
        readingCount == n && breachCount == b && server.request("GET /periods") == periods && server.request("GET /data") == data);
  size_t rows = logRows().size(); run(60000);
  check("logging resumes without Deploy", logRows().size() == rows + 1);
  check("in the same file", std::string(logName) == "/log0001.csv");
  check("with the correct time", strtoul(lastRow().c_str(), NULL, 10) + 60 >= simClock.time());

  newLogger(); deploy(); run(180000);
  n = readingCount;
  simCard.files[logName] += "1797474780,2026-12-17 08:03:00,5.00,0,Med";
  powerCut(10000);
  check("a half-written row is not counted after a restart", readingCount == n);
  powerCut(10000);
  check("nor after a second restart", readingCount == n);
  run(60000);
  check("the row after it is complete", lastRow().find(",5.00,0,Medicine,2.0,8.0,-0.2") != std::string::npos);

  newLogger(); deploy(); run(180000); n = readingCount;
  clearMemory(); simCard.remove(); setup(); run(30000); simCard.insert(); run(90000);
  check("card not ready at a restart: history read back once it is", readingCount >= n && status("storageFault") == "false");

  newLogger(); deploy(); run(60000); post("/end"); powerCut(10000); run(180000);
  check("an ended deployment does not start again", !deploymentActive && logRows().size() == 1);

  newLogger(); simMs = 4294967296UL - 300000; clearMemory(); setup(); deploy(); run(600000);
  check("readings go on when the 32-bit millisecond counter starts again", readingCount == 10);
  simMs = 1000000;
}

static void testWeb() {
  group("Dashboard requests");
  newLogger();
  int refused = 0;
  for (int i = 0; i < 5; i++) refused += post("/deploy", {{"pw", "wrong"}}) == 403;
  check("five wrong passwords are refused", refused == 5);
  check("the next try is refused even if it is correct", deploy() == 429);
  simMs += 60000;
  check("a minute later the correct one is accepted", deploy() == 200);
  check("the product cannot be changed during a deployment", post("/product", {{"id", "1"}}) == 409);
  check("nor the calibration", post("/calibration", {{"c", "0"}}) == 409);
  check("End needs the password", post("/end", {{"pw", ""}}) == 403 && deploymentActive);
  post("/end");
  int bad = 0;
  for (const char* c : {"", "abc", "nan", "inf", "2.1", "-2.1", "1,5"}) bad += post("/calibration", {{"c", c}}) == 400;
  check("a calibration that is not a number from -2.0 to 2.0 is refused", bad == 7 && tempOffsetC == DEFAULT_OFFSET_C);
  check("a calibration of 0.3 is accepted", post("/calibration", {{"c", "0.3"}}) == 200 && fabs(tempOffsetC - 0.3) < 1e-6);
  check("a product that does not exist is refused", post("/product", {{"id", "7"}}) == 400);
  powerCut(1000);
  check("the calibration is kept through a power cut", fabs(tempOffsetC - 0.3) < 1e-6);

  newLogger(); post("/product", {{"id", "1"}}); simRaw = 4.25; deploy(); run(60000);
  check("Milk: 4.05 C is out of range", lastRow().find(",4.05,1,Milk,0.0,4.0,") != std::string::npos);
  post("/end"); post("/product", {{"id", "0"}});
  check("after another product is chosen, the readings keep their own range",
        status("productLabel") == "\"Medicine\"" && status("runLabel") == "\"Milk\"" && status("runMax") == "4.00");
  deploy(); run(1000);
  check("until the next deployment", status("runLabel") == "\"Medicine\"" && status("runMax") == "8.00");

  newLogger(); deploy();
  for (int i = 0; i < 14; i++) { simRaw = 15; run(60000); simRaw = 5.2; run(60000); }
  check("the latest 10 of 14 out-of-range periods are listed",
        count(server.request("GET /periods"), "\"start\"") == 10 && status("periodCount") == "14");
  run(12000000);
  check("the graph holds the latest 200 readings", count(server.request("GET /data"), "\"t\"") == 200);
}

static void testDownload() {
  group("Downloads");
  newLogger(); deploy(); run(7200000);
  std::string file = simCard.files[logName];
  size_t rows = logRows().size();
  server.pieceMs = 20000;                    // so slow that readings fall due meanwhile
  unsigned long start = simMs;
  std::string got = server.request("GET /download");
  server.pieceMs = 0;
  unsigned long minutes = (simMs - start) / 60000;
  check("a slow download is the file as it was when it began", got == file);
  check("no reading is missed meanwhile", minutes >= 2 && logRows().size() >= rows + minutes - 1);
  file = simCard.files[logName];
  server.piecesUntilGone = 2;
  got = server.request("GET /download");
  check("the phone leaves part-way: the download stops", got.size() == 2 * DOWNLOAD_PIECE);
  rows = logRows().size(); run(120000);
  check("logging carries on", logRows().size() == rows + 2);
  file = simCard.files[logName];
  check("a later download is complete", server.request("GET /download") == file);
  check("the log file was never open twice", simCard.openMost == 1);
  newLogger(); server.request("GET /download");
  check("with no log there is a clear reply", server.code == 404);
}

// Gives the firmware the temperatures of the 24-hour run in the report again, with the same
// two events, and compares the log that it writes with the file in this folder's parent.
static void testReplay(const char* path) {
  group("24-hour run");
  std::ifstream in(path);
  std::stringstream all;
  all << in.rdbuf();
  std::string reference = all.str(), line;
  std::vector<std::pair<uint32_t, float>> readings;
  std::getline(all, line);
  while (std::getline(all, line)) {
    size_t a = line.find(','), b = line.find(',', a + 1);
    float logged = atof(line.c_str() + b + 1);
    readings.push_back({(uint32_t)strtoul(line.c_str(), NULL, 10), roundf((logged + 0.2f) * 16) / 16});
  }
  newLogger();
  simClock.set(readings[0].first);
  simRaw = readings[0].second;
  simMs += 2000 - simMs % 2000;              // readings then fall due at the start of a beep
  simClock.set(readings[0].first);
  deploy();
  double soundBefore = buzzerSeconds, soundAtSilence = 0;
  std::string firstAlarm;
  for (size_t i = 0; i < readings.size(); i++) {
    simRaw = readings[i].second;
    if (i > 0 && readings[i].first - readings[i - 1].first > 60) {
      unsigned long due = lastLogTime + (readings[i].first - readings[i - 1].first) * 1000UL;
      simMs = due;
      clearMemory();
      setup();
    }
    unsigned long next = simMs + 60000;
    if (i > 0) next = simMs - simMs % 10 + 60000;
    run(1000);
    if (firstAlarm.empty() && alarmSounding()) firstAlarm = lastRow().substr(11, 19);
    if (readings[i].first == 1797498960) {
      soundAtSilence = buzzerSeconds - soundBefore;
      post("/silence");
    }
    while (simMs < next && millis() - lastLogTime < LOG_INTERVAL_MS) run(10);
  }
  std::string written = simCard.files[logName];
  check("the log is identical to simulated_24h_log.csv", written == reference && !reference.empty());
  check("1,436 readings, 13 out of range, one period",
        readingCount == 1436 && breachCount == 13 && periodCount == 1);
  check("the alarm starts at the 14:43 reading", firstAlarm == "2026-12-17 14:43:00");
  check("and is silent after Silence is sent", buzzerSeconds - soundBefore - soundAtSilence < 0.31);
  printf("        buzzer sounded for %.1f s; lowest %.2f C, highest %.2f C\n",
         buzzerSeconds - soundBefore, minTemp, maxTemp);
}

int main(int argc, char** argv) {
  testNormal();
  testSilence();
  testSensor();
  testCard();
  testClock();
  testPower();
  testWeb();
  testDownload();
  if (argc > 1) testReplay(argv[1]);
  printf("\nFirmware: %d checks passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}
