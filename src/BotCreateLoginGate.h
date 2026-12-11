/*
 * mod-coa-playerbots
 *
 * Create/login gate for bulk bot creation (spawnleveled / random spawn bursts).
 *
 * Every created bot runs three writes back to back: the synchronous creation
 * (`REPLACE INTO character_inventory`), the first login and the starter-gear writes
 * (`UPDATE characters`). Several of those in flight at once deadlock each other under MySQL's
 * default REPEATABLE-READ isolation: `REPLACE INTO character_inventory` takes next-key locks on
 * (guid, bag, slot) while a concurrent `UPDATE characters` holds a row lock on a neighbouring
 * character id. MySQL rolls one transaction back, the statement is lost, and the bot ends up
 * without its starter gear -- silently.
 *
 * The gate therefore allows a create/login to start only once the character database has
 * finished every statement the previous one queued (strict serialisation, concurrency 1).
 * Raising CoaBots.Spawn.CreateLoginConcurrency lets that many bursts overlap again and can
 * reintroduce the deadlock and the lost writes.
 */

#ifndef COA_PLAYERBOTS_BOT_CREATE_LOGIN_GATE_H
#define COA_PLAYERBOTS_BOT_CREATE_LOGIN_GATE_H

#include <cstdint>

namespace BotCreateLoginGate
{
    // 0 (or an unreadable option) is always treated as 1: there is no "unlimited" setting, because
    // that is exactly the state that loses writes.
    inline constexpr uint32_t EffectiveConcurrency(uint32_t configured)
    {
        return configured == 0 ? 1u : configured;
    }

    // inFlight      burst(s) started but not yet settled after the first login finished.
    // concurrency   effective CoaBots.Spawn.CreateLoginConcurrency.
    // queueSize     CharacterDatabase statements still queued; non-zero means the previous
    //               character's writes have not necessarily reached disk yet.
    inline constexpr bool ShouldStart(uint32_t inFlight, uint32_t configuredConcurrency, uint32_t queueSize)
    {
        uint32_t const concurrency = EffectiveConcurrency(configuredConcurrency);

        if (inFlight >= concurrency)
            return false;

        // Strict serialisation: the previous character's creation, first login and starter-gear
        // writes must have been applied before the next one starts.
        if (concurrency == 1 && queueSize != 0)
            return false;

        return true;
    }
}

#endif
