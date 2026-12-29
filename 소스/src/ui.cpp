// 창 하나로 된 화면. 압축 파일을 넣으면 풀기, 그 밖의 파일·폴더를 넣으면 압축하기로 바뀐다.
#include "ui.h"
#include "names.h"
#include "resource.h"
#include "shellreg.h"
#include "version.h"
#include <algorithm>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <thread>

namespace ln {
static const wchar_t kClass[] = L"LandNoteZip.Main";
static const wchar_t kCollect[] = L"LandNoteZip.Collecting";
enum { C_ADDFILE = 1000, C_ADDDIR, C_SWITCH, C_CLEAR, C_SETTINGS, C_LIST, C_HINT, C_PATHLBL, C_PATH, C_BROWSE, C_NEWDIR, C_CONFLBL, C_CONFLICT, C_OPENAFTER,
       C_FMTLBL, C_FORMAT, C_LVLLBL, C_LEVEL, C_PWLBL, C_PWBOX, C_PWSHOW, C_STATUS, C_BAR, C_LINK };
enum { M_ASKPW = WM_APP + 1, M_ASKCONFLICT, M_LISTED, M_DONE };
enum class Mode { Empty, Archive, Archives, Compress };

wstring ExePath() { static wstring p = [] { wstring s(32768, 0); s.resize(GetModuleFileNameW(nullptr, &s[0], (DWORD)s.size())); return s; }(); return p; }

static wstring Comma(u64 n) { wstring s = std::to_wstring(n); for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert(i, L","); return s; }
wstring SizeText(u64 n) {
    if (n < 1024) return Comma(n) + L"바이트";
    const wchar_t* u[] = {L"KB", L"MB", L"GB", L"TB"}; double d = (double)n / 1024; int i = 0;
    while (d >= 1024 && i < 3) { d /= 1024; i++; }
    wchar_t b[32]; swprintf(b, 32, d < 10 ? L"%.1f%ls" : L"%.0f%ls", d, u[i]); return b;
}
static wstring TimeText(const FILETIME& f) {
    if (!f.dwHighDateTime) return L"";
    SYSTEMTIME u, l; if (!FileTimeToSystemTime(&f, &u) || !SystemTimeToTzSpecificLocalTime(nullptr, &u, &l)) return L"";
    wchar_t b[32]; swprintf(b, 32, L"%04d-%02d-%02d %02d:%02d", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute); return b;
}
wstring Summary(const Report& r, bool ex) {
    wstring c = L"파일 " + Comma(r.files) + L"개" + (r.dirs ? L", 폴더 " + Comma(r.dirs) + L"개" : L"");
    wstring s;
    switch (r.outcome) {
    case Outcome::Ok: s = ex ? L"다 풀었습니다. " + c : L"압축했습니다. " + c; break;
    case Outcome::Partial: s = (ex ? L"일부만 풀었습니다. " : L"일부를 빼고 압축했습니다. ") + c + (r.failures.empty() ? L"" : L", 못 한 것 " + Comma(r.failures.size()) + L"개"); break;
    case Outcome::Failed: s = ex ? L"풀지 못했습니다." : L"압축하지 못했습니다."; break;
    case Outcome::Canceled: s = ex && r.files ? L"취소했습니다. 그 전에 푼 " + c + L"는 남아 있습니다." : L"취소했습니다."; break;
    }
    if (r.skipped) s += L", 건너뜀 " + Comma(r.skipped) + L"개";
    return s;
}

// ---------------------------------------------------------------- 설정 파일 (실행 파일 옆 '설정' 폴더)
static wstring IniPath() { return Join(Join(DirOf(ExePath()), L"설정"), L"LandNoteZip.ini"); }
static int IniGet(const wchar_t* k, int def) { return (int)GetPrivateProfileIntW(L"설정", k, def, IniPath().c_str()); }
static void IniSet(const wchar_t* k, int v) {
    if (IniGet(k, -1) == v) return;
    wstring p = IniPath(); CreateDirectoryW(DirOf(p).c_str(), nullptr);
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(h, "\xFF\xFE", 2, &w, nullptr); CloseHandle(h); }
    WritePrivateProfileStringW(L"설정", k, std::to_wstring(v).c_str(), p.c_str());
}

