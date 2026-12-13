#include <windows.h>
#include <commctrl.h>
#include <tlhelp32.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>
#include <wctype.h>

using namespace std;

#define IDC_STATUS 3
#define IDC_SPEED 4
#define IDC_PROC_SEARCH 20
#define IDC_PROC_LIST 21
#define IDC_PROC_ADD 22
#define IDC_PROC_REMOVE 23
#define IDC_PROC_SELECTED 24
#define IDC_PROC_REFRESH 25
#define IDC_MACRO_LIST 30
#define IDC_MACRO_NAME 31
#define IDC_MACRO_MODE 32
#define IDC_MACRO_NEW 33
#define IDC_MACRO_DEL 34
#define IDC_MACRO_REC 35
#define IDC_MACRO_TRIGGER 36
#define IDC_TAB 10
#define IDC_EVENT_LIST 40
#define IDC_DELAY_EDIT 41
#define IDC_DELAY_APPLY 42
#define IDC_EVENT_DELETE 43
#define IDC_DELAY_DOWN 44
#define IDC_DELAY_UP 45
#define TIMER_BOOST 1
#define TIMER_MACRO 2

const ULONG kOurInput = 0x4B425354;
const int kMaxMacros = 30;
const int kMaxEvents = 400;
const int kMaxTargets = 30;

LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);

enum CaptureKind { CaptureNone, CaptureRecord, CaptureTrigger };

struct MacroEvent {
    int vk;
    bool up;
    int delay;
};

struct Macro {
    wstring name;
    int trigger;
    int mode;
    vector<MacroEvent> events;
    Macro() : trigger(0), mode(0) {}
};

struct ProcInfo {
    wstring exe;
    wstring title;
};

struct PlayState {
    bool active;
    int macroIndex;
    size_t eventIndex;
    int elapsed;
    unordered_set<int> down;
    PlayState() : active(false), macroIndex(-1), eventIndex(0), elapsed(0) {}
};

struct ProfileData {
    int speedMs;
    vector<int> boostKeys;
    vector<wstring> targets;
    vector<Macro> macros;
    ProfileData() : speedMs(50) {}
};

HWND hMain = NULL;
HWND hTextBar = NULL;
HWND hHelp = NULL;
HWND hSpeedCombo = NULL;
HWND hProcSearch = NULL;
HWND hProcList = NULL;
HWND hSelectedList = NULL;
HWND hMacroList = NULL;
HWND hMacroName = NULL;
HWND hModeCombo = NULL;
HWND hRecButton = NULL;
HWND hEventLabel = NULL;
HWND hTriggerLabel = NULL;
HWND hTab = NULL;
HWND hEventList = NULL;
HWND hDelayEdit = NULL;
HFONT gFont = NULL;
vector<HWND> tabWindows[3];
int gTrackTab = -1;
int currentTab = 0;

map<HWND, bool> buttonStates;
map<HWND, int> buttonKeys;
vector<int> activeKeys;
unordered_set<int> physicalKeys;
unordered_set<int> heldByUs;
vector<wstring> targets;
vector<Macro> macros;
vector<ProcInfo> allProcs;
vector<ProcInfo> shownProcs;
PlayState play;
int speedMs = 50;
int currentMacro = -1;
bool isBoostEnabled = false;
bool gLoading = false;
bool updatingUi = false;
CaptureKind capture = CaptureNone;
ULONGLONG recordLast = 0;
unordered_set<int> recordDown;
vector<MacroEvent> recordBackup;
ULONGLONG foregroundTick = 0;
bool foregroundOk = true;

void SaveProfile();
void RefreshStatus();
void RefreshMacroList(int select);
void LoadMacroFields();
void StopPlayback(bool updateUi);
void RefreshEventList();

bool SameExe(const wstring& a, const wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

wstring LowerCopy(wstring value) {
    for (size_t i = 0; i < value.size(); ++i) {
        value[i] = (wchar_t)towlower(value[i]);
    }
    return value;
}

wstring Utf8ToWide(const string& text) {
    if (text.empty()) {
        return L"";
    }
    int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), NULL, 0);
    if (count <= 0) {
        return L"";
    }
    wstring wide(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), &wide[0], count);
    return wide;
}

string WideToUtf8(const wstring& text) {
    if (text.empty()) {
        return "";
    }
    int count = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), NULL, 0, NULL, NULL);
    if (count <= 0) {
        return "";
    }
    string utf8(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &utf8[0], count, NULL, NULL);
    return utf8;
}

void AppendUtf8(string& out, unsigned codepoint) {
    if (codepoint < 0x80) {
        out += (char)codepoint;
    }
    else if (codepoint < 0x800) {
        out += (char)(0xC0 | (codepoint >> 6));
        out += (char)(0x80 | (codepoint & 0x3F));
    }
    else if (codepoint < 0x10000) {
        out += (char)(0xE0 | (codepoint >> 12));
        out += (char)(0x80 | ((codepoint >> 6) & 0x3F));
        out += (char)(0x80 | (codepoint & 0x3F));
    }
    else {
        out += (char)(0xF0 | (codepoint >> 18));
        out += (char)(0x80 | ((codepoint >> 12) & 0x3F));
        out += (char)(0x80 | ((codepoint >> 6) & 0x3F));
        out += (char)(0x80 | (codepoint & 0x3F));
    }
}

void AppendJsonString(string& out, const string& text) {
    out += '"';
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            char buf[8];
            sprintf_s(buf, "\\u%04x", c);
            out += buf;
        }
        else {
            out += (char)c;
        }
    }
    out += '"';
}

struct JsonVal {
    enum Type { TNull, TBool, TNum, TStr, TArr, TObj } type;
    bool b;
    double n;
    string s;
    vector<JsonVal> a;
    vector<pair<string, JsonVal> > o;
    JsonVal() : type(TNull), b(false), n(0) {}
    const JsonVal* find(const char* key) const {
        if (type != TObj) return NULL;
        for (size_t i = 0; i < o.size(); ++i) {
            if (o[i].first == key) return &o[i].second;
        }
        return NULL;
    }
};

struct JsonParser {
    const string& s;
    size_t i;
    bool ok;
    JsonParser(const string& text) : s(text), i(0), ok(true) {}

    void skip() {
        while (ok && i < s.size() && isspace((unsigned char)s[i])) ++i;
    }

    char peek() {
        skip();
        return i < s.size() ? s[i] : '\0';
    }

    unsigned readHex4() {
        unsigned value = 0;
        for (int k = 0; k < 4; ++k) {
            if (i >= s.size()) {
                ok = false;
                return 0;
            }
            char c = s[i++];
            value <<= 4;
            if (c >= '0' && c <= '9') value += (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') value += (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value += (unsigned)(c - 'A' + 10);
            else {
                ok = false;
                return 0;
            }
        }
        return value;
    }

    string parseString() {
        string out;
        if (i >= s.size() || s[i] != '"') {
            ok = false;
            return out;
        }
        ++i;
        while (ok && i < s.size()) {
            char c = s[i++];
            if (c == '"') return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i >= s.size()) {
                ok = false;
                return out;
            }
            char esc = s[i++];
            if (esc == '"' || esc == '\\' || esc == '/') out += esc;
            else if (esc == 'n') out += '\n';
            else if (esc == 'r') out += '\r';
            else if (esc == 't') out += '\t';
            else if (esc == 'u') {
                unsigned cp = readHex4();
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    i += 2;
                    unsigned low = readHex4();
                    if (low >= 0xDC00 && low <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    }
                }
                AppendUtf8(out, cp);
            }
            else {
                ok = false;
                return out;
            }
        }
        ok = false;
        return out;
    }

    JsonVal parseValue(int depth) {
        JsonVal value;
        if (!ok || depth > 12) {
            ok = false;
            return value;
        }
        char c = peek();
        if (c == '"') {
            value.type = JsonVal::TStr;
            value.s = parseString();
            return value;
        }
        if (c == '{') {
            ++i;
            value.type = JsonVal::TObj;
            if (peek() == '}') {
                ++i;
                return value;
            }
            while (ok) {
                skip();
                string key = parseString();
                skip();
                if (!ok || i >= s.size() || s[i] != ':') {
                    ok = false;
                    return value;
                }
                ++i;
                JsonVal child = parseValue(depth + 1);
                value.o.push_back(make_pair(key, child));
                skip();
                if (i < s.size() && s[i] == ',') {
                    ++i;
                    continue;
                }
                if (i < s.size() && s[i] == '}') {
                    ++i;
                    return value;
                }
                ok = false;
                return value;
            }
        }
        if (c == '[') {
            ++i;
            value.type = JsonVal::TArr;
            if (peek() == ']') {
                ++i;
                return value;
            }
            while (ok) {
                value.a.push_back(parseValue(depth + 1));
                skip();
                if (i < s.size() && s[i] == ',') {
                    ++i;
                    continue;
                }
                if (i < s.size() && s[i] == ']') {
                    ++i;
                    return value;
                }
                ok = false;
                return value;
            }
        }
        if (c == 't' || c == 'f' || c == 'n') {
            const char* literal = c == 't' ? "true" : c == 'f' ? "false" : "null";
            size_t len = strlen(literal);
            if (s.compare(i, len, literal) != 0) {
                ok = false;
                return value;
            }
            i += len;
            if (c == 't') {
                value.type = JsonVal::TBool;
                value.b = true;
            }
            else if (c == 'f') {
                value.type = JsonVal::TBool;
                value.b = false;
            }
            return value;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = i;
            if (s[i] == '-') ++i;
            while (i < s.size() && isdigit((unsigned char)s[i])) ++i;
            if (i < s.size() && s[i] == '.') {
                ++i;
                while (i < s.size() && isdigit((unsigned char)s[i])) ++i;
            }
            value.type = JsonVal::TNum;
            value.n = atof(s.c_str() + start);
            return value;
        }
        ok = false;
        return value;
    }
};

