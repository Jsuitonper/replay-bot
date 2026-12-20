#pragma once
#include "Macro.hpp"

class Bot {
public:
    enum class State { Off, Recording, Playing };

    static Bot& get();

    State state() const { return m_state; }
    bool isInjecting() const { return m_injecting; }
    // Vrai dès que le bot a joué pendant cette tentative : rien ne doit être sauvegardé.
    bool isUnsafe() const { return m_unsafe; }
    Macro const& macro() const { return m_macro; }
    std::string statusText() const;

    // Commandes (touches ou menu pause)
    void toggleRecord();
    void togglePlay();
    void saveMacro();

    // Appelées par les hooks
    void onLevelOpened();
    void onLevelClosed();
    void beforeUpdate(PlayLayer* layer);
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
    size_t m_nextCheck = 0;
    bool m_injecting = false;
    bool m_resetting = false;
    bool m_unsafe = false;
    bool m_restartQueued = false;
    float m_desyncPercent = -1.f;
    uint32_t m_ticks = 0;
    uint32_t m_queueCalls = 0;

    // Options de clic du joueur, remises en place quand le bot s'arrête
    bool m_optionsSaved = false;
    bool m_clickBetweenSteps = false;
    bool m_clickOnSteps = false;

    void setState(State state);
    void injectUntil(PlayLayer* layer, uint32_t frame);
    void press(PlayLayer* layer, bool down, int button, bool player1);
    void seedRandom(uint64_t salt) const;
};
