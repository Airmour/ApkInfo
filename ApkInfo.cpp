// ApkInfo.cpp - APK Messenger style single-APK info card (x64, Win32, no third-party libs)
#include "ApkCore.h"
#include "resource.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

static const wchar_t* CLSID_STR = L"{7A9E1F62-3C4B-4D8A-9E11-5F2C8B0A6D34}";
static const wchar_t* PROGID = L"ApkInfo.File";

static const wchar_t* WND_MAIN = L"ApkInfoCard";
static const wchar_t* WND_MENU = L"ApkInfoMenu";
static const wchar_t* WND_COMBO = L"ApkInfoCombo";
static const wchar_t* WND_DLG = L"ApkInfoDlg";
static const wchar_t* WND_SHADOW = L"ApkInfoShadow";

// Content logical size @96 DPI (client area of the frameless card).
static const int CARD_W = 479;
static const int CARD_H = 197;

enum HitArea {
    HIT_NONE = 0,
    HIT_TITLE_MENU,
    HIT_TITLE_MIN,
    HIT_TITLE_CLOSE,
    HIT_COMBO,
    HIT_COPY0,
    HIT_COPY1,
    HIT_COPY2,
    HIT_COPY3,
    HIT_COPY4,
    HIT_TB_FLOPPY,
    HIT_TB_BOX,
    HIT_TB_MAG,
    HIT_TB_CLOCK,
    HIT_TB_DOC,
    HIT_TB_PENCIL,
    HIT_TB_STAR,
    HIT_TB_PLUS,
};

enum CommandId {
    CMD_OPTIONS = 1,
    CMD_HOME,
    CMD_ABOUT,
    CMD_RENAME,
    CMD_SAVE_CUSTOM,
    CMD_SAVE_APPNAME,
    CMD_SAVE_PKGNAME,
    CMD_SAVE_ORIG,
    CMD_TOOL_EXTRACT,
    CMD_TOOL_BATCH,
    CMD_TOOL_AAPT,
    CMD_TOOL_KEYTOOL,
    CMD_SEARCH_FIRST,
};

struct BmpRes {
    HBITMAP bm = nullptr;
    int w = 0, h = 0;
};

struct Settings {
    std::wstring jdkDir;
    std::wstring lang;
    std::wstring defaultName;
    bool relation = false;
    bool openApk = true;
};

struct PermInfo {
    std::wstring cn;
    std::wstring comment;
};

struct AppState {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    unsigned dpi = 96;
    std::wstring exeDir, dataDir, iniPath, permPath, soPath;
    Settings cfg;
    HFONT fontMain = nullptr;
    HFONT fontBold = nullptr;
    HFONT fontTableEn = nullptr;
    HICON hIconApp = nullptr;
    HICON hIconBig = nullptr;
    HICON hIconSmall = nullptr;
    HWND shadow = nullptr;
    int shadowMargin = 0;

    BmpRes bmPhone, bmFloppy, bmBox, bmMagnifier, bmClock, bmDoc, bmPencil, bmStar, bmPlus, bmCopy;

    // loaded APK state
    apkcore::ApkInfo info;
    bool loaded = false;
    bool loading = false;
    int loadGen = 0;
    std::wstring currentPath;
    HBITMAP iconBmp = nullptr;
    int iconW = 0, iconH = 0;
    std::vector<std::wstring> comboItems;
    int comboIdx = 0;
    std::wstring labelShown;
    std::wstring hardeningText;
    std::wstring status = L"等待读取中";
    int hover = HIT_NONE;
    int pressHit = HIT_NONE;

    // data files
    std::wstring permText, soText;
    std::vector<std::pair<std::wstring, PermInfo>> permList;
    int permCount = 0;
    int soCount = 0;
};

static AppState g;

static int S(int v) { return MulDiv(v, (int)g.dpi, 96); }

static int ScaleDpi(int v, unsigned dpi) { return MulDiv(v, (int)dpi, 96); }

// ---------- forward declarations ----------
static void LoadFile(const std::wstring& path);
static void HandleCommand(int id);
static void ShowMessageDialog(HWND owner, const std::wstring& title, const std::wstring& body,
                              int w = 300, int h = 140);
static void InvalidateMain();
static void RefreshDataFiles();
static bool RegisterAssociation(bool on);
static std::wstring FormatSaveName(const std::wstring& tpl);

// ---------- basic drawing helpers ----------
static void FillRectColor(HDC dc, int x, int y, int w, int h, COLORREF c) {
    RECT r{ x, y, x + w, y + h };
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static void FrameRectColor(HDC dc, int x, int y, int w, int h, COLORREF c, int t = 1) {
    if (t < 1) t = 1;
    FillRectColor(dc, x, y, w, t, c);
    FillRectColor(dc, x, y + h - t, w, t, c);
    FillRectColor(dc, x, y, t, h, c);
    FillRectColor(dc, x + w - t, y, t, h, c);
}

static void FillRoundRectColor(HDC dc, int x, int y, int w, int h, COLORREF fill, COLORREF border,
                               int radius, int penW) {
    if (w <= 0 || h <= 0) return;
    HBRUSH br = CreateSolidBrush(fill);
    int pw = std::max(1, penW);
    HPEN pen = CreatePen(PS_SOLID, pw, border);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pen);
    int sh = pw / 2;
    int tail = (pw > 1) ? (pw - 1) / 2 : 0;
    RoundRect(dc, x + sh, y + sh, x + w - tail, y + h - tail, radius * 2, radius * 2);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(br);
}

static void DrawPill(HDC dc, int x, int y, int w, int h, int pw) {
    if (w <= 0 || h <= 0) return;
    int r = std::min(std::min(w, h) / 2, 2 * pw);
    FillRoundRectColor(dc, x, y, w, h, RGB(204, 204, 204), RGB(204, 204, 204), r, pw);
}

// White rounded box with a 1px RGB(171,189,198) border and the subtle inner top/side shading
// used by the original card-style edit frames and text boxes.
static void DrawCardBox(HDC dc, int x, int y, int w, int h, int radius, int dpi) {
    auto DS = [&](int v) { return ScaleDpi(v, (unsigned)dpi); };
    int u = std::max(1, DS(1));
    HBRUSH br = CreateSolidBrush(RGB(255, 255, 255));
    HPEN pen = CreatePen(PS_SOLID, u, RGB(171, 189, 198));
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pen);
    int sh = u / 2;
    int tail = (u > 1) ? (u - 1) / 2 : 0;
    RoundRect(dc, x + sh, y + sh, x + w - tail, y + h - tail, radius * 2, radius * 2);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(br);
    FillRectColor(dc, x + DS(3), y + u, w - DS(6), u, RGB(232, 235, 236));
    FillRectColor(dc, x + DS(2), y + 2 * u, w - DS(4), u, RGB(247, 248, 249));
    FillRectColor(dc, x + u, y + DS(3), u, h - DS(6), RGB(247, 248, 249));
    FillRectColor(dc, x + w - 2 * u, y + DS(3), u, h - DS(6), RGB(247, 248, 249));
}

static void DrawLine(HDC dc, int x1, int y1, int x2, int y2, COLORREF c, int width) {
    HPEN pen = CreatePen(PS_SOLID, std::max(1, width), c);
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void DrawTextRect(HDC dc, HFONT font, COLORREF color, const std::wstring& s, RECT rc, UINT flags) {
    HGDIOBJ of = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, s.c_str(), (int)s.size(), &rc, flags | DT_NOPREFIX);
    SelectObject(dc, of);
}

static void DrawTextRectC(HDC dc, HFONT font, COLORREF color, const wchar_t* s, RECT rc, UINT flags) {
    HGDIOBJ of = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, s, -1, &rc, flags | DT_NOPREFIX);
    SelectObject(dc, of);
}

static void DrawTriangle(HDC dc, int x1, int y1, int x2, int y2, int x3, int y3, COLORREF c) {
    POINT pts[3] = { { x1, y1 }, { x2, y2 }, { x3, y3 } };
    HBRUSH br = CreateSolidBrush(c);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
    Polygon(dc, pts, 3);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(br);
}

static void DrawBmp(HDC dc, const BmpRes& b, int x, int y, int w, int h) {
    if (!b.bm) return;
    HDC src = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(src, b.bm);
    if (w == b.w && h == b.h) {
        BitBlt(dc, x, y, w, h, src, 0, 0, SRCCOPY);
    } else {
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchBlt(dc, x, y, w, h, src, 0, 0, b.w, b.h, SRCCOPY);
    }
    SelectObject(src, old);
    DeleteDC(src);
}

static BmpRes LoadBitmapRes(int id) {
    BmpRes r;
    HBITMAP bm = (HBITMAP)LoadImageW(g.hInst, MAKEINTRESOURCEW(id), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
    if (bm) {
        BITMAP b{};
        if (GetObjectW(bm, sizeof(b), &b)) {
            r.bm = bm;
            r.w = b.bmWidth;
            r.h = b.bmHeight;
        } else {
            DeleteObject(bm);
        }
    }
    return r;
}

static void LoadBitmaps() {
    g.bmPhone = LoadBitmapRes(IDB_PHONE);
    g.bmFloppy = LoadBitmapRes(IDB_FLOPPY);
    g.bmBox = LoadBitmapRes(IDB_BOX);
    g.bmMagnifier = LoadBitmapRes(IDB_MAGNIFIER);
    g.bmClock = LoadBitmapRes(IDB_CLOCK);
    g.bmDoc = LoadBitmapRes(IDB_DOC);
    g.bmPencil = LoadBitmapRes(IDB_PENCIL);
    g.bmStar = LoadBitmapRes(IDB_STAR);
    g.bmPlus = LoadBitmapRes(IDB_PLUS);
    g.bmCopy = LoadBitmapRes(IDB_COPY);
}

// ---------- small helpers ----------
static bool FileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring BaseName(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}

static std::wstring DirOf(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? L"" : p.substr(0, i);
}

static std::wstring TrimW(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned)s[a] <= 0x20) a++;
    while (b > a && (unsigned)s[b - 1] <= 0x20) b--;
    return s.substr(a, b - a);
}

static std::wstring LowerW(std::wstring s) {
    for (auto& ch : s) ch = (wchar_t)towlower(ch);
    return s;
}

