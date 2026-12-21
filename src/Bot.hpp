#pragma once
#include "Macro.hpp"

class Bot {
public:
    enum class State { Off, Recording, Playing };

    static Bot& get();

    State state() const { return m_state; }
    // Vrai dès que le bot a joué ou que le ralenti a servi : rien ne doit être sauvegardé.
    bool isUnsafe() const { return m_unsafe; }
    Macro const& macro() const { return m_macro; }
    std::string statusText() const;
    float speed() const;

    // Commandes (touches ou menu pause)
    void toggleRecord();
    void togglePlay();
    bool startPlayback();  // false s'il n'y a pas de run pour ce niveau
    void stop(bool restart);
    void saveMacro();
    void importToasty(bool replace);
    void toggleSlow();
    void stepFrame();   // fige le jeu, puis avance d'un tick à chaque appel
    void resumeTime();

    // Appelées par les hooks
    void reset();
    bool beforeUpdate(PlayLayer* layer, float& dt);  // false si le jeu est figé
    void beforeReset(PlayLayer* layer);
    void afterReset(PlayLayer* layer);
    void onQueue(PlayLayer* layer);
    void beforeTick(PlayLayer* layer);
    void afterTick(PlayLayer* layer);
    void onComplete(PlayLayer* layer);
    // Renvoie false si l'input doit être ignoré.
    bool onButton(PlayLayer* layer, bool down, int button, bool player1);

private:
    State m_state = State::Off;
    Macro m_macro;
    size_t m_nextInput = 0;
    size_t m_nextAnchor1 = 0;
    size_t m_nextAnchor2 = 0;
    size_t m_nextCheck = 0;
    bool m_injecting = false;
    bool m_resetting = false;
    bool m_fromStart = true;
    bool m_unsafe = false;
    bool m_restartQueued = false;

    bool m_slow = false;
    bool m_frozen = false;
    int m_steps = 0;
    bool m_timeCheated = false;
    bool m_audioChanged = false;

    float m_desyncPercent = -1.f;
    uint32_t m_ticks = 0;
    uint32_t m_fixes = 0;
    float m_biggestFix = 0.f;

    // Calibrage des positions d'une run importée
    static constexpr int SHIFTS[] = { -6, -4, -2, 0, 2, 4, 6 };
    int m_calibrationSamples = 0;
    float m_shiftError[std::size(SHIFTS)] = {};
    float m_velocityError[std::size(SHIFTS)] = {};
    int m_shiftSamples[std::size(SHIFTS)] = {};

    // Options de clic du joueur, remises en place quand le bot s'arrête
    bool m_optionsSaved = false;
    bool m_clickBetweenSteps = false;
    bool m_clickOnSteps = false;

    void setState(State state);
    void injectUntil(PlayLayer* layer, uint32_t frame);
    void press(PlayLayer* layer, bool down, int button, bool player1);
    void seedRandom(uint64_t salt) const;
    void follow(PlayLayer* layer, PlayerObject* player, std::vector<MacroAnchor> const& anchors, size_t& next);
    void followChecks(PlayLayer* layer);
    void calibrate(PlayLayer* layer);
    void reportDesync(PlayLayer* layer, float dx, float dy);
    void applyAudio();
};
