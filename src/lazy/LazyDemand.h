/*
 * mod-coa-playerbots
 *
 * On-demand population ("lazy") state machine, kept free of core/engine headers so the
 * transitions the deployment depends on can be unit-tested standalone:
 *
 *  - ModeForTargetOnline: CoaBots.Adaptive.TargetOnline > 0 means the old always-on roster
 *    (resident); 0 means companions are only raised when a player actually waits for them.
 *  - WaitLedger: tracks how long one player has been waiting in one queue and fires the
 *    "we are looking for companions" notification exactly once at the configured mark.
 *  - DemandGate: deduplicates raise-a-batch requests per purpose/key inside a cooldown so two
 *    players in the same LFG pool, or repeated poll ticks, cannot pull duplicate batches.
 *  - PullCount: how many companions to raise for one demand, clamped by the per-demand cap and
 *    the absolute online hard cap.
 */

#ifndef COA_PLAYERBOTS_LAZY_DEMAND_H
#define COA_PLAYERBOTS_LAZY_DEMAND_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <tuple>

namespace BotLazy
{
enum class Mode : uint8_t
{
    OnDemand = 0,
    Resident = 1,
};

inline Mode ModeForTargetOnline(uint32_t targetOnline)
{
    return targetOnline > 0 ? Mode::Resident : Mode::OnDemand;
}

class WaitLedger
{
public:
    // Advances one waiting player by diffMs. Returns true exactly when this tick crosses
    // notifyAfterMs and this wait has not notified yet -- so one queue wait notifies once.
    bool Tick(uint32_t lowGuid, uint32_t diffMs, uint32_t notifyAfterMs)
    {
        if (notifyAfterMs == 0)
            return false;

        Record& record = _records[lowGuid];
        record.waitedMs += diffMs;
        if (!record.notified && record.waitedMs >= notifyAfterMs)
        {
            record.notified = true;
            return true;
        }
        return false;
    }

    void Clear(uint32_t lowGuid) { _records.erase(lowGuid); }
    void ClearAll() { _records.clear(); }

    bool Tracking(uint32_t lowGuid) const { return _records.find(lowGuid) != _records.end(); }
    std::size_t Size() const { return _records.size(); }

    uint32_t Waited(uint32_t lowGuid) const
    {
        auto it = _records.find(lowGuid);
        return it == _records.end() ? 0 : it->second.waitedMs;
    }

    bool Reached(uint32_t lowGuid, uint32_t thresholdMs) const { return Waited(lowGuid) >= thresholdMs; }

private:
    struct Record
    {
        uint32_t waitedMs = 0;
        bool notified = false;
    };
    std::map<uint32_t, Record> _records;
};

struct Demand
{
    uint8_t kind = 0;
    uint32_t key = 0;
    uint32_t count = 0;
};

class DemandGate
{
public:
    // True when this demand may issue now. A key that never issued passes; once issued, the same
    // (kind, key) is refused again until cooldownMs has elapsed.
    bool TryIssue(Demand const& demand, uint32_t nowMs, uint32_t cooldownMs)
    {
        Key const key = std::make_tuple(demand.kind, demand.key);
        auto it = _lastIssuedMs.find(key);
        if (it != _lastIssuedMs.end() && nowMs >= it->second && nowMs - it->second < cooldownMs)
            return false;

        _lastIssuedMs[key] = nowMs;
        return true;
    }

    void ForgetKind(uint8_t kind)
    {
        for (auto it = _lastIssuedMs.begin(); it != _lastIssuedMs.end();)
            it = std::get<0>(it->first) == kind ? _lastIssuedMs.erase(it) : std::next(it);
    }

    void Clear() { _lastIssuedMs.clear(); }

private:
    using Key = std::tuple<uint8_t, uint32_t>;
    std::map<Key, uint32_t> _lastIssuedMs;
};

// Companions to raise for one demand: never more than the demand wants or allows per demand;
// hardCap 0 means "no absolute cap". At/over the hard cap nothing is raised, even if the demand
// still wants more -- the caller reports that boundary instead of overshooting.
inline uint32_t PullCount(uint32_t want, uint32_t online, uint32_t perDemand, uint32_t hardCap)
{
    if (want == 0 || perDemand == 0)
        return 0;
    if (hardCap != 0 && online >= hardCap)
        return 0;

    uint32_t count = std::min(want, perDemand);
    if (hardCap != 0 && online + count > hardCap)
        count = hardCap - online;
    return count;
}

} // namespace BotLazy

#endif // COA_PLAYERBOTS_LAZY_DEMAND_H
