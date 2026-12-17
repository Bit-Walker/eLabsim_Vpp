/**
 * @file eLabsim_IN1_Vpp.cpp
 * @brief eLabSim 二次开发模块：测量两路信号的峰峰值和双向比值。
 *
 * 编译为 32 位 x86 DLL，导出函数和调用约定见 eLabsim_IN1_Vpp.def。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <float.h>

namespace {

constexpr int WINDOW = 4096; ///< 每个通道保留的采样点数，也就是滑动窗口的长度。
constexpr int ROWS = 4;      ///< 读数行数：IN1、IN2、IN1/IN2、IN2/IN1。
constexpr int WIDTH = 244;   ///< 界面设计宽度，96 DPI 逻辑像素，随窗口大小和系统 DPI 缩放。
constexpr int HEIGHT = 144;  ///< 界面设计高度，96 DPI 逻辑像素。

/**
 * @brief 单个测量通道，保存最近的采样，读取时再算出峰峰值。
 */
struct Channel {
    double samples[WINDOW]; ///< 环形缓冲区，存放最近的采样值，单位 V。
    int pos;                ///< 下一个采样写入的位置。
    int count;              ///< 已经写入的采样数，最多为 WINDOW。

    /**
     * @brief 清空全部采样。
     */
    void reset() {
        pos = count = 0;
    }

    /**
     * @brief 送入一个采样点，超出窗口的旧采样会被覆盖。
     * @param x 采样值，单位 V。
     */
    void sample(double x) {
        samples[pos] = x;
        pos = (pos + 1) % WINDOW;
        if (count < WINDOW) ++count;
    }

    /**
     * @brief 计算当前窗口内的峰峰值。
     * @return 峰峰值，单位 V；尚未收到采样时返回 -1。
     */
    double vpp() const {
        if (!count) return -1;
        double lo = samples[0], hi = lo;
        for (int i = 1; i < count; ++i) {
            double v = samples[i];
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        return hi - lo;
    }
};

/**
 * @brief 模块实例，LtCreateObject 返回给宿主的句柄。
 */
struct VppModule {
    Channel ch[2];         ///< ch[0] 是 IN1，对应 Din[0]；ch[1] 是 IN2，对应 Din[1]。
    bool show;             ///< 请求显示窗口，由 LtShowWindow 置位，界面线程读取后清零。
    bool closing;          ///< 请求界面线程退出，由 LtDestroyObject 置位。
    HANDLE thread;         ///< 界面线程句柄，线程退出后下次显示时重建。
    CRITICAL_SECTION lock; ///< 保护 ch、show、closing 和 thread。

    /**
     * @brief 复位两个测量通道。
     */
    void reset() { ch[0].reset(); ch[1].reset(); }
};

/**
 * @brief 计算 a / b。
 * @param a 分子，小于 0 表示无效读数。
 * @param b 分母，需大于 0 且不超过 DBL_MAX。
 * @return 比值；a 或 b 无效时返回 -1。
 */
static double ratio(double a, double b) {
    return a >= 0 && a <= DBL_MAX && b > 0 && b <= DBL_MAX ? a / b : -1;
}

/**
 * @brief 把测量值格式化成界面文本。
 * @param buf   输出缓冲区，至少 32 个 wchar_t。
 * @param v     测量值，-1 表示无效。
 * @param volts 为 true 时按电压处理，无效显示“未上电”；为 false 时按比值处理，无效显示“—”。
 * @note 超过 1e9 输出 OVER，其余保留三位小数；电压单位 V 由界面单独绘制。
 */
static void format_value(wchar_t* buf, double v, bool volts) {
    if (v < 0) { lstrcpyW(buf, volts ? L"\u672a\u4e0a\u7535" : L"\u2014"); return; }
    if (!(v <= 1e9)) lstrcpyW(buf, L"OVER");
    else {
        unsigned whole = (unsigned)v;
        unsigned frac = (unsigned)((v - whole) * 1000 + 0.5);
        wsprintfW(buf, L"%u.%03u", whole + frac / 1000, frac % 1000);
    }
}

/**
 * @brief 界面绘制数据，只有界面线程访问。
 */
struct MeterView {
    VppModule* module;      ///< 所属模块。
    wchar_t text[ROWS][32]; ///< 各行当前文本，顺序与 ROWS 一致。
    bool volts[2];          ///< 前两行是否需要显示单位 V。
};

/**
 * @brief 把界面设计坐标换算成客户区像素坐标，支持任意窗口大小和 DPI 缩放。
 */
struct Layout {
    int w; ///< 客户区宽度，单位像素。
    int h; ///< 客户区高度，单位像素。

