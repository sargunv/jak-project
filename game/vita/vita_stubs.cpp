/*!
 * @file vita_stubs.cpp
 * Definitions the Vita runtime needs from files it leaves out (the renderer, the debug tools'
 * windows, the terminal REPL) or that VitaSDK's newlib lacks.
 */

#include <cstdio>
#include <mutex>
#include <string>

#include "common/repl/repl_wrapper.h"

#include "game/tools/filter_menu/filter_menu.h"

// fmt locks stdio files around its writes; newlib on the Vita has no flockfile
extern "C" {
void flockfile(FILE*) {}
void funlockfile(FILE*) {}
}

// Merc2.cpp (renderer) owns this; Jak 2 and 3's blend shape code locks it
std::mutex g_merc_data_mutex;

namespace REPL {
// Jak 2 and 3 boot with the REPL user's name (repl_wrapper.cpp, left out)
std::string find_repl_username() {
  return "vita";
}
}  // namespace REPL

// filter_menu.cpp (ImGui, left out) has these; the settings file saves the filters
void to_json(json& j, const DebugTextFilter& obj) {
  j = json{{"content", obj.content}, {"type", obj.type}};
}

void from_json(const json& j, DebugTextFilter& obj) {
  j.at("content").get_to(obj.content);
  j.at("type").get_to(obj.type);
}
