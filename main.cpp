// MonDock : un dock façon macOS pour Windows 11.
// Programme séparé (une fenêtre par écran, posée en bas), sans injection dans
// l'Explorateur : il ne dépend pas de la version de la barre des tâches.

#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <propsys.h>
#include <dwmapi.h>
#include <winhttp.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

namespace {

// ---------------------------------------------------------------------------
// Constantes

// Version de cet exe ; les mises à jour viennent des Releases GitHub.
const wchar_t kVersion[] = L"1.1.0";
const wchar_t kReleasesApi[] = L"https://api.github.com/repos/Ganonduff/MonDock/releases/latest";
const char kAssetName[] = "/MonDock.exe";

const wchar_t kCtrlClass[] = L"MonDockControleur";
const wchar_t kDockClass[] = L"MonDockWindow";
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t kRunValue[] = L"MonDock";
const wchar_t kAdvancedKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
const double kPi = 3.14159265358979323846;

const UINT WM_APPBAR_CB = WM_APP + 1;
// Minuteries du contrôleur
const UINT_PTR kTimerRefresh = 1;  // 1 s : fenêtres ouvertes
const UINT_PTR kTimerMouse = 2;    // 50 ms : souris au bord de l'écran
const UINT_PTR kTimerCheck = 3;    // une fois, après un changement de fenêtre
const UINT_PTR kTimerDisplay = 4;  // une fois, après un changement d'écrans
// Minuterie de chaque dock
const UINT_PTR kTimerAnim = 10;
const DWORD kBounceMs = 550;
const DWORD kHideDelayMs = 450;

const PROPERTYKEY kPkeyAumid = {
    {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}},
    5};
const PROPERTYKEY kPkeyLinkTarget = {
    {0xB9B4B3FC, 0x2B51, 0x4A42, {0xB5, 0xD8, 0x32, 0x41, 0x46, 0xAF, 0xCF, 0x25}},
    2};
const GUID kFolderApps = {
    0x1e87508d, 0x89c2, 0x42f0, {0x8a, 0x7e, 0x64, 0x5a, 0x0f, 0x50, 0xca, 0x58}};

enum MenuId : UINT {
    ID_OPEN = 1,
    ID_PIN,
    ID_CLOSE,
    ID_SIZE_FIRST = 20,  // 20..24
    ID_MAG_FIRST = 30,   // 30..34
    ID_START_BUTTON = 40,
    ID_AUTOHIDE,
    ID_ALL_MONITORS,
    ID_HIDE_TASKBAR,
    ID_RESERVE,
    ID_AUTOSTART,
    ID_EDIT_INI,
    ID_RELOAD,
    ID_QUIT,
    ID_TRASH_TOGGLE,
    ID_TRASH_DESKTOP,
    ID_UPDATE_INSTALL,
    ID_UPDATE_CHECK,
    ID_UPDATE_AUTO,
    ID_WINDOW_FIRST = 1000,
};
const int kSizes[] = {32, 40, 48, 56, 64};
const int kMags[] = {100, 130, 150, 170, 200};

// ---------------------------------------------------------------------------
// État

struct Settings {
    int iconSize = 48;
    int magnification = 170;
    int bottomGap = 6;
    bool showStart = true;
    bool autoHide = true;     // caché quand une fenêtre est agrandie
    bool allMonitors = true;  // un dock par écran (si Windows affiche la barre partout)
    bool hideTaskbar = false;
    bool reserveSpace = true;  // seulement sans autoHide
    bool trash = true;         // corbeille intégrée, tout à droite
    bool checkUpdates = true;  // cherche les nouvelles versions sur GitHub
} g_set;

const wchar_t kRecycleClsid[] = L"::{645FF040-5081-101B-9F08-00AA002F954E}";
const wchar_t kHideIconsKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\NewStartPanel";
const wchar_t kRecycleGuid[] = L"{645FF040-5081-101B-9F08-00AA002F954E}";

struct App {
    bool isStart = false;
    bool isTrash = false;  // la corbeille intégrée au dock
    bool fromPin = false;  // créée depuis un raccourci épinglé
    std::wstring launch;  // .lnk, .exe ou "aumid:..."
    std::wstring aumid;   // AppUserModelID (comparé sans la casse)
    std::wstring exe;     // chemin en minuscules
    std::wstring name;
    std::vector<HWND> windows;  // dans l'ordre Z (la plus récente d'abord)
    HWND iconWindow = nullptr;  // pour l'icône de secours
    std::unique_ptr<Gdiplus::Bitmap> icon;
    bool iconTried = false;
    bool launching = false, attention = false;
    DWORD bounceStart = 0, bounceUntil = 0;
    int badge = 0;  // pastille : nombre (0 aucune)
};

struct Item {
    App* app = nullptr;
    bool pinned = false;  // épinglée sur ce dock (ou le bouton Démarrer)
    bool running = false;
    int group = 0;  // 0 épinglées, 1 ouvertes, 2 corbeille (toujours à droite)
    double scale = 1.0;
    float x = 0, w = 0;  // dernière mise en page
};

struct Dock {
    HWND hwnd = nullptr;
    HMONITOR mon = nullptr;
    bool primary = false;
    int screen = 0;  // 0 = principal, puis de gauche à droite
    RECT rcMon{}, rcWork{};
    int dpi = 96;
    int x = 0, y = 0, w = 0, h = 0;
    HDC memDC = nullptr;
    HBITMAP dib = nullptr, oldBmp = nullptr;
    void* bits = nullptr;
    std::vector<Item> items;
    Gdiplus::RectF bg;
    bool mouseIn = false;
    POINT mouse{};
    int hover = -1;
    bool animating = false;
    bool appbar = false;
    bool fullscreenApp = false;  // dit par Windows (appbar)
    bool hiddenFull = false;     // caché pour une app en plein écran
    bool maximized = false;      // une fenêtre agrandie sur cet écran
    bool revealed = false;       // montré par la souris au bord
    DWORD leaveTick = 0;
    bool wantHidden = false;
    RECT bannerRect{};  // l'annonce de mise à jour (coordonnées du dock)
    DWORD peekUntil = 0;  // ressorti un moment pour une notification
    double slide = 0;  // 0 visible, 1 caché sous le bord
    // Glisser-déposer
    int pressIndex = -1;
    POINT pressPt{};
    bool dragging = false;
    App* dragApp = nullptr;
    bool dragRemove = false;  // lâchée au-dessus du dock : retirée
};

struct WinInfo {
    std::wstring aumid, exe;
};

HINSTANCE g_inst;
HWND g_ctrl;
std::wstring g_ini;
std::vector<std::unique_ptr<App>> g_apps;  // épinglées quelque part ou ouvertes
std::unique_ptr<App> g_startApp;
std::unique_ptr<App> g_trashApp;  // corbeille intégrée (si activée)
std::vector<std::vector<App*>> g_pins;  // apps épinglées, par écran
std::vector<bool> g_pinsLoaded;
std::vector<std::vector<App*>> g_runOrder;  // ordre choisi des apps ouvertes, par écran
std::vector<std::unique_ptr<Dock>> g_docks;
std::map<HWND, WinInfo> g_winCache;
ULONG_PTR g_gdiplusToken;
HWINEVENTHOOK g_hooks[4];

// Aperçu des fenêtres au survol
const wchar_t kPreviewClass[] = L"MonDockApercu";
// Dernière image de chaque fenêtre, pour l'aperçu quand elle est réduite
// (Windows ne donne pas d'image en direct d'une fenêtre réduite).
std::map<HWND, std::shared_ptr<Gdiplus::Bitmap>> g_snaps;
const UINT_PTR kTimerSnap = 5;

struct PreviewCell {
    HWND win = nullptr;
    HTHUMBNAIL thumb = nullptr;
    std::shared_ptr<Gdiplus::Bitmap> snap;
    RECT cell{}, thumbRect{}, closeRect{};
};
struct Preview {
    HWND hwnd = nullptr;
    Dock* dock = nullptr;
    App* app = nullptr;
    std::vector<PreviewCell> cells;
    int hover = -1;
    DWORD hideTick = 0;
    bool shown = false;
    int dpi = 96;
} g_prev;
App* g_hoverApp = nullptr;
DWORD g_hoverStart = 0;
void HidePreview();
bool AppAlive(const App* a);
bool IsRecycleApp(const App& a);

// Courriels non lus d'Outlook (lus dans un fil à part : Outlook peut être lent)
const UINT WM_OUTLOOK_COUNT = WM_APP + 5;
HANDLE g_stopEvent, g_outlookThread;
int g_lastUnread = -1;

// Mises à jour
const UINT WM_UPDATE_FOUND = WM_APP + 6;  // lParam : UpdateInfo* (nullptr : à jour)
const UINT WM_UPDATE_READY = WM_APP + 7;  // lParam : std::wstring* (nullptr : échec)
const UINT_PTR kTimerUpdate = 6;
const UINT_PTR kTimerBanner = 7;
struct UpdateInfo {
    std::wstring version, url;
    bool manual = false;
};
std::wstring g_updateVersion, g_updateUrl;
bool g_updateBusy = false;
DWORD g_bannerUntil = 0;
bool g_restartAfterUpdate = false;
bool g_autoInstall = false;  // /maj-auto : installe sans demander
HANDLE g_mutex;

UINT g_shellMsg, g_taskbarCreatedMsg;
int g_mmMode = 0;  // MMTaskbarMode de Windows
bool g_menuOpen = false;
bool g_turnedAutoHide = false;  // l'auto-masquage de Windows activé par nous
bool g_taskbarHiddenByUs = false;

// ---------------------------------------------------------------------------
// Petits utilitaires

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}
bool StartsWithI(const std::wstring& s, const wchar_t* p) {
    size_t n = wcslen(p);
    return s.size() >= n && _wcsnicmp(s.c_str(), p, n) == 0;
}
bool EndsWithI(const std::wstring& s, const wchar_t* p) {
    size_t n = wcslen(p);
    return s.size() >= n && _wcsicmp(s.c_str() + s.size() - n, p) == 0;
}
bool EqualI(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}
std::wstring FileStem(const std::wstring& path) {
    std::wstring f = PathFindFileNameW(path.c_str());
    size_t dot = f.rfind(L'.');
    return dot == std::wstring::npos ? f : f.substr(0, dot);
}
std::wstring ExpandEnv(const std::wstring& s) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), buf, ARRAYSIZE(buf));
    return (n && n <= ARRAYSIZE(buf)) ? std::wstring(buf) : s;
}
std::wstring PropString(IPropertyStore* ps, const PROPERTYKEY& key) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring r;
    if (SUCCEEDED(ps->GetValue(key, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal)
        r = pv.pwszVal;
    PropVariantClear(&pv);
    return r;
}
DWORD RegDword(const wchar_t* key, const wchar_t* name, DWORD def) {
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &v,
                     &size) == ERROR_SUCCESS)
        return v;
    return def;
}

// --- Réglages (fichier .ini en UTF-16 à côté de l'exe) ---------------------

void EnsureIniFile() {
    if (GetFileAttributesW(g_ini.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    HANDLE f = CreateFileW(g_ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const WORD bom = 0xFEFF;
    DWORD written;
    WriteFile(f, &bom, sizeof(bom), &written, nullptr);
    CloseHandle(f);
}
int IniInt(const wchar_t* sec, const wchar_t* key, int def) {
    return (int)GetPrivateProfileIntW(sec, key, def, g_ini.c_str());
}
std::wstring IniStr(const wchar_t* sec, const wchar_t* key) {
    wchar_t buf[2048] = L"";
    GetPrivateProfileStringW(sec, key, L"", buf, ARRAYSIZE(buf), g_ini.c_str());
    return buf;
}
void IniSet(const wchar_t* sec, const wchar_t* key, const std::wstring& v) {
    WritePrivateProfileStringW(sec, key, v.c_str(), g_ini.c_str());
}
void IniSetInt(const wchar_t* sec, const wchar_t* key, int v) {
    IniSet(sec, key, std::to_wstring(v));
}

void LoadSettings() {
    g_set.iconSize = std::clamp(IniInt(L"Dock", L"TailleIcones", 48), 24, 128);
    g_set.magnification = std::clamp(IniInt(L"Dock", L"Loupe", 170), 100, 300);
    g_set.bottomGap = std::clamp(IniInt(L"Dock", L"EspaceBas", 6), 0, 100);
    g_set.showStart = IniInt(L"Dock", L"BoutonDemarrer", 1) != 0;
    g_set.autoHide = IniInt(L"Dock", L"MasquerSiAgrandie", 1) != 0;
    g_set.allMonitors = IniInt(L"Dock", L"TousLesEcrans", 1) != 0;
    g_set.hideTaskbar = IniInt(L"Dock", L"CacherBarreWindows", 0) != 0;
    g_set.reserveSpace = IniInt(L"Dock", L"ReserverEspace", 1) != 0;
    g_set.trash = IniInt(L"Dock", L"CorbeilleIntegree", 1) != 0;
    g_set.checkUpdates = IniInt(L"Dock", L"VerifierMisesAJour", 1) != 0;
    g_turnedAutoHide = IniInt(L"Etat", L"AutoMasquageActive", 0) != 0;
    g_taskbarHiddenByUs = IniInt(L"Etat", L"BarreCachee", 0) != 0;
}
void SaveSettings() {
    IniSetInt(L"Dock", L"TailleIcones", g_set.iconSize);
    IniSetInt(L"Dock", L"Loupe", g_set.magnification);
    IniSetInt(L"Dock", L"EspaceBas", g_set.bottomGap);
    IniSetInt(L"Dock", L"BoutonDemarrer", g_set.showStart);
    IniSetInt(L"Dock", L"MasquerSiAgrandie", g_set.autoHide);
    IniSetInt(L"Dock", L"TousLesEcrans", g_set.allMonitors);
    IniSetInt(L"Dock", L"CacherBarreWindows", g_set.hideTaskbar);
    IniSetInt(L"Dock", L"ReserverEspace", g_set.reserveSpace);
    IniSetInt(L"Dock", L"CorbeilleIntegree", g_set.trash);
    IniSetInt(L"Dock", L"VerifierMisesAJour", g_set.checkUpdates);
}

bool UseAppBar() { return g_set.reserveSpace && !g_set.autoHide; }

// --- Démarrage automatique ---------------------------------------------------

std::wstring ExePath() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}
bool AutostartOn() {
    wchar_t buf[MAX_PATH * 2];
    DWORD size = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ,
                        nullptr, buf, &size) == ERROR_SUCCESS;
}
void SetAutostart(bool on) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) !=
        ERROR_SUCCESS)
        return;
    if (on) {
        std::wstring v = L"\"" + ExePath() + L"\"";
        RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE*)v.c_str(),
                       (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

// ---------------------------------------------------------------------------
// Infos sur les apps et les fenêtres

std::wstring FileDescription(const std::wstring& path) {
    DWORD handle = 0, size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (!size) return {};
    std::vector<BYTE> buf(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data())) return {};
    struct LangCp {
        WORD lang, cp;
    }* tr = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr,
                        &len) ||
        len < sizeof(LangCp))
        return {};
    wchar_t query[64];
    swprintf(query, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription",
             tr[0].lang, tr[0].cp);
    wchar_t* value = nullptr;
    if (VerQueryValueW(buf.data(), query, (void**)&value, &len) && len > 1 &&
        value && *value)
        return value;
    return {};
}

IShellItem* AppsFolderItem(const std::wstring& aumid) {
    IShellItem* item = nullptr;
    if (aumid.empty() ||
        FAILED(SHCreateItemInKnownFolder(kFolderApps, 0, aumid.c_str(),
                                         IID_PPV_ARGS(&item))))
        return nullptr;
    return item;
}

