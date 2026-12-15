// The service dps-counter publishes (D2RLoader PluginCommunicationService): another plugin credits damage that never
// passes the damage apply, such as PD2 Resurrected's open wounds. Provider "dps-counter", name "dps-counter.credit.v1".
// A consumer copies this struct; new fields go at the end and a breaking change takes a new name.
#pragma once

#include <cstdint>

namespace dps {

inline constexpr const char* CreditServiceName = "dps-counter.credit.v1";
inline constexpr uint32_t CreditServiceVersion = 1;

struct CreditServiceV1 {
	uint32_t serviceSize;     // sizeof(CreditServiceV1)
	uint32_t serviceVersion;  // 1
	// Server thread: `life` whole life points that player unit `playerId` dealt. It counts only when that player is
	// this machine's own (the meter shows nobody else's damage).
	void (*credit)(uint32_t playerId, int64_t life) noexcept;
};

}  // namespace dps
