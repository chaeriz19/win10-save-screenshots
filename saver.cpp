//   Double-click saver.exe         asks to install (copies itself to
//                                  %LOCALAPPDATA%\ScreenshotSaver and adds that copy to startup)
//   saver.exe --install            install without asking (also use this to update)
//   saver.exe --uninstall          stop it and remove it from startup

// Build:
//   g++ saver.cpp -o saver.exe -municode -mwindows -O2 -static -lgdiplus -lshell32 -luser32 -ladvapi32 -lole32

#define _WIN32_WINNT 0x0A00   // Windows 10
#define _WIN32_IE    0x0600   // needed for balloon notifications in NOTIFYICONDATA
#include <windows.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <shlobj.h>
#include <cwchar>
#include <string>
#include <vector>
#include <cstdint>

using namespace Gdiplus;

static const wchar_t* APP_NAME = L"ScreenshotSaver";

// Our own message IDs (WM_APP and up are free for programs to use)
static const UINT WM_TRAYICON   = WM_APP + 1;
static const UINT ID_TRAY_ICON  = 1;
static const UINT ID_MENU_OPEN  = 100;
static const UINT ID_MENU_QUIT  = 101;

static std::wstring g_saveDir;
static std::wstring g_lastSavedPath;
static CLSID g_pngClsid;
static DWORD g_lastSeq = 0;
static uint64_t g_lastImageHash = 0;
static UINT  g_taskbarCreatedMsg = 0;
static NOTIFYICONDATAW g_nid{};

// The folder screenshots go to. Change this line to use another folder.
static const wchar_t* DEFAULT_SAVE_DIR = L"D:\\Screenshots";

static bool GetEncoderClsid(const wchar_t* mimeType, CLSID* clsid) {
    UINT count = 0, bytes = 0;
    GetImageEncodersSize(&count, &bytes);
    if (bytes == 0) return false;

    std::vector<BYTE> buffer(bytes);
    auto* encoders = reinterpret_cast<ImageCodecInfo*>(buffer.data());
    GetImageEncoders(count, bytes, encoders);

    for (UINT i = 0; i < count; ++i) {
        if (wcscmp(encoders[i].MimeType, mimeType) == 0) {
            *clsid = encoders[i].Clsid;
            return true;
        }
    }
    return false;
}

static uint64_t HashClipboardImage() {
    HANDLE data = GetClipboardData(CF_DIB);
    if (!data) return 0;
    SIZE_T size = GlobalSize(data);
    const BYTE* bytes = static_cast<const BYTE*>(GlobalLock(data));
    if (!bytes) return 0;

    uint64_t hash = 14695981039346656037ULL;
    for (SIZE_T i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    GlobalUnlock(data);
    return hash;
}

// Uses DEFAULT_SAVE_DIR (created if it doesn't exist yet).
// If that fails (e.g. drive D: isn't there), falls back to Pictures\AutoScreenshots.
static std::wstring GetSaveDir() {
    CreateDirectoryW(DEFAULT_SAVE_DIR, nullptr);   // fails harmlessly if it already exists
    DWORD attr = GetFileAttributesW(DEFAULT_SAVE_DIR);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
        return DEFAULT_SAVE_DIR;

    wchar_t pictures[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, 0, pictures)))
        return L"";
    std::wstring dir = std::wstring(pictures) + L"\\AutoScreenshots";
    CreateDirectoryW(dir.c_str(), nullptr);   // fails harmlessly if it already exists
    return dir;
}

// Screenshot_2026-12-18_22-41-05-123.png  (milliseconds avoid name clashes)
static std::wstring MakeFilePath() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"Screenshot_%04d-%02d-%02d_%02d-%02d-%02d-%03d.png",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    return g_saveDir + L"\\" + name;
}

