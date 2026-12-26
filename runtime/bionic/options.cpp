// getopt.h as bionic links it (FreeBSD's getopt_long.c at android-17.0.0_r1, with its GNU messages)
// and getsubopt (OpenBSD's): optarg, optind, opterr, optopt and optreset are variables of the
// library that programs read and set.

#include <cstring>
#include <numeric>
#include <string>
#include <utility>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

int g_opterr = 1, g_optind = 1, g_optopt = '?', g_optreset = 0;
char* g_optarg = nullptr;

struct Option {  // struct option
  const char* name;
  int has_arg;  // no_argument 0, required_argument 1, optional_argument 2
  int* flag;
  int val;
};
enum Flags : int { kPermute = 1, kAllArgs = 2, kLongOnly = 4 };
constexpr int kBad = '?', kInOrder = 1;

char g_nothing[] = "";
char* g_place = g_nothing;    // where the scan of the current argument is
int g_nonopt_start = -1;      // the arguments skipped, to be moved after the options
int g_nonopt_end = -1;
const char* g_dashes = "";    // what introduced the long option, for the messages

// Exchanges the arguments skipped [start, end[ with the options [end, options_end[ after them.
void permute(int start, int end, int options_end, char** argv) {
  const int skipped = end - start, options = options_end - end;
  const int cycles = std::gcd(skipped, options);
  for (int i = 0; i < cycles; ++i) {
    const int first = end + i;
    int at = first;
    for (int j = 0; j < (options_end - start) / cycles; ++j) {
      at += at >= end ? -skipped : options;
      std::swap(argv[at], argv[first]);
    }
  }
}
void permute_skipped(char** argv) {
  permute(g_nonopt_start, g_nonopt_end, g_optind, argv);
  g_optind -= g_nonopt_end - g_nonopt_start;
}

// The long option at g_place; -1 when it is not one and may be a short one (`short_too`).
int parse_long(char** argv, const char* options, const Option* longs, int* index, bool short_too, int flags) {
  char* const current = g_place;
  const bool print = g_opterr && *options != ':';
  const int bad_argument = *options == ':' ? ':' : '?';
  ++g_optind;
  char* value = std::strchr(current, '=');
  const size_t length = value ? size_t(value++ - current) : std::strlen(current);
  const auto quoted = [&](size_t n) { return "`" + std::string(g_dashes) + std::string(current, n) + "'"; };
  int match = -1;
  bool exact = false, ambiguous = false;
  for (int i = 0; longs[i].name; ++i) {
    if (std::strncmp(current, longs[i].name, length)) continue;
    if (std::strlen(longs[i].name) == length) {
      match = i;
      exact = true;
      break;
    }
    if (short_too && length == 1) continue;  // a known short option is not an abbreviation
    if (match == -1) {
      match = i;
    } else if ((flags & kLongOnly) || longs[i].has_arg != longs[match].has_arg || longs[i].flag != longs[match].flag ||
               longs[i].val != longs[match].val) {
      ambiguous = true;
    }
  }
  if (!exact && ambiguous) {
    if (print) warn_line("option " + quoted(length) + " is ambiguous");
    g_optopt = 0;
    return kBad;
  }
  if (match == -1) {
    if (short_too) {
      --g_optind;
      return -1;
    }
    if (print) warn_line("unrecognized option " + quoted(std::strlen(current)));
    g_optopt = 0;
    return kBad;
  }
  const Option& o = longs[match];
  if (o.has_arg == 0 && value) {
    if (print) warn_line("option " + quoted(length) + " doesn't allow an argument");
    g_optopt = o.flag ? 0 : o.val;
    return kBad;
  }
  if (o.has_arg == 1 || o.has_arg == 2) {
    if (value) {
      g_optarg = value;
    } else if (o.has_arg == 1) {
      g_optarg = argv[g_optind++];
    }
  }
  if (o.has_arg == 1 && !g_optarg) {
    if (print) warn_line("option " + quoted(std::strlen(current)) + " requires an argument");
    g_optopt = o.flag ? 0 : o.val;
    --g_optind;
    return bad_argument;
  }
  if (index) *index = match;
  if (!o.flag) return o.val;
  *o.flag = o.val;
  return 0;
}

