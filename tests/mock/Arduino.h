// Software models of the logger's hardware, so that ColdChainLogger.ino can be compiled and
// run on a desktop computer. They model how the real parts behave towards the firmware, not
// their electrical behaviour.
#pragma once
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/time.h>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#define PROGMEM
#define PGM_P const char*
#define HIGH 1
#define LOW 0
#define OUTPUT 1

// ---------- Time and pins ----------
extern unsigned long simMs;               // milliseconds since the simulation began
extern int simPin[64];
inline uint32_t millis() { return (uint32_t)simMs; }   // 32 bits, as on the ESP32
inline void pinMode(int, int) {}
inline void digitalWrite(int pin, int level) { simPin[pin] = level; }

struct String {
  std::string s;
  String() {}
  String(const char* c) : s(c ? c : "") {}
  String(const std::string& c) : s(c) {}
  const char* c_str() const { return s.c_str(); }
  size_t length() const { return s.size(); }
  void reserve(size_t n) { s.reserve(n); }
  String& operator+=(const char* c) { s += c; return *this; }
  bool operator==(const char* c) const { return s == c; }
  char operator[](int i) const { return s[i]; }
};
struct SerialModel {
  void begin(int) {}
  void print(const char*) {}
  void println(const char*) {}
  void println(const String&) {}
  template <class... A> void printf(const char*, A...) {}
};
extern SerialModel Serial;

// ---------- Wi-Fi and web server ----------
struct WiFiModel {
  void softAP(const char*, const char*) {}
  String softAPIP() { return "192.168.4.1"; }
};
extern WiFiModel WiFi;
struct WiFiClient {
  bool up;
  bool connected() { return up; }
};
enum { HTTP_GET, HTTP_POST };
struct WebServer {
  std::map<std::string, std::function<void()>> routes;
  std::map<std::string, std::string> args;
  int code = 0;
  std::string body;
  unsigned long pieceMs = 0;              // time one piece of a download takes to send
  int piecesUntilGone = -1;               // the phone leaves after this many (-1: never)
  bool up = true;
  WebServer(int) {}
  void on(const char* path, int method, std::function<void()> f) {
    routes[(method == HTTP_POST ? "POST " : "GET ") + std::string(path)] = f;
  }
  void begin() {}
  void handleClient() {}
  bool hasArg(const char* n) { return args.count(n) > 0; }
  String arg(const char* n) { return args.count(n) ? String(args[n]) : String(""); }
  void send(int c, const char*, const String& b) { code = c; body = b.s; }
  void send(int c, const char*, const char* b) { code = c; body = b; }
  void send_P(int c, const char*, const char* b) { code = c; body = b; }
  void setContentLength(size_t) {}
  void sendContent(const char* p, size_t n) {
    body.append(p, n);
    simMs += pieceMs;
    if (piecesUntilGone > 0 && --piecesUntilGone == 0) up = false;
  }
  WiFiClient client() { return WiFiClient{up}; }
  std::string request(const std::string& route, std::map<std::string, std::string> a = {}) {
    args = a;
    body = "";
    code = 0;
    up = true;
    routes.at(route)();
    return body;
  }
};

// ---------- Non-volatile memory: kept through a power cut ----------
extern std::map<std::string, double> simNvs;
extern std::map<std::string, std::string> simNvsText;
struct Preferences {
  void begin(const char*, bool) {}
#define NVS(TYPE, NAME)                                                                     \
  void put##NAME(const char* k, TYPE v) { simNvs[k] = v; }                                  \
  TYPE get##NAME(const char* k, TYPE d) { return simNvs.count(k) ? (TYPE)simNvs[k] : d; }
  NVS(uint8_t, UChar) NVS(int, Int) NVS(float, Float) NVS(uint32_t, UInt) NVS(bool, Bool)
#undef NVS
  void putString(const char* k, const char* v) { simNvsText[k] = v; }
  size_t getString(const char* k, char* to, size_t n) {   // leaves "to" alone if there is none
    return simNvsText.count(k) ? snprintf(to, n, "%s", simNvsText[k].c_str()) : 0;
  }
};