// ---------------------------------------------------------------- 대화 상자
struct PwArg { wstring archive, pw; bool wrong; };
static INT_PTR CALLBACK PwProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    PwArg* a = (PwArg*)GetWindowLongPtrW(h, DWLP_USER);
    if (m == WM_INITDIALOG) {
        a = (PwArg*)l; SetWindowLongPtrW(h, DWLP_USER, l);
        SetDlgItemTextW(h, IDC_TEXT, ((a->wrong ? L"암호가 맞지 않습니다. 다시 넣어 주세요.\n" : L"암호가 걸린 압축 파일입니다.\n") + NameOf(a->archive)).c_str());
        return TRUE;
    }
    if (m == WM_COMMAND) {
        if (LOWORD(w) == IDC_SHOWPW) { HWND e = GetDlgItem(h, IDC_PW); SendMessageW(e, EM_SETPASSWORDCHAR, IsDlgButtonChecked(h, IDC_SHOWPW) ? 0 : 0x25CF, 0); InvalidateRect(e, nullptr, TRUE); }
        if (LOWORD(w) == IDOK) { wchar_t b[1024]; GetDlgItemTextW(h, IDC_PW, b, 1024); a->pw = b; if (!a->pw.empty()) EndDialog(h, 1); return TRUE; }
        if (LOWORD(w) == IDCANCEL) { EndDialog(h, 0); return TRUE; }
    }
    return FALSE;
}
struct CfArg { wstring path; u64 os, ns; FILETIME ot, nt; bool all; Conflict result; };
static INT_PTR CALLBACK CfProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    CfArg* a = (CfArg*)GetWindowLongPtrW(h, DWLP_USER);
    if (m == WM_INITDIALOG) {
        a = (CfArg*)l; SetWindowLongPtrW(h, DWLP_USER, l);
        SetDlgItemTextW(h, IDC_TEXT, a->path.c_str());
        SetDlgItemTextW(h, IDC_OLD, (SizeText(a->os) + L"   " + TimeText(a->ot)).c_str());
        SetDlgItemTextW(h, IDC_NEW, (SizeText(a->ns) + L"   " + TimeText(a->nt)).c_str());
        return TRUE;
    }
    if (m == WM_COMMAND) {
        Conflict c;
        switch (LOWORD(w)) { case IDC_OVER: c = Conflict::Overwrite; break; case IDC_SKIP: c = Conflict::Skip; break; case IDC_BOTH: case IDOK: c = Conflict::Rename; break; case IDCANCEL: c = Conflict::Cancel; break; default: return FALSE; }
        a->result = c; a->all = IsDlgButtonChecked(h, IDC_ALL) != 0; EndDialog(h, 1); return TRUE;
    }
    return FALSE;
}
struct RsArg { wstring head, body; };
static INT_PTR CALLBACK RsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    RsArg* a = (RsArg*)GetWindowLongPtrW(h, DWLP_USER);
    if (m == WM_INITDIALOG) {
        a = (RsArg*)l; SetWindowLongPtrW(h, DWLP_USER, l);
        SetDlgItemTextW(h, IDC_TEXT, a->head.c_str());
        SendDlgItemMessageW(h, IDC_LISTTEXT, EM_SETLIMITTEXT, 0, 0); SetDlgItemTextW(h, IDC_LISTTEXT, a->body.c_str());
        SetFocus(GetDlgItem(h, IDOK)); return FALSE;
    }
    if (m == WM_COMMAND) {
        if (LOWORD(w) == IDC_COPY) {
            wstring t = a->head + L"\r\n" + a->body;
            if (OpenClipboard(h)) { EmptyClipboard(); HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * 2); if (g) { memcpy(GlobalLock(g), t.c_str(), (t.size() + 1) * 2); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); } CloseClipboard(); }
        }
        if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) { EndDialog(h, 0); return TRUE; }
    }
    return FALSE;
}
static INT_PTR CALLBACK SetProc(HWND h, UINT m, WPARAM w, LPARAM) {
    if (m == WM_INITDIALOG) {
        RegState a = MenuState(HKEY_CURRENT_USER, ExePath()), b = AssocState(HKEY_CURRENT_USER, ExePath());
        CheckDlgButton(h, IDC_MENU, a != RegState::Off); CheckDlgButton(h, IDC_ASSOC, b != RegState::Off);
        SetDlgItemTextW(h, IDC_NOTE, a == RegState::Moved || b == RegState::Moved ? L"지금은 다른 위치의 LandNoteZip으로 연결되어 있습니다. [적용]을 누르면 이 프로그램으로 바뀝니다."
                                                                                  : L"이 프로그램을 옮기거나 새 버전으로 바꾸면 여기서 [적용]을 한 번 더 눌러 주세요.");
        return TRUE;
    }
    if (m == WM_COMMAND) {
        if (LOWORD(w) == IDC_DEFAPPS) ShellExecuteW(h, L"open", L"ms-settings:defaultapps?registeredAppUser=LandNoteZip", nullptr, nullptr, SW_SHOWNORMAL);
        if (LOWORD(w) == IDOK) {
            bool mn = IsDlgButtonChecked(h, IDC_MENU) != 0, as = IsDlgButtonChecked(h, IDC_ASSOC) != 0;
            DWORD e = 0;
            if (mn || MenuState(HKEY_CURRENT_USER, ExePath()) != RegState::Off) e = SetMenu(HKEY_CURRENT_USER, ExePath(), mn);
            if (as || AssocState(HKEY_CURRENT_USER, ExePath()) != RegState::Off) { DWORD x = SetAssoc(HKEY_CURRENT_USER, ExePath(), as); if (!e) e = x; }
            SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
            if (e) MessageBoxW(h, (L"설정을 다 바꾸지 못했습니다: " + ErrorText(e)).c_str(), APP_TITLE, MB_ICONWARNING);
            EndDialog(h, 1); return TRUE;
        }
        if (LOWORD(w) == IDCANCEL) { EndDialog(h, 0); return TRUE; }
    }
    return FALSE;
}

// ---------------------------------------------------------------- 주 창
class MainWin : public Ui {
public:
    HWND hwnd = nullptr;
    HINSTANCE inst = nullptr;
    Start start;

    bool AskPassword(const wstring& archive, bool wrong, wstring& pw) override {
        PwArg a{archive, L"", wrong};
        if (!SendMessageW(hwnd, M_ASKPW, 0, (LPARAM)&a)) return false;
        pw = a.pw; return true;
    }
    Conflict AskConflict(const wstring& path, u64 os, const FILETIME& ot, u64 ns, const FILETIME& nt, bool& all) override {
        CfArg a{path, os, ns, ot, nt, false, Conflict::Cancel};
        SendMessageW(hwnd, M_ASKCONFLICT, 0, (LPARAM)&a);
        all = a.all; return a.result;
    }
    LRESULT Proc(UINT m, WPARAM w, LPARAM l);
    bool Create();
    void Begin();

private:
    Mode mode_ = Mode::Empty;
    std::vector<wstring> paths_;            // 압축 파일들 또는 압축할 것들
    std::vector<Entry> rows_;
    ArchiveInfo info_;
    wstring password_;                      // 목록을 열 때 받은 암호
    Progress prog_;
    std::thread worker_;
    bool busy_ = false, closing_ = false, autoClose_ = false, pathEdited_ = false, setting_ = false, extracting_ = false;
    std::vector<Report> reports_;
    std::vector<wstring> reportNames_;
    wstring listError_, openAfter_;
    bool listOk_ = false;
    std::atomic<unsigned> jobNo_{0};
    int dpi_ = 96;
    HFONT font_ = nullptr;
    wstring tipText_;

