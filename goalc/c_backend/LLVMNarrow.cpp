/*!
 * @file LLVMNarrow.cpp
 * See LLVMNarrow.h. The pass reads the small, regular subset of LLVM IR that LLVMBackend.cpp
 * writes. Anything it doesn't recognize is treated conservatively: an unknown instruction's i64
 * result has no class, and an unknown use of an i64 value needs all 64 bits.
 */
#include "LLVMNarrow.h"

#include <cstdlib>
#include <unordered_map>

#include "fmt/format.h"

namespace goal2c {

namespace {

constexpr u8 kSZ = kNarrowS | kNarrowZ;

std::string strip_comment(const std::string& s) {
  auto p = s.find(" ;");
  return p == std::string::npos ? s : s.substr(0, p);
}

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(' ');
  if (a == std::string::npos) {
    return "";
  }
  size_t b = s.find_last_not_of(' ');
  return s.substr(a, b - a + 1);
}

//! "T V" -> {T, V}: the value is the last token.
std::pair<std::string, std::string> type_value(const std::string& s) {
  auto t = trim(s);
  auto p = t.rfind(' ');
  if (p == std::string::npos) {
    return {"", t};
  }
  return {trim(t.substr(0, p)), t.substr(p + 1)};
}

std::vector<std::string> split_commas(const std::string& s) {
  std::vector<std::string> out;
  size_t start = 0;
  int depth = 0;
  for (size_t i = 0; i < s.size(); i++) {
    char c = s[i];
    if (c == '<' || c == '(' || c == '[' || c == '{') {
      depth++;
    } else if (c == '>' || c == ')' || c == ']' || c == '}') {
      depth--;
    } else if (c == ',' && depth == 0) {
      out.push_back(trim(s.substr(start, i - start)));
      start = i + 1;
    }
  }
  out.push_back(trim(s.substr(start)));
  return out;
}

bool is_local(const std::string& v) {
  return !v.empty() && v[0] == '%';
}

//! %vN -> N, else -1.
int var_id(const std::string& v) {
  if (v.size() < 3 || v[0] != '%' || v[1] != 'v') {
    return -1;
  }
  for (size_t i = 2; i < v.size(); i++) {
    if (v[i] < '0' || v[i] > '9') {
      return -1;
    }
  }
  return std::atoi(v.c_str() + 2);
}

bool parse_int(const std::string& v, s64* out) {
  if (v == "zeroinitializer" || v == "false") {
    *out = 0;
    return true;
  }
  if (v == "true") {
    *out = 1;
    return true;
  }
  if (v.empty() || is_local(v) || v[0] == '@') {
    return false;
  }
  char* end = nullptr;
  long long x = std::strtoll(v.c_str(), &end, 10);
  if (!end || *end) {
    return false;
  }
  *out = x;
  return true;
}

u8 const_class(s64 c) {
  u8 r = 0;
  if (c >= INT32_MIN && c <= INT32_MAX) {
    r |= kNarrowS;
  }
  if (c >= 0 && c <= (s64)UINT32_MAX) {
    r |= kNarrowZ;
  }
  return r;
}

enum class Rule : u8 {
  ALL,     // needs all 64 bits
  NONE,    // needs only the low 32 bits (or fewer)
  RESULT,  // needs the upper bits if the instruction's result does
  VAR,     // needs the upper bits if the register it's stored to does
};

struct Use {
  std::string value;
  Rule rule;
  int var = -1;
};

struct Inst {
  std::string def;
  bool def_i64 = false;
  std::string op;
  int load_var = -1;           // %d = load i64, ptr %vN
  int store_var = -1;          // store i64 V, ptr %vN
  std::vector<std::string> a;  // operands, for the class of the result
  std::string from;            // casts: the source type
  s64 shift = -1;              // lshr/ashr/shl by a constant
  std::vector<Use> uses;
};

bool is_binop(const std::string& op) {
  return op == "add" || op == "sub" || op == "mul" || op == "and" || op == "or" || op == "xor" ||
         op == "shl" || op == "lshr" || op == "ashr";
}

bool is_cast(const std::string& op) {
  return op == "sext" || op == "zext" || op == "trunc" || op == "bitcast" || op == "ptrtoint" ||
         op == "inttoptr" || op == "sitofp" || op == "fptosi" || op == "uitofp" || op == "fptoui" ||
         op == "fpext" || op == "fptrunc";
}

//! Every local value named in text (for instructions the pass doesn't model).
std::vector<std::string> locals_in(const std::string& s) {
  std::vector<std::string> out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%') {
      size_t j = i + 1;
      while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_' || s[j] == '.')) {
        j++;
      }
      out.push_back(s.substr(i, j - i));
      i = j - 1;
    }
  }
  return out;
}

