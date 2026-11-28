/*
 * android.hardware.sensors@1.0::ISensors served over hwbinder, with the
 * OnePlus 8's accelerometer and magnetometer from libssc and the magnetic
 * heading shared with native applications by iio-sensor-proxy.
 *
 * The Waydroid container shares the host's hwbinder domain. Installing this
 * program as `waydroid-sensord` stops Waydroid from enabling its stub HAL
 * (`waydroid.stub_sensors_hal`) and makes it start this daemon with the
 * hwbinder device, so Android's sensor service talks to the host.
 *
 * The wire format follows android.hardware.sensors@1.0 (AOSP, Apache-2.0);
 * the hwbinder access uses libgbinder (BSD-3-Clause).
 */
#include <gbinder.h>
#include <gio/gio.h>
#include <glib-unix.h>
/* Some libssc headers lack extern "C" guards; keep C linkage for the symbols. */
extern "C" {
#include <libssc.h>
#include <libssc-sensor-magnetometer.h>
}

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

/* ------------------------------------------------------------------ ABI */
/* Android's HIDL sensor ABI, as defined by android.hardware.sensors@1.0. */

#define ALIGNED(x) __attribute__((aligned(x)))

typedef struct _hidl_string {
  union {
    uint64_t value;
    const char *str;
  } data;
  uint32_t len;
  uint8_t owns_buffer;
  uint8_t pad[3];
} ALIGNED(8) hidl_string;

typedef enum {
  SENSOR_TYPE_META_DATA = 0,
  SENSOR_TYPE_ACCELEROMETER = 1,
  SENSOR_TYPE_MAGNETIC_FIELD = 2,
  SENSOR_TYPE_ORIENTATION = 3,
  SENSOR_TYPE_GYROSCOPE = 4,
  SENSOR_TYPE_LIGHT = 5,
  SENSOR_TYPE_PROXIMITY = 8,
  SENSOR_TYPE_ROTATION_VECTOR = 11,
} sensor_type_t;

enum {
  SENSOR_FLAG_WAKE_UP = 1u,
  SENSOR_FLAG_CONTINUOUS_MODE = 0u,
  SENSOR_FLAG_ON_CHANGE_MODE = 2u,
  SENSOR_FLAG_ONE_SHOT_MODE = 4u,
  SENSOR_FLAG_SPECIAL_REPORTING_MODE = 6u,
};

typedef struct {
  int32_t handle ALIGNED(4);
  hidl_string name ALIGNED(8);
  hidl_string vendor ALIGNED(8);
  int32_t version ALIGNED(4);
  int32_t type ALIGNED(4);
  hidl_string typeAsString ALIGNED(8);
  float maxRange ALIGNED(4);
  float resolution ALIGNED(4);
  float power ALIGNED(4);
  int32_t minDelay ALIGNED(4);
  uint32_t fifoReservedEventCount ALIGNED(4);
  uint32_t fifoMaxEventCount ALIGNED(4);
  hidl_string requiredPermission ALIGNED(8);
  int32_t maxDelay ALIGNED(4);
  uint32_t flags ALIGNED(4);
} ALIGNED(8) sensor_t;

typedef struct {
  float x ALIGNED(4);
  float y ALIGNED(4);
  float z ALIGNED(4);
  int8_t status ALIGNED(1);
} ALIGNED(4) vec3_t;

typedef union {
  vec3_t vec3 ALIGNED(4);
  float scalar ALIGNED(4);
  float data[16] ALIGNED(4);
} ALIGNED(8) event_payload_t;

typedef struct {
  int64_t timestamp ALIGNED(8);
  int32_t sensorHandle ALIGNED(4);
  int32_t sensorType ALIGNED(4);
  event_payload_t u ALIGNED(8);
} ALIGNED(8) sensors_event_t;

static_assert(sizeof(sensor_t) == 112, "sensor_t ABI");
static_assert(sizeof(sensors_event_t) == 80, "sensors_event_t ABI");

enum binder_call {
  GET_SENSORS_LIST = GBINDER_FIRST_CALL_TRANSACTION,
  SET_OPERATION_MODE,
  ACTIVATE,
  POLL,
  BATCH,
  FLUSH,
  INJECT_SENSOR_DATA,
  REGISTER_DIRECT_CHANNEL,
  UNREGISTER_DIRECT_CHANNEL,
  CONFIG_DIRECT_REPORT,
};

enum {
  RESULT_OK = 0,
  RESULT_PERMISSION_DENIED = -1,
  RESULT_NO_MEMORY = -12,
  RESULT_BAD_VALUE = -22,
  RESULT_INVALID_OPERATION = -38,
};

