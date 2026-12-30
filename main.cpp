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
        bool playing = static_cast<GJBaseGameLayer*>(PlayLayer::get()) == static_cast<GJBaseGameLayer*>(this);
        if (playing && mode == Mode::Replay && !injecting) return;
        GJBaseGameLayer::handleButton(down, button, p1);
        if (playing && mode == Mode::Record && !injecting) {
            current = m_gameState.m_currentProgress;
            inputs.push_back({current, button, p1, down});
        }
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
    Input i{};
    while (in >> std::ws && in.peek() != EOF) {
        if (!(in >> i.frame >> i.button >> i.p1 >> i.down) || i.frame < 0 || i.button < 1 || i.button > 3 || (!read.empty() && i.frame < read.back().frame)) return toast("Macro file is damaged");
        read.push_back(i);
    }
    if (read.empty()) return toast("That macro is empty. Record it again");
    mode = Mode::Off;
    inputs = std::move(read);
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

static bool menuOpen = false;
static int tab = 0;

static ccColor3B accent() {
    static ccColor3B const colors[] = {{0, 175, 230}, {40, 120, 255}, {145, 90, 255}, {30, 180, 125}};
    return colors[Mod::get()->getSavedValue<int>("theme", 0) % 4];
}

static CCScale9Sprite* box(float w, float h, ccColor3B color) {
    auto bg = CCScale9Sprite::create("square02b_001.png", {0, 0, 80, 80});
    bg->setContentSize({w * 4.f, h * 4.f});
    bg->setScale(.25f);
    bg->setColor(color);
    bg->setPosition({w / 2, h / 2});
    return bg;
}

class NicoPopup : public Popup {
    struct Btn { CCScale9Sprite* bg; CCLabelBMFont* label; CCMenuItemSpriteExtra* item; };
    struct Switch { CCScale9Sprite* track; CCDrawNode* knob; bool* value; };
    TextInput* m_name = nullptr;
    CCLabelBMFont* m_stats = nullptr;
    Btn m_record{}, m_replay{}, m_speed{}, m_theme{}, m_size{};
    std::array<Btn, 3> m_tabs{};
    std::array<Btn, 5> m_rows{};
    std::vector<Switch> m_switches;
    std::vector<std::pair<CCNode*, int>> m_paged;
    std::vector<std::string> m_names;
    size_t m_page = 0;
    std::string m_armed;
    int m_building = -1;

    template <class F>
    Btn button(char const* text, float x, float y, float w, F action) {
        auto node = CCNode::create();
        node->setContentSize({w, 25.f});
        auto bg = box(w, 25.f, {20, 44, 84});
        node->addChild(bg);
        auto label = CCLabelBMFont::create(text, "bigFont.fnt");
        label->setPosition({w / 2, 13.f});
        label->limitLabelWidth(w - 10.f, .42f, .1f);
        node->addChild(label);
        auto item = CCMenuItemExt::createSpriteExtra(node, [this, action](auto) {
            action();
            this->refresh();
        });
        m_buttonMenu->addChildAtPosition(item, Anchor::Center, {x, y});
        if (m_building >= 0) m_paged.push_back({item, m_building});
        return {bg, label, item};
    }

    void toggle(char const* text, float y, bool* value) {
        auto b = button(text, 0.f, y, 300.f, [value] { *value = !*value; });
        b.label->setAnchorPoint({0.f, .5f});
        b.label->setPosition({14.f, 13.f});
        auto node = b.item->getNormalImage();
        auto track = box(38.f, 17.f, {70, 80, 105});
        track->setPosition({270.f, 12.5f});
        node->addChild(track);
        auto knob = CCDrawNode::create();
        knob->drawDot({0.f, 0.f}, 7.f, {1.f, 1.f, 1.f, 1.f});
        node->addChild(knob);
        m_switches.push_back({track, knob, value});
    }

    void set(Btn const& b, std::string const& text, bool on) {
        b.label->setString(text.c_str());
        b.label->limitLabelWidth(b.item->getContentSize().width - 10.f, .42f, .1f);
        b.bg->setColor(on ? accent() : ccColor3B{20, 44, 84});
    }

    CCLabelBMFont* text(char const* value, float x, float y) {
        auto label = CCLabelBMFont::create(value, "bigFont.fnt");
        label->setScale(.38f);
        label->setColor(accent());
        m_mainLayer->addChildAtPosition(label, Anchor::Center, {x, y});
        if (m_building >= 0) m_paged.push_back({label, m_building});
        return label;
    }

