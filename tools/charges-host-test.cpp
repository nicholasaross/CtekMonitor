// Runs the firmware's charge splitting (esp32-camera-stream/ctek_charges.cpp) on a log file and
// prints /charges.json's reply, so tools/test-charges.js can check it against the charges page.
// Built with MSVC by tools/test-charges.js --cpp; not part of the firmware.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

#include "ctek_charges.h"

int main(int argc, char **argv) {
  if (argc != 2 && argc != 4) {
    std::fprintf(stderr, "usage: charges-host-test LOG.jsonl [TIME UPTIME]   (the ESP32's clock and uptime now)\n");
    return 2;
  }
  std::ifstream in(argv[1]);
  if (!in) {
    std::fprintf(stderr, "can't read %s\n", argv[1]);
    return 1;
  }
  ctek::ChargeLog log;
  std::string line;
  while (std::getline(in, line))
    if (!line.empty()) log.add(line.c_str());
  if (argc == 4) log.anchor(argv[2], std::atol(argv[3]));
  log.finish();
  std::cout << log.json() << "\n";
  return 0;
}
