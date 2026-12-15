#include "EncounterNarrator.h"
#include "BotMgr.h"
#include "CellImpl.h"
#include "Chat.h"
#include "EncounterConfig.h"
#include "GameTime.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Map.h"
#include "Player.h"
#include "SharedDefines.h"
#include "WorldSession.h"
#include <cmath>
#include <vector>

namespace
{
    EncounterNarratorGate _gate;

    uint32 NowMs()
    {
        return static_cast<uint32>(GameTime::GetGameTimeMS().count());
    }

    float Dist2D(Player const* a, Player const* b)
    {
        return std::hypot(a->GetPositionX() - b->GetPositionX(), a->GetPositionY() - b->GetPositionY());
    }

    static constexpr char const* ASSASSIN_ATMOSPHERE[] = {
        "好像有人在暗处盯着我……",
        "后背一阵发凉，阴影里像是藏着什么人……",
        "安静得反常，身后隐约传来脚步声……"
    };

    static constexpr char const* WATCHER_ATMOSPHERE[] = {
        "是我眼花了吗，那边刚才好像有人？……",
        "一种奇怪的感觉，好像有人在监视我。",
        "远处似乎有人影一闪而过。"
    };

    static constexpr char const* MYSTERY_ATMOSPHERE[] = {
        "地上留下了一个奇怪的符号。",
        "你认不出这些记号。",
        "空气微微颤动，石头上浮现出一个陌生的符文。"
    };

    static constexpr char const* BOUNTY_SAY[] = {
        "有人出赏金买你的项上人头。",
        "别往心里去，我只是接了取你性命的契约。",
        "你造的杀孽早就被人盯上了，是时候血债血偿了。"
    };

    static constexpr char const* NEMESIS_SAY[] = {
        "又是你。",
        "这一次，结局会不一样。",
        "命运又让我们狭路相逢。"
    };

    static constexpr char const* DESERTER_SAY[] = {
        "我再也不会回去了。",
        "让指挥官们自己去打这场仗吧。",
        "行军和听命于人的日子，我受够了……"
    };

    static constexpr char const* RIVAL_PARTY_SAY[] = {
        "我们又见面了。",
        "这世界真是越来越小了。",
        "又是你们挡路？那就看看谁先到吧。"
    };

    static constexpr char const* SKIRMISH_YELL[] = {
        "拿起武器！别让他们跑了！",
        "稳住阵型！把他们碾碎！",
        "为了倒下的同胞，冲啊！"
    };

    static constexpr char const* AMBUSH_YELL[] = {
        "就是现在！合围！",
        "有埋伏！谁也不许后退！",
        "他们正中我们的圈套！"
    };
}

namespace EncounterNarrator
{
    EncounterNarratorGate& Gate()
    {
        return _gate;
    }

    char const* SelectLine(EncounterType type, NarratorChannel channel, uint32 variantSeed)
    {
        if (channel == NarratorChannel::PlayerAtmosphere)
        {
            switch (type)
            {
                case EncounterType::AssassinContract:
                    return ASSASSIN_ATMOSPHERE[variantSeed % (sizeof(ASSASSIN_ATMOSPHERE) / sizeof(ASSASSIN_ATMOSPHERE[0]))];
                case EncounterType::TheWatcher:
                    return WATCHER_ATMOSPHERE[variantSeed % (sizeof(WATCHER_ATMOSPHERE) / sizeof(WATCHER_ATMOSPHERE[0]))];
                case EncounterType::MysteryEncounter:
                    return MYSTERY_ATMOSPHERE[variantSeed % (sizeof(MYSTERY_ATMOSPHERE) / sizeof(MYSTERY_ATMOSPHERE[0]))];
                default:
                    return nullptr;
            }
        }

        switch (type)
        {
            case EncounterType::BountyHunter:
                return BOUNTY_SAY[variantSeed % (sizeof(BOUNTY_SAY) / sizeof(BOUNTY_SAY[0]))];
            case EncounterType::Nemesis:
                return NEMESIS_SAY[variantSeed % (sizeof(NEMESIS_SAY) / sizeof(NEMESIS_SAY[0]))];
            case EncounterType::Deserter:
                return DESERTER_SAY[variantSeed % (sizeof(DESERTER_SAY) / sizeof(DESERTER_SAY[0]))];
            case EncounterType::RivalAdventuringParty:
                return RIVAL_PARTY_SAY[variantSeed % (sizeof(RIVAL_PARTY_SAY) / sizeof(RIVAL_PARTY_SAY[0]))];
            case EncounterType::FactionSkirmish:
                return SKIRMISH_YELL[variantSeed % (sizeof(SKIRMISH_YELL) / sizeof(SKIRMISH_YELL[0]))];
            case EncounterType::PatrolAmbush:
                return AMBUSH_YELL[variantSeed % (sizeof(AMBUSH_YELL) / sizeof(AMBUSH_YELL[0]))];
            default:
                return nullptr;
        }
    }

