# Death Recap implementation handoff

Read [player controls and attribution](README.md), [testing](TESTING.md),
[implementation evidence](../../docs/reverse-engineering/death-recap-implementation.md)
and [verified contracts](../../docs/reverse-engineering/death-recap-static.md).
The death screen starts with a chart button beside Continue. Opening is always manual.
Keep the game in control of resurrection. Only the death screen can show the summary. Ship the companion HD layout with the DLL.

## Direct life writes

Effects can finish before HitEvents, including on a different call path.
DirectCommit guards the existing life setter call and its expected target.
The Win64 adapter forwards the four setter arguments unchanged and captures
game, attacker, damage block and subtracted amount from R15, R14, RDI and EBX.
Recheck those registers and the single direct write per invocation on updates.
Without this contract the generic setter can still measure loss without a split.
Only accept a complete nonnegative operand sum matching the observed debit
before capping. The single poison operand in that sum says nothing about future
ticks. Preserve unknown amounts in older history records.

## Limits of attribution

On images 69a774a9 and 6ab3782c, the instructions at 0x44ec71 through
0x44ec99 add magic, cold, physical, lightning, one poison operand and fire
into block +0x134. Event 16 follows, then a conditional addition from +0x120.
That order describes arithmetic only. At 0x44d05d the engine offers absorption
healing. It then reads +0x134, reads current life, subtracts once at 0x44d07b,
compares with 256 and commits one value at 0x44d093. No channel participates in
the clamp. In raw units, direct loss equals attempted impact minus excess over
remaining life plus any positive remainder below 256 flushed to zero.

A controlled mixed lethal impact had 16,794 physical and 13,924 cold against
21,578 life. The observed loss was 21,578 with 9,140 excess. Both consuming
physical first (16,794 and 4,784) and consuming cold first (7,654 and 13,924)
produce this exact write. Neither ordering is established by the engine.
Report verified impact components separately from measured life loss and
overkill. Never distribute the excess or use calculation order as damage priority.
Check the complete sum at the setter because callbacks can change the total.

The player tick reads combined signed stat 74 at 0x42e657. A zero rate skips
the life setter. Otherwise the engine adds the rate once, caps at maximum life,
can remove potion state 100, and applies a one-HP floor before 0x42e6d1.
A positive or zero net change can therefore coexist with a damaging effect.
The rate after potion removal can differ from the rate used for this tick.
Capture contributions at the guarded rate read, before potion removal.
Require the signed sum, frame, target and life endpoints to agree. An exact
cancellation can contribute both damage and healing without a setter.
Only a single negative list with no healing can explain a clipped loss alone.

On loaders offering CombatService, DamageEvent runs before summation,
and TimedStateEvent runs before the existing-state decision. The latter
provides source, value, duration and previous state information for burn and
poison. A listener observes a proposal. Confirm acceptance and final rate on
the unit before crediting damage. Neither event reports an applied HP split.

In 6ab3782c, poison (state 2) and burning (115) create timed lists with
source type and instance at 0x451a71 and 0x45146e. Existing-list branches
compare magnitude and can refresh expiry and replace the signed rate at
0x451bfe and 0x45154d. On 69a774a9 the calls at 0x44d380 and 0x44d27f
instead reach loader thunks. In D2RCore 1.4.0-beta, ApplyPoison and ApplyBurn
can reuse existing lists. The normal update paths compare rates at 0xa00d3d
and 0xa010ba, write the current frame to stat 84 and update stat 74 at
0xa00dc2 and 0xa0113e. These paths do not explicitly replace the creator.
Poison lookup can be source-specific or state-only. Check the active state
table's lookup policy and observe accepted applications, replacements and
expiry before crediting a source. A list owner alone is insufficient.
Open wounds (62) may have separate lists and stack rules per attacker in a mod.
A controlled replacement on the loader confirmed the risk. A second
attacker raised the active poison rate from 600 to 840 raw units per frame.
The original creator remained on the list after the expiry changed. With
overlapping wound lists of 62 and 186 and positive regeneration of 128,
the measured change was 128 - 840 - 62 - 186 = -960 per frame. Assigning
the entire decrease to poison or crediting its original creator is unsafe.

An absent attacker does not prove environmental damage. Require a verified
cause at the writer. Replicated life snapshots cannot recover these inputs.

## Outstanding coverage

Use active game tables and isolated offline saves. Compare start and end HP and mana
independently against observed gains, losses and unresolved changes. Agreement alone
cannot establish coverage. Check each element, mixed hits, avoid and block, resistance,
shield with insufficient mana, same-frame healing and damage, overkill, nested hits,
persistent effects, max-resource changes and despawned sources. Include remote deaths,
non-hit deaths, respawn, rejoin, feed overflow, signature failures and explicit unload.
Expect one report per local death. Never infer an attacker, skill, mitigation or fatal
hit from timing alone. Do not reconstruct hit counts from replicated snapshots.

Keep the game dump, extracted assets, saves, exports and captures private. Record
the tested commit, loader, companion order and remaining gaps on the pull request.

## Scope and live export

The ledger separates window coverage, uncertain hit counts, unassigned source
credit and unresolved resource changes. A joined client can have the exact
net drop across replicated samples with no authoritative attacker or hit
count. In a loopback test, two host deaths each lost 320 HP. A guest fell
from 5,220 HP to zero across ten sample changes. No host events belonged to
the guest. A host-side per-player feed and an agreed loader network channel
would be required to relay those transactions. Do not associate by time.

Only explicit live JSON export includes the pre-clamp operands of a clipped
mixed tick. They are diagnostic offers, excluded from gross loss, hit count
and stored periodic history. Binding codes follow the Binding enum. They
describe the observation, never a fallback attribution. A rate without
a classified state is counted only if the full uncapped signed sum agrees.
Application frame, list identity, rate and expiry must agree before source
credit. Without an engine link to the death transition, fatal_sequence stays
unavailable even if the last debit reduced life to zero.

## Guest transport boundary

NetworkService has a peer handle, getPeerPlayer and sendToClient. The LAN
meter authenticates an inventory item against a unique host unit. It needs
a nonempty inventory and the extra native inventory lookup. Its ledger is
outgoing damage. It has no incoming per-life record to query. The pinned
SDK exposes no final per-player damage or regeneration event. Newer combat
callbacks still precede the combined debit and timed-state acceptance.
Gameplay lifecycle includes local readiness and resurrection, but no
authoritative remote death transaction. A safe relay needs a separate
host ledger for each victim, authenticated peer binding across death and
a session and life generation on each reply. Never send the local report
or trust a player id supplied by a client.

## Controlled tick checks

Two same-frame poison offers left the same rate, start and expiry. The
second observation could not distinguish rejection from replacement.
Twenty reconciled ticks at 8,600 raw units contributed 172,000 raw poison
with no proven attacker. Binding::SameFrame marked every one of them.
In a later tick the engine combined +128 regeneration with -8,600 poison
and two independent -62 wounds. The result of -8,596 applied to 2,025
life clamped to 256, a net drop of 1,769. No per-source debit survived.
Keep that net drop separate from gross subtotals. A second test with
staggered offers and wounds had no unassigned damage.

## Layout and packaging

The active mod directory can be the MPQ itself. Read the loose tree or
open that archive read-only with the pinned StormLib build. The layout
marker and native Continue action are required. The summary remains off
on a missing or incompatible layout. Keep the HD layout at its exact
release-files path when staging either format.
