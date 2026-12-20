#include "Bot.hpp"
#include <Geode/utils/random.hpp>

using namespace geode::prelude;

constexpr uint32_t CHECK_INTERVAL = 60;
constexpr float DESYNC_TOLERANCE = 0.5f;

static void notify(std::string const& text, NotificationIcon icon) {
    Notification::create(text, icon)->show();
}

static uint32_t currentFrame(PlayLayer* layer) {
    return layer->m_gameState.m_currentProgress;
}

static bool isHolding(PlayerObject* player, int button) {
    if (!player) return false;
    auto it = player->m_holdingButtons.find(button);
    return it != player->m_holdingButtons.end() && it->second;
}

Bot& Bot::get() {
    static Bot instance;
    return instance;
}

std::string Bot::statusText() const {
    switch (m_state) {
        case State::Recording: return fmt::format("REC  {}", m_macro.inputs.size());
        case State::Playing:
            if (m_desyncPercent >= 0.f) return fmt::format("PLAY  desync at {:.1f}%", m_desyncPercent);
            return fmt::format("PLAY  {}/{}", m_nextInput, m_macro.inputs.size());
        default: return "";
    }
}

void Bot::setState(State state) {
    m_state = state;
    m_desyncPercent = -1.f;
    // Tout changement repart du début : une run à moitié jouée par le bot n'a pas de sens.
    m_restartQueued = true;
}

void Bot::toggleRecord() {
    auto layer = PlayLayer::get();
    if (!layer || layer->m_hasCompletedLevel) return;

    if (m_state == State::Recording) {
        setState(State::Off);
        m_restartQueued = false;  // la run en cours reste une vraie run
        notify("Recording stopped", NotificationIcon::Info);
        return;
    }
    if (Loader::get()->isModLoaded("syzzi.click_between_frames")) {
        notify("Disable Click Between Frames to record", NotificationIcon::Error);
        return;
    }
    m_macro = Macro {
        .levelID = layer->m_level->m_levelID.value(),
        .levelName = layer->m_level->m_levelName
    };
    setState(State::Recording);
    notify("Recording", NotificationIcon::Success);
}

void Bot::togglePlay() {
    auto layer = PlayLayer::get();
    if (!layer || layer->m_hasCompletedLevel) return;

    if (m_state == State::Playing) {
        setState(State::Off);
        notify("Replay stopped", NotificationIcon::Info);
        return;
    }
    // La run en mémoire d'abord, sinon celle du disque
    if (!m_macro.matches(layer->m_level) || !m_macro.completed) {
        auto loaded = Macro::load(layer->m_level);
        if (loaded) {
            m_macro = std::move(loaded).unwrap();
        }
        else if (!m_macro.matches(layer->m_level) || m_macro.inputs.empty()) {
            log::warn("No macro: {}", loaded.unwrapErr());
            notify("No recorded run for this level", NotificationIcon::Error);
            return;
        }
    }
    setState(State::Playing);
    notify("Replaying", NotificationIcon::Success);
}

void Bot::saveMacro() {
    if (m_macro.inputs.empty()) {
        notify("Nothing to save", NotificationIcon::Error);
        return;
    }
    if (auto res = m_macro.save(); !res) {
        log::error("Unable to save macro: {}", res.unwrapErr());
        notify("Unable to save the run", NotificationIcon::Error);
        return;
    }
    notify(fmt::format("Run saved ({} inputs)", m_macro.inputs.size()), NotificationIcon::Success);
}

void Bot::onLevelOpened() {
    m_state = State::Off;
    m_unsafe = false;
    m_restartQueued = false;
    m_optionsSaved = false;
}

void Bot::onLevelClosed() {
    onLevelOpened();
}

void Bot::beforeUpdate(PlayLayer* layer) {
    if (m_state != State::Off) {
        // Inputs uniquement sur les ticks entiers, pour que la run soit reproductible.
        if (!m_optionsSaved) {
            m_clickBetweenSteps = layer->m_clickBetweenSteps;
            m_clickOnSteps = layer->m_clickOnSteps;
            m_optionsSaved = true;
        }
        layer->m_clickBetweenSteps = false;
        layer->m_clickOnSteps = false;
    }
    else if (m_optionsSaved) {
        layer->m_clickBetweenSteps = m_clickBetweenSteps;
        layer->m_clickOnSteps = m_clickOnSteps;
        m_optionsSaved = false;
    }

    if (m_restartQueued) {
        m_restartQueued = false;
        layer->resetLevelFromStart();
    }
}

// Le hasard du jeu dépend du framerate. On le refixe à chaque tick pour que
// les random triggers donnent la même chose à l'enregistrement et au replay.
void Bot::seedRandom(uint64_t salt) const {
    uint64_t z = m_macro.seed + salt * 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    GameToolbox::fast_srand(z ^ (z >> 31));
}

void Bot::beforeReset(PlayLayer* layer) {
    m_resetting = true;
    if (m_state == State::Off) return;
    bool fromStart = !layer->m_checkpointArray || layer->m_checkpointArray->count() == 0;
    if (m_state == State::Recording && fromStart) {
        m_macro.seed = random::generate<uint64_t>();
    }
    seedRandom(~0ull);
}

