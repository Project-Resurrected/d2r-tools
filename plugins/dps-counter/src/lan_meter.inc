namespace net = D2RL::Network;
using dps::lan::Totals;
constexpr uint16_t Poll = 1, Snapshot = 2;
const D2RL::NetworkService* g_network = nullptr;
net::ChannelHandle g_channel {};
net::ClientCommandObserverHandle g_observer {};
std::atomic<bool> g_isRemote {false};
std::atomic<uint64_t> g_session {0};
std::mutex g_pollsLock;  // never taken by the damage hook or native command observer
struct PollState { net::PeerHandle peer; uint64_t last; };
std::array<PollState, 16> g_polls {};
std::mutex g_guestLock;
Totals g_previous {};
uint64_t g_acceptedSession = 0;

// These values are private to the host game thread.
struct Ledger { void* unit; uint32_t id; Totals totals; };
struct Peer { net::PeerHandle peer; D2RL::PlayerHandle player; uint32_t clientId; void* unit; uint32_t unitId; bool bound; };
std::array<Ledger, 16> g_ledger {};
std::array<Peer, 16> g_peers {};
uint64_t g_hostSession {};

using GameKeyFn = uint64_t (*)(uint16_t) noexcept;
using GetGameFn = void* (*)(uint64_t) noexcept;
using ClientUnitFn = void* (*)(void*, int32_t) noexcept;
GameKeyFn g_gameKey = nullptr;
GetGameFn g_getGame = nullptr;
ClientUnitFn g_clientUnit = nullptr;
const uint8_t* FindSig(uintptr_t, const char*, const char*, char*, size_t) noexcept;

void HostSession() noexcept {
	const uint64_t session = g_session.load();
	if (g_hostSession != session) {
		g_hostSession = session;
		g_ledger = {};
		g_peers = {};
	}
}

void AddRemote(void* player, uint64_t life, bool credit) noexcept {
	if (!g_channel || !g_session.load() || !player || !life) return;
	HostSession();
	const auto id = Field<uint32_t>(player, UnitIdOffset);
	Ledger* slot = nullptr;
	for (auto& entry : g_ledger) {
		if (entry.unit == player) { if (entry.id != id) entry = {}; slot = &entry; break; }
		if (!slot && !entry.unit) slot = &entry;
	}
	if (!slot) return;
	slot->unit = player;
	slot->id = id;
	if (life <= static_cast<uint64_t>(INT64_MAX) - slot->totals.life) {
		slot->totals.life += life;
		if (credit) ++slot->totals.credits;
		else ++slot->totals.hits;
	}
}