// ---------- SD card ----------
// Two things are modelled on the real ESP32 library. A card that has been taken out has to be
// mounted again before it can be used. And a write only fills a buffer: the data goes to the
// card in close(), which returns nothing, so a failure there is not reported to the firmware.
struct CardModel {
  std::map<std::string, std::string> files;
  bool present = true;
  bool full = false;                      // writes are lost without an error
  int cutAt = -1;                         // only this many bytes of the next write arrive
  bool mounted = false;
  int openNow = 0, openMost = 0;
  void remove() { present = false; mounted = false; }
  void insert() { present = true; }
};
extern CardModel simCard;
enum { FILE_READ, FILE_APPEND };
struct FileModel {
  std::string name, buffer;
  int mode;
  size_t pos = 0;
  bool open = true;
};
struct File {
  std::shared_ptr<FileModel> p;
  explicit operator bool() const { return p && p->open; }
  bool operator!() const { return !(p && p->open); }
  size_t put(const char* c, size_t n) {
    if (!p || !p->open) return 0;
    p->buffer.append(c, n);
    return n;
  }
  size_t println(const char* c) { return put(c, strlen(c)) + put("\r\n", 2); }
  size_t size() { return simCard.files[p->name].size(); }
  bool seek(size_t to) { p->pos = to; return true; }
  size_t read(uint8_t* b, size_t n) {
    const std::string& s = simCard.files[p->name];
    if (!simCard.mounted || p->pos >= s.size()) return 0;
    if (n > s.size() - p->pos) n = s.size() - p->pos;
    memcpy(b, s.data() + p->pos, n);
    p->pos += n;
    return n;
  }
  void close() {
    if (!p || !p->open) return;
    p->open = false;
    simCard.openNow--;
    if (p->mode != FILE_APPEND || p->buffer.empty() || !simCard.mounted || simCard.full) return;
    if (simCard.cutAt >= 0) {
      p->buffer = p->buffer.substr(0, simCard.cutAt);
      simCard.cutAt = -1;
    }
    simCard.files[p->name] += p->buffer;
  }
};
struct SdModel {
  void end() { simCard.mounted = false; }
  bool begin(int) { return simCard.mounted = simCard.present; }
  bool exists(const char* n) { return simCard.mounted && simCard.files.count(n); }
  File open(const char* n, int mode) {
    File f;
    if (!simCard.mounted || (mode == FILE_READ && !simCard.files.count(n))) return f;
    if (mode == FILE_APPEND) simCard.files[n];
    f.p = std::make_shared<FileModel>();
    f.p->name = n;
    f.p->mode = mode;
    if (++simCard.openNow > simCard.openMost) simCard.openMost = simCard.openNow;
    return f;
  }
};
extern SdModel SD;

// ---------- DS3231 clock ----------
// The real library's now() does not check that the module answered: with no module it turns
// whatever is in its buffer into a date. 1 March 2000 stands for such a date here.
struct ClockModel {
  uint32_t base = 0;                      // Unix time at simMs == ref
  unsigned long ref = 0;
  bool present = true;
  bool lostPower = false;
  bool garbled = false;                   // answers, but the time read is nonsense
  uint32_t noise = 0;
  uint32_t time() { return base + (uint32_t)((simMs - ref) / 1000); }
  void set(uint32_t t) { base = t; ref = simMs; lostPower = false; }
};
extern ClockModel simClock;
struct WireModel {
  void beginTransmission(uint8_t) {}
  uint8_t endTransmission() { return simClock.present ? 0 : 2; }
};
extern WireModel Wire;
struct DateTime {
  uint32_t t;
  tm f;
  explicit DateTime(uint32_t u) : t(u) { time_t q = u; gmtime_r(&q, &f); }
  uint32_t unixtime() const { return t; }
  int year() const { return f.tm_year + 1900; }
  int month() const { return f.tm_mon + 1; }
  int day() const { return f.tm_mday; }
  int hour() const { return f.tm_hour; }
  int minute() const { return f.tm_min; }
  int second() const { return f.tm_sec; }
};
struct RTC_DS3231 {
  bool begin() { return simClock.present; }
  bool lostPower() { return simClock.lostPower; }
  void adjust(DateTime d) { if (simClock.present) simClock.set(d.t); }
  DateTime now() {
    if (!simClock.present) return DateTime(951868800u);
    if (simClock.garbled) return DateTime(1750000000u + (simClock.noise += 7777777u) % 90000000u);
    return DateTime(simClock.time());
  }
};

// ---------- The ESP32's own clock, which dates the files on the card ----------
extern long simFileClock;
#define settimeofday(t, z) (simFileClock = (t)->tv_sec)      // never this computer's clock

// ---------- DS18B20 ----------
// As in DallasTemperature 4.x: sensors are looked for only in begin(), and one that was
// not there then is not read later, even if it has been plugged in since.
struct OneWire { OneWire(int) {} };
#define DEVICE_DISCONNECTED_C -127
extern float simRaw;                      // what the sensor reads
extern std::deque<float> simRawNext;      // readings to give first, if any
struct DallasTemperature {
  bool found = false;
  DallasTemperature(OneWire*) {}
  void begin() { found = simRaw != DEVICE_DISCONNECTED_C; }
  void requestTemperatures() { simMs += 750; }   // a 12-bit conversion takes 750 ms
  float getTempCByIndex(int) {
    if (!found) return DEVICE_DISCONNECTED_C;
    if (simRawNext.empty()) return simRaw;
    float v = simRawNext.front();
    simRawNext.pop_front();
    return v;
  }
};
