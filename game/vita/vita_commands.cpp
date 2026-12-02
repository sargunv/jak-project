/*!
 * @file vita_commands.cpp
 * The Vita runtime's command channel (decision 4 of the plan): the Vita can't compile REPL forms,
 * so instead of code the listener takes commands. They come from a file on the memory card, so a
 * test (or a person over FTP) can drive the game in Vita3K or on a Vita without a network:
 *
 *   ux0:data/opengoal/cmd/in.txt   commands, one per line; picked up between kernel dispatches,
 *                                  then the file is deleted
 *   ux0:data/opengoal/cmd/out.txt  one result line per command, appended
 *
 * Commands:
 *   call <function symbol> [arg...]  call a GOAL function with up to 8 constant arguments
 *   method <object> <id> [arg...]    call method <id> of a basic (the object is the first argument)
 *   get <symbol>                     a global's value
 *   set <symbol> <value>             set a global
 *   ps                               the process tree: name, pid, status, state
 *   level                            the level the player is in, and the player's state
 *   start <continue point>           (start 'play (get-continue-by-name *game-info* "<point>")),
 *                                    or "busy" while a level loads
 *   pad <buttons> [lx ly [rx ry]] [for <n>]
 *                                    hold buttons ("x+square", "-" for none) and sticks (0-255,
 *                                    128 centered, y 0 up) on pad 0 for n pad reads (one a
 *                                    frame; without "for", until "pad off"), over the controls
 *   pad off                          back to the Vita's controls
 *   ctrl <buttons> [lx ly [rx ry]] [touch x y]... [for <n>]
 *                                    replace the Vita's controls instead, before their mapping to
 *                                    the PS2 pad: SceCtrl buttons ("cross+ltrigger", "-", or
 *                                    #x bits), sticks, and rear touchpad touches (panel
 * coordinates) padread                          pad 0 as the game last read it (PS2 buttons and
 * sticks) pos                              the player's position (meters) and state track <n>
 * record the player's height and states for n frames walk <x> <z> [r] [buttons n [again]] [from d]
 * [max f] steer the player toward (x, z) (meters) with the left stick, every frame, until within r
 * meters (default 1), for at most f frames (default 600); buttons are held for the first n frames
 * ("x 12": a jump on the way; "again": once more for n frames when he stops rising, a double jump,
 * which the game takes only near the top of the jump), or from when he's within d meters of the
 * point (a running jump). The stick comes from the direction to the target, turned into the
 * camera's frame as the player's code turns it back (read-pad) walk off stop steering walked the
 * walk's state: walking, arrived, stuck (moved under 0.3 m in a second) or timeout, with the
 * distance left tracked                          what track recorded: frames, lowest and highest y,
 * states frames                           kernel dispatches (game frames) since boot levels each
 * level slot's name, status, display? and all-visible? where <process name>             the first
 * process of that name or type ("name*": a name starting with it): its type, position (meters, for
 * a process-drawable) and state cells                            power cells and precursor orbs
 * collected peek <object> <offset> [n]       n words (default 4, up to 16) of an object at a
 * field's offset (all-types.gc's :offset-assert), as floats and hex; the object is a process's name
 * or type, or a value poke <object> <offset> <word>... write words there (an integer, a value as
 * below, or a float written 1.5f)
 *
 * Jak 2 and 3 have all of them but `levels` and `cells` (their kboot.cpp polls too).
 *
 * Values: integers (decimal or #x hex), 'symbol (its address), "string" (a new GOAL string),
 * #t, #f, a bare symbol name (its value), and $ for the previous command's result.
 * Results: "ok <hex>" plus the value's type and, for strings and symbols, their text.
 */

#include "vita_commands.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "common/log/log.h"
#include "common/symbols.h"

#include "game/kernel/common/kscheme.h"
#include "game/kernel/jak1/kscheme.h"
#include "game/kernel/jak2/kscheme.h"
#include "game/kernel/jak3/kscheme.h"
#include "game/runtime.h"
#include "game/vita/vita_input.h"
#include "game/vita/vita_kernel.h"
#include "game/vita/vita_platform.h"

#include "fmt/format.h"

