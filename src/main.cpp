// RookCrack 7 - native 64-bit replica of the original RC7 2017 UI.
//
// All window classes, styles, coordinates, fonts, GDI calls and original
// embedded resources mirror the pristine x86 rc7.exe (ANSI Win32 API,
// DPI-unaware, Common Controls v6 manifest).
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <dbghelp.h>
#include <mmsystem.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "editor.h"
#include "resource.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "winmm.lib")

namespace {

HINSTANCE g_hInst = nullptr;
HWND g_hMain = nullptr;

// Controls created by FUN_00445cf0 / FUN_00446680 / FUN_004467c0.
HWND g_password = nullptr; // DAT_0075c310
HWND g_username = nullptr; // DAT_0075c30c
HWND g_editor = nullptr;   // DAT_0075c324 (Scintilla)
HWND g_output = nullptr;   // DAT_0075c328 (read-only EDIT)
HWND g_tab = nullptr;      // DAT_0075c318 (SysTabControl32, id 522)

HWND g_save = nullptr;     // DAT_0075c32c
HWND g_wordwrap = nullptr; // DAT_0075c330
HWND g_auto = nullptr;     // DAT_0075c334
HWND g_gdrive = nullptr;   // DAT_0075c338
HWND g_krystal = nullptr;  // DAT_0075c33c
HWND g_wolfy = nullptr;    // DAT_0075c340
HWND g_hideSide = nullptr; // DAT_0075c344

HWND g_submit = nullptr;   // DAT_0075c348 id 599
HWND g_execute = nullptr;  // DAT_0075c354 id 420
HWND g_open = nullptr;     // DAT_0075c350 id 424
HWND g_clear = nullptr;    // DAT_0075c34c id 434

// Fonts (globals in the original).
HFONT g_fontOutput = nullptr;
HFONT g_fontUsername = nullptr;
HFONT g_fontTab = nullptr;
HFONT g_fontButton = nullptr;  // DAT_0075c35c
HFONT g_fontButton2 = nullptr; // DAT_0075c358

// Menus.
HMENU g_menuMain = nullptr;     // 0x75c280
HMENU g_menuHelp = nullptr;     // 0x75c284
HMENU g_menuSettings = nullptr; // 0x75c288
HMENU g_menuCommands = nullptr; // 0x75c28c
HMENU g_menuRc7 = nullptr;      // 0x75c298

// UI flags.
bool g_inMain = false;
bool g_wordWrap = false;   // DAT_0075c29d
bool g_autoHook = false;   // DAT_0075c305
bool g_multiSel = false;   // DAT_0075c29c
bool g_wolfyOn = false;    // DAT_0075c29e
bool g_openBusy = false;   // DAT_0075c29f
COLORREF g_customColors[16] = {};
// Built-in red theme Config.txt: "FontColor:198,115,115;" (kept in memory only).
COLORREF g_lastColor = RGB(198, 115, 115); // _DAT_0075c3c8

// Button hover/press latches (original bytes at 0x75c2d0..0x75c2d7).
bool g_pressSubmit = false, g_hoverSubmit = false;
bool g_pressExecute = false, g_hoverExecute = false;
bool g_pressOpen = false, g_hoverOpen = false;
bool g_pressClear = false, g_hoverClear = false;

// Side icon polling state. The clicked icon overlay is painted synchronously
// (UpdateWindow) and stays visible while the mouse button is held, with a
// minimum flash time of 60 ms like the original.
bool g_mouseWasDown = false;
HWND g_pressedSide = nullptr;
DWORD g_pressedSideAt = 0;
const DWORD kSideFlashMs = 60;

// Crash dump support and config: %APPDATA%\Rc7_64bits (the only folder we create).
char g_dumpDir[MAX_PATH] = {};
std::string g_confUser; // saved login name from conf
std::string g_confPass; // saved login password from conf
typedef BOOL(WINAPI* MiniDumpWriteDumpFn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                         PMINIDUMP_EXCEPTION_INFORMATION,
                                         PMINIDUMP_USER_STREAM_INFORMATION,
                                         PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpWriteDumpFn g_miniDumpWriteDump = nullptr;
LONG g_dumpWritten = 0;

// Tab items (each string is "filetitle\0fullpath\0").
std::vector<std::string> g_tabItems;
bool g_tabRecreated = false;

// RobloxPlayerBeta.exe watcher (original thread LAB_0043a3c0 scans processes
// with CreateToolhelp32Snapshot/Process32First/Process32Next every 2.8 s).
bool g_robloxSeen = false;

const UINT_PTR kTimerHover = 1;
const UINT_PTR kTimerSide = 2;
const UINT_PTR kTimerRoblox = 3;
const UINT kMsgRecreateTab = WM_APP + 1;

// FUN_00448320: text colour of the built-in red theme (no Config.txt is read;
// the value only lives in memory and can be changed via Settings -> Font color).
COLORREF FontColor() {
    return g_lastColor;
}

// FUN_004465c0: class background pattern brush from the embedded MainUi.bmp
// (339x328) bitmap resource 130. Nothing is loaded from disk.
HBRUSH CreateMainBackgroundBrush() {
    HBITMAP bmp = LoadBitmapA(g_hInst, MAKEINTRESOURCEA(IDB_MAINUI));
    return CreatePatternBrush(bmp);
}

// FUN_00437f20: play the embedded wave resource (red theme sound) only.
void PlayThemeSound() {
    PlaySoundA((LPCSTR)MAKEINTRESOURCEA(IDW_SOUND), g_hInst,
               SND_RESOURCE | SND_ASYNC | SND_NODEFAULT);
}

// Creates the single folder this app owns: %APPDATA%\Rc7_64bits.
void InitDumpFolder() {
    char appData[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathA(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData))) {
        return;
    }
    _snprintf(g_dumpDir, sizeof(g_dumpDir), "%s\\Rc7_64bits", appData);
    g_dumpDir[sizeof(g_dumpDir) - 1] = '\0';
    CreateDirectoryA(g_dumpDir, nullptr);
}

std::string GetEditTextA(HWND edit) {
    if (!edit || !IsWindow(edit)) return std::string();
    int len = GetWindowTextLengthA(edit);
    if (len <= 0) return std::string();
    std::string s((size_t)len + 1, '\0');
    GetWindowTextA(edit, &s[0], len + 1);
    s.resize(strlen(s.c_str()));
    return s;
}

std::string ConfPath() {
    if (g_dumpDir[0] == '\0') return std::string();
    return std::string(g_dumpDir) + "\\conf";
}

// Reads %APPDATA%\Rc7_64bits\conf:
//   Username:<name>;
//   Password:<password>;
//   FontColor:<r>,<g>,<b>;
void LoadConf() {
    g_confUser.clear();
    g_confPass.clear();
    std::string path = ConfPath();
    if (path.empty()) return;

    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    char buf[8192] = {};
    DWORD got = 0;
    ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
    CloseHandle(h);
    buf[sizeof(buf) - 1] = '\0';
    std::string data(buf, got);

    size_t pos = 0;
    while (pos <= data.size()) {
        size_t end = data.find('\n', pos);
        if (end == std::string::npos) end = data.size();
        std::string line = data.substr(pos, end - pos);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        size_t start = 0;
        while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) ++start;
        line.erase(0, start);

        if (line.compare(0, 9, "Username:") == 0) {
            std::string v = line.substr(9);
            if (!v.empty() && v.back() == ';') v.pop_back();
            g_confUser = v;
        } else if (line.compare(0, 9, "Password:") == 0) {
            std::string v = line.substr(9);
            if (!v.empty() && v.back() == ';') v.pop_back();
            g_confPass = v;
        } else if (line.compare(0, 10, "FontColor:") == 0) {
            std::string v = line.substr(10);
            int r = 0, g = 0, b = 0;
            if (sscanf(v.c_str(), "%d,%d,%d", &r, &g, &b) == 3) {
                r = std::max(0, std::min(255, r));
                g = std::max(0, std::min(255, g));
                b = std::max(0, std::min(255, b));
                g_lastColor = RGB(r, g, b);
            }
        }
        if (end == data.size()) break;
        pos = end + 1;
    }
}

