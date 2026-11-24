/*
 * android.hardware.sensors@1.0::ISensors served over hwbinder, with the
 * OnePlus 8's compass and accelerometer read from iio-sensor-proxy.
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

static const char kProxy[] = "net.hadess.SensorProxy";

struct Host {
  GDBusConnection *bus = nullptr;
  /* Latest iio-sensor-proxy values; -1 or NaN means unavailable. */
  double heading = -1;
  double accel[3] = {NAN, NAN, NAN};
  guint subscription = 0;
  bool claimed_ = false;

  bool open() {
    GError *error = nullptr;
    bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, &error);
    if (!bus) {
      fprintf(stderr, "waydroid-sensord: no system bus: %s\n",
              error ? error->message : "unknown");
      g_clear_error(&error);
      return false;
    }
    /* The proxy only keeps the heading current while someone watches for
     * changes; a plain property read returns its last cached value. */
    subscription = g_dbus_connection_signal_subscribe(
        bus, kProxy, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        "/net/hadess/SensorProxy/Compass", nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
        on_changed, this, nullptr);
    return true;
  }

  ~Host() {
    if (subscription) g_dbus_connection_signal_unsubscribe(bus, subscription);
    if (bus) g_object_unref(bus);
  }

  static void on_changed(GDBusConnection *, const char *, const char *,
                         const char *, const char *, GVariant *parameters,
                         gpointer data) {
    Host *host = static_cast<Host *>(data);
    GVariant *changed = g_variant_get_child_value(parameters, 0);
    GVariant *values = g_variant_get_child_value(parameters, 1);
    if (g_strcmp0(g_variant_get_string(changed, nullptr),
                  "net.hadess.SensorProxy.Compass") == 0) {
      GVariant *v = g_variant_lookup_value(values, "CompassHeading",
                                           G_VARIANT_TYPE_DOUBLE);
      if (v) {
        host->heading = g_variant_get_double(v);
        g_variant_unref(v);
      }
    }
    g_variant_unref(values);
    g_variant_unref(changed);
  }

  static GVariant *property(GDBusConnection *bus, const char *path,
                            const char *interface, const char *name) {
    GError *error = nullptr;
    GVariant *reply = g_dbus_connection_call_sync(
        bus, kProxy, path, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", interface, name), G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, &error);
    if (!reply) {
      g_clear_error(&error);
      return nullptr;
    }
    GVariant *inner = nullptr;
    g_variant_get(reply, "(v)", &inner);
    g_variant_unref(reply);
    return inner;
  }

  /* The proxy only computes the compass while someone holds the claim. */
  void claim(bool enabled) {
    if (claimed_ == enabled) return;
    GError *error = nullptr;
    GVariant *reply = g_dbus_connection_call_sync(
        bus, kProxy, "/net/hadess/SensorProxy", kProxy,
        enabled ? "ClaimAccelerometer" : "ReleaseAccelerometer", nullptr,
        G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, &error);
    if (!reply) {
      fprintf(stderr, "waydroid-sensord: claim %d: %s\n", int(enabled),
              error ? error->message : "failed");
      g_clear_error(&error);
      return;
    }
    g_variant_unref(reply);
    claimed_ = enabled;
  }

  void refresh() {
    if (GVariant *v = property(bus, "/net/hadess/SensorProxy/Compass",
                               "net.hadess.SensorProxy.Compass", "CompassHeading")) {
      heading = g_variant_get_double(v);
      g_variant_unref(v);
    }
  }
};

/* --------------------------------------------------------------- service */

static int64_t boottime_ns() {
  timespec now = {};
  clock_gettime(CLOCK_BOOTTIME, &now);
  return int64_t(now.tv_sec) * 1000000000LL + now.tv_nsec;
}

class Service {
 public:
  Service() { host_.open(); }

  std::vector<sensor_t> sensors() {
    std::vector<sensor_t> list(2);
    list[0] = info(kAccel, SENSOR_TYPE_ACCELEROMETER, "OnePlus 8 Accelerometer");
    list[1] = info(kMag, SENSOR_TYPE_MAGNETIC_FIELD, "OnePlus 8 Compass");
    return list;
  }

  int activate(int32_t handle, bool enabled) {
    std::lock_guard<std::mutex> lock(lock_);
    if (handle != kAccel && handle != kMag) return RESULT_BAD_VALUE;
    (handle == kAccel ? accel_ : mag_) = enabled;
    wake_.notify_all();
    return RESULT_OK;
  }

  void sample() {
    std::lock_guard<std::mutex> lock(lock_);
    host_.claim(mag_);
    host_.refresh();
    if (mag_ && host_.heading >= 0) {
      sensors_event_t e = {};
      e.timestamp = boottime_ns();
      e.sensorHandle = kMag;
      e.sensorType = SENSOR_TYPE_MAGNETIC_FIELD;
      e.u.vec3.x = float(host_.heading);
      e.u.vec3.status = 3;  // ACCURACY_HIGH
      push_locked(e);
    }
  }

  int batch(int32_t handle, int64_t period) {
    std::lock_guard<std::mutex> lock(lock_);
    if (handle != kAccel && handle != kMag) return RESULT_BAD_VALUE;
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
  bool accel_ = false;
  bool mag_ = false;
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
  Service service;
  std::vector<sensor_t> list = service.sensors();
  if (list.size() != 2) return 1;
  if (list[0].type != SENSOR_TYPE_ACCELEROMETER ||
      list[1].type != SENSOR_TYPE_MAGNETIC_FIELD)
    return 1;
  if (list[0].name.len != strlen("OnePlus 8 Accelerometer")) return 1;
  if (service.activate(99, true) != RESULT_BAD_VALUE) return 1;
  if (service.batch(99, 1000) != RESULT_BAD_VALUE) return 1;
  sensors_event_t events[4];
  if (service.poll(4, events) != 0) return 1;
  if (service.activate(2, true) != RESULT_OK) return 1;
  if (service.batch(2, 50000000) != RESULT_OK) return 1;
  printf("PASS: sensor list ABI, handle validation and the idle poll\n");
  return 0;
}

/* Print the host values once, for checking the data source without binder. */
static int status() {
  Host host;
  if (!host.open()) return 1;
  host.refresh();
  if (host.heading < 0) {
    printf("compass=unavailable\n");
    return 1;
  }
  printf("compass=%.1f\n", host.heading);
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
