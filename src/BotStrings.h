#ifndef COA_BOT_STRINGS_H
#define COA_BOT_STRINGS_H

#include <string>
#include <string_view>

// Central Chinese localization for player-facing text sent by the companion module
// (BotMgr replies, bot chatter, class/role feedback). The Chinese output strings live in
// BotStrings.cpp; code keeps the English source literal and wraps it with Tr().
// Unknown text is returned unchanged, so wiring a new message is never a crash risk.
namespace BotStrings
{
    // Returns the Chinese text for a known English literal, or the input itself.
    char const* Tr(char const* text);
    std::string Tr(std::string const& text);
}
#endif
