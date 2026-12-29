#include "sys.h"
#include <shlwapi.h>
#include <cstdlib>
#include <cstring>

namespace ln {

#ifdef LNZ_TEST
DWORD Fault(const char* op) {
    struct F { std::string op; DWORD err; int left; };
    static std::vector<F> list = [] {
        std::vector<F> v; char buf[512];
        DWORD n = GetEnvironmentVariableA("LNZ_FAULT", buf, sizeof buf);
        if (!n || n >= sizeof buf) return v;
        for (char* t = strtok(buf, ","); t; t = strtok(nullptr, ",")) {
            char name[32]; int e, c;
            if (sscanf(t, "%31[^:]:%d:%d", name, &e, &c) == 3) v.push_back({name, (DWORD)e, c});
        }
        return v;
    }();
    for (auto& f : list) if (f.op == op && f.left > 0) { f.left--; return f.err; }
    return 0;
}
#endif

bool IsNetworkError(DWORD e) {
    switch (e) {
    case ERROR_BAD_NETPATH: case ERROR_NETWORK_BUSY: case ERROR_DEV_NOT_EXIST: case ERROR_ADAP_HDW_ERR: case ERROR_BAD_NET_RESP:
    case ERROR_UNEXP_NET_ERR: case ERROR_NETNAME_DELETED: case ERROR_BAD_NET_NAME: case ERROR_SEM_TIMEOUT:
    case ERROR_NETWORK_UNREACHABLE: case ERROR_HOST_UNREACHABLE: case ERROR_CONNECTION_ABORTED: case ERROR_CONNECTION_REFUSED:
    case ERROR_GRACEFUL_DISCONNECT: case ERROR_NO_NETWORK: case ERROR_CONNECTION_UNAVAIL: case ERROR_REM_NOT_LIST: case ERROR_INVALID_HANDLE:
        return true;
    }
    return false;
}

bool IsTransient(DWORD e) {
    if (IsNetworkError(e)) return true;
    switch (e) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION: case ERROR_NOT_READY: case ERROR_DELETE_PENDING: case ERROR_NO_SYSTEM_RESOURCES:
    case ERROR_IO_DEVICE: case ERROR_GEN_FAILURE:
        return true;
    }
    return false;
}

DWORD Retry(IoState& io, const std::function<DWORD()>& op) {
    static const DWORD slow[] = {100, 200, 400, 800, 1500, 3000};   // 모두 6초
    static const DWORD quick[] = {100, 200, 400};                   // 권한·사용 중 오류는 짧게
    DWORD first = op();
    DWORD e = first;
    for (int i = 0; e && IsTransient(e); i++) {
        if (io.canceled()) return ERROR_CANCELLED;
        bool shortOne = e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION;
        int limit = io.failStreak >= 3 ? 1 : shortOne ? 3 : 6;
        if (i >= limit) break;
        DWORD wait = shortOne ? quick[i > 2 ? 2 : i] : slow[i];
        for (DWORD t = 0; t < wait && !io.canceled(); t += 50) Sleep(50);
        e = op();
    }
    if (e == 0) { if (first) io.retries++; io.failStreak = 0; }
    else if (IsNetworkError(e) || e == ERROR_PATH_NOT_FOUND) io.failStreak++;
    return e;
}

wstring LongPath(const wstring& p) {
    if (p.compare(0, 4, L"\\\\?\\") == 0 || p.compare(0, 4, L"\\\\.\\") == 0) return p;
    if (p.compare(0, 2, L"\\\\") == 0) return L"\\\\?\\UNC\\" + p.substr(2);
    if (p.size() >= 2 && p[1] == L':') return L"\\\\?\\" + p;
    return p;
}

wstring FullPath(const wstring& path) {
    wstring p = path;
    for (auto& c : p) if (c == L'/') c = L'\\';
    DWORD n = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (!n) return p;
    wstring r(n, 0);
    r.resize(GetFullPathNameW(p.c_str(), n, &r[0], nullptr));
    while (r.size() > 3 && r.back() == L'\\') r.pop_back();
    return r;
}

