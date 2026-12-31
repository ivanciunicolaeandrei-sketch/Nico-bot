#include <zlib.h>
#include <cstring>
#include <cstring>
#include <cstdint>
#include <charconv>
#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/utils/general.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/utils/async.hpp>
#include <algorithm>
#include <sstream>
#include <cmath>
#include <cctype>
#include <random>
#include <cstring>
#include <cstdint>

using namespace geode::prelude;

struct Input { int frame; int button; bool p1; bool down; };
enum class Mode { Off, Record, Replay };

static Mode mode = Mode::Off;
static std::vector<Input> inputs, lastRun;
static std::string selected;
static size_t nextInput = 0;
static int replayLate = 0, replayMaxDelay = 0;
static int current = 0, clickTick = 0;
static bool injecting = false, noclip = false, autoclick = false;
static bool autoSave = false, animateArt = true;
static void save(std::string const& name);
static std::string clean(std::string name);
static float speed = 1.f;
static bool showHud = true;
static bool showTPS = false, showFPS = false;
static float measuredTPS = 0.f, measuredFPS = 0.f, sampleTime = 0.f;
static int ticks = 0, frames = 0;
static int clickPeriod = 20;
static std::string levelName = "macro";
static std::vector<Input> cleared;
static int tps = 240, macroTps = 240;
static constexpr int maxUserTps = 100000;
static int tpsBypassValue = 240;
static bool tpsBypasser = false;
static bool hitboxes = false, stepper = false, stepQueued = false, dualClick = false, deathFlash = false;
static bool inStep = false, lastStep = true, hookSeen = false, hookChecked = false, tpsUnsupported = false;
static double tickClock = 0.0;
static float flash = 0.f;
static void autosave();
static std::vector<int> presses;
static int sessionAttempts = 0, noclipHits = 0, lastHitFrame = -100;
static bool held = false, autoLoad = false;
static bool showPercent = false, showCPS = false, showAttempts = false, showHits = false, showClicks = false;
static PlayLayer* seenLevel = nullptr;
static void autoLoadFor(std::string const& name);

static bool hasPress(std::vector<Input> const& run) {
    return std::any_of(run.begin(), run.end(), [](Input const& i) { return i.down; });
}
// after a death the current attempt is empty, so fall back to the previous one
static std::vector<Input> const& bestRun() {
    return hasPress(inputs) || lastRun.empty() ? inputs : lastRun;
}
static void stopRecording() {
    if (!hasPress(inputs) && !lastRun.empty()) inputs = lastRun;
    lastRun = inputs;
    nextInput = 0;
    mode = Mode::Off;
}
// is this button currently held in the recording?
static bool isDown(int button, bool p1) {
    for (auto it = inputs.rbegin(); it != inputs.rend(); ++it)
        if (it->button == button && it->p1 == p1) return it->down;
    return false;
}
// after trimming to a checkpoint, release anything left stuck down
static void closeHeld(int frame) {
    for (int player = 0; player < 2; ++player)
        for (int button = 1; button <= 3; ++button)
            if (isDown(button, player == 1)) inputs.push_back({frame, button, player == 1, false});
}
static void shiftInput(size_t index, int by) {
    if (mode != Mode::Off || index >= inputs.size()) return;
    int low = index ? inputs[index - 1].frame : 0;
    int high = index + 1 < inputs.size() ? inputs[index + 1].frame : inputs[index].frame + 100000;
    inputs[index].frame = std::clamp(inputs[index].frame + by, low, std::max(low, high));
    lastRun.clear();
}
static std::string duration(int frame) {
    int sec = frame / macroTps;
    return fmt::format("{}:{:02}", sec / 60, sec % 60);
}

static bool assisted() {
    return mode == Mode::Replay || noclip || autoclick || speed != 1.f || tps != 240 || stepper || hitboxes;
}

