#include "Bot.hpp"
#include "ToastyImport.hpp"
#include <Geode/utils/random.hpp>

using namespace geode::prelude;

// En dessous : même position. Au dessus du max : ce n'est plus la même run.
constexpr float FIX_MIN = 0.001f;
constexpr float FIX_MAX = 30.f;

static void notify(std::string const& text, NotificationIcon icon) {
    Notification::create(text, icon)->show();
}

static uint32_t currentFrame(PlayLayer* layer) {
    return layer->m_gameState.m_currentProgress;
}

static bool isTwoPlayer(PlayLayer* layer) {
    return layer->m_levelSettings && layer->m_levelSettings->m_twoPlayerMode;
}

static bool isHolding(PlayerObject* player, int button) {
    if (!player) return false;
    auto it = player->m_holdingButtons.find(button);
    return it != player->m_holdingButtons.end() && it->second;
}

static MacroAnchor makeAnchor(PlayerObject* player, uint32_t frame) {
    auto pos = player->getPosition();
    return {
        frame, pos.x, pos.y, player->getRotation(), player->m_yVelocity, player->m_platformerXVelocity
    };
}

Bot& Bot::get() {
    static Bot instance;
    return instance;
}

std::string Bot::statusText() const {
    if (m_state == State::Recording) {
        auto text = fmt::format("REC  {}", m_macro.inputs.size());
        if (m_frozen) return text + "  frozen";
        if (m_slow) return text + fmt::format("  x{:.2f}", this->speed());
        return text;
    }
    if (m_state == State::Playing) {
        if (m_desyncPercent >= 0.f) return fmt::format("PLAY  desync at {:.1f}%", m_desyncPercent);
        return fmt::format("PLAY  {}/{}", m_nextInput, m_macro.inputs.size());
    }
    return "";
}

// ---------------------------------------------------------------- Vitesse

float Bot::speed() const {
    if (m_state != State::Recording || !m_slow) return 1.f;
    return static_cast<float>(Mod::get()->getSettingValue<double>("slow-speed"));
}

void Bot::applyAudio() {
    // Ne touche à rien tant que le ralenti n'a pas servi : d'autres mods règlent aussi la hauteur du son.
    bool needed = m_frozen || this->speed() != 1.f;
    if (!needed && !m_audioChanged) return;
    m_audioChanged = needed;

    auto engine = FMODAudioEngine::sharedEngine();
    FMOD::ChannelGroup* master = nullptr;
    if (!engine || !engine->m_system || engine->m_system->getMasterChannelGroup(&master) != FMOD_OK) return;
    master->setPitch(this->speed());
    master->setPaused(m_frozen);
}

void Bot::toggleSlow() {
    if (m_state != State::Recording) {
        notify("Slow motion only works while recording", NotificationIcon::Info);
        return;
    }
    m_slow = !m_slow;
    this->applyAudio();
}

void Bot::stepFrame() {
    if (m_state != State::Recording) return;
    if (m_frozen) m_steps++;
    m_frozen = true;
    this->applyAudio();
}

void Bot::resumeTime() {
    m_frozen = false;
    m_steps = 0;
    this->applyAudio();
}

// ---------------------------------------------------------------- Commandes

void Bot::setState(State state) {
    m_state = state;
    m_desyncPercent = -1.f;
    // Tout changement repart du début : une run à moitié jouée par le bot n'a pas de sens.
    m_restartQueued = true;
    this->resumeTime();
}

void Bot::toggleRecord() {
    auto layer = PlayLayer::get();
    if (!layer || layer->m_hasCompletedLevel) return;

    if (m_state == State::Recording) {
        setState(State::Off);
        m_restartQueued = false;  // le joueur garde la main sur sa tentative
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
        this->stop(true);
        notify("Replay stopped", NotificationIcon::Info);
        return;
    }
    if (this->startPlayback()) notify("Replaying", NotificationIcon::Success);
}