static const char kIface[] = "android.hardware.sensors@1.0::ISensors";
static const char kName[] = "default";

/* ------------------------------------------------------------- host data */

/* iio-sensor-proxy owns the fused compass stream. The raw sensors still need
 * libssc because the proxy does not publish their vectors. */
struct Host {
  SSCSensorAccelerometer *accel = nullptr;
  SSCSensorMagnetometer *mag = nullptr;
  std::mutex lock;
  /* Latest values, guarded by lock. */
  float accel_v[3] = {0, 0, 0};
  float mag_v[3] = {0, 0, 0};
  double heading = -1;
  /* When each value last arrived, in milliseconds. */
  int64_t accel_at = 0;
  int64_t mag_at = 0;
  int64_t heading_at = 0;

  static int64_t now_ms() {
    timespec now = {};
    clock_gettime(CLOCK_BOOTTIME, &now);
    return int64_t(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
  }

  static void on_accel(SSCSensorAccelerometer *, gfloat x, gfloat y, gfloat z,
                       gpointer data) {
    Host *host = static_cast<Host *>(data);
    std::lock_guard<std::mutex> guard(host->lock);
    host->accel_v[0] = x, host->accel_v[1] = y, host->accel_v[2] = z;
    host->accel_at = now_ms();
  }

  static void on_mag(SSCSensorMagnetometer *, gfloat x, gfloat y, gfloat z,
                     gpointer data) {
    Host *host = static_cast<Host *>(data);
    std::lock_guard<std::mutex> guard(host->lock);
    host->mag_v[0] = x, host->mag_v[1] = y, host->mag_v[2] = z;
    host->mag_at = now_ms();
  }

  void start_compass() {
    compass_calls_ = g_cancellable_new();
    g_object_set_data(G_OBJECT(compass_calls_), "heading-host", this);
    g_dbus_proxy_new_for_bus(G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, nullptr,
                             kSensorProxy, kCompassPath, kCompassInterface,
                             compass_calls_, compass_ready, g_object_ref(compass_calls_));
  }

  /* libssc's discovery blocks its callback while it retries, so the sensors
   * are opened strictly one at a time, and a failed or silent sensor is
   * reopened later instead of staying dead for the process lifetime. */
  void maintain(bool need_accel = true, bool need_mag = true) {
    std::lock_guard<std::mutex> guard(open_lock);
    const int64_t now = now_ms();
    if (need_accel && next_try_[0] <= now) {
      if (!accel || !accel_at || silent(accel_at, now)) {
        close_accel();
        accel = open_accel();
        next_try_[0] = now + (accel ? kSilentMs : kRetryMs);
      }
    }
    if (need_mag && next_try_[1] <= now) {
      if (!mag || !mag_at || silent(mag_at, now)) {
        close_mag();
        mag = open_mag();
        next_try_[1] = now + (mag ? kSilentMs : kRetryMs);
      }
    }
  }

  ~Host() {
    if (compass_calls_) {
      g_object_set_data(G_OBJECT(compass_calls_), "heading-host", nullptr);
      g_cancellable_cancel(compass_calls_);
    }
    if (compass_proxy_) {
      g_signal_handlers_disconnect_by_data(compass_proxy_, this);
      if (compass_claimed_)
        g_dbus_connection_call(g_dbus_proxy_get_connection(compass_proxy_),
                               compass_owner_.c_str(), kCompassPath, kCompassInterface,
                               "ReleaseCompass", nullptr, nullptr, G_DBUS_CALL_FLAGS_NONE,
                               1000, nullptr, nullptr, nullptr);
    }
    g_clear_object(&compass_proxy_);
    g_clear_object(&compass_calls_);
    close_accel();
    close_mag();
  }

 private:
  static constexpr char kSensorProxy[] = "net.hadess.SensorProxy";
  static constexpr char kCompassPath[] = "/net/hadess/SensorProxy/Compass";
  static constexpr char kCompassInterface[] = "net.hadess.SensorProxy.Compass";
  static constexpr int64_t kRetryMs = 5000;
  static constexpr int64_t kSilentMs = 15000;
  std::mutex open_lock;
  int64_t next_try_[2] = {};
  GDBusProxy *compass_proxy_ = nullptr;
  GCancellable *compass_calls_ = nullptr;
  std::string compass_owner_;
  bool compass_claimed_ = false;

  struct CompassClaim {
    GCancellable *calls;
    std::string owner;
  };

  void update_heading() {
    double next = -1;
    if (compass_claimed_) {
      g_autoptr(GVariant) available =
          g_dbus_proxy_get_cached_property(compass_proxy_, "HasCompass");
      g_autoptr(GVariant) value =
          g_dbus_proxy_get_cached_property(compass_proxy_, "CompassHeading");
      if (available && g_variant_is_of_type(available, G_VARIANT_TYPE_BOOLEAN) &&
          g_variant_get_boolean(available) && value &&
          g_variant_is_of_type(value, G_VARIANT_TYPE_DOUBLE)) {
        const double degrees = g_variant_get_double(value);
        if (isfinite(degrees) && degrees >= 0 && degrees <= 360)
          next = degrees == 360 ? 0 : degrees;
      }
    }
    std::lock_guard<std::mutex> guard(lock);
    heading = next;
    heading_at = next < 0 ? 0 : now_ms();
  }

  static void compass_claimed(GObject *source, GAsyncResult *result, gpointer data) {
    auto *claim = static_cast<CompassClaim *>(data);
    auto *host = static_cast<Host *>(g_object_get_data(G_OBJECT(claim->calls), "heading-host"));
    g_autoptr(GError) error = nullptr;
    g_autoptr(GVariant) reply =
        g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    if (host && claim->owner == host->compass_owner_) {
      host->compass_claimed_ = reply != nullptr;
      if (error)
        fprintf(stderr, "waydroid-sensord: compass claim: %s\n", error->message);
      host->update_heading();
    }
    g_object_unref(claim->calls);
    delete claim;
  }

  static void compass_owner_changed(GDBusProxy *proxy, GParamSpec *, gpointer data) {
    auto *host = static_cast<Host *>(data);
    g_autofree char *owner = g_dbus_proxy_get_name_owner(proxy);
    if (host->compass_owner_ == (owner ? owner : "")) return;
    host->compass_owner_ = owner ? owner : "";
    host->compass_claimed_ = false;
    host->update_heading();
    if (owner) {
      auto *claim = new CompassClaim{static_cast<GCancellable *>(g_object_ref(host->compass_calls_)), owner};
      g_dbus_connection_call(g_dbus_proxy_get_connection(proxy), owner, kCompassPath,
                             kCompassInterface, "ClaimCompass", nullptr, G_VARIANT_TYPE_UNIT,
                             G_DBUS_CALL_FLAGS_NONE, 3000, host->compass_calls_, compass_claimed, claim);
    }
  }

  static void compass_properties_changed(GDBusProxy *, GVariant *, const char *const *, gpointer data) {
    static_cast<Host *>(data)->update_heading();
  }

  static void compass_ready(GObject *, GAsyncResult *result, gpointer data) {
    g_autoptr(GCancellable) calls = static_cast<GCancellable *>(data);
    auto *host = static_cast<Host *>(g_object_get_data(G_OBJECT(calls), "heading-host"));
    g_autoptr(GError) error = nullptr;
    g_autoptr(GDBusProxy) proxy = g_dbus_proxy_new_for_bus_finish(result, &error);
    if (!host) return;
    if (!proxy) {
      fprintf(stderr, "waydroid-sensord: compass proxy: %s\n", error->message);
      return;
    }
    host->compass_proxy_ = g_steal_pointer(&proxy);
    g_signal_connect(host->compass_proxy_, "notify::g-name-owner", G_CALLBACK(compass_owner_changed), host);
    g_signal_connect(host->compass_proxy_, "g-properties-changed", G_CALLBACK(compass_properties_changed), host);
    compass_owner_changed(host->compass_proxy_, nullptr, host);
  }

  static bool silent(int64_t at, int64_t now) {
    return at != 0 && now - at > kSilentMs;
  }

  SSCSensorAccelerometer *open_accel() {
    GError *error = nullptr;
    SSCSensorAccelerometer *sensor = ssc_sensor_accelerometer_new_sync(nullptr, &error);
    if (sensor) {
      g_signal_connect(sensor, "measurement", G_CALLBACK(on_accel), this);
      if (!ssc_sensor_accelerometer_open_sync(sensor, nullptr, &error)) {
        g_signal_handlers_disconnect_by_data(sensor, this);
        g_clear_object(&sensor);
      }
    }
    if (error) {
      fprintf(stderr, "waydroid-sensord: accelerometer: %s\n", error->message);
      g_clear_error(&error);
    }
    return sensor;
  }

  SSCSensorMagnetometer *open_mag() {
    GError *error = nullptr;
    SSCSensorMagnetometer *sensor = ssc_sensor_magnetometer_new_sync(nullptr, &error);
    if (sensor) {
      g_signal_connect(sensor, "measurement", G_CALLBACK(on_mag), this);
      if (!ssc_sensor_magnetometer_open_sync(sensor, nullptr, &error)) {
        g_signal_handlers_disconnect_by_data(sensor, this);
        g_clear_object(&sensor);
      }
    }
    if (error) {
      fprintf(stderr, "waydroid-sensord: magnetometer: %s\n", error->message);
      g_clear_error(&error);
    }
    return sensor;
  }

  void close_accel() {
    if (!accel) return;
    g_signal_handlers_disconnect_by_func(accel, (gpointer) on_accel, this);
    ssc_sensor_accelerometer_close_sync(accel, nullptr, nullptr);
    g_object_unref(accel);
    accel = nullptr;
    accel_at = 0;
  }

  void close_mag() {
    if (!mag) return;
    g_signal_handlers_disconnect_by_func(mag, (gpointer) on_mag, this);
    ssc_sensor_magnetometer_close_sync(mag, nullptr, nullptr);
    g_object_unref(mag);
    mag = nullptr;
    mag_at = 0;
  }

};

/* --------------------------------------------------------------- service */

/* SensorManager.getOrientation uses atan2(R[1], R[4]). The host proxy
 * supplies azimuth only, so encode heading around Z with unknown accuracy. */
static sensors_event_t rotation_event(double heading, int64_t timestamp) {
  sensors_event_t e = {};
  e.timestamp = timestamp;
  e.sensorHandle = 3;
  e.sensorType = SENSOR_TYPE_ROTATION_VECTOR;
  const double half = -remainder(heading, 360.0) * M_PI / 360.0;
  e.u.data[0] = 0;
  e.u.data[1] = 0;
  e.u.data[2] = float(sin(half));
  e.u.data[3] = float(cos(half));
  e.u.data[4] = -1.0f;
  return e;
}

class Service {
 public:
  static constexpr size_t kMaxQueued = 256;

