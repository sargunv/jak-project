

#include <cstdlib>
#include <string>

#include "common/log/log.h"
#include "common/util/FileUtil.h"
#include "common/util/os.h"
#include "common/util/unicode_util.h"

#include "gtest/gtest.h"

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>

#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace {
#ifndef _WIN32
bool port_free(int port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return false;
  }
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);
  bool ok = bind(fd, (sockaddr*)&addr, sizeof(addr)) == 0;
  close(fd);
  return ok;
}
#endif

/*!
 * The tests' runtimes listen on the DECI2 ports and their compilers connect to them. With the fixed
 * port (8112) a second goalc-test on the machine, or a game, got the other's connections. Each run
 * takes three free ports of its own (Jak 1 to 3) unless OPENGOAL_DECI2_PORT is already set.
 */
void pick_deci2_ports() {
  if (std::getenv("OPENGOAL_DECI2_PORT")) {
    return;
  }
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = getpid();
#endif
  // 20000 to 44999, below the usual ephemeral ranges
  int port = 20000 + (pid % 8333) * 3;
#ifndef _WIN32
  for (int i = 0; i < 8333; i++) {
    int p = 20000 + ((pid + i) % 8333) * 3;
    if (port_free(p) && port_free(p + 1) && port_free(p + 2)) {
      port = p;
      break;
    }
  }
#endif
  std::string value = std::to_string(port);
#ifdef _WIN32
  _putenv_s("OPENGOAL_DECI2_PORT", value.c_str());
#else
  setenv("OPENGOAL_DECI2_PORT", value.c_str(), 1);
#endif
}
}  // namespace

// Running subsets of tests, see:
// -
// https://github.com/google/googletest/blob/620659ed92829a88ee34134c782bf5b5aa5a0a0c/googletest/docs/advanced.md#running-a-subset-of-the-tests
// This can set via:
// - --gtest_filter="" CLI arg
// - 'GTEST_FILTER' environment variable,
// - or below in code by adding `::testing::GTEST_FLAG(filter) = "Test_Cases1*";` below
//
// I've set things up so VS has a run configuration that runs all tests with "Draft" in the name
// to make it easier to test a subset of tests

int main(int argc, char** argv) {
  ArgumentGuard u8_guard(argc, argv);

  // hopefully get a debug print on github actions
  setup_cpu_info();
  file_util::setup_project_path(std::nullopt);
  lg::initialize();

  ::testing::InitGoogleTest(&argc, argv);
  pick_deci2_ports();

  // Re-init failed folder
  std::string failedFolder = file_util::get_file_path({"test/goalc/source_generated/failed/"});
  if (fs::exists(failedFolder)) {
    fs::remove_all(failedFolder);
  }
  fs::create_directory(failedFolder);

  return RUN_ALL_TESTS();
}
