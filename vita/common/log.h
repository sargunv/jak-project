// Logging for the Vita test apps: each line goes to stdout, which Vita3K copies into its own log,
// and to a file in ux0:data/opengoal/ that `mise run vita:run` copies back.
// Adapted from jak-vita's vita/src/log.h (https://github.com/Diegoio68/jak-vita, ISC license).
#pragma once

namespace vita_log {

// Truncates `path` and starts writing to it. Creates ux0:data/opengoal/ first.
void open(const char* path);
void close();
// printf-style; adds a timestamp in milliseconds since the process started.
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

}  // namespace vita_log