bool ParseJson(const string& text, JsonVal& out) {
    JsonParser parser(text);
    out = parser.parseValue(0);
    parser.skip();
    return parser.ok && parser.i == parser.s.size();
}

wstring ProfilePath() {
    wchar_t buf[MAX_PATH];
    DWORD count = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    wstring dir = (count > 0 && count < MAX_PATH) ? wstring(buf) : L".";
    dir += L"\\keybst";
    CreateDirectoryW(dir.c_str(), NULL);
    return dir + L"\\profile.json";
}

string ReadWholeFile(const wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return "";
    DWORD size = GetFileSize(file, NULL);
    string text;
    if (size != INVALID_FILE_SIZE && size > 0) {
        text.resize(size);
        DWORD read = 0;
        ReadFile(file, &text[0], size, &read, NULL);
        text.resize(read);
    }
    CloseHandle(file);
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
        text.erase(0, 3);
    }
    return text;
}

bool WriteWholeFile(const wstring& path, const string& text) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
    DWORD written = 0;
    WriteFile(file, bom, 3, &written, NULL);
    BOOL ok = WriteFile(file, text.data(), (DWORD)text.size(), &written, NULL);
    CloseHandle(file);
    return ok == TRUE;
}

int JsonInt(const JsonVal& obj, const char* key, int fallback) {
    const JsonVal* value = obj.find(key);
    if (!value || value->type != JsonVal::TNum) return fallback;
    return (int)value->n;
}

string ModeName(int mode) {
    if (mode == 1) return "hold";
    if (mode == 2) return "toggle";
    return "once";
}

int ModeFromName(const string& name) {
    if (name == "hold") return 1;
    if (name == "toggle") return 2;
    return 0;
}

string BuildProfileJson() {
    string out = "{\n";
    out += "  \"speedMs\": " + to_string(speedMs) + ",\n";
    out += "  \"targets\": [";
    for (size_t i = 0; i < targets.size(); ++i) {
        if (i) out += ", ";
        AppendJsonString(out, WideToUtf8(targets[i]));
    }
    out += "],\n  \"boostKeys\": [";
    for (size_t i = 0; i < activeKeys.size(); ++i) {
        if (i) out += ", ";
        out += to_string(activeKeys[i]);
    }
    out += "],\n  \"macros\": [\n";
    for (size_t i = 0; i < macros.size(); ++i) {
        const Macro& macro = macros[i];
        out += "    {\n      \"name\": ";
        AppendJsonString(out, WideToUtf8(macro.name));
        out += ",\n      \"trigger\": " + to_string(macro.trigger);
        out += ",\n      \"mode\": \"" + ModeName(macro.mode) + "\",\n      \"events\": [";
        for (size_t e = 0; e < macro.events.size(); ++e) {
            const MacroEvent& ev = macro.events[e];
            if (e) out += ", ";
            out += "{\"vk\": " + to_string(ev.vk) + ", \"up\": ";
            out += ev.up ? "true" : "false";
            out += ", \"delay\": " + to_string(ev.delay) + "}";
        }
        out += "]\n    }";
        if (i + 1 < macros.size()) out += ",";
        out += "\n";
    }
    out += "  ]\n}\n";
    return out;
}

bool LoadProfileFrom(const wstring& path, ProfileData& data) {
    string text = ReadWholeFile(path);
    if (text.empty()) return false;
    JsonVal root;
    if (!ParseJson(text, root) || root.type != JsonVal::TObj) return false;
    data.speedMs = JsonInt(root, "speedMs", 50);
    if (data.speedMs != 10 && data.speedMs != 50 && data.speedMs != 100) data.speedMs = 50;

    const JsonVal* targetNode = root.find("targets");
    if (targetNode && targetNode->type == JsonVal::TArr) {
        for (size_t i = 0; i < targetNode->a.size() && (int)data.targets.size() < kMaxTargets; ++i) {
            if (targetNode->a[i].type != JsonVal::TStr) continue;
            wstring exe = Utf8ToWide(targetNode->a[i].s);
            if (exe.empty()) continue;
            bool exists = false;
            for (size_t t = 0; t < data.targets.size(); ++t) {
                if (SameExe(data.targets[t], exe)) exists = true;
            }
            if (!exists) data.targets.push_back(exe);
        }
    }

    const JsonVal* boostNode = root.find("boostKeys");
    if (boostNode && boostNode->type == JsonVal::TArr) {
        for (size_t i = 0; i < boostNode->a.size(); ++i) {
            if (boostNode->a[i].type != JsonVal::TNum) continue;
            int vk = (int)boostNode->a[i].n;
            if (vk > 0 && vk < 256) data.boostKeys.push_back(vk);
        }
    }

    const JsonVal* macroNode = root.find("macros");
    if (macroNode && macroNode->type == JsonVal::TArr) {
        for (size_t i = 0; i < macroNode->a.size() && (int)data.macros.size() < kMaxMacros; ++i) {
            const JsonVal& item = macroNode->a[i];
            if (item.type != JsonVal::TObj) continue;
            Macro macro;
            const JsonVal* name = item.find("name");
            macro.name = (name && name->type == JsonVal::TStr) ? Utf8ToWide(name->s) : L"매크로";
            if (macro.name.empty()) macro.name = L"매크로";
            macro.trigger = JsonInt(item, "trigger", 0);
            if (macro.trigger < 0 || macro.trigger > 255) macro.trigger = 0;
            const JsonVal* mode = item.find("mode");
            macro.mode = (mode && mode->type == JsonVal::TStr) ? ModeFromName(mode->s) : 0;
            const JsonVal* events = item.find("events");
            if (events && events->type == JsonVal::TArr) {
                for (size_t e = 0; e < events->a.size() && (int)macro.events.size() < kMaxEvents; ++e) {
                    const JsonVal& ev = events->a[e];
                    if (ev.type != JsonVal::TObj) continue;
                    MacroEvent event;
                    event.vk = JsonInt(ev, "vk", 0);
                    const JsonVal* up = ev.find("up");
                    event.up = up && up->type == JsonVal::TBool && up->b;
                    event.delay = JsonInt(ev, "delay", 0);
                    if (event.delay < 0) event.delay = 0;
                    if (event.delay > 30000) event.delay = 30000;
                    if (event.vk > 0 && event.vk < 256) macro.events.push_back(event);
                }
            }
            data.macros.push_back(macro);
        }
    }
    return true;
}

bool SaveProfileTo(const wstring& path) {
    return WriteWholeFile(path, BuildProfileJson());
}

void SaveProfile() {
    if (gLoading || updatingUi) return;
    SaveProfileTo(ProfilePath());
}

