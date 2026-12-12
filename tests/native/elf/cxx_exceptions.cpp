// C++ exceptions of a library linked against the NDK's real libc++_shared.so (test e2e
// native-cxx-exceptions): thrown through several frames and caught by type, rethrown and caught
// by catch (...). The unwinder of libc++_shared finds the libraries' .eh_frame_hdr through
// dl_iterate_phdr; libc++abi keeps the exceptions in flight in its thread-local globals.
struct Error {
  int code;
};
__attribute__((noinline)) static int deep(int n) {
  if (n == 0) throw Error{42};
  return deep(n - 1) + 1;
}
static int throw_and_catch(int depth) {
  try {
    return deep(depth);
  } catch (const Error& e) {
    return e.code;
  }
}
static int catch_all() {
  try {
    try {
      throw 7;
    } catch (int) {
      throw;
    }
  } catch (...) {
    return 1;
  }
  return 0;
}
extern "C" int cxx_exceptions(void) { return throw_and_catch(5) * 10 + catch_all(); }