void SaveConf() {
    std::string path = ConfPath();
    if (path.empty()) return;
    char color[48] = {};
    _snprintf(color, sizeof(color), "%u,%u,%u", (unsigned)GetRValue(g_lastColor),
              (unsigned)GetGValue(g_lastColor), (unsigned)GetBValue(g_lastColor));
    color[sizeof(color) - 1] = '\0';

    std::string out = "Username:" + g_confUser + ";\r\n";
    out += "Password:" + g_confPass + ";\r\n";
    out += "FontColor:";
    out += color;
    out += ";\r\n";

    HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, out.data(), (DWORD)out.size(), &written, nullptr);
    CloseHandle(h);
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    if (InterlockedCompareExchange(&g_dumpWritten, 1, 0) == 0 && g_miniDumpWriteDump &&
        g_dumpDir[0] != '\0') {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char path[MAX_PATH] = {};
        _snprintf(path, sizeof(path), "%s\\Rc7_64bits_crash_%04u%02u%02u_%02u%02u%02u_%lu.dmp",
                  g_dumpDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                  (unsigned long)GetCurrentProcessId());
        path[sizeof(path) - 1] = '\0';
        HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info{};
            info.ThreadId = GetCurrentThreadId();
            info.ExceptionPointers = ep;
            info.ClientPointers = FALSE;
            g_miniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h, MiniDumpNormal,
                                &info, nullptr, nullptr);
            CloseHandle(h);
        }
        return EXCEPTION_EXECUTE_HANDLER;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void InstallCrashHandler() {
    InitDumpFolder();
    HMODULE dbg = LoadLibraryA("dbghelp.dll");
    if (dbg) {
        g_miniDumpWriteDump =
            (MiniDumpWriteDumpFn)GetProcAddress(dbg, "MiniDumpWriteDump");
    }
    SetUnhandledExceptionFilter(CrashFilter);
}

std::string ProductName() {
    char buf[256] = {};
    DWORD cb = sizeof(buf) - 1;
    HKEY key = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                      0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        RegQueryValueExA(key, "ProductName", nullptr, nullptr, (LPBYTE)buf, &cb);
        RegCloseKey(key);
    }
    return std::string(buf);
}

// ---------------------------------------------------------------------------
// Login window setup (FUN_00445b40 + FUN_00445cf0 + FUN_00446680 + FUN_004467c0)
// ---------------------------------------------------------------------------

void CreateLoginControls() {
    g_password = CreateWindowExA(0, "EDIT", nullptr, 0x500100a1, 0x4a, 0x8c, 0x9c, 0x18,
                                 g_hMain, nullptr, nullptr, nullptr);
    g_username = CreateWindowExA(0, "EDIT", nullptr, 0x50000081, 0x4a, 0x6e, 0x9c, 0x18,
                                 g_hMain, nullptr, nullptr, nullptr);
    g_editor = CreateWindowExA(0x20000, "Scintilla", nullptr, 0x40311044, 6, 0x1b, 0x11e, 0xd8,
                               g_hMain, nullptr, nullptr, nullptr);
    // Original style is 0x40200854, but its ES_LOWERCASE (0x10) bit forces
    // "Roblox was been detected" to lower case; 0x40200844 keeps the exact
    // requested casing of the detection message in the output box.
    g_output = CreateWindowExA(0x200, "EDIT", nullptr, 0x40200844, 6, 0x10e, 0x11f, 0x35,
                               g_hMain, nullptr, nullptr, nullptr);

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TAB_CLASSES;
    InitCommonControlsEx(&icc);

    g_tab = CreateWindowExA(0, "SysTabControl32", nullptr, 0x44002000, 6, 1, 0x120, 0x19,
                            g_hMain, (HMENU)IDC_TAB, nullptr, nullptr);

    g_fontOutput = CreateFontA(0x13, 7, 0, 0, 300, 0, 0, 0, 0, 0, 2, 2, 0x41, "");
    SendMessageA(g_output, WM_SETFONT, (WPARAM)g_fontOutput, 1);

    g_fontUsername = CreateFontA(0x14, 7, 0, 0, 700, 1, 0, 0, 0, 0, 0, 0, 1, "Verdana");
    SendMessageA(g_username, WM_SETFONT, (WPARAM)g_fontUsername, 1);

    // Edit margins. The password edit uses the ES_PASSWORD style (0x500100a1)
    // exactly like the original and keeps the default password glyph; sending
    // EM_SETPASSWORDCHAR with 0x25CF through the ANSI control truncates it to
    // 0xCF, which renders as a Cyrillic/square-looking glyph on CP1251 systems.
    SendMessageA(g_username, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0x30004);
    SendMessageA(g_password, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0x50005);

    // Restore saved login name / password from conf before the window is shown.
    if (!g_confUser.empty()) SetWindowTextA(g_username, g_confUser.c_str());
    if (!g_confPass.empty()) SetWindowTextA(g_password, g_confPass.c_str());

    EditorApplySettings(g_editor, g_wordWrap);
}

