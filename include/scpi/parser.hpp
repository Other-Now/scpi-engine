// SCPI program-message parser: command tree with short/long mnemonics,
// numeric suffixes, queries, ';'-separated units with IEEE 488.2 path
// context, typed parameters with unit suffixes, and an error queue using
// the standard SCPI-99 error codes.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scpi {

namespace err {
constexpr int NoError = 0;
constexpr int CommandError = -100;
constexpr int SyntaxError = -102;
constexpr int DataTypeError = -104;
constexpr int ParameterNotAllowed = -108;
constexpr int MissingParameter = -109;
constexpr int UndefinedHeader = -113;
constexpr int HeaderSuffixOutOfRange = -114;
constexpr int NumericDataError = -120;
constexpr int InvalidSuffix = -131;
constexpr int InvalidStringData = -151;
constexpr int ExecutionError = -200;
constexpr int DataOutOfRange = -222;
constexpr int IllegalParameterValue = -224;
constexpr int QueueOverflow = -350;
constexpr int InputBufferOverrun = -363;
const char* message(int code);
}  // namespace err

// IEEE 488.2 Standard Event Status Register bits.
namespace esr {
constexpr uint8_t OPC = 0x01, QYE = 0x04, DDE = 0x08, EXE = 0x10, CME = 0x20, PON = 0x80;
}

class ErrorQueue {
 public:
  static constexpr size_t kCapacity = 20;
  // A full queue keeps its oldest entries and turns the newest into -350.
  void push(int code, std::string_view detail = {});
  std::pair<int, std::string> pop();  // {0, "No error"} when empty
  size_t size() const { return q_.size(); }
  void clear() { q_.clear(); }

 private:
  std::deque<std::pair<int, std::string>> q_;
};

// Instrument-wide status: error queue plus the event status registers.
struct Status {
  ErrorQueue errors;
  uint8_t esr = esr::PON;
  uint8_t ese = 0;
  void error(int code, std::string_view detail = {});
  uint8_t stb() const;  // bit 2 = error available, bit 5 = ESB summary
};

struct Param {
  enum class Kind { Number, String, Mnemonic };
  Kind kind = Kind::Mnemonic;
  std::string text;  // mnemonic upper-cased, string with quotes removed
  double value = 0;  // numbers only, before any unit scaling
  std::string unit;  // numbers only, upper-cased suffix ("MV"), may be empty
};

// What a handler sees: the parsed parameters, the numeric suffixes of the
// matched header ("SOUR2:VOLT" -> {2}), and helpers that report the right
// SCPI error and return nullopt when a parameter is unusable.
class Call {
 public:
  Call(bool query, std::vector<Param>& params, std::vector<int>& suffixes, Status& st)
      : query(query), params_(params), suffixes_(suffixes), status_(st) {}

  const bool query;
  int suffix(size_t i) const { return i < suffixes_.size() ? suffixes_[i] : 1; }
  size_t count() const { return params_.size(); }
  const Param* param(size_t i) const { return i < params_.size() ? &params_[i] : nullptr; }

  // Accepts a number (with an optional unit suffix such as mV for unit "V")
  // or MIN/MAX/DEF. Out-of-range values report -222.
  std::optional<double> number(size_t i, std::string_view unit, double min, double max, double def);
  std::optional<bool> boolean(size_t i);  // ON/OFF/1/0
  std::optional<std::string> mnemonic(size_t i, std::initializer_list<std::string_view> choices);

  void result(double v);
  void result(long v);
  void result(int v) { result(static_cast<long>(v)); }
  void result(bool v) { result(static_cast<long>(v)); }
  void result_raw(std::string_view s);
  void result_string(std::string_view s);  // quoted
  void error(int code, std::string_view detail = {}) { status_.error(code, detail); failed_ = true; }

  bool failed() const { return failed_; }
  std::string& out() { return out_; }

 private:
  std::vector<Param>& params_;
  std::vector<int>& suffixes_;
  Status& status_;
  std::string out_;
  bool failed_ = false;
};

class Parser {
 public:
  using Handler = std::function<void(Call&)>;

  // Pattern syntax as in instrument manuals: "[:SOURce#]:VOLTage[:LEVel]?"
  // Upper-case letters are the short form, '#' accepts a numeric suffix,
  // [...] is optional and a trailing '?' registers the query form.
  // Common commands are written as-is: "*IDN?".
  void add(std::string_view pattern, Handler h, size_t max_params = 0);

  // Executes one program message (one line, no terminator). Returns the
  // response message: query results joined by ';' and ended with '\n', or
  // an empty string if nothing was queried.
  std::string execute(std::string_view line, Status& st) const;

  size_t size() const { return cmds_.size(); }

 private:
  struct Node {
    std::string longform;  // upper case
    size_t shortlen = 0;
    bool optional = false;
    bool suffix = false;
  };
  struct Command {
    std::vector<Node> nodes;
    bool query = false;
    bool common = false;
    size_t max_params = 0;
    Handler handler;
  };
  enum class Match { Ok, NoMatch, BadSuffix };
  Match match(const Command& c, const std::vector<std::string>& comps, std::vector<int>& suffixes) const;
  const Command* find(const std::vector<std::string>& comps, bool query, bool common,
                      std::vector<int>& suffixes, int& error) const;

  std::vector<Command> cmds_;
};

// Registers *CLS, *ESE, *ESE?, *ESR?, *OPC, *OPC?, *STB?, *TST?, *WAI and
// SYSTem:ERRor[:NEXT]?, SYSTem:ERRor:COUNt?, SYSTem:VERSion?.
void add_common_commands(Parser& p, Status& st);

}  // namespace scpi