bool ProfileSelfTest() {
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wstring path = wstring(temp) + L"keybst-profile-test.json";
    speedMs = 10;
    activeKeys.clear();
    activeKeys.push_back(65);
    activeKeys.push_back(87);
    targets.clear();
    targets.push_back(L"notepad.exe");
    macros.clear();
    Macro macro;
    macro.name = L"매크로 \"테스트\"";
    macro.trigger = VK_F8;
    macro.mode = 1;
    MacroEvent down;
    down.vk = VK_SPACE;
    down.up = false;
    down.delay = 0;
    MacroEvent up;
    up.vk = VK_SPACE;
    up.up = true;
    up.delay = 40;
    macro.events.push_back(down);
    macro.events.push_back(up);
    macros.push_back(macro);
    if (!SaveProfileTo(path)) return false;
    ProfileData data;
    bool loaded = LoadProfileFrom(path, data);
    DeleteFileW(path.c_str());
    if (!loaded) return false;
    if (data.speedMs != 10 || data.boostKeys.size() != 2 || data.boostKeys[0] != 65 || data.boostKeys[1] != 87) return false;
    if (data.targets.size() != 1 || data.targets[0] != L"notepad.exe") return false;
    if (data.macros.size() != 1 || data.macros[0].name != L"매크로 \"테스트\"") return false;
    if (data.macros[0].trigger != VK_F8 || data.macros[0].mode != 1 || data.macros[0].events.size() != 2) return false;
    if (!data.macros[0].events[1].up || data.macros[0].events[1].delay != 40) return false;
    macros.clear();
    targets.clear();
    activeKeys.clear();
    speedMs = 50;
    return true;
}

bool IsExtendedKey(int vk) {
    switch (vk) {
    case VK_RMENU:
    case VK_RCONTROL:
    case VK_LEFT:
    case VK_UP:
    case VK_RIGHT:
    case VK_DOWN:
    case VK_INSERT:
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_DIVIDE:
    case VK_NUMLOCK:
    case VK_SNAPSHOT:
        return true;
    default:
        return false;
    }
}

wstring VkLabel(int vk) {
    if (vk <= 0) return L"없음";
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LONG param = (LONG)(scan << 16);
    if (IsExtendedKey(vk)) param |= (1 << 24);
    wchar_t buf[64];
    if (GetKeyNameTextW(param, buf, 64) > 0) return buf;
    return to_wstring(vk);
}

int CharToVk(wchar_t ch) {
    SHORT vk = VkKeyScan(ch);
    if (vk == -1) return 0;
    return vk & 0xFF;
}

void SendKey(int vk, bool keyUp) {
    INPUT input;
    ZeroMemory(&input, sizeof(input));
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = (WORD)vk;
    input.ki.wScan = (WORD)MapVirtualKey(vk, MAPVK_VK_TO_VSC);
    input.ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0;
    if (IsExtendedKey(vk)) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    input.ki.dwExtraInfo = kOurInput;
    SendInput(1, &input, sizeof(INPUT));
}

void SetStatus(const wstring& text) {
    if (hTextBar) SetWindowTextW(hTextBar, text.c_str());
}

void ReleaseHeldKeys() {
    vector<int> keys(heldByUs.begin(), heldByUs.end());
    heldByUs.clear();
    for (size_t i = 0; i < keys.size(); ++i) SendKey(keys[i], true);
}

void ForceReleaseActiveKeys() {
    vector<int> keys = activeKeys;
    heldByUs.clear();
    for (size_t i = 0; i < keys.size(); ++i) SendKey(keys[i], true);
}

bool IsActiveKey(int vk) {
    return std::find(activeKeys.begin(), activeKeys.end(), vk) != activeKeys.end();
}

void RemoveActiveKey(int vk) {
    activeKeys.erase(std::remove(activeKeys.begin(), activeKeys.end(), vk), activeKeys.end());
}

wstring SelfExeName() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(NULL, path, MAX_PATH);
    const wchar_t* name = wcsrchr(path, L'\\');
    return name ? name + 1 : path;
}

wstring ExeNameFromPid(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return L"";
    wchar_t buf[MAX_PATH];
    DWORD size = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameW(process, 0, buf, &size);
    CloseHandle(process);
    if (!ok) return L"";
    const wchar_t* name = wcsrchr(buf, L'\\');
    return name ? name + 1 : buf;
}

bool IsTargetForeground() {
    if (targets.empty()) return true;
    ULONGLONG now = GetTickCount64();
    if (foregroundTick != 0 && now - foregroundTick < 40) return foregroundOk;
    foregroundTick = now;
    HWND foreground = GetForegroundWindow();
    DWORD pid = 0;
    if (foreground) GetWindowThreadProcessId(foreground, &pid);
    wstring exe = pid ? ExeNameFromPid(pid) : L"";
    foregroundOk = false;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (SameExe(targets[i], exe)) foregroundOk = true;
    }
    return foregroundOk;
}

struct TitleEnumCtx {
    map<DWORD, wstring>* pidExe;
    map<wstring, wstring>* titles;
};

BOOL CALLBACK CollectWindowTitle(HWND hwnd, LPARAM lp) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    TitleEnumCtx* ctx = (TitleEnumCtx*)lp;
    map<DWORD, wstring>::iterator found = ctx->pidExe->find(pid);
    if (found == ctx->pidExe->end()) return TRUE;
    if (ctx->titles->find(found->second) != ctx->titles->end()) return TRUE;
    wstring title((size_t)length, L'\0');
    GetWindowTextW(hwnd, &title[0], length + 1);
    title.resize(wcslen(title.c_str()));
    (*ctx->titles)[found->second] = title;
    return TRUE;
}

void RefreshProcessCache() {
    map<DWORD, wstring> pidExe;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry;
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snap, &entry)) {
            do {
                pidExe[entry.th32ProcessID] = entry.szExeFile;
            } while (Process32NextW(snap, &entry));
        }
        CloseHandle(snap);
    }

    map<wstring, wstring> titles;
    TitleEnumCtx ctx;
    ctx.pidExe = &pidExe;
    ctx.titles = &titles;
    EnumWindows(CollectWindowTitle, (LPARAM)&ctx);

    wstring self = SelfExeName();
    unordered_set<wstring> seen;
    allProcs.clear();
    for (map<DWORD, wstring>::iterator it = pidExe.begin(); it != pidExe.end(); ++it) {
        if (it->second.empty() || it->second[0] == L'[' || SameExe(it->second, self)) continue;
        if (SameExe(it->second, L"System") || SameExe(it->second, L"Idle") || SameExe(it->second, L"Registry")) continue;
        wstring key = LowerCopy(it->second);
        if (!seen.insert(key).second) continue;
        ProcInfo info;
        info.exe = it->second;
        map<wstring, wstring>::iterator title = titles.find(it->second);
        if (title != titles.end()) info.title = title->second;
        allProcs.push_back(info);
    }
    sort(allProcs.begin(), allProcs.end(), [](const ProcInfo& a, const ProcInfo& b) {
        return _wcsicmp(a.exe.c_str(), b.exe.c_str()) < 0;
    });
}

wstring ProcDisplay(const ProcInfo& info) {
    if (info.title.empty()) return info.exe;
    wstring title = info.title;
    if (title.size() > 42) title = title.substr(0, 42) + L"...";
    return info.exe + L"   " + title;
}

void FillProcessList() {
    wchar_t queryBuf[128];
    queryBuf[0] = 0;
    if (hProcSearch) GetWindowTextW(hProcSearch, queryBuf, 128);
    wstring query = LowerCopy(queryBuf);
    SendMessageW(hProcList, LB_RESETCONTENT, 0, 0);
    shownProcs.clear();
    for (size_t i = 0; i < allProcs.size(); ++i) {
        wstring hay = LowerCopy(allProcs[i].exe + L" " + allProcs[i].title);
        if (!query.empty() && hay.find(query) == wstring::npos) continue;
        shownProcs.push_back(allProcs[i]);
        wstring display = ProcDisplay(allProcs[i]);
        SendMessageW(hProcList, LB_ADDSTRING, 0, (LPARAM)display.c_str());
    }
}

