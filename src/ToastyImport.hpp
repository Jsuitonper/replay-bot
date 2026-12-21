#pragma once
#include "Macro.hpp"

// Lit les replays .ttr3 de ToastyReplay et les convertit en runs du bot.
namespace toasty_import {
    asp::fs::Path folder();
    // Cherche le replay de ce niveau (même ID, sinon même nom).
    std::optional<asp::fs::Path> findFor(GJGameLevel* level);
    geode::Result<Macro> convert(asp::fs::Path const& path);
    // ToastyReplay refixe le hasard ainsi avant chaque tick quand il est "verrouillé".
    uint32_t lockedSeed(uint32_t seed, int currentProgress);
}
