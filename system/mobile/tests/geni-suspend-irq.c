#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UART_PM_STATE_UNDEFINED 3
#define UART_PM_STATE_OFF 0
#define UART_PM_STATE_ON 1
#define SER_RS485_ENABLED 1
#define IRQ_NONE 0
#define IRQ_HANDLED 1
#define guard(kind) ignore_lock
#define scoped_guard(kind, ...) for (int once = 1; once; once = 0)

struct device {
    struct {
        int usage_count, child_count, disable_depth;
        bool ignore_children, needs_force_resume, smart_suspend, suspended;
    } power;
};
struct ktermios { unsigned int c_cflag, c_ispeed, c_ospeed; };
struct tty_struct { struct ktermios termios; };
struct console { unsigned int cflag, ispeed, ospeed; };
struct tty_port { int mutex; bool initialized, suspended; struct tty_struct *tty; };
struct uart_state { struct tty_port port; int pm_state; };
struct uart_driver { struct uart_state *state; };
struct uart_match { struct uart_port *port; struct uart_driver *drv; };
struct uart_ops;
struct uart_port {
    struct uart_state *state;
    struct device *dev;
    struct { struct device dev; } *port_dev;
    unsigned int line, irq, suspended, mctrl;
    struct { unsigned int flags; } rs485;
    const struct uart_ops *ops;
    const char *name;
    struct console *cons; void *private_data;
};
struct uart_ops {
    void (*stop_tx)(struct uart_port *);
    void (*stop_rx)(struct uart_port *);
    void (*start_rx)(struct uart_port *);
    void (*set_mctrl)(struct uart_port *, unsigned int);
    int (*tx_empty)(struct uart_port *);
    void (*shutdown)(struct uart_port *);
    int (*startup)(struct uart_port *);
    void (*start_tx)(struct uart_port *);
    void (*set_termios)(struct uart_port *, struct ktermios *, void *);
};
struct qcom_geni_private_data { struct uart_driver *drv; };
struct qcom_geni_serial_port { struct uart_port uport; bool setup; int se; };

static struct qcom_geni_serial_port target;
static struct uart_state state;
static struct uart_driver drv = { .state = &state };
static struct qcom_geni_private_data private_data = { .drv = &drv };
static struct device device;
static bool console, wakeup, console_suspend_enabled = true;
static int irq_depth, spurious_disabled, injections, phase, trigger_phase;
static int mask_calls, unmask_calls, setup_calls;
static int serial_match_port;
static bool resources = true, irq_wake;
static int runtime_suspend_error, runtime_resume_error, icc_tag;
static int force_suspend_calls, force_resume_calls;
#define QCOM_ICC_TAG_ALWAYS 2
#define atomic_read(p) (*(p))
#define GET_CALLBACK(dev, name) name
static bool pm_runtime_status_suspended(struct device *dev) { return dev->power.suspended; }
static void pm_runtime_disable(struct device *dev) { dev->power.disable_depth++; force_suspend_calls++; }
static void pm_runtime_enable(struct device *dev) {
    if (dev->power.disable_depth <= 0) { fputs("unbalanced runtime PM enable\n", stderr); exit(2); }
    dev->power.disable_depth--;
}
static void pm_runtime_set_suspended(struct device *dev) { dev->power.suspended = true; }
static void dev_pm_enable_wake_irq_check(struct device *dev, bool system) { }
static void dev_pm_disable_wake_irq_check(struct device *dev, bool system) { }
static void dev_pm_enable_wake_irq_complete(struct device *dev) { }
static bool dev_pm_smart_suspend(struct device *dev) { return dev->power.smart_suspend; }
static void pm_runtime_mark_last_busy(struct device *dev) { }
static int runtime_suspend(struct device *dev) {
    if (runtime_suspend_error) return runtime_suspend_error;
    resources = false; return 0;
}
static int runtime_resume(struct device *dev) {
    force_resume_calls++;
    if (runtime_resume_error) return runtime_resume_error;
    resources = true; return 0;
}
static int pm_runtime_resume_and_get(struct device *dev) {
    if (dev->power.suspended) { resources = true; dev->power.suspended = false; }
    dev->power.usage_count++; return 0;
}
static int pm_runtime_put_sync(struct device *dev) {
    dev->power.usage_count--;
    /* Model the runtime core's usage/child gating, not a hardware timer. */
    if (!dev->power.usage_count && !dev->power.child_count && !dev->power.disable_depth) {
        int ret = runtime_suspend(dev);
        if (ret) return ret;
        dev->power.suspended = true;
    }
    return 0;
}
bool pm_runtime_need_not_resume(struct device *dev);
/* REAL pm_runtime_force_suspend */
/* REAL pm_runtime_force_resume */
/* REAL pm_runtime_need_not_resume */

