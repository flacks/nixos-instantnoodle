/* Offline libavb adapter. All partitions are bounded regular fixture files;
 * lock state and rollback floor are test inputs, never hardware observations.
 * Successful output authenticates metadata, not the stage-2 data blocks.
 */
#include <libavb/libavb.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ENABLE_SEALED_HANDOFF
#include "handoff.h"
#endif

#define MAX_IMAGE (32U * 1024U * 1024U)
#ifndef MAX_BOOT_IMAGE
#define MAX_BOOT_IMAGE MAX_IMAGE
#endif
#ifndef MAX_STAGE2_IMAGE
#define MAX_STAGE2_IMAGE MAX_IMAGE
#endif

typedef struct {
  const char *directory;
  uint8_t key[2048];
  size_t key_size;
  uint64_t rollback_floor;
} Context;

static bool known(const char *name) {
  return !strcmp(name, "boot_a") || !strcmp(name, "stage2_a") ||
         !strcmp(name, "vbmeta_a");
}

static int partition(AvbOps *ops, const char *name, struct stat *st) {
  Context *c = ops->user_data;
  char path[4096];
  if (!known(name)) return -1;
  int n = snprintf(path, sizeof(path), "%s/%s.img", c->directory, name);
  if (n < 0 || (size_t)n >= sizeof(path)) return -1;
  int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) return -1;
  uint64_t limit = !strcmp(name, "stage2_a") ? MAX_STAGE2_IMAGE :
                   !strcmp(name, "boot_a") ? MAX_BOOT_IMAGE : MAX_IMAGE;
  if (fstat(fd, st) || !S_ISREG(st->st_mode) || st->st_size <= 0 ||
      (uint64_t)st->st_size > limit) {
    close(fd);
    return -1;
  }
  return fd;
}

static AvbIOResult read_partition(AvbOps *ops, const char *name, int64_t offset,
                                 size_t count, void *buffer, size_t *read_size) {
  struct stat st;
  *read_size = 0;
#if MAX_STAGE2_IMAGE > MAX_IMAGE
  /* The large-root variant only authenticates its descriptor. Root data must
   * be consumed through dm-verity; never load it as a boot partition here. */
  if (!strcmp(name, "stage2_a")) return AVB_IO_RESULT_ERROR_IO;
#endif
  int fd = partition(ops, name, &st);
  if (fd < 0) return AVB_IO_RESULT_ERROR_NO_SUCH_PARTITION;
  if (offset < 0) offset += st.st_size;
  if (offset < 0 || offset > st.st_size) {
    close(fd);
    return AVB_IO_RESULT_ERROR_RANGE_OUTSIDE_PARTITION;
  }
  size_t available = (size_t)(st.st_size - offset);
  if (count > available) count = available;
  while (*read_size < count) {
    ssize_t n = pread(fd, (uint8_t *)buffer + *read_size, count - *read_size,
                      offset + (int64_t)*read_size);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) { close(fd); return AVB_IO_RESULT_ERROR_IO; }
    *read_size += (size_t)n;
  }
  close(fd);
  return AVB_IO_RESULT_OK;
}

static AvbIOResult size_partition(AvbOps *ops, const char *name, uint64_t *size) {
  struct stat st;
  int fd = partition(ops, name, &st);
  if (fd < 0) return AVB_IO_RESULT_ERROR_NO_SUCH_PARTITION;
  close(fd);
  *size = (uint64_t)st.st_size;
  return AVB_IO_RESULT_OK;
}

static AvbIOResult trusted_key(AvbOps *ops, const uint8_t *key, size_t size,
                              const uint8_t *metadata, size_t metadata_size,
                              bool *trusted) {
  Context *c = ops->user_data;
  (void)metadata;
  *trusted = metadata_size == 0 && size == c->key_size &&
             !memcmp(key, c->key, size);
  return AVB_IO_RESULT_OK;
}

static AvbIOResult rollback(AvbOps *ops, size_t location, uint64_t *value) {
  if (location != 0) return AVB_IO_RESULT_ERROR_IO;
  *value = ((Context *)ops->user_data)->rollback_floor;
  return AVB_IO_RESULT_OK;
}

