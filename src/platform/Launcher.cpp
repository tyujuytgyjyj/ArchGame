// SINK Startup Launcher — Clean Production Win32 UI (DirectX 11 / DirectX 12 Ultimate)
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "platform/Launcher.h"
#include "raydream/RayDreamApi.h"

namespace ag {
namespace {

constexpr int kBtnDx11    = 1001;
constexpr int kBtnDx12    = 1002;
constexpr int kBtnFolder  = 1003;
constexpr int kLinkDiscord = 1004;
constexpr int kLinkInsta   = 1005;

struct LauncherState {
    LaunchApi result = LaunchApi::Cancel;
    bool done = false;
    bool dxr11 = false;
    uint32_t dxrTier = 0;
    std::string gpuName;
    std::wstring gpuNameW;
    int hoverId = 0;

    HICON hIcon = nullptr;
    HFONT fHeader = nullptr;
    HFONT fSub = nullptr;
    HFONT fRowTitle = nullptr;
    HFONT fRowDesc = nullptr;
    HFONT fSmall = nullptr;
    HFONT fLink = nullptr;
    HFONT fLinkHover = nullptr;
    HBRUSH brBg = nullptr;
};

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &out[0], n);
    return out;
}

void probeHardware(LauncherState& st) {
    st.gpuName = "Direct3D Hardware Adapter";
    st.dxr11 = false;
    st.dxrTier = 0;

    HMODULE rd = LoadLibraryA("sink_raydream.dll");
    if (rd) {
        auto fn = (RdCheckSupportFn)(void*)GetProcAddress(rd, "rdCheckSupport");
        if (fn) {
            char name[128]{};
            uint32_t tier = 0;
            int ok = fn(name, (int)sizeof(name), &tier);
            if (name[0]) st.gpuName = name;
            st.dxrTier = tier;
            st.dxr11 = (ok != 0 && tier >= 11);
        }
        FreeLibrary(rd);
    } else {
        IDXGIFactory* fac = nullptr;
        if (SUCCEEDED(CreateDXGIFactory(__uuidof(IDXGIFactory), (void**)&fac))) {
            IDXGIAdapter* ad = nullptr;
            if (SUCCEEDED(fac->EnumAdapters(0, &ad))) {
                DXGI_ADAPTER_DESC d{};
                if (SUCCEEDED(ad->GetDesc(&d))) {
                    char name[128]{};
                    WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof(name), nullptr, nullptr);
                    if (name[0]) st.gpuName = name;
                }
                ad->Release();
            }
            fac->Release();
        }
    }
    st.gpuNameW = utf8ToWide(st.gpuName);
}

void drawArrowIcon(HDC dc, int cx, int cy, COLORREF color) {
    HPEN pen = CreatePen(PS_SOLID, 2, color);
    HPEN old = (HPEN)SelectObject(dc, pen);
    MoveToEx(dc, cx - 7, cy, nullptr);
    LineTo(dc, cx + 6, cy);
    MoveToEx(dc, cx + 1, cy - 5, nullptr);
    LineTo(dc, cx + 6, cy);
    LineTo(dc, cx + 1, cy + 5);
    SelectObject(dc, old);
    DeleteObject(pen);
}