Inst parse(const std::string& raw) {
  Inst in;
  std::string s = strip_comment(raw);
  if (s.empty() || s[0] == ';' || s.back() == ':') {
    return in;  // comment or label
  }
  std::string rhs = s;
  auto eq = s.find(" = ");
  if (s[0] == '%' && eq != std::string::npos) {
    in.def = s.substr(0, eq);
    rhs = s.substr(eq + 3);
  }
  auto sp = rhs.find(' ');
  in.op = sp == std::string::npos ? rhs : rhs.substr(0, sp);
  std::string args = sp == std::string::npos ? "" : rhs.substr(sp + 1);
  auto all = [&]() {
    for (auto& v : locals_in(args)) {
      in.uses.push_back({v, Rule::ALL});
    }
  };

  if (in.op == "load") {
    // load T, ptr P[, align N]
    auto parts = split_commas(args);
    if (parts.size() >= 2 && parts[1].rfind("ptr ", 0) == 0) {
      std::string t = parts[0];
      std::string p = trim(parts[1].substr(4));
      in.def_i64 = t == "i64";
      int v = var_id(p);
      if (v >= 0 && in.def_i64) {
        in.load_var = v;
      } else if (is_local(p)) {
        in.uses.push_back({p, Rule::ALL});
      }
      return in;
    }
    all();
    return in;
  }
  if (in.op == "store") {
    // store T V, ptr P[, align N]
    auto parts = split_commas(args);
    if (parts.size() >= 2 && parts[1].rfind("ptr ", 0) == 0) {
      auto [t, v] = type_value(parts[0]);
      std::string p = trim(parts[1].substr(4));
      int var = var_id(p);
      if (var >= 0 && t == "i64") {
        in.store_var = var;
        in.a.push_back(v);
        if (is_local(v)) {
          in.uses.push_back({v, Rule::VAR, var});
        }
      } else {
        if (is_local(v)) {
          in.uses.push_back({v, Rule::ALL});
        }
        if (is_local(p) && var < 0) {
          in.uses.push_back({p, Rule::ALL});
        }
      }
      return in;
    }
    all();
    return in;
  }
  if (is_binop(in.op)) {
    // op T A, B
    auto parts = split_commas(args);
    if (parts.size() == 2) {
      auto [t, a] = type_value(parts[0]);
      std::string b = parts[1];
      in.def_i64 = t == "i64";
      in.a = {a, b};
      if (!in.def_i64) {
        all();
        return in;
      }
      s64 c;
      bool bc = parse_int(b, &c);
      if (bc && (in.op == "shl" || in.op == "lshr" || in.op == "ashr")) {
        in.shift = c & 63;
      }
      Rule ra = Rule::RESULT, rb = Rule::RESULT;
      if (in.op == "lshr" || in.op == "ashr") {
        // the low bits of the result come from above bit 31 unless the count is 0
        ra = in.shift == 0 ? Rule::RESULT : Rule::ALL;
        rb = Rule::NONE;  // goal2ll masks variable counts (and x, 63)
      } else if (in.op == "shl") {
        rb = Rule::NONE;
      } else if (in.op == "and") {
        // a mask that clears the upper bits doesn't need the other operand's
        s64 m;
        if (bc && c >= 0 && c <= (s64)UINT32_MAX) {
          ra = Rule::NONE;
        }
        if (parse_int(a, &m) && m >= 0 && m <= (s64)UINT32_MAX) {
          rb = Rule::NONE;
        }
      }
      if (is_local(a)) {
        in.uses.push_back({a, ra});
      }
      if (is_local(b)) {
        in.uses.push_back({b, rb});
      }
      return in;
    }
    all();
    return in;
  }
  if (is_cast(in.op)) {
    // op T1 X to T2
    auto to = args.rfind(" to ");
    if (to != std::string::npos) {
      auto [t1, x] = type_value(args.substr(0, to));
      std::string t2 = trim(args.substr(to + 4));
      in.from = t1;
      in.def_i64 = t2 == "i64";
      in.a = {x};
      if (is_local(x)) {
        // a truncation to 32 bits or fewer (or int to float, which goal2ll does from i32)
        bool low = in.op == "trunc" && t1 == "i64";
        in.uses.push_back({x, low ? Rule::NONE : Rule::ALL});
      }
      return in;
    }
    all();
    return in;
  }
  if (in.op == "select") {
    // select i1 C, T A, T B
    auto parts = split_commas(args);
    if (parts.size() == 3) {
      auto [tc, c] = type_value(parts[0]);
      auto [ta, a] = type_value(parts[1]);
      auto [tb, b] = type_value(parts[2]);
      in.def_i64 = ta == "i64";
      in.a = {a, b};
      if (is_local(c)) {
        in.uses.push_back({c, Rule::ALL});
      }
      Rule r = in.def_i64 ? Rule::RESULT : Rule::ALL;
      if (is_local(a)) {
        in.uses.push_back({a, r});
      }
      if (is_local(b)) {
        in.uses.push_back({b, r});
      }
      return in;
    }
    all();
    return in;
  }
  if (in.op == "getelementptr") {
    // getelementptr T, ptr P, IT I: a GOAL address (base + I)
    auto parts = split_commas(args);
    if (parts.size() == 3 && parts[1].rfind("ptr ", 0) == 0) {
      std::string p = trim(parts[1].substr(4));
      auto [it, i] = type_value(parts[2]);
      if (is_local(p)) {
        in.uses.push_back({p, Rule::ALL});
      }
      if (is_local(i)) {
        in.uses.push_back({i, Rule::ALL});
        in.a = {i};  // the rule for i is set by the caller (ptr32)
        in.from = "gep";
      }
      return in;
    }
    all();
    return in;
  }
  if (in.op == "call") {
    // call RT F(args): the result's type decides only whether it's an i64
    auto open = args.find('(');
    if (open != std::string::npos) {
      auto pre = args.substr(0, open);
      auto at = pre.find(" @");
      if (at == std::string::npos) {
        at = pre.find(" %");
      }
      if (at != std::string::npos) {
        in.def_i64 = trim(pre.substr(0, at)) == "i64";
      }
    }
    all();
    return in;
  }
  all();
  return in;
}

}  // namespace