class $modify(GJBaseGameLayer) {
    void handleButton(bool down, int button, bool p1) {
        bool playing = PlayLayer::get();
        if (playing && mode == Mode::Replay && !injecting) return;
        if (playing && mode == Mode::Record) current = m_gameState.m_currentProgress;
        GJBaseGameLayer::handleButton(down, button, p1);
        if (playing && button == 1) {
            held = down;
            if (down) presses.push_back(current);
        }
        if (playing && mode == Mode::Record && down != isDown(button, p1)) inputs.push_back({current, button, p1, down});
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (auto pl = PlayLayer::get()) {
            if (mode == Mode::Replay && !tpsUnsupported) tps = macroTps;
            if (!isHalfTick) ++ticks;
            current = m_gameState.m_currentProgress;
            if (pl->m_level) levelName = pl->m_level->m_levelName;
            // no saved progress once the bot or a cheat has helped
            if (assisted()) pl->m_isTestMode = true;
            if (pl != seenLevel && pl->m_level) {
                seenLevel = pl;
                if (autoLoad && mode == Mode::Off) autoLoadFor(levelName);
            }
            if (mode == Mode::Replay) {
                injecting = true;
                while (nextInput < inputs.size() && inputs[nextInput].frame <= current) {
                    auto in = inputs[nextInput++];
                    if (current > in.frame) { ++replayLate; replayMaxDelay = std::max(replayMaxDelay, current - in.frame); }
                    this->handleButton(in.down, in.button, in.p1);
                }
                injecting = false;
            } else if (autoclick && !isHalfTick) {
                ++clickTick;
                if (clickTick % clickPeriod == 1) {
                    this->handleButton(true, 1, true);
                    if (dualClick) this->handleButton(true, 1, false);
                }
                if (clickTick % clickPeriod == 1 + clickPeriod / 2) {
                    this->handleButton(false, 1, true);
                    if (dualClick) this->handleButton(false, 1, false);
                }
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    double getModifiedDelta(float dt) {
        if (inStep) { hookSeen = true; return dt; }
        return GJBaseGameLayer::getModifiedDelta(dt);
    }

    void update(float dt) {
        if (mode == Mode::Replay && !tpsUnsupported) tps = macroTps;
        if (!PlayLayer::get() || (tps == 240 && !stepper) || m_resumeTimer > 0) {
            tickClock = 0.0;
            GJBaseGameLayer::update(dt);
            return;
        }
        double tick = 1.0 / tps;
        int count = 0;
        if (stepper) {
            count = stepQueued ? 1 : 0;
            stepQueued = false;
        } else {
            // Keep enough accumulated time for low custom TPS values as well as high-TPS catch-up.
            tickClock = std::min(tickClock + dt, std::max(.05, tick));
            count = static_cast<int>(tickClock / tick);
            // Bound catch-up work so a very high entered TPS cannot freeze a render.
            count = std::min(count, 4096);
            tickClock -= count * tick;
        }
        float tickDt = static_cast<float>(tick) * std::min(m_gameState.m_timeWarp, 1.f);
        for (int i = 0; i < count; ++i) {
            m_extraDelta = 0.0;
            lastStep = i == count - 1;
            inStep = true;
            hookSeen = false;
            GJBaseGameLayer::update(tickDt);
            inStep = false;
            if (!hookChecked) {
                hookChecked = true;
                if (!hookSeen) {
                    tpsUnsupported = true;
                    tps = 240;
                    tpsBypasser = false;
                    Mod::get()->setSavedValue<bool>("tps-bypasser", false);
                    if (mode == Mode::Replay && macroTps != 240) {
                        mode = Mode::Off;
                        nextInput = 0;
                        injecting = true;
                        for (int b = 1; b <= 3; ++b) {
                            this->handleButton(false, b, true);
                            this->handleButton(false, b, false);
                        }
                        injecting = false;
                    } else if (mode == Mode::Record && macroTps != 240) {
                        mode = Mode::Off;
                        inputs.clear();
                        lastRun.clear();
                        macroTps = 240;
                    }
                    stepper = false;
                    tickClock = 0.0;
                    Notification::create("TPS bypass is not supported on this device; replay stopped safely", NotificationIcon::Error)->show();
                    break;
                }
            }
        }
        lastStep = true;
        m_extraDelta = 0.0;
    }
};

class $modify(PlayLayer) {
    void resetLevel() {
        if (mode == Mode::Replay) {
            injecting = true;
            for (int b = 1; b <= 3; ++b) {
                this->handleButton(false, b, true);
                this->handleButton(false, b, false);
            }
            injecting = false;
        }
        if (mode == Mode::Record && std::any_of(inputs.begin(), inputs.end(), [](Input const& i) { return i.down; }))
            lastRun = inputs;
        PlayLayer::resetLevel();
        int now = m_gameState.m_currentProgress;
        if (mode == Mode::Record) {
            std::erase_if(inputs, [now](Input const& i) { return i.frame >= now; });
            closeHeld(now);
        }
        tickClock = 0.0;
        flash = 0.f;
        stepQueued = false;
        nextInput = 0;
        while (nextInput < inputs.size() && inputs[nextInput].frame < now) ++nextInput;
        replayLate = replayMaxDelay = 0;
        if (mode == Mode::Replay && now > 0) {
            bool states[2][4] = {};
            for (size_t i = 0; i < nextInput; ++i) {
                auto const& in = inputs[i];
                if (in.button >= 1 && in.button <= 3) states[in.p1 ? 0 : 1][in.button] = in.down;
            }
            injecting = true;
            for (int p = 0; p < 2; ++p) for (int b = 1; b <= 3; ++b)
                this->handleButton(states[p][b], b, p == 0);
            injecting = false;
        }
        current = now;
        clickTick = 0;
        presses.clear();
        held = false;
        noclipHits = 0;
        lastHitFrame = -100;
        ++sessionAttempts;
    }

    // bug: replay stayed on after leaving, and locked input in the next level
    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        static bool drew = false;
        if (!m_debugDrawNode) return;
        if (hitboxes) {
            bool was = m_isDebugDrawEnabled;
            m_isDebugDrawEnabled = true;
            this->updateDebugDraw();
            m_isDebugDrawEnabled = was;
            m_debugDrawNode->setVisible(true);
            drew = true;
        } else if (drew) {
            m_debugDrawNode->clear();
            m_debugDrawNode->setVisible(false);
            drew = false;
        }
    }

    // only refresh what is visible on the last tick of a frame
    void updateVisibility(float dt) {
        static float skipped = 0.f;
        if (inStep && !lastStep) { skipped += dt; return; }
        PlayLayer::updateVisibility(dt + skipped);
        skipped = 0.f;
    }

    void onQuit() {
        autosave();
        if (mode == Mode::Record) stopRecording();
        mode = Mode::Off;
        seenLevel = nullptr;
        sessionAttempts = 0;
        tps = tpsBypasser ? tpsBypassValue : 240;
        tickClock = 0.0;
        stepper = false;
        PlayLayer::onQuit();
    }

    void levelComplete() {
        if (mode == Mode::Record) {
            autosave();
            lastRun = inputs;
            if (autoSave && !inputs.empty()) save(clean(levelName));
            mode = Mode::Off;
            log::info("Recording finished with {} inputs", inputs.size());
        }
        PlayLayer::levelComplete();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        if (noclip && object != m_anticheatSpike) {
            if (current - lastHitFrame > 12) {
                ++noclipHits;
                if (deathFlash) flash = .35f;
            }
            lastHitFrame = current;
            return;
        }
        PlayLayer::destroyPlayer(player, object);
    }
};

class StepButton : public CCLayer {
    CCPoint m_center;

    bool init() override {
        if (!CCLayer::init()) return false;
        auto win = CCDirector::get()->getWinSize();
        m_center = CCPoint(win.width - 40.f, 80.f);
        auto dot = CCDrawNode::create();
        dot->drawDot(m_center, 24.f, {.1f, .5f, .9f, .7f});
        this->addChild(dot);
        auto label = CCLabelBMFont::create("STEP", "bigFont.fnt");
        label->setScale(.35f);
        label->setPosition(m_center);
        this->addChild(label);
        this->setTouchEnabled(true);
        return true;
    }

    void registerWithTouchDispatcher() override {
        CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -600, true);
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
        auto pl = PlayLayer::get();
        if (!stepper || !pl || pl->m_isPaused || touch->getLocation().getDistance(m_center) > 28.f) return false;
        stepQueued = true;
        return true;
    }

public:
    static StepButton* create() {
        auto button = new StepButton;
        if (button->init()) {
            button->autorelease();
            return button;
        }
        delete button;
        return nullptr;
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
        std::erase_if(presses, [](int f) { return f <= current - tps; });
        std::string info;
        if (showHud && mode == Mode::Record) info = fmt::format("REC {}", inputs.size());
        if (showHud && mode == Mode::Replay) info = fmt::format("PLAY {}/{} | {} TPS | Late {} (max {}f)", nextInput, inputs.size(), macroTps, replayLate, replayMaxDelay);
        if (showPercent) info += fmt::format("  {:.2f}%", pl->getCurrentPercent());
        if (showCPS) info += fmt::format("  CPS: {}", presses.size());
        if (showAttempts) info += fmt::format("  Att: {}", sessionAttempts);
        if (showHits && noclip) info += fmt::format("  Hits: {}", noclipHits);
        if (showTPS) info += fmt::format("  TPS: {:.0f}", measuredTPS);
        if (showFPS) info += fmt::format("  FPS: {:.0f}", measuredFPS);
        hud->setVisible(!info.empty());
        hud->setString(info.c_str());

        float iconX = CCDirector::get()->getWinSize().width / 2 - hud->getScaledContentSize().width / 2 - 9.f;
        auto mark = [&](char const* id, char const* file, bool on) {
            auto icon = static_cast<CCSprite*>(pl->getChildByID(id));
            if (!icon) {
                icon = CCSprite::create(file);
                if (!icon) return;
                icon->setID(id);
                icon->setScale(9.f / icon->getContentSize().width);
                pl->addChild(icon, 1000);
            }
            icon->setPosition({iconX, 12.f});
            icon->setVisible(on);
        };
        mark("rec-icon"_spr, "nb-rec.png"_spr, showHud && mode == Mode::Record);
        mark("play-icon"_spr, "nb-play.png"_spr, showHud && mode == Mode::Replay);

        auto dot = static_cast<CCDrawNode*>(pl->getChildByID("click-dot"_spr));
        if (!dot) {
            dot = CCDrawNode::create();
            dot->setID("click-dot"_spr);
            dot->setPosition({24.f, 24.f});
            pl->addChild(dot, 1000);
        }
        dot->clear();
        if (showClicks) dot->drawDot({0.f, 0.f}, held ? 11.f : 8.f, held ? ccColor4F{.3f, .95f, 1.f, .9f} : ccColor4F{1.f, 1.f, 1.f, .25f});

        auto step = pl->getChildByID("step-button"_spr);
        if (!step && stepper) {
            if (auto made = StepButton::create()) {
                made->setID("step-button"_spr);
                pl->addChild(made, 1001);
                step = made;
            }
        }
        if (step) step->setVisible(stepper);

        flash = std::max(0.f, flash - dt * 2.f);
        auto red = static_cast<CCLayerColor*>(pl->getChildByID("hit-flash"_spr));
        if (!red) {
            red = CCLayerColor::create({255, 40, 60, 0});
            red->setID("hit-flash"_spr);
            pl->addChild(red, 999);
        }
        red->setOpacity(static_cast<GLubyte>(flash * 255));
    }
};

static std::string clean(std::string name) {
    // Keep native macro extensions intact when a filename is entered or renamed.
    std::string ext;
    auto dot = name.find_last_of('.');
    if (dot != std::string::npos) {
        auto candidate = name.substr(dot);
        for (auto& c : candidate) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (candidate == ".gdr" || candidate == ".gdr2" || candidate == ".cml" || candidate == ".ast") {
            ext = candidate;
            name.resize(dot);
        }
    }
    std::erase_if(name, [](unsigned char c) { return !std::isalnum(c) && c != '_' && c != '-' && c != ' '; });
    if (name.empty()) name = "macro";
    return name + ext;
}

static auto customRoot() {
    return Mod::get()->getConfigDir() / ".." / "nico-bot";
}
static bool nativeMacro(std::string const& name) {
    return name.ends_with(".gdr") || name.ends_with(".gdr2") || name.ends_with(".cml") || name.ends_with(".ast");
}
static auto macroPath(std::string const& name) {
    auto dir = customRoot() / "macros";
    (void) utils::file::createDirectoryAll(dir);
    return dir / (nativeMacro(name) ? name : name + ".nico");
}

static std::vector<std::string> readNames() {
    std::vector<std::string> names;
    auto text = utils::file::readString(Mod::get()->getSaveDir() / "index.txt");
    if (text.isOk()) {
        std::istringstream in(text.unwrap());
        std::string n;
        while (std::getline(in, n)) if (!n.empty()) names.push_back(n);
    }
    names.clear();
    std::error_code ec;
    auto dir = std::filesystem::path(std::string((customRoot() / "macros").string()));
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            auto filename = it->path().filename().string();
            if (nativeMacro(filename)) names.push_back(filename);
            else if (it->path().extension() == ".nico") names.push_back(it->path().stem().string());
        }
    }
    std::sort(names.begin(), names.end());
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

static std::string serialize(std::vector<Input> const& run) {
    std::string data;
    if (macroTps != 240) data += fmt::format("tps {}\n", macroTps);
    for (auto const& i : run)
        data += fmt::format("{} {} {} {}\n", i.frame, i.button, int(i.p1), int(i.down));
    return data;
}

 // GDR MessagePack reader: bounded recursion and container lengths.
struct GdrReader {
    std::string const& data;
    size_t pos = 0;
    bool ok = true;
    uint64_t take(unsigned n) {
        uint64_t v = 0;
        if (n > data.size() - pos) { ok = false; return 0; }
        while (n--) v = (v << 8) | static_cast<unsigned char>(data[pos++]);
        return v;
    }
    std::string str(unsigned n) {
        if (n > data.size() - pos) { ok = false; return {}; }
        auto v = data.substr(pos, n); pos += n; return v;
    }
    matjson::Value read(unsigned depth = 0) {
        if (!ok || depth > 32) { ok = false; return nullptr; }
        auto c = take(1);
        if (c <= 127) return static_cast<int>(c);
        if (c >= 224) return static_cast<int>(c) - 256;
        if ((c & 224) == 160) return str(c & 31);
        if (c == 192) return nullptr;
        if (c == 194 || c == 195) return c == 195;
        if (c >= 204 && c <= 207) {
            auto v = take(1u << (c - 204));
            return static_cast<double>(v);
        }
        if (c >= 208 && c <= 211) {
            unsigned n = 1u << (c - 208);
            auto v = take(n);
            double d = static_cast<double>(v);
            if (v >> (n * 8 - 1)) d -= std::ldexp(1.0, n * 8);
            return d;
        }
        if (c == 202) {
            uint32_t bits = static_cast<uint32_t>(take(4)); float f;
            std::memcpy(&f, &bits, 4); return static_cast<double>(f);
        }
        if (c == 203) {
            uint64_t bits = take(8); double d;
            std::memcpy(&d, &bits, 8); return d;
        }
        if (c >= 217 && c <= 219) return str(static_cast<unsigned>(take(1u << (c - 217))));
        bool map = (c & 240) == 128 || c == 222 || c == 223;
        bool arr = (c & 240) == 144 || c == 220 || c == 221;
        if (!map && !arr) { ok = false; return nullptr; }
        auto n = c < 160 ? c & 15 : take((c == 220 || c == 222) ? 2 : 4);
        if (n > 200000 || n > data.size() - pos) { ok = false; return nullptr; }
        auto result = map ? matjson::Value::object() : matjson::Value::array();
        for (uint64_t j = 0; j < n && ok; ++j) {
            if (map) {
                auto key = read(depth + 1).asString();
                if (key.isErr()) { ok = false; break; }
                result[key.unwrap()] = read(depth + 1);
            } else result.push(read(depth + 1));
        }
        return result;
    }
};
// GDR2 v2: length-prefixed strings, big-endian floating metadata,
 // LEB128 integers and separate delta streams for each player.
