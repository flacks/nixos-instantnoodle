/*
 * android.hardware.gnss-service.waydroid: an AIDL GNSS V2 HAL fed by host NMEA.
 *
 * The host bridge owns the GeoClue client and serves checksummed NMEA on a
 * Unix socket. Waydroid binds only that socket directory into the container;
 * Android applications never see it and use LocationManager permissions.
 */
#include <aidl/android/hardware/gnss/BnGnss.h>
#include <aidl/android/hardware/gnss/IGnssCallback.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include "log-shim.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <poll.h>
#include <string>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

#include "nmea.h"

using aidl::android::hardware::gnss::BnGnss;
using aidl::android::hardware::gnss::ElapsedRealtime;
using aidl::android::hardware::gnss::GnssLocation;
using aidl::android::hardware::gnss::IGnss;
using aidl::android::hardware::gnss::IGnssCallback;
using ndk::ScopedAStatus;

namespace {

constexpr char kSocket[] = "/dev/waydroid-gnss/nmea.sock";
constexpr size_t kMaxLine = 512;

int64_t realtime_ns() {
  timespec now = {};
  clock_gettime(CLOCK_REALTIME, &now);
  return static_cast<int64_t>(now.tv_sec) * 1000000000LL + now.tv_nsec;
}

int64_t boottime_ns() {
  timespec now = {};
  clock_gettime(CLOCK_BOOTTIME, &now);
  return static_cast<int64_t>(now.tv_sec) * 1000000000LL + now.tv_nsec;
}

int poll_retry(pollfd *fds, nfds_t count, int timeout_ms) {
  int result;
  do {
    result = poll(fds, count, timeout_ms);
  } while (result < 0 && errno == EINTR);
  return result;
}

class Gnss final : public BnGnss {
 public:
  bool init() {
    if (wake_fd_.get() < 0) return false;
    thread_ = std::thread(&Gnss::reader, this);
    return true;
  }

  ~Gnss() override {
    if (!thread_.joinable()) return;
    {
      std::lock_guard lock(state_mutex_);
      exiting_ = true;
      wake_reader();
    }
    thread_.join();
  }

  ScopedAStatus setCallback(const std::shared_ptr<IGnssCallback> &callback) override {
    if (!callback) return ScopedAStatus::fromExceptionCode(STATUS_BAD_VALUE);
    callback->gnssSetCapabilitiesCb(IGnssCallback::CAPABILITY_SCHEDULING);
    IGnssCallback::GnssSystemInfo info;
    info.yearOfHw = 2020;
    info.name = "OnePlus 8 host NMEA";
    callback->gnssSetSystemInfoCb(info);
    std::lock_guard lock(state_mutex_);
    callback_ = callback;
    if (requested_) wake_reader();
    return ScopedAStatus::ok();
  }

  ScopedAStatus start() override {
    set_requested(true);
    return ScopedAStatus::ok();
  }

  ScopedAStatus stop() override {
    // Android's foreground thread waits for this reply. Leave socket I/O and
    // callbacks to the reader, even if the host has stopped sending NMEA.
    set_requested(false);
    return ScopedAStatus::ok();
  }

  ScopedAStatus close() override {
    std::lock_guard lock(state_mutex_);
    requested_ = false;
    callback_.reset();
    wake_reader();
    return ScopedAStatus::ok();
  }

  ScopedAStatus setPositionMode(const IGnss::PositionModeOptions &options) override {
    if (options.mode != IGnss::GnssPositionMode::STANDALONE)
      return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    return ScopedAStatus::ok();
  }

