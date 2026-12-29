#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <windows.h>
#include <winhttp.h>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>

using namespace geode::prelude;

namespace oled {
    std::mutex mtx;
    std::condition_variable cv;
    std::string pending;

    // SteelSeries GG writes its local port to coreProps.json
    int port() {
        char* dir = std::getenv("PROGRAMDATA");
        if (!dir) return 0;
        std::ifstream f(std::string(dir) + "\\SteelSeries\\SteelSeries Engine 3\\coreProps.json");
        std::string s((std::istreambuf_iterator<char>(f)), {});
        auto key = s.find("\"address\"");
        if (key == std::string::npos) return 0;
        auto colon = s.find("127.0.0.1:", key);
        if (colon == std::string::npos) return 0;
        return std::atoi(s.c_str() + colon + 10);
    }

    bool post(int p, const wchar_t* path, std::string const& body) {
        bool ok = false;
        HINTERNET s = WinHttpOpen(L"ApexOLED", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
        if (!s) return false;
        WinHttpSetTimeouts(s, 500, 500, 500, 500);
        HINTERNET c = WinHttpConnect(s, L"127.0.0.1", static_cast<INTERNET_PORT>(p), 0);
        HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", path, nullptr, nullptr, nullptr, 0) : nullptr;
        if (r && WinHttpSendRequest(r, L"Content-Type: application/json", -1L,
                (LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0)
              && WinHttpReceiveResponse(r, nullptr)) {
            DWORD code = 0, size = sizeof(code);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                nullptr, &code, &size, nullptr);
            ok = code == 200;
        }
        if (r) WinHttpCloseHandle(r);
        if (c) WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        return ok;
    }

    bool bind(int p) {
        return post(p, L"/game_metadata",
            R"({"game":"GEOMETRY_DASH","game_display_name":"Geometry Dash","developer":"local","deinitialize_timer_length_ms":60000})")
        && post(p, L"/bind_game_event",
            R"({"game":"GEOMETRY_DASH","event":"STATUS","min_value":0,"max_value":100,"value_optional":true,"handlers":[{"device-type":"screened-128x40","mode":"screen","zone":"one","datas":[{"lines":[{"has-text":true,"context-frame-key":"l1"},{"has-text":true,"context-frame-key":"l2"},{"has-progress-bar":true}]}]}]})");
    }

    // Network runs on its own thread so the game never stutters
    void worker() {
        int p = 0;
        while (true) {
            std::string msg;
            {
                std::unique_lock lock(mtx);
                cv.wait(lock, [] { return !pending.empty(); });
                msg.swap(pending);
            }
            if (!p) {
                p = port();
                if (p && !bind(p)) p = 0;
            }
            if (!p || !post(p, L"/game_event", msg)) {
                p = 0;
                std::this_thread::sleep_for(std::chrono::seconds(2));
            }
        }
    }

    std::string clean(std::string const& in) {
        std::string out;
        for (unsigned char ch : in) {
            if (ch == '"' || ch == '\\') out += '\\';
            if (ch >= 32 && ch < 127) out += ch;
        }
        return out;
    }

    void show(std::string const& top, std::string const& bottom, int percent) {
        {
            std::lock_guard lock(mtx);
            pending = fmt::format(
                R"({{"game":"GEOMETRY_DASH","event":"STATUS","data":{{"value":{},"frame":{{"l1":"{}","l2":"{}"}}}}}})",
                std::clamp(percent, 0, 100), clean(top), clean(bottom));
        }
        cv.notify_one();
    }
}

$on_mod(Loaded) {
    std::thread(oled::worker).detach();
}

class $modify(OledPlayLayer, PlayLayer) {
    struct Fields {
        float timer = 0.f;
        bool done = false;
    };

    void refresh() {
        std::string name = m_level->m_levelName;
        if (m_level->isPlatformer()) {
            int t = static_cast<int>(m_gameState.m_levelTime);
            oled::show(name, fmt::format("{}:{:02}  Att {}", t / 60, t % 60, m_attempts), 0);
            return;
        }
        int now = this->getCurrentPercentInt();
        int best = m_level->m_normalPercent.value();
        oled::show(name, fmt::format("{}{}% B{} A{}",
            m_isPracticeMode ? "P " : "", now, best, m_attempts), now);
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        m_fields->timer += dt;
        if (m_fields->timer < 0.1f || m_fields->done) return;
        m_fields->timer = 0.f;
        this->refresh();
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        m_fields->done = false;
    }

    void levelComplete() {
        PlayLayer::levelComplete();
        m_fields->done = true;
        oled::show("LEVEL COMPLETE!", fmt::format("Attempts: {}", m_attempts), 100);
    }

    void onQuit() {
        oled::show("Geometry Dash", "In menu", 0);
        PlayLayer::onQuit();
    }
};