int parse(int argc, char** argv, const char* options, const Option* longs, int* index, int flags) {
  static int posixly_correct = -1;
  if (!options) return -1;
  if (g_optind == 0) g_optind = g_optreset = 1;  // the GNU way to start again
  if (posixly_correct == -1 || g_optreset) posixly_correct = environment_value("POSIXLY_CORRECT").has_value();
  if (*options == '-') {
    flags |= kAllArgs;
  } else if (posixly_correct || *options == '+') {
    flags &= ~kPermute;
  }
  if (*options == '+' || *options == '-') ++options;
  const bool print = g_opterr && *options != ':';
  const int bad_argument = *options == ':' ? ':' : '?';
  const auto needs_argument = [&](int option) {
    if (print) warn_line(std::string("option requires an argument -- ") + char(option));
    g_optopt = option;
    return bad_argument;
  };

  g_optarg = nullptr;
  if (g_optreset) g_nonopt_start = g_nonopt_end = -1;
  while (g_optreset || !*g_place) {  // the next argument
    g_optreset = 0;
    if (g_optind >= argc) {
      g_place = g_nothing;
      if (g_nonopt_end != -1) {
        permute_skipped(argv);
      } else if (g_nonopt_start != -1) {
        g_optind = g_nonopt_start;
      }
      g_nonopt_start = g_nonopt_end = -1;
      return -1;
    }
    g_place = argv[g_optind];
    if (*g_place != '-' || !g_place[1]) {  // not an option
      g_place = g_nothing;
      if (flags & kAllArgs) {
        g_optarg = argv[g_optind++];
        return kInOrder;
      }
      if (!(flags & kPermute)) return -1;
      if (g_nonopt_start == -1) {
        g_nonopt_start = g_optind;
      } else if (g_nonopt_end != -1) {
        permute(g_nonopt_start, g_nonopt_end, g_optind, argv);
        g_nonopt_start = g_optind - (g_nonopt_end - g_nonopt_start);
        g_nonopt_end = -1;
      }
      ++g_optind;
      continue;
    }
    if (g_nonopt_start != -1 && g_nonopt_end == -1) g_nonopt_end = g_optind;
    if (*++g_place == '-' && !g_place[1]) {  // "--": the end of the options
      ++g_optind;
      g_place = g_nothing;
      if (g_nonopt_end != -1) permute_skipped(argv);
      g_nonopt_start = g_nonopt_end = -1;
      return -1;
    }
    break;
  }

  if (longs && g_place != argv[g_optind] && (*g_place == '-' || (flags & kLongOnly))) {
    bool short_too = false;
    g_dashes = "-";
    if (*g_place == '-') {
      if (!*++g_place) return bad_argument;
      g_dashes = "--";
    } else if (*g_place != ':' && std::strchr(options, *g_place)) {
      short_too = true;
    }
    const int option = parse_long(argv, options, longs, index, short_too, flags);
    if (option != -1) {
      g_place = g_nothing;
      return option;
    }
  }

  const int option = *g_place++;
  const char* letter = option == ':' || (option == '-' && *g_place) ? nullptr : std::strchr(options, option);
  if (!letter) {
    if (option == '-' && !*g_place) return -1;
    if (!*g_place) ++g_optind;
    if (print) warn_line(std::string(posixly_correct ? "illegal" : "invalid") + " option -- " + char(option));
    g_optopt = option;
    return kBad;
  }
  if (longs && option == 'W' && letter[1] == ';') {  // -W long-option
    if (!*g_place) {
      if (++g_optind >= argc) {
        g_place = g_nothing;
        return needs_argument(option);
      }
      g_place = argv[g_optind];
    }
    g_dashes = "-W ";
    const int found = parse_long(argv, options, longs, index, false, flags);
    g_place = g_nothing;
    return found;
  }
  if (letter[1] != ':') {
    if (!*g_place) ++g_optind;
    return option;
  }
  g_optarg = nullptr;
  if (*g_place) {
    g_optarg = g_place;
  } else if (letter[2] != ':') {  // the argument is not optional
    if (++g_optind >= argc) {
      g_place = g_nothing;
      return needs_argument(option);
    }
    g_optarg = argv[g_optind];
  }
  g_place = g_nothing;
  ++g_optind;
  return option;
}

int AA_SYSV bi_getopt(int argc, char** argv, const char* options) { return parse(argc, argv, options, nullptr, nullptr, 0); }
int AA_SYSV bi_getopt_long(int argc, char** argv, const char* options, const Option* longs, int* index) {
  return parse(argc, argv, options, longs, index, kPermute);
}
int AA_SYSV bi_getopt_long_only(int argc, char** argv, const char* options, const Option* longs, int* index) {
  return parse(argc, argv, options, longs, index, kPermute | kLongOnly);
}

int AA_SYSV bi_getsubopt(char** options, char* const* tokens, char** value) {
  *value = nullptr;
  if (!options || !*options) return -1;
  char* p = *options + std::strspn(*options, ", \t");
  if (!*p) {
    *options = p;
    return -1;
  }
  char* const name = p;
  p = name + 1;
  p += std::strcspn(p, ",= \t");
  if (*p) {
    if (*p == '=') {
      *p = '\0';
      *value = ++p;
      p += std::strcspn(p, ", \t");
    }
    if (*p) *p++ = '\0';
    p += std::strspn(p, ", \t");
  }
  *options = p;
  for (int i = 0; tokens[i]; ++i) {
    if (!std::strcmp(name, tokens[i])) return i;
  }
  return -1;
}

}  // namespace

void add_options(Table& t) {
  t["getopt"] = addr(&bi_getopt);
  t["getopt_long"] = addr(&bi_getopt_long);
  t["getopt_long_only"] = addr(&bi_getopt_long_only);
  t["getsubopt"] = addr(&bi_getsubopt);
  t["opterr"] = &g_opterr;
  t["optind"] = &g_optind;
  t["optopt"] = &g_optopt;
  t["optreset"] = &g_optreset;
  t["optarg"] = &g_optarg;
}

}  // namespace aa::bionic