    void refresh() {
        for (auto const& [node, page] : m_paged) node->setVisible(page == tab);
        char const* titles[] = {"Record", "Assist", "Settings"};
        for (int i = 0; i < 3; ++i) set(m_tabs[i], titles[i], tab == i);
        set(m_record, "Record", mode == Mode::Record);
        set(m_replay, "Replay", mode == Mode::Replay);
        set(m_speed, fmt::format("Speed: {}x", speed), speed != 1.f);
        char const* themes[] = {"Cyan", "Blue", "Purple", "Green"};
        set(m_theme, fmt::format("Theme: {}", themes[Mod::get()->getSavedValue<int>("theme", 0) % 4]), false);
        char const* sizes[] = {"Small", "Medium", "Large"};
        set(m_size, fmt::format("Button size: {}", sizes[Mod::get()->getSavedValue<int>("button-size", 1) % 3]), false);
        for (auto const& sw : m_switches) {
            sw.track->setColor(*sw.value ? accent() : ccColor3B{70, 80, 105});
            sw.knob->setPosition({*sw.value ? 280.f : 260.f, 12.5f});
        }
        m_names = readNames();
        if (m_page * 5 >= m_names.size()) m_page = 0;
        std::string picked = clean(m_name->getString());
        for (size_t i = 0; i < 5; ++i) {
            size_t n = m_page * 5 + i;
            bool has = n < m_names.size();
            m_rows[i].item->setVisible(has && tab == 0);
            if (has) set(m_rows[i], m_names[n], m_names[n] == picked);
        }
        m_stats->setString(fmt::format("Inputs: {}   Frame: {}", inputs.size(), current).c_str());
    }

    bool init() {
        if (!Popup::init(430.f, 270.f, "square02b_001.png", {0, 0, 80, 80})) return false;
        menuOpen = true;
        m_bgSprite->setColor({7, 15, 36});
        text("NICO BOT", 0.f, 117.f)->setScale(.6f);
        for (int i = 0; i < 3; ++i)
            m_tabs[i] = button("", -105.f + 105.f * i, 90.f, 100.f, [i] { tab = i; });

        m_building = 0;
        text("My macros", -140.f, 62.f);
        for (size_t i = 0; i < 5; ++i) {
            m_rows[i] = button("-", -140.f, 39.f - 27.f * i, 120.f, [this, i] {
                size_t n = m_page * 5 + i;
                if (n >= m_names.size()) return;
                m_name->setString(m_names[n]);
                load(m_names[n]);
            });
        }
        button("More", -140.f, -100.f, 70.f, [this] { ++m_page; });
        m_name = TextInput::create(185.f, "Macro name");
        if (!selected.empty()) m_name->setString(selected);
        m_mainLayer->addChildAtPosition(m_name, Anchor::Center, {40.f, 55.f});
        m_paged.push_back({m_name, 0});
        button("Type", 170.f, 55.f, 52.f, [this] { m_name->focus(); });
        m_record = button("Record", -15.f, 20.f, 78.f, [] { if (mode == Mode::Record) { mode = Mode::Off; } else { inputs.clear(); lastRun.clear(); nextInput = 0; mode = Mode::Record; } });
        m_replay = button("Replay", 68.f, 20.f, 78.f, [] { if (mode == Mode::Replay) { mode = Mode::Off; } else if (inputs.empty()) { toast("Load or record a macro first"); } else { nextInput = 0; mode = Mode::Replay; } });
        button("Continue", 151.f, 20.f, 78.f, [] {
            std::erase_if(inputs, [](Input const& i) { return i.frame >= current; });
            mode = Mode::Record;
        });
        button("Save", -15.f, -10.f, 78.f, [this] { save(clean(m_name->getString())); });
        button("Load", 68.f, -10.f, 78.f, [this] { load(clean(m_name->getString())); });
        button("Clear", 151.f, -10.f, 78.f, [] {
            inputs.clear();
            lastRun.clear();
            nextInput = 0;
        });
        m_stats = text("", 68.f, -40.f);
        button("Rename", 20.f, -72.f, 90.f, [this] { renameMacro(clean(m_name->getString())); });
        button("Delete", 116.f, -72.f, 90.f, [this] {
            if (selected.empty()) return toast("Tap a macro in the list first");
            if (m_armed != selected) {
                m_armed = selected;
                return toast("Tap Delete again to remove " + selected);
            }
            removeMacro(selected);
            selected.clear();
            m_armed.clear();
        });

        m_building = 1;
        toggle("Safe Noclip", 45.f, &noclip);
        toggle("Auto Clicker", 12.f, &autoclick);
        m_speed = button("", 0.f, -21.f, 300.f, [] {
            speed = speed == 1.f ? .75f : speed == .75f ? .5f : speed == .5f ? .25f : speed == .25f ? 2.f : 1.f;
        });
        text("Helped runs do not save progress", 0.f, -65.f);

        m_building = 2;
        m_theme = button("", 0.f, 45.f, 300.f, [] {
            Mod::get()->setSavedValue<int>("theme", (Mod::get()->getSavedValue<int>("theme", 0) + 1) % 4);
        });
        m_size = button("", 0.f, 12.f, 300.f, [] {
            Mod::get()->setSavedValue<int>("button-size", (Mod::get()->getSavedValue<int>("button-size", 1) + 1) % 3);
        });
        button("Open macros folder", 0.f, -21.f, 300.f, [] {
            (void) macroPath("macro");
            (void) utils::file::openFolder(Mod::get()->getSaveDir() / "macros");
        });
        button("Reset settings", 0.f, -54.f, 300.f, [] {
            Mod::get()->setSavedValue<int>("theme", 0);
            Mod::get()->setSavedValue<int>("button-size", 1);
            Mod::get()->setSavedValue<double>("button-x", -1.0);
            speed = 1.f;
            noclip = autoclick = false;
            toast("Settings reset");
        });
        text("Pause again to see button changes", 0.f, -90.f);

        m_building = -1;
        this->refresh();
        return true;
    }

public:
    ~NicoPopup() override { menuOpen = false; }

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

class DragButton : public CCLayer {
    CCNode* m_icon = nullptr;
    CCPoint m_start, m_grab;
    bool m_moved = false;
    float m_radius = 22.f;

