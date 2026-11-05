#include "scpi/parser.hpp"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace scpi {

const char* err::message(int code) {
  switch (code) {
    case NoError: return "No error";
    case CommandError: return "Command error";
    case SyntaxError: return "Syntax error";
    case DataTypeError: return "Data type error";
    case ParameterNotAllowed: return "Parameter not allowed";
    case MissingParameter: return "Missing parameter";
    case UndefinedHeader: return "Undefined header";
    case HeaderSuffixOutOfRange: return "Header suffix out of range";
    case NumericDataError: return "Numeric data error";
    case InvalidSuffix: return "Invalid suffix";
    case InvalidStringData: return "Invalid string data";
    case ExecutionError: return "Execution error";
    case DataOutOfRange: return "Data out of range";
    case IllegalParameterValue: return "Illegal parameter value";
    case QueueOverflow: return "Queue overflow";
    case InputBufferOverrun: return "Input buffer overrun";
    default: return "Unknown error";
  }
}

void ErrorQueue::push(int code, std::string_view detail) {
  std::string text = err::message(code);
  if (!detail.empty()) text.append(";").append(detail);
  if (q_.size() >= kCapacity) {
    q_.back() = {err::QueueOverflow, err::message(err::QueueOverflow)};
    return;
  }
  q_.emplace_back(code, std::move(text));
}

std::pair<int, std::string> ErrorQueue::pop() {
  if (q_.empty()) return {err::NoError, err::message(err::NoError)};
  auto e = std::move(q_.front());
  q_.pop_front();
  return e;
}

void Status::error(int code, std::string_view detail) {
  errors.push(code, detail);
  if (code <= -100 && code > -200) esr |= esr::CME;
  else if (code <= -200 && code > -300) esr |= esr::EXE;
  else if (code <= -300 && code > -400) esr |= esr::DDE;
  else if (code <= -400 && code > -500) esr |= esr::QYE;
}

uint8_t Status::stb() const {
  uint8_t s = 0;
  if (errors.size()) s |= 0x04;
  if (esr & ese) s |= 0x20;
  return s;
}