    HWND C(int id) { return GetDlgItem(hwnd, id); }
    int S(int v) { return MulDiv(v, dpi_, 96); }
    wstring Text(int id) { HWND h = C(id); int n = GetWindowTextLengthW(h); wstring s(n + 1, 0); s.resize(GetWindowTextW(h, &s[0], n + 1)); return s; }
    void Set(int id, const wstring& t) { SetWindowTextW(C(id), t.c_str()); }
    int Sel(int id) { return (int)SendMessageW(C(id), CB_GETCURSEL, 0, 0); }
    bool Chk(int id) { return SendMessageW(C(id), BM_GETCHECK, 0, 0) == BST_CHECKED; }
    void Font();
    void Layout();
    void Refresh();
    void FillList();
    void ActionLabel();
    void Drop(const std::vector<wstring>& in);
    void Load();
    void SetMode(Mode m, std::vector<wstring> p);
    void DefaultPath();
    void Browse();
    void Pick(bool folders);
    void Act();
    void RunExtract(Folder folder);
    void RunCompress();
    void Done();
    void Status(const wstring& s) { Set(C_STATUS, s); }
    void Busy(bool on);
    void ShowReports();
    void SaveOptions();
    void Join() { if (worker_.joinable()) worker_.join(); }
};

static HWND Mk(HWND p, HINSTANCE i, const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    return CreateWindowExW(ex, cls, text, WS_CHILD | style, 0, 0, 10, 10, p, (HMENU)(INT_PTR)id, i, nullptr);
}

bool MainWin::Create() {
    dpi_ = (int)GetDpiForWindow(hwnd);
#ifdef LNZ_TEST
    { wchar_t b[16]; if (GetEnvironmentVariableW(L"LNZ_DPI", b, 16)) dpi_ = _wtoi(b); }     // 고해상도 화면 모양 확인용
#endif
    HINSTANCE i = inst; HWND h = hwnd; const DWORD v = WS_VISIBLE, t = WS_VISIBLE | WS_TABSTOP;
    Mk(h, i, L"BUTTON", L"파일 추가(&F)...", t, C_ADDFILE);
    Mk(h, i, L"BUTTON", L"폴더 추가(&D)...", t, C_ADDDIR);
    Mk(h, i, L"BUTTON", L"이 파일을 압축하기(&Z)", WS_TABSTOP, C_SWITCH);
    Mk(h, i, L"BUTTON", L"비우기(&L)", t, C_CLEAR);
    Mk(h, i, L"BUTTON", L"탐색기 연결(&T)...", t, C_SETTINGS);
    HWND lv = Mk(h, i, WC_LISTVIEWW, L"", t | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, C_LIST, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    const wchar_t* cols[] = {L"이름", L"크기", L"수정한 날짜"};
    for (int c = 0; c < 3; c++) { LVCOLUMNW k{}; k.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT; k.fmt = c == 1 ? LVCFMT_RIGHT : LVCFMT_LEFT; k.cx = 100; k.pszText = (LPWSTR)cols[c]; ListView_InsertColumn(lv, c, &k); }
    Mk(h, i, L"STATIC", L"여기에 끌어다 놓으세요\n\n압축 파일을 놓으면 풀기\n그 밖의 파일·폴더를 놓으면 압축하기", v | SS_CENTER, C_HINT);
    Mk(h, i, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE, C_PATHLBL);
    HWND pe = Mk(h, i, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, C_PATH, WS_EX_CLIENTEDGE);
    SendMessageW(pe, EM_SETLIMITTEXT, 32000, 0);
    Mk(h, i, L"BUTTON", L"바꾸기(&B)...", WS_TABSTOP, C_BROWSE);
    Mk(h, i, L"BUTTON", L"흩어지지 않게 새 폴더에 모으기(&N)", WS_TABSTOP | BS_AUTOCHECKBOX, C_NEWDIR);
    Mk(h, i, L"STATIC", L"같은 이름이 있으면", SS_LEFT | SS_CENTERIMAGE, C_CONFLBL);
    HWND cf = Mk(h, i, WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, C_CONFLICT);
    for (auto s : {L"물어보기", L"덮어쓰기", L"건너뛰기", L"둘 다 두기"}) SendMessageW(cf, CB_ADDSTRING, 0, (LPARAM)s);
    Mk(h, i, L"BUTTON", L"끝나면 폴더 열기(&O)", WS_TABSTOP | BS_AUTOCHECKBOX, C_OPENAFTER);
    Mk(h, i, L"STATIC", L"형식", SS_LEFT | SS_CENTERIMAGE, C_FMTLBL);
    HWND fm = Mk(h, i, WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST, C_FORMAT);
    for (auto s : {L"ZIP (어디서나 열림)", L"7Z (더 작게)"}) SendMessageW(fm, CB_ADDSTRING, 0, (LPARAM)s);
    Mk(h, i, L"STATIC", L"압축 정도", SS_LEFT | SS_CENTERIMAGE, C_LVLLBL);
    HWND lv2 = Mk(h, i, WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST, C_LEVEL);
    for (auto s : {L"묶기만", L"빠르게", L"보통", L"최대"}) SendMessageW(lv2, CB_ADDSTRING, 0, (LPARAM)s);
    Mk(h, i, L"STATIC", L"암호", SS_LEFT | SS_CENTERIMAGE, C_PWLBL);
    HWND pw = Mk(h, i, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, C_PWBOX, WS_EX_CLIENTEDGE);
    SendMessageW(pw, EM_SETCUEBANNER, TRUE, (LPARAM)L"안 걸려면 비워 두세요");
    Mk(h, i, L"BUTTON", L"보이기", WS_TABSTOP | BS_AUTOCHECKBOX, C_PWSHOW);
    Mk(h, i, L"STATIC", L"", v | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX, C_STATUS);
    Mk(h, i, PROGRESS_CLASSW, L"", 0, C_BAR);
    SendMessageW(C(C_BAR), PBM_SETRANGE32, 0, 1000);
    Mk(h, i, L"BUTTON", L"풀기", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK);
    Mk(h, i, WC_LINK, L"<a href=\"" APP_URL L"\">랜드노트 " APP_URL L"</a>", t, C_LINK);
    SendMessageW(C(C_NEWDIR), BM_SETCHECK, IniGet(L"새폴더", 1) ? BST_CHECKED : 0, 0);
    SendMessageW(C(C_OPENAFTER), BM_SETCHECK, IniGet(L"폴더열기", 0) ? BST_CHECKED : 0, 0);
    auto clamp = [](int x, int n, int d) { return x >= 0 && x < n ? x : d; };
    SendMessageW(cf, CB_SETCURSEL, clamp(IniGet(L"같은이름", 0), 4, 0), 0);
    SendMessageW(fm, CB_SETCURSEL, clamp(IniGet(L"형식", 0), 2, 0), 0);
    SendMessageW(lv2, CB_SETCURSEL, clamp(IniGet(L"압축정도", 2), 4, 2), 0);
    DragAcceptFiles(hwnd, TRUE);
    Font(); Refresh();
    return true;
}

void MainWin::Font() {
    NONCLIENTMETRICSW n{}; n.cbSize = sizeof n;
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, n.cbSize, &n, 0, dpi_);
    if (font_) DeleteObject(font_);
    font_ = CreateFontIndirectW(&n.lfMessageFont);
    EnumChildWindows(hwnd, [](HWND c, LPARAM f) -> BOOL { SendMessageW(c, WM_SETFONT, f, TRUE); return TRUE; }, (LPARAM)font_);
}

