/* Minimal NMEA parser shared by the Waydroid GNSS HAL and its host tests. */
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace nmea {

struct Satellite {
  int svid = 0;
  int constellation = 0;
  float elevation = 0;
  float azimuth = 0;
  float cn0 = 0;
  bool used = false;
};

struct Epoch {
  uint64_t time_ns = 0;
  double latitude = 0;
  double longitude = 0;
  double altitude = 0;
  double speed = 0;
  double bearing = 0;
  double accuracy = 0;
  bool fix = false;
  bool has_lat_long = false;
  bool has_altitude = false;
  bool has_speed = false;
  bool has_bearing = false;
  bool has_accuracy = false;
  std::vector<Satellite> satellites;
};

inline bool checksum_ok(const std::string &line) {
  if (line.size() < 4 || line[0] != '$') return false;
  const size_t star = line.rfind('*');
  if (star == std::string::npos || star + 3 > line.size()) return false;
  unsigned int expected = 0;
  if (std::sscanf(line.c_str() + star + 1, "%2x", &expected) != 1) return false;
  unsigned int actual = 0;
  for (size_t i = 1; i < star; ++i) actual ^= static_cast<unsigned char>(line[i]);
  return actual == expected;
}

inline std::vector<std::string> fields(const std::string &line) {
  std::vector<std::string> out;
  size_t start = 1;
  while (start <= line.size()) {
    size_t end = line.find(',', start);
    if (end == std::string::npos) end = line.find('*', start);
    if (end == std::string::npos) end = line.size();
    out.push_back(line.substr(start, end - start));
    if (end >= line.size() || line[end] == '*') break;
    start = end + 1;
  }
  return out;
}

inline bool coordinate(const std::string &value, const std::string &hemi,
                       char positive, char negative, double *result) {
  if (value.empty() || hemi.size() != 1 || (hemi[0] != positive && hemi[0] != negative))
    return false;
  char *end = nullptr;
  double raw = std::strtod(value.c_str(), &end);
  if (!end || *end || !std::isfinite(raw) || raw < 0) return false;
  int degrees = static_cast<int>(raw / 100);
  double out = degrees + (raw - degrees * 100) / 60;
  if (hemi[0] == negative) out = -out;
  if (std::abs(out) > (positive == 'N' ? 90 : 180)) return false;
  *result = out;
  return true;
}

inline uint64_t utc_ns(const std::string &time, const std::string &date,
                      uint64_t realtime_ns) {
  if (time.size() < 6 || date.size() != 6) return realtime_ns;
  auto number = [](const std::string &s, size_t at, size_t n) {
    return n == 0 ? 0 : std::atoi(s.substr(at, n).c_str());
  };
  static constexpr int days[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  int year = 2000 + number(date, 4, 2);
  int month = number(date, 2, 2);
  int day = number(date, 0, 2);
  if (month < 1 || month > 12 || day < 1 || day > 31) return realtime_ns;
  int64_t ydays = 365 * (year - 1970) + (year - 1969) / 4 + days[month - 1] + day - 1;
  if (month > 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ++ydays;
  int64_t seconds = ydays * 86400 + number(time, 0, 2) * 3600 +
                    number(time, 2, 2) * 60 + number(time, 4, 2);
  double fraction = std::strtod(time.c_str() + 6, nullptr);
  if (!std::isfinite(fraction) || fraction < 0 || fraction >= 1) fraction = 0;
  return static_cast<uint64_t>(seconds) * 1000000000ULL +
         static_cast<uint64_t>(fraction * 1000000000.0);
}

}  // namespace nmea