static void CopyClipboard(HWND h, const std::wstring& s) {
    if (!OpenClipboard(h)) return;
    EmptyClipboard();
    HGLOBAL gm = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    if (gm) {
        wchar_t* d = (wchar_t*)GlobalLock(gm);
        if (d) {
            memcpy(d, s.c_str(), (s.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(gm);
            SetClipboardData(CF_UNICODETEXT, gm);
        } else {
            GlobalFree(gm);
        }
    }
    CloseClipboard();
}

static void OpenUrl(const std::wstring& url) {
    ShellExecuteW(g.hwnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

static bool PickFolder(HWND owner, const wchar_t* title, std::wstring& out) {
    wchar_t disp[MAX_PATH] = {};
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.pszDisplayName = disp;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    wchar_t path[MAX_PATH] = {};
    bool ok = SHGetPathFromIDListW(pidl, path) != FALSE;
    CoTaskMemFree(pidl);
    if (ok) out = path;
    return ok;
}

static std::wstring UrlEncode(const std::wstring& s) {
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::wstring out;
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return out;
    std::string u8((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &u8[0], n, nullptr, nullptr);
    for (unsigned char c : u8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((wchar_t)c);
        } else {
            out.push_back(L'%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

static std::wstring SanitizeFile(const std::wstring& s) {
    static const std::wstring bad = L"\\/:*?\"<>|";
    std::wstring r = s;
    for (auto& ch : r) {
        if (bad.find(ch) != std::wstring::npos || (unsigned)ch < 0x20) ch = L'_';
    }
    while (!r.empty() && (r.back() == L' ' || r.back() == L'.')) r.pop_back();
    return r;
}

static std::wstring FormatSaveName(const std::wstring& tpl) {
    std::wstring s = tpl;
    auto rep = [&](const wchar_t* k, const std::wstring& v) {
        std::wstring key(k);
        size_t pos = 0;
        while ((pos = s.find(key, pos)) != std::wstring::npos) {
            s.replace(pos, key.size(), v);
            pos += v.size();
        }
    };
    rep(L"%应用名%", g.labelShown);
    rep(L"%包名%", g.info.package);
    rep(L"%版本名%", g.info.versionName);
    rep(L"%版本号%", std::to_wstring(g.info.versionCode));
    rep(L"%加固%", g.hardeningText);
    return SanitizeFile(s);
}

static const wchar_t* AndroidVersionName(uint32_t sdk) {
    switch (sdk) {
    case 1: return L"1.0";
    case 2: return L"1.1";
    case 3: return L"1.5";
    case 4: return L"1.6";
    case 5: return L"2.0";
    case 6: return L"2.0.1";
    case 7: return L"2.1";
    case 8: return L"2.2";
    case 9: return L"2.3";
    case 10: return L"2.3.3";
    case 11: return L"3.0";
    case 12: return L"3.1";
    case 13: return L"3.2";
    case 14: return L"4.0";
    case 15: return L"4.0.3";
    case 16: return L"4.1";
    case 17: return L"4.2";
    case 18: return L"4.3";
    case 19: return L"4.4";
    case 20: return L"4.4W";
    case 21: return L"5.0";
    case 22: return L"5.1";
    case 23: return L"6.0";
    case 24: return L"7.0";
    case 25: return L"7.1";
    case 26: return L"8.0";
    case 27: return L"8.1";
    case 28: return L"9.0";
    case 29: return L"10";
    case 30: return L"11";
    case 31: return L"12";
    case 32: return L"12L";
    case 33: return L"13";
    case 34: return L"14";
    case 35: return L"15";
    case 36: return L"16";
    default: return L"";
    }
}

static std::wstring JoinQuoted(const std::vector<std::wstring>& v) {
    std::wstring out;
    for (size_t i = 0; i < v.size(); i++) {
        if (i) out += L" ";
        out += L"'" + v[i] + L"'";
    }
    return out;
}

// ---------- registration (HKCU only) ----------
static bool SetRegString(HKEY root, const wchar_t* sub, const wchar_t* name, const wchar_t* val) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, sub, 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)val,
        (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

static std::wstring GetDllPath() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring s(exe);
    size_t i = s.find_last_of(L"\\/");
    return s.substr(0, i + 1) + L"ApkThumb.dll";
}

static bool RegisterAssociation(bool on) {
    std::wstring clsRoot = std::wstring(L"Software\\Classes\\CLSID\\") + CLSID_STR;
    std::wstring prog = std::wstring(L"Software\\Classes\\") + PROGID;
    // Drop the pre-rename ProgID left in HKCU on upgraded installs.
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\ApkPreview64.File");
    if (!on) {
        RegDeleteTreeW(HKEY_CURRENT_USER, prog.c_str());
        RegDeleteTreeW(HKEY_CURRENT_USER, clsRoot.c_str());
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\.apk", 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            RegDeleteValueW(k, nullptr);
            RegCloseKey(k);
        }
    } else {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring e(exe);
        std::wstring icon = e + L",0";
        std::wstring cmd = L"\"" + e + L"\" \"%1\"";
        SetRegString(HKEY_CURRENT_USER, prog.c_str(), nullptr, L"APK Application");
        SetRegString(HKEY_CURRENT_USER, (prog + L"\\DefaultIcon").c_str(), nullptr, icon.c_str());
        SetRegString(HKEY_CURRENT_USER, (prog + L"\\shell\\open\\command").c_str(), nullptr, cmd.c_str());
        SetRegString(HKEY_CURRENT_USER, (prog + L"\\ShellEx\\IconHandler").c_str(), nullptr, CLSID_STR);
        SetRegString(HKEY_CURRENT_USER,
            (prog + L"\\ShellEx\\{e357fccd-a995-4576-b01f-234630154e96}").c_str(), nullptr, CLSID_STR);
        SetRegString(HKEY_CURRENT_USER, clsRoot.c_str(), nullptr, L"APK Launcher Icon Extension");
        std::wstring inproc = clsRoot + L"\\InprocServer32";
        std::wstring dll = GetDllPath();
        SetRegString(HKEY_CURRENT_USER, inproc.c_str(), nullptr, dll.c_str());
        SetRegString(HKEY_CURRENT_USER, inproc.c_str(), L"ThreadingModel", L"Apartment");
        SetRegString(HKEY_CURRENT_USER, L"Software\\Classes\\.apk", nullptr, PROGID);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSH, nullptr, nullptr);
    {
        wchar_t cmd[] = L"ie4uinit.exe -show";
        STARTUPINFOW si{ sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return true;
}

// ---------- settings (data\set.ini) ----------
static void InitPaths() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g.exeDir = DirOf(exe);
    g.dataDir = g.exeDir + L"\\data";
    CreateDirectoryW(g.dataDir.c_str(), nullptr);
    g.iniPath = g.dataDir + L"\\set.ini";
    g.permPath = g.dataDir + L"\\permission.dat";
    g.soPath = g.dataDir + L"\\soinfo.dat";
}

static void LoadSettings() {
    g.cfg = Settings();
    g.cfg.lang = L"zh_CN";
    g.cfg.defaultName = L"%应用名%-v%版本名%";
    g.cfg.openApk = true;
    wchar_t buf[1024];
    GetPrivateProfileStringW(L"settings", L"jdkDir", L"", buf, 1024, g.iniPath.c_str());
    g.cfg.jdkDir = buf;
    GetPrivateProfileStringW(L"settings", L"lang", L"zh_CN", buf, 1024, g.iniPath.c_str());
    g.cfg.lang = buf;
    GetPrivateProfileStringW(L"settings", L"defaultName", L"%应用名%-v%版本名%", buf, 1024, g.iniPath.c_str());
    g.cfg.defaultName = buf;
    g.cfg.relation = GetPrivateProfileIntW(L"settings", L"relation", 0, g.iniPath.c_str()) != 0;
    g.cfg.openApk = GetPrivateProfileIntW(L"settings", L"OpenAPK", 1, g.iniPath.c_str()) != 0;
    if (g.cfg.lang.empty()) g.cfg.lang = L"zh_CN";
    if (g.cfg.defaultName.empty()) g.cfg.defaultName = L"%应用名%-v%版本名%";
}

static void SaveSettings() {
    WritePrivateProfileStringW(L"settings", L"jdkDir", g.cfg.jdkDir.c_str(), g.iniPath.c_str());
    WritePrivateProfileStringW(L"settings", L"lang", g.cfg.lang.c_str(), g.iniPath.c_str());
    WritePrivateProfileStringW(L"settings", L"defaultName", g.cfg.defaultName.c_str(), g.iniPath.c_str());
    wchar_t b[32];
    swprintf(b, 32, L"%d", g.cfg.relation ? 1 : 0);
    WritePrivateProfileStringW(L"settings", L"relation", b, g.iniPath.c_str());
    swprintf(b, 32, L"%d", g.cfg.openApk ? 1 : 0);
    WritePrivateProfileStringW(L"settings", L"OpenAPK", b, g.iniPath.c_str());
}

// ---------- embedded/disk data files ----------
static std::string LoadResBytes(int id, const wchar_t* type) {
    HRSRC hr = FindResourceW(g.hInst, MAKEINTRESOURCEW(id), type);
    if (!hr) return {};
    DWORD sz = SizeofResource(g.hInst, hr);
    HGLOBAL hg = LoadResource(g.hInst, hr);
    const void* p = hg ? LockResource(hg) : nullptr;
    if (!p || sz == 0) return {};
    return std::string((const char*)p, sz);
}

static std::wstring DecodeGbk(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(936, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(936, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::wstring LoadDataText(const std::wstring& path, int resId) {
    std::string res = LoadResBytes(resId, RT_RCDATA);
    if (!FileExists(path) && !res.empty()) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD wr = 0;
            WriteFile(h, res.data(), (DWORD)res.size(), &wr, nullptr);
            CloseHandle(h);
        }
    }
    std::string raw;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER li{};
        if (GetFileSizeEx(h, &li) && li.QuadPart > 0 && li.QuadPart < (16 << 20)) {
            raw.resize((size_t)li.QuadPart);
            DWORD got = 0;
            if (!ReadFile(h, &raw[0], (DWORD)raw.size(), &got, nullptr)) raw.clear();
            else raw.resize(got);
        }
        CloseHandle(h);
    }
    if (raw.empty()) raw = res;
    return DecodeGbk(raw);
}

static void ParsePermissionDb() {
    g.permList.clear();
    const std::wstring& t = g.permText;
    size_t pos = 0;
    while (pos < t.size()) {
        size_t eol = t.find_first_of(L"\r\n", pos);
        std::wstring line = t.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
        pos = eol == std::wstring::npos ? t.size() : eol + 1;
        std::wstring cells[3];
        int ci = 0;
        size_t p = 0;
        while (ci < 3) {
            size_t a = line.find(L"<td>", p);
            if (a == std::wstring::npos) break;
            a += 4;
            size_t b = line.find(L"</td>", a);
            if (b == std::wstring::npos) break;
            cells[ci++] = line.substr(a, b - a);
            p = b + 5;
        }
        if (ci == 3 && !cells[0].empty()) {
            PermInfo pi;
            pi.cn = cells[1];
            pi.comment = cells[2];
            g.permList.push_back({ cells[0], pi });
        }
    }
    g.permCount = (int)g.permList.size();
}

static int CountSoPatterns() {
    int n = 0;
    size_t pos = 0;
    while (pos < g.soText.size()) {
        size_t eol = g.soText.find_first_of(L"\r\n", pos);
        std::wstring line = g.soText.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
        pos = eol == std::wstring::npos ? g.soText.size() : eol + 1;
        while (!line.empty() && (line.back() == L' ' || line.back() == L'\t')) line.pop_back();
        if (!line.empty() && line.find(L'/') != std::wstring::npos) n++;
    }
    return n;
}

static void RefreshDataFiles() {
    g.permText = LoadDataText(g.permPath, IDR_PERMDAT);
    g.soText = LoadDataText(g.soPath, IDR_SOINFODAT);
    ParsePermissionDb();
    g.soCount = CountSoPatterns();
}

static std::wstring DetectHardening(const std::vector<std::wstring>& libs, const std::wstring& soinfo) {
    size_t pos = 0;
    while (pos < soinfo.size()) {
        size_t eol = soinfo.find_first_of(L"\r\n", pos);
        std::wstring line = soinfo.substr(pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
        pos = eol == std::wstring::npos ? soinfo.size() : eol + 1;
        while (!line.empty() && (line.back() == L' ' || line.back() == L'\t')) line.pop_back();
        if (line.empty()) continue;
        size_t slash = line.find(L'/');
        if (slash == std::wstring::npos || slash == 0) continue;
        std::wstring pat = LowerW(line.substr(0, slash));
        std::wstring name = line.substr(slash + 1);
        size_t last = name.find_last_of(L'/');
        if (last != std::wstring::npos) name = name.substr(last + 1);
        if (name.empty()) continue;
        for (const auto& lib : libs) {
            if (LowerW(lib).find(pat) != std::wstring::npos) return name;
        }
    }
    return L"";
}

// ---------- fonts ----------
static HFONT MakeFont(int px, bool bold, unsigned dpi, const wchar_t* face = L"宋体") {
    return CreateFontW(-MulDiv(px, (int)dpi, 96), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

static void CreateFonts(unsigned dpi) {
    if (g.fontMain) DeleteObject(g.fontMain);
    if (g.fontBold) DeleteObject(g.fontBold);
    if (g.fontTableEn) DeleteObject(g.fontTableEn);
    g.fontMain = MakeFont(12, false, dpi);
    g.fontBold = MakeFont(12, true, dpi);
    g.fontTableEn = MakeFont(12, false, dpi, L"微软雅黑");
}

// ---------- custom popup menu ----------
struct MenuItem {
    int id;
    std::wstring text;
};

struct MenuState {
    std::vector<MenuItem> items;
    int hover = -1;
    int itemH = 24;
    int lastGap = 0;
    int w = 0, h = 0;
    unsigned dpi = 96;
};

static MenuState g_menu;

static int MenuItemY(int idx) {
    int y = idx * g_menu.itemH;
    if (g_menu.lastGap && idx == (int)g_menu.items.size() - 1) y += g_menu.lastGap;
    return y;
}

static int MenuItemAt(int y) {
    for (int i = 0; i < (int)g_menu.items.size(); i++) {
        int y0 = MenuItemY(i);
        if (y >= y0 && y < y0 + g_menu.itemH) return i;
    }
    return -1;
}

static LRESULT CALLBACK MenuProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        int idx = -1;
        if (x >= 0 && x < g_menu.w && y >= 0 && y < g_menu.h) idx = MenuItemAt(y);
        if (idx != g_menu.hover) {
            g_menu.hover = idx;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rc{};
        GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ ob = SelectObject(mem, bmp);
        FillRectColor(mem, 0, 0, rc.right, rc.bottom, RGB(242, 242, 242));
        for (int i = 0; i < (int)g_menu.items.size(); i++) {
            int y = MenuItemY(i);
            if (i == g_menu.hover)
                FillRectColor(mem, 0, y, rc.right, g_menu.itemH, RGB(204, 232, 255));
            RECT tr{ ScaleDpi(32, g_menu.dpi), y, rc.right - ScaleDpi(4, g_menu.dpi), y + g_menu.itemH };
            DrawTextRect(mem, g.fontMain, RGB(0, 0, 0), g_menu.items[i].text, tr,
                         DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static int RunPopupMenu(HWND owner, const std::vector<MenuItem>& items, int sx, int sy, int dpi,
                        int lastGapLogical = 0, int minWLogical = 0) {
    if (items.empty()) return 0;
    g_menu = MenuState();
    g_menu.items = items;
    g_menu.dpi = (unsigned)dpi;
    g_menu.itemH = ScaleDpi(24, g_menu.dpi);
    g_menu.lastGap = ScaleDpi(lastGapLogical, g_menu.dpi);
    HDC dc = GetDC(nullptr);
    HGDIOBJ of = SelectObject(dc, g.fontMain);
    int maxW = 0;
    for (const auto& it : items) {
        SIZE sz{};
        GetTextExtentPoint32W(dc, it.text.c_str(), (int)it.text.size(), &sz);
        if (sz.cx > maxW) maxW = sz.cx;
    }
    SelectObject(dc, of);
    ReleaseDC(nullptr, dc);
    g_menu.w = maxW + ScaleDpi(61, g_menu.dpi);
    if (minWLogical > 0) g_menu.w = std::max(g_menu.w, ScaleDpi(minWLogical, g_menu.dpi));
    int n = (int)items.size();
    g_menu.h = n * g_menu.itemH + g_menu.lastGap + ScaleDpi(2, g_menu.dpi);
    HMONITOR mon = MonitorFromPoint(POINT{ sx, sy }, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    if (sx + g_menu.w > mi.rcWork.right) sx = std::max((int)mi.rcWork.left, (int)mi.rcWork.right - g_menu.w);
    if (sy + g_menu.h > mi.rcWork.bottom) sy = std::max((int)mi.rcWork.top, (int)mi.rcWork.bottom - g_menu.h);
    if (sx < mi.rcWork.left) sx = mi.rcWork.left;
    if (sy < mi.rcWork.top) sy = mi.rcWork.top;
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WND_MENU, L"", WS_POPUP,
                             sx, sy, g_menu.w, g_menu.h, owner, nullptr, g.hInst, nullptr);
    if (!h) return 0;
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    SetCapture(h);
    int result = 0;
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) break;
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (msg.message == WM_MOUSEMOVE && msg.hwnd == h) {
            int x = GET_X_LPARAM(msg.lParam), y = GET_Y_LPARAM(msg.lParam);
            int idx = (x >= 0 && x < g_menu.w && y >= 0 && y < g_menu.h) ? MenuItemAt(y) : -1;
            if (idx != g_menu.hover) {
                g_menu.hover = idx;
                InvalidateRect(h, nullptr, FALSE);
            }
            continue;
        }
        if (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONUP || msg.message == WM_RBUTTONDOWN) {
            if (msg.hwnd == h) {
                int x = GET_X_LPARAM(msg.lParam), y = GET_Y_LPARAM(msg.lParam);
                bool inside = x >= 0 && y >= 0 && x < g_menu.w && y < g_menu.h;
                if (msg.message == WM_LBUTTONUP) {
                    if (inside) {
                        int idx = MenuItemAt(y);
                        if (idx >= 0 && idx < (int)g_menu.items.size()) result = g_menu.items[idx].id;
                    }
                    break;
                }
                if (msg.message == WM_RBUTTONDOWN) break;
                if (msg.message == WM_LBUTTONDOWN) {
                    if (!inside) break;
                    continue;
                }
                continue;
            } else if (msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN) {
                break;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (GetCapture() == h) ReleaseCapture();
    if (IsWindow(h)) DestroyWindow(h);
    return result;
}

// ---------- custom combo dropdown ----------
struct ComboState {
    std::vector<std::wstring> items;
    int hover = -1;
    int top = 0;
    int visible = 0;
    int itemH = 18;
    int w = 78, h = 20;
    unsigned dpi = 96;
};

static ComboState g_combo;

static int ComboHit(int x, int y) {
    if (x < 0 || y < 1 || x >= g_combo.w || y >= g_combo.h - 1) return -1;
    int idx = g_combo.top + (y - 1) / g_combo.itemH;
    if (idx < 0 || idx >= (int)g_combo.items.size()) return -1;
    return idx;
}

static LRESULT CALLBACK ComboProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        int idx = ComboHit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (idx != g_combo.hover) {
            g_combo.hover = idx;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        int maxTop = std::max(0, (int)g_combo.items.size() - g_combo.visible);
        if (delta > 0) g_combo.top = std::max(0, g_combo.top - 1);
        else if (delta < 0) g_combo.top = std::min(maxTop, g_combo.top + 1);
        g_combo.hover = -1;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rc{};
        GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ ob = SelectObject(mem, bmp);
        unsigned dpi = g_combo.dpi;
        FillRectColor(mem, 0, 0, rc.right, rc.bottom, RGB(255, 255, 255));
        // inner shading lines (top darker grey, sides light grey)
        FillRectColor(mem, ScaleDpi(2, dpi), ScaleDpi(1, dpi), rc.right - ScaleDpi(4, dpi), ScaleDpi(1, dpi), RGB(236, 236, 236));
        FillRectColor(mem, ScaleDpi(2, dpi), ScaleDpi(2, dpi), rc.right - ScaleDpi(4, dpi), ScaleDpi(1, dpi), RGB(248, 248, 248));
        FillRectColor(mem, ScaleDpi(1, dpi), ScaleDpi(2, dpi), ScaleDpi(1, dpi), rc.bottom - ScaleDpi(4, dpi), RGB(248, 248, 248));
        FillRectColor(mem, rc.right - ScaleDpi(2, dpi), ScaleDpi(2, dpi), ScaleDpi(1, dpi), rc.bottom - ScaleDpi(4, dpi), RGB(248, 248, 248));
        int itemH = g_combo.itemH;
        for (int r = 0; r < g_combo.visible; r++) {
            int idx = g_combo.top + r;
            if (idx >= (int)g_combo.items.size()) break;
            int y = ScaleDpi(1, dpi) + r * itemH;
            if (idx == g_combo.hover)
                FillRectColor(mem, ScaleDpi(2, dpi), y, rc.right - ScaleDpi(4, dpi), itemH, RGB(229, 241, 251));
            RECT tr{ ScaleDpi(6, dpi), y, rc.right - ScaleDpi(14, dpi), y + itemH };
            DrawTextRect(mem, g.fontMain, RGB(0, 0, 0), g_combo.items[idx], tr,
                         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        int total = (int)g_combo.items.size();
        if (total > g_combo.visible) {
            int areaTop = ScaleDpi(12, dpi);
            int areaBot = rc.bottom - ScaleDpi(12, dpi);
            int areaH = areaBot - areaTop;
            int thumbH = std::max(ScaleDpi(16, dpi), MulDiv(areaH, g_combo.visible, total));
            int maxTop = std::max(1, total - g_combo.visible);
            int thumbY = areaTop + MulDiv(std::max(0, areaH - thumbH), g_combo.top, maxTop);
            DrawPill(mem, rc.right - ScaleDpi(12, dpi), thumbY, ScaleDpi(10, dpi), thumbH, std::max(1, ScaleDpi(1, dpi)));
        }
        // rounded blue border
        {
            int bw = std::max(1, ScaleDpi(1, dpi));
            int bsh = bw / 2, btail = (bw > 1) ? (bw - 1) / 2 : 0;
            HPEN pen = CreatePen(PS_SOLID, bw, RGB(55, 185, 249));
            HGDIOBJ op = SelectObject(mem, pen);
            HGDIOBJ obr = SelectObject(mem, GetStockObject(NULL_BRUSH));
            RoundRect(mem, bsh, bsh, rc.right - btail, rc.bottom - btail, ScaleDpi(2, dpi), ScaleDpi(2, dpi));
            SelectObject(mem, obr);
            SelectObject(mem, op);
            DeleteObject(pen);
        }
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static int RunComboPopup() {
    if (g.comboItems.empty()) return -1;
    g_combo = ComboState();
    g_combo.items = g.comboItems;
    g_combo.visible = std::min((int)g.comboItems.size(), 7);
    g_combo.dpi = g.dpi;
    g_combo.itemH = S(18);
    g_combo.w = S(78);
    g_combo.h = g_combo.visible * g_combo.itemH + S(2);
    g_combo.top = 0;
    POINT pt{ S(198), S(58) };
    ClientToScreen(g.hwnd, &pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    if (pt.x + g_combo.w > mi.rcWork.right) pt.x = std::max((int)mi.rcWork.left, (int)mi.rcWork.right - g_combo.w);
    if (pt.y + g_combo.h > mi.rcWork.bottom) pt.y = pt.y - S(21) - g_combo.h;
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WND_COMBO, L"", WS_POPUP,
                             pt.x, pt.y, g_combo.w, g_combo.h, g.hwnd, nullptr, g.hInst, nullptr);
    if (!h) return -1;
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    SetCapture(h);
    int result = -1;
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) break;
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (msg.message == WM_LBUTTONDOWN || msg.message == WM_LBUTTONUP || msg.message == WM_RBUTTONDOWN) {
            if (msg.hwnd == h) {
                int x = GET_X_LPARAM(msg.lParam), y = GET_Y_LPARAM(msg.lParam);
                bool inside = x >= 0 && y >= 0 && x < g_combo.w && y < g_combo.h;
                if (msg.message == WM_LBUTTONUP) {
                    if (inside) {
                        int idx = ComboHit(x, y);
                        if (idx >= 0) result = idx;
                    }
                    break;
                }
                if (msg.message == WM_RBUTTONDOWN) break;
                if (msg.message == WM_LBUTTONDOWN) {
                    if (!inside) break;
                    continue;
                }
                continue;
            } else if (msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN) {
                break;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (GetCapture() == h) ReleaseCapture();
    if (IsWindow(h)) DestroyWindow(h);
    return result;
}

// ---------- dialogs ----------
enum DlgKind { DLG_TIP, DLG_MSG, DLG_MORE, DLG_SIGN, DLG_PERM, DLG_OPTIONS, DLG_ABOUT };

struct PermRow {
    std::wstring full, shortName, cn, comment;
};

struct DlgState {
    DlgKind kind = DLG_TIP;
    HWND hwnd = nullptr;
    unsigned dpi = 96;
    int w = 0, h = 0; // logical client size @96
    std::wstring title;
    bool titleIcon = false;
    std::wstring text1, text2;
    std::wstring body;
    bool hasCopy = false;
    std::wstring copyText;
    int scroll = 0;
    int contentH = 0;
    struct Btn {
        int id;
        std::wstring text;
        RECT rc;
    };
    std::vector<Btn> btns;
    int hoverBtn = -1;
    bool hoverClose = false;
    bool tracking = false;
    int result = 0;
    std::vector<PermRow> rows;
    int topRow = 0;
    int hscroll = 0;
    int selRow = -1;
    int dragMode = 0; // 1 = vertical thumb, 2 = horizontal thumb
    int dragOffset = 0;
    HWND edJdk = nullptr, edLang = nullptr, edName = nullptr;
    HFONT editFont = nullptr;
    bool optAssoc = false;
};

static const int PERM_VISIBLE = 13;
static const int PERM_HSCROLL_MAX = 14;

static void AddDlgButton(DlgState* d, int id, const std::wstring& text, int x, int y, int bw = 70, int bh = 26) {
    DlgState::Btn b;
    b.id = id;
    b.text = text;
    b.rc = { x, y, x + bw, y + bh };
    d->btns.push_back(b);
}

static int PermVisibleRows(const DlgState* d) {
    (void)d;
    return PERM_VISIBLE;
}

static int PermRowAt(const DlgState* d, int lx, int ly) {
    if (lx < 6 || lx >= 524 || ly < 60 || ly >= 320) return -1;
    int vi = (ly - 60) / 20;
    if (vi >= PermVisibleRows(d)) return -1;
    int idx = d->topRow + vi;
    if (idx < 0 || idx >= (int)d->rows.size()) return -1;
    return idx;
}

static void PaintDialog(DlgState* d, HDC dc, int W, int H) {
    auto DS = [&](int v) { return MulDiv(v, (int)d->dpi, 96); };
    // background
    if (d->kind == DLG_TIP || d->kind == DLG_MSG || d->kind == DLG_ABOUT) {
        FillRectColor(dc, 0, 0, W, DS(18), RGB(252, 252, 252));
        FillRectColor(dc, 0, DS(18), W, DS(37) - DS(18), RGB(253, 253, 253));
        FillRectColor(dc, 0, DS(37), W, DS(62) - DS(37), RGB(254, 254, 254));
        FillRectColor(dc, 0, DS(62), W, H - DS(62), RGB(255, 255, 255));
    } else if (d->kind == DLG_PERM) {
        FillRectColor(dc, 0, 0, W, H, RGB(255, 255, 255));
    } else {
        FillRectColor(dc, 0, 0, W, H, RGB(254, 254, 254));
    }
    // title
    int titleX = 19;
    if (d->titleIcon) {
        DrawIconEx(dc, DS(10), DS(10), g.hIconApp, DS(16), DS(16), 0, nullptr, DI_NORMAL);
        titleX = 33;
    }
    {
        RECT tr{ DS(titleX), DS(4) + DS(1) / 2, DS(d->w - 36), DS(30) + DS(1) / 2 };
        DrawTextRect(dc, g.fontBold, RGB(0, 0, 0), d->title, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    // close button (10x10 X at (w-25,13)..(w-16,22))
    {
        COLORREF c = d->hoverClose ? RGB(249, 120, 102) : RGB(116, 116, 116);
        int pw = std::max(1, DS(2));
        int xa = DS(d->w - 25), ya = DS(13);
        int xb = DS(d->w - 16), yb = DS(22);
        DrawLine(dc, xa, ya, xb, yb, c, pw);
        DrawLine(dc, xb, ya, xa, yb, c, pw);
    }
    // buttons
    for (int i = 0; i < (int)d->btns.size(); i++) {
        const DlgState::Btn& b = d->btns[i];
        RECT rc{ DS(b.rc.left), DS(b.rc.top), DS(b.rc.right), DS(b.rc.bottom) };
        bool hover = (i == d->hoverBtn);
        FillRoundRectColor(dc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                           hover ? RGB(229, 241, 251) : RGB(255, 255, 255),
                           hover ? RGB(120, 190, 240) : RGB(204, 204, 204), DS(3), DS(1));
        DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), b.text, rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    switch (d->kind) {
    case DLG_TIP: {
        if (d->text2.empty()) {
            RECT r1{ DS(28), DS(53), DS(d->w - 12), DS(75) };
            DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), d->text1, r1, DT_LEFT | DT_TOP | DT_SINGLELINE);
        } else {
            RECT r1{ DS(29), DS(47), DS(d->w - 12), DS(61) };
            DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), d->text1, r1, DT_LEFT | DT_TOP | DT_SINGLELINE);
            RECT r2{ DS(28), DS(61), DS(d->w - 12), DS(75) };
            DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), d->text2, r2, DT_LEFT | DT_TOP | DT_SINGLELINE);
        }
        break;
    }
    case DLG_MSG: {
        RECT r{ DS(20), DS(42), DS(d->w - 20), DS(d->h - 46) };
        DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), d->body, r, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
        break;
    }
    case DLG_MORE:
    case DLG_SIGN: {
        DrawCardBox(dc, DS(6), DS(31), DS(398), DS(108), DS(3), (int)d->dpi);
        RECT inner{ DS(8), DS(32), DS(402), DS(137) };
        HGDIOBJ of = SelectObject(dc, g.fontMain);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(0, 0, 0));
        int wideRight = DS(8) + DS(6000);
        RECT calc{ inner.left, inner.top, wideRight, inner.top };
        DrawTextW(dc, d->body.c_str(), (int)d->body.size(), &calc,
                  DT_EDITCONTROL | DT_NOPREFIX | DT_CALCRECT);
        d->contentH = calc.bottom - calc.top;
        int visibleH = inner.bottom - inner.top;
        int maxScroll = std::max(0, d->contentH - visibleH);
        if (d->scroll > maxScroll) d->scroll = maxScroll;
        if (d->scroll < 0) d->scroll = 0;
        int saved = SaveDC(dc);
        IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
        RECT tr{ inner.left, inner.top - d->scroll, wideRight,
                 inner.top - d->scroll + d->contentH + DS(4) };
        DrawTextW(dc, d->body.c_str(), (int)d->body.size(), &tr,
                  DT_EDITCONTROL | DT_NOPREFIX);
        RestoreDC(dc, saved);
        SelectObject(dc, of);
        break;
    }
    case DLG_PERM: {
        auto lerpC = [](int a, int b, int t, int n) -> int {
            return n <= 0 ? a : a + (b - a) * t / n;
        };
        // header gradient y36..58: white -> (232,245,250)
        for (int y = 36; y <= 58; y++) {
            int t = y - 36, n = 58 - 36;
            COLORREF c = RGB(lerpC(255, 232, t, n), lerpC(255, 245, t, n), lerpC(255, 250, t, n));
            FillRectColor(dc, DS(6), DS(y), DS(534 - 6), DS(y + 1) - DS(y), c);
        }
        static const int colX[6] = { 6, 56, 176, 256, 336, 534 };
        // header column separators: white -> (187,198,202) over y36..58
        for (int i = 1; i < 5; i++) {
            for (int y = 36; y <= 58; y++) {
                int t = y - 36, n = 58 - 36;
                COLORREF c = RGB(lerpC(255, 187, t, n), lerpC(255, 198, t, n), lerpC(255, 202, t, n));
                FillRectColor(dc, DS(colX[i] - 1), DS(y), DS(1), DS(y + 1) - DS(y), c);
            }
        }
        FillRectColor(dc, DS(6), DS(59), DS(534 - 6), DS(60) - DS(59), RGB(185, 196, 200));
        // header text
        static const wchar_t* heads[5] = { L"编号", L"完整权限名称", L"权限名称", L"中文名", L"权限注释" };
        for (int i = 0; i < 5; i++) {
            RECT hr{ DS(colX[i] + 5), DS(36) + DS(1) / 2, DS(colX[i + 1] - 2), DS(59) + DS(1) / 2 };
            DrawTextRectC(dc, g.fontMain, RGB(0, 0, 0), heads[i], hr,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        // body rows
        int visible = PermVisibleRows(d);
        int total = (int)d->rows.size();
        int maxTop = std::max(0, total - visible);
        if (d->topRow > maxTop) d->topRow = maxTop;
        if (d->topRow < 0) d->topRow = 0;
        if (d->hscroll < 0) d->hscroll = 0;
        if (d->hscroll > PERM_HSCROLL_MAX) d->hscroll = PERM_HSCROLL_MAX;
        int rowH = 20, bodyTop = 60;
        int hs = d->hscroll;
        int savedBody = SaveDC(dc);
        IntersectClipRect(dc, DS(6), DS(60), DS(524), DS(320));
        for (int r = 0; r < visible; r++) {
            int idx = d->topRow + r;
            if (idx >= total) break;
            int y = bodyTop + r * rowH;
            const PermRow& pr = d->rows[idx];
            if (idx == d->selRow)
                FillRectColor(dc, DS(6), DS(y), DS(524 - 6), DS(rowH), RGB(204, 232, 255));
            std::wstring cells[5] = { std::to_wstring(idx + 1), pr.full, pr.shortName, pr.cn, pr.comment };
            for (int i = 0; i < 5; i++) {
                int sx0 = std::max(6, colX[i] - hs);
                int sx1 = std::min(524, colX[i + 1] - hs);
                if (sx1 <= sx0) continue;
                int s2 = SaveDC(dc);
                IntersectClipRect(dc, DS(sx0), DS(y), DS(sx1), DS(y + rowH));
                RECT cr{ DS(colX[i] + 4 - hs), DS(y), DS(colX[i + 1] - hs), DS(y + rowH) };
                HFONT cellFont = (i == 1 || i == 2) ? g.fontTableEn : g.fontMain;
                DrawTextRect(dc, cellFont, RGB(0, 0, 0), cells[i], cr,
                             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                RestoreDC(dc, s2);
            }
        }
        RestoreDC(dc, savedBody);
        // vertical scrollbar (x 524..533, track y 60..323)
        if (total > visible) {
            int thumbH = std::max(14, MulDiv(264, visible, total));
            if (thumbH > 246) thumbH = 246;
            int span = 246 - thumbH;
            int thumbY = 69 + (maxTop > 0 ? MulDiv(span, d->topRow, maxTop) : 0);
            DrawPill(dc, DS(524), DS(thumbY), DS(10), DS(thumbH), std::max(1, DS(1)));
        }
        // horizontal scrollbar (y 324..333, track x 6..523)
        {
            int thumbW = std::max(14, MulDiv(500, 518, 532));
            int span = 500 - thumbW;
            int thumbX = 15 + MulDiv(span, d->hscroll, PERM_HSCROLL_MAX);
            DrawPill(dc, DS(thumbX), DS(324), DS(thumbW), DS(10), std::max(1, DS(1)));
        }
        FrameRectColor(dc, DS(5), DS(35), DS(530), DS(300), RGB(153, 153, 153), std::max(1, DS(1)));
        break;
    }
    case DLG_OPTIONS: {
        auto label = [&](const std::wstring& s, int x, int y, COLORREF col = RGB(0, 0, 0)) {
            RECT r{ DS(x), DS(y), DS(d->w - 8), DS(y + 16) };
            DrawTextRect(dc, g.fontMain, col, s, r, DT_LEFT | DT_TOP | DT_SINGLELINE);
        };
        label(L"文件关联：", 11, 40);
        {
            int bx = DS(100), by = DS(41), bs = DS(13);
            FillRectColor(dc, bx, by, bs, bs, RGB(255, 255, 255));
            FrameRectColor(dc, bx, by, bs, bs, RGB(0, 121, 255), std::max(1, DS(1)));
            if (d->optAssoc) {
                int pw = std::max(1, DS(2));
                DrawLine(dc, DS(102), DS(47), DS(106), DS(50), RGB(0, 121, 255), pw);
                DrawLine(dc, DS(106), DS(50), DS(111), DS(44), RGB(0, 121, 255), pw);
            }
            label(L"关联APK文件(需要管理员权限)", 119, 40);
        }
        label(L"JDK\\bin目录：", 11, 72);
        DrawCardBox(dc, DS(97), DS(69), DS(270), DS(22), DS(3), (int)d->dpi);
        label(L"权限大全：", 11, 112);
        {
            wchar_t buf[128];
            swprintf(buf, 128, L"当前权限库里面一共%d种权限", g.permCount);
            label(buf, 100, 112);
        }
        label(L"加固类型：", 11, 144);
        {
            wchar_t buf[128];
            swprintf(buf, 128, L"当前加固类型库里面一共%d条特征", g.soCount);
            label(buf, 100, 144);
        }
        label(L"默认语言：", 11, 176);
        DrawCardBox(dc, DS(97), DS(173), DS(70), DS(22), DS(3), (int)d->dpi);
        label(L"zh_CN(简体中文),zh_HK(繁体中文),en_US(英文)", 180, 176);
        label(L"自定义保存：", 11, 208);
        DrawCardBox(dc, DS(97), DS(205), DS(290), DS(22), DS(3), (int)d->dpi);
        break;
    }
    case DLG_ABOUT: {
        int blue = RGB(43, 133, 233);
        {
            int pw = std::max(3, DS(5));
            LOGBRUSH lb{ BS_SOLID, (COLORREF)blue, 0 };
            HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                                    pw, &lb, 0, nullptr);
            HGDIOBJ op = SelectObject(dc, pen);
            HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Arc(dc, DS(27), DS(44), DS(71), DS(88), DS(60), DS(84), DS(49), DS(87));
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(pen);
        }
        FillRoundRectColor(dc, DS(46), DS(54), DS(6), DS(22), blue, blue, DS(2), std::max(1, DS(1)));
        FillRoundRectColor(dc, DS(46), DS(80), DS(6), DS(6), blue, blue, DS(2), std::max(1, DS(1)));
        {
            const wchar_t* lines[4] = { L"APK Messenger", L"版本: 4.1", L"主页: apk.ghpym.com", L"作者: applek" };
            for (int k = 0; k < 4; k++) {
                int top = DS(34) + DS(27 * k) / 2;
                RECT r{ DS(97), top, DS(d->w - 8), top + DS(20) };
                DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), lines[k], r, DT_LEFT | DT_TOP | DT_SINGLELINE);
            }
        }
        break;
    }
    }
}

static void DlgOnButton(DlgState* d, int id);
static void SaveOptionsDialog(DlgState* d);
static void SelectLocaleFromConfig();

static LRESULT CALLBACK DlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    DlgState* d = (DlgState*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        d = (DlgState*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)d);
        if (d) d->hwnd = h;
        return TRUE;
    }
    case WM_CREATE: {
        if (!d) return 0;
        if (d->kind == DLG_OPTIONS) {
            d->editFont = MakeFont(12, false, d->dpi);
            auto mkEdit = [&](int id, const std::wstring& text, int lx, int ly, int lw, int lh) -> HWND {
                HWND e = CreateWindowExW(0, L"EDIT", text.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                    ScaleDpi(lx, d->dpi), ScaleDpi(ly, d->dpi), ScaleDpi(lw, d->dpi), ScaleDpi(lh, d->dpi),
                    h, (HMENU)(INT_PTR)id, g.hInst, nullptr);
                if (e) SendMessageW(e, WM_SETFONT, (WPARAM)d->editFont, TRUE);
                return e;
            };
            d->edJdk = mkEdit(100, g.cfg.jdkDir, 99, 72, 266, 17);
            d->edLang = mkEdit(101, g.cfg.lang, 99, 176, 66, 17);
            d->edName = mkEdit(102, g.cfg.defaultName, 99, 208, 286, 17);
        }
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wp;
        SetTextColor(hdc, RGB(0, 0, 0));
        SetBkColor(hdc, RGB(255, 255, 255));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        if (!d) break;
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rc{};
        GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ ob = SelectObject(mem, bmp);
        PaintDialog(d, mem, rc.right, rc.bottom);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_NCHITTEST: {
        if (!d) break;
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(h, &pt);
        int lx = MulDiv(pt.x, 96, (int)d->dpi), ly = MulDiv(pt.y, 96, (int)d->dpi);
        if (ly < 32 && !(lx >= d->w - 34 && ly >= 2 && ly < 34)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        if (!d) break;
        if (!d->tracking) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
            d->tracking = true;
        }
        int lx = MulDiv(GET_X_LPARAM(lp), 96, (int)d->dpi);
        int ly = MulDiv(GET_Y_LPARAM(lp), 96, (int)d->dpi);
        if (d->dragMode != 0) {
            if (d->dragMode == 1) {
                int total = (int)d->rows.size();
                int maxTop = std::max(0, total - PERM_VISIBLE);
                int thumbH = std::min(246, std::max(14, MulDiv(264, PERM_VISIBLE, total)));
                int span = std::max(1, 246 - thumbH);
                int pos = ly - d->dragOffset - 69;
                d->topRow = std::max(0, std::min(maxTop, MulDiv(pos, maxTop, span)));
            } else {
                int thumbW = std::max(14, MulDiv(500, 518, 532));
                int span = std::max(1, 500 - thumbW);
                int pos = lx - d->dragOffset - 15;
                d->hscroll = std::max(0, std::min(PERM_HSCROLL_MAX, MulDiv(pos, PERM_HSCROLL_MAX, span)));
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        bool hc = (lx >= d->w - 34 && ly >= 2 && ly < 34);
        int hb = -1;
        for (int i = 0; i < (int)d->btns.size(); i++) {
            RECT r = d->btns[i].rc;
            if (lx >= r.left && lx < r.right && ly >= r.top && ly < r.bottom) {
                hb = i;
                break;
            }
        }
        if (hc != d->hoverClose || hb != d->hoverBtn) {
            d->hoverClose = hc;
            d->hoverBtn = hb;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (d) {
            d->tracking = false;
            if (d->hoverBtn != -1 || d->hoverClose) {
                d->hoverBtn = -1;
                d->hoverClose = false;
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONDOWN: {
        if (!d) break;
        int px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
        int lx = MulDiv(px, 96, (int)d->dpi), ly = MulDiv(py, 96, (int)d->dpi);
        if (lx >= d->w - 34 && ly >= 2 && ly < 34) {
            DestroyWindow(h);
            return 0;
        }
        for (int i = 0; i < (int)d->btns.size(); i++) {
            RECT r = d->btns[i].rc;
            if (lx >= r.left && lx < r.right && ly >= r.top && ly < r.bottom) {
                DlgOnButton(d, d->btns[i].id);
                return 0;
            }
        }
        if (d->kind == DLG_PERM) {
            int row = PermRowAt(d, lx, ly);
            if (row >= 0) {
                d->selRow = row;
                InvalidateRect(h, nullptr, FALSE);
            } else {
                int total = (int)d->rows.size();
                int maxTop = std::max(0, total - PERM_VISIBLE);
                if (total > PERM_VISIBLE && lx >= 524 && lx < 534 && ly >= 60 && ly < 324) {
                    int thumbH = std::min(246, std::max(14, MulDiv(264, PERM_VISIBLE, total)));
                    int span = std::max(0, 246 - thumbH);
                    int thumbY = 69 + (maxTop > 0 ? MulDiv(span, d->topRow, maxTop) : 0);
                    if (ly >= thumbY && ly < thumbY + thumbH) {
                        d->dragMode = 1;
                        d->dragOffset = ly - thumbY;
                    } else {
                        d->topRow = std::max(0, std::min(maxTop,
                            d->topRow + ((ly < thumbY) ? -PERM_VISIBLE : PERM_VISIBLE)));
                        InvalidateRect(h, nullptr, FALSE);
                    }
                    SetCapture(h);
                } else if (lx >= 6 && lx < 524 && ly >= 324 && ly < 334) {
                    int thumbW = std::max(14, MulDiv(500, 518, 532));
                    int span = std::max(0, 500 - thumbW);
                    int thumbX = 15 + MulDiv(span, d->hscroll, PERM_HSCROLL_MAX);
                    if (lx >= thumbX && lx < thumbX + thumbW) {
                        d->dragMode = 2;
                        d->dragOffset = lx - thumbX;
                    } else {
                        d->hscroll = std::max(0, std::min(PERM_HSCROLL_MAX,
                            d->hscroll + ((lx < thumbX) ? -PERM_HSCROLL_MAX : PERM_HSCROLL_MAX)));
                        InvalidateRect(h, nullptr, FALSE);
                    }
                    SetCapture(h);
                }
            }
        } else if (d->kind == DLG_OPTIONS) {
            if (lx >= 99 && lx < 290 && ly >= 39 && ly < 57) {
                d->optAssoc = !d->optAssoc;
                InvalidateRect(h, nullptr, FALSE);
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (d && d->dragMode != 0) {
            d->dragMode = 0;
            if (GetCapture() == h) ReleaseCapture();
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (d) d->dragMode = 0;
        return 0;
    case WM_RBUTTONDOWN: {
        if (d && d->kind == DLG_PERM) {
            int px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
            int lx = MulDiv(px, 96, (int)d->dpi), ly = MulDiv(py, 96, (int)d->dpi);
            int row = PermRowAt(d, lx, ly);
            if (row >= 0) {
                d->selRow = row;
                InvalidateRect(h, nullptr, FALSE);
                POINT scr{ px, py };
                ClientToScreen(h, &scr);
                std::vector<MenuItem> items = {
                    { 1, L"复制完整权限名" },
                    { 2, L"复制权限名" },
                    { 3, L"复制完整权限中文名" },
                    { 4, L"复制权限注释" },
                };
                int cmd = RunPopupMenu(h, items, scr.x, scr.y, (int)d->dpi);
                if (cmd >= 1 && cmd <= 4 && row < (int)d->rows.size()) {
                    const PermRow& r = d->rows[row];
                    if (cmd == 1) CopyClipboard(h, r.full);
                    else if (cmd == 2) CopyClipboard(h, r.shortName);
                    else if (cmd == 3) CopyClipboard(h, r.cn);
                    else CopyClipboard(h, r.comment);
                }
            }
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (!d) break;
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        int steps = delta / WHEEL_DELTA;
        if (steps == 0) steps = delta > 0 ? 1 : -1;
        if (d->kind == DLG_MORE || d->kind == DLG_SIGN) {
            int visibleH = ScaleDpi(105, d->dpi); // inner box height: 32..137 logical
            int maxScroll = std::max(0, d->contentH - visibleH);
            d->scroll = std::max(0, std::min(maxScroll, d->scroll - steps * ScaleDpi(24, d->dpi)));
            InvalidateRect(h, nullptr, FALSE);
        } else if (d->kind == DLG_PERM) {
            int maxTop = std::max(0, (int)d->rows.size() - PERM_VISIBLE);
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                d->hscroll = std::max(0, std::min(PERM_HSCROLL_MAX, d->hscroll - steps * 2));
            } else {
                d->topRow = std::max(0, std::min(maxTop, d->topRow - steps));
            }
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_NCDESTROY:
        if (d && d->editFont) {
            DeleteObject(d->editFont);
            d->editFont = nullptr;
        }
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void DlgOnButton(DlgState* d, int id) {
    if (id == 1) {
        d->result = 1;
        DestroyWindow(d->hwnd);
        return;
    }
    if (id == 2) {
        CopyClipboard(d->hwnd, d->copyText);
        return;
    }
    if (id == 3 && d->kind == DLG_ABOUT) {
        OpenUrl(L"https://apk.ghpym.com");
        return;
    }
    if (d->kind == DLG_OPTIONS) {
        switch (id) {
        case 10: {
            std::wstring dir;
            if (!PickFolder(d->hwnd, L"选择JDK目录", dir)) return;
            if (!FileExists(dir + L"\\bin\\keytool.exe") && !FileExists(dir + L"\\keytool.exe")) {
                ShowMessageDialog(d->hwnd, L"提示", L"keytool.exe文件没找到，请重新选择Java目录");
                return;
            }
            SetWindowTextW(d->edJdk, dir.c_str());
            return;
        }
        case 11:
            ShellExecuteW(d->hwnd, L"open", L"notepad.exe", (L"\"" + g.permPath + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            return;
        case 12:
            ShellExecuteW(d->hwnd, L"open", L"notepad.exe", (L"\"" + g.soPath + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            return;
        case 13:
            ShowMessageDialog(d->hwnd, L"提示", L"可用变量：\r\n%应用名%  %包名%  %版本名%  %版本号%  %加固%");
            return;
        case 14:
            SaveOptionsDialog(d);
            return;
        }
    }
}

static void SaveOptionsDialog(DlgState* d) {
    wchar_t b1[1024] = {}, b2[512] = {}, b3[1024] = {};
    GetWindowTextW(d->edJdk, b1, 1024);
    GetWindowTextW(d->edLang, b2, 512);
    GetWindowTextW(d->edName, b3, 1024);
    std::wstring jdk = TrimW(b1), lang = TrimW(b2), name = TrimW(b3);
    if (!jdk.empty()) {
        if (!FileExists(jdk + L"\\bin\\keytool.exe") && !FileExists(jdk + L"\\keytool.exe")) {
            ShowMessageDialog(d->hwnd, L"提示", L"keytool.exe文件没找到，请重新选择Java目录");
            return;
        }
    }
    if (lang.empty()) lang = L"zh_CN";
    if (name.empty()) name = L"%应用名%-v%版本名%";
    bool oldRel = g.cfg.relation;
    if (d->optAssoc || oldRel) {
        if (!RegisterAssociation(d->optAssoc)) {
            ShowMessageDialog(d->hwnd, L"错误",
                d->optAssoc ? L"关联文件失败，请给予管理员权限后重试" : L"取消关联文件失败，请给予管理员权限后重试");
            d->optAssoc = oldRel;
            InvalidateRect(d->hwnd, nullptr, FALSE);
            return;
        }
    }
    g.cfg.jdkDir = jdk;
    g.cfg.lang = lang;
    g.cfg.defaultName = name;
    g.cfg.relation = d->optAssoc;
    SaveSettings();
    RefreshDataFiles();
    if (g.loaded) {
        SelectLocaleFromConfig();
        std::wstring h = DetectHardening(g.info.nativeLibs, g.soText);
        g.hardeningText = h.empty() ? L"没有加固或未知加固" : h;
        InvalidateMain();
    }
    DestroyWindow(d->hwnd);
}

static int RunModalDialog(DlgState* d, HWND owner) {
    d->dpi = g.dpi;
    RECT own{};
    if (owner) GetWindowRect(owner, &own);
    int w = MulDiv(d->w, (int)d->dpi, 96), h = MulDiv(d->h, (int)d->dpi, 96);
    int x = own.left + ((own.right - own.left) - w) / 2;
    int y = own.top + ((own.bottom - own.top) - h) / 2;
    HWND ref = owner ? owner : g.hwnd;
    if (ref) {
        HMONITOR mon = MonitorFromWindow(ref, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(mon, &mi);
        if (x < mi.rcWork.left) x = mi.rcWork.left;
        if (y < mi.rcWork.top) y = mi.rcWork.top;
        if (x + w > mi.rcWork.right) x = mi.rcWork.right - w;
        if (y + h > mi.rcWork.bottom) y = mi.rcWork.bottom - h;
    } else {
        x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
        y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    }
    HWND dlg = CreateWindowExW(0, WND_DLG, L"", WS_POPUP, x, y, w, h, owner, nullptr, g.hInst, d);
    if (!dlg) {
        delete d;
        return 0;
    }
    d->hwnd = dlg;
    if (owner) EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetForegroundWindow(dlg);
    SetFocus(dlg);
    MSG msg;
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE &&
            (msg.hwnd == dlg || IsChild(dlg, msg.hwnd))) {
            DestroyWindow(dlg);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    int result = d->result;
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    delete d;
    return result;
}

// ---------- dialog factories ----------
static void ShowMessageDialog(HWND owner, const std::wstring& title, const std::wstring& body, int w, int h) {
    DlgState* d = new DlgState();
    d->kind = DLG_MSG;
    d->w = w;
    d->h = h;
    d->title = title;
    d->body = body;
    AddDlgButton(d, 1, L"确定", w - 5 - 70, h - 4 - 26, 70, 26);
    RunModalDialog(d, owner);
}

static void ShowTimeTipDialog() {
    if (!g.loaded) return;
    DlgState* d = new DlgState();
    d->kind = DLG_TIP;
    d->w = 361;
    d->h = 143;
    d->title = L"提示";
    d->text1 = L"apk打包时间：" + g.info.buildTime;
    d->text2 = L"程序读取清单文件生成时间，不一定为最终apk打包时间";
    d->hasCopy = true;
    d->copyText = g.info.buildTime;
    AddDlgButton(d, 1, L"确定", 286, 113, 70, 26);
    AddDlgButton(d, 2, L"复制时间", 211, 113, 70, 26);
    RunModalDialog(d, g.hwnd);
}

static void ShowMd5TipDialog() {
    if (!g.loaded) return;
    DlgState* d = new DlgState();
    d->kind = DLG_TIP;
    d->w = 312;
    d->h = 143;
    d->title = L"提示";
    d->text1 = L"文件MD5: " + g.info.md5;
    d->hasCopy = true;
    d->copyText = g.info.md5;
    AddDlgButton(d, 1, L"确定", 237, 113, 70, 26);
    AddDlgButton(d, 2, L"复制MD5", 162, 113, 70, 26);
    RunModalDialog(d, g.hwnd);
}

static void ShowMoreDialog() {
    if (!g.loaded) return;
    const auto& a = g.info;
    std::wstring s;
    s += L"最低兼容安卓版本：" + std::to_wstring(a.minSdk);
    {
        const wchar_t* v = AndroidVersionName(a.minSdk);
        if (*v) s += L"(Android" + std::wstring(v) + L")";
    }
    s += L"\r\n";
    s += L"最优支持安卓版本：" + std::to_wstring(a.targetSdk);
    {
        const wchar_t* v = AndroidVersionName(a.targetSdk);
        if (*v) s += L"(Android" + std::wstring(v) + L")";
    }
    s += L"\r\n";
    s += L"支持屏幕大小：" + a.screens + L"\r\n";
    s += L"启动activity：" + a.launchActivity + L"\r\n";
    {
        const auto& toks = a.aaptLocales.empty() ? a.locales : a.aaptLocales;
        std::wstring raw = JoinQuoted(toks), langs;
        langs.reserve(raw.size() + 8);
        for (wchar_t c : raw) {
            if (c == L'\r' || c == L'\n') continue;
            if (c < 0x20) { langs += L"\r\n"; continue; }
            langs.push_back(c);
        }
        s += L"支持语言：" + langs + L"\r\n";
    }
    s += L"支持平台： " + JoinQuoted(a.abis);
    DlgState* d = new DlgState();
    d->kind = DLG_MORE;
    d->w = 412;
    d->h = 182;
    d->title = L"更多信息";
    d->titleIcon = true;
    d->body = s;
    AddDlgButton(d, 1, L"确定", 320, 150, 80, 24);
    RunModalDialog(d, g.hwnd);
}

static void ShowSignatureDialog() {
    if (!g.loaded) return;
    std::wstring s = L"所有者：发布者：证书MD5：证书SHA1：证书SHA256：序列号：有效期：";
    DlgState* d = new DlgState();
    d->kind = DLG_SIGN;
    d->w = 412;
    d->h = 182;
    d->title = L"签名信息";
    d->titleIcon = true;
    d->body = s;
    AddDlgButton(d, 1, L"确定", 320, 145, 80, 24);
    RunModalDialog(d, g.hwnd);
}

static void ShowPermissionDialog() {
    if (!g.loaded) return;
    RefreshDataFiles();
    DlgState* d = new DlgState();
    d->kind = DLG_PERM;
    d->w = 542;
    d->h = 382;
    d->title = L"详细权限";
    for (const auto& p : g.info.permissions) {
        PermRow r;
        r.full = p;
        size_t dot = p.find_last_of(L'.');
        r.shortName = dot == std::wstring::npos ? p : p.substr(dot + 1);
        bool found = false;
        for (const auto& kv : g.permList) {
            if (kv.first == p) {
                r.cn = kv.second.cn;
                r.comment = kv.second.comment;
                found = true;
                break;
            }
        }
        if (!found) {
            r.cn = L"未知权限";
            r.comment = L"未知权限";
        }
        d->rows.push_back(r);
    }
    AddDlgButton(d, 1, L"确定", 450, 350, 80, 25);
    RunModalDialog(d, g.hwnd);
}

static void ShowOptionsDialog() {
    RefreshDataFiles();
    DlgState* d = new DlgState();
    d->kind = DLG_OPTIONS;
    d->w = 452;
    d->h = 302;
    d->title = L"选项";
    d->titleIcon = true;
    d->optAssoc = g.cfg.relation;
    AddDlgButton(d, 10, L"浏览", 374, 68, 72, 24);
    AddDlgButton(d, 11, L"编辑", 374, 108, 72, 24);
    AddDlgButton(d, 12, L"编辑", 374, 139, 72, 24);
    AddDlgButton(d, 13, L"。。。", 390, 204, 56, 24);
    AddDlgButton(d, 14, L"保存", 366, 256, 80, 32);
    RunModalDialog(d, g.hwnd);
}

static void ShowAboutDialog() {
    DlgState* d = new DlgState();
    d->kind = DLG_ABOUT;
    d->w = 302;
    d->h = 143;
    d->title = L"关于";
    AddDlgButton(d, 1, L"确定", 152, 113, 70, 26);
    AddDlgButton(d, 3, L"主页", 227, 113, 70, 26);
    RunModalDialog(d, g.hwnd);
}

// ---------- load pipeline ----------
static void InvalidateMain() {
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

static void UpdateLabelShown() {
    if (!g.loaded) {
        g.labelShown.clear();
        return;
    }
    if (g.comboIdx > 0 && g.comboIdx < (int)g.comboItems.size())
        g.labelShown = g.info.LabelForLocale(g.comboItems[g.comboIdx]);
    else
        g.labelShown = g.info.LabelForLocale(L"");
}

static void SelectLocaleFromConfig() {
    g.comboIdx = 0;
    if (!g.cfg.lang.empty()) {
        for (size_t i = 1; i < g.comboItems.size(); i++) {
            if (_wcsicmp(g.comboItems[i].c_str(), g.cfg.lang.c_str()) == 0) {
                g.comboIdx = (int)i;
                break;
            }
        }
    }
    UpdateLabelShown();
}

struct LoadCtx {
    HWND hwnd;
    std::wstring path;
    int gen;
    int iconSize;
};

struct LoadResult {
    apkcore::ApkInfo info;
    apkcore::RasterImage img;
    bool hasImg = false;
    bool ok = false;
};

static void PostStatus(HWND hwnd, int gen, const std::wstring& s) {
    PostMessageW(hwnd, WM_APK_STATUS, (WPARAM)gen, (LPARAM)new std::wstring(s));
}

struct Md5ProgressCtx {
    HWND hwnd;
    int gen;
};

static void Md5Progress(int pct, void* ctx) {
    Md5ProgressCtx* c = (Md5ProgressCtx*)ctx;
    PostStatus(c->hwnd, c->gen, L"读取MD5：" + std::to_wstring(pct) + L"%");
}

static DWORD WINAPI LoadThread(LPVOID param) {
    std::unique_ptr<LoadCtx> ctx((LoadCtx*)param);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LoadResult* res = new LoadResult();
    if (apkcore::ReadApkInfo(ctx->path, res->info)) {
        res->ok = true;
        Md5ProgressCtx mc{ ctx->hwnd, ctx->gen };
        PostStatus(ctx->hwnd, ctx->gen, L"读取MD5：0%");
        res->info.md5 = apkcore::ComputeFileMd5(ctx->path, Md5Progress, &mc);
        res->hasImg = apkcore::ExtractLauncherIcon(ctx->path, ctx->iconSize, res->img);
    }
    CoUninitialize();
    PostMessageW(ctx->hwnd, WM_APK_LOADED, (WPARAM)ctx->gen, (LPARAM)res);
    return 0;
}

static void LoadFile(const std::wstring& path) {
    if (!g.hwnd) return;
    g.loadGen++;
    g.loading = true;
    g.loaded = false;
    g.currentPath = path;
    g.status = L"正在读取文件信息";
    g.comboItems.clear();
    g.comboItems.push_back(L"默认");
    g.comboIdx = 0;
    g.labelShown.clear();
    g.hardeningText.clear();
    if (g.iconBmp) {
        DeleteObject(g.iconBmp);
        g.iconBmp = nullptr;
    }
    InvalidateMain();
    LoadCtx* ctx = new LoadCtx{ g.hwnd, path, g.loadGen, std::max(32, S(128)) };
    HANDLE th = CreateThread(nullptr, 0, LoadThread, ctx, 0, nullptr);
    if (th) CloseHandle(th);
    else delete ctx;
}

static void ApplyLoaded(LoadResult* r) {
    g.loading = false;
    if (!r->ok) {
        g.loaded = false;
        g.status = L"读取失败";
        g.comboItems.clear();
        g.comboItems.push_back(L"默认");
        g.comboIdx = 0;
        g.labelShown.clear();
        g.hardeningText.clear();
        delete r;
        InvalidateMain();
        return;
    }
    g.info = r->info;
    g.loaded = true;
    g.comboItems.clear();
    g.comboItems.push_back(L"默认");
    for (const auto& loc : g.info.locales) {
        if (!loc.empty() && loc != L"--") g.comboItems.push_back(loc);
    }
    SelectLocaleFromConfig();
    std::wstring h = DetectHardening(g.info.nativeLibs, g.soText);
    g.hardeningText = h.empty() ? L"没有加固或未知加固" : h;
    if (g.iconBmp) {
        DeleteObject(g.iconBmp);
        g.iconBmp = nullptr;
    }
    if (r->hasImg) {
        g.iconBmp = apkcore::CreateBitmapFromImage(r->img);
        g.iconW = r->img.width;
        g.iconH = r->img.height;
    }
    g.status = L"所有信息读取完成";
    delete r;
    InvalidateMain();
}

// ---------- hit testing ----------
static int HitTestClient(int px, int py) {
    int x = MulDiv(px, 96, (int)g.dpi), y = MulDiv(py, 96, (int)g.dpi);
    if (y < 32) {
        if (x >= 388 && x < 417) return HIT_TITLE_MENU;
        if (x >= 417 && x < 445) return HIT_TITLE_MIN;
        if (x >= 445 && x < CARD_W) return HIT_TITLE_CLOSE;
        return HIT_NONE;
    }
    if (x >= 198 && x < 276 && y >= 37 && y < 58) return HIT_COMBO;
    for (int i = 0; i < 5; i++) {
        if (x >= 443 && x < 466 && y >= 36 + 24 * i && y < 58 + 24 * i) return HIT_COPY0 + i;
    }
    if (y >= 164 && y < CARD_H) {
        if (x >= 14 && x < 38) return HIT_TB_FLOPPY;
        if (x >= 38 && x < 60) return HIT_TB_BOX;
        if (x >= 60 && x < 86) return HIT_TB_MAG;
        if (x >= 345 && x < 369) return HIT_TB_CLOCK;
        if (x >= 369 && x < 393) return HIT_TB_DOC;
        if (x >= 393 && x < 417) return HIT_TB_PENCIL;
        if (x >= 417 && x < 441) return HIT_TB_STAR;
        if (x >= 441 && x < 468) return HIT_TB_PLUS;
    }
    return HIT_NONE;
}

static std::wstring RowValue(int i) {
    switch (i) {
    case 0: return g.labelShown;
    case 1: return g.info.package;
    case 2: return g.info.versionName;
    case 3: return std::to_wstring(g.info.versionCode);
    case 4: return g.hardeningText;
    }
    return L"";
}

static void CopyRow(int i) {
    if (!g.loaded) return;
    CopyClipboard(g.hwnd, RowValue(i));
}

// ---------- popup menus ----------
static void ShowTitleMenu() {
    POINT pt{ S(390), S(33) };
    ClientToScreen(g.hwnd, &pt);
    std::vector<MenuItem> items = {
        { CMD_OPTIONS, L"选项" },
        { CMD_HOME, L"主页" },
        { CMD_ABOUT, L"关于..." },
    };
    int cmd = RunPopupMenu(g.hwnd, items, pt.x, pt.y, (int)g.dpi, 0, 106);
    if (cmd) HandleCommand(cmd);
}

static void ShowFloppyMenu() {
    POINT pt{ S(12), S(166) };
    ClientToScreen(g.hwnd, &pt);
    std::vector<MenuItem> items = {
        { CMD_RENAME, L"自定义改名" },
        { CMD_SAVE_CUSTOM, L"自定义另存为" },
        { CMD_SAVE_APPNAME, L"应用名另存" },
        { CMD_SAVE_PKGNAME, L"包名另存" },
        { CMD_SAVE_ORIG, L"另存为" },
    };
    int estH = S((int)items.size() * 24 + 5);
    int cmd = RunPopupMenu(g.hwnd, items, pt.x, pt.y - estH, (int)g.dpi, 3);
    if (cmd) HandleCommand(cmd);
}

static void ShowBoxMenu() {
    POINT pt{ S(36), S(166) };
    ClientToScreen(g.hwnd, &pt);
    std::vector<MenuItem> items = {
        { CMD_TOOL_EXTRACT, L"资源提取" },
        { CMD_TOOL_BATCH, L"批量管理" },
        { CMD_TOOL_AAPT, L"aapt命令工具" },
        { CMD_TOOL_KEYTOOL, L"keytool工具" },
    };
    int estH = S((int)items.size() * 24 + 2);
    int cmd = RunPopupMenu(g.hwnd, items, pt.x, pt.y - estH, (int)g.dpi);
    if (cmd) HandleCommand(cmd);
}

struct SearchEntry {
    const wchar_t* url;
    int arg; // 0=package, 1=label, 2=none
};

static const SearchEntry kSearch[] = {
    { L"https://play.google.com/store/apps/details?id=", 0 },
    { L"https://play.google.com/store/search?q=", 1 },
    { L"https://www.coolapk.com/apk/", 0 },
    { L"https://www.coolapk.com/search?q=", 1 },
    { L"http://app.mi.com/details?id=", 0 },
    { L"http://app.mi.com/search?keywords=", 1 },
    { L"http://zhushou.360.cn/search/index/?kw=", 1 },
    { L"https://android.myapp.com/myapp/detail.htm?apkName=", 0 },
    { L"https://android.myapp.com/myapp/search.htm?kw=", 1 },
    { L"https://www.25pp.com/android/search_app/", 2 },
    { L"https://shouji.baidu.com/s?wd=", 1 },
};

static const wchar_t* kSearchNames[] = {
    L"Google Play直达",
    L"Google Play搜索",
    L"酷安直达",
    L"酷安搜索",
    L"小米直达",
    L"小米搜索",
    L"360应用搜索",
    L"应用宝直达",
    L"应用宝搜索",
    L"PP助手搜索",
    L"百度手机助手搜索",
};

static void ShowMagnifierMenu() {
    POINT pt{ S(58), S(166) };
    ClientToScreen(g.hwnd, &pt);
    std::vector<MenuItem> items;
    int n = (int)(sizeof(kSearch) / sizeof(kSearch[0]));
    for (int i = 0; i < n; i++) items.push_back({ CMD_SEARCH_FIRST + i, kSearchNames[i] });
    int estH = S((int)items.size() * 24 + 2);
    int cmd = RunPopupMenu(g.hwnd, items, pt.x, pt.y - estH, (int)g.dpi);
    if (cmd) HandleCommand(cmd);
}

// ---------- actions ----------
static std::wstring EnsureApkExt(std::wstring name) {
    if (name.empty()) name = L"untitled";
    if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 4, L".apk") != 0) name += L".apk";
    return name;
}

static void DoRename() {
    if (!g.loaded) return;
    std::wstring name = EnsureApkExt(FormatSaveName(g.cfg.defaultName));
    std::wstring dir = DirOf(g.currentPath);
    std::wstring target = dir + L"\\" + name;
    if (_wcsicmp(target.c_str(), g.currentPath.c_str()) == 0) return;
    if (!MoveFileW(g.currentPath.c_str(), target.c_str())) {
        ShowMessageDialog(g.hwnd, L"提示", L"更名失败");
        return;
    }
    LoadFile(target);
}

enum SaveMode { SAVE_CUSTOM, SAVE_APPNAME, SAVE_PKGNAME, SAVE_ORIG };

static void DoSaveAs(SaveMode mode) {
    if (!g.loaded) return;
    std::wstring folder;
    if (!PickFolder(g.hwnd, L"选择保存目录", folder)) return;
    std::wstring name;
    if (mode == SAVE_ORIG) {
        name = BaseName(g.currentPath);
    } else {
        if (mode == SAVE_CUSTOM) name = FormatSaveName(g.cfg.defaultName);
        else if (mode == SAVE_APPNAME) name = SanitizeFile(g.labelShown);
        else name = SanitizeFile(g.info.package);
        name = EnsureApkExt(name);
    }
    std::wstring target = folder + L"\\" + name;
    if (_wcsicmp(target.c_str(), g.currentPath.c_str()) == 0) {
        ShowMessageDialog(g.hwnd, L"提示", L"另存为成功");
        return;
    }
    if (CopyFileW(g.currentPath.c_str(), target.c_str(), FALSE)) {
        ShowMessageDialog(g.hwnd, L"提示", L"另存为成功");
    } else {
        ShowMessageDialog(g.hwnd, L"提示", L"文件另存为失败");
    }
}

static void DoExtract() {
    if (!g.loaded) return;
    std::wstring folder;
    if (!PickFolder(g.hwnd, L"选择保存目录", folder)) return;
    int count = 0;
    if (apkcore::ExtractApkZip(g.currentPath, folder, &count)) {
        wchar_t buf[128];
        swprintf(buf, 128, L"资源提取完成，共提取 %d 个文件", count);
        ShowMessageDialog(g.hwnd, L"提示", buf);
    } else {
        ShowMessageDialog(g.hwnd, L"提示", L"资源提取失败");
    }
}

static void DoBatchTool() {
    std::wstring exe = g.exeDir + L"\\ApkBatchTool.exe";
    if (FileExists(exe)) {
        std::wstring arg = g.loaded ? (L"\"" + g.currentPath + L"\"") : L"";
        ShellExecuteW(g.hwnd, L"open", exe.c_str(), arg.empty() ? nullptr : arg.c_str(), g.exeDir.c_str(), SW_SHOWNORMAL);
    } else {
        ShowMessageDialog(g.hwnd, L"提示", L"未找到 ApkBatchTool.exe");
    }
}

static void LaunchCmdTool(const std::wstring& tool) {
    std::wstring pathVal = L"%PATH%";
    if (!g.cfg.jdkDir.empty()) {
        std::wstring jb = g.cfg.jdkDir;
        if (jb.find(L' ') != std::wstring::npos) pathVal = L"\"" + jb + L"\\bin\";%PATH%";
        else pathVal = jb + L"\\bin;%PATH%";
    }
    std::wstring args = L"/k \"set PATH=" + pathVal + L" && cd /d \"" + g.exeDir + L"\" && " + tool + L"\"";
    ShellExecuteW(g.hwnd, L"open", L"cmd.exe", args.c_str(), g.exeDir.c_str(), SW_SHOWNORMAL);
}

static void DoSearch(int idx) {
    int n = (int)(sizeof(kSearch) / sizeof(kSearch[0]));
    if (idx < 0 || idx >= n) return;
    if (kSearch[idx].arg != 2 && !g.loaded) return;
    std::wstring url = kSearch[idx].url;
    if (kSearch[idx].arg == 0) url += g.info.package;
    else if (kSearch[idx].arg == 1) url += UrlEncode(g.labelShown);
    OpenUrl(url);
}

static void HandleCommand(int id) {
    switch (id) {
    case CMD_OPTIONS: ShowOptionsDialog(); break;
    case CMD_HOME: OpenUrl(L"https://apk.ghpym.com"); break;
    case CMD_ABOUT: ShowAboutDialog(); break;
    case CMD_RENAME: DoRename(); break;
    case CMD_SAVE_CUSTOM: DoSaveAs(SAVE_CUSTOM); break;
    case CMD_SAVE_APPNAME: DoSaveAs(SAVE_APPNAME); break;
    case CMD_SAVE_PKGNAME: DoSaveAs(SAVE_PKGNAME); break;
    case CMD_SAVE_ORIG: DoSaveAs(SAVE_ORIG); break;
    case CMD_TOOL_EXTRACT: DoExtract(); break;
    case CMD_TOOL_BATCH: DoBatchTool(); break;
    case CMD_TOOL_AAPT: LaunchCmdTool(L"aapt"); break;
    case CMD_TOOL_KEYTOOL: LaunchCmdTool(L"keytool"); break;
    default:
        if (id >= CMD_SEARCH_FIRST && id < CMD_SEARCH_FIRST + 11) DoSearch(id - CMD_SEARCH_FIRST);
        break;
    }
}

// ---------- main window painting ----------
static void PaintMain(HDC dc, int W, int H) {
    FillRectColor(dc, 0, 0, W, H, RGB(255, 255, 255));
    int hit = g.hover;
    DrawIconEx(dc, S(14), S(7), g.hIconApp, S(16), S(16), 0, nullptr, DI_NORMAL);
    DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), L"APK Messenger",
                 RECT{ S(37), S(3), S(360), S(30) }, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (hit == HIT_TITLE_MENU) FillRectColor(dc, S(388), S(3), S(29), S(28), RGB(232, 232, 232));
    else if (hit == HIT_TITLE_MIN) FillRectColor(dc, S(417), S(3), S(28), S(28), RGB(232, 232, 232));
    DrawTriangle(dc, S(398), S(13), S(407), S(13), S(403), S(18), RGB(116, 116, 116));
    FillRectColor(dc, S(426), S(18), S(9), S(2), RGB(116, 116, 116));
    {
        COLORREF cc = (hit == HIT_TITLE_CLOSE) ? RGB(235, 80, 80) : RGB(116, 116, 116);
        int pw = std::max(1, S(1));
        DrawLine(dc, S(453), S(13), S(462), S(22), cc, pw);
        DrawLine(dc, S(462), S(13), S(453), S(22), cc, pw);
    }
    if (g.loaded && g.iconBmp) {
        HDC src = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(src, g.iconBmp);
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        AlphaBlend(dc, S(11), S(36), S(128), S(128), src, 0, 0, g.iconW, g.iconH, bf);
        SelectObject(src, old);
        DeleteDC(src);
    } else {
        DrawBmp(dc, g.bmPhone, S(20), S(39), S(109), S(121));
    }
    {
        int cx = S(198), cy = S(37), cw = S(78), ch = S(21);
        FillRectColor(dc, cx, cy, cw, ch, RGB(255, 255, 255));
        FrameRectColor(dc, cx, cy, cw, ch, RGB(171, 189, 198), std::max(1, S(1)));
        std::wstring txt = (g.loaded && g.comboIdx >= 0 && g.comboIdx < (int)g.comboItems.size())
                               ? g.comboItems[g.comboIdx]
                               : L"默认";
        DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), txt,
                     RECT{ S(206), S(37), S(257), S(58) },
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawTriangle(dc, S(259), S(44), S(268), S(44), S(263), S(49), RGB(110, 110, 110));
    }
    static const wchar_t* labels[5] = { L"应用名：", L"包名：", L"版本名：", L"版本号：", L"加固：" };
    static const wchar_t* hints[5] = {
        L"显示安卓文件软件安装名称",
        L"包名为安卓程序唯一标识符",
        L"版本名一般用来区分版本",
        L"版本号用于内部区分",
        L"能识别几乎所有加固，支持自定义",
    };
    for (int i = 0; i < 5; i++) {
        int cy = 46 + 24 * i;
        DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), labels[i],
                     RECT{ S(145), S(cy - 10), S(197), S(cy + 10) },
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        std::wstring v = g.loaded ? RowValue(i) : std::wstring(hints[i]);
        RECT vr{ S(i == 0 ? 286 : 201), S(cy - 10), S(444), S(cy + 10) };
        DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), v, vr,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (hit == HIT_COPY0 + i)
            FillRectColor(dc, S(444), S(38 + 24 * i), S(24), S(20), RGB(229, 241, 251));
        DrawBmp(dc, g.bmCopy, S(447), S(40 + 24 * i), S(14), S(16));
    }
    struct TbItem {
        const BmpRes* bm;
        int x, y;
        int hit;
    };
    TbItem tbs[] = {
        { &g.bmFloppy, 17, 170, HIT_TB_FLOPPY },
        { &g.bmBox, 41, 170, HIT_TB_BOX },
        { &g.bmMagnifier, 63, 168, HIT_TB_MAG },
        { &g.bmClock, 348, 169, HIT_TB_CLOCK },
        { &g.bmDoc, 373, 168, HIT_TB_DOC },
        { &g.bmPencil, 398, 169, HIT_TB_PENCIL },
        { &g.bmStar, 421, 170, HIT_TB_STAR },
        { &g.bmPlus, 445, 171, HIT_TB_PLUS },
    };
    for (const auto& tb : tbs) {
        if (!tb.bm->bm) continue;
        if (hit == tb.hit)
            FillRectColor(dc, S(tb.x - 3), S(tb.y - 3), S(tb.bm->w + 6), S(tb.bm->h + 6), RGB(229, 241, 251));
        DrawBmp(dc, *tb.bm, S(tb.x), S(tb.y), S(tb.bm->w), S(tb.bm->h));
    }
    DrawTextRect(dc, g.fontMain, RGB(0, 0, 0), g.status,
                 RECT{ S(145), S(168), S(344), S(190) },
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

// ---------- main window ----------
static void ReloadIconForDpi() {
    if (!g.loaded || g.currentPath.empty()) return;
    apkcore::RasterImage img;
    if (apkcore::ExtractLauncherIcon(g.currentPath, std::max(32, S(128)), img)) {
        HBITMAP nb = apkcore::CreateBitmapFromImage(img);
        if (nb) {
            if (g.iconBmp) DeleteObject(g.iconBmp);
            g.iconBmp = nb;
            g.iconW = img.width;
            g.iconH = img.height;
        }
    }
}

static void UpdateWindowIconsForDpi() {
    if (g.hIconApp) DestroyIcon(g.hIconApp);
    g.hIconApp = (HICON)LoadImageW(g.hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, S(16), S(16), LR_DEFAULTCOLOR);
    if (!g.hIconApp)
        g.hIconApp = (HICON)LoadImageW(g.hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
}

// ---------- main window drop shadow ----------
static void BoxBlurAlpha(const std::vector<int>& src, std::vector<int>& dst, int w, int h, int rad) {
    int d = 2 * rad + 1;
    std::vector<int> tmp((size_t)w * h, 0);
    for (int y = 0; y < h; y++) {
        const int* row = &src[(size_t)y * w];
        int sum = 0;
        for (int k = 0; k <= rad && k < w; k++) sum += row[k];
        for (int x = 0; x < w; x++) {
            tmp[(size_t)y * w + x] = sum / d;
            int out = x - rad, in = x + rad + 1;
            if (out >= 0) sum -= row[out];
            if (in < w) sum += row[in];
        }
    }
    dst.assign((size_t)w * h, 0);
    for (int x = 0; x < w; x++) {
        int sum = 0;
        for (int k = 0; k <= rad && k < h; k++) sum += tmp[(size_t)k * w + x];
        for (int y = 0; y < h; y++) {
            dst[(size_t)y * w + x] = sum / d;
            int out = y - rad, in = y + rad + 1;
            if (out >= 0) sum -= tmp[(size_t)out * w + x];
            if (in < h) sum += tmp[(size_t)in * w + x];
        }
    }
}

static void ApplyMainShadow(HWND owner, unsigned dpi) {
    if (!g.shadow) return;
    RECT rc{};
    if (!GetWindowRect(owner, &rc)) return;
    int W = rc.right - rc.left, H = rc.bottom - rc.top;
    if (W <= 0 || H <= 0) return;
    int M = std::max(4, ScaleDpi(16, (int)dpi));
    int off = std::max(1, ScaleDpi(4, (int)dpi));
    int rad = std::max(1, ScaleDpi(5, (int)dpi));
    int SW = W + 2 * M, SH = H + 2 * M;
    if (SW > 8192 || SH > 8192) return;
    std::vector<int> a((size_t)SW * SH, 0), b;
    int rx0 = M + off, ry0 = M + off;
    for (int y = ry0; y < ry0 + H && y < SH; y++) {
        int* row = &a[(size_t)y * SW];
        for (int x = rx0; x < rx0 + W && x < SW; x++) row[x] = 255;
    }
    BoxBlurAlpha(a, b, SW, SH, rad);
    BoxBlurAlpha(b, a, SW, SH, rad);
    const int maxA = 130;
    std::vector<uint32_t> bits((size_t)SW * SH, 0);
    for (int y = 0; y < SH; y++) {
        for (int x = 0; x < SW; x++) {
            if (x >= M && x < M + W && y >= M && y < M + H) continue;
            int al = a[(size_t)y * SW + x] * maxA / 255;
            if (al > 0) bits[(size_t)y * SW + x] = ((uint32_t)al << 24);
        }
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = SW;
    bi.bmiHeader.biHeight = -SH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    void* dibBits = nullptr;
    HBITMAP hbmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    if (hbmp && dibBits) {
        memcpy(dibBits, bits.data(), (size_t)SW * SH * sizeof(uint32_t));
        HGDIOBJ old = SelectObject(mem, hbmp);
        SIZE sz{ SW, SH };
        POINT src{ 0, 0 };
        POINT dst{ rc.left - M, rc.top - M };
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(g.shadow, nullptr, &dst, &sz, mem, &src, 0, &bf, ULW_ALPHA);
        SelectObject(mem, old);
    }
    if (hbmp) DeleteObject(hbmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    g.shadowMargin = M;
}

static void SyncMainShadowPos() {
    if (!g.shadow || !g.hwnd) return;
    RECT rc{};
    if (!GetWindowRect(g.hwnd, &rc)) return;
    SetWindowPos(g.shadow, nullptr, rc.left - g.shadowMargin, rc.top - g.shadowMargin, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
}

static void ShowMainShadow(bool show) {
    if (!g.shadow) return;
    if (show) {
        SyncMainShadowPos();
        ShowWindow(g.shadow, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(g.shadow, SW_HIDE);
    }
}

static void CreateMainShadow(HWND owner) {
    g.shadow = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                               WND_SHADOW, L"", WS_POPUP, 0, 0, 0, 0, owner, nullptr, g.hInst, nullptr);
    if (!g.shadow) return;
    ApplyMainShadow(owner, g.dpi);
}

static LRESULT CALLBACK MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g.hwnd = h;
        DragAcceptFiles(h, TRUE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(h, &ps);
        RECT rc{};
        GetClientRect(h, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ ob = SelectObject(mem, bmp);
        PaintMain(mem, rc.right, rc.bottom);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(h, &pt);
        if (pt.y < S(32)) {
            int a = HitTestClient(pt.x, pt.y);
            if (a == HIT_NONE) return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, h, 0 };
        TrackMouseEvent(&tme);
        int hit = HitTestClient(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (hit != g.hover) {
            g.hover = hit;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g.hover != HIT_NONE) {
            g.hover = HIT_NONE;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOVE:
        SyncMainShadowPos();
        return 0;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            if (g.shadow) ShowWindow(g.shadow, SW_HIDE);
        } else if (g.shadow && IsWindowVisible(h)) {
            ShowMainShadow(true);
        }
        return 0;
    case WM_SHOWWINDOW:
        if (g.shadow) {
            if (wp) ShowMainShadow(true);
            else ShowWindow(g.shadow, SW_HIDE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int hit = HitTestClient(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (hit == HIT_TITLE_MENU || hit == HIT_COMBO || hit == HIT_TB_FLOPPY ||
            hit == HIT_TB_BOX || hit == HIT_TB_MAG) {
            g.pressHit = hit;
            return 0;
        }
        g.pressHit = HIT_NONE;
        switch (hit) {
        case HIT_TITLE_MIN: ShowWindow(h, SW_MINIMIZE); break;
        case HIT_TITLE_CLOSE: PostMessageW(h, WM_CLOSE, 0, 0); break;
        case HIT_COPY0:
        case HIT_COPY1:
        case HIT_COPY2:
        case HIT_COPY3:
        case HIT_COPY4:
            CopyRow(hit - HIT_COPY0);
            break;
        case HIT_TB_CLOCK: ShowTimeTipDialog(); break;
        case HIT_TB_DOC: ShowMd5TipDialog(); break;
        case HIT_TB_PENCIL: ShowSignatureDialog(); break;
        case HIT_TB_STAR: ShowPermissionDialog(); break;
        case HIT_TB_PLUS: ShowMoreDialog(); break;
        default: break;
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int hit = HitTestClient(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        int opener = g.pressHit;
        g.pressHit = HIT_NONE;
        if (opener != HIT_NONE && hit == opener) {
            switch (opener) {
            case HIT_TITLE_MENU: ShowTitleMenu(); break;
            case HIT_COMBO:
                if (!g.loading) {
                    int idx = RunComboPopup();
                    if (idx >= 0) {
                        g.comboIdx = idx;
                        UpdateLabelShown();
                        InvalidateRect(h, nullptr, FALSE);
                    }
                }
                break;
            case HIT_TB_FLOPPY: ShowFloppyMenu(); break;
            case HIT_TB_BOX: ShowBoxMenu(); break;
            case HIT_TB_MAG: ShowMagnifierMenu(); break;
            }
        }
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hd = (HDROP)wp;
        wchar_t path[MAX_PATH] = {};
        if (DragQueryFileW(hd, 0, path, MAX_PATH) > 0) {
            DWORD attr = GetFileAttributesW(path);
            if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) LoadFile(path);
        }
        DragFinish(hd);
        return 0;
    }
    case WM_DPICHANGED: {
        unsigned dpi = HIWORD(wp);
        if (dpi == 0) dpi = 96;
        g.dpi = dpi;
        CreateFonts(dpi);
        UpdateWindowIconsForDpi();
        RECT* r = (RECT*)lp;
        SetWindowPos(h, nullptr, r->left, r->top, S(CARD_W), S(CARD_H), SWP_NOZORDER | SWP_NOACTIVATE);
        ApplyMainShadow(h, dpi);
        ReloadIconForDpi();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_APK_STATUS: {
        int gen = (int)wp;
        std::wstring* s = (std::wstring*)lp;
        if (s && gen == g.loadGen) {
            g.status = *s;
            InvalidateMain();
        }
        delete s;
        return 0;
    }
    case WM_APK_LOADED: {
        int gen = (int)wp;
        LoadResult* r = (LoadResult*)lp;
        if (r && gen == g.loadGen) ApplyLoaded(r);
        else delete r;
        return 0;
    }
    case WM_CLOSE:
        g.loadGen++;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (g.shadow) {
            DestroyWindow(g.shadow);
            g.shadow = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        g.hwnd = nullptr;
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void RegisterClasses(HINSTANCE hInst) {
    int cx = GetSystemMetrics(SM_CXICON), cy = GetSystemMetrics(SM_CYICON);
    int sx = GetSystemMetrics(SM_CXSMICON), sy = GetSystemMetrics(SM_CYSMICON);
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = 0;
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = WND_MAIN;
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, sx, sy, LR_DEFAULTCOLOR);
    RegisterClassExW(&wc);

    WNDCLASSEXW sc{ sizeof(sc) };
    sc.lpfnWndProc = DefWindowProcW;
    sc.hInstance = hInst;
    sc.lpszClassName = WND_SHADOW;
    RegisterClassExW(&sc);

    WNDCLASSEXW pc{ sizeof(pc) };
    pc.style = CS_DROPSHADOW;
    pc.lpfnWndProc = MenuProc;
    pc.hInstance = hInst;
    pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pc.lpszClassName = WND_MENU;
    RegisterClassExW(&pc);

    pc.lpfnWndProc = ComboProc;
    pc.lpszClassName = WND_COMBO;
    RegisterClassExW(&pc);

    pc.lpfnWndProc = DlgProc;
    pc.lpszClassName = WND_DLG;
    RegisterClassExW(&pc);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    apkcore::EnableDpiAwarenessPerMonitorV2();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g.hInst = hInst;
    InitPaths();
    LoadSettings();
    if (g.cfg.relation) RegisterAssociation(true);
    RefreshDataFiles();
    g.comboItems.push_back(L"默认");
    unsigned dpi = apkcore::GetWindowDpi(nullptr);
    if (dpi == 0) dpi = 96;
    g.dpi = dpi;
    CreateFonts(dpi);
    LoadBitmaps();
    UpdateWindowIconsForDpi();
    RegisterClasses(hInst);

    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = S(CARD_W), hgt = S(CARD_H);
    int x = wa.left + ((wa.right - wa.left) - w) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - hgt) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_ACCEPTFILES, WND_MAIN, L"APK Messenger", WS_POPUP,
                                x, y, w, hgt, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) {
        CoUninitialize();
        return 1;
    }
    g.hIconBig = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, S(32), S(32), LR_DEFAULTCOLOR);
    g.hIconSmall = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, S(16), S(16), LR_DEFAULTCOLOR);
    if (g.hIconBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)g.hIconBig);
    if (g.hIconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g.hIconSmall);
    CreateMainShadow(hwnd);
    ShowWindow(hwnd, nCmdShow == SW_HIDE ? SW_SHOWNORMAL : nCmdShow);
    UpdateWindow(hwnd);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1) {
        std::wstring p = argv[1];
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) LoadFile(p);
    }
    if (argv) LocalFree(argv);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return (int)msg.wParam;
}





