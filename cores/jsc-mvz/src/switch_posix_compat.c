/* Minimal POSIX compatibility shims required by Switch portlibs (e.g. switch-skia's sk_qread)
 * when linking against Horizon newlib without libuv. */
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>

ssize_t pread(int fd, void* buf, size_t count, off_t offset) {
  if (offset < 0) {
    errno = EINVAL;
    return -1;
  }
  const off_t saved = lseek(fd, 0, SEEK_CUR);
  if (saved == (off_t)-1) return -1;
  if (lseek(fd, offset, SEEK_SET) == (off_t)-1) {
    (void)lseek(fd, saved, SEEK_SET);
    return -1;
  }
  const ssize_t n = read(fd, buf, count);
  const int saved_errno = errno;
  (void)lseek(fd, saved, SEEK_SET);
  errno = saved_errno;
  return n;
}
#endif
