#include "Bot.hpp"
#include "Exporter.hpp"
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/Popup.hpp>

using namespace geode::prelude;

class BotPopup : public Popup {
    Ref<PauseLayer> m_pauseLayer;

    bool init(PauseLayer* pauseLayer) {
        if (!Popup::init(260.f, 245.f)) return false;
        m_pauseLayer = pauseLayer;
        this->setTitle("Replay Bot");

        auto& bot = Bot::get();
        auto level = PlayLayer::get()->m_level;
        auto info = bot.macro().matches(level) && !bot.macro().inputs.empty()
            ? fmt::format("Run in memory: {} inputs{}", bot.macro().inputs.size(), bot.macro().completed ? "" : " (incomplete)")
            : Macro::pathFor(level->m_levelID.value(), level->m_levelName).exists()
            ? std::string("A saved run exists for this level")
            : std::string("No run for this level yet");
        auto label = Label::create(info, "chatFont.fnt");
        label->setScale(.7f);
        label->setPosition(m_mainLayer->getContentWidth() / 2, 200.f);
        m_mainLayer->addChild(label);

        auto menu = CCMenu::create();
        menu->setContentSize({ 220.f, 175.f });
        menu->setAnchorPoint({ .5f, .5f });
        menu->ignoreAnchorPointForPosition(false);
        menu->setPosition(m_mainLayer->getContentWidth() / 2, 98.f);
        menu->setLayout(ColumnLayout::create()->setAxisReverse(true)->setGap(6.f));

        this->addButton(menu, bot.state() == Bot::State::Recording ? "Stop recording" : "Record", [this] {
            Bot::get().toggleRecord();
            this->resumeGame();
        });
        this->addButton(menu, bot.state() == Bot::State::Playing ? "Stop replay" : "Replay", [this] {
            Bot::get().togglePlay();
            this->resumeGame();
        });
        this->addButton(menu, "Export MP4", [this] {
            Exporter::get().start();
            this->resumeGame();
        });
        this->addButton(menu, "Settings", [] { openSettingsPopup(Mod::get()); });
        this->addButton(menu, "Import ToastyReplay", [] { Bot::get().importToasty(true); });
        this->addButton(menu, "Save run", [] { Bot::get().saveMacro(); });

        m_mainLayer->addChild(menu);
        menu->updateLayout();
        return true;
    }

    void addButton(CCMenu* menu, char const* text, std::function<void()> callback) {
        auto sprite = ButtonSprite::create(text, "bigFont.fnt", "GJ_button_01.png", .8f);
        sprite->setScale(.65f);
        menu->addChild(CCMenuItemExt::createSpriteExtra(
            sprite, [callback = std::move(callback)](CCMenuItemSpriteExtra*) { callback(); }
        ));
    }

    void resumeGame() {
        auto pauseLayer = m_pauseLayer;
        this->onClose(nullptr);
        if (pauseLayer) pauseLayer->onResume(nullptr);
    }

public:
    static BotPopup* create(PauseLayer* pauseLayer) {
        auto ret = new BotPopup();
        if (ret->init(pauseLayer)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(BotPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto menu = this->getChildByIDRecursive("right-button-menu");
        if (!menu || !PlayLayer::get()) return;

        auto sprite = ButtonSprite::create("Bot", "bigFont.fnt", "GJ_button_02.png", .8f);
        sprite->setScale(.6f);
        auto button = CCMenuItemExt::createSpriteExtra(sprite, [this](CCMenuItemSpriteExtra*) {
            if (auto popup = BotPopup::create(this)) popup->show();
        });
        button->setID("bot-button"_spr);
        menu->addChild(button);
        menu->updateLayout();
    }
};

static bool canUseKeys() {
    auto play = PlayLayer::get();
    return play && !play->m_isPaused && !Exporter::get().isActive();
}

static void onKey(char const* setting, void (Bot::*action)(), bool canRepeat = false) {
    listenForKeybindSettingPresses(setting, [action, canRepeat](Keybind const&, bool down, bool repeat, double) {
        if (!down || (repeat && !canRepeat) || !canUseKeys()) return ListenerResult::Propagate;
        (Bot::get().*action)();
        return ListenerResult::Stop;
    });
}

$on_mod(Loaded) {
    onKey("record-key", &Bot::toggleRecord);
    onKey("play-key", &Bot::togglePlay);
    onKey("slow-key", &Bot::toggleSlow);
    onKey("step-key", &Bot::stepFrame, true);
    onKey("resume-key", &Bot::resumeTime);
}