wstring DirOf(const wstring& p) {
    size_t i = p.find_last_of(L'\\');
    if (i == wstring::npos) return L"";
    if (i == 2 && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, i);
}
wstring NameOf(const wstring& p) {
    size_t i = p.find_last_of(L'\\');
    return i == wstring::npos ? p : p.substr(i + 1);
}
wstring Join(const wstring& d, const wstring& n) {
    if (d.empty()) return n;
    if (n.empty()) return d;
    return d.back() == L'\\' ? d + n : d + L"\\" + n;
}
wstring Lower(wstring s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
bool EndsWithI(const wstring& s, const wchar_t* t) {
    size_t n = wcslen(t);
    return s.size() >= n && CompareStringOrdinal(s.c_str() + s.size() - n, (int)n, t, (int)n, TRUE) == CSTR_EQUAL;
}
bool IsNetworkPath(const wstring& p) {
#ifdef LNZ_TEST
    if (GetEnvironmentVariableW(L"LNZ_AS_NETWORK", nullptr, 0)) return true;
#endif
    if (p.compare(0, 2, L"\\\\") == 0 && p.compare(0, 4, L"\\\\?\\") != 0) return true;
    if (p.size() >= 2 && p[1] == L':') { wchar_t r[4] = {p[0], L':', L'\\', 0}; return GetDriveTypeW(r) == DRIVE_REMOTE; }
    return false;
}

DWORD Attr(const wstring& p) { return GetFileAttributesW(LongPath(p).c_str()); }

static DWORD MakeOne(const wstring& p) {
    if (DWORD f = Fault("mkdir")) return f;
    if (CreateDirectoryW(LongPath(p).c_str(), nullptr)) return 0;
    DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS) {
        DWORD a = Attr(p);
        if (a == INVALID_FILE_ATTRIBUTES) return GetLastError();
        return (a & FILE_ATTRIBUTE_DIRECTORY) ? 0 : ERROR_DIRECTORY;    // 같은 이름의 파일이 있다
    }
    return e;
}

static DWORD MakeDirsOnce(const wstring& p) {
    DWORD a = Attr(p);
    if (a != INVALID_FILE_ATTRIBUTES && !Fault("mkdir")) return (a & FILE_ATTRIBUTE_DIRECTORY) ? 0 : ERROR_DIRECTORY;
    DWORD e = MakeOne(p);
    if (e != ERROR_PATH_NOT_FOUND) return e;
    wstring up = DirOf(p);
    if (up.empty() || up.size() >= p.size()) return e;
    if (up.compare(0, 2, L"\\\\") == 0 && up.find(L'\\', 2) == wstring::npos) return e;   // \\서버
    if (DWORD u = MakeDirsOnce(up)) return u;
    return MakeOne(p);
}
DWORD MakeDirs(IoState& io, const wstring& p) { return Retry(io, [&] { return MakeDirsOnce(p); }); }

DWORD RemoveFile(const wstring& p) {
    wstring l = LongPath(p);
    if (DeleteFileW(l.c_str())) return 0;
    DWORD e = GetLastError();
    if (e == ERROR_ACCESS_DENIED) { SetFileAttributesW(l.c_str(), FILE_ATTRIBUTE_NORMAL); if (DeleteFileW(l.c_str())) return 0; e = GetLastError(); }
    return e;
}

DWORD MoveOver(IoState& io, const wstring& from, const wstring& to) {
    wstring f = LongPath(from), t = LongPath(to);
    return Retry(io, [&]() -> DWORD {
        if (DWORD x = Fault("move")) return x;
        DWORD a = GetFileAttributesW(t.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
            SetFileAttributesW(t.c_str(), FILE_ATTRIBUTE_NORMAL);
        return MoveFileExW(f.c_str(), t.c_str(), MOVEFILE_REPLACE_EXISTING) ? 0 : GetLastError();
    });
}

wstring UniqueName(const wstring& p) {
    wstring dir = DirOf(p), name = NameOf(p), ext;
    size_t dot = name.find_last_of(L'.');
    if (dot != wstring::npos && dot > 0) { ext = name.substr(dot); name.resize(dot); }
    for (int i = 2;; i++) {
        wstring c = Join(dir, name + L" (" + std::to_wstring(i) + L")" + ext);
        if (Attr(c) == INVALID_FILE_ATTRIBUTES) return c;
    }
}

wstring ErrorText(DWORD e) {
    const wchar_t* s = nullptr;
    switch (e) {
    case ERROR_PATH_NOT_FOUND: s = L"지정된 경로를 찾을 수 없습니다"; break;
    case ERROR_FILE_NOT_FOUND: s = L"파일을 찾을 수 없습니다"; break;
    case ERROR_ACCESS_DENIED: s = L"쓰기 또는 읽기 권한이 없습니다"; break;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: s = L"다른 프로그램에서 사용 중입니다"; break;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: s = L"디스크 공간이 부족합니다"; break;
    case ERROR_FILE_TOO_LARGE: s = L"이 저장 장치에는 이렇게 큰 파일을 쓸 수 없습니다"; break;
    case ERROR_DIRECTORY: s = L"같은 이름의 파일이 있어 폴더를 만들 수 없습니다"; break;
    case ERROR_INVALID_NAME: case ERROR_FILENAME_EXCED_RANGE: s = L"이름이 너무 길거나 쓸 수 없는 글자가 있습니다"; break;
    case ERROR_CANCELLED: s = L"취소했습니다"; break;
    case ERROR_CRC: s = L"저장 장치에서 읽기 오류가 났습니다"; break;
    case ERROR_WRITE_FAULT: s = L"저장한 크기가 원래 크기와 다릅니다"; break;
    }
    wstring t;
    if (s) t = s;
    else {
        wchar_t* b = nullptr;
        DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, (LPWSTR)&b, 0, nullptr);
        if (n) t.assign(b, n); else t = L"알 수 없는 오류";
        LocalFree(b);
        while (!t.empty() && (t.back() == L'\n' || t.back() == L'\r' || t.back() == L'.' || t.back() == L' ')) t.pop_back();
    }
    return t + L" (" + std::to_wstring(e) + L")";
}

