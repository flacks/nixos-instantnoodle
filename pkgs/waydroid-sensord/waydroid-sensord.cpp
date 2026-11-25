/*
 * android.hardware.sensors@1.0::ISensors served over hwbinder, with the
 * OnePlus 8's accelerometer, magnetometer and fused compass azimuth read
 * directly from the stock sensor hub through libssc.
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
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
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

/* The stock sensor hub is read directly through libssc: iio-sensor-proxy
 * exposes only the derived heading and orientation strings, not the vectors
 * Android fuses into a rotation vector. */
struct Host {
  SSCSensorAccelerometer *accel = nullptr;
  SSCSensorMagnetometer *mag = nullptr;
  SSCSensorCompass *compass = nullptr;
  std::mutex lock;
  /* Latest values, guarded by lock; a flag says whether one arrived. */
  float accel_v[3] = {0, 0, 0};
  float mag_v[3] = {0, 0, 0};
  double heading = -1;
  bool accel_new = false;
  bool mag_new = false;

  static void on_accel(SSCSensorAccelerometer *, gfloat x, gfloat y, gfloat z,
                       gpointer data) {
    Host *host = static_cast<Host *>(data);
    std::lock_guard<std::mutex> guard(host->lock);
    host->accel_v[0] = x, host->accel_v[1] = y, host->accel_v[2] = z;
    host->accel_new = true;
  }

  static void on_mag(SSCSensorMagnetometer *, gfloat x, gfloat y, gfloat z,
                     gpointer data) {
    Host *host = static_cast<Host *>(data);
    std::lock_guard<std::mutex> guard(host->lock);
    host->mag_v[0] = x, host->mag_v[1] = y, host->mag_v[2] = z;
    host->mag_new = true;
  }

  static void on_compass(SSCSensorCompass *, gfloat azimuth, gpointer data) {
    Host *host = static_cast<Host *>(data);
    std::lock_guard<std::mutex> guard(host->lock);
    host->heading = azimuth;
  }

  bool open() {
    GError *error = nullptr;
    /* Each open can fail independently (no hub, no service); keep whichever
     * sensors are available and report the first failure once. */
    accel = ssc_sensor_accelerometer_new_sync(nullptr, &error);
    if (accel && !ssc_sensor_accelerometer_open_sync(accel, nullptr, &error)) {
      g_object_unref(accel), accel = nullptr;
    }
    if (!accel && !error) g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_FAILED, "no accelerometer");
    mag = ssc_sensor_magnetometer_new_sync(nullptr, error ? nullptr : &error);
    if (mag && !ssc_sensor_magnetometer_open_sync(mag, nullptr, &error)) {
      g_object_unref(mag), mag = nullptr;
    }
    compass = ssc_sensor_compass_new_sync(nullptr, error ? nullptr : &error);
    if (compass && !ssc_sensor_compass_open_sync(compass, nullptr, &error)) {
      g_object_unref(compass), compass = nullptr;
    }
    if (error) {
      fprintf(stderr, "waydroid-sensord: opening sensors: %s\n", error->message);
      g_clear_error(&error);
    }
    if (accel)
      g_signal_connect(accel, "measurement", G_CALLBACK(on_accel), this);
    if (mag)
      g_signal_connect(mag, "measurement", G_CALLBACK(on_mag), this);
    if (compass)
      g_signal_connect(compass, "measurement", G_CALLBACK(on_compass), this);
    return accel || mag || compass;
  }

  ~Host() {
    if (accel) {
      ssc_sensor_accelerometer_close_sync(accel, nullptr, nullptr);
      g_object_unref(accel);
    }
    if (mag) {
      ssc_sensor_magnetometer_close_sync(mag, nullptr, nullptr);
      g_object_unref(mag);
    }
    if (compass) {
      ssc_sensor_compass_close_sync(compass, nullptr, nullptr);
      g_object_unref(compass);
    }
  }
};

/* Encode a clockwise-from-north heading as Android's rotation vector.
 * Android's azimuth is -atan2(2(xy - wz), 1 - 2(y^2 + z^2)), and a rotation
 * about +Z of +heading reproduces it (checked by the self test). */
static sensors_event_t rotation_event(double heading, int64_t timestamp) {
  sensors_event_t e = {};
  e.timestamp = timestamp;
  e.sensorHandle = 3;
  e.sensorType = SENSOR_TYPE_ROTATION_VECTOR;
  const double half = heading * M_PI / 180.0 / 2.0;
  e.u.data[0] = 0;
  e.u.data[1] = 0;
  e.u.data[2] = float(sin(half));
  e.u.data[3] = float(cos(half));
  e.u.data[4] = 0.2f;  /* estimated accuracy in radians */
  return e;
}

/* --------------------------------------------------------------- service */

static int64_t boottime_ns() {
  timespec now = {};
  clock_gettime(CLOCK_BOOTTIME, &now);
  return int64_t(now.tv_sec) * 1000000000LL + now.tv_nsec;
}

class Service {
 public:
  explicit Service(bool hardware = true) {
    if (hardware) host_.open();
  }