static void ignore_lock(void *lock) { (void)lock; }
static void *dev_get_drvdata(struct device *dev) { return &target; }
static struct qcom_geni_serial_port *to_dev_port(struct uart_port *port) { return &target; }
static int uart_console(struct uart_port *port) { return console; }
static struct device *device_find_child(struct device *parent, void *match, int cb) { return &device; }
static bool device_may_wakeup(struct device *dev) { return wakeup; }
static void put_device(struct device *dev) { }
static void enable_irq_wake(int irq) { irq_wake = true; }
static void disable_irq_wake(int irq) { irq_wake = false; }
static int irq_get_irq_data(int irq) { return irq; }
static bool irqd_is_wakeup_set(int irq) { return irq_wake; }
static void device_set_awake_path(struct device *dev) { }
static bool tty_port_initialized(struct tty_port *port) { return port->initialized; }
static void tty_port_set_initialized(struct tty_port *port, bool value) { port->initialized = value; }
static void tty_port_set_suspended(struct tty_port *port, bool value) { port->suspended = value; }
/* REAL GENI PM */
static void uart_change_pm(struct uart_state *s, int pm) {
    if (s->pm_state == pm) return;
    qcom_geni_serial_pm(&target.uport, pm, s->pm_state); s->pm_state = pm;
}
static bool tty_port_suspended(struct tty_port *port) { return port->suspended; }
static void console_resume(void *cons) { }
static void uart_change_line_settings(struct tty_struct *tty, struct uart_state *s, void *old) { }
static void uart_rs485_config(struct uart_port *port) { }
static void uart_shutdown(struct tty_struct *tty, struct uart_state *s) { s->port.initialized = false; }
static void set_termios(struct uart_port *port, struct ktermios *termios, void *old) { }
static void console_suspend(void *cons) { }
static void geni_icc_set_tag(int *se, int tag) { icc_tag = tag; }
static void geni_icc_set_bw(int *se) { }
#define QCOM_ICC_TAG_ACTIVE_ONLY 1
#define dev_err(...) ((void)0)
static void disable_irq(int irq) { irq_depth++; mask_calls++; }
static void enable_irq(int irq) {
    if (irq_depth <= 0) { fputs("unbalanced enable\n", stderr); exit(2); }
    irq_depth--; unmask_calls++;
}
static void uart_port_lock_irq(struct uart_port *port) { }
static void uart_port_unlock_irq(struct uart_port *port) { }
static void qcom_geni_serial_cancel_tx_cmd(struct uart_port *port) { }
static int qcom_geni_serial_port_setup(struct uart_port *port) { target.setup = true; setup_calls++; return 0; }

/* The ISR's only IRQ_NONE branch is pinned by the Python source gate.
 * A pending level IRQ while suspended is unacknowledged, eventually causing
 * the kernel's spurious-IRQ detector to disable this line, as observed live.
 * This models that consequence, not physical interrupt timing or hardware. */
