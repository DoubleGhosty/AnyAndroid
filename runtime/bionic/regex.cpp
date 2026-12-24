// POSIX regular expressions (regex.h): regcomp, regexec, regerror, regfree with the grammar, the
// errors and the matches of the NetBSD code bionic ships (android-17.0.0_r1), as bionic builds it:
// a pattern and a subject are bytes ('.' takes one byte of a UTF-8 character, classes hold ASCII
// only), a ')' without its '(' is an ordinary character of an extended expression.
//
// A pattern is compiled to a list of operations, run as a nondeterministic automaton: the match is
// the leftmost, then the longest one. The groups are then found by cutting that text again: each
// repetition takes the longest text that lets the rest match, each choice its first branch. With
// back references the cutting is a search with retries.
#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "internal.h"

namespace aa::bionic {

namespace {

enum Error {
  kNoMatch = 1, kBadPattern, kCollate, kClass, kEscape, kSubReference, kBracket, kParenthesis, kBrace, kBadBrace,
  kRange, kSpace, kBadRepeat, kEmpty, kAssert, kInvalid, kSequence
};
constexpr int kExtended = 1, kIgnoreCase = 2, kNoSub = 4, kNewline = 8, kNoSpec = 16, kPend = 32, kGnu = 0400;  // regcomp
constexpr int kNotBol = 1, kNotEol = 2, kStartEnd = 4;                                                          // regexec
constexpr int kAtoi = 255, kItoa = 0400;                                                                        // regerror
constexpr int kMaxCount = 255, kInfinity = kMaxCount + 1;  // _POSIX2_RE_DUP_MAX
constexpr size_t kMaxOps = size_t(1) << 24;

struct Op {
  enum Kind : uint8_t {
    kChar, kAny, kSet, kBol, kEol, kBos, kEos, kBow, kEow, kWord, kNotWord,
    kOpen, kClose,           // arg: the group
    kBack, kBackEnd,         // arg: the group; between them its operations again, for the automaton
    kPlus, kPlusEnd,         // arg: the distance to the other
    kQuest, kQuestEnd,       // the same
    kChoice, kOr, kChoiceEnd  // arg: the distance to the next kOr (the next branch follows it) or to the end
  } kind;
  uint32_t arg = 0;
};
using Set = std::bitset<256>;

struct Program {
  std::vector<Op> ops;
  std::vector<Set> sets;
  int flags = 0;
  size_t groups = 0;
  bool back_references = false;
};
constexpr int kMagic = (('r' ^ 0200) << 8) | 'e';
struct Regex {  // regex_t
  int magic;
  size_t groups;
  const char* end;
  Program* program;
};
static_assert(sizeof(Regex) == 32);
struct Match {  // regmatch_t
  int64_t from, to;
};

bool is_digit(uint8_t c) { return c >= '0' && c <= '9'; }
bool is_alpha(uint8_t c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
bool is_word(uint8_t c) { return is_digit(c) || is_alpha(c) || c == '_'; }
bool in_class(std::string_view name, uint8_t c) {
  if (name == "alnum") return is_digit(c) || is_alpha(c);
  if (name == "alpha") return is_alpha(c);
  if (name == "blank") return c == ' ' || c == '\t';
  if (name == "cntrl") return c < 32 || c == 127;
  if (name == "digit") return is_digit(c);
  if (name == "graph") return c > 32 && c < 127;
  if (name == "lower") return c >= 'a' && c <= 'z';
  if (name == "print") return c >= 32 && c < 127;
  if (name == "punct") return c > 32 && c < 127 && !is_digit(c) && !is_alpha(c);
  if (name == "space") return c == ' ' || (c >= 9 && c <= 13);
  if (name == "upper") return c >= 'A' && c <= 'Z';
  return is_digit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f');  // xdigit
}
bool class_name(std::string_view name) {
  static constexpr std::string_view kNames[] = {"alnum", "alpha", "blank", "cntrl", "digit", "graph",
                                                "lower", "print", "punct", "space", "upper", "xdigit"};
  return std::ranges::find(kNames, name) != std::end(kNames);
}
// The names of [.name.] and [=name=] (cname.h).
int collating_name(std::string_view name) {
  static constexpr struct { std::string_view name; char c; } kNames[] = {
      {"NUL", 0}, {"SOH", 1}, {"STX", 2}, {"ETX", 3}, {"EOT", 4}, {"ENQ", 5}, {"ACK", 6}, {"BEL", 7}, {"alert", 7},
      {"BS", 8}, {"backspace", 8}, {"HT", 9}, {"tab", 9}, {"LF", 10}, {"newline", 10}, {"VT", 11}, {"vertical-tab", 11},
      {"FF", 12}, {"form-feed", 12}, {"CR", 13}, {"carriage-return", 13}, {"SO", 14}, {"SI", 15}, {"DLE", 16}, {"DC1", 17},
      {"DC2", 18}, {"DC3", 19}, {"DC4", 20}, {"NAK", 21}, {"SYN", 22}, {"ETB", 23}, {"CAN", 24}, {"EM", 25}, {"SUB", 26},
      {"ESC", 27}, {"IS4", 28}, {"FS", 28}, {"IS3", 29}, {"GS", 29}, {"IS2", 30}, {"RS", 30}, {"IS1", 31}, {"US", 31},
      {"space", ' '}, {"exclamation-mark", '!'}, {"quotation-mark", '"'}, {"number-sign", '#'}, {"dollar-sign", '$'},
      {"percent-sign", '%'}, {"ampersand", '&'}, {"apostrophe", '\''}, {"left-parenthesis", '('}, {"right-parenthesis", ')'},
      {"asterisk", '*'}, {"plus-sign", '+'}, {"comma", ','}, {"hyphen", '-'}, {"hyphen-minus", '-'}, {"period", '.'},
      {"full-stop", '.'}, {"slash", '/'}, {"solidus", '/'}, {"zero", '0'}, {"one", '1'}, {"two", '2'}, {"three", '3'},
      {"four", '4'}, {"five", '5'}, {"six", '6'}, {"seven", '7'}, {"eight", '8'}, {"nine", '9'}, {"colon", ':'},
      {"semicolon", ';'}, {"less-than-sign", '<'}, {"equals-sign", '='}, {"greater-than-sign", '>'}, {"question-mark", '?'},
      {"commercial-at", '@'}, {"left-square-bracket", '['}, {"backslash", '\\'}, {"reverse-solidus", '\\'},
      {"right-square-bracket", ']'}, {"circumflex", '^'}, {"circumflex-accent", '^'}, {"underscore", '_'}, {"low-line", '_'},
      {"grave-accent", '`'}, {"left-brace", '{'}, {"left-curly-bracket", '{'}, {"vertical-line", '|'}, {"right-brace", '}'},
      {"right-curly-bracket", '}'}, {"tilde", '~'}, {"DEL", 127}};
  for (const auto& n : kNames) {
    if (n.name == name) return n.c;
  }
  return name.size() == 1 ? uint8_t(name[0]) : -1;
}

// --- Compiling ------------------------------------------------------------------------------------

class Parser {
 public:
  Parser(std::string_view text, int flags, Program& program)
      : text_(text), p_(program), extended_(flags & kExtended), gnu_(flags & kGnu), branches_(extended_ || gnu_) {}

  // Throws an Error.
  void run() {
    if (p_.flags & kNoSpec) {
      need(more(), kEmpty);
      while (more()) literal(next());
      return;
    }
    expression(true);
  }

 private:
  [[noreturn]] static void fail(Error e) { throw e; }
  static void need(bool ok, Error e) {
    if (!ok) fail(e);
  }
  bool more() const { return at_ < text_.size(); }
  uint8_t peek() const { return uint8_t(text_[at_]); }
  uint8_t next() { return uint8_t(text_[at_++]); }
  bool see(std::string_view s) const { return text_.substr(at_).starts_with(s); }
  bool eat(std::string_view s) {
    if (!see(s)) return false;
    at_ += s.size();
    return true;
  }
  std::string_view close() const { return extended_ ? ")" : "\\)"; }
  std::string_view bar() const { return extended_ ? "|" : "\\|"; }

  size_t here() const { return p_.ops.size(); }
  void emit(Op::Kind kind, size_t arg = 0) {
    need(here() < kMaxOps, kSpace);
    p_.ops.push_back({kind, uint32_t(arg)});
  }
  void insert(size_t at, Op::Kind kind, size_t arg) {
    emit(kind, arg);
    std::rotate(p_.ops.begin() + std::ptrdiff_t(at), p_.ops.end() - 1, p_.ops.end());
    for (Group& g : group_) {
      if (g.from != kNone && g.from >= at) ++g.from;
      if (g.to != kNone && g.to >= at) ++g.to;
    }
  }
  void copy(size_t from, size_t to) {
    need(here() + (to - from) <= kMaxOps, kSpace);
    p_.ops.reserve(here() + (to - from));
    for (size_t i = from; i < to; ++i) p_.ops.push_back(p_.ops[i]);
  }
  void wrap(size_t from, Op::Kind begin, Op::Kind end) {
    const size_t size = here() - from + 1;
    insert(from, begin, size);
    emit(end, size);
  }
  // x? is (x|): what does not match leaves the groups of x unset.
  void optional(size_t from) {
    insert(from, Op::kChoice, here() - from + 1);
    emit(Op::kOr, 1);
    emit(Op::kChoiceEnd);
  }
  void repeat(size_t from, int low, int high) {
    if (high == 0) {
      p_.ops.resize(from);
    } else if (low == 0) {
      repeat(from, 1, high);
      optional(from);
    } else if (low == 1 && high == kInfinity) {
      wrap(from, Op::kPlus, Op::kPlusEnd);
    } else if (high > 1) {  // x{1,n}: x?x{1,n-1}; x{m,n}: xx{m-1,n-1}
      const size_t to = here();
      size_t again = to;
      if (low == 1) {
        optional(from);
        again = here();
        copy(from + 1, to + 1);
      } else {
        copy(from, to);
      }
      repeat(again, std::max(low - 1, 1), high == kInfinity ? kInfinity : high - 1);
    }
  }

  void set(const Set& s) {
    p_.sets.push_back(s);
    emit(Op::kSet, p_.sets.size() - 1);
  }
  void literal(uint8_t c) {
    if (!(p_.flags & kIgnoreCase) || !is_alpha(c)) return emit(Op::kChar, c);
    Set both;
    set(both.set(c).set(c ^ 32));
  }
  void any() {
    if (p_.flags & kNewline) set(~Set().set('\n'));
    else emit(Op::kAny);
  }

  // The expression up to its closing parenthesis, or to the end when `outer`.
  void expression(bool outer) {
    const size_t start = here();
    std::vector<size_t> bars;  // of the kOr operations
    for (;;) {
      const size_t branch = here();
      size_t pieces = 0;
      if (!extended_ && eat("^")) emit(Op::kBol);
      bool dollar = false;
      while (more() && !(branches_ && see(bar())) && (outer || !see(close()))) {
        dollar = extended_ ? (piece(), false) : basic_piece(pieces);
        ++pieces;
      }
      if (dollar) {  // a last '$', read as a character first
        p_.ops.pop_back();
        emit(Op::kEol);
      }
      need(here() != branch, kEmpty);
      if (!branches_ || !eat(bar())) break;
      need(!see(bar()) && !(outer && !more()), kEmpty);
      bars.push_back(here() + 1);  // once kChoice is inserted
      emit(Op::kOr);
    }
    if (bars.empty()) return;
    insert(start, Op::kChoice, bars[0] - start);
    for (size_t i = 0; i < bars.size(); ++i) p_.ops[bars[i]].arg = uint32_t((i + 1 < bars.size() ? bars[i + 1] : here()) - bars[i]);
    emit(Op::kChoiceEnd);
  }

  void group() {
    const size_t n = ++p_.groups;
    if (n < group_.size()) group_[n].from = here();
    emit(Op::kOpen, n);
    if (more() && !see(close())) expression(false);
    if (n < group_.size()) group_[n].to = here();
    emit(Op::kClose, n);
    need(eat(close()), kParenthesis);
  }
  void back_reference(size_t n) {
    need(group_[n].to != kNone, kSubReference);
    emit(Op::kBack, n);
    copy(group_[n].from + 1, group_[n].to);
    emit(Op::kBackEnd, n);
    p_.back_references = true;
  }

  // A character after a backslash that is not an operator of the grammar.
  void escaped(uint8_t c) {
    if (c == '<') return emit(Op::kBow);
    if (c == '>') return emit(Op::kEow);
    if (gnu_ && gnu_escape(c)) return;
    if (!extended_ && c >= '1' && c <= '9') return back_reference(size_t(c - '0'));
    need(!is_alpha(c) && c != '\'' && c != '`', kEscape);
    literal(c);
  }
  bool gnu_escape(uint8_t c) {
    switch (c) {
      case '`': emit(Op::kBos); return true;
      case '\'': emit(Op::kEos); return true;
      case 'b': emit(Op::kWord); return true;
      case 'B': emit(Op::kNotWord); return true;
      case 'w': case 'W': case 's': case 'S': {
        Set s;
        for (int i = 0; i < 128; ++i) s[size_t(i)] = in_class((c | 32) == 'w' ? "alnum" : "space", uint8_t(i));
        set(c == 'W' || c == 'S' ? ~s : s);
        return true;
      }
      case 'a': literal('\a'); return true;
      case 'e': literal(27); return true;
      case 'f': literal('\f'); return true;
      case 'n': literal('\n'); return true;
      case 'r': literal('\r'); return true;
      case 't': literal('\t'); return true;
      case 'v': literal('\v'); return true;
      default:
        if (c < '1' || c > '9') return false;
        back_reference(size_t(c - '0'));
        return true;
    }
  }

  int count() {
    int n = 0, digits = 0;
    for (; more() && is_digit(peek()) && n <= kMaxCount; ++digits) n = n * 10 + (next() - '0');
    need(digits > 0 && n <= kMaxCount, kBadBrace);
    return n;
  }
  // The rest of x{m,n}, past its brace.
  void bounds(size_t from, std::string_view end) {
    const int low = count();
    int high = low;
    if (eat(",")) {
      high = more() && is_digit(peek()) ? count() : kInfinity;
      need(low <= high, kBadBrace);
    }
    repeat(from, low, high);
    if (eat(end)) return;
    fail(text_.find(end, at_) == text_.npos ? kBrace : kBadBrace);
  }

  // One atom of an extended expression and its repetition.
  void piece() {
    const size_t from = here();
    const uint8_t c = next();
    switch (c) {
      case '(':
        need(more(), kParenthesis);
        group();
        break;
      case '^': emit(Op::kBol); break;
      case '$': emit(Op::kEol); break;
      case '|': fail(kEmpty);
      case '*': case '+': case '?': case '{': fail(kBadRepeat);
      case '.': any(); break;
      case '[': bracket(); break;
      case '\\':
        need(more(), kEscape);
        escaped(next());
        break;
      default: literal(c); break;
    }
    if (!more()) return;
    const uint8_t r = peek();
    if (r != '*' && r != '+' && r != '?' && r != '{') return;
    const auto digit_at = [&](size_t i) { return i < text_.size() && is_digit(uint8_t(text_[i])); };
    need(r != '{' || digit_at(at_ + 1) || see("{,"), kBadRepeat);
    ++at_;
    need(c != '^', kBadRepeat);
    if (r == '{') {
      bounds(from, "}");
    } else if (r == '?') {
      optional(from);
    } else {
      wrap(from, Op::kPlus, Op::kPlusEnd);
      if (r == '*') wrap(from, Op::kQuest, Op::kQuestEnd);
    }
    need(!(more() && (peek() == '*' || peek() == '+' || peek() == '?' || (peek() == '{' && digit_at(at_ + 1)))), kBadRepeat);
  }

  // The same for a basic expression; true for a '$' that ends it when nothing follows.
  bool basic_piece(size_t pieces) {
    const size_t from = here();
    const uint8_t c = next();
    if (c == '\\') {
      need(more(), kEscape);
      const uint8_t e = next();
      need(e != '{', kBadRepeat);
      need(e != ')', kParenthesis);
      if (e == '(') group();
      else escaped(e);
    } else if (c == '.') {
      any();
    } else if (c == '[') {
      bracket();
    } else {
      need(c != '*' || pieces == 0, kBadRepeat);
      literal(c);
    }
    if (eat("*")) {
      wrap(from, Op::kPlus, Op::kPlusEnd);
      wrap(from, Op::kQuest, Op::kQuestEnd);
    } else if (gnu_ && eat("\\?")) {
      wrap(from, Op::kQuest, Op::kQuestEnd);
    } else if (gnu_ && eat("\\+")) {
      wrap(from, Op::kPlus, Op::kPlusEnd);
    } else if (eat("\\{")) {
      bounds(from, "\\}");
    } else {
      return c == '$';
    }
    return false;
  }

  // The name in [.name.] or [=name=], past its end.
  uint8_t element(std::string_view end) {
    const size_t to = text_.find(end, at_);
    need(to != text_.npos, kBracket);
    const int c = collating_name(text_.substr(at_, to - at_));
    need(c >= 0, kCollate);
    at_ = to + end.size();
    return uint8_t(c);
  }
  uint8_t symbol() {
    need(more(), kBracket);
    return eat("[.") ? element(".]") : next();
  }
  void bracket() {
    if (eat("[:<:]]")) return emit(Op::kBow);
    if (eat("[:>:]]")) return emit(Op::kEow);
    Set s;
    const bool invert = eat("^");
    if (eat("]")) s.set(']');
    else if (eat("-")) s.set('-');
    while (more() && peek() != ']' && !see("-]")) {
      need(peek() != '-', kRange);
      if (eat("[:")) {
        need(more(), kBracket);
        need(peek() != '-' && peek() != ']', kClass);
        size_t to = at_;
        while (to < text_.size() && is_alpha(uint8_t(text_[to]))) ++to;
        const std::string_view name = text_.substr(at_, to - at_);
        need(class_name(name), kClass);
        at_ = to;
        need(more(), kBracket);
        need(eat(":]"), kClass);
        for (int i = 0; i < 128; ++i) s[size_t(i)] = s[size_t(i)] || in_class(name, uint8_t(i));
      } else if (eat("[=")) {
        need(more(), kBracket);
        need(peek() != '-' && peek() != ']', kCollate);
        s.set(element("=]"));
      } else {
        const uint8_t first = symbol();
        uint8_t last = first;
        if (see("-") && at_ + 1 < text_.size() && text_[at_ + 1] != ']') {
          ++at_;
          last = eat("-") ? uint8_t('-') : symbol();
        }
        need(int8_t(first) <= int8_t(last), kRange);  // Android's char is signed
        for (int i = int8_t(first); i <= int8_t(last); ++i) s.set(uint8_t(i));
      }
    }
    if (eat("-")) s.set('-');
    need(eat("]"), kBracket);
    if (p_.flags & kIgnoreCase) {
      for (int i = 'a'; i <= 'z'; ++i) {
        if (s[size_t(i)] || s[size_t(i ^ 32)]) s.set(size_t(i)).set(size_t(i ^ 32));
      }
    }
    if (invert) {
      if (p_.flags & kNewline) s.set('\n');
      s = ~s;
    }
    set(s);
  }

  static constexpr size_t kNone = SIZE_MAX;
  struct Group {
    size_t from = kNone, to = kNone;
  };
  std::string_view text_;
  size_t at_ = 0;
  Program& p_;
  bool extended_, gnu_, branches_;
  std::array<Group, 10> group_{};
};

// --- Matching -------------------------------------------------------------------------------------

class Matcher {
 public:
  Matcher(const Program& p, const char* subject, const char* begin, const char* end, int flags)
      : p_(p), subject_(subject), begin_(begin), end_(end), flags_(flags), marks_(p.ops.size() + 1) {}

  // The leftmost longest match, its groups when asked.
  std::optional<Match> search(bool with_groups, std::vector<Match>* groups) {
    const size_t stop = p_.ops.size();
    const char* from = begin_;
    for (;;) {
      if (!first_start(&from)) return std::nullopt;
      const char* to = nullptr;
      while (!(to = longest(from, end_, 0, stop))) ++from;
      if (!with_groups && !p_.back_references) return Match{from - subject_, to - subject_};
      for (; to; to = to > from ? longest(from, to - 1, 0, stop) : nullptr) {
        groups_.assign(p_.groups + 1, {-1, -1});
        if (!p_.back_references) {
          cut(from, to, 0, stop);
        } else {
          last_.assign(1, nullptr);
          if (!retry(from, to, 0, stop, 0, 0)) continue;
        }
        *groups = std::move(groups_);
        return Match{from - subject_, to - subject_};
      }
      // The automaton takes any text for a back reference: a false alarm.
      if (from == end_) return std::nullopt;
      ++from;
    }
  }

 private:
  bool holds(Op::Kind kind, const char* at) const {
    // The characters around, none (-1) at the ends of the subject.
    const int before = at == subject_ || (at == begin_ && !(flags_ & kNotBol)) ? -1 : uint8_t(at[-1]);
    const int after = at == end_ ? -1 : uint8_t(*at);
    const bool lines = p_.flags & kNewline;
    const bool subject_start = before < 0 && !(flags_ & kNotBol), subject_end = after < 0 && !(flags_ & kNotEol);
    const bool line_start = subject_start || (lines && before == '\n');
    const bool line_end = subject_end || (lines && after == '\n');
    const bool word_before = before >= 0 && is_word(uint8_t(before)), word_after = after >= 0 && is_word(uint8_t(after));
    const bool word_start = word_after && !word_before && (line_start || before >= 0);
    const bool word_end = word_before && !word_after && (line_end || after >= 0);
    switch (kind) {
      case Op::kBol: return line_start;
      case Op::kEol: return line_end;
      case Op::kBos: return subject_start;
      case Op::kEos: return subject_end;
      case Op::kBow: return word_start;
      case Op::kEow: return word_end;
      case Op::kWord: return word_start || word_end;
      default: return word_before == word_after;
    }
  }
  bool takes(const Op& op, uint8_t c) const {
    return op.kind == Op::kAny || (op.kind == Op::kChar && op.arg == c) || (op.kind == Op::kSet && p_.sets[op.arg][c]);
  }

  // Adds to `states` the operations that can take the character at `at`, starting from `pc` and
  // without passing `stop`; true when `stop` is reached.
  bool reach(size_t pc, size_t stop, const char* at, std::vector<uint32_t>& states) {
    bool reached = false;
    todo_.push_back(uint32_t(pc));
    while (!todo_.empty()) {
      pc = todo_.back();
      todo_.pop_back();
      if (marks_[pc] == round_) continue;
      marks_[pc] = round_;
      if (pc == stop) {
        reached = true;
        continue;
      }
      const Op& op = p_.ops[pc];
      switch (op.kind) {
        case Op::kChar: case Op::kAny: case Op::kSet: states.push_back(uint32_t(pc)); break;
        case Op::kPlusEnd:
          todo_.push_back(uint32_t(pc - op.arg));
          todo_.push_back(uint32_t(pc + 1));
          break;
        case Op::kQuest:
          todo_.push_back(uint32_t(pc + op.arg));
          todo_.push_back(uint32_t(pc + 1));
          break;
        case Op::kChoice:
          for (size_t branch = pc; p_.ops[branch].kind != Op::kChoiceEnd; branch += p_.ops[branch].arg) todo_.push_back(uint32_t(branch + 1));
          break;
        case Op::kOr:  // the end of a branch
          while (p_.ops[pc].kind != Op::kChoiceEnd) pc += p_.ops[pc].arg;
          todo_.push_back(uint32_t(pc));
          break;
        default:
          if (op.kind < Op::kBol || op.kind > Op::kNotWord || holds(op.kind, at)) todo_.push_back(uint32_t(pc + 1));
          break;
      }
    }
    return reached;
  }

  // The end of the longest text at `from`, at most up to `limit`, that the operations [pc, stop) take.
  const char* longest(const char* from, const char* limit, size_t pc, size_t stop) {
    const char* best = nullptr;
    now_.clear();
    ++round_;
    if (reach(pc, stop, from, now_)) best = from;
    for (const char* at = from; at != limit && !now_.empty();) {
      const uint8_t c = uint8_t(*at++);
      then_.clear();
      ++round_;
      bool reached = false;
      for (uint32_t s : now_) {
        if (takes(p_.ops[s], c)) reached |= reach(s + 1, stop, at, then_);
      }
      if (reached) best = at;
      now_.swap(then_);
    }
    return best;
  }

  // Whether a match starts at `*from` or later, in one pass; moves `*from` to a place none starts before.
  bool first_start(const char** from) {
    const size_t stop = p_.ops.size();
    now_.clear();
    ++round_;
    for (const char* at = *from;; ++at) {
      if (now_.empty()) *from = at;
      if (reach(0, stop, at, now_)) return true;
      if (at == end_) return false;
      then_.clear();
      ++round_;
      bool reached = false;
      for (uint32_t s : now_) {
        if (takes(p_.ops[s], uint8_t(*at))) reached |= reach(s + 1, stop, at + 1, then_);
      }
      if (reached) return true;
      now_.swap(then_);
    }
  }

  // The operation after the one at `pc`, with what it encloses.
  size_t after(size_t pc) const {
    const Op& op = p_.ops[pc];
    if (op.kind == Op::kPlus || op.kind == Op::kQuest) return pc + op.arg + 1;
    if (op.kind != Op::kChoice) return pc + 1;
    while (p_.ops[pc].kind != Op::kChoiceEnd) pc += p_.ops[pc].arg;
    return pc + 1;
  }

  // Sets the groups of [pc, stop), known to take exactly [at, end).
  void cut(const char* at, const char* end, size_t pc, size_t stop) {
    while (pc < stop) {
      const Op& op = p_.ops[pc];
      if (op.kind == Op::kChar || op.kind == Op::kAny || op.kind == Op::kSet) ++at;
      if (op.kind == Op::kOpen) groups_[op.arg].from = at - subject_;
      if (op.kind == Op::kClose) groups_[op.arg].to = at - subject_;
      const size_t next = after(pc);
      if (next == pc + 1) {
        ++pc;
        continue;
      }
      // The longest text that lets the rest match.
      const char* to = longest(at, end, pc, next);
      while (longest(to, end, next, stop) != end) to = longest(at, to - 1, pc, next);
      if (op.kind == Op::kQuest) {
        if (longest(at, to, pc + 1, next - 1) == to) cut(at, to, pc + 1, next - 1);
      } else if (op.kind == Op::kPlus) {  // the last turn
        const char* turn = at;
        const char* last = at;
        for (;;) {
          const char* e = longest(turn, to, pc + 1, next - 1);
          if (!e) break;
          last = turn;
          if (e == turn) break;
          turn = e;
        }
        cut(last, turn, pc + 1, next - 1);
      } else {
        size_t branch = pc, branch_end = pc + op.arg;
        while (longest(at, to, branch + 1, branch_end) != to) {
          branch = branch_end;
          branch_end = branch + p_.ops[branch].arg;
        }
        cut(at, to, branch + 1, branch_end);
      }
      at = to;
      pc = next;
    }
  }

  // The same with back references, by trying: whether [pc, stop) can take exactly [at, end).
  // `level`: of the repetitions open; `empty`: back references to an empty text followed so far.
  bool retry(const char* at, const char* end, size_t pc, size_t stop, size_t level, int empty) {
    for (; pc < stop; ++pc) {
      const Op& op = p_.ops[pc];
      switch (op.kind) {
        case Op::kChar: case Op::kAny: case Op::kSet:
          if (at == end || !takes(op, uint8_t(*at))) return false;
          ++at;
          break;
        case Op::kBol: case Op::kEol: case Op::kBos: case Op::kEos: case Op::kBow: case Op::kEow: case Op::kWord: case Op::kNotWord:
          if (!holds(op.kind, at)) return false;
          break;
        case Op::kOr:  // the end of a branch
          while (p_.ops[pc].kind != Op::kChoiceEnd) pc += p_.ops[pc].arg;
          break;
        case Op::kBack: {
          const Match m = groups_[op.arg];
          if (m.to < 0) return false;
          const int64_t size = m.to - m.from;
          if ((size == 0 && empty++ > 100) || size > end - at || std::memcmp(at, subject_ + m.from, size_t(size)) != 0) return false;
          at += size;
          while (p_.ops[pc].kind != Op::kBackEnd || p_.ops[pc].arg != op.arg) ++pc;
          break;
        }
        case Op::kQuest:
          return retry(at, end, pc + 1, stop, level, empty) || retry(at, end, pc + op.arg + 1, stop, level, empty);
        case Op::kPlus:
          if (last_.size() <= ++level) last_.resize(level + 1);
          last_[level] = at;
          break;
        case Op::kPlusEnd: {
          if (last_[level] != at) {
            const char* const before = last_[level];
            last_[level] = at;
            if (retry(at, end, pc - op.arg + 1, stop, level, empty)) return true;
            last_[level] = before;
          }
          --level;
          break;
        }
        case Op::kChoice:
          for (size_t branch = pc;; branch += p_.ops[branch].arg) {
            if (p_.ops[branch].kind == Op::kChoiceEnd) return false;
            if (retry(at, end, branch + 1, stop, level, empty)) return true;
          }
        case Op::kOpen: case Op::kClose: {
          int64_t& bound = op.kind == Op::kOpen ? groups_[op.arg].from : groups_[op.arg].to;
          const int64_t before = bound;
          bound = at - subject_;
          if (retry(at, end, pc + 1, stop, level, empty)) return true;
          bound = before;
          return false;
        }
        default: break;
      }
    }
    return at == end;
  }

  const Program& p_;
  const char *subject_, *begin_, *end_;
  int flags_;
  std::vector<uint64_t> marks_;
  uint64_t round_ = 0;
  std::vector<uint32_t> now_, then_, todo_;
  std::vector<Match> groups_;
  std::vector<const char*> last_;
};

// --- regex.h --------------------------------------------------------------------------------------

int AA_SYSV bi_regcomp(Regex* re, const char* pattern, int flags) {
  if ((flags & kExtended) && (flags & kNoSpec)) return kInvalid;
  if ((flags & kPend) && re->end < pattern) return kInvalid;
  const std::string_view text(pattern, flags & kPend ? size_t(re->end - pattern) : std::strlen(pattern));
  auto program = std::make_unique<Program>();
  program->flags = flags;
  re->magic = 0;  // regfree after an error does nothing
  try {
    Parser(text, flags, *program).run();
  } catch (Error e) {
    return e;
  } catch (const std::bad_alloc&) {
    return kSpace;
  }
  re->magic = kMagic;
  re->groups = program->groups;
  re->program = program.release();
  return 0;
}

int AA_SYSV bi_regexec(const Regex* re, const char* subject, size_t count, Match* matches, int flags) {
  if (re->magic != kMagic || !re->program) return kBadPattern;
  const Program& p = *re->program;
  const char* begin = subject;
  const char* end;
  if (flags & kStartEnd) {
    begin = subject + matches[0].from;
    end = subject + matches[0].to;
    if (end < begin) return kInvalid;
  } else {
    end = subject + std::strlen(subject);
  }
  if (p.flags & kNoSub) count = 0;
  try {
    std::vector<Match> groups;
    const auto found = Matcher(p, subject, begin, end, flags).search(count > 1, &groups);
    if (!found) return kNoMatch;
    if (count) matches[0] = *found;
    for (size_t i = 1; i < count; ++i) matches[i] = i < groups.size() ? groups[i] : Match{-1, -1};
    return 0;
  } catch (const std::bad_alloc&) {
    return kSpace;
  }
}

void AA_SYSV bi_regfree(Regex* re) {
  if (re->magic != kMagic) return;
  re->magic = 0;
  delete re->program;
  re->program = nullptr;
}

size_t AA_SYSV bi_regerror(int code, const Regex* re, char* out, size_t size) {
  static constexpr struct { const char *name, *text; } kErrors[] = {
      {"REG_NOMATCH", "regexec() failed to match"},
      {"REG_BADPAT", "invalid regular expression"},
      {"REG_ECOLLATE", "invalid collating element"},
      {"REG_ECTYPE", "invalid character class"},
      {"REG_EESCAPE", "trailing backslash (\\)"},
      {"REG_ESUBREG", "invalid backreference number"},
      {"REG_EBRACK", "brackets ([ ]) not balanced"},
      {"REG_EPAREN", "parentheses not balanced"},
      {"REG_EBRACE", "braces not balanced"},
      {"REG_BADBR", "invalid repetition count(s)"},
      {"REG_ERANGE", "invalid character range"},
      {"REG_ESPACE", "out of memory"},
      {"REG_BADRPT", "repetition-operator operand invalid"},
      {"REG_EMPTY", "empty (sub)expression"},
      {"REG_ASSERT", "\"can't happen\" -- you found a bug"},
      {"REG_INVARG", "invalid argument to regex routine"},
      {"REG_ILLSEQ", "illegal byte sequence"},
  };
  constexpr int kCount = int(std::size(kErrors));
  std::string text;
  if (code == kAtoi) {
    text = "0";
    for (int i = 0; i < kCount; ++i) {
      if (std::strcmp(kErrors[i].name, re->end) == 0) text = std::to_string(i + 1);
    }
  } else {
    const int target = code & ~kItoa;
    const bool known = target >= 1 && target <= kCount;
    if (code & kItoa) {
      char hex[24];
      std::snprintf(hex, sizeof hex, "REG_0x%x", unsigned(target));
      text = known ? kErrors[target - 1].name : hex;
    } else {
      text = known ? kErrors[target - 1].text : "*** unknown regexp error code ***";
    }
  }
  if (size) {
    const size_t n = std::min(text.size(), size - 1);
    std::memcpy(out, text.data(), n);
    out[n] = '\0';
  }
  return text.size() + 1;
}

}  // namespace

void add_regex(Table& t) {
  t["regcomp"] = addr(&bi_regcomp);
  t["regexec"] = addr(&bi_regexec);
  t["regerror"] = addr(&bi_regerror);
  t["regfree"] = addr(&bi_regfree);
}

}  // namespace aa::bionic