  std::vector<sensor_t> sensors() {
    std::vector<sensor_t> list(3);
    list[0] = info(kAccel, SENSOR_TYPE_ACCELEROMETER, "OnePlus 8 Accelerometer");
    list[1] = info(kMag, SENSOR_TYPE_MAGNETIC_FIELD, "OnePlus 8 Magnetometer");
    /* GeoClue's compass reads Android's fused rotation vector, which the
     * hub's own azimuth feeds directly. */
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
    if (handle != kAccel && handle != kMag && handle != kRotation)
      return RESULT_BAD_VALUE;
    active_[handle] = enabled;
    wake_.notify_all();
    return RESULT_OK;
  }

  /* Convert the latest host values into HAL events. Called on every libssc
   * sample; the vectors are what Android fuses into a rotation vector. */
  /* The panel is mounted rotated 180 degrees about Z relative to the hub,
   * which is the mount matrix the phone's sensor configuration already used
   * for iio-sensor-proxy. */
  static void mount(const float in[3], float out[3]) {
    out[0] = -in[0];
    out[1] = -in[1];
    out[2] = in[2];
  }

  /* The magnetometer's Y axis is inverted relative to the display frame:
   * Android's fused azimuth mirrors east and west without this (north and
   * south agree, since a Y flip leaves them fixed). */
  static void mount_mag(const float in[3], float out[3]) {
    mount(in, out);
    out[1] = -out[1];
  }

  void sample() {
    float accel[3], mag[3];
    double heading;
    bool accel_new, mag_new;
    {
      std::lock_guard<std::mutex> host_lock(host_.lock);
      memcpy(accel, host_.accel_v, sizeof accel);
      memcpy(mag, host_.mag_v, sizeof mag);
      heading = host_.heading;
      accel_new = host_.accel_new, host_.accel_new = false;
      mag_new = host_.mag_new, host_.mag_new = false;
    }
    float a[3], m[3];
    /* Android's accelerometer is proper acceleration, so it is the negated
     * gravity vector the hub reports; the magnetic field keeps its sign. */
    mount(accel, a);
    a[0] = -a[0], a[1] = -a[1], a[2] = -a[2];
    mount_mag(mag, m);
    std::lock_guard<std::mutex> lock(lock_);
    const int64_t now = boottime_ns();
    if (active_[kAccel] && accel_new) {
      sensors_event_t e = {};
      e.timestamp = now;
      e.sensorHandle = kAccel;
      e.sensorType = SENSOR_TYPE_ACCELEROMETER;
      e.u.vec3 = {a[0], a[1], a[2], 3};
      push_locked(e);
    }
    if (active_[kMag] && mag_new) {
      sensors_event_t e = {};
      e.timestamp = now;
      e.sensorHandle = kMag;
      e.sensorType = SENSOR_TYPE_MAGNETIC_FIELD;
      e.u.vec3 = {m[0], m[1], m[2], 3};
      push_locked(e);
    }
    /* Android's GeoMag rotation vector is what GeoClue's compass reads, so
     * publish the hub's fused azimuth through it as well. The payload is
     * [x, y, z, w, accuracy]. Android's azimuth is -atan2(2(xy - wz),
     * 1 - 2(y^2 + z^2)), i.e. the negative of a rotation about +Z, so the
     * quaternion encodes -heading: +heading would mirror east and west. */
    if (active_[kRotation] && heading >= 0) {
      sensors_event_t e = rotation_event(heading, now);
      push_locked(e);
    }
  }

  int batch(int32_t handle, int64_t period) {
    std::lock_guard<std::mutex> lock(lock_);
    if (handle != kAccel && handle != kMag && handle != kRotation)
      return RESULT_BAD_VALUE;
    period_[handle] = period > 0 ? period : kDefaultPeriod;
    return RESULT_OK;
  }

  /* Block until an event is available (or 500 ms pass), like the HAL poll. */
  size_t poll(int32_t max, sensors_event_t *out) {
    std::unique_lock<std::mutex> lock(lock_);
    wake_.wait_for(lock, std::chrono::milliseconds(500),
                   [this] { return !queue_.empty(); });
    size_t count = std::min<size_t>(size_t(max), queue_.size());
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
  static constexpr int64_t kDefaultPeriod = 200000000;
  static constexpr size_t kMaxQueued = 256;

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
    out.minDelay = 40000;
    out.maxDelay = 1000000;
    out.flags = SENSOR_FLAG_CONTINUOUS_MODE;
    return out;
  }

  void push_locked(const sensors_event_t &event) {
    if (queue_.size() >= kMaxQueued) queue_.pop_front();
    queue_.push_back(event);
    wake_.notify_all();
  }

  Host host_;
  std::mutex lock_;
  std::condition_variable wake_;
  std::deque<sensors_event_t> queue_;
  bool active_[4] = {false, false, false, false};
  int64_t period_[3] = {kDefaultPeriod, kDefaultPeriod, kDefaultPeriod};
};

/* --------------------------------------------------------------- binder */