void CreateSideStatics() {
    g_save = CreateWindowExA(0, "STATIC", nullptr, 0x40000000, 0x130, 0x6b, 0x1e, 0x1e,
                             g_hMain, nullptr, nullptr, nullptr);
    g_wordwrap = CreateWindowExA(0, "STATIC", nullptr, 0x40000000, 0x130, 0x90, 0x1e, 0x1e,
                                 g_hMain, nullptr, nullptr, nullptr);
    g_auto = CreateWindowExA(0, "STATIC", nullptr, 0x40000000, 0x130, 0xb5, 0x1e, 0x1e,
                             g_hMain, nullptr, nullptr, nullptr);
    g_gdrive = CreateWindowExA(0, "STATIC", nullptr, 0x40000000, 0x130, 0xda, 0x1e, 0x1e,
                               g_hMain, nullptr, nullptr, nullptr);
    g_krystal = CreateWindowExA(0, "STATIC", nullptr, 0x40000000, 0x130, 0xff, 0x1e, 0x1e,
                                g_hMain, nullptr, nullptr, nullptr);
    g_wolfy = CreateWindowExA(0, "STATIC", nullptr, 0x40000000, 0x130, 0x124, 0x1e, 0x1e,
                              g_hMain, nullptr, nullptr, nullptr);
    g_hideSide = CreateWindowExA(0, "STATIC", nullptr, 0x50000000, 300, 0, 0x27, 0x148,
                                 g_hMain, nullptr, nullptr, nullptr);
}

void CreateButtons() {
    g_submit = CreateWindowExA(0, "BUTTON", nullptr, 0x5000000b, 0x66, 0xaa, 100, 0x17,
                               g_hMain, (HMENU)IDC_SUBMIT, nullptr, nullptr);
    g_execute = CreateWindowExA(0, "BUTTON", nullptr, 0x4000000b, 0x66, 0xf4, 0x5f, 0x19,
                                g_hMain, (HMENU)IDC_EXECUTE, nullptr, nullptr);
    g_open = CreateWindowExA(0, "BUTTON", nullptr, 0x4000000b, 6, 0xf4, 0x5f, 0x19,
                             g_hMain, (HMENU)IDC_OPEN, nullptr, nullptr);
    g_clear = CreateWindowExA(0, "BUTTON", nullptr, 0x4000000b, 0xc6, 0xf4, 0x5f, 0x19,
                              g_hMain, (HMENU)IDC_CLEAR, nullptr, nullptr);

    // Button fonts (DAT_0075c35c / DAT_0075c358 created by the original).
    g_fontButton = CreateFontA(17, 0, 0, 0, 700, 0, 0, 0, 0, 0, 0, 2, 0x30, "Lucida Sans");
    g_fontButton2 = CreateFontA(17, 0, 0, 0, 700, 0, 0, 0, 0, 2, 0, 0, 0x50, "Verdana");
}

// ---------------------------------------------------------------------------
// Menu (FUN_00449140)
// ---------------------------------------------------------------------------

void CreateMainMenu(HWND hwnd) {
    g_menuMain = CreateMenu();
    g_menuHelp = CreateMenu();
    g_menuSettings = CreateMenu();
    g_menuCommands = CreateMenu();
    CreatePopupMenu(); // unused popup created by the original
    HMENU maps = CreatePopupMenu();
    HMENU scripts = CreatePopupMenu();
    g_menuRc7 = CreatePopupMenu();

    AppendMenuA(g_menuSettings, 0, 6, "Font color");
    AppendMenuA(g_menuSettings, 0, 0x18, "Auto hook");

    AppendMenuA(g_menuCommands, MF_POPUP, (UINT_PTR)g_menuRc7, "Rc7");
    AppendMenuA(g_menuCommands, MF_POPUP, (UINT_PTR)scripts, "Scripts");
    AppendMenuA(g_menuCommands, MF_POPUP, (UINT_PTR)maps, "Maps");

    AppendMenuA(g_menuRc7, 0, 0x17, "Close Roblox");
    AppendMenuA(g_menuRc7, 0, 8, "Restart");

    AppendMenuA(maps, 0, 0x12, "Fenrier arena");
    AppendMenuA(maps, 0, 0x13, "Castle warfare");

    AppendMenuA(scripts, 0, 0x1c, "Aimbot/ESP");
    AppendMenuA(scripts, 0, 0x14, "Kohl's admin V2");
    AppendMenuA(scripts, 0, 0x15, "Person299's Admin Cmds");
    AppendMenuA(scripts, 0, 0x1a, "Phantom Speed/Jump");
    AppendMenuA(scripts, 0, 1, "Respawn Players");
    AppendMenuA(scripts, 0, 0x19, "Dex Explorer");
    AppendMenuA(scripts, 0, 0x10, "ForceField");
    AppendMenuA(scripts, 0, 0x1b, "Check FE");

    AppendMenuA(g_menuHelp, 0, 0xb, "RC7 Website");
    AppendMenuA(g_menuHelp, 0, 9, "Roblox Wiki");
    AppendMenuA(g_menuHelp, 0, 0xe, "Change log");
    AppendMenuA(g_menuHelp, 0, 0xf, "Environment");
    AppendMenuA(g_menuHelp, 0, 0xd, "Questions");
    AppendMenuA(g_menuHelp, 0, 5, "Forums");

    AppendMenuA(g_menuMain, MF_POPUP, (UINT_PTR)g_menuSettings, "Settings");
    AppendMenuA(g_menuMain, MF_POPUP, (UINT_PTR)g_menuCommands, "Commands");
    AppendMenuA(g_menuMain, MF_POPUP, (UINT_PTR)g_menuHelp, "Help");
    SetMenu(hwnd, g_menuMain);
}

// ---------------------------------------------------------------------------
// Tab recreation (WM_DRAWITEM with wParam == 0x20a -> FUN_00445ea0)
// ---------------------------------------------------------------------------

TCITEMA MakeTabItem(const std::string& stored) {
    TCITEMA item{};
    item.mask = TCIF_TEXT;
    item.pszText = const_cast<char*>(stored.c_str());
    return item;
}

