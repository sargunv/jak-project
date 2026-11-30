/*!
 * @file discord_rpc_stub.cpp
 * The Vita has no Discord: discord-rpc's API as no-ops, so the game's calls stay as they are.
 */

#include "third-party/discord-rpc/include/discord_rpc.h"

extern "C" {
void Discord_Initialize(const char*, DiscordEventHandlers*, int, const char*) {}
void Discord_Shutdown(void) {}
void Discord_RunCallbacks(void) {}
void Discord_UpdateConnection(void) {}
void Discord_UpdatePresence(const DiscordRichPresence*) {}
void Discord_ClearPresence(void) {}
void Discord_Respond(const char*, int) {}
void Discord_UpdateHandlers(DiscordEventHandlers*) {}
}