static void pending_irq(struct uart_port *port) {
    phase++;
    if (phase != trigger_phase || irq_depth) return;
    injections++;
    if (port->suspended) { spurious_disabled++; irq_depth++; }
}
static void stop_tx(struct uart_port *port) { pending_irq(port); }
static void stop_rx(struct uart_port *port) { pending_irq(port); }
static void start_rx(struct uart_port *port) {
    if (!resources) { fputs("UART RX started without resources\n", stderr); exit(2); }
    pending_irq(port);
}
static void start_tx(struct uart_port *port) { }
static void set_mctrl(struct uart_port *port, unsigned int mctrl) { }
static int tx_empty(struct uart_port *port) { pending_irq(port); return 1; }
static void msleep(int ms) { }
static void qcom_geni_serial_stop_tx(struct uart_port *port) { port->ops->stop_tx(port); }
static void qcom_geni_serial_stop_rx(struct uart_port *port) { port->ops->stop_rx(port); }
static void qcom_geni_serial_start_rx(struct uart_port *port) { port->ops->start_rx(port); }

/* REAL GENI SHUTDOWN */
/* REAL GENI STARTUP */
static const struct uart_ops ops = {
    .stop_tx = stop_tx, .stop_rx = stop_rx, .start_rx = start_rx,
    .set_mctrl = set_mctrl, .tx_empty = tx_empty,
    .shutdown = qcom_geni_serial_shutdown, .startup = qcom_geni_serial_startup,
    .start_tx = start_tx, .set_termios = set_termios,
};
/* REAL CORE SUSPEND */
/* REAL CORE RESUME */
/* REAL GENI SUSPEND */
/* REAL GENI RESUME */

