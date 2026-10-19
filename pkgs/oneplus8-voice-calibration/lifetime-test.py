#!/usr/bin/env python3
"""Fault-inject the actual calibration provider against synthetic DMA/APR."""

import re
import os
import subprocess
import tempfile
from pathlib import Path

import argparse

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", type=Path, required=True)
parser.add_argument("--data", type=Path, required=True)
args = parser.parse_args()
source = re.sub(r"^#include.*\n", "", args.source.read_text(), flags=re.MULTILINE)
data = "".join(
    (args.data / f"oneplus8-voice-{name}-data.h").read_text()
    for name in ("stream", "device", "processor")
)
shim = r"""
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16, __le16;
typedef uint32_t u32, __le32;
typedef uint64_t __le64, dma_addr_t;
#define __packed __attribute__((packed))
#define __init
#define __exit
#define static_assert _Static_assert
#define MODULE_PARM_DESC(...)
#define MODULE_DESCRIPTION(...)
#define MODULE_LICENSE(...)
#define module_param(...)
#define module_init(...)
#define module_exit(...)
#define BIT_ULL(n) (1ULL << (n))
#define PAGE_SIZE 4096
#define ALIGN(x, a) (((x) + (a) - 1) & ~((a) - 1))
#define IS_ALIGNED(x, a) (((x) % (a)) == 0)
#define IOMMU_DOMAIN_DMA 3
#define GFP_KERNEL 0
#define GFP_DMA32 0
#define __GFP_ZERO 0
#define DMA_BIDIRECTIONAL 0
#define ERR_PTR(n) ((void *)(intptr_t)(n))
#define PTR_ERR(p) ((intptr_t)(p))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define cpu_to_le64(x) (x)
#define cpu_to_le32(x) (x)
#define cpu_to_le16(x) (x)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define pr_info(...) ((void)0)
#define pr_warn(...) ((void)0)
#define QCOM_SSR_BEFORE_SHUTDOWN 1
#define NOTIFY_OK 0
#define Q6VOICE_PATH_VOICEMMODE1 6
#define THIS_MODULE 0
#define VOICE_RX_VOLUME_MAX_STEP 8
#define DIV_ROUND_CLOSEST(n,d) (((n) + (d)/2)/(d))
#define APR_HDR_SIZE 20
struct apr_hdr { u8 rest[16]; u32 opcode; } __packed;
#define pkt_size rest[0]
struct apr_pkt { struct apr_hdr hdr; };
struct device { int unused; };
struct platform_device { struct { void *driver; } dev; };
struct device_node { int unused; };
struct of_phandle_args { struct device_node *np; int args_count; int args[2]; };
struct iommu_domain { int type; };
struct page { u8 data[PAGE_SIZE * 16]; u32 physical; };
struct q6voice_session { int unused; };
struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); };
static struct device_node node;
static struct platform_device pdev;
static struct iommu_domain domain = {.type = IOMMU_DOMAIN_DMA};
static struct q6voice_session sessions[3];
static struct page *pages[2];
static int alloc_failure, map_failure, bad_translation;
static int allocated, freed, mapped_pages, unmapped_pages;
static int pins, locks, device_refs, notifier_refs, commands, fail_command, restart_command;
static struct notifier_block *notifier;
static int of_machine_is_compatible(const char *s) { return 1; }
static struct device_node *of_find_compatible_node(void *a, void *b, const char *c) { return &node; }
static int of_parse_phandle_with_args(struct device_node *n, const char *p, const char *c,
                                     int i, struct of_phandle_args *args) {
  *args = (struct of_phandle_args){.np = &node, .args_count = 2, .args = {0x1801, 0}};
  return 0;
}
static void of_node_put(void *n) {}
static struct platform_device *of_find_device_by_node(void *n) { ++device_refs; pdev.dev.driver = &pdev; return &pdev; }
static void device_lock(void *d) { assert(locks++ == 0); }
static void device_unlock(void *d) { assert(--locks == 0); }
static void put_device(void *d) { assert(--device_refs == 0); }
static struct iommu_domain *iommu_get_domain_for_dev(void *d) { return &domain; }
static struct page *alloc_page(int flags) {
  if (allocated + 1 == alloc_failure) return NULL;
  struct page *p = calloc(1, sizeof(*p)); assert(p);
  p->physical = 0x10000 + allocated * PAGE_SIZE * 16; pages[allocated++] = p; return p;
}
static struct page *alloc_pages(int flags, int order) { assert(order == 4); return alloc_page(flags); }
static void *page_address(struct page *p) { return p->data; }
static uint64_t page_to_phys(struct page *p) { return p->physical; }
static dma_addr_t dma_map_page(void *d, struct page *p, int offset, int size, int dir) {
  ++mapped_pages; if (mapped_pages == map_failure) return 0; return p->physical + 0x100000;
}
static bool dma_mapping_error(void *d, dma_addr_t a) { return a == 0; }
static uint64_t iommu_iova_to_phys(void *d, dma_addr_t a) { if (bad_translation && a == 0x128000) return 0; return a - 0x100000; }
static void dma_unmap_page(void *d, dma_addr_t a, int size, int dir) { ++unmapped_pages; }
static void __free_page(struct page *p) { ++freed; free(p); }
static void __free_pages(struct page *p, int order) { assert(order == 4); __free_page(p); }
static void *qcom_register_ssr_notifier(const char *n, struct notifier_block *nb) { ++notifier_refs; notifier = nb; return nb; }
static void qcom_unregister_ssr_notifier(void *c, void *nb) { --notifier_refs; }
static int q6voice_common_send_response(struct q6voice_session *, struct apr_hdr *, u32, u16, u32 *);
static int q6voice_common_send(struct q6voice_session *, struct apr_hdr *);

#define WARN_ON(x) assert(!(x))
struct mutex { bool held; };
#define DEFINE_MUTEX(n) struct mutex n
static void mutex_lock(struct mutex *m) { assert(!m->held); m->held = true; }
static void mutex_unlock(struct mutex *m) { assert(m->held); m->held = false; }
struct q6voice_calibration_ops {
  int owner;
  int (*prepare)(struct q6voice_session *, struct q6voice_session *, struct q6voice_session *, void **);
  int (*release)(void *);
  int (*set_rx_volume)(void *, unsigned int);
};
/* Stereo configuration and gain transport have separate wire tests. Here
 * they succeed so the complete provider lifecycle is exercised unchanged. */
static int voice_mfc_configure(struct q6voice_session *s, bool *invalid,
                               int *mix, int *format) {
  if (*invalid) return -ESHUTDOWN;
  *mix = *format = 0; return 0;
}
static int voice_rx_volume_set(struct q6voice_session *s, unsigned int step,
                                bool *invalid) {
  return *invalid ? -ESHUTDOWN : 0;
}
static int voice_rx_mute_set(struct q6voice_session *s, bool mute,
                             bool *invalid) {
  return *invalid ? -ESHUTDOWN : 0;
}
static const struct q6voice_calibration_ops *provider;
static int q6voice_calibration_register(int path, const struct q6voice_calibration_ops *ops) {
  assert(!provider); provider = ops; return 0;
}
static int q6voice_calibration_unregister(int path, const struct q6voice_calibration_ops *ops) {
  assert(provider == ops); provider = NULL; return 0;
}
"""
peer = r"""
static int step(void) {
  ++commands;
  if (commands == restart_command) notifier->notifier_call(notifier, QCOM_SSR_BEFORE_SHUTDOWN, NULL);
  return commands == fail_command ? -ETIMEDOUT : 0;
}
static int q6voice_common_send_response(struct q6voice_session *s, struct apr_hdr *h,
                                      u32 opcode, u16 port, u32 *handle) {
  struct map_command *m = (void *)h;
  assert(s == &sessions[0] && h->opcode == 0x11334 && opcode == 0x11336 && port == 0);
  assert(m->address == (table_iova | BIT_ULL(32)) && m->table_size == 24);
  assert(m->cached == 1 && m->cache_line_size == 128 && m->access == 3);
  assert(m->page_size == 4096 && m->min_width == 8 && m->max_width == 64);
  struct memory_table *t = page_address(table_page);
  assert(t->next_address == 0 && t->next_size == 0);
  assert(t->address == (data_iova | BIT_ULL(32)) && t->size == 65536);
  assert(!memcmp(page_address(data_page), stream_data, sizeof(stream_data)));
  if (device_config) {
    assert(DEVICE_OFFSET == 1408 && sizeof(device_data) == 1048);
    assert(!memcmp((u8 *)page_address(data_page) + DEVICE_OFFSET, device_data, sizeof(device_data)));
  }
  if (processor_calibration) {
    assert(STATIC_OFFSET == 2560 && sizeof(processor_static_data) == 6976);
    assert(!memcmp((u8 *)page_address(data_page) + STATIC_OFFSET, processor_static_data, sizeof(processor_static_data)));
  }
  if (processor_calibration == 2) {
    assert(DYNAMIC_OFFSET == 9600 && sizeof(processor_dynamic_data) == 30580);
    assert(!memcmp((u8 *)page_address(data_page) + DYNAMIC_OFFSET, processor_dynamic_data, sizeof(processor_dynamic_data)));
  }
  assert(pins == 1 && retained && freed == 0 && unmapped_pages == 0);
  *handle = 77;
  return step();
}
static int q6voice_common_send(struct q6voice_session *s, struct apr_hdr *h) {
  assert(pins == 1 && freed == 0 && unmapped_pages == 0);
  u32 expected[10];
  int n = 0;
  expected[n++] = 0x11334;
  expected[n++] = 0x1307d;
  if (device_config) expected[n++] = 0x11371;
  if (processor_calibration) expected[n++] = 0x13079;
  if (processor_calibration == 2) expected[n++] = 0x1307b;
  if (processor_calibration == 2) expected[n++] = 0x1307c;
  if (processor_calibration) expected[n++] = 0x1307a;
  if (device_config) expected[n++] = 0x11372;
  expected[n++] = 0x1307e;
  expected[n++] = 0x11337;
  assert(commands < n && h->opcode == expected[commands]);
  switch (h->opcode) {
  case 0x1307d: {
    struct register_command *r = (void *)h;
    assert(s == &sessions[1] && mapped);
    assert(r->handle == 77 && r->address == (data_iova | BIT_ULL(32)));
    assert(r->size == sizeof(stream_data));
    assert(!memcmp(r->columns, stream_columns, sizeof(stream_columns)));
    break;
  }
  case 0x11371: {
    struct device_command *r = (void *)h;
    assert(s == &sessions[2] && registered);
    assert(r->handle == 77 && r->address == ((data_iova + 1408) | BIT_ULL(32)));
    assert(r->size == 1048 && sizeof(*r) == APR_HDR_SIZE + 16);
    break;
  }
  case 0x13079: {
    struct register_command *r = (void *)h;
    assert(s == &sessions[2] && device_registered);
    assert(r->handle == 77 && r->address == ((data_iova + 2560) | BIT_ULL(32)));
    assert(r->size == 6976 && sizeof(*r) == APR_HDR_SIZE + 16 + 88);
    assert(!memcmp(r->columns, processor_static_columns, 88));
    break;
  }
  case 0x1307b: {
    struct dynamic_command *r = (void *)h;
    assert(s == &sessions[2] && static_registered);
    assert(r->handle == 77 && r->address == ((data_iova + 9600) | BIT_ULL(32)));
    assert(r->size == 30580 && sizeof(*r) == APR_HDR_SIZE + 16 + 100);
    assert(!memcmp(r->columns, processor_dynamic_columns, 100));
    break;
  }
  case 0x1307c:
    assert(s == &sessions[2] && dynamic_registered); break;
  case 0x1307a:
    assert(s == &sessions[2] && static_registered);
    assert(processor_calibration != 2 || dynamic_deregistered); break;
  case 0x11372:
    assert(s == &sessions[2] && device_registered);
    assert(!processor_calibration || static_deregistered); break;
  case 0x1307e:
    assert(s == &sessions[1] && registered);
    assert(!device_config || device_deregistered); break;
  case 0x11337:
    assert(s == &sessions[0] && deregistered);
    assert(((struct unmap_command *)h)->handle == 77); break;
  default: assert(0);
  }
  return step();
}

static void reset_fixture(void) {
  allocated = freed = mapped_pages = unmapped_pages = 0;
  pins = 1; locks = device_refs = notifier_refs = commands = 0;
  alloc_failure = map_failure = fail_command = restart_command = bad_translation = 0;
  active = mapped = registered = deregistered = unmapped = retained = invalidated = false;
  device_registered = device_deregistered = false;
  static_registered = static_deregistered = dynamic_registered = dynamic_deregistered = false;
  prepared = released = 0;
  table_page = data_page = NULL;
  provider = NULL;
}
static void run_suite(bool with_device, unsigned int processor) {
  processor_calibration = processor;
  device_config = with_device;
  int total_commands = (with_device ? 6 : 4) + 2 * processor;
  for (int restart = 0; restart < 2; ++restart) {
    for (int failure = 0; failure <= total_commands; ++failure) {
      reset_fixture();
      fail_command = restart ? 0 : failure;
      restart_command = restart ? failure : 0;
      assert(stream_provider_init() == 0 && provider == &stream_ops);
      assert(commands == 0); /* Loading never creates a voice session. */
      void *cookie = NULL;
      int ret = provider->prepare(&sessions[0], &sessions[1], &sessions[2], &cookie);
      assert(cookie && locks == 0 && allocated == 2 && mapped_pages == 2);
      if (!ret) ret = provider->release(cookie);
      if (!failure) {
        assert(!ret && mapped && registered && deregistered && unmapped);
        assert(device_registered == with_device && device_deregistered == with_device);
        assert(static_registered == (processor > 0) && static_deregistered == (processor > 0));
        assert(dynamic_registered == (processor == 2) && dynamic_deregistered == (processor == 2));
        assert(!retained && !active && freed == 2 && unmapped_pages == 2);
        assert(prepared == 1 && released == 1);
        stream_provider_exit();
        assert(!device_refs && !notifier_refs && !provider);
      } else {
        assert(ret < 0 && retained && active && !freed && !unmapped_pages);
        assert(device_refs == 1 && notifier_refs == 1 && commands == failure);
        int before = commands;
        void *retry = (void *)1;
        assert(provider->prepare(&sessions[0], &sessions[1], &sessions[2], &retry) == -ESHUTDOWN);
        assert(!retry && before == commands);
        /* Simulated reboot only; target deliberately retains these pages. */
        free(pages[0]); free(pages[1]);
      }
    }
  }
  for (int kind = 0; kind < 2; ++kind) {
    for (int failure = 1; failure <= 2; ++failure) {
      reset_fixture();
      assert(stream_provider_init() == 0);
      alloc_failure = kind == 0 ? failure : 0;
      map_failure = kind == 1 ? failure : 0;
      void *cookie = (void *)1;
      assert(provider->prepare(&sessions[0], &sessions[1], &sessions[2], &cookie) < 0);
      assert(!cookie && !commands && !retained && !active && !locks);
      assert(freed == allocated);
      assert(unmapped_pages == (kind == 1 ? failure - 1 : 0));
      stream_provider_exit();
      assert(!device_refs && !notifier_refs);
    }
  }
  reset_fixture();
  assert(!stream_provider_init());
  bad_translation = 1;
  void *bad_cookie = (void *)1;
  assert(provider->prepare(&sessions[0], &sessions[1], &sessions[2], &bad_cookie) == -ERANGE);
  assert(!bad_cookie && !commands && !retained && freed == 2 && unmapped_pages == 2);
  stream_provider_exit();
  reset_fixture();
  assert(!stream_provider_init());
  notifier->notifier_call(notifier, QCOM_SSR_BEFORE_SHUTDOWN, NULL);
  void *cookie = (void *)1;
  assert(provider->prepare(&sessions[0], &sessions[1], &sessions[2], &cookie) == -ESHUTDOWN);
  assert(!cookie && !allocated && !commands);
  stream_provider_exit();
  reset_fixture();
  assert(!stream_provider_init());
  for (unsigned int i = 0; i < 100; ++i) {
    allocated = freed = mapped_pages = unmapped_pages = commands = 0;
    assert(!provider->prepare(&sessions[0], &sessions[1], &sessions[2], &cookie));
    assert(rx_muted == -1 && rx_volume_step == -1);
    if (processor_calibration == 2) {
      assert(!provider->set_rx_volume(cookie, 0) && rx_muted == 1);
      assert(!provider->set_rx_volume(cookie, 100) && rx_muted == 0);
    }
    assert(!provider->release(cookie));
    assert(prepared == i + 1 && released == i + 1 && freed == 2);
  }
  /* Diagnostic counters may wrap without changing ownership or lifetimes. */
  prepared = released = UINT_MAX;
  allocated = freed = mapped_pages = unmapped_pages = commands = 0;
  assert(!provider->prepare(&sessions[0], &sessions[1], &sessions[2], &cookie));
  assert(!provider->release(cookie));
  assert(prepared == 0 && released == 0 && freed == 2 && unmapped_pages == 2);
  assert(!active && !retained && commands == total_commands);
  stream_provider_exit();
}
int main(void) {
  assert(stream_provider_init() == -EINVAL && !allocated);
  arm = true;
  processor_calibration = 1;
  assert(stream_provider_init() == -EINVAL);
  device_config = true;
  processor_calibration = 3;
  assert(stream_provider_init() == -EINVAL);
  run_suite(false, 0);
  run_suite(true, 0);
  run_suite(true, 1);
  run_suite(true, 2);
  puts("PASS: stream/device/static/dynamic wire data and order, every timeout/reset, allocation failures, 100 sequential sessions per route and counter rollover");
}
"""
with tempfile.TemporaryDirectory(
    prefix="voice-provider-", dir=os.environ.get("TMPDIR", "/dev/shm")
) as directory:
    root = Path(directory)
    cfile = root / "probe-test.c"
    cfile.write_text(shim + data + source + peer)
    subprocess.run(
        [
            "cc",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-Wno-sign-compare",
            "-fsanitize=address,undefined",
            "-g",
            str(cfile),
            "-o",
            str(root / "test"),
        ],
        check=True,
    )
    subprocess.run([str(root / "test")], check=True)