// Same local-host lookup and server client list as PD2R's existing LAN support.
auto HostPlayer(uint32_t clientId, uint32_t unitId) noexcept -> void* {
	__try {
		static uint16_t lastGame = 1;
		void* game = nullptr;
		for (uint16_t step = 0; step < 1024; ++step) {
			const uint16_t id = static_cast<uint16_t>(((lastGame - 1 + step) % 1024) + 1);
			const auto key = g_gameKey(id);
			game = key ? g_getGame(key) : nullptr;
			if (game && Field<uint16_t>(game, 0x08) == id) { lastGame = id; break; }
			game = nullptr;
		}
		if (!game) return nullptr;
		auto* client = Field<void*>(game, 0x138);
		for (unsigned i = 0; client && i < 16; ++i, client = Field<void*>(client, 0x628)) {
			if (clientId != net::InvalidClientCommandClientId && Field<uint32_t>(client, 0) != clientId) continue;
			auto* unit = g_clientUnit(client, 0);
			if (unit && Type(unit) == UnitPlayer && (unitId == dps::NoPlayer || Field<uint32_t>(unit, UnitIdOffset) == unitId)) return unit;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return nullptr;
	}
	return nullptr;
}

void __cdecl ObserveClient(const D2RL::PluginContext*, const net::ClientCommandEvent* event, void*) noexcept {
	if (!event || event->structSize < net::ClientCommandEventSize || event->player == D2RL::InvalidPlayerHandle ||
	    event->clientId == net::InvalidClientCommandClientId) return;
	HostSession();
	for (auto& entry : g_peers) {
		if (!entry.peer || entry.player != event->player || entry.bound) continue;
		entry.clientId = event->clientId;
		entry.unit = HostPlayer(entry.clientId, dps::NoPlayer);
		entry.bound = entry.unit != nullptr;
		if (entry.bound) entry.unitId = Field<uint32_t>(entry.unit, UnitIdOffset);
		break;
	}
}

void __cdecl ReplyOnGameThread(const D2RL::PluginContext* context, void* opaque) noexcept {
	HostSession();
	if (!g_hostSession) return;
	const auto peer = static_cast<net::PeerHandle>(reinterpret_cast<uintptr_t>(opaque));
	D2RL::PlayerHandle player {};
	if (g_network->getPeerPlayer(context, g_channel, peer, &player) != net::Result::Success ||
	    player == D2RL::InvalidPlayerHandle) return;
	Peer* slot = nullptr;
	for (auto& entry : g_peers) {
		if (entry.peer == peer) { slot = &entry; break; }
		if (!slot && !entry.peer) slot = &entry;
	}
	if (!slot || (slot->peer && slot->peer != peer)) return;
	if (!slot->peer || slot->player != player) *slot = {peer, player, 0, nullptr, dps::NoPlayer, false};
	// Re-resolve on every poll; stale peer bindings never expose another player's data.
	if (!slot->bound || HostPlayer(slot->clientId, slot->unitId) != slot->unit) return;
	Totals reply {};
	for (const auto& entry : g_ledger) {
		if (entry.unit == slot->unit && entry.id == slot->unitId) { reply = entry.totals; break; }
	}
	(void)g_network->sendToClient(context, g_channel, peer, Snapshot, &reply, sizeof(reply));
}

void __cdecl ForgetPeer(const D2RL::PluginContext*, void* opaque) noexcept {
	const auto peer = static_cast<net::PeerHandle>(reinterpret_cast<uintptr_t>(opaque));
	for (auto& entry : g_peers) if (entry.peer == peer) {
		// A departed player's previous total must not be replayed on rejoin.
		for (auto& tally : g_ledger) if (tally.unit == entry.unit && tally.id == entry.unitId) tally = {};
		entry = {};
		break;
	}
}

void __cdecl Connection(const D2RL::PluginContext* context, const net::ConnectionEvent* event, void*) noexcept {
	if (!event || !event->peer || event->state != net::ConnectionState::Disconnected) return;
	(void)g_threads->runOnGameThread(context, ForgetPeer, reinterpret_cast<void*>(static_cast<uintptr_t>(event->peer)));
}

void __cdecl HostPoll(const D2RL::PluginContext* context, net::ChannelHandle, net::PeerHandle peer, uint16_t id,
                      const void* data, uint32_t size, void*) noexcept {
	if (id != Poll || size != 1 || !data || *static_cast<const uint8_t*>(data) != 1 || !peer || !g_session.load()) return;
	const auto now = GetTickCount64();
	{
		const std::lock_guard lock(g_pollsLock);
		PollState* slot = nullptr;
		for (auto& entry : g_polls) {
			if (entry.peer == peer) { slot = &entry; break; }
			if (!slot && (!entry.peer || now - entry.last > 10000)) slot = &entry;
		}
		if (!slot || (slot->peer == peer && now - slot->last < 200)) return;
		*slot = {peer, now};
	}
	(void)g_threads->runOnGameThread(context, ReplyOnGameThread, reinterpret_cast<void*>(static_cast<uintptr_t>(peer)));
}

void __cdecl ClientSnapshot(const D2RL::PluginContext*, net::ChannelHandle, uint16_t id,
                            const void* bytes, uint32_t size, void*) noexcept {
	if (id != Snapshot || size != sizeof(Totals) || !bytes || !g_isRemote) return;
	const std::lock_guard lock(g_guestLock);
	const auto session = g_session.load();
	if (!session || session != g_acceptedSession) return;
	Totals current, delta;
	std::memcpy(&current, bytes, sizeof(current));
	if (!dps::lan::Difference(current, g_previous, delta)) return;
	g_previous = current;
	g_pending += static_cast<int64_t>(delta.life);
	g_hits += delta.hits;
	g_credits += delta.credits;
}

void __cdecl ProbeAuthoritativeThread(const D2RL::PluginContext*, void*) noexcept {}

// UI thread. A local game has an authoritative thread; remote clients do not.
void PollRemote() noexcept {
	static uint64_t next = 0;
	if (!g_channel || !g_session.load()) return;
	const uint64_t now = GetTickCount64();
	if (now < next) return;
	next = now + 300;
	const auto role = g_threads->runOnGameThread(g_context, ProbeAuthoritativeThread, nullptr);
	if (role != D2RL::Threads::Result::Unavailable) return;
	g_isRemote = true;
	net::ChannelInfo info {.structSize = net::ChannelInfoSize};
	if (g_network->getChannelInfo(g_context, g_channel, &info) != net::Result::Success) return;
	if (info.connectionState == net::ConnectionState::Connected) {
		constexpr uint8_t version = 1;
		(void)g_network->sendToHost(g_context, g_channel, Poll, &version, sizeof(version));
	} else if (info.connectionState == net::ConnectionState::Disconnected ||
	           (info.connectionState == net::ConnectionState::Rejected && info.rejectionReason == net::RejectionReason::HostUnavailable)) {
		(void)g_network->connectToHost(g_context, g_channel);
	}
}

bool RegisterLan(uintptr_t base) noexcept {
	if (g_context->QueryService(&g_network) != D2RL::ServiceQueryResult::Success ||
	    !D2RL::HasNetworkServiceField(g_network, D2RL::NetworkServiceUnobserveClientCommandsFieldEnd)) {
		plog::Warn("TCP/IP guest meter: no network command observer service");
		return false;
	}
	char report[160];
	g_gameKey = reinterpret_cast<GameKeyFn>(FindSig(base,
		"8D 41 FF BA FF 03 00 00 66 3B C2 77 19 0F B7 C1 48 8D 0D ?? ?? ?? ?? 48",
		"GameKey", report, sizeof(report)));
	if (!g_gameKey) { plog::Warn("TCP/IP guest meter: %s", report); return false; }
	g_getGame = reinterpret_cast<GetGameFn>(FindSig(base,
		"4C 8B 05 ?? ?? ?? ?? 48 8B D1 4D 85 C0 74 77 4D 8B 48 08 4D 85 C9 74 6E",
		"GameById", report, sizeof(report)));
	if (!g_getGame) { plog::Warn("TCP/IP guest meter: %s", report); return false; }
	g_clientUnit = reinterpret_cast<ClientUnitFn>(FindSig(base,
		"48 89 5C 24 10 57 48 83 EC 20 8B FA 48 8B D9 48 85 C9 75 13 88 4C 24 30 48 8D 4C 24 30 E8 ?? ?? ?? ?? 84 C0 74 01 CC F6 83 E0 04 00 00 01 75 4B 85 FF 75 47",
		"ClientUnit", report, sizeof(report)));
	if (!g_clientUnit) { plog::Warn("TCP/IP guest meter: %s", report); return false; }
	const net::ClientCommandObserverRegistration observer {
		.structSize = net::ClientCommandObserverRegistrationSize,
		.opcodes = D2RL::ClientCommands::MakeOpcodeMask(0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12),
		.callback = ObserveClient,
	};
	const auto observerResult = g_network->observeClientCommands(g_context, &observer, &g_observer);
	if (observerResult != net::Result::Success) {
		plog::Warn("TCP/IP guest meter: command observer refused (%u)", static_cast<unsigned>(observerResult));
		return false;
	}
	const net::ChannelRegistration channel {
		.structSize = net::ChannelRegistrationSize,
		.localChannelId = 1,
		.compatibilityToken = 0x4450534D45544552ULL, // DPSMETER
		.hostMessage = HostPoll,
		.clientMessage = ClientSnapshot,
		.connectionState = Connection,
	};
	const auto channelResult = g_network->registerChannel(g_context, &channel, &g_channel);
	if (channelResult != net::Result::Success) {
		plog::Warn("TCP/IP guest meter: channel refused (%u)", static_cast<unsigned>(channelResult));
		(void)g_network->unobserveClientCommands(g_context, g_observer);
		g_observer = net::InvalidClientCommandObserverHandle;
		return false;
	}
	return true;
}
