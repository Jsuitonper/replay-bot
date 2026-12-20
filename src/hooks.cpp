#include "Bot.hpp"
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GJGameLevel.hpp>
#include <Geode/modify/PlayLayer.hpp>

using namespace geode::prelude;

static PlayLayer* asPlayLayer(GJBaseGameLayer* layer) {
    auto play = PlayLayer::get();
    return static_cast<GJBaseGameLayer*>(play) == layer ? play : nullptr;
}

class $modify(BotGameLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("GJBaseGameLayer::handleButton", Priority::First);
    }

    void update(float dt) {
        if (auto play = asPlayLayer(this)) Bot::get().beforeUpdate(play);
        GJBaseGameLayer::update(dt);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (auto play = asPlayLayer(this)) {
            if (!Bot::get().onButton(play, down, button, isPlayer1)) return;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processQueuedButtons(float dt, bool clearInputQueue) {
        if (auto play = asPlayLayer(this)) Bot::get().onQueue(play);
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto play = asPlayLayer(this);
        if (play) Bot::get().beforeTick(play);
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        if (play) Bot::get().afterTick(play);
    }
};

class $modify(BotPlayLayer, PlayLayer) {
    struct Fields {
        Label* m_status = nullptr;
        std::string m_statusText;
        bool m_testModeForced = false;
    };

    // Avant les autres mods : eux aussi doivent voir que la run est faite par un bot.
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("PlayLayer::levelComplete", Priority::First);
        (void)self.setHookPriorityPre("PlayLayer::destroyPlayer", Priority::First);
        (void)self.setHookPriorityPre("PlayLayer::resetLevel", Priority::First);
    }

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        Bot::get().onLevelOpened();
        if (!PlayLayer::init(level, dontCreateObjects)) return false;

        auto status = Label::create("", "bigFont.fnt");
        status->setID("status-label"_spr);
        status->setAnchorPoint({ 0.f, 1.f });
        status->setPosition(5.f, CCDirector::get()->getWinSize().height - 5.f);
        status->setScale(.35f);
        status->setOpacity(150);
        status->setZOrder(100);
        this->addChild(status);
        m_fields->m_status = status;
        return true;
    }

    // Le jeu n'enregistre aucune progression en test mode.
    void protectSave() {
        if (!Bot::get().isUnsafe() || m_isTestMode) return;
        m_isTestMode = true;
        m_fields->m_testModeForced = true;
    }

    void resetLevel() {
        if (m_fields->m_testModeForced) {
            m_isTestMode = false;
            m_fields->m_testModeForced = false;
        }
        Bot::get().beforeReset(this);
        PlayLayer::resetLevel();
        Bot::get().afterReset(this);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (object != m_anticheatSpike) this->protectSave();
        PlayLayer::destroyPlayer(player, object);
    }

    void levelComplete() {
        this->protectSave();
        PlayLayer::levelComplete();
        Bot::get().onComplete(this);
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);

        auto status = m_fields->m_status;
        if (!status) return;
        auto text = Mod::get()->getSettingValue<bool>("show-label") ? Bot::get().statusText() : "";
        if (text == m_fields->m_statusText) return;
        m_fields->m_statusText = text;
        status->setText(text);
        status->setColor(
            Bot::get().state() == Bot::State::Recording ? ccColor3B { 255, 90, 90 } : ccColor3B { 120, 255, 120 }
        );
    }

    void onQuit() {
        Bot::get().onLevelClosed();
        PlayLayer::onQuit();
    }
};

// Deuxième sécurité : aucun pourcentage sauvegardé pour une run du bot.
class $modify(BotGameLevel, GJGameLevel) {
    void savePercentage(int percent, bool isPracticeMode, int clicks, int attempts, bool isChkValid) {
        auto play = PlayLayer::get();
        if (play && play->m_level == this && Bot::get().isUnsafe()) return;
        GJGameLevel::savePercentage(percent, isPracticeMode, clicks, attempts, isChkValid);
    }
};