  void start() { host_.start_compass(); }

  void maintain() {
    bool accel, mag;
    {
      std::lock_guard<std::mutex> guard(lock_);
      accel = active_[kAccel];
      mag = active_[kMag];
    }
    host_.maintain(accel, mag);
  }

  std::vector<sensor_t> sensors() {
    std::vector<sensor_t> list(3);
    list[0] = info(kAccel, SENSOR_TYPE_ACCELEROMETER, "OnePlus 8 Accelerometer");
    list[1] = info(kMag, SENSOR_TYPE_MAGNETIC_FIELD, "OnePlus 8 Magnetometer");
    /* Map applications such as CoMaps consume azimuth through this sensor. */
    list[2] = info(kRotation, SENSOR_TYPE_ROTATION_VECTOR, "OnePlus 8 Rotation Vector");
    return list;
  }

  static void mount_for_test(const float in[3], float out[3]) {
    mount(in, out);
    out[0] = -out[0], out[1] = -out[1], out[2] = -out[2];
  }

  static void mount_for_documented_test(const float in[3], float out[3]) {
    mount(in, out);
  }

  static void mount_mag_for_test(const float in[3], float out[3]) {
    mount_mag(in, out);
  }

  int activate(int32_t handle, bool enabled) {
    std::lock_guard<std::mutex> lock(lock_);
    if (!known_handle(handle))
      return RESULT_BAD_VALUE;
    if (active_[handle] == enabled) return RESULT_OK;
    active_[handle] = enabled;
    last_sent_[handle] = 0;
    if (!enabled)
      queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [handle](const auto &event) {
        return event.sensorHandle == handle;
      }), queue_.end());
    return RESULT_OK;
  }

  /* The panel is mounted rotated 180 degrees about Z relative to the hub,
   * which is the mount matrix the phone's sensor configuration already used
   * for iio-sensor-proxy. */
  static void mount(const float in[3], float out[3]) {
    out[0] = -in[0];
    out[1] = -in[1];
    out[2] = in[2];
  }

  static void mount_mag(const float in[3], float out[3]) {
    mount(in, out);
  }

  void sample() {
    float accel[3], mag[3];
    double heading;
    int64_t accel_at, mag_at, heading_at;
    {
      std::lock_guard<std::mutex> host_lock(host_.lock);
      memcpy(accel, host_.accel_v, sizeof accel);
      memcpy(mag, host_.mag_v, sizeof mag);
      heading = host_.heading;
      accel_at = host_.accel_at;
      mag_at = host_.mag_at;
      heading_at = host_.heading_at;
    }
    float a[3], m[3];
    /* Android's accelerometer is proper acceleration, so it is the negated
     * gravity vector the hub reports; the magnetic field keeps its sign. */
    mount(accel, a);
    a[0] = -a[0], a[1] = -a[1], a[2] = -a[2];
    mount_mag(mag, m);
    std::lock_guard<std::mutex> lock(lock_);
    if (send_sample(kAccel, accel_at)) {
      sensors_event_t e = {};
      e.timestamp = accel_at * 1000000;
      e.sensorHandle = kAccel;
      e.sensorType = SENSOR_TYPE_ACCELEROMETER;
      e.u.vec3 = {a[0], a[1], a[2], 3};
      push_locked(e);
    }
    if (send_sample(kMag, mag_at)) {
      sensors_event_t e = {};
      e.timestamp = mag_at * 1000000;
      e.sensorHandle = kMag;
      e.sensorType = SENSOR_TYPE_MAGNETIC_FIELD;
      e.u.vec3 = {m[0], m[1], m[2], 3};
      push_locked(e);
    }
    if (heading >= 0 && send_sample(kRotation, heading_at)) {
      sensors_event_t e = rotation_event(heading, heading_at * 1000000);
      push_locked(e);
    }
  }

  int batch(int32_t handle, int64_t period) {
    std::lock_guard<std::mutex> lock(lock_);
    if (!known_handle(handle))
      return RESULT_BAD_VALUE;
    period_[handle] = std::clamp(period > 0 ? period : kDefaultPeriod, kMinPeriod, kMaxPeriod);
    return RESULT_OK;
  }

  size_t dequeue(size_t max, sensors_event_t *out) {
    std::lock_guard<std::mutex> lock(lock_);
    size_t count = std::min(max, queue_.size());
    for (size_t i = 0; i < count; i++) {
      out[i] = queue_.front();
      queue_.pop_front();
    }
    return count;
  }

 private:
  static constexpr int32_t kAccel = 1;
  static constexpr int32_t kMag = 2;
  static constexpr int32_t kRotation = 3;
  static constexpr int64_t kMinPeriod = 40000000;
  static constexpr int64_t kMaxPeriod = 1000000000;
  static constexpr int64_t kDefaultPeriod = 200000000;

  static bool known_handle(int32_t handle) { return handle >= kAccel && handle <= kRotation; }

  bool send_sample(int32_t handle, int64_t milliseconds) {
    const int64_t timestamp = milliseconds * 1000000;
    if (!active_[handle] || timestamp == 0 ||
        (last_sent_[handle] && timestamp - last_sent_[handle] < period_[handle]))
      return false;
    last_sent_[handle] = timestamp;
    return true;
  }

  static sensor_t info(int32_t handle, int32_t type, const char *name) {
    sensor_t out = {};
    out.handle = handle;
    out.name.data.str = name;
    out.name.len = strlen(name);
    out.name.owns_buffer = TRUE;
    out.vendor.data.str = "OnePlus 8";
    out.vendor.len = strlen("OnePlus 8");
    out.vendor.owns_buffer = TRUE;
    /* Empty strings still need non-null data for the (len + 1)-byte write. */
    out.typeAsString.data.str = "";
    out.typeAsString.len = 0;
    out.typeAsString.owns_buffer = TRUE;
    out.requiredPermission.data.str = "";
    out.requiredPermission.len = 0;
    out.requiredPermission.owns_buffer = TRUE;
    out.version = 1;
    out.type = type;
    out.maxRange = type == SENSOR_TYPE_ACCELEROMETER ? 39.2f : 360.0f;
    out.resolution = 0.01f;
    out.power = 0.5f;
    out.minDelay = kMinPeriod / 1000;
    out.maxDelay = kMaxPeriod / 1000;
    out.flags = SENSOR_FLAG_CONTINUOUS_MODE;
    return out;
  }

  void push_locked(const sensors_event_t &event) {
    if (queue_.size() >= kMaxQueued) queue_.pop_front();
    queue_.push_back(event);
  }

  Host host_;
  std::mutex lock_;
  std::deque<sensors_event_t> queue_;
  std::array<bool, kRotation + 1> active_{};
  std::array<int64_t, kRotation + 1> last_sent_{};
  std::array<int64_t, kRotation + 1> period_{0, kDefaultPeriod, kDefaultPeriod, kDefaultPeriod};
};