    /**
     * @brief 逻辑 x 坐标换算成像素坐标。
     */
    int x(int n) const { return MulDiv(n, w, WIDTH); }
    /**
     * @brief 逻辑 y 坐标换算成像素坐标。
     */
    int y(int n) const { return MulDiv(n, h, HEIGHT); }
    /**
     * @brief 逻辑矩形换算成像素矩形。
     */
    RECT rect(int l, int t, int r, int b) const {
        RECT rc = {x(l), y(t), x(r), y(b)};
        return rc;
    }
};

/**
 * @brief 用纯色填充矩形。
 */
static void fill(HDC dc, RECT rc, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    if (brush) { FillRect(dc, &rc, brush); DeleteObject(brush); }
}

/**
 * @brief 绘制带 1 像素描边的圆角面板，radius 是像素单位的圆角直径。
 */
static void panel(HDC dc, RECT rc, int radius, COLORREF bg, COLORREF edge) {
    HBRUSH brush = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, edge);
    if (brush && pen) {
        HGDIOBJ oldBrush = SelectObject(dc, brush), oldPen = SelectObject(dc, pen);
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
    }
    if (brush) DeleteObject(brush);
    if (pen) DeleteObject(pen);
}

/**
 * @brief 创建 Segoe UI 字体，size 为像素字高。
 * @return 字体句柄，调用方负责 DeleteObject。
 */