  ScopedAStatus startSvStatus() override { return ScopedAStatus::ok(); }
  ScopedAStatus stopSvStatus() override { return ScopedAStatus::ok(); }
  ScopedAStatus startNmea() override { return ScopedAStatus::ok(); }
  ScopedAStatus stopNmea() override { return ScopedAStatus::ok(); }
  ScopedAStatus injectTime(int64_t, int64_t, int32_t) override { return ScopedAStatus::ok(); }
  ScopedAStatus injectLocation(const GnssLocation &) override { return ScopedAStatus::ok(); }
  ScopedAStatus injectBestLocation(const GnssLocation &) override { return ScopedAStatus::ok(); }
  ScopedAStatus deleteAidingData(IGnss::GnssAidingData) override { return ScopedAStatus::ok(); }
  ScopedAStatus getExtensionPsds(std::shared_ptr<aidl::android::hardware::gnss::IGnssPsds> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssConfiguration(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssConfiguration> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssMeasurement(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssMeasurementInterface> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssPowerIndication(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssPowerIndication> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssBatching(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssBatching> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssGeofence(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssGeofence> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssNavigationMessage(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssNavigationMessageInterface> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionAGnss(std::shared_ptr<aidl::android::hardware::gnss::IAGnss> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionAGnssRil(
      std::shared_ptr<aidl::android::hardware::gnss::IAGnssRil> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssDebug(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssDebug> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssVisibilityControl(
      std::shared_ptr<aidl::android::hardware::gnss::visibility_control::IGnssVisibilityControl> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionGnssAntennaInfo(
      std::shared_ptr<aidl::android::hardware::gnss::IGnssAntennaInfo> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }
  ScopedAStatus getExtensionMeasurementCorrections(
      std::shared_ptr<aidl::android::hardware::gnss::measurement_corrections::IMeasurementCorrectionsInterface> *) override {
    return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
  }

 private:
  void set_requested(bool requested) {
    std::lock_guard lock(state_mutex_);
    if (requested_ == requested) return;
    requested_ = requested;
    wake_reader();
  }

  void wake_reader() {
    const uint64_t value = 1;
    ssize_t result;
    do {
      result = write(wake_fd_.get(), &value, sizeof(value));
    } while (result < 0 && errno == EINTR);
  }

  bool wake_pending(int timeout_ms) {
    pollfd wake = {wake_fd_.get(), POLLIN, 0};
    return poll_retry(&wake, 1, timeout_ms) != 0;
  }

  int connect_host() {
    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    if (std::strlen(kSocket) >= sizeof(address.sun_path)) return -ENAMETOOLONG;
    std::strcpy(address.sun_path, kSocket);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -errno;
    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address))) {
      int error = -errno;
      ::close(fd);
      return error;
    }
    return fd;
  }

  void publish(IGnssCallback &callback, const nmea::Epoch &epoch) {
    GnssLocation location;
    location.gnssLocationFlags = GnssLocation::HAS_LAT_LONG;
    location.latitudeDegrees = epoch.latitude;
    location.longitudeDegrees = epoch.longitude;
    if (epoch.has_altitude) {
      location.gnssLocationFlags |= GnssLocation::HAS_ALTITUDE;
      location.altitudeMeters = epoch.altitude;
    }
    if (epoch.has_speed) {
      location.gnssLocationFlags |= GnssLocation::HAS_SPEED;
      location.speedMetersPerSec = epoch.speed;
    }
    if (epoch.has_bearing) {
      location.gnssLocationFlags |= GnssLocation::HAS_BEARING;
      location.bearingDegrees = epoch.bearing;
    }
    if (epoch.has_accuracy) {
      location.gnssLocationFlags |= GnssLocation::HAS_HORIZONTAL_ACCURACY;
      location.horizontalAccuracyMeters = epoch.accuracy;
    }
    location.timestampMillis = static_cast<int64_t>(epoch.time_ns / 1000000);
    const int64_t elapsed = boottime_ns();
    location.elapsedRealtime = ElapsedRealtime{
        .flags = ElapsedRealtime::HAS_TIMESTAMP_NS, .timestampNs = elapsed};
    callback.gnssLocationCb(location);
  }

  void sentence(const std::string &line, nmea::Epoch *epoch) {
    if (!nmea::checksum_ok(line)) return;
    auto f = nmea::fields(line);
    if (f.size() < 2 || f[0].size() < 5) return;
    const std::string type = f[0].substr(2);
    if (type == "RMC" && f.size() >= 10 && f[2] == "A") {
      if (!nmea::coordinate(f[3], f[4], 'N', 'S', &epoch->latitude) ||
          !nmea::coordinate(f[5], f[6], 'E', 'W', &epoch->longitude))
        return;
      epoch->has_lat_long = epoch->fix = true;
      epoch->time_ns = nmea::utc_ns(f[1], f[9], static_cast<uint64_t>(realtime_ns()));
      if (!f[7].empty()) {
        epoch->has_speed = true;
        epoch->speed = std::strtod(f[7].c_str(), nullptr) * 0.514444;
      }
      if (!f[8].empty()) {
        epoch->has_bearing = true;
        epoch->bearing = std::strtod(f[8].c_str(), nullptr);
      }
    } else if (type == "GGA" && f.size() >= 12 && std::atoi(f[6].c_str()) > 0) {
      if (!f[9].empty()) {
        epoch->has_altitude = true;
        epoch->altitude = std::strtod(f[9].c_str(), nullptr) +
                          (f[11].empty() ? 0 : std::strtod(f[11].c_str(), nullptr));
      }
      double hdop = f[8].empty() ? 0 : std::strtod(f[8].c_str(), nullptr);
      if (hdop > 0) {
        epoch->has_accuracy = true;
        epoch->accuracy = hdop * 5;
      }
    } else if (type == "GST" && f.size() >= 8 && !f[6].empty() && !f[7].empty()) {
      epoch->has_accuracy = true;
      epoch->accuracy = std::hypot(std::strtod(f[6].c_str(), nullptr),
                                   std::strtod(f[7].c_str(), nullptr));
    }
  }

  void read_stream(int fd, IGnssCallback &callback) {
    std::string buffer;
    nmea::Epoch epoch;
    char chunk[256];
    pollfd fds[] = {{wake_fd_.get(), POLLIN, 0}, {fd, POLLIN, 0}};
    while (poll_retry(fds, 2, -1) > 0 && !fds[0].revents) {
      ssize_t n = read(fd, chunk, sizeof(chunk));
      if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
      if (n <= 0) break;
      buffer.append(chunk, n);
      size_t newline;
      while ((newline = buffer.find('\n')) != std::string::npos) {
        std::string line = buffer.substr(0, newline);
        buffer.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > kMaxLine) continue;
        if (line.rfind("$GPGGA", 0) == 0 || line.rfind("$GNGGA", 0) == 0) {
          if (epoch.fix && !wake_pending(0)) publish(callback, epoch);
          epoch = nmea::Epoch();
        }
        sentence(line, &epoch);
      }
      if (buffer.size() > kMaxLine * 4) buffer.clear();
    }
    if (epoch.fix && !wake_pending(0)) publish(callback, epoch);
  }

  void reader() {
    using Status = IGnssCallback::GnssStatusValue;
    for (;;) {
      std::shared_ptr<IGnssCallback> callback;
      {
        // A state update after this snapshot must leave a wake pending.
        std::lock_guard lock(state_mutex_);
        uint64_t value;
        ssize_t result;
        do {
          result = read(wake_fd_.get(), &value, sizeof(value));
        } while (result < 0 && errno == EINTR);
        if (exiting_) return;
        if (requested_) callback = callback_;
      }
      if (!callback || !callback->gnssStatusCb(Status::SESSION_BEGIN).isOk()) {
        wake_pending(-1);
        continue;
      }

      while (!wake_pending(0)) {
        const int fd = connect_host();
        if (fd >= 0) {
          read_stream(fd, *callback);
          ::close(fd);
        }
        if (wake_pending(fd < 0 ? 500 : 1000)) break;
      }
      callback->gnssStatusCb(Status::SESSION_END);
    }
  }

  ndk::ScopedFileDescriptor wake_fd_{eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)};
  std::mutex state_mutex_;
  std::shared_ptr<IGnssCallback> callback_;
  bool requested_ = false;
  bool exiting_ = false;
  std::thread thread_;
};

}  // namespace

int main() {
  ALOGI("starting Waydroid NMEA GNSS HAL");
  ABinderProcess_setThreadPoolMaxThreadCount(1);
  ABinderProcess_startThreadPool();
  auto service = ndk::SharedRefBase::make<Gnss>();
  if (!service->init()) {
    __android_log_print(ANDROID_LOG_ERROR, "gnss-waydroid", "could not start Waydroid GNSS reader");
    return 1;
  }
  const std::string instance = std::string() + IGnss::descriptor + "/default";
  if (AServiceManager_addService(service->asBinder().get(), instance.c_str()) != STATUS_OK)
    return 1;
  ABinderProcess_joinThreadPool();
  return 0;
}