static bool SetStartup(bool enable, const std::wstring& exePath = L"") {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return false;

    LONG result;
    if (enable) {
        std::wstring value = L"\"" + exePath + L"\"";
        result = RegSetValueExW(key, APP_NAME, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(value.c_str()),
                                static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(key, APP_NAME);
    }
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

// ---------- installing ----------
static std::wstring GetInstallPath() {
    wchar_t localAppData[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localAppData)))
        return L"";
    std::wstring dir = std::wstring(localAppData) + L"\\ScreenshotSaver";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\ScreenshotSaver.exe";
}

static std::wstring GetOwnPath() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return self;
}

static bool IsInstalledCopy() {
    return _wcsicmp(GetOwnPath().c_str(), GetInstallPath().c_str()) == 0;
}

static void CloseRunningInstance() {
    HWND other = FindWindowW(L"ScreenshotSaverWindow", nullptr);
    if (!other) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(other, &pid);
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    PostMessageW(other, WM_CLOSE, 0, 0);
    if (process) {
        WaitForSingleObject(process, 5000);
        CloseHandle(process);
    }
}

static bool Install() {
    CloseRunningInstance();
    std::wstring target = GetInstallPath();
    if (target.empty()) return false;

    if (!IsInstalledCopy() && !CopyFileW(GetOwnPath().c_str(), target.c_str(), FALSE))
        return false;
    if (!SetStartup(true, target))
        return false;

    ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return true;
}

static void Uninstall() {
    CloseRunningInstance();
    SetStartup(false);
    if (!IsInstalledCopy())
        DeleteFileW(GetInstallPath().c_str());
}

// ---------- tray icon + notification ----------

static void AddTrayIcon(HWND hwnd) {
    g_nid = {};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = ID_TRAY_ICON;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;           // clicks come back as this message
    g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"ScreenshotSaver");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void RemoveTrayIcon() {
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
}