bool Bot::startPlayback() {
    auto layer = PlayLayer::get();
    if (!layer) return false;

    // La run terminée en mémoire d'abord, sinon celle du disque, sinon un replay ToastyReplay
    if (!m_macro.matches(layer->m_level) || !m_macro.completed) {
        auto loaded = Macro::load(layer->m_level);
        if (loaded) {
            m_macro = std::move(loaded).unwrap();
        }
        else if (!m_macro.matches(layer->m_level) || m_macro.inputs.empty()) {
            log::info("No macro: {}", loaded.unwrapErr());
            this->importToasty(false);
            if (!m_macro.matches(layer->m_level) || m_macro.inputs.empty()) {
                notify("No recorded run for this level", NotificationIcon::Error);
                return false;
            }
        }
    }
    setState(State::Playing);
    return true;
}

void Bot::stop(bool restart) {
    setState(State::Off);
    m_restartQueued = restart;
}

void Bot::importToasty(bool replace) {
    auto layer = PlayLayer::get();
    if (!layer) return;
    auto path = toasty_import::findFor(layer->m_level);
    if (!path) {
        if (replace) notify("No ToastyReplay replay for this level", NotificationIcon::Error);
        return;
    }
    auto converted = toasty_import::convert(*path);
    if (!converted) {
        log::error("Import failed for {}: {}", path->string(), converted.unwrapErr());
        notify("Unable to import: " + converted.unwrapErr(), NotificationIcon::Error);
        return;
    }
    m_macro = std::move(converted).unwrap();
    // Le niveau en cours fait foi, même si le replay avait un autre nom ou ID 0.
    m_macro.levelID = layer->m_level->m_levelID.value();
    m_macro.levelName = layer->m_level->m_levelName;
    if (auto res = m_macro.save(); !res) log::error("Unable to save the import: {}", res.unwrapErr());
    notify("ToastyReplay run imported", NotificationIcon::Success);
    if (replace && m_state == State::Playing) setState(State::Playing);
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

// ---------------------------------------------------------------- Déroulement du niveau

void Bot::reset() {
    m_state = State::Off;
    m_unsafe = false;
    m_timeCheated = false;
    m_restartQueued = false;
    m_optionsSaved = false;
    this->resumeTime();
}

bool Bot::beforeUpdate(PlayLayer* layer, float& dt) {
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

    if (m_state == State::Recording && (m_frozen || this->speed() < 1.f)) {
        m_timeCheated = true;
        m_unsafe = true;
    }
    if (!m_frozen) return true;
    if (m_steps <= 0) return false;
    m_steps--;
    dt = 1.f / 240.f;
    return true;
}

// Le hasard du jeu dépend du framerate. On le refixe à chaque tick pour que
// les random triggers donnent la même chose à l'enregistrement et au replay.
void Bot::seedRandom(uint64_t salt) const {
    if (m_macro.toastyRng) {
        if (auto layer = PlayLayer::get()) {
            GameToolbox::fast_srand(toasty_import::lockedSeed(m_macro.toastySeed, layer->m_gameState.m_currentProgress));
        }
        return;
    }
    uint64_t z = m_macro.seed + salt * 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    GameToolbox::fast_srand(z ^ (z >> 31));
}

void Bot::beforeReset(PlayLayer* layer) {
    m_resetting = true;
    m_fromStart = !layer->m_checkpointArray || layer->m_checkpointArray->count() == 0;
    if (m_state == State::Off) return;
    if (m_state == State::Recording && m_fromStart) {
        m_macro.seed = random::generate<uint64_t>();
    }
    seedRandom(~0ull);
}

void Bot::afterReset(PlayLayer* layer) {
    m_resetting = false;
    if (m_fromStart) m_timeCheated = false;
    m_unsafe = m_state == State::Playing || m_timeCheated;
    if (m_state == State::Off) return;

    m_desyncPercent = -1.f;
    m_ticks = 0;
    m_fixes = 0;
    m_biggestFix = 0.f;
    m_calibrationSamples = 0;
    std::fill(std::begin(m_shiftError), std::end(m_shiftError), 0.f);
    std::fill(std::begin(m_velocityError), std::end(m_velocityError), 0.f);
    std::fill(std::begin(m_shiftSamples), std::end(m_shiftSamples), 0);
    if (m_state == State::Playing && m_macro.toastyRng) seedRandom(0);
    auto frame = currentFrame(layer);
    bool twoPlayer = isTwoPlayer(layer);

    if (m_state == State::Recording) m_macro.truncate(frame);

    auto indexOf = [frame](auto const& list) -> size_t {
        auto it = std::lower_bound(list.begin(), list.end(), frame, [](auto const& e, uint32_t f) { return e.frame < f; });
        return it - list.begin();
    };
    m_nextInput = indexOf(m_macro.inputs);
    m_nextAnchor1 = indexOf(m_macro.anchors1);
    m_nextAnchor2 = indexOf(m_macro.anchors2);
    m_nextCheck = indexOf(m_macro.checks);

    for (bool player1 : { true, false }) {
        if (!player1 && !twoPlayer) continue;
        auto player = player1 ? layer->m_player1 : layer->m_player2;
        for (int button = 1; button <= 3; button++) {
            bool held = isHolding(player, button);
            bool expected = m_macro.isHeld(m_nextInput, button, player1, twoPlayer);
            if (held == expected) continue;
            if (m_state == State::Recording) {
                // Bouton déjà maintenu (ou relâché) au moment du respawn
                m_macro.inputs.push_back({ frame, static_cast<uint8_t>(button), player1, held });
            }
            else {
                press(layer, expected, button, player1);
            }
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
    if (m_state == State::Off || layer->m_hasCompletedLevel) return;
    if (!layer->m_player1 || layer->m_player1->m_isDead) return;
    auto frame = currentFrame(layer);
    bool dual = layer->m_gameState.m_isDualMode && layer->m_player2;

    if (m_state == State::Recording) {
        auto add = [frame](std::vector<MacroAnchor>& list, PlayerObject* player) {
            if (list.empty() || list.back().frame < frame) list.push_back(makeAnchor(player, frame));
        };
        add(m_macro.anchors1, layer->m_player1);
        if (dual) add(m_macro.anchors2, layer->m_player2);
        return;
    }

    if (m_macro.anchors1.empty()) {
        this->followChecks(layer);
        return;
    }
    if (m_macro.anchorShift == Macro::UNKNOWN_SHIFT) {
        this->calibrate(layer);
        return;
    }
    this->follow(layer, layer->m_player1, m_macro.anchors1, m_nextAnchor1);
    if (dual) this->follow(layer, layer->m_player2, m_macro.anchors2, m_nextAnchor2);
}

void Bot::reportDesync(PlayLayer* layer, float dx, float dy) {
    if (m_desyncPercent >= 0.f) return;
    m_desyncPercent = layer->getCurrentPercent();
    log::warn(
        "Desync at {:.2f}% (frame {}): off by ({:.3f}, {:.3f}), input {}/{}, {} fixes before",
        m_desyncPercent, currentFrame(layer), dx, dy, m_nextInput, m_macro.inputs.size(), m_fixes
    );
}

// Remet le joueur sur la trajectoire enregistrée. Après un checkpoint de practice,
// le jeu peut être décalé d'une fraction d'unité : sans ça, l'écart grandit.
// Les positions de ToastyReplay ne sont pas datées comme les nôtres : on cherche le
// décalage qui colle parfaitement au début de la run, avant de corriger quoi que ce soit.
void Bot::calibrate(PlayLayer* layer) {
    auto const& anchors = m_macro.anchors1;
    auto player = layer->m_player1;
    auto frame = static_cast<int64_t>(currentFrame(layer));
    auto pos = player->getPosition();
    bool counted = false;
    for (size_t i = 0; i < std::size(SHIFTS); i++) {
        auto target = frame + SHIFTS[i];
        auto it = std::lower_bound(anchors.begin(), anchors.end(), target, [](MacroAnchor const& a, int64_t f) { return a.frame < f; });
        // Il manque parfois une position : on saute simplement ce tick.
        if (it == anchors.end() || it->frame != target) continue;
        m_shiftSamples[i]++;
        m_shiftError[i] = std::max(m_shiftError[i], std::max(std::abs(it->x - pos.x), std::abs(it->y - pos.y)));
        m_velocityError[i] = std::max(m_velocityError[i], static_cast<float>(std::abs(it->yVelocity - player->m_yVelocity)));
        counted = true;
    }
    if (!counted || ++m_calibrationSamples < 120) return;

    size_t best = 0;
    for (size_t i = 0; i < std::size(SHIFTS); i++) {
        if (m_shiftSamples[i] < 60) m_shiftError[i] = 1e9f;
        if (m_shiftError[i] < m_shiftError[best]) best = i;
    }
    auto summary = fmt::format("{}", fmt::join(std::vector<float>(std::begin(m_shiftError), std::end(m_shiftError)), ", "));
    if (m_shiftError[best] > 0.01f || m_velocityError[best] > 0.01f) {
        // Pas de correspondance exacte : on rejoue les inputs seuls, sans corriger.
        log::warn("Imported anchors don't match (errors {}, velocity {:.4f}): inputs only", summary, m_velocityError[best]);
        m_macro.anchors1.clear();
        m_macro.anchors2.clear();
        m_macro.anchorShift = 0;
    }
    else {
        m_macro.anchorShift = -SHIFTS[best];
        log::info("Imported anchors aligned with shift {} (errors {})", m_macro.anchorShift, summary);
        for (auto* list : { &m_macro.anchors1, &m_macro.anchors2 }) {
            for (auto& anchor : *list) anchor.frame = static_cast<uint32_t>(static_cast<int64_t>(anchor.frame) + m_macro.anchorShift);
        }
    }
    if (auto res = m_macro.save(); !res) log::error("Unable to save the calibration: {}", res.unwrapErr());
    // Reprend le suivi au bon endroit
    auto index = [frame](auto const& list) -> size_t {
        return std::lower_bound(list.begin(), list.end(), static_cast<uint32_t>(frame + 1), [](auto const& a, uint32_t f) { return a.frame < f; }) - list.begin();
    };
    m_nextAnchor1 = index(m_macro.anchors1);
    m_nextAnchor2 = index(m_macro.anchors2);
}

void Bot::follow(PlayLayer* layer, PlayerObject* player, std::vector<MacroAnchor> const& anchors, size_t& next) {
    auto frame = currentFrame(layer);
    while (next < anchors.size() && anchors[next].frame < frame) next++;
    if (next >= anchors.size() || anchors[next].frame != frame) return;
    auto const& anchor = anchors[next++];

    auto pos = player->getPosition();
    float dx = anchor.x - pos.x, dy = anchor.y - pos.y;
    float distance = std::max(std::abs(dx), std::abs(dy));
    bool sameSpeed = std::abs(anchor.yVelocity - player->m_yVelocity) < FIX_MIN &&
        (!player->m_isPlatformer || std::abs(anchor.xVelocity - player->m_platformerXVelocity) < FIX_MIN);
    if (distance < FIX_MIN && sameSpeed) return;
    if (distance > FIX_MAX) return this->reportDesync(layer, dx, dy);

    if (m_fixes++ == 0) {
        log::info("First fix at {:.2f}% (frame {}): ({:.4f}, {:.4f})", layer->getCurrentPercent(), frame, dx, dy);
    }
    m_biggestFix = std::max(m_biggestFix, distance);
    if (distance >= FIX_MIN) {
        player->setPosition({ anchor.x, anchor.y });
        player->setRotation(anchor.rotation);
    }
    player->m_yVelocity = anchor.yVelocity;
    if (player->m_isPlatformer) player->m_platformerXVelocity = anchor.xVelocity;
}

// Runs de la v0.1 : seulement des positions espacées, donc correction approximative.
void Bot::followChecks(PlayLayer* layer) {
    auto const& checks = m_macro.checks;
    auto frame = currentFrame(layer);
    while (m_nextCheck < checks.size() && checks[m_nextCheck].frame < frame) m_nextCheck++;
    if (m_nextCheck >= checks.size() || checks[m_nextCheck].frame != frame) return;
    auto const& check = checks[m_nextCheck++];

    auto pos = layer->m_player1->getPosition();
    float dx = check.x - pos.x, dy = check.y - pos.y;
    float distance = std::max(std::abs(dx), std::abs(dy));
    if (distance < 0.01f) return;
    if (distance > 5.f) return this->reportDesync(layer, dx, dy);
    m_fixes++;
    m_biggestFix = std::max(m_biggestFix, distance);
    layer->m_player1->setPosition({ check.x, check.y });
}

void Bot::onComplete(PlayLayer* layer) {
    log::info(
        "Level complete, state {}: {} inputs, {} ticks, {} fixes, biggest {:.4f}, desync {:.2f}",
        static_cast<int>(m_state), m_macro.inputs.size(), m_ticks, m_fixes, m_biggestFix, m_desyncPercent
    );
    if (m_state != State::Recording) return;
    m_macro.completed = true;
    m_state = State::Off;
    this->resumeTime();
    this->saveMacro();
}