void RefreshSelectedList() {
    updatingUi = true;
    SendMessageW(hSelectedList, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < targets.size(); ++i) {
        SendMessageW(hSelectedList, LB_ADDSTRING, 0, (LPARAM)targets[i].c_str());
    }
    updatingUi = false;
}

void AddSelectedProcess() {
    int index = (int)SendMessageW(hProcList, LB_GETCURSEL, 0, 0);
    if (index < 0 || index >= (int)shownProcs.size()) return;
    if ((int)targets.size() >= kMaxTargets) return;
    const wstring& exe = shownProcs[index].exe;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (SameExe(targets[i], exe)) return;
    }
    targets.push_back(exe);
    foregroundTick = 0;
    RefreshSelectedList();
    SaveProfile();
    RefreshStatus();
}

void RemoveSelectedProcess() {
    int index = (int)SendMessageW(hSelectedList, LB_GETCURSEL, 0, 0);
    if (index < 0 || index >= (int)targets.size()) return;
    targets.erase(targets.begin() + index);
    foregroundTick = 0;
    RefreshSelectedList();
    SaveProfile();
    if (play.active && !IsTargetForeground()) StopPlayback(true);
    RefreshStatus();
}

void PulseHeldKey(int vk) {
    if (physicalKeys.find(vk) == physicalKeys.end()) return;
    SendKey(vk, false);
    if (physicalKeys.find(vk) == physicalKeys.end()) {
        SendKey(vk, true);
        heldByUs.erase(vk);
        return;
    }
    SendKey(vk, true);
    if (physicalKeys.find(vk) == physicalKeys.end()) {
        heldByUs.erase(vk);
        return;
    }
    SendKey(vk, false);
    if (physicalKeys.find(vk) == physicalKeys.end()) {
        SendKey(vk, true);
        heldByUs.erase(vk);
        return;
    }
    heldByUs.insert(vk);
}

void RefreshStatus() {
    if (capture == CaptureRecord) {
        SetStatus(L"녹화 중. 다시 누르면 저장되고, Esc는 취소합니다.");
        return;
    }
    if (capture == CaptureTrigger) {
        SetStatus(L"트리거로 쓸 키를 누르세요. Esc는 취소합니다.");
        return;
    }
    if (play.active && play.macroIndex >= 0 && play.macroIndex < (int)macros.size()) {
        SetStatus(L"매크로 실행: " + macros[play.macroIndex].name);
        return;
    }
    if (isBoostEnabled && !IsTargetForeground()) {
        SetStatus(L"부스트 켜짐. 선택한 프로세스로 가면 동작합니다.");
        return;
    }
    if (isBoostEnabled) SetStatus(L"부스트 모드 ON");
    else SetStatus(L"부스트 모드 OFF");
}

void StopPlayback(bool updateUi) {
    vector<int> keys(play.down.begin(), play.down.end());
    play.down.clear();
    play.active = false;
    play.macroIndex = -1;
    play.eventIndex = 0;
    play.elapsed = 0;
    if (hMain) KillTimer(hMain, TIMER_MACRO);
    for (size_t i = 0; i < keys.size(); ++i) {
        if (physicalKeys.find(keys[i]) == physicalKeys.end()) SendKey(keys[i], true);
    }
    if (updateUi) RefreshStatus();
}

void FireMacroEvent(const MacroEvent& event) {
    SendKey(event.vk, event.up);
    if (event.up) play.down.erase(event.vk);
    else play.down.insert(event.vk);
}

void StartPlayback(int index) {
    if (index < 0 || index >= (int)macros.size() || macros[index].events.empty()) return;
    StopPlayback(false);
    play.active = true;
    play.macroIndex = index;
    play.eventIndex = 0;
    play.elapsed = 0;
    play.down.clear();
    if (hMain) SetTimer(hMain, TIMER_MACRO, 5, NULL);
    RefreshStatus();
}

void OnMacroTimer() {
    if (!play.active || play.macroIndex < 0 || play.macroIndex >= (int)macros.size()) {
        StopPlayback(true);
        return;
    }
    if (!IsTargetForeground()) {
        StopPlayback(true);
        return;
    }
    Macro& macro = macros[play.macroIndex];
    if (macro.mode == 1 && physicalKeys.find(macro.trigger) == physicalKeys.end()) {
        StopPlayback(true);
        return;
    }
    if (macro.events.empty()) {
        StopPlayback(true);
        return;
    }

    play.elapsed += 5;
    int guard = 0;
    while (play.active && play.eventIndex < macro.events.size() && play.elapsed >= macro.events[play.eventIndex].delay && guard < 40) {
        play.elapsed -= macro.events[play.eventIndex].delay;
        FireMacroEvent(macro.events[play.eventIndex]);
        ++play.eventIndex;
        ++guard;
        if (play.eventIndex >= macro.events.size()) {
            if (macro.mode == 0) {
                StopPlayback(true);
                return;
            }
            play.eventIndex = 0;
            play.elapsed = 0;
            return;
        }
    }
}

wstring MacroListText(const Macro& macro) {
    return macro.name + L"    " + VkLabel(macro.trigger);
}

void LoadMacroFields() {
    updatingUi = true;
    if (currentMacro < 0 || currentMacro >= (int)macros.size()) {
        if (hMacroName) SetWindowTextW(hMacroName, L"");
        if (hModeCombo) SendMessageW(hModeCombo, CB_SETCURSEL, 0, 0);
        if (hTriggerLabel) SetWindowTextW(hTriggerLabel, L"트리거: 없음");
        if (hEventLabel) SetWindowTextW(hEventLabel, L"기록 0개");
        updatingUi = false;
        RefreshEventList();
        return;
    }
    Macro& macro = macros[currentMacro];
    SetWindowTextW(hMacroName, macro.name.c_str());
    SendMessageW(hModeCombo, CB_SETCURSEL, macro.mode, 0);
    SetWindowTextW(hTriggerLabel, (L"트리거: " + VkLabel(macro.trigger)).c_str());
    SetWindowTextW(hEventLabel, (L"기록 " + to_wstring(macro.events.size()) + L"개").c_str());
    updatingUi = false;
    RefreshEventList();
}

void RefreshMacroList(int select) {
    updatingUi = true;
    SendMessageW(hMacroList, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < macros.size(); ++i) {
        wstring text = MacroListText(macros[i]);
        SendMessageW(hMacroList, LB_ADDSTRING, 0, (LPARAM)text.c_str());
    }
    if (select < 0 || select >= (int)macros.size()) select = macros.empty() ? -1 : 0;
    currentMacro = select;
    if (select >= 0) SendMessageW(hMacroList, LB_SETCURSEL, select, 0);
    updatingUi = false;
    LoadMacroFields();
}

void FinishRecord(bool keep) {
    if (capture != CaptureRecord) return;
    if (!keep && currentMacro >= 0 && currentMacro < (int)macros.size()) {
        macros[currentMacro].events = recordBackup;
    }
    capture = CaptureNone;
    recordLast = 0;
    recordDown.clear();
    if (hRecButton) SetWindowTextW(hRecButton, L"녹화");
    LoadMacroFields();
    if (keep) SaveProfile();
    RefreshStatus();
}

void StartRecord() {
    if (currentMacro < 0 || currentMacro >= (int)macros.size()) {
        SetStatus(L"먼저 매크로를 선택하세요.");
        return;
    }
    if (capture == CaptureRecord) {
        FinishRecord(true);
        return;
    }
    if (capture == CaptureTrigger) capture = CaptureNone;
    StopPlayback(false);
    recordBackup = macros[currentMacro].events;
    macros[currentMacro].events.clear();
    recordDown.clear();
    recordLast = 0;
    capture = CaptureRecord;
    if (hRecButton) SetWindowTextW(hRecButton, L"녹화 중지");
    LoadMacroFields();
    RefreshStatus();
}

void BeginTriggerCapture() {
    if (currentMacro < 0 || currentMacro >= (int)macros.size()) {
        SetStatus(L"먼저 매크로를 선택하세요.");
        return;
    }
    if (capture == CaptureRecord) FinishRecord(true);
    capture = CaptureTrigger;
    RefreshStatus();
}

