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
static std::vector<Input> inputs, lastRun;
static std::string selected;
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
        if (mode == Mode::Record && std::any_of(inputs.begin(), inputs.end(), [](Input const& i) { return i.down; }))
            lastRun = inputs;
        PlayLayer::resetLevel();
        int now = m_gameState.m_currentProgress;
        if (mode == Mode::Record)
            std::erase_if(inputs, [now](Input const& i) { return i.frame >= now; });
        nextInput = 0;
        while (nextInput < inputs.size() && inputs[nextInput].frame < now) ++nextInput;
        current = now;
        clickTick = 0;
    }

    void levelComplete() {
        if (mode == Mode::Record) {
            lastRun = inputs;
            mode = Mode::Off;
            log::info("Recording finished with {} inputs", inputs.size());
        }
        PlayLayer::levelComplete();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (noclip && object != m_anticheatSpike) return;
        PlayLayer::destroyPlayer(player, object);
    }
};

class $modify(CCScheduler) {
    void update(float dt) {
        CCScheduler::update(PlayLayer::get() ? dt * speed : dt);
        auto pl = PlayLayer::get();
        if (!pl) return;
        auto hud = static_cast<CCLabelBMFont*>(pl->getChildByID("hud"_spr));
        if (!hud) {
            hud = CCLabelBMFont::create(" ", "chatFont.fnt");
            hud->setID("hud"_spr);
            hud->setPosition({CCDirector::get()->getWinSize().width / 2, 12.f});
            pl->addChild(hud, 1000);
        }
        hud->setVisible(mode != Mode::Off);
        if (mode != Mode::Off)
            hud->setString(fmt::format("{}  inputs {}  frame {}", mode == Mode::Record ? "REC" : "PLAY", inputs.size(), current).c_str());
    }
};

static std::string clean(std::string name) {
    std::erase_if(name, [](unsigned char c) { return !std::isalnum(c) && c != '_' && c != '-'; });
    return name.empty() ? "macro" : name;
}

static auto macroPath(std::string const& name) {
    auto dir = Mod::get()->getSaveDir() / "macros";
    (void) utils::file::createDirectoryAll(dir);
    return dir / (name + ".nico");
}

static std::vector<std::string> readNames() {
    std::vector<std::string> names;
    auto text = utils::file::readString(Mod::get()->getSaveDir() / "index.txt");
    if (text.isOk()) {
        std::istringstream in(text.unwrap());
        std::string n;
        while (in >> n) names.push_back(n);
    }
    return names;
}

static void remember(std::string const& name) {
    auto names = readNames();
    if (std::find(names.begin(), names.end(), name) != names.end()) return;
    std::string data;
    for (auto const& n : names) data += n + "\n";
    data += name + "\n";
    (void) utils::file::writeString(Mod::get()->getSaveDir() / "index.txt", data);
}

static void toast(std::string const& text) {
    Notification::create(text, NotificationIcon::Info)->show();
}

static void save(std::string const& name) {
    auto const& run = inputs.empty() ? lastRun : inputs;
    if (run.empty()) return toast("Nothing recorded yet");
    std::string data;
    for (auto const& i : run)
        data += fmt::format("{} {} {} {}\n", i.frame, i.button, int(i.p1), int(i.down));
    auto result = utils::file::writeString(macroPath(name), data);
    if (result.isErr()) {
        log::error("Save failed: {}", result.unwrapErr());
        return toast("Save failed");
    }
    remember(name);
    selected = name;
    toast(fmt::format("Saved {} ({} inputs)", name, run.size()));
}

static void load(std::string const& name) {
    auto text = utils::file::readString(macroPath(name));
    if (text.isErr()) return toast("No macro with that name");
    std::vector<Input> read;
    std::istringstream in(text.unwrap());
    Input i;
    bool bad = false;
    while (in >> i.frame >> i.button >> i.p1 >> i.down) {
        bad = bad || i.frame < 0 || i.button < 1 || i.button > 3;
        read.push_back(i);
    }
    if (bad || !in.eof()) return toast("Macro file is damaged");
    if (read.empty()) return toast("That macro is empty. Record it again");
    inputs = read;
    lastRun.clear();
    nextInput = 0;
    selected = name;
    remember(name);
    log::info("Loaded {} with {} inputs", name, inputs.size());
    toast(fmt::format("Loaded {} inputs", inputs.size()));
}