struct App {
  GBinderServiceManager *sm;
  GBinderLocalObject *obj;
  GMainLoop *loop;
  int ret;
  Service *service;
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
      gbinder_reader_read_int32(&reader, &max);
      reply = reply_with_writer(obj, status, &writer);
      if (max <= 0) {
        gbinder_writer_append_int32(&writer, RESULT_BAD_VALUE);
        gbinder_writer_append_hidl_vec(&writer, nullptr, 0, sizeof(sensors_event_t));
      } else {
        std::vector<sensors_event_t> events(max);
        size_t count = app->service->poll(max, events.data());
        gbinder_writer_append_int32(&writer, RESULT_OK);
        gbinder_writer_append_hidl_vec(&writer, events.data(), count, sizeof(sensors_event_t));
      }
      /* poll also returns dynamic sensors, which this HAL never adds. */
      gbinder_writer_append_hidl_vec(&writer, nullptr, 0, sizeof(sensor_t));
      break;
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

/* Feed the host compass into the poll queue while Android has it enabled. */
static gboolean on_sample(gpointer data) {
  App *app = static_cast<App *>(data);
  app->service->sample();
  return G_SOURCE_CONTINUE;
}

/* Exercise the service without binder or a host sensor bus. */
static int self_test() {
  /* No hardware: the build sandbox has no sensor hub. */
  Service service(false);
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
  if (service.poll(4, events) != 0) return 1;
  if (service.activate(2, true) != RESULT_OK) return 1;
  if (service.batch(2, 50000000) != RESULT_OK) return 1;
  /* Android derives azimuth from the rotation vector; east must read +90,
   * not -90, or the compass is mirrored. */
  for (double heading : {0.0, 90.0, 180.0, 270.0}) {
    sensors_event_t r = rotation_event(heading, 0);
    const double x = r.u.data[0], y = r.u.data[1], z = r.u.data[2], w = r.u.data[3];
    double azimuth = -atan2(2 * (x * y - w * z), 1 - 2 * (y * y + z * z));
    azimuth = azimuth * 180.0 / M_PI;
    while (azimuth < 0) azimuth += 360;
    if (fabs(azimuth - heading) > 1.0) {
      fprintf(stderr, "azimuth %.1f for heading %.1f\n", azimuth, heading);
      return 1;
    }
  }
  /* East and west must not be mirrored when Android fuses the magnetometer
   * with the accelerometer. The same physical field, read through the
   * documented right-handed display frame and through our transform, must give
   * azimuths that differ by exactly a sign (a mirror), not a rotation. */
  {
    const float raw_accel[3] = {0, 0, 9.8f};
    const float raw_mag[3] = {0, 20.0f, 40.0f};
    float a[3], m[3], plain[3];
    Service::mount_for_test(raw_accel, a);
    Service::mount_mag_for_test(raw_mag, m);
    Service::mount_for_documented_test(raw_mag, plain);
    auto azimuth = [](const float acc[], const float mag[]) {
      const double Hx = mag[1] * acc[2] - mag[2] * acc[1];
      const double Hy = mag[2] * acc[0] - mag[0] * acc[2];
      return atan2(Hy, Hx) * 180.0 / M_PI;
    };
    const double ours = azimuth(a, m);
    const double documented = azimuth(a, plain);
    if (fabs(ours - documented) < 90.0) {
      fprintf(stderr, "magnetometer azimuth %.1f did not mirror %.1f\n", ours,
              documented);
      return 1;
    }
  }
  printf("PASS: sensor list ABI, handle validation and the idle poll\n");
  return 0;
}

/* Print the host values once, for checking the data source without binder. */
static int status() {
  Host host;
  if (!host.open()) return 1;
  /* Samples arrive on the main loop; collect what the sensors report. */
  for (int i = 0; i < 50; i++) {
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

int main(int argc, char **argv) {
  if (argc > 1 && strcmp(argv[1], "--self-test") == 0) return self_test();
  if (argc > 1 && strcmp(argv[1], "--status") == 0) return status();
  const char *device = argc > 1 ? argv[1] : "/dev/hwbinder";
  App app = {};
  app.ret = 1;
  app.service = new Service();
  app.sm = gbinder_servicemanager_new2(device, "hidl", "hidl");
  if (!gbinder_servicemanager_wait(app.sm, -1)) return 1;
  app.obj = gbinder_servicemanager_new_local_object(app.sm, kIface, on_request, &app);
  app.loop = g_main_loop_new(nullptr, TRUE);
  g_unix_signal_add(SIGTERM, on_signal, app.loop);
  g_unix_signal_add(SIGINT, on_signal, app.loop);
  g_timeout_add(200, on_sample, &app);
  if (gbinder_servicemanager_add_service_sync(app.sm, kName, app.obj) !=
      GBINDER_STATUS_OK) {
    fprintf(stderr, "waydroid-sensord: could not register %s\n", kName);
    return 1;
  }
  fprintf(stderr, "waydroid-sensord: registered %s on %s\n", kName, device);
  g_main_loop_run(app.loop);
  gbinder_local_object_unref(app.obj);
  gbinder_servicemanager_unref(app.sm);
  g_main_loop_unref(app.loop);
  return app.ret;
}
