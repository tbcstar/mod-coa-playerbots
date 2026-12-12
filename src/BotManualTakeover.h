/*
 * mod-coa-playerbots
 *
 * Manual takeover window for the bot-control addon's FOLLOW / STAY / STOPATTACK verbs.
 *
 * A player issuing a manual verb owns the bot for a short window. While that window is
 * active every autonomous takeover path (inheriting the leader's target, retaliating
 * against an attacker, the solo grind scan, auto-pull) stands down; only the player's
 * manual command drives the bot. The window is refreshed by any new manual verb and
 * expires on its own, so a single addon click cannot pin a bot forever.
 */

#ifndef COA_PLAYERBOTS_BOT_MANUAL_TAKEOVER_H
#define COA_PLAYERBOTS_BOT_MANUAL_TAKEOVER_H

#include <cstdint>

namespace BotManualTakeover
{
    // How long one manual verb keeps autonomous takeover suppressed. 30 s matches the
    // addon's "the player is in charge right now" expectation and the reviewer's spec.
    constexpr uint32_t WindowMs = 30 * 1000;

    // Arms a fresh window starting at nowMs.
    inline uint32_t Arm(uint32_t nowMs) { return nowMs + WindowMs; }

    // True while a window armed at Arm(..) has not expired yet. A zero untilMs means "never
    // armed". The int32 cast keeps the comparison correct across getMSTime() wrap-around.
    inline bool Active(uint32_t untilMs, uint32_t nowMs)
    {
        return untilMs != 0 && static_cast<int32_t>(nowMs - untilMs) < 0;
    }
}

#endif // COA_PLAYERBOTS_BOT_MANUAL_TAKEOVER_H