std::wstring AppsFolderName(const std::wstring& aumid) {
    std::wstring r;
    if (IShellItem* item = AppsFolderItem(aumid)) {
        PWSTR name = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
            r = name;
            CoTaskMemFree(name);
        }
        item->Release();
    }
    return r;
}

std::wstring ProcessExe(DWORD pid) {
    std::wstring r;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH * 2];
        DWORD size = ARRAYSIZE(buf);
        if (QueryFullProcessImageNameW(p, 0, buf, &size)) r = Lower(buf);
        CloseHandle(p);
    }
    return r;
}

std::wstring ProcessAumid(DWORD pid) {
    using Fn = LONG(WINAPI*)(HANDLE, UINT32*, PWSTR);
    static Fn fn = (Fn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                             "GetApplicationUserModelId");
    std::wstring r;
    if (!fn) return r;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[256];
        UINT32 len = ARRAYSIZE(buf);
        if (fn(p, &len, buf) == ERROR_SUCCESS) r = buf;
        CloseHandle(p);
    }
    return r;
}

BOOL CALLBACK FindCoreWindowProc(HWND h, LPARAM lp) {
    wchar_t cls[64];
    GetClassNameW(h, cls, ARRAYSIZE(cls));
    if (wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
        *(HWND*)lp = h;
        return FALSE;
    }
    return TRUE;
}

WinInfo ComputeWinInfo(HWND h) {
    WinInfo wi;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    wi.exe = ProcessExe(pid);

    IPropertyStore* ps = nullptr;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(&ps)))) {
        wi.aumid = PropString(ps, kPkeyAumid);
        ps->Release();
    }
    // Apps du Store : la fenêtre appartient à ApplicationFrameHost, l'app est
    // dans la CoreWindow enfant.
    if (EndsWithI(wi.exe, L"\\applicationframehost.exe")) {
        HWND core = nullptr;
        EnumChildWindows(h, FindCoreWindowProc, (LPARAM)&core);
        if (core) {
            DWORD pid2 = 0;
            GetWindowThreadProcessId(core, &pid2);
            if (pid2 && pid2 != pid) {
                wi.exe = ProcessExe(pid2);
                if (wi.aumid.empty()) wi.aumid = ProcessAumid(pid2);
            }
        }
    }
    if (wi.aumid.empty()) wi.aumid = ProcessAumid(pid);  // apps empaquetées
    if (wi.aumid.empty() && EndsWithI(wi.exe, L"\\explorer.exe"))
        wi.aumid = L"Microsoft.Windows.Explorer";
    return wi;
}

bool IsDockWindow(HWND h) {
    for (auto& d : g_docks)
        if (d->hwnd == h) return true;
    return h == g_ctrl;
}

bool IsAppWindow(HWND h) {
    if (!IsWindowVisible(h) || IsDockWindow(h)) return false;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    bool appWindow = (ex & WS_EX_APPWINDOW) != 0;
    if (!appWindow) {
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        if (GetWindow(h, GW_OWNER)) return false;
    }
    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked,
                                        sizeof(cloaked))) &&
        cloaked)
        return false;
    if (GetWindowTextLengthW(h) == 0) return false;
    wchar_t cls[64];
    GetClassNameW(h, cls, ARRAYSIZE(cls));
    static const wchar_t* skip[] = {L"Progman", L"WorkerW", L"Shell_TrayWnd",
                                    L"Shell_SecondaryTrayWnd",
                                    L"Windows.UI.Core.CoreWindow"};
    for (auto s : skip)
        if (wcscmp(cls, s) == 0) return false;
    return true;
}

struct EnumCtx {
    std::vector<std::pair<HWND, WinInfo>> wins;
};

BOOL CALLBACK EnumWindowsProc(HWND h, LPARAM lp) {
    if (!IsAppWindow(h)) return TRUE;
    auto* ctx = (EnumCtx*)lp;
    auto it = g_winCache.find(h);
    if (it == g_winCache.end()) it = g_winCache.emplace(h, ComputeWinInfo(h)).first;
    ctx->wins.emplace_back(h, it->second);
    return TRUE;
}

// ---------------------------------------------------------------------------
// Création des apps

std::unique_ptr<App> MakePinned(const std::wstring& spec) {
    auto a = std::make_unique<App>();
    a->fromPin = true;
    a->launch = spec;
    if (StartsWithI(spec, L"aumid:")) {
        a->aumid = spec.substr(6);
        a->name = AppsFolderName(a->aumid);
    } else if (EndsWithI(spec, L".lnk")) {
        IShellLinkW* link = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr,
                                       CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&link)))) {
            IPersistFile* file = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
                if (SUCCEEDED(file->Load(spec.c_str(), STGM_READ))) {
                    wchar_t target[MAX_PATH * 2] = L"";
                    if (SUCCEEDED(link->GetPath(target, ARRAYSIZE(target),
                                                nullptr, SLGP_RAWPATH)) &&
                        EndsWithI(target, L".exe"))
                        a->exe = Lower(ExpandEnv(target));
                }
                file->Release();
            }
            link->Release();
        }
        IPropertyStore* ps = nullptr;
        if (SUCCEEDED(SHGetPropertyStoreFromParsingName(
                spec.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&ps)))) {
            a->aumid = PropString(ps, kPkeyAumid);
            if (a->exe.empty()) {
                std::wstring t = PropString(ps, kPkeyLinkTarget);
                if (EndsWithI(t, L".exe")) a->exe = Lower(ExpandEnv(t));
            }
            ps->Release();
        }
        a->name = FileStem(spec);
    } else {
        a->exe = Lower(ExpandEnv(spec));
        a->name = FileDescription(a->exe);
    }
    if (a->aumid.empty() && EndsWithI(a->exe, L"\\explorer.exe"))
        a->aumid = L"Microsoft.Windows.Explorer";
    if (a->name.empty() && !a->exe.empty()) a->name = FileStem(a->exe);
    if (a->name.empty()) a->name = a->aumid;
    return a;
}

std::unique_ptr<App> MakeRunning(HWND h, const WinInfo& wi) {
    auto a = std::make_unique<App>();
    a->aumid = wi.aumid;
    a->exe = wi.exe;
    a->iconWindow = h;
    bool packaged = a->exe.empty() || a->exe.find(L"\\windowsapps\\") != std::wstring::npos;
    a->launch = (!a->aumid.empty() && packaged) ? L"aumid:" + a->aumid : a->exe;
    if (!a->aumid.empty()) a->name = AppsFolderName(a->aumid);
    if (a->name.empty() && !a->exe.empty()) a->name = FileDescription(a->exe);
    if (a->name.empty() && !a->exe.empty()) a->name = FileStem(a->exe);
    if (a->name.empty()) {
        wchar_t t[256];
        GetWindowTextW(h, t, ARRAYSIZE(t));
        a->name = t;
    }
    return a;
}

std::wstring PinnedFolder() {
    return ExpandEnv(
        L"%APPDATA%\\Microsoft\\Internet Explorer\\Quick Launch\\User "
        L"Pinned\\TaskBar");
}

std::vector<std::wstring> SeedPinned() {
    std::vector<std::wstring> r;
    std::wstring dir = PinnedFolder();
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*.lnk").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return r;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            r.push_back(dir + L"\\" + fd.cFileName);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    std::sort(r.begin(), r.end(), [](auto& a, auto& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    return r;
}

// Section du .ini : [Epingles] pour l'écran principal, [Epingles2], [Epingles3]...
std::wstring PinSection(int screen) {
    return screen == 0 ? L"Epingles" : L"Epingles" + std::to_wstring(screen + 1);
}

void SavePinned(int screen) {
    std::wstring sec = PinSection(screen);
    WritePrivateProfileStringW(sec.c_str(), nullptr, nullptr, g_ini.c_str());
    int n = 0;
    for (App* a : g_pins[screen])
        IniSet(sec.c_str(), (L"App" + std::to_wstring(++n)).c_str(), a->launch);
    IniSetInt(sec.c_str(), L"Nombre", n);
}

App* FindOrMakePinned(const std::wstring& spec) {
    for (auto& a : g_apps)
        if (EqualI(a->launch, spec)) return a.get();
    g_apps.push_back(MakePinned(spec));
    return g_apps.back().get();
}

std::vector<std::wstring> ReadPinSpecs(int screen) {
    std::vector<std::wstring> r;
    std::wstring sec = PinSection(screen);
    int n = IniInt(sec.c_str(), L"Nombre", -1);
    for (int i = 1; i <= n; i++) {
        std::wstring spec = IniStr(sec.c_str(), (L"App" + std::to_wstring(i)).c_str());
        if (!spec.empty()) r.push_back(spec);
    }
    return r;
}

// Les épinglées d'un écran. Au premier lancement : celles de la barre des
// tâches pour le principal, une copie de celles du principal pour les autres.
void EnsurePins(int screen) {
    if ((int)g_pins.size() <= screen) {
        g_pins.resize(screen + 1);
        g_pinsLoaded.resize(screen + 1, false);
    }
    if (g_pinsLoaded[screen]) return;
    g_pinsLoaded[screen] = true;
    std::vector<std::wstring> specs;
    bool save = false;
    if (IniInt(PinSection(screen).c_str(), L"Nombre", -1) >= 0) {
        specs = ReadPinSpecs(screen);
    } else if (screen == 0) {
        specs = SeedPinned();
        save = true;
    } else {
        EnsurePins(0);
        for (App* a : g_pins[0]) specs.push_back(a->launch);
        save = true;
    }
    for (auto& spec : specs) {
        App* a = FindOrMakePinned(spec);
        if (std::find(g_pins[screen].begin(), g_pins[screen].end(), a) == g_pins[screen].end())
            g_pins[screen].push_back(a);
    }
    if (save) SavePinned(screen);
}

bool PinnedOn(const App* a, int screen) {
    return screen < (int)g_pins.size() &&
           std::find(g_pins[screen].begin(), g_pins[screen].end(), a) != g_pins[screen].end();
}

bool PinnedAnywhere(const App* a) {
    for (auto& list : g_pins)
        if (std::find(list.begin(), list.end(), a) != list.end()) return true;
    return false;
}

void BuildApps() {
    for (auto& d : g_docks) d->items.clear();
    g_pins.clear();
    g_pinsLoaded.clear();
    g_runOrder.clear();
    g_apps.clear();
    g_winCache.clear();
    g_startApp.reset();
    g_trashApp.reset();
    if (g_set.showStart) {
        g_startApp = std::make_unique<App>();
        g_startApp->isStart = true;
        g_startApp->name = L"Démarrer";
    }
    if (g_set.trash) {
        g_trashApp = std::make_unique<App>();
        g_trashApp->isTrash = true;
        g_trashApp->name = L"Corbeille";
        g_trashApp->launch = L"shell:RecycleBinFolder";
    }
    EnsurePins(0);
}

// ---------------------------------------------------------------------------
// Fenêtres ouvertes

// Les fenêtres d'une app que montre ce dock (réglage multi-écran de Windows :
// 0 toutes les barres, 1 principale + celle de la fenêtre, 2 celle de la fenêtre).
std::vector<HWND> WindowsFor(const Dock& d, const App& a) {
    if (g_docks.size() <= 1 || g_mmMode == 0 || (g_mmMode == 1 && d.primary))
        return a.windows;
    std::vector<HWND> r;
    for (HWND h : a.windows)
        if (MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) == d.mon) r.push_back(h);
    return r;
}

bool RebuildItems(Dock& d) {
    EnsurePins(d.screen);
    std::vector<Item> items;
    std::vector<Item> trashItems;
    auto add = [&](App* a, bool pinned, bool running) {
        Item it;
        it.app = a;
        it.pinned = pinned;
        it.running = running;
        it.group = pinned ? 0 : 1;
        // La corbeille (intégrée, ou l'app CorbeilleDock) va tout à droite ;
        // avec la corbeille intégrée, CorbeilleDock n'est pas montrée en double.
        if (a->isTrash || (!a->isStart && IsRecycleApp(*a))) {
            if (!a->isTrash && g_trashApp) return;
            it.group = 2;
        }
        for (auto& old : d.items)  // (compare les pointeurs, sans les suivre)
            if (old.app == a) {
                it.scale = old.scale;
                it.x = old.x;
                it.w = old.w;
                break;
            }
        if (it.group == 2) {
            if (std::none_of(trashItems.begin(), trashItems.end(),
                             [&](Item& t) { return t.app == a; }))
                trashItems.push_back(it);
        } else {
            items.push_back(it);
        }
    };
    if (g_startApp) add(g_startApp.get(), true, false);
    for (App* a : g_pins[d.screen]) add(a, true, !WindowsFor(d, *a).empty());
    std::vector<App*> running;
    for (auto& up : g_apps) {
        App* a = up.get();
        if (PinnedOn(a, d.screen) || WindowsFor(d, *a).empty()) continue;
        running.push_back(a);
    }
    // Dans l'ordre choisi en les glissant (les nouvelles à la fin).
    if (d.screen < (int)g_runOrder.size()) {
        auto& order = g_runOrder[d.screen];
        auto rank = [&](App* a) {
            auto it = std::find(order.begin(), order.end(), a);
            return it == order.end() ? order.size() : (size_t)(it - order.begin());
        };
        std::stable_sort(running.begin(), running.end(),
                         [&](App* x, App* y) { return rank(x) < rank(y); });
    }
    for (App* a : running) add(a, false, true);
    if (g_trashApp) add(g_trashApp.get(), true, false);
    for (auto& t : trashItems) items.push_back(t);
    bool changed = items.size() != d.items.size();
    for (size_t i = 0; !changed && i < items.size(); i++)
        changed = items[i].app != d.items[i].app || items[i].running != d.items[i].running ||
                  items[i].pinned != d.items[i].pinned || items[i].group != d.items[i].group;
    d.items = std::move(items);
    if (d.hover >= (int)d.items.size()) d.hover = -1;
    return changed;
}

bool RefreshApps() {
    g_mmMode = (int)RegDword(kAdvancedKey, L"MMTaskbarMode", 0);

    EnumCtx ctx;
    EnumWindows(EnumWindowsProc, (LPARAM)&ctx);
    for (auto it = g_winCache.begin(); it != g_winCache.end();)
        it = IsWindow(it->first) ? std::next(it) : g_winCache.erase(it);

    for (auto& a : g_apps) a->windows.clear();
    bool changed = false;
    for (auto& [h, wi] : ctx.wins) {
        App* match = nullptr;
        if (!wi.aumid.empty())
            for (auto& a : g_apps)
                if (!a->isStart && !a->aumid.empty() && EqualI(a->aumid, wi.aumid)) {
                    match = a.get();
                    break;
                }
        if (!match && !wi.exe.empty())
            for (auto& a : g_apps)
                if (!a->isStart && a->exe == wi.exe &&
                    (a->aumid.empty() || wi.aumid.empty())) {
                    match = a.get();
                    break;
                }
        if (!match) {
            g_apps.push_back(MakeRunning(h, wi));
            match = g_apps.back().get();
            changed = true;
        }
        match->windows.push_back(h);
    }
    size_t before = g_apps.size();
    auto gone = [](auto& a) { return a->windows.empty() && !PinnedAnywhere(a.get()); };
    for (auto& a : g_apps)
        if (gone(a))
            for (auto& order : g_runOrder)
                order.erase(std::remove(order.begin(), order.end(), a.get()), order.end());
    g_apps.erase(std::remove_if(g_apps.begin(), g_apps.end(), gone), g_apps.end());
    if (g_apps.size() != before) changed = true;

    DWORD now = GetTickCount();
    for (auto& a : g_apps) {
        if (a->launching && !a->windows.empty()) {
            // On finit le rebond en cours, puis on s'arrête.
            a->launching = false;
            DWORD elapsed = now - a->bounceStart;
            a->bounceUntil = a->bounceStart + (elapsed / kBounceMs + 1) * kBounceMs;
        }
        if (a->windows.empty()) a->attention = false;
    }
    return changed;
}

