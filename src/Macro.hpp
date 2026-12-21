#pragma once
#include <Geode/Geode.hpp>

struct MacroInput {
    uint32_t frame;  // m_gameState.m_currentProgress au moment de l'input
    uint8_t button;  // 1 = saut, 2 = gauche, 3 = droite
    bool player1;
    bool down;
};

// Trajectoire exacte du joueur, relevée à chaque tick.
struct MacroAnchor {
    uint32_t frame;
    float x;
    float y;
    float rotation;
    double yVelocity;
    double xVelocity;  // plateformer uniquement
};
static_assert(sizeof(MacroAnchor) == 32);

// Ancien format (v0.1) : une position tous les 30 ticks, sans vitesse.
struct MacroCheck {
    uint32_t frame;
    float x;
    float y;
};

struct Macro {
    int levelID = 0;
    std::string levelName;
    uint64_t seed = 0;
    bool completed = false;
    // Runs importées de ToastyReplay
    static constexpr int UNKNOWN_SHIFT = 1000;
    bool toastyRng = false;
    uint32_t toastySeed = 0;
    int anchorShift = 0;  // décalage entre leurs positions et nos ticks, trouvé au premier replay
    std::string source = "replay-bot";
    std::vector<MacroInput> inputs;
    std::vector<MacroAnchor> anchors1;
    std::vector<MacroAnchor> anchors2;
    std::vector<MacroCheck> checks;

    bool matches(GJGameLevel* level) const;
    void truncate(uint32_t frame);
    // État (appuyé ou non) d'un bouton après les `count` premiers inputs.
    // Hors mode 2 joueurs, les deux touches commandent le même joueur.
    bool isHeld(size_t count, int button, bool player1, bool twoPlayer) const;

    geode::Result<> save() const;
    static geode::Result<Macro> load(GJGameLevel* level);
    static asp::fs::Path folder();
    static asp::fs::Path pathFor(int levelID, std::string const& levelName);
    static std::string safeName(std::string const& name);
};
