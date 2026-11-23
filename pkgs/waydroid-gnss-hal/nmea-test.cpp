/* Host tests for the pure NMEA helpers used by the Waydroid GNSS HAL. */
#include "nmea.h"

#include <cassert>
#include <cstdio>

using namespace nmea;

static std::string sentence(const std::string &body) {
  unsigned int check = 0;
  for (char c : body) check ^= static_cast<unsigned char>(c);
  char tail[8];
  std::snprintf(tail, sizeof(tail), "*%02X", check);
  return "$" + body + tail;
}

int main() {
  assert(checksum_ok(sentence("GPGGA,030405,4807.0380,N,01131.0000,E,1,1.0,545.4,M,0.0,M,,")));
  assert(!checksum_ok("$GPGGA,030405*00"));
  assert(!checksum_ok("GPGGA,030405*4E"));
  assert(checksum_ok(sentence("GPRMC,030405,A,4807.0380,N,01131.0000,E,19.44,,020123,,,A")));

  auto f = fields(sentence("GPRMC,030405,A,4807.0380,N,01131.0000,E,19.44,,020123,,,A"));
  assert(f.size() == 13 && f[0] == "GPRMC" && f[1] == "030405" && f[2] == "A");
  assert(f[9] == "020123" && f[12] == "A");
  auto empty = fields(sentence("GPGGA,,,,,,0,00,99.99,,,,,,,"));
  assert(empty.size() == 16 && empty[0] == "GPGGA" && empty[1].empty());

  double v = 0;
  assert(coordinate("4807.0380", "N", 'N', 'S', &v) && std::abs(v - 48.1173) < 1e-9);
  assert(coordinate("01131.0000", "E", 'E', 'W', &v) && std::abs(v - 11.5166667) < 1e-6);
  assert(coordinate("3352.1280", "S", 'N', 'S', &v) && std::abs(v + 33.8688) < 1e-9);
  assert(coordinate("07040.1580", "W", 'E', 'W', &v) && std::abs(v + 70.6693) < 1e-9);
  assert(!coordinate("9100.0000", "N", 'N', 'S', &v));
  assert(!coordinate("4807.0380", "X", 'N', 'S', &v));
  assert(!coordinate("", "N", 'N', 'S', &v));
  assert(!coordinate("abc", "N", 'N', 'S', &v));

  // 2023-01-02 03:04:05 UTC is 1672628645 seconds after the epoch.
  assert(utc_ns("030405.00", "020123", 7) == 1672628645ULL * 1000000000ULL);
  assert(utc_ns("030405.50", "020123", 7) == 1672628645ULL * 1000000000ULL + 500000000ULL);
  // Invalid date/time fields fall back to the caller's realtime timestamp.
  assert(utc_ns("030405", "991399", 7) == 7);
  assert(utc_ns("", "020123", 7) == 7);

  std::puts("PASS: NMEA checksums, fields, coordinates and UTC conversion");
}