void MainWin::Layout() {
    RECT r; GetClientRect(hwnd, &r);
    int W = r.right, H = r.bottom, m = S(12), g = S(6), bh = S(28), x = m, y = m;
    auto put = [&](int id, int px, int py, int w, int h) { SetWindowPos(C(id), nullptr, px, py, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS); };
    put(C_ADDFILE, x, y, S(104), bh); x += S(104) + g;
    put(C_ADDDIR, x, y, S(104), bh); x += S(104) + g;
    put(C_CLEAR, x, y, S(76), bh); x += S(76) + g;
    put(C_SWITCH, x, y, S(150), bh);
    put(C_SETTINGS, W - m - S(116), y, S(116), bh);
    y += bh + S(8);
    int foot = S(18), statusH = S(20), optH = mode_ == Mode::Empty ? 0 : S(74);
    int bottom = H - m - foot - S(8) - S(32) - S(10);           // 상태 줄 위
    int listH = bottom - optH - y;
    put(C_LIST, m, y, W - 2 * m, listH);
    put(C_HINT, m + S(20), y + listH / 2 - S(40), W - 2 * m - S(40), S(92));
    HWND lv = C(C_LIST); int cw = W - 2 * m - GetSystemMetricsForDpi(SM_CXVSCROLL, dpi_) - S(6);
    ListView_SetColumnWidth(lv, 1, S(90)); ListView_SetColumnWidth(lv, 2, S(130)); ListView_SetColumnWidth(lv, 0, std::max(S(120), cw - S(220)));
    y += listH + S(10); int ch = S(24);
    put(C_PATHLBL, m, y, S(76), ch); put(C_PATH, m + S(80), y, W - 2 * m - S(80) - S(94), ch); put(C_BROWSE, W - m - S(88), y - S(1), S(88), S(26));
    y += ch + S(10); x = m;
    put(C_NEWDIR, x, y, S(226), ch);
    put(C_CONFLBL, x + S(236), y, S(110), ch); put(C_CONFLICT, x + S(348), y, S(100), S(200)); put(C_OPENAFTER, x + S(462), y, S(150), ch);
    put(C_FMTLBL, x, y, S(34), ch); put(C_FORMAT, x + S(38), y, S(136), S(200));
    put(C_LVLLBL, x + S(188), y, S(58), ch); put(C_LEVEL, x + S(248), y, S(76), S(200));
    put(C_PWLBL, x + S(340), y, S(32), ch); put(C_PWBOX, x + S(374), y, S(150), ch); put(C_PWSHOW, x + S(532), y, S(70), ch);
    int sy = bottom + S(8), aw = S(130);
    put(IDOK, W - m - aw, sy, aw, S(34));
    put(C_STATUS, m, busy_ ? sy : sy + S(8), W - 2 * m - aw - S(12), statusH);
    put(C_BAR, m, sy + S(21), W - 2 * m - aw - S(12), S(11));
    put(C_LINK, m, H - m - foot + S(2), S(260), foot);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void MainWin::Refresh() {
    auto show = [&](std::initializer_list<int> ids, bool on) { for (int id : ids) ShowWindow(C(id), on ? SW_SHOW : SW_HIDE); };
    bool ex = mode_ == Mode::Archive || mode_ == Mode::Archives, co = mode_ == Mode::Compress;
    show({C_HINT}, mode_ == Mode::Empty);
    show({C_PATHLBL, C_PATH, C_BROWSE}, ex || co);
    show({C_NEWDIR, C_CONFLBL, C_CONFLICT, C_OPENAFTER}, ex);
    show({C_FMTLBL, C_FORMAT, C_LVLLBL, C_LEVEL, C_PWLBL, C_PWBOX, C_PWSHOW}, co);
    show({C_SWITCH}, ex); show({IDOK}, ex || co || busy_); show({C_BAR}, busy_);
    Set(C_PATHLBL, ex ? L"푸는 곳" : L"저장할 파일");
    for (int id : {C_ADDFILE, C_ADDDIR, C_CLEAR, C_SWITCH, C_SETTINGS, C_PATH, C_BROWSE, C_NEWDIR, C_CONFLICT, C_OPENAFTER, C_FORMAT, C_LEVEL, C_PWBOX, C_PWSHOW})
        EnableWindow(C(id), !busy_);
    if (!busy_) EnableWindow(C(C_CLEAR), mode_ != Mode::Empty);
    ActionLabel(); Layout();
}

void MainWin::ActionLabel() {
    wstring t;
    int sel = ListView_GetSelectedCount(C(C_LIST));
    if (busy_) t = L"취소";
    else if (mode_ == Mode::Compress) t = L"압축하기";
    else if (mode_ == Mode::Archive && sel > 0 && !info_.stream && sel < (int)rows_.size()) t = L"고른 " + std::to_wstring(sel) + L"개만 풀기";
    else t = L"모두 풀기";
    if (Text(IDOK) != t) Set(IDOK, t);
}

void MainWin::FillList() {
    HWND lv = C(C_LIST);
    ListView_SetItemState(lv, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemCountEx(lv, (int)rows_.size(), 0);
    InvalidateRect(lv, nullptr, TRUE);
}

static Entry DiskEntry(const wstring& p) {
    Entry e; e.path = p; WIN32_FILE_ATTRIBUTE_DATA d{};
    if (GetFileAttributesExW(LongPath(p).c_str(), GetFileExInfoStandard, &d)) { e.dir = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0; e.size = ((u64)d.nFileSizeHigh << 32) | d.nFileSizeLow; e.mtime = d.ftLastWriteTime; }
    return e;
}

void MainWin::SetMode(Mode m, std::vector<wstring> p) {
    mode_ = m; paths_ = std::move(p); rows_.clear(); info_ = ArchiveInfo(); password_.clear(); pathEdited_ = false; Status(L"");
    if (m != Mode::Archive) for (auto& x : paths_) rows_.push_back(DiskEntry(x));
    FillList(); DefaultPath(); Refresh();
    if (m == Mode::Archive) Load();
    else if (m == Mode::Archives) Status(L"압축 파일 " + std::to_wstring(paths_.size()) + L"개를 차례로 풉니다");
}

void MainWin::DefaultPath() {
    if (pathEdited_ || paths_.empty()) return;
    setting_ = true;
    if (mode_ == Mode::Compress) {
        wstring dir = DirOf(paths_[0]), name = NameOf(paths_[0]);
        if (paths_.size() > 1) { name = NameOf(dir); if (name.empty()) name = L"압축"; }
        else if (name.empty()) { name = wstring(1, paths_[0][0]) + L" 드라이브"; dir = L""; }
        else if (!DiskEntry(paths_[0]).dir) { size_t d = name.find_last_of(L'.'); if (d != wstring::npos && d > 0) name.resize(d); }
        Set(C_PATH, ln::Join(dir, name + (Sel(C_FORMAT) == 1 ? L".7z" : L".zip")));
    } else Set(C_PATH, DirOf(paths_[0]));
    SendMessageW(C(C_PATH), EM_SETSEL, 0, 0);
    setting_ = false;
}

void MainWin::Drop(const std::vector<wstring>& in) {
    if (busy_ || in.empty()) return;
    std::vector<wstring> p; bool allArc = true;
    for (auto& s : in) {
        wstring f = FullPath(s); DWORD a = Attr(f);
        if (a == INVALID_FILE_ATTRIBUTES) { Status(L"찾을 수 없습니다: " + f); continue; }
        if ((a & FILE_ATTRIBUTE_DIRECTORY) || !IsArchiveName(f)) allArc = false;
        p.push_back(f);
    }
    if (p.empty()) return;
    auto addTo = [](std::vector<wstring>& v, const wstring& s) { for (auto& x : v) if (Lower(x) == Lower(s)) return; v.push_back(s); };
    if (mode_ == Mode::Compress || !allArc) {
        std::vector<wstring> v; bool keep = mode_ == Mode::Compress; bool ed = pathEdited_; wstring old = Text(C_PATH);
        if (keep) v = paths_;
        for (auto& s : p) addTo(v, s);
        SetMode(Mode::Compress, v);
        if (keep && ed) { setting_ = true; Set(C_PATH, old); setting_ = false; pathEdited_ = true; }
        return;
    }
    std::vector<wstring> v;
    if (mode_ == Mode::Archive || mode_ == Mode::Archives) v = paths_;
    if (p.size() == 1 && mode_ == Mode::Archive) v.clear();     // 하나씩 놓으면 바꿔 연다
    for (auto& s : p) addTo(v, FirstVolume(s));
    SetMode(v.size() == 1 ? Mode::Archive : Mode::Archives, v);
}

void MainWin::Busy(bool on) {
    busy_ = on;
    if (on) { prog_.Reset(); SendMessageW(C(C_BAR), PBM_SETPOS, 0, 0); SetTimer(hwnd, 1, 100, nullptr); } else KillTimer(hwnd, 1);
    Refresh();
}

void MainWin::Load() {
    Busy(true); Status(L"여는 중...");
    Join();
    wstring path = paths_[0];
    worker_ = std::thread([this, path] {
        listError_.clear();
        listOk_ = ListArchive(path, password_, prog_, *this, info_, listError_);
        PostMessageW(hwnd, M_LISTED, 0, 0);
    });
}

void MainWin::SaveOptions() {
    IniSet(L"새폴더", Chk(C_NEWDIR)); IniSet(L"폴더열기", Chk(C_OPENAFTER)); IniSet(L"같은이름", Sel(C_CONFLICT)); IniSet(L"형식", Sel(C_FORMAT)); IniSet(L"압축정도", Sel(C_LEVEL));
}

void MainWin::RunExtract(Folder folder) {
    ExtractOptions base; base.dest = Text(C_PATH); base.folder = folder; base.password = password_;
    if (base.dest.empty()) { Status(L"푸는 곳을 정해 주세요"); return; }
    const Conflict cf[] = {Conflict::Ask, Conflict::Overwrite, Conflict::Skip, Conflict::Rename};
    base.conflict = cf[std::max(0, Sel(C_CONFLICT))];
    if (mode_ == Mode::Archive && !info_.stream) {
        HWND lv = C(C_LIST); int sel = ListView_GetSelectedCount(lv);
        if (sel > 0 && sel < (int)rows_.size()) {
            std::vector<char> on(rows_.size(), 0);
            for (int i = -1; (i = ListView_GetNextItem(lv, i, LVNI_SELECTED)) >= 0;) {
                on[i] = 1;
                if (rows_[i].dir) { wstring pre = rows_[i].path; if (pre.back() != L'\\') pre += L'\\'; for (size_t k = 0; k < rows_.size(); k++) if (rows_[k].path.compare(0, pre.size(), pre) == 0) on[k] = 1; }
            }
            for (size_t i = 0; i < on.size(); i++) if (on[i]) base.only.push_back((unsigned)i);
        }
    }
    extracting_ = true; reports_.clear(); reportNames_ = paths_; jobNo_ = 0;
    openAfter_ = Chk(C_OPENAFTER) ? L"1" : L"";
    Busy(true); Join();
    auto list = paths_;
    worker_ = std::thread([this, base, list] {
        for (size_t i = 0; i < list.size() && !prog_.cancel; i++) {
            jobNo_ = (unsigned)i; ExtractOptions o = base; o.archive = list[i];
            reports_.push_back(Extract(o, prog_, *this));
        }
        PostMessageW(hwnd, M_DONE, 0, 0);
    });
}

void MainWin::RunCompress() {
    CompressOptions o; o.inputs = paths_; o.output = Text(C_PATH);
    if (o.output.empty()) { Status(L"저장할 파일 이름을 정해 주세요"); return; }
    if (o.output.find(L'\\') == wstring::npos && !paths_.empty()) o.output = ln::Join(DirOf(paths_[0]), o.output);
    const int lv[] = {0, 1, 5, 9};
    o.level = lv[std::max(0, Sel(C_LEVEL))]; o.format = Sel(C_FORMAT) == 1 ? L"7z" : L"zip"; o.password = Text(C_PWBOX);
    const wchar_t* ext = o.format == L"zip" ? L".zip" : L".7z";
    if (!EndsWithI(o.output, ext)) { o.output += ext; setting_ = true; Set(C_PATH, o.output); setting_ = false; }
    if (o.format == L"zip" && !ZipPasswordOk(o.password)) {
        MessageBoxW(hwnd, L"ZIP 암호에는 영문·숫자·기호만 쓸 수 있습니다.\n한글 암호를 쓰려면 형식을 7Z로 바꿔 주세요.", APP_TITLE, MB_ICONINFORMATION); return;
    }
    if (Attr(FullPath(o.output)) != INVALID_FILE_ATTRIBUTES) {
        if (MessageBoxW(hwnd, (L"같은 이름의 파일이 이미 있습니다. 새로 만든 파일로 바꿀까요?\n\n" + o.output).c_str(), APP_TITLE, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        o.overwrite = true;
    }
    extracting_ = false; reports_.clear(); reportNames_ = {o.output}; jobNo_ = 0; openAfter_.clear();
    Busy(true); Join();
    worker_ = std::thread([this, o] { reports_.push_back(Compress(o, prog_, *this)); PostMessageW(hwnd, M_DONE, 0, 0); });
}

void MainWin::Act() {
    if (busy_) { prog_.cancel = true; Status(L"멈추는 중..."); EnableWindow(C(IDOK), FALSE); return; }
    SaveOptions();
    if (mode_ == Mode::Compress) RunCompress();
    else if (mode_ != Mode::Empty) RunExtract(Chk(C_NEWDIR) ? Folder::Auto : Folder::None);
}

void MainWin::ShowReports() {
    RsArg a; unsigned bad = 0; bool lines = false;
    for (size_t i = 0; i < reports_.size(); i++) {
        auto& r = reports_[i];
        if (r.outcome == Outcome::Ok && r.notices.empty()) continue;
        if (r.outcome != Outcome::Ok) bad++;
        if (reports_.size() > 1) a.body += L"[" + NameOf(reportNames_[i]) + L"] " + Summary(r, extracting_) + L"\r\n";
        if (!r.message.empty()) a.body += r.message + L"\r\n";
        for (auto& f : r.failures) a.body += L"✕ " + f.first + L"\r\n    " + f.second + L"\r\n";
        for (auto& f : r.notices) a.body += L"· " + f.first + L"\r\n    " + f.second + L"\r\n";
        a.body += L"\r\n"; lines = true;
    }
    if (!lines) return;
    a.head = reports_.size() == 1 ? Summary(reports_[0], extracting_) : bad ? L"압축 파일 " + std::to_wstring(reports_.size()) + L"개 가운데 " + std::to_wstring(bad) + L"개에 문제가 있습니다." : L"다 풀었습니다. 알려 드릴 것이 있습니다.";
    DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_RESULT), hwnd, RsProc, (LPARAM)&a);
}

void MainWin::Done() {
    Join(); EnableWindow(C(IDOK), TRUE); Busy(false);
    if (closing_) { DestroyWindow(hwnd); return; }
    bool allOk = !reports_.empty(), notes = false, canceled = prog_.cancel; unsigned ok = 0;
    for (auto& r : reports_) { if (r.outcome == Outcome::Ok) ok++; else allOk = false; notes |= !r.notices.empty(); }
    wstring s = reports_.empty() ? L"취소했습니다." : reports_.size() == 1 ? Summary(reports_[0], extracting_) : L"압축 파일 " + std::to_wstring(reportNames_.size()) + L"개 가운데 " + std::to_wstring(ok) + L"개를 다 풀었습니다.";
    if (allOk && !extracting_) { WIN32_FILE_ATTRIBUTE_DATA d{}; if (GetFileAttributesExW(LongPath(reports_[0].outPath).c_str(), GetFileExInfoStandard, &d)) s += L" (" + SizeText(((u64)d.nFileSizeHigh << 32) | d.nFileSizeLow) + L")"; }
    Status(s);
    if (!canceled && (!allOk || notes)) ShowReports();
    if (allOk && extracting_ && !openAfter_.empty()) ShellExecuteW(hwnd, L"open", reports_.back().outPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (allOk && autoClose_) DestroyWindow(hwnd);
    autoClose_ = false;
}

void MainWin::Pick(bool folders) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&d))) return;
    DWORD f = 0; d->GetOptions(&f); d->SetOptions(f | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | (folders ? FOS_PICKFOLDERS : 0));
    d->SetTitle(folders ? L"압축할 폴더 고르기" : L"풀 압축 파일 또는 압축할 파일 고르기");
    std::vector<wstring> v; IShellItemArray* a = nullptr;
    if (SUCCEEDED(d->Show(hwnd)) && SUCCEEDED(d->GetResults(&a))) {
        DWORD n = 0; a->GetCount(&n);
        for (DWORD i = 0; i < n; i++) { IShellItem* it; if (FAILED(a->GetItemAt(i, &it))) continue; PWSTR s; if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s))) { v.push_back(s); CoTaskMemFree(s); } it->Release(); }
        a->Release();
    }
    d->Release(); Drop(v);
}