App* AppForWindow(HWND h) {
    for (auto& a : g_apps)
        if (std::find(a->windows.begin(), a->windows.end(), h) != a->windows.end())
            return a.get();
    return nullptr;
}

// ---------------------------------------------------------------------------
// Icônes

std::unique_ptr<Gdiplus::Bitmap> BitmapFromBits(const BYTE* bits, int w, int h,
                                                int stride, bool bottomUp) {
    bool anyAlpha = false, premultiplied = true;
    for (int y = 0; y < h; y++) {
        const BYTE* row = bits + (size_t)y * stride;
        for (int x = 0; x < w; x++) {
            const BYTE* p = row + x * 4;
            if (p[3]) anyAlpha = true;
            if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3]) premultiplied = false;
        }
    }
    auto bmp = std::make_unique<Gdiplus::Bitmap>(w, h, PixelFormat32bppPARGB);
    Gdiplus::BitmapData bd;
    Gdiplus::Rect rect(0, 0, w, h);
    if (bmp->LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppPARGB,
                      &bd) != Gdiplus::Ok)
        return nullptr;
    for (int y = 0; y < h; y++) {
        const BYTE* src = bits + (size_t)(bottomUp ? h - 1 - y : y) * stride;
        BYTE* dst = (BYTE*)bd.Scan0 + (size_t)y * bd.Stride;
        for (int x = 0; x < w; x++) {
            BYTE b = src[x * 4], g = src[x * 4 + 1], r = src[x * 4 + 2],
                 a = src[x * 4 + 3];
            if (!anyAlpha) {
                a = 255;
            } else if (!premultiplied) {
                b = (BYTE)(b * a / 255);
                g = (BYTE)(g * a / 255);
                r = (BYTE)(r * a / 255);
            }
            dst[x * 4] = b;
            dst[x * 4 + 1] = g;
            dst[x * 4 + 2] = r;
            dst[x * 4 + 3] = a;
        }
    }
    bmp->UnlockBits(&bd);
    return bmp;
}

std::unique_ptr<Gdiplus::Bitmap> BitmapFromHBITMAP(HBITMAP hbm) {
    DIBSECTION ds{};
    if (GetObjectW(hbm, sizeof(ds), &ds) != sizeof(ds) || ds.dsBm.bmBitsPixel != 32 ||
        !ds.dsBm.bmBits)
        return nullptr;
    return BitmapFromBits((const BYTE*)ds.dsBm.bmBits, ds.dsBm.bmWidth,
                          ds.dsBm.bmHeight, ds.dsBm.bmWidthBytes,
                          ds.dsBmih.biHeight > 0);
}

std::unique_ptr<Gdiplus::Bitmap> BitmapFromHICON(HICON icon, int px) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = px;
    bi.bmiHeader.biHeight = -px;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) return nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, dib);
    DrawIconEx(dc, 0, 0, icon, px, px, 0, nullptr, DI_NORMAL);
    GdiFlush();
    auto r = BitmapFromBits((const BYTE*)bits, px, px, px * 4, false);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(dib);
    return r;
}

std::unique_ptr<Gdiplus::Bitmap> ImageOf(IShellItem* item, int px) {
    std::unique_ptr<Gdiplus::Bitmap> r;
    IShellItemImageFactory* f = nullptr;
    if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&f)))) {
        HBITMAP hbm = nullptr;
        if (SUCCEEDED(f->GetImage(SIZE{px, px}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK,
                                  &hbm)) &&
            hbm) {
            r = BitmapFromHBITMAP(hbm);
            DeleteObject(hbm);
        }
        f->Release();
    }
    return r;
}

int IconPx() {
    int dpi = 96;
    for (auto& d : g_docks) dpi = std::max(dpi, d->dpi);
    return (int)std::ceil(g_set.iconSize * dpi / 96.0 *
                          std::max(1.0, g_set.magnification / 100.0));
}

void LoadIconFor(App& a) {
    a.iconTried = true;
    if (a.isStart) return;
    int px = IconPx();
    std::vector<IShellItem*> sources;
    auto addPath = [&](const std::wstring& p) {
        IShellItem* item = nullptr;
        if (!p.empty() &&
            SUCCEEDED(SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(&item))))
            sources.push_back(item);
    };
    auto addAumid = [&](const std::wstring& id) {
        if (IShellItem* item = AppsFolderItem(id)) sources.push_back(item);
    };
    if (a.isTrash) {
        // L'icône vide ou pleine de Windows, choisie selon le contenu (l'image
        // de l'élément Corbeille du shell peut rester en cache « pleine »).
        SHQUERYRBINFO info{sizeof(info)};
        bool full = SUCCEEDED(SHQueryRecycleBinW(nullptr, &info)) && info.i64NumItems > 0;
        SHSTOCKICONINFO sii{sizeof(sii)};
        if (SUCCEEDED(SHGetStockIconInfo(full ? SIID_RECYCLERFULL : SIID_RECYCLER,
                                         SHGSI_ICONLOCATION, &sii))) {
            HICON icon = nullptr;
            if (SHDefExtractIconW(sii.szPath, sii.iIcon, 0, &icon, nullptr, (UINT)px) == S_OK &&
                icon) {
                a.icon = BitmapFromHICON(icon, px);
                DestroyIcon(icon);
            }
        }
        if (a.icon) return;
        addPath(kRecycleClsid);
    }
    bool launchIsPath = !a.isTrash && !a.launch.empty() && !StartsWithI(a.launch, L"aumid:");
    if (a.fromPin && launchIsPath) addPath(a.launch);
    addAumid(a.aumid);
    if (!a.fromPin && launchIsPath) addPath(a.launch);
    addPath(a.exe);
    for (IShellItem* item : sources) {
        if (!a.icon) a.icon = ImageOf(item, px);
        item->Release();
    }
    if (!a.icon) {
        HWND h = a.iconWindow ? a.iconWindow : (a.windows.empty() ? nullptr : a.windows[0]);
        if (h && IsWindow(h)) {
            DWORD_PTR res = 0;
            HICON icon = nullptr;
            if (SendMessageTimeoutW(h, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 200, &res))
                icon = (HICON)res;
            if (!icon) icon = (HICON)GetClassLongPtrW(h, GCLP_HICON);
            if (icon) a.icon = BitmapFromHICON(icon, px);
        }
    }
}

void ResetIcons() {
    for (auto& a : g_apps) {
        a->icon.reset();
        a->iconTried = false;
    }
}

// ---------------------------------------------------------------------------
// Mise en page et dessin

struct Metrics {
    int base, pad, gap, bottomGap, reserve, height;
    double maxScale;
};

Metrics GetMetrics(int dpi) {
    double s = dpi / 96.0;
    Metrics m;
    m.base = (int)std::lround(g_set.iconSize * s);
    m.pad = std::max(4, (int)std::lround(m.base * 0.16));
    m.gap = std::max(2, (int)std::lround(m.base * 0.18));
    m.bottomGap = (int)std::lround(g_set.bottomGap * s);
    m.maxScale = std::max(1.0, g_set.magnification / 100.0);
    m.reserve = m.base + 2 * m.pad + m.bottomGap;
    m.height = m.reserve + (int)std::lround(m.base * (m.maxScale - 1)) +
               (int)std::lround(m.base * 0.5) + (int)std::lround(44 * s);
    return m;
}

// Une ligne de séparation entre deux groupes (épinglées | ouvertes | corbeille).
bool SeparatorBefore(const Dock& d, int i) {
    return i > 0 && d.items[i].group != d.items[i - 1].group;
}

// Place les icônes avec leur taille actuelle (scale) ou de base (useBase).
// Renvoie le fond ; seps reçoit la position des lignes de séparation.
Gdiplus::RectF Layout(Dock& d, const Metrics& m, bool useBase,
                      std::vector<float>* centers, std::vector<float>* seps) {
    int n = (int)d.items.size();
    int sepCount = 0;
    for (int i = 0; i < n; i++)
        if (SeparatorBefore(d, i)) sepCount++;
    float total = 2.0f * m.pad;
    for (auto& it : d.items) total += (float)(m.base * (useBase ? 1.0 : it.scale));
    if (n > 1) total += (float)m.gap * (n - 1);
    total += (float)m.gap * sepCount;
    if (n == 0) total = (float)m.base;
    float left = (d.w - total) / 2.0f;
    float bottom = (float)(d.h - m.bottomGap);
    float h = (float)(m.base + 2 * m.pad);
    Gdiplus::RectF bg(left, bottom - h, total, h);
    float x = left + m.pad;
    for (int i = 0; i < n; i++) {
        if (SeparatorBefore(d, i)) {
            if (seps) seps->push_back(x);
            x += m.gap;
        }
        float w = (float)(m.base * (useBase ? 1.0 : d.items[i].scale));
        if (centers) centers->push_back(x + w / 2);
        if (!useBase) {
            d.items[i].x = x;
            d.items[i].w = w;
        }
        x += w + m.gap;
    }
    if (!useBase) d.bg = bg;
    return bg;
}

void AddRoundRect(Gdiplus::GraphicsPath& p, const Gdiplus::RectF& r, float radius) {
    float dd = std::min({radius * 2, r.Width, r.Height});
    p.AddArc(r.X, r.Y, dd, dd, 180, 90);
    p.AddArc(r.GetRight() - dd, r.Y, dd, dd, 270, 90);
    p.AddArc(r.GetRight() - dd, r.GetBottom() - dd, dd, dd, 0, 90);
    p.AddArc(r.X, r.GetBottom() - dd, dd, dd, 90, 90);
    p.CloseFigure();
}

float BounceOffset(const App& a, const Metrics& m, DWORD now) {
    if (!a.bounceUntil || (LONG)(now - a.bounceUntil) >= 0) return 0;
    double phase = (double)((now - a.bounceStart) % kBounceMs) / kBounceMs;
    return (float)(m.base * 0.45 * std::sin(kPi * phase));
}

void DrawStartLogo(Gdiplus::Graphics& g, const Gdiplus::RectF& r) {
    Gdiplus::GraphicsPath bgPath;
    AddRoundRect(bgPath, r, r.Width * 0.22f);
    Gdiplus::LinearGradientBrush bgBrush(Gdiplus::PointF(r.X, r.Y),
                                         Gdiplus::PointF(r.X, r.GetBottom()),
                                         Gdiplus::Color(255, 58, 58, 66),
                                         Gdiplus::Color(255, 28, 28, 34));
    g.FillPath(&bgBrush, &bgPath);
    float inset = r.Width * 0.24f, space = r.Width * 0.04f;
    float cell = (r.Width - 2 * inset - space) / 2;
    Gdiplus::LinearGradientBrush tile(Gdiplus::PointF(r.X, r.Y),
                                      Gdiplus::PointF(r.GetRight(), r.GetBottom()),
                                      Gdiplus::Color(255, 90, 190, 255),
                                      Gdiplus::Color(255, 0, 110, 210));
    for (int i = 0; i < 4; i++) {
        Gdiplus::RectF c(r.X + inset + (i % 2) * (cell + space),
                         r.Y + inset + (i / 2) * (cell + space), cell, cell);
        Gdiplus::GraphicsPath p;
        AddRoundRect(p, c, cell * 0.12f);
        g.FillPath(&tile, &p);
    }
}