void RecreateTab() {
    if (g_tabRecreated) return;
    g_tabRecreated = true;

    DestroyWindow(g_tab);
    g_tab = CreateWindowExA(0, "SysTabControl32", nullptr, 0x50000000, 6, 1, 0x11e, 0x19,
                            g_hMain, (HMENU)IDC_TAB, nullptr, nullptr);
    g_fontTab = CreateFontA(0x11, 7, 1, 0, 300, 0, 0, 0, 0, 0, 2, 2, 0x41, "Sans Serif");
    SendMessageA(g_tab, WM_SETFONT, (WPARAM)g_fontTab, 1);

    for (size_t i = 0; i < g_tabItems.size(); ++i) {
        TCITEMA item = MakeTabItem(g_tabItems[i]);
        SendMessageA(g_tab, TCM_INSERTITEMA, i, (LPARAM)&item);
    }
    SendMessageA(g_tab, TCM_SETCURSEL, 0, 0);
    SendMessageA(g_tab, TCM_SETCURFOCUS, 0, 0);
    ShowWindow(g_tab, SW_SHOW);
}

// ---------------------------------------------------------------------------
// Button owner draw (FUN_00447aa0 + FUN_00449fd0)
// ---------------------------------------------------------------------------

HBITMAP LoadThemeButtonBitmap(int resId) {
    return LoadBitmapA(g_hInst, MAKEINTRESOURCEA(resId));
}

void DrawOwnerButton(const DRAWITEMSTRUCT* dis) {
    UINT id = dis->CtlID;
    bool pressed = false, hover = false;
    int resIdle = 0, resClicked = 0, resHover = 0;

    if (id == IDC_SUBMIT) {
        pressed = g_pressSubmit;
        hover = g_hoverSubmit;
        resIdle = IDB_S_BUTTON_IDLE;       // 131
        resClicked = IDB_S_BUTTON_CLICKED; // 128
        resHover = IDB_S_BUTTON_HOVER;     // 127
    } else if (id == IDC_OPEN) {
        pressed = g_pressOpen;
        hover = g_hoverOpen;
        resIdle = IDB_BUTTON_IDLE;       // 138
        resClicked = IDB_BUTTON_CLICKED; // 137
        resHover = IDB_BUTTON_HOVER;     // 136
    } else if (id == IDC_EXECUTE) {
        pressed = g_pressExecute;
        hover = g_hoverExecute;
        resIdle = IDB_BUTTON_IDLE;
        resClicked = IDB_BUTTON_CLICKED;
        resHover = IDB_BUTTON_HOVER;
    } else if (id == IDC_CLEAR) {
        pressed = g_pressClear;
        hover = g_hoverClear;
        resIdle = IDB_BUTTON_IDLE;
        resClicked = IDB_BUTTON_CLICKED;
        resHover = IDB_BUTTON_HOVER;
    } else {
        return;
    }

    HBITMAP bmp = nullptr;
    if (pressed) bmp = LoadThemeButtonBitmap(resClicked);
    else if (hover) bmp = LoadThemeButtonBitmap(resHover);
    else bmp = LoadThemeButtonBitmap(resIdle);
    if (!bmp) return;

    HDC hdc = CreateCompatibleDC(dis->hDC);
    HGDIOBJ old = SelectObject(hdc, bmp);

    BITMAP bm{};
    GetObjectA(bmp, sizeof(bm), &bm);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, FontColor());
    HGDIOBJ oldFont = SelectObject(hdc, g_fontButton);

    if (id == IDC_EXECUTE) {
        TextOutA(hdc, 0x11, 2, "Execute", 7);
    } else if (id == IDC_OPEN) {
        TextOutA(hdc, 0x17, 2, "Open", 4);
    } else if (id == IDC_CLEAR) {
        TextOutA(hdc, 0x17, 2, "Clear", 5);
    } else if (id == IDC_SUBMIT) {
        TextOutA(hdc, 0x15, 3, "Submit", 6);
    }

    BitBlt(dis->hDC, dis->rcItem.left, dis->rcItem.top, bm.bmWidth, bm.bmHeight, hdc, 0, 0,
           SRCCOPY);

    SelectObject(hdc, oldFont);
    SelectObject(hdc, old);
    DeleteObject(bmp);
    DeleteDC(hdc);
}

// ---------------------------------------------------------------------------
// Open (FUN_004461e0) / Clear (FUN_00445c90)
// ---------------------------------------------------------------------------

void DoOpen() {
    if (g_openBusy) return;
    g_openBusy = true;

    char filePath[260] = {};
    char fileTitle[260] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn); // 0x58 on x86, native struct size on x64
    ofn.hwndOwner = g_hMain;
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = 260;
    ofn.lpstrFilter = "Lua Files (*.lua;*.txt)\0*.LUA;*.TXT\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFileTitle = fileTitle;
    ofn.nMaxFileTitle = 260;
    ofn.Flags = 0x802;
    ofn.lpstrInitialDir = nullptr;

    ShowWindow(g_hMain, SW_HIDE);
    BOOL ok = GetOpenFileNameA(&ofn);
    ShowWindow(g_hMain, SW_SHOW);

    if (ok && filePath[0] != '\0' && strlen(filePath) > 1) {
        HANDLE h = CreateFileA(filePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            std::string cap = "Unable to open file";
            MessageBoxA(g_hMain, filePath, cap.c_str(), MB_ICONERROR);
        } else {
            std::vector<char> data(1000000, 0);
            DWORD got = 0;
            ReadFile(h, data.data(), 999999, &got, nullptr);
            data[std::min<DWORD>(got, 999999)] = '\0';
            CloseHandle(h);

            if (g_editor) SendMessageA(g_editor, 0x885, 0, (LPARAM)data.data());

            if (g_tab) {
                std::string stored;
                stored.reserve(strlen(fileTitle) + strlen(filePath) + 2);
                stored += fileTitle;
                stored.push_back('\0');
                stored += filePath;
                stored.push_back('\0');

                g_tabItems.push_back(stored);
                int index = (int)SendMessageA(g_tab, TCM_GETITEMCOUNT, 0, 0);
                TCITEMA item = MakeTabItem(g_tabItems.back());
                SendMessageA(g_tab, TCM_INSERTITEMA, index, (LPARAM)&item);
                SendMessageA(g_tab, TCM_SETCURSEL, index, 0);
                SendMessageA(g_tab, TCM_SETCURFOCUS, index, 0);
            }
        }
    }

    g_openBusy = false;
}