/* --------------------------------------------------------------- binder */

struct App {
  GBinderServiceManager *sm;
  GBinderLocalObject *obj;
  GMainLoop *loop;
  Service *service;
  GBinderRemoteRequest *pending_poll;
  size_t poll_max;
  int64_t poll_deadline;
};

static void write_string_with_parent(GBinderWriter *writer, const hidl_string *str,
                                     uint32_t index, uint32_t offset) {
  GBinderParent parent = {.index = index, .offset = offset};
  /* Strings are NULL-terminated, hence len + 1. */
  gbinder_writer_append_buffer_object_with_parent(writer, str->data.str,
                                                 str->len + 1, &parent);
}

#define write_info_string(w, ptr, field, index, off) \
  write_string_with_parent(w, &(ptr)->field, index, \
                           (off) + (guint8 *)(&(ptr)->field) - (guint8 *)(ptr))

static void write_info_strings(GBinderWriter *writer, const sensor_t *sensor,
                               uint32_t index, uint32_t i) {
  const uint32_t offset = sizeof(*sensor) * i;
  write_info_string(writer, sensor, name, index, offset);
  write_info_string(writer, sensor, vendor, index, offset);
  write_info_string(writer, sensor, typeAsString, index, offset);
  write_info_string(writer, sensor, requiredPermission, index, offset);
}