void Render(Dock& d) {
    if (!d.bits || !d.w || !d.h) return;
    Metrics m = GetMetrics(d.dpi);
    for (auto& it : d.items)
        if (!it.app->iconTried) LoadIconFor(*it.app);

    std::vector<float> seps;
    Gdiplus::RectF bg = Layout(d, m, false, nullptr, &seps);
    DWORD now = GetTickCount();

    Gdiplus::Bitmap surface(d.w, d.h, d.w * 4, PixelFormat32bppPARGB, (BYTE*)d.bits);
    Gdiplus::Graphics g(&surface);
    g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    g.SetCompositingMode(Gdiplus::CompositingModeSourceOver);

    if (d.slide < 0.999) {
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        // Glisse sous le bord de l'écran quand il se cache.
        double eased = d.slide * d.slide * (3 - 2 * d.slide);
        g.TranslateTransform(0, (float)(eased * (m.reserve + 4)));

        // Zone presque invisible au-dessus du dock tant que la souris y est :
        // la loupe ne « décroche » pas entre deux icônes agrandies.
        if (d.mouseIn && d.slide == 0) {
            float extra = (float)(m.base * (m.maxScale - 1) + m.base * 0.2);
            Gdiplus::SolidBrush ghost(Gdiplus::Color(1, 0, 0, 0));
            g.FillRectangle(&ghost, bg.X, bg.Y - extra, bg.Width, extra);
        }

        // Fond du dock
        {
            Gdiplus::GraphicsPath path;
            AddRoundRect(path, bg, bg.Height * 0.32f);
            Gdiplus::SolidBrush fill(Gdiplus::Color(150, 28, 28, 32));
            g.FillPath(&fill, &path);
            Gdiplus::Pen border(Gdiplus::Color(70, 255, 255, 255), 1.0f);
            g.DrawPath(&border, &path);
        }

        // Séparateur entre épinglées et ouvertes
        for (float sepX : seps) {
            Gdiplus::Pen pen(Gdiplus::Color(90, 255, 255, 255), std::max(1.0f, d.dpi / 96.0f));
            g.DrawLine(&pen, sepX, bg.Y + m.pad * 1.1f, sepX, bg.GetBottom() - m.pad * 1.1f);
        }

        float iconBottom = bg.GetBottom() - m.pad;
        for (auto& it : d.items) {
            App& a = *it.app;
            if (d.dragging && it.app == d.dragApp) continue;  // dessinée sous la souris
            float y = iconBottom - it.w - BounceOffset(a, m, now);
            Gdiplus::RectF r(it.x, y, it.w, it.w);
            if (a.isStart) {
                DrawStartLogo(g, Gdiplus::RectF(r.X + it.w * 0.04f, r.Y + it.w * 0.04f,
                                                it.w * 0.92f, it.w * 0.92f));
            } else if (a.icon) {
                g.DrawImage(a.icon.get(), r);
            } else {
                Gdiplus::GraphicsPath p;
                AddRoundRect(p, r, it.w * 0.22f);
                Gdiplus::SolidBrush b(Gdiplus::Color(255, 90, 90, 100));
                g.FillPath(&b, &p);
            }
            if (a.badge > 0 && !a.isStart) {
                // Pastille rouge en haut à droite, comme sur macOS.
                std::wstring txt = a.badge > 99 ? L"99+" : std::to_wstring(a.badge);
                float bh = std::max(15.0f * d.dpi / 96, it.w * 0.36f);
                Gdiplus::FontFamily family(L"Segoe UI");
                Gdiplus::Font font(&family, bh * 0.62f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                Gdiplus::RectF measured;
                g.MeasureString(txt.c_str(), -1, &font, Gdiplus::PointF(0, 0), &measured);
                float bw = std::max(bh, measured.Width + bh * 0.35f);
                Gdiplus::RectF pill(r.GetRight() - bw * 0.75f, r.Y - bh * 0.2f, bw, bh);
                Gdiplus::GraphicsPath p;
                AddRoundRect(p, pill, bh / 2);
                Gdiplus::SolidBrush red(Gdiplus::Color(255, 255, 59, 48));
                g.FillPath(&red, &p);
                Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
                Gdiplus::StringFormat fmt;
                fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
                fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                g.DrawString(txt.c_str(), -1, &font, pill, &fmt, &white);
            }
            if (it.running) {
                float dot = std::max(4.0f, m.base * 0.09f);
                Gdiplus::SolidBrush brush(a.attention ? Gdiplus::Color(255, 255, 159, 10)
                                                      : Gdiplus::Color(220, 255, 255, 255));
                g.FillEllipse(&brush, it.x + it.w / 2 - dot / 2,
                              bg.GetBottom() - m.pad / 2.0f - dot / 2, dot, dot);
            }
        }

        // L'icône qu'on glisse suit la souris (pâle si elle va être retirée).
        if (d.dragging && d.dragApp) {
            float w = (float)m.base * 1.1f;
            float x = std::clamp((float)d.mouse.x - w / 2, 0.0f, (float)d.w - w);
            float y = std::clamp((float)d.mouse.y - w / 2, 0.0f, iconBottom - w);
            Gdiplus::RectF r(x, y, w, w);
            Gdiplus::ColorMatrix cm = {{{1, 0, 0, 0, 0},
                                        {0, 1, 0, 0, 0},
                                        {0, 0, 1, 0, 0},
                                        {0, 0, 0, d.dragRemove ? 0.35f : 0.9f, 0},
                                        {0, 0, 0, 0, 1}}};
            Gdiplus::ImageAttributes attrs;
            attrs.SetColorMatrix(&cm);
            if (d.dragApp->icon) {
                g.DrawImage(d.dragApp->icon.get(), r, 0, 0,
                            (Gdiplus::REAL)d.dragApp->icon->GetWidth(),
                            (Gdiplus::REAL)d.dragApp->icon->GetHeight(), Gdiplus::UnitPixel,
                            &attrs);
            }
            if (d.dragRemove) {
                Gdiplus::FontFamily family(L"Segoe UI");
                Gdiplus::Font font(&family, 12.0f * d.dpi / 96.0f, Gdiplus::FontStyleRegular,
                                   Gdiplus::UnitPixel);
                Gdiplus::SolidBrush text(Gdiplus::Color(230, 255, 255, 255));
                Gdiplus::StringFormat fmt;
                fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
                g.DrawString(L"Retirer", -1, &font,
                             Gdiplus::RectF(x - w, y + w + 2, w * 3, 20.0f * d.dpi / 96), &fmt,
                             &text);
            }
        }

        // Annonce d'une nouvelle version (cliquable), sur le dock principal.
        d.bannerRect = RECT{};
        if (d.primary && !g_updateVersion.empty() && !g_updateBusy && g_bannerUntil &&
            (LONG)(now - g_bannerUntil) < 0) {
            std::wstring txt = L"MonDock " + g_updateVersion +
                               L" est disponible : clique ici pour l'installer";
            Gdiplus::FontFamily family(L"Segoe UI");
            Gdiplus::Font font(&family, 13.0f * d.dpi / 96.0f, Gdiplus::FontStyleBold,
                               Gdiplus::UnitPixel);
            Gdiplus::RectF measured;
            g.MeasureString(txt.c_str(), -1, &font, Gdiplus::PointF(0, 0), &measured);
            float padX = 14.0f * d.dpi / 96, padY = 6.0f * d.dpi / 96;
            float bw = measured.Width + 2 * padX, bh = measured.Height + 2 * padY;
            float top = bg.Y - (float)(m.base * (m.maxScale - 1)) - bh - 10.0f * d.dpi / 96;
            Gdiplus::RectF banner((d.w - bw) / 2, std::max(0.0f, top), bw, bh);
            Gdiplus::GraphicsPath p;
            AddRoundRect(p, banner, bh / 2);
            Gdiplus::SolidBrush blue(Gdiplus::Color(240, 0, 103, 192));
            g.FillPath(&blue, &p);
            Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
            g.DrawString(txt.c_str(), -1, &font,
                         Gdiplus::PointF(banner.X + padX, banner.Y + padY), &white);
            float off = (float)(d.slide * d.slide * (3 - 2 * d.slide) * (m.reserve + 4));
            d.bannerRect = RECT{(LONG)banner.X, (LONG)(banner.Y + off), (LONG)banner.GetRight(),
                                (LONG)(banner.GetBottom() + off)};
        }

        // Bulle avec le nom de l'app survolée
        if (d.mouseIn && !d.dragging && d.slide == 0 && d.hover >= 0 &&
            d.hover < (int)d.items.size()) {
            Item& it = d.items[d.hover];
            Gdiplus::FontFamily family(L"Segoe UI");
            Gdiplus::Font font(&family, 13.0f * d.dpi / 96.0f, Gdiplus::FontStyleRegular,
                               Gdiplus::UnitPixel);
            Gdiplus::RectF measured;
            g.MeasureString(it.app->name.c_str(), -1, &font, Gdiplus::PointF(0, 0), &measured);
            float padX = 10.0f * d.dpi / 96, padY = 4.0f * d.dpi / 96;
            float bw = measured.Width + 2 * padX, bh = measured.Height + 2 * padY;
            float cx = it.x + it.w / 2;
            float top = iconBottom - it.w - BounceOffset(*it.app, m, now) - bh - 8.0f * d.dpi / 96;
            float left = std::clamp(cx - bw / 2, 4.0f, d.w - bw - 4.0f);
            Gdiplus::RectF bubble(left, std::max(0.0f, top), bw, bh);
            Gdiplus::GraphicsPath p;
            AddRoundRect(p, bubble, bh * 0.35f);
            Gdiplus::SolidBrush fill(Gdiplus::Color(230, 36, 36, 40));
            g.FillPath(&fill, &p);
            Gdiplus::Pen border(Gdiplus::Color(60, 255, 255, 255), 1.0f);
            g.DrawPath(&border, &p);
            Gdiplus::SolidBrush text(Gdiplus::Color(255, 255, 255, 255));
            g.DrawString(it.app->name.c_str(), -1, &font,
                         Gdiplus::PointF(bubble.X + padX, bubble.Y + padY), &text);
        }
    }
    g.Flush(Gdiplus::FlushIntentionSync);

    POINT dst{d.x, d.y}, src{0, 0};
    SIZE size{d.w, d.h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(d.hwnd, nullptr, &dst, &size, d.memDC, &src, 0, &bf, ULW_ALPHA);
}

// Fait avancer la loupe, les rebonds et le glissement. Vrai si ça bouge encore.
bool Step(Dock& d) {
    Metrics m = GetMetrics(d.dpi);
    std::vector<float> centers;
    Layout(d, m, true, &centers, nullptr);
    bool moving = false;
    DWORD now = GetTickCount();
    for (int i = 0; i < (int)d.items.size(); i++) {
        Item& it = d.items[i];
        double target = 1.0;
        if (d.mouseIn && !d.dragging && d.slide == 0 && m.maxScale > 1.0) {
            double dist = std::fabs(d.mouse.x - centers[i]) / m.base;
            const double range = 2.2;
            if (dist < range)
                target = 1.0 + (m.maxScale - 1.0) * 0.5 * (1 + std::cos(kPi * dist / range));
        }
        double diff = target - it.scale;
        if (std::fabs(diff) < 0.003) {
            it.scale = target;
        } else {
            it.scale += diff * 0.32;
            moving = true;
        }
        App& a = *it.app;
        if (a.bounceUntil) {
            if ((LONG)(now - a.bounceUntil) < 0) {
                moving = true;
            } else if (a.launching) {
                a.launching = false;  // l'app ne s'est jamais ouverte
                a.bounceUntil = 0;
            } else {
                a.bounceUntil = 0;
            }
        }
    }
    // Glissement (caché / montré)
    double slideTarget = d.wantHidden ? 1.0 : 0.0;
    if (d.slide != slideTarget) {
        double speed = d.wantHidden ? 0.075 : 0.11;
        d.slide = d.slide < slideTarget ? std::min(slideTarget, d.slide + speed)
                                        : std::max(slideTarget, d.slide - speed);
        moving = true;
    }
    // Survol (sur la mise en page réelle)
    Layout(d, m, false, nullptr, nullptr);
    int hover = -1;
    if (d.mouseIn && !d.dragging)
        for (int i = 0; i < (int)d.items.size(); i++)
            if (d.mouse.x >= d.items[i].x - m.gap / 2.0f &&
                d.mouse.x < d.items[i].x + d.items[i].w + m.gap / 2.0f)
                hover = i;
    d.hover = hover;
    return moving;
}

void Animate(Dock& d) {
    if (!d.animating) {
        d.animating = true;
        SetTimer(d.hwnd, kTimerAnim, 15, nullptr);
    }
}
void AnimateAll() {
    for (auto& d : g_docks) Animate(*d);
}

// ---------------------------------------------------------------------------
// Position, barre des tâches, appbar

void EnsureSurface(Dock& d, int w, int h) {
    if (d.dib && w == d.w && h == d.h) return;
    if (!d.memDC) d.memDC = CreateCompatibleDC(nullptr);
    if (d.dib) {
        SelectObject(d.memDC, d.oldBmp);
        DeleteObject(d.dib);
        d.dib = nullptr;
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    d.dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &d.bits, nullptr, 0);
    d.oldBmp = (HBITMAP)SelectObject(d.memDC, d.dib);
    d.w = w;
    d.h = h;
}

void AppBarRegister(Dock& d, bool on) {
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = d.hwnd;
    if (on && !d.appbar) {
        abd.uCallbackMessage = WM_APPBAR_CB;
        d.appbar = SHAppBarMessage(ABM_NEW, &abd) != 0;
    } else if (!on && d.appbar) {
        SHAppBarMessage(ABM_REMOVE, &abd);
        d.appbar = false;
    }
}

void Reposition(Dock& d) {
    if (!d.hwnd) return;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(d.mon, &mi)) return;
    d.rcMon = mi.rcMonitor;
    d.rcWork = mi.rcWork;
    Metrics m = GetMetrics(d.dpi);

    int bottom = g_set.hideTaskbar ? mi.rcMonitor.bottom : mi.rcWork.bottom;
    if (d.appbar) {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = d.hwnd;
        abd.uEdge = ABE_BOTTOM;
        abd.rc = RECT{mi.rcMonitor.left, mi.rcMonitor.bottom - m.reserve,
                      mi.rcMonitor.right, mi.rcMonitor.bottom};
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.top = abd.rc.bottom - m.reserve;
        SHAppBarMessage(ABM_SETPOS, &abd);
        bottom = abd.rc.bottom;
    }
    EnsureSurface(d, mi.rcMonitor.right - mi.rcMonitor.left, m.height);
    d.x = mi.rcMonitor.left;
    d.y = bottom - m.height;
    SetWindowPos(d.hwnd, HWND_TOPMOST, d.x, d.y, d.w, d.h, SWP_NOACTIVATE);
    Step(d);
    Render(d);
}

void RepositionAll() {
    static bool busy = false;
    if (busy) return;
    busy = true;
    for (auto& d : g_docks) Reposition(*d);
    busy = false;
}

void ForEachTaskbar(void (*fn)(HWND)) {
    if (HWND t = FindWindowW(L"Shell_TrayWnd", nullptr)) fn(t);
    HWND s = nullptr;
    while ((s = FindWindowExW(nullptr, s, L"Shell_SecondaryTrayWnd", nullptr))) fn(s);
}

void ApplyTaskbar() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return;
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = tray;
    UINT state = (UINT)SHAppBarMessage(ABM_GETSTATE, &abd);
    if (g_set.hideTaskbar) {
        // Auto-masquage : la barre ne réserve plus de place en bas.
        if (!(state & ABS_AUTOHIDE)) {
            abd.lParam = state | ABS_AUTOHIDE;
            SHAppBarMessage(ABM_SETSTATE, &abd);
            g_turnedAutoHide = true;
            IniSetInt(L"Etat", L"AutoMasquageActive", 1);
        }
        ForEachTaskbar([](HWND h) {
            if (IsWindowVisible(h)) ShowWindow(h, SW_HIDE);
        });
        if (!g_taskbarHiddenByUs) {
            g_taskbarHiddenByUs = true;
            IniSetInt(L"Etat", L"BarreCachee", 1);
        }
    } else {
        if (g_taskbarHiddenByUs) {
            ForEachTaskbar([](HWND h) { ShowWindow(h, SW_SHOWNA); });
            g_taskbarHiddenByUs = false;
            IniSetInt(L"Etat", L"BarreCachee", 0);
        }
        if (g_turnedAutoHide) {
            abd.lParam = state & ~ABS_AUTOHIDE;
            SHAppBarMessage(ABM_SETSTATE, &abd);
            g_turnedAutoHide = false;
            IniSetInt(L"Etat", L"AutoMasquageActive", 0);
        }
    }
}

// --- Caché / montré ---------------------------------------------------------

struct MaxCtx {
    HMONITOR mon;
    bool found;
};

// Une fenêtre agrandie, même si elle appartient à une autre (les apps Delphi
// par exemple : la fenêtre principale est « possédée » par une fenêtre
// TApplication invisible).
bool CountsAsMaximized(HWND h) {
    if (!IsWindowVisible(h) || IsIconic(h) || !IsZoomed(h) || IsDockWindow(h)) return false;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return false;
    int cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked)
        return false;
    return true;
}

BOOL CALLBACK FindMaximizedProc(HWND h, LPARAM lp) {
    auto* ctx = (MaxCtx*)lp;
    if (CountsAsMaximized(h) && MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) == ctx->mon) {
        ctx->found = true;
        return FALSE;
    }
    return TRUE;
}

bool ForegroundIsFullscreenOn(const Dock& d) {
    HWND fg = GetForegroundWindow();
    if (!fg || IsDockWindow(fg) || IsZoomed(fg)) return false;
    if (MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) != d.mon) return false;
    wchar_t cls[64];
    GetClassNameW(fg, cls, ARRAYSIZE(cls));
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW")) return false;
    RECT r;
    if (!GetWindowRect(fg, &r)) return false;
    return r.left <= d.rcMon.left && r.top <= d.rcMon.top && r.right >= d.rcMon.right &&
           r.bottom >= d.rcMon.bottom;
}

void UpdateWant(Dock& d) {
    bool peek = d.peekUntil && (LONG)(GetTickCount() - d.peekUntil) < 0;
    if (!peek) d.peekUntil = 0;
    bool want = g_set.autoHide && d.maximized && !d.revealed && !peek;
    if (want != d.wantHidden) {
        d.wantHidden = want;
        Animate(d);
    }
}