// ---------------------------------------------------------------- OutFile
DWORD OutFile::Create(IoState& io, const wstring& full) {
    CloseQuiet();
    io_ = &io; path_ = full; pos_ = size_ = 0; net_ = IsNetworkPath(full);
    bool tried = false;
    return Retry(io, [&]() -> DWORD {
        if (DWORD f = Fault("create")) return f;
        // 폴더가 아직 안 보이는 경우가 있어 다시 시도할 때는 폴더부터 다시 만든다.
        if (tried) MakeDirsOnce(DirOf(full));
        tried = true;
        h_ = CreateFileW(LongPath(full).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return h_ == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    });
}

DWORD OutFile::Reopen() {
    CloseQuiet();
    h_ = CreateFileW(LongPath(path_).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER s;
    if (!GetFileSizeEx(h_, &s)) { DWORD e = GetLastError(); CloseQuiet(); return e; }
    if ((u64)s.QuadPart < size_) { CloseQuiet(); return ERROR_WRITE_FAULT; }   // 끊기면서 앞부분이 사라졌다
    return 0;
}

DWORD OutFile::Write(const void* data, size_t size) {
    const BYTE* p = (const BYTE*)data;
    while (size) {
        DWORD part = size > (1u << 20) ? (1u << 20) : (DWORD)size, done = 0;
        DWORD e = Retry(*io_, [&]() -> DWORD {
            if (!IsOpen()) if (DWORD r = Reopen()) return r;
            if (DWORD f = Fault("write")) { CloseQuiet(); return f; }
            OVERLAPPED o{}; o.Offset = (DWORD)pos_; o.OffsetHigh = (DWORD)(pos_ >> 32);
            if (WriteFile(h_, p, part, &done, &o)) return done ? 0 : ERROR_DISK_FULL;
            DWORD x = GetLastError();
            if (IsNetworkError(x)) CloseQuiet();
            return x;
        });
        if (e) return e;
        p += done; size -= done; pos_ += done;
        if (pos_ > size_) size_ = pos_;
    }
    return 0;
}

DWORD OutFile::Seek(long long off, DWORD origin, u64* np) {
    long long base = origin == FILE_BEGIN ? 0 : origin == FILE_CURRENT ? (long long)pos_ : (long long)size_;
    if (base + off < 0) return ERROR_NEGATIVE_SEEK;
    pos_ = (u64)(base + off);
    if (np) *np = pos_;
    return 0;
}

DWORD OutFile::SetSize(u64 s) {
    DWORD e = Retry(*io_, [&]() -> DWORD {
        if (!IsOpen()) if (DWORD r = Reopen()) return r;
        LARGE_INTEGER l; l.QuadPart = (long long)s;
        return SetFilePointerEx(h_, l, nullptr, FILE_BEGIN) && SetEndOfFile(h_) ? 0 : GetLastError();
    });
    if (!e) size_ = s;
    return e;
}

DWORD OutFile::Finish(const FILETIME* c, const FILETIME* a, const FILETIME* m, bool flush) {
    // 작은 파일까지 하나씩 내려쓰면 NAS 에서 5~10배 느려진다. 작은 파일은 다 푼 뒤 폴더 목록으로 크기를 확인한다.
    flush = net_ && (flush || size_ >= (4u << 20));
    DWORD e = Retry(*io_, [&]() -> DWORD {
        if (!IsOpen()) if (DWORD r = Reopen()) return r;
        if (DWORD f = Fault("finish")) { CloseQuiet(); return f; }
        // 네트워크에서는 닫을 때 난 오류가 묻히므로 먼저 내려써서 확인한다.
        if (flush && !FlushFileBuffers(h_)) { DWORD x = GetLastError(); if (IsNetworkError(x)) CloseQuiet(); return x; }
        LARGE_INTEGER s;
        if (!GetFileSizeEx(h_, &s)) { DWORD x = GetLastError(); if (IsNetworkError(x)) CloseQuiet(); return x; }
        if ((u64)s.QuadPart != size_) return ERROR_WRITE_FAULT;
        if (c || a || m) SetFileTime(h_, c, a, m);
        return 0;
    });
    CloseQuiet();
    return e;
}

void OutFile::CloseQuiet() { if (h_ != INVALID_HANDLE_VALUE) { CloseHandle(h_); h_ = INVALID_HANDLE_VALUE; } }

DWORD ListSizes(IoState& io, const wstring& dir, std::map<wstring, u64>& out) {
    WIN32_FIND_DATAW c; HANDLE h = INVALID_HANDLE_VALUE;
    DWORD e = Retry(io, [&]() -> DWORD {
        h = FindFirstFileExW((LongPath(dir) + L"\\*").c_str(), FindExInfoBasic, &c, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        return h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    });
    if (e) return e;
    do out[Lower(c.cFileName)] = ((u64)c.nFileSizeHigh << 32) | c.nFileSizeLow; while (FindNextFileW(h, &c));
    e = GetLastError();
    FindClose(h);
    return e == ERROR_NO_MORE_FILES ? 0 : e;
}

// ---------------------------------------------------------------- InFile
DWORD InFile::OpenOnce() {
    if (DWORD f = Fault("open")) return f;
    h_ = CreateFileW(LongPath(path_).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                     FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    return h_ == INVALID_HANDLE_VALUE ? GetLastError() : 0;
}
DWORD InFile::Open(IoState& io, const wstring& full) {
    Close(); io_ = &io; path_ = full; pos_ = 0;
    DWORD e = Retry(io, [&] { return OpenOnce(); });
    if (e) return e;
    LARGE_INTEGER s;
    if (!GetFileSizeEx(h_, &s)) return GetLastError();
    size_ = (u64)s.QuadPart;
    GetFileTime(h_, nullptr, nullptr, &mtime_);
    return 0;
}
DWORD InFile::Read(void* data, DWORD size, DWORD* got) {
    *got = 0;
    if (!size) return 0;
    DWORD e = Retry(*io_, [&]() -> DWORD {
        if (h_ == INVALID_HANDLE_VALUE) {
            if (DWORD r = OpenOnce()) return r;
            FILETIME m{}; GetFileTime(h_, nullptr, nullptr, &m);
            if (CompareFileTime(&m, &mtime_)) { Close(); return ERROR_FILE_INVALID; }   // 끊긴 사이에 내용이 바뀌었다
        }
        if (DWORD f = Fault("read")) { Close(); return f; }
        OVERLAPPED o{}; o.Offset = (DWORD)pos_; o.OffsetHigh = (DWORD)(pos_ >> 32);
        if (ReadFile(h_, data, size, got, &o)) return 0;
        DWORD x = GetLastError();
        if (x == ERROR_HANDLE_EOF) { *got = 0; return 0; }
        if (IsNetworkError(x)) Close();
        return x;
    });
    if (!e) pos_ += *got;
    return e;
}
DWORD InFile::Seek(long long off, DWORD origin, u64* np) {
    long long base = origin == FILE_BEGIN ? 0 : origin == FILE_CURRENT ? (long long)pos_ : (long long)size_;
    if (base + off < 0) return ERROR_NEGATIVE_SEEK;
    pos_ = (u64)(base + off);
    if (np) *np = pos_;
    return 0;
}
void InFile::Close() { if (h_ != INVALID_HANDLE_VALUE) { CloseHandle(h_); h_ = INVALID_HANDLE_VALUE; } }
}