static GBinderLocalReply *reply_with_writer(GBinderLocalObject *obj, int *status,
                                            GBinderWriter *writer) {
  GBinderLocalReply *reply = gbinder_local_object_new_reply(obj);
  gbinder_local_reply_append_int32(reply, GBINDER_STATUS_OK);
  *status = GBINDER_STATUS_OK;
  gbinder_local_reply_init_writer(reply, writer);
  return reply;
}

static GBinderLocalReply *poll_reply(GBinderLocalObject *obj, int *status, int32_t result,
                                    const sensors_event_t *events, size_t count) {
  GBinderWriter writer;
  GBinderLocalReply *reply = reply_with_writer(obj, status, &writer);
  gbinder_writer_append_int32(&writer, result);
  gbinder_writer_append_hidl_vec(&writer, events, count, sizeof(sensors_event_t));
  /* This HAL does not add dynamic sensors. */
  gbinder_writer_append_hidl_vec(&writer, nullptr, 0, sizeof(sensor_t));
  return reply;
}

static GBinderLocalReply *on_request(GBinderLocalObject *obj,
                                     GBinderRemoteRequest *req, guint code,
                                     guint, int *status, void *user_data) {
  App *app = static_cast<App *>(user_data);
  GBinderLocalReply *reply = nullptr;
  GBinderReader reader;
  GBinderWriter writer;

  gbinder_remote_request_init_reader(req, &reader);
  if (g_strcmp0(gbinder_remote_request_interface(req), kIface) != 0) return nullptr;

  switch (code) {
    case GET_SENSORS_LIST: {
      std::vector<sensor_t> list = app->service->sensors();
      const uint32_t count = list.size();
      reply = reply_with_writer(obj, status, &writer);
      GBinderHidlVec *vec = gbinder_writer_new0(&writer, GBinderHidlVec);
      sensor_t *sensors = static_cast<sensor_t *>(
          gbinder_writer_malloc0(&writer, count * sizeof(sensor_t)));
      vec->data.ptr = sensors;
      vec->count = count;
      vec->owns_buffer = TRUE;
      memcpy(sensors, list.data(), count * sizeof(sensor_t));
      GBinderParent vec_parent;
      vec_parent.index = gbinder_writer_append_buffer_object(&writer, vec, sizeof(*vec));
      vec_parent.offset = GBINDER_HIDL_VEC_BUFFER_OFFSET;
      uint32_t index = gbinder_writer_append_buffer_object_with_parent(
          &writer, sensors, count * sizeof(sensor_t), &vec_parent);
      for (uint32_t i = 0; i < count; i++) write_info_strings(&writer, sensors + i, index, i);
      break;
    }
    case SET_OPERATION_MODE: {
      int32_t mode = 0;
      gbinder_reader_read_int32(&reader, &mode);
      reply = reply_with_writer(obj, status, &writer);
      gbinder_writer_append_int32(&writer, mode == 0 ? RESULT_OK : RESULT_BAD_VALUE);
      break;
    }
    case ACTIVATE: {
      int32_t handle = 0;
      gboolean enabled = FALSE;
      gbinder_reader_read_int32(&reader, &handle);
      gbinder_reader_read_bool(&reader, &enabled);
      reply = reply_with_writer(obj, status, &writer);
      gbinder_writer_append_int32(&writer, app->service->activate(handle, enabled == TRUE));
      break;
    }
    case POLL: {
      int32_t max = 0;
      if (!gbinder_reader_read_int32(&reader, &max) || max <= 0)
        return poll_reply(obj, status, RESULT_BAD_VALUE, nullptr, 0);
      if (app->pending_poll)
        return poll_reply(obj, status, RESULT_INVALID_OPERATION, nullptr, 0);
      std::array<sensors_event_t, Service::kMaxQueued> events;
      const size_t limit = std::min(static_cast<size_t>(max), events.size());
      const size_t count = app->service->dequeue(limit, events.data());
      if (count)
        return poll_reply(obj, status, RESULT_OK, events.data(), count);

      /* GBinder dispatches transactions on the same main context as sensor
       * callbacks. Defer the reply so a poll can wait for those callbacks. */
      gbinder_remote_request_block(req);
      app->pending_poll = gbinder_remote_request_ref(req);
      app->poll_max = limit;
      app->poll_deadline = g_get_monotonic_time() + 500000;
      return nullptr;
    }
    case BATCH: {
      int32_t handle = 0;
      int64_t period = 0;
      int64_t latency = 0;
      gbinder_reader_read_int32(&reader, &handle);
      gbinder_reader_read_int64(&reader, &period);
      gbinder_reader_read_int64(&reader, &latency);
      reply = reply_with_writer(obj, status, &writer);
      gbinder_writer_append_int32(&writer, app->service->batch(handle, period));
      break;
    }
    case FLUSH: {
      int32_t handle = 0;
      gbinder_reader_read_int32(&reader, &handle);
      reply = reply_with_writer(obj, status, &writer);
      gbinder_writer_append_int32(
          &writer, handle == 1 || handle == 2 ? RESULT_OK : RESULT_BAD_VALUE);
      break;
    }
    case INJECT_SENSOR_DATA: {
      reply = reply_with_writer(obj, status, &writer);
      gbinder_writer_append_int32(&writer, RESULT_INVALID_OPERATION);
      break;
    }
    case REGISTER_DIRECT_CHANNEL:
    case CONFIG_DIRECT_REPORT: {
      reply = reply_with_writer(obj, status, &writer);
      gbinder_writer_append_int32(&writer, RESULT_INVALID_OPERATION);
      gbinder_writer_append_int32(&writer, -1);
      break;
    }
    case UNREGISTER_DIRECT_CHANNEL: {
      reply = reply_with_writer(obj, status, &writer);
      gbinder_writer_append_int32(&writer, RESULT_INVALID_OPERATION);
      break;
    }
    default:
      break;
  }
  return reply;
}

