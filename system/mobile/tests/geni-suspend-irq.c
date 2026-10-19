#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UART_PM_STATE_OFF 0
#define UART_PM_STATE_ON 1
#define SER_RS485_ENABLED 1
#define IRQ_NONE 0
#define IRQ_HANDLED 1
#define guard(kind) ignore_lock
#define scoped_guard(kind, ...) for (int once = 1; once; once = 0)

struct device { int unused; };
struct tty_port { int mutex; bool initialized, suspended; };
struct uart_state { struct tty_port port; };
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
    void *cons, *private_data;
};
struct uart_ops {
    void (*stop_tx)(struct uart_port *);
    void (*stop_rx)(struct uart_port *);
    void (*start_rx)(struct uart_port *);
    void (*set_mctrl)(struct uart_port *, unsigned int);
    int (*tx_empty)(struct uart_port *);
    void (*shutdown)(struct uart_port *);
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

static void ignore_lock(void *lock) { (void)lock; }
static void *dev_get_drvdata(struct device *dev) { return &target; }
static struct qcom_geni_serial_port *to_dev_port(struct uart_port *port) { return &target; }
static int uart_console(struct uart_port *port) { return console; }
static struct device *device_find_child(struct device *parent, void *match, int cb) { return &device; }
static bool device_may_wakeup(struct device *dev) { return wakeup; }
static void put_device(struct device *dev) { }
static void enable_irq_wake(int irq) { }
static void device_set_awake_path(struct device *dev) { }
static bool tty_port_initialized(struct tty_port *port) { return port->initialized; }
static void tty_port_set_initialized(struct tty_port *port, bool value) { port->initialized = value; }
static void tty_port_set_suspended(struct tty_port *port, bool value) { port->suspended = value; }
static void uart_change_pm(struct uart_state *s, int pm) { }
static void console_suspend(void *cons) { }
static void geni_icc_set_tag(int *se, int tag) { }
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
static void start_rx(struct uart_port *port) { pending_irq(port); }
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
    .shutdown = qcom_geni_serial_shutdown,
};
/* REAL CORE SUSPEND */
/* REAL GENI SUSPEND */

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
    irq_depth = initial_depth;
    for (int i = 0; i < repeats; i++) {
        bool expect_shutdown = state.port.initialized && !wakeup && !(console && !console_suspend_enabled);
        phase = 0;
        if (qcom_geni_serial_suspend(&device)) fail(name, "suspend error");
        if (spurious_disabled) fail(name, "pending IRQ was left unhandled while suspended");
        if (irq_depth != initial_depth + expect_shutdown) fail(name, "suspend changed IRQ ownership");
        /* serial_core clears this flag before startup on resume. Its full
         * resume path is not exercised here; these tests cover suspend. */
        port->suspended = 0;
        if (state.port.suspended) {
            if (qcom_geni_serial_startup(port)) fail(name, "startup error");
            state.port.initialized = true; state.port.suspended = false;
        }
        if (irq_depth != initial_depth) fail(name, "resume IRQ ownership imbalance");
    }
    if (mask_calls != unmask_calls) fail(name, "lifetime IRQ masks unbalanced");
    if (!strcmp(name, "initial-setup") && setup_calls != 1) fail(name, "startup setup not exercised");
    if (!strcmp(name, "console-kept-awake") && port->suspended) fail(name, "console unexpectedly suspended");
    puts(name);
    return 0;
}