static HFONT make_font(int size, int weight) {
    return CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

/**
 * @brief 在 rc 内绘制单行文本，过宽时自动缩小字号。
 * @param size     字号，单位像素。
 * @param baseline 基线 y 坐标，为负时在 rc 内垂直居中。
 * @return 文本实际像素宽度。
 */
static int draw_text(HDC dc, RECT rc, const wchar_t* str, int size, int weight, COLORREF color, int baseline = -1) {
    if (size < 1 || rc.right <= rc.left || rc.bottom <= rc.top) return 0;
    HFONT font = make_font(size, weight);
    HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
    SIZE sz = {};
    int len = lstrlenW(str), width = rc.right - rc.left;
    GetTextExtentPoint32W(dc, str, len, &sz);
    if (old && sz.cx > width) {
        int smaller = size * (width - 2) / sz.cx;
        HFONT fit = make_font(smaller > 0 ? smaller : 1, weight);
        if (fit) {
            SelectObject(dc, fit);
            DeleteObject(font);
            font = fit;
            GetTextExtentPoint32W(dc, str, len, &sz);
        }
    }
    SetTextColor(dc, color);
    if (baseline >= 0) {
        UINT align = SetTextAlign(dc, TA_LEFT | TA_BASELINE | TA_NOUPDATECP);
        ExtTextOutW(dc, rc.left, baseline, ETO_CLIPPED, &rc, str, len, nullptr);
        SetTextAlign(dc, align);
    } else {
        DrawTextW(dc, (wchar_t*)str, len, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    if (old) SelectObject(dc, old);
    if (font) DeleteObject(font);
    return sz.cx;
}

/**
 * @brief 绘制整个界面：上排是 IN1、IN2 的峰峰值，下排是两个比值。
 */
static void paint_meter(HDC dc, const Layout& l, const MeterView& v) {
    const COLORREF surface = RGB(255, 255, 255); // 面板底色
    const COLORREF ink = RGB(28, 43, 57);        // 数字颜色
    const COLORREF muted = RGB(88, 106, 121);    // 标签和单位的颜色
    const COLORREF line = RGB(220, 228, 235);    // 描边和分隔线的颜色
    SetBkMode(dc, TRANSPARENT);
    fill(dc, l.rect(0, 0, WIDTH, HEIGHT), RGB(239, 243, 247)); // 窗口背景色

    panel(dc, l.rect(8, 8, 236, 68), l.x(12), surface, line);
    panel(dc, l.rect(8, 76, 236, 136), l.x(12), surface, line);
    fill(dc, l.rect(122, 18, 123, 58), line);
    fill(dc, l.rect(122, 86, 123, 126), line);

    const wchar_t* names[] = {L"IN1", L"IN2", L"IN1 / IN2", L"IN2 / IN1"};
    for (int i = 0; i < ROWS; ++i) {
        int left = 18 + (i % 2) * 114, right = left + 94;
        bool voltage = i < 2;
        int top = voltage ? 8 : 76;
        draw_text(dc, l.rect(left, top + 6, right, top + 24),
            names[i], l.y(13), FW_SEMIBOLD, muted);

        int reserve = voltage && v.volts[i] ? 20 : 0;
        RECT number = l.rect(left, top + 22, right - reserve, top + 54);
        int baseline = l.y(top + 46);
        int n = draw_text(dc, number, v.text[i], l.y(23),
            FW_SEMIBOLD, ink, baseline);
        if (reserve) {
            RECT unit = l.rect(left, top + 22, right, top + 54);
            unit.left = number.left + n + l.x(3);
            draw_text(dc, unit, L"V", l.y(18), FW_NORMAL, muted, baseline);
        }
    }
}

/**
 * @brief 双缓冲重绘整个客户区，避免闪烁。
 */
static void repaint(HWND hwnd, const MeterView& v) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    Layout l = {rc.right, rc.bottom};
    if (l.w > 0 && l.h > 0) {
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bitmap = mem ? CreateCompatibleBitmap(dc, l.w, l.h) : nullptr;
        if (bitmap) {
            HGDIOBJ old = SelectObject(mem, bitmap);
            if (old && old != HGDI_ERROR) {
                paint_meter(mem, l, v);
                BitBlt(dc, 0, 0, l.w, l.h, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
            } else paint_meter(dc, l, v);
            DeleteObject(bitmap);
        } else paint_meter(dc, l, v);
        if (mem) DeleteDC(mem);
    }
    EndPaint(hwnd, &ps);
}

/**
 * @brief 窗口消息处理。
 * @note WM_TIMER 每 100 ms 刷新读数并处理显示、退出请求；WM_CLOSE 只隐藏窗口，不销毁。
 */
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MeterView* v = (MeterView*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            if (v) { repaint(hwnd, *v); return 0; }
            break;
        case WM_SIZE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_TIMER: {
            if (!v) return 0;
            VppModule* m = v->module;
            EnterCriticalSection(&m->lock);
            bool show = m->show, closing = m->closing;
            double a = m->ch[0].vpp(), b = m->ch[1].vpp();
            m->show = false;
            LeaveCriticalSection(&m->lock);

            if (closing) { DestroyWindow(hwnd); return 0; }
            double values[] = {a, b, ratio(a, b), ratio(b, a)};
            bool changed = false;
            for (int i = 0; i < ROWS; ++i) {
                wchar_t text[32];
                format_value(text, values[i], i < 2);
                if (lstrcmpW(text, v->text[i])) {
                    lstrcpyW(v->text[i], text);
                    changed = true;
                }
                if (i < 2) {
                    bool hasUnit = values[i] >= 0;
                    if (hasUnit != v->volts[i]) changed = true;
                    v->volts[i] = hasUnit;
                }
            }
            if (changed) InvalidateRect(hwnd, nullptr, FALSE);
            if (show) { ShowWindow(hwnd, SW_SHOWNORMAL); SetForegroundWindow(hwnd); }
            return 0;
        }
        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/**
 * @brief 界面线程入口：创建置顶的 Vpp 窗口并运行消息循环。
 * @param param 所属的 VppModule。
 * @note 定时器周期 100 ms，即每秒刷新 10 次。
 */
static DWORD WINAPI UiThread(LPVOID param) {
    MeterView view = {};
    view.module = (VppModule*)param;
    for (int i = 0; i < ROWS; ++i) format_value(view.text[i], -1, i < 2);

    HINSTANCE inst = GetModuleHandleW(nullptr);
    wchar_t cls[48];
    wsprintfW(cls, L"eLabsim_Vpp_%lu", (unsigned long)GetCurrentThreadId());
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = cls;
    if (!RegisterClassW(&wc)) return 0;

    HDC dc = GetDC(nullptr);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    if (dpi <= 0) dpi = 96;
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = {0, 0, MulDiv(WIDTH, dpi, 96), MulDiv(HEIGHT, dpi, 96)};
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_TOPMOST);
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, cls, L"Vpp", style,
        CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, inst, nullptr);

    if (hwnd) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)&view);
        if (SetTimer(hwnd, 1, 100, nullptr)) {
            SendMessageW(hwnd, WM_TIMER, 1, 0);
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (IsWindow(hwnd)) DestroyWindow(hwnd);
    }
    UnregisterClassW(cls, inst);
    return 0;
}