static AvbIOResult locked(AvbOps *ops, bool *unlocked) {
  (void)ops;
  *unlocked = false; /* A modeled locked verifier, not the phone's state. */
  return AVB_IO_RESULT_OK;
}

static AvbIOResult guid(AvbOps *ops, const char *name, char *out, size_t size) {
  (void)ops;
  if (!known(name) || size < 37) return AVB_IO_RESULT_ERROR_NO_SUCH_PARTITION;
  memcpy(out, "00000000-0000-0000-0000-000000000001", 37);
  return AVB_IO_RESULT_OK;
}

static void hex(const uint8_t *p, size_t size) {
  for (size_t i = 0; i < size; ++i) printf("%02x", p[i]);
}

/* Deliberately narrow prototype policy: one boot hash, one stage2 tree and
 * one authenticated generation property. No chained/disabled/persistent or
 * alternative error-handling paths are silently accepted.
 */
typedef struct {
  const char *generation;
  AvbHashtreeDescriptor tree;
  const uint8_t *salt, *root;
  uint64_t rollback_index;
} Plan;

static bool plan(AvbOps *ops, AvbSlotVerifyData *data, Plan *out) {
  if (data->num_vbmeta_images != 1 || data->num_loaded_partitions != 1 ||
      strcmp(data->vbmeta_images[0].partition_name, "vbmeta") ||
      strcmp(data->loaded_partitions[0].partition_name, "boot") ||
      data->loaded_partitions[0].verify_result != AVB_SLOT_VERIFY_RESULT_OK)
    return false;
  AvbVBMetaData *image = &data->vbmeta_images[0];
  AvbVBMetaImageHeader header;
  avb_vbmeta_image_header_to_host_byte_order((void *)image->vbmeta_data, &header);
  if (header.flags || header.algorithm_type != AVB_ALGORITHM_TYPE_SHA256_RSA4096)
    return false;

  size_t count = 0;
  const AvbDescriptor **descriptors = avb_descriptor_get_all(
      image->vbmeta_data, image->vbmeta_size, &count);
  if (!descriptors) return false;
  unsigned hashes = 0, trees = 0, properties = 0;
  AvbHashtreeDescriptor tree = {0};
  const uint8_t *salt = NULL, *root = NULL;
  bool ok = count == 3;
  for (size_t i = 0; i < count && ok; ++i) {
    AvbDescriptor d;
    ok = avb_descriptor_validate_and_byteswap(descriptors[i], &d);
    if (!ok) break;
    if (d.tag == AVB_DESCRIPTOR_TAG_HASH) {
      AvbHashDescriptor h;
      ok = d.num_bytes_following >= sizeof(h) - sizeof(d) &&
           avb_hash_descriptor_validate_and_byteswap((void *)descriptors[i], &h);
      if (ok) {
        const uint8_t *name = (const uint8_t *)descriptors[i] + sizeof(h);
        ok = h.partition_name_len == 4 && !memcmp(name, "boot", 4) && !h.flags;
      }
      hashes++;
    } else if (d.tag == AVB_DESCRIPTOR_TAG_HASHTREE) {
      ok = d.num_bytes_following >= sizeof(tree) - sizeof(d) &&
           avb_hashtree_descriptor_validate_and_byteswap((void *)descriptors[i], &tree);
      if (ok) {
        const uint8_t *name = (const uint8_t *)descriptors[i] + sizeof(tree);
        uint64_t size = 0;
        ok = tree.partition_name_len == 6 && !memcmp(name, "stage2", 6) &&
             !memcmp(tree.hash_algorithm, "sha256\0", 7) &&
             tree.dm_verity_version == 1 && tree.data_block_size == 4096 &&
             tree.hash_block_size == 4096 && tree.salt_len == 32 &&
             tree.root_digest_len == 32 && !tree.flags && !tree.fec_num_roots &&
             !tree.fec_offset && !tree.fec_size && tree.image_size > 0 &&
             tree.image_size % 4096 == 0 && tree.tree_offset == tree.image_size &&
             tree.tree_size > 0 && tree.tree_size % 4096 == 0 &&
             size_partition(ops, "stage2_a", &size) == AVB_IO_RESULT_OK &&
             tree.tree_offset <= size && tree.tree_size <= size - tree.tree_offset;
        salt = name + tree.partition_name_len;
        root = salt + tree.salt_len;
      }
      trees++;
    } else if (d.tag == AVB_DESCRIPTOR_TAG_PROPERTY) {
      properties++;
    } else {
      ok = false;
    }
  }
  size_t generation_size = 0;
  const char *generation = avb_property_lookup(image->vbmeta_data, image->vbmeta_size,
      "mobile.nixos.generation", 0, &generation_size);
  ok = ok && hashes == 1 && trees == 1 && properties == 1 && generation &&
       generation_size > 16 && generation_size < 192 &&
       !strncmp(generation, "/nix/store/", 11) && !strstr(generation, "..") &&
       !strcmp(generation + generation_size - 5, "/init");
  for (size_t i = 0; ok && i < generation_size; ++i) {
    char c = generation[i];
    ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
         c == '/' || c == '-' || c == '.' || c == '_';
  }
  if (ok) {
    *out = (Plan){generation, tree, salt, root, data->rollback_indexes[0]};
  }
  avb_free(descriptors);
  return ok;
}