namespace vita_commands {
namespace {

u64 g_last = 0;
int g_poll = 0;
int g_busy = 0;  // frames left of polling every frame
// kernel dispatches (frames) since boot; status() reads it from the heartbeat thread
std::atomic<u64> g_dispatches{0};

u8* host(u32 a) {
  return g_ee_main_mem + a;
}

//! What differs between the games here: field offsets (as in the types' definitions, the type
//! tag at 0), method ids, and symbols (a Jak 2 symbol's value is the word before its address).
struct Game {
  bool jak2;  // Jak 2 or Jak 3: symbols as Jak 2's
  bool jak3;
  int sym_value_off;
  u32 fix_true;
  u32 tree_brother, tree_child;  // process-tree
  u32 proc_status, proc_pid, proc_state;
  u32 pd_root;           // process-drawable's root (trsqv)
  int continue_by_name;  // game-info's get-continue-by-name
  int target_inside;     // level-group's level-get-target-inside
};
constexpr Game kJak1 = {false, false, 0, jak1_symbols::FIX_SYM_TRUE, 16, 20, 36, 40, 56,
                        112,   18,    17};
constexpr Game kJak2 = {true, false, -1, jak2_symbols::FIX_SYM_TRUE, 20, 24, 40, 44, 64,
                        128,  20,    20};
constexpr Game kJak3 = {true, true, -1, jak3_symbols::FIX_SYM_TRUE, 20, 24, 40, 44, 64,
                        128,  19,   20};
const Game& game() {
  return g_game_version == GameVersion::Jak3   ? kJak3
         : g_game_version == GameVersion::Jak2 ? kJak2
                                               : kJak1;
}

u32 sym_value(u32 sym) {
  return *(u32*)host(sym + game().sym_value_off);
}

u32& sym_value_ref(u32 sym) {
  return *(u32*)host(sym + game().sym_value_off);
}

//! A symbol by name (interned: find_symbol_from_c doesn't find them all on the Vita yet).
Ptr<u32> symbol(const std::string& name) {
  if (game().jak3) {
    return Ptr<u32>(jak3::intern_from_c(-1, 0, name.c_str()).offset);
  }
  if (game().jak2) {
    return Ptr<u32>(jak2::intern_from_c(name.c_str()).offset);
  }
  return Ptr<u32>(jak1::intern_from_c(name.c_str()).offset);
}

std::string symbol_name(u32 sym) {
  if (game().jak3) {
    s64 d = (s64)sym - (s64)s7.offset;
    if (d <= -0x8000 || d >= 0x8000 || (d & 3) != 0) {
      return "";
    }
    auto str = jak3::sym_to_string(Ptr<Symbol4<u32>>(sym));
    return str.offset ? str->data() : "";
  }
  if (game().jak2) {
    // the same for Jak 2 (a word that only looked like a basic's type had a garbage name pointer:
    // `get *progress-process*`, a ppointer, read a "name" outside the Vita's memory). The name's
    // string is at the word SYM_TO_STRING_OFFSET from the symbol, in the symbol table.
    s64 d = (s64)sym - (s64)s7.offset;
    if (d <= -0x8000 || d >= 0x8000 || (d & 3) != 0) {  // as is_jak2_symbol
      return "";
    }
    u32 str = *(u32*)host(sym + jak2::SYM_TO_STRING_OFFSET);
    if (str < 0x100000 || str >= EE_MAIN_MEM_SIZE - 0x100) {
      return "";
    }
    return jak2::symbol_name_cstr(*Ptr<Symbol4<u32>>(sym));
  }
  // a word that isn't a symbol (peek of a value that only looked like a basic) has no name, where
  // the name's Ptr would assert
  s64 d = (s64)sym - (s64)s7.offset;
  if (d <= -(s64)jak1::GOAL_MAX_SYMBOLS * 4 || d >= (s64)jak1::GOAL_MAX_SYMBOLS * 4 || (d & 7)) {
    return "";
  }
  auto str = jak1::info(Ptr<jak1::Symbol>(sym))->str;
  if (str.offset < 0x100000 || str.offset >= EE_MAIN_MEM_SIZE) {
    return "";
  }
  return str->data();
}

//! A Jak 2 symbol isn't a basic: it's a word of the symbol table around s7.
bool is_jak2_symbol(u64 v) {
  s64 d = (s64)v - (s64)s7.offset;
  return game().jak2 && v <= 0xffffffffull && d > -0x8000 && d < 0x8000 && (d & 3) == 0;
}

u64 make_string(const std::string& str) {
  if (game().jak3) {
    return jak3::make_string_from_c(str.c_str());
  }
  return game().jak2 ? jak2::make_string_from_c(str.c_str())
                     : jak1::make_string_from_c(str.c_str());
}

//! A value's type name for the checks below: a basic's, or "symbol" for a Jak 2 symbol.
std::string type_name(u64 v);
std::string kind(u64 v) {
  return is_jak2_symbol(v) ? "symbol" : type_name(v);
}

//! A basic's type name, or "" if v doesn't look like a basic.
std::string type_name(u64 v) {
  u32 a = (u32)v;
  if (v > 0xffffffffull || (a & 7) != 4 || a < 0x100000 || a >= EE_MAIN_MEM_SIZE) {
    return "";
  }
  u32 type = *(u32*)host(a - 4);
  if (type < 0x100000 || type >= EE_MAIN_MEM_SIZE || (type & 7) != 4) {
    return "";
  }
  u32 tsym = *(u32*)host(type);  // the type's symbol (Type::symbol)
  if (tsym < 0x100000 || tsym >= EE_MAIN_MEM_SIZE) {
    return "";
  }
  return symbol_name(tsym);
}

std::string describe(u64 v) {
  std::string out = fmt::format("#x{:x}", v);
  if (v == (u64)s7.offset) {
    return out + " #f";
  }
  if (v == (u64)(s7.offset + game().fix_true)) {
    return out + " #t";
  }
  auto t = kind(v);
  if (!t.empty()) {
    out += " " + t;
    if (t == "string") {
      out += fmt::format(" \"{}\"", (const char*)host((u32)v + 4));
    } else if (t == "symbol") {
      out += " " + symbol_name((u32)v);
    }
  } else {
    out += fmt::format(" ({})", (s64)v);
  }
  return out;
}

std::vector<std::string> split(const std::string& line) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && line[i] == ' ') {
      i++;
    }
    if (i >= line.size()) {
      break;
    }
    if (line[i] == '"') {
      size_t j = line.find('"', i + 1);
      if (j == std::string::npos) {
        j = line.size();
      }
      out.push_back(line.substr(i, j - i + 1));
      i = j + 1;
    } else {
      size_t j = line.find(' ', i);
      if (j == std::string::npos) {
        j = line.size();
      }
      out.push_back(line.substr(i, j - i));
      i = j;
    }
  }
  return out;
}

