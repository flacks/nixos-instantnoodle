/* Opt-in diagnostic boundary: keep the real Mobile SwitchRoot/UDev/mount path,
 * but remove the initrd loader environment immediately before BusyBox exec. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
  if (getpid() != 1 || argc != 3 || strcmp(argv[1], "/mnt") ||
      strncmp(argv[2], "/nix/store/", 11)) {
    fputs("mobile-physical: invalid PID-1 handoff\n", stderr);
    return 1;
  }
  char *args[] = {"busybox", "switch_root", argv[1], argv[2], NULL};
  if (clearenv()) return 1;
  execv("/mobile-physical-busybox", args);
  perror("mobile-physical: exec busybox");
  return 1;
}