void UpdateHiddenStates() {
    for (auto& dp : g_docks) {
        Dock& d = *dp;
        // Plein écran : complètement caché.
        bool full = d.fullscreenApp || ForegroundIsFullscreenOn(d);
        if (full != d.hiddenFull) {
            d.hiddenFull = full;
            ShowWindow(d.hwnd, full ? SW_HIDE : SW_SHOWNOACTIVATE);
            if (!full)
                SetWindowPos(d.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        // Une fenêtre agrandie sur cet écran : il glisse sous le bord.
        MaxCtx ctx{d.mon, false};
        if (g_set.autoHide) EnumWindows(FindMaximizedProc, (LPARAM)&ctx);
        bool wasMax = d.maximized;
        d.maximized = ctx.found;
        if (!d.maximized) d.revealed = false;
        if (d.maximized && !wasMax && !d.mouseIn) d.revealed = false;
        UpdateWant(d);
    }
}

// La souris au bord du bas fait réapparaître un dock caché ; il repart quand
// elle s'en éloigne.
void CheckMouse() {
    if (!g_set.autoHide) return;
    POINT c;
    if (!GetCursorPos(&c)) return;
    DWORD now = GetTickCount();
    for (auto& dp : g_docks) {
        Dock& d = *dp;
        if (!d.maximized || d.hiddenFull) continue;
        Metrics m = GetMetrics(d.dpi);
        int bottom = d.y + d.h;
        float left = d.x + d.bg.X - m.base, right = d.x + d.bg.GetRight() + m.base;
        bool inX = c.x >= left && c.x <= right && c.x >= d.rcMon.left && c.x < d.rcMon.right;
        // Le bas du dock, ou le tout bas de l'écran (sous la barre Windows).
        bool atEdge = inX && ((c.y >= bottom - 3 && c.y <= bottom + 2) ||
                              c.y >= d.rcMon.bottom - 3);
        float top = d.y + d.bg.Y - (float)(m.base * (m.maxScale - 1)) - 12;
        bool over = inX && c.y >= top && c.y <= d.rcMon.bottom;
        // La souris est partie sans que Windows le signale (le dock a glissé
        // sous elle) : on l'oublie.
        if (d.dragging) continue;
        if (d.mouseIn && !over) {
            d.mouseIn = false;
            d.hover = -1;
            Animate(d);
        }
        if (!d.revealed) {
            if (atEdge) {
                d.revealed = true;
                d.leaveTick = 0;
            }
        } else if (over || g_menuOpen || (g_prev.shown && g_prev.dock == &d)) {
            d.leaveTick = 0;
        } else if (!d.leaveTick) {
            d.leaveTick = now;
        } else if (now - d.leaveTick > kHideDelayMs) {
            d.revealed = false;
            d.leaveTick = 0;
        }
        UpdateWant(d);
    }
}

// ---------------------------------------------------------------------------
// Docks (un par écran)

LRESULT CALLBACK DockProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

BOOL CALLBACK MonitorEnumProc(HMONITOR mon, HDC, LPRECT, LPARAM lp) {
    ((std::vector<HMONITOR>*)lp)->push_back(mon);
    return TRUE;
}

void FreeDock(Dock& d) {
    if (d.hwnd) {
        KillTimer(d.hwnd, kTimerAnim);
        AppBarRegister(d, false);
        SetWindowLongPtrW(d.hwnd, GWLP_USERDATA, 0);
        DestroyWindow(d.hwnd);
        d.hwnd = nullptr;
    }
    if (d.dib) {
        SelectObject(d.memDC, d.oldBmp);
        DeleteObject(d.dib);
        d.dib = nullptr;
    }
    if (d.memDC) {
        DeleteDC(d.memDC);
        d.memDC = nullptr;
    }
}

void DestroyDocks() {
    for (auto& d : g_docks) FreeDock(*d);
    g_docks.clear();
}

void CreateDocks() {
    HidePreview();
    g_hoverApp = nullptr;
    DestroyDocks();
    std::vector<HMONITOR> mons;
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc, (LPARAM)&mons);
    HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    bool multi = g_set.allMonitors && RegDword(kAdvancedKey, L"MMTaskbarEnabled", 1) != 0;
    // Écran 0 = principal, puis les autres de gauche à droite (de haut en bas).
    auto leftTop = [](HMONITOR m) {
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(m, &mi);
        return std::make_pair(mi.rcMonitor.left, mi.rcMonitor.top);
    };
    std::sort(mons.begin(), mons.end(), [&](HMONITOR a, HMONITOR b) {
        if ((a == primary) != (b == primary)) return a == primary;
        return leftTop(a) < leftTop(b);
    });
    for (int index = 0; index < (int)mons.size(); index++) {
        HMONITOR mon = mons[index];
        if (!multi && mon != primary) continue;
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(mon, &mi)) continue;
        auto d = std::make_unique<Dock>();
        d->mon = mon;
        d->primary = mon == primary;
        d->screen = index;
        d->rcMon = mi.rcMonitor;
        d->rcWork = mi.rcWork;
        d->hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kDockClass, L"MonDock", WS_POPUP, mi.rcMonitor.left,
            mi.rcMonitor.bottom - 10, 10, 10, nullptr, nullptr, g_inst, nullptr);
        if (!d->hwnd) continue;
        SetWindowLongPtrW(d->hwnd, GWLP_USERDATA, (LONG_PTR)d.get());
        d->dpi = (int)GetDpiForWindow(d->hwnd);
        g_docks.push_back(std::move(d));
    }
    ResetIcons();  // la taille dépend du DPI des écrans
    for (auto& d : g_docks) {
        RebuildItems(*d);
        AppBarRegister(*d, UseAppBar());
    }
    RepositionAll();
    UpdateHiddenStates();
    for (auto& d : g_docks) {
        d->slide = d->wantHidden ? 1.0 : 0.0;
        Render(*d);
        if (!d->hiddenFull) ShowWindow(d->hwnd, SW_SHOWNOACTIVATE);
    }
}

bool AnyDragging() {
    for (auto& d : g_docks)
        if (d->dragging) return true;
    return false;
}

void RefreshAll() {
    if (AnyDragging()) return;  // l'ordre bouge sous la souris : on attend le dépôt
    bool changed = RefreshApps();
    if (g_prev.shown && !AppAlive(g_prev.app)) HidePreview();
    if (!AppAlive(g_hoverApp)) g_hoverApp = nullptr;
    for (auto& d : g_docks)
        if (RebuildItems(*d) || changed) Animate(*d);
}

// ---------------------------------------------------------------------------
// Actions

void Activate(HWND h) {
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    if (!SetForegroundWindow(h)) SwitchToThisWindow(h, TRUE);
}

void PressWinKey() {
    INPUT in[2]{};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_LWIN;
    in[1] = in[0];
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

void Launch(App& a) {
    if (a.launch.empty()) return;
    if (StartsWithI(a.launch, L"aumid:")) {
        std::wstring arg = L"shell:AppsFolder\\" + a.launch.substr(6);
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(nullptr, L"open", a.launch.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    DWORD now = GetTickCount();
    a.launching = true;
    a.bounceStart = now;
    a.bounceUntil = now + kBounceMs * 6;
    AnimateAll();
}

void ShowMenu(Dock& d, int index, POINT screenPt);

void Click(Dock& d, int index) {
    HidePreview();
    if (index < 0 || index >= (int)d.items.size()) return;
    App& a = *d.items[index].app;
    if (a.isStart) {
        PressWinKey();
        return;
    }
    if (a.isTrash) {  // le menu de la corbeille, comme CorbeilleDock
        Metrics m = GetMetrics(d.dpi);
        POINT pt{d.x + (int)(d.items[index].x + d.items[index].w / 2), d.y + d.h - m.reserve};
        ShowMenu(d, index, pt);
        return;
    }
    std::vector<HWND> wins = WindowsFor(d, a);
    if (wins.empty()) wins = a.windows;  // ses fenêtres sont sur un autre écran
    wins.erase(std::remove_if(wins.begin(), wins.end(), [](HWND h) { return !IsWindow(h); }),
               wins.end());
    if (wins.empty()) {
        Launch(a);
        return;
    }
    a.attention = false;
    HWND fg = GetForegroundWindow();
    auto it = std::find(wins.begin(), wins.end(), fg);
    if (it != wins.end() && !IsIconic(fg)) {
        if (wins.size() > 1)
            Activate(wins.back());  // passe à la fenêtre suivante
        else
            ShowWindow(fg, SW_MINIMIZE);
    } else {
        Activate(wins.front());
    }
}

// Épingle ou retire l'app du dock de cet écran seulement.
void TogglePin(int screen, App* target) {
    if (!target || target->isStart) return;
    EnsurePins(screen);
    auto& list = g_pins[screen];
    auto pos = std::find(list.begin(), list.end(), target);
    if (pos != list.end()) {
        list.erase(pos);
    } else {
        if (target->launch.empty()) target->launch = target->exe;
        if (target->launch.empty()) return;
        list.push_back(target);
    }
    SavePinned(screen);
    RefreshAll();  // (oublie l'app si elle n'est plus épinglée ni ouverte)
    AnimateAll();
}

// --- Images des fenêtres -----------------------------------------------------

struct OwnedCtx {
    HWND owner, best;
    int area;
};

BOOL CALLBACK FindOwnedProc(HWND h, LPARAM lp) {
    auto* ctx = (OwnedCtx*)lp;
    if (GetWindow(h, GW_OWNER) != ctx->owner || !IsWindowVisible(h)) return TRUE;
    RECT r;
    GetWindowRect(h, &r);
    int area = (r.right - r.left) * (r.bottom - r.top);
    if (area > ctx->area) {
        ctx->area = area;
        ctx->best = h;
    }
    return TRUE;
}

bool HasNoSize(HWND h) {
    RECT r;
    return !GetWindowRect(h, &r) || r.right - r.left <= 4 || r.bottom - r.top <= 4;
}

// La fenêtre à montrer pour un bouton : chez les apps Delphi,
// le bouton est une fenêtre vide et la vraie fenêtre lui « appartient ».
HWND PreviewTarget(HWND h) {
    if (!HasNoSize(h) || IsIconic(h)) return h;
    OwnedCtx ctx{h, nullptr, 0};
    EnumWindows(FindOwnedProc, (LPARAM)&ctx);
    return ctx.best ? ctx.best : h;
}

bool IsOurWindow(HWND h) { return IsDockWindow(h) || h == g_prev.hwnd; }

// Prend une petite image de la fenêtre (affichée, non réduite).
void CaptureSnapshot(HWND h) {
    if (!h || IsOurWindow(h) || !IsWindowVisible(h) || IsIconic(h)) return;
    if (GetAncestor(h, GA_ROOT) != h) return;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && !(ex & WS_EX_APPWINDOW)) return;
    RECT r;
    if (!GetWindowRect(h, &r)) return;
    int w = r.right - r.left, ht = r.bottom - r.top;
    if (w < 80 || ht < 60 || w > 10000 || ht > 10000) return;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -ht;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) return;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, dib);
    const UINT PW_RENDERFULLCONTENT_ = 2;
    BOOL ok = PrintWindow(h, dc, PW_RENDERFULLCONTENT_);
    GdiFlush();
    if (ok) {
        Gdiplus::Bitmap full(w, ht, w * 4, PixelFormat32bppRGB, (BYTE*)bits);
        int sw = std::min(w, 480), sh = std::max(1, ht * sw / w);
        auto snap = std::make_shared<Gdiplus::Bitmap>(sw, sh, PixelFormat32bppARGB);
        {
            Gdiplus::Graphics g(snap.get());
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
            g.DrawImage(&full, 0, 0, sw, sh);
        }
        g_snaps[h] = snap;
        // (Delphi : on la range aussi sous la fenêtre du bouton.)
        if (HWND owner = GetWindow(h, GW_OWNER))
            if (HasNoSize(owner)) g_snaps[owner] = snap;
    }
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(dib);
}

void PurgeSnapshots() {
    for (auto it = g_snaps.begin(); it != g_snaps.end();)
        it = IsWindow(it->first) ? std::next(it) : g_snaps.erase(it);
}

// --- Aperçu des fenêtres --------------------------------------------------------

bool AppAlive(const App* a) {
    if (!a) return false;
    if (a == g_startApp.get() || a == g_trashApp.get()) return true;
    for (auto& up : g_apps)
        if (up.get() == a) return true;
    return false;
}

void HidePreview() {
    for (auto& c : g_prev.cells)
        if (c.thumb) DwmUnregisterThumbnail(c.thumb);
    g_prev.cells.clear();
    if (g_prev.hwnd) {
        KillTimer(g_prev.hwnd, 1);
        ShowWindow(g_prev.hwnd, SW_HIDE);
    }
    g_prev.shown = false;
    g_prev.app = nullptr;
    g_prev.dock = nullptr;
    g_prev.hover = -1;
    g_prev.hideTick = 0;
}

// Les fenêtres de l'app en vignettes (images en direct de Windows), au-dessus
// de son icône.
void ShowPreview(Dock& d, App* a) {
    std::vector<HWND> wins = WindowsFor(d, *a);
    if (wins.empty()) wins = a->windows;
    auto itemPos = std::find_if(d.items.begin(), d.items.end(),
                                [&](Item& it) { return it.app == a; });
    if (wins.empty() || itemPos == d.items.end()) {
        HidePreview();
        return;
    }
    for (auto& c : g_prev.cells)
        if (c.thumb) DwmUnregisterThumbnail(c.thumb);
    g_prev.cells.clear();

    double s = d.dpi / 96.0;
    int pad = (int)(10 * s), titleH = (int)(26 * s);
    int n = (int)std::min<size_t>(wins.size(), 10);
    double cellW = 220 * s, cellH = 138 * s;
    double avail = (d.rcMon.right - d.rcMon.left) - 40 * s;
    if (n * cellW + (n + 1) * pad > avail) {
        double k = (avail - (n + 1) * pad) / (n * cellW);
        cellW *= k;
        cellH *= k;
    }
    int totalW = (int)(n * cellW + (n + 1) * pad);
    int totalH = (int)(titleH + cellH + 2 * pad);

    for (int i = 0; i < n; i++) {
        PreviewCell c;
        c.win = wins[i];
        int x0 = (int)(pad + i * (cellW + pad));
        c.cell = RECT{x0, pad, (int)(x0 + cellW), (int)(pad + titleH + cellH)};
        int cs = (int)(titleH * 0.7);
        c.closeRect = RECT{c.cell.right - cs - 2, pad + (titleH - cs) / 2, c.cell.right - 2,
                           pad + (titleH - cs) / 2 + cs};
        RECT area{x0, pad + titleH, (int)(x0 + cellW), (int)(pad + titleH + cellH)};
        c.thumbRect = area;
        auto fit = [&](int sw, int sh) {
            if (sw <= 0 || sh <= 0) return;
            double k = std::min((area.right - area.left) / (double)sw,
                                (area.bottom - area.top) / (double)sh);
            int w = (int)(sw * k), h = (int)(sh * k);
            int cx = (area.left + area.right) / 2, cy = (area.top + area.bottom) / 2;
            c.thumbRect = RECT{cx - w / 2, cy - h / 2, cx - w / 2 + w, cy - h / 2 + h};
        };
        HWND target = PreviewTarget(c.win);
        bool live = !IsIconic(target) && IsWindowVisible(target) && !HasNoSize(target);
        if (!live) {  // réduite : sa dernière image, si on en a une
            auto s1 = g_snaps.find(target);
            auto s2 = g_snaps.find(c.win);
            if (s1 != g_snaps.end()) c.snap = s1->second;
            else if (s2 != g_snaps.end()) c.snap = s2->second;
            if (c.snap) fit((int)c.snap->GetWidth(), (int)c.snap->GetHeight());
        }
        if (live && SUCCEEDED(DwmRegisterThumbnail(g_prev.hwnd, target, &c.thumb))) {
            SIZE src{};
            DwmQueryThumbnailSourceSize(c.thumb, &src);
            fit(src.cx, src.cy);
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY |
                        DWM_TNP_SOURCECLIENTAREAONLY;
            p.rcDestination = c.thumbRect;
            p.fVisible = TRUE;
            p.opacity = 255;
            p.fSourceClientAreaOnly = FALSE;
            DwmUpdateThumbnailProperties(c.thumb, &p);
        }
        g_prev.cells.push_back(c);
    }

    Metrics m = GetMetrics(d.dpi);
    int cx = d.x + (int)(itemPos->x + itemPos->w / 2);
    int x = std::clamp(cx - totalW / 2, (int)d.rcMon.left + 8, (int)d.rcMon.right - totalW - 8);
    int y = d.y + (int)d.bg.Y - (int)(m.base * (m.maxScale - 1)) - totalH - (int)(6 * s);
    y = std::max(y, (int)d.rcMon.top + 8);
    g_prev.dpi = d.dpi;
    g_prev.dock = &d;
    g_prev.app = a;
    g_prev.hover = -1;
    g_prev.hideTick = 0;
    g_prev.shown = true;
    SetWindowPos(g_prev.hwnd, HWND_TOPMOST, x, y, totalW, totalH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_prev.hwnd, nullptr, FALSE);
}