static void removeMacro(std::string const& name) {
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(std::string(macroPath(name).string())), ec);
    std::string data;
    for (auto const& n : readNames())
        if (n != name) data += n + "\n";
    (void) utils::file::writeString(Mod::get()->getSaveDir() / "index.txt", data);
}

static void renameMacro(std::string const& to) {
    if (selected.empty()) return toast("Tap a macro in the list first");
    if (to == selected) return toast("Type a new name first");
    if (utils::file::readString(macroPath(to)).isOk()) return toast("That name is taken");
    auto text = utils::file::readString(macroPath(selected));
    if (text.isErr() || utils::file::writeString(macroPath(to), text.unwrap()).isErr())
        return toast("Rename failed");
    removeMacro(selected);
    remember(to);
    selected = to;
    toast("Renamed to " + to);
}

class NicoPopup : public Popup {
    struct Btn { CCScale9Sprite* bg; CCLabelBMFont* label; CCMenuItemSpriteExtra* item; };
    TextInput* m_name = nullptr;
    CCLabelBMFont* m_stats = nullptr;
    Btn m_record{}, m_replay{}, m_noclip{}, m_click{}, m_speed{};
    std::array<Btn, 5> m_rows{};
    std::vector<std::string> m_names;
    size_t m_page = 0;
    std::string m_armed;

    template <class F>
    Btn button(char const* text, float x, float y, float w, F action) {
        auto node = CCNode::create();
        node->setContentSize({w, 26.f});
        auto bg = CCScale9Sprite::create("square02b_001.png", {0, 0, 80, 80});
        bg->setContentSize({w * 4.f, 104.f});
        bg->setScale(.25f);
        bg->setColor({24, 52, 100});
        bg->setPosition({w / 2, 13.f});
        node->addChild(bg);
        auto label = CCLabelBMFont::create(text, "bigFont.fnt");
        label->setPosition({w / 2, 13.f});
        label->limitLabelWidth(w - 10.f, .45f, .1f);
        node->addChild(label);
        auto item = CCMenuItemExt::createSpriteExtra(node, [this, action](auto) {
            action();
            this->refresh();
        });
        m_buttonMenu->addChildAtPosition(item, Anchor::Center, {x, y});
        return {bg, label, item};
    }

    void set(Btn const& b, std::string const& text, bool on) {
        b.label->setString(text.c_str());
        b.label->limitLabelWidth(b.item->getContentSize().width - 10.f, .45f, .1f);
        b.bg->setColor(on ? ccColor3B{30, 120, 255} : ccColor3B{24, 52, 100});
    }

    void refresh() {
        set(m_record, "Record", mode == Mode::Record);
        set(m_replay, "Replay", mode == Mode::Replay);
        set(m_noclip, noclip ? "Noclip: ON" : "Noclip: OFF", noclip);
        set(m_click, autoclick ? "Clicker: ON" : "Clicker: OFF", autoclick);
        set(m_speed, fmt::format("Speed: {}x", speed), speed != 1.f);
        m_names = readNames();
        if (m_page * 5 >= m_names.size()) m_page = 0;
        std::string picked = clean(m_name->getString());
        for (size_t i = 0; i < 5; ++i) {
            size_t n = m_page * 5 + i;
            bool has = n < m_names.size();
            m_rows[i].item->setVisible(has);
            if (has) set(m_rows[i], m_names[n], m_names[n] == picked);
        }
        m_stats->setString(fmt::format("Inputs: {}   Frame: {}", inputs.size(), current).c_str());
    }

    void addText(CCLabelBMFont* label, float x, float y, float scale) {
        label->setScale(scale);
        label->setColor({130, 200, 255});
        m_mainLayer->addChildAtPosition(label, Anchor::Center, {x, y});
    }

