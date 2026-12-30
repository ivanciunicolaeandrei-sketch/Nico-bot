#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <sstream>
#include <cmath>
#include <cctype>
#include <random>

using namespace geode::prelude;

struct Input { int frame; int button; bool p1; bool down; };
enum class Mode { Off, Record, Replay };

static Mode mode = Mode::Off;
static std::vector<Input> inputs, lastRun;
static std::string selected;
static size_t nextInput = 0;
static int current = 0, clickTick = 0;
static bool injecting = false, noclip = false, autoclick = false;
static bool inputBuffer = false, autoSave = false, animateArt = true;
static std::vector<Input> pending;
static void save(std::string const& name);
static std::string clean(std::string name);
static float speed = 1.f;
static bool showHud = true;
static bool showTPS = false, showFPS = false, showInputs = false, showFrame = false;
static float measuredTPS = 0.f, measuredFPS = 0.f, sampleTime = 0.f;
static int ticks = 0, frames = 0;
static int clickPeriod = 20;
static std::string levelName = "macro";

static bool assisted() {
    return mode == Mode::Replay || noclip || autoclick || speed != 1.f || inputBuffer;
}

class $modify(GJBaseGameLayer) {
    void handleButton(bool down, int button, bool p1) {
        bool playing = PlayLayer::get();
        if (playing && mode == Mode::Replay && !injecting) return;
        if (playing && inputBuffer && !injecting && mode != Mode::Replay) { pending.push_back({current, button, p1, down}); return; }
        GJBaseGameLayer::handleButton(down, button, p1);
        if (playing && mode == Mode::Record) inputs.push_back({current, button, p1, down});
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (auto pl = PlayLayer::get()) {
            if (!isHalfTick) ++ticks;
            current = m_gameState.m_currentProgress;
            if (pl->m_level) levelName = pl->m_level->m_levelName;
            // no saved progress once the bot or a cheat has helped
            if (assisted()) pl->m_isTestMode = true;
            if (!isHalfTick && !pending.empty()) {
                auto queued = std::move(pending); pending.clear();
                if (mode != Mode::Replay && inputBuffer) { injecting = true; for (auto const& in : queued) this->handleButton(in.down, in.button, in.p1); injecting = false; }
            }
            if (mode == Mode::Replay) {
                injecting = true;
                while (nextInput < inputs.size() && inputs[nextInput].frame <= current) {
                    auto in = inputs[nextInput++];
                    this->handleButton(in.down, in.button, in.p1);
                }
                injecting = false;
            } else if (autoclick && !isHalfTick) {
                ++clickTick;
                if (clickTick % clickPeriod == 1) this->handleButton(true, 1, true);
                if (clickTick % clickPeriod == 11) this->handleButton(false, 1, true);
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(PlayLayer) {
    void resetLevel() {
        pending.clear();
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
            if (autoSave && !inputs.empty()) save(clean(levelName));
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
        if (!pl) { sampleTime = 0; ticks = frames = 0; return; }
        ++frames;
        sampleTime += dt;
        if (sampleTime >= .5f) {
            measuredTPS = ticks / sampleTime;
            measuredFPS = frames / sampleTime;
            sampleTime = 0; ticks = frames = 0;
        }
        auto hud = static_cast<CCLabelBMFont*>(pl->getChildByID("hud"_spr));
        if (!hud) {
            hud = CCLabelBMFont::create(" ", "chatFont.fnt");
            hud->setID("hud"_spr);
            hud->setPosition({CCDirector::get()->getWinSize().width / 2, 12.f});
            pl->addChild(hud, 1000);
        }
        std::string info;
        if (showHud && mode != Mode::Off)
            info = fmt::format("{}  inputs {}  frame {}", mode == Mode::Record ? "REC" : "PLAY", inputs.size(), current);
        if (showTPS) info += fmt::format("  TPS: {:.0f}", measuredTPS);
        if (showFPS) info += fmt::format("  FPS: {:.0f}", measuredFPS);
        if (showInputs) info += fmt::format("  Inputs: {}", inputs.size());
        if (showFrame) info += fmt::format("  Frame: {}", current);
        hud->setVisible(!info.empty());
        hud->setString(info.c_str());
    }
};

static std::string clean(std::string name) {
    std::erase_if(name, [](unsigned char c) { return !std::isalnum(c) && c != '_' && c != '-' && c != ' '; });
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
        while (std::getline(in, n)) if (!n.empty()) names.push_back(n);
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
    std::string base = name, target = name;
    auto dash = base.find_last_of('-');
    if (dash != std::string::npos && dash + 1 < base.size() && base.find_first_not_of("0123456789", dash + 1) == std::string::npos)
        base.resize(dash);
    for (int n = 2; n < 1000; ++n) {
        auto old = utils::file::readString(macroPath(target));
        if (old.isErr() || old.unwrap() == data) break;
        target = fmt::format("{}-{}", base, n);
    }
    auto result = utils::file::writeString(macroPath(target), data);
    if (result.isErr()) {
        log::error("Save failed: {}", result.unwrapErr());
        return toast("Save failed");
    }
    remember(target);
    selected = target;
    toast(fmt::format("Saved {} ({} inputs)", target, run.size()));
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

static bool specialSidebar = true;
static bool customTheme = false;
static bool performance = true;
static bool menuOpen = false;
static int tab = 0;

static int themeIndex() { return std::clamp(Mod::get()->getSavedValue<int>("theme", 0), 0, 25); }
static ccColor3B panelColor() {
    if (customTheme) { auto v = Mod::get()->getSavedValue<int>("custom-bg", 0x171320); return {static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v)}; }
    static ccColor3B const colors[] = {{9,18,29},{10,18,38},{23,13,35},{9,28,23},{18,12,42},{42,30,12},{40,9,15},{31,15,43},{15,65,85},{30,10,45},{3,22,12},{20,45,65},{55,15,5},{55,25,42},{5,35,65},{20,23,35},{12,32,24},{35,15,35},{12,18,38},{35,27,18},{8,32,38},{12,12,16},{30,24,45},{15,10,30},{5,8,24},{48,24,38}};
    return colors[themeIndex()];
}
static ccColor3B accent() {
    if (customTheme) { auto v = Mod::get()->getSavedValue<int>("custom-accent", 0x9576cb); return {static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v)}; }
    static ccColor3B const colors[] = {{0, 175, 230}, {40, 120, 255}, {145, 90, 255}, {30, 180, 125}, {123, 120, 255}, {255, 197, 65}, {240, 48, 65}, {200, 125, 255},{100,220,255},{255,60,200},{40,255,100},{180,230,255},{255,100,30},{255,150,190},{50,190,240},{190,200,255},{90,240,150},{255,110,190},{100,170,255},{255,210,130},{80,255,200},{180,180,190},{180,220,255},{255,100,220},{100,130,255},{255,170,200}};
    return colors[themeIndex()];
}

static CCScale9Sprite* box(float w, float h, ccColor3B color) {
    auto bg = CCScale9Sprite::create("square02b_001.png", {0, 0, 80, 80});
    bg->setContentSize({w * 2.f, h * 2.f});
    bg->setScale(.5f);
    bg->setColor(color);
    bg->setPosition({w / 2, h / 2});
    return bg;
}

class ThemeArt : public CCNode {
    CCDrawNode* art = nullptr;
    float phase = 0.f;
public:
    static ThemeArt* create() {
        auto n = new ThemeArt;
        if (!n->init()) { delete n; return nullptr; }
        n->autorelease(); return n;
    }
    bool init() override {
        if (!CCNode::init()) return false;
        art = CCDrawNode::create(); addChild(art);
        scheduleUpdate(); update(0); return true;
    }
    void update(float dt) override {
        if (animateArt) phase += dt; art->clear();
        auto c = accent(); auto b = panelColor();
        ccColor4F ink{c.r/255.f,c.g/255.f,c.b/255.f,.32f};
        CCPoint panel[] = {{-215,-135},{215,-135},{215,135},{-215,135}};
        art->drawPolygon(panel,4,{b.r/255.f,b.g/255.f,b.b/255.f,.97f},0,{0,0,0,0});
        // Dashboard header and navigation separator, layered over the theme base.
        CCPoint header[] = {{-215,101},{215,101},{215,135},{-215,135}};
        art->drawPolygon(header,4,{.035f,.045f,.075f,.85f},0,{0,0,0,0});
        art->drawSegment({-205,70},{205,70},.45f,ink);
        art->drawSegment({-205,-115},{205,-115},.45f,ink);
        int theme = themeIndex();
        if (theme == 4) {
            for(int i=0;i<90;++i) {
                float x = float((i*137)%420)-210, y=float((i*73)%260)-130;
                art->drawDot({x,y}, .5f+(i%3)*.4f,{.75f,.8f,1.f,.25f+.18f*std::sin(phase*2+i)});
            }
            for(int i=0;i<12;++i) art->drawDot({-165.f+i*2.f,90.f-i*3.f},22.f-i,{.3f,.2f,.8f,.035f});
        } else if(theme == 5) {
            for(int i=0;i<5;++i) {
                float x=-210.f+i*8;
                art->drawSegment({x,-130},{x,130},.7f,ink);
                art->drawSegment({-210,125.f-i*5},{210,125.f-i*5},.5f,ink);
            }
        } else if(theme == 6) {
            for(int i=0;i<12;++i) {
                float y=-130.f+i*23;
                CCPoint spike[]={{-215,y},{-190.f+(i%3)*6,y+10},{-215,y+20}};
                art->drawPolygon(spike,3,ink,0,ink);
            }
        } else if(theme == 7) {
            for(int i=0;i<8;++i) {
                float y=-115.f+i*32, x=-195.f+(i%2)*12;
                CCPoint crystal[]={{x-10,y},{x-6,y+15},{x+4,y+20},{x+10,y+2},{x+3,y-12}};
                art->drawPolygon(crystal,5,{.45f,.18f,.65f,.25f},.6f,ink);
                art->drawSegment({x+4,y+20},{x+3,y-12},.6f,ink);
            }
        }
        if (theme >= 8 && theme <= 14) {
            for (int i=0;i<32;++i) {
                float x=float((i*137)%390)-195;
                float y=std::fmod(float(i*73)+phase*(theme==12?35.f:15.f),240.f)-120.f;
                if(theme==8 || theme==14) {
                    art->drawDot({x,y}, 3.f+i%7, {ink.r,ink.g,ink.b,.12f});
                    art->drawDot({x-1,y+2},1.f,ink);
                } else if(theme==9 || theme==10) {
                    art->drawSegment({x,y},{x,y+8.f+i%12},.7f,ink);
                    if(theme==9) art->drawSegment({x,y},{x+12,y},.7f,ink);
                } else if(theme==11) {
                    for(int k=0;k<3;++k) {float a=k*1.0472f; art->drawSegment({x-4*std::cos(a),y-4*std::sin(a)},{x+4*std::cos(a),y+4*std::sin(a)},.5f,ink);}
                } else if(theme==12) {
                    CCPoint flame[]={{x-4,y},{x+4,y},{x+2,y+12}}; art->drawPolygon(flame,3,ink,0,ink);
                } else {
                    art->drawDot({x,y},3.f,ink); art->drawDot({x+3,y+2},2.f,ink);
                }
            }
        }
        if (theme >= 16) {
            for (int i=0;i<24;++i) {
                float x=float((i*137)%390)-195, y=float((i*73)%240)-120;
                float r=5.f+3.f*std::sin(phase+i);
                if(theme==16) { art->drawSegment({x,y},{x+8,y+12},1.f,ink); art->drawDot({x+8,y+12},r,ink); }
                else if(theme==17) { art->drawDot({x,y},r,ink); art->drawDot({x+5,y},r,ink); }
                else if(theme==18) { CCPoint p[]={{x-r,y},{x,y+r},{x+r,y},{x,y-r}}; art->drawPolygon(p,4,{0,0,0,0},.7f,ink); }
                else { art->drawSegment({x-r,y},{x+r,y},.7f,ink); art->drawSegment({x,y-r},{x,y+r},.7f,ink); }
            }
        }
        for(int band=0;band<5;++band) {
            CCPoint prev;
            for(int j=0;j<=64;++j) {
                float y=-130.f+j*260.f/64.f;
                float x=190.f+12.f*std::sin(y*.032f+phase*1.2f+band*.36f)+5.f*std::sin(y*.06f-phase*.7f);
                CCPoint pt{x,y};
                if(j) art->drawSegment(prev,pt, .65f+band*.16f,{ink.r,ink.g,ink.b,.13f+band*.025f});
                prev=pt;
            }
        }
    }
};

class NicoPopup : public Popup {
    struct Btn { CCScale9Sprite* bg; CCLabelBMFont* label; CCMenuItemSpriteExtra* item; };
    struct Switch { CCScale9Sprite* track; CCDrawNode* knob; bool* value; };
    TextInput* m_search = nullptr;
    TextInput* m_color = nullptr;
    CCLabelBMFont* m_perf = nullptr;
    std::vector<std::pair<CCNode*, std::string>> m_features;
    TextInput* m_name = nullptr;
    CCLabelBMFont* m_stats = nullptr;
    Btn m_record{}, m_replay{}, m_speed{}, m_theme{}, m_size{};
    Btn m_selector{}, m_clickRate{};
    bool m_wasSelecting = false;
    int m_previousTab = -1;
    bool m_selecting = false;
    std::array<Btn, 5> m_tabs{};
    std::array<Btn, 5> m_rows{};
    std::vector<Switch> m_switches;
    std::vector<std::pair<CCNode*, int>> m_paged;
    std::vector<std::string> m_names;
    size_t m_page = 0;
    size_t m_specialPage = 0;
    bool m_replayTools = false;
    size_t m_editIndex = 0;
    CCLabelBMFont* m_editInfo = nullptr;
    std::string m_armed;
    int m_building = -1;

    template <class F>
    Btn button(char const* text, float x, float y, float w, F action) {
        auto node = CCNode::create();
        node->setContentSize({w, 25.f});
        auto edge = box(w + 1.f, 26.f, accent());
        edge->setPosition({w / 2, 12.5f});
        edge->setOpacity(105);
        node->addChild(edge);
        // Visible individual control outline.
        auto bg = box(w, 25.f, {27, 30, 43});
        bg->setOpacity(255);
        node->addChild(bg);
        auto label = CCLabelBMFont::create(text, "chatFont.fnt");
        label->setPosition({w / 2, 13.f});
        label->limitLabelWidth(w - 12.f, .76f, .1f);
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
        b.label->limitLabelWidth(b.item->getContentSize().width - 10.f, .7f, .1f);
        b.bg->setColor(on ? accent() : ccColor3B{27, 30, 43});
        b.label->setColor(on ? ccColor3B{12, 15, 24} : ccColor3B{235, 239, 250});
        b.bg->setOpacity(255);
    }

    CCLabelBMFont* text(char const* value, float x, float y) {
        auto label = CCLabelBMFont::create(value, "chatFont.fnt");
        label->setScale(.65f);
        label->setColor(accent());
        m_mainLayer->addChildAtPosition(label, Anchor::Center, {x, y});
        if (m_building >= 0) m_paged.push_back({label, m_building});
        return label;
    }

    void card(float x, float y, float w, float h, int page) {
        auto node = box(w, h, {13, 25, 50});
        m_mainLayer->addChildAtPosition(node, Anchor::Center, {x, y});
        m_paged.push_back({node, page});
    }

    void refresh() {
        for (auto const& [node, page] : m_paged) node->setVisible(page == tab || (page == 5 && tab == 0 && m_replayTools) || (page == 6 && tab == 0));
        char const* titles[] = {"Replay", "Assist", "Settings", "Visuals", "special:3"};
        set(m_selector, titles[tab], false);
        for (int i = 0; i < 5; ++i) {
            set(m_tabs[i], titles[i], tab == i);
            auto item = m_tabs[i].item;
            item->setVisible(true);
            if (specialSidebar && m_previousTab != tab) {
                item->stopAllActions(); item->setScale(.65f);
                item->runAction(CCEaseBackOut::create(CCScaleTo::create(.24f + i * .04f, 1.f)));
            }
        }
        if (!m_selecting && (m_wasSelecting || m_previousTab != tab)) {
            for (auto const& [node, page] : m_paged) if (page == tab) {
                if (auto item = typeinfo_cast<CCMenuItemSpriteExtra*>(node)) {
                    item->stopAllActions(); item->setScale(.88f);
                    item->runAction(CCEaseSineOut::create(CCScaleTo::create(.20f, 1.f)));
                }
            }
        }
        m_wasSelecting = m_selecting; m_previousTab = tab;
        m_bgSprite->setVisible(false);
        set(m_clickRate, fmt::format("Auto click interval: {} ticks", clickPeriod), false);
        if (m_selecting) for (auto const& [node, page] : m_paged) node->setVisible(false);
        set(m_record, mode == Mode::Record ? "[X] Record" : "[ ] Record", mode == Mode::Record);
        set(m_replay, mode == Mode::Replay ? "[X] Replay" : "[ ] Replay", mode == Mode::Replay);
        set(m_speed, fmt::format("Speed: {}x", speed), speed != 1.f);
        char const* themes[] = {"Cyan", "Blue", "Purple", "Green", "Galaxy", "Golden", "Bloodbath", "Amethyst", "Frutiger Aero", "Cyberpunk", "Matrix", "Frost", "Inferno", "Sakura", "Ocean", "PS3", "Emerald Forest", "Vaporwave", "Sapphire", "Solar", "Aurora", "Obsidian", "Holographic", "Retro Arcade", "Deep Space", "Cherry Blossom"};
        set(m_theme, fmt::format("Theme: {}", themes[themeIndex()]), false);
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
            m_rows[i].item->setVisible(has && tab == 0 && !m_selecting && !m_replayTools);
            if (has) set(m_rows[i], m_names[n], m_names[n] == picked);
        }
        if (tab == 0 && m_replayTools) { for (auto const& [node, page] : m_paged) if (page == 0) node->setVisible(false); }
        m_stats->setString(fmt::format("Inputs: {}   Frame: {}", inputs.size(), current).c_str());
    }

    bool init() {
        if (!Popup::init(430.f, 270.f, "square02b_001.png", {0, 0, 80, 80})) return false;
        menuOpen = true;
        m_bgSprite->setVisible(false);
        auto art = ThemeArt::create();
        m_mainLayer->addChildAtPosition(art, Anchor::Center, {0.f, 0.f});
        art->setZOrder(-1);
        text("NICO / STUDIO", -120.f, 116.f)->setScale(1.f);
        text("Created by: nicolaegg/orbitplayer", 0.f, -122.f)->setScale(.45f);
        m_selector = button("Replay", 150.f, 115.f, 100.f, [this] { tab = (tab + 1) % 5; });
        for (int i = 0; i < 5; ++i)
            m_tabs[i] = button("", -164.f + 82.f * i, 87.f, 78.f, [this, i] { tab = i; m_selecting = false; });

        m_building = 0;
        text("MACRO LIBRARY", -140.f, 62.f);
        for (size_t i = 0; i < 5; ++i) {
            m_rows[i] = button("-", -140.f, 39.f - 27.f * i, 120.f, [this, i] {
                size_t n = m_page * 5 + i;
                if (n >= m_names.size()) return;
                m_name->setString(m_names[n]);
                load(m_names[n]);
            });
        }
        button("More", -140.f, -100.f, 70.f, [this] { ++m_page; });
        m_name = TextInput::create(235.f, "Macro name", "chatFont.fnt");
        m_name->setString(clean(levelName));
        m_mainLayer->addChildAtPosition(m_name, Anchor::Center, {68.f, 55.f});
        m_paged.push_back({m_name, 0});
        m_record = button("Record", -15.f, 20.f, 78.f, [this] { if (mode == Mode::Record) { mode = Mode::Off; lastRun = inputs; } else { inputs.clear(); lastRun.clear(); nextInput = 0; m_name->setString(clean(levelName)); mode = Mode::Record; } });
        m_replay = button("Replay", 68.f, 20.f, 78.f, [] { if (mode == Mode::Replay) { mode = Mode::Off; return; } if (inputs.empty()) return toast("Load or record a macro first"); nextInput = 0; mode = Mode::Replay; if (auto pl = PlayLayer::get()) pl->m_isTestMode = true; });
        button("Continue", 151.f, 20.f, 78.f, [] {
            std::erase_if(inputs, [](Input const& i) { return i.frame >= current; });
            mode = Mode::Record;
        });
        button("Save", -15.f, -10.f, 78.f, [this] {
            save(clean(m_name->getString()));
            if (!selected.empty()) m_name->setString(selected);
        });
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

        m_building = -1;
        auto tools = button("Replay tools", 135.f, -104.f, 110.f, [this]{ m_replayTools = !m_replayTools; });
        m_paged.push_back({tools.item, 6});
        m_building = 5;
        m_editInfo = text("Input editor", 0.f, 48.f);
        button("Previous input", -80.f, 15.f, 145.f, [this]{ if(m_editIndex) --m_editIndex; });
        button("Next input", 80.f, 15.f, 145.f, [this]{ if(m_editIndex+1<inputs.size()) ++m_editIndex; });
        button("Frame -1", -80.f, -16.f, 145.f, [this]{ if(mode==Mode::Off && m_editIndex<inputs.size() && inputs[m_editIndex].frame>0 && (!m_editIndex || inputs[m_editIndex].frame>inputs[m_editIndex-1].frame)) --inputs[m_editIndex].frame; });
        button("Frame +1", 80.f, -16.f, 145.f, [this]{ if(mode==Mode::Off && m_editIndex<inputs.size() && (m_editIndex+1==inputs.size() || inputs[m_editIndex].frame<inputs[m_editIndex+1].frame)) ++inputs[m_editIndex].frame; });
        button("Save backup", -80.f, -47.f, 145.f, []{ if(mode==Mode::Off) save(clean(levelName)+"-backup"); });
        button("Duplicate macro", 80.f, -47.f, 145.f, []{ if(mode==Mode::Off) save(clean(levelName)+"-copy"); });
        button("Back to replay", 0.f, -82.f, 200.f, [this]{ m_replayTools=false; });
        m_building = 1;
        toggle("Safe Noclip", 45.f, &noclip);
        toggle("Auto Clicker", 12.f, &autoclick);
        m_speed = button("", 0.f, -21.f, 300.f, [] {
            speed = speed == 1.f ? .75f : speed == .75f ? .5f : speed == .5f ? .25f : speed == .25f ? 2.f : 1.f;
        });
        m_clickRate = button("", 0.f, -54.f, 300.f, [] { clickPeriod = clickPeriod == 20 ? 10 : clickPeriod == 10 ? 40 : 20; });
        toggle("Input buffer (next tick)", -87.f, &inputBuffer);

        m_building = 2;
        m_theme = button("", 0.f, 45.f, 300.f, [] {
            Mod::get()->setSavedValue<int>("theme", (themeIndex() + 1) % 26);
        });
        m_size = button("", 0.f, 12.f, 300.f, [] {
            Mod::get()->setSavedValue<int>("button-size", (Mod::get()->getSavedValue<int>("button-size", 1) + 1) % 3);
        });
        toggle("Animated theme effects", -21.f, &animateArt);
        button("Reset settings", 0.f, -54.f, 300.f, [] {
            Mod::get()->setSavedValue<int>("theme", 0);
            Mod::get()->setSavedValue<int>("button-size", 1);
            Mod::get()->setSavedValue<double>("button-x", -1.0);
            speed = 1.f;
            noclip = autoclick = inputBuffer = autoSave = false; pending.clear();
            showTPS = showFPS = false; showHud = true; clickPeriod = 20;
            toast("Settings reset");
        });
        toggle("Auto save completed recordings", -87.f, &autoSave);

        m_building = 3;
        toggle("Replay HUD", 45.f, &showHud);
        toggle("TPS counter", 12.f, &showTPS);
        toggle("FPS counter", -21.f, &showFPS);
        toggle("Input counter", -54.f, &showInputs);
        toggle("Frame counter", -87.f, &showFrame);
        m_building = 4;
        m_search = TextInput::create(280.f, "Search special features", "chatFont.fnt");
        m_mainLayer->addChildAtPosition(m_search, Anchor::Center, {0.f, 60.f});
        m_paged.push_back({m_search, 4});
        m_color = TextInput::create(135.f, "RGB hex (e.g. 9576CB)", "chatFont.fnt");
        m_mainLayer->addChildAtPosition(m_color, Anchor::Center, {-80.f, 34.f});
        m_paged.push_back({m_color, 4});
        auto feature = [this](char const* name, float x, float y, auto action) {
            auto b = button(name, x, y, 140.f, action); m_features.push_back({b.item, name});
        };
        auto color = [this](char const* key) {
            auto v = m_color->getString();
            if (v.size() != 6 || v.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return toast("Enter six hex digits");
            Mod::get()->setSavedValue<int>(key, std::stoi(v, nullptr, 16)); customTheme = true;
        };
        feature("Set accent", 80.f, 48.f, [color]{ color("custom-accent"); });
        feature("Set background", -80.f, 17.f, [color]{ color("custom-bg"); });
        feature("Toggle custom theme", 80.f, 17.f, []{ customTheme = !customTheme; });
        feature("Resize window", -80.f, -14.f, [this]{ float v = m_mainLayer->getScale(); m_mainLayer->setScale(v > .95f ? .8f : v > .7f ? .65f : 1.f); });
        feature("Animated sidebar", 80.f, -14.f, []{ specialSidebar = !specialSidebar; });
        feature("Move window left", -80.f, -45.f, [this]{ m_mainLayer->setPositionX(m_mainLayer->getPositionX()-10.f); });
        feature("Move window right", 80.f, -45.f, [this]{ m_mainLayer->setPositionX(m_mainLayer->getPositionX()+10.f); });
        feature("Performance monitor", -80.f, -76.f, []{ performance = !performance; });
        feature("Replay HUD", 80.f, -76.f, []{ showHud = !showHud; });
        feature("Random theme", -80.f, -76.f, []{ static std::mt19937 rng(std::random_device{}()); customTheme=false; Mod::get()->setSavedValue<int>("theme", std::uniform_int_distribution<int>(0,25)(rng)); });
        feature("Reset window", 80.f, -76.f, [this]{ m_mainLayer->setScale(1.f); m_mainLayer->setPosition(CCPoint{CCDirector::get()->getWinSize().width/2.f, CCDirector::get()->getWinSize().height/2.f}); });
        button("Previous", -125.f, -91.f, 90.f, [this]{ if(m_specialPage) --m_specialPage; });
        button("Next", 125.f, -91.f, 90.f, [this]{ ++m_specialPage; });
        m_perf = text("", 0.f, -108.f);
        m_building = -1;
        this->scheduleUpdate();
        this->refresh();
        static std::mt19937 surpriseRng(std::random_device{}());
        if(std::uniform_int_distribution<int>(1,100000)(surpriseRng)==1) {
            auto ghost=text("BOO!",0.f,0.f); ghost->setScale(.1f); ghost->setZOrder(100);
            ghost->runAction(CCSequence::create(CCScaleTo::create(.25f,2.f),CCDelayTime::create(.6f),CCFadeOut::create(.4f),nullptr));
        }
        m_mainLayer->setScale(.94f);
        m_mainLayer->runAction(CCEaseSineOut::create(CCScaleTo::create(.20f, 1.f)));
        return true;
    }

public:
    void update(float) override {
        if (!m_search || !m_perf) return;
        auto q = m_search->getString();
        if(m_editInfo) {
            if(inputs.empty()) m_editInfo->setString("No inputs loaded");
            else { m_editIndex=std::min(m_editIndex,inputs.size()-1); auto const& in=inputs[m_editIndex]; m_editInfo->setString(fmt::format("Input {}/{} | Frame {} | {}",m_editIndex+1,inputs.size(),in.frame,in.down?"Press":"Release").c_str()); }
        }
        size_t match=0;
        for (auto const& [node, name] : m_features) {
            auto a = name; auto b = q;
            for (auto& c : a) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (auto& c : b) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            bool found=a.find(b)!=std::string::npos;
            size_t index=found?match++:0;
            bool visible=found && index/6==m_specialPage;
            node->setVisible(tab==4 && !m_selecting && visible);
            if(visible) { auto center=m_buttonMenu->getContentSize(); node->setPosition({center.width/2+(index%2?80.f:-80.f),center.height/2+5.f-29.f*((index%6)/2)}); }

        }
        if(m_specialPage && m_specialPage*6>=match) m_specialPage=0;
        m_perf->setVisible(tab == 4 && !m_selecting && performance);
        m_perf->setString(fmt::format("FPS: {:.1f} | TPS: {:.1f} | Inputs: {}", measuredFPS, measuredTPS, inputs.size()).c_str());
    }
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
            x = win.width - m_radius - 12.f;
            y = win.height - m_radius - 12.f;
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
        if (!m_moved) { if (auto popup = NicoPopup::create()) popup->show(); return; }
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
