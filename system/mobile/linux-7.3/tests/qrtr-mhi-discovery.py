"""Check both MHI completion orders and repeated callbacks with the driver's own handshake code."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).read_text()
start = source.index("static void qcom_mhi_qrtr_hello_progress(")
helper = source[start:source.index("\n}", start) + 2]
start = source.index("enum {\n\tQRTR_HELLO_WAIT_RX")
flags = source[start:source.index("\n};", start) + 3]
fixture = """
#include <assert.h>
#include <stdatomic.h>
#define BIT(n) (1U << (n))
#define unlikely(x) (x)
#define atomic_read(p) atomic_load(p)
#define atomic_fetch_andnot(bit, p) atomic_fetch_and((p), ~(bit))
struct qrtr_mhi_dev { atomic_int hello_pending; unsigned int addressed_hello; };
static void schedule_work(unsigned int *count) { ++*count; }
""" + flags + "\n" + helper + """
int main(void)
{
    for (int enabled = 0; enabled <= 1; ++enabled) {
        for (unsigned int sequence = 0; sequence < 256; ++sequence) {
            unsigned int seen = 0;
            unsigned int both = QRTR_HELLO_WAIT_RX | QRTR_HELLO_WAIT_TX;
            struct qrtr_mhi_dev dev = { .hello_pending = enabled ? both : 0 };

            for (int i = 0; i < 8; ++i) {
                int bit = (sequence & BIT(i)) ? QRTR_HELLO_WAIT_RX : QRTR_HELLO_WAIT_TX;
                seen |= bit;
                qcom_mhi_qrtr_hello_progress(&dev, bit);
                assert(dev.addressed_hello == (unsigned int)(enabled && seen == both));
            }
        }
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "discovery.c"
    path.write_text(fixture)
    binary = path.with_suffix("")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra",
                    "-Werror", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: SDX55 startup handshake, both completion orders and repeated callbacks")
