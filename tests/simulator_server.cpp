// Lets test_dashboard.py use the simulated logger: one command a line in, one reply out.
#include "simulator.h"
#include <iostream>
#include <sstream>

static std::string decode(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size()) { o += (char)strtol(s.substr(i + 1, 2).c_str(), NULL, 16); i += 2; }
    else o += s[i] == '+' ? ' ' : s[i];
  }
  return o;
}
int main() {
  newLogger();
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd, a, b;
    in >> cmd >> a >> b;
    std::string body = "ok";
    int code = 200;
    if (cmd == "GET" || cmd == "POST") {
      std::map<std::string, std::string> args;
      std::istringstream q(b);
      std::string kv;
      while (std::getline(q, kv, '&')) args[kv.substr(0, kv.find('='))] = decode(kv.substr(kv.find('=') + 1));
      body = server.request(cmd + " " + a, args);
      code = server.code;
      run(20);
    } else if (cmd == "run") run(strtoul(a.c_str(), NULL, 10));
    else if (cmd == "raw") simRaw = atof(a.c_str());
    else if (cmd == "card") { if (a == "out") simCard.remove(); else if (a == "in") simCard.insert(); else simCard.full = a == "full"; }
    else if (cmd == "clock") simClock.present = a == "in";
    else if (cmd == "time") simClock.set(strtoul(a.c_str(), NULL, 10));
    else if (cmd == "now") body = std::to_string(simClock.time());
    else if (cmd == "new") newLogger();
    else if (cmd == "powercut") powerCut(strtoul(a.c_str(), NULL, 10));
    else if (cmd == "sounding") body = alarmSounding() ? "yes" : "no";
    std::cout << code << " " << body.size() << "\n" << body << std::flush;
  }
}
