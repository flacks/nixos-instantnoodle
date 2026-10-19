/* Disposable executable fixture only; this is not an unlock helper. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static void require(bool ok, const char *what) {
  if (!ok) { fprintf(stderr, "exec-fixture: %s (errno=%d)\n", what, errno); exit(1); }
}

static dev_t device(const char *text) {
  char *end = NULL;
  require(text && *text, "missing device identity");
  errno = 0;
  unsigned long long value = strtoull(text, &end, 10);
  require(!errno && end && !*end && value && (dev_t)value == value, "invalid device identity");
  return (dev_t)value;
}

static int root(const char *path, dev_t expected) {
  int fd = open(path, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  struct stat st;
  struct statfs fs;
  struct statvfs vfs;
  require(fd >= 0 && !fstat(fd, &st) && st.st_dev == expected, "wrong root device");
  require(!fstatfs(fd, &fs) && fs.f_type == SQUASHFS_MAGIC, "root is not SquashFS");
  require(!fstatvfs(fd, &vfs) && (vfs.f_flag & ST_RDONLY), "root is not read-only");
  return fd;
}

static struct stat object(int rootfd, const char *path, bool executable) {
  struct open_how how = {.flags = O_RDONLY | O_CLOEXEC,
    .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV};
  int fd = syscall(SYS_openat2, rootfd, path, &how, sizeof(how));
  struct stat st;
  require(fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode), "missing or foreign object");
  require(!(st.st_mode & (S_ISUID | S_ISGID)), "privileged object");
  require(!executable || (st.st_mode & 0111), "init is not executable");
  close(fd);
  return st;
}

static void before(const char *init, dev_t expected) {
  struct statfs old;
  require(getppid() == 1 && !statfs("/", &old) && old.f_type == TMPFS_MAGIC,
          "checker requires disposable PID-1 parent and tmpfs old root");
  int fd = root("/mnt", expected);
  object(fd, init, true);
  FILE *mounts = fopen("/proc/self/mountinfo", "re");
  require(mounts != NULL, "mountinfo unavailable");
  char *line = NULL;
  size_t size = 0;
  while (getline(&line, &size, mounts) >= 0) {
    char path[4096];
    require(sscanf(line, "%*s %*s %*s %*s %4095s", path) == 1, "invalid mountinfo");
    require(strncmp(path, "/mnt/", 5) != 0, "shadow mount beneath verified root");
  }
  require(!ferror(mounts), "mountinfo read failed");
  free(line);
  fclose(mounts);
  close(fd);
}

static void proof(const char *init, dev_t expected) {
  require(getpid() == 1, "generation is not PID 1");
  char cwd[2];
  require(getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, "/"), "wrong working directory");
  require(getenv("FIXTURE_SHELL") && !strcmp(getenv("FIXTURE_SHELL"), "dash"), "shell did not execute");
  const char *forbidden[] = {"LD_PRELOAD", "LD_LIBRARY_PATH", "ENV", "BASH_ENV",
    "GCONV_PATH", "LOCPATH", "GLIBC_TUNABLES", NULL};
  for (int i = 0; forbidden[i]; i++) require(!getenv(forbidden[i]), "loader environment survived");
  require(access("/old-root-only", F_OK) == -1 && errno == ENOENT, "old root remains reachable");
  int fd = root("/", expected);
  object(fd, init, true);
  FILE *maps = fopen("/proc/self/maps", "re");
  require(maps != NULL, "maps unavailable");
  char *line = NULL;
  size_t size = 0;
  unsigned count = 0;
  bool saw_libc = false, saw_loader = false, saw_proof = false;
  while (getline(&line, &size, maps) >= 0) {
    unsigned maj, min;
    unsigned long long ino;
    int offset = 0;
    require(sscanf(line, "%*s %*s %*s %x:%x %llu %n", &maj, &min, &ino, &offset) == 3,
            "invalid maps line");
    char *path = line + offset;
    path[strcspn(path, "\n")] = 0;
    if (!*path || *path == '[') { require(ino == 0, "unidentified mapped file"); continue; }
    require(!strncmp(path, "/nix/store/", 11), "mapped file outside verified store");
    struct stat st = object(fd, path, false);
    require(st.st_dev == expected && major(st.st_dev) == maj && minor(st.st_dev) == min && st.st_ino == ino,
            "mapped object identity mismatch");
    saw_libc |= strstr(path, "/libc.so.6") != NULL;
    saw_loader |= strstr(path, "/ld-linux-") != NULL;
    saw_proof |= strstr(path, "/bin/exec-proof") != NULL;
    count++;
  }
  require(!ferror(maps), "maps read failed");
  free(line);
  fclose(maps);
  close(fd);
  require(saw_libc && saw_loader && saw_proof, "incomplete dynamic executable proof");
  DIR *fds = opendir("/proc/self/fd");
  require(fds != NULL, "fd inspection unavailable");
  struct dirent *entry;
  while ((entry = readdir(fds))) {
    if (entry->d_name[0] == '.') continue;
    int n = atoi(entry->d_name);
    require(n <= 2 || n == dirfd(fds), "inherited old-root descriptor");
  }
  closedir(fds);
  /* init is already constrained to the verifier's JSON-safe store-path grammar. */
  printf("{\"executed\":true,\"pid\":1,\"generation\":\"%s\",\"root_device\":%llu,"
         "\"verified_file_mappings\":%u,\"shell\":\"dash\"}\n", init, (unsigned long long)expected, count);
}

int main(int argc, char **argv) {
  require(argc == 3, "expected mode and generation");
  if (!strcmp(argv[1], "device")) {
    struct stat st;
    require(!stat(argv[2], &st) && S_ISBLK(st.st_mode), "expected mapped block device");
    printf("%llu\n", (unsigned long long)st.st_rdev);
    return 0;
  }
  dev_t expected = device(getenv("MOBILE_FIXTURE_ROOT_DEVICE"));
  if (!strcmp(argv[1], "before")) before(argv[2], expected);
  else if (!strcmp(argv[1], "proof")) proof(argv[2], expected);
  else require(false, "invalid mode");
  return 0;
}
