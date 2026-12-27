#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>

#include <algorithm>
#include <cmath>
#include <functional>

#include <random>
#include <vector>

using namespace geode::prelude;

static bool setting(char const* key) {
    return Mod::get()->getSettingValue<bool>(key);
}

// Same bounds as in mod.json.
static constexpr int64_t MIN_ATTEMPTS = 1;
static constexpr int64_t MAX_ATTEMPTS = 1000;

static int64_t attemptsPerStartPos() {
    return Mod::get()->getSettingValue<int64_t>("attempts");
}

class $modify(RandomStartPosLayer, PlayLayer) {
    struct Fields {
        // Only used if the game's own StartPos list is empty.
        std::vector<Ref<StartPosObject>> m_scanned;
        bool m_didScan = false;

        bool m_active = false;                 // a StartPos has been drawn
        StartPosObject* m_current = nullptr;   // compared only, never dereferenced
        int64_t m_attempt = 0;                 // attempt number on m_current
        bool m_skip = false;                   // draw again on next attempt
        CCLabelBMFont* m_label = nullptr;

        float m_freeze = 0.f;                  // seconds left before the game runs
        CCLabelBMFont* m_countdown = nullptr;
    };

    std::vector<StartPosObject*> collectStartPositions() {
        std::vector<StartPosObject*> found;

        if (m_startPosObjects) {
            for (auto obj : CCArrayExt<StartPosObject*>(m_startPosObjects)) {
                if (obj) found.push_back(obj);
            }
        }

        if (found.empty()) {
            auto fields = m_fields.self();
            // Before the level has started, objects may still be loading.
            if (!fields->m_didScan && m_objects) {
                fields->m_didScan = m_started;
                fields->m_scanned.clear();
                for (auto obj : CCArrayExt<GameObject*>(m_objects)) {
                    if (obj && obj->m_objectID == 31) {
                        fields->m_scanned.push_back(static_cast<StartPosObject*>(obj));
                    }
                }
            }
            for (auto& obj : fields->m_scanned) found.push_back(obj.data());
        }

        if (setting("ignore-disabled")) {
            std::erase_if(found, [](StartPosObject* obj) {
                return obj->m_startSettings && obj->m_startSettings->m_disableStartPos;
            });
        }
        return found;
    }

    // Counts the attempt and draws a new StartPos when it is time.
    // Returns true if the active StartPos changed.
    bool nextAttempt() {
        auto fields = m_fields.self();

        if (!setting("enabled")) {
            fields->m_active = false;
            return false;
        }

        // Practice mode / platformer: respawn at the checkpoint as usual.
        if (m_checkpointArray && m_checkpointArray->count() > 0) return false;

        if (fields->m_active && !fields->m_skip) {
            // The game can reset several times while loading: don't count those.
            if (!m_started) return false;

            // StartPos changed by hand (pause menu, other mod): keep it.
            if (m_startPosObject != fields->m_current) {
                fields->m_current = m_startPosObject;
                fields->m_attempt = 1;
                return false;
            }

            if (fields->m_attempt < attemptsPerStartPos()) {
                fields->m_attempt++;
                return false;
            }
        }

        auto choices = this->collectStartPositions();
        if (choices.empty()) {
            fields->m_active = false;
            return false;
        }

        // nullptr is the beginning of the level.
        if (setting("include-start")) choices.push_back(nullptr);

        // Nothing to avoid on the very first draw.
        if (fields->m_active && choices.size() > 1 && setting("avoid-repeat")) {
            std::erase(choices, m_startPosObject);
        }

        static std::mt19937 rng{std::random_device{}()};
        std::uniform_int_distribution<size_t> dist(0, choices.size() - 1);
        auto picked = choices[dist(rng)];

        fields->m_active = true;
        fields->m_skip = false;
        fields->m_current = picked;
        fields->m_attempt = 1;

        if (picked == m_startPosObject) return false;
        this->setActiveStartPosObject(picked);
        return true;
    }

