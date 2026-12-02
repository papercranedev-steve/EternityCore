#include "Commander/Perception/Values/TopUpPlan.h"
#include <algorithm>

namespace Commander
{
namespace TopUpPlan
{
    namespace
    {
        float PerMana(Cast const& c)
        {
            return c.mana > 0.0f ? c.heal / c.mana : 1.0e9f;
        }

        struct Search
        {
            std::vector<Cast> const& options;
            std::vector<size_t> const& usable;
            float missing;
            uint32_t maxCasts;
            std::vector<size_t> current;
            Result best;

            // Combinations with repetition in `usable` order from `from` on.
            void Run(size_t from, float heal, float mana, bool periodicUsed)
            {
                if (!current.empty() &&
                    (heal > best.heal + 0.5f || (heal > best.heal - 0.5f && mana < best.mana)))
                {
                    best.casts = current;
                    best.heal = heal;
                    best.mana = mana;
                }
                if (current.size() >= maxCasts)
                    return;
                for (size_t i = from; i < usable.size(); ++i)
                {
                    Cast const& c = options[usable[i]];
                    if (c.periodic && periodicUsed)
                        continue;
                    if (heal + c.heal > missing)
                        continue;
                    current.push_back(usable[i]);
                    // (a HoT not again: the next one starts after it)
                    Run(c.periodic ? i + 1 : i, heal + c.heal, mana + c.mana, periodicUsed || c.periodic);
                    current.pop_back();
                }
            }
        };
    }

    Result Choose(std::vector<Cast> const& options, Request const& request)
    {
        Result none;
        if (request.missing <= 0.0f || !request.maxCasts)
            return none;
        std::vector<size_t> fit;
        float bestPerMana = 0.0f;
        for (size_t i = 0; i < options.size(); ++i)
        {
            Cast const& c = options[i];
            if (c.heal <= 0.0f || c.heal > request.missing || (request.instantOnly && !c.instant))
                continue;
            fit.push_back(i);
            bestPerMana = std::max(bestPerMana, PerMana(c));
        }
        std::vector<size_t> usable;
        for (size_t i : fit)
            if (PerMana(options[i]) >= bestPerMana * MIN_PER_MANA_SHARE)
                usable.push_back(i);
        if (usable.empty())
            return none;

        Search s{ options, usable, request.missing, request.maxCasts, {}, {} };
        s.best.heal = 0.0f;
        s.best.mana = 0.0f;
        s.Run(0, 0.0f, 0.0f, false);
        std::stable_sort(s.best.casts.begin(), s.best.casts.end(),
            [&options](size_t a, size_t b) { return options[a].heal > options[b].heal; });
        return s.best;
    }
}
}
