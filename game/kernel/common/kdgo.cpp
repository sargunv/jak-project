#include "kdgo.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "common/log/log.h"

#include "game/common/dgo_rpc_types.h"
#include "game/common/loader_rpc_types.h"
#include "game/common/play_rpc_types.h"
#include "game/common/player_rpc_types.h"
#include "game/common/ramdisk_rpc_types.h"
#include "game/common/str_rpc_types.h"
#include "game/goal2c/goal2c_jak1.h"
#include "game/kernel/common/Ptr.h"
#include "game/kernel/common/kprint.h"
#include "game/sce/sif_ee.h"

ee::sceSifClientData cd[6];  //! client data for each IOP Remove Procedure Call.
u64 (*g_iop_stuck_token)() = nullptr;
// the channels the EE has called (goal2c deterministic mode, Jak 3: RpcBusy waits for all of them)
u32 g_rpc_called = 0;
u32 sShowStallMsg;  //! setting to show a "stalled on iop" message
u16 x[8];           //! stupid temporary for storing a message
u32 sMsgNum;        //! Toggle for double buffered message sending.

void kdgo_init_globals() {
  memset(x, 0, sizeof(x));
  memset(cd, 0, sizeof(cd));
  sShowStallMsg = 1;
}

/*!
 * Call the given RPC with the given function number and buffers.
 */
s32 RpcCall(s32 rpcChannel,
            u32 fno,
            bool async,
            void* sendBuff,
            s32 sendSize,
            void* recvBuff,
            s32 recvSize) {
  g_rpc_called |= 1u << rpcChannel;
  return sceSifCallRpc(&cd[rpcChannel], fno, async, sendBuff, sendSize, recvBuff, recvSize, nullptr,
                       nullptr);
}

namespace {
struct GoalStackArgs {
  u64 args[8];
  template <typename T>
  T get_as(int i) {
    static_assert(sizeof(T) <= 8, "arg size");
    T result;
    memcpy(&result, args + i, sizeof(T));
    return result;
  }
};
}  // namespace

/*!
 * GOAL Wrapper for RpcCall.
 */
u64 RpcCall_wrapper(void* _args) {
  GoalStackArgs* args = (GoalStackArgs*)_args;
  auto rpcChannel = args->get_as<s32>(0);
  auto fno = args->get_as<u32>(1);
  auto async = args->get_as<u32>(2);
  auto send_buff = args->get_as<u64>(3);
  auto send_size = args->get_as<s32>(4);
  auto recv_buff = args->get_as<u64>(5);
  auto recv_size = args->get_as<s32>(6);
  // goal2c deterministic mode: the sound info the game sees comes from these commands
  if (rpcChannel == PLAY_RPC_CHANNEL && g_game_version == GameVersion::Jak1) {
    goal2c_runtime::det_play_rpc(Ptr<u8>(send_buff).c(), send_size);
  }
  g_rpc_called |= 1u << rpcChannel;
  return sceSifCallRpc(&cd[rpcChannel], fno, async, Ptr<u8>(send_buff).c(), send_size,
                       Ptr<u8>(recv_buff).c(), recv_size, nullptr, nullptr);
}

/*!
 * Check if the given RPC is busy, by channel.
 */

u32 RpcBusy(s32 channel) {
  // goal2c deterministic mode (GOAL2C_FINGERPRINT, GOAL2C_RECORD): wait for the IOP instead of
  // going on, so each load finishes on the same frame in every run. Jak 1, 2 and 3, like the other
  // switches (the version is checked each call: tests start runtimes of several games).
  static const bool deterministic = goal2c_runtime::deterministic_mode();
  if (deterministic && goal2c_runtime::game_supported(g_game_version)) {
    if (g_game_version == GameVersion::Jak3) {
      // Jak 3's overlord queues a sound bank load behind a DGO load that waits for the EE to
      // link its last object, so waiting for every RPC would never end. Instead the IOP gets to
      // where it can't go on without the EE: every RPC the EE made is done, or the IOP has stood
      // still for 20 ms (the DGO waits for its sync message, only RPCs that wait for the ISO
      // thread are busy, and no file data moved). Waiting for all of them, not only this
      // one, makes that state the same in every run whatever order the ISO thread (which
      // schedules by real time) took them in. After GOAL2C_RPC_WAIT_MS (2000) it goes on, with
      // a warning.
      static const int wait_ms = [] {
        const char* e = std::getenv("GOAL2C_RPC_WAIT_MS");
        return e ? std::atoi(e) : 2000;
      }();
      // the busy channels, as a mask
      auto busy_mask = [] {
        u32 mask = 0;
        for (int i = 0; i < 6; i++) {
          if ((g_rpc_called >> i & 1) && sceSifCheckStatRpc(&cd[i].rpcd)) {
            mask |= 1u << i;
          }
        }
        return mask;
      };
      // the channels whose RPCs wait for the ISO thread (loader, ramdisk, STR): only those can
      // wait on the EE; the player's and the stream player's RPCs return by themselves
      constexpr u32 kIsoChannels =
          (1u << LOADER_RPC_CHANNEL) | (1u << RAMDISK_RPC_CHANNEL) | (1u << STR_RPC_CHANNEL);
      using clock = std::chrono::steady_clock;
      const auto start = clock::now();
      auto stuck_since = start;
      u64 stuck_token = 0;
      for (u32 busy = busy_mask(); busy; busy = busy_mask()) {
        const auto now = clock::now();
        const u64 token = g_iop_stuck_token && !(busy & ~kIsoChannels) ? g_iop_stuck_token() : 0;
        if (token && token == stuck_token) {
          if (now - stuck_since > std::chrono::milliseconds(20)) {
            break;
          }
        } else {
          stuck_token = token;
          stuck_since = now;
        }
        if (now - start > std::chrono::milliseconds(wait_ms)) {
          static int logged = 0;
          if (logged++ < 20) {
            lg::warn(
                "[goal2c] RPC channel {} still busy after {} ms (IOP waits for EE: {}, DGO RPC "
                "busy: {})",
                channel, wait_ms, g_iop_stuck_token && g_iop_stuck_token() != 0,
                sceSifCheckStatRpc(&cd[DGO_RPC_CHANNEL].rpcd));
          }
          break;
        }
        std::this_thread::yield();
      }
      const u32 result = sceSifCheckStatRpc(&cd[channel].rpcd) ? 1 : 0;
      static const bool log_calls = std::getenv("GOAL2C_RPC_LOG") != nullptr;
      if (log_calls) {
        lg::info("[rpc] channel {} busy {}", channel, result);
      }
      return result;
    }
    while (sceSifCheckStatRpc(&cd[channel].rpcd)) {
      std::this_thread::yield();
    }
    return 0;
  }
  return sceSifCheckStatRpc(&cd[channel].rpcd);
}