// A "balloon" on the tray icon = a normal toast notification on Windows 10.
static void ShowSavedNotification(const std::wstring& path) {
    g_nid.uFlags = NIF_INFO;
    g_nid.dwInfoFlags = NIIF_INFO;
    wcscpy_s(g_nid.szInfoTitle, L"Screenshot saved");
    // szInfo holds max 255 characters; cut the path if it's ever longer
    std::wstring text = path.substr(0, 255);
    wcscpy_s(g_nid.szInfo, text.c_str());
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

// explorer.exe /select,"C:\...\file.png" opens the folder with the file highlighted
static void ShowInExplorer(const std::wstring& path) {
    std::wstring args = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}

static void ShowTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_MENU_OPEN, L"Open screenshots folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_MENU_QUIT, L"Quit");

    POINT cursor;
    GetCursorPos(&cursor);
    SetForegroundWindow(hwnd);   // without this the menu won't close when you click elsewhere
    UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                 cursor.x, cursor.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (choice == ID_MENU_OPEN)
        ShellExecuteW(nullptr, L"open", g_saveDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    else if (choice == ID_MENU_QUIT)
        DestroyWindow(hwnd);
}

// ---------- the actual work ----------

// Returns the saved file's path, or an empty string if nothing was saved.
static std::wstring SaveClipboardImage(HWND hwnd) {
    if (!IsClipboardFormatAvailable(CF_BITMAP)) return L"";   // not an image

    // Images copied from a browser also carry HTML. Skip those, so we only
    // save real screenshots (PrtScn / Snipping Tool don't add HTML).
    static UINT htmlFormat = RegisterClipboardFormatW(L"HTML Format");
    if (IsClipboardFormatAvailable(htmlFormat)) return L"";

    // Another program may still hold the clipboard, so retry briefly.
    bool opened = false;
    for (int i = 0; i < 10 && !opened; ++i) {
        opened = OpenClipboard(hwnd);
        if (!opened) Sleep(50);
    }
    if (!opened) return L"";

    uint64_t hash = HashClipboardImage();
    if (hash != 0 && hash == g_lastImageHash) {
        CloseClipboard();
        return L"";
    }
    g_lastImageHash = hash;

    std::wstring savedPath;
    // The clipboard owns this handle: we must NOT DeleteObject it.
    HBITMAP hbm = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
    if (hbm) {
        Bitmap image(hbm, nullptr);
        if (image.GetLastStatus() == Ok) {
            std::wstring path = MakeFilePath();
            if (image.Save(path.c_str(), &g_pngClsid, nullptr) == Ok)
                savedPath = path;
        }
    }   // image is destroyed here, before we give the clipboard back

    CloseClipboard();
    return savedPath;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // Explorer restarted (or wasn't ready yet at login): put the icon back.
    if (msg == g_taskbarCreatedMsg && g_taskbarCreatedMsg != 0) {
        AddTrayIcon(hwnd);
        return 0;
    }

    switch (msg) {
    case WM_CLIPBOARDUPDATE: {
        // Some apps trigger several updates for one copy; the sequence
        // number lets us handle each clipboard change only once.
        DWORD seq = GetClipboardSequenceNumber();
        if (seq != g_lastSeq) {
            g_lastSeq = seq;
            std::wstring path = SaveClipboardImage(hwnd);
            if (!path.empty()) {
                g_lastSavedPath = path;
                ShowSavedNotification(path);
            }
        }
        return 0;
    }

    case WM_TRAYICON:
        switch (LOWORD(lp)) {
        case NIN_BALLOONUSERCLICK:              // clicked the notification
            if (!g_lastSavedPath.empty()) ShowInExplorer(g_lastSavedPath);
            break;
        case WM_LBUTTONDBLCLK:                  // double-clicked the tray icon
            ShellExecuteW(nullptr, L"open", g_saveDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case WM_RBUTTONUP:                      // right-clicked the tray icon
            ShowTrayMenu(hwnd);
            break;
        }
        return 0;

    case WM_DESTROY:
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------- entry point ----------

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmdLine, int) {
    std::wstring args = cmdLine ? cmdLine : L"";

    if (args.find(L"--uninstall") != std::wstring::npos) {
        Uninstall();
        MessageBoxW(nullptr, L"ScreenshotSaver is stopped and removed from startup.", APP_NAME, MB_OK);
        return 0;
    }

    // --install, or double-clicked the downloaded exe (not the installed copy)
    bool wantsInstall = args.find(L"--install") != std::wstring::npos;
    if (!wantsInstall && args.empty() && !IsInstalledCopy()) {
        wantsInstall = MessageBoxW(nullptr,
            L"Install ScreenshotSaver?\n\nIt will start with Windows and save your screenshots automatically.\n"
            L"Choose No to just run it once.",
            APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES;
    }
    if (wantsInstall) {
        if (Install())
            MessageBoxW(nullptr,
                L"Installed! ScreenshotSaver is running now (see the tray icon) and starts with Windows.\n\n"
                L"You can delete the file you downloaded.",
                APP_NAME, MB_OK | MB_ICONINFORMATION);
        else
            MessageBoxW(nullptr, L"Installing failed.", APP_NAME, MB_OK | MB_ICONERROR);
        return 0;
    }

    // Only one copy may run, otherwise every screenshot gets saved twice.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\ScreenshotSaver_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;

    g_saveDir = GetSaveDir();
    if (g_saveDir.empty()) return 1;

    GdiplusStartupInput gdiplusInput;
    ULONG_PTR gdiplusToken;
    GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr);
    if (!GetEncoderClsid(L"image/png", &g_pngClsid)) {
        GdiplusShutdown(gdiplusToken);
        return 1;
    }

    // Windows broadcasts this message whenever the taskbar is (re)created.
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    // A hidden window: never shown, but it receives clipboard and tray messages.
    // (Not a message-only window, because those miss the TaskbarCreated broadcast.)
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"ScreenshotSaverWindow";
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, APP_NAME, WS_OVERLAPPED,
                                0, 0, 0, 0, nullptr, nullptr, hInst, nullptr);
    if (!hwnd || !AddClipboardFormatListener(hwnd)) {
        GdiplusShutdown(gdiplusToken);
        return 1;
    }

    AddTrayIcon(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    RemoveClipboardFormatListener(hwnd);
    GdiplusShutdown(gdiplusToken);
    if (mutex) CloseHandle(mutex);
    return 0;
}