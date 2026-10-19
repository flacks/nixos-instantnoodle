/* Read a bounded, non-executable fixture marker through a verified mount.
 * Absolute Nix store symlinks are rooted in that mount, never the host root.
 * This does not execute init or claim that the current boot was verified.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char **argv) {
  if (argc != 3) return 2;
  int root = open(argv[1], O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (root < 0) return 1;
  struct statfs fs;
  if (fstatfs(root, &fs) || fs.f_type != SQUASHFS_MAGIC) {
    close(root);
    return 1;
  }
  struct open_how how = {
      .flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK,
      .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV};
  int fd = syscall(SYS_openat2, root, argv[2], &how, sizeof(how));
  close(root);
  if (fd < 0) return 1; /* No unsafe fallback if openat2 is unavailable. */
  struct stat st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 1 ||
      st.st_size > 4096 || (st.st_mode & 0111)) {
    close(fd);
    return 1;
  }
  char buffer[4096];
  size_t have = 0;
  while (have < (size_t)st.st_size) {
    ssize_t n = read(fd, buffer + have, (size_t)st.st_size - have);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      close(fd);
      return 1;
    }
    have += (size_t)n;
  }
  close(fd);
  return fwrite(buffer, 1, have, stdout) == have && !fflush(stdout) ? 0 : 1;
}