void MainWin::Browse() {
    bool co = mode_ == Mode::Compress; IFileDialog* d = nullptr;
    if (FAILED(CoCreateInstance(co ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, co ? IID_IFileSaveDialog : IID_IFileOpenDialog, (void**)&d))) return;
    DWORD f = 0; d->GetOptions(&f);
    wstring cur = FullPath(Text(C_PATH)), dir = co ? DirOf(cur) : cur;
    IShellItem* it = nullptr; if (SUCCEEDED(SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_IShellItem, (void**)&it))) { d->SetFolder(it); it->Release(); }
    if (co) {
        COMDLG_FILTERSPEC z{L"ZIP 파일", L"*.zip"}, s{L"7Z 파일", L"*.7z"}; bool sv = Sel(C_FORMAT) == 1;
        d->SetOptions((f | FOS_FORCEFILESYSTEM) & ~FOS_OVERWRITEPROMPT); d->SetFileTypes(1, sv ? &s : &z); d->SetDefaultExtension(sv ? L"7z" : L"zip"); d->SetFileName(NameOf(cur).c_str()); d->SetTitle(L"저장할 압축 파일");
    } else { d->SetOptions(f | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM); d->SetTitle(L"풀 곳 고르기"); }
    if (SUCCEEDED(d->Show(hwnd)) && SUCCEEDED(d->GetResult(&it))) { PWSTR s; if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s))) { Set(C_PATH, s); pathEdited_ = true; CoTaskMemFree(s); } it->Release(); }
    d->Release();
}