static void fail(const char *case_name, const char *message) {
    fprintf(stderr, "%s: %s (IRQ depth=%d, spurious=%d)\n", case_name, message, irq_depth, spurious_disabled);
    exit(1);
}
int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "";
    struct uart_port *port = &target.uport;
    int repeats = 1, initial_depth = 0;
    port->state = &state; port->dev = &device;
    static struct { struct device dev; } port_dev;
    /* The object is used only for its embedded device address. */
    port->port_dev = (void *)&port_dev;
    port->ops = &ops; port->private_data = &private_data;
    port->name = "test"; port->irq = 132; port->mctrl = 3;
    target.setup = true; state.port.initialized = true;
    static struct console cons;
    port->cons = &cons;
    state.pm_state = UART_PM_STATE_ON;
    device.power.usage_count = 2; device.power.child_count = 1;
    trigger_phase = 1;
    if (!strcmp(name, "pending-rx")) trigger_phase = 2;
    if (!strcmp(name, "pending-drain")) trigger_phase = 3;
    if (!strcmp(name, "repeat")) repeats = 100;
    if (!strcmp(name, "wakeup")) wakeup = true;
    if (!strcmp(name, "uninitialized")) { state.port.initialized = false; initial_depth = 1; }
    if (!strcmp(name, "already-masked")) initial_depth = 1;
    if (!strcmp(name, "console") || !strcmp(name, "console-kept-awake")) console = true;
    if (!strcmp(name, "console-kept-awake")) console_suspend_enabled = false;
    if (!strcmp(name, "initial-setup")) target.setup = false;
    if (!strcmp(name, "uninitialized")) { state.pm_state = UART_PM_STATE_OFF; device.power.usage_count = 1; }
    bool pm_case = !strcmp(name, "busy-child") || !strcmp(name, "busy-usage") ||
        !strcmp(name, "already-runtime-suspended") || !strcmp(name, "force-suspend-error") ||
        !strcmp(name, "force-resume-error") || !strcmp(name, "system-repeat") ||
        !strcmp(name, "wakeup-resources") || !strcmp(name, "console-live-resources") ||
        !strcmp(name, "console-sleep-resources") || !strcmp(name, "runtime-idle") ||
        !strcmp(name, "one-pm-reference") || !strcmp(name, "console-suspend-error");
    if (!strcmp(name, "busy-usage")) { device.power.usage_count = 3; device.power.child_count = 0; }
    if (!strcmp(name, "busy-child")) device.power.usage_count = 1;
    if (!strcmp(name, "already-runtime-suspended")) {
        device.power.usage_count = 0; device.power.child_count = 0;
        device.power.suspended = true; resources = false;
        state.pm_state = UART_PM_STATE_OFF; state.port.initialized = false; initial_depth = 1;
    }
    if (!strcmp(name, "force-suspend-error")) runtime_suspend_error = -5;
    if (!strcmp(name, "force-resume-error")) runtime_resume_error = -5;
    if (!strcmp(name, "system-repeat")) repeats = 100;
    if (!strcmp(name, "wakeup-resources")) wakeup = true;
    if (!strcmp(name, "console-live-resources")) { console = true; console_suspend_enabled = false; }
    if (!strcmp(name, "console-sleep-resources")) console = true;
    if (!strcmp(name, "runtime-idle")) { device.power.usage_count = 1; device.power.child_count = 0; }
    if (!strcmp(name, "one-pm-reference")) device.power.child_count = 0;
    if (!strcmp(name, "console-suspend-error")) { console = true; runtime_suspend_error = -5; }
    bool skip_pm = wakeup || (console && !console_suspend_enabled);
    bool was_active = resources;
    int initial_usage = device.power.usage_count;
    irq_depth = initial_depth;
    for (int i = 0; i < repeats; i++) {
        bool expect_shutdown = state.port.initialized && !wakeup && !(console && !console_suspend_enabled);
        phase = 0;
        int ret = qcom_geni_serial_suspend(&device);
        if (runtime_suspend_error) {
            if (ret != -5) fail(name, "lost force-suspend error");
            if (port->suspended || state.port.suspended || !state.port.initialized ||
                device.power.disable_depth || !resources || irq_depth != initial_depth ||
                device.power.usage_count != initial_usage)
                fail(name, "failed suspend did not restore port and PM ownership");
            if (console && icc_tag != QCOM_ICC_TAG_ALWAYS) fail(name, "failed suspend lost console ICC tag");
            puts(name); return 0;
        }
        if (ret) fail(name, "suspend error");
        if (pm_case && resources != (was_active && skip_pm)) fail(name, "incorrect sleep resource state");
        if (pm_case && device.power.disable_depth != !skip_pm) fail(name, "incorrect force-PM ownership");
        if (spurious_disabled) fail(name, "pending IRQ was left unhandled while suspended");
        if (irq_depth != initial_depth + expect_shutdown) fail(name, "suspend changed IRQ ownership");
        if (!pm_case && !force_suspend_calls) {
            /* Runtime PM resumes ordinary idle devices before serial-core startup. */
            resources = was_active;
        }
        ret = qcom_geni_serial_resume(&device);
        if (runtime_resume_error) {
            if (ret != -5 || !port->suspended || state.port.initialized ||
                !device.power.suspended || device.power.disable_depth || resources)
                fail(name, "failed force-resume entered serial startup or lost PM state");
            puts(name); return 0;
        }
        if (ret) fail(name, "resume error");
        if (device.power.disable_depth || device.power.usage_count != initial_usage)
            fail(name, "PM ownership leaked across resume");
        if (pm_case && resources != was_active) fail(name, "resume resources differ from entry");
        if (console && icc_tag != QCOM_ICC_TAG_ALWAYS) fail(name, "console ICC tag not restored");
        if (irq_depth != initial_depth) fail(name, "resume IRQ ownership imbalance");
    }
    if (pm_case && skip_pm && (force_suspend_calls || force_resume_calls)) fail(name, "force PM touched a wake/console-retained port");
    if (mask_calls != unmask_calls) fail(name, "lifetime IRQ masks unbalanced");
    if (!strcmp(name, "initial-setup") && setup_calls != 1) fail(name, "startup setup not exercised");
    if (!strcmp(name, "console-kept-awake") && port->suspended) fail(name, "console unexpectedly suspended");
    puts(name);
    return 0;
}