void Bot::afterReset(PlayLayer* layer) {
    m_resetting = false;
    m_unsafe = m_state == State::Playing;
    if (m_state == State::Off) return;

    m_desyncPercent = -1.f;
    m_ticks = 0;
    m_queueCalls = 0;
    auto frame = currentFrame(layer);
    bool twoPlayer = layer->m_levelSettings && layer->m_levelSettings->m_twoPlayerMode;

    if (m_state == State::Recording) {
        m_macro.truncate(frame);
        // Bouton déjà maintenu (ou relâché) au moment du respawn
        auto count = m_macro.inputs.size();
        for (bool player1 : { true, false }) {
            if (!player1 && !twoPlayer) continue;
            auto player = player1 ? layer->m_player1 : layer->m_player2;
            for (int button = 1; button <= 3; button++) {
                bool held = isHolding(player, button);
                if (held != m_macro.isHeld(count, button, player1)) {
                    m_macro.inputs.push_back({ frame, static_cast<uint8_t>(button), player1, held });
                }
            }
        }
        return;
    }

    auto const& inputs = m_macro.inputs;
    auto const& checks = m_macro.checks;
    m_nextInput = std::ranges::lower_bound(inputs, frame, {}, &MacroInput::frame) - inputs.begin();
    m_nextCheck = std::ranges::lower_bound(checks, frame, {}, &MacroCheck::frame) - checks.begin();

    // Remet les boutons dans l'état attendu, même si le joueur en maintient un
    for (bool player1 : { true, false }) {
        if (!player1 && !twoPlayer) continue;
        auto player = player1 ? layer->m_player1 : layer->m_player2;
        for (int button = 1; button <= 3; button++) {
            bool expected = m_macro.isHeld(m_nextInput, button, player1);
            if (isHolding(player, button) != expected) press(layer, expected, button, player1);
        }
    }
}

void Bot::press(PlayLayer* layer, bool down, int button, bool player1) {
    m_injecting = true;
    layer->handleButton(down, button, player1);
    m_injecting = false;
}

void Bot::injectUntil(PlayLayer* layer, uint32_t frame) {
    auto const& inputs = m_macro.inputs;
    while (m_nextInput < inputs.size() && inputs[m_nextInput].frame <= frame) {
        auto input = inputs[m_nextInput++];
        press(layer, input.down, input.button, input.player1);
    }
}

bool Bot::onButton(PlayLayer* layer, bool down, int button, bool player1) {
    if (m_injecting) return true;
    if (m_state == State::Playing) return false;
    if (m_state == State::Recording && !m_resetting && button >= 1 && button <= 3) {
        m_macro.inputs.push_back({
            currentFrame(layer), static_cast<uint8_t>(button), player1, down
        });
    }
    return true;
}

// Le jeu traite ici les inputs du joueur : c'est l'endroit exact où les rejouer.
void Bot::onQueue(PlayLayer* layer) {
    if (m_state == State::Off) return;
    m_queueCalls++;
    if (m_state == State::Playing) injectUntil(layer, currentFrame(layer));
}

void Bot::beforeTick(PlayLayer* layer) {
    if (m_state == State::Off) return;
    m_ticks++;
    // Filet de sécurité si le jeu a sauté la file d'inputs pour ce tick
    if (m_state == State::Playing) injectUntil(layer, currentFrame(layer));
    seedRandom(currentFrame(layer));
}

void Bot::afterTick(PlayLayer* layer) {
    if (m_state == State::Off || !layer->m_player1 || layer->m_player1->m_isDead) return;
    auto frame = currentFrame(layer);
    auto pos = layer->m_player1->getPosition();

    if (m_state == State::Recording) {
        auto& checks = m_macro.checks;
        if (checks.empty() || frame >= checks.back().frame + CHECK_INTERVAL) {
            checks.push_back({ frame, pos.x, pos.y });
        }
        return;
    }

    auto const& checks = m_macro.checks;
    while (m_nextCheck < checks.size() && checks[m_nextCheck].frame < frame) m_nextCheck++;
    if (m_nextCheck >= checks.size() || checks[m_nextCheck].frame != frame) return;

    auto const& check = checks[m_nextCheck++];
    if (m_desyncPercent >= 0.f) return;
    if (std::abs(check.x - pos.x) > DESYNC_TOLERANCE || std::abs(check.y - pos.y) > DESYNC_TOLERANCE) {
        m_desyncPercent = layer->getCurrentPercent();
        log::warn(
            "Desync at {:.2f}% (frame {}): expected ({:.3f}, {:.3f}), got ({:.3f}, {:.3f}), input {}/{}, {} ticks, {} queue calls",
            m_desyncPercent, frame, check.x, check.y, pos.x, pos.y,
            m_nextInput, m_macro.inputs.size(), m_ticks, m_queueCalls
        );
    }
}

void Bot::onComplete(PlayLayer* layer) {
    log::info(
        "Level complete, state {}: {} inputs, {} ticks, {} queue calls, desync {:.2f}",
        static_cast<int>(m_state), m_macro.inputs.size(), m_ticks, m_queueCalls, m_desyncPercent
    );
    if (m_state != State::Recording) return;
    m_macro.completed = true;
    m_state = State::Off;
    saveMacro();
}