// Toutes les 50 ms : montre l'aperçu après un court survol d'une app ouverte,
// le cache quand la souris n'est plus ni sur l'icône ni sur l'aperçu.
void CheckPreview() {
    if (g_menuOpen) {
        if (g_prev.shown) HidePreview();
        return;
    }
    Dock* cd = nullptr;
    App* ca = nullptr;
    for (auto& dp : g_docks) {
        Dock& d = *dp;
        if (d.mouseIn && !d.dragging && d.slide == 0 && d.hover >= 0 &&
            d.hover < (int)d.items.size()) {
            Item& it = d.items[d.hover];
            if (!it.app->isStart && it.running) {
                cd = &d;
                ca = it.app;
            }
        }
    }
    DWORD now = GetTickCount();
    if (ca) {
        g_prev.hideTick = 0;
        if (g_prev.shown && g_prev.app == ca && g_prev.dock == cd) return;
        if (ca != g_hoverApp) {
            g_hoverApp = ca;
            g_hoverStart = now;
        }
        // Déjà ouvert pour une autre app : on passe tout de suite à celle-ci.
        if (g_prev.shown || now - g_hoverStart >= 500) ShowPreview(*cd, ca);
        return;
    }
    g_hoverApp = nullptr;
    if (!g_prev.shown) return;
    POINT c;
    GetCursorPos(&c);
    RECT r;
    GetWindowRect(g_prev.hwnd, &r);
    InflateRect(&r, 6, 6);
    if (PtInRect(&r, c)) {
        g_prev.hideTick = 0;
    } else if (!g_prev.hideTick) {
        g_prev.hideTick = now;
    } else if (now - g_prev.hideTick > 350) {
        HidePreview();
    }
}

void PaintPreview(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    int W = rc.right, H = rc.bottom;
    if (W > 0 && H > 0) {
        Gdiplus::Bitmap buf(W, H, PixelFormat32bppPARGB);
        Gdiplus::Graphics g(&buf);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        g.Clear(Gdiplus::Color(255, 32, 32, 36));
        float s = g_prev.dpi / 96.0f;
        Gdiplus::FontFamily family(L"Segoe UI");
        Gdiplus::Font font(&family, 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::StringFormat fmt;
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 240, 240, 240));
        for (int i = 0; i < (int)g_prev.cells.size(); i++) {
            auto& c = g_prev.cells[i];
            if (i == g_prev.hover) {
                Gdiplus::RectF hr((float)c.cell.left - 4 * s, (float)c.cell.top - 4 * s,
                                  (float)(c.cell.right - c.cell.left) + 8 * s,
                                  (float)(c.cell.bottom - c.cell.top) + 8 * s);
                Gdiplus::GraphicsPath p;
                AddRoundRect(p, hr, 8 * s);
                Gdiplus::SolidBrush hl(Gdiplus::Color(255, 58, 58, 66));
                g.FillPath(&hl, &p);
            }
            wchar_t title[256] = L"";
            GetWindowTextW(c.win, title, ARRAYSIZE(title));
            float closeW = (float)(c.closeRect.right - c.closeRect.left) + 6 * s;
            float titleH = (float)(2 * (c.closeRect.top - c.cell.top) +
                                   (c.closeRect.bottom - c.closeRect.top));
            Gdiplus::RectF tr((float)c.cell.left + 2 * s, (float)c.cell.top,
                              (float)(c.cell.right - c.cell.left) - closeW - 4 * s, titleH);
            g.DrawString(title, -1, &font, tr, &fmt, &white);
            if (!c.thumb && c.snap) {  // réduite : sa dernière image
                Gdiplus::RectF dst((float)c.thumbRect.left, (float)c.thumbRect.top,
                                   (float)(c.thumbRect.right - c.thumbRect.left),
                                   (float)(c.thumbRect.bottom - c.thumbRect.top));
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                g.DrawImage(c.snap.get(), dst);
            } else if (!c.thumb && g_prev.app && g_prev.app->icon) {  // sans image : son icône
                float sz = std::min(64.0f * s, (float)(c.cell.bottom - c.closeRect.bottom) * 0.7f);
                float cx = (c.cell.left + c.cell.right) / 2.0f;
                float cy = (c.closeRect.bottom + c.cell.bottom) / 2.0f;
                g.DrawImage(g_prev.app->icon.get(), cx - sz / 2, cy - sz / 2, sz, sz);
            }
            if (i == g_prev.hover) {  // bouton fermer
                Gdiplus::RectF cr((float)c.closeRect.left, (float)c.closeRect.top,
                                  (float)(c.closeRect.right - c.closeRect.left),
                                  (float)(c.closeRect.bottom - c.closeRect.top));
                Gdiplus::SolidBrush cb(Gdiplus::Color(255, 196, 43, 28));
                g.FillEllipse(&cb, cr);
                Gdiplus::Pen x(Gdiplus::Color(255, 255, 255, 255), 1.6f * s);
                float in = cr.Width * 0.32f;
                g.DrawLine(&x, cr.X + in, cr.Y + in, cr.GetRight() - in, cr.GetBottom() - in);
                g.DrawLine(&x, cr.GetRight() - in, cr.Y + in, cr.X + in, cr.GetBottom() - in);
            }
        }
        Gdiplus::Graphics screen(dc);
        screen.DrawImage(&buf, 0, 0);
    }
    EndPaint(h, &ps);
}

int PreviewCellAt(int x, int y) {
    for (int i = 0; i < (int)g_prev.cells.size(); i++) {
        RECT r = g_prev.cells[i].cell;
        InflateRect(&r, 5, 5);
        if (PtInRect(&r, POINT{x, y})) return i;
    }
    return -1;
}

void Activate(HWND h);

LRESULT CALLBACK PreviewProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT:
            PaintPreview(h);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_MOUSEMOVE: {
            int i = PreviewCellAt(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            TrackMouseEvent(&tme);
            if (i != g_prev.hover) {
                g_prev.hover = i;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            g_prev.hover = -1;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_LBUTTONUP:
        case WM_MBUTTONUP: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int i = PreviewCellAt(pt.x, pt.y);
            if (i < 0) return 0;
            HWND win = g_prev.cells[i].win;
            if (msg == WM_MBUTTONUP || PtInRect(&g_prev.cells[i].closeRect, pt)) {
                PostMessageW(win, WM_CLOSE, 0, 0);
                SetTimer(h, 1, 400, nullptr);  // refait l'aperçu sans elle
            } else {
                HidePreview();
                if (IsWindow(win)) Activate(win);
            }
            return 0;
        }
        case WM_TIMER:
            KillTimer(h, 1);
            if (g_prev.shown && g_prev.dock && AppAlive(g_prev.app)) {
                std::vector<HWND> wins = WindowsFor(*g_prev.dock, *g_prev.app);
                for (auto& c : g_prev.cells)  // les fenêtres fermées partent tout de suite
                    if (!IsWindow(c.win) || !IsWindowVisible(c.win))
                        g_prev.app->windows.erase(
                            std::remove(g_prev.app->windows.begin(), g_prev.app->windows.end(), c.win),
                            g_prev.app->windows.end());
                ShowPreview(*g_prev.dock, g_prev.app);
            } else {
                HidePreview();
            }
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// --- Pastilles et notifications ---------------------------------------------

bool IsRecycleApp(const App& a) {
    return EndsWithI(a.exe, L"\\corbeilledock.exe") ||
           Lower(a.launch).find(L"645ff040-5081-101b-9f08-00aa002f954e") != std::wstring::npos ||
           EqualI(a.name, L"Corbeille") || EqualI(a.name, L"Recycle Bin");
}
bool IsOutlookApp(const App& a) { return EndsWithI(a.exe, L"\\outlook.exe"); }

// Une app qui demande l'attention : son icône rebondit et un dock caché
// ressort quelques secondes pour la montrer.
void Notify(App& a) {
    DWORD now = GetTickCount();
    a.bounceStart = now;
    a.bounceUntil = now + kBounceMs * 3;
    for (auto& d : g_docks) {
        bool has = std::any_of(d->items.begin(), d->items.end(),
                               [&](Item& it) { return it.app == &a; });
        if (has && g_set.autoHide && d->maximized && !d->hiddenFull) {
            d->peekUntil = now + 3500;
            UpdateWant(*d);
        }
    }
    AnimateAll();
}

void UpdateRecycleBadges() {
    SHQUERYRBINFO info{sizeof(info)};
    int count = SUCCEEDED(SHQueryRecycleBinW(nullptr, &info)) ? (int)info.i64NumItems : 0;
    bool changed = false;
    auto apply = [&](App& a) {
        if (a.badge == count) return;
        if ((a.badge > 0) != (count > 0) && a.isTrash) {  // vide <-> pleine : autre icône
            a.icon.reset();
            a.iconTried = false;
        }
        a.badge = count;
        changed = true;
    };
    for (auto& a : g_apps)
        if (IsRecycleApp(*a)) apply(*a);
    if (g_trashApp) apply(*g_trashApp);
    if (changed) AnimateAll();
}

// La corbeille sur le bureau (réglage de Windows « Icônes du Bureau »).
bool DesktopTrashShown() {
    return RegDword(kHideIconsKey, kRecycleGuid, 0) == 0;
}
void SetDesktopTrash(bool show) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kHideIconsKey, 0, nullptr, 0, KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    DWORD v = show ? 0 : 1;
    RegSetValueExW(key, kRecycleGuid, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(key);
    // Le bureau se redessine avec le nouveau réglage.
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    HWND progman = FindWindowW(L"Progman", nullptr);
    HWND view = progman ? FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr) : nullptr;
    if (!view) {  // (parfois sous une fenêtre WorkerW)
        HWND w = nullptr;
        while (!view && (w = FindWindowExW(nullptr, w, L"WorkerW", nullptr)))
            view = FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr);
    }
    if (view) PostMessageW(view, WM_COMMAND, 0x7103, 0);  // Actualiser
}

// Menu de la corbeille : ouvrir, vider (avec le nombre et la taille).
enum TrashMenuId : UINT { ID_TRASH_OPEN = 300, ID_TRASH_EMPTY };
void AddTrashItems(HMENU menu) {
    SHQUERYRBINFO info{sizeof(info)};
    SHQueryRecycleBinW(nullptr, &info);
    AppendMenuW(menu, MF_STRING, ID_TRASH_OPEN, L"Ouvrir la corbeille");
    std::wstring label = L"Vider la corbeille";
    if (info.i64NumItems > 0) {
        wchar_t size[64];
        StrFormatByteSizeW(info.i64Size, size, ARRAYSIZE(size));
        label += L" (" + std::to_wstring(info.i64NumItems) +
                 (info.i64NumItems > 1 ? L" éléments, " : L" élément, ") + size + L")";
    }
    AppendMenuW(menu, MF_STRING | (info.i64NumItems > 0 ? 0 : MF_GRAYED), ID_TRASH_EMPTY,
                label.c_str());
}
void RunTrashCommand(UINT cmd, HWND owner) {
    if (cmd == ID_TRASH_OPEN) {
        ShellExecuteW(nullptr, L"open", L"shell:RecycleBinFolder", nullptr, nullptr,
                      SW_SHOWNORMAL);
    } else if (cmd == ID_TRASH_EMPTY) {
        SHEmptyRecycleBinW(owner, nullptr, 0);  // Windows demande confirmation
        UpdateRecycleBadges();
    }
}

void OnOutlookCount(int n) {
    for (auto& a : g_apps) {
        if (!IsOutlookApp(*a)) continue;
        int badge = std::max(n, 0);
        if (n >= 0 && g_lastUnread >= 0 && n > g_lastUnread) Notify(*a);
        if (a->badge != badge) {
            a->badge = badge;
            AnimateAll();
        }
    }
    g_lastUnread = n;
}

bool DispCall(IDispatch* obj, const wchar_t* name, WORD flags, VARIANT* result,
              UINT argc = 0, VARIANT* argv = nullptr) {
    DISPID id;
    LPOLESTR n = (LPOLESTR)name;
    if (FAILED(obj->GetIDsOfNames(IID_NULL, &n, 1, LOCALE_USER_DEFAULT, &id))) return false;
    DISPPARAMS dp{argv, nullptr, argc, 0};
    VariantInit(result);
    return SUCCEEDED(obj->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &dp, result,
                                 nullptr, nullptr));
}

// Nombre de courriels non lus dans la boîte de réception d'Outlook (classique)
// déjà ouvert, ou -1.
int OutlookUnread() {
    if (!FindWindowW(L"rctrl_renwnd32", nullptr)) return -1;
    CLSID clsid;
    if (FAILED(CLSIDFromProgID(L"Outlook.Application", &clsid))) return -1;
    IUnknown* unk = nullptr;
    if (FAILED(GetActiveObject(clsid, nullptr, &unk)) || !unk) return -1;
    IDispatch* app = nullptr;
    unk->QueryInterface(IID_PPV_ARGS(&app));
    unk->Release();
    if (!app) return -1;
    int count = -1;
    VARIANT session;
    if (DispCall(app, L"Session", DISPATCH_PROPERTYGET, &session) &&
        session.vt == VT_DISPATCH && session.pdispVal) {
        VARIANT arg;
        VariantInit(&arg);
        arg.vt = VT_I4;
        arg.lVal = 6;  // olFolderInbox
        VARIANT folder;
        if (DispCall(session.pdispVal, L"GetDefaultFolder", DISPATCH_METHOD, &folder, 1, &arg) &&
            folder.vt == VT_DISPATCH && folder.pdispVal) {
            VARIANT unread;
            if (DispCall(folder.pdispVal, L"UnReadItemCount", DISPATCH_PROPERTYGET, &unread)) {
                VARIANT v;
                VariantInit(&v);
                if (SUCCEEDED(VariantChangeType(&v, &unread, 0, VT_I4))) count = v.lVal;
                VariantClear(&unread);
            }
            VariantClear(&folder);
        }
        VariantClear(&session);
    }
    app->Release();
    return count;
}

DWORD WINAPI OutlookThread(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int last = -2;
    do {
        int n = OutlookUnread();
        if (n != last) {
            last = n;
            PostMessageW(g_ctrl, WM_OUTLOOK_COUNT, (WPARAM)(INT_PTR)n, 0);
        }
    } while (WaitForSingleObject(g_stopEvent, 8000) == WAIT_TIMEOUT);
    CoUninitialize();
    return 0;
}

// --- Mises à jour (Releases GitHub) -------------------------------------------