static bool parseGdr2(std::string const& data, std::vector<Input>& out, int& rate) {
    if (data.size() < 4 || data.compare(0, 3, "GDR") != 0) return false;
    size_t pos = 3;
    bool ok = true;
    auto var = [&]() -> uint64_t {
        uint64_t v = 0;
        for (unsigned shift = 0; shift <= 63; shift += 7) {
            if (pos >= data.size()) { ok = false; return 0; }
            unsigned b = static_cast<unsigned char>(data[pos++]);
            if (shift == 63 && b > 1) { ok = false; return 0; }
            v |= uint64_t(b & 127) << shift;
            if (!(b & 128)) return v;
        }
        ok = false; return 0;
    };
    auto skip = [&](uint64_t n) {
        if (n > data.size() - pos) { ok = false; return; }
        pos += static_cast<size_t>(n);
    };
    auto str = [&]() { auto n = var(); skip(n); return n; };
    if (var() != 2) return false;
    bool ext = str() != 0;
    str(); str(); skip(4); var();
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        if (pos >= data.size()) return false;
        bits = (bits << 8) | static_cast<unsigned char>(data[pos++]);
    }
    double hz;
    std::memcpy(&hz, &bits, sizeof(hz));
    if (!std::isfinite(hz) || hz < 1 || hz > 960 || std::floor(hz) != hz) return false;
    var(); var(); auto ldm = var(); auto platform = var();
    if (ldm > 1 || platform > 1) return false;
    str(); var(); var(); str(); skip(var());
    auto deaths = var();
    if (!ok || deaths > 200000) return false;
    for (uint64_t i = 0; i < deaths && ok; ++i) var();
    auto count = var(), p1 = var();
    if (!ok || !count || count > 200000 || p1 > count) return false;
    std::vector<Input> decoded;
    decoded.reserve(static_cast<size_t>(count));
    uint64_t frame = 0;
    for (uint64_t i = 0; i < count; ++i) {
        if (i == p1) frame = 0;
        auto packed = var();
        auto delta = packed >> (platform ? 3 : 1);
        int button = platform ? int((packed >> 1) & 3) : 1;
        if (delta > 2147483647ULL - frame || button == 0) return false;
        frame += delta;
        if (ext) skip(var());
        if (!ok) return false;
        decoded.push_back({int(frame), button, i < p1, bool(packed & 1)});
    }
    if (pos != data.size()) return false;
    std::stable_sort(decoded.begin(), decoded.end(), [](auto const& a, auto const& b) { return a.frame < b.frame; });
    out = std::move(decoded); rate = int(hz); return true;
}

// CML input layout based on ZCB3 (Unlicense), bot/src/parser.rs.
static bool parseCml(std::string const& data, std::vector<Input>& out, int& rate) {
    if (data.size()<5 || (data.compare(0,4,"\xd7\x8a\x3e\x91") && data.compare(0,4,std::string("CML\0",4)))) return false;
    std::string payload=data;
    size_t bit=32;
    bool ok=true;
    auto read=[&](unsigned n)->uint64_t {
        uint64_t v=0;
        if (bit+n>payload.size()*8) {ok=false;return 0;}
        while(n--) {v=(v<<1)|((static_cast<unsigned char>(payload[bit/8])>>(7-bit%8))&1);++bit;}
        return v;
    };
    auto var=[&]()->uint64_t {
        uint64_t v=0;
        for(unsigned shift=0;shift<=63;shift+=7){
            auto b=read(8);
            if(!ok || (shift==63 && b>1)){ok=false;return 0;}
            v|=(b&127)<<shift;
            if(!(b&128))return v;
        }
        ok=false;return 0;
    };
    auto version=var();
    if(!ok || !(version==1||version==2||version==3||version==5||version==6||version==7))return false;
    if(version>=5){
        auto size=var();
        if(!ok||!size||size>64000000||data.size()>16000000)return false;
        std::string unpacked(static_cast<size_t>(size),'\0');
        z_stream z{};
        z.next_in=reinterpret_cast<Bytef*>(payload.data()+bit/8);
        z.avail_in=static_cast<uInt>(payload.size()-bit/8);
        z.next_out=reinterpret_cast<Bytef*>(unpacked.data());
        z.avail_out=static_cast<uInt>(size);
        if(inflateInit2(&z,31)!=Z_OK)return false;
        int status=inflate(&z,Z_FINISH);
        bool valid=status==Z_STREAM_END && z.total_out==size;
        inflateEnd(&z);
        if(!valid)return false;
        payload=std::move(unpacked);bit=0;
    }
    auto skipstr=[&](){auto n=var();if(!ok||n>(payload.size()*8-bit)/8){ok=false;return;}bit+=static_cast<size_t>(n)*8;};
    auto floating=[&](){
        uint32_t v=0;
        if(version==7)v=static_cast<uint32_t>(read(32));
        else for(unsigned i=0;i<4;++i)v|=static_cast<uint32_t>(read(8))<<(8*i);
        float f;std::memcpy(&f,&v,4);return f;
    };
    skipstr();skipstr();floating();floating();floating();auto hz=floating();
    if(!ok||!std::isfinite(hz)||hz<240||hz>960||std::floor(hz)!=hz)return false;
    var();var();read(version==7?1:8);var();skipstr();skipstr();var();skipstr();
    auto count=var();
    if(!ok||!count||count>200000)return false;
    std::vector<Input> decoded;decoded.reserve(static_cast<size_t>(count));
    int64_t frame=0;
    int64_t scale=version>=5?1000000:1;
    for(uint64_t i=0;i<count;++i){
        int64_t delta;
        if(version==7&&read(1))delta=1000000;
        else {auto v=var();delta=static_cast<int64_t>(v>>1)^-static_cast<int64_t>(v&1);}
        if(!ok||delta < -frame||delta>2147483647LL*scale-frame)return false;
        frame+=delta;
        auto flags=read(8);
        if(!ok)return false;
        int button=int((flags>>2)&15);
        if(button!=2&&button!=3)button=1;
        decoded.push_back({int(frame/scale),button,!(flags&2),bool(flags&1)});
    }
    // Physics corrections are not represented by Nico's input-only format.
    var();if(!ok)return false;
    std::stable_sort(decoded.begin(),decoded.end(),[](auto const& a,auto const& b){return a.frame<b.frame;});
    out=std::move(decoded);rate=int(hz);return true;
}

static bool parseGdr(std::string const& data, std::vector<Input>& out, int& rate) {
    if (data.compare(0, 3, "GDR") == 0) return parseGdr2(data, out, rate);
    if (parseCml(data, out, rate)) return true;
    GdrReader reader{data};
    auto root = reader.read();
    if (!reader.ok || reader.pos != data.size()) return false;
    auto rows = root["inputs"].asArray();
    if (rows.isErr()) return false;
    auto hz = root["framerate"].asDouble();
    if (hz.isErr()) return false;
    auto f = hz.unwrap();
    if (!std::isfinite(f) || f < 240 || f > 960 || std::floor(f) != f) return false;
    std::vector<Input> decoded;
    for (auto const& row : rows.unwrap()) {
        auto frame = row["frame"].asDouble();
        auto button = row["btn"].asDouble();
        auto p2 = row["2p"].asBool();
        auto down = row["down"].asBool();
        if (frame.isErr() || button.isErr() || p2.isErr() || down.isErr()) return false;
        auto x = frame.unwrap(), b = button.unwrap();
        if (!std::isfinite(x) || x < 0 || x > 2147483647 || std::floor(x) != x ||
            !std::isfinite(b) || b < 1 || b > 3 || std::floor(b) != b || decoded.size() >= 200000) return false;
        decoded.push_back({static_cast<int>(x), static_cast<int>(b), !p2.unwrap(), down.unwrap()});
    }
    if (decoded.empty()) return false;
    out = std::move(decoded); rate = static_cast<int>(f); return true;
}

static bool parse(std::string const& text, std::vector<Input>& out, int& rate) {
    std::istringstream in(text);
    rate = 240;
    if ((in >> std::ws).peek() == 't') {
        std::string tag;
        if (!(in >> tag >> rate) || tag != "tps" || rate < 1 || rate > maxUserTps) return false;
    }
    Input i;
    while (in >> i.frame >> i.button >> i.p1 >> i.down) {
        if (i.frame < 0 || i.button < 1 || i.button > 3 || out.size() >= 200000) return false;
        out.push_back(i);
    }
    return in.eof();
}
static void autosave() {
    if (mode != Mode::Record || !hasPress(bestRun())) return;
    auto name = clean(levelName) + "-autosave";
    if (utils::file::writeString(macroPath(name), serialize(bestRun())).isOk()) remember(name);
}

