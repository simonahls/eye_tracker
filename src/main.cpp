#include <cstdio>
#include <cstdint>
#include <cinttypes>
#include <atomic>
#include <cmath>
#include <chrono>
#include <thread>
#include <mutex>
#include <vector>
#include <algorithm>
#include <windows.h>

#include "config.h"

// Tobii Stream Engine headers (you provide these in thirdparty/tobii/include)
#include "tobii/tobii.h"
#include "tobii/tobii_streams.h"

using SteadyClock = std::chrono::steady_clock;

static std::atomic<bool> running{true};

// ================= GAZE STATE =================
struct GazeState
{
    double x = 0.5; // normalized [0..1]
    double y = 0.5;
    int64_t ts_us = 0;
    bool valid = false;
};
static GazeState g_last;
static std::mutex g_mtx;

// ================= CALIBRATION =================
struct LinCal
{
    double mX = 1.0, bX = 0.0, mY = 1.0, bY = 0.0;
    bool enabled = false;
};
static LinCal g_cal;
static inline double applyX(double v) { return g_cal.enabled ? (g_cal.mX * v + g_cal.bX) : v; }
static inline double applyY(double v) { return g_cal.enabled ? (g_cal.mY * v + g_cal.bY) : v; }

// ================= BLINK STATE =================
struct BlinkState
{
    tobii_validity_t left_valid = TOBII_VALIDITY_INVALID;
    tobii_validity_t right_valid = TOBII_VALIDITY_INVALID;
    int64_t right_closed_start_us = 0;
    bool right_currently_closed = false;
    SteadyClock::time_point last_click_tp = SteadyClock::now() - std::chrono::seconds(5);
    bool enabled = true;
};
static BlinkState g_blink;
static std::mutex g_blink_mtx;

// ================= 1-Euro Filter (optional) =================
#if F_ONEEURO_FILTER
struct OneEuro
{
    double mincutoff, beta, dcutoff;
    double x_prev = NAN, dx_prev = NAN;
    explicit OneEuro(double mc, double b, double dc) : mincutoff(mc), beta(b), dcutoff(dc) {}
    static inline double alpha_from_cutoff(double dt, double cutoff)
    {
        const double tau = 1.0 / (2.0 * 3.141592653589793 * cutoff);
        return 1.0 / (1.0 + tau / dt);
    }
    double filter(double x, double dt)
    {
        if (dt <= 0.0)
            dt = 1.0 / 120.0;
        double dx = (std::isnan(x_prev) ? 0.0 : (x - x_prev) / dt);
        double a_d = alpha_from_cutoff(dt, dcutoff);
        dx_prev = std::isnan(dx_prev) ? dx : dx_prev + a_d * (dx - dx_prev);
        double cutoff = mincutoff + beta * std::fabs(dx_prev);
        double a = alpha_from_cutoff(dt, cutoff);
        x_prev = std::isnan(x_prev) ? x : x_prev + a * (x - x_prev);
        return x_prev;
    }
};
#endif

// ================= Overlay dot (calibration) =================
#if F_CALIBRATION
class DotOverlay
{
public:
    DotOverlay() : hInst(GetModuleHandleW(nullptr)), hWnd(nullptr) {}
    bool create()
    {
        WNDCLASSW wc{};
        wc.lpfnWndProc = &DotOverlay::WndProcThunk;
        wc.hInstance = hInst;
        wc.lpszClassName = L"TobiiDotOverlay";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return false;
        hWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                               CW_USEDEFAULT, CW_USEDEFAULT, OVERLAY_SIZE_PX, OVERLAY_SIZE_PX,
                               nullptr, nullptr, hInst, this);
        return hWnd != nullptr;
    }
    void showAt(int x, int y)
    {
        if (!hWnd)
            return;
        int r = OVERLAY_SIZE_PX;
        SetWindowPos(hWnd, HWND_TOPMOST, x - r / 2, y - r / 2, r, r, SWP_SHOWWINDOW);
        InvalidateRect(hWnd, nullptr, TRUE);
        UpdateWindow(hWnd);
    }
    void hide()
    {
        if (hWnd)
            ShowWindow(hWnd, SW_HIDE);
    }