bool parse_value(const std::string& s, u64* out, std::string* err) {
  if (s == "$") {
    *out = g_last;
  } else if (s == "#t") {
    *out = s7.offset + game().fix_true;
  } else if (s == "#f") {
    *out = s7.offset;
  } else if (s.size() >= 2 && s[0] == '"') {
    std::string str = s.substr(1, s.size() - (s.back() == '"' ? 2 : 1));
    *out = make_string(str);
  } else if (s.size() >= 2 && s[0] == '\'') {
    *out = symbol(s.substr(1)).offset;
  } else if (s.rfind("#x", 0) == 0) {
    *out = std::stoull(s.substr(2), nullptr, 16);
  } else if ((s[0] >= '0' && s[0] <= '9') || (s[0] == '-' && s.size() > 1)) {
    *out = (u64)std::stoll(s);
  } else {
    auto sym = symbol(s);
    if (!sym.offset) {
      *err = "unknown symbol " + s;
      return false;
    }
    *out = sym_value(sym.offset);
  }
  return true;
}

u64 call(u32 fn, const std::vector<u64>& args) {
  u64 a[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  for (size_t i = 0; i < args.size() && i < 8; i++) {
    a[i] = args[i];
  }
  return vita_kernel::call_goal8_on_goal_stack(fn, a, s7.offset);
}

//! The function of method `id` of the basic obj's type (both games' types: methods from 16).
u32 method_of(u64 obj, int id) {
  u32 type = *(u32*)host((u32)obj - 4);
  return *(u32*)host(type + 16 + 4 * (u32)id);
}

void process_tree(u32 node, int depth, std::string* out) {
  while (node) {
    u32 basic = node;
    std::string t = type_name(basic);
    std::string name = describe(*(u32*)host(basic + 4 - 4));  // name, offset 4
    std::string line(depth * 2, ' ');
    line += fmt::format("{} {}", t, name);
    if (t != "process-tree" && t != "dead-pool" && t != "dead-pool-heap") {
      u32 pid = *(u32*)host(basic + game().proc_pid - 4);
      u32 status = *(u32*)host(basic + game().proc_status - 4);
      u32 state = *(u32*)host(basic + game().proc_state - 4);
      line += fmt::format(" pid {} status {}", pid,
                          kind(status) == "symbol" ? symbol_name(status) : "?");
      if (state && state != (u32)s7.offset) {
        line += " state " + describe(*(u32*)host(state + 4 - 4)).substr(0);
      }
    }
    *out += line + "\n";
    // (pointer process-tree), #f when there's none
    auto deref = [](u32 p) { return p && p != (u32)s7.offset ? *(u32*)host(p) : 0u; };
    u32 child = deref(*(u32*)host(basic + game().tree_child - 4));
    if (child && child != (u32)s7.offset) {
      process_tree(child, depth + 1, out);
    }
    node = deref(*(u32*)host(basic + game().tree_brother - 4));
    if (node == (u32)s7.offset || out->size() > (1 << 20)) {
      break;
    }
  }
}

//! The first process named `name` under node (with a trailing '*', whose name starts with the
//! rest), 0 if none.
u32 find_process(u32 node, const std::string& name, int depth = 0) {
  auto deref = [](u32 p) { return p && p != (u32)s7.offset ? *(u32*)host(p) : 0u; };
  const bool prefix = !name.empty() && name.back() == '*';
  const std::string want = prefix ? name.substr(0, name.size() - 1) : name;
  for (int n = 0; node && n < 100000; n++) {
    u32 str = *(u32*)host(node + 4 - 4);  // name
    if (type_name(str) == "string") {
      std::string have((const char*)host(str + 4));
      if (prefix ? have.rfind(want, 0) == 0 : have == want) {
        return node;
      }
    }
    if (!prefix && type_name(node) == want) {  // or a process of that type
      return node;
    }
    u32 child = deref(*(u32*)host(node + game().tree_child - 4));
    if (child && depth < 64) {
      if (u32 found = find_process(child, name, depth + 1)) {
        return found;
      }
    }
    node = deref(*(u32*)host(node + game().tree_brother - 4));
    if (node == (u32)s7.offset) {
      break;
    }
  }
  return 0;
}

//! The player's position in meters and the name of its state, false without a player.
bool target_pos(float trans[3], std::string* state) {
  u32 t = sym_value(symbol("*target*").offset);
  if (type_name(t) != "target") {
    return false;
  }
  u32 root = *(u32*)host(t + game().pd_root - 4);  // process-drawable root (trsqv)
  if (type_name(root).empty()) {
    return false;
  }
  memcpy(trans, host(root + 16 - 4), 3 * sizeof(float));  // trs trans
  for (int i = 0; i < 3; i++) {
    trans[i] /= 4096.f;
  }
  u32 st = *(u32*)host(t + game().proc_state - 4);
  *state = "#f";
  if (st && st != (u32)s7.offset) {
    u32 name = *(u32*)host(st + 4 - 4);
    *state = kind(name) == "symbol" ? symbol_name(name) : describe(name);
  }
  return true;
}

//! `track`: the player's height and states, every frame for a while
struct Track {
  int left = 0;
  int frames = 0;
  float min_y = 0, max_y = 0;
  std::vector<std::string> states;  // in order, each once
};
Track g_track;

void track_frame() {
  float trans[3];
  std::string state;
  if (!target_pos(trans, &state)) {
    return;
  }
  if (g_track.frames++ == 0) {
    g_track.min_y = g_track.max_y = trans[1];
  }
  g_track.min_y = std::min(g_track.min_y, trans[1]);
  g_track.max_y = std::max(g_track.max_y, trans[1]);
  if (std::find(g_track.states.begin(), g_track.states.end(), state) == g_track.states.end()) {
    g_track.states.push_back(state);
  }
}

//! `walk`: steer toward a point with the left stick, every frame
struct Walk {
  bool active = false;
  float x = 0, z = 0, radius = 1;
  u16 buttons = 0;
  int button_frames = 0, frames = 0, max_frames = 600;
  bool again = false;    // press the buttons a second time (a double jump)
  float from = 0;        // the buttons start within this distance of the point (0: at once)
  int button_start = 0;  // the frame they started (-1: not yet)
  int again_start = -1;  // the frame of the second press (-1: not yet)
  float last_y = 0;
  float last_x = 0, last_z = 0, dist = 0;
  int still = 0;
  std::string result = "idle";
};
Walk g_walk;

//! The matrix the player's code turns the stick's direction into the world with
//! (matrix-local->world: *math-camera*'s inv-camera-rot-smooth, all-types.gc), its rows 0 and 2.
bool camera_axes(float row0[3], float row2[3]) {
  u32 mc = sym_value(symbol("*math-camera*").offset);
  if (type_name(mc) != "math-camera") {
    return false;
  }
  const float* m = (const float*)host(mc + 496 - 4);
  for (int i = 0; i < 3; i++) {
    row0[i] = m[i];
    row2[i] = m[8 + i];
  }
  return true;
}

void walk_frame() {
  float trans[3], right[3], fwd[3];
  std::string state;
  if (!target_pos(trans, &state) || !camera_axes(right, fwd)) {
    return;
  }
  float dx = g_walk.x - trans[0], dz = g_walk.z - trans[2];
  g_walk.dist = std::sqrt(dx * dx + dz * dz);
  // circling the point (he turns wider than the radius at speed): after two seconds the radius
  // grows a centimeter a frame
  float radius = g_walk.radius + std::max(0, g_walk.frames - 120) * 0.01f;
  if (g_walk.dist < radius) {
    g_walk.active = false;
    g_walk.result = "arrived";
    vita_input::inject(0, 128, 128, 128, 128, 1);
    return;
  }
  if (g_walk.frames >= g_walk.max_frames) {
    g_walk.active = false;
    g_walk.result = "timeout";
    vita_input::inject(0, 128, 128, 128, 128, 1);
    return;
  }
  // a second without 0.3 m of progress: stuck (the caller decides what to do)
  if (g_walk.frames % 60 == 0) {
    float mx = trans[0] - g_walk.last_x, mz = trans[2] - g_walk.last_z;
    if (g_walk.frames > 0 && mx * mx + mz * mz < 0.09f) {
      g_walk.active = false;
      g_walk.result = "stuck";
      vita_input::inject(0, 128, 128, 128, 128, 1);
      return;
    }
    g_walk.last_x = trans[0];
    g_walk.last_z = trans[2];
  }
  // read-pad (logic-target.gc): stick direction (sin, 0, cos) of atan(-sx, sy), times the matrix,
  // so the world direction is -sx * row 0 + sy * row 2; solved for (sx, sy) in the ground plane
  float a = -right[0], b = fwd[0], c = -right[2], e = fwd[2];
  float det = a * e - b * c;
  if (std::fabs(det) < 1e-6f) {
    return;
  }
  float sx = (e * dx - b * dz) / det;
  float sy = (a * dz - c * dx) / det;
  float n = std::max(std::sqrt(sx * sx + sy * sy), 1e-6f);
  // slower near the point, so he doesn't run past or around it
  float mag = g_walk.dist < 1.0f + radius ? 0.4f : g_walk.dist < 3.0f + radius ? 0.7f : 1.0f;
  int lx = std::clamp((int)std::lround(128 + 127 * mag * sx / n), 0, 255);
  int ly = std::clamp((int)std::lround(127 - 127 * mag * sy / n), 0, 255);
  // the buttons for their first frames, and again a little later for a double jump
  if (g_walk.button_start < 0 && g_walk.dist <= g_walk.from) {
    g_walk.button_start = g_walk.frames;
  }
  // the double jump (target-jump in target.gc) wants x pressed once he rises slower than 3 m/s:
  // pressed again when he rose under 4 cm since the last frame, a frame or more after the first
  const int f = g_walk.frames - g_walk.button_start;
  if (g_walk.button_start >= 0 && g_walk.again && g_walk.again_start < 0 &&
      f > g_walk.button_frames && f < g_walk.button_frames + 90 &&
      trans[1] - g_walk.last_y < 0.04f) {
    g_walk.again_start = f;
  }
  g_walk.last_y = trans[1];
  const bool first = g_walk.button_start >= 0 && f < g_walk.button_frames;
  const bool second = g_walk.again_start >= 0 && f < g_walk.again_start + g_walk.button_frames;
  u16 held = first || second ? g_walk.buttons : 0;
  vita_input::inject(held, lx, ly, 128, 128, 2);
  g_walk.frames++;
}

std::string run(const std::string& line) {
  auto words = split(line);
  if (words.empty()) {
    return "";
  }
  std::string err;
  const auto& cmd = words[0];
  if (cmd == "call" && words.size() >= 2) {
    auto sym = symbol(words[1]);
    if (!sym_value(sym.offset)) {
      return "error " + words[1] + " isn't defined";
    }
    std::vector<u64> args;
    for (size_t i = 2; i < words.size(); i++) {
      u64 v;
      if (!parse_value(words[i], &v, &err)) {
        return "error " + err;
      }
      args.push_back(v);
    }
    g_last = call(sym_value(sym.offset), args);
    return "ok " + describe(g_last);
  }
  if (cmd == "method" && words.size() >= 3) {
    u64 obj;
    if (!parse_value(words[1], &obj, &err)) {
      return "error " + err;
    }
    if (type_name(obj).empty()) {
      return "error " + words[1] + " isn't a basic";
    }
    std::vector<u64> args = {obj};
    for (size_t i = 3; i < words.size(); i++) {
      u64 v;
      if (!parse_value(words[i], &v, &err)) {
        return "error " + err;
      }
      args.push_back(v);
    }
    g_last = call(method_of(obj, std::stoi(words[2])), args);
    return "ok " + describe(g_last);
  }
  if (cmd == "get" && words.size() == 2) {
    auto sym = symbol(words[1]);
    if (!sym.offset) {
      return "error unknown symbol " + words[1];
    }
    g_last = sym_value(sym.offset);
    return "ok " + describe(g_last);
  }
  if (cmd == "set" && words.size() == 3) {
    u64 v;
    if (!parse_value(words[2], &v, &err)) {
      return "error " + err;
    }
    sym_value_ref(symbol(words[1]).offset) = (u32)v;
    g_last = v;
    return "ok " + describe(v);
  }
  if (cmd == "ps") {
    auto sym = symbol("*active-pool*");
    if (!sym_value(sym.offset)) {
      return "error no *active-pool*";
    }
    std::string out;
    process_tree(sym_value(sym.offset), 0, &out);
    return "ok\n" + out;
  }
  if (cmd == "level") {
    auto target = symbol("*target*");
    auto lev = symbol("*level*");
    if (type_name(sym_value(lev.offset)) != "level-group") {
      return "error the game isn't up";
    }
    u64 l = call(method_of(sym_value(lev.offset), game().target_inside), {sym_value(lev.offset)});
    std::string level = "#f";
    if (type_name(l) == "level") {
      level = describe(*(u32*)host((u32)l + 4 - 4));  // level name, offset 4
    }
    u32 t = sym_value(target.offset);
    std::string state = "#f";
    if (type_name(t) == "target") {
      u32 s = *(u32*)host(t + game().proc_state - 4);  // process state
      if (s && s != (u32)s7.offset) {
        state = describe(*(u32*)host(s + 4 - 4));
      }
    }
    return "ok level " + level + " target-state " + state;
  }
  if (cmd == "start" && words.size() == 2) {
    auto start = symbol("start");
    auto info = symbol("*game-info*");
    if (!sym_value(start.offset) || type_name(sym_value(info.offset)) != "game-info") {
      return "error the game isn't up";
    }
    // Not while a level loads (loading-level is that level's heap until its login is done): the
    // title screen loads village1 after it starts, and a start then kills the title level in the
    // middle of that load, after which the next level overruns the title's old heap
    // (docs/vita/ROADMAP.md). A menu never starts play then.
    if (sym_value(symbol("loading-level").offset) != sym_value(symbol("global").offset)) {
      return "busy a level is loading, try again";
    }
    u64 point = call(method_of(sym_value(info.offset), game().continue_by_name),
                     {sym_value(info.offset), make_string(words[1])});
    if (point == (u64)s7.offset) {
      return "error no continue point " + words[1];
    }
    g_last = call(sym_value(start.offset), {(u64)symbol("play").offset, point});
    return "ok " + describe(g_last);
  }
  if (cmd == "pad" && words.size() == 2 && words[1] == "off") {
    vita_input::release();
    return "ok pad off";
  }
  if (cmd == "walk" && words.size() == 2 && words[1] == "off") {
    g_walk.active = false;
    g_walk.result = "off";
    vita_input::inject(0, 128, 128, 128, 128, 1);
    return "ok walk off";
  }
  if (cmd == "walk" && words.size() >= 3) {
    Walk w;
    w.x = std::stof(words[1]);
    w.z = std::stof(words[2]);
    size_t i = 3;
    if (i < words.size() && words[i] != "max" && words[i] != "from" &&
        !vita_input::parse_buttons(words[i], &w.buttons)) {
      w.radius = std::stof(words[i++]);
    }
    while (i < words.size()) {
      if (words[i] == "again") {
        w.again = true;
        i++;
      } else if (words[i] == "max" && i + 1 < words.size()) {
        w.max_frames = std::stoi(words[i + 1]);
        i += 2;
      } else if (words[i] == "from" && i + 1 < words.size()) {
        w.from = std::stof(words[i + 1]);
        w.button_start = -1;
        i += 2;
      } else if (vita_input::parse_buttons(words[i], &w.buttons) && i + 1 < words.size()) {
        w.button_frames = std::stoi(words[i + 1]);
        i += 2;
      } else {
        return "error walk <x> <z> [r] [buttons n [again]] [from d] [max f]";
      }
    }
    float trans[3];
    std::string state;
    if (!target_pos(trans, &state)) {
      return "error no target";
    }
    w.last_x = trans[0];
    w.last_y = trans[1];
    w.last_z = trans[2];
    w.active = true;
    w.result = "walking";
    g_walk = w;
    return fmt::format("ok walk to {:.2f} {:.2f} within {:.2f}", w.x, w.z, w.radius);
  }
  if (cmd == "walked") {
    float trans[3] = {0, 0, 0};
    std::string state = "#f";
    target_pos(trans, &state);
    return fmt::format("ok walked {} dist {:.2f} frames {} at {:.3f} {:.3f} {:.3f} target-state {}",
                       g_walk.active ? "walking" : g_walk.result, g_walk.dist, g_walk.frames,
                       trans[0], trans[1], trans[2], state);
  }
  if (cmd == "pad" && words.size() >= 2) {
    u16 buttons;
    if (!vita_input::parse_buttons(words[1], &buttons)) {
      return "error unknown button in " + words[1];
    }
    int frames = -1;
    std::vector<int> sticks;
    for (size_t i = 2; i < words.size(); i++) {
      if (words[i] == "for" && i + 1 < words.size()) {
        frames = std::stoi(words[++i]);
      } else {
        sticks.push_back(std::stoi(words[i]));
      }
    }
    if (sticks.size() != 0 && sticks.size() != 2 && sticks.size() != 4) {
      return "error pad takes 0, 2 or 4 stick values";
    }
    while (sticks.size() < 4) {
      sticks.push_back(128);
    }
    vita_input::inject(buttons, sticks[0], sticks[1], sticks[2], sticks[3], frames);
    return "ok pad " + vita_input::describe();
  }
  if (cmd == "ctrl" && words.size() >= 2) {
    static const char* names[16] = {"select",   "l3",     "r3",       "start",    "up", "right",
                                    "down",     "left",   "ltrigger", "rtrigger", "l1", "r1",
                                    "triangle", "circle", "cross",    "square"};
    vita_input::Controls c;
    c.buttons = 0;
    if (words[1].rfind("#x", 0) == 0) {
      c.buttons = (u32)std::stoul(words[1].substr(2), nullptr, 16);
    } else if (words[1] != "-") {
      size_t pos = 0;
      while (pos <= words[1].size()) {
        size_t end = std::min(words[1].find('+', pos), words[1].size());
        auto name = words[1].substr(pos, end - pos);
        auto it = std::find(std::begin(names), std::end(names), name);
        if (it == std::end(names)) {
          return "error unknown button " + name;
        }
        c.buttons |= 1u << (it - std::begin(names));
        pos = end + 1;
      }
    }
    int frames = -1;
    std::vector<int> sticks;
    for (size_t i = 2; i < words.size(); i++) {
      if (words[i] == "for" && i + 1 < words.size()) {
        frames = std::stoi(words[++i]);
      } else if (words[i] == "touch" && i + 2 < words.size()) {
        c.touches.push_back({std::stoi(words[i + 1]), std::stoi(words[i + 2])});
        i += 2;
      } else {
        sticks.push_back(std::stoi(words[i]));
      }
    }
    if (sticks.size() != 0 && sticks.size() != 2 && sticks.size() != 4) {
      return "error ctrl takes 0, 2 or 4 stick values";
    }
    while (sticks.size() < 4) {
      sticks.push_back(128);
    }
    c.lx = sticks[0];
    c.ly = sticks[1];
    c.rx = sticks[2];
    c.ry = sticks[3];
    vita_input::inject_controls(c, frames);
    return "ok ctrl " + vita_input::describe();
  }
  if (cmd == "padread") {
    return "ok padread " + vita_input::last_read();
  }
  if (cmd == "levels" && !game().jak2) {
    u32 lg = sym_value(symbol("*level*").offset);
    if (type_name(lg) != "level-group") {
      return "error the game isn't up";
    }
    auto sym_text = [&](u32 v) { return type_name(v) == "symbol" ? symbol_name(v) : describe(v); };
    std::string out = fmt::format("ok vis? {}", sym_text(*(u32*)host(lg + 24 - 4)));
    for (int i = 0; i < 3; i++) {
      u32 lev = lg + 96 + i * 2608;  // level-group's inline levels, #xa30 bytes each
      out +=
          fmt::format("\n{} status {} display? {} all-visible? {}",
                      sym_text(*(u32*)host(lev + 4 - 4)), sym_text(*(u32*)host(lev + 20 - 4)),
                      sym_text(*(u32*)host(lev + 376 - 4)), sym_text(*(u32*)host(lev + 396 - 4)));
    }
    return out;
  }
  if (cmd == "frames") {
    return fmt::format("ok frames {}", g_dispatches.load());
  }
  if (cmd == "pos") {
    float trans[3];
    std::string state;
    if (!target_pos(trans, &state)) {
      return "error no target";
    }
    return fmt::format("ok pos {:.3f} {:.3f} {:.3f} target-state {}", trans[0], trans[1], trans[2],
                       state);
  }
  if (cmd == "peek" && words.size() >= 3) {
    // an object's field the other commands don't show: by process name or type, else by value
    // (a bare name is also a symbol, whose value would be the type, so processes come first)
    u32 base = find_process(sym_value(symbol("*active-pool*").offset), words[1]);
    u64 v = 0;
    std::string ignored;
    if (!base && parse_value(words[1], &v, &ignored) && !type_name(v).empty()) {
      base = (u32)v;
    }
    if (!base) {
      return "error no object " + words[1];
    }
    u32 offset = (u32)std::stoul(words[2], nullptr, 0);
    int n = words.size() > 3 ? std::clamp(std::stoi(words[3]), 1, 16) : 4;
    u32 addr = base + offset - 4;  // offsets count from the basic's type word
    if (addr < 0x100000 || addr + 4 * n > EE_MAIN_MEM_SIZE) {
      return "error address out of GOAL memory";
    }
    std::string floats, hex;
    for (int i = 0; i < n; i++) {
      u32 w = *(u32*)host(addr + 4 * i);
      float f;
      std::memcpy(&f, &w, 4);
      floats += fmt::format(" {:g}", f);
      hex += fmt::format(" #x{:x}", w);
    }
    return fmt::format("ok peek #x{:x} floats{} words{}", addr, floats, hex);
  }
  if (cmd == "poke" && words.size() >= 4) {
    // peek's counterpart: writes words at a field's offset ("1.5f" is a float, else an integer or
    // a value such as #t or 'symbol), to set what the game's code then acts on (a boss's hits)
    u32 base = find_process(sym_value(symbol("*active-pool*").offset), words[1]);
    u64 v = 0;
    std::string ignored;
    if (!base && parse_value(words[1], &v, &ignored) && !type_name(v).empty()) {
      base = (u32)v;
    }
    if (!base) {
      return "error no object " + words[1];
    }
    u32 offset = (u32)std::stoul(words[2], nullptr, 0);
    const int n = (int)std::min<size_t>(words.size() - 3, 16);
    u32 addr = base + offset - 4;  // offsets count from the basic's type word
    if (addr < 0x100000 || addr + 4 * n > EE_MAIN_MEM_SIZE) {
      return "error address out of GOAL memory";
    }
    for (int i = 0; i < n; i++) {
      const std::string& w = words[3 + i];
      u32 word;
      if (!w.empty() && (w.back() == 'f' || w.back() == 'F') && w.find('.') != std::string::npos) {
        const float f = std::stof(w.substr(0, w.size() - 1));
        std::memcpy(&word, &f, 4);
      } else {
        u64 value = 0;
        std::string what;
        if (!parse_value(w, &value, &what)) {
          return "error bad value " + w;
        }
        word = (u32)value;
      }
      *(u32*)host(addr + 4 * i) = word;
    }
    return fmt::format("ok poke #x{:x} {} words", addr, n);
  }
  if (cmd == "where" && words.size() == 2) {
    u32 proc = find_process(sym_value(symbol("*active-pool*").offset), words[1]);
    if (!proc) {
      return "error no process " + words[1];
    }
    std::string out =
        fmt::format("ok where {} {}", describe(*(u32*)host(proc + 4 - 4)), type_name(proc));
    u32 root = *(u32*)host(proc + game().pd_root - 4);  // a process-drawable's root (trsqv)
    std::string rt = type_name(root);
    if (rt == "trsqv" || rt.find("collide-shape") == 0 || rt == "trsq" || rt == "trs") {
      const float* trans = (const float*)host(root + 16 - 4);
      out += fmt::format(" pos {:.3f} {:.3f} {:.3f}", trans[0] / 4096.f, trans[1] / 4096.f,
                         trans[2] / 4096.f);
    }
    u32 st = *(u32*)host(proc + game().proc_state - 4);
    if (st && st != (u32)s7.offset) {
      out += " state " + describe(*(u32*)host(st + 4 - 4));
    }
    return out;
  }
  if (cmd == "cells" && !game().jak2) {
    u32 gi = sym_value(symbol("*game-info*").offset);
    if (type_name(gi) != "game-info") {
      return "error the game isn't up";
    }
    // game-info's fuel and money (floats at 96 and 20)
    return fmt::format("ok cells {:.0f} orbs {:.0f}", *(float*)host(gi - 4 + 96),
                       *(float*)host(gi - 4 + 20));
  }
  if (cmd == "track" && words.size() == 2) {
    g_track = Track();
    g_track.left = std::stoi(words[1]);
    return fmt::format("ok tracking {} frames", g_track.left);
  }
  if (cmd == "tracked") {
    std::string states;
    for (auto& st : g_track.states) {
      states += (states.empty() ? "" : ",") + st;
    }
    return fmt::format("ok tracked {} frames y {:.3f} {:.3f} states {}", g_track.frames,
                       g_track.frames ? g_track.min_y : 0.f, g_track.frames ? g_track.max_y : 0.f,
                       states.empty() ? "-" : states);
  }
  return "error unknown command: " + line;
}

}  // namespace