std::map<int, u8> narrow_registers(NarrowInput& input, NarrowStats* stats) {
  auto& lines = *input.lines;
  std::vector<Inst> insts;
  insts.reserve(lines.size());
  for (auto& l : lines) {
    insts.push_back(parse(l));
    auto& in = insts.back();
    if (in.from == "gep" && input.ptr32) {
      // with 32-bit pointers, base + address wraps at 32 bits
      for (auto& u : in.uses) {
        if (u.value == in.a[0]) {
          u.rule = Rule::NONE;
        }
      }
    }
  }

  // registers whose address is taken stay as they are
  std::set<int> excluded;
  for (size_t i = 0; i < lines.size(); i++) {
    auto& in = insts[i];
    if (in.load_var >= 0 || in.store_var >= 0) {
      continue;
    }
    for (auto& v : locals_in(strip_comment(lines[i]))) {
      int id = var_id(v);
      if (id >= 0) {
        excluded.insert(id);
      }
    }
  }
  // a load or store of a register as another type
  for (size_t i = 0; i < lines.size(); i++) {
    auto s = strip_comment(lines[i]);
    if (insts[i].load_var >= 0 || insts[i].store_var >= 0) {
      continue;
    }
    if ((insts[i].op == "load" || insts[i].op == "store")) {
      for (auto& v : locals_in(s)) {
        int id = var_id(v);
        if (id >= 0) {
          excluded.insert(id);
        }
      }
    }
  }

  // forward: classes of i64 values and registers (greatest fixed point: registers start S|Z).
  // Registers in `pinned` have their assumed class instead.
  std::unordered_map<std::string, u8> cls;
  std::map<int, u8> var_cls;
  std::map<int, u8> pinned;
  auto value_class = [&](const std::string& v) -> u8 {
    s64 c;
    if (parse_int(v, &c)) {
      return const_class(c);
    }
    if (v == "poison" || v == "undef") {
      return kSZ;
    }
    // uintptr_t's maximum (stack addresses are masked with it): 2^32 - 1 with 32-bit pointers.
    // Only for query_classes, so the narrowing itself stays as it was validated.
    if (input.ptr32 && input.query_classes &&
        v == "ptrtoint (ptr inttoptr (i64 -1 to ptr) to i64)") {
      return kNarrowZ;
    }
    auto it = cls.find(v);
    return it == cls.end() ? 0 : it->second;
  };
  auto forward = [&]() {
    cls.clear();
    var_cls.clear();
    for (int v : input.candidates) {
      auto p = pinned.find(v);
      var_cls[v] = p != pinned.end() ? p->second : kSZ;
    }
    for (;;) {  // monotone, so it ends
      bool changed = false;
      for (auto& in : insts) {
        if (in.store_var >= 0) {
          auto it = var_cls.find(in.store_var);
          if (it != var_cls.end() && !pinned.count(in.store_var)) {
            u8 n = it->second & value_class(in.a[0]);
            if (n != it->second) {
              it->second = n;
              changed = true;
            }
          }
          continue;
        }
        if (in.def.empty() || !in.def_i64) {
          continue;
        }
        u8 r = 0;
        const auto& op = in.op;
        if (in.load_var >= 0) {
          auto it = var_cls.find(in.load_var);
          r = it == var_cls.end() || (input.taken_unknown && excluded.count(in.load_var))
                  ? 0
                  : it->second;
        } else if (op == "sext") {
          r = (in.from == "i1" || in.from == "i8" || in.from == "i16" || in.from == "i32")
                  ? kNarrowS
                  : 0;
        } else if (op == "zext") {
          if (in.from == "i1" || in.from == "i8" || in.from == "i16") {
            r = kSZ;
          } else if (in.from == "i32") {
            r = kNarrowZ;
          }
        } else if (op == "and" || op == "or" || op == "xor") {
          u8 a = value_class(in.a[0]), b = value_class(in.a[1]);
          if (op == "and") {
            r = ((a & b) & kNarrowS) | ((a | b) & kNarrowZ);
            // with a mask in [0, 2^31) the result is in it too
            s64 m;
            if ((parse_int(in.a[0], &m) || parse_int(in.a[1], &m)) && m >= 0 && m <= INT32_MAX) {
              r = kSZ;
            }
          } else {
            r = a & b;
          }
        } else if (op == "add" || op == "sub" || op == "shl") {
          s64 c;
          if (parse_int(in.a[1], &c) && c == 0) {
            r = value_class(in.a[0]);
          }
        } else if (op == "lshr") {
          u8 a = value_class(in.a[0]);
          if (in.shift == 0) {
            r = a;
          } else if (in.shift >= 33) {
            r = kSZ;
          } else if (in.shift == 32) {
            r = kNarrowZ;
          } else if (a & kNarrowZ) {
            r = in.shift > 0 ? kSZ : kNarrowZ;  // shift < 0: a variable count
          }
        } else if (op == "ashr") {
          u8 a = value_class(in.a[0]);
          if (in.shift == 0) {
            r = a;
          } else if (in.shift >= 32) {
            r = kNarrowS | (a & kNarrowZ);
          } else if (a & kNarrowZ) {
            r = in.shift > 0 ? kSZ : kNarrowZ;
          } else if (a & kNarrowS) {
            r = kNarrowS;
          }
        } else if (op == "select") {
          r = value_class(in.a[0]) & value_class(in.a[1]);
        }
        auto it = cls.find(in.def);
        if (it == cls.end() || it->second != r) {
          cls[in.def] = r;
          changed = true;
        }
      }
      if (!changed) {
        break;
      }
    }
  };
  forward();
  // backward: which i64 values need their upper 32 bits (least fixed point)
  std::unordered_map<std::string, bool> high;
  std::map<int, bool> var_high;
  for (;;) {  // monotone, so it ends
    bool changed = false;
    for (size_t k = insts.size(); k-- > 0;) {
      auto& in = insts[k];
      bool res_high = !in.def.empty() && high[in.def];
      if (in.load_var >= 0 && res_high && !var_high[in.load_var]) {
        var_high[in.load_var] = true;
        changed = true;
      }
      for (auto& u : in.uses) {
        bool h = false;
        switch (u.rule) {
          case Rule::ALL:
            h = true;
            break;
          case Rule::NONE:
            break;
          case Rule::RESULT:
            h = res_high;
            break;
          case Rule::VAR:
            h = var_high[u.var];
            break;
        }
        if (h && !high[u.value]) {
          high[u.value] = true;
          changed = true;
        }
      }
    }
    if (!changed) {
      break;
    }
  }

  std::set<int> by_type;
  if (!input.assumed.empty()) {
    // the assumption only for registers the values don't already prove
    for (auto& [v, c] : input.assumed) {
      if (c && input.candidates.count(v) && !excluded.count(v) && !var_cls[v] && var_high[v]) {
        pinned[v] = c;
        by_type.insert(v);
      }
    }
    if (!pinned.empty()) {
      forward();
    }
  }

  if (input.query_classes) {
    input.query_classes->clear();
    for (auto& v : input.query) {
      input.query_classes->push_back(value_class(v));
    }
  }

  std::map<int, u8> result;
  NarrowStats st;
  for (int v : input.candidates) {
    if (excluded.count(v)) {
      continue;
    }
    st.candidates++;
    u8 c = var_cls[v];
    if (by_type.count(v)) {
      // assumed: read as zero-extended when the type allows it (pointers), as goalc loads them
      result[v] = (c & kNarrowZ) ? kNarrowZ : kNarrowS;
      st.by_type++;
    } else if (c & kNarrowS) {
      result[v] = kNarrowS;
      st.by_value++;
    } else if (c & kNarrowZ) {
      result[v] = kNarrowZ;
      st.by_value++;
    } else if (!var_high[v]) {
      result[v] = kNarrowS;
      st.by_use++;
    }
  }
  if (stats) {
    *stats = st;
  }

  // rewrite the loads and stores of narrowed registers
  std::vector<std::string> out;
  out.reserve(lines.size() + 16);
  int n = 0;
  for (size_t i = 0; i < lines.size(); i++) {
    auto& in = insts[i];
    if (in.load_var >= 0 && result.count(in.load_var)) {
      auto narrow = fmt::format("{}.n", in.def);
      out.push_back(fmt::format("{} = load i32, ptr %v{}", narrow, in.load_var));
      out.push_back(fmt::format("{} = {} i32 {} to i64", in.def,
                                result[in.load_var] == kNarrowS ? "sext" : "zext", narrow));
    } else if (in.store_var >= 0 && result.count(in.store_var)) {
      const auto& v = in.a[0];
      s64 c;
      if (parse_int(v, &c)) {
        out.push_back(fmt::format("store i32 {}, ptr %v{}", (s32)(u32)(u64)c, in.store_var));
      } else {
        auto t = fmt::format("%n{}", n++);
        out.push_back(fmt::format("{} = trunc i64 {} to i32", t, v));
        out.push_back(fmt::format("store i32 {}, ptr %v{}", t, in.store_var));
      }
    } else {
      out.push_back(lines[i]);
    }
  }
  lines = std::move(out);
  return result;
}

}  // namespace goal2c