void AssignTrigger(int vk) {
    if (currentMacro < 0 || currentMacro >= (int)macros.size()) return;
    if (vk == VK_F9 || vk == VK_F10) {
        SetStatus(L"F9와 F10은 부스트 전환에 쓰입니다.");
        return;
    }
    for (size_t i = 0; i < macros.size(); ++i) {
        if ((int)i != currentMacro && macros[i].trigger == vk) macros[i].trigger = 0;
    }
    macros[currentMacro].trigger = vk;
    capture = CaptureNone;
    SaveProfile();
    RefreshMacroList(currentMacro);
    RefreshStatus();
}

void CreateMacro() {
    if ((int)macros.size() >= kMaxMacros) return;
    if (capture == CaptureRecord) FinishRecord(true);
    Macro macro;
    macro.name = L"매크로 " + to_wstring(macros.size() + 1);
    macro.trigger = 0;
    macro.mode = 0;
    macros.push_back(macro);
    RefreshMacroList((int)macros.size() - 1);
    SaveProfile();
}

void DeleteMacro() {
    if (currentMacro < 0 || currentMacro >= (int)macros.size()) return;
    if (capture == CaptureRecord) FinishRecord(false);
    if (play.active && play.macroIndex == currentMacro) StopPlayback(false);
    macros.erase(macros.begin() + currentMacro);
    int next = currentMacro;
    if (next >= (int)macros.size()) next = (int)macros.size() - 1;
    RefreshMacroList(next);
    SaveProfile();
    RefreshStatus();
}

void AppendRecordEvent(int vk, bool up) {
    if (currentMacro < 0 || currentMacro >= (int)macros.size()) return;
    if (!up) {
        if (!recordDown.insert(vk).second) return;
    }
    else {
        recordDown.erase(vk);
    }
    if ((int)macros[currentMacro].events.size() >= kMaxEvents) {
        FinishRecord(true);
        return;
    }
    ULONGLONG now = GetTickCount64();
    int delay = 0;
    if (recordLast != 0) {
        ULONGLONG gap = now - recordLast;
        if (gap > 30000) gap = 30000;
        delay = (int)gap;
    }
    recordLast = now;
    MacroEvent event;
    event.vk = vk;
    event.up = up;
    event.delay = delay;
    macros[currentMacro].events.push_back(event);
    if (hEventLabel) SetWindowTextW(hEventLabel, (L"기록 " + to_wstring(macros[currentMacro].events.size()) + L"개").c_str());
    RefreshEventList();
}

void HandleMacroTrigger(int vk, bool pressedEdge, bool releasedEdge) {
    int index = -1;
    for (int i = 0; i < (int)macros.size(); ++i) {
        if (macros[i].trigger == vk) {
            index = i;
            break;
        }
    }
    if (index < 0) return;
    Macro& macro = macros[index];
    if (pressedEdge) {
        if (!IsTargetForeground()) {
            SetStatus(L"선택한 프로세스가 앞에 있을 때만 실행됩니다.");
            return;
        }
        if (macro.events.empty()) {
            SetStatus(L"녹화된 키가 없습니다.");
            return;
        }
        if (macro.mode == 2 && play.active && play.macroIndex == index) StopPlayback(true);
        else if (macro.mode == 0 && play.active) return;
        else if (!(macro.mode == 1 && play.active && play.macroIndex == index)) StartPlayback(index);
    }
    if (releasedEdge && macro.mode == 1 && play.active && play.macroIndex == index) StopPlayback(true);
}

void HandleHardwareKey(int vk, bool released) {
    if (vk == VK_F9 || vk == VK_F10) {
        if (capture != CaptureNone || released) return;
        if (vk == VK_F9) isBoostEnabled = true;
        else {
            isBoostEnabled = false;
            ForceReleaseActiveKeys();
            StopPlayback(false);
        }
        RefreshStatus();
        return;
    }

    if (capture == CaptureTrigger) {
        if (released) physicalKeys.erase(vk);
        else {
            physicalKeys.insert(vk);
            if (vk == VK_ESCAPE) {
                capture = CaptureNone;
                RefreshStatus();
            }
            else {
                AssignTrigger(vk);
            }
        }
        return;
    }

    if (capture == CaptureRecord) {
        if (!released && vk == VK_ESCAPE) {
            FinishRecord(false);
            return;
        }
        if (vk != VK_F9 && vk != VK_F10) AppendRecordEvent(vk, released);
        if (released) physicalKeys.erase(vk);
        else physicalKeys.insert(vk);
        return;
    }

    bool wasDown = physicalKeys.find(vk) != physicalKeys.end();
    if (released) {
        physicalKeys.erase(vk);
        if (heldByUs.erase(vk) > 0) SendKey(vk, true);
    }
    else {
        physicalKeys.insert(vk);
    }
    HandleMacroTrigger(vk, !released && !wasDown, released && wasDown);
}