void DoClear() {
    if (g_editor) {
        DestroyWindow(g_editor);
        g_editor = nullptr;
    }
    g_editor = CreateWindowExA(0x20000, "Scintilla", nullptr, 0x40311044, 6, 0x1b, 0x11e, 0xd8,
                               g_hMain, nullptr, nullptr, nullptr);
    EditorApplySettings(g_editor, g_wordWrap);
    ShowWindow(g_editor, SW_SHOW);
}

// ---------------------------------------------------------------------------
// Submit (FUN_004495d0 -> FUN_00445a90 + FUN_00449140 + FUN_00445bc0)
// ---------------------------------------------------------------------------

bool HasAtLeast1Char(HWND edit) {
    if (!edit || !IsWindow(edit)) return false;
    int len = GetWindowTextLengthA(edit);
    if (len < 1) return false;
    std::string s((size_t)len + 1, '\0');
    GetWindowTextA(edit, &s[0], len + 1);
    size_t first = 0, last = (size_t)len;
    while (first < last && (s[first] == ' ' || s[first] == '\t')) ++first;
    while (last > first && (s[last - 1] == ' ' || s[last - 1] == '\t')) --last;
    return last - first >= 1;
}

void DoSubmit() {
    if (g_inMain) return;

    // Both login fields must hold at least 1 non-space character. Empty fields
    // (including both fields left empty) report a login error in English.
    if (!HasAtLeast1Char(g_username) || !HasAtLeast1Char(g_password)) {
        MessageBoxA(g_hMain, "No such user exists.", "RC7 - Error", MB_OK | MB_ICONERROR);
        if (!HasAtLeast1Char(g_username) && g_username) SetFocus(g_username);
        else if (g_password) SetFocus(g_password);
        return;
    }

    // Remember the credentials that were entered in the login menu.
    g_confUser = GetEditTextA(g_username);
    g_confPass = GetEditTextA(g_password);
    SaveConf();

    g_inMain = true;

    int offset = 1;
    if (ProductName().rfind("Windows 10 ", 0) == 0) offset = 6;

    RECT desktop{};
    GetClientRect(GetDesktopWindow(), &desktop);
    int left = desktop.right - 0x163 + offset;
    int top = desktop.bottom / 2 - 0xbf;
    SetWindowPos(g_hMain, nullptr, left, top, 0x163, 0x17e, 0x40);

    if (g_hideSide) {
        DestroyWindow(g_hideSide);
        g_hideSide = nullptr;
    }

    ShowWindow(g_tab, SW_SHOW);
    ShowWindow(g_editor, SW_SHOW);
    ShowWindow(g_output, SW_SHOW);
    ShowWindow(g_execute, SW_SHOW);
    ShowWindow(g_open, SW_SHOW);
    ShowWindow(g_clear, SW_SHOW);

    if (g_submit) { DestroyWindow(g_submit); g_submit = nullptr; }
    if (g_username) { DestroyWindow(g_username); g_username = nullptr; }
    if (g_password) { DestroyWindow(g_password); g_password = nullptr; }

    CreateMainMenu(g_hMain);
    InvalidateRect(g_hMain, nullptr, TRUE);
}

// ---------------------------------------------------------------------------
// Side statics (FUN_00448c40 behaviour) and Save (FUN_00445f40)
// ---------------------------------------------------------------------------

bool CursorInside(HWND wnd, POINT clientPt) {
    // Side statics are created without WS_VISIBLE (style 0x40000000) and are only
    // flashed by the original on click; hit-testing must not require visibility.
    if (!wnd || !IsWindow(wnd)) return false;
    RECT r{};
    GetWindowRect(wnd, &r);
    MapWindowPoints(HWND_DESKTOP, g_hMain, (LPPOINT)&r, 2);
    return clientPt.x > r.left && clientPt.x < r.right && clientPt.y > r.top &&
           clientPt.y < r.bottom;
}

// Shows the clicked-state bitmap of a side static immediately (the original
// polls from a worker thread so the UI thread can paint; here the UI thread
// paints the static synchronously before the timer returns).
void ShowSidePress(HWND wnd) {
    if (!wnd || !IsWindow(wnd)) return;
    if (g_pressedSide && g_pressedSide != wnd && IsWindow(g_pressedSide)) {
        ShowWindow(g_pressedSide, SW_HIDE);
    }
    g_pressedSide = wnd;
    g_pressedSideAt = GetTickCount();
    ShowWindow(wnd, SW_SHOW);
    RedrawWindow(wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
}

void UpdateSidePress() {
    if (!g_pressedSide) return;
    if (!IsWindow(g_pressedSide)) {
        g_pressedSide = nullptr;
        return;
    }
    bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    DWORD elapsed = GetTickCount() - g_pressedSideAt;
    if (!down && elapsed >= kSideFlashMs) {
        ShowWindow(g_pressedSide, SW_HIDE);
        g_pressedSide = nullptr;
    }
}

bool EndsWithNoCase(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    size_t off = s.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (tolower((unsigned char)s[off + i]) != tolower((unsigned char)suffix[i])) return false;
    }
    return true;
}

void SaveScript(int msgResult) {
    char file[260] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hMain;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 260;
    ofn.lpstrFilter = "Lua Files (*.lua;*.txt)\0*.LUA;*.TXT\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = 0x802;
    ofn.lpstrInitialDir = nullptr;
    (void)msgResult;

    ShowWindow(g_hMain, SW_HIDE);
    BOOL ok = GetSaveFileNameA(&ofn);
    ShowWindow(g_hMain, SW_SHOW);
    if (!ok || file[0] == '\0' || strlen(file) <= 1) return;

    std::string path = file;
    if (!EndsWithNoCase(path, ".lua") && !EndsWithNoCase(path, ".txt")) {
        path += ".lua";
    }

    std::string text;
    if (g_editor) {
        LRESULT len = SendMessageA(g_editor, 0x886, 0, 0); // not reliable for size
        (void)len;
        // Obtain editor text via WM_GETTEXT (returns CRLF text).
        int n = (int)SendMessageA(g_editor, WM_GETTEXTLENGTH, 0, 0);
        text.resize((size_t)n + 1, 0);
        if (n > 0) SendMessageA(g_editor, WM_GETTEXT, (WPARAM)n + 1, (LPARAM)&text[0]);
        text.resize(strlen(text.c_str()));
    }

    HANDLE h = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        MessageBoxA(g_hMain, path.c_str(), "Unable to save file", MB_ICONERROR);
    } else {
        DWORD written = 0;
        WriteFile(h, text.data(), (DWORD)text.size(), &written, nullptr);
        CloseHandle(h);
    }
}

