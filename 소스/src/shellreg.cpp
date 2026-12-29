// 탐색기 오른쪽 단추 메뉴와 파일 연결. 현재 사용자(HKCU)만 바꾸고, 끄면 만든 것을 모두 지운다.
#include "shellreg.h"
#include "version.h"
#include <algorithm>

namespace ln {
static const wchar_t* const kExt[] = {L".zip", L".7z", L".rar", L".tar", L".gz", L".tgz", L".bz2", L".xz", L".zst", L".cab", L".iso", L".lzh", L".001"};
#define CLS L"Software\\Classes\\"
static const wchar_t kProg[] = L"LandNoteZip.Archive";
static const wchar_t kCaps[] = L"Software\\LandNoteZip\\Capabilities";

static DWORD Put(HKEY root, const wstring& key, const wchar_t* name, const wstring& val) {
    HKEY k; DWORD e = RegCreateKeyExW(root, key.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr);
    if (e) return e;
    e = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)val.c_str(), (DWORD)(val.size() + 1) * 2);
    RegCloseKey(k); return e;
}
static wstring Get(HKEY root, const wstring& key, const wchar_t* name) {
    HKEY k; if (RegOpenKeyExW(root, key.c_str(), 0, KEY_READ, &k)) return L"";
    wchar_t b[2048]; DWORD n = sizeof b - 2, t = 0; wstring s;
    if (!RegQueryValueExW(k, name, nullptr, &t, (BYTE*)b, &n) && t == REG_SZ) { b[n / 2] = 0; s = b; }
    RegCloseKey(k); return s;
}
static DWORD Del(HKEY root, const wstring& key) { DWORD e = RegDeleteTreeW(root, key.c_str()); return e == ERROR_FILE_NOT_FOUND ? 0 : e; }

static wstring Q(const wstring& exe) { return L"\"" + exe + L"\""; }
struct Verb { const wchar_t *id, *text, *arg; };
static const Verb kArcVerbs[] = {{L"LandNoteZip.1Here", L"여기에 풀기 (LandNoteZip)", L" /here \"%1\""}, {L"LandNoteZip.2Folder", L"새 폴더에 풀기 (LandNoteZip)", L" /folder \"%1\""}};
static const Verb kAdd = {L"LandNoteZip.3Add", L"압축하기 (LandNoteZip)", L" /add \"%1\""};

static DWORD PutVerb(HKEY root, const wstring& base, const Verb& v, const wstring& exe) {
    wstring k = base + L"\\shell\\" + v.id;
    if (DWORD e = Put(root, k, nullptr, v.text)) return e;
    if (DWORD e = Put(root, k, L"Icon", Q(exe))) return e;
    return Put(root, k + L"\\command", nullptr, Q(exe) + v.arg);
}
static RegState Compare(const wstring& cmd, const wstring& exe) {
    if (cmd.empty()) return RegState::Off;
    return CompareStringOrdinal(cmd.c_str(), (int)std::min(cmd.size(), exe.size() + 2), Q(exe).c_str(), -1, TRUE) == CSTR_EQUAL ? RegState::On : RegState::Moved;
}

RegState MenuState(HKEY root, const wstring& exe) { return Compare(Get(root, wstring(CLS L"*\\shell\\") + kAdd.id + L"\\command", nullptr), exe); }

DWORD SetMenu(HKEY root, const wstring& exe, bool on) {
    DWORD bad = 0; auto t = [&](DWORD e) { if (e && !bad) bad = e; };
    for (auto base : {CLS L"*", CLS L"Directory"}) on ? t(PutVerb(root, base, kAdd, exe)) : t(Del(root, wstring(base) + L"\\shell\\" + kAdd.id));
    for (auto x : kExt) for (auto& v : kArcVerbs) {
        wstring base = wstring(CLS L"SystemFileAssociations\\") + x;
        on ? t(PutVerb(root, base, v, exe)) : t(Del(root, base + L"\\shell\\" + v.id));
    }
    return bad;
}

RegState AssocState(HKEY root, const wstring& exe) { return Compare(Get(root, wstring(CLS) + kProg + L"\\shell\\open\\command", nullptr), exe); }

DWORD SetAssoc(HKEY root, const wstring& exe, bool on) {
    DWORD bad = 0; auto t = [&](DWORD e) { if (e && !bad) bad = e; };
    if (on) {
        t(Put(root, wstring(CLS) + kProg, nullptr, L"압축 파일"));
        t(Put(root, wstring(CLS) + kProg + L"\\DefaultIcon", nullptr, Q(exe) + L",0"));
        t(Put(root, wstring(CLS) + kProg + L"\\shell\\open\\command", nullptr, Q(exe) + L" \"%1\""));
        t(Put(root, kCaps, L"ApplicationName", APP_NAME));
        t(Put(root, kCaps, L"ApplicationDescription", L"압축과 해제만 하는 가벼운 프로그램"));
        for (auto x : kExt) { t(Put(root, wstring(kCaps) + L"\\FileAssociations", x, kProg)); t(Put(root, wstring(CLS) + x + L"\\OpenWithProgids", kProg, L"")); }
        t(Put(root, L"Software\\RegisteredApplications", APP_NAME, kCaps));
    } else {
        for (auto x : kExt) {
            HKEY k; if (!RegOpenKeyExW(root, (wstring(CLS) + x + L"\\OpenWithProgids").c_str(), 0, KEY_WRITE, &k)) { RegDeleteValueW(k, kProg); RegCloseKey(k); }
        }
        HKEY k; if (!RegOpenKeyExW(root, L"Software\\RegisteredApplications", 0, KEY_WRITE, &k)) { RegDeleteValueW(k, APP_NAME); RegCloseKey(k); }
        t(Del(root, L"Software\\LandNoteZip")); t(Del(root, wstring(CLS) + kProg));
    }
    return bad;
}
}