static gboolean on_signal(gpointer data) {
  g_main_loop_quit(static_cast<GMainLoop *>(data));
  return G_SOURCE_CONTINUE;
}

static gboolean on_maintenance(gpointer data) {
  static_cast<App *>(data)->service->maintain();
  return G_SOURCE_CONTINUE;
}

static gboolean on_sample(gpointer data) {
  App *app = static_cast<App *>(data);
  app->service->sample();
  if (app->pending_poll) {
    std::array<sensors_event_t, Service::kMaxQueued> events;
    const size_t count = app->service->dequeue(app->poll_max, events.data());
    if (count || g_get_monotonic_time() >= app->poll_deadline) {
      int status = 0;
      GBinderLocalReply *reply = poll_reply(app->obj, &status, RESULT_OK, events.data(), count);
      gbinder_remote_request_complete(app->pending_poll, reply, status);
      gbinder_local_reply_unref(reply);
      gbinder_remote_request_unref(app->pending_poll);
      app->pending_poll = nullptr;
    }
  }
  return G_SOURCE_CONTINUE;
}

/* Exercise the service without binder or a host sensor bus. */
static int self_test() {
  /* No hardware: the build sandbox has no sensor hub. */
  Service service;
  std::vector<sensor_t> list = service.sensors();
  if (list.size() != 3) return 1;
  if (list[0].type != SENSOR_TYPE_ACCELEROMETER ||
      list[1].type != SENSOR_TYPE_MAGNETIC_FIELD ||
      list[2].type != SENSOR_TYPE_ROTATION_VECTOR)
    return 1;
  if (list[0].name.len != strlen("OnePlus 8 Accelerometer")) return 1;
  if (service.activate(99, true) != RESULT_BAD_VALUE) return 1;
  if (service.batch(99, 1000) != RESULT_BAD_VALUE) return 1;
  sensors_event_t events[4];
  if (service.dequeue(4, events) != 0) return 1;
  if (service.activate(2, true) != RESULT_OK) return 1;
  if (service.batch(2, 50000000) != RESULT_OK) return 1;
  if (service.batch(3, 66667000) != RESULT_OK) return 1;
  /* Android derives azimuth from the rotation vector; east must read +90,
   * not -90, or the compass is mirrored. */
  for (double heading : {0.0, 90.0, 180.0, 270.0}) {
    sensors_event_t r = rotation_event(heading, 0);
    const double x = r.u.data[0], y = r.u.data[1], z = r.u.data[2], w = r.u.data[3];
    double azimuth = atan2(2 * (x * y - w * z), 1 - 2 * (x * x + z * z)) * 180.0 / M_PI;
    if (fabs(remainder(azimuth - heading, 360.0)) > 0.1 || r.u.data[4] != -1.0f) {
      fprintf(stderr, "azimuth %.1f for heading %.1f\n", azimuth, heading);
      return 1;
    }
  }
  printf("PASS: sensor list ABI, rotation batching, idle dequeue and Android azimuth\n");
  return 0;
}