// Télécharge une adresse https (redirections suivies) ; au plus maxBytes.
bool HttpGet(const std::wstring& url, std::string& out, size_t maxBytes) {
    out.clear();
    wchar_t host[256] = L"", path[2048] = L"", extra[1024] = L"";
    URL_COMPONENTS uc{sizeof(uc)};
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = ARRAYSIZE(extra);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS)
        return false;
    bool ok = false;
    HINTERNET session = WinHttpOpen(L"MonDock-maj", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    std::wstring object = std::wstring(path) + extra;
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", object.c_str(), nullptr,
                                              WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                         : nullptr;
    if (req && WinHttpSendRequest(req, L"Accept: application/vnd.github+json, */*\r\n",
                                  (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            ok = true;
            char buf[16384];
            DWORD read = 0;
            while (WinHttpReadData(req, buf, sizeof(buf), &read) && read) {
                out.append(buf, read);
                if (out.size() > maxBytes) {
                    ok = false;
                    break;
                }
            }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

// La valeur texte d'une clé JSON simple ("cle":"valeur"), à partir de pos.
std::string JsonString(const std::string& json, const std::string& key, size_t& pos) {
    std::string pat = "\"" + key + "\"";
    size_t k = json.find(pat, pos);
    if (k == std::string::npos) return {};
    size_t q1 = json.find('"', json.find(':', k + pat.size()) + 1);
    if (q1 == std::string::npos) return {};
    size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    pos = q2 + 1;
    return json.substr(q1 + 1, q2 - q1 - 1);
}

std::vector<int> ParseVersion(std::wstring v) {
    std::vector<int> r;
    int cur = -1;
    for (wchar_t c : v) {
        if (c >= L'0' && c <= L'9') {
            cur = (cur < 0 ? 0 : cur) * 10 + (c - L'0');
        } else if (cur >= 0) {
            r.push_back(cur);
            cur = -1;
        }
    }
    if (cur >= 0) r.push_back(cur);
    while (r.size() < 3) r.push_back(0);
    return r;
}

DWORD WINAPI UpdateCheckThread(void* param) {
    bool manual = param != nullptr;
    std::string json;
    UpdateInfo* found = nullptr;
    if (HttpGet(kReleasesApi, json, 2 * 1024 * 1024)) {
        size_t pos = 0;
        std::string tag = JsonString(json, "tag_name", pos);
        std::string url;
        for (size_t p = 0;;) {
            std::string u = JsonString(json, "browser_download_url", p);
            if (u.empty()) break;
            if (u.size() > strlen(kAssetName) &&
                u.compare(u.size() - strlen(kAssetName), std::string::npos, kAssetName) == 0)
                url = u;
        }
        std::wstring wtag(tag.begin(), tag.end()), wurl(url.begin(), url.end());
        if (!tag.empty() && !url.empty() && ParseVersion(wtag) > ParseVersion(kVersion)) {
            found = new UpdateInfo{wtag, wurl, manual};
        }
    }
    if (found || manual) {
        if (!found) found = new UpdateInfo{L"", L"", true};  // (à jour, ou hors ligne)
        if (!PostMessageW(g_ctrl, WM_UPDATE_FOUND, 0, (LPARAM)found)) delete found;
    }
    return 0;
}

void StartUpdateCheck(bool manual) {
    if (HANDLE t = CreateThread(nullptr, 0, UpdateCheckThread, manual ? (void*)1 : nullptr,
                                0, nullptr))
        CloseHandle(t);
}

DWORD WINAPI UpdateDownloadThread(void* param) {
    std::wstring* url = (std::wstring*)param;
    std::string data;
    std::wstring* path = nullptr;
    // Un vrai exe Windows (en-tête « MZ ») d'une taille raisonnable.
    if (HttpGet(*url, data, 64 * 1024 * 1024) && data.size() > 100 * 1024 &&
        data.compare(0, 2, "MZ") == 0) {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        std::wstring p = std::wstring(tmp) + L"MonDock-maj.exe";
        HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &written, nullptr) &&
                      written == data.size();
            CloseHandle(f);
            if (ok) path = new std::wstring(p);
        }
    }
    delete url;
    if (!PostMessageW(g_ctrl, WM_UPDATE_READY, 0, (LPARAM)path)) delete path;
    return 0;
}

void InstallUpdate() {
    if (g_updateBusy || g_updateUrl.empty()) return;
    g_updateBusy = true;
    g_bannerUntil = 0;
    AnimateAll();
    if (HANDLE t = CreateThread(nullptr, 0, UpdateDownloadThread,
                                new std::wstring(g_updateUrl), 0, nullptr))
        CloseHandle(t);
    else
        g_updateBusy = false;
}

// Remplace l'exe par la nouvelle version et redémarre. (Windows permet de
// renommer un exe en cours d'exécution, pas de l'écraser.)
void ApplyUpdate(const std::wstring& newExe) {
    std::wstring exe = ExePath(), old = exe + L".old";
    DeleteFileW(old.c_str());
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MessageBoxW(nullptr,
                    L"MonDock n'a pas pu se remplacer (dossier protégé ?).\n"
                    L"Télécharge la nouvelle version depuis GitHub.",
                    L"MonDock", MB_ICONWARNING);
        return;
    }
    if (!MoveFileExW(newExe.c_str(), exe.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        MessageBoxW(nullptr, L"La mise à jour n'a pas pu être installée.", L"MonDock",
                    MB_ICONWARNING);
        return;
    }
    g_restartAfterUpdate = true;
    DestroyWindow(g_ctrl);  // la suite dans wWinMain, une fois tout fermé
}

// --- Glisser-déposer ----------------------------------------------------------

// Pendant le glissement : l'icône prend la place sous la souris, les autres
// se poussent. Passer la ligne de séparation épingle ou détache l'app.
void UpdateDrag(Dock& d) {
    auto from = std::find_if(d.items.begin(), d.items.end(),
                             [&](Item& it) { return it.app == d.dragApp; });
    if (from == d.items.end()) return;
    Item dragged = *from;
    std::vector<Item> others;
    for (auto& it : d.items)
        if (it.app != d.dragApp) others.push_back(it);

    int startCount = g_startApp ? 1 : 0;
    int trashCount = 0;  // la corbeille reste au bout
    for (auto& it : others)
        if (it.group == 2) trashCount++;
    int k = 0;
    for (auto& it : others)
        if (it.x + it.w / 2 < d.mouse.x) k++;
    k = std::clamp(k, startCount, (int)others.size() - trashCount);
    int P = 0;  // les épinglées (et Démarrer) sont au début
    while (P < (int)others.size() && others[P].pinned) P++;

    bool pinned = k < P ? true : (k > P ? false : dragged.pinned);
    bool running = !WindowsFor(d, *dragged.app).empty();
    bool canPin = !dragged.app->launch.empty() || !dragged.app->exe.empty();
    if (!pinned && !running) {  // détachée sans fenêtre : elle disparaîtrait
        pinned = true;
        k = std::min(k, P);
    }
    if (pinned && !canPin) {
        pinned = false;
        k = std::max(k, P);
    }
    k = std::min(k, (int)others.size() - trashCount);
    dragged.pinned = pinned;
    dragged.group = pinned ? 0 : 1;

    Metrics m = GetMetrics(d.dpi);
    d.dragRemove = pinned && d.mouse.y < d.bg.Y - m.base * 1.3f;

    others.insert(others.begin() + std::min(k, (int)others.size()), dragged);
    d.items = std::move(others);
}

void Drop(Dock& d) {
    EnsurePins(d.screen);
    if ((int)g_runOrder.size() <= d.screen) g_runOrder.resize(d.screen + 1);
    auto& pins = g_pins[d.screen];
    auto& order = g_runOrder[d.screen];
    pins.clear();
    order.clear();
    for (auto& it : d.items) {
        if (it.app->isStart || it.app->isTrash) continue;
        bool remove = d.dragRemove && it.app == d.dragApp;
        if (it.pinned && !remove) {
            if (it.app->launch.empty()) it.app->launch = it.app->exe;
            pins.push_back(it.app);
        } else {
            order.push_back(it.app);
        }
    }
    d.dragApp = nullptr;
    d.dragRemove = false;
    SavePinned(d.screen);
    RefreshAll();
    for (auto& dock : g_docks) RebuildItems(*dock);
    AnimateAll();
}

std::wstring MenuText(std::wstring s) {
    if (s.size() > 60) s = s.substr(0, 57) + L"...";
    std::wstring r;
    for (wchar_t c : s) {
        r += c;
        if (c == L'&') r += L'&';
    }
    return r;
}

HMENU BuildDockMenu() {
    HMENU dock = CreatePopupMenu();
    if (!g_updateVersion.empty()) {
        AppendMenuW(dock, MF_STRING | (g_updateBusy ? MF_GRAYED : 0), ID_UPDATE_INSTALL,
                    (g_updateBusy ? L"Téléchargement de MonDock " + g_updateVersion + L"..."
                                  : L"Installer MonDock " + g_updateVersion)
                        .c_str());
        AppendMenuW(dock, MF_SEPARATOR, 0, nullptr);
    }
    HMENU sizes = CreatePopupMenu();
    for (int i = 0; i < (int)ARRAYSIZE(kSizes); i++)
        AppendMenuW(sizes, MF_STRING | (g_set.iconSize == kSizes[i] ? MF_CHECKED : 0),
                    ID_SIZE_FIRST + i, (std::to_wstring(kSizes[i]) + L" px").c_str());
    HMENU mags = CreatePopupMenu();
    for (int i = 0; i < (int)ARRAYSIZE(kMags); i++)
        AppendMenuW(mags, MF_STRING | (g_set.magnification == kMags[i] ? MF_CHECKED : 0),
                    ID_MAG_FIRST + i,
                    kMags[i] == 100 ? L"Désactivée" : (std::to_wstring(kMags[i]) + L" %").c_str());
    AppendMenuW(dock, MF_POPUP, (UINT_PTR)sizes, L"Taille des icônes");
    AppendMenuW(dock, MF_POPUP, (UINT_PTR)mags, L"Loupe");
    AppendMenuW(dock, MF_STRING | (g_set.showStart ? MF_CHECKED : 0), ID_START_BUTTON,
                L"Bouton Démarrer");
    AppendMenuW(dock, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dock, MF_STRING | (g_set.autoHide ? MF_CHECKED : 0), ID_AUTOHIDE,
                L"Masquer quand une fenêtre est agrandie");
    AppendMenuW(dock,
                MF_STRING | (g_set.reserveSpace && !g_set.autoHide ? MF_CHECKED : 0) |
                    (g_set.autoHide ? MF_GRAYED : 0),
                ID_RESERVE, L"Les fenêtres agrandies s'arrêtent au-dessus du dock");
    AppendMenuW(dock, MF_STRING | (g_set.allMonitors ? MF_CHECKED : 0), ID_ALL_MONITORS,
                L"Un dock sur chaque écran");
    AppendMenuW(dock, MF_STRING | (g_set.hideTaskbar ? MF_CHECKED : 0), ID_HIDE_TASKBAR,
                L"Cacher la barre des tâches Windows");
    AppendMenuW(dock, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dock, MF_STRING | (g_set.trash ? MF_CHECKED : 0), ID_TRASH_TOGGLE,
                L"Corbeille dans le dock (à droite)");
    AppendMenuW(dock, MF_STRING | (DesktopTrashShown() ? MF_CHECKED : 0), ID_TRASH_DESKTOP,
                L"Corbeille sur le bureau");
    AppendMenuW(dock, MF_STRING | (AutostartOn() ? MF_CHECKED : 0), ID_AUTOSTART,
                L"Lancer au démarrage de Windows");
    AppendMenuW(dock, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dock, MF_STRING, ID_EDIT_INI, L"Modifier les réglages (MonDock.ini)");
    AppendMenuW(dock, MF_STRING, ID_RELOAD, L"Recharger les réglages");
    AppendMenuW(dock, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dock, MF_STRING | (g_set.checkUpdates ? MF_CHECKED : 0), ID_UPDATE_AUTO,
                L"Chercher les mises à jour automatiquement");
    AppendMenuW(dock, MF_STRING, ID_UPDATE_CHECK,
                (L"Chercher une mise à jour maintenant (version " + std::wstring(kVersion) + L")")
                    .c_str());
    AppendMenuW(dock, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dock, MF_STRING, ID_QUIT, L"Quitter MonDock");
    return dock;
}

void ApplySettingsChange(bool rebuildApps) {
    SaveSettings();
    if (rebuildApps) {
        BuildApps();
        RefreshApps();
    }
    ApplyTaskbar();
    CreateDocks();
}

void ShowMenu(Dock& d, int index, POINT screenPt) {
    HMENU menu = CreatePopupMenu();
    App* a = (index >= 0 && index < (int)d.items.size()) ? d.items[index].app : nullptr;
    std::vector<HWND> wins;
    if (a && a->isTrash) {
        AddTrashItems(menu);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)BuildDockMenu(), L"Dock");
    } else if (a && !a->isStart) {
        wins = WindowsFor(d, *a);
        if (wins.empty()) wins = a->windows;
        for (size_t i = 0; i < wins.size() && i < 12; i++) {
            wchar_t title[256] = L"";
            GetWindowTextW(wins[i], title, ARRAYSIZE(title));
            AppendMenuW(menu, MF_STRING, ID_WINDOW_FIRST + i, MenuText(title).c_str());
        }
        if (!wins.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, ID_OPEN, wins.empty() ? L"Ouvrir" : L"Nouvelle fenêtre");
        AppendMenuW(menu, MF_STRING, ID_PIN,
                    PinnedOn(a, d.screen) ? L"Retirer de ce dock" : L"Garder dans ce dock");
        if (!wins.empty())
            AppendMenuW(menu, MF_STRING, ID_CLOSE,
                        wins.size() > 1
                            ? (L"Fermer les " + std::to_wstring(wins.size()) + L" fenêtres").c_str()
                            : L"Fermer la fenêtre");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)BuildDockMenu(), L"Dock");
    } else {
        DestroyMenu(menu);
        menu = BuildDockMenu();
    }

    int screen = d.screen;
    HidePreview();
    g_menuOpen = true;
    SetForegroundWindow(d.hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN |
                                        TPM_CENTERALIGN,
                              screenPt.x, screenPt.y, 0, d.hwnd, nullptr);
    PostMessageW(d.hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    g_menuOpen = false;
    if (!cmd) return;

    // (Les commandes ci-dessous peuvent recréer les docks : plus de « d » après.)
    if (cmd == ID_UPDATE_INSTALL) {
        InstallUpdate();
    } else if (cmd == ID_UPDATE_CHECK) {
        StartUpdateCheck(true);
    } else if (cmd == ID_UPDATE_AUTO) {
        g_set.checkUpdates = !g_set.checkUpdates;
        SaveSettings();
    } else if (cmd == ID_TRASH_OPEN || cmd == ID_TRASH_EMPTY) {
        RunTrashCommand(cmd, g_ctrl);
    } else if (cmd == ID_TRASH_TOGGLE) {
        g_set.trash = !g_set.trash;
        ApplySettingsChange(true);
    } else if (cmd == ID_TRASH_DESKTOP) {
        SetDesktopTrash(!DesktopTrashShown());
    } else if (cmd >= ID_WINDOW_FIRST && cmd < ID_WINDOW_FIRST + wins.size()) {
        if (IsWindow(wins[cmd - ID_WINDOW_FIRST])) Activate(wins[cmd - ID_WINDOW_FIRST]);
    } else if (cmd == ID_OPEN && a) {
        Launch(*a);
    } else if (cmd == ID_PIN && a) {
        TogglePin(screen, a);
    } else if (cmd == ID_CLOSE) {
        for (HWND h : wins)
            if (IsWindow(h)) PostMessageW(h, WM_CLOSE, 0, 0);
    } else if (cmd >= ID_SIZE_FIRST && cmd < ID_SIZE_FIRST + ARRAYSIZE(kSizes)) {
        g_set.iconSize = kSizes[cmd - ID_SIZE_FIRST];
        ApplySettingsChange(false);
    } else if (cmd >= ID_MAG_FIRST && cmd < ID_MAG_FIRST + ARRAYSIZE(kMags)) {
        g_set.magnification = kMags[cmd - ID_MAG_FIRST];
        ApplySettingsChange(false);
    } else if (cmd == ID_START_BUTTON) {
        g_set.showStart = !g_set.showStart;
        ApplySettingsChange(true);
    } else if (cmd == ID_AUTOHIDE) {
        g_set.autoHide = !g_set.autoHide;
        ApplySettingsChange(false);
    } else if (cmd == ID_RESERVE) {
        g_set.reserveSpace = !g_set.reserveSpace;
        ApplySettingsChange(false);
    } else if (cmd == ID_ALL_MONITORS) {
        g_set.allMonitors = !g_set.allMonitors;
        ApplySettingsChange(false);
    } else if (cmd == ID_HIDE_TASKBAR) {
        g_set.hideTaskbar = !g_set.hideTaskbar;
        ApplySettingsChange(false);
    } else if (cmd == ID_AUTOSTART) {
        SetAutostart(!AutostartOn());
    } else if (cmd == ID_EDIT_INI) {
        ShellExecuteW(nullptr, L"open", L"notepad.exe", g_ini.c_str(), nullptr, SW_SHOWNORMAL);
    } else if (cmd == ID_RELOAD) {
        LoadSettings();
        ApplySettingsChange(true);
    } else if (cmd == ID_QUIT) {
        DestroyWindow(g_ctrl);
    }
}