private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_NCCREATE)
        {
            auto cs = reinterpret_cast<CREATESTRUCTW *>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        }
        auto self = reinterpret_cast<DotOverlay *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(hwnd, msg, wp, lp);
        return self->WndProc(hwnd, msg, wp, lp);
    }
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM, LPARAM)
    {
        switch (msg)
        {
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            RECT r;
            GetClientRect(hwnd, &r);
            HBRUSH br = CreateSolidBrush(RGB(OVERLAY_COLOR_R, OVERLAY_COLOR_G, OVERLAY_COLOR_B));
            HBRUSH old = (HBRUSH)SelectObject(dc, br);
            Ellipse(dc, r.left + 2, r.top + 2, r.right - 2, r.bottom - 2);
            SelectObject(dc, old);
            DeleteObject(br);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        default:
            return DefWindowProcW(hwnd, msg, 0, 0);
        }
    }
    HINSTANCE hInst;
    HWND hWnd;
};
#endif

// ================= Helpers =================
static POINT screenSize()
{
    POINT p{GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return p;
}
static void setCursorPixel(int x, int y) { SetCursorPos(x, y); }
static void leftClick()
{
    INPUT in[2] = {};
    in[0].type = INPUT_MOUSE;
    in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    in[1].type = INPUT_MOUSE;
    in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, in, sizeof(INPUT));
}
static void sendChord(WORD vk1, WORD vk2, bool ctrl, bool shift, bool alt)
{
    INPUT seq[12] = {};
    int n = 0;
    auto kd = [&](WORD v)
    { seq[n].type=INPUT_KEYBOARD; seq[n].ki.wVk=v; n++; };
    auto ku = [&](WORD v)
    { seq[n].type=INPUT_KEYBOARD; seq[n].ki.wVk=v; seq[n].ki.dwFlags=KEYEVENTF_KEYUP; n++; };
    if (ctrl)
        kd(VK_CONTROL);
    if (shift)
        kd(VK_SHIFT);
    if (alt)
        kd(VK_MENU);
    kd(vk1);
    ku(vk1);
    kd(vk2);
    ku(vk2);
    if (alt)
        ku(VK_MENU);
    if (shift)
        ku(VK_SHIFT);
    if (ctrl)
        ku(VK_CONTROL);
    if (n)
        SendInput(n, seq, sizeof(INPUT));
}

// ================= Tobii callbacks =================
static void gaze_cb(tobii_gaze_point_t const *gp, void *)
{
    if (!gp || gp->validity != TOBII_VALIDITY_VALID)
        return;
    std::lock_guard<std::mutex> lock(g_mtx);
    g_last.x = gp->position_xy[0];
    g_last.y = gp->position_xy[1];
    g_last.ts_us = gp->timestamp_us;
    g_last.valid = true;
}
#if F_BLINK_CLICK
static void gaze_origin_cb(tobii_gaze_origin_t const *go, void *)
{
    if (!go)
        return;
    std::lock_guard<std::mutex> lock(g_blink_mtx);
    g_blink.left_valid = go->left_validity;
    g_blink.right_valid = go->right_validity;
    if (g_blink.right_valid == TOBII_VALIDITY_INVALID)
    {
        if (!g_blink.right_currently_closed)
        {
            g_blink.right_currently_closed = true;
            g_blink.right_closed_start_us = go->timestamp_us;
        }
    }
    else
    {
        g_blink.right_currently_closed = false;
    }
}
#endif

