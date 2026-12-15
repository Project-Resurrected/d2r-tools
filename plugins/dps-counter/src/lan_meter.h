// Optional TCP/IP guest telemetry. The host chooses the sender's ledger from its
// SDK-authenticated player handle; guests never supply a unit ID or damage.
#pragma once

#include "dps_logic.h"
#include <cstdint>

namespace dps::lan {
struct Totals {
	uint64_t life;
	uint64_t hits;
	uint64_t credits;
};

inline auto Difference(Totals current, Totals previous, Totals& delta) noexcept -> bool {
	if (current.life < previous.life || current.hits < previous.hits || current.credits < previous.credits) return false;
	delta = {current.life - previous.life, current.hits - previous.hits, current.credits - previous.credits};
	return delta.life <= INT64_MAX;
}
}