void ToggleWordWrap() {
    g_wordWrap = !g_wordWrap;
    if (g_wordWrap) {
        CheckMenuItem(g_menuSettings, 7, MF_CHECKED);
        if (g_editor) SendMessageA(g_editor, 0x8dc, 1, 0);
    } else {
        CheckMenuItem(g_menuSettings, 7, 0);
        if (g_editor) SendMessageA(g_editor, 0x8dc, 0, 0);
    }
}

void HandleSideClick(POINT pt) {
    if (CursorInside(g_save, pt)) {
        ShowSidePress(g_save);
        int r = MessageBoxA(g_hMain, "Save to Autorun directory?", "Save script",
                            MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r != IDCANCEL) SaveScript(r);
        return;
    }
    if (CursorInside(g_auto, pt)) {
        if (g_wolfyOn) PlayThemeSound();
        ShowSidePress(g_auto);
        return;
    }
    if (CursorInside(g_gdrive, pt)) {
        if (g_wolfyOn) PlayThemeSound();
        ShowSidePress(g_gdrive);
        ShellExecuteA(nullptr, "open", "https://goo.gl/C0aoBm", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (CursorInside(g_krystal, pt)) {
        if (g_wolfyOn) PlayThemeSound();
        ShowSidePress(g_krystal);
        return;
    }
    if (CursorInside(g_wolfy, pt)) {
        if (g_wolfyOn) PlayThemeSound();
        g_wolfyOn = !g_wolfyOn;
        ShowSidePress(g_wolfy);
        return;
    }
    if (CursorInside(g_wordwrap, pt)) {
        if (g_wolfyOn) PlayThemeSound();
        ShowSidePress(g_wordwrap);
        ToggleWordWrap();
        return;
    }
}

void PollButtons() {
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(g_hMain, &pt);
    bool down = (GetKeyState(VK_LBUTTON) & 0x8000) != 0;

    struct BtnState {
        HWND wnd;
        bool* hover;
        bool* press;
    };
    BtnState btns[] = {
        { g_submit, &g_hoverSubmit, &g_pressSubmit },
        { g_execute, &g_hoverExecute, &g_pressExecute },
        { g_open, &g_hoverOpen, &g_pressOpen },
        { g_clear, &g_hoverClear, &g_pressClear },
    };
    for (auto& b : btns) {
        if (!b.wnd || !IsWindow(b.wnd)) continue;
        bool visible = IsWindowVisible(b.wnd) != FALSE;
        RECT r{};
        GetWindowRect(b.wnd, &r);
        MapWindowPoints(HWND_DESKTOP, g_hMain, (LPPOINT)&r, 2);
        bool inside = visible && pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom;
        bool newHover = inside && (GetForegroundWindow() == g_hMain);
        bool newPress = newHover && down;
        if (newHover != *b.hover || newPress != *b.press) {
            *b.hover = newHover;
            *b.press = newPress;
            InvalidateRect(b.wnd, nullptr, FALSE);
        }
    }
}

// ---------------------------------------------------------------------------
// RobloxPlayerBeta.exe detection (output box)
// ---------------------------------------------------------------------------

void AppendOutputLine(const char* line) {
    if (!g_output || !IsWindow(g_output)) return;
    std::string text;
    if (g_output) {
        int len = GetWindowTextLengthA(g_output);
        if (len > 0) {
            text.resize((size_t)len + 1, '\0');
            GetWindowTextA(g_output, &text[0], len + 1);
            text.resize(strlen(text.c_str()));
            text += "\r\n";
        }
    }
    text += line;
    SetWindowTextA(g_output, text.c_str());
}

void PollRobloxProcess() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    bool found = false;
    // ANSI names in tlhelp32.h are PROCESSENTRY32/Process32First/Process32Next
    // (no A suffix, matching the original x86 binary's imports).
    PROCESSENTRY32 pe{};
    pe.dwSize = sizeof(pe);
    if (Process32First(snap, &pe)) {
        do {
            if (_stricmp(pe.szExeFile, "RobloxPlayerBeta.exe") == 0) {
                found = true;
                break;
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);

    if (found && !g_robloxSeen) {
        g_robloxSeen = true;
        AppendOutputLine("Roblox was been detected");
    } else if (!found) {
        g_robloxSeen = false;
    }
}

// Commands -> Rc7 -> Close Roblox (original FUN_0043aa30 terminates the Roblox
// process and reports "Process terminated." / "Error: Roblox not found").
void CloseRoblox() {
    bool terminated = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32 pe{};
        pe.dwSize = sizeof(pe);
        if (Process32First(snap, &pe)) {
            do {
                if (_stricmp(pe.szExeFile, "RobloxPlayerBeta.exe") == 0) {
                    HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                    if (hp) {
                        if (TerminateProcess(hp, 0)) terminated = true;
                        CloseHandle(hp);
                    }
                }
            } while (Process32Next(snap, &pe));
        }
        CloseHandle(snap);
    }
    if (terminated) {
        MessageBoxA(g_hMain, "Process terminated.", "RC7", MB_OK);
    } else {
        MessageBoxA(g_hMain, "Error: Roblox not found", "RC7", MB_OK);
    }
}

// ---------------------------------------------------------------------------
// Edit colours (FUN_00448960, FUN_00448a00, FUN_00448a30)
// ---------------------------------------------------------------------------

HBRUSH PatternBrushFromResource(int resId) {
    struct Entry {
        int id;
        HBRUSH brush;
    };
    static Entry cache[16] = {};
    static int count = 0;
    for (int i = 0; i < count; ++i) {
        if (cache[i].id == resId) return cache[i].brush;
    }
    HBITMAP bmp = LoadBitmapA(g_hInst, MAKEINTRESOURCEA(resId));
    if (!bmp) return nullptr;
    HBRUSH brush = CreatePatternBrush(bmp);
    if (brush && count < 16) {
        cache[count].id = resId;
        cache[count].brush = brush;
        ++count;
    }
    return brush;
}

LRESULT OnCtlColorEdit(HDC hdc, HWND child) {
    if (child == g_username || child == g_password) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, FontColor());
        HBRUSH brush = PatternBrushFromResource(IDB_TEXTBOX);
        return (LRESULT)(brush ? brush : GetStockObject(WHITE_BRUSH));
    }
    return 0;
}