namespace {

bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\r'; }
char up(char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); }
bool is_alpha(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

std::string upper(std::string_view s) {
  std::string r(s);
  for (char& c : r) c = up(c);
  return r;
}

std::string_view trim(std::string_view s) {
  while (!s.empty() && is_ws(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_ws(s.back())) s.remove_suffix(1);
  return s;
}

std::string quote(std::string_view s) {
  std::string r = "\"";
  for (char c : s) {
    if (c == '"') r += '"';
    r += c;
  }
  return r + "\"";
}

// Splits a program message on ';' outside quoted strings.
std::vector<std::string_view> split_units(std::string_view line) {
  std::vector<std::string_view> units;
  char q = 0;
  size_t start = 0;
  for (size_t i = 0; i < line.size(); ++i) {
    char c = line[i];
    if (q) {
      if (c == q) q = 0;
    } else if (c == '"' || c == '\'') {
      q = c;
    } else if (c == ';') {
      units.push_back(line.substr(start, i - start));
      start = i + 1;
    }
  }
  units.push_back(line.substr(start));
  return units;
}

struct ParseError {
  int code = 0;
  std::string detail;
};

bool parse_number(std::string_view s, size_t& pos, Param& p, ParseError& e) {
  size_t start = pos;
  bool neg = false;
  if (s[pos] == '+' || s[pos] == '-') neg = s[pos++] == '-';
  size_t num_start = pos;
  size_t digits = 0;
  while (pos < s.size() && is_digit(s[pos])) ++pos, ++digits;
  if (pos < s.size() && s[pos] == '.') {
    ++pos;
    while (pos < s.size() && is_digit(s[pos])) ++pos, ++digits;
  }
  if (digits == 0) {
    e = {err::NumericDataError, std::string(s.substr(start, pos - start + 1))};
    return false;
  }
  // Exponent: only if 'E' is followed by a digit (or sign and digit), so
  // that a unit suffix starting with E (none here, but EX = exa) is left.
  if (pos < s.size() && up(s[pos]) == 'E') {
    size_t q = pos + 1;
    if (q < s.size() && (s[q] == '+' || s[q] == '-')) ++q;
    if (q < s.size() && is_digit(s[q])) {
      pos = q;
      while (pos < s.size() && is_digit(s[pos])) ++pos;
    }
  }
  double v = 0;
  auto r = std::from_chars(s.data() + num_start, s.data() + pos, v);
  if (r.ec != std::errc() || r.ptr != s.data() + pos || !std::isfinite(v)) {
    e = {err::NumericDataError, std::string(s.substr(start, pos - start))};
    return false;
  }
  p.kind = Param::Kind::Number;
  p.value = neg ? -v : v;
  p.text = std::string(s.substr(start, pos - start));
  size_t q = pos;
  while (q < s.size() && is_ws(s[q])) ++q;
  if (q < s.size() && is_alpha(s[q])) {
    size_t u = q;
    while (q < s.size() && is_alpha(s[q])) ++q;
    p.unit = upper(s.substr(u, q - u));
    pos = q;
  }
  return true;
}

bool parse_params(std::string_view s, std::vector<Param>& out, ParseError& e) {
  size_t pos = 0;
  while (pos < s.size() && is_ws(s[pos])) ++pos;
  if (pos == s.size()) return true;
  for (;;) {
    while (pos < s.size() && is_ws(s[pos])) ++pos;
    if (pos == s.size() || s[pos] == ',') {
      e = {err::MissingParameter, {}};
      return false;
    }
    Param p;
    char c = s[pos];
    if (c == '"' || c == '\'') {
      size_t i = pos + 1;
      for (;;) {
        if (i >= s.size()) {
          e = {err::InvalidStringData, "unterminated string"};
          return false;
        }
        if (s[i] == c) {
          if (i + 1 < s.size() && s[i + 1] == c) {
            p.text += c;
            i += 2;
            continue;
          }
          break;
        }
        p.text += s[i++];
      }
      p.kind = Param::Kind::String;
      pos = i + 1;
    } else if (is_digit(c) || c == '+' || c == '-' || c == '.') {
      if (!parse_number(s, pos, p, e)) return false;
    } else if (is_alpha(c)) {
      size_t i = pos;
      while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_')) ++i;
      p.kind = Param::Kind::Mnemonic;
      p.text = upper(s.substr(pos, i - pos));
      pos = i;
    } else {
      e = {c == '#' ? err::DataTypeError : err::SyntaxError, std::string(1, c)};
      return false;
    }
    out.push_back(std::move(p));
    while (pos < s.size() && is_ws(s[pos])) ++pos;
    if (pos == s.size()) return true;
    if (s[pos] != ',') {
      e = {err::SyntaxError, std::string(s.substr(pos, 16))};
      return false;
    }
    ++pos;
  }
}

// Unit suffix multiplier for base unit `base` ("V", "A", "HZ", "OHM").
// SCPI uses M for milli and MA for mega, except MHZ and MOHM are mega.
std::optional<double> unit_scale(const std::string& unit, std::string_view base) {
  if (unit.empty() || unit == base) return 1.0;
  if (base.empty() || unit.size() <= base.size() ||
      unit.compare(unit.size() - base.size(), base.size(), base) != 0)
    return std::nullopt;
  std::string_view pre(unit.data(), unit.size() - base.size());
  if (pre == "M") return (base == "HZ" || base == "OHM") ? 1e6 : 1e-3;
  static const std::pair<std::string_view, double> table[] = {
      {"EX", 1e18}, {"PE", 1e15}, {"T", 1e12}, {"G", 1e9}, {"MA", 1e6}, {"K", 1e3},
      {"U", 1e-6},  {"N", 1e-9},  {"P", 1e-12}, {"F", 1e-15}, {"A", 1e-18}};
  for (auto& [p, m] : table)
    if (pre == p) return m;
  return std::nullopt;
}

}  // namespace

std::optional<double> Call::number(size_t i, std::string_view unit, double min, double max, double def) {
  const Param* p = param(i);
  if (!p) {
    error(err::MissingParameter);
    return std::nullopt;
  }
  if (p->kind == Param::Kind::Mnemonic) {
    if (p->text == "MIN" || p->text == "MINIMUM") return min;
    if (p->text == "MAX" || p->text == "MAXIMUM") return max;
    if (p->text == "DEF" || p->text == "DEFAULT") return def;
    error(err::DataTypeError, p->text);
    return std::nullopt;
  }
  if (p->kind != Param::Kind::Number) {
    error(err::DataTypeError);
    return std::nullopt;
  }
  auto scale = unit_scale(p->unit, unit);
  if (!scale) {
    error(err::InvalidSuffix, p->unit);
    return std::nullopt;
  }
  double v = p->value * *scale;
  if (v < min || v > max) {
    error(err::DataOutOfRange, p->text + p->unit);
    return std::nullopt;
  }
  return v;
}

std::optional<bool> Call::boolean(size_t i) {
  const Param* p = param(i);
  if (!p) {
    error(err::MissingParameter);
    return std::nullopt;
  }
  if (p->kind == Param::Kind::Number && p->unit.empty()) return std::lround(p->value) != 0;
  if (p->kind == Param::Kind::Mnemonic && p->text == "ON") return true;
  if (p->kind == Param::Kind::Mnemonic && p->text == "OFF") return false;
  error(p->kind == Param::Kind::String ? err::DataTypeError : err::IllegalParameterValue, p->text);
  return std::nullopt;
}

std::optional<std::string> Call::mnemonic(size_t i, std::initializer_list<std::string_view> choices) {
  const Param* p = param(i);
  if (!p) {
    error(err::MissingParameter);
    return std::nullopt;
  }
  if (p->kind != Param::Kind::Mnemonic) {
    error(err::DataTypeError);
    return std::nullopt;
  }
  for (auto c : choices)
    if (p->text == c) return p->text;
  error(err::IllegalParameterValue, p->text);
  return std::nullopt;
}

void Call::result_raw(std::string_view s) {
  if (!out_.empty()) out_ += ',';
  out_ += s;
}

void Call::result(double v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%+.6E", v);
  result_raw(buf);
}

void Call::result(long v) { result_raw(std::to_string(v)); }

void Call::result_string(std::string_view s) { result_raw(quote(s)); }

void Parser::add(std::string_view pattern, Handler h, size_t max_params) {
  Command c;
  c.handler = std::move(h);
  c.max_params = max_params;
  if (!pattern.empty() && pattern.back() == '?') {
    c.query = true;
    pattern.remove_suffix(1);
  }
  if (!pattern.empty() && pattern.front() == '*') {
    c.common = true;
    c.nodes.push_back({upper(pattern), pattern.size(), false, false});
    cmds_.push_back(std::move(c));
    return;
  }
  size_t i = 0;
  while (i < pattern.size()) {
    Node n;
    if (pattern[i] == '[') {
      n.optional = true;
      ++i;
    }
    if (i < pattern.size() && pattern[i] == ':') ++i;
    size_t start = i;
    while (i < pattern.size() && is_alpha(pattern[i])) ++i;
    std::string_view word = pattern.substr(start, i - start);
    if (word.empty()) throw std::invalid_argument("bad SCPI pattern: " + std::string(pattern));
    while (n.shortlen < word.size() && std::isupper(static_cast<unsigned char>(word[n.shortlen]))) ++n.shortlen;
    n.longform = upper(word);
    if (i < pattern.size() && pattern[i] == '#') {
      n.suffix = true;
      ++i;
    }
    if (n.optional) {
      if (i >= pattern.size() || pattern[i] != ']')
        throw std::invalid_argument("bad SCPI pattern: " + std::string(pattern));
      ++i;
    }
    c.nodes.push_back(std::move(n));
  }
  cmds_.push_back(std::move(c));
}

Parser::Match Parser::match(const Command& c, const std::vector<std::string>& comps,
                            std::vector<int>& suffixes) const {
  bool bad_suffix = false;
  // Depth-first over the pattern; only optional nodes branch, so the cost is
  // 2^(optional nodes) at worst, independent of the input.
  std::function<bool(size_t, size_t)> rec = [&](size_t ni, size_t ci) -> bool {
    if (ni == c.nodes.size()) return ci == comps.size();
    const Node& n = c.nodes[ni];
    if (ci < comps.size()) {
      const std::string& w = comps[ci];
      size_t d = w.size();
      while (d > 0 && is_digit(w[d - 1])) --d;
      std::string_view base(w.data(), d), digits(w.data() + d, w.size() - d);
      bool name_ok = base == n.longform || base == std::string_view(n.longform).substr(0, n.shortlen);
      if (name_ok && (digits.empty() || n.suffix)) {
        int s = 1;
        bool ok = true;
        if (!digits.empty()) {
          auto r = std::from_chars(digits.data(), digits.data() + digits.size(), s);
          if (r.ec != std::errc()) {
            ok = false;
            bad_suffix = true;
          }
        }
        if (ok) {
          if (n.suffix) suffixes.push_back(s);
          if (rec(ni + 1, ci + 1)) return true;
          if (n.suffix) suffixes.pop_back();
        }
      }
    }
    if (n.optional) {
      if (n.suffix) suffixes.push_back(1);
      if (rec(ni + 1, ci)) return true;
      if (n.suffix) suffixes.pop_back();
    }
    return false;
  };
  if (rec(0, 0)) return Match::Ok;
  return bad_suffix ? Match::BadSuffix : Match::NoMatch;
}

const Parser::Command* Parser::find(const std::vector<std::string>& comps, bool query, bool common,
                                    std::vector<int>& suffixes, int& error) const {
  error = err::UndefinedHeader;
  for (const Command& c : cmds_) {
    if (c.query != query || c.common != common) continue;
    if (common) {
      if (comps.size() == 1 && comps[0] == c.nodes[0].longform) return &c;
      continue;
    }
    suffixes.clear();
    Match m = match(c, comps, suffixes);
    if (m == Match::Ok) return &c;
    if (m == Match::BadSuffix) error = err::HeaderSuffixOutOfRange;
  }
  return nullptr;
}

std::string Parser::execute(std::string_view line, Status& st) const {
  std::string response;
  std::vector<std::string> prefix;  // IEEE 488.2 path for the next unit
  for (std::string_view unit : split_units(line)) {
    unit = trim(unit);
    if (unit.empty()) continue;

    size_t h = 0;
    while (h < unit.size() && !is_ws(unit[h])) ++h;
    std::string_view header = unit.substr(0, h);
    for (char c : header) {
      if (!(std::isalnum(static_cast<unsigned char>(c)) || c == ':' || c == '*' || c == '?' || c == '_')) {
        st.error(err::SyntaxError, header);
        return response.empty() ? response : response + "\n";
      }
    }
    bool common = header.front() == '*';
    bool query = header.back() == '?';
    if (query) header.remove_suffix(1);
    bool absolute = !header.empty() && header.front() == ':';
    if (absolute) header.remove_prefix(1);

    std::vector<std::string> comps;
    bool syntax_ok = !header.empty() && header.find('?') == std::string_view::npos;
    if (common) {
      syntax_ok = syntax_ok && header.find(':') == std::string_view::npos;
      comps.push_back(upper(header));
    } else {
      if (!absolute) comps = prefix;
      size_t s = 0;
      while (syntax_ok && s <= header.size()) {
        size_t e = header.find(':', s);
        if (e == std::string_view::npos) e = header.size();
        if (e == s || header[s] == '*') syntax_ok = false;
        comps.push_back(upper(header.substr(s, e - s)));
        s = e + 1;
      }
    }
    if (!syntax_ok) {
      st.error(err::SyntaxError, unit.substr(0, h));
      break;
    }

    std::vector<Param> params;
    ParseError pe;
    if (!parse_params(unit.substr(h), params, pe)) {
      st.error(pe.code, pe.detail);
      break;
    }

    std::vector<int> suffixes;
    int code = 0;
    const Command* cmd = find(comps, query, common, suffixes, code);
    if (!cmd) {
      st.error(code, unit.substr(0, h));
      break;
    }
    if (params.size() > cmd->max_params) {
      st.error(err::ParameterNotAllowed, unit.substr(0, h));
      break;
    }
    Call call(query, params, suffixes, st);
    cmd->handler(call);
    if (query && !call.out().empty()) {
      if (!response.empty()) response += ';';
      response += call.out();
    }
    if (!common) {
      comps.pop_back();
      prefix = std::move(comps);
    }
  }
  if (!response.empty()) response += '\n';
  return response;
}

void add_common_commands(Parser& p, Status& st) {
  p.add("*CLS", [&st](Call&) {
    st.errors.clear();
    st.esr = 0;
  });
  p.add("*ESE", [&st](Call& c) {
    if (auto v = c.number(0, "", 0, 255, 0)) st.ese = static_cast<uint8_t>(std::lround(*v));
  }, 1);
  p.add("*ESE?", [&st](Call& c) { c.result(static_cast<int>(st.ese)); });
  p.add("*ESR?", [&st](Call& c) {
    c.result(static_cast<int>(st.esr));
    st.esr = 0;
  });
  p.add("*OPC", [&st](Call&) { st.esr |= esr::OPC; });
  p.add("*OPC?", [](Call& c) { c.result(1); });
  p.add("*STB?", [&st](Call& c) { c.result(static_cast<int>(st.stb())); });
  p.add("*TST?", [](Call& c) { c.result(0); });
  p.add("*WAI", [](Call&) {});
  p.add("SYSTem:ERRor[:NEXT]?", [&st](Call& c) {
    auto [code, text] = st.errors.pop();
    c.result(code);
    c.result_string(text);
  });
  p.add("SYSTem:ERRor:COUNt?", [&st](Call& c) { c.result(static_cast<long>(st.errors.size())); });
  p.add("SYSTem:VERSion?", [](Call& c) { c.result_raw("1999.0"); });
}

}  // namespace scpi
