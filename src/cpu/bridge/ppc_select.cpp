// Selects the PowerPC core. The upstream-compatible core remains the default
// while PowerPCBridge's replacement proves itself instruction by instruction.

#include <cstring>

#include "cpu/ppc/ppc.h"

PPCStop legacy_ppc_interp(PPCState& s, u64 max_insns);

namespace bridgeppc {
PPCStop interpret(PPCState& s, u64 max_insns);
}

PPCStop ppc_interp(PPCState& s, u64 max_insns) {
  const char* core = getenv("POWERPCBRIDGE_PPC_CORE");
  if (core && std::strcmp(core, "bridge") == 0) return bridgeppc::interpret(s, max_insns);
  return legacy_ppc_interp(s, max_insns);
}