    void updateCounter() {
        auto fields = m_fields.self();
        bool visible = fields->m_active && setting("show-counter");

        if (!fields->m_label) {
            if (!visible || !m_uiLayer) return;
            auto label = CCLabelBMFont::create("", "bigFont.fnt");
            label->setPosition({CCDirector::get()->getWinSize().width / 2, 12.f});
            label->setScale(0.4f);
            label->setOpacity(120);
            label->setID("attempt-counter"_spr);
            m_uiLayer->addChild(label, 10);
            fields->m_label = label;
        }

        fields->m_label->setVisible(visible);
        if (visible) {
            // The limit can be lowered below the current attempt from the pause menu.
            auto limit = attemptsPerStartPos();
            auto text = fmt::format("{}/{}", std::min(fields->m_attempt, limit), limit);
            fields->m_label->setString(text.c_str());
        }
    }

    void updateCountdown() {
        auto fields = m_fields.self();
        bool visible = fields->m_freeze > 0.f;

        if (!fields->m_countdown) {
            if (!visible || !m_uiLayer) return;
            auto label = CCLabelBMFont::create("", "bigFont.fnt");
            label->setPosition(CCDirector::get()->getWinSize() / 2);
            label->setOpacity(180);
            label->setID("countdown"_spr);
            m_uiLayer->addChild(label, 10);
            fields->m_countdown = label;
        }

        fields->m_countdown->setVisible(visible);
        if (visible) {
            auto seconds = static_cast<int>(std::ceil(fields->m_freeze));
            fields->m_countdown->setString(fmt::to_string(seconds).c_str());
        }
    }

    // Returns true while the game must stay frozen.
    bool tickFreeze(float dt) {
        auto fields = m_fields.self();
        if (fields->m_freeze <= 0.f) return false;

        fields->m_freeze -= dt;
        this->updateCountdown();
        if (fields->m_freeze > 0.f) return true;

        // The music was held back, start it together with the gameplay.
        fields->m_freeze = 0.f;
        this->startMusic();
        return false;
    }

    void startMusic() {
        if (m_fields->m_freeze > 0.f) return;
        PlayLayer::startMusic();
    }

    void resetLevel() {
        bool wasStarted = m_started;
        bool changed = this->nextAttempt();

        // Set before the reset so that the music does not start during the pause.
        bool freeze = changed && wasStarted && setting("pause-on-change");
        m_fields->m_freeze = freeze
            ? static_cast<float>(Mod::get()->getSettingValue<double>("pause-duration"))
            : 0.f;

        PlayLayer::resetLevel();

        if (freeze) FMODAudioEngine::sharedEngine()->stopAllMusic(false);
        this->updateCountdown();

        // Same refresh the game does when switching StartPos from the pause menu.
        if (changed && wasStarted) {
            this->updateVisibility(0.f);
            this->updateCamera(0.f);
            this->updateTestModeLabel();
        }
        this->updateCounter();
    }
};

// The game loop lives in GJBaseGameLayer, which the editor also uses.
class $modify(GJBaseGameLayer) {
    void update(float dt) {
        auto layer = PlayLayer::get();
        if (layer && static_cast<GJBaseGameLayer*>(layer) == this) {
            if (static_cast<RandomStartPosLayer*>(layer)->tickFreeze(dt)) return;
        }
        GJBaseGameLayer::update(dt);
    }
};

class AttemptsPopup : public Popup {
protected:
    TextInput* m_input = nullptr;
    std::function<void()> m_onChange;

    bool init(std::function<void()> onChange) {
        if (!Popup::init(220.f, 120.f)) return false;
        m_onChange = std::move(onChange);
        this->setTitle("Attempts per StartPos", "goldFont.fnt", .5f);

        m_input = TextInput::create(70.f, "5");
        m_input->setCommonFilter(CommonFilter::Uint);
        m_input->setMaxCharCount(4);
        m_input->setString(fmt::to_string(attemptsPerStartPos()));
        m_input->setCallback([this](std::string const& text) {
            // Ignore an empty box while typing.
            if (auto value = numFromString<int64_t>(text)) this->apply(value.unwrap());
        });
        m_mainLayer->addChildAtPosition(m_input, Anchor::Center, {0.f, -8.f});

        this->addStep("-5", -5, -88.f);
        this->addStep("-1", -1, -56.f);
        this->addStep("+1", 1, 56.f);
        this->addStep("+5", 5, 88.f);
        return true;
    }