// 시작할 때 받은 일
void MainWin::Begin() {
    if (start.kind == Start::Add) { SetMode(Mode::Compress, {}); std::vector<wstring> p = start.paths; mode_ = Mode::Compress; Drop(p); SetPropW(hwnd, kCollect, (HANDLE)1); SetTimer(hwnd, 2, 2000, nullptr); return; }
    if (start.paths.empty()) return;
    if (start.kind == Start::Here || start.kind == Start::NewFolder) {
        std::vector<wstring> p; for (auto& s : start.paths) p.push_back(FirstVolume(FullPath(s)));
        mode_ = Mode::Archives; paths_ = p; for (auto& x : p) rows_.push_back(DiskEntry(x));
        FillList(); DefaultPath(); autoClose_ = true;
        RunExtract(start.kind == Start::NewFolder ? Folder::Always : Folder::None);
        return;
    }
    Drop(start.paths);
}

LRESULT MainWin::Proc(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: return Create() ? 0 : -1;
    case WM_SIZE: if (w != SIZE_MINIMIZED) Layout(); return 0;
    case WM_GETMINMAXINFO: { MINMAXINFO* i = (MINMAXINFO*)l; int d = hwnd ? dpi_ : 96; i->ptMinTrackSize = {MulDiv(660, d, 96), MulDiv(440, d, 96)}; return 0; }
    case WM_DPICHANGED: { dpi_ = HIWORD(w); RECT* r = (RECT*)l; Font(); SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); Layout(); return 0; }
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)w, TRANSPARENT);
        if ((HWND)l == C(C_HINT)) { SetTextColor((HDC)w, RGB(90, 90, 90)); return (LRESULT)GetSysColorBrush(COLOR_WINDOW); }
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_DROPFILES: {
        HDROP d = (HDROP)w; std::vector<wstring> v;
        for (UINT i = 0, n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0); i < n; i++) { UINT c = DragQueryFileW(d, i, nullptr, 0); wstring s(c + 1, 0); s.resize(DragQueryFileW(d, i, &s[0], c + 1)); v.push_back(s); }
        DragFinish(d); SetForegroundWindow(hwnd); Drop(v); return 0; }
    case WM_COPYDATA: {
        COPYDATASTRUCT* c = (COPYDATASTRUCT*)l;
        if (c->dwData != 0x4C4E5A || !GetPropW(hwnd, kCollect) || busy_ || c->cbData < 2 || c->cbData % 2) return FALSE;
        wstring s((const wchar_t*)c->lpData, c->cbData / 2); SetTimer(hwnd, 2, 2000, nullptr); Drop({s}); return TRUE; }
    case WM_TIMER:
        if (w == 2) { KillTimer(hwnd, 2); RemovePropW(hwnd, kCollect); }
        if (w == 1 && busy_ && !prog_.cancel) {
            u64 t = prog_.total, d = prog_.done; int pos = t ? (int)(d >= t ? 1000 : (double)d * 1000 / (double)t) : 0;
            SendMessageW(C(C_BAR), PBM_SETPOS, pos, 0);
            wstring n = prog_.Name();
            if (!n.empty()) Status((t ? std::to_wstring(pos / 10) + L"%  " : L"") + (reportNames_.size() > 1 && extracting_ ? L"[" + std::to_wstring(jobNo_ + 1) + L"/" + std::to_wstring(reportNames_.size()) + L"] " : L"") + n);
        }
        return 0;
    case M_ASKPW: return DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_PASSWORD), hwnd, PwProc, l);
    case M_ASKCONFLICT: return DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_CONFLICT), hwnd, CfProc, l);
    case M_LISTED: {
        Join(); EnableWindow(C(IDOK), TRUE);
        if (closing_) { DestroyWindow(hwnd); return 0; }
        wstring err = listError_;
        if (listOk_) { rows_ = info_.items; unsigned f = 0, d = 0; u64 b = 0; for (auto& e : rows_) { if (e.dir) d++; else { f++; b += e.size; } }
            FillList(); Busy(false);
            Status(info_.stream ? L"풀면 안에 묶인 파일이 모두 나옵니다" : L"파일 " + Comma(f) + L"개" + (d ? L", 폴더 " + Comma(d) + L"개" : L"") + L", " + SizeText(b) + (info_.encrypted ? L" · 암호 있음" : L"") + (err.empty() ? L"" : L" · " + err)); }
        else { Busy(false); wstring n = NameOf(paths_[0]); SetMode(Mode::Empty, {}); Status(n + L": " + err); }
        return 0; }
    case M_DONE: Done(); return 0;
    case WM_NOTIFY: {
        NMHDR* n = (NMHDR*)l;
        if (n->idFrom == C_LINK && (n->code == NM_CLICK || n->code == NM_RETURN)) ShellExecuteW(hwnd, L"open", APP_URL, nullptr, nullptr, SW_SHOWNORMAL);
        if (n->idFrom != C_LIST) break;
        if (n->code == LVN_GETDISPINFOW) {
            NMLVDISPINFOW* d = (NMLVDISPINFOW*)l; size_t i = (size_t)d->item.iItem;
            if (!(d->item.mask & LVIF_TEXT) || i >= rows_.size()) return 0;
            const Entry& e = rows_[i];
            tipText_ = d->item.iSubItem == 0 ? e.path + (e.encrypted ? L" *" : L"") : d->item.iSubItem == 1 ? (e.dir ? L"폴더" : SizeText(e.size)) : TimeText(e.mtime);
            lstrcpynW(d->item.pszText, tipText_.c_str(), d->item.cchTextMax); return 0;
        }
        if (n->code == LVN_ITEMCHANGED || n->code == LVN_ODSTATECHANGED) ActionLabel();
        if (n->code == LVN_KEYDOWN) {
            WORD k = ((NMLVKEYDOWN*)l)->wVKey;
            if (k == 'A' && GetKeyState(VK_CONTROL) < 0) ListView_SetItemState(C(C_LIST), -1, LVIS_SELECTED, LVIS_SELECTED);
            if (k == VK_DELETE && !busy_ && (mode_ == Mode::Compress || mode_ == Mode::Archives)) {
                std::vector<wstring> v; for (size_t i = 0; i < paths_.size(); i++) if (!ListView_GetItemState(C(C_LIST), (int)i, LVIS_SELECTED)) v.push_back(paths_[i]);
                if (v.size() != paths_.size()) SetMode(v.empty() ? Mode::Empty : mode_ == Mode::Archives && v.size() == 1 ? Mode::Archive : mode_, v);
            }
        }
        return 0; }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDOK: if (IsWindowVisible(C(IDOK)) && IsWindowEnabled(C(IDOK))) Act(); return 0;
        case IDCANCEL: if (busy_) Act(); return 0;
        case C_ADDFILE: Pick(false); return 0;
        case C_ADDDIR: Pick(true); return 0;
        case C_CLEAR: SetMode(Mode::Empty, {}); return 0;
        case C_SWITCH: { auto p = paths_; SetMode(Mode::Compress, p); return 0; }
        case C_SETTINGS: DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_SETTINGS), hwnd, SetProc, 0); return 0;
        case C_BROWSE: Browse(); return 0;
        case C_PATH: if (HIWORD(w) == EN_CHANGE && !setting_) pathEdited_ = true; return 0;
        case C_FORMAT: if (HIWORD(w) == CBN_SELCHANGE) {
                if (pathEdited_) { wstring p = Text(C_PATH); const wchar_t *a = Sel(C_FORMAT) == 1 ? L".zip" : L".7z", *b = Sel(C_FORMAT) == 1 ? L".7z" : L".zip"; if (EndsWithI(p, a)) { p.resize(p.size() - wcslen(a)); Set(C_PATH, p + b); } }
                else DefaultPath(); }
            return 0;
        case C_PWSHOW: SendMessageW(C(C_PWBOX), EM_SETPASSWORDCHAR, Chk(C_PWSHOW) ? 0 : 0x25CF, 0); InvalidateRect(C(C_PWBOX), nullptr, TRUE); return 0;
        }
        break;
    case WM_CLOSE:
        if (busy_) {
            if (!closing_ && MessageBoxW(hwnd, L"아직 작업 중입니다. 멈추고 닫을까요?", APP_TITLE, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
            if (busy_) { closing_ = true; prog_.cancel = true; return 0; }
        }
        DestroyWindow(hwnd); return 0;
    case WM_DESTROY: prog_.cancel = true; RemovePropW(hwnd, kCollect); if (font_) DeleteObject(font_); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, m, w, l);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    MainWin* t = (MainWin*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_NCCREATE) { t = (MainWin*)((CREATESTRUCTW*)l)->lpCreateParams; t->hwnd = h; SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)t); }
    return t ? t->Proc(m, w, l) : DefWindowProcW(h, m, w, l);
}