// ================= Calibration helpers =================
#if F_CALIBRATION
struct Sample
{
    double rx, ry, tx, ty;
};
static void fitLinearAxis(const std::vector<Sample> &S, bool isX, double &m, double &b)
{
    double sumX = 0, sumY = 0, sumXX = 0, sumXY = 0;
    for (auto &s : S)
    {
        double r = isX ? s.rx : s.ry;
        double t = isX ? s.tx : s.ty;
        sumX += r;
        sumY += t;
        sumXX += r * r;
        sumXY += r * t;
    }
    double n = (double)S.size();
    double denom = n * sumXX - sumX * sumX;
    if (std::fabs(denom) < 1e-9)
    {
        m = 1.0;
        b = 0.0;
        return;
    }
    m = (n * sumXY - sumX * sumY) / denom;
    b = (sumY - m * sumX) / n;
}
static void runCalibration()
{
    POINT scr = screenSize();
    double sx = scr.x, sy = scr.y;
    struct P
    {
        double x, y;
    };
    std::vector<P> targets = {{0.5, 0.5}, {0.12, 0.12}, {0.88, 0.12}, {0.12, 0.88}, {0.88, 0.88}};
    DotOverlay dot;
    dot.create();
    std::vector<Sample> S;
    S.reserve(targets.size());
    std::puts("[Calib] Starting… Look at the red dot.");
    for (auto t : targets)
    {
        int px = (int)std::lround(t.x * sx), py = (int)std::lround(t.y * sy);
        dot.showAt(px, py);
        auto t0 = SteadyClock::now();
        double sumRx = 0, sumRy = 0;
        int cnt = 0;
        while (std::chrono::duration_cast<std::chrono::milliseconds>(SteadyClock::now() - t0).count() < 600)
        {
            GazeState gs;
            {
                std::lock_guard<std::mutex> lk(g_mtx);
                gs = g_last;
            }
            if (gs.valid)
            {
                sumRx += gs.x;
                sumRy += gs.y;
                cnt++;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (cnt == 0)
        {
            std::puts("[Calib] No gaze; skip.");
            continue;
        }
        double mx = sumRx / cnt, my = sumRy / cnt;
        S.push_back({mx, my, t.x, t.y});
        std::printf("[Calib] Target(%.2f,%.2f) RawMean(%.3f,%.3f)\n", t.x, t.y, mx, my);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    dot.hide();
    if (S.size() < 2)
    {
        std::puts("[Calib] Not enough samples; keeping previous.");
        return;
    }
    fitLinearAxis(S, true, g_cal.mX, g_cal.bX);
    fitLinearAxis(S, false, g_cal.mY, g_cal.bY);
    g_cal.enabled = true;
    std::printf("[Calib] x' = %.4f*x + %.4f, y' = %.4f*y + %.4f\n", g_cal.mX, g_cal.bX, g_cal.mY, g_cal.bY);
}
#endif

// ================= Blink decision =================
#if F_BLINK_CLICK
static bool detect_right_blink_and_consume(const int64_t latest_ts_us)
{
    using std::chrono::milliseconds;
    std::lock_guard<std::mutex> lock(g_blink_mtx);
    if (!g_blink.enabled)
        return false;
    if (g_blink.left_valid != TOBII_VALIDITY_VALID)
        return false;
    bool just_reopened = (g_blink.right_valid == TOBII_VALIDITY_VALID && g_blink.right_closed_start_us != 0);
    if (!just_reopened)
        return false;
    int64_t dur_us = latest_ts_us - g_blink.right_closed_start_us;
    g_blink.right_closed_start_us = 0;
    int dur_ms = (int)(dur_us / 1000);
    if (dur_ms < BLINK_MIN_MS || dur_ms > BLINK_MAX_MS)
        return false;
    auto now = SteadyClock::now();
    if (now - g_blink.last_click_tp < milliseconds(BLINK_REFRACT_MS))
        return false;
    g_blink.last_click_tp = now;
    return true;
}
#endif

// ================= MAIN =================
int main()
{
    tobii_api_t *api = nullptr;
    auto err = tobii_api_create(&api, nullptr, nullptr);
    if (err != TOBII_ERROR_NO_ERROR)
    {
        std::fprintf(stderr, "tobii_api_create failed: %d\n", err);
        return 1;
    }

    char urls[16][256] = {};
    int count = 0;
    struct Pack
    {
        char (*u)[256];
        int *c;
    } pack{urls, &count};
    auto enum_cb = [](const char *url, void *ud)
    {
        auto p=reinterpret_cast<Pack*>(ud); if(!url||*p->c>=16) return;
        std::snprintf(p->u[*p->c],256,"%s",url); (*p->c)++; };
    err = tobii_enumerate_local_device_urls(api, enum_cb, &pack);
    if (err != TOBII_ERROR_NO_ERROR || count == 0)
    {
        std::fprintf(stderr, "No Tobii device (err %d, count %d)\n", err, count);
        tobii_api_destroy(api);
        return 2;
    }

    tobii_device_t *dev = nullptr;
    err = tobii_device_create(api, urls[0], TOBII_FIELD_OF_USE_INTERACTIVE, &dev);
    if (err != TOBII_ERROR_NO_ERROR)
    {
        std::fprintf(stderr, "tobii_device_create failed: %d\n", err);
        tobii_api_destroy(api);
        return 3;
    }

    if ((err = tobii_gaze_point_subscribe(dev, gaze_cb, nullptr)) != TOBII_ERROR_NO_ERROR)
    {
        std::fprintf(stderr, "tobii_gaze_point_subscribe failed: %d\n", err);
        tobii_device_destroy(dev);
        tobii_api_destroy(api);
        return 4;
    }
#if F_BLINK_CLICK
    if ((err = tobii_gaze_origin_subscribe(dev, gaze_origin_cb, nullptr)) != TOBII_ERROR_NO_ERROR)
    {
        std::fprintf(stderr, "tobii_gaze_origin_subscribe failed: %d (blink disabled)\n", err);
        g_blink.enabled = false;
    }
#endif

    std::puts(
        "Subscribed. Hotkeys:\n"
#if F_CALIBRATION
        "  F9  : calibration (5 points)\n  F10 : clear calibration\n"
#endif
#if F_ALT_WARP
        "  Hold ALT   : warp cursor to gaze"
#if F_ALT_SPACE_CLICK
        " (ALT+SPACE click)"
#endif
        "\n"
#endif
#if F_GAZE_SCROLL
        "  Hold CTRL  : gaze-scroll\n"
#endif
#if F_VSCODE_PEEK
        "  CAPSLOCK   : VS Code Peek (Ctrl+K, Ctrl+I)\n"
#endif
#if F_BLINK_CLICK
        "  Blink: Right-eye blink = Left-click"
#if BLINK_REQUIRES_ALT
        " (only while ALT held)"
#endif
        "\n"
#endif
    );

    // Screen / cursor state
    POINT scr = screenSize();
    double sx = scr.x, sy = scr.y;
    double cur_px = sx * 0.5, cur_py = sy * 0.5;

#if F_ONEEURO_FILTER
    OneEuro fx(FILTER_MINCUTOFF, FILTER_BETA, FILTER_DCUTOFF);
    OneEuro fy(FILTER_MINCUTOFF, FILTER_BETA, FILTER_DCUTOFF);
    static int64_t prev_ts_us = 0;
#endif

    auto last_scroll = SteadyClock::now();
    static bool prevSpace = false, prevCaps = false, prevAlt = false;

    while (running.load())
    {
        tobii_wait_for_callbacks(1, &dev);
        err = tobii_device_process_callbacks(dev);
        if (err != TOBII_ERROR_NO_ERROR && err != TOBII_ERROR_TIMED_OUT)
        {
            std::fprintf(stderr, "tobii_device_process_callbacks: %d\n", err);
            break;
        }

#if F_CALIBRATION
        if (GetAsyncKeyState(VK_F9) & 0x0001)
            runCalibration();
        if (GetAsyncKeyState(VK_F10) & 0x0001)
        {
            g_cal = LinCal{};
            std::puts("[Calib] Cleared.");
        }
#endif

        // latest gaze
        GazeState gs;
        {
            std::lock_guard<std::mutex> lk(g_mtx);
            gs = g_last;
        }
        if (gs.valid)
        {
            double nx = std::clamp(applyX(gs.x), 0.0, 1.0);
            double ny = std::clamp(applyY(gs.y), 0.0, 1.0);

#if F_ONEEURO_FILTER
            double dt = 1.0 / 120.0;
            if (prev_ts_us != 0 && gs.ts_us > prev_ts_us)
                dt = (gs.ts_us - prev_ts_us) / 1e6;
            prev_ts_us = gs.ts_us;

            double fnx = std::clamp(fx.filter(nx, dt), 0.0, 1.0);
            double fny = std::clamp(fy.filter(ny, dt), 0.0, 1.0);

            int target_x = (int)std::lround(fnx * sx);
            int target_y = (int)std::lround(fny * sy);

            double dx = target_x - cur_px, dy = target_y - cur_py;
            double dist = std::sqrt(dx * dx + dy * dy);
            if (dist < DEADZONE_PX)
            {
                target_x = (int)cur_px;
                target_y = (int)cur_py;
            }
            else if (dist > MAXSTEP_PX)
            {
                double s = MAXSTEP_PX / dist;
                target_x = (int)std::lround(cur_px + dx * s);
                target_y = (int)std::lround(cur_py + dy * s);
            }
#else
            int target_x = (int)std::lround(nx * sx);
            int target_y = (int)std::lround(ny * sy);
#endif

            if (target_x < 0)
                target_x = 0;
            if (target_x >= (int)sx)
                target_x = (int)sx - 1;
            if (target_y < 0)
                target_y = 0;
            if (target_y >= (int)sy)
                target_y = (int)sy - 1;

            SHORT alt = GetAsyncKeyState(VK_MENU);
            SHORT ctrl = GetAsyncKeyState(VK_CONTROL);
            SHORT caps = GetAsyncKeyState(VK_CAPITAL);
            SHORT space = GetAsyncKeyState(VK_SPACE);

            bool nowAlt = (alt & 0x8000) != 0;

#if F_ONEEURO_FILTER
            // Optional: adapt filter aggressiveness based on ALT
            fx.mincutoff = nowAlt ? FILTER_MINCUTOFF + 0.2 : FILTER_MINCUTOFF;
            fy.mincutoff = nowAlt ? FILTER_MINCUTOFF + 0.2 : FILTER_MINCUTOFF;
            fx.beta = nowAlt ? FILTER_BETA + 0.1 : FILTER_BETA;
            fy.beta = nowAlt ? FILTER_BETA + 0.1 : FILTER_BETA;
#endif

#if F_ALT_WARP
#if ALT_EDGE_SNAP
            if (nowAlt && !prevAlt)
            {
                cur_px = (double)target_x;
                cur_py = (double)target_y;
                setCursorPixel(target_x, target_y);
            }
#endif
            if (nowAlt)
            {
                cur_px = cur_px + ALT_ALPHA * (target_x - cur_px);
                cur_py = cur_py + ALT_ALPHA * (target_y - cur_py);
                setCursorPixel((int)cur_px, (int)cur_py);
#if F_ALT_SPACE_CLICK
                bool nowSpace = (space & 0x8000) != 0;
                if (nowSpace && !prevSpace)
                    leftClick();
                prevSpace = nowSpace;
#endif
            }
            prevAlt = nowAlt;
#endif

#if F_BLINK_CLICK
#if BLINK_REQUIRES_ALT
            if (nowAlt && g_blink.enabled && detect_right_blink_and_consume(gs.ts_us))
            {
                setCursorPixel(target_x, target_y);
                leftClick();
            }
#else
            if (g_blink.enabled && detect_right_blink_and_consume(gs.ts_us))
            {
                setCursorPixel(target_x, target_y);
                leftClick();
            }
#endif
#endif

#if F_GAZE_SCROLL
            if (ctrl & 0x8000)
            {
                auto now = SteadyClock::now();
                if (now - last_scroll > std::chrono::milliseconds(SCROLL_DEBOUNCE_MS))
                {
                    double dy = (ny - 0.5);
                    if (std::fabs(dy) > SCROLL_DEADZONE_NORM)
                    {
                        int delta = (int)std::lround(-dy * SCROLL_GAIN);
                        INPUT in{};
                        in.type = INPUT_MOUSE;
                        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
                        in.mi.mouseData = delta;
                        SendInput(1, &in, sizeof(INPUT));
                    }
                    last_scroll = now;
                }
            }
#endif

#if F_VSCODE_PEEK
            bool nowCaps = (caps & 0x0001) != 0;
            static bool prevCaps = false;
            if (nowCaps && !prevCaps)
            {
                setCursorPixel(target_x, target_y);
                sendChord('K', 'I', true, false, false);
                keybd_event(VK_CAPITAL, 0x45, KEYEVENTF_EXTENDEDKEY, 0);
                keybd_event(VK_CAPITAL, 0x45, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0);
            }
            prevCaps = nowCaps;
#endif
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

#if F_BLINK_CLICK
    tobii_gaze_origin_unsubscribe(dev);
#endif
    tobii_gaze_point_unsubscribe(dev);
    tobii_device_destroy(dev);
    tobii_api_destroy(api);
    return 0;
}