void OnRawInput(LPARAM lParam) {
    UINT size = 0;
    HRAWINPUT rawHandle = (HRAWINPUT)lParam;
    GetRawInputData(rawHandle, RID_INPUT, NULL, &size, sizeof(RAWINPUTHEADER));
    if (size == 0) return;
    vector<BYTE> buffer(size);
    if (GetRawInputData(rawHandle, RID_INPUT, buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size) return;
    RAWINPUT* raw = (RAWINPUT*)buffer.data();
    if (raw->header.dwType != RIM_TYPEKEYBOARD) return;
    const RAWKEYBOARD& kb = raw->data.keyboard;
    if (kb.ExtraInformation == kOurInput || raw->header.hDevice == NULL) return;
    int vk = kb.VKey;
    if (vk == 0 || vk == 0xFF || vk == VK_PACKET) return;
    HandleHardwareKey(vk, (kb.Flags & RI_KEY_BREAK) != 0);
}

void OnBoostTimer() {
    if (!isBoostEnabled || capture != CaptureNone || !IsTargetForeground()) {
        ReleaseHeldKeys();
        return;
    }
    vector<int> keys = activeKeys;
    for (size_t i = 0; i < keys.size(); ++i) {
        int vk = keys[i];
        bool trackedDown = physicalKeys.find(vk) != physicalKeys.end();
        bool asyncDown = (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (trackedDown && asyncDown) PulseHeldKey(vk);
        else if (heldByUs.erase(vk) > 0) SendKey(vk, true);
    }
}

void CreateKeyButton(HWND parent, const wstring& label, int vk, int x, int y, int width, int height) {
    HWND button = CreateWindowW(L"BUTTON", label.c_str(), WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON | BS_OWNERDRAW,
        x, y, width, height, parent, NULL, NULL, NULL);
    buttonStates[button] = false;
    buttonKeys[button] = vk;
    tabWindows[0].push_back(button);
}

void CreateKeyboardLayout(HWND hWnd) {
    for (int i = 0; i < 8; ++i) {
        CreateKeyButton(hWnd, L"F" + to_wstring(i + 1), VK_F1 + i, 50 + i * 40, 48, 30, 30);
    }
    CreateKeyButton(hWnd, L"`", VK_OEM_3, 50, 88, 30, 30);
    const wchar_t* numbers = L"1234567890-=";
    for (int i = 0; i < 12; ++i) {
        CreateKeyButton(hWnd, wstring(1, numbers[i]), CharToVk(numbers[i]), 90 + i * 40, 88, 30, 30);
    }
    CreateKeyButton(hWnd, L"Tab", VK_TAB, 50, 128, 50, 30);
    const wchar_t* qwerty = L"QWERTYUIOP[]";
    for (int i = 0; i < 12; ++i) {
        CreateKeyButton(hWnd, wstring(1, qwerty[i]), CharToVk(qwerty[i]), 110 + i * 40, 128, 30, 30);
    }
    CreateKeyButton(hWnd, L"Caps", VK_CAPITAL, 50, 168, 50, 30);
    const wchar_t* asdf = L"ASDFGHJKL;'";
    for (int i = 0; i < 10; ++i) {
        CreateKeyButton(hWnd, wstring(1, asdf[i]), CharToVk(asdf[i]), 110 + i * 40, 168, 30, 30);
    }
    const wchar_t* zxcv = L"ZXCVBNM,./";
    for (int i = 0; i < 10; ++i) {
        CreateKeyButton(hWnd, wstring(1, zxcv[i]), CharToVk(zxcv[i]), 90 + i * 40, 208, 30, 30);
    }
    const wchar_t* arrows = L"↑↓←→";
    int arrowKeys[] = { VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT };
    int arrowPositions[4][2] = { {550, 168}, {550, 208}, {510, 208}, {590, 208} };
    for (int i = 0; i < 4; ++i) {
        CreateKeyButton(hWnd, wstring(1, arrows[i]), arrowKeys[i], arrowPositions[i][0], arrowPositions[i][1], 30, 30);
    }
}

HWND MakeControl(HWND parent, HINSTANCE instance, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
    HWND control = CreateWindowW(cls, text, WS_VISIBLE | WS_CHILD | style, x, y, w, h, parent, (HMENU)(INT_PTR)id, instance, NULL);
    SendMessageW(control, WM_SETFONT, (WPARAM)gFont, TRUE);
    if (gTrackTab >= 0 && gTrackTab < 3) tabWindows[gTrackTab].push_back(control);
    return control;
}

void ShowTab(int index) {
    if (index < 0 || index > 2) index = 0;
    currentTab = index;
    for (int tab = 0; tab < 3; ++tab) {
        int show = tab == index ? SW_SHOW : SW_HIDE;
        for (size_t i = 0; i < tabWindows[tab].size(); ++i) {
            if (tabWindows[tab][i]) ShowWindow(tabWindows[tab][i], show);
        }
    }
    if (hTab) TabCtrl_SetCurSel(hTab, index);
}

void AddListColumn(HWND list, int index, int width, const wchar_t* title) {
    LVCOLUMNW column;
    ZeroMemory(&column, sizeof(column));
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.cx = width;
    column.pszText = (LPWSTR)title;
    column.iSubItem = index;
    ListView_InsertColumn(list, index, &column);
}

void CreateControls(HWND hWnd, HINSTANCE instance) {
    hTab = CreateWindowW(WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        12, 6, 940, 30, hWnd, (HMENU)(INT_PTR)IDC_TAB, instance, NULL);
    SendMessageW(hTab, WM_SETFONT, (WPARAM)gFont, TRUE);
    TCITEMW tabItem;
    ZeroMemory(&tabItem, sizeof(tabItem));
    tabItem.mask = TCIF_TEXT;
    tabItem.pszText = (LPWSTR)L"연타";
    TabCtrl_InsertItem(hTab, 0, &tabItem);
    tabItem.pszText = (LPWSTR)L"프로세스";
    TabCtrl_InsertItem(hTab, 1, &tabItem);
    tabItem.pszText = (LPWSTR)L"매크로";
    TabCtrl_InsertItem(hTab, 2, &tabItem);

    gTrackTab = -1;
    hTextBar = MakeControl(hWnd, instance, L"EDIT", L"부스트 모드 준비", WS_BORDER | ES_READONLY | ES_AUTOHSCROLL, 16, 618, 932, 26, IDC_STATUS);

    gTrackTab = 0;
    hHelp = MakeControl(hWnd, instance, L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 40, 260, 700, 78, -1);
    MakeControl(hWnd, instance, L"STATIC", L"반응 속도", SS_LEFT | SS_NOPREFIX, 40, 352, 80, 22, -1);
    hSpeedCombo = MakeControl(hWnd, instance, L"COMBOBOX", NULL, CBS_DROPDOWNLIST | WS_VSCROLL, 130, 348, 80, 100, IDC_SPEED);
    SendMessageW(hSpeedCombo, CB_ADDSTRING, 0, (LPARAM)L"10");
    SendMessageW(hSpeedCombo, CB_ADDSTRING, 0, (LPARAM)L"50");
    SendMessageW(hSpeedCombo, CB_ADDSTRING, 0, (LPARAM)L"100");
    SendMessageW(hSpeedCombo, CB_SETCURSEL, 1, 0);

    gTrackTab = 1;
    MakeControl(hWnd, instance, L"STATIC", L"동작할 프로세스", SS_LEFT | SS_NOPREFIX, 24, 48, 240, 20, -1);
    hProcSearch = MakeControl(hWnd, instance, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 24, 74, 420, 24, IDC_PROC_SEARCH);
    MakeControl(hWnd, instance, L"BUTTON", L"새로고침", BS_PUSHBUTTON, 456, 72, 110, 26, IDC_PROC_REFRESH);
    hProcList = MakeControl(hWnd, instance, L"LISTBOX", NULL, WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 24, 108, 640, 220, IDC_PROC_LIST);
    MakeControl(hWnd, instance, L"BUTTON", L"추가", BS_PUSHBUTTON, 24, 336, 140, 28, IDC_PROC_ADD);
    MakeControl(hWnd, instance, L"BUTTON", L"빼기", BS_PUSHBUTTON, 176, 336, 140, 28, IDC_PROC_REMOVE);
    MakeControl(hWnd, instance, L"STATIC", L"선택됨. 비우면 모든 프로그램에서 동작합니다.", SS_LEFT | SS_NOPREFIX, 24, 372, 420, 20, -1);
    hSelectedList = MakeControl(hWnd, instance, L"LISTBOX", NULL, WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 24, 396, 640, 190, IDC_PROC_SELECTED);

    gTrackTab = 2;
    MakeControl(hWnd, instance, L"STATIC", L"매크로", SS_LEFT | SS_NOPREFIX, 20, 48, 120, 20, -1);
    hMacroList = MakeControl(hWnd, instance, L"LISTBOX", NULL, WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 20, 72, 320, 188, IDC_MACRO_LIST);
    hMacroName = MakeControl(hWnd, instance, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 20, 268, 320, 24, IDC_MACRO_NAME);
    SendMessageW(hMacroName, EM_SETLIMITTEXT, 40, 0);
    MakeControl(hWnd, instance, L"BUTTON", L"새 매크로", BS_PUSHBUTTON, 20, 300, 150, 28, IDC_MACRO_NEW);
    MakeControl(hWnd, instance, L"BUTTON", L"삭제", BS_PUSHBUTTON, 180, 300, 150, 28, IDC_MACRO_DEL);
    hRecButton = MakeControl(hWnd, instance, L"BUTTON", L"녹화", BS_PUSHBUTTON, 20, 336, 150, 28, IDC_MACRO_REC);
    MakeControl(hWnd, instance, L"BUTTON", L"트리거 지정", BS_PUSHBUTTON, 180, 336, 150, 28, IDC_MACRO_TRIGGER);
    hEventLabel = MakeControl(hWnd, instance, L"STATIC", L"기록 0개", SS_LEFT | SS_NOPREFIX, 20, 372, 140, 22, -1);
    hTriggerLabel = MakeControl(hWnd, instance, L"STATIC", L"트리거: 없음", SS_LEFT | SS_NOPREFIX, 170, 372, 170, 22, -1);
    MakeControl(hWnd, instance, L"STATIC", L"실행 방식", SS_LEFT | SS_NOPREFIX, 20, 400, 120, 20, -1);
    hModeCombo = MakeControl(hWnd, instance, L"COMBOBOX", NULL, CBS_DROPDOWNLIST | WS_VSCROLL, 20, 422, 220, 100, IDC_MACRO_MODE);
    SendMessageW(hModeCombo, CB_ADDSTRING, 0, (LPARAM)L"한 번 실행");
    SendMessageW(hModeCombo, CB_ADDSTRING, 0, (LPARAM)L"누르는 동안 반복");
    SendMessageW(hModeCombo, CB_ADDSTRING, 0, (LPARAM)L"토글");
    SendMessageW(hModeCombo, CB_SETCURSEL, 0, 0);

    MakeControl(hWnd, instance, L"STATIC", L"기록된 키. 간격은 그 동작 전에 기다리는 시간(ms)입니다.", SS_LEFT | SS_NOPREFIX, 360, 48, 520, 20, -1);
    hEventList = MakeControl(hWnd, instance, WC_LISTVIEWW, L"", WS_BORDER | LVS_REPORT | LVS_SHOWSELALWAYS, 360, 72, 560, 400, IDC_EVENT_LIST);
    ListView_SetExtendedListViewStyle(hEventList, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    AddListColumn(hEventList, 0, 52, L"순서");
    AddListColumn(hEventList, 1, 140, L"키");
    AddListColumn(hEventList, 2, 70, L"동작");
    AddListColumn(hEventList, 3, 90, L"간격(ms)");
    MakeControl(hWnd, instance, L"STATIC", L"선택 간격", SS_LEFT | SS_NOPREFIX, 360, 486, 70, 22, -1);
    hDelayEdit = MakeControl(hWnd, instance, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | ES_NUMBER, 434, 482, 70, 24, IDC_DELAY_EDIT);
    SendMessageW(hDelayEdit, EM_SETLIMITTEXT, 5, 0);
    MakeControl(hWnd, instance, L"BUTTON", L"적용", BS_PUSHBUTTON, 512, 480, 70, 28, IDC_DELAY_APPLY);
    MakeControl(hWnd, instance, L"BUTTON", L"-10", BS_PUSHBUTTON, 590, 480, 58, 28, IDC_DELAY_DOWN);
    MakeControl(hWnd, instance, L"BUTTON", L"+10", BS_PUSHBUTTON, 654, 480, 58, 28, IDC_DELAY_UP);
    MakeControl(hWnd, instance, L"BUTTON", L"선택 삭제", BS_PUSHBUTTON, 722, 480, 110, 28, IDC_EVENT_DELETE);

    gTrackTab = -1;
    ShowTab(0);
}

void ApplyBoostKeys(const vector<int>& keys) {
    activeKeys.clear();
    for (map<HWND, int>::iterator it = buttonKeys.begin(); it != buttonKeys.end(); ++it) {
        bool on = std::find(keys.begin(), keys.end(), it->second) != keys.end();
        buttonStates[it->first] = on;
        InvalidateRect(it->first, NULL, TRUE);
    }
    for (size_t i = 0; i < keys.size(); ++i) {
        if (!IsActiveKey(keys[i])) activeKeys.push_back(keys[i]);
    }
}

void ApplyLoadedProfile(const ProfileData& data) {
    gLoading = true;
    speedMs = data.speedMs;
    int speedIndex = speedMs == 10 ? 0 : speedMs == 100 ? 2 : 1;
    SendMessageW(hSpeedCombo, CB_SETCURSEL, speedIndex, 0);
    targets = data.targets;
    macros = data.macros;
    ApplyBoostKeys(data.boostKeys);
    RefreshSelectedList();
    RefreshMacroList(macros.empty() ? -1 : 0);
    gLoading = false;
}

void LoadProfile() {
    wstring path = ProfilePath();
    if (hHelp) {
        wstring help = L"F9 켜기    F10 끄기\n프로세스를 비워 두면 모든 프로그램에서 동작합니다.\n녹화 중 Esc는 취소, 녹화 버튼을 다시 누르면 저장됩니다.\n설정 파일: " + path;
        SetWindowTextW(hHelp, help.c_str());
    }
    HANDLE probe = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (probe == INVALID_HANDLE_VALUE) {
        RefreshSelectedList();
        RefreshMacroList(-1);
        return;
    }
    CloseHandle(probe);
    ProfileData data;
    if (!LoadProfileFrom(path, data)) {
        SetStatus(L"설정 파일을 읽지 못했습니다.");
        RefreshSelectedList();
        RefreshMacroList(-1);
        return;
    }
    ApplyLoadedProfile(data);
}

bool RegisterKeyboardSink(HWND hWnd) {
    RAWINPUTDEVICE rid;
    ZeroMemory(&rid, sizeof(rid));
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x06;
    rid.dwFlags = RIDEV_INPUTSINK;
    rid.hwndTarget = hWnd;
    return RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE;
}

void UnregisterKeyboardSink() {
    RAWINPUTDEVICE rid;
    ZeroMemory(&rid, sizeof(rid));
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x06;
    rid.dwFlags = RIDEV_REMOVE;
    rid.hwndTarget = NULL;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
}

void ToggleButtonState(HWND button) {
    int vk = buttonKeys[button];
    bool enabled = !buttonStates[button];
    buttonStates[button] = enabled;
    if (enabled) {
        if (!IsActiveKey(vk)) activeKeys.push_back(vk);
    }
    else {
        RemoveActiveKey(vk);
        if (heldByUs.erase(vk) > 0) SendKey(vk, true);
    }
    InvalidateRect(button, NULL, TRUE);
    SaveProfile();
}

void DrawButton(HWND button, DRAWITEMSTRUCT* dis) {
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    SetBkMode(hdc, TRANSPARENT);
    if (buttonStates[button]) {
        HBRUSH brush = CreateSolidBrush(RGB(255, 0, 0));
        FillRect(hdc, &rc, brush);
        DeleteObject(brush);
    }
    else {
        FillRect(hdc, &rc, GetSysColorBrush(COLOR_BTNFACE));
    }
    SetTextColor(hdc, RGB(0, 0, 0));
    wchar_t text[256];
    GetWindowTextW(button, text, 256);
    DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void EnsureBoostTimer() {
    if (!hMain) return;
    KillTimer(hMain, TIMER_BOOST);
    SetTimer(hMain, TIMER_BOOST, speedMs, NULL);
}

void RefreshEventList() {
    if (!hEventList) return;
    updatingUi = true;
    ListView_DeleteAllItems(hEventList);
    if (currentMacro >= 0 && currentMacro < (int)macros.size()) {
        const vector<MacroEvent>& events = macros[currentMacro].events;
        for (int i = 0; i < (int)events.size(); ++i) {
            wchar_t order[16];
            wchar_t delay[16];
            wchar_t action[8];
            swprintf_s(order, L"%d", i + 1);
            swprintf_s(delay, L"%d", events[i].delay);
            wcscpy_s(action, events[i].up ? L"뗌" : L"누름");
            LVITEMW item;
            ZeroMemory(&item, sizeof(item));
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = order;
            ListView_InsertItem(hEventList, &item);
            wstring key = VkLabel(events[i].vk);
            ListView_SetItemText(hEventList, i, 1, &key[0]);
            ListView_SetItemText(hEventList, i, 2, action);
            ListView_SetItemText(hEventList, i, 3, delay);
        }
    }
    if (hDelayEdit) SetWindowTextW(hDelayEdit, L"");
    updatingUi = false;
}

vector<int> SelectedEventIndexes() {
    vector<int> indexes;
    if (!hEventList) return indexes;
    int index = -1;
    while ((index = (int)ListView_GetNextItem(hEventList, index, LVNI_SELECTED)) != -1) {
        indexes.push_back(index);
    }
    return indexes;
}

void SelectEventRows(const vector<int>& indexes) {
    if (!hEventList) return;
    updatingUi = true;
    for (size_t i = 0; i < indexes.size(); ++i) {
        ListView_SetItemState(hEventList, indexes[i], LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    if (indexes.size() == 1 && currentMacro >= 0 && indexes[0] >= 0 && indexes[0] < (int)macros[currentMacro].events.size()) {
        SetWindowTextW(hDelayEdit, to_wstring(macros[currentMacro].events[indexes[0]].delay).c_str());
    }
    updatingUi = false;
    if (!indexes.empty()) ListView_EnsureVisible(hEventList, indexes[0], FALSE);
}

bool EnsureEventEditable() {
    if (currentMacro < 0 || currentMacro >= (int)macros.size()) {
        SetStatus(L"먼저 매크로를 선택하세요.");
        return false;
    }
    if (capture == CaptureRecord) {
        SetStatus(L"녹화를 끝낸 뒤에 목록을 수정할 수 있습니다.");
        return false;
    }
    if (play.active && play.macroIndex == currentMacro) StopPlayback(false);
    return true;
}

void DeleteSelectedEvents() {
    if (!EnsureEventEditable()) return;
    vector<int> indexes = SelectedEventIndexes();
    if (indexes.empty()) return;
    sort(indexes.begin(), indexes.end());
    vector<MacroEvent>& events = macros[currentMacro].events;
    for (int i = (int)indexes.size() - 1; i >= 0; --i) {
        if (indexes[i] >= 0 && indexes[i] < (int)events.size()) events.erase(events.begin() + indexes[i]);
    }
    if (hEventLabel) SetWindowTextW(hEventLabel, (L"기록 " + to_wstring(events.size()) + L"개").c_str());
    RefreshEventList();
    SaveProfile();
}

void ApplyDelayToSelection() {
    if (!EnsureEventEditable()) return;
    vector<int> indexes = SelectedEventIndexes();
    if (indexes.empty()) {
        SetStatus(L"간격을 바꿀 키를 목록에서 선택하세요.");
        return;
    }
    wchar_t text[16];
    GetWindowTextW(hDelayEdit, text, 16);
    int delay = _wtoi(text);
    if (delay < 0) delay = 0;
    if (delay > 30000) delay = 30000;
    for (size_t i = 0; i < indexes.size(); ++i) {
        if (indexes[i] >= 0 && indexes[i] < (int)macros[currentMacro].events.size()) {
            macros[currentMacro].events[indexes[i]].delay = delay;
        }
    }
    RefreshEventList();
    SelectEventRows(indexes);
    SaveProfile();
}

void NudgeSelectedDelay(int delta) {
    if (!EnsureEventEditable()) return;
    vector<int> indexes = SelectedEventIndexes();
    if (indexes.empty()) {
        SetStatus(L"간격을 바꿀 키를 목록에서 선택하세요.");
        return;
    }
    for (size_t i = 0; i < indexes.size(); ++i) {
        if (indexes[i] < 0 || indexes[i] >= (int)macros[currentMacro].events.size()) continue;
        int delay = macros[currentMacro].events[indexes[i]].delay + delta;
        if (delay < 0) delay = 0;
        if (delay > 30000) delay = 30000;
        macros[currentMacro].events[indexes[i]].delay = delay;
    }
    RefreshEventList();
    SelectEventRows(indexes);
    SaveProfile();
}

void HandleCommand(HWND hWnd, WPARAM wParam, LPARAM lParam) {
    int id = LOWORD(wParam);
    int code = HIWORD(wParam);
    if (code == BN_CLICKED) {
        HWND button = (HWND)lParam;
        if (buttonKeys.find(button) != buttonKeys.end()) {
            ToggleButtonState(button);
            return;
        }
        if (id == IDC_PROC_REFRESH) {
            RefreshProcessCache();
            FillProcessList();
        }
        else if (id == IDC_PROC_ADD) AddSelectedProcess();
        else if (id == IDC_PROC_REMOVE) RemoveSelectedProcess();
        else if (id == IDC_MACRO_NEW) CreateMacro();
        else if (id == IDC_MACRO_DEL) DeleteMacro();
        else if (id == IDC_MACRO_REC) StartRecord();
        else if (id == IDC_MACRO_TRIGGER) BeginTriggerCapture();
        else if (id == IDC_DELAY_APPLY) ApplyDelayToSelection();
        else if (id == IDC_DELAY_DOWN) NudgeSelectedDelay(-10);
        else if (id == IDC_DELAY_UP) NudgeSelectedDelay(10);
        else if (id == IDC_EVENT_DELETE) DeleteSelectedEvents();
        return;
    }
    if (code == LBN_DBLCLK && id == IDC_PROC_LIST) AddSelectedProcess();
    if (code == LBN_DBLCLK && id == IDC_PROC_SELECTED) RemoveSelectedProcess();
    if (code == LBN_SELCHANGE && id == IDC_MACRO_LIST && !updatingUi) {
        if (capture == CaptureRecord) FinishRecord(true);
        currentMacro = (int)SendMessageW(hMacroList, LB_GETCURSEL, 0, 0);
        LoadMacroFields();
    }
    if (code == EN_SETFOCUS && id == IDC_PROC_SEARCH) {
        RefreshProcessCache();
        FillProcessList();
    }
    if (code == EN_CHANGE && id == IDC_PROC_SEARCH && !updatingUi) FillProcessList();
    if (code == EN_CHANGE && id == IDC_MACRO_NAME && !updatingUi && !gLoading && currentMacro >= 0 && currentMacro < (int)macros.size()) {
        wchar_t buf[64];
        GetWindowTextW(hMacroName, buf, 64);
        macros[currentMacro].name = buf;
        updatingUi = true;
        SendMessageW(hMacroList, LB_DELETESTRING, currentMacro, 0);
        wstring text = MacroListText(macros[currentMacro]);
        SendMessageW(hMacroList, LB_INSERTSTRING, currentMacro, (LPARAM)text.c_str());
        SendMessageW(hMacroList, LB_SETCURSEL, currentMacro, 0);
        updatingUi = false;
        SaveProfile();
    }
    if (code == CBN_SELCHANGE && id == IDC_SPEED && !gLoading) {
        int index = (int)SendMessageW(hSpeedCombo, CB_GETCURSEL, 0, 0);
        speedMs = index == 0 ? 10 : index == 2 ? 100 : 50;
        EnsureBoostTimer();
        SaveProfile();
    }
    if (code == CBN_SELCHANGE && id == IDC_MACRO_MODE && !updatingUi && !gLoading && currentMacro >= 0 && currentMacro < (int)macros.size()) {
        int index = (int)SendMessageW(hModeCombo, CB_GETCURSEL, 0, 0);
        if (index < 0) index = 0;
        macros[currentMacro].mode = index;
        SaveProfile();
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    if (wcsstr(GetCommandLineW(), L"--self-test") != NULL) {
        return ProfileSelfTest() ? 0 : 1;
    }

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASS wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"WindowClass";
    RegisterClass(&wc);

    HWND hWnd = CreateWindowW(wc.lpszClassName, L"Boost Key",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE | WS_CLIPCHILDREN,
        80, 40, 980, 720, NULL, NULL, hInstance, NULL);
    if (hWnd == NULL) {
        MessageBoxW(NULL, L"Window Creation Failed!", L"Error", MB_ICONEXCLAMATION | MB_OK);
        return 0;
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        hMain = hWnd;
        HINSTANCE instance = ((LPCREATESTRUCT)lParam)->hInstance;
        gFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"맑은 고딕");
        CreateKeyboardLayout(hWnd);
        CreateControls(hWnd, instance);
        if (!RegisterKeyboardSink(hWnd)) {
            MessageBoxW(hWnd, L"키보드 입력을 받지 못했습니다.", L"Error", MB_ICONERROR | MB_OK);
        }
        LoadProfile();
        RefreshProcessCache();
        FillProcessList();
        EnsureBoostTimer();
        RefreshStatus();
        break;
    }
    case WM_INPUT:
        OnRawInput(lParam);
        break;
    case WM_TIMER:
        if (wParam == TIMER_BOOST) OnBoostTimer();
        else if (wParam == TIMER_MACRO) OnMacroTimer();
        break;
    case WM_COMMAND:
        HandleCommand(hWnd, wParam, lParam);
        break;
    case WM_NOTIFY: {
        NMHDR* header = (NMHDR*)lParam;
        if (header->idFrom == IDC_TAB && header->code == TCN_SELCHANGE) {
            ShowTab(TabCtrl_GetCurSel(hTab));
        }
        else if (header->idFrom == IDC_EVENT_LIST && header->code == LVN_ITEMCHANGED && !updatingUi) {
            NMLISTVIEW* view = (NMLISTVIEW*)lParam;
            if ((view->uNewState & LVIS_SELECTED) && currentMacro >= 0 && view->iItem >= 0 && view->iItem < (int)macros[currentMacro].events.size()) {
                updatingUi = true;
                SetWindowTextW(hDelayEdit, to_wstring(macros[currentMacro].events[view->iItem].delay).c_str());
                updatingUi = false;
            }
        }
        else if (header->idFrom == IDC_EVENT_LIST && header->code == LVN_KEYDOWN) {
            NMLVKEYDOWN* key = (NMLVKEYDOWN*)lParam;
            if (key->wVKey == VK_DELETE) DeleteSelectedEvents();
        }
        break;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* dis = (DRAWITEMSTRUCT*)lParam;
        if (buttonKeys.find(dis->hwndItem) != buttonKeys.end()) DrawButton(dis->hwndItem, dis);
        return TRUE;
    }
    case WM_DESTROY:
        if (capture == CaptureRecord) FinishRecord(true);
        isBoostEnabled = false;
        capture = CaptureNone;
        StopPlayback(false);
        KillTimer(hWnd, TIMER_BOOST);
        ForceReleaseActiveKeys();
        SaveProfile();
        UnregisterKeyboardSink();
        if (gFont) DeleteObject(gFont);
        PostQuitMessage(0);
        break;
    default:
        return DefWindowProcW(hWnd, message, wParam, lParam);
    }
    return 0;
}