    bool TrySendPlayerAtmosphere(
        Player* targetPlayer,
        Player const* sourceBot,
        EncounterType type,
        uint32 stalkElapsedMs,
        uint32 variantSeed)
    {
        if (!targetPlayer || !sourceBot || !targetPlayer->IsInWorld() || !sourceBot->IsInWorld())
            return false;
        if (!targetPlayer->IsAlive() || !sourceBot->IsAlive())
            return false;
        if (!targetPlayer->GetSession())
            return false;

        EncounterConfig const& cfg = EncounterSettings::Get();
        uint32 now = NowMs();
        float dist = Dist2D(targetPlayer, sourceBot);
        bool inLos = sourceBot->IsWithinLOSInMap(targetPlayer);

        if (!_gate.CanSendToPlayer(
                targetPlayer->GetGUID(),
                type,
                sourceBot->GetMapId(),
                targetPlayer->GetMapId(),
                dist,
                stalkElapsedMs,
                cfg,
                now,
                EncounterPhase::Active,
                sourceBot->IsAlive(),
                inLos))
        {
            return false;
        }

        uint32 dedupedSeed = _gate.AvoidDuplicateVariant(targetPlayer->GetGUID(), variantSeed, 3u);
        char const* line = SelectLine(type, NarratorChannel::PlayerAtmosphere, dedupedSeed);
        if (!line)
            return false;

        _gate.RecordPlayerMessage(targetPlayer->GetGUID(), cfg, now, dedupedSeed);
        ChatHandler(targetPlayer->GetSession()).SendSysMessage(line);
        return true;
    }

    bool TryBotSpeak(
        Player* bot,
        Player* specificListener,
        EncounterType type,
        NarratorChannel channel,
        uint32 variantSeed)
    {
        if (!bot || !bot->IsInWorld() || !bot->IsAlive())
            return false;

        EncounterConfig const& cfg = EncounterSettings::Get();
        uint32 now = NowMs();

        Player* listener = specificListener;
        if (!listener)
        {
            // For local ambient/skirmish speech, verify a real player is actually within hearing range and LOS
            std::vector<Player*> nearbyPlayers;
            Acore::AnyPlayerInObjectRangeCheck check(bot, cfg.narratorMaxDistanceYards, true);
            Acore::PlayerListSearcher<Acore::AnyPlayerInObjectRangeCheck> searcher(bot, nearbyPlayers, check);
            Cell::VisitObjects(bot, searcher, cfg.narratorMaxDistanceYards);
            for (Player* p : nearbyPlayers)
            {
                if (p && p->IsInWorld() && p->GetSession() &&
                    !sBotMgr->IsBotAccountId(p->GetSession()->GetAccountId()) &&
                    bot->IsWithinLOSInMap(p))
                {
                    listener = p;
                    break;
                }
            }
            if (!listener)
                return false;
        }

        if (!listener->IsInWorld() || !bot->IsWithinLOSInMap(listener))
            return false;

        uint32 listenerMapId = listener->GetMapId();
        float dist = Dist2D(bot, listener);

        if (!_gate.CanBotSpeak(bot->GetGUID(), bot->GetMapId(), listenerMapId, dist, cfg, now))
            return false;

        uint32 dedupedSeed = _gate.AvoidDuplicateVariant(listener->GetGUID(), variantSeed, 3u);
        char const* line = SelectLine(type, channel, dedupedSeed);
        if (!line)
            return false;

        _gate.RecordBotSpeech(bot->GetGUID(), cfg, now);
        _gate.RecordPlayerMessage(listener->GetGUID(), cfg, now, dedupedSeed);

        switch (channel)
        {
            case NarratorChannel::BotSay:
                bot->Say(line, LANG_UNIVERSAL);
                break;
            case NarratorChannel::BotYell:
                bot->Yell(line, LANG_UNIVERSAL);
                break;
            case NarratorChannel::BotWhisper:
                if (specificListener)
                    bot->Whisper(line, LANG_UNIVERSAL, specificListener);
                else
                    bot->Say(line, LANG_UNIVERSAL);
                break;
            case NarratorChannel::BotTextEmote:
                bot->TextEmote(line);
                break;
            default:
                return false;
        }

        return true;
    }
}
