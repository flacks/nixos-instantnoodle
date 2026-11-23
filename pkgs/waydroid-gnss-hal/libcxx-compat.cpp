// Local definitions for symbols the AOSP libc++ headers expect from the
// dylib but Waydroid's Android 13 platform libc++.so does not export.
// Adapted from Shiro836/waydroid-nvidia (Apache-2.0) at
// 152b1d778d554255c2a000d73ffce2335095f175.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace std {
inline namespace __1 {
void __libcpp_verbose_abort(const char *format, ...) noexcept {
  va_list ap;
  va_start(ap, format);
  vfprintf(stderr, format, ap);
  va_end(ap);
  abort();
}
}  // namespace __1
}  // namespace std

template class std::basic_istringstream<char>;
template class std::basic_ostringstream<char>;
template class std::basic_stringstream<char>;
template class std::basic_stringbuf<char>;