/* Called only after every metadata check and any requested handoff succeeds. */
static void print_plan(const Plan *p) {
  printf("{\"result\":\"OK\",\"generation\":\"%s\",\"data_bytes\":%" PRIu64
         ",\"tree_offset\":%" PRIu64 ",\"tree_bytes\":%" PRIu64 ",\"salt\":\"",
         p->generation, p->tree.image_size, p->tree.tree_offset, p->tree.tree_size);
  hex(p->salt, 32);
  printf("\",\"root_hash\":\"");
  hex(p->root, 32);
  printf("\",\"rollback_index\":%" PRIu64 "}\n", p->rollback_index);
}

int main(int argc, char **argv) {
#ifdef ENABLE_SEALED_HANDOFF
  int handoff_fd = -1;
  if (argc == 6 && !strcmp(argv[4], "--handoff-fd")) {
    handoff_fd = parse_handoff_fd(argv[5]);
    if (handoff_fd < 0) return 2;
  } else if (argc != 4) return 2;
#else
  if (argc != 4) return 2;
#endif
  Context c = {.directory = argv[1]};
  char *end;
  errno = 0;
  c.rollback_floor = strtoull(argv[3], &end, 10);
  if (errno || !argv[3][0] || argv[3][0] == '-' || *end) return 2;
  int fd = open(argv[2], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
  struct stat st;
  if (fd < 0) return 2;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size != 1032) {
    close(fd); return 2;
  }
  ssize_t n = read(fd, c.key, sizeof(c.key));
  close(fd);
  if (n != 1032) return 2;
  c.key_size = (size_t)n;
  AvbOps ops = {.user_data = &c, .read_from_partition = read_partition,
               .get_size_of_partition = size_partition,
               .validate_vbmeta_public_key = trusted_key,
               .read_rollback_index = rollback, .read_is_device_unlocked = locked,
               .get_unique_guid_for_partition = guid};
  const char *requested[] = {"boot", NULL};
  AvbSlotVerifyData *data = NULL;
  AvbSlotVerifyResult result = avb_slot_verify(&ops, requested, "_a",
      AVB_SLOT_VERIFY_FLAGS_NONE, AVB_HASHTREE_ERROR_MODE_RESTART_AND_INVALIDATE, &data);
  bool ok = false;
  if (result == AVB_SLOT_VERIFY_RESULT_OK && data) {
    Plan p = {0};
    ok = plan(&ops, data, &p);
    if (!ok) puts("{\"result\":\"POLICY_REJECTED\"}");
#ifdef ENABLE_SEALED_HANDOFF
    if (ok && handoff_fd >= 0) {
      ok = send_verified_boot(handoff_fd, &data->loaded_partitions[0], MAX_BOOT_IMAGE);
      if (!ok) puts("{\"result\":\"HANDOFF_FAILED\"}");
    }
#endif
    if (ok) print_plan(&p);
  } else {
    printf("{\"result\":\"%s\"}\n", avb_slot_verify_result_to_string(result));
  }
  if (data) avb_slot_verify_data_free(data);
  return ok ? 0 : 1;
}