    void addStep(char const* text, int step, float x) {
        auto sprite = ButtonSprite::create(text, "bigFont.fnt", "GJ_button_01.png", .6f);
        sprite->setScale(.6f);
        auto button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(AttemptsPopup::onStep)
        );
        button->setTag(step);
        m_buttonMenu->addChildAtPosition(button, Anchor::Center, {x, -8.f});
    }

    void onStep(CCObject* sender) {
        this->apply(attemptsPerStartPos() + sender->getTag());
        m_input->setString(fmt::to_string(attemptsPerStartPos()));
    }

    void apply(int64_t value) {
        Mod::get()->setSettingValue<int64_t>(
            "attempts", std::clamp(value, MIN_ATTEMPTS, MAX_ATTEMPTS)
        );
        if (m_onChange) m_onChange();
    }

public:
    static AttemptsPopup* create(std::function<void()> onChange) {
        auto popup = new AttemptsPopup();
        if (popup->init(std::move(onChange))) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }
};

class $modify(RandomStartPosPause, PauseLayer) {
    struct Fields {
        CCLabelBMFont* m_number = nullptr;
    };

    void customSetup() {
        PauseLayer::customSetup();

        auto layer = static_cast<RandomStartPosLayer*>(PlayLayer::get());
        if (!layer || layer->collectStartPositions().empty()) return;

        auto number = CCLabelBMFont::create("", "bigFont.fnt");
        auto sprite = CircleButtonSprite::create(
            nullptr, CircleBaseColor::Green, CircleBaseSize::Small
        );
        number->setPosition(sprite->getContentSize() / 2);
        sprite->addChild(number, 5);
        m_fields->m_number = number;
        this->refreshNumber();

        auto button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(RandomStartPosPause::onAttempts)
        );
        button->setID("attempts-button"_spr);

        // This menu exists when the Node IDs mod is installed.
        if (auto menu = this->getChildByIDRecursive("right-button-menu")) {
            menu->addChild(button);
            menu->updateLayout();
            return;
        }

        auto menu = CCMenu::create();
        menu->setPosition({CCDirector::get()->getWinSize().width - 36.f, 40.f});
        menu->setID("attempts-menu"_spr);
        menu->addChild(button);
        this->addChild(menu, 10);
    }

    void refreshNumber() {
        auto number = m_fields->m_number;
        if (!number) return;
        number->setString(fmt::to_string(attemptsPerStartPos()).c_str());
        number->limitLabelWidth(28.f, .8f, .1f);
    }

    void onAttempts(CCObject*) {
        auto popup = AttemptsPopup::create([self = Ref<PauseLayer>(this)] {
            static_cast<RandomStartPosPause*>(self.data())->refreshNumber();
            if (auto layer = PlayLayer::get()) {
                static_cast<RandomStartPosLayer*>(layer)->updateCounter();
            }
        });
        if (popup) popup->show();
    }
};

static void notify(char const* text, NotificationIcon icon) {
    Notification::create(text, icon, 0.6f)->show();
}

$on_mod(Loaded) {
    listenForKeybindSettingPresses(
        "toggle-key",
        [](Keybind const&, bool down, bool repeat, double) {
            auto layer = PlayLayer::get();
            if (!down || repeat || !layer) return;

            bool enabled = !setting("enabled");
            Mod::get()->setSettingValue<bool>("enabled", enabled);
            if (enabled) notify("Random StartPos: ON", NotificationIcon::Success);
            else notify("Random StartPos: OFF", NotificationIcon::Error);
        }
    );
    listenForKeybindSettingPresses(
        "skip-key",
        [](Keybind const&, bool down, bool repeat, double) {
            auto layer = PlayLayer::get();
            if (!down || repeat || !layer || !setting("enabled")) return;

            static_cast<RandomStartPosLayer*>(layer)->m_fields->m_skip = true;
            notify("New StartPos on next attempt", NotificationIcon::Info);
        }
    );
}