// 탐색기에서 여러 개를 골라 '압축하기'를 누르면 파일마다 한 번씩 실행된다. 먼저 뜬 창으로 모은다.
static bool SendToFirst(const Start& s, HANDLE mutex) {
    if (WaitForSingleObject(mutex, 0) != WAIT_TIMEOUT) return false;
    for (int i = 0; i < 60; i++) {
        HWND w = nullptr;
        while ((w = FindWindowExW(nullptr, w, kClass, nullptr)) != nullptr) {
            if (!GetPropW(w, kCollect)) continue;
            bool ok = true;
            for (auto& p : s.paths) { wstring f = FullPath(p); COPYDATASTRUCT c{0x4C4E5A, (DWORD)f.size() * 2, (void*)f.data()}; DWORD_PTR r = 0; ok = ok && SendMessageTimeoutW(w, WM_COPYDATA, 0, (LPARAM)&c, SMTO_BLOCK, 5000, &r) && r; }
            if (ok) return true;
        }
        if (WaitForSingleObject(mutex, 50) != WAIT_TIMEOUT) return false;
    }
    return false;
}

int RunWindow(HINSTANCE inst, const Start& start) {
    HANDLE mutex = nullptr; bool owns = false;
    if (start.kind == Start::Add) { mutex = CreateMutexW(nullptr, FALSE, L"Local\\LandNoteZip.Add"); if (mutex) { if (SendToFirst(start, mutex)) { CloseHandle(mutex); return 0; } owns = true; } }
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_LINK_CLASS}; InitCommonControlsEx(&ic);
    WNDCLASSEXW wc{}; wc.cbSize = sizeof wc; wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.lpszClassName = kClass; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP)); wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&wc);
    MainWin win; win.inst = inst; win.start = start;
    POINT pt; GetCursorPos(&pt); UINT dpi = GetDpiForSystem();
    HWND h = CreateWindowExW(WS_EX_CONTROLPARENT, kClass, APP_TITLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(680, dpi, 96), MulDiv(520, dpi, 96), nullptr, nullptr, inst, &win);
    if (!h) return 1;
    ShowWindow(h, SW_SHOWNORMAL); UpdateWindow(h);
    win.Begin();
    MSG m; 
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (owns && !GetPropW(h, kCollect)) { ReleaseMutex(mutex); owns = false; }
        if (!IsDialogMessageW(h, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    if (owns) ReleaseMutex(mutex);
    if (mutex) CloseHandle(mutex);
    return 0;
}
}