    bool init() {
        if (!Popup::init(430.f, 270.f, "square02b_001.png", {0, 0, 80, 80})) return false;
        m_bgSprite->setColor({8, 18, 42});
        this->setTitle("Nico Bot");

        addText(CCLabelBMFont::create("My macros", "bigFont.fnt"), -140.f, 82.f, .4f);
        for (size_t i = 0; i < 5; ++i) {
            m_rows[i] = button("-", -140.f, 54.f - 29.f * i, 120.f, [this, i] {
                size_t n = m_page * 5 + i;
                if (n >= m_names.size()) return;
                m_name->setString(m_names[n]);
                load(m_names[n]);
            });
        }
        button("More", -140.f, -100.f, 70.f, [this] { ++m_page; });

        m_name = TextInput::create(185.f, "Macro name");
        if (!selected.empty()) m_name->setString(selected);
        m_mainLayer->addChildAtPosition(m_name, Anchor::Center, {40.f, 75.f});
        button("Type", 170.f, 75.f, 52.f, [this] { m_name->focus(); });

        m_record = button("Record", -15.f, 38.f, 78.f, [] {
            mode = mode == Mode::Record ? Mode::Off : Mode::Record;
        });
        m_replay = button("Replay", 68.f, 38.f, 78.f, [] {
            mode = mode == Mode::Replay ? Mode::Off : Mode::Replay;
        });
        button("Continue", 151.f, 38.f, 78.f, [] {
            std::erase_if(inputs, [](Input const& i) { return i.frame >= current; });
            mode = Mode::Record;
        });
        button("Save", -15.f, 7.f, 78.f, [this] { save(clean(m_name->getString())); });
        button("Load", 68.f, 7.f, 78.f, [this] { load(clean(m_name->getString())); });
        button("Rename", -15.f, -94.f, 78.f, [this] { renameMacro(clean(m_name->getString())); });
        button("Delete", 68.f, -94.f, 78.f, [this] {
            if (selected.empty()) return toast("Tap a macro in the list first");
            if (m_armed != selected) {
                m_armed = selected;
                return toast("Tap Delete again to remove " + selected);
            }
            removeMacro(selected);
            selected.clear();
            m_armed.clear();
        });
        button("Clear", 151.f, 7.f, 78.f, [] {
            lastRun.clear();
            inputs.clear();
            nextInput = 0;
        });

        m_stats = CCLabelBMFont::create("", "bigFont.fnt");
        addText(m_stats, 68.f, -26.f, .4f);

        m_noclip = button("Noclip", -15.f, -60.f, 78.f, [] { noclip = !noclip; });
        m_click = button("Clicker", 68.f, -60.f, 78.f, [] { autoclick = !autoclick; });
        m_speed = button("Speed", 151.f, -60.f, 78.f, [] {
            speed = speed == 1.f ? .75f : speed == .75f ? .5f : speed == .5f ? .25f : speed == .25f ? 2.f : 1.f;
        });

        this->refresh();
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
        auto node = CCNode::create();
        node->setContentSize({44.f, 44.f});
        auto circle = CCDrawNode::create();
        circle->drawDot({22.f, 22.f}, 22.f, {1.f, 1.f, 1.f, 1.f});
        circle->drawDot({22.f, 22.f}, 20.f, {.05f, .25f, .65f, 1.f});
        node->addChild(circle);
        auto letter = CCLabelBMFont::create("N", "bigFont.fnt");
        letter->setPosition({22.f, 23.f});
        letter->setScale(.9f);
        node->addChild(letter);
        auto item = CCMenuItemExt::createSpriteExtra(node, [](auto) {
            NicoPopup::create()->show();
        });
        auto menu = CCMenu::create();
        menu->addChild(item);
        auto win = CCDirector::get()->getWinSize();
        menu->setPosition({win.width / 2 - 145.f, win.height / 2 + 32.f});
        this->addChild(menu, 20);
    }
};