/* Print the host values once, for checking the data source without binder. */
static int status() {
  Host host;
  host.start_compass();
  /* Samples arrive on the main loop; give discovery time to open them. */
  for (int i = 0; i < 100; i++) {
    host.maintain();
    if (!g_main_context_iteration(nullptr, FALSE)) g_usleep(100000);
  }
  std::lock_guard<std::mutex> guard(host.lock);
  if (host.heading < 0) {
    printf("compass=unavailable\n");
    return 1;
  }
  printf("compass=%.1f accel=%.2f,%.2f,%.2f mag=%.1f,%.1f,%.1f\n", host.heading,
         host.accel_v[0], host.accel_v[1], host.accel_v[2], host.mag_v[0],
         host.mag_v[1], host.mag_v[2]);
  return 0;
}

/* Print the raw hub vectors and the heading for every sample. Point the phone
 * at a known direction (the host compass app is authoritative) and compare
 * each axis' sign to locate a mirrored axis. */
static int vectors() {
  Host host;
  host.start_compass();
  printf("age_s  heading  ax ay az  mx my mz (raw hub frame)\n");
  fflush(stdout);
  /* Print once a second with the age of each value, so a stopped stream is
   * visible as a growing age instead of a repeated line. */
  for (int i = 0; i < 600; i++) {
    host.maintain();
    g_main_context_iteration(nullptr, FALSE);
    if (i % 10 == 0) {
      std::lock_guard<std::mutex> guard(host.lock);
      const int64_t now = Host::now_ms();
      printf("%5.1f  %6.1f  %+6.2f %+6.2f %+6.2f  %+7.1f %+7.1f %+7.1f\n",
             (now - std::max({host.accel_at, host.mag_at, host.heading_at})) / 1000.0,
             host.heading, host.accel_v[0], host.accel_v[1], host.accel_v[2],
             host.mag_v[0], host.mag_v[1], host.mag_v[2]);
      fflush(stdout);
    }
    g_usleep(100000);
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "--self-test") == 0) return self_test();
  if (argc > 1 && strcmp(argv[1], "--status") == 0) return status();
  if (argc > 1 && strcmp(argv[1], "--vectors") == 0) return vectors();
  const char *device = argc > 1 ? argv[1] : "/dev/hwbinder";
  App app = {};
  Service service;
  app.service = &service;
  app.sm = gbinder_servicemanager_new2(device, "hidl", "hidl");
  if (!gbinder_servicemanager_wait(app.sm, -1)) return 1;
  app.obj = gbinder_servicemanager_new_local_object(app.sm, kIface, on_request, &app);
  app.loop = g_main_loop_new(nullptr, TRUE);
  if (gbinder_servicemanager_add_service_sync(app.sm, kName, app.obj) !=
      GBINDER_STATUS_OK) {
    fprintf(stderr, "waydroid-sensord: could not register %s\n", kName);
    return 1;
  }
  service.start();
  const guint term = g_unix_signal_add(SIGTERM, on_signal, app.loop);
  const guint interrupt = g_unix_signal_add(SIGINT, on_signal, app.loop);
  const guint sampling = g_timeout_add(40, on_sample, &app);
  const guint maintenance = g_timeout_add_seconds(1, on_maintenance, &app);
  fprintf(stderr, "waydroid-sensord: registered %s on %s\n", kName, device);
  g_main_loop_run(app.loop);
  g_source_remove(maintenance);
  g_source_remove(sampling);
  g_source_remove(term);
  g_source_remove(interrupt);
  if (app.pending_poll) {
    gbinder_remote_request_complete(app.pending_poll, nullptr, -ECANCELED);
    gbinder_remote_request_unref(app.pending_poll);
  }
  gbinder_local_object_unref(app.obj);
  gbinder_servicemanager_unref(app.sm);
  g_main_loop_unref(app.loop);
  return 0;
}