int HitTest(Dock& d, int x) {
    Metrics m = GetMetrics(d.dpi);
    for (int i = 0; i < (int)d.items.size(); i++)
        if (x >= d.items[i].x - m.gap / 2.0f && x < d.items[i].x + d.items[i].w + m.gap / 2.0f)
            return i;
    return -1;
}

void Cleanup() {
    static bool done = false;
    if (done) return;
    done = true;
    for (int i = 0; i < 4; i++)
        if (g_hooks[i]) UnhookWinEvent(g_hooks[i]);
    KillTimer(g_ctrl, kTimerRefresh);
    KillTimer(g_ctrl, kTimerMouse);
    DeregisterShellHookWindow(g_ctrl);
    if (g_stopEvent) SetEvent(g_stopEvent);
    if (g_outlookThread) {
        WaitForSingleObject(g_outlookThread, 3000);
        CloseHandle(g_outlookThread);
        g_outlookThread = nullptr;
    }
    HidePreview();
    if (g_prev.hwnd) {
        DestroyWindow(g_prev.hwnd);
        g_prev.hwnd = nullptr;
    }
    DestroyDocks();
    bool hide = g_set.hideTaskbar;
    g_set.hideTaskbar = false;  // remet la barre Windows comme avant
    ApplyTaskbar();
    g_set.hideTaskbar = hide;
}

// ---------------------------------------------------------------------------
// Fenêtres

void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND h, LONG idObject, LONG idChild,
                           DWORD, DWORD) {
    if (event == EVENT_OBJECT_LOCATIONCHANGE &&
        (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !h ||
         GetAncestor(h, GA_ROOT) != h))
        return;
    if (event == EVENT_SYSTEM_MINIMIZESTART && h) {
        CaptureSnapshot(PreviewTarget(h));  // juste avant qu'elle soit réduite
        CaptureSnapshot(h);
    } else if (event == EVENT_SYSTEM_FOREGROUND) {
        SetTimer(g_ctrl, kTimerSnap, 700, nullptr);  // une fois qu'elle est dessinée
    }
    // Regroupe les rafales (déplacement d'une fenêtre) en une seule vérification.
    SetTimer(g_ctrl, kTimerCheck, 60, nullptr);
}

LRESULT CALLBACK DockProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Dock* d = (Dock*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!d) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_MOUSEMOVE: {
            d->mouse = POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (GetCapture() == h && d->pressIndex >= 0) {
                if (!d->dragging && d->pressIndex < (int)d->items.size() &&
                    !d->items[d->pressIndex].app->isStart &&
                    d->items[d->pressIndex].group != 2 &&
                    (std::abs(d->mouse.x - d->pressPt.x) > 6 ||
                     std::abs(d->mouse.y - d->pressPt.y) > 6)) {
                    d->dragging = true;
                    d->dragApp = d->items[d->pressIndex].app;
                    HidePreview();
                    for (auto& it : d->items) it.scale = 1.0;
                }
                if (d->dragging) UpdateDrag(*d);
                Animate(*d);
                return 0;
            }
            if (!d->mouseIn) {
                d->mouseIn = true;
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                TrackMouseEvent(&tme);
            }
            Animate(*d);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (GetCapture() == h) return 0;
            d->mouseIn = false;
            d->hover = -1;
            Animate(*d);
            return 0;
        case WM_LBUTTONDOWN:
            d->pressPt = POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            d->pressIndex = HitTest(*d, d->pressPt.x);
            SetCapture(h);
            return 0;
        case WM_LBUTTONUP: {
            bool wasDragging = d->dragging;
            int pressed = d->pressIndex;
            d->dragging = false;  // (avant ReleaseCapture : pas d'annulation)
            d->pressIndex = -1;
            if (GetCapture() == h) ReleaseCapture();
            POINT up{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (!wasDragging && PtInRect(&d->bannerRect, up)) {
                InstallUpdate();
                return 0;
            }
            if (wasDragging) {
                d->mouseIn = false;
                d->hover = -1;
                Drop(*d);
            } else if (pressed >= 0 && pressed == HitTest(*d, GET_X_LPARAM(lp))) {
                Click(*d, pressed);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (d->dragging) {  // glissement interrompu : on remet l'ordre d'avant
                d->dragging = false;
                d->dragApp = nullptr;
                d->dragRemove = false;
                RebuildItems(*d);
                Animate(*d);
            }
            d->pressIndex = -1;
            return 0;
        case WM_MBUTTONUP: {
            int i = HitTest(*d, GET_X_LPARAM(lp));
            if (i >= 0 && !d->items[i].app->isStart) Launch(*d->items[i].app);
            return 0;
        }
        case WM_RBUTTONUP: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int i = HitTest(*d, pt.x);
            ClientToScreen(h, &pt);
            if (i >= 0) {
                Metrics m = GetMetrics(d->dpi);
                pt.x = d->x + (int)(d->items[i].x + d->items[i].w / 2);
                pt.y = d->y + d->h - m.reserve;
            }
            d->mouseIn = false;
            d->hover = -1;
            Animate(*d);
            ShowMenu(*d, i, pt);
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerAnim) {
                bool moving = Step(*d);
                Render(*d);
                if (!moving) {
                    KillTimer(h, kTimerAnim);
                    d->animating = false;
                }
            }
            return 0;
        case WM_APPBAR_CB:
            if (wp == ABN_FULLSCREENAPP) {
                d->fullscreenApp = lp != 0;
                UpdateHiddenStates();
            } else if (wp == ABN_POSCHANGED || wp == ABN_STATECHANGE) {
                Reposition(*d);
            }
            return 0;
        case WM_DPICHANGED:
            d->dpi = HIWORD(wp);
            ResetIcons();
            Reposition(*d);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK CtrlProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_shellMsg && g_shellMsg) {
        switch (wp & 0x7FFF) {
            case HSHELL_WINDOWCREATED:
            case HSHELL_WINDOWDESTROYED:
            case HSHELL_REDRAW:
                RefreshAll();
                break;
            case HSHELL_WINDOWACTIVATED:
                if (App* a = AppForWindow((HWND)lp))
                    if (a->attention) {
                        a->attention = false;
                        AnimateAll();
                    }
                break;
        }
        if (wp == HSHELL_FLASH) {
            RefreshAll();
            if (App* a = AppForWindow((HWND)lp))
                if (GetForegroundWindow() != (HWND)lp && !a->attention) {
                    a->attention = true;
                    Notify(*a);
                }
        }
        SetTimer(h, kTimerCheck, 60, nullptr);
        return 0;
    }
    if (msg == g_taskbarCreatedMsg && g_taskbarCreatedMsg) {
        // L'Explorateur a redémarré : les appbars sont à refaire.
        ApplyTaskbar();
        CreateDocks();
        return 0;
    }
    switch (msg) {
        case WM_OUTLOOK_COUNT:
            OnOutlookCount((int)(INT_PTR)wp);
            return 0;
        case WM_UPDATE_FOUND: {
            std::unique_ptr<UpdateInfo> info((UpdateInfo*)lp);
            if (info && !info->version.empty()) {
                bool isNew = info->version != g_updateVersion;
                g_updateVersion = info->version;
                g_updateUrl = info->url;
                if (isNew || info->manual) {  // annonce au-dessus du dock, 15 s
                    g_bannerUntil = GetTickCount() + 15000;
                    SetTimer(h, kTimerBanner, 15100, nullptr);
                    for (auto& d : g_docks)  // (un dock caché ressort pour la montrer)
                        if (d->primary && d->maximized && !d->hiddenFull) {
                            d->peekUntil = g_bannerUntil;
                            UpdateWant(*d);
                        }
                    AnimateAll();
                }
                if (g_autoInstall)
                    InstallUpdate();
                else if (info->manual &&
                    MessageBoxW(nullptr,
                                (L"MonDock " + g_updateVersion + L" est disponible (tu as la " +
                                 kVersion + L").\n\nL'installer maintenant ?")
                                    .c_str(),
                                L"MonDock", MB_YESNO | MB_ICONINFORMATION) == IDYES)
                    InstallUpdate();
            } else if (info && info->manual) {
                MessageBoxW(nullptr,
                            (L"MonDock est à jour (version " + std::wstring(kVersion) +
                             L").\n\n(Ou GitHub n'a pas pu être joint.)")
                                .c_str(),
                            L"MonDock", MB_ICONINFORMATION);
            }
            return 0;
        }
        case WM_UPDATE_READY: {
            std::unique_ptr<std::wstring> path((std::wstring*)lp);
            g_updateBusy = false;
            if (path)
                ApplyUpdate(*path);
            else
                MessageBoxW(nullptr, L"La mise à jour n'a pas pu être téléchargée.", L"MonDock",
                            MB_ICONWARNING);
            AnimateAll();
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerRefresh) {
                static int tick = 0;
                RefreshAll();
                if (g_set.hideTaskbar) ApplyTaskbar();
                UpdateHiddenStates();
                if (++tick % 2 == 0) UpdateRecycleBadges();
                if (tick <= 30) {  // l'ancienne version, une fois qu'elle est bien fermée
                    std::wstring old = ExePath() + L".old";
                    if (GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES)
                        DeleteFileW(old.c_str());
                }
                if (tick % 5 == 0) {  // l'image de la fenêtre active reste à jour
                    PurgeSnapshots();
                    CaptureSnapshot(GetForegroundWindow());
                }
            } else if (wp == kTimerUpdate) {
                // Au démarrage (après 20 s), puis toutes les 12 heures.
                SetTimer(h, kTimerUpdate, 12 * 60 * 60 * 1000, nullptr);
                if (g_set.checkUpdates) StartUpdateCheck(false);
            } else if (wp == kTimerBanner) {
                KillTimer(h, kTimerBanner);
                AnimateAll();  // l'annonce disparaît
            } else if (wp == kTimerSnap) {
                KillTimer(h, kTimerSnap);
                CaptureSnapshot(GetForegroundWindow());
            } else if (wp == kTimerMouse) {
                CheckMouse();
                CheckPreview();
            } else if (wp == kTimerCheck) {
                KillTimer(h, kTimerCheck);
                RefreshAll();  // une fenêtre a peut-être changé d'écran
                UpdateHiddenStates();
            } else if (wp == kTimerDisplay) {
                KillTimer(h, kTimerDisplay);
                CreateDocks();
            }
            return 0;
        case WM_DISPLAYCHANGE:
            SetTimer(h, kTimerDisplay, 400, nullptr);
            return 0;
        case WM_SETTINGCHANGE: {
            bool anyAppbar = false;
            for (auto& d : g_docks) anyAppbar |= d->appbar;
            if (wp == SPI_SETWORKAREA && anyAppbar) return 0;  // évite une boucle
            if (lp && wcscmp((const wchar_t*)lp, L"TraySettings") == 0)
                SetTimer(h, kTimerDisplay, 400, nullptr);  // réglages multi-écran
            else
                RepositionAll();
            return 0;
        }
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wp) Cleanup();
            return 0;
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            Cleanup();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    if (cmdLine && (wcsstr(cmdLine, L"/quitter") || wcsstr(cmdLine, L"/quit"))) {
        if (HWND h = FindWindowW(kCtrlClass, nullptr)) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    }
    // Après une mise à jour, l'ancienne version finit de se fermer : on l'attend.
    bool afterUpdate = cmdLine && wcsstr(cmdLine, L"/apres-maj");
    g_autoInstall = cmdLine && wcsstr(cmdLine, L"/maj-auto");
    for (int tries = 0;; tries++) {
        g_mutex = CreateMutexW(nullptr, TRUE, L"MonDock_UneSeuleFois");
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
        if (g_mutex) CloseHandle(g_mutex);
        g_mutex = nullptr;
        if (!afterUpdate || tries >= 50) return 0;
        Sleep(200);
    }
    DeleteFileW((ExePath() + L".old").c_str());  // reste d'une mise à jour (voir kTimerRefresh)

    g_inst = inst;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput gdiInput;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdiInput, nullptr);

    std::wstring exe = ExePath();
    g_ini = exe.substr(0, exe.find_last_of(L'\\') + 1) + L"MonDock.ini";
    EnsureIniFile();
    LoadSettings();
    SaveSettings();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpfnWndProc = CtrlProc;
    wc.lpszClassName = kCtrlClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = DockProc;
    wc.lpszClassName = kDockClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = PreviewProc;
    wc.lpszClassName = kPreviewClass;
    RegisterClassExW(&wc);

    // Fenêtre des aperçus : coins arrondis et bordure sombres de Windows 11.
    g_prev.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                  kPreviewClass, L"MonDock aperçu", WS_POPUP, 0, 0, 10, 10,
                                  nullptr, nullptr, inst, nullptr);
    if (g_prev.hwnd) {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(g_prev.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        int corner = 2;  // DWMWCP_ROUND
        DwmSetWindowAttribute(g_prev.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner,
                              sizeof(corner));
    }

    // Fenêtre invisible qui reçoit les messages du système (shell, écrans).
    g_ctrl = CreateWindowExW(WS_EX_TOOLWINDOW, kCtrlClass, L"MonDock", WS_POPUP, 0, 0, 0, 0,
                             nullptr, nullptr, inst, nullptr);
    if (!g_ctrl) return 1;

    g_shellMsg = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(g_ctrl);
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(g_ctrl, g_taskbarCreatedMsg, MSGFLT_ALLOW, nullptr);

    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    g_hooks[0] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                 WinEventProc, 0, 0, flags);
    g_hooks[1] = SetWinEventHook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND, nullptr,
                                 WinEventProc, 0, 0, flags);
    g_hooks[2] = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
                                 nullptr, WinEventProc, 0, 0, flags);
    g_hooks[3] = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
                                 nullptr, WinEventProc, 0, 0, flags);

    BuildApps();
    RefreshApps();
    ApplyTaskbar();
    CreateDocks();
    SetTimer(g_ctrl, kTimerRefresh, 1000, nullptr);
    SetTimer(g_ctrl, kTimerMouse, 50, nullptr);
    UpdateRecycleBadges();
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_outlookThread = CreateThread(nullptr, 0, OutlookThread, nullptr, 0, nullptr);
    SetTimer(g_ctrl, kTimerUpdate, g_autoInstall ? 2000 : 20000, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_docks.clear();
    g_apps.clear();
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    CoUninitialize();
    if (g_mutex) CloseHandle(g_mutex);
    if (g_restartAfterUpdate) {  // lance la nouvelle version
        std::wstring exe = ExePath();
        std::wstring cmd = L"\"" + exe + L"\" /apres-maj";
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return 0;
}
