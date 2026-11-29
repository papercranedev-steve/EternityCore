#include "Companions/CompanionSpellbook.h"
#include "Shared/ClassTraining.h"
#include "Player.h"
#include "SpellMgr.h"
#include "DBCStores.h"
#include "Database/DatabaseEnv.h"
#include <algorithm>
#include <map>
#include <memory>
#include <sstream>
#include <unordered_set>

namespace
{
    // one spell of the book: what he knows of its chain, and what he lacks of his level
    struct Entry
    {
        uint32 tab = 0;
        uint32 known = 0;
        uint8 knownRank = 0;
        uint32 unlearned = 0;
        uint8 unlearnedRank = 0;
        uint32 unlearnedLevel = 0;
        uint32 unlearnedCount = 0;
        uint32 cost = 0;
    };

    // a spell the client spellbook would list
    bool Shown(SpellEntry const* spell)
    {
        return spell && !spell->IsPassiveSpell() && !spell->HasAttribute(SPELL_ATTR_IS_TRADESKILL) &&
               sSpellMgr.GetSkillLineAbilityMapBoundsBySpellId(spell->Id).first !=
               sSpellMgr.GetSkillLineAbilityMapBoundsBySpellId(spell->Id).second;
    }

    // its spellbook tab: the class skill line it belongs to, 0 = general
    uint32 TabOf(uint32 spellId)
    {
        SkillLineAbilityMapBounds const bounds = sSpellMgr.GetSkillLineAbilityMapBoundsBySpellId(spellId);
        for (auto itr = bounds.first; itr != bounds.second; ++itr)
        {
            SkillLineEntry const* line = sSkillLineStore.LookupEntry(itr->second->skillId);
            if (line && line->categoryId == SKILL_CATEGORY_CLASS)
                return line->id;
        }
        return 0;
    }

    // class tabs in the talent trees' order (the client's), other class lines after them
    uint32 TabOrder(uint32 skill, uint32 classMask)
    {
        static std::map<uint32, std::map<uint32, uint32>> cache;    // class mask -> skill -> tab page
        auto found = cache.find(classMask);
        if (found == cache.end())
        {
            std::map<uint32, uint32>& order = cache[classMask];
            for (uint32 i = 0; i < sTalentStore.GetNumRows(); ++i)
            {
                TalentEntry const* talent = sTalentStore.LookupEntry(i);
                TalentTabEntry const* tab = talent ? sTalentTabStore.LookupEntry(talent->TalentTab) : nullptr;
                if (!tab || !(tab->ClassMask & classMask))
                    continue;
                if (uint32 const line = TabOf(talent->RankID[0]))
                    order.emplace(line, tab->tabpage);
            }
            found = cache.find(classMask);
        }
        auto itr = found->second.find(skill);
        return itr != found->second.end() ? itr->second : 100 + skill;
    }

    std::string Clean(std::string text)
    {
        for (char& c : text)
            if (c == ';' || c == '\n')
                c = ',';
        return text;
    }
}

namespace CompanionSpellbook
{
    void Lines(Player const* bot, uint32 guid, LocaleConstant locale, std::vector<std::string>& out)
    {
        // what he knows: online from the player, offline from the database
        std::vector<uint32> known;
        uint8 classId = 0;
        if (bot)
        {
            classId = bot->GetClass();
            for (auto const& itr : bot->GetSpellMap())
                if (itr.second.state != PLAYERSPELL_REMOVED && !itr.second.disabled && itr.second.active)
                    known.push_back(itr.first);
        }
        else
        {
            if (std::unique_ptr<QueryResult> who{ CharacterDatabase.PQuery("SELECT `class` FROM `characters` WHERE `guid` = %u", guid) })
                classId = who->Fetch()[0].GetUInt8();
            if (std::unique_ptr<QueryResult> result{ CharacterDatabase.PQuery(
                "SELECT `spell` FROM `character_spell` WHERE `guid` = %u AND `active` = 1 AND `disabled` = 0", guid) })
            {
                do
                    known.push_back(result->Fetch()[0].GetUInt32());
                while (result->NextRow());
            }
        }

        std::map<uint32, Entry> entries;     // first rank -> entry
        for (uint32 spellId : known)
        {
            SpellEntry const* spell = sSpellMgr.GetSpellEntry(spellId);
            if (!Shown(spell))
                continue;
            Entry& e = entries[sSpellMgr.GetFirstSpellInChain(spellId)];
            uint8 const rank = sSpellMgr.GetSpellRank(spellId);
            if (!e.known || rank > e.knownRank)
            {
                e.known = spellId;
                e.knownRank = rank;
                e.tab = TabOf(spellId);
            }
        }

        if (bot)
        {
            for (BotShared::ClassTraining::Unlearned const& lesson : BotShared::ClassTraining::UnlearnedUpToLevel(bot))
            {
                SpellEntry const* spell = sSpellMgr.GetSpellEntry(lesson.spellId);
                if (!Shown(spell))
                    continue;
                Entry& e = entries[sSpellMgr.GetFirstSpellInChain(lesson.spellId)];
                uint8 const rank = sSpellMgr.GetSpellRank(lesson.spellId);
                if (!e.unlearned || rank > e.unlearnedRank)
                {
                    e.unlearned = lesson.spellId;
                    e.unlearnedRank = rank;
                    e.unlearnedLevel = lesson.level;
                }
                ++e.unlearnedCount;
                e.cost += lesson.cost;
                if (!e.known)
                    e.tab = TabOf(lesson.spellId);
            }
        }

        uint32 const classMask = classId ? 1u << (classId - 1) : 0;
        struct Listed
        {
            uint32 first;
            Entry const* entry;
            uint32 level;
        };
        std::vector<Listed> listed;
        std::map<uint32, uint32> tabs;      // class tab skill -> order
        for (auto const& itr : entries)
        {
            SpellEntry const* first = sSpellMgr.GetSpellEntry(itr.first);
            listed.push_back({ itr.first, &itr.second, first ? first->spellLevel : 0 });
            if (itr.second.tab)
                tabs.emplace(itr.second.tab, TabOrder(itr.second.tab, classMask));
        }
        std::sort(listed.begin(), listed.end(), [](Listed const& a, Listed const& b)
        {
            return a.level != b.level ? a.level < b.level : a.first < b.first;
        });

        std::string const head = "PBCMV;" + std::to_string(guid) + ";";
        std::vector<std::pair<uint32, uint32>> tabOrder(tabs.begin(), tabs.end());
        std::sort(tabOrder.begin(), tabOrder.end(), [](auto const& a, auto const& b) { return a.second < b.second; });
        for (auto const& tab : tabOrder)
        {
            SkillLineEntry const* line = sSkillLineStore.LookupEntry(tab.first);
            char const* name = line ? line->name[locale] : nullptr;
            if (line && (!name || !*name))
                name = line->name[0];
            out.push_back(head + "T;" + std::to_string(tab.first) + ";" + Clean(name ? name : ""));
        }
        for (Listed const& l : listed)
        {
            Entry const& e = *l.entry;
            std::ostringstream ss;
            ss << head << "S;" << e.tab << ";" << e.known << ";" << uint32(e.knownRank) << ";" << e.unlearned << ";"
               << uint32(e.unlearnedRank) << ";" << e.unlearnedLevel << ";" << e.unlearnedCount << ";" << e.cost;
            out.push_back(ss.str());
        }
    }
}
