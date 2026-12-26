// termios.h and pty.h. An application has no terminal: /dev/ptmx is not there and every request about
// one is refused by the descriptor (ENOTTY, EBADF for a closed one), as on Android for a file. What
// only changes the caller's struct termios is done (bits/termios_inlines.h).

#include <cstdint>
#include <string>

#include "bionic/files.h"
#include "bionic/internal.h"

namespace aa::bionic {

namespace {

struct Termios {  // asm-generic/termbits.h, the same on both architectures
  uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
  uint8_t c_line, c_cc[19];
};
static_assert(sizeof(Termios) == 36);
constexpr uint32_t kCbaud = 0x100f;
constexpr int kOnoctty = 0400;

// A request the kernel refuses on what is no terminal.
int no_terminal(int fd) {
  if (!is_std(fd)) {
    LinuxStat s;
    if (stat_at(fd, "", &s, kAtEmptyPath)) return -1;  // EBADF
  }
  return fail(kENOTTY);
}

uint32_t AA_SYSV bi_cfgetspeed(const Termios* s) { return s->c_cflag & kCbaud; }
int AA_SYSV bi_cfsetspeed(Termios* s, uint32_t speed) {
  if (speed & ~kCbaud) return fail(kEINVAL);
  s->c_cflag = (s->c_cflag & ~kCbaud) | speed;
  return 0;
}
void AA_SYSV bi_cfmakeraw(Termios* s) {
  constexpr uint32_t kInput = 01 | 02 | 010 | 040 | 0100 | 0200 | 0400 | 02000;  // IGNBRK BRKINT PARMRK ISTRIP INLCR IGNCR ICRNL IXON
  constexpr uint32_t kOpost = 01, kLocal = 010 | 0100 | 02 | 01 | 0100000;       // ECHO ECHONL ICANON ISIG IEXTEN
  constexpr uint32_t kCsize = 060, kCs8 = 060, kParenb = 0400;
  constexpr int kVtime = 5, kVmin = 6;
  s->c_iflag &= ~kInput;
  s->c_oflag &= ~kOpost;
  s->c_lflag &= ~kLocal;
  s->c_cflag = (s->c_cflag & ~(kCsize | kParenb)) | kCs8;
  s->c_cc[kVmin] = 1;
  s->c_cc[kVtime] = 0;
}

int AA_SYSV bi_tcgetattr(int fd, Termios*) { return no_terminal(fd); }
int AA_SYSV bi_tcsetattr(int fd, int action, const Termios*) {
  if (action < 0 || action > 2) return fail(kEINVAL);  // TCSANOW, TCSADRAIN, TCSAFLUSH
  return no_terminal(fd);
}
int AA_SYSV bi_no_terminal(int fd) { return no_terminal(fd); }  // tcdrain, tcgetpgrp, tcgetsid, unlockpt
int AA_SYSV bi_no_terminal_with(int fd, uint64_t) { return no_terminal(fd); }  // one more argument

int AA_SYSV bi_posix_openpt(int flags) { return fd_open("/dev/ptmx", flags, 0); }
int AA_SYSV bi_getpt() { return bi_posix_openpt(vfs::kO_RDWR | kOnoctty); }
int AA_SYSV bi_grantpt(int) { return 0; }
int AA_SYSV bi_ptsname_r(int, char* buffer, size_t) {
  const int error = buffer ? int(kENOTTY) : int(kEINVAL);
  set_errno(error);
  return error;
}
char* AA_SYSV bi_ptsname(int) { return set_errno(kENOTTY), nullptr; }
int AA_SYSV bi_ttyname_r(int fd, char* buffer, size_t) {
  if (buffer) no_terminal(fd);
  else set_errno(kEINVAL);
  return error_number();
}
char* AA_SYSV bi_ttyname(int fd) { return no_terminal(fd), nullptr; }
int AA_SYSV bi_openpty(int* pty, int*, char*, const Termios*, const void*) {
  *pty = bi_getpt();
  if (*pty != -1) fd_close(*pty);  // no terminal behind it
  return -1;
}
int AA_SYSV bi_forkpty(int*, char*, const Termios*, const void*) {
  int pty;
  return bi_openpty(&pty, nullptr, nullptr, nullptr, nullptr);
}

}  // namespace

void add_terminals(Table& t) {
  t["cfgetispeed"] = t["cfgetospeed"] = addr(&bi_cfgetspeed);
  t["cfsetspeed"] = t["cfsetispeed"] = t["cfsetospeed"] = addr(&bi_cfsetspeed);
  t["cfmakeraw"] = addr(&bi_cfmakeraw);
  t["tcgetattr"] = addr(&bi_tcgetattr);
  t["tcsetattr"] = addr(&bi_tcsetattr);
  t["tcdrain"] = t["tcgetpgrp"] = t["tcgetsid"] = addr(&bi_no_terminal);
  t["tcflow"] = t["tcflush"] = t["tcsendbreak"] = t["tcsetpgrp"] = addr(&bi_no_terminal_with);
  t["tcgetwinsize"] = t["tcsetwinsize"] = addr(&bi_no_terminal_with);
  t["posix_openpt"] = addr(&bi_posix_openpt);
  t["getpt"] = addr(&bi_getpt);
  t["grantpt"] = addr(&bi_grantpt);
  t["unlockpt"] = t["login_tty"] = addr(&bi_no_terminal);
  t["ptsname"] = addr(&bi_ptsname);
  t["ptsname_r"] = addr(&bi_ptsname_r);
  t["ttyname"] = addr(&bi_ttyname);
  t["ttyname_r"] = addr(&bi_ttyname_r);
  t["openpty"] = addr(&bi_openpty);
  t["forkpty"] = addr(&bi_forkpty);
}

}  // namespace aa::bionic