static void save(std::string const& name) {
    if (nativeMacro(name)) return toast("Original macro is read-only; save a new Nico recording instead");
    auto const& run = bestRun();
    if (run.empty()) return toast("Nothing recorded yet");
    std::string data = serialize(run);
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
    if (mode != Mode::Off) return toast("Stop replay or recording before loading another macro");
    auto text = utils::file::readString(macroPath(name));
    if (text.isErr()) return toast("No macro with that name");
    std::vector<Input> read;
    int fileTps = 240;
    if (!(nativeMacro(name) ? parseGdr(text.unwrap(), read, fileTps) : parse(text.unwrap(), read, fileTps))) return toast("Unsupported or damaged macro");
    if (read.empty()) return toast("That macro is empty. Record it again");
    inputs = read;
    macroTps = fileTps;
    tps = tpsBypasser ? tpsBypassValue : 240;
    tickClock = 0.0;
    mode = Mode::Off;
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

static bool isStarred(std::string const& name) {
    return Mod::get()->getSavedValue<bool>("star-" + name, false);
}
static std::vector<std::string> sortedNames() {
    auto names = readNames();
    std::stable_partition(names.begin(), names.end(), isStarred);
    return names;
}
static void autoLoadFor(std::string const& level) {
    auto name = clean(level);
    if (utils::file::readString(macroPath(name)).isOk()) { cleared = bestRun(); load(name); }
}
static std::string freeName(std::string const& base) {
    std::string name = base;
    for (int n = 2; n < 1000 && utils::file::readString(macroPath(name)).isOk(); ++n)
        name = fmt::format("{}-{}", base, n);
    return name;
}
static void copyMacro() {
    if (inputs.empty()) return toast("Load or record a macro first");
    std::string data = serialize(inputs);
    if (utils::clipboard::write(data)) toast("Macro copied");
    else toast("Copy failed");
}
static void pasteMacro() {
    if (mode != Mode::Off) return toast("Stop record or replay first");
    std::vector<Input> got;
    int fileTps = 240;
    if (!parse(utils::clipboard::read(), got, fileTps) || got.empty()) return toast("Clipboard is not a Nico macro");
    macroTps = fileTps;
    tps = tpsBypasser ? tpsBypassValue : 240;
    tickClock = 0.0;
    inputs = got;
    lastRun.clear();
    nextInput = 0;
    selected.clear();
    toast(fmt::format("Pasted {} inputs. Tap Save to keep it", inputs.size()));
}

static void renameMacro(std::string const& to) {
    if (selected.empty()) return toast("Tap a macro in the list first");
    if (to == selected) return toast("Type a new name first");
    if (utils::file::readString(macroPath(to)).isOk()) return toast("That name is taken");
    auto text = utils::file::readString(macroPath(selected));
    if (text.isErr() || utils::file::writeString(macroPath(to), text.unwrap()).isErr())
        return toast("Rename failed");
    bool star = isStarred(selected);
    Mod::get()->setSavedValue<bool>("star-" + selected, false);
    removeMacro(selected);
    remember(to);
    Mod::get()->setSavedValue<bool>("star-" + to, star);
    selected = to;
    toast("Renamed to " + to);
}

static bool specialSidebar = true;
static bool customTheme = false;
static bool performance = true;
static bool menuOpen = false;
static int tab = 0;

static std::pair<char const*, bool*> const flags[] = {
    {"auto-save", &autoSave}, {"animate", &animateArt}, {"hud", &showHud}, {"tps", &showTPS},
    {"fps", &showFPS}, {"percent", &showPercent}, {"cps", &showCPS}, {"attempts", &showAttempts},
    {"hits", &showHits}, {"clicks", &showClicks}, {"auto-load", &autoLoad}, {"sidebar", &specialSidebar},
    {"perf", &performance}, {"custom-theme", &customTheme}, {"death-flash", &deathFlash}};
static void saveSettings() {
    for (auto const& [key, value] : flags) Mod::get()->setSavedValue<bool>(key, *value);
    Mod::get()->setSavedValue<int>("click-period", clickPeriod);
    Mod::get()->setSavedValue<int>("tps-bypass-value", tpsBypassValue);
    Mod::get()->setSavedValue<bool>("tps-bypasser", tpsBypasser);
}
$on_mod(Loaded) {
    auto root = customRoot();
    (void) utils::file::createDirectoryAll(root / "macros");
    (void) utils::file::createDirectoryAll(root / "themes");
    std::error_code ec;
    auto oldDir = std::filesystem::path(std::string((Mod::get()->getSaveDir() / "macros").string()));
    auto newDir = std::filesystem::path(std::string((root / "macros").string()));
    if (!Mod::get()->getSavedValue<bool>("config-macros-migrated", false)) {
        bool ok = true;
        if (std::filesystem::exists(oldDir, ec)) {
            for (std::filesystem::directory_iterator it(oldDir, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->is_regular_file(ec) && it->path().extension() == ".nico") {
                    std::error_code copyError;
                    auto dest = newDir / it->path().filename();
                    if (!std::filesystem::exists(dest, copyError))
                        std::filesystem::copy_file(it->path(), dest, std::filesystem::copy_options::skip_existing, copyError);
                    if (copyError) ok = false;
                }
            }
        }
        if (ok && !ec) Mod::get()->setSavedValue<bool>("config-macros-migrated", true);
    }
    for (auto const& [key, value] : flags) *value = Mod::get()->getSavedValue<bool>(key, *value);
    clickPeriod = std::clamp(Mod::get()->getSavedValue<int>("click-period", 20), 10, 40);

    tpsBypassValue = std::clamp(Mod::get()->getSavedValue<int>("tps-bypass-value", 240), 1, maxUserTps);
    tpsBypasser = Mod::get()->getSavedValue<bool>("tps-bypasser", false);
    tps = tpsBypasser ? tpsBypassValue : 240;
    auto themeFile = root / "themes" / "active.txt";
    auto themeText = utils::file::readString(themeFile);
    if (themeText.isErr()) {
        (void) utils::file::writeString(themeFile, "off 171320 9576cb\n");
    } else {
        std::istringstream in(themeText.unwrap());
        std::string enabled;
        unsigned int bg = 0, fg = 0;
        if ((in >> enabled >> std::hex >> bg >> fg) && enabled == "on" && bg <= 0xffffff && fg <= 0xffffff) {
            Mod::get()->setSavedValue<int>("custom-bg", static_cast<int>(bg));
            Mod::get()->setSavedValue<int>("custom-accent", static_cast<int>(fg));
            customTheme = true;
        }
    }
}
static int wallIndex() { return std::clamp(Mod::get()->getSavedValue<int>("wallpaper", 1), 0, 3); }
static float buttonAlpha() { return std::clamp(Mod::get()->getSavedValue<int>("button-alpha", 100), 40, 100) / 100.f; }

static int themeIndex() { return std::clamp(Mod::get()->getSavedValue<int>("theme", 0), 0, 31); }
static ccColor3B panelColor() {
    if (customTheme) { auto v = Mod::get()->getSavedValue<int>("custom-bg", 0x171320); return {static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v)}; }
    static ccColor3B const colors[] = {{9,18,29},{10,18,38},{23,13,35},{9,28,23},{18,12,42},{42,30,12},{40,9,15},{31,15,43},{15,65,85},{30,10,45},{3,22,12},{20,45,65},{55,15,5},{55,25,42},{5,35,65},{20,23,35},{12,32,24},{35,15,35},{12,18,38},{35,27,18},{8,32,38},{12,12,16},{30,24,45},{15,10,30},{5,8,24},{48,24,38},{0,0,0},{36,8,18},{8,30,30},{32,24,14},{22,22,35},{8,12,22}};
    return colors[themeIndex()];
}
static ccColor3B accent() {
    if (customTheme) { auto v = Mod::get()->getSavedValue<int>("custom-accent", 0x9576cb); return {static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v)}; }
    static ccColor3B const colors[] = {{0, 175, 230}, {40, 120, 255}, {145, 90, 255}, {30, 180, 125}, {123, 120, 255}, {255, 197, 65}, {240, 48, 65}, {200, 125, 255},{100,220,255},{255,60,200},{40,255,100},{180,230,255},{255,100,30},{255,150,190},{50,190,240},{190,200,255},{90,240,150},{255,110,190},{100,170,255},{255,210,130},{80,255,200},{180,180,190},{180,220,255},{255,100,220},{100,130,255},{255,170,200},{220,220,220},{255,55,85},{40,255,210},{255,180,85},{180,155,255},{80,210,255}};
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
        // Individual procedural motifs: 26 distinct combinations of geometry and motion.
        for(int i=0;i<22;++i) {
            float x=(i%2 ? 1.f:-1.f)*(175.f+float((i*13)%30));
            float y=std::fmod(float(i*37)+phase*(5.f+theme),250.f)-125.f;
            float r=3.f+float((i+theme)%7);
            float a=phase*.25f+i+theme;
            int sides=3+theme%7;
            ccColor4F faint{ink.r,ink.g,ink.b,.12f};
            if(theme%5==0) { art->drawDot({x,y},r*1.6f,faint); art->drawDot({x,y},1.f,ink); }
            else if(theme%5==1) { art->drawSegment({x-r,y-r},{x+r,y+r},.7f,ink); art->drawSegment({x-r,y+r},{x+r,y-r},.7f,ink); }
            else if(theme%5==2) { for(int j=0;j<sides;++j) {float t=a+j*6.283185f/sides,u=a+(j+1)*6.283185f/sides; art->drawSegment({x+r*std::cos(t),y+r*std::sin(t)},{x+r*std::cos(u),y+r*std::sin(u)},.65f,ink);} }
            else if(theme%5==3) { art->drawSegment({x,y-r*2},{x,y+r*2},1.f,ink); art->drawDot({x,y+r*2},2.f,ink); }
            else { CCPoint petal[]={{x-r,y},{x,y+r*2},{x+r,y},{x,y-r}}; art->drawPolygon(petal,4,faint,.6f,ink); }
        }
        for(int j=0;j<8;++j) {
            float y=-112.f+j*29.f;
            art->drawSegment({-212,y},{-207,y+5},.8f,ink);
            art->drawSegment({212,y},{207,y+5},.8f,ink);
        }
        for(int band=0;band<5;++band) {
            CCPoint prev;
            for(int j=0;j<=64;++j) {
                float y=-130.f+j*260.f/64.f;
                float x=185.f+12.f*std::sin(y*.032f+phase*1.2f+band*.36f)+5.f*std::sin(y*.06f-phase*.7f);
                CCPoint pt{x,y};
                if(j) art->drawSegment(prev,pt, .65f+band*.16f,{ink.r,ink.g,ink.b,.13f+band*.025f});
                prev=pt;
            }
        }
    }
};