/**
 * @brief 请求显示测量窗口，界面线程不存在或已退出时重建。
 * @param m 模块实例，可为 nullptr。
 */
static void show_ui(VppModule* m) {
    if (!m) return;
    EnterCriticalSection(&m->lock);
    if (!m->closing) {
        m->show = true;
        if (m->thread && WaitForSingleObject(m->thread, 0) == WAIT_OBJECT_0) {
            CloseHandle(m->thread);
            m->thread = nullptr;
        }
        if (!m->thread) m->thread = CreateThread(nullptr, 0, UiThread, m, 0, nullptr);
    }
    LeaveCriticalSection(&m->lock);
}

} // namespace

extern "C" {

/**
 * @brief 自行提供的 memset，-ffreestanding 编译时编译器可能生成对它的调用。
 */
void* __cdecl memset(void* dst, int c, size_t n) {
    volatile unsigned char* p = (unsigned char*)dst;
    while (n--) *p++ = (unsigned char)c;
    return dst;
}

/**
 * @brief 创建模块实例并显示测量窗口。
 * @return 模块句柄；内存不足时返回 nullptr。
 */
void* __cdecl LtCreateObject() {
    VppModule* m = (VppModule*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(VppModule));
    if (!m) return nullptr;
    InitializeCriticalSection(&m->lock);
    m->reset();
    show_ui(m);
    return m;
}

/**
 * @brief 销毁模块实例，先等界面线程退出再释放资源。
 * @param obj 模块句柄，可为 nullptr。
 */
void __cdecl LtDestroyObject(void* obj) {
    VppModule* m = (VppModule*)obj;
    if (!m) return;
    EnterCriticalSection(&m->lock);
    m->closing = true;
    LeaveCriticalSection(&m->lock);
    if (m->thread) {
        WaitForSingleObject(m->thread, INFINITE);
        CloseHandle(m->thread);
    }
    DeleteCriticalSection(&m->lock);
    HeapFree(GetProcessHeap(), 0, m);
}

/**
 * @brief 清空两路采样窗口，读数回到“未上电”和“—”。
 * @param obj 模块句柄，可为 nullptr。
 */
void __cdecl LtResetModule(void* obj) {
    VppModule* m = (VppModule*)obj;
    if (!m) return;
    EnterCriticalSection(&m->lock);
    m->reset();
    LeaveCriticalSection(&m->lock);
}

/**
 * @brief 显示测量窗口：已隐藏则唤出，尚未创建则创建。
 * @param obj 模块句柄，可为 nullptr。
 */
void __cdecl LtShowWindow(void* obj) {
    show_ui((VppModule*)obj);
}

/**
 * @brief 仿真步进回调，每推进一个仿真步调用一次。
 * @param obj 模块句柄，可为 nullptr。
 * @param Din Din[0] 是 IN1，Din[1] 是 IN2，单位为 V；遇到 NaN 或无穷大时整步忽略。
 * @note 第 2 个参数保留未用；第 4 个参数 Dout 是模块输出，本模块不写入。可在任意线程调用。
 */
void __cdecl LtDLLMain(void* obj, void*, double* Din, double*) {
    VppModule* m = (VppModule*)obj;
    if (!m || !Din) return;
    double a = Din[0], b = Din[1];
    if (!(a >= -DBL_MAX && a <= DBL_MAX && b >= -DBL_MAX && b <= DBL_MAX)) return;
    EnterCriticalSection(&m->lock);
    m->ch[0].sample(a);
    m->ch[1].sample(b);
    LeaveCriticalSection(&m->lock);
}

} // extern "C"

/**
 * @brief DLL 入口；不链接 C 运行时，无需初始化。
 */
BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