void drawCommandRow(const DRAWITEMSTRUCT* dis, const LauncherState& st) {
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    int id = (int)dis->CtlID;
    bool hovered = (st.hoverId == id) || ((dis->itemState & ODS_FOCUS) != 0);
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;

    if (id == kLinkDiscord || id == kLinkInsta) {
        HBRUSH br = CreateSolidBrush(RGB(14, 17, 22));
        FillRect(dc, &rc, br);
        DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, hovered ? st.fLinkHover : st.fLink);
        SetTextColor(dc, hovered ? RGB(236, 126, 48) : RGB(152, 166, 184));
        const wchar_t* lbl = (id == kLinkDiscord) ? L"Discord" : L"Instagram";
        DrawTextW(dc, lbl, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return;
    }

    COLORREF bg = pressed ? RGB(30, 37, 48) : (hovered ? RGB(25, 31, 40) : RGB(19, 23, 30));
    COLORREF border = hovered ? RGB(232, 106, 28) : RGB(38, 46, 58);
    COLORREF arrowCol = hovered ? RGB(240, 122, 46) : RGB(128, 144, 166);
    COLORREF titleCol = RGB(238, 242, 248);
    COLORREF descCol = hovered ? RGB(178, 188, 204) : RGB(132, 144, 160);

    const wchar_t* title = L"";
    const wchar_t* desc = L"";
    const wchar_t* badge = nullptr;
    COLORREF badgeCol = RGB(132, 144, 160);

    if (id == kBtnDx11) {
        title = L"Launch";
        desc = L"Standard DirectX 11 renderer.";
        if (!st.dxr11) {
            badge = L"Recommended";
            badgeCol = RGB(104, 182, 246);
        }
    } else if (id == kBtnDx12) {
        title = L"Launch (DirectX 12 Ultimate)";
        desc = L"Hardware ray tracing (DXR 1.1).";
        if (st.dxr11) {
            badge = L"DXR 1.1 Ready";
            badgeCol = RGB(84, 214, 134);
        } else {
            badge = L"GPU Not Supported";
            badgeCol = RGB(214, 156, 72);
            arrowCol = hovered ? RGB(214, 156, 72) : RGB(108, 116, 128);
        }
    } else if (id == kBtnFolder) {
        title = L"Open Game Folder";
        desc = L"Access saves, screenshots, and configuration files.";
    }

    HBRUSH br = CreateSolidBrush(bg);
    FillRect(dc, &rc, br);
    DeleteObject(br);

    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HPEN oldPen = (HPEN)SelectObject(dc, pen);
    HBRUSH oldBr = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(dc, oldBr);
    SelectObject(dc, oldPen);
    DeleteObject(pen);

    if (hovered) {
        RECT bar = {rc.left, rc.top, rc.left + 3, rc.bottom};
        HBRUSH brBar = CreateSolidBrush(RGB(232, 106, 28));
        FillRect(dc, &bar, brBar);
        DeleteObject(brBar);
    }

    drawArrowIcon(dc, rc.left + 24, (rc.top + rc.bottom) / 2, arrowCol);

    SetBkMode(dc, TRANSPARENT);
    RECT rTitle = {rc.left + 44, rc.top + 10, rc.right - 138, rc.top + 32};
    SelectObject(dc, st.fRowTitle);
    SetTextColor(dc, titleCol);
    DrawTextW(dc, title, -1, &rTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    RECT rDesc = {rc.left + 44, rc.top + 33, rc.right - 16, rc.bottom - 9};
    SelectObject(dc, st.fRowDesc);
    SetTextColor(dc, descCol);
    DrawTextW(dc, desc, -1, &rDesc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    if (badge) {
        RECT rBadge = {rc.right - 144, rc.top + 10, rc.right - 14, rc.top + 32};
        SelectObject(dc, st.fSmall);
        SetTextColor(dc, badgeCol);
        DrawTextW(dc, badge, -1, &rBadge, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

LRESULT CALLBACK launcherProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = (LauncherState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        auto* cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        if (st && st->brBg) FillRect(dc, &rc, st->brBg);

        // Top accent line
        RECT topBar = {0, 0, rc.right, 3};
        HBRUSH brOrg = CreateSolidBrush(RGB(232, 106, 28));
        FillRect(dc, &topBar, brOrg);
        DeleteObject(brOrg);

        // Bottom footer band
        RECT footer = {0, rc.bottom - 40, rc.right, rc.bottom};
        HBRUSH brFoot = CreateSolidBrush(RGB(14, 17, 22));
        FillRect(dc, &footer, brFoot);
        DeleteObject(brFoot);
        HPEN penDiv = CreatePen(PS_SOLID, 1, RGB(34, 41, 52));
        HPEN oldP = (HPEN)SelectObject(dc, penDiv);
        MoveToEx(dc, 0, rc.bottom - 40, nullptr);
        LineTo(dc, rc.right, rc.bottom - 40);
        SelectObject(dc, oldP);
        DeleteObject(penDiv);

        if (st) {
            if (st->hIcon) {
                DrawIconEx(dc, 26, 22, st->hIcon, 36, 36, 0, nullptr, DI_NORMAL);
            }
            SetBkMode(dc, TRANSPARENT);
            RECT rHdr = {74, 20, rc.right - 26, 46};
            SelectObject(dc, st->fHeader);
            SetTextColor(dc, RGB(240, 244, 250));
            DrawTextW(dc, L"SINK Launcher", -1, &rHdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            RECT rSub = {74, 46, rc.right - 26, 64};
            SelectObject(dc, st->fSub);
            SetTextColor(dc, RGB(144, 156, 172));
            DrawTextW(dc, L"Please choose one of the following options:", -1, &rSub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            // Subtle adapter line
            std::wstring gpuLine = L"Graphics Adapter:  " + st->gpuNameW;
            RECT rGpu = {26, rc.bottom - 68, rc.right - 26, rc.bottom - 48};
            SelectObject(dc, st->fSmall);
            SetTextColor(dc, RGB(114, 126, 142));
            DrawTextW(dc, gpuLine.c_str(), -1, &rGpu, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            // Footer separator dot between links
            RECT rSep = {104, rc.bottom - 34, 118, rc.bottom - 8};
            SelectObject(dc, st->fSmall);
            SetTextColor(dc, RGB(70, 80, 96));
            DrawTextW(dc, L"|", -1, &rSep, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        auto* dis = (const DRAWITEMSTRUCT*)lp;
        if (st && dis && dis->CtlType == ODT_BUTTON) {
            drawCommandRow(dis, *st);
            return TRUE;
        }
        break;
    }
    case WM_SETCURSOR: {
        if (st) {
            HWND target = (HWND)wp;
            int id = GetDlgCtrlID(target);
            int newHover = (id >= kBtnDx11 && id <= kLinkInsta) ? id : 0;
            if (newHover != st->hoverId) {
                int old = st->hoverId;
                st->hoverId = newHover;
                if (old) InvalidateRect(GetDlgItem(hwnd, old), nullptr, FALSE);
                if (newHover) InvalidateRect(GetDlgItem(hwnd, newHover), nullptr, FALSE);
            }
            if (newHover) {
                SetCursor(LoadCursor(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    }
    case WM_COMMAND: {
        if (!st) break;
        int id = LOWORD(wp);
        if (id == kBtnDx11) {
            st->result = LaunchApi::DirectX11;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        } else if (id == kBtnDx12) {
            if (!st->dxr11) {
                int ans = MessageBoxW(
                    hwnd,
                    L"DirectX 12 Ultimate (DXR 1.1) was not detected on your current graphics adapter.\n\n"
                    L"Launch with DirectX 11 instead?",
                    L"SINK",
                    MB_YESNO | MB_ICONINFORMATION);
                st->result = (ans == IDYES) ? LaunchApi::DirectX11 : LaunchApi::DirectX12RayDream;
            } else {
                st->result = LaunchApi::DirectX12RayDream;
            }
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        } else if (id == kBtnFolder) {
            wchar_t cwd[MAX_PATH]{};
            GetCurrentDirectoryW(MAX_PATH, cwd);
            ShellExecuteW(hwnd, L"open", cwd, nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        } else if (id == kLinkDiscord) {
            ShellExecuteW(hwnd, L"open", L"https://discord.gg/6N5kgKYtW8", nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        } else if (id == kLinkInsta) {
            ShellExecuteW(hwnd, L"open", L"https://www.instagram.com/_vxm.____/", nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (st && wp == VK_ESCAPE) {
            st->result = LaunchApi::Cancel;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (st) { st->result = LaunchApi::Cancel; st->done = true; }
        DestroyWindow(hwnd);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

LaunchChoice showLaunchDialog(HINSTANCE inst) {
    LauncherState st{};
    probeHardware(st);

    st.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    st.brBg = CreateSolidBrush(RGB(19, 23, 29));
    st.fHeader = CreateFontW(-20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    st.fSub = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    st.fRowTitle = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    st.fRowDesc = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    st.fSmall = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    st.fLink = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    st.fLinkHover = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, TRUE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

    WNDCLASSW wc{};
    wc.lpfnWndProc = launcherProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = st.hIcon;
    wc.lpszClassName = L"SinkLauncherWindowW";
    RegisterClassW(&wc);

    const int cw = 500, ch = 360;
    RECT wr = {0, 0, cw, ch};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&wr, style, FALSE);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    int sx = (GetSystemMetrics(SM_CXSCREEN) - ww) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - wh) / 2;

    HWND hwnd = CreateWindowW(L"SinkLauncherWindowW", L"SINK", style,
                              sx, sy, ww, wh, nullptr, nullptr, inst, &st);
    if (!hwnd) {
        LaunchChoice fallback;
        fallback.api = LaunchApi::DirectX11;
        fallback.dxr11Supported = st.dxr11;
        fallback.detectedGpu = st.gpuName;
        return fallback;
    }

    CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP,
                  26, 84, cw - 52, 60, hwnd, (HMENU)(INT_PTR)kBtnDx11, inst, nullptr);
    CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP,
                  26, 152, cw - 52, 60, hwnd, (HMENU)(INT_PTR)kBtnDx12, inst, nullptr);
    CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_TABSTOP,
                  26, 220, cw - 52, 60, hwnd, (HMENU)(INT_PTR)kBtnFolder, inst, nullptr);

    CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                  26, ch - 34, 74, 26, hwnd, (HMENU)(INT_PTR)kLinkDiscord, inst, nullptr);
    CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                  122, ch - 34, 82, 26, hwnd, (HMENU)(INT_PTR)kLinkInsta, inst, nullptr);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetFocus(GetDlgItem(hwnd, st.dxr11 ? kBtnDx12 : kBtnDx11));

    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            HWND foc = GetFocus();
            int id = GetDlgCtrlID(foc);
            if (id == kBtnDx11 || id == kBtnDx12 || id == kBtnFolder) {
                SendMessageW(hwnd, WM_COMMAND, (WPARAM)id, 0);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (st.fHeader) DeleteObject(st.fHeader);
    if (st.fSub) DeleteObject(st.fSub);
    if (st.fRowTitle) DeleteObject(st.fRowTitle);
    if (st.fRowDesc) DeleteObject(st.fRowDesc);
    if (st.fSmall) DeleteObject(st.fSmall);
    if (st.fLink) DeleteObject(st.fLink);
    if (st.fLinkHover) DeleteObject(st.fLinkHover);
    if (st.brBg) DeleteObject(st.brBg);
    UnregisterClassW(L"SinkLauncherWindowW", inst);

    LaunchChoice out;
    out.api = st.result;
    out.dxr11Supported = st.dxr11;
    out.detectedGpu = st.gpuName;
    return out;
}

}  // namespace ag
#endif
