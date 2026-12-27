#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <random>
#include <vector>

using namespace geode::prelude;

static bool setting(char const* key) {
    return Mod::get()->getSettingValue<bool>(key);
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

            if (fields->m_attempt < Mod::get()->getSettingValue<int64_t>("attempts")) {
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
            auto text = fmt::format(
                "{}/{}", fields->m_attempt, Mod::get()->getSettingValue<int64_t>("attempts")
            );
            fields->m_label->setString(text.c_str());
        }
    }

    void resetLevel() {
        bool wasStarted = m_started;
        bool changed = this->nextAttempt();

        PlayLayer::resetLevel();

        // Same refresh the game does when switching StartPos from the pause menu.
        if (changed && wasStarted) {
            this->updateVisibility(0.f);
            this->updateCamera(0.f);
            this->updateTestModeLabel();
        }
        this->updateCounter();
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