std::string status() {
  std::string current = "none";
  if (g_dispatches.load() == 0) {
    return "not started";
  }
  auto kc = game().jak3   ? Ptr<u32>(jak3::find_symbol_from_c(0xffff, "*kernel-context*").offset)
            : game().jak2 ? Ptr<u32>(jak2::find_symbol_from_c("*kernel-context*").offset)
                          : Ptr<u32>(jak1::find_symbol_from_c("*kernel-context*").offset);
  if (kc.offset > 1) {
    u32 ctx = sym_value(kc.offset);
    if (type_name(ctx) == "kernel-context") {
      u32 proc = *(u32*)host(ctx + 24 - 4);  // current-process
      if (type_name(proc) != "") {
        current = describe(*(u32*)host(proc + 4 - 4)) + " (" + type_name(proc) + ")";
      } else {
        current = describe(proc);
      }
    }
  }
  return fmt::format("{} kernel dispatches, current process {}", g_dispatches.load(), current);
}

void poll() {
  g_dispatches++;
  if (g_track.left > 0) {
    g_track.left--;
    track_frame();
  }
  if (g_walk.active) {
    walk_frame();
  }
  // six times a second at 60 fps, or every frame for a second after a command (a script
  // driving the game sends the next one soon)
  if (++g_poll < (g_busy > 0 ? 1 : 10)) {
    if (g_busy > 0) {
      g_busy--;
    }
    return;
  }
  if (g_busy > 0) {
    g_busy--;
  }
  g_poll = 0;
  std::string dir = std::string(vita::data_dir()) + "/cmd";
  std::string in = dir + "/in.txt";
  FILE* f = fopen(in.c_str(), "rb");
  if (!f) {
    return;
  }
  std::string text;
  char buf[512];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
    text.append(buf, n);
  }
  fclose(f);
  remove(in.c_str());
  g_busy = 60;
  FILE* out = fopen((dir + "/out.txt").c_str(), "ab");
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) {
      end = text.size();
    }
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
      line.pop_back();
    }
    if (line.empty()) {
      continue;
    }
    std::string result;
    try {
      result = run(line);
    } catch (const std::exception& e) {
      result = std::string("error ") + e.what();
    }
    lg::info("[cmd] {} -> {}", line, result);
    if (out) {
      fprintf(out, "> %s\n%s\n", line.c_str(), result.c_str());
      fflush(out);
    }
  }
  if (out) {
    fclose(out);
  }
}

}  // namespace vita_commands