LRESULT OnCtlColorStatic(HDC hdc, HWND child) {
    if (child == g_output) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, 0xff);
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    struct Map {
        HWND wnd;
        int res;
    };
    Map maps[] = {
        { g_save, IDB_SAVE_IN },
        { g_hideSide, IDB_HIDE_SIDE },
        { g_wordwrap, IDB_WORDWRAP_IN },
        { g_auto, IDB_AUTO_IN },
        { g_gdrive, IDB_GOOGLE_DRIVE_IN },
        { g_krystal, IDB_KRYSTAL_IN },
        { g_wolfy, IDB_WOFLY_IN },
    };
    for (auto& m : maps) {
        if (m.wnd == child) {
            SetBkMode(hdc, TRANSPARENT);
            HBRUSH brush = PatternBrushFromResource(m.res);
            return (LRESULT)(brush ? brush : GetStockObject(BLACK_BRUSH));
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Menu commands (FUN_004468e0 WM_COMMAND switch)
// ---------------------------------------------------------------------------

void OnFontColorMenu(HWND hwnd) {
    CHOOSECOLORA cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = hwnd;
    cc.rgbResult = g_lastColor;
    cc.lpCustColors = g_customColors;
    cc.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (ChooseColorA(&cc)) {
        // Colour is stored in %APPDATA%\Rc7_64bits\conf together with credentials.
        g_lastColor = cc.rgbResult;
        SaveConf();
        InvalidateRect(g_submit, nullptr, FALSE);
        InvalidateRect(g_execute, nullptr, FALSE);
        InvalidateRect(g_open, nullptr, FALSE);
        InvalidateRect(g_clear, nullptr, FALSE);
        if (g_username) InvalidateRect(g_username, nullptr, TRUE);
        if (g_password) InvalidateRect(g_password, nullptr, TRUE);
    }
}

// Lua sources used by Commands -> Scripts and Commands -> Maps in the original
// RC7 (embedded .rdata strings, byte-for-byte). Instead of injecting them into
// Roblox, clicking a menu item inserts the source into the code editor.
struct MenuScript {
    UINT id;
    const char* source;
};

const MenuScript kMenuScripts[] = {
    // Scripts
    { 0x1c, R"RC7(loadstring(game:GetObjects("rbxassetid://686963725")[1].Source)())RC7" }, // Aimbot/ESP
    { 0x14, R"RC7(loadstring(game:GetObjects("rbxassetid://666315102")[1].Source)())RC7" }, // Kohl's admin V2
    { 0x15, R"RC7(loadstring(game:GetObjects("rbxassetid://666331081")[1].Source)())RC7" }, // Person299's Admin Cmds
    { 0x1a, R"RC7(local mt = getrawmetatable(game) fullaccess(mt) local oldmt = mt.__index mt.__index = function(t,k) if not (IsLevel7()) then if (k=="WalkSpeed") or (k=="JumpPower") then local char = nil local err = pcall(function() char = oldmt(t,"ClassName") end) if (char=="Humanoid") then if (k=="WalkSpeed") then return 16 end if (k=="JumpPower") then return 50 end end end end return oldmt(t,k) end local oldmt2 = mt.__newindex mt.__newindex = function(t,k,v) if not (IsLevel7()) then if (k=="WalkSpeed") or (k=="JumpPower") then local char = nil local err = pcall(function() char = oldmt(t,"ClassName") end) if (char=="Humanoid") then if (k=="WalkSpeed") then return 16 end if (k=="JumpPower") then return 50 end end end end return oldmt2(t,k,v) end while wait() do pcall(function() game.Players.LocalPlayer.Character.Humanoid.WalkSpeed = 35 workspace.Gravity = 59 end) end)RC7" }, // Phantom Speed/Jump
    { 1,    R"RC7(local player = {} for i,v in pairs(game.Players:children()) do player[i] = v end for i = 1,#player do local ack2 = Instance.new("Model") ack2.Parent = game.Workspace local ack4 = Instance.new("Part") ack4.Transparency = 1 ack4.CanCollide = false ack4.Anchored = true ack4.Name = "Torso" ack4.Position = Vector3.new(10000,10000,10000) ack4.Parent = ack2 local ack3 = Instance.new("Humanoid") ack3.Torso = ack4 ack3.Parent = ack2 player[i].Character = ack2 end)RC7" }, // Respawn Players
    { 0x19, R"RC7(loadstring(game:GetObjects("rbxassetid://666309528")[1].Source)())RC7" }, // Dex Explorer
    { 0x10, R"RC7(pcall(function() Instance.new("ForceField",game.Players.LocalPlayer.Character) end))RC7" }, // ForceField
    { 0x1b, R"RC7(_G.Rc7Notification = function(a,b,c) game:GetService("CoreGui"):WaitForChild("RobloxGui").SendNotification:Fire(a, b, "rbxassetid://331959655", c) end local fe = game.Workspace.FilteringEnabled if fe == false then _G.Rc7Notification("Filtering","Fltering is disabled!",5) else _G.Rc7Notification("Filtering","Fltering is enabled...",5) end)RC7" }, // Check FE
    // Maps
    { 0x12, R"RC7(loadstring(game:GetObjects("rbxassetid://666341387")[1].Source)())RC7" }, // Fenrier arena
    { 0x13, R"RC7(wait(1) local baseurl="http://www.roblox.com/asset/?id=%d" game:Load(baseurl:format(434638)))RC7" }, // Castle warfare
};

bool InsertMenuScript(UINT id) {
    for (const auto& entry : kMenuScripts) {
        if (entry.id != id) continue;
        if (g_editor && IsWindow(g_editor)) {
            SendMessageA(g_editor, 0x885, 0, (LPARAM)entry.source); // SCI_SETTEXT
            SetFocus(g_editor);
        }
        return true;
    }
    return false;
}

void HandleMenuCommand(HWND hwnd, UINT id) {
    if (InsertMenuScript(id)) return;
    switch (id) {
    case 5:
        ShellExecuteA(nullptr, "open", "http://rc7forums.pcriot.com", nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    case 6:
        OnFontColorMenu(hwnd);
        break;
    case 7:
        ToggleWordWrap();
        break;
    case 8: {
        char path[512] = {};
        GetModuleFileNameA(nullptr, path, 512);
        ShellExecuteA(nullptr, "open", path, nullptr, nullptr, SW_SHOW);
        ExitProcess(0);
        break;
    }
    case 0x17:
        CloseRoblox();
        break;
    case 9:
        ShellExecuteA(nullptr, "open", "http://wiki.roblox.com/?title=Scripting", nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    case 0xb:
        ShellExecuteA(nullptr, "open", "https://crunchman.info/", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case 0xd:
        ShellExecuteA(nullptr, "open", "https://crunchman.info/faq.html", nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    case 0xe:
        ShellExecuteA(nullptr, "open", "https://crunchman.info/changelog.html", nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    case 0xf:
        ShellExecuteA(nullptr, "open", "https://crunchman.info/api.html", nullptr, nullptr,
                      SW_SHOWNORMAL);
        break;
    case 0x18:
        g_autoHook = !g_autoHook;
        if (g_autoHook) {
            MessageBoxA(g_hMain,
                        "Auto hook results in frequent crashes.\nIt is recommended you leave this option off.",
                        "RC7 - Warning", MB_ICONWARNING);
            CheckMenuItem(g_menuSettings, 0x18, MF_CHECKED);
        } else {
            CheckMenuItem(g_menuSettings, 0x18, 0);
        }
        break;
    default:
        // Unknown/unimplemented menu commands are intentionally inert.
        break;
    }
}

// ---------------------------------------------------------------------------
// Main window procedure (WndProc @ 0x43f080 / FUN_004468e0)
// ---------------------------------------------------------------------------

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    if (msg == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_DRAWITEM) {
        if (wParam == IDC_TAB) {
            if (!g_tabRecreated) PostMessageA(g_hMain, kMsgRecreateTab, 0, 0);
            return 0;
        }
        const DRAWITEMSTRUCT* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (dis) DrawOwnerButton(dis);
        return TRUE;
    }
    if (msg == WM_CTLCOLOREDIT) {
        return OnCtlColorEdit((HDC)wParam, (HWND)lParam);
    }
    if (msg == WM_CTLCOLORSTATIC) {
        return OnCtlColorStatic((HDC)wParam, (HWND)lParam);
    }
    if (msg == WM_COMMAND) {
        UINT id = LOWORD(wParam);
        HWND ctl = (HWND)lParam;
        if (ctl) {
            if (HIWORD(wParam) == BN_CLICKED) {
                if (id == IDC_SUBMIT && ctl == g_submit) DoSubmit();
                else if (id == IDC_OPEN && ctl == g_open) DoOpen();
                else if (id == IDC_CLEAR && ctl == g_clear) DoClear();
            }
            return 0;
        }
        HandleMenuCommand(hwnd, id);
        return 0;
    }
    if (msg == WM_NOTIFY) {
        NMHDR* nm = reinterpret_cast<NMHDR*>(lParam);
        if (nm && nm->hwndFrom == g_tab && nm->code == TCN_SELCHANGE) {
            int sel = (int)SendMessageA(g_tab, TCM_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)g_tabItems.size()) {
                const std::string& stored = g_tabItems[sel];
                const char* fullpath = stored.c_str() + strlen(stored.c_str()) + 1;
                HANDLE h = CreateFileA(fullpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (h == INVALID_HANDLE_VALUE) {
                    MessageBoxA(hwnd, fullpath, "Unable to open file", MB_ICONERROR);
                } else {
                    std::vector<char> data(1000000, 0);
                    DWORD got = 0;
                    ReadFile(h, data.data(), 999999, &got, nullptr);
                    data[std::min<DWORD>(got, 999999)] = '\0';
                    CloseHandle(h);
                    if (g_editor) SendMessageA(g_editor, 0x885, 0, (LPARAM)data.data());
                }
            }
        }
        return 0;
    }
    if (msg == kMsgRecreateTab) {
        RecreateTab();
        return 0;
    }
    if (msg == WM_TIMER) {
        if (wParam == kTimerHover) {
            PollButtons();
            return 0;
        }
        if (wParam == kTimerRoblox) {
            PollRobloxProcess();
            return 0;
        }
        if (wParam == kTimerSide) {
            bool shouldPoll = g_inMain && GetForegroundWindow() == g_hMain;
            bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            bool downEdge = shouldPoll && down && !g_mouseWasDown;
            // Latch before calling the handler: modal dialogs (Save) keep
            // dispatching this timer and must not re-enter the click handler.
            g_mouseWasDown = down;
            if (downEdge) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(g_hMain, &pt);
                HandleSideClick(pt);
            }
            UpdateSidePress();
            return 0;
        }
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    g_hInst = hInstance ? hInstance : GetModuleHandleA(nullptr);
    InstallCrashHandler();
    LoadConf(); // restore saved login name/password and font colour

    RegisterScintillaClass(g_hInst);

    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc); // 0x30
    wc.style = 3;           // CS_VREDRAW | CS_HREDRAW
    wc.lpfnWndProc = MainWndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = g_hInst;
    wc.hIcon = (HICON)LoadImageA(g_hInst, MAKEINTRESOURCEA(IDI_APP), IMAGE_ICON, 32, 32, 0);
    wc.hCursor = LoadCursorA(nullptr, MAKEINTRESOURCEA(0x7f00)); // IDC_ARROW
    wc.hbrBackground = CreateMainBackgroundBrush();
    wc.lpszMenuName = nullptr;
    wc.lpszClassName = "WndProc";
    wc.hIconSm = nullptr;
    if (!RegisterClassExA(&wc)) {
        MessageBoxA(nullptr, "Failed to register window class", "RC7 - Error", MB_ICONERROR);
        return 1;
    }

    g_hMain = CreateWindowExA(8, "WndProc", "", 0x000a0000, CW_USEDEFAULT, CW_USEDEFAULT,
                              CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, g_hInst, nullptr);
    if (!g_hMain) {
        MessageBoxA(nullptr, "Failed to create window", "RC7 - Error", MB_ICONERROR);
        return -1;
    }

    // FUN_00445b40: position login window at center of desktop (logical coords).
    RECT desktop{};
    GetClientRect(GetDesktopWindow(), &desktop);
    SetWindowPos(g_hMain, nullptr, desktop.right / 2 - 0xb1, desktop.bottom / 2 - 0xb7, 0x163,
                 0x16f, 0x40);

    CreateLoginControls();
    CreateSideStatics();
    CreateButtons();

    PlayThemeSound();

    SetTimer(g_hMain, kTimerHover, 30, nullptr);
    SetTimer(g_hMain, kTimerSide, 15, nullptr);
    SetTimer(g_hMain, kTimerRoblox, 500, nullptr);
    PollRobloxProcess(); // detect a process that is already running at startup

    MSG msg{};
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return (int)msg.wParam;
}
