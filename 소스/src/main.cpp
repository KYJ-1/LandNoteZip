// 시작점. 창 없이 쓰는 명령줄(시험·자동화용)도 여기서 처리한다.
#include "engine.h"
#include "names.h"
#include "shellreg.h"
#include "ui.h"
#include "version.h"
#include <shellapi.h>
#include <objbase.h>
#include <cstdio>

using namespace ln;

struct QuietUi : Ui {
    bool AskPassword(const wstring&, bool, wstring&) override { return false; }
    Conflict AskConflict(const wstring&, u64, const FILETIME&, u64, const FILETIME&, bool&) override { return Conflict::Skip; }
};

static std::string U8(const wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0); WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &r[0], n, nullptr, nullptr); return r;
}
static void Save(const wstring& path, const wstring& text) {
    if (path.empty()) return;
    HANDLE h = CreateFileW(LongPath(FullPath(path)).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string s = U8(text); DWORD w; WriteFile(h, s.data(), (DWORD)s.size(), &w, nullptr); CloseHandle(h);
}
static int Finish(const Report& r, bool extract, const wstring& log) {
    static const wchar_t* const n[] = {L"ok", L"partial", L"failed", L"canceled"};
    wstring t = wstring(L"outcome\t") + n[(int)r.outcome] + L"\nsummary\t" + Summary(r, extract) + L"\nmessage\t" + r.message + L"\nout\t" + r.outPath +
        L"\nfiles\t" + std::to_wstring(r.files) + L"\ndirs\t" + std::to_wstring(r.dirs) + L"\nskipped\t" + std::to_wstring(r.skipped) + L"\nretries\t" + std::to_wstring(r.retries) + L"\n";
    for (auto& f : r.failures) t += L"fail\t" + f.first + L"\t" + f.second + L"\n";
    for (auto& f : r.notices) t += L"note\t" + f.first + L"\t" + f.second + L"\n";
    Save(log, t);
    return (int)r.outcome;
}

#ifdef LNZ_TEST
// 진짜 레지스트리 대신 파일로 된 하이브에 등록·해제해 본다.
static int RegTest(const wstring& hive, const wstring& log) {
    HKEY r; if (DWORD e = RegLoadAppKeyW(hive.c_str(), &r, KEY_ALL_ACCESS, 0, 0)) { Save(log, L"load " + std::to_wstring(e)); return 1; }
    wstring exe = L"D:\\도구\\LandNoteZip_v1.0.0.exe", t;
    auto st = [&] { t += std::to_wstring((int)MenuState(r, exe)) + std::to_wstring((int)AssocState(r, exe)) + L" "; };
    st(); SetMenu(r, exe, true); SetAssoc(r, exe, true); st();
    t += std::to_wstring((int)MenuState(r, L"D:\\새 위치\\a.exe")) + L" ";
    HKEY k; RegCreateKeyExW(r, L"Software\\Classes\\.zip\\OpenWithProgids", 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr); RegSetValueExW(k, L"Other.App", 0, REG_SZ, (const BYTE*)L"", 2); RegCloseKey(k);
    DWORD a = SetMenu(r, exe, false), b = SetAssoc(r, exe, false); st();
    t += std::to_wstring(a) + std::to_wstring(b) + L" ";
    // 남은 값: 다른 프로그램 것은 그대로, 우리 것은 없어야 한다
    std::function<void(HKEY, const wstring&)> walk = [&](HKEY h, const wstring& p) {
        wchar_t n[256]; DWORD c;
        for (DWORD i = 0; c = 256, !RegEnumValueW(h, i, n, &c, nullptr, nullptr, nullptr, nullptr); i++) t += L"\n" + p + L" = " + n;
        for (DWORD i = 0; c = 256, !RegEnumKeyExW(h, i, n, &c, nullptr, nullptr, nullptr, nullptr); i++) {
            wstring q = p + L"\\" + n; if (q.find(L"LandNoteZip") != wstring::npos) t += L"\n남음 " + q;
            HKEY s; if (!RegOpenKeyExW(h, n, 0, KEY_READ, &s)) { walk(s, q); RegCloseKey(s); } }
    };
    walk(r, L""); RegCloseKey(r); Save(log, t); return 0;
}
#endif

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetErrorMode(SEM_FAILCRITICALERRORS);
    SetDllDirectoryW(L"");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<wstring> pos; wstring cmd, log; ExtractOptions x; CompressOptions c; bool quiet = false;
    x.conflict = Conflict::Skip;
    for (int i = 1; i < argc; i++) {
        wstring a = argv[i]; auto next = [&] { return i + 1 < argc ? wstring(argv[++i]) : wstring(); };
        if (a.empty() || a[0] != L'/') { pos.push_back(a); continue; }
        wstring k = Lower(a);
        if (k == L"/quiet") quiet = true;
        else if (k == L"/log") log = next();
        else if (k == L"/to") x.dest = next();
        else if (k == L"/password") x.password = c.password = next();
        else if (k == L"/format") c.format = Lower(next());
        else if (k == L"/level") c.level = _wtoi(next().c_str());
        else if (k == L"/newfolder") { wstring v = next(); x.folder = v == L"none" ? Folder::None : v == L"always" ? Folder::Always : Folder::Auto; }
        else if (k == L"/conflict") { wstring v = next(); x.conflict = v == L"overwrite" ? Conflict::Overwrite : v == L"rename" ? Conflict::Rename : Conflict::Skip; c.overwrite = v == L"overwrite"; }
        else cmd = k;
    }
    LocalFree(argv);
    if (quiet) {
        QuietUi ui; Progress p;
#ifdef LNZ_TEST
        wchar_t ms[16]; if (GetEnvironmentVariableW(L"LNZ_CANCEL_MS", ms, 16)) { static DWORD t; t = _wtoi(ms); static Progress* pp; pp = &p;
            CloseHandle(CreateThread(nullptr, 0, [](void*) -> DWORD { Sleep(t); pp->cancel = true; return 0; }, nullptr, 0, nullptr)); }
        if (cmd == L"/regtest" && pos.size()) return RegTest(pos[0], log);
#endif
        if (cmd == L"/extract" && pos.size() == 1 && !x.dest.empty()) { x.archive = pos[0]; return Finish(Extract(x, p, ui), true, log); }
        if (cmd == L"/compress" && pos.size() >= 2) { c.output = pos[0]; c.inputs.assign(pos.begin() + 1, pos.end()); return Finish(Compress(c, p, ui), false, log); }
        if (cmd == L"/list" && pos.size() == 1) {
            ArchiveInfo info; wstring err, pw = x.password;
            bool ok = ListArchive(pos[0], pw, p, ui, info, err);
            wstring t = wstring(L"outcome\t") + (ok ? L"ok" : L"failed") + L"\nmessage\t" + err + L"\nformat\t" + info.format + L"\n";
            for (auto& e : info.items) t += (e.dir ? L"dir\t" : L"file\t") + e.path + L"\t" + std::to_wstring(e.size) + L"\n";
            Save(log, t); return ok ? 0 : 2;
        }
        return 5;
    }
    Start s; s.paths = pos;
    if (cmd == L"/here") s.kind = Start::Here;
    else if (cmd == L"/folder") s.kind = Start::NewFolder;
    else if (cmd == L"/add") s.kind = Start::Add;
    int r = RunWindow(inst, s);
    CoUninitialize();
    return r;
}