class NicoPopup : public Popup {
    struct Btn { CCDrawNode* bg; CCLabelBMFont* label; CCMenuItemSpriteExtra* item; };
    struct Switch { CCScale9Sprite* track; CCDrawNode* knob; bool* value; float width; };
    CCSprite* m_wall = nullptr;
    int m_wallShown = -1;
    CCLabelBMFont* m_info = nullptr;
    Btn m_wallBtn{}, m_alphaBtn{}, m_star{};
    Btn m_toolsBtn{}, m_macroTab{}, m_editTab{}, m_utilTab{};
    int m_toolPage = 0;

    // wait until the tap is finished, then close and restart from 0%
    void restartLevel() {
        Loader::get()->queueInMainThread([self = Ref<NicoPopup>(this)] {
            self->onClose(nullptr);
            if (auto scene = CCDirector::get()->getRunningScene())
                if (auto pause = scene->getChildByType<PauseLayer>(0)) pause->onRestartFull(nullptr);
        });
    }
    TextInput* m_search = nullptr;
    TextInput* m_color = nullptr;
    CCLabelBMFont* m_perf = nullptr;
    std::vector<std::pair<CCNode*, std::string>> m_features;
    TextInput* m_name = nullptr;
    TextInput* m_tpsInput = nullptr;
    CCLabelBMFont* m_tpsInfo = nullptr;
    Btn m_tpsToggle{};
    Btn m_frameCheck{}, m_record{}, m_replay{}, m_speed{}, m_theme{}, m_size{};
    Btn m_selector{}, m_clickRate{};
    bool m_wasSelecting = false;
    int m_previousTab = -1;
    bool m_selecting = false;
    std::array<Btn, 6> m_tabs{};
    TextInput* m_onlineQuery = nullptr;
    CCLabelBMFont* m_onlineStatus = nullptr;
    std::array<Btn, 4> m_onlineRows{};
    struct OnlineMacro { std::string title, url, type; };
    std::vector<OnlineMacro> m_onlineResults;
    int m_onlinePage = 1, m_onlinePages = 1;
    std::string m_onlineTerm;
    async::TaskHolder<web::WebResponse> m_onlineTask;
    async::TaskHolder<web::WebResponse> m_downloadTask;
    void downloadOnline(size_t index) {
        if (index >= m_onlineResults.size()) return;
        auto item = m_onlineResults[index];
        m_onlineStatus->setString("Getting download link...");
        m_onlineTask.spawn(web::WebRequest().get(item.url), [this, item](web::WebResponse response) {
            if (!response.ok()) { m_onlineStatus->setString("Link request failed"); return; }
            auto result = response.string();
            if (result.isErr()) { m_onlineStatus->setString("Invalid link"); return; }
            auto url = result.unwrap();
            auto first = url.find_first_not_of(" \r\n\t");
            if (first == std::string::npos) { m_onlineStatus->setString("Empty download link"); return; }
            url = url.substr(first, url.find_last_not_of(" \r\n\t") - first + 1);
            if (!url.starts_with("https://")) { m_onlineStatus->setString("Invalid download URL"); return; }
            fetchOnlineFile(item, url);
        });
    }
    void fetchOnlineFile(OnlineMacro item, std::string url) {
        m_onlineStatus->setString("Downloading macro...");
        m_downloadTask.spawn(web::WebRequest().get(url), [this, item](web::WebResponse response) {
            if (!response.ok()) { m_onlineStatus->setString("Download failed"); return; }
            auto bytes = response.data();
            std::string data(bytes.begin(), bytes.end());
            std::vector<Input> run;
            int rate = 240;
            if (data.size() > 16000000 || !parseGdr(data, run, rate) && (run.clear(), !parse(data, run, rate)) || run.empty() || !hasPress(run) || !std::is_sorted(run.begin(), run.end(), [](auto const& a, auto const& b) { return a.frame < b.frame; })) {
                m_onlineStatus->setString("Unsupported macro format"); return;
            }
            std::string ext = item.type;
            for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (!ext.starts_with(".")) ext = "." + ext;
            if (!nativeMacro(ext)) { m_onlineStatus->setString("Unknown macro extension"); return; }
            auto base = clean(item.title.substr(0, 80));
            auto name = base + ext;
            for (int n = 2; std::filesystem::exists(std::filesystem::path(std::string(macroPath(name).string()))); ++n) name = base + "-" + std::to_string(n) + ext;
            if (utils::file::writeString(macroPath(name), data).isErr()) { m_onlineStatus->setString("Save failed"); return; }
            remember(name);
            if (mode == Mode::Off) load(name);
            m_onlineStatus->setString("Downloaded to Replay vault");
            refresh();
        });
    }
    void searchOnline(int page) {
        m_onlineResults.clear();
        m_onlineStatus->setString("Searching original macro finder...");
        refresh();
        m_onlineTask.spawn(web::WebRequest().get("https://gd.584924.xyz/api/macros"), [this, page](web::WebResponse response) {
            if (!response.ok()) { m_onlineStatus->setString("Search failed - try again"); return; }
            auto parsed = response.json();
            if (parsed.isErr()) { m_onlineStatus->setString("Invalid catalog response"); return; }
            auto rows = parsed.unwrap()["macros"].asArray();
            if (rows.isErr()) { m_onlineStatus->setString("Invalid results"); return; }
            auto normalize = [](std::string value) {
                value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char c) { return c == '_' || std::isspace(c); }), value.end());
                for (auto& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return value;
            };
            auto query = normalize(m_onlineTerm);
            std::vector<OnlineMacro> matches;
            for (auto const& row : rows.unwrap()) {
                auto name = row["name"].asString().unwrapOr("Unknown");
                auto author = row["author"].asString().unwrapOr("");
                auto type = row["type"].asString().unwrapOr("");
                auto level = row["levelId"].asString().unwrapOr("");
                if (level.empty()) level = std::to_string(row["levelId"].asInt().unwrapOr(0));
                auto channel = row["channelId"].asString().unwrapOr("");
                if (channel.empty() || channel.find_first_not_of("0123456789") != std::string::npos) continue;
                if (normalize(name).find(query) == std::string::npos && normalize(author).find(query) == std::string::npos && level.find(query) == std::string::npos) continue;
                matches.push_back({fmt::format("{} | {} | {}", name, author, type), "https://gd.584924.xyz/download/" + channel + "/link", type});
            }
            m_onlinePages = std::max(1, static_cast<int>((matches.size()+3)/4));
            m_onlinePage = std::clamp(page, 1, m_onlinePages);
            for (size_t i = (m_onlinePage-1)*4; i < matches.size() && m_onlineResults.size() < 4; ++i) m_onlineResults.push_back(matches[i]);
            m_onlineStatus->setString(fmt::format("{} results | Page {}/{}", matches.size(), m_onlinePage, m_onlinePages).c_str());
            refresh();
        });
    }
    std::array<Btn, 5> m_rows{};
    std::vector<Switch> m_switches;
    std::vector<Btn> m_controls;
    std::vector<std::pair<CCNode*, int>> m_paged;
    std::vector<std::string> m_names;
    size_t m_page = 0;
    size_t m_specialPage = 0;
    bool m_replayTools = false;
    int m_visionCycles = 0;
    bool m_visionUnlocked = false;
    void selectTab(int next) {
        if (!m_visionUnlocked && next != tab) {
            if (tab == 0 && next == 1) {
                if (++m_visionCycles >= 20) m_visionUnlocked = true;
            } else if (!(tab == 1 && next == 0)) m_visionCycles = 0;
        }
        tab = next; m_selecting = false;
    }
    size_t m_editIndex = 0;
    CCLabelBMFont* m_editInfo = nullptr;
    std::string m_armed;
    int m_building = -1;

    template <class F>
    Btn button(char const* text, float x, float y, float w, F action) {
        auto node = CCNode::create();
        node->setContentSize({w, 25.f});
        auto bg = CCDrawNode::create();
        node->addChild(bg);
        auto label = CCLabelBMFont::create(text, "chatFont.fnt");
        label->setPosition({w / 2, 13.f});
        label->limitLabelWidth(w - 12.f, .76f, .1f);
        node->addChild(label);
        auto item = CCMenuItemExt::createSpriteExtra(node, [this, action](auto) {
            action();
            saveSettings();
            this->refresh();
        });
        m_buttonMenu->addChildAtPosition(item, Anchor::Center, {x, y});
        if (m_building >= 0) m_paged.push_back({item, m_building});
        Btn result{bg, label, item};
        m_controls.push_back(result);
        return result;
    }

    void toggle(char const* text, float x, float y, float w, bool* value) {
        auto b = button(text, x, y, w, [value] { *value = !*value; });
        b.label->setAnchorPoint({0.f, .5f});
        b.label->setPosition({10.f, 13.f});
        b.label->limitLabelWidth(w - 56.f, .7f, .1f);
        auto node = b.item->getNormalImage();
        auto track = box(38.f, 17.f, {70, 80, 105});
        track->setPosition({w - 26.f, 12.5f});
        node->addChild(track);
        auto knob = CCDrawNode::create();
        knob->drawDot({0.f, 0.f}, 7.f, {1.f, 1.f, 1.f, 1.f});
        node->addChild(knob);
        m_switches.push_back({track, knob, value, w});
    }

    void picture(CCNode* parent, char const* file, float size, CCPoint at) {
        auto sprite = CCSprite::create(file);
        if (!sprite) return;
        sprite->setScale(size / sprite->getContentSize().width);
        sprite->setPosition(at);
        parent->addChild(sprite);
    }

    void paint(Btn const& b, bool on) {
        auto c = accent(); auto p = panelColor();
        float w = b.item->getContentSize().width;
        bool nav = false; for(auto const& t : m_tabs) if(t.item == b.item) nav = true;
        float h = 25.f, k = nav ? 8.f : 4.f;
        ccColor4F ink{c.r/255.f,c.g/255.f,c.b/255.f,1.f};
        ccColor4F fill{p.r/255.f*.5f+.07f,p.g/255.f*.5f+.08f,p.b/255.f*.5f+.10f,1.f};
        if(on) fill = {ink.r*.32f,ink.g*.32f,ink.b*.32f,1.f};
        CCPoint shape[]={{k,0},{w-k,0},{w,h/2},{w-k,h},{k,h},{0,h/2}};
        b.bg->clear(); b.bg->drawPolygon(shape,6,fill,.65f,{ink.r,ink.g,ink.b,on?1.f:.45f});
        b.bg->drawSegment({k+3,2},{on?w-k-3:k+12,2},on?1.5f:.8f,ink);
        b.label->setColor({240,245,255});
    }
    void set(Btn const& b, std::string const& text, bool on) {
        b.label->setString(text.c_str());
        float room = 10.f;
        for (auto const& t : m_tabs) if (t.item == b.item) room = 26.f;
        b.label->limitLabelWidth(b.item->getContentSize().width - room, .7f, .1f);
        paint(b, on);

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
        for(auto const& b : m_controls) paint(b,false);
        bool tools = tab == 0 && m_replayTools;
        for (auto const& [node, page] : m_paged) node->setVisible(
            (page == tab && !(tools && page == 0)) || (tools && (page == 5 || page == 8 + m_toolPage)) || (page == 7 && tab == 1 && m_visionUnlocked));
        for (size_t i = 0; i < m_onlineRows.size(); ++i) {
            m_onlineRows[i].item->setVisible(tab == 6 && i < m_onlineResults.size());
            if (i < m_onlineResults.size()) set(m_onlineRows[i], m_onlineResults[i].title, false);
        }
        m_name->setVisible(tab == 0 && (!m_replayTools || m_toolPage == 0));
        set(m_toolsBtn, "Macro Tools / Repair", true);
        set(m_macroTab, "Macro", m_toolPage == 0);
        set(m_editTab, "Inputs", m_toolPage == 1);
        set(m_utilTab, "Utilities", m_toolPage == 2);
        char const* titles[] = {"Replay", "Assist", "Setup", "Visuals", "special:3", "", "Macro Search"};
        set(m_selector, titles[tab], false);
        m_selector.item->setVisible(false);
        for (int i = 0; i < 6; ++i) {
            int page = i == 5 ? 6 : i;
            set(m_tabs[i], titles[page], tab == page);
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
        set(m_frameCheck, stepper ? "[X] Frame step" : "[ ] Frame step", stepper);
        set(m_speed, fmt::format("Speed: {}x", speed), speed != 1.f);
        set(m_tpsToggle, tpsBypasser ? "TPS bypasser: ON" : "TPS bypasser: OFF", tpsBypasser);
        char const* themes[] = {"Cyan", "Blue", "Purple", "Green", "Galaxy", "Golden", "Bloodbath", "Amethyst", "Frutiger Aero", "Cyberpunk", "Matrix", "Frost", "Inferno", "Sakura", "Ocean", "PS3", "Emerald Forest", "Vaporwave", "Sapphire", "Solar", "Aurora", "Obsidian", "Holographic", "Retro Arcade", "Deep Space", "Cherry Blossom", "AMOLED", "Crimson", "Neon Mint", "Amber", "Lavender", "Midnight"};
        set(m_theme, fmt::format("Theme: {}", themes[themeIndex()]), false);
        char const* sizes[] = {"Small", "Medium", "Large"};
        set(m_size, fmt::format("Button size: {}", sizes[Mod::get()->getSavedValue<int>("button-size", 1) % 3]), false);
        for (auto const& sw : m_switches) {
            sw.track->setColor(*sw.value ? accent() : ccColor3B{70, 80, 105});
            sw.knob->setPosition({sw.width - (*sw.value ? 16.f : 36.f), 12.5f});
        }
        char const* walls[] = {"None", "Space", "Grid", "Waves"};
        set(m_wallBtn, fmt::format("Wallpaper: {}", walls[wallIndex()]), false);
        set(m_alphaBtn, fmt::format("Button opacity: {:.0f}%", buttonAlpha() * 100), false);
        if (m_wallShown != wallIndex()) {
            m_wallShown = wallIndex();
            if (m_wall) m_wall->removeFromParent();
            m_wall = m_wallShown == 1 ? CCSprite::create("nb-space.png"_spr)
                : m_wallShown == 2 ? CCSprite::create("nb-grid.png"_spr)
                : m_wallShown == 3 ? CCSprite::create("nb-waves.png"_spr) : nullptr;
            if (m_wall) {
                m_wall->setScaleX(430.f / m_wall->getContentSize().width);
                m_wall->setScaleY(270.f / m_wall->getContentSize().height);
                m_wall->setOpacity(105);
                m_mainLayer->addChildAtPosition(m_wall, Anchor::Center, {0.f, 0.f});
                m_wall->setZOrder(-1);
            }
        }
        set(m_star, !selected.empty() && isStarred(selected) ? "Unstar" : "Star", false);
        m_names = sortedNames();
        if (m_page * 5 >= m_names.size()) m_page = 0;
        std::string picked = clean(m_name->getString());
        for (size_t i = 0; i < 5; ++i) {
            size_t n = m_page * 5 + i;
            bool has = n < m_names.size();
            m_rows[i].item->setVisible(has && tab == 0 && !m_selecting && !m_replayTools);
            if (has) set(m_rows[i], isStarred(m_names[n]) ? "* " + m_names[n] : m_names[n], m_names[n] == picked);
        }
    }

    bool init() {
        if (!Popup::init(430.f, 270.f, "square02b_001.png", {0, 0, 80, 80})) return false;
        menuOpen = true;
        m_bgSprite->setVisible(false);
        auto art = ThemeArt::create();
        m_mainLayer->addChildAtPosition(art, Anchor::Center, {0.f, 0.f});
        art->setZOrder(-1);
        text("NICO // NOVA", -108.f, 116.f)->setScale(1.f);
        picture(m_mainLayer, "nb-mascot.png"_spr, 28.f, CCPoint{m_mainLayer->getContentSize().width / 2 - 192.f, m_mainLayer->getContentSize().height / 2 + 117.f});
        text("Created by: nicolaegg/orbitplayer", 0.f, -122.f)->setScale(.45f);
        m_selector = button("Replay", 150.f, 115.f, 100.f, [this] { selectTab((tab + 1) % 5); });
        for (int i = 0; i < 6; ++i)
            m_tabs[i] = button("", -170.f + 68.f * i, 87.f, 66.f, [this, i] { selectTab(i == 5 ? 6 : i); });
        char const* icons[] = {"nb-replay.png"_spr, "nb-assist.png"_spr, "nb-setup.png"_spr, "nb-visuals.png"_spr, "nb-special.png"_spr};
        for (int i = 0; i < 5; ++i) {
            picture(m_tabs[i].item->getNormalImage(), icons[i], 11.f, {12.f, 12.5f});
            m_tabs[i].label->setPosition({38.f, 13.f});
        }

        m_building = 6;
        m_onlineQuery = TextInput::create(220.f, "Level, creator or author", "chatFont.fnt");
        m_mainLayer->addChildAtPosition(m_onlineQuery, Anchor::Center, {-45.f, 53.f});
        m_paged.push_back({m_onlineQuery, 6});
        button("Search", 125.f, 53.f, 90.f, [this] { m_onlineTerm = m_onlineQuery->getString().substr(0,100); searchOnline(1); });
        m_onlineStatus = text("Search original macro finder", 0.f, 31.f);
        for (size_t i = 0; i < 4; ++i) m_onlineRows[i] = button("", 0.f, 8.f - 27.f*i, 340.f, [this,i] {
            downloadOnline(i);
        });
        button("Previous", -145.f, -105.f, 88.f, [this] { if (m_onlinePage > 1) searchOnline(m_onlinePage-1); });
        button("Original Macro Finder", 0.f, -105.f, 190.f, [] { geode::utils::web::openLinkInBrowser("https://gd.584924.xyz/browse-macros"); });
        button("Next", 145.f, -105.f, 88.f, [this] { if (m_onlinePage < m_onlinePages) searchOnline(m_onlinePage+1); });
        m_building = 0;
        text("01 / VAULT", -140.f, 62.f);
        for (size_t i = 0; i < 5; ++i) {
            m_rows[i] = button("-", -140.f, 39.f - 27.f * i, 120.f, [this, i] {
                size_t n = m_page * 5 + i;
                if (n >= m_names.size()) return;
                m_name->setString(m_names[n]);
                load(m_names[n]);
            });
        }
        button("Prev", -170.f, -100.f, 56.f, [this] { if (m_page) --m_page; });
        button("Next", -110.f, -100.f, 56.f, [this] { ++m_page; });
        m_name = TextInput::create(235.f, "Macro name", "chatFont.fnt");
        m_name->setString(clean(levelName));
        m_mainLayer->addChildAtPosition(m_name, Anchor::Center, {68.f, 55.f});
        m_record = button("Record", 8.f, 22.f, 112.f, [this] {
            if (mode == Mode::Record) { stopRecording(); return; }

            if (tpsUnsupported && tpsBypasser && tpsBypassValue != 240) return toast("TPS bypass is not supported on this device");
            inputs.clear(); lastRun.clear(); nextInput = 0;
            tps = macroTps = tpsBypasser ? tpsBypassValue : 240;
            tickClock = 0.0;
            stepper = false;
            m_name->setString(clean(levelName));
            mode = Mode::Record;
            this->restartLevel();
        });
        button("Save", 128.f, 22.f, 112.f, [this] {
            save(clean(m_name->getString()));
            if (!selected.empty()) m_name->setString(selected);
        });
        m_replay = button("Replay", 8.f, -9.f, 112.f, [this] {
            if (mode == Mode::Record) stopRecording();
            if (mode == Mode::Replay) { mode = Mode::Off; tps = tpsBypasser ? tpsBypassValue : 240; tickClock = 0.0; return; }
            if (inputs.empty()) return toast("Load or record a macro first");
            if (tpsUnsupported && macroTps != 240) return toast("Macro requires unsupported TPS");
            tps = macroTps;
            stepper = false;
            speed = 1.f;
            nextInput = 0;
            tickClock = 0.0;
            mode = Mode::Replay;
            if (auto pl = PlayLayer::get()) pl->m_isTestMode = true;
            this->restartLevel();
        });
        button("Load", 128.f, -9.f, 112.f, [this] { load(clean(m_name->getString())); });
        m_info = text("", 68.f, -69.f);
        m_toolsBtn = button("Tools", 68.f, -100.f, 232.f, [this] { m_replayTools = true; });
        picture(m_toolsBtn.item->getNormalImage(), "nb-tools.png"_spr, 15.f, {82.f, 12.5f});

        m_building = 5;
        button("Back", -150.f, -102.f, 94.f, [this] { m_replayTools = false; });
        m_macroTab = button("Macro", -50.f, -102.f, 94.f, [this] { m_toolPage = 0; });
        m_editTab = button("Inputs", 50.f, -102.f, 94.f, [this] { m_toolPage = 1; });
        m_utilTab = button("Utilities", 150.f, -102.f, 94.f, [this] { m_toolPage = 2; });

        m_building = 8;
        button("Auto name", -105.f, 22.f, 100.f, [this] { m_name->setString(freeName(clean(levelName))); });
        button("Paste name", 0.f, 22.f, 100.f, [this] {
            auto value = utils::clipboard::read();
            if (value.empty()) return toast("Clipboard is empty");
            m_name->setString(clean(value.substr(0, 40)));
        });
        button("Type name", 105.f, 22.f, 100.f, [this] { m_name->focus(); });
        button("Rename", -105.f, -8.f, 100.f, [this] { renameMacro(clean(m_name->getString())); });
        m_star = button("Star", 0.f, -8.f, 100.f, [] {
            if (selected.empty()) return toast("Tap a macro in the list first");
            Mod::get()->setSavedValue<bool>("star-" + selected, !isStarred(selected));
        });
        button("Delete", 105.f, -8.f, 100.f, [this] {
            if (selected.empty()) return toast("Tap a macro in the list first");
            if (m_armed != selected) {
                m_armed = selected;
                return toast("Tap Delete again to remove " + selected);
            }
            Mod::get()->setSavedValue<bool>("star-" + selected, false);
            removeMacro(selected);
            selected.clear();
            m_armed.clear();
        });
        button("Copy macro", -105.f, -38.f, 100.f, [] { copyMacro(); });
        button("Paste macro", 0.f, -38.f, 100.f, [] { pasteMacro(); });
        button("Duplicate", 105.f, -38.f, 100.f, [] { if (mode == Mode::Off) save(clean(levelName) + "-copy"); });
        button("Resume rec", -105.f, -68.f, 100.f, [] {
            if (mode != Mode::Off || macroTps != 240) return toast("Resume requires an idle 240 TPS macro");
            std::erase_if(inputs, [](Input const& i) { return i.frame >= current; });
            closeHeld(current);
            tps = macroTps;
            mode = Mode::Record;
            toast("Recording from here");
        });
        button("Save backup", 0.f, -68.f, 100.f, [] { if (mode == Mode::Off) save(clean(levelName) + "-backup"); });
        button("Clear", 105.f, -68.f, 100.f, [this] {
            if (m_armed != "#clear") {
                m_armed = "#clear";
                return toast("Tap Clear again to confirm");
            }
            m_armed.clear();
            cleared = bestRun();
            inputs.clear();
            lastRun.clear();
            nextInput = 0;
        });

        m_building = 10;
        text("TPS BYPASSER / MACRO UTILITIES", 0.f, 53.f);
        m_tpsInput = TextInput::create(145.f, "TPS (1 - 100000)", "chatFont.fnt");
        m_tpsInput->setString(std::to_string(tpsBypassValue));
        m_mainLayer->addChildAtPosition(m_tpsInput, Anchor::Center, {-57.f, 22.f});
        m_paged.push_back({m_tpsInput, 10});
        button("Apply TPS", 67.f, 22.f, 94.f, [this] {
            if (mode != Mode::Off) return toast("Stop recording or replay before changing TPS");
            auto raw = m_tpsInput->getString();
            int value = 0;
            auto parsed = std::from_chars(raw.data(), raw.data() + raw.size(), value);
            if (raw.empty() || parsed.ec != std::errc{} || parsed.ptr != raw.data() + raw.size() || value < 1 || value > maxUserTps)
                return toast("Enter a whole TPS value from 1 to 100000");
            tpsBypassValue = value;
            if (tpsBypasser) tps = value;
            tickClock = 0.0;
            toast(fmt::format("TPS value saved: {}", value));
        });
        m_tpsToggle = button("TPS bypasser: OFF", -55.f, -8.f, 170.f, [] {
            if (mode != Mode::Off) return toast("Stop recording or replay before toggling TPS");
            if (!tpsBypasser && tpsUnsupported && tpsBypassValue != 240) return toast("TPS bypass is not supported on this device");
            tpsBypasser = !tpsBypasser;
            tps = tpsBypasser ? tpsBypassValue : 240;
            tickClock = 0.0;
            toast(tpsBypasser ? "TPS bypasser enabled" : "TPS bypasser disabled");
        });
        button("Statistics", 95.f, -8.f, 90.f, [] {
            size_t presses = 0;
            for (auto const& in : inputs) if (in.down) ++presses;
            toast(fmt::format("{} inputs | {} presses | macro {} TPS", inputs.size(), presses, macroTps));
        });
        m_tpsInfo = text("", 0.f, -31.f);
        button("Validate", -105.f, -55.f, 100.f, [] {
            if (inputs.empty()) return toast("No macro loaded");
            size_t invalid = 0;
            for (size_t i = 0; i < inputs.size(); ++i) {
                auto const& in = inputs[i];
                if (in.frame < 0 || in.button < 1 || in.button > 3 || (i && in.frame < inputs[i-1].frame)) ++invalid;
            }
            toast(fmt::format("{} invalid inputs", invalid));
        });
        button("Trim end", 0.f, -55.f, 100.f, [this] {
            if (mode != Mode::Off || m_editIndex >= inputs.size()) return toast("Select an input first");
            cleared = inputs;
            inputs.erase(inputs.begin() + m_editIndex + 1, inputs.end());
            lastRun.clear(); nextInput = 0;
            toast("Trimmed after selected input");
        });
        button("Version backup", 105.f, -55.f, 100.f, [] {
            if (mode != Mode::Off || inputs.empty()) return toast("Stop and load a macro first");
            auto name = freeName(clean(levelName) + "-version");
            if (utils::file::writeString(macroPath(name), serialize(inputs)).isErr()) return toast("Backup failed");
            remember(name); toast("Version saved: " + name);
        });
        button("Undo trim", 0.f, -83.f, 100.f, [] {
            if (mode == Mode::Off && !cleared.empty()) { inputs.swap(cleared); lastRun.clear(); nextInput = 0; }
        });
        m_building = 9;
        m_editInfo = text("Input editor", 0.f, 53.f);
        button("First", -117.f, 22.f, 74.f, [this] { m_editIndex = 0; });
        button("Previous", -39.f, 22.f, 74.f, [this] { if (m_editIndex) --m_editIndex; });
        button("Next", 39.f, 22.f, 74.f, [this] { if (m_editIndex + 1 < inputs.size()) ++m_editIndex; });
        button("Last", 117.f, 22.f, 74.f, [this] { if (!inputs.empty()) m_editIndex = inputs.size() - 1; });
        button("Frame -1", -105.f, -8.f, 100.f, [this] { shiftInput(m_editIndex, -1); });
        button("Frame +1", 0.f, -8.f, 100.f, [this] { shiftInput(m_editIndex, 1); });
        button("Delete input", 105.f, -8.f, 100.f, [this] {
            if (mode == Mode::Off && m_editIndex < inputs.size()) {
                cleared = inputs;
                inputs.erase(inputs.begin() + m_editIndex);
                lastRun.clear();
            }
        });
        button("Frame -10", -105.f, -38.f, 100.f, [this] { shiftInput(m_editIndex, -10); });
        button("Fix Macro", 0.f, -68.f, 300.f, [] {
            if (mode != Mode::Off || inputs.empty()) return toast("Stop and load a macro first");
            cleared = inputs;
            auto backup = freeName(clean(levelName) + "-before-fix");
            if (utils::file::writeString(macroPath(backup), serialize(inputs)).isErr()) return toast("Backup failed");
            remember(backup);
            auto before = inputs.size();
            std::erase_if(inputs, [](Input const& i) { return i.frame < 0 || i.button < 1 || i.button > 3; });
            std::stable_sort(inputs.begin(), inputs.end(), [](Input const& a, Input const& b) { return a.frame < b.frame; });
            bool heldButtons[2][4] = {};
            std::erase_if(inputs, [&](Input const& i) { auto& state = heldButtons[i.p1][i.button]; if (state == i.down) return true; state = i.down; return false; });
            auto removed = before - inputs.size();
            if (!inputs.empty()) closeHeld(inputs.back().frame);
            lastRun.clear(); nextInput = 0;
            toast(fmt::format("Fixed: {} removed; backup saved", removed));
        });
        button("Frame +10", 0.f, -38.f, 100.f, [this] { shiftInput(m_editIndex, 10); });
        button("Undo", 105.f, -38.f, 100.f, [] {
            if (mode == Mode::Off && !cleared.empty()) { inputs.swap(cleared); lastRun.clear(); nextInput = 0; }
        });
        m_building = 1;
        toggle("Safe Noclip", -77.f, 53.f, 150.f, &noclip);
        toggle("Auto Clicker", 77.f, 53.f, 150.f, &autoclick);
        toggle("Hitboxes", -77.f, 23.f, 150.f, &hitboxes);
        m_frameCheck = button("Frame step", 77.f, 23.f, 150.f, [] { stepper = !stepper; stepQueued = false; });
        toggle("2P clicks", -77.f, -7.f, 150.f, &dualClick);
        toggle("Hit flash", 77.f, -7.f, 150.f, &deathFlash);
        m_speed = button("", 0.f, -37.f, 300.f, [] {
            speed = speed == 1.f ? .75f : speed == .75f ? .5f : speed == .5f ? .25f : speed == .25f ? 2.f : 1.f;
        });
        m_clickRate = button("", 0.f, -67.f, 300.f, [] { clickPeriod = clickPeriod == 20 ? 10 : clickPeriod == 10 ? 40 : 20; });
        m_building = 7;
        button("Vision Bot (preview)", 0.f, -97.f, 300.f, [] {
            toast("Vision solver is not implemented yet");
        });

        m_building = 2;
        m_theme = button("", -77.f, 53.f, 150.f, [] {
            Mod::get()->setSavedValue<int>("theme", (themeIndex() + 1) % 32);
            customTheme = false;
        });
        m_wallBtn = button("", 77.f, 53.f, 150.f, [] {
            Mod::get()->setSavedValue<int>("wallpaper", (wallIndex() + 1) % 4);
        });
        m_size = button("", -77.f, 24.f, 150.f, [] {
            Mod::get()->setSavedValue<int>("button-size", (Mod::get()->getSavedValue<int>("button-size", 1) + 1) % 3);
            toast("Button changes show next time you pause");
        });
        m_alphaBtn = button("", 77.f, 24.f, 150.f, [] {
            int a = Mod::get()->getSavedValue<int>("button-alpha", 100);
            Mod::get()->setSavedValue<int>("button-alpha", a <= 40 ? 100 : a - 20);
            toast("Button changes show next time you pause");
        });
        toggle("Animated theme effects", 0.f, -5.f, 300.f, &animateArt);
        toggle("Auto load this level's macro", 0.f, -34.f, 300.f, &autoLoad);
        toggle("Auto save completed recordings", 0.f, -63.f, 300.f, &autoSave);
        button("Reset settings", 0.f, -92.f, 300.f, [] {
            Mod::get()->setSavedValue<int>("theme", 0);
            Mod::get()->setSavedValue<int>("wallpaper", 1);
            Mod::get()->setSavedValue<int>("button-size", 1);
            Mod::get()->setSavedValue<int>("button-alpha", 100);
            Mod::get()->setSavedValue<double>("button-x", -1.0);
            speed = 1.f;
            noclip = autoclick = autoSave = autoLoad = customTheme = false;
            showTPS = showFPS = showPercent = showCPS = showAttempts = showHits = showClicks = false;
            showHud = animateArt = true; clickPeriod = 20;
            hitboxes = stepper = dualClick = deathFlash = false;
            tpsBypasser = false;
            tpsBypassValue = 240;
            Mod::get()->setSavedValue<bool>("tps-bypasser", false);
            Mod::get()->setSavedValue<int>("tps-bypass-value", 240);

            if (mode == Mode::Off) tps = 240;

            toast("Settings reset");
        });

        m_building = 3;
        toggle("Replay HUD", -77.f, 45.f, 150.f, &showHud);
        toggle("Percent", 77.f, 45.f, 150.f, &showPercent);
        toggle("TPS counter", -77.f, 14.f, 150.f, &showTPS);
        toggle("FPS counter", 77.f, 14.f, 150.f, &showFPS);
        toggle("Clicks per sec", -77.f, -17.f, 150.f, &showCPS);
        toggle("Attempts", 77.f, -17.f, 150.f, &showAttempts);
        toggle("Noclip hits", -77.f, -48.f, 150.f, &showHits);
        toggle("Click dot", 77.f, -48.f, 150.f, &showClicks);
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
        feature("Random theme", -80.f, -76.f, []{ static std::mt19937 rng(std::random_device{}()); customTheme=false; Mod::get()->setSavedValue<int>("theme", std::uniform_int_distribution<int>(0,31)(rng)); });
        feature("Reset window", 80.f, -76.f, [this]{ m_mainLayer->setScale(1.f); m_mainLayer->setPosition(CCPoint{CCDirector::get()->getWinSize().width/2.f, CCDirector::get()->getWinSize().height/2.f}); });
        feature("Macro stats", -80.f, -76.f, []{
            auto names = readNames();
            int stars = static_cast<int>(std::count_if(names.begin(), names.end(), isStarred));
            int clicks = static_cast<int>(std::count_if(inputs.begin(), inputs.end(), [](Input const& i) { return i.down; }));
            FLAlertLayer::create("Nico stats", fmt::format("Saved macros: {}\nStarred: {}\nLoaded clicks: {}\nLoaded length: {}",
                names.size(), stars, clicks, duration(inputs.empty() ? 0 : inputs.back().frame)), "OK")->show();
        });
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
        if (m_tpsInfo) m_tpsInfo->setString(fmt::format("Manual: {} TPS | Macro file: {} TPS", tpsBypassValue, macroTps).c_str());
        if (m_info) {
            auto const& run = bestRun();
            int clicks = static_cast<int>(std::count_if(run.begin(), run.end(), [](Input const& i) { return i.down; }));
            m_info->setString(fmt::format("{} clicks | {} | {} TPS", clicks, duration(run.empty() ? 0 : run.back().frame), macroTps).c_str());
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
        m_perf->setString(fmt::format("FPS: {:.1f} | TPS: {:.1f}", measuredFPS, measuredTPS).c_str());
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
    CCPoint m_start, m_grab, m_target;
    bool m_dragging = false;
    bool m_moved = false;
    float m_radius = 22.f;

    bool init() override {
        if (!CCLayer::init()) return false;
        int size = Mod::get()->getSavedValue<int>("button-size", 1);
        m_radius = size == 0 ? 17.f : size == 2 ? 28.f : 22.f;
        m_icon = CCNode::create();
        auto color = accent();
        float alpha = buttonAlpha();
        if (auto face = CCSprite::create("nb-button.png"_spr)) {
            face->setScale(m_radius * 2.f / face->getContentSize().width);
            face->setOpacity(static_cast<GLubyte>(alpha * 255));
            m_icon->addChild(face);
        } else {
            auto circle = CCDrawNode::create();
            circle->drawDot({0.f, 0.f}, m_radius, {color.r/255.f, color.g/255.f, color.b/255.f, alpha});
            m_icon->addChild(circle);
        }
        auto win = CCDirector::get()->getWinSize();
        auto x = static_cast<float>(Mod::get()->getSavedValue<double>("button-x", -1.0));
        auto y = static_cast<float>(Mod::get()->getSavedValue<double>("button-y", -1.0));
        if (x < 0) {
            x = win.width - m_radius - 12.f;
            y = win.height - m_radius - 12.f;
        }
        m_icon->setPosition({x, y});
        m_target = m_icon->getPosition();
        this->scheduleUpdate();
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
        m_target = m_icon->getPosition();
        m_dragging = true;
        m_moved = false;
        return true;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent*) override {
        auto point = touch->getLocation();
        if (point.getDistance(m_start) > 8.f) m_moved = true;
        if (!m_moved) return;
        auto win = CCDirector::get()->getWinSize();
        auto next = point + m_grab;
        m_target = CCPoint{std::clamp(next.x, m_radius, win.width - m_radius),
                             std::clamp(next.y, m_radius, win.height - m_radius)};
    }

    void update(float dt) override {
        auto pos = m_icon->getPosition();
        float blend = 1.f - std::exp(-10.f * std::clamp(dt, 0.f, .1f));
        m_icon->setPosition(pos + (m_target - pos) * blend);
    }

    void ccTouchCancelled(CCTouch*, CCEvent*) override {
        m_dragging = false;
        m_target = m_icon->getPosition();
    }

    void ccTouchEnded(CCTouch*, CCEvent*) override {
        m_dragging = false;
        if (!m_moved) { if (auto popup = NicoPopup::create()) popup->show(); return; }
        Mod::get()->setSavedValue<double>("button-x", m_target.x);
        Mod::get()->setSavedValue<double>("button-y", m_target.y);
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
        autosave();
        this->addChild(DragButton::create(), 20);
    }
};