    bool init() override {
        if (!CCLayer::init()) return false;
        int size = Mod::get()->getSavedValue<int>("button-size", 1);
        m_radius = size == 0 ? 17.f : size == 2 ? 28.f : 22.f;
        m_icon = CCNode::create();
        auto color = accent();
        auto circle = CCDrawNode::create();
        circle->drawDot({0.f, 0.f}, m_radius, {1.f, 1.f, 1.f, 1.f});
        circle->drawDot({0.f, 0.f}, m_radius - 2.f, {color.r / 255.f, color.g / 255.f, color.b / 255.f, 1.f});
        m_icon->addChild(circle);
        auto letter = CCLabelBMFont::create("N", "bigFont.fnt");
        letter->setScale(m_radius / 25.f);
        m_icon->addChild(letter);
        auto win = CCDirector::get()->getWinSize();
        auto x = static_cast<float>(Mod::get()->getSavedValue<double>("button-x", -1.0));
        auto y = static_cast<float>(Mod::get()->getSavedValue<double>("button-y", -1.0));
        if (x < 0) {
            x = win.width / 2 - 145.f;
            y = win.height / 2 + 32.f;
        }
        m_icon->setPosition({x, y});
        this->addChild(m_icon);
        this->setTouchEnabled(true);
        return true;
    }

    void registerWithTouchDispatcher() override {
        CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -600, true);
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
        m_start = touch->getLocation();
        if (menuOpen || m_start.getDistance(m_icon->getPosition()) > m_radius + 4.f) return false;
        m_grab = m_icon->getPosition() - m_start;
        m_moved = false;
        return true;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent*) override {
        auto point = touch->getLocation();
        if (point.getDistance(m_start) > 8.f) m_moved = true;
        if (!m_moved) return;
        auto win = CCDirector::get()->getWinSize();
        auto next = point + m_grab;
        m_icon->setPosition({std::clamp(next.x, m_radius, win.width - m_radius),
                             std::clamp(next.y, m_radius, win.height - m_radius)});
    }

    void ccTouchEnded(CCTouch*, CCEvent*) override {
        if (!m_moved) return NicoPopup::create()->show();
        Mod::get()->setSavedValue<double>("button-x", m_icon->getPositionX());
        Mod::get()->setSavedValue<double>("button-y", m_icon->getPositionY());
    }

public:
    static DragButton* create() {
        auto button = new DragButton;
        if (button->init()) {
            button->autorelease();
            return button;
        }
        delete button;
        return nullptr;
    }
};

class $modify(PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        this->addChild(DragButton::create(), 20);
    }
};
