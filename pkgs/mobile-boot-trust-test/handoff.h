/* Linux host-fixture transport. Never publish a writable descriptor or reopen
 * the partition: copy the exact libavb-owned, authenticated boot buffer. */
#include <limits.h>
#include <sys/mman.h>
#include <sys/socket.h>

static int parse_handoff_fd(const char *text) {
  char *end;
  errno = 0;
  long fd = strtol(text, &end, 10);
  if (errno || !text[0] || *end || fd < 3 || fd > INT_MAX) return -1;
  int type, domain;
  socklen_t size = sizeof(type);
  if (getsockopt((int)fd, SOL_SOCKET, SO_TYPE, &type, &size) ||
      type != SOCK_SEQPACKET) return -1;
  size = sizeof(domain);
  if (getsockopt((int)fd, SOL_SOCKET, SO_DOMAIN, &domain, &size) ||
      domain != AF_UNIX) return -1;
  return (int)fd;
}

static bool send_verified_boot(int socket_fd, const AvbPartitionData *boot,
                               size_t limit) {
  if (boot->preloaded || !boot->data || !boot->data_size ||
      boot->data_size > limit || boot->verify_result != AVB_SLOT_VERIFY_RESULT_OK)
    return false;
  int fd = memfd_create("avb-verified-boot", MFD_CLOEXEC | MFD_ALLOW_SEALING);
  if (fd < 0) return false;
  bool ok = false;
  size_t offset = 0;
  while (offset < boot->data_size) {
    ssize_t n = write(fd, boot->data + offset, boot->data_size - offset);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) goto done;
    offset += (size_t)n;
  }
  const int seals = F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL;
  if (fcntl(fd, F_ADD_SEALS, seals) || fcntl(fd, F_GET_SEALS) != seals)
    goto done;
  char marker = 'B';
  struct iovec iov = {.iov_base = &marker, .iov_len = 1};
  union { struct cmsghdr align; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
  struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1,
      .msg_control = control.bytes, .msg_controllen = sizeof(control.bytes)};
  struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
  cmsg->cmsg_level = SOL_SOCKET;
  cmsg->cmsg_type = SCM_RIGHTS;
  cmsg->cmsg_len = CMSG_LEN(sizeof(fd));
  memcpy(CMSG_DATA(cmsg), &fd, sizeof(fd));
  ssize_t sent;
  do { sent = sendmsg(socket_fd, &msg, MSG_NOSIGNAL | MSG_DONTWAIT); }
  while (sent < 0 && errno == EINTR);
  ok = sent == 1;
done:
  close(fd);
  return ok;
}
