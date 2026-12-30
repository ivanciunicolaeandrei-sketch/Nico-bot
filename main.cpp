#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <sstream>

using namespace geode::prelude;

struct Input { int frame; int button; bool p1; bool down; };
enum class Mode { Off, Record, Replay };

static Mode mode = Mode::Off;
static std::vector<Input> inputs;
static size_t nextInput = 0;
static int current = 0, clickTick = 0;
static bool injecting = false, noclip = false, autoclick = false;
static float speed = 1.f;

static bool assisted() {
    return mode == Mode::Replay || noclip || autoclick || speed != 1.f;
}

class $modify(GJBaseGameLayer) {
    void handleButton(bool down, int button, bool p1) {
        bool playing = PlayLayer::get();
        if (playing && mode == Mode::Replay && !injecting) return;
        GJBaseGameLayer::handleButton(down, button, p1);
        if (playing && mode == Mode::Record) inputs.push_back({current, button, p1, down});
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (auto pl = PlayLayer::get()) {
            current = m_gameState.m_currentProgress;
            // no saved progress once the bot or a cheat has helped
            if (assisted()) pl->m_isTestMode = true;
            if (mode == Mode::Replay) {
                injecting = true;
                while (nextInput < inputs.size() && inputs[nextInput].frame <= current) {
                    auto in = inputs[nextInput++];
                    this->handleButton(in.down, in.button, in.p1);
                }
                injecting = false;
            } else if (autoclick && !isHalfTick) {
                ++clickTick;
                if (clickTick % 20 == 1) this->handleButton(true, 1, true);
                if (clickTick % 20 == 11) this->handleButton(false, 1, true);
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(PlayLayer) {
    void resetLevel() {
        if (mode == Mode::Replay) {
            injecting = true;
            this->handleButton(false, 1, true);
            this->handleButton(false, 1, false);
            injecting = false;
        }
        PlayLayer::resetLevel();
        int now = m_gameState.m_currentProgress;
        if (mode == Mode::Record)
            std::erase_if(inputs, [now](Input const& i) { return i.frame >= now; });
        nextInput = 0;
        while (nextInput < inputs.size() && inputs[nextInput].frame < now) ++nextInput;
        current = now;
        clickTick = 0;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (noclip && object != m_anticheatSpike) return;
        PlayLayer::destroyPlayer(player, object);
    }
};

class $modify(CCScheduler) {
    void update(float dt) {
        CCScheduler::update(PlayLayer::get() ? dt * speed : dt);
    }
};

static CCNode* pill(std::string const& text, CCLabelBMFont** out = nullptr) {
    auto node = CCNode::create();
    node->setContentSize({130.f, 30.f});
    auto bg = CCScale9Sprite::create("square02b_001.png", {0, 0, 80, 80});
    bg->setContentSize({520.f, 120.f});
    bg->setScale(.25f);
    bg->setColor({30, 120, 255});
    bg->setPosition({65.f, 15.f});
    node->addChild(bg);
    auto label = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
    label->limitLabelWidth(115.f, .55f, .1f);
    label->setPosition({65.f, 15.f});
    node->addChild(label);
    if (out) *out = label;
    return node;
}

static auto macroPath(std::string name) {
    std::erase_if(name, [](unsigned char c) { return !std::isalnum(c) && c != '_' && c != '-'; });
    if (name.empty()) name = "macro";
    auto dir = Mod::get()->getSaveDir() / "macros";
    (void) utils::file::createDirectoryAll(dir);
    return dir / (name + ".nico");
}

static void toast(std::string const& text) {
    Notification::create(text, NotificationIcon::Info)->show();
}

class NicoPopup : public Popup {
    TextInput* m_name = nullptr;

    template <class F>
    void button(std::string const& text, float x, float y, F action) {
        CCLabelBMFont* label = nullptr;
        auto node = pill(text, &label);
        auto item = CCMenuItemExt::createSpriteExtra(node, [label, action](auto) {
            std::string result = action();
            label->setString(result.c_str());
            label->limitLabelWidth(115.f, .55f, .1f);
        });
        m_buttonMenu->addChildAtPosition(item, Anchor::Center, {x, y});
    }

    static std::string modeText() {
        if (mode == Mode::Record) return "Mode: Record";
        if (mode == Mode::Replay) return "Mode: Replay";
        return "Mode: Off";
    }

    bool init() {
        if (!Popup::init(310.f, 220.f, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setColor({10, 30, 75});
        this->setTitle("Nico Bot");

        button(modeText(), -72.f, 55.f, [] {
            mode = static_cast<Mode>((static_cast<int>(mode) + 1) % 3);
            return modeText();
        });
        button(noclip ? "Noclip: ON" : "Noclip: OFF", 72.f, 55.f, [] {
            noclip = !noclip;
            return std::string(noclip ? "Noclip: ON" : "Noclip: OFF");
        });
        button(autoclick ? "Clicker: ON" : "Clicker: OFF", -72.f, 18.f, [] {
            autoclick = !autoclick;
            return std::string(autoclick ? "Clicker: ON" : "Clicker: OFF");
        });
        button(fmt::format("Speed: {}x", speed), 72.f, 18.f, [] {
            speed = speed == 1.f ? .75f : speed == .75f ? .5f : speed == .5f ? .25f : speed == .25f ? 2.f : 1.f;
            return fmt::format("Speed: {}x", speed);
        });

        m_name = TextInput::create(200.f, "Macro name");
        m_mainLayer->addChildAtPosition(m_name, Anchor::Center, {0.f, -28.f});

        button("Save", -72.f, -72.f, [this] {
            std::string data;
            for (auto const& i : inputs)
                data += fmt::format("{} {} {} {}\n", i.frame, i.button, int(i.p1), int(i.down));
            auto saved = utils::file::writeString(macroPath(m_name->getString()), data);
            toast(saved.isOk() ? "Saved" : "Save failed");
            return std::string("Save");
        });
        button("Load", 72.f, -72.f, [this] {
            auto text = utils::file::readString(macroPath(m_name->getString()));
            if (text.isErr()) {
                toast("No macro with that name");
                return std::string("Load");
            }
            inputs.clear();
            nextInput = 0;
            std::istringstream file(text.unwrap());
            Input i;
            while (file >> i.frame >> i.button >> i.p1 >> i.down) inputs.push_back(i);
            toast(fmt::format("Loaded {} inputs", inputs.size()));
            return std::string("Load");
        });
        return true;
    }

public:
    static NicoPopup* create() {
        auto popup = new NicoPopup;
        if (popup->init()) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }
};

class $modify(PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto menu = CCMenu::create();
        auto item = CCMenuItemExt::createSpriteExtra(pill("Nico Bot"), [](auto) {
            NicoPopup::create()->show();
        });
        menu->addChild(item);
        menu->setPosition({75.f, CCDirector::get()->getWinSize().height - 25.f});
        this->addChild(menu, 20);
    }
};