/*!
 * Wait for an RPC to not be busy. Prints a stall message if sShowStallMsg is true and we have
 * to wait on the IOP.  Stalling here is bad because it means the rest of the game can't run.
 */
void RpcSync(s32 channel) {
  if (RpcBusy(channel)) {
    if (sShowStallMsg) {
      Msg(6, "STALL: [kernel] waiting for IOP on RPC port #%d\n", channel);
    }
    while (RpcBusy(channel)) {
      // an attempt to avoid spamming SIF?
      u32 i = 0;
      while (i < 1000) {
        i++;
      }
    }
  }
}

/*!
 * Setup an RPC.
 */
u32 RpcBind(s32 channel, s32 id) {
  while (true) {
    if (sceSifBindRpc(&cd[channel], id, 1) < 0) {
      MsgErr("Error: RpcBind failed on port #%d [%4.4X]\n", channel, id);
      return 1;
    }
    Msg(6, "kernel: RPC port #%d started [%4.4X]\n", channel, id);
    //    FlushCache(0);
    // In Jak 2 they do a sceSifCheckStatRpc, but we can just skip that.

    // this was not optimized out in Jak 1, but is _almost_ optimized out in Jak 2 and later.
    u32 i = 0;
    while (i < 10000) {
      i++;
    }

    if (cd[channel].serve) {
      break;
    }
    Msg(6, "kernel: RPC port #%d not responding.\n", channel);
    // it might seem like looping here is a bad idea (unclear if sceSifBindRpc can be called
    // multiple times!) but this actually happens sometimes, at least on development hardware!
    // (also, it's not clear that the "serve" field having data in it really means anything - maybe
    // the sceSifBindRpc doesn't wait for the connection to be fully set up?  This seems likely
    // because they had to put that little delay in there before checking.)
  }
  return 0;
}

/*!
 * Setup all RPCs
 */
u32 InitRPC() {
  if (!RpcBind(PLAYER_RPC_CHANNEL, PLAYER_RPC_ID[g_game_version]) &&
      !RpcBind(LOADER_RPC_CHANNEL, LOADER_RPC_ID[g_game_version]) &&
      !RpcBind(RAMDISK_RPC_CHANNEL, RAMDISK_RPC_ID[g_game_version]) &&
      !RpcBind(DGO_RPC_CHANNEL, DGO_RPC_ID[g_game_version]) &&
      !RpcBind(STR_RPC_CHANNEL, STR_RPC_ID[g_game_version]) &&
      !RpcBind(PLAY_RPC_CHANNEL, PLAY_RPC_ID[g_game_version])) {
    return 0;
  }
  lg::print("Entering endless loop ... please wait\n");
  for (;;) {
  }
}

/*!
 * Send a message to the IOP to stop it.
 */
void StopIOP() {
  x[2] = 0x14;  // todo - this type and message
  //  RpcSync(PLAYER_RPC_CHANNEL);
  //  RpcCall(PLAYER_RPC_CHANNEL, 0, false, x, 0x50, nullptr, 0);
  lg::print("IOP shut down\n");
  //  sceDmaSync(0x10009000, 0, 0);
  lg::print("DMA shut down\n");
}

/*!
 * Load the TEST.DGO file.
 * Presumably used for debugging DGO loads.
 * We don't have the TEST.DGO file, so this isn't very useful.
 *
 * DONE,
 * EXACT,
 * UNUSED
 */
void LoadDGOTest() {
  ASSERT_NOT_REACHED();  // no longer supported.
  /*
  u32 lastObject = 0;

  // backup show stall message and set it to false
  // EE will be loading DGO in a loop, so it will always be stalling
  // no need to print it.
  u32 lastShowStall = sShowStallMsg;
  sShowStallMsg = 0;

  // pick somewhat arbitrary memory to load the DGO into
  BeginLoadingDGO("TEST.DGO", Ptr<u8>(0x4800000), Ptr<u8>(0x4c00000), Ptr<u8>(0x4000000));
  while (true) {
    // keep trying to load.
    Ptr<u8> dest_buffer(0);
    do {
      dest_buffer = GetNextDGO(&lastObject);
    } while (!dest_buffer.offset);

    // print the name of the object we loaded, its destination, and its size.
    Msg(6, "Loaded %s at %8.8X length %d\n", (dest_buffer + 4).cast<char>().c(), dest_buffer.offset,
        *(dest_buffer.cast<u32>()));
    if (lastObject) {
      break;
    }

    // okay to load the next one
    ASSERT(false);  // this is different per version, annoyingly. This function is unused though,
    // so let's be lazy for now...
    // ContinueLoadingDGO(Ptr<u8>(0x4000000));
  }

  sShowStallMsg = lastShowStall;
   */
}
